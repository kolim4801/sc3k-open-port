with System; use System;
with System.Address_To_Access_Conversions;
with System.Atomic_Operations.Exchange;
with System.Storage_Elements;
with SC3K.Cadastral;
with SC3K.Civic;
with SC3K.Commands;
with SC3K.History;
with SC3K.Networks;
with SC3K.Parallel;
with SC3K.PRNG;
with SC3K.Simulation;
with SC3K.Trade;
with SC3K.Traffic;
with SC3K.Transit;

package body SC3K.Bridge is
   use type System.Storage_Elements.Storage_Offset;

   subtype Meta_Slot_Index is Natural range 0 .. 1;
   Cached_Meta : array (Meta_Slot_Index) of World_Meta :=
     (others => (Active_Map_Size => 0, others => <>));
   Active_Meta_Slot : Meta_Slot_Index := 0 with Atomic;
   type Meta_Lock is new Unsigned_32 with Atomic;
   Meta_Locks : array (Meta_Slot_Index) of aliased Meta_Lock := (others => 0);
   package Meta_Exchange is new System.Atomic_Operations.Exchange (Meta_Lock);
   procedure Cpu_Relax
     with Import, Convention => C, External_Name => "sc3k_cpu_relax_c";
   procedure Memory_Barrier
     with Import, Convention => Intrinsic, External_Name => "__sync_synchronize";

   function Lock_Meta_Slot (For_Write : Boolean) return Meta_Slot_Index is
      Current, Slot : Meta_Slot_Index;
   begin
      --  Pin the selected slot while copying. Recheck after locking in case
      --  a publish changed which slot is active.
      loop
         Current := Active_Meta_Slot;
         Slot := (if For_Write then 1 - Current else Current);
         if Meta_Exchange.Atomic_Exchange (Meta_Locks (Slot), 1) = 0 then
            if Current = Active_Meta_Slot then
               return Slot;
            end if;
            Meta_Locks (Slot) := 0;
         end if;
         Cpu_Relax;
      end loop;
   end Lock_Meta_Slot;

   procedure Publish_Meta (Meta : World_Meta) is
      Slot : constant Meta_Slot_Index := Lock_Meta_Slot (For_Write => True);
   begin
      Cached_Meta (Slot) := Meta;
      Memory_Barrier;
      Active_Meta_Slot := Slot;
      Meta_Locks (Slot) := 0;
   exception
      when others =>
         Meta_Locks (Slot) := 0;
         raise;
   end Publish_Meta;

   procedure Read_Meta (Meta : out World_Meta) is
      Slot : constant Meta_Slot_Index := Lock_Meta_Slot (For_Write => False);
   begin
      Meta := Cached_Meta (Slot);
      Meta_Locks (Slot) := 0;
   exception
      when others =>
         Meta_Locks (Slot) := 0;
         raise;
   end Read_Meta;

   package Route_Pointers is new System.Address_To_Access_Conversions (Route_Segment);
   Route_Stride : constant System.Storage_Elements.Storage_Offset :=
     Route_Segment'Object_Size / Storage_Unit;
   function Memset (Dest : Address; Value : int; Count : size_t) return Address
     with Import, Convention => C, External_Name => "memset";

   type Chunk_Gen_Array is array (Chunk_Flat) of Unsigned_64;
   type Buffer_Slot is record
      Addr       : Address := Null_Address;
      Epoch      : Unsigned_64 := 0;
      Static_Gen : Chunk_Gen_Array := (others => 0);
      Growth_Gen : Chunk_Gen_Array := (others => 0);
      Util_Gen   : Unsigned_64 := 0;
   end record;

   Buffer_Sync       : array (Natural range 0 .. 3) of Buffer_Slot;
   Victim            : Natural := 0;
   Master_Epoch      : Unsigned_64 := 1;
   Master_Static_Gen : Chunk_Gen_Array := (others => 0);
   Master_Growth_Gen : Chunk_Gen_Array := (others => 0);
   Master_Util_Gen   : Unsigned_64 := 0;

   procedure Invalidate_Buffer_Sync is
   begin
      Master_Epoch := Master_Epoch + 1;
   end Invalidate_Buffer_Sync;

   function Find_Slot (A : Address; Keep : Address := Null_Address)
      return Natural
   is
      I : Natural;
   begin
      for J in Buffer_Sync'Range loop
         if Buffer_Sync (J).Addr = A then
            return J;
         end if;
      end loop;
      --  Never evict the tick source while registering its destination.
      if Keep /= Null_Address and then Buffer_Sync (Victim).Addr = Keep then
         Victim := (Victim + 1) mod Buffer_Sync'Length;
      end if;
      I := Victim;
      Victim := (Victim + 1) mod Buffer_Sync'Length;
      Buffer_Sync (I) := (Addr => A, others => <>);
      return I;
   end Find_Slot;

   procedure Bump_Utility (Slot : in out Buffer_Slot) is
   begin
      Master_Util_Gen := Master_Util_Gen + 1;
      Slot.Util_Gen := Master_Util_Gen;
   end Bump_Utility;

   procedure Bump_All (Slot : in out Buffer_Slot) is
   begin
      for Flat in Chunk_Flat loop
         Master_Static_Gen (Flat) := Master_Static_Gen (Flat) + 1;
         Master_Growth_Gen (Flat) := Master_Growth_Gen (Flat) + 1;
      end loop;
      Slot.Static_Gen := Master_Static_Gen;
      Slot.Growth_Gen := Master_Growth_Gen;
      Bump_Utility (Slot);
      Slot.Epoch := Master_Epoch;
   end Bump_All;

   procedure Bump_Chunk
     (Slot : in out Buffer_Slot; Flat : Chunk_Flat; Static, Growth : Boolean)
   is
   begin
      if Static then
         Master_Static_Gen (Flat) := Master_Static_Gen (Flat) + 1;
         Slot.Static_Gen (Flat) := Master_Static_Gen (Flat);
      end if;
      if Growth then
         Master_Growth_Gen (Flat) := Master_Growth_Gen (Flat) + 1;
         Slot.Growth_Gen (Flat) := Master_Growth_Gen (Flat);
      end if;
   end Bump_Chunk;

   procedure Bump_All_Active (State : City_State) is
      Slot : Buffer_Slot renames Buffer_Sync (Find_Slot (State'Address));
   begin
      if Slot.Epoch /= Master_Epoch then
         Bump_All (Slot);
         return;
      end if;
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            if State.Cadastral_Status (CY, CX) /= Dormant then
               Bump_Chunk (Slot, Chunk_Flat (CY) * Grid_Chunks + Chunk_Flat (CX),
                           Static => True, Growth => True);
            end if;
         end loop;
      end loop;
   end Bump_All_Active;

   procedure Bump_Dirty
     (Slot : in out Buffer_Slot; Chunks : Dirty_Bitset; Static, Growth : Boolean)
   is
   begin
      if Chunks = (Dirty_Bitset'Range => 0) then
         return;
      end if;
      for Flat in Chunk_Flat loop
         if (Chunks (Natural (Flat) / 64) and
             Shift_Left (Unsigned_64'(1), Natural (Flat) mod 64)) /= 0
         then
            Bump_Chunk (Slot, Flat, Static, Growth);
         end if;
      end loop;
   end Bump_Dirty;

   procedure Bump_Command
     (State_Addr : Address; Chunks : Dirty_Bitset; May_Change_Utility : Boolean)
   is
      Slot : Buffer_Slot renames Buffer_Sync (Find_Slot (State_Addr));
   begin
      if Chunks = (Dirty_Bitset'Range => 0) then
         return;
      end if;
      if Slot.Epoch /= Master_Epoch then
         Bump_All (Slot);
      else
         Bump_Dirty (Slot, Chunks, Static => True, Growth => True);
         if May_Change_Utility then
            Bump_Utility (Slot);
         end if;
      end if;
   end Bump_Command;

   generic
      type Element is private;
      type Grid is array (Tile_Coord, Tile_Coord) of Element;
   procedure Copy_Layer
     (Source : Grid; Target : in out Grid; Base_Y, Base_X : Tile_Coord);

   procedure Copy_Layer
     (Source : Grid; Target : in out Grid; Base_Y, Base_X : Tile_Coord)
   is
      Tiles_Per_Word : constant Tile_Coord := Unsigned_64'Size / Element'Size;
      Words_Per_Row : constant Tile_Coord := Chunk_Size / Tiles_Per_Word;
   begin
      for Y in Base_Y .. Base_Y + (Chunk_Size - 1) loop
         for K in 0 .. Words_Per_Row - 1 loop
            declare
               X : constant Tile_Coord := Base_X + K * Tiles_Per_Word;
               Src : constant Unsigned_64 with Import, Address => Source (Y, X)'Address;
               Dst : Unsigned_64 with Import, Address => Target (Y, X)'Address;
            begin
               Dst := Src;
            end;
         end loop;
      end loop;
   end Copy_Layer;

   procedure Copy_Bytes is new Copy_Layer (Byte_Val, Byte_Grid);
   procedure Copy_Words is new Copy_Layer (Word_Val, Word_Grid);

   procedure Copy_Growth_Layers
     (Prev : City_State; Next : in out City_State; Base_Y, Base_X : Tile_Coord)
   is
   begin
      Copy_Words (Prev.Building_ID, Next.Building_ID, Base_Y, Base_X);
      Copy_Bytes (Prev.Wealth_Tier, Next.Wealth_Tier, Base_Y, Base_X);
      Copy_Words (Prev.Built_Month_Stamp, Next.Built_Month_Stamp, Base_Y, Base_X);
   end Copy_Growth_Layers;

   procedure Copy_Chunk_Layers
     (Prev : City_State; Next : in out City_State; Base_Y, Base_X : Tile_Coord)
   is
   begin
      Copy_Bytes (Prev.Terrain_Height, Next.Terrain_Height, Base_Y, Base_X);
      Copy_Bytes (Prev.Zone_Type, Next.Zone_Type, Base_Y, Base_X);
      Copy_Bytes (Prev.Road_Flags, Next.Road_Flags, Base_Y, Base_X);
      Copy_Bytes (Prev.District_ID, Next.District_ID, Base_Y, Base_X);
      Copy_Words (Prev.Ghost_Blueprint, Next.Ghost_Blueprint, Base_Y, Base_X);
      Copy_Bytes (Prev.Pollution, Next.Pollution, Base_Y, Base_X);
      Copy_Bytes (Prev.Crime, Next.Crime, Base_Y, Base_X);
      Copy_Bytes (Prev.Fire_Risk, Next.Fire_Risk, Base_Y, Base_X);
      Copy_Bytes (Prev.Traffic, Next.Traffic, Base_Y, Base_X);
      Copy_Bytes (Prev.Land_Value, Next.Land_Value, Base_Y, Base_X);
      Copy_Growth_Layers (Prev, Next, Base_Y, Base_X);
   end Copy_Chunk_Layers;

   type Chunk_Sync is record
      Flat    : Chunk_Flat;
      Full    : Boolean;
      Growth  : Boolean;
      Utility : Boolean;
   end record;
   type Sync_Queue is array (Chunk_Flat) of Chunk_Sync;
   type Sync_Context is record
      Prev_Address : Address;
      Next_Address : Address;
      Queue        : Sync_Queue;
   end record;

   procedure Sync_Chunk (Ctx : Address; Index : Natural) is
      Context : constant Sync_Context with Import, Address => Ctx;
      Prev : constant City_State with Import, Address => Context.Prev_Address;
      Next : City_State with Import, Address => Context.Next_Address;
      Work : Chunk_Sync renames Context.Queue (Chunk_Flat (Index));
      Base_Y : constant Tile_Coord := Tile_Coord (Work.Flat / Grid_Chunks) * Chunk_Size;
      Base_X : constant Tile_Coord := Tile_Coord (Work.Flat mod Grid_Chunks) * Chunk_Size;
   begin
      if Work.Full then
         Copy_Chunk_Layers (Prev, Next, Base_Y, Base_X);
      elsif Work.Growth then
         Copy_Growth_Layers (Prev, Next, Base_Y, Base_X);
      end if;
      if Work.Utility then
         Copy_Bytes (Prev.Utility_Mask, Next.Utility_Mask, Base_Y, Base_X);
         Copy_Bytes (Prev.Service_Reach, Next.Service_Reach, Base_Y, Base_X);
      end if;
   end Sync_Chunk;

   procedure Sim_Init
     (State : access City_State; Meta : access World_Meta;
      Seed : Unsigned_64; Ruleset : Byte_Val)
   is
      State_Address : constant Address :=
        Memset (State.all'Address, 0, City_State'Object_Size / Storage_Unit);
      Meta_Address : constant Address :=
        Memset (Meta.all'Address, 0, World_Meta'Object_Size / Storage_Unit);
      pragma Unreferenced (State_Address, Meta_Address);
   begin
      State.Cadastral_Owner := (others => (others => Owner_Unclaimed));
      SC3K.Cadastral.Generate_Initial_Canvas
        (State.all, Meta.all, Seed, Start_Span => 2);
      Meta.Ruleset := Ruleset;
      SC3K.History.Reset_All;
      SC3K.Civic.Reset_All;
      SC3K.Traffic.Reset_Cache;
      Publish_Meta (Meta.all);
      Invalidate_Buffer_Sync;
      Master_Static_Gen := (others => 1);
      Master_Growth_Gen := (others => 1);
      Master_Util_Gen := Master_Util_Gen + 1;
      Buffer_Sync (Find_Slot (State.all'Address)) :=
        (State.all'Address, Master_Epoch, Master_Static_Gen,
         Master_Growth_Gen, Master_Util_Gen);
   end Sim_Init;

   procedure Sim_Step_Tick
     (Prev : access constant City_State; Next : access City_State;
      Meta : access World_Meta)
   is
      Was_Net_Dirty : constant Boolean := Meta.Network_Graph_Dirty /= 0;
      Traffic_Cleared : Dirty_Bitset := (others => 0);
      Growth_Mutated : Dirty_Bitset := (others => 0);
      Trade_Mutated : Dirty_Bitset;
      Sync_Ctx : Sync_Context;
      Sync_Count : Natural := 0;
      Full, Growth : Boolean;
   begin
      declare
         Source : Buffer_Slot renames Buffer_Sync (Find_Slot (Prev.all'Address));
      begin
         if Source.Epoch /= Master_Epoch then
            Bump_All (Source);
         elsif Prev.Chunk_Dirty_Bits /= (Dirty_Bitset'Range => 0) then
            Bump_Dirty (Source, Prev.Chunk_Dirty_Bits, Static => True, Growth => True);
            Bump_Utility (Source);
         end if;
      end;
      if Next.all'Address /= Prev.all'Address then
         declare
            Source : Buffer_Slot renames Buffer_Sync (Find_Slot (Prev.all'Address));
            Target : Buffer_Slot renames Buffer_Sync
              (Find_Slot (Next.all'Address, Keep => Prev.all'Address));
            Need_Util : constant Boolean :=
              (Target.Epoch /= Master_Epoch) or else
              (Target.Util_Gen /= Source.Util_Gen);
         begin
            Next.Cadastral_Status := Prev.Cadastral_Status;
            Next.Cadastral_Owner := Prev.Cadastral_Owner;
            Next.Chunk_Dirty_Bits := Prev.Chunk_Dirty_Bits;
            for Flat in Chunk_Flat loop
               Full := (Target.Epoch /= Master_Epoch) or else
                 (Target.Static_Gen (Flat) /= Source.Static_Gen (Flat));
               Growth := (not Full) and then
                 (Target.Growth_Gen (Flat) /= Source.Growth_Gen (Flat));
               declare
                  Chunk_Util : constant Boolean := Need_Util and then
                    ((Target.Epoch /= Master_Epoch) or else
                     Prev.Cadastral_Status
                       (Chunk_Coord (Natural (Flat) / Grid_Chunks),
                        Chunk_Coord (Natural (Flat) mod Grid_Chunks)) /= Dormant);
               begin
                  if Full or else Growth or else Chunk_Util then
                     Sync_Ctx.Queue (Chunk_Flat (Sync_Count)) :=
                       (Flat, Full, Growth, Chunk_Util);
                     Sync_Count := Sync_Count + 1;
                  end if;
               end;
            end loop;
            if Sync_Count > 0 then
               Sync_Ctx.Prev_Address := Prev.all'Address;
               Sync_Ctx.Next_Address := Next.all'Address;
               SC3K.Parallel.Parallel_For
                 (Sync_Count, Sync_Chunk'Access, Sync_Ctx'Address);
            end if;
            Target.Static_Gen := Source.Static_Gen;
            Target.Growth_Gen := Source.Growth_Gen;
            Target.Util_Gen := Source.Util_Gen;
            Target.Epoch := Master_Epoch;
         end;
      end if;
      if Was_Net_Dirty then
         SC3K.Networks.Run_Power_And_Water_Floodfill (Next.all, Meta.all);
         SC3K.Networks.Compute_Service_Reach
           (Next.all, Meta.Active_Map_Size, From_Floodfill => True);
         Bump_Utility (Buffer_Sync (Find_Slot (Next.all'Address)));
      end if;
      SC3K.Traffic.Step_Traffic (Prev.all, Next.all, Meta.all, Traffic_Cleared);
      SC3K.Transit.Step_Transit_Ridership (Next.all, Meta.all);
      SC3K.Simulation.Step_Diffusion_And_Economy
        (Prev.all, Next.all, Meta.all, Growth_Mutated, Copy_Utility => False);
      SC3K.Trade.Step_Trade (Next.all, Meta.all, Trade_Mutated);
      declare
         Next_Slot : Buffer_Slot renames Buffer_Sync (Find_Slot (Next.all'Address));
      begin
         Bump_Dirty (Next_Slot, Growth_Mutated, Static => False, Growth => True);
         Bump_Dirty
           (Next_Slot,
            (for I in Dirty_Bitset'Range => Traffic_Cleared (I) or Trade_Mutated (I)),
            Static => True, Growth => False);
      end;
      Next.Chunk_Dirty_Bits := (others => 0);
      declare
         Month_Rollover : constant Boolean :=
           (if Meta.Ruleset = 0 and then SC3K.Simulation.Has_Classic_Budget (Meta.all)
            then SC3K.Simulation.Is_Classic_Month_End (Meta.all)
            else (Meta.Current_Tick + 1) mod 30 = 0);
      begin
         Meta.Current_Tick := Meta.Current_Tick + 1;
         if Month_Rollover then
            Meta.Current_Month_Index := Meta.Current_Month_Index + 1;
         end if;
         Publish_Meta (Meta.all);
      end;
   end Sim_Step_Tick;

   function Sim_Apply_Command
     (State : access City_State; Meta : access World_Meta;
      Cmd : access constant Tool_Command) return Integer_64
   is
      Result : constant Integer_64 :=
        SC3K.Commands.Apply_Command (State.all, Meta.all, Cmd.all);
   begin
      if Result >= 0 then
         if Cmd.Cmd_Kind = 11 then
            Bump_Command (State.all'Address, SC3K.History.Last_Undone_Chunks,
                          May_Change_Utility => True);
         elsif Cmd.Cmd_Kind not in 0 | 12 and then (Cmd.Modifiers and 4) = 0 then
            Bump_Command (State.all'Address, State.Chunk_Dirty_Bits,
                          May_Change_Utility => Cmd.Cmd_Kind in 1 | 4 | 5 | 6 | 7 | 8);
         end if;
         if Cmd.Cmd_Kind = 9 then
            Publish_Meta (Meta.all);
         end if;
      end if;
      return Result;
   end Sim_Apply_Command;

   procedure Embed_Classic_To_1024_C
     (State : access City_State; Meta : access World_Meta; Orig_Size : Word_Val) is
      Offset : Natural;
   begin
      if State = null or else Meta = null then
         return;
      end if;
      if Orig_Size not in 1 .. Max_Size then
         return;
      end if;
      Offset := (Max_Size - Natural (Orig_Size)) / 2;
      SC3K.Cadastral.Embed_Classic_To_1024 (State.all, Meta.all, Orig_Size);
      SC3K.Civic.Shift_All (Offset);
      for L of Meta.Transit_Lines loop
         if L.Stop_Count > 0 then
            if Offset >= Max_Size or else
              (for some S in 0 .. Natural (L.Stop_Count) - 1 =>
                 Natural (L.Stop_X (S)) >= Max_Size - Offset or else
                 Natural (L.Stop_Y (S)) >= Max_Size - Offset)
            then
               L.Stop_Count := 0;
               L.Stop_X := (others => 0);
               L.Stop_Y := (others => 0);
            else
               for S in 0 .. Natural (L.Stop_Count) - 1 loop
                  L.Stop_X (S) := L.Stop_X (S) + Word_Val (Offset);
                  L.Stop_Y (S) := L.Stop_Y (S) + Word_Val (Offset);
               end loop;
            end if;
         end if;
      end loop;
      SC3K.History.Reset_All;
      SC3K.Traffic.Reset_Cache;
      Invalidate_Buffer_Sync;
      Publish_Meta (Meta.all);
   end Embed_Classic_To_1024_C;

   function Cadastral_Quote_Price
     (State : access constant City_State; Player_Slot, CY, CX : Byte_Val)
      return Integer_64
   is (SC3K.Cadastral.Quote_Price (State.all, Player_Slot, CY, CX));

   function Cadastral_Purchase
     (State : access City_State; Meta : access World_Meta;
      Player_Slot, CY, CX : Byte_Val) return C_bool
   is
      Success : constant Boolean := SC3K.Cadastral.Purchase
        (State.all, Meta.all, Player_Slot, CY, CX);
   begin
      if Success then
         Bump_All_Active (State.all);
      end if;
      return C_bool (Success);
   end Cadastral_Purchase;

   function Cadastral_Attach_Player
     (State : access City_State; Meta : access World_Meta;
      Req : access constant Player_Attach_Req) return C_bool
   is
      Success : constant Boolean :=
        SC3K.Cadastral.Attach_Player (State.all, Meta.all, Req.all);
   begin
      if Success then
         Bump_All_Active (State.all);
      end if;
      return C_bool (Success);
   end Cadastral_Attach_Player;

   function Border_Check_Links
     (State : access constant City_State; Player_A, Player_B : Byte_Val)
      return Byte_Val
   is (SC3K.Trade.Border_Check_Links (State.all, Player_A, Player_B));

   function Trade_Upsert_Contract
     (Meta : access World_Meta; State : access constant City_State;
      Deal : access constant Trade_Contract) return C_bool
   is
      Ok : constant Boolean := SC3K.Trade.Upsert_Contract (Meta.all, State.all, Deal.all);
   begin
      if Ok then
         Publish_Meta (Meta.all);
      end if;
      return C_bool (Ok);
   end Trade_Upsert_Contract;

   function Transit_Upsert_Line
     (Meta : access World_Meta; Line_ID : Byte_Val;
      Line : access constant Transit_Line) return C_bool
   is
      Ok : constant Boolean := SC3K.Transit.Upsert_Line (Meta.all, Line_ID, Line.all);
   begin
      if Ok then
         Publish_Meta (Meta.all);
      end if;
      return C_bool (Ok);
   end Transit_Upsert_Line;

   function Query_Tile_Routes
     (State : access constant City_State; X, Y : Word_Val;
      Out_Buf : access Route_Segment; Max_Segments : size_t) return size_t
   is
      Meta : World_Meta;
      T_Count : size_t;
   begin
      if State = null or else Out_Buf = null or else Max_Segments = 0 then
         return 0;
      end if;
      Read_Meta (Meta);
      T_Count := SC3K.Transit.Query_Tile_Routes
        (State.all, Meta, X, Y, Out_Buf, Max_Segments);
      if T_Count < Max_Segments then
         declare
            Out_Addr : constant Address := Out_Buf.all'Address +
              System.Storage_Elements.Storage_Offset (T_Count) * Route_Stride;
            Rem_Buf : constant Route_Pointers.Object_Pointer :=
              Route_Pointers.To_Pointer (Out_Addr);
            R_Count : constant size_t := SC3K.Traffic.Query_Tile_Routes
              (State.all, Meta, X, Y, Rem_Buf, Max_Segments - T_Count);
         begin
            return T_Count + R_Count;
         end;
      end if;
      return T_Count;
   end Query_Tile_Routes;

   function Sim_Hash_State
     (State : access constant City_State; Meta : access constant World_Meta)
      return Unsigned_64
   is
      H : Unsigned_64 := 16#9E3779B97F4A7C15#;

      procedure Mix64 (V : Unsigned_64) with Inline is
         Input : Unsigned_64 := H xor V;
      begin
         H := SC3K.PRNG.SplitMix64 (Input);
      end Mix64;

      --  Assemble low lanes first regardless of native scalar storage order.
      procedure Mix_Bytes (Layer : Byte_Grid; Y0, X0 : Tile_Coord) is
         V : Unsigned_64;
      begin
         for Y in Y0 .. Y0 + (Chunk_Size - 1) loop
            for Group_Index in 0 .. Chunk_Size / 8 - 1 loop
               V := 0;
               for I in 0 .. 7 loop
                  V := V or Shift_Left
                    (Unsigned_64 (Layer (Y, X0 + Tile_Coord (Group_Index * 8 + I))),
                     I * 8);
               end loop;
               Mix64 (V);
            end loop;
         end loop;
      end Mix_Bytes;

      procedure Mix_Words (Layer : Word_Grid; Y0, X0 : Tile_Coord) is
         V : Unsigned_64;
      begin
         for Y in Y0 .. Y0 + (Chunk_Size - 1) loop
            for Group_Index in 0 .. Chunk_Size / 4 - 1 loop
               V := 0;
               for I in 0 .. 3 loop
                  V := V or Shift_Left
                    (Unsigned_64 (Layer (Y, X0 + Tile_Coord (Group_Index * 4 + I))),
                     I * 16);
               end loop;
               Mix64 (V);
            end loop;
         end loop;
      end Mix_Words;

      procedure Mix_Player (P : Player_Economy) is
         T : Tax_Matrix renames P.Taxes;
      begin
         Mix64 (Unsigned_64'Mod (P.Treasury_Simoleons));
         Mix64 (Unsigned_64 (T.Res_Low));
         Mix64 (Unsigned_64 (T.Res_Med));
         Mix64 (Unsigned_64 (T.Res_High));
         Mix64 (Unsigned_64 (T.Com_Svc_Low));
         Mix64 (Unsigned_64 (T.Com_Svc_High));
         Mix64 (Unsigned_64 (T.Com_Off_Med));
         Mix64 (Unsigned_64 (T.Com_Off_High));
         Mix64 (Unsigned_64 (T.Ind_Agri));
         Mix64 (Unsigned_64 (T.Ind_Dirty));
         Mix64 (Unsigned_64 (T.Ind_Mfg));
         Mix64 (Unsigned_64 (T.Ind_HT));
         Mix64 (Unsigned_64 (Byte_Val'Mod (P.Demand_Res)));
         Mix64 (Unsigned_64 (Byte_Val'Mod (P.Demand_Com)));
         Mix64 (Unsigned_64 (Byte_Val'Mod (P.Demand_Ind)));
         Mix64 (Unsigned_64 (P.Auto_Water_Pipes));
         Mix64 (Unsigned_64 (P.Auto_Bulldoze));
         Mix64 (Unsigned_64 (P.Active_Flag));
      end Mix_Player;

      procedure Mix_Chunk (CY, CX : Chunk_Coord) is
         Y : constant Tile_Coord := Tile_Coord (CY) * Chunk_Size;
         X : constant Tile_Coord := Tile_Coord (CX) * Chunk_Size;
      begin
         Mix_Bytes (State.Terrain_Height, Y, X);
         Mix_Bytes (State.Zone_Type, Y, X);
         Mix_Bytes (State.Wealth_Tier, Y, X);
         Mix_Bytes (State.Road_Flags, Y, X);
         Mix_Bytes (State.Utility_Mask, Y, X);
         Mix_Bytes (State.Pollution, Y, X);
         Mix_Bytes (State.Crime, Y, X);
         Mix_Bytes (State.Fire_Risk, Y, X);
         Mix_Bytes (State.Traffic, Y, X);
         Mix_Bytes (State.Land_Value, Y, X);
         Mix_Bytes (State.District_ID, Y, X);
         Mix_Bytes (State.Service_Reach, Y, X);
         Mix_Words (State.Building_ID, Y, X);
         Mix_Words (State.Ghost_Blueprint, Y, X);
         Mix_Words (State.Built_Month_Stamp, Y, X);
      end Mix_Chunk;
   begin
      Mix64 (Meta.Global_Seed);
      Mix64 (Meta.Current_Tick);
      Mix64 (Unsigned_64 (Meta.Current_Month_Index));
      Mix64 (Unsigned_64 (Meta.Active_Map_Size));
      Mix64 (Unsigned_64 (Meta.Ruleset));
      Mix64 (Unsigned_64 (Meta.Network_Graph_Dirty));
      Mix64 (Unsigned_64 (Meta.Active_Player_Count));

      --  Include every fixed slot in index order, excluding ABI padding.
      for P of Meta.Players loop
         Mix_Player (P);
      end loop;
      for D of Meta.Districts loop
         Mix64 (Unsigned_64 (D.Policy_Mask));
         Mix64 (Unsigned_64 (D.Owner_Player));
         for C of D.Name loop
            Mix64 (Unsigned_64 (Interfaces.C.char'Pos (C)));
         end loop;
      end loop;
      for L of Meta.Transit_Lines loop
         for X of L.Stop_X loop
            Mix64 (Unsigned_64 (X));
         end loop;
         for Y of L.Stop_Y loop
            Mix64 (Unsigned_64 (Y));
         end loop;
         Mix64 (Unsigned_64 (L.Stop_Count));
         Mix64 (Unsigned_64 (L.Transit_Mode));
         Mix64 (Unsigned_64 (L.Headway_Budget_Pct));
         Mix64 (Unsigned_64 (L.Owner_Player));
         Mix64 (Unsigned_64 (L.Line_Color_RGBA));
      end loop;
      for Deal of Meta.Contracts loop
         Mix64 (Unsigned_64 (Deal.Contract_ID));
         Mix64 (Unsigned_64 (Deal.Seller_Player));
         Mix64 (Unsigned_64 (Deal.Buyer_Player));
         Mix64 (Unsigned_64 (Deal.Required_Pipe_Mask));
         Mix64 (Unsigned_64 (Deal.Resource_Type));
         Mix64 (Unsigned_64 (Deal.Stance));
         Mix64 (Unsigned_64 (Deal.Breaker_Open));
         Mix64 (Unsigned_64 (Deal.Max_Units_Per_Month));
         Mix64 (Unsigned_64 (Unsigned_32'Mod (Deal.Price_Per_Unit)));
         Mix64 (Unsigned_64 (Unsigned_32'Mod (Deal.Cancellation_Penalty)));
      end loop;

      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            Mix64 (Unsigned_64 (Chunk_Status'Pos (State.Cadastral_Status (CY, CX))));
         end loop;
      end loop;
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            Mix64 (Unsigned_64 (State.Cadastral_Owner (CY, CX)));
         end loop;
      end loop;
      for Bits of State.Chunk_Dirty_Bits loop
         Mix64 (Bits);
      end loop;
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            if State.Cadastral_Status (CY, CX) /= Dormant then
               Mix_Chunk (CY, CX);
            end if;
         end loop;
      end loop;
      Mix64 (SC3K.Civic.Civic_Hash);
      declare
         CB_Hash : constant Unsigned_64 :=
           SC3K.Simulation.Classic_Budget_Hash (Meta.all);
      begin
         if CB_Hash /= 0 then
            Mix64 (CB_Hash);
         end if;
      end;
      return H;
   end Sim_Hash_State;

   function ABI_Test_Sizes
     (State : access City_State; Meta : access constant World_Meta;
      Layout : access size_t; Capacity : size_t) return size_t
   is
      Cmd      : Tool_Command := (0, 0, 0, 0, 0, 0, 0, 0, (others => 0));
      Taxes    : Tax_Matrix := (Pad => (others => 0), others => 0);
      Economy  : Player_Economy := (0, Taxes, 0, 0, 0, 0, 0, 0, (others => 0));
      District : District_Cfg := (0, 0, (others => nul));
      Line     : Transit_Line := ((others => 0), (others => 0), 0, 0, 0, 0, 0);
      Deal     : Trade_Contract := (0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
      Request  : Player_Attach_Req := (0, 0, 0, 0, 0, 0, 0, 0);
      Cursor   : Remote_Cursor := (0, 0, 0, 0, 0, 0, 0);
      Route    : Route_Segment := (0, 0, 0, 0, 0, 0, 0);
      Civic    : Civic_Budget := (0, 0, 0, 0);

      type Layout_Array is array (size_t range <>) of size_t
        with Convention => C;
      Values : constant Layout_Array :=
        (City_State'Object_Size / Storage_Unit,
         City_State'Alignment,
         State.Terrain_Height'Position,
         State.Zone_Type'Position,
         State.Wealth_Tier'Position,
         State.Road_Flags'Position,
         State.Utility_Mask'Position,
         State.Pollution'Position,
         State.Crime'Position,
         State.Fire_Risk'Position,
         State.Traffic'Position,
         State.Land_Value'Position,
         State.District_ID'Position,
         State.Service_Reach'Position,
         State.Building_ID'Position,
         State.Ghost_Blueprint'Position,
         State.Built_Month_Stamp'Position,
         State.Cadastral_Status'Position,
         State.Cadastral_Owner'Position,
         State.Chunk_Dirty_Bits'Position,
         World_Meta'Object_Size / Storage_Unit,
         Meta.Global_Seed'Position,
         Meta.Current_Tick'Position,
         Meta.Current_Month_Index'Position,
         Meta.Active_Map_Size'Position,
         Meta.Ruleset'Position,
         Meta.Network_Graph_Dirty'Position,
         Meta.Active_Player_Count'Position,
         Meta.Pad'Position,
         Meta.Players'Position,
         Meta.Districts'Position,
         Meta.Transit_Lines'Position,
         Meta.Contracts'Position,
         Tool_Command'Object_Size / Storage_Unit,
         Cmd.Start_X'Position,
         Cmd.Start_Y'Position,
         Cmd.End_X'Position,
         Cmd.End_Y'Position,
         Cmd.Tool_Subtype'Position,
         Cmd.Cmd_Kind'Position,
         Cmd.Modifiers'Position,
         Cmd.Player_Slot'Position,
         Cmd.Reserved_Pad'Position,
         Tax_Matrix'Object_Size / Storage_Unit,
         Taxes.Res_Low'Position,
         Taxes.Res_Med'Position,
         Taxes.Res_High'Position,
         Taxes.Com_Svc_Low'Position,
         Taxes.Com_Svc_High'Position,
         Taxes.Com_Off_Med'Position,
         Taxes.Com_Off_High'Position,
         Taxes.Ind_Agri'Position,
         Taxes.Ind_Dirty'Position,
         Taxes.Ind_Mfg'Position,
         Taxes.Ind_HT'Position,
         Taxes.Pad'Position,
         Player_Economy'Object_Size / Storage_Unit,
         Economy.Treasury_Simoleons'Position,
         Economy.Taxes'Position,
         Economy.Demand_Res'Position,
         Economy.Demand_Com'Position,
         Economy.Demand_Ind'Position,
         Economy.Auto_Water_Pipes'Position,
         Economy.Auto_Bulldoze'Position,
         Economy.Active_Flag'Position,
         Economy.Pad'Position,
         District_CFG'Object_Size / Storage_Unit,
         District.Policy_Mask'Position,
         District.Owner_Player'Position,
         District.Name'Position,
         Transit_Line'Object_Size / Storage_Unit,
         Line.Stop_X'Position,
         Line.Stop_Y'Position,
         Line.Stop_Count'Position,
         Line.Transit_Mode'Position,
         Line.Headway_Budget_Pct'Position,
         Line.Owner_Player'Position,
         Line.Line_Color_RGBA'Position,
         Trade_Contract'Object_Size / Storage_Unit,
         Deal.Contract_ID'Position,
         Deal.Seller_Player'Position,
         Deal.Buyer_Player'Position,
         Deal.Required_Pipe_Mask'Position,
         Deal.Resource_Type'Position,
         Deal.Stance'Position,
         Deal.Breaker_Open'Position,
         Deal.Max_Units_Per_Month'Position,
         Deal.Price_Per_Unit'Position,
         Deal.Cancellation_Penalty'Position,
         Player_Attach_REQ'Object_Size / Storage_Unit,
         Request.Joining_Player_Slot'Position,
         Request.Target_Neighbor_Slot'Position,
         Request.Attach_Direction'Position,
         Request.Anchor_Chunk_X'Position,
         Request.Anchor_Chunk_Y'Position,
         Request.Initial_Span_Chunks'Position,
         Request.Pad'Position,
         Request.Mayor_Color_RGBA'Position,
         Remote_Cursor'Object_Size / Storage_Unit,
         Cursor.Cursor_Tile_X'Position,
         Cursor.Cursor_Tile_Y'Position,
         Cursor.Preview_End_X'Position,
         Cursor.Preview_End_Y'Position,
         Cursor.Active_Tool_Subtype'Position,
         Cursor.Player_Slot'Position,
         Cursor.Is_Dragging_Preview'Position,
         Route_Segment'Object_Size / Storage_Unit,
         Route.From_X'Position,
         Route.From_Y'Position,
         Route.To_X'Position,
         Route.To_Y'Position,
         Route.Volume'Position,
         Route.Mode'Position,
         Route.Wealth_Tier'Position,
         Civic_Budget'Object_Size / Storage_Unit,
         Civic.Tile_X'Position,
         Civic.Tile_Y'Position,
         Civic.Auto_Scale_Enabled'Position,
         Civic.Funding_Percent'Position);
   begin
      if Layout /= null and then Capacity >= Values'Length then
         declare
            Output : Layout_Array (Values'Range) with Import, Address => Layout.all'Address;
         begin
            Output := Values;
         end;
         if State.Terrain_Height (3, 7) = 16#5A# then
            State.Terrain_Height (3, 7) := 16#A5#;
         end if;
      end if;
      return Values'Length;
   end ABI_Test_Sizes;
end SC3K.Bridge;
