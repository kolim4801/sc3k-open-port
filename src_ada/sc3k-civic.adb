package body SC3K.Civic is
   type Entry_Record is record
      Cfg    : Civic_Budget := (0, 0, 1, 100);
      Owner  : Byte_Val := Owner_Unclaimed;
      Active : Boolean := False;
   end record;
   type Entry_Array is array (0 .. Max_Civic_Buildings - 1) of Entry_Record;
   Entries : Entry_Array;
   Count : Natural range 0 .. Max_Civic_Buildings := 0;

   procedure Reset_All is
   begin
      for E of Entries loop
         E.Active := False;
      end loop;
      Count := 0;
   end Reset_All;

   procedure Shift_All (Offset : Natural) is
   begin
      for E of Entries loop
         if E.Active then
            --  Bound the sum before adding, even for Offset = Natural'Last.
            if Offset >= Max_Size
              or else Natural (E.Cfg.Tile_X) >= Max_Size - Offset
              or else Natural (E.Cfg.Tile_Y) >= Max_Size - Offset
            then
               E.Active := False;
               Count := Count - 1;
            else
               E.Cfg.Tile_X := E.Cfg.Tile_X + Word_Val (Offset);
               E.Cfg.Tile_Y := E.Cfg.Tile_Y + Word_Val (Offset);
            end if;
         end if;
      end loop;
   end Shift_All;

   procedure Register_Station
     (X, Y : Tile_Coord; Owner : Byte_Val; Building_ID : Word_Val) is
   begin
      if Building_ID not in 16#3003# .. 16#3006#
        and then Building_ID not in 16#00C8# .. 16#00F5#
      then
         return;
      end if;
      for E of Entries loop
         if E.Active and then E.Cfg.Tile_X = Word_Val (X)
           and then E.Cfg.Tile_Y = Word_Val (Y)
         then
            E.Owner := Owner;
            return;
         end if;
      end loop;
      if Count < Max_Civic_Buildings then
         for E of Entries loop
            if not E.Active then
               E := ((Word_Val (X), Word_Val (Y), 1, 100), Owner, True);
               Count := Count + 1;
               return;
            end if;
         end loop;
      end if;
   end Register_Station;

   procedure Unregister_Station (X, Y : Tile_Coord) is
   begin
      for E of Entries loop
         if E.Active and then E.Cfg.Tile_X = Word_Val (X)
           and then E.Cfg.Tile_Y = Word_Val (Y)
         then
            E.Active := False;
            Count := Count - 1;
            return;
         end if;
      end loop;
   end Unregister_Station;

   function Set_Budget (Cfg : Civic_Budget) return Boolean is
      Normalized : Civic_Budget := Cfg;
   begin
      if Cfg.Tile_X >= Max_Size or else Cfg.Tile_Y >= Max_Size then
         return False;
      end if;
      Normalized.Funding_Percent := Byte_Val'Min (150, Cfg.Funding_Percent);
      Normalized.Auto_Scale_Enabled :=
        (if Cfg.Auto_Scale_Enabled /= 0 then 1 else 0);
      for E of Entries loop
         if E.Active and then E.Cfg.Tile_X = Cfg.Tile_X
           and then E.Cfg.Tile_Y = Cfg.Tile_Y
         then
            E.Cfg := Normalized;
            return True;
         end if;
      end loop;
      if Count < Max_Civic_Buildings then
         for E of Entries loop
            if not E.Active then
               E := (Normalized, Owner_Unclaimed, True);
               Count := Count + 1;
               return True;
            end if;
         end loop;
      end if;
      return False;
   end Set_Budget;

   function Get_Budget (X, Y : Word_Val; Out_Cfg : out Civic_Budget)
     return Boolean is
   begin
      if X >= Max_Size or else Y >= Max_Size then
         Out_Cfg := (0, 0, 0, 0);
         return False;
      end if;
      for E of Entries loop
         if E.Active and then E.Cfg.Tile_X = X and then E.Cfg.Tile_Y = Y then
            Out_Cfg := E.Cfg;
            return True;
         end if;
      end loop;
      Out_Cfg := (X, Y, 1, 100);
      return True;
   end Get_Budget;

   function Active_Count return Natural is (Count);

   procedure Step_Civic_Budgets
     (State : in out City_State; Meta : in out World_Meta) is
   begin
      if Count = 0 then
         return;
      end if;
      for E of Entries loop
         if E.Active then
            declare
               X : constant Tile_Coord := Tile_Coord (E.Cfg.Tile_X);
               Y : constant Tile_Coord := Tile_Coord (E.Cfg.Tile_Y);
               CX : constant Chunk_Coord := Chunk_Coord (Natural (X) / Chunk_Size);
               CY : constant Chunk_Coord := Chunk_Coord (Natural (Y) / Chunk_Size);
               Limit : constant Natural := Natural'Min
                 (Max_Size, Natural (Meta.Active_Map_Size));
            begin
               if State.Cadastral_Status (CY, CX) = Owned_Active
                 and then State.Cadastral_Owner (CY, CX) /= Owner_Unclaimed
                 and then State.Building_ID (Y, X) /= 0
               then
                  if E.Cfg.Auto_Scale_Enabled /= 0 then
                     declare
                        Nearby_Count : Natural := 0;
                     begin
                        for SY in Integer'Max (0, Integer (Y) - 8) ..
                          Integer'Min (Integer (Limit) - 1, Integer (Y) + 8)
                        loop
                           for SX in Integer'Max (0, Integer (X) - 8) ..
                             Integer'Min (Integer (Limit) - 1, Integer (X) + 8)
                           loop
                              if State.Zone_Type (Tile_Coord (SY), Tile_Coord (SX)) /= 0
                                or else State.Building_ID
                                  (Tile_Coord (SY), Tile_Coord (SX)) >= 16#0010#
                              then
                                 Nearby_Count := Nearby_Count + 1;
                              end if;
                           end loop;
                        end loop;
                        E.Cfg.Funding_Percent := Byte_Val
                          (Integer'Min (130, 50 + Nearby_Count * 2));
                     end;
                  end if;
                  if E.Cfg.Funding_Percent = 0 then
                     State.Service_Reach (Y, X) := 0;
                  end if;
                  if Meta.Current_Tick mod 30 = 29 then
                     declare
                        Owner : constant Byte_Val :=
                          (if E.Owner < Max_Players then E.Owner
                           else State.Cadastral_Owner (CY, CX));
                        Upkeep : constant Integer_64 :=
                          (20 * Integer_64 (E.Cfg.Funding_Percent)) / 100;
                     begin
                        if Owner < Max_Players
                          and then Meta.Players (Player_ID (Owner)).Active_Flag /= 0
                        then
                           declare
                              Treasury : Integer_64 renames
                                Meta.Players (Player_ID (Owner)).Treasury_Simoleons;
                           begin
                              Treasury := (if Treasury < Integer_64'First + Upkeep
                                           then Integer_64'First
                                           else Treasury - Upkeep);
                           end;
                        end if;
                     end;
                  end if;
               end if;
            end;
         end if;
      end loop;
   end Step_Civic_Budgets;

   function Civic_Hash return Unsigned_64 is
      H : Unsigned_64 := 16#CBF29CE484222325#;
      procedure Mix (V : Unsigned_64) is
      begin
         H := (H xor V) * 16#100000001B3#;
      end Mix;
   begin
      for E of Entries loop
         if E.Active then
            Mix (Unsigned_64 (E.Cfg.Tile_X));
            Mix (Unsigned_64 (E.Cfg.Tile_Y));
            Mix (Unsigned_64 (E.Cfg.Auto_Scale_Enabled));
            Mix (Unsigned_64 (E.Cfg.Funding_Percent));
            Mix (1);
         end if;
      end loop;
      return H;
   end Civic_Hash;

   function Set_Budget_C (Cfg : access constant Civic_Budget)
     return Interfaces.C.C_bool is
   begin
      if Cfg = null then
         return Interfaces.C.C_bool'Val (0);
      end if;
      return Interfaces.C.C_bool'Val (Boolean'Pos (Set_Budget (Cfg.all)));
   end Set_Budget_C;

   function Get_Budget_C
     (X, Y : Word_Val; Out_Cfg : access Civic_Budget)
     return Interfaces.C.C_bool is
   begin
      if Out_Cfg = null then
         return Interfaces.C.C_bool'Val (0);
      end if;
      return Interfaces.C.C_bool'Val
        (Boolean'Pos (Get_Budget (X, Y, Out_Cfg.all)));
   end Get_Budget_C;

   function Active_Count_C return Interfaces.C.size_t is
     (Interfaces.C.size_t (Count));
end SC3K.Civic;
