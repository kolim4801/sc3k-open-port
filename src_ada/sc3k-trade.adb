with Interfaces; use Interfaces;
with SC3K.Cadastral;

package body SC3K.Trade is
   Pipe_Power : constant Byte_Val := 1;
   Pipe_Water : constant Byte_Val := 2;
   Pipe_Road  : constant Byte_Val := 4;
   Pipe_Rail  : constant Byte_Val := 8;

   function Owned_By
     (State : City_State; CY, CX : Integer; Player : Byte_Val) return Boolean
   is
     (CY in 0 .. Grid_Chunks - 1 and then CX in 0 .. Grid_Chunks - 1
      and then State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) = Owned_Active
      and then State.Cadastral_Owner (Chunk_Coord (CY), Chunk_Coord (CX)) = Player);

   function Tile_Links (State : City_State; Y, X : Tile_Coord) return Byte_Val is
      Developed : constant Boolean :=
        State.Building_ID (Y, X) /= 0 or else State.Zone_Type (Y, X) /= 0;
      Road : constant Byte_Val := State.Road_Flags (Y, X);
      Utility : constant Byte_Val := State.Utility_Mask (Y, X);
      Links : Byte_Val := 0;
   begin
      if Developed or else (Road and 16#3F#) /= 0 or else (Utility and 16#21#) /= 0 then
         Links := Links or Pipe_Power;
      end if;
      if Developed or else (Utility and 4) /= 0 then
         Links := Links or Pipe_Water;
      end if;
      if (Road and 16#07#) /= 0 then
         Links := Links or Pipe_Road;
      end if;
      if (Utility and 16#28#) /= 0 then
         Links := Links or Pipe_Rail;
      end if;
      return Links;
   end Tile_Links;

   function Border_Check_Links
     (State : City_State; Player_A, Player_B : Byte_Val) return Byte_Val
   is
      Links : Byte_Val := 0;
   begin
      if Player_A = Player_B or else Player_A >= Max_Players or else Player_B >= Max_Players then
         return 0;
      end if;

      for CY in 0 .. Grid_Chunks - 1 loop
         for CX in 0 .. Grid_Chunks - 1 loop
            declare
               Owner : constant Byte_Val := State.Cadastral_Owner (Chunk_Coord (CY), Chunk_Coord (CX));
               Y : constant Tile_Coord := Tile_Coord (CY * Chunk_Size);
               X : constant Tile_Coord := Tile_Coord (CX * Chunk_Size);
               Far_Y : constant Tile_Coord := Y + (Chunk_Size - 1);
               Far_X : constant Tile_Coord := X + (Chunk_Size - 1);
               Other : constant Byte_Val := (if Owner = Player_A then Player_B else Player_A);
            begin
               if (Owner = Player_A or else Owner = Player_B)
                 and then State.Cadastral_Status (Chunk_Coord (CY), Chunk_Coord (CX)) = Owned_Active
               then
                  if Owned_By (State, CY, CX + 1, Other) then
                     for TY in Y .. Far_Y loop
                        Links := Links or
                          (Tile_Links (State, TY, Far_X) and Tile_Links (State, TY, Far_X + 1));
                     end loop;
                  end if;
                  if Owned_By (State, CY + 1, CX, Other) then
                     for TX in X .. Far_X loop
                        Links := Links or
                          (Tile_Links (State, Far_Y, TX) and Tile_Links (State, Far_Y + 1, TX));
                     end loop;
                  end if;
               end if;
            end;
         end loop;
      end loop;
      return Links;
   end Border_Check_Links;

   function Valid_Parties (Meta : World_Meta; Deal : Trade_Contract) return Boolean is
     (Deal.Seller_Player < Max_Players and then Deal.Buyer_Player < Max_Players
      and then Deal.Seller_Player /= Deal.Buyer_Player
      and then Meta.Players (Player_ID (Deal.Seller_Player)).Active_Flag /= 0
      and then Meta.Players (Player_ID (Deal.Buyer_Player)).Active_Flag /= 0);

   function Has_Required_Links (State : City_State; Deal : Trade_Contract) return Boolean is
      Links : Byte_Val;
   begin
      if Deal.Resource_Type = 4 and then Deal.Required_Pipe_Mask = 0 then
         return True;
      end if;
      Links := Border_Check_Links (State, Deal.Seller_Player, Deal.Buyer_Player);
      return (Links and Deal.Required_Pipe_Mask) = Deal.Required_Pipe_Mask
        and then (case Deal.Resource_Type is
                     when 0 => (Links and Pipe_Power) /= 0,
                     when 1 => (Links and Pipe_Water) /= 0,
                     when 2 | 3 => (Links and (Pipe_Road or Pipe_Rail)) /= 0,
                     when 4 => True,
                     when others => False);
   end Has_Required_Links;

   function Saturating_Add (A, B : Integer_64) return Integer_64 is
   begin
      if B > 0 and then A > Integer_64'Last - B then
         return Integer_64'Last;
      elsif B < 0 and then A < Integer_64'First - B then
         return Integer_64'First;
      end if;
      return A + B;
   end Saturating_Add;

   function Saturating_Subtract (A, B : Integer_64) return Integer_64 is
   begin
      if B > 0 and then A < Integer_64'First + B then
         return Integer_64'First;
      elsif B < 0 and then A > Integer_64'Last + B then
         return Integer_64'Last;
      end if;
      return A - B;
   end Saturating_Subtract;

   subtype Nonnegative_Units is Integer_64 range 0 .. Integer_64'Last;

   function Saturating_Mul (Units : Nonnegative_Units; Price : Integer_64) return Integer_64 is
   begin
      if Units = 0 then
         return 0;
      elsif Price > Integer_64'Last / Units then
         return Integer_64'Last;
      elsif Price < Integer_64'First / Units then
         return Integer_64'First;
      end if;
      return Units * Price;
   end Saturating_Mul;

   procedure Transfer
     (Meta : in out World_Meta; From, To : Byte_Val; Amount : Integer_64)
   is
      Source : Integer_64 renames Meta.Players (Player_ID (From)).Treasury_Simoleons;
      Target : Integer_64 renames Meta.Players (Player_ID (To)).Treasury_Simoleons;
   begin
      Source := Saturating_Subtract (Source, Amount);
      Target := Saturating_Add (Target, Amount);
   end Transfer;

   function Upsert_Contract
     (Meta : in out World_Meta; State : City_State; Deal : Trade_Contract)
      return Boolean
   is
      Slot : Integer := -1;
   begin
      if Deal.Contract_ID = 0 or else not Valid_Parties (Meta, Deal)
        or else Deal.Resource_Type > 4 or else Deal.Stance > 3
      then
         return False;
      end if;

      for I in Meta.Contracts'Range loop
         if Meta.Contracts (I).Contract_ID = Deal.Contract_ID then
            Slot := I;
            exit;
         elsif Meta.Contracts (I).Contract_ID = 0 and then Slot = -1 then
            Slot := I;
         end if;
      end loop;
      if Slot = -1 then
         return False;
      end if;

      if Deal.Max_Units_Per_Month = 0 then
         declare
            Stored : Trade_Contract renames Meta.Contracts (Slot);
         begin
            if Stored.Contract_ID = 0 or else Deal.Seller_Player /= Stored.Seller_Player
              or else Deal.Buyer_Player /= Stored.Buyer_Player
            then
               return False;
            end if;
            if Stored.Cancellation_Penalty > 0 then
               Transfer (Meta, Stored.Seller_Player, Stored.Buyer_Player,
                         Integer_64 (Stored.Cancellation_Penalty));
            end if;
         end;
         Meta.Contracts (Slot) := (0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
      elsif Has_Required_Links (State, Deal) then
         Meta.Contracts (Slot) := Deal;
      else
         return False;
      end if;
      Meta.Network_Graph_Dirty := 1;
      return True;
   end Upsert_Contract;

   procedure Pollute_Border
     (State : in out City_State; Seller, Buyer : Byte_Val;
      Mutated_Chunks : in out Dirty_Bitset)
   is
      procedure Pollute (Y, X : Tile_Coord) is
      begin
         State.Pollution (Y, X) :=
           Byte_Val (Natural'Min (255, Natural (State.Pollution (Y, X)) + 12));
      end Pollute;
   begin
      for CY in 0 .. Grid_Chunks - 1 loop
         for CX in 0 .. Grid_Chunks - 1 loop
            if Owned_By (State, CY, CX, Buyer) then
               declare
                  North : constant Boolean := Owned_By (State, CY - 1, CX, Seller);
                  South : constant Boolean := Owned_By (State, CY + 1, CX, Seller);
                  West  : constant Boolean := Owned_By (State, CY, CX - 1, Seller);
                  East  : constant Boolean := Owned_By (State, CY, CX + 1, Seller);
                  Y : constant Tile_Coord := Tile_Coord (CY * Chunk_Size);
                  X : constant Tile_Coord := Tile_Coord (CX * Chunk_Size);
                  Far_Y : constant Tile_Coord := Y + (Chunk_Size - 1);
                  Far_X : constant Tile_Coord := X + (Chunk_Size - 1);
                  Flat : constant Natural := CY * Grid_Chunks + CX;
               begin
                  if North or else South or else West or else East then
                     for TX in X .. Far_X loop
                        if North then Pollute (Y, TX); end if;
                        if South then Pollute (Far_Y, TX); end if;
                     end loop;
                     -- Corners shared by two affected edges receive one increment.
                     for TY in (if North then Y + 1 else Y) ..
                       (if South then Far_Y - 1 else Far_Y)
                     loop
                        if West then Pollute (TY, X); end if;
                        if East then Pollute (TY, Far_X); end if;
                     end loop;
                     Mutated_Chunks (Flat / 64) := Mutated_Chunks (Flat / 64) or
                       Shift_Left (Unsigned_64'(1), Flat mod 64);
                     SC3K.Cadastral.Mark_Chunk_Dirty (State, Chunk_Coord (CY), Chunk_Coord (CX));
                  end if;
               end;
            end if;
         end loop;
      end loop;
   end Pollute_Border;

   procedure Step_Trade
     (State : in out City_State; Meta : in out World_Meta;
      Mutated_Chunks : out Dirty_Bitset)
   is
      Is_Month_End : constant Boolean := Meta.Current_Tick mod 30 = 29;
   begin
      Mutated_Chunks := (others => 0);

      for I in Meta.Contracts'Range loop
         declare
            Deal : constant Trade_Contract := Meta.Contracts (I);
         begin
            if Deal.Contract_ID /= 0 and then Valid_Parties (Meta, Deal) then
               if Deal.Stance = 3 or else Deal.Breaker_Open /= 0 then
                  if Is_Month_End and then Deal.Resource_Type = 2 then
                     Pollute_Border (State, Deal.Seller_Player, Deal.Buyer_Player, Mutated_Chunks);
                  end if;
               elsif (Is_Month_End or else Deal.Stance = 2) and then Has_Required_Links (State, Deal) then
                  declare
                     Buyer : Player_Economy renames Meta.Players (Player_ID (Deal.Buyer_Player));
                  begin
                     if Deal.Stance = 2 then
                        Buyer.Demand_Res := Integer_8 (Integer'Max (-127, Integer (Buyer.Demand_Res) - 2));
                        Buyer.Demand_Com := Integer_8 (Integer'Max (-127, Integer (Buyer.Demand_Com) - 2));
                     end if;
                     if Is_Month_End then
                        declare
                           Units : constant Integer_64 := Integer_64 (Deal.Max_Units_Per_Month);
                           Amount : constant Integer_64 :=
                             Saturating_Mul (Units, Integer_64 (Deal.Price_Per_Unit));
                        begin
                           case Deal.Stance is
                              when 0 =>
                                 if Deal.Resource_Type = 4 and then Deal.Price_Per_Unit > 0 then
                                    Transfer (Meta, Deal.Seller_Player, Deal.Buyer_Player, Amount);
                                 else
                                    Transfer (Meta, Deal.Buyer_Player, Deal.Seller_Player, Amount);
                                 end if;
                              when 1 =>
                                 Transfer (Meta, Deal.Buyer_Player, Deal.Seller_Player, Amount);
                              when 2 =>
                                 Transfer (Meta, Deal.Buyer_Player, Deal.Seller_Player,
                                           Saturating_Add (Amount, Amount / 2));
                              when others =>
                                 null;
                           end case;
                        end;
                     end if;
                  end;
               end if;
            end if;
         end;
      end loop;
   end Step_Trade;
end SC3K.Trade;
