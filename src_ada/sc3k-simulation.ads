with Interfaces;
with Interfaces.C;
with SC3K.Types; use SC3K.Types;

package SC3K.Simulation is
   procedure Settle_Classic_YTD (Meta : in out World_Meta);
   procedure Reset_Classic_Budget (Meta : in out World_Meta);

   procedure Reset_Classic_Budget_C (Meta : access World_Meta)
     with Export, Convention => C, External_Name => "sc3k_sim_reset_classic_budget_c";

   function Set_Classic_Budget_C
     (Meta               : access World_Meta;
      R_Inc, C_Inc, I_Inc : Interfaces.Unsigned_64;
      R_Tax, C_Tax, I_Tax : Byte_Val;
      Sim_R, Sim_C, Sim_I : Interfaces.Unsigned_64;
      Net_Fixed_Cost     : Interfaces.Integer_64;
      Initial_YTD        : Interfaces.Integer_64;
      Start_Day_0        : Word_Val) return Interfaces.C.C_bool
     with Export, Convention => C, External_Name => "sc3k_sim_set_classic_budget_c";

   function Has_Classic_Budget (Meta : World_Meta) return Boolean;
   function Is_Classic_Month_End (Meta : World_Meta) return Boolean;
   function Get_Classic_YTD_C
     (Meta : access constant World_Meta) return Interfaces.Integer_64
     with Export, Convention => C, External_Name => "sc3k_sim_get_classic_ytd_c";

   function Classic_Budget_Hash (Meta : World_Meta) return Interfaces.Unsigned_64;

   function Has_Build_Authority
     (State       : City_State;
      Player_Slot : Byte_Val;
      Y, X        : Tile_Coord) return Boolean with Inline;

   procedure Step_Diffusion_And_Land_Value
     (Prev : in     City_State;
      Next : in out City_State;
      Meta : in     World_Meta;
      Copy_Utility : Boolean := True);
   procedure Step_Diffusion_And_Economy
     (Prev           : in     Types.City_State;
      Next           : in out Types.City_State;
      Meta           : in out Types.World_Meta;
      Mutated_Chunks :    out Types.Dirty_Bitset;
      Copy_Utility   : in     Boolean := True);
   procedure Step_Economy_And_Growth
     (State          : in out City_State;
      Meta           : in out World_Meta;
      Mutated_Chunks :    out Dirty_Bitset);
end SC3K.Simulation;
