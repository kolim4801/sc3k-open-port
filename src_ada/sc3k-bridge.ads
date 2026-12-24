with Interfaces; use Interfaces;
with Interfaces.C; use Interfaces.C;
with SC3K.Types; use SC3K.Types;

package SC3K.Bridge is
   procedure Sim_Init
     (State : access City_State; Meta : access World_Meta;
      Seed : Unsigned_64; Ruleset : Byte_Val)
     with Export, Convention => C, External_Name => "sc3k_sim_init";

   procedure Sim_Step_Tick
     (Prev : access constant City_State; Next : access City_State;
      Meta : access World_Meta)
     with Export, Convention => C, External_Name => "sc3k_sim_step_tick";

   function Sim_Apply_Command
     (State : access City_State; Meta : access World_Meta;
      Cmd : access constant Tool_Command) return Integer_64
     with Export, Convention => C, External_Name => "sc3k_sim_apply_command";

   procedure Embed_Classic_To_1024_C
     (State : access City_State; Meta : access World_Meta; Orig_Size : Word_Val)
     with Export, Convention => C,
       External_Name => "sc3k_cadastral_embed_256_to_1024";

   function Cadastral_Quote_Price
     (State : access constant City_State; Player_Slot, CY, CX : Byte_Val)
      return Integer_64
     with Export, Convention => C, External_Name => "sc3k_cadastral_quote_price";

   function Cadastral_Purchase
     (State : access City_State; Meta : access World_Meta;
      Player_Slot, CY, CX : Byte_Val) return C_bool
     with Export, Convention => C, External_Name => "sc3k_cadastral_purchase";

   function Cadastral_Attach_Player
     (State : access City_State; Meta : access World_Meta;
      Req : access constant Player_Attach_Req) return C_bool
     with Export, Convention => C, External_Name => "sc3k_cadastral_attach_player";

   function Border_Check_Links
     (State : access constant City_State; Player_A, Player_B : Byte_Val)
      return Byte_Val
     with Export, Convention => C, External_Name => "sc3k_border_check_links";

   function Trade_Upsert_Contract
     (Meta : access World_Meta; State : access constant City_State;
      Deal : access constant Trade_Contract) return C_bool
     with Export, Convention => C, External_Name => "sc3k_trade_upsert_contract";

   function Transit_Upsert_Line
     (Meta : access World_Meta; Line_ID : Byte_Val;
      Line : access constant Transit_Line) return C_bool
     with Export, Convention => C, External_Name => "sc3k_transit_upsert_line";

   function Query_Tile_Routes
     (State : access constant City_State; X, Y : Word_Val;
      Out_Buf : access Route_Segment; Max_Segments : size_t) return size_t
     with Export, Convention => C, External_Name => "sc3k_query_tile_routes";

   function Sim_Hash_State
     (State : access constant City_State; Meta : access constant World_Meta)
      return Unsigned_64
     with Export, Convention => C, External_Name => "sc3k_sim_hash_state";

   -- Returns the required entry count. Writes the layout and sentinel when
   -- Capacity is sufficient and Terrain_Height (3, 7) contains 16#5A#.
   function ABI_Test_Sizes
     (State : access City_State; Meta : access constant World_Meta;
      Layout : access size_t; Capacity : size_t) return size_t
     with Export, Convention => C, External_Name => "sc3k_abi_test_sizes";
end SC3K.Bridge;
