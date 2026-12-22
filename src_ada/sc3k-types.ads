with Interfaces; use Interfaces;
with Interfaces.C;

package SC3K.Types is
   pragma Preelaborate;

   type Pad_3 is array (0 .. 2) of Byte_Val with Convention => C;
   type Pad_2 is array (0 .. 1) of Byte_Val with Convention => C;

   type Tool_Command is record
      Start_X      : Word_Val;
      Start_Y      : Word_Val;
      End_X        : Word_Val;
      End_Y        : Word_Val;
      Tool_Subtype : Word_Val;
      Cmd_Kind     : Byte_Val;
      Modifiers    : Byte_Val;
      Player_Slot  : Byte_Val;
      Reserved_Pad : Pad_3;
   end record with Convention => C;

   type Player_Attach_REQ is record
      Joining_Player_Slot  : Byte_Val;
      Target_Neighbor_Slot : Byte_Val;
      Attach_Direction     : Byte_Val;
      Anchor_Chunk_X       : Byte_Val;
      Anchor_Chunk_Y       : Byte_Val;
      Initial_Span_Chunks  : Byte_Val;
      Pad                  : Word_Val;
      Mayor_Color_RGBA     : Unsigned_32;
   end record with Convention => C;

   type Remote_Cursor is record
      Cursor_Tile_X       : Word_Val;
      Cursor_Tile_Y       : Word_Val;
      Preview_End_X       : Word_Val;
      Preview_End_Y       : Word_Val;
      Active_Tool_Subtype : Word_Val;
      Player_Slot         : Byte_Val;
      Is_Dragging_Preview : Byte_Val;
   end record with Convention => C;

   type Trade_Contract is record
      Contract_ID          : Word_Val;
      Seller_Player        : Byte_Val;
      Buyer_Player         : Byte_Val;
      Required_Pipe_Mask   : Byte_Val;
      Resource_Type        : Byte_Val;
      Stance               : Byte_Val;
      Breaker_Open         : Byte_Val;
      Max_Units_Per_Month  : Unsigned_32;
      Price_Per_Unit       : Integer_32;
      Cancellation_Penalty : Integer_32;
   end record with Convention => C;

   type Tax_Matrix is record
      Res_Low      : Byte_Val;
      Res_Med      : Byte_Val;
      Res_High     : Byte_Val;
      Com_Svc_Low  : Byte_Val;
      Com_Svc_High : Byte_Val;
      Com_Off_Med  : Byte_Val;
      Com_Off_High : Byte_Val;
      Ind_Agri     : Byte_Val;
      Ind_Dirty    : Byte_Val;
      Ind_Mfg      : Byte_Val;
      Ind_HT       : Byte_Val;
      Pad          : Pad_2;
   end record with Convention => C;

   type Civic_Budget is record
      Tile_X             : Word_Val;
      Tile_Y             : Word_Val;
      Auto_Scale_Enabled : Byte_Val;
      Funding_Percent    : Byte_Val;
   end record with Convention => C;

   subtype District_Name is Interfaces.C.char_array (0 .. 26);

   type District_CFG is record
      Policy_Mask  : Unsigned_32;
      Owner_Player : Byte_Val;
      Name         : District_Name;
   end record with Convention => C;

   type Line_Stops is array (0 .. Max_Line_Stops - 1) of Word_Val
     with Convention => C;

   type Transit_Line is record
      Stop_X             : Line_Stops;
      Stop_Y             : Line_Stops;
      Stop_Count         : Byte_Val;
      Transit_Mode       : Byte_Val;
      Headway_Budget_Pct : Byte_Val;
      Owner_Player       : Byte_Val;
      Line_Color_RGBA    : Unsigned_32;
   end record with Convention => C;

   type Route_Segment is record
      From_X      : Word_Val;
      From_Y      : Word_Val;
      To_X        : Word_Val;
      To_Y        : Word_Val;
      Volume      : Word_Val;
      Mode        : Byte_Val;
      Wealth_Tier : Byte_Val;
   end record with Convention => C;

   type Byte_Grid is array (Tile_Coord, Tile_Coord) of Byte_Val
     with Convention => C, Alignment => 64;
   type Word_Grid is array (Tile_Coord, Tile_Coord) of Word_Val
     with Convention => C, Alignment => 64;
   type Cadastral_Grid is array (Chunk_Coord, Chunk_Coord) of Chunk_Status
     with Convention => C, Alignment => 64;
   type Owner_Grid is array (Chunk_Coord, Chunk_Coord) of Byte_Val
     with Convention => C, Alignment => 64;
   type Dirty_Bitset is array (0 .. 3) of Unsigned_64 with Convention => C;

   type City_State is record
      Terrain_Height    : Byte_Grid;
      Zone_Type         : Byte_Grid;
      Wealth_Tier       : Byte_Grid;
      Road_Flags        : Byte_Grid;
      Utility_Mask      : Byte_Grid;
      Pollution         : Byte_Grid;
      Crime             : Byte_Grid;
      Fire_Risk         : Byte_Grid;
      Traffic           : Byte_Grid;
      Land_Value        : Byte_Grid;
      District_ID       : Byte_Grid;
      Service_Reach     : Byte_Grid;
      Building_ID       : Word_Grid;
      Ghost_Blueprint   : Word_Grid;
      Built_Month_Stamp : Word_Grid;
      Cadastral_Status  : Cadastral_Grid;
      Cadastral_Owner   : Owner_Grid;
      Chunk_Dirty_Bits  : Dirty_Bitset;
   end record with Convention => C, Alignment => 64;

   type Player_Economy is record
      Treasury_Simoleons : Integer_64;
      Taxes              : Tax_Matrix;
      Demand_Res         : Integer_8;
      Demand_Com         : Integer_8;
      Demand_Ind         : Integer_8;
      Auto_Water_Pipes   : Byte_Val;
      Auto_Bulldoze      : Byte_Val;
      Active_Flag        : Byte_Val;
      Pad                : Pad_2;
   end record with Convention => C;

   type Player_Array is array (Player_ID) of Player_Economy with Convention => C;
   type District_Array is array (0 .. Max_Districts - 1) of District_CFG
     with Convention => C;
   type Transit_Array is array (0 .. Max_Transit_Lines - 1) of Transit_Line
     with Convention => C;
   type Contract_Array is array (0 .. Max_Contracts - 1) of Trade_Contract
     with Convention => C;

   type World_Meta is record
      Global_Seed         : Unsigned_64;
      Current_Tick        : Unsigned_64;
      Current_Month_Index : Word_Val;
      Active_Map_Size     : Word_Val;
      Ruleset             : Byte_Val;
      Network_Graph_Dirty : Byte_Val;
      Active_Player_Count : Byte_Val;
      Pad                 : Byte_Val;
      Players             : Player_Array;
      Districts           : District_Array;
      Transit_Lines       : Transit_Array;
      Contracts           : Contract_Array;
   end record with Convention => C;
end SC3K.Types;
