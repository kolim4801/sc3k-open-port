with Interfaces; use Interfaces;
with SC3K.Types;

package SC3K.Districts is
   pragma Preelaborate;

   --  Match sc3k_district_policy_mask_t in include/sc3k_bridge.h.
   SC3K_POLICY_NONE             : constant Unsigned_32 := 0;
   SC3K_POLICY_HEAVY_TRUCK_BAN   : constant Unsigned_32 := 2 ** 0;
   SC3K_POLICY_HIGHRISE_BAN      : constant Unsigned_32 := 2 ** 1;
   SC3K_POLICY_TECH_TAX_HAVEN    : constant Unsigned_32 := 2 ** 2;
   SC3K_POLICY_FREE_TRANSIT      : constant Unsigned_32 := 2 ** 3;
   SC3K_POLICY_GREEN_FILTER      : constant Unsigned_32 := 2 ** 4;
   SC3K_POLICY_NIGHTLIFE_TOURISM : constant Unsigned_32 := 2 ** 5;

   --  District 0 supplies the citywide flags and is the fallback.
   function Effective_Mask
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Unsigned_32
     with Global => null;

   --  True when any requested bit is set.
   function Policy_Active
     (Meta : Types.World_Meta; District_ID : Byte_Val; Flag : Unsigned_32)
      return Boolean with Global => null;

   function Allows_Heavy_Traffic
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean
     with Global => null;

   function Allows_Highrise
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean
     with Global => null;

   --  All permille results are multipliers with a neutral value of 1000.
   --  Apply Pollution_Factor_Permille to industrial emissions.
   function Pollution_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural
     with Global => null;

   function Crime_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural
     with Global => null;

   --  Applies to road demand. Use Allows_Heavy_Traffic to check truck access.
   function Traffic_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural
     with Global => null;

   function Ridership_Bonus_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural
     with Global => null;

   --  Policy adjustment for clean high-tech industry, in basis points.
   function Tax_Rate_Delta_Bps
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Integer
     with Global => null;

   function Land_Value_Bonus
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Integer
     with Global => null;

   function Is_Free_Transit
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean
     with Global => null;
end SC3K.Districts;
