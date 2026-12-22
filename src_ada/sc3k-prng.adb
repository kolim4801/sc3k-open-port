with Interfaces;

package body SC3K.PRNG is
   use type Interfaces.Unsigned_32;
   use type Interfaces.Unsigned_64;

   function SplitMix64
     (X : in out Interfaces.Unsigned_64) return Interfaces.Unsigned_64
   is
      Z : Interfaces.Unsigned_64;
   begin
      X := X + 16#9E3779B97F4A7C15#;
      Z := X;
      Z := (Z xor Interfaces.Shift_Right (Z, 30)) * 16#BF58476D1CE4E5B9#;
      Z := (Z xor Interfaces.Shift_Right (Z, 27)) * 16#94D049BB133111EB#;
      return Z xor Interfaces.Shift_Right (Z, 31);
   end SplitMix64;

   function Seed_Sector
     (Global_Seed   : Interfaces.Unsigned_64;
      Current_Tick  : Interfaces.Unsigned_64;
      Chunk_Flat_ID : Interfaces.Unsigned_32) return PRNG_State
   is
      Seed : Interfaces.Unsigned_64 :=
        Global_Seed xor Current_Tick xor Interfaces.Unsigned_64 (Chunk_Flat_ID);
      State : PRNG_State;
   begin
      State.S0 := SplitMix64 (Seed);
      State.S1 := SplitMix64 (Seed);
      State.S2 := SplitMix64 (Seed);
      State.S3 := SplitMix64 (Seed);
      if (State.S0 or State.S1 or State.S2 or State.S3) = 0 then
         State.S0 := 1;
      end if;
      return State;
   end Seed_Sector;

   procedure Next_U64
     (State : in out PRNG_State;
      Value : out Interfaces.Unsigned_64)
   is
      T : constant Interfaces.Unsigned_64 :=
        Interfaces.Shift_Left (State.S1, 17);
   begin
      Value := Interfaces.Rotate_Left (State.S1 * 5, 7) * 9;
      State.S2 := State.S2 xor State.S0;
      State.S3 := State.S3 xor State.S1;
      State.S1 := State.S1 xor State.S2;
      State.S0 := State.S0 xor State.S3;
      State.S2 := State.S2 xor T;
      State.S3 := Interfaces.Rotate_Left (State.S3, 45);
   end Next_U64;

   procedure Next_Range
     (State : in out PRNG_State;
      Bound : Interfaces.Unsigned_32;
      Value : out Interfaces.Unsigned_32)
   is
      Random    : Interfaces.Unsigned_64;
      Product   : Interfaces.Unsigned_64;
      Low       : Interfaces.Unsigned_32;
      Threshold : Interfaces.Unsigned_32;
   begin
      if Bound = 0 then
         Value := 0;
         return;
      end if;

      Threshold := (-Bound) mod Bound;
      loop
         Next_U64 (State, Random);
         Product := Interfaces.Shift_Right (Random, 32) *
           Interfaces.Unsigned_64 (Bound);
         Low := Interfaces.Unsigned_32 (Product and 16#FFFF_FFFF#);
         exit when Low >= Threshold;
      end loop;
      Value := Interfaces.Unsigned_32 (Interfaces.Shift_Right (Product, 32));
   end Next_Range;
end SC3K.PRNG;
