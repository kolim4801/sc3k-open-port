with System;
with SC3K.Parallel;
with SC3K.Districts;
with SC3K.Civic;
with SC3K.PRNG;

package body SC3K.Simulation is
   use Interfaces;
   use type System.Address;

   Classic_Budget_Magic : constant Byte_Val := 16#C4#;
   Classic_Budget_Magic_V1 : constant Byte_Val := 16#C3#;
   type Budget_Payload is array (0 .. 27) of Byte_Val;

   type Classic_Budget_State is record
      R_Inc_0, C_Inc_0, I_Inc_0 : Unsigned_64 := 0;
      R_Tax_0, C_Tax_0, I_Tax_0 : Unsigned_64 := 0;
      Sim_R_0, Sim_C_0, Sim_I_0 : Unsigned_64 := 0;
      Net_Fixed_Cost : Integer_64 := 0;
      YTD_Cashflow   : Integer_64 := 0;
      Start_Day_0    : Natural := 0;
   end record;

   function Classic_Slots_Available (Meta : World_Meta) return Boolean is
     (Meta.Active_Player_Count <= 1
      and then (for all P in Player_ID range 1 .. 7 => Meta.Players (P).Active_Flag = 0));

   procedure Put_LE
     (Payload : in out Budget_Payload; Offset, Width : Natural; Value : Unsigned_64)
   is
   begin
      for I in 0 .. Width - 1 loop
         Payload (Offset + I) := Byte_Val (Shift_Right (Value, 8 * I) and 16#FF#);
      end loop;
   end Put_LE;

   function Get_LE
     (Payload : Budget_Payload; Offset, Width : Natural) return Unsigned_64
   is
      Value : Unsigned_64 := 0;
   begin
      for I in 0 .. Width - 1 loop
         Value := Value or Shift_Left (Unsigned_64 (Payload (Offset + I)), 8 * I);
      end loop;
      return Value;
   end Get_LE;

   function Read_U24 (Payload : Budget_Payload; Offset : Natural) return Unsigned_64 is
     (Get_LE (Payload, Offset, 3));

   procedure Write_U24 (Payload : in out Budget_Payload; Offset : Natural; Value : Unsigned_64) is
   begin
      Put_LE (Payload, Offset, 3, Value);
   end Write_U24;

   function Read_U32 (Payload : Budget_Payload; Offset : Natural) return Unsigned_64 is
     (Get_LE (Payload, Offset, 4));

   procedure Write_U32 (Payload : in out Budget_Payload; Offset : Natural; Value : Unsigned_64) is
   begin
      Put_LE (Payload, Offset, 4, Value);
   end Write_U32;

   procedure Reset_Classic_Budget (Meta : in out World_Meta) is
      Had_V2 : constant Boolean := Meta.Pad = Classic_Budget_Magic;
   begin
      Meta.Pad := 0;
      for P in Player_ID range 1 .. 7 loop
         Meta.Players (P).Taxes.Pad := [0, 0];
         Meta.Players (P).Pad := [0, 0];
      end loop;
      if Had_V2 then
         if Meta.Players (6).Active_Flag = 0 then
            Meta.Players (6).Treasury_Simoleons := 0;
         end if;
         if Meta.Players (7).Active_Flag = 0 then
            Meta.Players (7).Treasury_Simoleons := 0;
         end if;
      end if;
   end Reset_Classic_Budget;

   procedure Reset_Classic_Budget_C (Meta : access World_Meta) is
   begin
      if Meta /= null then
         Reset_Classic_Budget (Meta.all);
      end if;
   end Reset_Classic_Budget_C;

   procedure Encode_Classic_Budget (Meta : in out World_Meta; B : Classic_Budget_State) is
      Payload : Budget_Payload := [others => 0];
      Meta_Pack : constant Unsigned_64 :=
        B.R_Tax_0 or Shift_Left (B.C_Tax_0, 5) or Shift_Left (B.I_Tax_0, 10)
        or Shift_Left (Unsigned_64 (B.Start_Day_0), 15);
   begin
      Write_U32 (Payload, 0, B.R_Inc_0);
      Write_U32 (Payload, 4, B.C_Inc_0);
      Write_U32 (Payload, 8, B.I_Inc_0);
      Write_U24 (Payload, 12, B.Sim_R_0 / 100);
      Write_U24 (Payload, 15, B.Sim_C_0 / 100);
      Write_U24 (Payload, 18, B.Sim_I_0 / 100);
      Write_U24 (Payload, 21, Meta_Pack);
      for P in Player_ID range 1 .. 7 loop
         declare
            Base : constant Natural := (Natural (P) - 1) * 4;
         begin
            Meta.Players (P).Taxes.Pad (0) := Payload (Base);
            Meta.Players (P).Taxes.Pad (1) := Payload (Base + 1);
            Meta.Players (P).Pad (0) := Payload (Base + 2);
            Meta.Players (P).Pad (1) := Payload (Base + 3);
         end;
      end loop;
      Meta.Players (6).Treasury_Simoleons := B.Net_Fixed_Cost;
      Meta.Players (7).Treasury_Simoleons := B.YTD_Cashflow;
      Meta.Pad := Classic_Budget_Magic;
   end Encode_Classic_Budget;

   function Set_Classic_Budget_C
     (Meta               : access World_Meta;
      R_Inc, C_Inc, I_Inc : Unsigned_64;
      R_Tax, C_Tax, I_Tax : Byte_Val;
      Sim_R, Sim_C, Sim_I : Unsigned_64;
      Net_Fixed_Cost     : Integer_64;
      Initial_YTD        : Integer_64;
      Start_Day_0        : Word_Val) return Interfaces.C.C_bool
   is
      Max_Income : constant Unsigned_64 := Unsigned_64 (Unsigned_32'Last);
      function Valid_Sim (Value : Unsigned_64) return Boolean is
        (Value mod 100 = 0 and then Value / 100 <= 16#FF_FFFF#);
   begin
      if Meta = null or else not Classic_Slots_Available (Meta.all)
        or else R_Inc > Max_Income or else C_Inc > Max_Income or else I_Inc > Max_Income
        or else not Valid_Sim (Sim_R) or else not Valid_Sim (Sim_C) or else not Valid_Sim (Sim_I)
        or else R_Tax > 20 or else C_Tax > 20 or else I_Tax > 20
        or else Start_Day_0 > 364
      then
         return Interfaces.C.C_bool (False);
      end if;
      Encode_Classic_Budget
        (Meta.all, (R_Inc, C_Inc, I_Inc, Unsigned_64 (R_Tax), Unsigned_64 (C_Tax),
                    Unsigned_64 (I_Tax), Sim_R, Sim_C, Sim_I, Net_Fixed_Cost,
                    Initial_YTD, Natural (Start_Day_0)));
      return Interfaces.C.C_bool (True);
   end Set_Classic_Budget_C;

   function Decode_Classic_Budget
     (Meta : World_Meta; Budget : out Classic_Budget_State) return Boolean
   is
      Payload : Budget_Payload;
      Meta_Pack, R_Tax, C_Tax, I_Tax : Unsigned_64;
      Start_Day_0 : Natural := 0;
      Net_Fixed_Cost, YTD_Cashflow : Integer_64 := 0;
   begin
      Budget := (others => <>);
      if not Classic_Slots_Available (Meta) then
         return False;
      end if;

      for P in Player_ID range 1 .. 7 loop
         declare
            Base : constant Natural := (Natural (P) - 1) * 4;
         begin
            Payload (Base) := Meta.Players (P).Taxes.Pad (0);
            Payload (Base + 1) := Meta.Players (P).Taxes.Pad (1);
            Payload (Base + 2) := Meta.Players (P).Pad (0);
            Payload (Base + 3) := Meta.Players (P).Pad (1);
         end;
      end loop;

      if Meta.Pad = Classic_Budget_Magic then
         Meta_Pack := Read_U24 (Payload, 21);
         Start_Day_0 := Natural (Shift_Right (Meta_Pack, 15));
         if Start_Day_0 > 364 or else (for some I in 24 .. 27 => Payload (I) /= 0) then
            return False;
         end if;
         Net_Fixed_Cost := Meta.Players (6).Treasury_Simoleons;
         YTD_Cashflow := Meta.Players (7).Treasury_Simoleons;
      elsif Meta.Pad = Classic_Budget_Magic_V1 then
         Meta_Pack := Get_LE (Payload, 26, 2);
         if (Meta_Pack and 16#8000#) /= 0 then
            return False;
         end if;
         declare
            Raw : constant Unsigned_64 := Get_LE (Payload, 21, 5);
         begin
            Net_Fixed_Cost :=
              (if (Raw and 16#80_0000_0000#) /= 0
               then -Integer_64 (((not Raw) and 16#FF_FFFF_FFFF#) + 1)
               else Integer_64 (Raw));
         end;
      else
         return False;
      end if;
      R_Tax := Meta_Pack and 16#1F#;
      C_Tax := Shift_Right (Meta_Pack, 5) and 16#1F#;
      I_Tax := Shift_Right (Meta_Pack, 10) and 16#1F#;
      if R_Tax > 20 or else C_Tax > 20 or else I_Tax > 20 then
         return False;
      end if;

      Budget :=
        (R_Inc_0        => Read_U32 (Payload, 0),
         C_Inc_0        => Read_U32 (Payload, 4),
         I_Inc_0        => Read_U32 (Payload, 8),
         R_Tax_0        => R_Tax,
         C_Tax_0        => C_Tax,
         I_Tax_0        => I_Tax,
         Sim_R_0        => Read_U24 (Payload, 12) * 100,
         Sim_C_0        => Read_U24 (Payload, 15) * 100,
         Sim_I_0        => Read_U24 (Payload, 18) * 100,
         Net_Fixed_Cost => Net_Fixed_Cost,
         YTD_Cashflow   => YTD_Cashflow,
         Start_Day_0    => Start_Day_0);
      return True;
   end Decode_Classic_Budget;

   procedure Write_Classic_YTD (Meta : in out World_Meta; YTD : Integer_64) is
      B : Classic_Budget_State;
   begin
      if Meta.Pad = Classic_Budget_Magic and then Classic_Slots_Available (Meta) then
         Meta.Players (7).Treasury_Simoleons := YTD;
      elsif Meta.Pad = Classic_Budget_Magic_V1 and then Decode_Classic_Budget (Meta, B) then
         B.YTD_Cashflow := YTD;
         Encode_Classic_Budget (Meta, B);
      end if;
   end Write_Classic_YTD;

   function Day_Of_Year_At (Start_Day_0 : Natural; Tick : Unsigned_64) return Natural is
     (Natural ((Unsigned_64 (Start_Day_0) + (Tick mod 365)) mod 365));

   function Month_Of_Day (D : Natural) return Natural is
      Month_Lengths : constant array (1 .. 12) of Natural :=
        [31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31];
      Day : Natural := D;
   begin
      for M in Month_Lengths'First .. Month_Lengths'Last - 1 loop
         if Day < Month_Lengths (M) then
            return M;
         end if;
         Day := Day - Month_Lengths (M);
      end loop;
      return Month_Lengths'Last;
   end Month_Of_Day;

   function Has_Classic_Budget (Meta : World_Meta) return Boolean is
      B : Classic_Budget_State;
   begin
      return Decode_Classic_Budget (Meta, B);
   end Has_Classic_Budget;

   function Is_Classic_Month_End (Meta : World_Meta) return Boolean is
      B : Classic_Budget_State;
   begin
      if not Decode_Classic_Budget (Meta, B) then
         return False;
      end if;

      declare
         Day_Before : constant Natural := Day_Of_Year_At (B.Start_Day_0, Meta.Current_Tick);
         Day_After : constant Natural := Day_Of_Year_At (B.Start_Day_0, Meta.Current_Tick + 1);
      begin
         return Month_Of_Day (Day_After) /= Month_Of_Day (Day_Before);
      end;
   end Is_Classic_Month_End;

   function Is_Classic_Year_End (Meta : World_Meta) return Boolean is
      B : Classic_Budget_State;
   begin
      return Decode_Classic_Budget (Meta, B)
        and then Day_Of_Year_At (B.Start_Day_0, Meta.Current_Tick + 1) = 0;
   end Is_Classic_Year_End;

   function Get_Classic_YTD_C (Meta : access constant World_Meta) return Integer_64 is
      B : Classic_Budget_State;
   begin
      return (if Meta /= null and then Decode_Classic_Budget (Meta.all, B) then B.YTD_Cashflow else 0);
   end Get_Classic_YTD_C;

   function Classic_Budget_Hash (Meta : World_Meta) return Unsigned_64 is
      B : Classic_Budget_State;
      H : Unsigned_64 := 16#CBF29CE484222325#;
      procedure Mix (V : Unsigned_64) is
      begin
         H := (H xor V) * 16#100000001B3#;
      end Mix;
   begin
      if not Decode_Classic_Budget (Meta, B) then
         return 0;
      end if;

      Mix (B.R_Inc_0);
      Mix (B.C_Inc_0);
      Mix (B.I_Inc_0);
      Mix (B.R_Tax_0);
      Mix (B.C_Tax_0);
      Mix (B.I_Tax_0);
      Mix (B.Sim_R_0);
      Mix (B.Sim_C_0);
      Mix (B.Sim_I_0);
      Mix (Unsigned_64'Mod (B.Net_Fixed_Cost));
      Mix (Unsigned_64'Mod (B.YTD_Cashflow));
      Mix (Unsigned_64 (B.Start_Day_0));
      return (if H = 0 then 1 else H);
   end Classic_Budget_Hash;

   function Clamp_Byte (Value : Integer) return Byte_Val is
     (Byte_Val (Integer'Max (0, Integer'Min (255, Value)))) with Inline;
   pragma Unreferenced (Clamp_Byte);

   function Has_Build_Authority
     (State       : City_State;
      Player_Slot : Byte_Val;
      Y, X        : Tile_Coord) return Boolean
   is
      CY : constant Chunk_Coord := Chunk_Coord (Natural (Y) / Chunk_Size);
      CX : constant Chunk_Coord := Chunk_Coord (Natural (X) / Chunk_Size);
   begin
      return State.Cadastral_Status (CY, CX) = Owned_Active
        and then State.Cadastral_Owner (CY, CX) = Player_Slot;
   end Has_Build_Authority;

   type Active_Chunk_List is array (Chunk_Flat range <>) of Chunk_Flat;
   type U32_District_Table is array (Byte_Val) of Unsigned_32 with Convention => C;
   type I32_District_Table is array (Byte_Val) of Integer_32 with Convention => C;
   type Tax_LUT_Row is array (Natural range 0 .. 11) of Byte_Val with Convention => C;
   type Tax_LUT_Table is array (Player_ID) of Tax_LUT_Row;

   procedure Sim_Diffusion_Chunk_C
     (Prev, Next : System.Address; CY, CX : Unsigned_32;
      Is_Active, Copy_Utility, All_Neutral_Districts : Unsigned_8;
      Pol_Factor, Crime_Factor, LV_Bonus : System.Address)
     with Import, Convention => C, External_Name => "sc3k_sim_diffusion_chunk_c";

   procedure Sim_Census_Chunk_C
     (State : System.Address; Base_Y, Base_X : Unsigned_32;
      Is_Classic, All_Zero_Tax_Delta, Need_Tax : Unsigned_8;
      Tax_Rates : System.Address; Classic_Res_Low : Unsigned_8;
      Dist_Tax_Delta : System.Address;
      Out_Pop_R, Out_Pop_C, Out_Pop_I : out Unsigned_32;
      Out_Tax_Net : out Integer_64)
     with Import, Convention => C, External_Name => "sc3k_sim_census_chunk_c";

   type Chunk_Counts is array (Chunk_Flat) of Natural;
   type Player_Nets is array (Player_ID) of Integer_64;
   type Chunk_Tax_Array is array (Chunk_Flat) of Integer_64;
   type District_Flags is array (Byte_Val) of Boolean;
   type Chunk_Flags is array (Chunk_Flat) of Boolean;
   type Fused_Context is limited record
      Prev_Ptr : access constant City_State;
      Next_Ptr : access City_State;
      Meta_Ptr : access constant World_Meta;
      Queue : Active_Chunk_List (Chunk_Flat);
      Copy_Utility, All_Neutral_Districts : Boolean;
      Pol_Factor, Crime_Factor : U32_District_Table;
      LV_Bonus : I32_District_Table;
      Is_Classic, All_Zero_Tax_Delta, Need_Tax : Boolean;
      Has_Classic_Budget : Boolean := False;
      Dist_Tax_Delta : I32_District_Table;
      Dist_Allows_Highrise : District_Flags;
      Tax_LUT : Tax_LUT_Table;
      Pop_R, Pop_C, Pop_I : Chunk_Counts;
      Chunk_Tax, Chunk_Misc : Chunk_Tax_Array;
      Chunk_Mutated : Chunk_Flags;
   end record;

   procedure Process_Chunk
     (Context : Fused_Context; Flat : Natural)
   is
      Prev : City_State renames Context.Prev_Ptr.all;
      Next : City_State renames Context.Next_Ptr.all;
      CY : constant Chunk_Coord := Chunk_Coord (Flat / Grid_Chunks);
      CX : constant Chunk_Coord := Chunk_Coord (Flat mod Grid_Chunks);
   begin
      Sim_Diffusion_Chunk_C
        (Prev'Address, Next'Address, Unsigned_32 (Flat / Grid_Chunks),
         Unsigned_32 (Flat mod Grid_Chunks),
         Unsigned_8 (Boolean'Pos (Prev.Cadastral_Status (CY, CX) = Owned_Active)),
         Unsigned_8 (Boolean'Pos (Context.Copy_Utility)),
         Unsigned_8 (Boolean'Pos (Context.All_Neutral_Districts)),
         Context.Pol_Factor (0)'Address, Context.Crime_Factor (0)'Address,
         Context.LV_Bonus (0)'Address);
   end Process_Chunk;

   procedure Process_Diffusion_Chunk (Ctx : System.Address; Index : Natural) is
      Context : constant Fused_Context with Import, Address => Ctx;
   begin
      Process_Chunk (Context, Natural (Context.Queue (Chunk_Flat (Index))));
   end Process_Diffusion_Chunk;


   procedure Init_Diffusion_Tables
     (Context : in out Fused_Context; Meta : World_Meta)
   is
   begin
      Context.All_Neutral_Districts := True;
      if Meta.Ruleset = 0 then
         Context.Pol_Factor := [others => 1000];
         Context.Crime_Factor := [others => 1000];
         Context.LV_Bonus := [others => 0];
      else
         for D in Byte_Val loop
            Context.Pol_Factor (D) := Unsigned_32 (Districts.Pollution_Factor_Permille (Meta, D));
            Context.Crime_Factor (D) := Unsigned_32 (Districts.Crime_Factor_Permille (Meta, D));
            Context.LV_Bonus (D) := Integer_32 (Districts.Land_Value_Bonus (Meta, D));
            Context.All_Neutral_Districts :=
              Context.All_Neutral_Districts
              and then Context.Pol_Factor (D) = 1000
              and then Context.Crime_Factor (D) = 1000
              and then Context.LV_Bonus (D) = 0;
         end loop;
      end if;
   end Init_Diffusion_Tables;

   procedure Step_Diffusion_And_Land_Value
     (Prev : in     City_State;
      Next : in out City_State;
      Meta : in     World_Meta;
      Copy_Utility : Boolean := True)
   is
      -- These views and the queue live until Parallel_For joins all workers.
      Prev_View : aliased constant City_State with Import, Address => Prev'Address;
      Next_View : aliased City_State with Import, Address => Next'Address;
      Diffusion_Ctx : Fused_Context;
      Work_Count : Natural := 0;
   begin
      Diffusion_Ctx.Prev_Ptr := Prev_View'Unchecked_Access;
      Diffusion_Ctx.Next_Ptr := Next_View'Unchecked_Access;
      Diffusion_Ctx.Copy_Utility := Copy_Utility;
      Init_Diffusion_Tables (Diffusion_Ctx, Meta);
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            if Prev.Cadastral_Status (CY, CX) /= Dormant then
               Diffusion_Ctx.Queue (Chunk_Flat (Work_Count)) :=
                 Chunk_Flat (Natural (CY) * Grid_Chunks + Natural (CX));
               Work_Count := Work_Count + 1;
            end if;
         end loop;
      end loop;

      if Work_Count > 0 then
         if Prev'Address = Next'Address then
            for Index in 0 .. Work_Count - 1 loop
               Process_Diffusion_Chunk (Diffusion_Ctx'Address, Index);
            end loop;
         else
            Parallel.Parallel_For
              (Work_Count, Process_Diffusion_Chunk'Access, Diffusion_Ctx'Address);
         end if;
      end if;
   end Step_Diffusion_And_Land_Value;
   function Road_Near (State : City_State; Y, X : Tile_Coord) return Boolean is
   begin
      for DY in -3 .. 3 loop
         for DX in -3 .. 3 loop
            if abs DY + abs DX <= 3
              and then Integer (Y) + DY in 0 .. Max_Size - 1
              and then Integer (X) + DX in 0 .. Max_Size - 1
              and then (State.Road_Flags
                (Tile_Coord (Integer (Y) + DY), Tile_Coord (Integer (X) + DX)) and 16#07#) /= 0
            then
               return True;
            end if;
         end loop;
      end loop;
      return False;
   end Road_Near;

   function Tax_Rate (Taxes : Tax_Matrix; Zone : Byte_Val; Tier : Natural;
                      Classic : Boolean := False) return Natural is
   begin
      if Classic then
         return (case Zone is when 1 => Natural (Taxes.Res_Low),
                 when 2 => Natural (Taxes.Com_Svc_Low),
                 when others => Natural (Taxes.Ind_Mfg));
      end if;
      case Zone is
         when 1 =>
            case Tier is
               when 0 => return Natural (Taxes.Res_Low);
               when 1 => return Natural (Taxes.Res_Med);
               when others => return Natural (Taxes.Res_High);
            end case;
         when 2 =>
            case Tier is
               when 0 => return Natural (Taxes.Com_Svc_Low);
               when 1 => return Natural (Taxes.Com_Svc_High);
               when 2 => return Natural (Taxes.Com_Off_Med);
               when others => return Natural (Taxes.Com_Off_High);
            end case;
         when others =>
            case Tier is
               when 0 => return Natural (Taxes.Ind_Agri);
               when 1 => return Natural (Taxes.Ind_Dirty);
               when 2 => return Natural (Taxes.Ind_Mfg);
               when others => return Natural (Taxes.Ind_HT);
            end case;
      end case;
   end Tax_Rate;

   procedure Run_Chunk_Growth (Context : in out Fused_Context; C : Chunk_Flat) is
      State : City_State renames Context.Next_Ptr.all;
      Meta : World_Meta renames Context.Meta_Ptr.all;
      CY : constant Chunk_Coord := Chunk_Coord (Natural (C) / Grid_Chunks);
      CX : constant Chunk_Coord := Chunk_Coord (Natural (C) mod Grid_Chunks);
      Owner : constant Byte_Val := State.Cadastral_Owner (CY, CX);
      Base_Y : constant Natural := Natural (CY) * Chunk_Size;
      Base_X : constant Natural := Natural (CX) * Chunk_Size;
      First_DX : constant Natural :=
        (16 + Natural (Meta.Current_Tick mod 16) - (Natural (C) * 13) mod 16) mod 16;
      Mutated : Boolean := False;
      Rng : PRNG.PRNG_State := PRNG.Seed_Sector
        (Meta.Global_Seed xor 16#9E37_79B9_7F4A_7C15#, Meta.Current_Tick, Unsigned_32 (C));
      Random : Unsigned_32;
      Pop_R, Pop_C, Pop_I : Unsigned_32;
      Census_Tax : Integer_64;
   begin
      Context.Pop_R (C) := 0;
      Context.Pop_C (C) := 0;
      Context.Pop_I (C) := 0;
      Context.Chunk_Tax (C) := 0;
      Context.Chunk_Misc (C) := 0;
      Context.Chunk_Mutated (C) := False;
      if Owner >= Max_Players then
         return;
      end if;
      for DY in 0 .. Chunk_Size - 1 loop
         declare
            Y : constant Tile_Coord := Tile_Coord (Base_Y + DY);
         begin
            for Step in 0 .. 3 loop
               declare
                  DX : constant Natural := First_DX + Step * 16;
                  X : constant Tile_Coord := Tile_Coord (Base_X + DX);
                  Z : constant Byte_Val := State.Zone_Type (Y, X);
                  D : constant Byte_Val := State.District_ID (Y, X);
                  P : Player_Economy renames Meta.Players (Player_ID (Owner));
                  Tax_Delta : constant Integer := Integer (Context.Dist_Tax_Delta (D));
               begin
                  if P.Auto_Bulldoze /= 0 and then
                    (State.Building_ID (Y, X) = 16#0001# or else
                     (not Context.Is_Classic and then State.Fire_Risk (Y, X) >= 245
                      and then State.Building_ID (Y, X) >= 16#0010#))
                  then
                     State.Building_ID (Y, X) := 0;
                     Mutated := True;
                     State.Wealth_Tier (Y, X) := 0;
                     Context.Chunk_Misc (C) := Context.Chunk_Misc (C) - 5;
                  end if;
                  if Z in 1 .. 3 and then (State.Utility_Mask (Y, X) and 1) /= 0
                    and then State.Building_ID (Y, X) = 0
                  then
                     declare
                        Demand : constant Integer :=
                          (case Z is when 1 => Integer (P.Demand_Res),
                           when 2 => Integer (P.Demand_Com), when others => Integer (P.Demand_Ind));
                        Tier : Natural :=
                          (if not Context.Has_Classic_Budget then
                              Natural'Min (3, Natural (State.Land_Value (Y, X)) / 48)
                           elsif (State.Utility_Mask (Y, X) and 2) = 0 then 0
                           else Natural'Min (2, Natural (State.Land_Value (Y, X)) / 64));
                     begin
                        if not Context.Dist_Allows_Highrise (D) then
                           Tier := Natural'Min (Tier, 1);
                        end if;
                        if Context.Has_Classic_Budget then
                           if Demand > 0 and then Road_Near (State, Y, X) then
                              PRNG.Next_Range (Rng, 256, Random);
                              declare
                                 --  Classic budget branch only (Context.Has_Classic_Budget).
                                 Classic_Chance : constant Integer :=
                                   Integer'Max (0, Integer'Min (255,
                                     (Demand * 2 + Integer (State.Land_Value (Y, X)) / 4
                                      + (7 - Integer (Tax_Rate (P.Taxes, Z, Tier, True))) * 4) / 20));
                              begin
                                 if Integer (Random) < Classic_Chance then
                                    State.Building_ID (Y, X) := Word_Val (16#0010# + Tier);
                                    Mutated := True;
                                    State.Wealth_Tier (Y, X) := Byte_Val (Tier);
                                    State.Built_Month_Stamp (Y, X) := Meta.Current_Month_Index;
                                 end if;
                              end;
                           end if;
                        elsif Demand >= -20 or else Road_Near (State, Y, X) then
                           PRNG.Next_Range (Rng, 256, Random);
                           if Integer (Random) < Integer'Max (0, Integer'Min (255,
                             Integer (State.Land_Value (Y, X)) + Demand -
                             Integer (Tax_Rate (P.Taxes, Z, Tier, Context.Is_Classic)) * 2 - Tax_Delta / 100))
                           then
                              State.Building_ID (Y, X) := Word_Val (16#0010# + Tier);
                              Mutated := True;
                              State.Wealth_Tier (Y, X) := Byte_Val (Tier);
                              State.Built_Month_Stamp (Y, X) := Meta.Current_Month_Index;
                           end if;
                        end if;
                     end;
                  elsif Context.Has_Classic_Budget and then Z in 1 .. 3
                    and then State.Building_ID (Y, X) >= 16#0010#
                  then
                     declare
                        Demand : constant Integer :=
                          (case Z is when 1 => Integer (P.Demand_Res),
                           when 2 => Integer (P.Demand_Com), when others => Integer (P.Demand_Ind));
                        Powered : constant Boolean := (State.Utility_Mask (Y, X) and 1) /= 0;
                        Watered : constant Boolean := (State.Utility_Mask (Y, X) and 2) /= 0;
                        Cur_Tier : constant Natural := Natural'Min (3, Natural (State.Wealth_Tier (Y, X)));
                        Can_Clear_Lot : constant Boolean :=
                          State.Building_ID (Y, X) in 16#0010# .. 16#0013#;
                     begin
                        if not Powered then
                           PRNG.Next_Range (Rng, 256, Random);
                           if Random < 16 then
                              if Cur_Tier > 0 then
                                 State.Wealth_Tier (Y, X) := Byte_Val (Cur_Tier - 1);
                                 Mutated := True;
                              elsif Can_Clear_Lot then
                                 State.Building_ID (Y, X) := 0;
                                 State.Wealth_Tier (Y, X) := 0;
                                 Mutated := True;
                              end if;
                           end if;
                        elsif not Watered and then Cur_Tier > 0 then
                           PRNG.Next_Range (Rng, 256, Random);
                           if Random < 12 then
                              State.Wealth_Tier (Y, X) := Byte_Val (Cur_Tier - 1);
                              Mutated := True;
                           end if;
                        elsif Demand <= -35 then
                           PRNG.Next_Range (Rng, 256, Random);
                           declare
                              Decay_Chance : constant Integer :=
                                Integer'Max (1, Integer'Min (16, (-Demand - 30) / 16));
                           begin
                              if Integer (Random) < Decay_Chance then
                                 if Cur_Tier > 0 then
                                    State.Wealth_Tier (Y, X) := Byte_Val (Cur_Tier - 1);
                                    Mutated := True;
                                 elsif Demand <= -60 and then Can_Clear_Lot then
                                    State.Building_ID (Y, X) := 0;
                                    State.Wealth_Tier (Y, X) := 0;
                                    Mutated := True;
                                 end if;
                              end if;
                           end;
                        elsif Watered and then Demand >= 25
                          and then State.Building_ID (Y, X) in 16#0010# .. 16#0013#
                        then
                           declare
                              Max_Tier : Natural := Natural'Min (2, Natural (State.Land_Value (Y, X)) / 64);
                           begin
                              if not Context.Dist_Allows_Highrise (D) then
                                 Max_Tier := Natural'Min (Max_Tier, 1);
                              end if;
                              if Cur_Tier < Max_Tier then
                                 PRNG.Next_Range (Rng, 256, Random);
                                 if Integer (Random) < Integer'Max (1, (Demand - 20) / 32) then
                                    State.Wealth_Tier (Y, X) := Byte_Val (Cur_Tier + 1);
                                    Mutated := True;
                                 end if;
                              end if;
                           end;
                        end if;
                     end;
                  end if;
               end;
            end loop;
         end;
      end loop;
      Sim_Census_Chunk_C
        (State'Address, Unsigned_32 (Base_Y), Unsigned_32 (Base_X),
         Unsigned_8 (Boolean'Pos (Context.Is_Classic)),
         Unsigned_8 (Boolean'Pos (Context.All_Zero_Tax_Delta)),
         Unsigned_8 (Boolean'Pos (Context.Need_Tax)),
         Context.Tax_LUT (Player_ID (Owner)) (0)'Address,
         Unsigned_8 (Meta.Players (Player_ID (Owner)).Taxes.Res_Low),
         Context.Dist_Tax_Delta (0)'Address, Pop_R, Pop_C, Pop_I, Census_Tax);
      Context.Pop_R (C) := Context.Pop_R (C) + Natural (Pop_R);
      Context.Pop_C (C) := Context.Pop_C (C) + Natural (Pop_C);
      Context.Pop_I (C) := Context.Pop_I (C) + Natural (Pop_I);
      if Context.Need_Tax then
         Context.Chunk_Tax (C) := Context.Chunk_Tax (C) + Census_Tax;
      end if;
      Context.Chunk_Mutated (C) := Mutated;
   end Run_Chunk_Growth;

   procedure Process_Growth_Chunk (Ctx : System.Address; Index : Natural) is
      Context : Fused_Context with Import, Address => Ctx;
   begin
      Run_Chunk_Growth (Context, Context.Queue (Chunk_Flat (Index)));
   end Process_Growth_Chunk;

   function Saturating_Add (A, B : Integer_64) return Integer_64 is
   begin
      if B > 0 and then A > Integer_64'Last - B then
         return Integer_64'Last;
      elsif B < 0 and then A < Integer_64'First - B then
         return Integer_64'First;
      end if;
      return A + B;
   end Saturating_Add;

   procedure Settle_Classic_YTD (Meta : in out World_Meta) is
      B : Classic_Budget_State;
   begin
      if Decode_Classic_Budget (Meta, B) and then Meta.Players (0).Active_Flag /= 0 then
         Meta.Players (0).Treasury_Simoleons :=
           Saturating_Add (Meta.Players (0).Treasury_Simoleons, B.YTD_Cashflow);
         Write_Classic_YTD (Meta, 0);
      end if;
   end Settle_Classic_YTD;

   function Saturating_Add (A, B : Unsigned_64) return Unsigned_64 is
     (if A > Unsigned_64'Last - B then Unsigned_64'Last else A + B);

   function Saturating_Sub (A, B : Integer_64) return Integer_64 is
   begin
      if B > 0 and then A < Integer_64'First + B then
         return Integer_64'First;
      elsif B < 0 and then A > Integer_64'Last + B then
         return Integer_64'Last;
      else
         return A - B;
      end if;
   end Saturating_Sub;

   procedure Mul_64x64 (A, B : Unsigned_64; Hi, Lo : out Unsigned_64) is
      Mask32 : constant Unsigned_64 := 16#FFFF_FFFF#;
      A_Lo : constant Unsigned_64 := A and Mask32;
      A_Hi : constant Unsigned_64 := Shift_Right (A, 32);
      B_Lo : constant Unsigned_64 := B and Mask32;
      B_Hi : constant Unsigned_64 := Shift_Right (B, 32);
      P0 : constant Unsigned_64 := A_Lo * B_Lo;
      P1 : constant Unsigned_64 := A_Lo * B_Hi;
      P2 : constant Unsigned_64 := A_Hi * B_Lo;
      P3 : constant Unsigned_64 := A_Hi * B_Hi;
      Mid : constant Unsigned_64 :=
        Shift_Right (P0, 32) + (P1 and Mask32) + (P2 and Mask32);
   begin
      Lo := (P0 and Mask32) or Shift_Left (Mid and Mask32, 32);
      Hi := P3 + Shift_Right (P1, 32) + Shift_Right (P2, 32) + Shift_Right (Mid, 32);
   end Mul_64x64;

   function Div_192_By_128 (W2, W1, W0, D1, D0 : Unsigned_64) return Unsigned_64 is
      R1, R0, Q : Unsigned_64 := 0;
      Overflow : Boolean := False;
   begin
      for Bit in reverse 0 .. 191 loop
         declare
            Src_Bit : constant Unsigned_64 :=
              (if Bit >= 128 then Shift_Right (W2, Bit - 128)
               elsif Bit >= 64 then Shift_Right (W1, Bit - 64)
               else Shift_Right (W0, Bit)) and 1;
            -- The remainder starts each iteration below the divisor.
            New_Carry : constant Boolean := Shift_Right (R1, 63) /= 0;
            New_R1 : constant Unsigned_64 := Shift_Left (R1, 1) or Shift_Right (R0, 63);
            New_R0 : constant Unsigned_64 := Shift_Left (R0, 1) or Src_Bit;
         begin
            if New_Carry or else New_R1 > D1 or else (New_R1 = D1 and then New_R0 >= D0) then
               declare
                  Borrow : constant Unsigned_64 := (if New_R0 < D0 then 1 else 0);
               begin
                  R0 := New_R0 - D0;
                  R1 := New_R1 - D1 - Borrow;
               end;
               if Bit >= 64 then
                  Overflow := True;
               else
                  Q := Q or Shift_Left (Unsigned_64'(1), Bit);
               end if;
            else
               R1 := New_R1;
               R0 := New_R0;
            end if;
         end;
      end loop;
      return (if Overflow then Unsigned_64'Last else Q);
   end Div_192_By_128;

   function Mul_Div_U64 (A, B, Denom : Unsigned_64) return Unsigned_64 is
      P1, P0 : Unsigned_64;
   begin
      if A = 0 or else B = 0 or else Denom = 0 then
         return 0;
      end if;

      Mul_64x64 (A, B, P1, P0);
      return Div_192_By_128 (0, P1, P0, 0, Denom);
   end Mul_Div_U64;

   function Scale_Revenue
     (Base_Inc, Cur_Pop, Cur_Tax, Base_Pop, Base_Tax : Unsigned_64)
      return Unsigned_64
   is
      T1, T0, C1, P1_Lo : Unsigned_64;
      W2, W1, W0, D1, D0 : Unsigned_64;
   begin
      if Cur_Pop = 0 or else Cur_Tax = 0 then
         return 0;
      end if;

      if Base_Pop = 0 or else Base_Tax = 0 then
         return Mul_Div_U64 (Cur_Pop, Cur_Tax, 100);
      end if;

      if Base_Inc = 0 then
         return 0;
      end if;

      Mul_64x64 (Base_Inc, Cur_Tax, T1, T0);
      Mul_64x64 (T0, Cur_Pop, C1, W0);
      Mul_64x64 (T1, Cur_Pop, W2, P1_Lo);
      W1 := P1_Lo + C1;
      if W1 < P1_Lo then
         W2 := W2 + 1;
      end if;
      Mul_64x64 (Base_Pop, Base_Tax, D1, D0);
      return Div_192_By_128 (W2, W1, W0, D1, D0);
   end Scale_Revenue;

   function Next_Classic_Demand
     (Cur_Demand : Integer_8; Cur_Tax, Base_Tax, Cur_Pop, Base_Pop : Unsigned_64;
      Has_Ready_Zone : Boolean)
      return Integer_8
   is
      Tax_Impulse : constant Integer_64 := (Integer_64 (Base_Tax) - Integer_64 (Cur_Tax)) * 6;
      Pop_Diff : constant Integer_64 := Integer_64 (Cur_Pop) - Integer_64 (Base_Pop);
      Pop_Shift : constant Integer_64 := Integer_64'Max (-5, Integer_64'Min (5, -(Pop_Diff / 5000)));
      Recovery : constant Integer_64 :=
        (if Cur_Pop = 0 and then Base_Pop = 0 and then Has_Ready_Zone
           and then Cur_Tax <= 9 and then Cur_Demand < 40
         then Integer_64'Min (40 - Integer_64 (Cur_Demand), (10 - Integer_64 (Cur_Tax)) * 4)
         else 0);
      Raw : constant Integer_64 := Integer_64 (Cur_Demand) + Tax_Impulse + Pop_Shift + Recovery;
   begin
      return Integer_8 (Integer_64'Max (-127, Integer_64'Min (127, Raw)));
   end Next_Classic_Demand;

   procedure Init_Economy_Tables
     (Context : in out Fused_Context; Meta : World_Meta)
   is
   begin
      Context.Is_Classic := Meta.Ruleset = 0;
      Context.Has_Classic_Budget := Context.Is_Classic and then Has_Classic_Budget (Meta);
      Context.Need_Tax :=
        (if Context.Has_Classic_Budget then Is_Classic_Month_End (Meta) else Meta.Current_Tick mod 30 = 29);
      if Context.Is_Classic then
         Context.Dist_Tax_Delta := [others => 0];
         Context.Dist_Allows_Highrise := [others => True];
      else
         for D in Byte_Val loop
            Context.Dist_Tax_Delta (D) := Integer_32 (Districts.Tax_Rate_Delta_Bps (Meta, D));
            Context.Dist_Allows_Highrise (D) := Districts.Allows_Highrise (Meta, D);
         end loop;
      end if;
      Context.All_Zero_Tax_Delta := Context.Is_Classic or else
        (for all D in Byte_Val => Context.Dist_Tax_Delta (D) = 0);
      for P in Player_ID loop
         declare
            Taxes : Tax_Matrix renames Meta.Players (P).Taxes;
         begin
            if Context.Is_Classic then
               Context.Tax_LUT (P) :=
                 [0 .. 3 => Taxes.Res_Low, 4 .. 7 => Taxes.Com_Svc_Low,
                  8 .. 11 => Taxes.Ind_Mfg];
            else
               Context.Tax_LUT (P) :=
                 [0 => Taxes.Res_Low, 1 => Taxes.Res_Med, 2 | 3 => Taxes.Res_High,
                  4 => Taxes.Com_Svc_Low, 5 => Taxes.Com_Svc_High,
                  6 => Taxes.Com_Off_Med, 7 => Taxes.Com_Off_High,
                  8 => Taxes.Ind_Agri, 9 => Taxes.Ind_Dirty,
                  10 => Taxes.Ind_Mfg, 11 => Taxes.Ind_HT];
            end if;
         end;
      end loop;
   end Init_Economy_Tables;

   procedure Finish_Economy
     (Context : Fused_Context; State : City_State; Meta : in out World_Meta;
      Mutated_Chunks : in out Dirty_Bitset)
   is
      B : Classic_Budget_State;
      Total_R, Total_C, Total_I : Natural := 0;
      Any_Ready_R, Any_Ready_C, Any_Ready_I : Boolean := False;
      Net : Player_Nets := [others => 0];
      Misc_Net : Player_Nets := [others => 0];
   begin
      for C in Chunk_Flat loop
         if State.Cadastral_Status
           (Chunk_Coord (Natural (C) / Grid_Chunks),
            Chunk_Coord (Natural (C) mod Grid_Chunks)) = Owned_Active
         then
            if Context.Chunk_Mutated (C) then
               Mutated_Chunks (Natural (C) / 64) :=
                 Mutated_Chunks (Natural (C) / 64) or Shift_Left (Unsigned_64 (1), Natural (C) mod 64);
            end if;
            Total_R := Total_R + Context.Pop_R (C);
            Total_C := Total_C + Context.Pop_C (C);
            Total_I := Total_I + Context.Pop_I (C);
            if Context.Need_Tax or else Context.Has_Classic_Budget then
               declare
                  Owner : constant Byte_Val := State.Cadastral_Owner
                    (Chunk_Coord (Natural (C) / Grid_Chunks),
                     Chunk_Coord (Natural (C) mod Grid_Chunks));
               begin
                  if Owner < Max_Players then
                     if Context.Need_Tax then
                        Net (Player_ID (Owner)) := Saturating_Add
                          (Net (Player_ID (Owner)), Context.Chunk_Tax (C));
                     end if;
                     Misc_Net (Player_ID (Owner)) := Saturating_Add
                       (Misc_Net (Player_ID (Owner)), Context.Chunk_Misc (C));
                  end if;
               end;
            end if;
         end if;
      end loop;
      if Context.Has_Classic_Budget and then Decode_Classic_Budget (Meta, B) then
         if Misc_Net (0) /= 0 then
            Meta.Players (0).Treasury_Simoleons :=
              Saturating_Add (Meta.Players (0).Treasury_Simoleons, Misc_Net (0));
         end if;

         if Context.Need_Tax then
            declare
               P : Player_Economy renames Meta.Players (0);
               R_Tax : constant Unsigned_64 := Unsigned_64 (P.Taxes.Res_Low);
               C_Tax : constant Unsigned_64 := Unsigned_64 (P.Taxes.Com_Svc_Low);
               I_Tax : constant Unsigned_64 := Unsigned_64 (P.Taxes.Ind_Mfg);
               R_Pop : constant Unsigned_64 := Unsigned_64 (Total_R);
               C_Pop : constant Unsigned_64 := Unsigned_64 (Total_C);
               I_Pop : constant Unsigned_64 := Unsigned_64 (Total_I);
               R_Rev : constant Unsigned_64 :=
                 Scale_Revenue (B.R_Inc_0, R_Pop, R_Tax, B.Sim_R_0, B.R_Tax_0);
               C_Rev : constant Unsigned_64 :=
                 Scale_Revenue (B.C_Inc_0, C_Pop, C_Tax, B.Sim_C_0, B.C_Tax_0);
               I_Rev : constant Unsigned_64 :=
                 Scale_Revenue (B.I_Inc_0, I_Pop, I_Tax, B.Sim_I_0, B.I_Tax_0);
               Gross : constant Integer_64 :=
                 Integer_64 (Unsigned_64'Min (Unsigned_64 (Integer_64'Last),
                   Saturating_Add (Saturating_Add (R_Rev, C_Rev), I_Rev)));
               Monthly_Net : constant Integer_64 := Saturating_Sub (Gross, B.Net_Fixed_Cost);
               New_YTD : constant Integer_64 := Saturating_Add (B.YTD_Cashflow, Monthly_Net);
               Need_R : Boolean :=
                 R_Pop = 0 and then B.Sim_R_0 = 0 and then P.Demand_Res < 40 and then R_Tax <= 9;
               Need_C : Boolean :=
                 C_Pop = 0 and then B.Sim_C_0 = 0 and then P.Demand_Com < 40 and then C_Tax <= 9;
               Need_I : Boolean :=
                 I_Pop = 0 and then B.Sim_I_0 = 0 and then P.Demand_Ind < 40 and then I_Tax <= 9;
            begin
               if Is_Classic_Year_End (Meta) then
                  P.Treasury_Simoleons := Saturating_Add (P.Treasury_Simoleons, New_YTD);
                  Write_Classic_YTD (Meta, 0);
               else
                  Write_Classic_YTD (Meta, New_YTD);
               end if;

               if Need_R or else Need_C or else Need_I then
                  for C in Chunk_Flat loop
                     exit when not (Need_R or else Need_C or else Need_I);
                     declare
                        CY : constant Chunk_Coord := Chunk_Coord (Natural (C) / Grid_Chunks);
                        CX : constant Chunk_Coord := Chunk_Coord (Natural (C) mod Grid_Chunks);
                     begin
                        if State.Cadastral_Status (CY, CX) = Owned_Active then
                           for DY in 0 .. Chunk_Size - 1 loop
                              exit when not (Need_R or else Need_C or else Need_I);
                              for DX in 0 .. Chunk_Size - 1 loop
                                 exit when not (Need_R or else Need_C or else Need_I);
                                 declare
                                    Y : constant Tile_Coord :=
                                      Tile_Coord (Natural (CY) * Chunk_Size + DY);
                                    X : constant Tile_Coord :=
                                      Tile_Coord (Natural (CX) * Chunk_Size + DX);
                                    Z : constant Byte_Val := State.Zone_Type (Y, X);
                                 begin
                                    if Z in 1 .. 3
                                      and then (State.Utility_Mask (Y, X) and 1) /= 0
                                      and then State.Building_ID (Y, X) = 0
                                      and then Road_Near (State, Y, X)
                                    then
                                       case Z is
                                          when 1 => Any_Ready_R := True; Need_R := False;
                                          when 2 => Any_Ready_C := True; Need_C := False;
                                          when others => Any_Ready_I := True; Need_I := False;
                                       end case;
                                    end if;
                                 end;
                              end loop;
                           end loop;
                        end if;
                     end;
                  end loop;
               end if;

               P.Demand_Res := Next_Classic_Demand
                 (P.Demand_Res, R_Tax, B.R_Tax_0, R_Pop, B.Sim_R_0, Any_Ready_R);
               P.Demand_Com := Next_Classic_Demand
                 (P.Demand_Com, C_Tax, B.C_Tax_0, C_Pop, B.Sim_C_0, Any_Ready_C);
               P.Demand_Ind := Next_Classic_Demand
                 (P.Demand_Ind, I_Tax, B.I_Tax_0, I_Pop, B.Sim_I_0, Any_Ready_I);
            end;
         end if;
         return;
      end if;

      for P in Player_ID loop
         if Meta.Players (P).Active_Flag /= 0 then
            Meta.Players (P).Demand_Res := Integer_8 (Integer'Max (-127, Integer'Min (127,
              (Integer (Total_C) + Integer (Total_I) - Integer (Total_R)) / 1000)));
            Meta.Players (P).Demand_Com := Integer_8 (Integer'Max (-127, Integer'Min (127,
              (Integer (Total_R) / 2 - Integer (Total_C)) / 1000)));
            Meta.Players (P).Demand_Ind := Integer_8 (Integer'Max (-127, Integer'Min (127,
              (Integer (Total_R) / 2 - Integer (Total_I)) / 1000)));
            if Context.Need_Tax then
               Meta.Players (P).Treasury_Simoleons := Saturating_Add
                 (Meta.Players (P).Treasury_Simoleons, Saturating_Add (Net (P), Misc_Net (P)));
            end if;
         end if;
      end loop;
   end Finish_Economy;

   procedure Process_Fused_Chunk (Ctx : System.Address; Index : Natural) is
      Context : Fused_Context with Import, Address => Ctx;
      C : constant Chunk_Flat := Context.Queue (Chunk_Flat (Index));
      CY : constant Chunk_Coord := Chunk_Coord (Natural (C) / Grid_Chunks);
      CX : constant Chunk_Coord := Chunk_Coord (Natural (C) mod Grid_Chunks);
   begin
      if Context.Prev_Ptr.Cadastral_Status (CY, CX) /= Dormant then
         Process_Chunk (Context, Natural (C));
      end if;
      if Context.Next_Ptr.Cadastral_Status (CY, CX) = Owned_Active then
         Run_Chunk_Growth (Context, C);
      end if;
   end Process_Fused_Chunk;

   procedure Step_Diffusion_And_Economy
     (Prev           : in     Types.City_State;
      Next           : in out Types.City_State;
      Meta           : in out Types.World_Meta;
      Mutated_Chunks :    out Types.Dirty_Bitset;
      Copy_Utility   : in     Boolean := True)
   is
      Prev_View : aliased constant City_State with Import, Address => Prev'Address;
      Next_View : aliased City_State with Import, Address => Next'Address;
      Meta_View : aliased World_Meta with Import, Address => Meta'Address;
      Fused_Ctx : Fused_Context;
      Work_Count, Active_Count : Natural := 0;
   begin
      Mutated_Chunks := [others => 0];
      Fused_Ctx.Prev_Ptr := Prev_View'Unchecked_Access;
      Fused_Ctx.Next_Ptr := Next_View'Unchecked_Access;
      Fused_Ctx.Meta_Ptr := Meta_View'Unchecked_Access;
      Fused_Ctx.Copy_Utility := Copy_Utility;
      Init_Diffusion_Tables (Fused_Ctx, Meta);
      Init_Economy_Tables (Fused_Ctx, Meta);
      for C in Chunk_Flat loop
         declare
            CY : constant Chunk_Coord := Chunk_Coord (Natural (C) / Grid_Chunks);
            CX : constant Chunk_Coord := Chunk_Coord (Natural (C) mod Grid_Chunks);
            Active : constant Boolean := Next.Cadastral_Status (CY, CX) = Owned_Active;
         begin
            if Prev.Cadastral_Status (CY, CX) /= Dormant or else Active then
               Fused_Ctx.Queue (Chunk_Flat (Work_Count)) := C;
               Work_Count := Work_Count + 1;
            end if;
            if Active then
               Active_Count := Active_Count + 1;
            end if;
         end;
      end loop;
      if Work_Count > 0 then
         if Prev'Address = Next'Address then
            for Index in 0 .. Work_Count - 1 loop
               Process_Fused_Chunk (Fused_Ctx'Address, Index);
            end loop;
         else
            Parallel.Parallel_For
              (Work_Count, Process_Fused_Chunk'Access, Fused_Ctx'Address);
         end if;
      end if;
      if Active_Count > 0 then
         Finish_Economy (Fused_Ctx, Next, Meta, Mutated_Chunks);
      end if;
      SC3K.Civic.Step_Civic_Budgets (Next, Meta);
   end Step_Diffusion_And_Economy;

   procedure Step_Economy_And_Growth
     (State          : in out City_State;
      Meta           : in out World_Meta;
      Mutated_Chunks :    out Dirty_Bitset)
   is
      State_View : aliased City_State with Import, Address => State'Address;
      Meta_View : aliased World_Meta with Import, Address => Meta'Address;
      Context : Fused_Context;
      Active_Count : Natural := 0;
   begin
      Context.Next_Ptr := State_View'Unchecked_Access;
      Context.Meta_Ptr := Meta_View'Unchecked_Access;
      Mutated_Chunks := [others => 0];
      Init_Economy_Tables (Context, Meta);
      for C in Chunk_Flat loop
         if State.Cadastral_Status (Chunk_Coord (Natural (C) / Grid_Chunks),
                                    Chunk_Coord (Natural (C) mod Grid_Chunks)) = Owned_Active then
            Context.Queue (Chunk_Flat (Active_Count)) := C;
            Active_Count := Active_Count + 1;
         end if;
      end loop;
      if Active_Count = 0 then
         SC3K.Civic.Step_Civic_Budgets (State, Meta);
         return;
      end if;
      Parallel.Parallel_For (Active_Count, Process_Growth_Chunk'Access, Context'Address);
      Finish_Economy (Context, State, Meta, Mutated_Chunks);
      SC3K.Civic.Step_Civic_Budgets (State, Meta);
   end Step_Economy_And_Growth;

end SC3K.Simulation;
