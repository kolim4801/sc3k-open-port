with Interfaces.C;
with System;

package SC3K.Parallel is
   subtype Worker_Count is Positive range 1 .. 16;
   type Work_Fn is access procedure (Ctx : System.Address; Index : Natural);

   -- The calling thread counts as a worker.
   procedure Set_Worker_Count (Count : Worker_Count);
   procedure Set_Worker_Count_C (Count : Interfaces.C.int)
     with Export, Convention => C,
          External_Name => "sc3k_parallel_set_workers";
   function Get_Worker_Count return Worker_Count;
   function Get_Worker_Count_C return Interfaces.C.int
     with Export, Convention => C,
          External_Name => "sc3k_parallel_get_workers";

   -- Dispatch indices 0 .. Count - 1 and wait for every invocation to finish.
   -- Callbacks may run concurrently and must not reenter the pool.
   procedure Parallel_For
     (Count : Natural;
      Fn    : not null Work_Fn;
      Ctx   : System.Address);
end SC3K.Parallel;
