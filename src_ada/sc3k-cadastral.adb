with Interfaces; use Interfaces;
with SC3K.PRNG;
with SC3K.Simulation;

package body SC3K.Cadastral is
   Water : constant Byte_Val := 16#10#;
   Trunk : constant Byte_Val := 16#20#;

   function Clamp (N, Lo, Hi : Integer) return Integer is
     (Integer'Max (Lo, Integer'Min (Hi, N)));

   procedure Default_Taxes (T : in out Tax_Matrix) is
   begin
      T.Res_Low := 7; T.Res_Med := 7; T.Res_High := 7;
      T.Com_Svc_Low := 7; T.Com_Svc_High := 7;
      T.Com_Off_Med := 7; T.Com_Off_High := 7;
      T.Ind_Agri := 7; T.Ind_Dirty := 7; T.Ind_Mfg := 7; T.Ind_HT := 7;
   end Default_Taxes;

   function Has_Build_Authority
     (State : City_State; Player_Slot : Byte_Val; X, Y : Tile_Coord)
      return Boolean is
      CY : constant Chunk_Coord := Chunk_Coord (Integer (Y) / Chunk_Size);
      CX : constant Chunk_Coord := Chunk_Coord (Integer (X) / Chunk_Size);
   begin
      return Player_Slot < Max_Players
        and then State.Cadastral_Status (CY, CX) = Owned_Active
        and then State.Cadastral_Owner (CY, CX) = Player_Slot;
   end Has_Build_Authority;

   procedure Mark_Chunk_Dirty (State : in out City_State; CY, CX : Chunk_Coord) is
      Bit : constant Integer := Integer (CY) * Grid_Chunks + Integer (CX);
   begin
      State.Chunk_Dirty_Bits (Bit / 64) :=
        State.Chunk_Dirty_Bits (Bit / 64) or Shift_Left (Unsigned_64'(1), Bit mod 64);
   end Mark_Chunk_Dirty;

   procedure Refresh_Halo_Rings (State : in out City_State) is
      Found : Boolean;
   begin
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            if State.Cadastral_Status (Y, X) /= Owned_Active then
               Found := False;
               for DY in -1 .. 1 loop
                  for DX in -1 .. 1 loop
                     if Integer (Y) + DY in 0 .. Grid_Chunks - 1
                       and then Integer (X) + DX in 0 .. Grid_Chunks - 1
                       and then State.Cadastral_Status
                         (Chunk_Coord (Integer (Y) + DY),
                          Chunk_Coord (Integer (X) + DX)) = Owned_Active
                     then
                        Found := True;
                     end if;
                  end loop;
               end loop;
               if Found then
                  State.Cadastral_Status (Y, X) := Halo_Passive;
               else
                  State.Cadastral_Status (Y, X) := Dormant;
               end if;
            end if;
         end loop;
      end loop;
   end Refresh_Halo_Rings;

   -- Smoothstep interpolation has zero slope at each lattice boundary.
   function Blend (A, B, Offset : Integer) return Integer is
      T : constant Integer := Offset;
      W : constant Integer := T * T * (384 - 2 * T);
   begin
      return (A * (2_097_152 - W) + B * W) / 2_097_152;
   end Blend;

   type Heights is array (0 .. 8, 0 .. 8) of Integer;
   procedure Make_Heights (Seed : Unsigned_64; H : out Heights) is
      R : SC3K.PRNG.PRNG_State := SC3K.PRNG.Seed_Sector (Seed, 0, 0);
      V : Unsigned_32;
   begin
      for Y in H'Range (1) loop
         for X in H'Range (2) loop
            SC3K.PRNG.Next_Range (R, 45, V);
            H (Y, X) := 45 + Integer (V);
         end loop;
      end loop;
   end Make_Heights;

   function Hill (H : Heights; Y, X : Integer) return Integer is
      CY : constant Integer := Y / 128;
      CX : constant Integer := X / 128;
      A : constant Integer := Blend (H (CY, CX), H (CY, CX + 1), X mod 128);
      B : constant Integer := Blend (H (CY + 1, CX), H (CY + 1, CX + 1), X mod 128);
   begin
      return Blend (A, B, Y mod 128);
   end Hill;

   procedure Generate_Initial_Canvas
     (State : in out City_State; Meta : in out World_Meta;
      Seed : Unsigned_64; Start_Span : Byte_Val := 2) is
      H : Heights;
      Height, River, Span : Integer;
   begin
      Make_Heights (Seed, H);
      Meta.Global_Seed := Seed;
      Meta.Active_Map_Size := Max_Size;
      Meta.Network_Graph_Dirty := 1;
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            State.Cadastral_Status (CY, CX) := Dormant;
            State.Cadastral_Owner (CY, CX) := Owner_Unclaimed;
         end loop;
      end loop;
      for Y in Tile_Coord loop
         for X in Tile_Coord loop
            -- The channel meanders with the same smooth lattice interpolation.
            River := 240 + (Hill (H, Integer (Y), 0) - 67) * 4;
            Height := Hill (H, Integer (Y), Integer (X));
            if abs (Integer (X) - River) < 40 then
               Height := Integer'Min (Height, 24 + abs (Integer (X) - River) / 3);
            end if;
            State.Terrain_Height (Y, X) := Byte_Val (Height);
            State.Utility_Mask (Y, X) := State.Utility_Mask (Y, X) and not Water;
            if Height < 32 then
               State.Utility_Mask (Y, X) := State.Utility_Mask (Y, X) or Water;
            end if;
            State.Land_Value (Y, X) := Byte_Val (Clamp (Height + 20, 0, 255));
            if (Integer (Y) = 480 or else Integer (X) = 480)
              and then (Integer (Y) mod 64 < 24 or else Integer (X) mod 64 < 24)
            then
               State.Road_Flags (Y, X) := State.Road_Flags (Y, X) or Trunk or 16#04#;
            end if;
         end loop;
      end loop;
      Span := Clamp (Integer (Start_Span), 1, 2);
      for Y in 7 .. 7 + Span - 1 loop
         for X in 7 .. 7 + Span - 1 loop
            State.Cadastral_Status (Chunk_Coord (Y), Chunk_Coord (X)) := Owned_Active;
            State.Cadastral_Owner (Chunk_Coord (Y), Chunk_Coord (X)) := 0;
            Mark_Chunk_Dirty (State, Chunk_Coord (Y), Chunk_Coord (X));
         end loop;
      end loop;
      Meta.Players (0).Active_Flag := 1;
      if Meta.Players (0).Treasury_Simoleons = 0 then
         Meta.Players (0).Treasury_Simoleons := 20_000;
      end if;
      Default_Taxes (Meta.Players (0).Taxes);
      Meta.Active_Player_Count := 1;
      Refresh_Halo_Rings (State);
   end Generate_Initial_Canvas;

   procedure Embed_Classic_To_1024
     (State : in out City_State; Meta : in out World_Meta; Orig_Size : Word_Val) is
      N : constant Integer := Integer (Orig_Size);
      Offset : Integer;
      SY, SX, D, Base, Target, Ht : Integer;
      Min_Shore_Dry : Integer := 255;
      Max_Wet : Integer := 0;
      Sea_Level : Integer;
      Has_Water : Boolean := False;
      H : Heights;
   begin
      if N < 1 or else N > Max_Size then
         return;
      end if;
      for Y in 0 .. N - 1 loop
         for X in 0 .. N - 1 loop
            if (State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X)) and Water) /= 0 then
               Has_Water := True;
               Max_Wet := Integer'Max
                 (Max_Wet, Integer (State.Terrain_Height (Tile_Coord (Y), Tile_Coord (X))));
               for DY in -1 .. 1 loop
                  for DX in -1 .. 1 loop
                     if abs DY + abs DX = 1
                       and then Y + DY in 0 .. N - 1
                       and then X + DX in 0 .. N - 1
                       and then (State.Utility_Mask
                         (Tile_Coord (Y + DY), Tile_Coord (X + DX)) and Water) = 0
                     then
                        Min_Shore_Dry := Integer'Min
                          (Min_Shore_Dry, Integer (State.Terrain_Height
                             (Tile_Coord (Y + DY), Tile_Coord (X + DX))));
                     end if;
                  end loop;
               end loop;
            end if;
         end loop;
      end loop;
      if Has_Water then
         Sea_Level := (if Min_Shore_Dry < 255 then Min_Shore_Dry
                       else Integer'Min (Max_Wet + 1, 250));
      else
         Sea_Level := 30;
      end if;
      Offset := (Max_Size - N) / 2;
      -- Reverse traversal protects every source cell before it is overwritten.
      for Y in reverse 0 .. Max_Size - 1 loop
         for X in reverse 0 .. Max_Size - 1 loop
            if Y >= Offset and then Y < Offset + N
              and then X >= Offset and then X < Offset + N
            then
               declare
                  DY : constant Tile_Coord := Tile_Coord (Y);
                  DX : constant Tile_Coord := Tile_Coord (X);
                  OY : constant Tile_Coord := Tile_Coord (Y - Offset);
                  OX : constant Tile_Coord := Tile_Coord (X - Offset);
               begin
                  State.Terrain_Height (DY, DX) := State.Terrain_Height (OY, OX);
                  State.Zone_Type (DY, DX) := State.Zone_Type (OY, OX);
                  State.Wealth_Tier (DY, DX) := State.Wealth_Tier (OY, OX);
                  State.Road_Flags (DY, DX) := State.Road_Flags (OY, OX);
                  State.Utility_Mask (DY, DX) := State.Utility_Mask (OY, OX);
                  State.Pollution (DY, DX) := State.Pollution (OY, OX);
                  State.Crime (DY, DX) := State.Crime (OY, OX);
                  State.Fire_Risk (DY, DX) := State.Fire_Risk (OY, OX);
                  State.Traffic (DY, DX) := State.Traffic (OY, OX);
                  State.Land_Value (DY, DX) := State.Land_Value (OY, OX);
                  State.District_ID (DY, DX) := State.District_ID (OY, OX);
                  State.Service_Reach (DY, DX) := State.Service_Reach (OY, OX);
                  State.Building_ID (DY, DX) := State.Building_ID (OY, OX);
                  State.Ghost_Blueprint (DY, DX) := State.Ghost_Blueprint (OY, OX);
                  State.Built_Month_Stamp (DY, DX) := State.Built_Month_Stamp (OY, OX);
               end;
            end if;
         end loop;
      end loop;
      Make_Heights (Meta.Global_Seed, H);
      for Y in 0 .. Max_Size - 1 loop
         for X in 0 .. Max_Size - 1 loop
            if Y < Offset or else Y >= Offset + N or else X < Offset or else X >= Offset + N then
               SY := Clamp (Y, Offset, Offset + N - 1);
               SX := Clamp (X, Offset, Offset + N - 1);
               D := Integer'Max (abs (Y - SY), abs (X - SX));
               Base := Integer (State.Terrain_Height (Tile_Coord (SY), Tile_Coord (SX)));
               Target := Hill (H, Y, X);
               -- Preserve water outlets, gradually blending toward the hills.
               if (State.Utility_Mask (Tile_Coord (SY), Tile_Coord (SX)) and Water) /= 0 then
                  Target := Integer'Max (0, Integer'Min (Target, Sea_Level - 3));
                  Base := Integer'Max (0, Integer'Min (Base, Sea_Level - 1));
               else
                  Target := Integer'Max (Target, Integer'Min (Sea_Level + 2, 255));
               end if;
               Ht := Blend (Base, Target, Integer'Min (D, 128));
               State.Terrain_Height (Tile_Coord (Y), Tile_Coord (X)) := Byte_Val (Ht);
               State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X)) := 0;
               if Ht < Sea_Level then
                  State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X)) := Water;
               end if;
               State.Land_Value (Tile_Coord (Y), Tile_Coord (X)) := Byte_Val (Clamp (Ht + 20, 0, 255));
               State.Building_ID (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Zone_Type (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Wealth_Tier (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Ghost_Blueprint (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Built_Month_Stamp (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.District_ID (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Pollution (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Crime (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Fire_Risk (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Traffic (Tile_Coord (Y), Tile_Coord (X)) := 0;
               State.Service_Reach (Tile_Coord (Y), Tile_Coord (X)) := 0;
            elsif (Y = Offset or else Y = Offset + N - 1 or else X = Offset or else X = Offset + N - 1)
              and then ((State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) and 16#07#) /= 0
                        or else (State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X)) and 16#20#) /= 0)
            then
               State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) := State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) or Trunk;
            end if;
         end loop;
      end loop;
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            if Integer (Y) >= Offset / 64 and then Integer (Y) <= (Offset + N - 1) / 64
              and then Integer (X) >= Offset / 64 and then Integer (X) <= (Offset + N - 1) / 64
            then
               State.Cadastral_Status (Y, X) := Owned_Active;
               State.Cadastral_Owner (Y, X) := 0;
               Mark_Chunk_Dirty (State, Y, X);
            else
               State.Cadastral_Status (Y, X) := Dormant;
               State.Cadastral_Owner (Y, X) := Owner_Unclaimed;
            end if;
         end loop;
      end loop;
      Meta.Active_Map_Size := Max_Size;
      Meta.Network_Graph_Dirty := 1;
      Refresh_Halo_Rings (State);
   end Embed_Classic_To_1024;

   procedure Embed_Classic_To_1024_C
     (State : access City_State; Meta : access World_Meta; Orig_Size : Word_Val) is
   begin
      Embed_Classic_To_1024 (State.all, Meta.all, Orig_Size);
   end Embed_Classic_To_1024_C;

   function Owned (State : City_State; Player : Byte_Val; Y, X : Integer)
      return Boolean is
   begin
      return Y in 0 .. Grid_Chunks - 1 and then X in 0 .. Grid_Chunks - 1
        and then State.Cadastral_Status (Chunk_Coord (Y), Chunk_Coord (X)) = Owned_Active
        and then State.Cadastral_Owner (Chunk_Coord (Y), Chunk_Coord (X)) = Player;
   end Owned;

   function Adjacent (State : City_State; Player : Byte_Val; Y, X : Integer)
      return Boolean is
     (Owned (State, Player, Y - 1, X) or else Owned (State, Player, Y + 1, X)
      or else Owned (State, Player, Y, X - 1) or else Owned (State, Player, Y, X + 1));

   function Quote_Price
     (State : City_State; Player_Slot, CY, CX : Byte_Val) return Integer_64 is
      Price : Integer_64 := 0;
      Sum : Integer_64 := 0;
      Has_Any : Boolean := False;
      Y0 : constant Integer := Integer (CY) * Chunk_Size;
      X0 : constant Integer := Integer (CX) * Chunk_Size;
      YN, XN, Ht : Integer;
      Wet, Shore, Flat : Boolean;
   begin
      if Player_Slot >= Max_Players or else CY >= Grid_Chunks or else CX >= Grid_Chunks
        or else State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) = Owned_Active
      then
         return -1;
      end if;
      for Y in Y0 .. Y0 + Chunk_Size - 1 loop
         for X in X0 .. X0 + Chunk_Size - 1 loop
            Ht := Integer (State.Terrain_Height (Tile_Coord (Y), Tile_Coord (X)));
            Wet := (State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X)) and Water) /= 0;
            Shore := Wet;
            Flat := True;
            for Direction in 0 .. 3 loop
               YN := Y; XN := X;
               case Direction is
                  when 0 => YN := Y - 1;
                  when 1 => XN := X + 1;
                  when 2 => YN := Y + 1;
                  when others => XN := X - 1;
               end case;
               if YN in 0 .. Max_Size - 1 and then XN in 0 .. Max_Size - 1 then
                  if (State.Utility_Mask (Tile_Coord (YN), Tile_Coord (XN)) and Water) /= 0 then
                     Shore := True;
                  end if;
                  if abs (Ht - Integer (State.Terrain_Height (Tile_Coord (YN), Tile_Coord (XN)))) > 1 then
                     Flat := False;
                  end if;
               end if;
            end loop;
            if not Wet and then Flat and then State.Building_ID (Tile_Coord (Y), Tile_Coord (X)) = 0 then
               Price := Price + 1;
            end if;
            if Shore then
               Price := Price + 4;
            end if;
            if (State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) and Trunk) /= 0 then
               Price := Price + 150;
            end if;
            Sum := Sum + Integer_64 (State.Land_Value (Tile_Coord (Y), Tile_Coord (X)));
         end loop;
      end loop;
      Price := Integer_64'Max (2_500, Price + (Sum * 20) / 4096);
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            if Owned (State, Player_Slot, Integer (Y), Integer (X)) then
               Has_Any := True;
            end if;
         end loop;
      end loop;
      if Has_Any and then not Adjacent (State, Player_Slot, Integer (CY), Integer (CX)) then
         Price := Price * 2;
      end if;
      return Price;
   end Quote_Price;

   function Purchase
     (State : in out City_State; Meta : in out World_Meta;
      Player_Slot, CY, CX : Byte_Val) return Boolean is
      Price : constant Integer_64 := Quote_Price (State, Player_Slot, CY, CX);
   begin
      if Price < 0 then
         return False;
      end if;
      if Meta.Players (Player_ID (Player_Slot)).Active_Flag = 0
        or else Meta.Players (Player_ID (Player_Slot)).Treasury_Simoleons < Price
      then
         return False;
      end if;
      Meta.Players (Player_ID (Player_Slot)).Treasury_Simoleons :=
        Meta.Players (Player_ID (Player_Slot)).Treasury_Simoleons - Price;
      State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) := Owned_Active;
      State.Cadastral_Owner (Chunk_Coord (CY), Chunk_Coord (CX)) := Player_Slot;
      Mark_Chunk_Dirty (State, Chunk_Coord (CY), Chunk_Coord (CX));
      Meta.Network_Graph_Dirty := 1;
      Refresh_Halo_Rings (State);
      return True;
   end Purchase;

   function Attach_Player
     (State : in out City_State; Meta : in out World_Meta;
      Req : Player_Attach_Req) return Boolean is
      Joining : constant Byte_Val := Req.Joining_Player_Slot;
      Target : constant Byte_Val := Req.Target_Neighbor_Slot;
      Span : constant Integer := Integer (Req.Initial_Span_Chunks);
      Min_Y, Min_X : Integer := Grid_Chunks;
      Max_Y, Max_X : Integer := -1;
      AY, AX : Integer := -1;
      Found : Boolean := False;

      function Valid (Y, X : Integer) return Boolean is
         Touches : Boolean := False;
      begin
         if Y < 0 or else X < 0 or else Y + Span > Grid_Chunks or else X + Span > Grid_Chunks then
            return False;
         end if;
         for DY in 0 .. Span - 1 loop
            for DX in 0 .. Span - 1 loop
               if State.Cadastral_Status (Chunk_Coord (Y + DY), Chunk_Coord (X + DX)) = Owned_Active then
                  return False;
               end if;
               if Adjacent (State, Target, Y + DY, X + DX) then
                  Touches := True;
               end if;
            end loop;
         end loop;
         return Touches;
      end Valid;
   begin
      if Joining >= Max_Players or else Target >= Max_Players
        or else Span not in 1 .. 2 or else Req.Attach_Direction > 4
      then
         return False;
      end if;
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            if Owned (State, Joining, Integer (Y), Integer (X)) then
               return False;
            end if;
            if Owned (State, Target, Integer (Y), Integer (X)) then
               Min_Y := Integer'Min (Min_Y, Integer (Y));
               Max_Y := Integer'Max (Max_Y, Integer (Y));
               Min_X := Integer'Min (Min_X, Integer (X));
               Max_X := Integer'Max (Max_X, Integer (X));
            end if;
         end loop;
      end loop;
      if Max_Y < 0 then
         return False;
      end if;
      if Req.Attach_Direction = 4 then
         AY := Integer (Req.Anchor_Chunk_Y);
         AX := Integer (Req.Anchor_Chunk_X);
         Found := Valid (AY, AX);
      else
         for I in 0 .. Grid_Chunks - 1 loop
            case Req.Attach_Direction is
               when 0 => AY := Min_Y - Span; AX := I;
               when 1 => AY := I; AX := Max_X + 1;
               when 2 => AY := Max_Y + 1; AX := I;
               when others => AY := I; AX := Min_X - Span;
            end case;
            if Valid (AY, AX) then
               Found := True;
               exit;
            end if;
         end loop;
      end if;
      if not Found then
         return False;
      end if;
      for DY in 0 .. Span - 1 loop
         for DX in 0 .. Span - 1 loop
            State.Cadastral_Status (Chunk_Coord (AY + DY), Chunk_Coord (AX + DX)) := Owned_Active;
            State.Cadastral_Owner (Chunk_Coord (AY + DY), Chunk_Coord (AX + DX)) := Joining;
            Mark_Chunk_Dirty (State, Chunk_Coord (AY + DY), Chunk_Coord (AX + DX));
         end loop;
      end loop;
      SC3K.Simulation.Settle_Classic_YTD (Meta);
      SC3K.Simulation.Reset_Classic_Budget (Meta);
      Meta.Players (Player_ID (Joining)).Active_Flag := 1;
      Meta.Active_Player_Count := 0;
      for P in Player_ID loop
         if Meta.Players (P).Active_Flag /= 0 then
            Meta.Active_Player_Count := Meta.Active_Player_Count + 1;
         end if;
      end loop;
      Meta.Players (Player_ID (Joining)).Treasury_Simoleons := 20_000;
      Default_Taxes (Meta.Players (Player_ID (Joining)).Taxes);
      Meta.Network_Graph_Dirty := 1;
      Refresh_Halo_Rings (State);
      return True;
   end Attach_Player;
end SC3K.Cadastral;
