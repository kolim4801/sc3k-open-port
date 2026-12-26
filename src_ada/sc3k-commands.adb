with SC3K.Cadastral;
with SC3K.Civic;
with SC3K.History;
with SC3K.Blueprints;

package body SC3K.Commands is
   Mod_Snap : constant Byte_Val := 1;
   Mod_Reverse : constant Byte_Val := 2;
   Mod_Preview : constant Byte_Val := 4;
   Mod_Ghost : constant Byte_Val := 8;
   type Queue is array (Natural range 0 .. 4095) of Tile_Coord;
   FF_X, FF_Y : Queue;
   type Visit_Array is array (Natural range 0 .. 511) of Byte_Val;
   Visited : Visit_Array;

   function Road_Cost (R : Byte_Val) return Integer_64 is
   begin
      if (R and 4) /= 0 then return 60;
      elsif (R and 2) /= 0 then return 25;
      elsif (R and 24) /= 0 then return 15;
      elsif (R and 1) /= 0 then return 10;
      else return 0;
      end if;
   end Road_Cost;

   function Building_Cost (B : Word_Val) return Integer_64 is
   begin
      if B in 16#3001# .. 16#3006# or else B in 16#2700# .. 16#273F#
        or else B in 16#00C8# .. 16#00F5# then return 500;
      elsif B in 16#0006# .. 16#000D# then return 100;
      else return 250;
      end if;
   end Building_Cost;

   function Zone_Cost (Z : Byte_Val) return Integer_64 is
   begin
      if Z = 0 then return 0; end if;
      return 15 * Integer_64 (1 + (Natural (Z) - 1) mod 3);
   end Zone_Cost;

   function Apply_Command
     (State : in out City_State; Meta : in out World_Meta;
      Cmd : Tool_Command) return Integer_64
   is
      Limit : constant Natural := Natural'Min (Natural (Meta.Active_Map_Size), Max_Size);
      Preview : constant Boolean := (Cmd.Modifiers and Mod_Preview) /= 0;
      Ghost : constant Boolean := (Cmd.Modifiers and Mod_Ghost) /= 0;
      X0 : Integer := Integer (Cmd.Start_X);
      Y0 : Integer := Integer (Cmd.Start_Y);
      X1 : Integer := Integer (Cmd.End_X);
      Y1 : Integer := Integer (Cmd.End_Y);
      Is_Wildcard_Commit : constant Boolean :=
        Cmd.Cmd_Kind = 6 and then X0 = 0 and then X1 = 0 and then Y0 = 0 and then Y1 = 0;
      Total : Integer_64 := 0;
      Treasury : Integer_64;
      Failed : Boolean := False;
      Count : Natural := 0;
      Z : constant Byte_Val := Byte_Val (Cmd.Tool_Subtype and 16#FF#);
      Road : Byte_Val := 0;
      Line_Cost : Integer_64 := 0;
      Line_Building : Word_Val := 0;
      Horizontal : Boolean := True;
      Level : Byte_Val;

      function Authorized (X, Y : Integer) return Boolean is
      begin
         return X >= 0 and then Y >= 0 and then X < Limit and then Y < Limit
           and then SC3K.Cadastral.Has_Build_Authority
             (State, Cmd.Player_Slot, Tile_Coord (X), Tile_Coord (Y));
      end Authorized;

      procedure Dirty (X, Y : Tile_Coord) is
      begin
         SC3K.Cadastral.Mark_Chunk_Dirty
           (State, Chunk_Coord (Natural (Y) / Chunk_Size),
            Chunk_Coord (Natural (X) / Chunk_Size));
      end Dirty;

      function Eligible_Fill (X, Y : Integer) return Boolean is
         TX : Tile_Coord;
         TY : Tile_Coord;
      begin
         if not Authorized (X, Y) then return False; end if;
         TX := Tile_Coord (X); TY := Tile_Coord (Y);
         return (State.Utility_Mask (TY, TX) and 16#30#) = 0
           and then State.Road_Flags (TY, TX) = 0
           and then State.Building_ID (TY, TX) = 0
           and then State.Zone_Type (Tile_Coord (Y0), Tile_Coord (X0)) /= 4
           and then State.Zone_Type (TY, TX) =
             State.Zone_Type (Tile_Coord (Y0), Tile_Coord (X0));
      end Eligible_Fill;

      procedure Add_Fill (X, Y : Integer) is
      begin
         if Failed or else not Eligible_Fill (X, Y) then return; end if;
         for I in 1 .. Count loop
            if FF_X (I - 1) = Tile_Coord (X) and then FF_Y (I - 1) = Tile_Coord (Y) then return; end if;
         end loop;
         if Count = 4096 then Failed := True; return; end if;
         FF_X (Count) := Tile_Coord (X); FF_Y (Count) := Tile_Coord (Y);
         Visited (Count / 8) := Visited (Count / 8) or Byte_Val (2 ** (Count mod 8));
         Count := Count + 1;
      end Add_Fill;

      procedure Process (X, Y : Integer; Write : Boolean) is
         TX : constant Tile_Coord := Tile_Coord (X);
         TY : constant Tile_Coord := Tile_Coord (Y);
         Old_Road : constant Byte_Val := State.Road_Flags (TY, TX);
         Util : constant Byte_Val := State.Utility_Mask (TY, TX);
         Old_Z : constant Byte_Val := State.Zone_Type (TY, TX);
         B : constant Word_Val := State.Building_ID (TY, TX);
         G : constant Word_Val := State.Ghost_Blueprint (TY, TX);
         Charge : Integer_64 := 0;
         Change : Boolean := True;
         Tag : Word_Val := 0;
         Payload : Word_Val := 0;
         Neighbor_X, Neighbor_Y : Integer := -1;
      begin
         if not Authorized (X, Y) or else (Old_Road and 16#20#) /= 0 then
            Failed := True; return;
         end if;
         case Cmd.Cmd_Kind is
            when 1 =>
               Charge := Line_Cost;
               if Road /= 0 and then Old_Road /= 0 then
                  Charge := Integer_64'Max (0, Charge - Road_Cost (Old_Road));
               end if;
               if Road /= 0 and then Meta.Players (Player_ID (Cmd.Player_Slot)).Auto_Water_Pipes /= 0
                 and then (Util and 4) = 0 then Charge := Charge + 5; end if;
               if Cmd.Tool_Subtype = 1 then
                  for D in -1 .. 1 loop
                     if D /= 0 then
                        declare
                           NX : constant Integer := X + (if Horizontal then 0 else D);
                           NY : constant Integer := Y + (if Horizontal then D else 0);
                        begin
                           if Authorized (NX, NY) then
                              declare R : constant Byte_Val := State.Road_Flags (Tile_Coord (NY), Tile_Coord (NX));
                              begin
                                 if (R and 1) /= 0 and then (R and 6) = 0 then
                                    if (R and 16#20#) /= 0 then Failed := True; return; end if;
                                    Neighbor_X := NX; Neighbor_Y := NY; exit;
                                 end if;
                              end;
                           end if;
                        end;
                     end if;
                  end loop;
               end if;
            when 2 =>
               Change := (Util and 16#10#) = 0 and then Old_Road = 0;
               if Change then
                  if Old_Z = 0 then Charge := Zone_Cost (Z);
                  elsif Z > Old_Z and then Z /= 0 and then
                    (Natural (Z) - 1) / 3 = (Natural (Old_Z) - 1) / 3 then
                     Charge := Integer_64'Max (0, Zone_Cost (Z) - Zone_Cost (Old_Z));
                  else Change := False;
                  end if;
               end if;
            when 3 => Change := Old_Z /= Z; Charge := (if Change then 15 else 0);
            when 4 =>
               if (Util and 16#10#) /= 0 then Failed := True; return; end if;
               Charge := Building_Cost (Cmd.Tool_Subtype);
            when 6 =>
               Change := G /= 0;
               if Change then
                  Tag := G / 16#4000#; Payload := G and 16#3FFF#;
                  case Tag is
                     when 0 => Charge := Zone_Cost (Byte_Val (Payload and 16#FF#));
                     when 1 => Charge := Road_Cost (Byte_Val (Payload and 16#FF#));
                     when 2 =>
                        if (Payload and 1) /= 0 then Charge := Charge + 5; end if;
                        if (Payload and 4) /= 0 then Charge := Charge + 5; end if;
                        if (Payload and 8) /= 0 then Charge := Charge + 40; end if;
                        if (Payload and 16#20#) /= 0 then Charge := Charge + 20; end if;
                     when others =>
                        case Payload is
                           when 16#0022# => Charge := 50;
                           when 16#0036# => Charge := 60;
                           when 16#0024# => Charge := 80;
                           when 16#2BF0# => Charge := 100;
                           when others => Charge := Building_Cost (Payload);
                        end case;
                  end case;
               end if;
            when 7 =>
               Change := G /= 0 or else Old_Z /= 0 or else Old_Road /= 0 or else B /= 0 or else (Util and 16#2D#) /= 0;
               if Old_Z /= 0 or else Old_Road /= 0 or else B /= 0 or else (Util and 16#2D#) /= 0 then
                  if Meta.Ruleset /= 0
                    and then State.Built_Month_Stamp (TY, TX) = Meta.Current_Month_Index
                  then
                     Charge := -SC3K.History.Tile_Build_Cost (State, TX, TY);
                  else Charge := 10; end if;
               end if;
            when 8 => Charge := 15;
            when 9 => Change := State.District_ID (TY, TX) /= Z;
            when 10 => Change := Old_Road /= 0;
            when others => Failed := True; return;
         end case;
         if not Change then return; end if;
         if not Write then Total := Total + Charge; return; end if;
         SC3K.History.Record_Tile_Before (State, TX, TY);
         if Ghost and then Cmd.Cmd_Kind in 1 .. 4 then
            case Cmd.Cmd_Kind is
               when 1 =>
                  if Cmd.Tool_Subtype in 105 .. 108 then State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Building (Line_Building);
                  elsif Road /= 0 then State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Road (Road);
                  elsif Cmd.Tool_Subtype = 102 then State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Building (Line_Building);
                  else State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Util
                    ((if Cmd.Tool_Subtype = 101 or else Cmd.Tool_Subtype = 106 then 16#20# elsif Cmd.Tool_Subtype = 103 then 4 else 8)); end if;
               when 2 | 3 => State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Zone (Z);
               when others => State.Ghost_Blueprint (TY, TX) := SC3K.Blueprints.Encode_Ghost_Building (Cmd.Tool_Subtype);
            end case;
         else
            case Cmd.Cmd_Kind is
               when 1 =>
                  if B /= 0 and then Line_Building /= 0 then
                     SC3K.Civic.Unregister_Station (TX, TY);
                  end if;
                  if Road /= 0 then
                     State.Road_Flags (TY, TX) := Road; State.Building_ID (TY, TX) := Line_Building;
                     if Meta.Players (Player_ID (Cmd.Player_Slot)).Auto_Water_Pipes /= 0 then
                        State.Utility_Mask (TY, TX) := Util or 4;
                     end if;
                     if Neighbor_X >= 0 then
                        declare NX : constant Tile_Coord := Tile_Coord (Neighbor_X); NY : constant Tile_Coord := Tile_Coord (Neighbor_Y);
                        begin
                           SC3K.History.Record_Tile_Before (State, NX, NY);
                           if State.Building_ID (NY, NX) /= 0 then
                              SC3K.Civic.Unregister_Station (NX, NY);
                           end if;
                           State.Road_Flags (TY, TX) := 2; State.Building_ID (TY, TX) := 16#2BC4#;
                           State.Road_Flags (NY, NX) := 2; State.Building_ID (NY, NX) := 16#2BC4#;
                           State.Built_Month_Stamp (NY, NX) := Meta.Current_Month_Index; Dirty (NX, NY);
                        end;
                     end if;
                  elsif Cmd.Tool_Subtype = 101 or else Cmd.Tool_Subtype = 106 then State.Utility_Mask (TY, TX) := Util or 16#20#; State.Building_ID (TY, TX) := Line_Building;
                  elsif Cmd.Tool_Subtype = 102 then State.Building_ID (TY, TX) := Line_Building;
                  elsif Cmd.Tool_Subtype = 103 then State.Utility_Mask (TY, TX) := Util or 4;
                  else State.Utility_Mask (TY, TX) := Util or 8; end if;
               when 2 | 3 => State.Zone_Type (TY, TX) := Z;
               when 4 =>
                  if B /= 0 then SC3K.Civic.Unregister_Station (TX, TY); end if;
                  State.Building_ID (TY, TX) := Cmd.Tool_Subtype;
                  State.Utility_Mask (TY, TX) := (Util and 16#3F#) or Byte_Val (((Natural (Cmd.Modifiers) / 16) mod 4) * 64);
                  SC3K.Civic.Register_Station (TX, TY, Cmd.Player_Slot, Cmd.Tool_Subtype);
               when 6 =>
                  if B /= 0 and then Tag in 1 | 3 then
                     SC3K.Civic.Unregister_Station (TX, TY);
                  end if;
                  case Tag is
                     when 0 => State.Zone_Type (TY, TX) := Byte_Val (Payload and 16#FF#);
                     when 1 =>
                        State.Road_Flags (TY, TX) := Byte_Val (Payload and 16#DF#);
                        State.Building_ID (TY, TX) := (if (Payload and 4) /= 0 then 16#3ACB# elsif (Payload and 2) /= 0 then 16#2BC4# else 16#001D#);
                     when 2 => State.Utility_Mask (TY, TX) := Util or Byte_Val (Payload and 16#2D#);
                     when others => State.Building_ID (TY, TX) := Payload;
                        if Payload = 16#0022# or else Payload = 16#0024# then
                           State.Road_Flags (TY, TX) := 1;
                        elsif Payload = 16#2BF0# then
                           State.Road_Flags (TY, TX) := 5;
                        elsif Payload = 16#0036# then
                           State.Utility_Mask (TY, TX) := Util or 16#20#;
                        else
                           SC3K.Civic.Register_Station (TX, TY, Cmd.Player_Slot, Payload);
                        end if;
                  end case;
                  State.Ghost_Blueprint (TY, TX) := 0;
               when 7 => State.Zone_Type (TY, TX) := 0; State.Road_Flags (TY, TX) := 0;
                  State.Building_ID (TY, TX) := 0; State.Utility_Mask (TY, TX) := Util and 16#10#;
                  State.Ghost_Blueprint (TY, TX) := 0; State.Wealth_Tier (TY, TX) := 0;
                  State.Built_Month_Stamp (TY, TX) := 0;
                  SC3K.Civic.Unregister_Station (TX, TY);
               when 8 =>
                  case Cmd.Tool_Subtype is
                     when 0 | 1 | 2 =>
                        declare
                           NH : constant Byte_Val :=
                             (if Cmd.Tool_Subtype = 0 then
                                 Byte_Val (Integer'Max (4, Integer'Min (250, Integer (State.Terrain_Height (TY, TX)) + 2)))
                              elsif Cmd.Tool_Subtype = 1 then
                                 Byte_Val (Integer'Max (4, Integer'Min (250, Integer (State.Terrain_Height (TY, TX)) - 2)))
                              else Level);
                        begin
                           State.Terrain_Height (TY, TX) := NH;
                           State.Utility_Mask (TY, TX) :=
                             (if NH >= 30 then Util and not 16#10# else Util or 16#10#);
                        end;
                     when 3 => State.Terrain_Height (TY, TX) := 24; State.Utility_Mask (TY, TX) := Util or 16#10#;
                     when others =>
                        if B /= 0 then SC3K.Civic.Unregister_Station (TX, TY); end if;
                        State.Building_ID (TY, TX) := 16#0006#;
                  end case;
               when 9 => State.District_ID (TY, TX) := Z;
               when 10 =>
                  State.Road_Flags (TY, TX) := (Old_Road and 16#3F#) or
                    (if Cmd.Tool_Subtype = 1 then 64 elsif Cmd.Tool_Subtype = 2 then 128 else Byte_Val (Cmd.Tool_Subtype and 16#C0#));
               when others => null;
            end case;
            if Cmd.Cmd_Kind in 1 .. 4 or else Cmd.Cmd_Kind = 6 or else (Cmd.Cmd_Kind = 8 and then Cmd.Tool_Subtype = 4) then
               State.Built_Month_Stamp (TY, TX) := Meta.Current_Month_Index;
            end if;
         end if;
         Dirty (TX, TY);
      end Process;

      procedure Traverse (Write : Boolean) is
         X, Y, DX, DY, SX, SY, Err, E2 : Integer;
      begin
         case Cmd.Cmd_Kind is
            when 1 =>
               X := X0; Y := Y0; DX := abs (X1 - X0); DY := -abs (Y1 - Y0);
               SX := (if X0 < X1 then 1 else -1); SY := (if Y0 < Y1 then 1 else -1);
               Err := DX + DY;
               loop
                  Process (X, Y, Write); exit when Failed or else (X = X1 and Y = Y1);
                  E2 := 2 * Err;
                  if E2 >= DY then Err := Err + DY; X := X + SX; end if;
                  if E2 <= DX then Err := Err + DX; Y := Y + SY; end if;
               end loop;
            when 3 =>
               if Count > 0 then
                  for I in 0 .. Count - 1 loop
                     Process (Integer (FF_X (I)), Integer (FF_Y (I)), Write);
                     exit when Failed;
                  end loop;
               end if;
            when 4 => Process (X0, Y0, Write);
            when others =>
               for YY in Integer'Min (Y0, Y1) .. Integer'Max (Y0, Y1) loop
                  for XX in Integer'Min (X0, X1) .. Integer'Max (X0, X1) loop
                     if Cmd.Cmd_Kind /= 6 then
                        Process (XX, YY, Write);
                     elsif Authorized (XX, YY) then
                        if State.Ghost_Blueprint (Tile_Coord (YY), Tile_Coord (XX)) /= 0 then
                           Process (XX, YY, Write);
                        end if;
                     elsif not Is_Wildcard_Commit then
                        Failed := True;
                     end if;
                     exit when Failed;
                  end loop;
                  exit when Failed;
               end loop;
         end case;
      end Traverse;
      Cost_Out : Integer_64;
   begin
      if Cmd.Player_Slot >= Byte_Val (Max_Players) then return -1; end if;
      if Meta.Players (Player_ID (Cmd.Player_Slot)).Active_Flag = 0 then return -1; end if;
      if X0 >= Limit or else X1 >= Limit or else Y0 >= Limit or else Y1 >= Limit then return -1; end if;
      case Cmd.Cmd_Kind is
         when 0 | 12 => return 0;
         when 11 =>
            if SC3K.History.Undo_Last (State, Meta, Cmd.Player_Slot) then return 0; else return -1; end if;
         when 5 =>
            if SC3K.Blueprints.Stamp_Blueprint (State, Meta, Cmd, Cost_Out) then return Cost_Out; else return -1; end if;
         when 1 .. 4 | 6 .. 10 => null;
         when others => return -1;
      end case;
      Treasury := Meta.Players (Player_ID (Cmd.Player_Slot)).Treasury_Simoleons;
      Level := Byte_Val (Integer'Max (4, Integer'Min (250, Integer (State.Terrain_Height (Tile_Coord (Y0), Tile_Coord (X0))))));
      if Cmd.Cmd_Kind = 1 then
         case Cmd.Tool_Subtype is
            when 0 | 1 => Road := 1; Line_Building := 16#001D#; Line_Cost := 10;
            when 2 => Road := 2; Line_Building := 16#2BC4#; Line_Cost := 25;
            when 4 => Road := 4; Line_Building := 16#3ACB#; Line_Cost := 60;
            when 8 | 16 =>
               Road := 1 or Byte_Val (Cmd.Tool_Subtype);
               if (Cmd.Modifiers and Mod_Reverse) /= 0 then Road := (if Cmd.Tool_Subtype = 8 then 17 else 9); end if;
               Line_Building := 16#001D#; Line_Cost := 15;
            when 101 => Line_Building := 16#002C#; Line_Cost := 20;
            when 102 => Line_Building := 16#000E#; Line_Cost := 5;
            when 103 => Line_Cost := 5;
            when 104 => Line_Cost := 40;
            when 105 => Road := 1; Line_Building := 16#0022#; Line_Cost := 50;
            when 106 => Line_Building := 16#0036#; Line_Cost := 60;
            when 107 => Road := 1; Line_Building := 16#0024#; Line_Cost := 80;
            when 108 => Road := 5; Line_Building := 16#2BF0#; Line_Cost := 100;
            when others => return -1;
         end case;
         if (Cmd.Modifiers and Mod_Snap) /= 0 then
            declare DX : constant Integer := X1 - X0; DY : constant Integer := Y1 - Y0;
               AX : constant Integer := abs DX; AY : constant Integer := abs DY;
            begin
               if 2 * AY < AX then Y1 := Y0;
               elsif 2 * AX < AY then X1 := X0;
               else
                  declare D : constant Integer := Integer'Min (AX, AY);
                  begin X1 := X0 + (if DX < 0 then -D else D); Y1 := Y0 + (if DY < 0 then -D else D); end;
               end if;
            end;
         end if;
         Horizontal := abs (X1 - X0) >= abs (Y1 - Y0);
      elsif Cmd.Cmd_Kind = 8 and then Cmd.Tool_Subtype > 4 then return -1;
      elsif Cmd.Cmd_Kind = 9 and then Natural (Z) >= Max_Districts then return -1;
      elsif Cmd.Cmd_Kind = 10 and then Cmd.Tool_Subtype /= 0 and then Cmd.Tool_Subtype /= 1
        and then Cmd.Tool_Subtype /= 2 and then Cmd.Tool_Subtype /= 64 and then Cmd.Tool_Subtype /= 128 then return -1;
      elsif Is_Wildcard_Commit then
         X1 := Limit - 1; Y1 := Limit - 1;
      end if;
      if Cmd.Cmd_Kind = 3 then
         if not Authorized (X0, Y0) or else
           (State.Road_Flags (Tile_Coord (Y0), Tile_Coord (X0)) and 16#20#) /= 0
         then return -1; end if;
         Visited := (others => 0);
         Add_Fill (X0, Y0);
         declare I : Natural := 0;
         begin
            while I < Count and then not Failed loop
               declare X : constant Integer := Integer (FF_X (I)); Y : constant Integer := Integer (FF_Y (I));
               begin Add_Fill (X - 1, Y); Add_Fill (X + 1, Y); Add_Fill (X, Y - 1); Add_Fill (X, Y + 1); end;
               I := I + 1;
            end loop;
         end;
         if Failed then return -1; end if;
      end if;
      Traverse (False);
      if Failed then return -1; end if;
      if Ghost and then Cmd.Cmd_Kind in 1 .. 4 then Total := 0; end if;
      if Total > 0 and then Treasury < Total then return -1; end if;
      if Total < 0 and then Treasury > Integer_64'Last + Total then return -1; end if;
      if Preview then return (if Cmd.Cmd_Kind = 7 then Integer_64'Max (0, Total) else Total); end if;
      SC3K.History.Begin_Step (State, Meta, Cmd.Player_Slot);
      Traverse (True);
      Meta.Players (Player_ID (Cmd.Player_Slot)).Treasury_Simoleons := Treasury - Total;
      if Cmd.Cmd_Kind = 9 then Meta.Districts (Natural (Z)).Owner_Player := Cmd.Player_Slot; end if;
      if Cmd.Cmd_Kind in 1 .. 4 or else Cmd.Cmd_Kind in 6 .. 7 then
         Meta.Network_Graph_Dirty := 1;
      end if;
      SC3K.History.Commit_Step (-Total);
      return (if Cmd.Cmd_Kind = 7 then Integer_64'Max (0, Total) else Total);
   end Apply_Command;
end SC3K.Commands;
