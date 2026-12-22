with Interfaces.C;
with SC3K.Types;

package SC3K.Transit is
   pragma Preelaborate;

   --  A zero stop count clears the entire line slot.
   function Upsert_Line
     (Meta : in out Types.World_Meta; Line_ID : Byte_Val;
      Line : Types.Transit_Line) return Boolean;

   procedure Step_Transit_Ridership
     (State : in out Types.City_State; Meta : in out Types.World_Meta);

   --  Emit routes in line and stop order, following X then Y from each origin.
   --  Volume is the line's current estimated daily ridership.
   function Query_Tile_Routes
     (State : Types.City_State; Meta : Types.World_Meta; X, Y : Word_Val;
      Out_Buf : access Types.Route_Segment;
      Max_Segments : Interfaces.C.size_t) return Interfaces.C.size_t;
end SC3K.Transit;
