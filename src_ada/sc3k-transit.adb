with Interfaces; use Interfaces;
with Interfaces.C; use Interfaces.C;
with SC3K.Districts;
with System;
with System.Address_To_Access_Conversions;
with System.Atomic_Operations.Exchange;
with System.Storage_Elements; use System.Storage_Elements;

package body SC3K.Transit is
   use type Types.Transit_Array;

   subtype Line_Index is Natural range 0 .. Max_Transit_Lines - 1;
   Max_Routes : constant := Max_Transit_Lines * (Max_Line_Stops - 1);
   Catchment_Radius : constant := 3;
   Station_Catch    : constant := 4;
   Fare_Per_Rider   : constant := 1;
   Upkeep_Per_Stop  : constant := 2;
   Road_Mask        : constant Byte_Val := 16#3F#;
   Track_Mask       : constant Byte_Val := 16#28#;  --  Subway and rail
   --  sc3k_route_segment_t.mode in include/sc3k_bridge.h.
   Route_Bus        : constant Byte_Val := 2;
   Route_Rail       : constant Byte_Val := 3;

   Empty_Line : constant Types.Transit_Line :=
     (Stop_X | Stop_Y => [others => 0],
      Stop_Count | Transit_Mode | Headway_Budget_Pct | Owner_Player => 0,
      Line_Color_RGBA => 0);

   type Route_Entry is record
      Segment : Types.Route_Segment;
      Line    : Line_Index;
   end record;

   type Route_Array is array (1 .. Max_Routes) of Route_Entry;
   type Stop_Count_Array is array (Line_Index) of Natural;
   type Route_Snapshot is record
      Routes          : Route_Array;
      Route_Count     : Natural range 0 .. Max_Routes := 0;
      Stop_Counts     : Stop_Count_Array;
      Cached_Lines    : Types.Transit_Array;
      Cached_Map_Size : Natural := Natural (Word_Val'Last) + 1;
   end record;

   subtype Slot_Index is Natural range 0 .. 1;
   Published_Routes : array (Slot_Index) of Route_Snapshot;
   Active_Slot : Slot_Index := 0 with Atomic;
   type Slot_Lock is new Unsigned_32 with Atomic;
   Slot_Locks : array (Slot_Index) of aliased Slot_Lock := (others => 0);
   package Slot_Exchange is new System.Atomic_Operations.Exchange (Slot_Lock);
   procedure Cpu_Relax
     with Import, Convention => C, External_Name => "sc3k_cpu_relax_c";
   procedure Memory_Barrier
     with Import, Convention => Intrinsic, External_Name => "__sync_synchronize";

   Daily_Ridership : array (Line_Index) of Natural;

   package Route_Pointers is new System.Address_To_Access_Conversions
     (Types.Route_Segment);
   Route_Stride : constant Storage_Offset :=
     Types.Route_Segment'Object_Size / System.Storage_Unit;

   function Map_Size (Meta : Types.World_Meta) return Word_Val is
     (Word_Val'Min (Meta.Active_Map_Size, Max_Size));

   function Valid_Stop_Count
     (Line : Types.Transit_Line; Size : Word_Val) return Natural
   is
      Count : constant Natural := Natural (Line.Stop_Count);
   begin
      if Count not in 2 .. Max_Line_Stops
        or else Line.Transit_Mode > 2
        or else Natural (Line.Owner_Player) >= Max_Players
      then
         return 0;
      end if;

      for S in 0 .. Count - 1 loop
         if Line.Stop_X (S) >= Size or else Line.Stop_Y (S) >= Size then
            return 0;
         end if;
      end loop;
      return Count;
   end Valid_Stop_Count;

   function Upsert_Line
     (Meta : in out Types.World_Meta; Line_ID : Byte_Val;
      Line : Types.Transit_Line) return Boolean
   is
      Index : constant Natural := Natural (Line_ID);
   begin
      if Index not in Line_Index then
         return False;
      end if;

      if Line.Stop_Count = 0 then
         Meta.Transit_Lines (Index) := Empty_Line;
      elsif Valid_Stop_Count (Line, Map_Size (Meta)) /= 0 then
         declare
            Clean : Types.Transit_Line := Line;
            Count : constant Natural := Natural (Clean.Stop_Count);
         begin
            for S in Count .. Max_Line_Stops - 1 loop
               Clean.Stop_X (S) := 0;
               Clean.Stop_Y (S) := 0;
            end loop;
            Meta.Transit_Lines (Index) := Clean;
         end;
      else
         return False;
      end if;
      return True;
   end Upsert_Line;

   function Lock_Route_Slot (For_Write : Boolean) return Slot_Index is
      Current, Slot : Slot_Index;
   begin
      loop
         Current := Active_Slot;
         Slot := (if For_Write then 1 - Current else Current);
         if Slot_Exchange.Atomic_Exchange (Slot_Locks (Slot), 1) = 0 then
            --  A publish may have switched the active slot while we pinned it.
            if Current = Active_Slot then
               return Slot;
            end if;
            Slot_Locks (Slot) := 0;
         end if;
         Cpu_Relax;
      end loop;
   end Lock_Route_Slot;

   function Matches
     (Snapshot : Route_Snapshot; Meta : Types.World_Meta) return Boolean is
     (Snapshot.Cached_Map_Size = Natural (Meta.Active_Map_Size)
      and then Snapshot.Cached_Lines = Meta.Transit_Lines);

   function Make_Segment
     (Line : Types.Transit_Line; S : Natural) return Types.Route_Segment is
     (From_X => Line.Stop_X (S),
      From_Y => Line.Stop_Y (S),
      To_X => Line.Stop_X (S + 1),
      To_Y => Line.Stop_Y (S + 1),
      Volume => 0,
      Mode => (if Line.Transit_Mode = 0 then Route_Bus else Route_Rail),
      Wealth_Tier => 0);

   procedure Publish_Routes (Meta : Types.World_Meta; Size : Word_Val) is
      Slot : constant Slot_Index := Lock_Route_Slot (For_Write => True);
      Snapshot : Route_Snapshot renames Published_Routes (Slot);
   begin
      Snapshot.Route_Count := 0;
      Snapshot.Cached_Map_Size := Natural (Meta.Active_Map_Size);
      Snapshot.Cached_Lines := Meta.Transit_Lines;
      for I in Line_Index loop
         declare
            Line  : Types.Transit_Line renames Snapshot.Cached_Lines (I);
            Count : constant Natural := Valid_Stop_Count (Line, Size);
         begin
            Snapshot.Stop_Counts (I) := Count;
            for S in 0 .. Integer (Count) - 2 loop
               Snapshot.Route_Count := Snapshot.Route_Count + 1;
               Snapshot.Routes (Snapshot.Route_Count) :=
                 (Line => I, Segment => Make_Segment (Line, S));
            end loop;
         end;
      end loop;
      Memory_Barrier;
      Active_Slot := Slot;
      Slot_Locks (Slot) := 0;
   exception
      when others =>
         Slot_Locks (Slot) := 0;
         raise;
   end Publish_Routes;

   function Refresh_Routes
     (Meta : Types.World_Meta; Size : Word_Val) return Slot_Index
   is
      Slot : constant Slot_Index := Active_Slot;
   begin
      --  The simulation worker is the sole publisher.
      if Matches (Published_Routes (Slot), Meta) then
         return Slot;
      end if;
      Publish_Routes (Meta, Size);
      return Active_Slot;
   end Refresh_Routes;

   function Has_Transport
     (State : Types.City_State; X, Y : Tile_Coord) return Boolean is
     ((State.Road_Flags (Y, X) and Road_Mask) /= 0
      or else (State.Utility_Mask (Y, X) and Track_Mask) /= 0);

   function Stop_Catchment
     (State : Types.City_State; X, Y : Tile_Coord; Last : Integer)
      return Natural
   is
      Catchment : Natural := 0;
      CX : constant Chunk_Coord := Chunk_Coord (Integer (X) / Chunk_Size);
      CY : constant Chunk_Coord := Chunk_Coord (Integer (Y) / Chunk_Size);
   begin
      if Has_Transport (State, X, Y)
        or else State.Cadastral_Status (CY, CX) = Owned_Active
      then
         Catchment := Station_Catch;
      end if;

      for SY in Integer'Max (0, Integer (Y) - Catchment_Radius)
        .. Integer'Min (Last, Integer (Y) + Catchment_Radius)
      loop
         for SX in Integer'Max (0, Integer (X) - Catchment_Radius)
           .. Integer'Min (Last, Integer (X) + Catchment_Radius)
         loop
            declare
               TX : constant Tile_Coord := Tile_Coord (SX);
               TY : constant Tile_Coord := Tile_Coord (SY);
            begin
               Catchment := Catchment
                 + Boolean'Pos (State.Zone_Type (TY, TX) /= 0)
                 + Boolean'Pos (State.Building_ID (TY, TX) /= 0)
                 + Boolean'Pos (Has_Transport (State, TX, TY));
            end;
         end loop;
      end loop;
      return Catchment;
   end Stop_Catchment;

   function Estimate_Ridership
     (State : Types.City_State; Meta : Types.World_Meta; Line : Line_Index;
      Size : Word_Val; Stop_Count : Natural) return Natural
   is
      Stops : Types.Transit_Line renames Meta.Transit_Lines (Line);
      Total_Permille : Natural := 0;
   begin
      for S in 0 .. Integer (Stop_Count) - 1 loop
         declare
            X : constant Tile_Coord := Tile_Coord (Stops.Stop_X (S));
            Y : constant Tile_Coord := Tile_Coord (Stops.Stop_Y (S));
         begin
            Total_Permille := Total_Permille
              + Stop_Catchment (State, X, Y, Integer (Size) - 1)
              * Districts.Ridership_Bonus_Permille (Meta, State.District_ID (Y, X));
         end;
      end loop;
      return Total_Permille / 1_000;
   end Estimate_Ridership;

   procedure Step_Transit_Ridership
     (State : in out Types.City_State; Meta : in out Types.World_Meta)
   is
      Size : constant Word_Val := Map_Size (Meta);
      Slot : constant Slot_Index := Refresh_Routes (Meta, Size);
      Stop_Counts : Stop_Count_Array renames Published_Routes (Slot).Stop_Counts;
   begin
      for I in Line_Index loop
         Daily_Ridership (I) :=
           Estimate_Ridership (State, Meta, I, Size, Stop_Counts (I));
         if Stop_Counts (I) >= 2 then
            declare
               Line : Types.Transit_Line renames Meta.Transit_Lines (I);
               X : constant Tile_Coord := Tile_Coord (Line.Stop_X (0));
               Y : constant Tile_Coord := Tile_Coord (Line.Stop_Y (0));
               Fare : constant Integer_64 :=
                 (if Districts.Is_Free_Transit (Meta, State.District_ID (Y, X))
                  then 0 else Integer_64 (Daily_Ridership (I)) * Fare_Per_Rider);
               Net : constant Integer_64 :=
                 Fare - Integer_64 (Stop_Counts (I)) * Upkeep_Per_Stop;
               Treasury : Integer_64 renames
                 Meta.Players (Player_ID (Line.Owner_Player)).Treasury_Simoleons;
            begin
               if Net > 0 and then Treasury > Integer_64'Last - Net then
                  Treasury := Integer_64'Last;
               elsif Net < 0 and then Treasury < Integer_64'First - Net then
                  Treasury := Integer_64'First;
               else
                  Treasury := Treasury + Net;
               end if;
            end;
         end if;
      end loop;
   end Step_Transit_Ridership;

   function Between (Value, A, B : Word_Val) return Boolean is
     (Value in Word_Val'Min (A, B) .. Word_Val'Max (A, B));

   function Query_Tile_Routes
     (State : Types.City_State; Meta : Types.World_Meta; X, Y : Word_Val;
      Out_Buf : access Types.Route_Segment;
      Max_Segments : size_t) return size_t
   is
      Size : constant Word_Val := Map_Size (Meta);
      Written : size_t := 0;
      Last_Line : Integer := -1;
      Volume : Word_Val := 0;

      procedure Emit
        (Segment : Types.Route_Segment; Line : Line_Index; Count : Natural)
      is
      begin
         if (Y = Segment.From_Y and then Between (X, Segment.From_X, Segment.To_X))
           or else (X = Segment.To_X and then Between (Y, Segment.From_Y, Segment.To_Y))
         then
            if Line /= Last_Line then
               Volume := Word_Val
                 (Natural'Min (Natural (Word_Val'Last),
                  Estimate_Ridership (State, Meta, Line, Size, Count)));
               Last_Line := Line;
            end if;
            Route_Pointers.To_Pointer
              (Out_Buf.all'Address + Storage_Offset (Written) * Route_Stride).all :=
                (Segment with delta Volume => Volume);
            Written := Written + 1;
         end if;
      end Emit;
   begin
      if Out_Buf = null or else Max_Segments = 0
        or else X >= Size or else Y >= Size
      then
         return 0;
      end if;

      declare
         Slot : constant Slot_Index := Lock_Route_Slot (For_Write => False);
         Snapshot : Route_Snapshot renames Published_Routes (Slot);
         Match : Boolean;
      begin
         Match := Matches (Snapshot, Meta);
         if Match then
            for R in 1 .. Snapshot.Route_Count loop
               declare
                  Entry_Route : Route_Entry renames Snapshot.Routes (R);
               begin
                  Emit (Entry_Route.Segment, Entry_Route.Line,
                        Snapshot.Stop_Counts (Entry_Route.Line));
               end;
               exit when Written = Max_Segments;
            end loop;
         end if;
         Slot_Locks (Slot) := 0;
         if Match then
            return Written;
         end if;
      exception
         when others =>
            Slot_Locks (Slot) := 0;
            raise;
      end;

      --  A direct query may supply geometry the worker has yet to publish.
      for I in Line_Index loop
         declare
            Line : Types.Transit_Line renames Meta.Transit_Lines (I);
            Count : constant Natural := Valid_Stop_Count (Line, Size);
         begin
            for S in 0 .. Integer (Count) - 2 loop
               Emit (Make_Segment (Line, S), I, Count);
               exit when Written = Max_Segments;
            end loop;
         end;
         exit when Written = Max_Segments;
      end loop;
      return Written;
   end Query_Tile_Routes;
end SC3K.Transit;
