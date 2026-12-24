with SC3K.Districts;
with SC3K.Parallel;
with System;
with System.Address_To_Access_Conversions;
with System.Atomic_Operations.Exchange;
with System.Storage_Elements; use System.Storage_Elements;

package body SC3K.Traffic is
   use Interfaces;
   use Interfaces.C;
   use type System.Address;
   Road_Mask : constant Byte_Val := 16#3F#;
   subtype Chunk_Index is Natural range 0 .. 255;
   subtype Offset is Natural range 0 .. 63;
   subtype Direction is Natural range 0 .. 3; -- N, S, E, W
   function Ctz_64 (X : Unsigned_64) return Interfaces.C.int
     with Import, Convention => Intrinsic, External_Name => "__builtin_ctzll";

   type Offsets is array (Direction, 0 .. 1) of Offset;
   type Counts is array (Direction) of Natural range 0 .. 2;
   type Row_Masks is array (Offset) of Unsigned_64 with Convention => C;
   type Snap_Grid is array (Offset, Offset) of Unsigned_16 with Convention => C;
   type Factor_Table is array (Byte_Val) of Unsigned_32 with Convention => C;
   type Heavy_Table is array (Byte_Val) of Unsigned_8 with Convention => C;
   type Portal_Array is array (Direction, Offset) of Unsigned_32 with Convention => C;
   type Portal_Mask_Array is array (Direction) of Unsigned_64 with Convention => C;
   type Samples is array (Natural range 0 .. 7) of Types.Route_Segment with Convention => C;

   procedure Traffic_Chunk_C
     (Prev, Next : System.Address;
      Chunk_Idx, Map_Size, Tick_Slot, Target_Y, Target_X : Unsigned_32;
      Road_Row_Mask : System.Address;
      Snap_Table : System.Address;
      All_Traffic_1000, All_Allow_Heavy : Unsigned_8;
      Dist_Traffic_Factor, Dist_Allow_Heavy : System.Address;
      Border_Conn_Mask : Unsigned_8;
      Out_Window_Routes : out Unsigned_32;
      Portal_Out, Portal_Out_Mask, Samples_Buf : System.Address;
      Out_Sample_Cnt : out Unsigned_32)
     with Import, Convention => C, External_Name => "sc3k_traffic_chunk_c";
   type Chunk_Info is record
      Road_Count : Natural := 0;
      Job_Score : Natural := 0;
      Job_Y, Job_X : Offset := 0;
      Border_Mask : Byte_Val := 0;
      Portal_Count : Counts := (others => 0);
      Portal : Offsets := (others => (others => 0));
      Road_Row_Mask : Row_Masks := (others => 0);
   end record;
   Chunk_HPA_Valid : array (Chunk_Index) of Boolean := (others => False);
   HPA : array (Chunk_Index) of Chunk_Info;
   Chunk_Snap : array (Chunk_Index) of Snap_Grid := [others => [others => [others => 0]]];
   Cached_Meta_Addr : System.Address := System.Null_Address;
   Cached_World_Seed : Unsigned_64 := 0;
   Cached_Map_Size : Word_Val := Word_Val'Last;
   Last_Tick : Unsigned_64 := Unsigned_64'Last;
   Active_Queue : array (Chunk_Index) of Chunk_Index;
   Chunk_Window_Routes : array (Chunk_Index, 0 .. 15) of Unsigned_32 :=
     (others => (others => 0));
   Chunk_Portal_Out : array (Chunk_Index) of Portal_Array;
   Portal_Out_Mask : array (Chunk_Index) of Portal_Mask_Array :=
     (others => (others => 0));
   Dist_Allow_Heavy : Heavy_Table;
   Dist_Traffic_Factor : Factor_Table;
   All_Allow_Heavy : Boolean;
   All_Traffic_1000 : Boolean;
   Border_Conn : array (Chunk_Index, Direction) of Boolean;
   Chunk_Samples : array (Chunk_Index) of Samples;
   Chunk_Sample_Cnt : array (Chunk_Index) of Natural range 0 .. 8;
   type Route_Array is array (Chunk_Index) of Types.Route_Segment;
   type Route_Snapshot is record
      Routes : Route_Array;
      Count  : Natural range 0 .. 256 := 0;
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
   Active_Commuters : Unsigned_64 := 0;
   type Worker_Context is record
      Prev_Address, Next_Address : System.Address;
      Size, Tick : Natural;
   end record;
   package Route_Pointers is new System.Address_To_Access_Conversions
     (Types.Route_Segment);
   Route_Stride : constant Storage_Offset :=
     Types.Route_Segment'Object_Size / System.Storage_Unit;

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

   procedure Publish_Routes (Active_Count : Natural) is
      Slot : constant Slot_Index := Lock_Route_Slot (For_Write => True);
      Snapshot : Route_Snapshot renames Published_Routes (Slot);
   begin
      Snapshot.Count := 0;
      for I in 0 .. Active_Count - 1 loop
         declare
            C : constant Chunk_Index := Active_Queue (I);
         begin
            for S in 1 .. Chunk_Sample_Cnt (C) loop
               exit when Snapshot.Count = Snapshot.Routes'Length;
               Snapshot.Routes (Snapshot.Count) := Chunk_Samples (C) (S - 1);
               Snapshot.Count := Snapshot.Count + 1;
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

   function Road (State : Types.City_State; Y, X : Natural) return Boolean is
     ((State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) and Road_Mask) /= 0);

   procedure Reset_Cache is
   begin
      Chunk_HPA_Valid := (others => False);
      Chunk_Window_Routes := (others => (others => 0));
      Active_Commuters := 0;
      Cached_Meta_Addr := System.Null_Address;
      Last_Tick := Unsigned_64'Last;
      Publish_Routes (0);
   end Reset_Cache;

   function Connected (State : Types.City_State; Meta : Types.World_Meta; C, N : Natural) return Boolean is
      A : constant Byte_Val := State.Cadastral_Owner (Chunk_Coord (C / 16), Chunk_Coord (C mod 16));
      B : constant Byte_Val := State.Cadastral_Owner (Chunk_Coord (N / 16), Chunk_Coord (N mod 16));
   begin
      if A = B then return True; end if;
      for Contract of Meta.Contracts loop
         if Contract.Contract_ID /= 0
           and then (Contract.Stance = 3
                     or else (Contract.Breaker_Open /= 0 and then Contract.Resource_Type in 2 | 3))
           and then ((Contract.Seller_Player = A and then Contract.Buyer_Player = B)
                     or else (Contract.Seller_Player = B and then Contract.Buyer_Player = A))
         then return False; end if;
      end loop;
      return True;
   end Connected;

   procedure Scan (State : Types.City_State; C, Size : Natural) is
      B_Y : constant Natural := (C / 16) * 64;
      B_X : constant Natural := (C mod 16) * 64;
      Info : Chunk_Info;
      procedure Add_Portal (D : Direction; P : Offset) is
      begin
         Info.Border_Mask := Info.Border_Mask or Shift_Left (Byte_Val'(1), D);
         if Info.Portal_Count (D) < 2 then
            Info.Portal (D, Info.Portal_Count (D)) := P;
            Info.Portal_Count (D) := Info.Portal_Count (D) + 1;
         end if;
      end Add_Portal;
   begin
      for DY in Offset loop
         for DX in Offset loop
            if B_Y + DY < Size and then B_X + DX < Size then
               declare
                  Y : constant Tile_Coord := Tile_Coord (B_Y + DY);
                  X : constant Tile_Coord := Tile_Coord (B_X + DX);
               begin
                  if State.Zone_Type (Y, X) /= 0 or else State.Building_ID (Y, X) /= 0 then
                     if Info.Job_Score = 0 then Info.Job_Y := DY; Info.Job_X := DX; end if;
                     Info.Job_Score := Info.Job_Score + 1;
                  end if;
                  if Road (State, Natural (Y), Natural (X)) then
                     Info.Road_Row_Mask (DY) :=
                       Info.Road_Row_Mask (DY) or Shift_Left (Unsigned_64'(1), DX);
                     Info.Road_Count := Info.Road_Count + 1;
                     if DY = 0 then Add_Portal (0, DX); end if;
                     if DY = 63 then Add_Portal (1, DX); end if;
                     if DX = 63 then Add_Portal (2, DY); end if;
                     if DX = 0 then Add_Portal (3, DY); end if;
                  end if;
               end;
            end if;
         end loop;
      end loop;
      HPA (C) := Info;
      for DY in Offset loop
         for DX in Offset loop
            if B_Y + DY >= Size or else B_X + DX >= Size then
               Chunk_Snap (C) (DY, DX) := 0;
            else
               declare
                  RY, RX : Natural := 0;
                  On_Road, Found : Boolean := False;
               begin
                  if (Info.Road_Row_Mask (DY) and Shift_Left (Unsigned_64'(1), DX)) /= 0 then
                     RY := DY;
                     RX := DX;
                     On_Road := True;
                     Found := True;
                  else
                     for RY_Scan in Integer'Max (0, DY - 2) .. Integer'Min (63, DY + 2) loop
                        declare
                           Max_DX : constant Integer := 2 - abs (RY_Scan - DY);
                           X_Lo : constant Integer := Integer'Max (0, DX - Max_DX);
                           X_Hi : constant Integer := Integer'Min (63, DX + Max_DX);
                           Mask : constant Unsigned_64 :=
                             Shift_Left (Shift_Left (Unsigned_64'(1), X_Hi - X_Lo + 1) - 1, X_Lo);
                           Hit : constant Unsigned_64 := Info.Road_Row_Mask (RY_Scan) and Mask;
                        begin
                           if Hit /= 0 then
                              RY := RY_Scan;
                              RX := Natural (Ctz_64 (Hit));
                              On_Road := False;
                              Found := True;
                              exit;
                           end if;
                        end;
                     end loop;
                  end if;
                  if Found then
                     declare
                        Flags : constant Byte_Val :=
                          State.Road_Flags (Tile_Coord (B_Y + RY), Tile_Coord (B_X + RX));
                        Cap : Unsigned_16 :=
                          (if (Flags and 4) /= 0 then 4 elsif (Flags and 2) /= 0 then 2 else 1);
                     begin
                        if (Flags and 24) /= 0 then Cap := Cap + 1; end if;
                        if (Flags and 64) /= 0 then Cap := Cap + 1; end if;
                        if (Flags and 128) /= 0 then Cap := Cap + 1; end if;
                        Chunk_Snap (C) (DY, DX) :=
                          Unsigned_16 (RX) or Shift_Left (Unsigned_16 (RY), 6)
                          or Shift_Left (Cap, 12) or (if On_Road then 16#8000# else 0);
                     end;
                  else
                     Chunk_Snap (C) (DY, DX) := 0;
                  end if;
               end;
            end if;
         end loop;
      end loop;
      Chunk_HPA_Valid (C) := True;
   end Scan;

   procedure Process_Traffic_Chunk (Ctx : System.Address; Index : Natural) is
      Context : constant Worker_Context with Import, Address => Ctx;
      Next : Types.City_State with Import, Address => Context.Next_Address;
      State : Types.City_State renames Next;
      C : constant Chunk_Index := Active_Queue (Index);
      BY : constant Natural := C / 16 * 64;
      BX : constant Natural := C mod 16 * 64;
      Size : constant Natural := Context.Size;
      Tick : constant Natural := Context.Tick;
      Target_Y : Natural := BY + HPA (C).Job_Y;
      Target_X : Natural := BX + HPA (C).Job_X;
      Best_Job : Natural := HPA (C).Job_Score;
      Border_Conn_Mask : Unsigned_8 := 0;
      Win_Routes, Sample_Cnt : Unsigned_32;
   begin
      for D in Direction loop
         for P in 0 .. 1 loop
            if Border_Conn (C, D) and then P < HPA (C).Portal_Count (D) then
               declare
                  Off : constant Natural := HPA (C).Portal (D, P);
                  NY : constant Integer := (case D is when 0 => Integer (BY) - 1, when 1 => Integer (BY) + 64, when others => Integer (BY + Off));
                  NX : constant Integer := (case D is when 2 => Integer (BX) + 64, when 3 => Integer (BX) - 1, when others => Integer (BX + Off));
               begin
                  if NY >= 0 and then NX >= 0 and then NY < Integer (Size) and then NX < Integer (Size) then
                     declare
                        N : constant Natural := Natural (NY) / 64 * 16 + Natural (NX) / 64;
                     begin
                        if Chunk_HPA_Valid (N) and then HPA (N).Job_Score > Best_Job
                          and then Road (State, Natural (NY), Natural (NX))
                        then
                           Best_Job := HPA (N).Job_Score;
                           Target_Y := Natural (NY); Target_X := Natural (NX);
                        end if;
                     end;
                  end if;
               end;
            end if;
         end loop;
      end loop;
      for D in Direction loop
         if Border_Conn (C, D) then
            Border_Conn_Mask := Border_Conn_Mask or Shift_Left (Unsigned_8'(1), D);
         end if;
      end loop;
      Traffic_Chunk_C
        (Context.Prev_Address, Context.Next_Address,
         Unsigned_32 (C), Unsigned_32 (Size), Unsigned_32 (Tick),
         Unsigned_32 (Target_Y), Unsigned_32 (Target_X),
         HPA (C).Road_Row_Mask (0)'Address,
         Chunk_Snap (C) (0, 0)'Address,
         Unsigned_8 (Boolean'Pos (All_Traffic_1000)),
         Unsigned_8 (Boolean'Pos (All_Allow_Heavy)),
         Dist_Traffic_Factor (0)'Address, Dist_Allow_Heavy (0)'Address,
         Border_Conn_Mask, Win_Routes,
         Chunk_Portal_Out (C) (0, 0)'Address,
         Portal_Out_Mask (C) (0)'Address,
         Chunk_Samples (C) (0)'Address, Sample_Cnt);
      Chunk_Window_Routes (C, Tick) := Win_Routes;
      Chunk_Sample_Cnt (C) := Natural (Unsigned_32'Min (8, Sample_Cnt));
   end Process_Traffic_Chunk;

   procedure Step_Traffic
     (Prev           : in     Types.City_State;
      Next           : in out Types.City_State;
      Meta           : in out Types.World_Meta;
      Cleared_Chunks :    out Types.Dirty_Bitset) is
      Size : constant Natural := Natural'Min (Natural (Meta.Active_Map_Size), Max_Size);
      Context : constant Worker_Context :=
        (Prev_Address => Prev'Address, Next_Address => Next'Address,
         Size => Size, Tick => Natural (Meta.Current_Tick mod 16));
      Active_Count : Natural := 0;
      Total : Unsigned_64 := 0;
   begin
      Cleared_Chunks := (others => 0);
      if Cached_Meta_Addr /= Meta'Address or else Cached_Map_Size /= Meta.Active_Map_Size
        or else Cached_World_Seed /= Meta.Global_Seed
        or else (Meta.Current_Tick = 0 and then Last_Tick /= 0)
        or else Meta.Current_Tick < Last_Tick
      then
         Chunk_HPA_Valid := (others => False);
         Chunk_Window_Routes := (others => (others => 0));
         Cached_Meta_Addr := Meta'Address;
         Cached_Map_Size := Meta.Active_Map_Size;
         Cached_World_Seed := Meta.Global_Seed;
      end if;
      Last_Tick := Meta.Current_Tick;
      Border_Conn := (others => (others => False));
      for C in Chunk_Index loop
         if C / 16 * 64 < Size and then C mod 16 * 64 < Size
           and then Next.Cadastral_Status (Chunk_Coord (C / 16), Chunk_Coord (C mod 16)) = Owned_Active
         then
            if not Chunk_HPA_Valid (C) or else
              (Next.Chunk_Dirty_Bits (C / 64) and Shift_Left (Unsigned_64'(1), C mod 64)) /= 0
            then
               declare
                  Had_Roads : constant Boolean := Chunk_HPA_Valid (C) and then HPA (C).Road_Count > 0;
               begin
                  Scan (Next, C, Size);
                  if Had_Roads and then HPA (C).Road_Count = 0 then
                     for DY in Offset loop
                        for DX in Offset loop
                           if C / 16 * 64 + DY < Size and then C mod 16 * 64 + DX < Size then
                              Next.Traffic (Tile_Coord (C / 16 * 64 + DY), Tile_Coord (C mod 16 * 64 + DX)) := 0;
                           end if;
                        end loop;
                     end loop;
                     Cleared_Chunks (C / 64) :=
                       Cleared_Chunks (C / 64) or Shift_Left (Unsigned_64'(1), C mod 64);
                  end if;
               end;
            end if;
            if HPA (C).Road_Count > 0 then
               for D in Direction loop
                  declare
                     NY : constant Integer := C / 16 +
                       (case D is when 0 => -1, when 1 => 1, when others => 0);
                     NX : constant Integer := C mod 16 +
                       (case D is when 2 => 1, when 3 => -1, when others => 0);
                  begin
                     if NY >= 0 and then NX >= 0
                       and then NY * 64 < Size and then NX * 64 < Size
                       and then Next.Cadastral_Status (Chunk_Coord (NY), Chunk_Coord (NX)) = Owned_Active
                     then
                        Border_Conn (C, D) := Connected (Next, Meta, C, NY * 16 + NX);
                     end if;
                  end;
               end loop;
               Active_Queue (Active_Count) := C;
               Active_Count := Active_Count + 1;
            end if;
         end if;
      end loop;
      if Active_Count = 0 then
         Active_Commuters := 0;
         Publish_Routes (0);
         return;
      end if;
      All_Allow_Heavy := True;
      All_Traffic_1000 := True;
      for ID in Byte_Val loop
         Dist_Allow_Heavy (ID) := Unsigned_8 (Boolean'Pos (Districts.Allows_Heavy_Traffic (Meta, ID)));
         Dist_Traffic_Factor (ID) := Unsigned_32 (Districts.Traffic_Factor_Permille (Meta, ID));
         All_Allow_Heavy := All_Allow_Heavy and then Dist_Allow_Heavy (ID) /= 0;
         All_Traffic_1000 := All_Traffic_1000 and then Dist_Traffic_Factor (ID) = 1000;
      end loop;
      Parallel.Parallel_For (Active_Count, Process_Traffic_Chunk'Access, Context'Address);
      for I in 0 .. Active_Count - 1 loop
         declare
            C : constant Chunk_Index := Active_Queue (I);
         begin
            for T in 0 .. 15 loop
               Total := Total + Unsigned_64 (Chunk_Window_Routes (C, T));
            end loop;
         end;
      end loop;
      Active_Commuters := Total;
      -- Apply border transfers after every chunk has been blended.
      for I in 0 .. Active_Count - 1 loop
         declare
            C : constant Chunk_Index := Active_Queue (I);
            BY : constant Natural := C / 16 * 64;
            BX : constant Natural := C mod 16 * 64;
         begin
            for D in Direction loop
               declare
                  M : Unsigned_64 := Portal_Out_Mask (C) (D);
               begin
                  while M /= 0 loop
                     declare
                        P : constant Offset := Natural (Ctz_64 (M));
                        Y : constant Natural := (case D is when 0 => BY - 1, when 1 => BY + 64, when others => BY + P);
                        X : constant Natural := (case D is when 2 => BX + 64, when 3 => BX - 1, when others => BX + P);
                        TY : constant Tile_Coord := Tile_Coord (Y);
                        TX : constant Tile_Coord := Tile_Coord (X);
                     begin
                        M := M and (M - 1);
                        Next.Traffic (TY, TX) := Byte_Val (Natural'Min (255,
                          Natural (Next.Traffic (TY, TX)) + Natural (Chunk_Portal_Out (C) (D, P))));
                     end;
                  end loop;
               end;
            end loop;
         end;
      end loop;
      Publish_Routes (Active_Count);
   end Step_Traffic;

   function Active_Commuter_Count return Unsigned_64 is (Active_Commuters);

   function Query_Tile_Routes
     (State : Types.City_State; Meta : Types.World_Meta; X, Y : Word_Val;
      Out_Buf : access Types.Route_Segment; Max_Segments : size_t) return size_t
   is
      pragma Unreferenced (State);
      Size : constant Word_Val := Word_Val'Min (Meta.Active_Map_Size, Max_Size);
      Written : size_t := 0;
   begin
      if Out_Buf = null or else Max_Segments = 0 or else X >= Size or else Y >= Size then
         return 0;
      end if;
      declare
         Slot : constant Slot_Index := Lock_Route_Slot (For_Write => False);
         Snapshot : Route_Snapshot renames Published_Routes (Slot);
      begin
         for I in 1 .. Snapshot.Count loop
            declare
               S : Types.Route_Segment renames Snapshot.Routes (I - 1);
               Distance_X : constant Integer := Integer'Max (0, Integer'Max (Integer (Word_Val'Min (S.From_X, S.To_X)) - Integer (X), Integer (X) - Integer (Word_Val'Max (S.From_X, S.To_X))));
               Distance_Y : constant Integer := Integer'Max (0, Integer'Max (Integer (Word_Val'Min (S.From_Y, S.To_Y)) - Integer (Y), Integer (Y) - Integer (Word_Val'Max (S.From_Y, S.To_Y))));
            begin
               if Distance_X + Distance_Y <= 1 then
                  Route_Pointers.To_Pointer (Out_Buf.all'Address + Storage_Offset (Written) * Route_Stride).all := S;
                  Written := Written + 1;
                  exit when Written = Max_Segments;
               end if;
            end;
         end loop;
         Slot_Locks (Slot) := 0;
      exception
         when others =>
            Slot_Locks (Slot) := 0;
            raise;
      end;
      return Written;
   end Query_Tile_Routes;
end SC3K.Traffic;
