with Interfaces; use Interfaces;
with Interfaces.C;
with SC3K.Types; use SC3K.Types;

package SC3K.Civic is
   Max_Civic_Buildings : constant := 256;

   procedure Reset_All;
   procedure Shift_All (Offset : Natural);
   procedure Register_Station
     (X, Y : Tile_Coord; Owner : Byte_Val; Building_ID : Word_Val);
   procedure Unregister_Station (X, Y : Tile_Coord);
   function Set_Budget (Cfg : Civic_Budget) return Boolean;
   function Get_Budget (X, Y : Word_Val; Out_Cfg : out Civic_Budget)
     return Boolean;
   function Active_Count return Natural;
   procedure Step_Civic_Budgets
     (State : in out City_State; Meta : in out World_Meta);
   function Civic_Hash return Unsigned_64;

   function Set_Budget_C (Cfg : access constant Civic_Budget)
     return Interfaces.C.C_bool
     with Export, Convention => C, External_Name => "sc3k_civic_set_budget";
   function Get_Budget_C
     (X, Y : Word_Val; Out_Cfg : access Civic_Budget)
     return Interfaces.C.C_bool
     with Export, Convention => C, External_Name => "sc3k_civic_get_budget";
   function Active_Count_C return Interfaces.C.size_t
     with Export, Convention => C, External_Name => "sc3k_civic_count";
end SC3K.Civic;
