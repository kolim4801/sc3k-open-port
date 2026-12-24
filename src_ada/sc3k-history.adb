with Interfaces; use Interfaces;
with Interfaces.C;
with SC3K.Civic;

package body SC3K.History is
   type Delta_Array is array (Natural range 0 .. Max_Deltas - 1) of Tile_Snapshot;
   type Step_Array is array (Natural range 0 .. Max_Steps - 1) of Step_Header;
   Deltas : Delta_Array;
   Empty_Step : constant Step_Header :=
     (Player => 0, Cost_Delta => 0, Start_Idx => 0, Count => 0,
      Sequence_ID => 0, Tick_At_Step => 0, Prev_Net_Dirty => 0,
      Prev_Chunk_Dirty => (others => 0), Valid => False);
   Steps  : Step_Array := (others => Empty_Step);
   Next_Delta : Natural range 0 .. Max_Deltas - 1 := 0;
   Next_Step  : Natural range 0 .. Max_Steps - 1 := 0;
   Current    : Natural range 0 .. Max_Steps - 1 := 0;
   Sequence   : Unsigned_64 := 0;
   Is_Open    : Boolean := False;
   Displaced  : Step_Header := Empty_Step;
   Undone_Chunks : Dirty_Bitset := (others => 0);

   procedure Reset_All is
   begin
      Steps := (others => Empty_Step);
      Next_Delta := 0;
      Next_Step := 0;
      Sequence := 0;
      Is_Open := False;
      Undone_Chunks := (others => 0);
   end Reset_All;

   procedure Begin_Step (State : City_State; Meta : World_Meta; Player : Byte_Val) is
   begin
      --  An abandoned open step must never become undoable.
      if Is_Open then
         Steps (Current).Valid := False;
      end if;
      if Sequence = Unsigned_64'Last then
         Reset_All;
      end if;
      Sequence := Sequence + 1;
      Current := Next_Step;
      Next_Step := (Next_Step + 1) mod Max_Steps;
      Displaced := Steps (Current);
      Steps (Current) :=
        (Player => Player, Cost_Delta => 0, Start_Idx => Next_Delta, Count => 0,
         Sequence_ID => Sequence, Tick_At_Step => Meta.Current_Tick,
         Prev_Net_Dirty => Meta.Network_Graph_Dirty,
         Prev_Chunk_Dirty => State.Chunk_Dirty_Bits, Valid => True);
      Is_Open := True;
   end Begin_Step;

   procedure Record_Tile_Before (State : City_State; X, Y : Tile_Coord) is
   begin
      if not Is_Open or else not Steps (Current).Valid then
         return;
      end if;
      --  A pool slot can belong to at most one live step. Invalidate its
      --  entire owner before reuse, including an oversized current step.
      for I in Steps'Range loop
         if Steps (I).Valid and then Steps (I).Count > 0
           and then (Next_Delta + Max_Deltas - Steps (I).Start_Idx)
             mod Max_Deltas < Steps (I).Count
         then
            Steps (I).Valid := False;
         end if;
      end loop;
      if not Steps (Current).Valid then
         return;
      end if;
      Deltas (Next_Delta) :=
        (Word_Val (X), Word_Val (Y), State.Terrain_Height (Y, X), State.Zone_Type (Y, X),
         State.Wealth_Tier (Y, X), State.Road_Flags (Y, X),
         State.Utility_Mask (Y, X), State.District_ID (Y, X),
         State.Building_ID (Y, X), State.Ghost_Blueprint (Y, X),
         State.Built_Month_Stamp (Y, X));
      Steps (Current).Count := Steps (Current).Count + 1;
      Next_Delta := (Next_Delta + 1) mod Max_Deltas;
   end Record_Tile_Before;

   procedure Commit_Step (Cost_Delta : Integer_64) is
   begin
      if Is_Open then
         if Steps (Current).Valid then
            Steps (Current).Cost_Delta := Cost_Delta;
            if Steps (Current).Count = 0 and then Cost_Delta = 0 then
               Steps (Current) := Displaced;
               Next_Step := Current;
            end if;
         end if;
         Is_Open := False;
      end if;
   end Commit_Step;

   function Undo_Last
     (State : in out City_State; Meta : in out World_Meta; Player : Byte_Val)
      return Boolean
   is
      Found : Boolean := False;
      Last  : Natural := 0;
      Touched_Chunks : Dirty_Bitset := (others => 0);
   begin
      Undone_Chunks := (others => 0);
      if Integer (Player) >= Max_Players then
         return False;
      end if;
      for I in Steps'Range loop
         if Steps (I).Valid and then (not Is_Open or else I /= Current)
           and then Steps (I).Player = Player
           and then (not Found or else Steps (I).Sequence_ID > Steps (Last).Sequence_ID)
         then
            Last := I;
            Found := True;
         end if;
      end loop;
      if not Found then
         return False;
      end if;
      if Steps (Last).Count > 0 then
         for Offset in reverse 0 .. Steps (Last).Count - 1 loop
            declare
               D : Tile_Snapshot renames Deltas
                 ((Steps (Last).Start_Idx + Offset) mod Max_Deltas);
               X : constant Tile_Coord := Tile_Coord (D.X);
               Y : constant Tile_Coord := Tile_Coord (D.Y);
               CY : constant Chunk_Coord := Chunk_Coord (Natural (Y) / Chunk_Size);
               CX : constant Chunk_Coord := Chunk_Coord (Natural (X) / Chunk_Size);
               Bit : constant Natural := Natural (CY) * Grid_Chunks + Natural (CX);
            begin
               State.Terrain_Height (Y, X) := D.Height;
               State.Zone_Type (Y, X) := D.Zone;
               State.Wealth_Tier (Y, X) := D.Wealth;
               State.Road_Flags (Y, X) := D.Road;
               State.Utility_Mask (Y, X) := D.Util;
               State.District_ID (Y, X) := D.District;
               if State.Building_ID (Y, X) /= D.Building then
                  SC3K.Civic.Unregister_Station (X, Y);
                  if D.Building /= 0 then
                     SC3K.Civic.Register_Station
                       (X, Y, State.Cadastral_Owner (CY, CX), D.Building);
                  end if;
               end if;
               State.Building_ID (Y, X) := D.Building;
               State.Ghost_Blueprint (Y, X) := D.Ghost;
               State.Built_Month_Stamp (Y, X) := D.Built_Month;
               Touched_Chunks (Bit / 64) :=
                 Touched_Chunks (Bit / 64) or Shift_Left (Unsigned_64'(1), Bit mod 64);
            end;
         end loop;
      end if;
      Undone_Chunks := Touched_Chunks;
      if Meta.Current_Tick = Steps (Last).Tick_At_Step
        and then Steps (Last).Sequence_ID = Sequence
      then
         Meta.Network_Graph_Dirty := Steps (Last).Prev_Net_Dirty;
         State.Chunk_Dirty_Bits := Steps (Last).Prev_Chunk_Dirty;
      else
         for I in Touched_Chunks'Range loop
            State.Chunk_Dirty_Bits (I) := State.Chunk_Dirty_Bits (I) or Touched_Chunks (I);
         end loop;
         Meta.Network_Graph_Dirty := 1;
      end if;
      Meta.Players (Player_ID (Player)).Treasury_Simoleons :=
        Meta.Players (Player_ID (Player)).Treasury_Simoleons - Steps (Last).Cost_Delta;
      Steps (Last).Valid := False;
      return True;
   end Undo_Last;

   function Last_Undone_Chunks return Dirty_Bitset is (Undone_Chunks);

   function Undo_Last_C
     (State : access City_State; Meta : access World_Meta; Player : Byte_Val)
      return Interfaces.C.C_bool is
   begin
      if State = null or else Meta = null then
         return Interfaces.C.C_bool'Val (0);
      end if;
      return Interfaces.C.C_bool'Val (Boolean'Pos (Undo_Last (State.all, Meta.all, Player)));
   end Undo_Last_C;

   function Tile_Build_Cost
     (State : City_State; X, Y : Tile_Coord) return Integer_64
   is
      Building : constant Word_Val := State.Building_ID (Y, X);
      Road     : constant Byte_Val := State.Road_Flags (Y, X);
      Util     : constant Byte_Val := State.Utility_Mask (Y, X);
      Cost     : Integer_64 := 0;
   begin
      case Building is
         when 0 | 16#001D# | 16#2BC4# | 16#3ACB# | 16#002C# => null;
         when 16#000E# => Cost := 5;
         when 16#3001# .. 16#3006# | 16#2700# .. 16#273F# |
              16#00C8# .. 16#00F5# => Cost := 500;
         when 16#0006# .. 16#000D# => Cost := 100;
         when others => Cost := 250;
      end case;
      if (Road and 4) /= 0 then
         Cost := Cost + 60;
      elsif (Road and 2) /= 0 then
         Cost := Cost + 25;
      elsif (Road and 24) /= 0 then
         Cost := Cost + 15;
      elsif (Road and 1) /= 0 then
         Cost := Cost + 10;
      end if;
      if (Util and 4) /= 0 then Cost := Cost + 5; end if;
      if (Util and 8) /= 0 then Cost := Cost + 40; end if;
      if (Util and 16#20#) /= 0 then Cost := Cost + 20; end if;
      if State.Zone_Type (Y, X) in 1 .. 3 then
         Cost := Cost + 15 * Integer_64
           (1 + (Integer (State.Zone_Type (Y, X)) - 1) mod 3);
      end if;
      return Cost;
   end Tile_Build_Cost;

   function Tile_Refund
     (State : City_State; X, Y : Tile_Coord; Current_Month : Word_Val)
      return Integer_64 is
   begin
      if State.Built_Month_Stamp (Y, X) = Current_Month then
         return Tile_Build_Cost (State, X, Y);
      end if;
      return 0;
   end Tile_Refund;
end SC3K.History;
