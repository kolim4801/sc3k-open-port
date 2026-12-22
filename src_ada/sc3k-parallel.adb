with Ada.Exceptions; use Ada.Exceptions;
with System.Atomic_Operations.Exchange;

package body SC3K.Parallel is
   use type Interfaces.C.int;
   use type Interfaces.Unsigned_32;

   Max_Workers : constant := Worker_Count'Last - 1;
   Ring_Size : constant := 16;
   type Atomic_32 is new Interfaces.Unsigned_32 with Atomic;
   type Padded_Atomic_32 is record
      Value : aliased Atomic_32 := 0 with Atomic;
   end record with Alignment => 64, Size => 64 * 8;
   package Exchange_32 is new System.Atomic_Operations.Exchange
     (Atomic_32);

   procedure Memory_Barrier
     with Import, Convention => Intrinsic,
          External_Name => "__sync_synchronize";

   function Fetch_Add_32 (Ptr : System.Address; Val : Interfaces.Unsigned_32)
     return Interfaces.Unsigned_32
     with Import, Convention => Intrinsic,
          External_Name => "__sync_fetch_and_add_4";

   function Add_Fetch_32 (Ptr : System.Address; Val : Interfaces.Unsigned_32)
     return Interfaces.Unsigned_32
     with Import, Convention => Intrinsic,
          External_Name => "__sync_add_and_fetch_4";

   function Sub_Fetch_32 (Ptr : System.Address; Val : Interfaces.Unsigned_32)
     return Interfaces.Unsigned_32
     with Import, Convention => Intrinsic,
          External_Name => "__sync_sub_and_fetch_4";

   procedure Cpu_Relax
     with Import, Convention => C, External_Name => "sc3k_cpu_relax_c";

   function Futex_Wait_U32
     (Addr : System.Address; Expected, Timeout_Ms : Interfaces.Unsigned_32)
      return Interfaces.C.int
     with Import, Convention => C, External_Name => "sc3k_futex_wait_u32_c";

   procedure Futex_Wake_U32 (Addr : System.Address; Count : Interfaces.C.int)
     with Import, Convention => C, External_Name => "sc3k_futex_wake_u32_c";

   type Batch_Desc is record
      Epoch      : aliased Atomic_32 := 0 with Atomic;
      Fn         : Work_Fn := null;
      Ctx        : System.Address := System.Null_Address;
      Count      : Natural := 0;
      Stride     : Natural := 1;
      Next_Idx   : aliased Atomic_32 := 0 with Atomic;
      Items_Done : aliased Atomic_32 := 0 with Atomic;
      Users      : aliased Atomic_32 := 0 with Atomic;
   end record with Alignment => 64;

   type Worker_Slot is record
      --  0=active/futex, 2=ada_wait, 3=ada_woken
      Ada_State : aliased Atomic_32 := 0 with Atomic;
   end record with Alignment => 64, Size => 64 * 8;

   Slots        : array (1 .. Max_Workers) of Worker_Slot;
   Batches      : array (0 .. Ring_Size - 1) of Batch_Desc;
   Latest_Epoch : Padded_Atomic_32;
   Active_Limit : Padded_Atomic_32;
   Current_Workers : Worker_Count := 1 with Atomic;
   Active_Batch : aliased Atomic_32 := 0 with Atomic;
   Failure_Flag : aliased Atomic_32 := 0 with Atomic;

   protected Batch is
      procedure Clear_Failure;
      procedure Record_Failure (Error : Exception_Occurrence);
      procedure Check_Failure;
   private
      Failure : Exception_Occurrence;
   end Batch;

   procedure Run_Batch_Loop (Slot : Natural; Expected_Epoch : Atomic_32)
   is
      Unused_32 : Interfaces.Unsigned_32;
      pragma Unreferenced (Unused_32);
   begin
      Unused_32 := Add_Fetch_32 (Batches (Slot).Users'Address, 1);
      Memory_Barrier;
      if Batches (Slot).Epoch = Expected_Epoch then
         declare
            Fn        : constant Work_Fn := Batches (Slot).Fn;
            Ctx       : constant System.Address := Batches (Slot).Ctx;
            Count     : constant Natural := Batches (Slot).Count;
            Stride    : constant Natural := Batches (Slot).Stride;
            Claimed   : Interfaces.Unsigned_32;
            Start_Idx : Natural;
            End_Idx   : Natural;
            Done_Now  : Interfaces.Unsigned_32;
         begin
            if Fn /= null and then Count > 0 then
               loop
                  Claimed := Fetch_Add_32
                    (Batches (Slot).Next_Idx'Address,
                     Interfaces.Unsigned_32 (Stride));
                  exit when Claimed >= Interfaces.Unsigned_32 (Count);
                  Start_Idx := Natural (Claimed);
                  End_Idx := Start_Idx + Natural'Min
                    (Count - 1 - Start_Idx, Stride - 1);
                  for Index in Start_Idx .. End_Idx loop
                     begin
                        Fn (Ctx, Index);
                     exception
                        when Error : others =>
                           Batch.Record_Failure (Error);
                           Failure_Flag := 1;
                     end;
                  end loop;
                  Done_Now := Add_Fetch_32
                    (Batches (Slot).Items_Done'Address,
                     Interfaces.Unsigned_32 (End_Idx - Start_Idx + 1));
                  if Natural (Done_Now) >= Count then
                     Futex_Wake_U32 (Batches (Slot).Items_Done'Address, 1);
                  end if;
               end loop;
            end if;
         end;
      end if;
      Unused_32 := Sub_Fetch_32 (Batches (Slot).Users'Address, 1);
   end Run_Batch_Loop;

   protected body Batch is
      procedure Clear_Failure is
      begin
         Save_Occurrence (Failure, Null_Occurrence);
      end Clear_Failure;

      procedure Record_Failure (Error : Exception_Occurrence) is
      begin
         if Exception_Identity (Failure) = Null_Id then
            Save_Occurrence (Failure, Error);
         end if;
      end Record_Failure;

      procedure Check_Failure is
      begin
         Reraise_Occurrence (Failure);
      end Check_Failure;
   end Batch;

   task type Worker (Id : Positive) is
      entry Wake;
   end Worker;

   task body Worker is
      Local_Epoch : Atomic_32 := 0;
      Cur         : Atomic_32;
      Wait_Res    : Interfaces.C.int;
      Expected    : aliased Atomic_32;
      Dummy32     : Atomic_32;
      Slot        : Natural;
      pragma Unreferenced (Dummy32);
   begin
      loop
         loop
            for Spin in 1 .. 300 loop
               Cur := Latest_Epoch.Value;
               exit when Cur /= Local_Epoch
                 and then Id <= Natural (Active_Limit.Value);
               Cpu_Relax;
            end loop;
            Cur := Latest_Epoch.Value;
            exit when Cur /= Local_Epoch
              and then Id <= Natural (Active_Limit.Value);

            if Id <= Natural (Active_Limit.Value) then
               Wait_Res := Futex_Wait_U32
                 (Latest_Epoch.Value'Address,
                  Interfaces.Unsigned_32 (Local_Epoch), 50);
            else
               Wait_Res := 0;
            end if;
            Cur := Latest_Epoch.Value;
            exit when Cur /= Local_Epoch
              and then Id <= Natural (Active_Limit.Value);

            if Wait_Res = 0 or else Id > Natural (Active_Limit.Value) then
               Dummy32 := Exchange_32.Atomic_Exchange (Slots (Id).Ada_State, 2);
               Cur := Latest_Epoch.Value;
               if Cur /= Local_Epoch
                 and then Id <= Natural (Active_Limit.Value)
               then
                  Expected := 2;
                  if not Exchange_32.Atomic_Compare_And_Exchange
                    (Slots (Id).Ada_State, Expected, 0)
                  then
                     select
                        accept Wake;
                     or
                        terminate;
                     end select;
                     Dummy32 := Exchange_32.Atomic_Exchange
                       (Slots (Id).Ada_State, 0);
                  end if;
               else
                  select
                     accept Wake;
                  or
                     terminate;
                  end select;
                  Dummy32 := Exchange_32.Atomic_Exchange
                    (Slots (Id).Ada_State, 0);
               end if;
            end if;
            Cur := Latest_Epoch.Value;
            exit when Cur /= Local_Epoch
              and then Id <= Natural (Active_Limit.Value);
         end loop;
         Local_Epoch := Cur;
         Slot := Natural
           (Interfaces.Unsigned_32 (Cur)
            mod Interfaces.Unsigned_32 (Ring_Size));
         Run_Batch_Loop (Slot, Cur);
      end loop;
   end Worker;

   type Worker_Access is access all Worker;
   W1 : aliased Worker (1);
   W2 : aliased Worker (2);
   W3 : aliased Worker (3);
   W4 : aliased Worker (4);
   W5 : aliased Worker (5);
   W6 : aliased Worker (6);
   W7 : aliased Worker (7);
   W8 : aliased Worker (8);
   W9 : aliased Worker (9);
   W10 : aliased Worker (10);
   W11 : aliased Worker (11);
   W12 : aliased Worker (12);
   W13 : aliased Worker (13);
   W14 : aliased Worker (14);
   W15 : aliased Worker (15);
   Workers : constant array (1 .. Max_Workers) of Worker_Access :=
     [W1'Access, W2'Access, W3'Access, W4'Access, W5'Access,
      W6'Access, W7'Access, W8'Access, W9'Access, W10'Access,
      W11'Access, W12'Access, W13'Access, W14'Access, W15'Access];

   procedure Set_Worker_Count (Count : Worker_Count) is
   begin
      Current_Workers := Count;
   end Set_Worker_Count;

   procedure Set_Worker_Count_C (Count : Interfaces.C.int) is
   begin
      if Count < 1 then
         Set_Worker_Count (Worker_Count'First);
      elsif Count > 16 then
         Set_Worker_Count (Worker_Count'Last);
      else
         Set_Worker_Count (Worker_Count (Count));
      end if;
   end Set_Worker_Count_C;

   function Get_Worker_Count return Worker_Count is (Current_Workers);

   function Get_Worker_Count_C return Interfaces.C.int is
     (Interfaces.C.int (Get_Worker_Count));

   procedure Parallel_For
     (Count : Natural;
      Fn    : not null Work_Fn;
      Ctx   : System.Address)
   is
      NW : Positive;
      Lock_Expected : aliased Atomic_32;
   begin
      if Count = 0 then
         return;
      end if;
      NW := Positive (Current_Workers);
      if NW = 1 or else Count = 1 then
         for Index in 0 .. Count - 1 loop
            Fn (Ctx, Index);
         end loop;
         return;
      end if;

      loop
         Lock_Expected := 0;
         exit when Exchange_32.Atomic_Compare_And_Exchange
           (Active_Batch, Lock_Expected, 1);
      end loop;
      begin
         declare
            Used : constant Positive := Positive'Min (NW, Count);
            New_Epoch : Atomic_32;
            Slot : Natural;
            Expected : aliased Atomic_32;
            Dummy32 : Atomic_32;
            Done_Count : Atomic_32;
            Wait_Spins : Natural;
            Unused_Wait : Interfaces.C.int;
            pragma Unreferenced (Dummy32, Unused_Wait);
         begin
            New_Epoch := Latest_Epoch.Value + 1;
            if New_Epoch = 0 then
               New_Epoch := 1;
            end if;
            Slot := Natural
              (Interfaces.Unsigned_32 (New_Epoch)
               mod Interfaces.Unsigned_32 (Ring_Size));

            --  Invalidate the slot before waiting for its current users.
            Batches (Slot).Epoch := 0;
            Memory_Barrier;
            while Batches (Slot).Users /= 0 loop
               Cpu_Relax;
            end loop;

            Batches (Slot).Fn := Fn;
            Batches (Slot).Ctx := Ctx;
            Batches (Slot).Count := Count;
            Batches (Slot).Stride :=
              (if Count >= Used * 8 then 2 else 1);
            Batches (Slot).Next_Idx := 0;
            Batches (Slot).Items_Done := 0;
            Memory_Barrier;
            Batches (Slot).Epoch := New_Epoch;
            Dummy32 := Exchange_32.Atomic_Exchange
              (Active_Limit.Value, Atomic_32 (Used - 1));
            Dummy32 := Exchange_32.Atomic_Exchange
              (Latest_Epoch.Value, New_Epoch);

            Futex_Wake_U32
              (Latest_Epoch.Value'Address, Interfaces.C.int (Used - 1));
            for W in 1 .. Used - 1 loop
               if Slots (W).Ada_State = 2 then
                  Expected := 2;
                  if Exchange_32.Atomic_Compare_And_Exchange
                    (Slots (W).Ada_State, Expected, 3)
                  then
                     Workers (W).Wake;
                  end if;
               end if;
            end loop;
            Run_Batch_Loop (Slot, New_Epoch);
            Wait_Spins := 0;
            loop
               Done_Count := Batches (Slot).Items_Done;
               exit when Natural (Done_Count) >= Count;
               if Wait_Spins < 150 then
                  Cpu_Relax;
                  Wait_Spins := Wait_Spins + 1;
               else
                  Unused_Wait := Futex_Wait_U32
                    (Batches (Slot).Items_Done'Address,
                     Interfaces.Unsigned_32 (Done_Count), 10);
               end if;
            end loop;
            Memory_Barrier;
            if Failure_Flag /= 0 then
               Batch.Check_Failure;
            end if;
         end;
      exception
         when others =>
            if Failure_Flag /= 0 then
               Failure_Flag := 0;
               Batch.Clear_Failure;
            end if;
            Active_Batch := 0;
            raise;
      end;
      Active_Batch := 0;
   end Parallel_For;
end SC3K.Parallel;
