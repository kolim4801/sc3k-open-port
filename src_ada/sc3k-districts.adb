package body SC3K.Districts is
   Neutral_Permille                : constant Natural := 1_000;
   Filtered_Pollution_Permille     : constant Natural := 700;
   Free_Transit_Ridership_Permille : constant Natural := 1_250;

   --  Tuning values for effects without a specified magnitude.
   Nightlife_Crime_Permille      : constant Natural := 1_100;
   Free_Transit_Traffic_Permille : constant Natural := 950;
   Tech_Tax_Delta_Bps           : constant Integer := -100;
   Green_Filter_Tax_Delta_Bps   : constant Integer := 50;
   Green_Filter_Land_Bonus      : constant Integer := 5;

   function Effective_Mask
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Unsigned_32
   is
      District_Index : constant Natural := Natural (District_ID);
      Citywide_Mask  : constant Unsigned_32 := Meta.Districts (0).Policy_Mask;
   begin
      if District_Index in 1 .. Max_Districts - 1 then
         return Citywide_Mask or Meta.Districts (District_Index).Policy_Mask;
      end if;
      return Citywide_Mask;
   end Effective_Mask;

   function Policy_Active
     (Meta : Types.World_Meta; District_ID : Byte_Val; Flag : Unsigned_32)
      return Boolean is
     ((Effective_Mask (Meta, District_ID) and Flag) /= SC3K_POLICY_NONE);

   function Allows_Heavy_Traffic
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean is
     (not Policy_Active (Meta, District_ID, SC3K_POLICY_HEAVY_TRUCK_BAN));

   function Allows_Highrise
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean is
     (not Policy_Active (Meta, District_ID, SC3K_POLICY_HIGHRISE_BAN));

   function Pollution_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural is
     (if Policy_Active (Meta, District_ID, SC3K_POLICY_GREEN_FILTER)
      then Filtered_Pollution_Permille else Neutral_Permille);

   function Crime_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural is
     (if Policy_Active (Meta, District_ID, SC3K_POLICY_NIGHTLIFE_TOURISM)
      then Nightlife_Crime_Permille else Neutral_Permille);

   function Traffic_Factor_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural is
     (if Is_Free_Transit (Meta, District_ID)
      then Free_Transit_Traffic_Permille else Neutral_Permille);

   function Ridership_Bonus_Permille
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Natural is
     (if Is_Free_Transit (Meta, District_ID)
      then Free_Transit_Ridership_Permille else Neutral_Permille);

   function Tax_Rate_Delta_Bps
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Integer
   is
      Mask : constant Unsigned_32 := Effective_Mask (Meta, District_ID);
   begin
      return
        (if (Mask and SC3K_POLICY_TECH_TAX_HAVEN) /= SC3K_POLICY_NONE
         then Tech_Tax_Delta_Bps else 0) +
        (if (Mask and SC3K_POLICY_GREEN_FILTER) /= SC3K_POLICY_NONE
         then Green_Filter_Tax_Delta_Bps else 0);
   end Tax_Rate_Delta_Bps;

   function Land_Value_Bonus
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Integer is
     (if Policy_Active (Meta, District_ID, SC3K_POLICY_GREEN_FILTER)
      then Green_Filter_Land_Bonus else 0);

   function Is_Free_Transit
     (Meta : Types.World_Meta; District_ID : Byte_Val) return Boolean is
     (Policy_Active (Meta, District_ID, SC3K_POLICY_FREE_TRANSIT));
end SC3K.Districts;
