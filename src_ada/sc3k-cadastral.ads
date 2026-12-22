with Interfaces;
with SC3K.Types; use SC3K.Types;

package SC3K.Cadastral is
   function Has_Build_Authority
     (State : City_State; Player_Slot : Byte_Val; X, Y : Tile_Coord)
      return Boolean;
   procedure Refresh_Halo_Rings (State : in out City_State);
   procedure Mark_Chunk_Dirty (State : in out City_State; CY, CX : Chunk_Coord);
   procedure Generate_Initial_Canvas
     (State : in out City_State; Meta : in out World_Meta;
      Seed : Interfaces.Unsigned_64; Start_Span : Byte_Val := 2);
   procedure Embed_Classic_To_1024
     (State : in out City_State; Meta : in out World_Meta; Orig_Size : Word_Val);
   procedure Embed_Classic_To_1024_C
     (State : access City_State; Meta : access World_Meta; Orig_Size : Word_Val)
     with Export, Convention => C,
       External_Name => "sc3k_cadastral_embed_256_to_1024";
   function Quote_Price
     (State : City_State; Player_Slot, CY, CX : Byte_Val)
      return Interfaces.Integer_64;
   function Purchase
     (State : in out City_State; Meta : in out World_Meta;
      Player_Slot, CY, CX : Byte_Val) return Boolean;
   function Attach_Player
     (State : in out City_State; Meta : in out World_Meta;
      Req : Player_Attach_Req) return Boolean;
end SC3K.Cadastral;
