with Interfaces; use Interfaces;
with SC3K.Types; use SC3K.Types;

package SC3K.Blueprints is
   Max_Blueprints : constant := 16;
   Max_Dim        : constant := 16;

   function Encode_Ghost_Zone (Zone : Byte_Val) return Word_Val;
   function Encode_Ghost_Road (Road : Byte_Val) return Word_Val;
   function Encode_Ghost_Util (Util : Byte_Val) return Word_Val;
   function Encode_Ghost_Building (Building : Word_Val) return Word_Val;

   procedure Register_Blueprint_C
     (Slot : Byte_Val; W, H : Word_Val;
      Zones, Roads, Utils : access constant Byte_Val;
      Buildings : access constant Word_Val)
     with Export, Convention => C, External_Name => "sc3k_blueprint_register";

   function Stamp_Blueprint
     (State : in out City_State; Meta : in out World_Meta;
      Cmd : Tool_Command; Cost_Out : out Integer_64) return Boolean;
end SC3K.Blueprints;
