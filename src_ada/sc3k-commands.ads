with Interfaces; use Interfaces;
with SC3K.Types; use SC3K.Types;

package SC3K.Commands is
   function Apply_Command
     (State : in out City_State; Meta : in out World_Meta;
      Cmd : Tool_Command) return Integer_64;
end SC3K.Commands;
