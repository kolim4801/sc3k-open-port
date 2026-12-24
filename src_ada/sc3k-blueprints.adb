with Interfaces; use Interfaces;
with SC3K.Types; use SC3K.Types;
with System;
with System.Address_To_Access_Conversions;
with System.Storage_Elements; use System.Storage_Elements;
with SC3K.Cadastral;
with SC3K.Civic;
with SC3K.History;

package body SC3K.Blueprints is
   subtype Dim_Index is Natural range 0 .. Max_Dim - 1;
   subtype Slot_Index is Natural range 0 .. Max_Blueprints - 1;
   type Byte_Tiles is array (Dim_Index, Dim_Index) of Byte_Val;
   type Word_Tiles is array (Dim_Index, Dim_Index) of Word_Val;
   type Blueprint is record
      W, H : Natural range 0 .. Max_Dim := 0;
      Zones, Roads, Utils : Byte_Tiles := (others => (others => 0));
      Buildings : Word_Tiles := (others => (others => 0));
   end record;
   type Store_Type is array (Slot_Index) of Blueprint;
   Store : Store_Type;
   Defaults_Ready : Boolean := False;

   function Encode_Ghost_Zone (Zone : Byte_Val) return Word_Val is
     (Word_Val (Zone) and 16#3FFF#);
   function Encode_Ghost_Road (Road : Byte_Val) return Word_Val is
     (16#4000# or Word_Val (Road));
   function Encode_Ghost_Util (Util : Byte_Val) return Word_Val is
     (16#8000# or Word_Val (Util and 16#2D#));
   function Encode_Ghost_Building (Building : Word_Val) return Word_Val is
     (16#C000# or (Building and 16#3FFF#));

   procedure Ensure_Defaults is
   begin
      if Defaults_Ready then
         return;
      end if;
      Defaults_Ready := True;
      for S in 0 .. 2 loop
         Store (S).W := 4;
         Store (S).H := 4;
         for Y in 0 .. 3 loop
            for X in 0 .. 3 loop
               if S = 1 then
                  if X = 1 or else X = 2 or else Y = 1 or else Y = 2 then
                     Store (S).Roads (Y, X) := 2;
                  else
                     Store (S).Buildings (Y, X) := 16#000D#;
                  end if;
               elsif X = 0 or else X = 3 or else Y = 0 or else Y = 3 then
                  Store (S).Roads (Y, X) := 1;
                  Store (S).Buildings (Y, X) := 16#001D#;
               elsif S = 0 then
                  Store (S).Zones (Y, X) := 1;
               else
                  Store (S).Zones (Y, X) := 4;
               end if;
            end loop;
         end loop;
      end loop;
   end Ensure_Defaults;

   package Byte_Pointers is new System.Address_To_Access_Conversions (Byte_Val);
   package Word_Pointers is new System.Address_To_Access_Conversions (Word_Val);

   procedure Register_Blueprint_C
     (Slot : Byte_Val; W, H : Word_Val;
      Zones, Roads, Utils : access constant Byte_Val;
      Buildings : access constant Word_Val) is
      Width  : constant Natural := Natural'Min (Natural (W), Max_Dim);
      Height : constant Natural := Natural'Min (Natural (H), Max_Dim);
   begin
      Ensure_Defaults;
      if Slot = 0 or else Natural (Slot) > Max_Blueprints then
         return;
      end if;
      declare
         B : Blueprint renames Store (Natural (Slot) - 1);
      begin
         B := (others => <>);
         B.W := Width;
         B.H := Height;
         if Width = 0 or else Height = 0 then
            return;
         end if;
         for Y in 0 .. Height - 1 loop
            for X in 0 .. Width - 1 loop
               declare
                  Offset : constant Storage_Offset := Storage_Offset (Y * Natural (W) + X);
               begin
                  if Zones /= null then
                     B.Zones (Y, X) := Byte_Pointers.To_Pointer (Zones.all'Address + Offset).all;
                  end if;
                  if Roads /= null then
                     B.Roads (Y, X) := Byte_Pointers.To_Pointer (Roads.all'Address + Offset).all;
                  end if;
                  if Utils /= null then
                     B.Utils (Y, X) := Byte_Pointers.To_Pointer (Utils.all'Address + Offset).all and 16#2D#;
                  end if;
                  if Buildings /= null then
                     B.Buildings (Y, X) := Word_Pointers.To_Pointer
                       (Buildings.all'Address + Offset * Storage_Offset (Word_Val'Size / System.Storage_Unit)).all;
                  end if;
               end;
            end loop;
         end loop;
      end;
   end Register_Blueprint_C;

   function Stamp_Blueprint
     (State : in out City_State; Meta : in out World_Meta;
      Cmd : Tool_Command; Cost_Out : out Integer_64) return Boolean
   is
      Rot : constant Natural := (Natural (Cmd.Modifiers) / 16) mod 4;
      Ghost : constant Boolean := (Cmd.Modifiers and 8) /= 0;
      Preview : constant Boolean := (Cmd.Modifiers and 4) /= 0;
   begin
      Cost_Out := 0;
      Ensure_Defaults;
      if Cmd.Tool_Subtype = 0 or else Natural (Cmd.Tool_Subtype) > Max_Blueprints
        or else Natural (Cmd.Player_Slot) >= Max_Players
      then
         return False;
      end if;
      declare
         B : Blueprint renames Store (Natural (Cmd.Tool_Subtype) - 1);
         RW : constant Natural := (if Rot mod 2 = 0 then B.W else B.H);
         RH : constant Natural := (if Rot mod 2 = 0 then B.H else B.W);
         Limit : constant Natural := Natural'Min (Natural (Meta.Active_Map_Size), Max_Size);
         Total : Integer_64 := 0;
         procedure Source (X, Y : Natural; SX, SY : out Natural) is
         begin
            case Rot is
               when 0 => SX := X; SY := Y;
               when 1 => SX := Y; SY := B.H - 1 - X;
               when 2 => SX := B.W - 1 - X; SY := B.H - 1 - Y;
               when others => SX := B.W - 1 - Y; SY := X;
            end case;
         end Source;
         function Rotated_Road (Road : Byte_Val) return Byte_Val is
         begin
            if Rot mod 2 = 0 then
               return Road;
            end if;
            return (Road and 16#E7#) or
              (if (Road and 8) /= 0 then Byte_Val'(16) else Byte_Val'(0)) or
              (if (Road and 16) /= 0 then Byte_Val'(8) else Byte_Val'(0));
         end Rotated_Road;
      begin
         if RW = 0 or else RH = 0 or else Natural (Cmd.Start_X) + RW > Limit
           or else Natural (Cmd.Start_Y) + RH > Limit
         then
            return False;
         end if;
         for Y in 0 .. RH - 1 loop
            for X in 0 .. RW - 1 loop
               declare
                  TX : constant Tile_Coord := Tile_Coord (Natural (Cmd.Start_X) + X);
                  TY : constant Tile_Coord := Tile_Coord (Natural (Cmd.Start_Y) + Y);
                  SX, SY : Natural;
                  Road, Util : Byte_Val;
                  Building : Word_Val;
               begin
                  if not SC3K.Cadastral.Has_Build_Authority (State, Cmd.Player_Slot, TX, TY)
                    or else (State.Utility_Mask (TY, TX) and 16#10#) /= 0
                    or else (State.Road_Flags (TY, TX) and 16#20#) /= 0
                  then
                     return False;
                  end if;
                  Source (X, Y, SX, SY);
                  Road := Rotated_Road (B.Roads (SY, SX));
                  Util := B.Utils (SY, SX) and 16#2D#;
                  Building := B.Buildings (SY, SX);
                  case Building is
                     when 16#3001# => Total := Total + 2_000;
                     when 16#3002# => Total := Total + 1_000;
                     when 16#3003# .. 16#3006# => Total := Total + 500;
                     when 16#2700# .. 16#273F# => Total := Total + 1_000;
                     when 0 => null;
                     when others => Total := Total + 250;
                  end case;
                  if (Road and 4) /= 0 then Total := Total + 60;
                  elsif (Road and 2) /= 0 then Total := Total + 25;
                  elsif (Road and 1) /= 0 then Total := Total + 10;
                  end if;
                  if (Road and 16#20#) /= 0 then Total := Total + 20; end if;
                  if (Road and 24) /= 0 then Total := Total + 40; end if;
                  if (Util and 1) /= 0 then Total := Total + 5; end if;
                  if (Util and 4) /= 0 then Total := Total + 5; end if;
                  if B.Zones (SY, SX) /= 0 then Total := Total + 20; end if;
               end;
            end loop;
         end loop;
         Cost_Out := Total;
         if Preview then return True; end if;
         if Ghost then
            Cost_Out := 0;
         elsif Meta.Players (Player_ID (Cmd.Player_Slot)).Treasury_Simoleons < Total then
            return False;
         end if;
         SC3K.History.Begin_Step (State, Meta, Cmd.Player_Slot);
         for Y in 0 .. RH - 1 loop
            for X in 0 .. RW - 1 loop
               declare
                  TX : constant Tile_Coord := Tile_Coord (Natural (Cmd.Start_X) + X);
                  TY : constant Tile_Coord := Tile_Coord (Natural (Cmd.Start_Y) + Y);
                  SX, SY : Natural;
                  Road : Byte_Val;
               begin
                  Source (X, Y, SX, SY);
                  Road := Rotated_Road (B.Roads (SY, SX));
                  SC3K.History.Record_Tile_Before (State, TX, TY);
                  if Ghost then
                     State.Ghost_Blueprint (TY, TX) :=
                       (if B.Buildings (SY, SX) /= 0 then Encode_Ghost_Building (B.Buildings (SY, SX))
                        elsif Road /= 0 then Encode_Ghost_Road (Road)
                        elsif (B.Utils (SY, SX) and 16#2D#) /= 0 then Encode_Ghost_Util (B.Utils (SY, SX))
                        else Encode_Ghost_Zone (B.Zones (SY, SX)));
                  else
                     State.Zone_Type (TY, TX) := B.Zones (SY, SX);
                     State.Road_Flags (TY, TX) := Road and 16#DF#;
                     State.Wealth_Tier (TY, TX) := 0;
                     State.Ghost_Blueprint (TY, TX) := 0;
                     State.Utility_Mask (TY, TX) := (State.Utility_Mask (TY, TX) and not Byte_Val'(16#2D#)) or (B.Utils (SY, SX) and 16#2D#);
                     if State.Building_ID (TY, TX) /= B.Buildings (SY, SX) then
                        SC3K.Civic.Unregister_Station (TX, TY);
                     end if;
                     State.Building_ID (TY, TX) := B.Buildings (SY, SX);
                     if B.Buildings (SY, SX) /= 0 then
                        SC3K.Civic.Register_Station (TX, TY, Cmd.Player_Slot, B.Buildings (SY, SX));
                     end if;
                     State.Built_Month_Stamp (TY, TX) := Meta.Current_Month_Index;
                  end if;
                  SC3K.Cadastral.Mark_Chunk_Dirty
                    (State, Chunk_Coord (Natural (TY) / Chunk_Size), Chunk_Coord (Natural (TX) / Chunk_Size));
               end;
            end loop;
         end loop;
         if not Ghost then
            Meta.Players (Player_ID (Cmd.Player_Slot)).Treasury_Simoleons :=
              Meta.Players (Player_ID (Cmd.Player_Slot)).Treasury_Simoleons - Total;
            Meta.Network_Graph_Dirty := 1;
         end if;
         SC3K.History.Commit_Step (-Cost_Out);
         return True;
      end;
   end Stamp_Blueprint;
end SC3K.Blueprints;
