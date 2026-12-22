with SC3K.Types; use SC3K.Types;

package SC3K.Trade is
   function Border_Check_Links
     (State : City_State; Player_A, Player_B : Byte_Val) return Byte_Val;

   function Upsert_Contract
     (Meta : in out World_Meta; State : City_State; Deal : Trade_Contract)
      return Boolean;

   procedure Step_Trade
     (State : in out City_State; Meta : in out World_Meta;
      Mutated_Chunks : out Dirty_Bitset);
end SC3K.Trade;
