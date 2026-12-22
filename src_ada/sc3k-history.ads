with Interfaces; use Interfaces;
with Interfaces.C;
with SC3K.Types; use SC3K.Types;

package SC3K.History is
   Max_Steps  : constant := 256;
   Max_Deltas : constant := 131_072;

   type Tile_Snapshot is record
      X, Y                                  : Word_Val;
      Height, Zone, Wealth, Road, Util, District : Byte_Val;
      Building, Ghost, Built_Month          : Word_Val;
   end record;

   type Step_Header is record
      Player           : Byte_Val;
      Cost_Delta       : Integer_64;
      Start_Idx        : Natural;
      Count            : Natural;
      Sequence_ID      : Unsigned_64;
      Tick_At_Step     : Unsigned_64;
      Prev_Net_Dirty   : Byte_Val;
      Prev_Chunk_Dirty : Dirty_Bitset;
      Valid            : Boolean;
   end record;

   procedure Reset_All;
   procedure Begin_Step (State : City_State; Meta : World_Meta; Player : Byte_Val);
   procedure Record_Tile_Before (State : City_State; X, Y : Tile_Coord);
   procedure Commit_Step (Cost_Delta : Integer_64);
   function Undo_Last
     (State : in out City_State; Meta : in out World_Meta; Player : Byte_Val)
      return Boolean;
   function Last_Undone_Chunks return Dirty_Bitset;
   function Undo_Last_C
     (State : access City_State; Meta : access World_Meta; Player : Byte_Val)
      return Interfaces.C.C_bool
     with Export, Convention => C, External_Name => "sc3k_history_undo_last";

   --  Costs of coexisting infrastructure are added; road classes use the
   --  highest applicable class. Special building prices are fixed below.
   function Tile_Build_Cost
     (State : City_State; X, Y : Tile_Coord) return Integer_64;
   function Tile_Refund
     (State : City_State; X, Y : Tile_Coord; Current_Month : Word_Val)
      return Integer_64;
end SC3K.History;
