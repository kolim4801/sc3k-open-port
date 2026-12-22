with Ada.Command_Line;
with Ada.Containers.Generic_Array_Sort;
with Ada.Exceptions;
with Ada.Real_Time;
with Ada.Strings.Fixed;
with Ada.Text_IO;
with Ada.Unchecked_Deallocation;
with Interfaces;
with SC3K.Bridge;
with SC3K.Civic;
with SC3K.Networks;
with SC3K.Parallel;
with SC3K.Traffic;
with SC3K.Types;

procedure Bench_Megacity_1024 is
   pragma Assertion_Policy (Check);

   use Ada.Command_Line;
   use Ada.Real_Time;
   use Ada.Text_IO;
   use Interfaces;
   use SC3K;
   use SC3K.Types;

   subtype Mayor_ID is Player_ID range 0 .. 3;
   subtype Tick_Limit is Positive range 16 .. 5_000;

   Coop_Aid         : constant Byte_Val := 0;
   Standard_Trade   : constant Byte_Val := 1;
   Predatory_Tariff : constant Byte_Val := 2;

   type City_Access is access all City_State;
   type Meta_Access is access all World_Meta;
   procedure Free_City is new Ada.Unchecked_Deallocation
     (City_State, City_Access);
   procedure Free_Meta is new Ada.Unchecked_Deallocation
     (World_Meta, Meta_Access);

   State_A, State_B, Cur, Alt : City_Access;
   Meta : Meta_Access;
   Tick_Count : Tick_Limit := 200;
   Fail_Timing : Boolean := True;
   Usage_Error, Setup_Error : exception;

   type Samples is array (Positive range <>) of Long_Float;
   procedure Sort is new Ada.Containers.Generic_Array_Sort
     (Positive, Long_Float, Samples);
   package Milliseconds_IO is new Ada.Text_IO.Float_IO (Long_Float);

   type Tick_Stats is record
      P50, P95, P99, Maximum : Long_Float;
   end record;

   procedure Parse_Arguments is
      Arg : Positive := 1;
   begin
      while Arg <= Argument_Count loop
         declare
            Flag : constant String := Argument (Arg);
         begin
            if Flag = "--no-fail-timing" then
               Fail_Timing := False;
            elsif Flag = "--ticks" then
               Arg := Arg + 1;
               if Arg > Argument_Count then
                  raise Usage_Error with "--ticks requires an integer in 16 .. 5000";
               end if;
               declare
                  Value : constant String := Argument (Arg);
               begin
                  for Digit of Value loop
                     if Digit not in '0' .. '9' then
                        raise Constraint_Error;
                     end if;
                  end loop;
                  Tick_Count := Tick_Limit'Value (Value);
               exception
                  when Constraint_Error =>
                     raise Usage_Error with "--ticks requires an integer in 16 .. 5000";
               end;
            else
               raise Usage_Error with "unknown flag " & Flag;
            end if;
            Arg := Arg + 1;
         end;
      end loop;
   end Parse_Arguments;

   procedure Place_Facilities (Mayor : Mayor_ID) is
      Half_Map : constant := Max_Size / 2;
      Base_X : constant Word_Val := Word_Val (Natural (Mayor) mod 2 * Half_Map);
      Base_Y : constant Word_Val := Word_Val (Natural (Mayor) / 2 * Half_Map);
      Y : constant Word_Val := Base_Y + Chunk_Size + 1;
   begin
      --  All six facilities front the first utility road in their sector.
      for Building in Networks.Power_Source_ID .. Networks.School_ID loop
         declare
            X : constant Word_Val :=
              Base_X + Chunk_Size + (Building - Networks.Power_Source_ID) + 1;
            Cmd : aliased constant Tool_Command :=
              (Start_X => X, Start_Y => Y, End_X => X, End_Y => Y,
               Tool_Subtype => Building,
               Cmd_Kind => 4, Modifiers => 0, Player_Slot => Byte_Val (Mayor),
               Reserved_Pad => [others => 0]);
         begin
            if Bridge.Sim_Apply_Command (State_A, Meta, Cmd'Access) < 0 then
               raise Setup_Error with "facility placement failed for mayor" & Mayor'Image;
            end if;
         end;
      end loop;
   end Place_Facilities;

   procedure Register_Line
     (Line_ID, Owner : Byte_Val; Fixed_Coord : Word_Val; Crosses_X : Boolean)
   is
      Cross_Border : constant Line_Stops :=
        [0 => 496, 1 => 511, 2 => 512, 3 => 528, others => 0];
      Along_Border : constant Line_Stops := [0 .. 3 => Fixed_Coord, others => 0];
      Line : aliased constant Transit_Line :=
        (Stop_X => (if Crosses_X then Cross_Border else Along_Border),
         Stop_Y => (if Crosses_X then Along_Border else Cross_Border),
         Stop_Count => 4, Transit_Mode => 0, Headway_Budget_Pct => 100,
         Owner_Player => Owner, Line_Color_RGBA => 16#43_B0_E0_FF#);
   begin
      if not Boolean (Bridge.Transit_Upsert_Line (Meta, Line_ID, Line'Access)) then
         raise Setup_Error with "transit registration failed for line" & Line_ID'Image;
      end if;
   end Register_Line;

   procedure Register_Contract
     (ID : Word_Val; Seller, Buyer, Pipe, Resource, Stance : Byte_Val)
   is
      Deal : aliased constant Trade_Contract :=
        (Contract_ID => ID, Seller_Player => Seller, Buyer_Player => Buyer,
         Required_Pipe_Mask => Pipe, Resource_Type => Resource, Stance => Stance,
         Breaker_Open => 0, Max_Units_Per_Month => 1_000,
         Price_Per_Unit => (if Stance = Coop_Aid then 0 else 2),
         Cancellation_Penalty => 50);
   begin
      if not Boolean (Bridge.Trade_Upsert_Contract (Meta, State_A, Deal'Access)) then
         raise Setup_Error with "trade registration failed for contract" & ID'Image;
      end if;
   end Register_Contract;

   procedure Initialize_City is
      Street  : constant Byte_Val := 1;
      Avenue  : constant Byte_Val := 2;
      Highway : constant Byte_Val := 4;
      --  Utility_Mask uses bit 2 for pipes and bit 5 for power lines.
      Utility_Trunk : constant Byte_Val := 4 or 32;
      Pipe_Power : constant := 1;
      Pipe_Water : constant := 2;
      Pipe_Road  : constant := 4;
      Power      : constant := 0;
      Water      : constant := 1;
      Tolls      : constant := 3;
   begin
      Bridge.Sim_Init (State_A, Meta, 16#3E6A_C177_1024_0004#, 1);
      Meta.Active_Map_Size := Max_Size;
      Meta.Active_Player_Count := 4;
      for Mayor in Mayor_ID loop
         Meta.Players (Mayor).Treasury_Simoleons := 50_000_000;
         Meta.Players (Mayor).Active_Flag := 1;
         Meta.Players (Mayor).Taxes := Meta.Players (0).Taxes;
         Meta.Districts (Natural (Mayor) + 1).Owner_Player := Byte_Val (Mayor);
         Meta.Districts (Natural (Mayor) + 1).Policy_Mask := 0;
      end loop;

      --  Cadastral_Owner supplies tile ownership through the sector indices.
      --  Every local row is within two tiles of a street in the same sector.
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            declare
               Owner : constant Byte_Val := Byte_Val ((CY / 8) * 2 + CX / 8);
            begin
               State_A.Cadastral_Status (CY, CX) := Owned_Active;
               State_A.Cadastral_Owner (CY, CX) := Owner;
               for DY in 0 .. Chunk_Size - 1 loop
                  for DX in 0 .. Chunk_Size - 1 loop
                     declare
                        Y : constant Tile_Coord := Tile_Coord (Natural (CY) * Chunk_Size + DY);
                        X : constant Tile_Coord := Tile_Coord (Natural (CX) * Chunk_Size + DX);
                        Horizontal : constant Boolean := DY mod 5 = 2;
                        Arterial : constant Byte_Val :=
                          (case DX is
                              when 0 | 16 | 48 | 63 => Avenue,
                              when 32 => Highway,
                              when others => 0);
                        Zone : constant Byte_Val := Byte_Val (1 + (DX + DY) mod 3);
                     begin
                        State_A.Terrain_Height (Y, X) := 64;
                        State_A.District_ID (Y, X) := Owner + 1;
                        State_A.Road_Flags (Y, X) :=
                          Arterial or (if Horizontal then Street else 0);
                        --  Vertical trunks join the two utility rows and span north/south borders.
                        State_A.Utility_Mask (Y, X) :=
                          (if DY in 2 | 32 or else Arterial /= 0 then Utility_Trunk else 0);
                        if State_A.Road_Flags (Y, X) = 0 then
                           State_A.Zone_Type (Y, X) := Zone;
                           State_A.Building_ID (Y, X) := 16#1000# + Word_Val (Zone);
                           State_A.Wealth_Tier (Y, X) := Byte_Val (1 + (DX + 2 * DY) mod 3);
                        end if;
                     end;
                  end loop;
               end loop;
            end;
         end loop;
      end loop;

      for Mayor in Mayor_ID loop
         Place_Facilities (Mayor);
         Meta.Players (Mayor).Treasury_Simoleons := 50_000_000;
      end loop;
      pragma Assert (Civic.Active_Count = 16, "expected 16 registered civic stations");

      Register_Line (0, 0, 130, Crosses_X => True);
      Register_Line (1, 2, 642, Crosses_X => True);
      Register_Line (2, 0, 128, Crosses_X => False);
      Register_Line (3, 1, 640, Crosses_X => False);
      Register_Contract (1, 0, 1, Pipe_Power, Power, Coop_Aid);
      Register_Contract (2, 2, 3, Pipe_Water, Water, Standard_Trade);
      Register_Contract (3, 0, 2, Pipe_Road, Tolls, Predatory_Tariff);
      Register_Contract (4, 1, 3, Pipe_Water, Water, Standard_Trade);

      State_A.Chunk_Dirty_Bits := [others => Unsigned_64'Last];
      State_B.all := State_A.all;
      Cur := State_A;
      Alt := State_B;
   end Initialize_City;

   procedure Step is
      Old : constant City_Access := Cur;
   begin
      Bridge.Sim_Step_Tick (Cur, Alt, Meta);
      Cur := Alt;
      Alt := Old;
   end Step;

   function Measure (Workers : Parallel.Worker_Count; Warmup : Positive)
     return Tick_Stats
   is
      Times : Samples (1 .. Tick_Count);

      function Percentile (Percent : Positive) return Long_Float is
        (Times ((Percent * Times'Length + 99) / 100));
   begin
      Parallel.Set_Worker_Count (Workers);
      for I in 1 .. Warmup loop
         Step;
      end loop;
      for Elapsed of Times loop
         declare
            Started : constant Time := Clock;
         begin
            Step;
            Elapsed := Long_Float (To_Duration (Clock - Started)) * 1_000.0;
         end;
      end loop;
      Sort (Times);
      return (P50 => Percentile (50), P95 => Percentile (95),
              P99 => Percentile (99), Maximum => Times (Times'Last));
   end Measure;

   function Active_Sector_Count return Natural is
      Count : Natural := 0;
   begin
      for Status of Cur.Cadastral_Status loop
         if Status = Owned_Active then
            Count := Count + 1;
         end if;
      end loop;
      return Count;
   end Active_Sector_Count;

   function Trim (Image : String) return String is
     (Ada.Strings.Fixed.Trim (Image, Ada.Strings.Left));

   procedure Print_Stats (Workers : Parallel.Worker_Count; Stats : Tick_Stats) is
      procedure Print_Milliseconds (Label : String; Value : Long_Float) is
      begin
         Put (" " & Label & "=");
         Milliseconds_IO.Put (Value, Fore => 1, Aft => 3, Exp => 0);
         Put ("ms");
      end Print_Milliseconds;
   begin
      Put ("WORKERS=" & Trim (Workers'Image) & " TICKS=" & Trim (Tick_Count'Image));
      Print_Milliseconds ("p50", Stats.P50);
      Print_Milliseconds ("p95", Stats.P95);
      Print_Milliseconds ("p99", Stats.P99);
      Print_Milliseconds ("max", Stats.Maximum);
      New_Line;
   end Print_Stats;

begin
   begin
      Parse_Arguments;
      State_A := new City_State;
      State_B := new City_State;
      Meta := new World_Meta;
      Initialize_City;

      declare
         Stats_8 : constant Tick_Stats := Measure (8, Warmup => 32);
         Active_Sectors : constant Natural := Active_Sector_Count;
         Commuters : constant Unsigned_64 := Traffic.Active_Commuter_Count;
         Stats_4 : constant Tick_Stats := Measure (4, Warmup => 16);
      begin
         Put_Line ("ACTIVE_SECTORS=" & Trim (Active_Sectors'Image)
                   & " ACTIVE_COMMUTERS=" & Trim (Commuters'Image));
         Print_Stats (8, Stats_8);
         Print_Stats (4, Stats_4);
         Put_Line ("SIM_HASH_STATE=" & Trim (Bridge.Sim_Hash_State (Cur, Meta)'Image));

         pragma Assert (Active_Sectors = 256, "expected 256 active sectors");
         pragma Assert (Commuters > 500_000, "expected more than 500000 active commuters");
         if Fail_Timing then
            pragma Assert (Stats_8.P99 < 4.0, "8-worker p99 must be below 4.0 ms");
            pragma Assert (Stats_4.P99 < 8.0, "4-worker p99 must be below 8.0 ms");
         end if;
      end;

      Put_Line ("GATE M6 MEGACITY PASS");
      Set_Exit_Status (Success);
   exception
      when Error : others =>
         Put_Line (Standard_Error, Ada.Exceptions.Exception_Information (Error));
         Set_Exit_Status (Failure);
   end;
   Free_City (State_B);
   Free_City (State_A);
   Free_Meta (Meta);
end Bench_Megacity_1024;
