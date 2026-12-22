with Interfaces;

package SC3K.PRNG is
   pragma Preelaborate;

   type PRNG_State is record
      S0, S1, S2, S3 : Interfaces.Unsigned_64;
   end record;

   function SplitMix64
     (X : in out Interfaces.Unsigned_64) return Interfaces.Unsigned_64;

   function Seed_Sector
     (Global_Seed   : Interfaces.Unsigned_64;
      Current_Tick  : Interfaces.Unsigned_64;
      Chunk_Flat_ID : Interfaces.Unsigned_32) return PRNG_State;

   procedure Next_U64
     (State : in out PRNG_State;
      Value : out Interfaces.Unsigned_64);

   procedure Next_Range
     (State : in out PRNG_State;
      Bound : Interfaces.Unsigned_32;
      Value : out Interfaces.Unsigned_32);
end SC3K.PRNG;
