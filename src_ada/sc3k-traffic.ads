with Interfaces;
with Interfaces.C;
with SC3K.Types;

package SC3K.Traffic is
   procedure Reset_Cache;

   --  The traffic cache belongs to the world being stepped by the caller.
   procedure Step_Traffic
     (Prev           : in     Types.City_State;
      Next           : in out Types.City_State;
      Meta           : in out Types.World_Meta;
      Cleared_Chunks :    out Types.Dirty_Bitset);

   function Active_Commuter_Count return Interfaces.Unsigned_64
     with Export, Convention => C,
          External_Name => "sc3k_traffic_active_commuters";

   function Query_Tile_Routes
     (State : Types.City_State; Meta : Types.World_Meta; X, Y : Word_Val;
      Out_Buf : access Types.Route_Segment;
      Max_Segments : Interfaces.C.size_t) return Interfaces.C.size_t;
end SC3K.Traffic;
