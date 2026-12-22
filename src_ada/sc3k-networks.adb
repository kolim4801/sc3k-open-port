with Interfaces; use Interfaces;
with Interfaces.C;
with SC3K.Parallel;
with System;

package body SC3K.Networks is
   type Active_Row_Map is array (0 .. 15) of Unsigned_64
     with Convention => C;
   type Word_Row is array (-1 .. 22) of Unsigned_64;
   type Bit_Plane is array (-1 .. 1024) of Word_Row
     with Alignment => 64;
   Cond_Power, Cond_Water, Reach_Power, Reach_Water : Bit_Plane := (others => (others => 0));

   type Compact_Bit_Plane is array (0 .. 1023, 0 .. 15) of Unsigned_64
     with Convention => C, Alignment => 64;
   Old_Power, Old_Water : Compact_Bit_Plane := (others => (others => 0));

   type Row_Flags is array (0 .. 1023) of Byte_Val
     with Convention => C, Alignment => 64;
   Row_Power_Nonzero, Row_Water_Nonzero : Row_Flags;
   Pow_Src_Map, Wat_Src_Map : Active_Row_Map;
   Pow_Borders_Open, Wat_Borders_Open : Boolean := True;
   type Border_Array is array (0 .. 15, 0 .. 15) of Boolean;
   Row_Border_V_Pow, Col_Border_H_Pow, Row_Border_V_Wat, Col_Border_H_Wat :
     Border_Array := (others => (others => False));

   type Block_Type is array (Byte_Val, Byte_Val) of Boolean;
   Power_Blocked, Water_Blocked : Block_Type;

   type Tile_Queue_Type is array (0 .. Max_Size * Max_Size - 1) of Natural
     range 0 .. Max_Size * Max_Size - 1;
   type Stamp_Grid is array (Tile_Coord, Tile_Coord) of Unsigned_32;
   type Distance_Grid is array (Tile_Coord, Tile_Coord) of Byte_Val;
   Tile_Queue : Tile_Queue_Type;
   Distance_Stamp : Stamp_Grid := (others => (others => 0));
   Distance_Val : Distance_Grid;
   Current_Gen : Unsigned_32 := 1;

   Station_Y, Station_X : array (0 .. 255, 0 .. 15) of Word_Val
     with Convention => C;
   Station_Kind_Arr : array (0 .. 255, 0 .. 15) of Byte_Val
     with Convention => C;
   Chunk_Station_Cnt : array (0 .. 255) of Unsigned_32 := (others => 0)
     with Convention => C;
   Had_Service_Reach : Boolean := False;

   function Is_Power_Source (ID : Word_Val) return Boolean is
     (ID in 16#00C8# .. 16#00CF# or else ID = 16#1388# or else
      ID = 16#272D# or else ID in 16#2700# .. 16#273F# or else
      ID in 16#0100# .. 16#011F# or else ID in 16#0200# .. 16#021F# or else
      ID = 16#0047# or else ID = 16#0E01# or else ID = Power_Source_ID);

   function Is_Water_Source (ID : Word_Val) return Boolean is
     (ID = Water_Source_ID or else ID in 16#00EA# .. 16#00F4# or else
      ID = 16#1398# or else ID in 16#2D58# .. 16#2D75# or else
      ID in 16#2730# .. 16#273F#);

   function Station_Kind (ID : Word_Val) return Natural is
   begin
      if ID = Fire_Station_ID or else ID = 16#00D3# then
         return 0;
      elsif ID = Police_Station_ID or else ID = 16#00D2# then
         return 1;
      elsif ID = Hospital_ID or else ID = 16#00D1# then
         return 2;
      elsif ID = School_ID or else ID = 16#00D4# or else
        ID = 16#00D6# or else ID = 16#00F5# or else ID = 16#1F94#
      then
         return 3;
      end if;
      return 4;
   end Station_Kind;

   type Chunk_List is array (0 .. 255) of Natural;
   type Flood_Ctx is record
      State_Ptr : System.Address;
      Limit : Natural;
      Active_Chunks : Chunk_List;
   end record;

   type Spread_Table is array (0 .. 255) of Unsigned_64;
   function Make_Spread (Value : Unsigned_64) return Spread_Table is
      Result : Spread_Table := (others => 0);
   begin
      for I in Result'Range loop
         for K in 0 .. 7 loop
            if (I / 2 ** K) mod 2 /= 0 then
               Result (I) := Result (I) or Shift_Left (Value, K * 8);
            end if;
         end loop;
      end loop;
      return Result;
   end Make_Spread;
   Power_Spread : constant Spread_Table := Make_Spread (1);
   Water_Spread : constant Spread_Table := Make_Spread (2);
   High_Bits : constant Unsigned_64 := 16#8080_8080_8080_8080#;
   Low_Bits : constant Unsigned_64 := 16#7F7F_7F7F_7F7F_7F7F#;
   Useful_U : constant Unsigned_64 := 16#2727_2727_2727_2727#;
   Output_Bits : constant Unsigned_64 := 16#0303_0303_0303_0303#;

   function Byte_Mask (V : Unsigned_64) return Unsigned_64 is
      M : constant Unsigned_64 := (V or ((V and Low_Bits) + Low_Bits)) and High_Bits;
   begin
      return Shift_Right (Shift_Right (M, 7) * 16#0102_0408_1020_4080#, 56);
   end Byte_Mask;
   pragma Inline (Byte_Mask);

   function Mask16_4 (V : Unsigned_64) return Unsigned_64 is
      M : constant Unsigned_64 :=
        (V or ((V and 16#7FFF_7FFF_7FFF_7FFF#) +
          16#7FFF_7FFF_7FFF_7FFF#)) and 16#8000_8000_8000_8000#;
   begin
      return Shift_Right (Shift_Right (M, 15) * 16#0001_0002_0004_0008#, 48) and 15;
   end Mask16_4;
   pragma Inline (Mask16_4);

   procedure Pack_Row_Strip_SIMD
     (State_Ptr : System.Address;
      CY : Interfaces.C.int;
      Cond_Power_R0C0, Cond_Water_R0C0,
      Reach_Power_R0C0, Reach_Water_R0C0 : System.Address;
      Bitplane_Stride : Interfaces.C.int;
      Old_Power_R0C0, Old_Water_R0C0, Row_Power_NZ, Row_Water_NZ,
      Pow_Src_Map_Ptr, Wat_Src_Map_Ptr, Station_Y_Ptr, Station_X_Ptr,
      Station_Kind_Ptr, Station_Cnt_Ptr : System.Address)
     with Import, Convention => C, External_Name => "sc3k_networks_pack_row_strip_c";

   procedure Unpack_Row_Strip_SIMD
     (State_Ptr        : System.Address;
      CY               : Interfaces.C.int;
      Reach_Power_R0C0 : System.Address;
      Reach_Water_R0C0 : System.Address;
      Bitplane_Stride  : Interfaces.C.int;
      Old_Power_R0C0   : System.Address;
      Old_Water_R0C0   : System.Address)
     with Import, Convention => C, External_Name => "sc3k_networks_unpack_row_strip_c";

   procedure Pack_Strip_Work (Ctx : System.Address; Index : Natural) is
      State_Ptr : constant System.Address with Import, Address => Ctx;
   begin
      Pack_Row_Strip_SIMD
        (State_Ptr, Interfaces.C.int (Index),
         Cond_Power (0) (0)'Address, Cond_Water (0) (0)'Address,
         Reach_Power (0) (0)'Address, Reach_Water (0) (0)'Address,
         Interfaces.C.int (24), Old_Power (0, 0)'Address, Old_Water (0, 0)'Address,
         Row_Power_Nonzero (0)'Address, Row_Water_Nonzero (0)'Address,
         Pow_Src_Map (0)'Address, Wat_Src_Map (0)'Address,
         Station_Y (0, 0)'Address, Station_X (0, 0)'Address,
         Station_Kind_Arr (0, 0)'Address, Chunk_Station_Cnt (0)'Address);
   end Pack_Strip_Work;

   procedure Unpack_Strip_Work (Ctx : System.Address; Index : Natural) is
      State_Ptr : constant System.Address with Import, Address => Ctx;
   begin
      Unpack_Row_Strip_SIMD
        (State_Ptr, Interfaces.C.int (Index),
         Reach_Power (0) (0)'Address, Reach_Water (0) (0)'Address,
         Interfaces.C.int (24), Old_Power (0, 0)'Address, Old_Water (0, 0)'Address);
   end Unpack_Strip_Work;

   function Pack_High_ID_Group
     (State : Types.City_State; Y, X : Natural; Limit_X : Natural;
      Chunk : Natural; Count : in out Natural) return Unsigned_64
   with No_Inline
   is
      L_CP, L_CW, L_RP, L_RW, L_OP, L_OW : Unsigned_64 := 0;
      T_Y : constant Tile_Coord := Tile_Coord (Y);
   begin
      for K in 0 .. 7 loop
         if X + K < Limit_X then
            declare
               TX : constant Tile_Coord := Tile_Coord (X + K);
               ID : constant Word_Val := State.Building_ID (T_Y, TX);
               U : constant Byte_Val := State.Utility_Mask (T_Y, TX);
               Z : constant Byte_Val := State.Zone_Type (T_Y, TX);
               R : constant Byte_Val := State.Road_Flags (T_Y, TX);
               Bit : constant Unsigned_64 := Shift_Left (Unsigned_64'(1), K);
               Kind : constant Natural := Station_Kind (ID);
            begin
               if Z /= 0 or else ID /= 0 or else R /= 0 or else (U and 16#21#) /= 0 then
                  L_CP := L_CP or Bit;
               end if;
               if (U and 4) /= 0 or else Z /= 0 or else ID /= 0 then
                  L_CW := L_CW or Bit;
               end if;
               if Kind < 4 and then Count < 16 then
                  Station_Y (Chunk, Count) := Word_Val (T_Y);
                  Station_X (Chunk, Count) := Word_Val (TX);
                  Station_Kind_Arr (Chunk, Count) := Byte_Val (Kind);
                  Count := Count + 1;
               end if;
               if (U and 1) /= 0 then L_OP := L_OP or Bit; end if;
               if (U and 2) /= 0 then L_OW := L_OW or Bit; end if;
               if Is_Power_Source (ID) then L_RP := L_RP or Bit; end if;
               if Is_Water_Source (ID) then L_RW := L_RW or Bit; end if;
            end;
         end if;
      end loop;
      return L_CP or Shift_Left (L_CW, 8) or Shift_Left (L_RP, 16) or
        Shift_Left (L_RW, 24) or Shift_Left (L_OP, 32) or Shift_Left (L_OW, 40);
   end Pack_High_ID_Group;


   procedure Pack_Chunk_Bounded
     (State : Types.City_State; Limit : Natural; CY : Natural)
   with No_Inline
   is
      Local_Counts : array (0 .. 15) of Natural range 0 .. 16 := (others => 0);
      Local_Pow_Src, Local_Wat_Src : Unsigned_64 := 0;
      Active_Col : array (0 .. 15) of Boolean;
      use type System.Bit_Order;
   begin
      for CX in 0 .. 15 loop
         Active_Col (CX) := CX * 64 < Limit and then
           State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) /= Dormant;
      end loop;
      for Y in CY * 64 .. CY * 64 + 63 loop
         declare
            Row_CP_Any, Row_CW_Any : Unsigned_64 := 0;
         begin
         for CX in 0 .. 15 loop
            declare
               CP, CW, RP, RW, OP, OW : Unsigned_64 := 0;
               Chunk : constant Natural := CY * 16 + CX;
            begin
               if Y < Limit and then Active_Col (CX) then
                  for Step_8 in 0 .. 7 loop
                     declare
                        X : constant Natural := CX * 64 + Step_8 * 8;
                        T_Y : constant Tile_Coord := Tile_Coord (Y);
                        T_X : constant Tile_Coord := Tile_Coord (X);
                     begin
                        if (X + 8 <= Limit and then System.Default_Bit_Order = System.Low_Order_First) then
                           declare
                              Z8 : Unsigned_64 with Import, Address => State.Zone_Type (T_Y, T_X)'Address;
                              R8 : Unsigned_64 with Import, Address => State.Road_Flags (T_Y, T_X)'Address;
                              U8 : Unsigned_64 with Import, Address => State.Utility_Mask (T_Y, T_X)'Address;
                              B8_Lo : Unsigned_64 with Import, Address => State.Building_ID (T_Y, T_X)'Address;
                              B8_Hi : Unsigned_64 with Import, Address => State.Building_ID (T_Y, Tile_Coord (X + 4))'Address;
                           begin
                              if (Z8 or R8 or (U8 and Useful_U) or B8_Lo or B8_Hi) /= 0 then
                                 if ((B8_Lo or B8_Hi) and 16#FFC0_FFC0_FFC0_FFC0#) = 0 then
                                    declare
                                       B_Mask : constant Unsigned_64 := Mask16_4 (B8_Lo) or
                                         Shift_Left (Mask16_4 (B8_Hi), 4);
                                    begin
                                       CP := CP or Shift_Left (B_Mask or Byte_Mask
                                         (Z8 or R8 or (U8 and 16#2121_2121_2121_2121#)), Step_8 * 8);
                                       CW := CW or Shift_Left (B_Mask or Byte_Mask
                                         (Z8 or (U8 and 16#0404_0404_0404_0404#)), Step_8 * 8);
                                       if (U8 and 16#0303_0303_0303_0303#) /= 0 then
                                          OP := OP or Shift_Left (Shift_Right
                                            ((U8 and 16#0101_0101_0101_0101#) * 16#0102_0408_1020_4080#, 56), Step_8 * 8);
                                          OW := OW or Shift_Left (Shift_Right
                                            (Shift_Right (U8 and 16#0202_0202_0202_0202#, 1) *
                                             16#0102_0408_1020_4080#, 56), Step_8 * 8);
                                       end if;
                                    end;
                                 else
                                    declare
                                       Packed : constant Unsigned_64 := Pack_High_ID_Group
                                         (State, Y, X, Limit, Chunk, Local_Counts (CX));
                                       Sh : constant Natural := Step_8 * 8;
                                    begin
                                       CP := CP or Shift_Left (Packed and 255, Sh);
                                       CW := CW or Shift_Left (Shift_Right (Packed, 8) and 255, Sh);
                                       RP := RP or Shift_Left (Shift_Right (Packed, 16) and 255, Sh);
                                       RW := RW or Shift_Left (Shift_Right (Packed, 24) and 255, Sh);
                                       OP := OP or Shift_Left (Shift_Right (Packed, 32) and 255, Sh);
                                       OW := OW or Shift_Left (Shift_Right (Packed, 40) and 255, Sh);
                                    end;
                                 end if;
                              end if;
                           end;
                        elsif X < Limit then
                           declare
                              Packed : constant Unsigned_64 := Pack_High_ID_Group
                                (State, Y, X, Limit, Chunk, Local_Counts (CX));
                              Sh : constant Natural := Step_8 * 8;
                           begin
                              CP := CP or Shift_Left (Packed and 255, Sh);
                              CW := CW or Shift_Left (Shift_Right (Packed, 8) and 255, Sh);
                              RP := RP or Shift_Left (Shift_Right (Packed, 16) and 255, Sh);
                              RW := RW or Shift_Left (Shift_Right (Packed, 24) and 255, Sh);
                              OP := OP or Shift_Left (Shift_Right (Packed, 32) and 255, Sh);
                              OW := OW or Shift_Left (Shift_Right (Packed, 40) and 255, Sh);
                           end;
                        end if;
                     end;
                  end loop;
               end if;
               Old_Power (Y, CX) := OP;
               Old_Water (Y, CX) := OW;
               Cond_Power (Y) (CX) := CP;
               Cond_Water (Y) (CX) := CW;
               Reach_Power (Y) (CX) := RP;
               Reach_Water (Y) (CX) := RW;
               Row_CP_Any := Row_CP_Any or CP;
               Row_CW_Any := Row_CW_Any or CW;
               if RP /= 0 then
                  Local_Pow_Src := Local_Pow_Src or Shift_Left (Unsigned_64'(1), Y mod 64);
               end if;
               if RW /= 0 then
                  Local_Wat_Src := Local_Wat_Src or Shift_Left (Unsigned_64'(1), Y mod 64);
               end if;
            end;
         end loop;
         Row_Power_Nonzero (Y) := (if Row_CP_Any /= 0 then 1 else 0);
         Row_Water_Nonzero (Y) := (if Row_CW_Any /= 0 then 1 else 0);
         end;
      end loop;
      for CX in 0 .. 15 loop
         Chunk_Station_Cnt (CY * 16 + CX) := Unsigned_32 (Local_Counts (CX));
      end loop;
      Pow_Src_Map (CY) := Local_Pow_Src;
      Wat_Src_Map (CY) := Local_Wat_Src;
   end Pack_Chunk_Bounded;


   procedure Unpack_Chunk_Work (Ctx : System.Address; Index : Natural) is
      Context : Flood_Ctx with Import, Address => Ctx;
      State : Types.City_State with Import, Address => Context.State_Ptr;
      CY : constant Natural := Index;
      Limit : constant Natural := Context.Limit;
      Active_Col : array (0 .. 15) of Boolean;
      use type System.Bit_Order;
      Full_1024 : constant Boolean := Limit = Max_Size and then
        System.Default_Bit_Order = System.Low_Order_First;
   begin
      for CX in 0 .. 15 loop
         Active_Col (CX) := (Full_1024 or else CX * 64 < Limit) and then
           State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) /= Dormant;
      end loop;
      for Y in CY * 64 .. CY * 64 + 63 loop
         if Full_1024 or else Y < Limit then
            for CX in 0 .. 15 loop
               if Active_Col (CX) then
                  declare
                     RP_Word : Unsigned_64 := Reach_Power (Y) (CX);
                     RW_Word : Unsigned_64 := Reach_Water (Y) (CX);
                     Diff : Unsigned_64 := (RP_Word xor Old_Power (Y, CX)) or
                       (RW_Word xor Old_Water (Y, CX));
                  begin
                     if Diff /= 0 then
                        for Step_8 in 0 .. 7 loop
                           if (Diff and 255) /= 0 then
                              declare
                                 X : constant Natural := CX * 64 + Step_8 * 8;
                                 P_Byte : constant Natural := Natural (RP_Word and 255);
                                 W_Byte : constant Natural := Natural (RW_Word and 255);
                              begin
                                 if Full_1024 or else
                                   (X + 8 <= Limit and then
                                    System.Default_Bit_Order = System.Low_Order_First)
                                 then
                                    declare
                                       U : Unsigned_64 with Import, Address =>
                                         State.Utility_Mask (Tile_Coord (Y), Tile_Coord (X))'Address;
                                    begin
                                       U := (U and not Output_Bits) or
                                         Power_Spread (P_Byte) or Water_Spread (W_Byte);
                                    end;
                                 elsif X < Limit then
                                    for K in 0 .. 7 loop
                                       if X + K < Limit and then
                                         (Shift_Right (Diff, K) and 1) /= 0
                                       then
                                          declare
                                             U : Byte_Val renames State.Utility_Mask
                                               (Tile_Coord (Y), Tile_Coord (X + K));
                                             Bits : constant Byte_Val :=
                                               Byte_Val (Shift_Right (Unsigned_64 (P_Byte), K) and 1) or
                                               Shift_Left (Byte_Val (Shift_Right (Unsigned_64 (W_Byte), K) and 1), 1);
                                          begin
                                             U := (U and 16#FC#) or Bits;
                                          end;
                                       end if;
                                    end loop;
                                 end if;
                              end;
                           end if;
                           RP_Word := Shift_Right (RP_Word, 8);
                           RW_Word := Shift_Right (RW_Word, 8);
                           Diff := Shift_Right (Diff, 8);
                        end loop;
                     end if;
                  end;
               end if;
            end loop;
         end if;
      end loop;
   end Unpack_Chunk_Work;

   procedure Populate_Borders
     (Owners : Types.Owner_Grid; Blocked : Block_Type; Row_V, Col_H : in out Border_Array)
   is
   begin
      for CY in 0 .. 15 loop
         for CX in 0 .. 15 loop
            declare
               A : constant Byte_Val := Owners (Chunk_Coord (CY), Chunk_Coord (CX));
               B : Byte_Val;
            begin
               if CY > 0 then
                  B := Owners (Chunk_Coord (CY - 1), Chunk_Coord (CX));
                  Row_V (CY, CX) := A = B or else not Blocked (A, B);
               end if;
               if CX < 15 then
                  B := Owners (Chunk_Coord (CY), Chunk_Coord (CX + 1));
                  Col_H (CY, CX) := A = B or else not Blocked (A, B);
               end if;
            end;
         end loop;
      end loop;
   end Populate_Borders;

   function Any_Active (Map : Active_Row_Map) return Boolean is
   begin
      for Word of Map loop
         if Word /= 0 then return True; end if;
      end loop;
      return False;
   end Any_Active;

   procedure Sweep_Row_Bordered
     (Cond : in Bit_Plane; Reach : in out Bit_Plane; Row_NZ : in Row_Flags;
      Fwd_Active, Bwd_Active : in out Active_Row_Map; Limit, CY, DY : Natural;
      Borders_Open : Boolean; Row_V, Col_H : Border_Array)
   is
      Y : constant Natural := CY * 64 + DY;
      Bit63 : constant Unsigned_64 := Shift_Left (Unsigned_64'(1), 63);
      Wake_Dn, Wake_Up, Need_Rev : Boolean := False;
   begin
      if Row_NZ (Y) = 0 then return; end if;
      for CX in 0 .. 15 loop
            declare
               C : constant Unsigned_64 := Cond (Y) (CX);
               Old : constant Unsigned_64 := Reach (Y) (CX);
               V, Next_V : Unsigned_64;
            begin
               if C /= 0 and then Old /= C then
                  V := Old;
                  if Y > 0
                    and then (DY > 0 or else Borders_Open
                      or else (CY > 0 and then Row_V (CY, CX)))
                  then
                     V := V or Reach (Y - 1) (CX);
                  end if;
                  if Y + 1 < Limit
                    and then (DY < 63 or else Borders_Open
                      or else (CY < 15 and then Row_V (CY + 1, CX)))
                  then
                     V := V or Reach (Y + 1) (CX);
                  end if;
                  if CX > 0 and then (Borders_Open or else Col_H (CY, CX - 1)) and then
                    (Reach (Y) (CX - 1) and Bit63) /= 0 then V := V or 1; end if;
                  if CX < 15 and then (Borders_Open or else Col_H (CY, CX)) and then
                    (Reach (Y) (CX + 1) and 1) /= 0 then V := V or Bit63; end if;
                  V := V and C;
                  if V /= 0 then
                     if C = Unsigned_64'Last then
                        V := C;
                     elsif V /= C then
                        declare
                           Left_Mask, Right_Mask : Unsigned_64 := C;
                           Shift : Natural := 1;
                        begin
                           while Shift <= 32 loop
                              Next_V := V or (Shift_Left (V, Shift) and Left_Mask)
                                or (Shift_Right (V, Shift) and Right_Mask);
                              exit when Next_V = V;
                              V := Next_V;
                              Left_Mask := Left_Mask and Shift_Left (Left_Mask, Shift);
                              Right_Mask := Right_Mask and Shift_Right (Right_Mask, Shift);
                              Shift := Shift * 2;
                           end loop;
                        end;
                     end if;
                     if V /= Old then
                        Reach (Y) (CX) := V;
                        if Y + 1 < Limit
                          and then (DY < 63 or else Borders_Open
                            or else (CY < 15 and then Row_V (CY + 1, CX)))
                          and then (V and not Reach (Y + 1) (CX) and Cond (Y + 1) (CX)) /= 0
                        then
                           Wake_Dn := True;
                        end if;
                        if Y > 0
                          and then (DY > 0 or else Borders_Open
                            or else (CY > 0 and then Row_V (CY, CX)))
                          and then (V and not Reach (Y - 1) (CX) and Cond (Y - 1) (CX)) /= 0
                        then
                           Wake_Up := True;
                        end if;
                     end if;
                  end if;
               else
                  V := Old;
               end if;
               if CX > 0 and then (V and 1) /= 0
                 and then (Borders_Open or else Col_H (CY, CX - 1))
                 and then (Reach (Y) (CX - 1) and Bit63) = 0
                 and then (Cond (Y) (CX - 1) and Bit63) /= 0
               then
                  Need_Rev := True;
               end if;
            end;
      end loop;
      if Need_Rev then
         for CX in reverse 0 .. 14 loop
            declare
               C : constant Unsigned_64 := Cond (Y) (CX);
               Old : constant Unsigned_64 := Reach (Y) (CX);
               V, Next_V : Unsigned_64;
            begin
               if C /= 0 and then Old /= C then
                  V := Old;
                  if Y > 0
                    and then (DY > 0 or else Borders_Open
                      or else (CY > 0 and then Row_V (CY, CX)))
                  then
                     V := V or Reach (Y - 1) (CX);
                  end if;
                  if Y + 1 < Limit
                    and then (DY < 63 or else Borders_Open
                      or else (CY < 15 and then Row_V (CY + 1, CX)))
                  then
                     V := V or Reach (Y + 1) (CX);
                  end if;
                  if CX > 0 and then (Borders_Open or else Col_H (CY, CX - 1)) and then
                    (Reach (Y) (CX - 1) and Bit63) /= 0 then V := V or 1; end if;
                  if CX < 15 and then (Borders_Open or else Col_H (CY, CX)) and then
                    (Reach (Y) (CX + 1) and 1) /= 0 then V := V or Bit63; end if;
                  V := V and C;
                  if V /= 0 then
                     if C = Unsigned_64'Last then
                        V := C;
                     elsif V /= C then
                        declare
                           Left_Mask, Right_Mask : Unsigned_64 := C;
                           Shift : Natural := 1;
                        begin
                           while Shift <= 32 loop
                              Next_V := V or (Shift_Left (V, Shift) and Left_Mask)
                                or (Shift_Right (V, Shift) and Right_Mask);
                              exit when Next_V = V;
                              V := Next_V;
                              Left_Mask := Left_Mask and Shift_Left (Left_Mask, Shift);
                              Right_Mask := Right_Mask and Shift_Right (Right_Mask, Shift);
                              Shift := Shift * 2;
                           end loop;
                        end;
                     end if;
                     if V /= Old then
                        Reach (Y) (CX) := V;
                        if Y + 1 < Limit
                          and then (DY < 63 or else Borders_Open
                            or else (CY < 15 and then Row_V (CY + 1, CX)))
                          and then (V and not Reach (Y + 1) (CX) and Cond (Y + 1) (CX)) /= 0
                        then
                           Wake_Dn := True;
                        end if;
                        if Y > 0
                          and then (DY > 0 or else Borders_Open
                            or else (CY > 0 and then Row_V (CY, CX)))
                          and then (V and not Reach (Y - 1) (CX) and Cond (Y - 1) (CX)) /= 0
                        then
                           Wake_Up := True;
                        end if;
                     end if;
                  end if;
               else
                  V := Old;
               end if;
            end;
         end loop;
      end if;
      if Wake_Dn and then Y + 1 < Limit and then Row_NZ (Y + 1) /= 0 then
         Fwd_Active ((Y + 1) / 64) := Fwd_Active ((Y + 1) / 64) or
           Shift_Left (Unsigned_64'(1), (Y + 1) mod 64);
      end if;
      if Wake_Up and then Y > 0 and then Row_NZ (Y - 1) /= 0 then
         Bwd_Active ((Y - 1) / 64) := Bwd_Active ((Y - 1) / 64) or
           Shift_Left (Unsigned_64'(1), (Y - 1) mod 64);
      end if;
   end Sweep_Row_Bordered;

   procedure Sweep_Row_Open
     (Cond : in Bit_Plane; Reach : in out Bit_Plane; Row_NZ : in Row_Flags;
      Fwd_Active, Bwd_Active : in out Active_Row_Map; Limit, CY, DY : Natural)
   is
      Y : constant Natural := CY * 64 + DY;
      Bit63 : constant Unsigned_64 := Shift_Left (Unsigned_64'(1), 63);
      Wake_Dn, Wake_Up, Need_Rev : Boolean := False;
   begin
      if Row_NZ (Y) = 0 then return; end if;
      for CX in 0 .. 15 loop
            declare
               C : constant Unsigned_64 := Cond (Y) (CX);
               Old : constant Unsigned_64 := Reach (Y) (CX);
               V, Next_V : Unsigned_64;
            begin
               if C /= 0 and then Old /= C then
                  V := (Old or Reach (Y - 1) (CX) or Reach (Y + 1) (CX)
                    or Shift_Right (Reach (Y) (CX - 1), 63)
                    or Shift_Left (Reach (Y) (CX + 1) and 1, 63)) and C;
                  if V /= 0 then
                     if C = Unsigned_64'Last then
                        V := C;
                     elsif V /= C then
                        declare
                           Left_Mask, Right_Mask : Unsigned_64 := C;
                           Shift : Natural := 1;
                        begin
                           while Shift <= 32 loop
                              Next_V := V or (Shift_Left (V, Shift) and Left_Mask)
                                or (Shift_Right (V, Shift) and Right_Mask);
                              exit when Next_V = V;
                              V := Next_V;
                              Left_Mask := Left_Mask and Shift_Left (Left_Mask, Shift);
                              Right_Mask := Right_Mask and Shift_Right (Right_Mask, Shift);
                              Shift := Shift * 2;
                           end loop;
                        end;
                     end if;
                     if V /= Old then
                        Reach (Y) (CX) := V;
                        if (V and not Reach (Y + 1) (CX) and Cond (Y + 1) (CX)) /= 0
                        then
                           Wake_Dn := True;
                        end if;
                        if (V and not Reach (Y - 1) (CX) and Cond (Y - 1) (CX)) /= 0
                        then
                           Wake_Up := True;
                        end if;
                     end if;
                  end if;
               else
                  V := Old;
               end if;
               if (V and 1) /= 0
                 and then (Reach (Y) (CX - 1) and Bit63) = 0
                 and then (Cond (Y) (CX - 1) and Bit63) /= 0
               then
                  Need_Rev := True;
               end if;
            end;
      end loop;
      if Need_Rev then
         for CX in reverse 0 .. 14 loop
            declare
               C : constant Unsigned_64 := Cond (Y) (CX);
               Old : constant Unsigned_64 := Reach (Y) (CX);
               V, Next_V : Unsigned_64;
            begin
               if C /= 0 and then Old /= C then
                  V := (Old or Reach (Y - 1) (CX) or Reach (Y + 1) (CX)
                    or Shift_Right (Reach (Y) (CX - 1), 63)
                    or Shift_Left (Reach (Y) (CX + 1) and 1, 63)) and C;
                  if V /= 0 then
                     if C = Unsigned_64'Last then
                        V := C;
                     elsif V /= C then
                        declare
                           Left_Mask, Right_Mask : Unsigned_64 := C;
                           Shift : Natural := 1;
                        begin
                           while Shift <= 32 loop
                              Next_V := V or (Shift_Left (V, Shift) and Left_Mask)
                                or (Shift_Right (V, Shift) and Right_Mask);
                              exit when Next_V = V;
                              V := Next_V;
                              Left_Mask := Left_Mask and Shift_Left (Left_Mask, Shift);
                              Right_Mask := Right_Mask and Shift_Right (Right_Mask, Shift);
                              Shift := Shift * 2;
                           end loop;
                        end;
                     end if;
                     if V /= Old then
                        Reach (Y) (CX) := V;
                        if (V and not Reach (Y + 1) (CX) and Cond (Y + 1) (CX)) /= 0
                        then
                           Wake_Dn := True;
                        end if;
                        if (V and not Reach (Y - 1) (CX) and Cond (Y - 1) (CX)) /= 0
                        then
                           Wake_Up := True;
                        end if;
                     end if;
                  end if;
               else
                  V := Old;
               end if;
            end;
         end loop;
      end if;
      if Wake_Dn and then Y + 1 < Limit and then Row_NZ (Y + 1) /= 0 then
         Fwd_Active ((Y + 1) / 64) := Fwd_Active ((Y + 1) / 64) or
           Shift_Left (Unsigned_64'(1), (Y + 1) mod 64);
      end if;
      if Wake_Up and then Y > 0 and then Row_NZ (Y - 1) /= 0 then
         Bwd_Active ((Y - 1) / 64) := Bwd_Active ((Y - 1) / 64) or
           Shift_Left (Unsigned_64'(1), (Y - 1) mod 64);
      end if;
   end Sweep_Row_Open;

   pragma Inline (Sweep_Row_Open);

   procedure Propagate_Utility
     (Cond : in Bit_Plane; Reach : in out Bit_Plane;
      Row_NZ : in Row_Flags; Src_Map : in Active_Row_Map; Limit : Natural;
      Borders_Open : Boolean; Row_V, Col_H : Border_Array)
   is
      Fwd_Active : Active_Row_Map := Src_Map;
      Bwd_Active : Active_Row_Map := (others => 0);
   begin
      if Limit = 0 or else not Any_Active (Fwd_Active) then return; end if;
      for CY in 0 .. 15 loop
         if Src_Map (CY) /= 0 then
            for DY in 0 .. 63 loop
               if (Src_Map (CY) and Shift_Left (Unsigned_64'(1), DY)) /= 0 then
                  declare
                     Y : constant Natural := CY * 64 + DY;
                  begin
                     if Y + 1 < Limit and then Row_NZ (Y + 1) /= 0 then
                        Fwd_Active ((Y + 1) / 64) := Fwd_Active ((Y + 1) / 64) or
                          Shift_Left (Unsigned_64'(1), (Y + 1) mod 64);
                     end if;
                     if Y > 0 and then Row_NZ (Y - 1) /= 0 then
                        Bwd_Active ((Y - 1) / 64) := Bwd_Active ((Y - 1) / 64) or
                          Shift_Left (Unsigned_64'(1), (Y - 1) mod 64);
                     end if;
                  end;
               end if;
            end loop;
         end if;
      end loop;
      loop
         for CY in 0 .. (Limit - 1) / 64 loop
            if Fwd_Active (CY) /= 0 then
               for DY in 0 .. 63 loop
                  exit when CY * 64 + DY >= Limit;
                  declare
                     Bit : constant Unsigned_64 := Shift_Left (Unsigned_64'(1), DY);
                  begin
                     if (Fwd_Active (CY) and Bit) /= 0 then
                        Fwd_Active (CY) := Fwd_Active (CY) and not Bit;
                        if Borders_Open then
                           Sweep_Row_Open (Cond, Reach, Row_NZ, Fwd_Active, Bwd_Active, Limit, CY, DY);
                        else
                           Sweep_Row_Bordered
                             (Cond, Reach, Row_NZ, Fwd_Active, Bwd_Active, Limit, CY, DY,
                              Borders_Open, Row_V, Col_H);
                        end if;
                     end if;
                  end;
               end loop;
            end if;
         end loop;
         exit when not Any_Active (Bwd_Active);
         for CY in reverse 0 .. (Limit - 1) / 64 loop
            if Bwd_Active (CY) /= 0 then
               for DY in reverse 0 .. 63 loop
                  if CY * 64 + DY < Limit then
                     declare
                        Bit : constant Unsigned_64 := Shift_Left (Unsigned_64'(1), DY);
                     begin
                        if (Bwd_Active (CY) and Bit) /= 0 then
                           Bwd_Active (CY) := Bwd_Active (CY) and not Bit;
                           if Borders_Open then
                              Sweep_Row_Open (Cond, Reach, Row_NZ, Fwd_Active, Bwd_Active, Limit, CY, DY);
                           else
                              Sweep_Row_Bordered
                                (Cond, Reach, Row_NZ, Fwd_Active, Bwd_Active, Limit, CY, DY,
                                 Borders_Open, Row_V, Col_H);
                           end if;
                        end if;
                     end;
                  end if;
               end loop;
            end if;
         end loop;
         exit when not Any_Active (Fwd_Active);
      end loop;
   end Propagate_Utility;

   procedure Run_Power_And_Water_Floodfill
     (State : in out Types.City_State; Meta : in out Types.World_Meta)
   is
      Limit : constant Natural := Natural'Min (Natural (Meta.Active_Map_Size), Max_Size);
      State_Ptr : aliased constant System.Address := State'Address;
   begin
      Pow_Borders_Open := True;
      Wat_Borders_Open := True;
      for C of Meta.Contracts loop
         if C.Contract_ID /= 0 then
            if C.Stance = 3 or else (C.Breaker_Open /= 0 and then C.Resource_Type = 0) then
               if Pow_Borders_Open then
                  Power_Blocked := (others => (others => False));
                  Pow_Borders_Open := False;
               end if;
               Power_Blocked (C.Seller_Player, C.Buyer_Player) := True;
               Power_Blocked (C.Buyer_Player, C.Seller_Player) := True;
            end if;
            if C.Stance = 3 or else (C.Breaker_Open /= 0 and then C.Resource_Type = 1) then
               if Wat_Borders_Open then
                  Water_Blocked := (others => (others => False));
                  Wat_Borders_Open := False;
               end if;
               Water_Blocked (C.Seller_Player, C.Buyer_Player) := True;
               Water_Blocked (C.Buyer_Player, C.Seller_Player) := True;
            end if;
         end if;
      end loop;
      if not Pow_Borders_Open then
         Populate_Borders (State.Cadastral_Owner, Power_Blocked, Row_Border_V_Pow, Col_Border_H_Pow);
      end if;
      if not Wat_Borders_Open then
         Populate_Borders (State.Cadastral_Owner, Water_Blocked, Row_Border_V_Wat, Col_Border_H_Wat);
      end if;
      if Limit = Max_Size then
         SC3K.Parallel.Parallel_For (16, Pack_Strip_Work'Access, State_Ptr'Address);
      else
         for CY in 0 .. 15 loop
            Pack_Chunk_Bounded (State, Limit, CY);
         end loop;
      end if;
      Propagate_Utility
        (Cond_Power, Reach_Power, Row_Power_Nonzero, Pow_Src_Map, Limit,
         Pow_Borders_Open, Row_Border_V_Pow, Col_Border_H_Pow);
      Propagate_Utility
        (Cond_Water, Reach_Water, Row_Water_Nonzero, Wat_Src_Map, Limit,
         Wat_Borders_Open, Row_Border_V_Wat, Col_Border_H_Wat);
      if Limit = Max_Size then
         SC3K.Parallel.Parallel_For (16, Unpack_Strip_Work'Access, State_Ptr'Address);
      else
         declare
            Context : Flood_Ctx;
         begin
            Context.State_Ptr := State'Address;
            Context.Limit := Limit;
            for CY in 0 .. 15 loop
               Unpack_Chunk_Work (Context'Address, CY);
            end loop;
         end;
      end if;
      Meta.Network_Graph_Dirty := 0;
   end Run_Power_And_Water_Floodfill;

   procedure Run_Floodfill_C
     (State : access Types.City_State; Meta : access Types.World_Meta) is
   begin
      Run_Power_And_Water_Floodfill (State.all, Meta.all);
   end Run_Floodfill_C;

   procedure Collect_Stations_Work (Ctx : System.Address; Index : Natural) is
      Context : Flood_Ctx with Import, Address => Ctx;
      State : Types.City_State with Import, Address => Context.State_Ptr;
      Chunk : constant Natural := Context.Active_Chunks (Index);
      CY : constant Natural := Chunk / 16;
      CX : constant Natural := Chunk mod 16;
      Count : Natural := 0;
   begin
      for DY in 0 .. 63 loop
         for DX in 0 .. 63 loop
            declare
               Y : constant Natural := CY * 64 + DY;
               X : constant Natural := CX * 64 + DX;
            begin
               if Y < Context.Limit and then X < Context.Limit then
                  declare
                     ID : constant Word_Val :=
                       State.Building_ID (Tile_Coord (Y), Tile_Coord (X));
                     Kind : constant Natural := Station_Kind (ID);
                  begin
                     if Kind < 4 and then Count < 16 then
                        Station_Y (Chunk, Count) := Word_Val (Y);
                        Station_X (Chunk, Count) := Word_Val (X);
                        Station_Kind_Arr (Chunk, Count) := Byte_Val (Kind);
                        Count := Count + 1;
                     end if;
                  end;
               end if;
            end;
         end loop;
      end loop;
      Chunk_Station_Cnt (Chunk) := Unsigned_32 (Count);
   end Collect_Stations_Work;

   procedure Clear_Reach_Work (Ctx : System.Address; Index : Natural) is
      Context : Flood_Ctx with Import, Address => Ctx;
      State : Types.City_State with Import, Address => Context.State_Ptr;
      Chunk : constant Natural := Context.Active_Chunks (Index);
      CY : constant Natural := Chunk / 16;
      CX : constant Natural := Chunk mod 16;
   begin
      for DY in 0 .. 63 loop
         for DX in 0 .. 63 loop
            declare
               Y : constant Natural := CY * 64 + DY;
               X : constant Natural := CX * 64 + DX;
            begin
               if Y < Context.Limit and then X < Context.Limit then
                  State.Service_Reach (Tile_Coord (Y), Tile_Coord (X)) := 0;
               end if;
            end;
         end loop;
      end loop;
   end Clear_Reach_Work;

   procedure Compute_Service_Reach
     (State          : in out Types.City_State;
      Active_Size    : Word_Val;
      From_Floodfill : Boolean := False)
   is
      Limit : constant Natural := Natural'Min (Natural (Active_Size), Max_Size);
      Head, Tail : Natural;
      Context : Flood_Ctx := (State'Address, Limit, (others => 0));
      Active_Count, Total_Stations : Natural := 0;
      function Active (Y, X : Natural) return Boolean is
        (Y < Limit and then X < Limit and then
         State.Cadastral_Status (Chunk_Coord (Y / 64), Chunk_Coord (X / 64)) /= Dormant);
      procedure Enqueue (Y, X : Natural; D : Byte_Val) is
      begin
         if Active (Y, X) and then State.Road_Flags (Tile_Coord (Y), Tile_Coord (X)) /= 0
           and then Distance_Stamp (Tile_Coord (Y), Tile_Coord (X)) /= Current_Gen
         then
            Distance_Stamp (Tile_Coord (Y), Tile_Coord (X)) := Current_Gen;
            Distance_Val (Tile_Coord (Y), Tile_Coord (X)) := D;
            Tile_Queue (Tail) := Y * Max_Size + X;
            Tail := Tail + 1;
         end if;
      end Enqueue;
      procedure Cover (Y, X : Natural; Mask : Byte_Val) is
      begin
         for DY in -2 .. 2 loop
            for DX in -2 .. 2 loop
               if abs DY + abs DX <= 2 then
                  declare
                     NY : constant Integer := Integer (Y) + DY;
                     NX : constant Integer := Integer (X) + DX;
                  begin
                     if NY >= 0 and then NX >= 0 and then NY < Limit and then NX < Limit
                       and then Active (Natural (NY), Natural (NX))
                     then
                        State.Service_Reach (Tile_Coord (NY), Tile_Coord (NX)) :=
                          State.Service_Reach (Tile_Coord (NY), Tile_Coord (NX)) or Mask;
                     end if;
                  end;
               end if;
            end loop;
         end loop;
      end Cover;
   begin
      for CY in 0 .. 15 loop
         for CX in 0 .. 15 loop
            if CY * 64 < Limit and then CX * 64 < Limit and then
              State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) /= Dormant
            then
               Context.Active_Chunks (Active_Count) := CY * 16 + CX;
               Active_Count := Active_Count + 1;
            end if;
         end loop;
      end loop;
      if not From_Floodfill then
         SC3K.Parallel.Parallel_For
           (Active_Count, Collect_Stations_Work'Access, Context'Address);
      end if;
      for Index in 1 .. Active_Count loop
         Total_Stations := Total_Stations +
           Natural (Chunk_Station_Cnt (Context.Active_Chunks (Index - 1)));
      end loop;
      if Had_Service_Reach or else Total_Stations > 0 then
         SC3K.Parallel.Parallel_For
           (Active_Count, Clear_Reach_Work'Access, Context'Address);
      end if;
      Had_Service_Reach := Total_Stations > 0;
      if Total_Stations = 0 then return; end if;
      for Kind in 0 .. 3 loop
         if Current_Gen = Unsigned_32'Last then
            Distance_Stamp := (others => (others => 0));
            Current_Gen := 1;
         else
            Current_Gen := Current_Gen + 1;
         end if;
         Head := 0; Tail := 0;
         declare
            Mask : constant Byte_Val := Shift_Left (Byte_Val'(3), Kind * 2);
         begin
            for Index in 1 .. Active_Count loop
               declare
                  Chunk : constant Natural := Context.Active_Chunks (Index - 1);
               begin
                  for Station_Index in 1 .. Natural (Chunk_Station_Cnt (Chunk)) loop
                     declare
                        Y : constant Natural := Natural (Station_Y (Chunk, Station_Index - 1));
                        X : constant Natural := Natural (Station_X (Chunk, Station_Index - 1));
                     begin
                        if Natural (Station_Kind_Arr (Chunk, Station_Index - 1)) = Kind then
                           Cover (Y, X, Mask);
                           Enqueue (Y, X, 0);
                           if Y > 0 then Enqueue (Y - 1, X, 0); end if;
                           if X > 0 then Enqueue (Y, X - 1, 0); end if;
                           if Y + 1 < Limit then Enqueue (Y + 1, X, 0); end if;
                           if X + 1 < Limit then Enqueue (Y, X + 1, 0); end if;
                        end if;
                     end;
                  end loop;
               end;
            end loop;
            while Head < Tail loop
               declare
                  I : constant Natural := Tile_Queue (Head);
                  Y : constant Natural := I / Max_Size;
                  X : constant Natural := I mod Max_Size;
                  D : constant Byte_Val := Distance_Val (Tile_Coord (Y), Tile_Coord (X));
               begin
                  Head := Head + 1;
                  Cover (Y, X, Mask);
                  if D < 24 then
                     if Y > 0 then Enqueue (Y - 1, X, D + 1); end if;
                     if X > 0 then Enqueue (Y, X - 1, D + 1); end if;
                     if Y + 1 < Limit then Enqueue (Y + 1, X, D + 1); end if;
                     if X + 1 < Limit then Enqueue (Y, X + 1, D + 1); end if;
                  end if;
               end;
            end loop;
         end;
      end loop;
   end Compute_Service_Reach;
end SC3K.Networks;
