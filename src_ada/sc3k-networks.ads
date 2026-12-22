with SC3K.Types;

package SC3K.Networks is
   Power_Source_ID : constant Word_Val := 16#3001#;
   Water_Source_ID : constant Word_Val := 16#3002#;
   Fire_Station_ID : constant Word_Val := 16#3003#;
   Police_Station_ID : constant Word_Val := 16#3004#;
   Hospital_ID : constant Word_Val := 16#3005#;
   School_ID : constant Word_Val := 16#3006#;

   procedure Run_Power_And_Water_Floodfill
     (State : in out Types.City_State; Meta : in out Types.World_Meta);
   procedure Run_Floodfill_C
     (State : access Types.City_State; Meta : access Types.World_Meta)
     with Export, Convention => C,
       External_Name => "sc3k_networks_run_floodfill_c";

   procedure Compute_Service_Reach
     (State          : in out Types.City_State;
      Active_Size    : Word_Val;
      From_Floodfill : Boolean := False);
end SC3K.Networks;
