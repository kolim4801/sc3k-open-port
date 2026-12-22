with Ada.Command_Line;
with Ada.Text_IO;
with Interfaces;
with Interfaces.C;
with SC3K.Bridge;
with SC3K.Civic;
with SC3K.Parallel;
with SC3K.Types;

procedure Test_Determinism_SHA256 is
   use Interfaces;
   use SC3K;
   use SC3K.Types;

   subtype Hex_64 is String (1 .. 64);
   type City_State_Ptr is access all SC3K.Types.City_State;
   type World_Meta_Ptr is access all SC3K.Types.World_Meta;
   State_A : constant City_State_Ptr := new City_State;
   State_B : constant City_State_Ptr := new City_State;
   Meta : constant World_Meta_Ptr := new World_Meta;
   Setup_Error : exception;

   type Words is array (Natural range <>) of Unsigned_32;
   type Bytes is array (Natural range <>) of Unsigned_8;
   K : constant Words (0 .. 63) :=
     (16#428A2F98#, 16#71374491#, 16#B5C0FBCF#, 16#E9B5DBA5#,
      16#3956C25B#, 16#59F111F1#, 16#923F82A4#, 16#AB1C5ED5#,
      16#D807AA98#, 16#12835B01#, 16#243185BE#, 16#550C7DC3#,
      16#72BE5D74#, 16#80DEB1FE#, 16#9BDC06A7#, 16#C19BF174#,
      16#E49B69C1#, 16#EFBE4786#, 16#0FC19DC6#, 16#240CA1CC#,
      16#2DE92C6F#, 16#4A7484AA#, 16#5CB0A9DC#, 16#76F988DA#,
      16#983E5152#, 16#A831C66D#, 16#B00327C8#, 16#BF597FC7#,
      16#C6E00BF3#, 16#D5A79147#, 16#06CA6351#, 16#14292967#,
      16#27B70A85#, 16#2E1B2138#, 16#4D2C6DFC#, 16#53380D13#,
      16#650A7354#, 16#766A0ABB#, 16#81C2C92E#, 16#92722C85#,
      16#A2BFE8A1#, 16#A81A664B#, 16#C24B8B70#, 16#C76C51A3#,
      16#D192E819#, 16#D6990624#, 16#F40E3585#, 16#106AA070#,
      16#19A4C116#, 16#1E376C08#, 16#2748774C#, 16#34B0BCB5#,
      16#391C0CB3#, 16#4ED8AA4A#, 16#5B9CCA4F#, 16#682E6FF3#,
      16#748F82EE#, 16#78A5636F#, 16#84C87814#, 16#8CC70208#,
      16#90BEFFFA#, 16#A4506CEB#, 16#BEF9A3F7#, 16#C67178F2#);
   type SHA_Context is record
      H : Words (0 .. 7) :=
        (16#6A09E667#, 16#BB67AE85#, 16#3C6EF372#, 16#A54FF53A#,
         16#510E527F#, 16#9B05688C#, 16#1F83D9AB#, 16#5BE0CD19#);
      Block_Data : Bytes (0 .. 63) := (others => 0);
      Used : Natural range 0 .. 63 := 0;
      Length : Unsigned_64 := 0;
   end record;

   procedure Compress (S : in out SHA_Context) is
      W : Words (0 .. 63);
      A, B, C, D, E, F, G, H, T1, T2 : Unsigned_32;
   begin
      for I in 0 .. 15 loop
         W (I) := 0;
         for J in 0 .. 3 loop
            W (I) := Shift_Left (W (I), 8) or Unsigned_32 (S.Block_Data (4 * I + J));
         end loop;
      end loop;
      for I in 16 .. 63 loop
         W (I) := W (I - 16) +
           (Rotate_Right (W (I - 15), 7) xor Rotate_Right (W (I - 15), 18) xor Shift_Right (W (I - 15), 3)) + W (I - 7) +
           (Rotate_Right (W (I - 2), 17) xor Rotate_Right (W (I - 2), 19) xor Shift_Right (W (I - 2), 10));
      end loop;
      A := S.H (0); B := S.H (1); C := S.H (2); D := S.H (3);
      E := S.H (4); F := S.H (5); G := S.H (6); H := S.H (7);
      for I in 0 .. 63 loop
         T1 := H + (Rotate_Right (E, 6) xor Rotate_Right (E, 11) xor Rotate_Right (E, 25)) +
           ((E and F) xor ((not E) and G)) + K (I) + W (I);
         T2 := (Rotate_Right (A, 2) xor Rotate_Right (A, 13) xor Rotate_Right (A, 22)) +
           ((A and B) xor (A and C) xor (B and C));
         H := G; G := F; F := E; E := D + T1;
         D := C; C := B; B := A; A := T1 + T2;
      end loop;
      S.H (0) := S.H (0) + A; S.H (1) := S.H (1) + B;
      S.H (2) := S.H (2) + C; S.H (3) := S.H (3) + D;
      S.H (4) := S.H (4) + E; S.H (5) := S.H (5) + F;
      S.H (6) := S.H (6) + G; S.H (7) := S.H (7) + H;
   end Compress;

   procedure Put_Byte (S : in out SHA_Context; B : Unsigned_8) is
   begin
      S.Block_Data (S.Used) := B;
      S.Length := S.Length + 1;
      if S.Used = 63 then
         Compress (S);
         S.Used := 0;
      else
         S.Used := S.Used + 1;
      end if;
   end Put_Byte;

   procedure Put_LE (S : in out SHA_Context; V : Unsigned_64; N : Positive) is
   begin
      for I in 0 .. N - 1 loop
         Put_Byte (S, Unsigned_8 (Shift_Right (V, 8 * I) and 16#FF#));
      end loop;
   end Put_LE;

   function Finish (S : in out SHA_Context) return Hex_64 is
      Bits : constant Unsigned_64 := S.Length * 8;
      Hex_Chars : constant String := "0123456789abcdef";
      Result : Hex_64;
      P : Positive := 1;
   begin
      Put_Byte (S, 16#80#);
      while S.Used /= 56 loop
         Put_Byte (S, 0);
      end loop;
      for I in reverse 0 .. 7 loop
         Put_Byte (S, Unsigned_8 (Shift_Right (Bits, I * 8) and 16#FF#));
      end loop;
      for V of S.H loop
         for I in reverse 0 .. 7 loop
            Result (P) := Hex_Chars (Natural (Shift_Right (V, I * 4) and 15) + 1);
            P := P + 1;
         end loop;
      end loop;
      return Result;
   end Finish;

   function Hex_Hash (V : Unsigned_64) return String is
      Hex_Chars : constant String := "0123456789abcdef";
      Result : String (1 .. 16);
   begin
      for I in Result'Range loop
         Result (I) := Hex_Chars (Natural (Shift_Right (V, (16 - I) * 4) and 15) + 1);
      end loop;
      return Result;
   end Hex_Hash;

   procedure Run_Scenario
     (Workers : SC3K.Parallel.Worker_Count; Digest : out Hex_64;
      Hash_Out : out Unsigned_64)
   is
      Cur : City_State_Ptr := State_A;
      Alt : City_State_Ptr := State_B;
      S : SHA_Context;
      Req : aliased constant Player_Attach_REQ :=
        (1, 0, 1, 0, 0, 2, 0, 16#FF00FFFF#);
      Deal : aliased Trade_Contract := (1, 0, 1, 2, 1, 0, 0, 1_000, 2, 50);
      Line : aliased constant Transit_Line :=
        (Stop_X => (0 => 500, 1 => 511, 2 => 512, 3 => 524, others => 0),
         Stop_Y => (0 .. 3 => 490, others => 0), Stop_Count => 4,
         Transit_Mode => 0, Headway_Budget_Pct => 100, Owner_Player => 0,
         Line_Color_RGBA => 16#43B0E0FF#);
      procedure Command (Player, Kind : Byte_Val; Subtype_ID, X0, Y0, X1, Y1 : Word_Val) is
         Cmd : aliased constant Tool_Command :=
           (X0, Y0, X1, Y1, Subtype_ID, Kind, 0, Player, (others => 0));
      begin
         if SC3K.Bridge.Sim_Apply_Command (Cur, Meta, Cmd'Access) < 0 then
            raise Setup_Error with "command failed";
         end if;
      end Command;
      procedure Update_Deal is
      begin
         if not Boolean (SC3K.Bridge.Trade_Upsert_Contract (Meta, Cur, Deal'Access)) then
            raise Setup_Error with "trade contract failed";
         end if;
      end Update_Deal;
      procedure B (V : Unsigned_8) is begin Put_Byte (S, V); end B;
      procedure W (V : Unsigned_16) is begin Put_LE (S, Unsigned_64 (V), 2); end W;
      procedure D (V : Unsigned_32) is begin Put_LE (S, Unsigned_64 (V), 4); end D;
      procedure Q (V : Unsigned_64) is begin Put_LE (S, V, 8); end Q;
   begin
      SC3K.Parallel.Set_Worker_Count (Workers);
      SC3K.Bridge.Sim_Init (State_A, Meta, 16#D37E_2560_5C35_0001#, 1);
      -- Free the eastern half of the initial canvas so the east attachment
      -- establishes the requested border at x = 512.
      for Y in 7 .. 8 loop
         State_A.Cadastral_Status (Chunk_Coord (Y), 8) := Dormant;
         State_A.Cadastral_Owner (Chunk_Coord (Y), 8) := Owner_Unclaimed;
      end loop;
      if not Boolean (SC3K.Bridge.Cadastral_Attach_Player (State_A, Meta, Req'Access)) then
         raise Setup_Error with "attach failed";
      end if;
      for P in Player_ID range 0 .. 1 loop
         Meta.Players (P).Treasury_Simoleons := 10_000_000;
      end loop;
      for Y in 6 .. 9 loop
         for X in 6 .. 9 loop
            declare
               P : constant Byte_Val := (if X < 8 then 0 else 1);
            begin
               if State_A.Cadastral_Owner (Chunk_Coord (Y), Chunk_Coord (X)) /= P then
                  if not Boolean (SC3K.Bridge.Cadastral_Purchase
                    (State_A, Meta, P, Byte_Val (Y), Byte_Val (X))) then
                     raise Setup_Error with "purchase failed";
                  end if;
               end if;
            end;
         end loop;
      end loop;
      -- Restrict simulation work to the sixteen owned chunks.
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            if Y not in 6 .. 9 or else X not in 6 .. 9 then
               State_A.Cadastral_Status (Y, X) := Dormant;
               State_A.Cadastral_Owner (Y, X) := Owner_Unclaimed;
            end if;
         end loop;
      end loop;
      for P in Byte_Val range 0 .. 1 loop
         declare
            X : constant Word_Val := (if P = 0 then 500 else 520);
         begin
            Command (P, 4, 16#3001#, X, 485, X, 485);
            Command (P, 4, 16#3002#, X + 1, 485, X + 1, 485);
            Command (P, 4, 16#3005#, X + 2, 485, X + 2, 485);
            Command (P, 4, 16#3006#, X + 3, 485, X + 3, 485);
            Command (P, 1, 2, (if P = 0 then 500 else 512), 490,
                     (if P = 0 then 511 else 524), 490);
            Command (P, 1, 103, (if P = 0 then 500 else 512), 490,
                     (if P = 0 then 511 else 524), 490);
            for Z in Word_Val range 1 .. 3 loop
               Command (P, 2, Z, X, 495 + Z, X + 3, 495 + Z);
            end loop;
            -- Kind 9 paints districts; kind 7 is bulldoze in this API.
            Command (P, 9, Word_Val (P) + 1, X, 495, X + 3, 498);
            Command (P, 7, 0, X, 499, X, 499);
            Command (P, 8, 1, X, 491, X, 491);
            Command (P, 10, 1, X, 490, X, 490);
         end;
      end loop;
      if not Boolean (SC3K.Bridge.Transit_Upsert_Line (Meta, 0, Line'Access)) then
         raise Setup_Error with "transit line failed";
      end if;
      Update_Deal;
      State_B.all := State_A.all;
      for Tick in 1 .. 10_000 loop
         if Tick = 2_500 then
            Deal.Stance := 1;
            Update_Deal;
         elsif Tick = 5_000 then
            Deal.Breaker_Open := 1;
            Update_Deal;
         elsif Tick = 7_500 then
            Deal.Breaker_Open := 0;
            Update_Deal;
            Command (0, 1, 2, 505, 505, 508, 505);
            Command (0, 11, 0, 0, 0, 0, 0);
         end if;
         SC3K.Bridge.Sim_Step_Tick (Cur, Alt, Meta);
         declare
            Old : constant City_State_Ptr := Cur;
         begin
            Cur := Alt;
            Alt := Old;
         end;
      end loop;
      Q (Meta.Global_Seed); Q (Meta.Current_Tick); W (Meta.Current_Month_Index);
      W (Meta.Active_Map_Size); B (Meta.Ruleset); B (Meta.Network_Graph_Dirty);
      B (Meta.Active_Player_Count);
      for P of Meta.Players loop
         Q (Unsigned_64'Mod (P.Treasury_Simoleons));
         B (P.Taxes.Res_Low); B (P.Taxes.Res_Med); B (P.Taxes.Res_High);
         B (P.Taxes.Com_Svc_Low); B (P.Taxes.Com_Svc_High);
         B (P.Taxes.Com_Off_Med); B (P.Taxes.Com_Off_High);
         B (P.Taxes.Ind_Agri); B (P.Taxes.Ind_Dirty);
         B (P.Taxes.Ind_Mfg); B (P.Taxes.Ind_HT);
         B (Unsigned_8'Mod (P.Demand_Res)); B (Unsigned_8'Mod (P.Demand_Com));
         B (Unsigned_8'Mod (P.Demand_Ind)); B (P.Auto_Water_Pipes);
         B (P.Auto_Bulldoze); B (P.Active_Flag);
      end loop;
      for C of Meta.Contracts loop
         W (C.Contract_ID); B (C.Seller_Player); B (C.Buyer_Player);
         B (C.Required_Pipe_Mask); B (C.Resource_Type); B (C.Stance);
         B (C.Breaker_Open); D (C.Max_Units_Per_Month);
         D (Unsigned_32'Mod (C.Price_Per_Unit)); D (Unsigned_32'Mod (C.Cancellation_Penalty));
      end loop;
      for L of Meta.Transit_Lines loop
         for X of L.Stop_X loop W (X); end loop;
         for Y of L.Stop_Y loop W (Y); end loop;
         B (L.Stop_Count); B (L.Transit_Mode); B (L.Headway_Budget_Pct);
         B (L.Owner_Player); D (L.Line_Color_RGBA);
      end loop;
      for District of Meta.Districts loop
         D (District.Policy_Mask); B (District.Owner_Player);
         for Ch of District.Name loop B (Unsigned_8 (Interfaces.C.char'Pos (Ch))); end loop;
      end loop;
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop
            B (Unsigned_8 (Chunk_Status'Pos (Cur.Cadastral_Status (Y, X))));
         end loop;
      end loop;
      for Y in Chunk_Coord loop
         for X in Chunk_Coord loop B (Cur.Cadastral_Owner (Y, X)); end loop;
      end loop;
      for Bits of Cur.Chunk_Dirty_Bits loop Q (Bits); end loop;
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            if Cur.Cadastral_Status (CY, CX) /= Dormant then
               for DY in 0 .. Chunk_Size - 1 loop
                  for DX in 0 .. Chunk_Size - 1 loop
                     declare
                        Y : constant Tile_Coord := Tile_Coord (Integer (CY) * Chunk_Size + DY);
                        X : constant Tile_Coord := Tile_Coord (Integer (CX) * Chunk_Size + DX);
                     begin
                        B (Cur.Terrain_Height (Y, X)); B (Cur.Zone_Type (Y, X));
                        B (Cur.Wealth_Tier (Y, X)); B (Cur.Road_Flags (Y, X));
                        B (Cur.Utility_Mask (Y, X)); B (Cur.Pollution (Y, X));
                        B (Cur.Crime (Y, X)); B (Cur.Fire_Risk (Y, X));
                        B (Cur.Traffic (Y, X)); B (Cur.Land_Value (Y, X));
                        B (Cur.District_ID (Y, X)); B (Cur.Service_Reach (Y, X));
                        W (Cur.Building_ID (Y, X)); W (Cur.Ghost_Blueprint (Y, X));
                        W (Cur.Built_Month_Stamp (Y, X));
                     end;
                  end loop;
               end loop;
            end if;
         end loop;
      end loop;
      Q (SC3K.Civic.Civic_Hash);
      Hash_Out := SC3K.Bridge.Sim_Hash_State (Cur, Meta);
      Digest := Finish (S);
   end Run_Scenario;

   Test : SHA_Context;
   First, Second : Hex_64;
   H1, H2 : Unsigned_64;
begin
   for Ch of String'("abc") loop Put_Byte (Test, Unsigned_8 (Character'Pos (Ch))); end loop;
   if Finish (Test) /= "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" then
      Ada.Text_IO.Put_Line (Ada.Text_IO.Standard_Error, "SHA256 self-test failed");
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
      return;
   end if;
   if Ada.Command_Line.Argument_Count > 1 or else
     (Ada.Command_Line.Argument_Count = 1 and then Ada.Command_Line.Argument (1) /= "--print-only")
   then
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
      return;
   end if;
   Run_Scenario (1, First, H1);
   if Ada.Command_Line.Argument_Count = 1 then
      Ada.Text_IO.Put_Line ("SHA256=" & First & " HASH=0x" & Hex_Hash (H1));
      return;
   end if;
   Ada.Text_IO.Put_Line ("Workers=1 SHA256=" & First & " HASH=0x" & Hex_Hash (H1));
   Run_Scenario (16, Second, H2);
   Ada.Text_IO.Put_Line ("Workers=16 SHA256=" & Second & " HASH=0x" & Hex_Hash (H2));
   if First = Second and then H1 = H2 then
      Ada.Text_IO.Put_Line ("GATE M6 DETERMINISM PASS: SHA256=" & First & " HASH=0x" & Hex_Hash (H1));
   else
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
   end if;
exception
   when Setup_Error =>
      Ada.Text_IO.Put_Line (Ada.Text_IO.Standard_Error, "scenario setup failed");
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
end Test_Determinism_SHA256;
