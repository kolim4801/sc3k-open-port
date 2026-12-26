#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "sc3k_internal.h"
#include <time.h>
#include <stdio.h>
#include <string.h>

extern void adainit(void);
extern void adafinal(void);
#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }
#endif

static sc3k_city_state_t state_a, state_b;
static sc3k_world_meta_t meta_a;
static uint32_t fb[1280 * 800];
static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static sc3k_city_state_t *step(sc3k_city_state_t *a, int n)
{
    sc3k_city_state_t *b = a == &state_a ? &state_b : &state_a;
    for (int i = 0; i < n; ++i) {
        sc3k_sim_step_tick(a, b, &meta_a);
        sc3k_city_state_t *t = a; a = b; b = t;
    }
    return a;
}

static void init_two_players(void)
{
    sc3k_sim_init(&state_a, &meta_a, 0x5555ULL, SC3K_RULESET_HYBRID_SC3500);
    sc3k_player_attach_req_t req = {.joining_player_slot = 1, .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_EAST, .initial_span_chunks = 1};
    CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(state_a.cadastral_owner[7][9] == 1);
}

static int64_t command(sc3k_city_state_t *s, uint8_t player, uint8_t kind,
                       uint16_t subtype, uint16_t x, uint16_t y, uint16_t ex, uint16_t ey)
{
    sc3k_tool_command_t c = {.player_slot = player, .cmd_kind = kind, .tool_subtype = subtype,
        .start_x = x, .start_y = y, .end_x = ex, .end_y = ey};
    return sc3k_sim_apply_command(s, &meta_a, &c);
}

static void ui_event(sc3k_ui_state_t *ui, sc3k_ui_ev_kind_t kind)
{
    sc3k_ui_event_t ev = {.kind = kind, .source_device = SC3K_INPUT_GAMEPAD};
    CHECK(sc3k_ui_attach_handle_event(ui, &state_a, &meta_a, &ev, 1280, 800));
}

static void tap(sc3k_ui_state_t *ui, sc3k_ui_rect_t r)
{
    sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_TOUCH_TAP, .source_device = SC3K_INPUT_TOUCH,
        .x = r.x + r.w / 2, .y = r.y + r.h / 2};
    CHECK(sc3k_ui_attach_handle_event(ui, &state_a, &meta_a, &ev, 1280, 800));
}

static void test_neighbor_attach_and_ui(void)
{
    sc3k_sim_init(&state_a, &meta_a, 0x5555ULL, SC3K_RULESET_HYBRID_SC3500);
    for (int y = 7; y <= 8; ++y) for (int x = 7; x <= 8; ++x)
        CHECK(state_a.cadastral_owner[y][x] == 0);
    sc3k_player_attach_req_t req = {.target_neighbor_slot = 0};
    for (int i = 0; i < 4; ++i) {
        req.joining_player_slot = (uint8_t)(i + 1);
        req.attach_direction = (uint8_t)i;
        req.initial_span_chunks = (uint8_t)(i % 2 + 1);
        CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
        CHECK(meta_a.active_player_count == i + 2);
        CHECK(meta_a.players[i + 1].treasury_simoleons == 20000);
    }
    CHECK(state_a.cadastral_owner[6][7] == 1);
    CHECK(state_a.cadastral_owner[6][9] == 2 && state_a.cadastral_owner[7][10] == 2);
    CHECK(state_a.cadastral_owner[9][7] == 3);
    CHECK(state_a.cadastral_owner[6][5] == 4 && state_a.cadastral_owner[7][6] == 4);
    req = (sc3k_player_attach_req_t){.joining_player_slot = 5, .target_neighbor_slot = 1,
        .attach_direction = SC3K_ATTACH_CUSTOM, .anchor_chunk_x = 7, .anchor_chunk_y = 5,
        .initial_span_chunks = 1};
    CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(state_a.cadastral_owner[5][7] == 5 && meta_a.active_player_count == 6);
    CHECK(meta_a.players[5].treasury_simoleons == 20000);
    CHECK(!sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    req.joining_player_slot = 6; req.anchor_chunk_y = 6;
    CHECK(!sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    req.anchor_chunk_x = 0; req.anchor_chunk_y = 0;
    CHECK(!sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(meta_a.active_player_count == 6);

    sc3k_ui_state_t ui = {0};
    sc3k_ui_attach_open(&ui, 6);
    sc3k_ui_attach_render(fb, 1280, 800, &state_a, &ui);
    size_t i = 1; while (i < 1280u * 800u && fb[i] == fb[0]) ++i;
    CHECK(i < 1280u * 800u);
    ui_event(&ui, SC3K_UI_EV_NAV_DOWN);
    for (int n = 0; n < 3; ++n) ui_event(&ui, SC3K_UI_EV_NAV_RIGHT);
    CHECK(ui.ctrl.attach_draft.attach_direction == SC3K_ATTACH_CUSTOM);
    ui_event(&ui, SC3K_UI_EV_NAV_DOWN);
    for (int n = 0; n < 8; ++n) ui_event(&ui, SC3K_UI_EV_NAV_RIGHT);
    ui_event(&ui, SC3K_UI_EV_NAV_DOWN);
    for (int n = 0; n < 6; ++n) ui_event(&ui, SC3K_UI_EV_NAV_RIGHT);
    ui_event(&ui, SC3K_UI_EV_NAV_DOWN); ui_event(&ui, SC3K_UI_EV_NAV_DOWN);
    ui_event(&ui, SC3K_UI_EV_ACCEPT);
    CHECK(ui.ctrl.attach_confirmed && state_a.cadastral_owner[6][8] == 6);
    CHECK(meta_a.active_player_count == 7 && meta_a.players[6].treasury_simoleons == 20000);

    sc3k_ui_attach_open(&ui, 7);
    sc3k_ui_rect_t dec[6], inc[6], confirm, cancel;
    CHECK(sc3k_ui_attach_layout_rects(&ui, 1280, 800, dec, inc, &confirm, &cancel));
    tap(&ui, inc[1]); tap(&ui, inc[1]); tap(&ui, inc[1]);
    for (int n = 0; n < 8; ++n) tap(&ui, inc[2]);
    for (int n = 0; n < 9; ++n) tap(&ui, inc[3]);
    /* (8,9) borders player 0 and is free. */
    tap(&ui, confirm);
    CHECK(ui.ctrl.attach_confirmed && state_a.cadastral_owner[9][8] == 7);
    CHECK(meta_a.active_player_count == 8 && meta_a.players[7].treasury_simoleons == 20000);
}

static void test_sovereignty_100pct(void)
{
    init_two_players();
    uint64_t hash_before = sc3k_sim_hash_state(&state_a, &meta_a);
    for (uint8_t kind = 1; kind <= 10; ++kind) {
        CHECK(command(&state_a, 0, kind, 1, 580, 460, 582, 462) == -1);
        CHECK(sc3k_sim_hash_state(&state_a, &meta_a) == hash_before);
        CHECK(command(&state_a, 1, kind, 1, 455, 455, 457, 457) == -1);
        CHECK(sc3k_sim_hash_state(&state_a, &meta_a) == hash_before);
    }
    CHECK(command(&state_a, 0, SC3K_CMD_QUERY_INSPECT, 0, 580, 460, 580, 460) == 0);
    sc3k_route_segment_t routes[32];
    CHECK(sc3k_query_tile_routes(&state_a, 580, 460, routes, 32) <= 32);
}

static void test_physical_trade_and_breakers(void)
{
    init_two_players();
    CHECK(sc3k_border_check_links(&state_a, 0, 1) == 0);
    sc3k_trade_contract_t d = {.contract_id = 1, .seller_player = 0, .buyer_player = 1,
        .stance = SC3K_DEAL_STANDARD_TRADE, .max_units_per_month = 50, .price_per_unit = 10};
    for (int resource = 0; resource < 4; ++resource) {
        d.resource_type = (uint8_t)resource;
        CHECK(!sc3k_trade_upsert_contract(&meta_a, &state_a, &d));
    }
    const uint16_t types[] = {102, 103, 1, 101};
    for (int j = 0; j < 4; ++j) {
        CHECK(command(&state_a, 0, SC3K_CMD_BUILD_LINE, types[j], 575, 460 + j, 575, 460 + j) >= 0);
        CHECK(command(&state_a, 1, SC3K_CMD_BUILD_LINE, types[j], 576, 460 + j, 576, 460 + j) >= 0);
    }
    CHECK(sc3k_border_check_links(&state_a, 0, 1) == 0x0f);
    CHECK(sc3k_border_check_links(&state_a, 1, 0) == 0x0f);
    CHECK(command(&state_a, 0, SC3K_CMD_PLACE_BUILDING, 0x3001, 574, 460, 574, 460) >= 0);
    CHECK(command(&state_a, 0, SC3K_CMD_PLACE_BUILDING, 0x3002, 574, 461, 574, 461) >= 0);
    CHECK(command(&state_a, 1, SC3K_CMD_PAINT_RECT, 1, 577, 460, 577, 461) >= 0);
    sc3k_city_state_t *s = step(&state_a, 1);
    CHECK((s->utility_mask[460][577] & 1) != 0);
    CHECK((s->utility_mask[461][577] & 2) != 0);

    meta_a.players[1].taxes = (sc3k_tax_matrix_t){0};
    d.resource_type = 4; d.stance = SC3K_DEAL_COOP_AID;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    int64_t seller = meta_a.players[0].treasury_simoleons, buyer = meta_a.players[1].treasury_simoleons;
    s = step(s, 30);
    CHECK(meta_a.players[0].treasury_simoleons == seller - 500);
    CHECK(meta_a.players[1].treasury_simoleons == buyer + 500);
    d.stance = SC3K_DEAL_STANDARD_TRADE;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    seller = meta_a.players[0].treasury_simoleons; buyer = meta_a.players[1].treasury_simoleons;
    s = step(s, 30);
    CHECK(meta_a.players[0].treasury_simoleons == seller + 500);
    CHECK(meta_a.players[1].treasury_simoleons == buyer - 500);
    d.stance = SC3K_DEAL_PREDATORY_TARIFF;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    seller = meta_a.players[0].treasury_simoleons; buyer = meta_a.players[1].treasury_simoleons;
    int res = meta_a.players[1].demand_res, com = meta_a.players[1].demand_com;
    s = step(s, 30);
    CHECK(meta_a.players[0].treasury_simoleons == seller + 750);
    CHECK(meta_a.players[1].treasury_simoleons == buyer - 750);
    CHECK(meta_a.players[1].demand_res == res - 2 && meta_a.players[1].demand_com == com - 2);
    d.cancellation_penalty = 125;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    seller = meta_a.players[0].treasury_simoleons; buyer = meta_a.players[1].treasury_simoleons;
    d.max_units_per_month = 0;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    CHECK(meta_a.players[0].treasury_simoleons == seller - 125);
    CHECK(meta_a.players[1].treasury_simoleons == buyer + 125);

    d = (sc3k_trade_contract_t){.contract_id = 2, .seller_player = 0, .buyer_player = 1,
        .resource_type = 0, .required_pipe_mask = SC3K_PIPE_POWER,
        .stance = SC3K_DEAL_STANDARD_TRADE, .max_units_per_month = 50};
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    d.breaker_open = 1;
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    s = step(s, 1);
    CHECK((s->utility_mask[460][577] & 1) == 0);
    CHECK((s->utility_mask[461][577] & 2) != 0);
    d = (sc3k_trade_contract_t){.contract_id = 3, .seller_player = 0, .buyer_player = 1,
        .resource_type = 2, .required_pipe_mask = SC3K_PIPE_ROAD,
        .stance = SC3K_DEAL_EMBARGO_CUTOFF, .max_units_per_month = 50};
    CHECK(sc3k_trade_upsert_contract(&meta_a, s, &d));
    uint8_t pollution = s->pollution[460][576];
    s = step(s, 30);
    CHECK(s->pollution[460][576] > pollution);
}

static uint64_t framebuffer_hash(void)
{
    const unsigned char *bytes = (const unsigned char *)fb;
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < sizeof fb; ++i)
        hash = (hash ^ bytes[i]) * 1099511628211ULL;
    return hash;
}

static const sc3k_transit_line_t bus_line = {
    .stop_x = {572, 575}, .stop_y = {460, 460}, .stop_count = 2,
    .headway_budget_pct = 100, .owner_player = 0, .line_color_rgba = 0xffff8833u
};
static const sc3k_remote_cursor_t cursor = {576, 460, 580, 463, 1, 1, 1};

static void test_splitscreen_and_remote_cursors(void)
{
    sc3k_render_ctx_t *ctx = sc3k_render_create(NULL, fb, 1280, 800);
    CHECK(ctx != NULL);
    if (!ctx) return;
    init_two_players();
    CHECK(sc3k_transit_upsert_line(&meta_a, 1, &bus_line));
    for (int y = 458; y <= 462; ++y)
        for (int x = 572; x <= 579; ++x)
            state_a.district_id[y][x] = x < 576 ? 1 : 2;
    state_a.ghost_blueprint[461][574] = 1;
    state_a.ghost_blueprint[461][578] = 2;

    sc3k_ui_state_t ui = {0};
    sc3k_ui_init_state(&ui, &meta_a, 1280, 800, 1.0f);
    for (int i = 0; i < 2; ++i) {
        ui.viewports[i] = (sc3k_viewport_cam_t){
            .cam_x = 575.0f + i, .cam_z = 460.0f, .zoom = 2, .active_player = (uint8_t)i,
            .overlay_mask = SC3K_OVERLAY_BORDERS | SC3K_OVERLAY_TRANSIT |
                            SC3K_OVERLAY_DISTRICTS | SC3K_OVERLAY_GHOSTS};
    }
    ui.mayor_colors[1] = 0xff22ee44u;
    ui.remote_cursors[1] = cursor;
    const sc3k_split_layout_t layouts[] = {SC3K_SPLIT_VERTICAL, SC3K_SPLIT_HORIZONTAL};
    for (int i = 0; i < 2; ++i) {
        ui.split_layout = layouts[i];
        ui.remote_cursor_active[1] = false;
        CHECK(sc3k_render_frame(ctx, &state_a, &ui));
        uint64_t before = framebuffer_hash();
        ui.remote_cursor_active[1] = true;
        CHECK(sc3k_render_frame(ctx, &state_a, &ui));
        CHECK(framebuffer_hash() != before);
    }
    sc3k_render_destroy(ctx);
}

static sc3k_city_state_t net_states[3][2];
static sc3k_world_meta_t net_metas[3];

typedef struct {
    sc3k_sim_ext_t ext;
    unsigned applied;
    bool synced;
} test_ext_ctx_t;

static bool test_ext_callback(void *user, const sc3k_net_sim_ext_act_t *act,
                              sc3k_city_state_t *city, sc3k_world_meta_t *meta)
{
    test_ext_ctx_t *ctx = user;
    bool ok = sc3k_sim_ext_apply_net_act(&ctx->ext, city, meta, NULL, NULL, act);
    if (ok) ++ctx->applied;
    return ok;
}

static size_t test_ext_encode(void *user, uint8_t *out, size_t cap)
{
    test_ext_ctx_t *ctx = user;
    return sc3k_sim_ext_encode_snapshot(&ctx->ext, out, cap);
}

static bool test_ext_decode(void *user, const uint8_t *data, size_t len)
{
    test_ext_ctx_t *ctx = user;
    bool first = !ctx->synced;
    ctx->synced = sc3k_sim_ext_decode_snapshot(&ctx->ext, data, len, net_metas[0].active_map_size);
    if (first && ctx->synced) CHECK(net_metas[1].current_tick == 0);
    return ctx->synced;
}

static void test_sim_ext_lockstep(void)
{
    test_ext_ctx_t host_ctx = {0}, client_ctx = {0};
    sc3k_sim_ext_t *host_ext = &host_ctx.ext, *client_ext = &client_ctx.ext;
    sc3k_sim_ext_init(host_ext, 123, 2000);
    sc3k_sim_ext_init(client_ext, 123, 2000);
    host_ext->petition = (sc3k_petition_t){.active = true, .kind = 0, .aura_approve = 7};
    host_ext->scenario.active = true;
    snprintf(host_ext->scenario.title, sizeof host_ext->scenario.title, "Test Goal");
    host_ext->scenario.target_pop = 50000;
    host_ext->tutorial_active = true; host_ext->tutorial_mask = 0x05u;
    host_ext->disasters[40] = (sc3k_disaster_node_t){.active = true, .kind = 2, .x = 12, .y = 14,
        .fx = 12.0f, .fy = 14.0f, .ttl = 50, .intensity = 2};
    host_ext->ordinances_mask = 2;
    host_ext->loans[0] = (sc3k_loan_t){.active = true, .principal = 5000, .remaining = 5000, .monthly_payment = 100, .months_left = 50};
    sc3k_city_state_t *cur[] = {&net_states[0][0], &net_states[1][0]};
    sc3k_city_state_t *alt[] = {&net_states[0][1], &net_states[1][1]};
    sc3k_sim_init(cur[0], &net_metas[0], 0xCAFE5555ULL, SC3K_RULESET_HYBRID_SC3500);
    memset(&net_metas[1], 0, sizeof net_metas[1]);
    sc3k_net_ctx_t *host = sc3k_net_create_host(0, 2, 1);
    CHECK(host != NULL);
    if (!host) return;
    sc3k_net_configure_host(host, 1, false);
    sc3k_net_set_sim_ext_sync_callbacks(host, test_ext_encode, test_ext_decode, &host_ctx);
    sc3k_player_attach_req_t req = {.joining_player_slot = 1, .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_EAST, .initial_span_chunks = 1};
    sc3k_net_ctx_t *client = sc3k_net_create_client("127.0.0.1", sc3k_net_bound_port(host), &req, 1);
    CHECK(client != NULL);
    if (!client) { sc3k_net_destroy(host); return; }
    sc3k_net_set_sim_ext_callback(host, test_ext_callback, &host_ctx);
    sc3k_net_set_sim_ext_callback(client, test_ext_callback, &client_ctx);
    sc3k_net_set_sim_ext_sync_callbacks(client, test_ext_encode, test_ext_decode, &client_ctx);
    const sc3k_net_sim_ext_act_t acts[] = {
        {.op = SC3K_EXT_ACT_ORDINANCE, .arg0 = 0},
        {.op = SC3K_EXT_ACT_DEPT_FUNDING, .arg0 = 0, .value = 110},
        {.op = SC3K_EXT_ACT_TAKE_LOAN, .value = 10000},
        {.op = SC3K_EXT_ACT_DISASTER, .arg0 = 1, .x = 10, .y = 10},
        {.op = SC3K_EXT_ACT_PETITION, .arg0 = 1}
    };
    bool queued = false;
    sc3k_net_stats_t stats[2] = {0};
    for (int i = 0; i < 3000; ++i) {
        bool advanced = sc3k_net_step_buffers(host, &cur[0], &alt[0], &net_metas[0]);
        advanced |= sc3k_net_step_buffers(client, &cur[1], &alt[1], &net_metas[1]);
        sc3k_net_get_stats(host, &stats[0]);
        sc3k_net_get_stats(client, &stats[1]);
        if (!queued && stats[1].connected && client_ctx.synced) {
            CHECK(client_ext->scenario.active && strcmp(client_ext->scenario.title, "Test Goal") == 0 &&
                  client_ext->scenario.target_pop == 50000);
            CHECK(client_ext->tutorial_active && client_ext->tutorial_mask == 0x05u);
            CHECK(client_ext->disasters[40].active && client_ext->disasters[40].kind == 2 &&
                  client_ext->disasters[40].x == 12 && client_ext->disasters[40].y == 14);
            CHECK(client_ext->ordinances_mask == 2);
            CHECK(client_ext->loans[0].active && client_ext->loans[0].principal == 5000);
            CHECK(client_ext->petition.active && client_ext->petition.aura_approve == 7);
            CHECK(sc3k_net_queue_sim_ext(client, &(sc3k_net_sim_ext_act_t){.op = SC3K_EXT_ACT_ORDINANCE, .arg0 = 2}));
            for (size_t j = 0; j < sizeof(acts) / sizeof(acts[0]); ++j)
                CHECK(sc3k_net_queue_sim_ext(host, &acts[j]));
            queued = true;
        }
        if (host_ctx.applied == 5 && client_ctx.applied == 5 && sc3k_net_rejected_count(client) > 0) break;
        if (!advanced) nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
    }
    CHECK(queued && host_ctx.applied == 5 && client_ctx.applied == 5);
    CHECK(sc3k_net_rejected_count(client) > 0);
    CHECK(stats[0].desync_count == 0 && stats[1].desync_count == 0);
    CHECK(host_ext->ordinances_mask == 3 && host_ext->ordinances_mask == client_ext->ordinances_mask);
    CHECK(host_ext->dept_funding[0] == 110 && client_ext->dept_funding[0] == 110);
    unsigned host_loans = 0, client_loans = 0, host_disasters = 0, client_disasters = 0;
    for (int i = 0; i < SC3K_MAX_LOANS; ++i) {
        host_loans += host_ext->loans[i].active;
        client_loans += client_ext->loans[i].active;
        CHECK(host_ext->loans[i].active == client_ext->loans[i].active);
        CHECK(host_ext->loans[i].principal == client_ext->loans[i].principal);
    }
    for (int i = 0; i < SC3K_MAX_DISASTERS; ++i) {
        host_disasters += host_ext->disasters[i].active;
        client_disasters += client_ext->disasters[i].active;
    }
    CHECK(host_loans == 2 && client_loans == host_loans);
    CHECK(host_disasters == 2 && client_disasters == host_disasters);
    CHECK(!host_ext->petition.active && !client_ext->petition.active);
    CHECK(host_ext->aura == 7 && client_ext->aura == host_ext->aura);
    sc3k_net_destroy(client);
    sc3k_net_destroy(host);
}

static void test_loopback_udp_lockstep(void)
{
    sc3k_sim_init(&net_states[0][0], &net_metas[0], 0xCAFE5555ULL, SC3K_RULESET_HYBRID_SC3500);
    sc3k_net_ctx_t *host = sc3k_net_create_host(0, 4, 30);
    CHECK(host != NULL);
    if (!host) return;
    uint16_t port = sc3k_net_bound_port(host);
    CHECK(port != 0);
    sc3k_net_configure_host(host, 2, false);
    sc3k_player_attach_req_t req = {.joining_player_slot = 1, .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_EAST, .initial_span_chunks = 1};
    sc3k_net_ctx_t *c1 = sc3k_net_create_client("127.0.0.1", port, &req, 30);
    req.joining_player_slot = 2;
    req.attach_direction = SC3K_ATTACH_WEST;
    sc3k_net_ctx_t *c2 = sc3k_net_create_client("127.0.0.1", port, &req, 30);
    CHECK(c1 && c2);
    if (!c1 || !c2) goto cleanup;

    sc3k_net_ctx_t *peers[] = {host, c1, c2};
    sc3k_city_state_t *cur[3], *alt[3];
    sc3k_net_stats_t stats[3] = {0};
    for (int i = 0; i < 3; ++i) {
        cur[i] = &net_states[i][0];
        alt[i] = &net_states[i][1];
    }
    bool queued = false, traded = false;
    bool host_seen = false, c2_seen = false;
    for (int iteration = 0; iteration < 30000; ++iteration) {
        bool advanced = false;
        for (int i = 0; i < 3; ++i) {
            advanced |= sc3k_net_step_buffers(peers[i], &cur[i], &alt[i], &net_metas[i]);
            sc3k_net_get_stats(peers[i], &stats[i]);
        }
        if (!queued && stats[1].connected && stats[2].connected) {
            CHECK(stats[1].assigned_slot == 1 && stats[2].assigned_slot == 2);
            CHECK(sc3k_net_send_cursor(c1, &cursor));
            const uint16_t start[] = {572, 576, 444}, end[] = {575, 579, 447};
            for (int i = 0; i < 3; ++i) {
                sc3k_tool_command_t cmd = {.player_slot = (uint8_t)i,
                    .cmd_kind = SC3K_CMD_BUILD_LINE, .tool_subtype = 1,
                    .start_x = start[i], .end_x = end[i], .start_y = 460, .end_y = 460};
                CHECK(sc3k_net_queue_command(peers[i], &cmd));
            }
            CHECK(sc3k_net_queue_purchase(host, 0, 6, 7));
            CHECK(sc3k_net_queue_transit(host, 1, &bus_line));
            queued = true;
        }
        if (queued && (!host_seen || !c2_seen)) {
            sc3k_remote_cursor_t remote[SC3K_MAX_PLAYERS];
            bool active[SC3K_MAX_PLAYERS];
            sc3k_net_get_remote_cursors(host, remote, active);
            host_seen |= active[1];
            sc3k_net_get_remote_cursors(c2, remote, active);
            c2_seen |= active[1];
        }
        if (!traded && (sc3k_border_check_links(cur[0], 0, 1) & SC3K_PIPE_ROAD)) {
            sc3k_trade_contract_t deal = {.contract_id = 1, .seller_player = 0, .buyer_player = 1,
                .required_pipe_mask = SC3K_PIPE_ROAD, .resource_type = 3,
                .stance = SC3K_DEAL_STANDARD_TRADE, .max_units_per_month = 10, .price_per_unit = 2};
            CHECK(sc3k_net_queue_trade(host, &deal));
            traded = true;
        }
        if (stats[0].ticks_committed == 300 && stats[1].ticks_committed == 300 &&
            stats[2].ticks_committed == 300) break;
        if (!advanced) nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
    }
    CHECK(stats[1].connected && stats[2].connected);
    CHECK(host_seen && c2_seen);
    CHECK(queued && traded);
    CHECK(cur[0]->road_flags[460][447] != 0);
    CHECK(cur[0]->cadastral_owner[6][7] == 0);
    CHECK(net_metas[0].transit_lines[1].stop_count == 2);
    CHECK(net_metas[0].contracts[0].contract_id == 1);
    uint64_t hash = sc3k_sim_hash_state(cur[0], &net_metas[0]);
    for (int i = 0; i < 3; ++i) {
        CHECK(stats[i].ticks_committed == 300);
        CHECK(stats[i].desync_count == 0);
        CHECK((stats[i].bytes_sent + stats[i].bytes_recv) / 15.0 < 6000.0);
        if (i) CHECK(sc3k_sim_hash_state(cur[i], &net_metas[i]) == hash);
    }
cleanup:
    sc3k_net_destroy(c2);
    sc3k_net_destroy(c1);
    sc3k_net_destroy(host);
}

static void test_round1_net_and_trade_regressions(void)
{
    init_two_players();
    sc3k_player_attach_req_t req = {.joining_player_slot = 2, .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_WEST, .initial_span_chunks = 1};
    CHECK(sc3k_cadastral_attach_player(&state_a, &meta_a, &req));
    CHECK(command(&state_a, 0, SC3K_CMD_BUILD_LINE, 1, 575, 460, 575, 460) >= 0);
    CHECK(command(&state_a, 1, SC3K_CMD_BUILD_LINE, 1, 576, 460, 576, 460) >= 0);
    CHECK((sc3k_border_check_links(&state_a, 0, 1) & SC3K_PIPE_ROAD) != 0);
    sc3k_trade_contract_t deal = {.contract_id = 42, .seller_player = 0, .buyer_player = 1,
        .required_pipe_mask = SC3K_PIPE_ROAD, .resource_type = 3,
        .stance = SC3K_DEAL_STANDARD_TRADE, .max_units_per_month = 10,
        .cancellation_penalty = 250};
    CHECK(sc3k_trade_upsert_contract(&meta_a, &state_a, &deal));
    int64_t seller = meta_a.players[0].treasury_simoleons;
    int64_t buyer = meta_a.players[1].treasury_simoleons;
    int64_t third = meta_a.players[2].treasury_simoleons;
    deal.max_units_per_month = 0;
    deal.seller_player = 2;
    CHECK(!sc3k_trade_upsert_contract(&meta_a, &state_a, &deal));
    deal.seller_player = 0;
    deal.buyer_player = 2;
    CHECK(!sc3k_trade_upsert_contract(&meta_a, &state_a, &deal));
    CHECK(meta_a.players[0].treasury_simoleons == seller);
    CHECK(meta_a.players[1].treasury_simoleons == buyer);
    deal.buyer_player = 1;
    deal.cancellation_penalty = 99999;
    CHECK(sc3k_trade_upsert_contract(&meta_a, &state_a, &deal));
    CHECK(meta_a.players[0].treasury_simoleons == seller - 250);
    CHECK(meta_a.players[1].treasury_simoleons == buyer + 250);
    CHECK(meta_a.players[2].treasury_simoleons == third);

    const uint64_t seed = 0xCAFE5555ULL;
    sc3k_city_state_t *cur[] = {&net_states[0][0], &net_states[1][0]};
    sc3k_city_state_t *alt[] = {&net_states[0][1], &net_states[1][1]};
    sc3k_sim_init(cur[0], &net_metas[0], seed, SC3K_RULESET_HYBRID_SC3500);
    sc3k_net_ctx_t *host = sc3k_net_create_host(0, 4, 0);
    CHECK(host != NULL);
    if (!host) return;
    sc3k_net_configure_host(host, 0, false);
    req = (sc3k_player_attach_req_t){.joining_player_slot = 1, .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_CUSTOM, .anchor_chunk_x = 7, .anchor_chunk_y = 7,
        .initial_span_chunks = 1};
    CHECK(!sc3k_cadastral_attach_player(cur[0], &net_metas[0], &req));
    sc3k_net_ctx_t *client = sc3k_net_create_client("127.0.0.1", sc3k_net_bound_port(host), &req, 0);
    CHECK(client != NULL);
    if (client) {
        sc3k_net_stats_t host_stats = {0}, client_stats = {0};
        for (int i = 0; i < 8; ++i) {
            sc3k_net_step_buffers(host, &cur[0], &alt[0], &net_metas[0]);
            sc3k_net_step_buffers(client, &cur[1], &alt[1], &net_metas[1]);
            sc3k_net_get_stats(host, &host_stats);
            sc3k_net_get_stats(client, &client_stats);
            CHECK(!client_stats.connected);
            CHECK(host_stats.peer_count == 0);
        }
        CHECK(client_stats.bytes_recv > 0);
        CHECK(host_stats.ticks_committed > 0);
    }
    sc3k_net_destroy(client);
    sc3k_net_destroy(host);

    for (int i = 0; i < 2; ++i) {
        cur[i] = &net_states[i][0];
        alt[i] = &net_states[i][1];
    }
    sc3k_sim_init(cur[0], &net_metas[0], seed, SC3K_RULESET_HYBRID_SC3500);
    host = sc3k_net_create_host(0, 4, 1);
    CHECK(host != NULL);
    if (!host) return;
    sc3k_net_configure_host(host, 1, false);
    req.attach_direction = SC3K_ATTACH_EAST;
    client = sc3k_net_create_client("127.0.0.1", sc3k_net_bound_port(host), &req, 1);
    CHECK(client != NULL);
    if (!client) {
        sc3k_net_destroy(host);
        return;
    }

    enum { line_count = 20 };
    _Static_assert(line_count * (10 + 4 * SC3K_MAX_LINE_STOPS) > 1200,
                   "Transit actions must exceed the UDP packet cap");
    sc3k_transit_line_t line = {.stop_count = SC3K_MAX_LINE_STOPS,
        .headway_budget_pct = 100, .owner_player = 1, .line_color_rgba = 0xffff8833u};
    for (int i = 0; i < SC3K_MAX_LINE_STOPS; ++i) {
        line.stop_x[i] = 576 + i;
        line.stop_y[i] = 460;
    }
    sc3k_net_stats_t host_stats = {0}, client_stats = {0};
    bool queued = false;
    for (int i = 0; i < 3000; ++i) {
        bool advanced = sc3k_net_step_buffers(host, &cur[0], &alt[0], &net_metas[0]);
        advanced |= sc3k_net_step_buffers(client, &cur[1], &alt[1], &net_metas[1]);
        sc3k_net_get_stats(host, &host_stats);
        sc3k_net_get_stats(client, &client_stats);
        if (!queued && client_stats.connected) {
            for (int j = 0; j < line_count; ++j)
                CHECK(sc3k_net_queue_transit(client, j % SC3K_MAX_TRANSIT_LINES, &line));
            queued = true;
        }
        if (sc3k_net_committed_seq(client) == line_count &&
            host_stats.ticks_committed == client_stats.ticks_committed) break;
        if (!advanced) nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
    }
    CHECK(client_stats.connected && client_stats.assigned_slot == 1);
    CHECK(sc3k_net_committed_seq(client) == line_count);
    CHECK(host_stats.ticks_committed == client_stats.ticks_committed);
    CHECK(host_stats.desync_count == 0 && client_stats.desync_count == 0);
    for (int i = 0; i < line_count; ++i) {
        const sc3k_transit_line_t *committed = &net_metas[0].transit_lines[i % SC3K_MAX_TRANSIT_LINES];
        CHECK(committed->stop_count == SC3K_MAX_LINE_STOPS && committed->owner_player == 1);
    }
    if (client_stats.connected) {
        CHECK(sc3k_sim_hash_state(cur[0], &net_metas[0]) == sc3k_sim_hash_state(cur[1], &net_metas[1]));
    }
    sc3k_net_destroy(client);
    sc3k_net_destroy(host);

    for (int i = 0; i < 2; ++i) {
        cur[i] = &net_states[i][0];
        alt[i] = &net_states[i][1];
    }
    sc3k_sim_init(cur[0], &net_metas[0], seed, SC3K_RULESET_HYBRID_SC3500);
    host = sc3k_net_create_host(0, 4, 1);
    CHECK(host != NULL);
    if (!host) return;
    sc3k_net_configure_host(host, 1, false);
    req = (sc3k_player_attach_req_t){.joining_player_slot = 1, .target_neighbor_slot = 0,
        .attach_direction = 99, .initial_span_chunks = 1};
    client = sc3k_net_create_client("127.0.0.1", sc3k_net_bound_port(host), &req, 1);
    CHECK(client != NULL);
    if (client) {
        sc3k_net_stats_t stats[2] = {0};
        for (int i = 0; i < 50; ++i) {
            sc3k_net_step_buffers(host, &cur[0], &alt[0], &net_metas[0]);
            sc3k_net_step_buffers(client, &cur[1], &alt[1], &net_metas[1]);
            sc3k_net_get_stats(host, &stats[0]);
            sc3k_net_get_stats(client, &stats[1]);
            nanosleep(&(struct timespec){.tv_nsec = 100000}, NULL);
        }
        CHECK(stats[0].ticks_committed == 0);
        CHECK(stats[0].peer_count == 0);
        CHECK(!stats[1].connected);
    }
    sc3k_net_destroy(client);
    sc3k_net_destroy(host);
}

int main(void)
{
    adainit();
    test_neighbor_attach_and_ui();
    test_sovereignty_100pct();
    test_physical_trade_and_breakers();
    test_splitscreen_and_remote_cursors();
    test_sim_ext_lockstep();
    test_loopback_udp_lockstep();
    test_round1_net_and_trade_regressions();
    adafinal();
    if (failures) { fprintf(stderr, "M5 gate: %d failure(s)\n", failures); return 1; }
    puts("GATE M5 PASS");
    return 0;
}
