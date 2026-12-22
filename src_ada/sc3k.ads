with Interfaces;

package SC3K is
   pragma Preelaborate;

   Max_Size          : constant := 1024;
   Chunk_Size        : constant := 64;
   Grid_Chunks       : constant := Max_Size / Chunk_Size;
   Max_Players       : constant := 8;
   Max_Districts     : constant := 256;
   Max_Transit_Lines : constant := 128;
   Max_Line_Stops    : constant := 64;
   Max_Contracts     : constant := 64;

   type Tile_Coord  is range 0 .. Max_Size - 1;
   type Chunk_Coord is range 0 .. Grid_Chunks - 1;
   type Chunk_Flat  is range 0 .. Grid_Chunks * Grid_Chunks - 1;
   type Player_ID   is range 0 .. Max_Players - 1;

   type Ruleset_Profile is (Classic_SC3K, Hybrid_SC3500) with Size => 8;
   for Ruleset_Profile use (Classic_SC3K => 0, Hybrid_SC3500 => 1);

   type Chunk_Status is (Dormant, Halo_Passive, Owned_Active) with Size => 8;
   for Chunk_Status use (Dormant => 0, Halo_Passive => 1, Owned_Active => 2);

   subtype Byte_Val is Interfaces.Unsigned_8;
   subtype Word_Val is Interfaces.Unsigned_16;

   Owner_Unclaimed : constant Byte_Val := 16#FF#;
end SC3K;
