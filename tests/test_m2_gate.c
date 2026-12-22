#define _POSIX_C_SOURCE 200809L
#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }
#endif
#include "sc3k_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern void adainit(void);
extern void adafinal(void);
static sc3k_city_state_t state_a, state_b, state_c;
static sc3k_world_meta_t meta_a, meta_b, meta_c;
static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static sc3k_tool_command_t command(uint8_t kind, uint16_t subtype, uint16_t x, uint16_t y, uint16_t ex, uint16_t ey, uint8_t mod)
{
    sc3k_tool_command_t c = {0};
    c.cmd_kind = kind; c.tool_subtype = subtype; c.start_x = x; c.start_y = y;
    c.end_x = ex; c.end_y = ey; c.modifiers = mod;
    return c;
}
static int64_t apply(sc3k_tool_command_t c) { return sc3k_sim_apply_command(&state_a, &meta_a, &c); }
static void init(uint64_t seed) { sc3k_sim_init(&state_a, &meta_a, seed, SC3K_RULESET_HYBRID_SC3500); }

static void test_cadastral_and_embed(void)
{
    init(0x11223344ULL);
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        int expected = (x >= 7 && x <= 8 && y >= 7 && y <= 8) ? SC3K_CHUNK_OWNED_ACTIVE :
            (x >= 6 && x <= 9 && y >= 6 && y <= 9) ? SC3K_CHUNK_HALO_PASSIVE : SC3K_CHUNK_DORMANT;
        CHECK(state_a.cadastral_status[y][x] == expected);
        if (expected == SC3K_CHUNK_OWNED_ACTIVE) CHECK(state_a.cadastral_owner[y][x] == 0);
    }
    CHECK(meta_a.players[0].treasury_simoleons == 20000);
    CHECK(sc3k_cadastral_quote_price(&state_a, 0, 7, 7) == -1);
    int64_t price = sc3k_cadastral_quote_price(&state_a, 0, 7, 6);
    CHECK(price >= 0 && price < sc3k_cadastral_quote_price(&state_a, 0, 0, 0));
    CHECK(sc3k_cadastral_purchase(&state_a, &meta_a, 0, 7, 6));
    CHECK(meta_a.players[0].treasury_simoleons == 20000 - price);
    CHECK(state_a.cadastral_status[7][5] == SC3K_CHUNK_HALO_PASSIVE);
    for (int i = 0; i < 3; ++i) {
        const uint16_t xy[3][2] = {{320,448},{0,0},{448,448}};
        sc3k_tool_command_t c = command(SC3K_CMD_BUILD_LINE, SC3K_ROAD_STREET, xy[i][0], xy[i][1], xy[i][0], xy[i][1], 0);
        c.player_slot = 1;
        uint64_t h = sc3k_sim_hash_state(&state_a, &meta_a);
        CHECK(apply(c) == -1); CHECK(h == sc3k_sim_hash_state(&state_a, &meta_a));
    }
    sc3k_player_attach_req_t req = {0};
    req.joining_player_slot = 1; req.target_neighbor_slot = 0; req.attach_direction = SC3K_ATTACH_EAST; req.initial_span_chunks = 1;
    CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(meta_a.active_player_count == 2 && meta_a.players[1].treasury_simoleons == 20000);
    init(0x11223344ULL); req.attach_direction = SC3K_ATTACH_CUSTOM; req.anchor_chunk_x = 9; req.anchor_chunk_y = 7;
    CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(meta_a.active_player_count == 2 && meta_a.players[1].treasury_simoleons == 20000);
    const char *path = "/srv/storage/games/simcity-3000-unlimited/Cities/Berlin, Germany.sc3";
    if (access(path, F_OK) == 0) {
        CHECK(sc3k_load_sc3_city(path, &state_a, &meta_a));
        CHECK(meta_a.active_map_size == 256);
        uint16_t center = state_a.building_id[128][128];
        sc3k_cadastral_embed_256_to_1024(&state_a, &meta_a, 256);
        CHECK(meta_a.active_map_size == 1024 && state_a.building_id[512][512] == center);
        for (int y = 6; y <= 9; ++y) for (int x = 6; x <= 9; ++x) CHECK(state_a.cadastral_status[y][x] == SC3K_CHUNK_OWNED_ACTIVE);
        CHECK(state_a.cadastral_status[5][6] == SC3K_CHUNK_HALO_PASSIVE);
        for (int x = 384; x < 640; ++x) CHECK(abs((int)state_a.terrain_height[384][x] - (int)state_a.terrain_height[383][x]) <= 4);
        int locked = 0;
        for (int y = 384; y < 640; ++y) for (int x = 384; x < 640; ++x) {
            if ((y == 384 || y == 639 || x == 384 || x == 639) &&
                (state_a.road_flags[y][x] & SC3K_ROAD_TRUNK_LOCKED)) {
                ++locked;
                CHECK(apply(command(SC3K_CMD_BULLDOZE_RECT, 0, (uint16_t)x, (uint16_t)y,
                                    (uint16_t)x, (uint16_t)y, 0)) == -1);
            }
        }
        CHECK(locked > 0);
    }
}

static void test_tools_and_qol(void)
{
    init(0xCAFEBABEULL); meta_a.players[0].auto_water_pipes = 1;
    CHECK(apply(command(SC3K_CMD_BUILD_LINE, 1, 450,460,458,460,SC3K_MOD_AXIS_SNAP)) > 0);
    for (int x=450;x<=458;++x) CHECK((state_a.road_flags[460][x]&1) && (state_a.utility_mask[460][x]&4));
    CHECK(apply(command(SC3K_CMD_BUILD_LINE, 1, 450,461,458,461,SC3K_MOD_AXIS_SNAP)) > 0);
    for (int y=460;y<=461;++y) for(int x=450;x<=458;++x) CHECK((state_a.road_flags[y][x]&SC3K_ROAD_AVENUE) && state_a.building_id[y][x]==0x2bc4);
    uint64_t h = sc3k_sim_hash_state(&state_a,&meta_a);
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,450,470,458,470,SC3K_MOD_COST_PREVIEW)) > 0);
    CHECK(h == sc3k_sim_hash_state(&state_a,&meta_a));
    meta_a.players[0].auto_water_pipes = 0;
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,450,465,450,465,0)) == 10);
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,4,450,465,450,465,0)) == 50);
    for (int y=470;y<=475;++y) for(int x=470;x<=475;++x) if (x==470||x==475||y==470||y==475) {
        state_a.road_flags[y][x]=SC3K_ROAD_STREET; state_a.building_id[y][x]=0x1d;
    }
    CHECK(apply(command(SC3K_CMD_FLOOD_FILL_ZONE,1,472,472,472,472,0)) > 0);
    for(int y=471;y<=474;++y) for(int x=471;x<=474;++x) CHECK(state_a.zone_type[y][x]==1);
    CHECK(state_a.zone_type[469][472]==0);
    int64_t money=meta_a.players[0].treasury_simoleons;
    CHECK(apply(command(SC3K_CMD_PAINT_RECT,1,455,466,455,466,SC3K_MOD_GHOST_PLANNING))==0);
    CHECK(state_a.ghost_blueprint[466][455]!=0 && meta_a.players[0].treasury_simoleons==money);
    CHECK(apply(command(SC3K_CMD_COMMIT_GHOSTS,0,455,466,455,466,0))>0);
    CHECK(state_a.zone_type[466][455]==1 && meta_a.players[0].treasury_simoleons<money);
    const uint8_t zones[2]={1,2}, empty[2]={0,0}; const uint16_t buildings[2]={0,0};
    const char *toml="/srv/storage/tmp/sc3k_bp_test.toml", *bin="/srv/storage/tmp/sc3k_bp_test.bin";
    CHECK(sc3k_blueprint_save_toml(toml,1,2,1,zones,empty,empty,buildings));
    CHECK(sc3k_blueprint_load_toml(toml,1));
    CHECK(sc3k_blueprint_save_bin(bin,2,2,1,zones,empty,empty,buildings));
    CHECK(sc3k_blueprint_load_bin(bin,2));
    CHECK(apply(command(SC3K_CMD_STAMP_BLUEPRINT,2,460,466,460,466,SC3K_MOD_ROTATE_90))>0);
    CHECK(state_a.zone_type[466][460]==1 && state_a.zone_type[467][460]==2);
    (void)remove(toml); (void)remove(bin);
    money=meta_a.players[0].treasury_simoleons;
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,452,468,452,468,0))==10);
    CHECK(apply(command(SC3K_CMD_BULLDOZE_RECT,0,452,468,452,468,0))==0);
    CHECK(meta_a.players[0].treasury_simoleons==money);
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,453,468,453,468,0))==10);
    sc3k_city_state_t *a=&state_a,*b=&state_b;
    for(int i=0;i<30;++i) { sc3k_sim_step_tick(a,b,&meta_a); sc3k_city_state_t *t=a;a=b;b=t; }
    if(a!=&state_a) memcpy(&state_a,a,sizeof(state_a));
    money=meta_a.players[0].treasury_simoleons;
    CHECK(apply(command(SC3K_CMD_BULLDOZE_RECT,0,453,468,453,468,0))==10);
    CHECK(meta_a.players[0].treasury_simoleons==money-10);
    money=meta_a.players[0].treasury_simoleons;
    CHECK(apply(command(SC3K_CMD_PAINT_RECT,1,454,468,454,468,0))>0);
    CHECK(apply(command(SC3K_CMD_UNDO_LAST,0,454,468,454,468,0))==0);
    CHECK(state_a.zone_type[468][454]==0 && meta_a.players[0].treasury_simoleons==money);
    CHECK(apply(command(SC3K_CMD_TERRAFORM,0,455,468,455,468,0))>=0);
    CHECK(apply(command(SC3K_CMD_PAINT_DISTRICT,1,456,468,456,468,0))>=0);
    CHECK(apply(command(SC3K_CMD_SET_JUNC_RULE,1,450,465,450,465,0))>=0);
    CHECK(apply(command(SC3K_CMD_QUERY_INSPECT,0,400,400,400,400,0))>=0);
}

static void test_networks(void)
{
    init(0xCAFEBABEULL);
    meta_a.players[0].auto_water_pipes=1;
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,450,450,468,450,0))>0);
    CHECK(apply(command(SC3K_CMD_PLACE_BUILDING,0x3001,450,451,450,451,0))>0);
    CHECK(apply(command(SC3K_CMD_PLACE_BUILDING,0x3002,452,451,452,451,0))>0);
    CHECK(apply(command(SC3K_CMD_PLACE_BUILDING,0x3003,454,451,454,451,0))>0);
    CHECK(apply(command(SC3K_CMD_PAINT_RECT,1,460,451,460,451,0))>0);
    CHECK(apply(command(SC3K_CMD_PAINT_RECT,1,474,451,474,451,0))>0);
    CHECK(apply(command(SC3K_CMD_BUILD_LINE,1,472,450,476,450,0))>0);
    sc3k_sim_step_tick(&state_a,&state_b,&meta_a);
    CHECK((state_b.utility_mask[451][460]&3)==3);
    CHECK((state_b.service_reach[451][460]&3)!=0);
    CHECK((state_b.service_reach[451][474]&3)==0);
    CHECK(sc3k_sim_apply_command(&state_b,&meta_a,&(sc3k_tool_command_t){.start_x=450,.end_x=450,.start_y=451,.end_y=451,.cmd_kind=SC3K_CMD_BULLDOZE_RECT})>=0);
    sc3k_sim_step_tick(&state_b,&state_a,&meta_a);
    CHECK((state_a.utility_mask[451][460]&1)==0);
}

static bool event(sc3k_input_state_t *in, sc3k_input_ev_kind_t kind, int a, int b, sc3k_tool_command_t *out)
{
    sc3k_input_event_t ev = { .kind=kind, .a=a, .b=b };
    return sc3k_input_feed_event(in,&ev,&state_a,out);
}
static void input_command(sc3k_input_state_t *in, int device, int zone, sc3k_tool_command_t *out)
{
    int sx=zone?456:455, sy=zone?456:455, ex=zone?456:465;
    if (device==0) {
        in->cmd_kind=zone?SC3K_CMD_PAINT_RECT:SC3K_CMD_BUILD_LINE; in->tool_subtype=1;
        (void)event(in,SC3K_EV_MOUSE_MOVE,sx,sy,out); (void)event(in,SC3K_EV_MOUSE_DOWN,sx,sy,out);
        CHECK(event(in,SC3K_EV_MOUSE_UP,ex,sy,out));
    } else if (device==1) {
        (void)event(in,SC3K_EV_GAMEPAD_LT_RADIAL,1,0,out);
        (void)event(in,SC3K_EV_GAMEPAD_RADIAL_PICK,zone?1:0,0,out);
        (void)event(in,SC3K_EV_GAMEPAD_RADIAL_PICK,0,0,out);
        (void)event(in,SC3K_EV_GAMEPAD_DPAD_STEP,sx-(int)in->cursor_x,sy-(int)in->cursor_y,out);
        (void)event(in,SC3K_EV_GAMEPAD_CONFIRM,1,0,out);
        (void)event(in,SC3K_EV_GAMEPAD_DPAD_STEP,ex-sx,0,out);
        CHECK(event(in,SC3K_EV_GAMEPAD_CONFIRM,0,0,out));
    } else {
        in->cmd_kind=zone?SC3K_CMD_PAINT_RECT:SC3K_CMD_BUILD_LINE; in->tool_subtype=1;
        /* Feed events in tile coordinates; the crosshair offset is a UI concern. */
        int screen_y=sy-in->touch_crosshair_offset_y;
        (void)event(in,SC3K_EV_TOUCH_DOWN,sx,screen_y+in->touch_crosshair_offset_y,out);
        (void)event(in,SC3K_EV_TOUCH_DRAG,ex,screen_y+in->touch_crosshair_offset_y,out);
        CHECK(event(in,SC3K_EV_TOUCH_CONFIRM_BUTTON,0,0,out));
    }
}
static void test_input_determinism(void)
{
    sc3k_sim_init(&state_a,&meta_a,0xDEADBEEF1234ULL,SC3K_RULESET_HYBRID_SC3500);
    sc3k_sim_init(&state_b,&meta_b,0xDEADBEEF1234ULL,SC3K_RULESET_HYBRID_SC3500);
    sc3k_sim_init(&state_c,&meta_c,0xDEADBEEF1234ULL,SC3K_RULESET_HYBRID_SC3500);
    sc3k_input_state_t in[3]; sc3k_tool_command_t cmds[3];
    for(int i=0;i<3;++i) { sc3k_input_init(&in[i],0,1024); in[i].modifiers=SC3K_MOD_AXIS_SNAP; }
    (void)event(&in[1],SC3K_EV_HANDHELD_PADDLE,2,0,&cmds[1]);
    CHECK(in[1].glyph_set==SC3K_GLYPH_STEAM_DECK);
    for(int zone=0;zone<2;++zone) {
        for(int i=0;i<3;++i) input_command(&in[i],i,zone,&cmds[i]);
        CHECK(sizeof(sc3k_tool_command_t)==16);
        CHECK(memcmp(&cmds[0],&cmds[1],sizeof(cmds[0]))==0);
        CHECK(memcmp(&cmds[0],&cmds[2],sizeof(cmds[0]))==0);
        CHECK(sc3k_sim_apply_command(&state_a,&meta_a,&cmds[0])>=0);
        CHECK(sc3k_sim_apply_command(&state_b,&meta_b,&cmds[1])>=0);
        CHECK(sc3k_sim_apply_command(&state_c,&meta_c,&cmds[2])>=0);
        CHECK(sc3k_sim_hash_state(&state_a,&meta_a)==sc3k_sim_hash_state(&state_b,&meta_b));
        CHECK(sc3k_sim_hash_state(&state_a,&meta_a)==sc3k_sim_hash_state(&state_c,&meta_c));
    }
}
static double now_ms(void)
{
    struct timespec t; if(clock_gettime(CLOCK_MONOTONIC,&t)!=0) { perror("clock_gettime"); ++failures; return 0; }
    return (double)t.tv_sec*1000.0+(double)t.tv_nsec/1000000.0;
}
static void test_floodfill_1024_perf(void)
{
    init(42);
    for(int y=0;y<16;++y) for(int x=0;x<16;++x) { state_a.cadastral_status[y][x]=SC3K_CHUNK_OWNED_ACTIVE; state_a.cadastral_owner[y][x]=0; }
    for(int y=0;y<1024;++y) for(int x=0;x<1024;++x) if(y%64==0 || x%64==0) {
        state_a.utility_mask[y][x]|=4; state_a.building_id[y][x]=0x000e;
    }
    state_a.building_id[0][0]=0x3001; state_a.building_id[0][960]=0x3002;
    state_a.building_id[960][0]=0x3002; state_a.building_id[960][960]=0x3001;
    memcpy(&state_b,&state_a,sizeof(state_a));
    double floodfill_ms=0,dirty=0,clean=0;
    for(int i=0;i<12;++i) {
        double start=now_ms(); sc3k_networks_run_floodfill_c(&state_a,&meta_a); double elapsed=now_ms()-start;
        if(i>=2) floodfill_ms+=elapsed;
    }
    floodfill_ms/=10;
    for(int i=0;i<12;++i) {
        meta_a.network_graph_dirty=1; double start=now_ms(); sc3k_sim_step_tick(&state_a,&state_b,&meta_a); double d=now_ms()-start;
        meta_a.network_graph_dirty=0; start=now_ms(); sc3k_sim_step_tick(&state_b,&state_a,&meta_a); double c=now_ms()-start;
        if(i>=2) { dirty+=d; clean+=c; }
    }
    dirty/=10; clean/=10;
    printf("floodfill_1024_ms=%.3f tick_dirty_ms=%.3f tick_clean_ms=%.3f floodfill_delta_ms=%.3f\n", floodfill_ms, dirty, clean, dirty - clean);
#ifdef NDEBUG
    CHECK(floodfill_ms < 0.5);
    CHECK(dirty - clean < 0.5);
#endif
}
int main(void)
{
    adainit();
    test_cadastral_and_embed(); test_tools_and_qol(); test_networks(); test_input_determinism(); test_floodfill_1024_perf();
    adafinal();
    if(failures) { fprintf(stderr,"M2 gate: %d failure(s)\n",failures); return 1; }
    puts("GATE M2 PASS"); return 0;
}
