#include "sc3k_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include <inttypes.h>
#include <stdatomic.h>

void sc3k_ui_step_camera_smooth(sc3k_ui_state_t *ui, const sc3k_world_meta_t *meta, float dt_sec)
{
    if (!ui) return;
    float dt = fminf(fmaxf(dt_sec, 0.0f), 0.05f);
    float limit = (float)(meta && meta->active_map_size ? meta->active_map_size : 1024);
    float decay = expf(-dt * 12.0f), alpha = 1.0f - expf(-dt * 14.0f);
    for (int v = 0; v < 2; ++v) {
        sc3k_viewport_cam_t *cam = &ui->viewports[v];
        cam->cam_x += ui->cam_vel_x[v] * dt;
        cam->cam_z += ui->cam_vel_z[v] * dt;
        ui->cam_vel_x[v] *= decay;
        ui->cam_vel_z[v] *= decay;
        if (fabsf(ui->cam_vel_x[v]) < 0.01f) ui->cam_vel_x[v] = 0.0f;
        if (fabsf(ui->cam_vel_z[v]) < 0.01f) ui->cam_vel_z[v] = 0.0f;
        if (ui->cam_glide_active[v]) {
            float tx = fminf(fmaxf(ui->cam_glide_x[v], 0.0f), limit);
            float tz = fminf(fmaxf(ui->cam_glide_z[v], 0.0f), limit);
            cam->cam_x += (tx - cam->cam_x) * alpha;
            cam->cam_z += (tz - cam->cam_z) * alpha;
            if (hypotf(tx - cam->cam_x, tz - cam->cam_z) < 0.05f) {
                cam->cam_x = tx; cam->cam_z = tz;
                ui->cam_glide_active[v] = false;
            }
        }
        cam->cam_x = fminf(fmaxf(cam->cam_x, 0.0f), limit);
        cam->cam_z = fminf(fmaxf(cam->cam_z, 0.0f), limit);
    }
}

static _Atomic uint64_t mm_revision = 0;
void sc3k_ui_invalidate_minimap(void) { atomic_fetch_add_explicit(&mm_revision, 1u, memory_order_relaxed); }

/* Cache identity is kept here because the UI state only stores the value and month. */
static pthread_mutex_t population_mutex = PTHREAD_MUTEX_INITIALIZER;
static const sc3k_ui_state_t *population_ui;
static uint64_t population_seed;
static int64_t population_info_pop;
static int64_t population_initial_sim_pop;
static uint32_t population_year, population_doy;
static char population_name[sizeof(((sc3k_ui_state_t *)0)->city_info.city_name)];

/* Caller holds population_mutex. */
static bool population_identity_matches(const sc3k_ui_state_t *ui, uint64_t seed)
{
    return ui == population_ui && seed == population_seed &&
        population_info_pop == (ui->city_info.valid ? ui->city_info.population : 0) &&
        population_initial_sim_pop == (ui->city_info.valid ? ui->city_info.initial_sim_pop : 0) &&
        population_year == (ui->city_info.valid ? ui->city_info.year : 0) &&
        population_doy == (ui->city_info.valid ? ui->city_info.day_of_year : 0) &&
        strncmp(population_name, ui->city_info.valid ? ui->city_info.city_name : "",
                sizeof(population_name)) == 0;
}

static int clamp_int(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int wrap(int v, int n) { v %= n; return v < 0 ? v + n : v; }
static int count_items(sc3k_ui_panel_id_t p)
{
    static const int counts[] = {0, 14, 4, 7, 4, 7, 14};
    return p >= SC3K_PANEL_TAXES && p <= SC3K_PANEL_TOOLS ? counts[p] : 0;
}
static bool panel_mp_locked(const sc3k_ui_state_t *ui)
{
    return ui && ui->net_multiplayer &&
        (ui->ctrl.active_panel == SC3K_PANEL_TAXES ||
         ui->ctrl.active_panel == SC3K_PANEL_CIVIC ||
         ui->ctrl.active_panel == SC3K_PANEL_DISTRICTS);
}
static unsigned player_index(const sc3k_ui_state_t *ui)
{ return ui->viewports[0].active_player < SC3K_MAX_PLAYERS ? ui->viewports[0].active_player : 0; }
sc3k_ui_ctrl_t *sc3k_ui_get_ctrl(sc3k_ui_state_t *ui) { return ui ? &ui->ctrl : NULL; }
float sc3k_ui_compute_scale(int w, int h, float display_scale)
{
    float s = isfinite(display_scale) && display_scale >= 1.0f ? display_scale : 1.0f;
    if (w <= 1280 && h <= 800 && s < 1.25f) s = 1.25f;
    return s > 2.0f ? 2.0f : s;
}
float sc3k_ui_effective_font_pt(const sc3k_ui_state_t *ui, int w, int h)
{
    float s = ui && isfinite(ui->ui_scale) && ui->ui_scale >= 1.0f ? ui->ui_scale : sc3k_ui_compute_scale(w, h, 1.0f);
    if (s > 2.0f) s = 2.0f;
    return 12.0f * s;
}
void sc3k_ui_init_state(sc3k_ui_state_t *ui, sc3k_world_meta_t *meta, int w, int h, float scale)
{
    if (!ui) return;
    memset(&ui->ctrl, 0, sizeof(ui->ctrl));
    ui->ticker_last_slot = -1;
    ui->ctrl.active_drawer = -1;
    if (ui->sim_speed == 0) ui->sim_speed = 1;
    ui->ctrl.initialized = true;
    ui->ctrl.active_panel = SC3K_PANEL_TAXES;
    ui->ctrl.active_device = SC3K_INPUT_MOUSE_KB;
    ui->ctrl.glyph_set = SC3K_GLYPH_MOUSE_KB;
    ui->ui_scale = sc3k_ui_compute_scale(w, h, scale);
    ui->world_meta = meta;
    ui->ctrl.civic_draft.auto_scale_enabled = 1;
    ui->ctrl.civic_draft.funding_percent = 100;
    ui->ctrl.transit_draft.stop_count = 2;
    ui->ctrl.transit_draft.headway_budget_pct = 100;
    ui->ctrl.trade_draft.max_units_per_month = 100;
    ui->ctrl.trade_draft.price_per_unit = 10;
    pthread_mutex_lock(&population_mutex);
    ui->display_population = 0;
    ui->display_population_month = 0;
    ui->display_population_valid = false;
    if (population_ui == ui) {
        population_ui = NULL;
        population_seed = 0;
        population_info_pop = 0;
        population_initial_sim_pop = 0;
        population_year = population_doy = 0;
        population_name[0] = '\0';
    }
    pthread_mutex_unlock(&population_mutex);
    sc3k_ui_update_ticker(ui, NULL, meta, 0);
}

static bool hit(sc3k_ui_rect_t r, int x, int y)
{
    return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y &&
        (int64_t)x < (int64_t)r.x + r.w && (int64_t)y < (int64_t)r.y + r.h;
}

enum { PILL_COUNT = 9, OPTIONS_PILL = 8, MAX_DRAWER_ITEMS = 8 };
enum { PAUSE_BTN, PLAY_BTN, SPEED_BTN, QUERY_BTN, DOCK_BUTTONS };
enum { ZOOM_IN, ZOOM_OUT, ROTATE_LEFT, ROTATE_RIGHT, LAYERS, MAP_BUTTONS };

typedef struct {
    const char *label;
    uint8_t cmd;
    uint16_t subtype;
    uint32_t overlay;
    sc3k_ui_panel_id_t panel;
    sc3k_dialog_id_t dialog;
    bool query;
    uint32_t icon;
} drawer_item_t;

typedef struct {
    int count;
    drawer_item_t items[MAX_DRAWER_ITEMS];
} drawer_t;

static const drawer_t drawers[PILL_COUNT] = {
    {.count = 7, .items = {{.label="Raise", .cmd=SC3K_CMD_TERRAFORM, .subtype=0},
         {.label="Lower", .cmd=SC3K_CMD_TERRAFORM, .subtype=1}, {.label="Level", .cmd=SC3K_CMD_TERRAFORM, .subtype=2},
         {.label="Trees", .cmd=SC3K_CMD_TERRAFORM, .subtype=4, .icon=0x2001u}, { .label="Water", .cmd=SC3K_CMD_TERRAFORM, .subtype=3, .icon=0x2002u},
         {.label="Clear", .cmd=SC3K_CMD_BULLDOZE_RECT, .icon=0x2006u}, {.label="Undo", .cmd=SC3K_CMD_UNDO_LAST, .icon=0x2005u}}},
    {.count = 4, .items = {{.label="Res", .cmd=SC3K_CMD_PAINT_RECT, .subtype=1, .icon=0x3001u}, {.label="Com", .cmd=SC3K_CMD_PAINT_RECT, .subtype=2, .icon=0x3002u},
         {.label="Ind", .cmd=SC3K_CMD_PAINT_RECT, .subtype=3, .icon=0x3003u},
         {.label="Clear", .cmd=SC3K_CMD_BULLDOZE_RECT, .icon=0x3008u}}},
    {.count = 8, .items = {{.label="Road", .cmd=SC3K_CMD_BUILD_LINE, .subtype=SC3K_ROAD_STREET, .icon=0x4001u},
         {.label="Hwy", .cmd=SC3K_CMD_BUILD_LINE, .subtype=SC3K_ROAD_HIGHWAY, .icon=0x4002u},
         {.label="Rail", .cmd=SC3K_CMD_BUILD_LINE, .subtype=101, .icon=0x4003u},
         {.label="Subway", .cmd=SC3K_CMD_BUILD_LINE, .subtype=104, .icon=0x4004u},
         {.label="Bridge", .cmd=SC3K_CMD_BUILD_LINE, .subtype=105, .icon=0x4005u},
         {.label="Tunnel", .cmd=SC3K_CMD_BUILD_LINE, .subtype=107, .icon=0x4006u},
         {.label="Ramp", .cmd=SC3K_CMD_BUILD_LINE, .subtype=108, .icon=0x4007u},
         {.label="Clear", .cmd=SC3K_CMD_BULLDOZE_RECT, .icon=0x400au}}},
    {.count = 8, .items = {{.label="Power", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3001, .icon=0x5002u},
         {.label="Line", .cmd=SC3K_CMD_BUILD_LINE, .subtype=102, .icon=0x5003u},
         {.label="Pump", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3002, .icon=0x5009u},
         {.label="Pipe", .cmd=SC3K_CMD_BUILD_LINE, .subtype=103, .icon=0x5004u},
         {.label="Landfill", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x00e3},
         {.label="Inciner", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x00e4},
         {.label="PipesV", .overlay=SC3K_OVERLAY_UNDERGROUND, .icon=0x5005u},
         {.label="Clear", .cmd=SC3K_CMD_BULLDOZE_RECT, .icon=0x500bu}}},
    {.count = 8, .items = {{.label="Police", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3003, .icon=0x6002u}, {.label="Fire", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3004, .icon=0x6003u},
         {.label="Care", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3005, .icon=0x6004u}, {.label="Edu", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x3006, .icon=0x6006u},
         {.label="Park", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x00d1}, {.label="Seaport", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x00e7},
         {.label="Airport", .cmd=SC3K_CMD_PLACE_BUILDING, .subtype=0x00e8},
         {.label="Clear", .cmd=SC3K_CMD_BULLDOZE_RECT, .icon=0x600au}}},
    {.count = 3, .items = {{.label="Landmarks", .dialog=SC3K_DIALOG_LANDMARKS}, {.label="Smog", .overlay=SC3K_OVERLAY_POLLUTION, .icon=0xa001u},
         {.label="Flow", .overlay=SC3K_OVERLAY_TRAFFIC, .icon=0xa003u}}},
    {0},
    {.count = 7, .items = {{.label="Budget", .dialog=SC3K_DIALOG_BUDGET}, {.label="Charts", .dialog=SC3K_DIALOG_CHARTS},
         {.label="Maps", .dialog=SC3K_DIALOG_DATAMAPS}, {.label="Advis.", .dialog=SC3K_DIALOG_ADVISORS},
         {.label="Ords.", .dialog=SC3K_DIALOG_ORDINANCES}, {.label="Loans", .dialog=SC3K_DIALOG_LOANS_DEALS},
         {.label="Query", .query=true, .icon=0x8011u}}}
};

static const uint32_t overlay_presets[] = {0, SC3K_OVERLAY_TRAFFIC, SC3K_OVERLAY_LAND_VALUE,
    SC3K_OVERLAY_POLLUTION, SC3K_OVERLAY_CONTOURS, SC3K_OVERLAY_BORDERS};

typedef struct {
    sc3k_ui_rect_t sidebar, pills[PILL_COUNT], drawer, tools[MAX_DRAWER_ITEMS];
    sc3k_ui_rect_t dock, ticker, fields[4], dock_buttons[DOCK_BUTTONS];
    sc3k_ui_rect_t map, map_buttons[MAP_BUTTONS], rci, news;
} hud_layout_t;

static hud_layout_t hud_layout(int w, int h, int active_drawer)
{
    static const int pill_y[] = {3, 39, 75, 111, 147, 219, 291, 327, 363};
    hud_layout_t hud = {0};
    int sidebar_h = clamp_int(h - 164, 0, h);
    int panel_h = clamp_int(sidebar_h, 0, 417);
    int sidebar_x = clamp_int(w - 96, 0, w);
    int panel_y = (sidebar_h - panel_h) / 2;
    int pill_x = clamp_int(sidebar_x + 33, sidebar_x, w - 1);
    hud.sidebar = (sc3k_ui_rect_t){sidebar_x, 0, w - sidebar_x, sidebar_h};
    for (int i = 0; i < PILL_COUNT; ++i) {
        int top = pill_y[i] * panel_h / 417;
        int bottom = (pill_y[i] + 32) * panel_h / 417;
        hud.pills[i] = (sc3k_ui_rect_t){pill_x, panel_y + top,
            clamp_int(w - pill_x, 1, 56), clamp_int(bottom - top, 1, 32)};
    }

    if (active_drawer >= 0 && active_drawer < PILL_COUNT && drawers[active_drawer].count) {
        int count = drawers[active_drawer].count;
        int bottom = clamp_int(h - 172, 0, h);
        int top = bottom > 16 ? 8 : 0;
        int step = clamp_int((bottom - top - 4) / count, 0, 36);
        int height = step * count + 4;
        if (step > 0 && sidebar_x >= 42) {
            int y = clamp_int(hud.pills[active_drawer].y, top, bottom - height);
            hud.drawer = (sc3k_ui_rect_t){sidebar_x - 42, y, 42, height};
            for (int i = 0; i < count; ++i)
                hud.tools[i] = (sc3k_ui_rect_t){sidebar_x - 39, y + 2 + i * step, 36, step};
        }
    }

    int mx = w - 160, my = h - 164;
    hud.map = (sc3k_ui_rect_t){mx, my, 160, 164};
    hud.map_buttons[ZOOM_IN] = (sc3k_ui_rect_t){mx + 14, my + 100, 26, 29};
    hud.map_buttons[ZOOM_OUT] = (sc3k_ui_rect_t){mx + 119, my + 100, 26, 29};
    hud.map_buttons[ROTATE_LEFT] = (sc3k_ui_rect_t){mx + 34, my + 120, 26, 29};
    hud.map_buttons[ROTATE_RIGHT] = (sc3k_ui_rect_t){mx + 99, my + 120, 26, 29};
    hud.map_buttons[LAYERS] = (sc3k_ui_rect_t){mx + 118, my + 4, 36, 35};
    hud.rci = (sc3k_ui_rect_t){mx - 41, h - 88, 41, 88};
    hud.news = (sc3k_ui_rect_t){mx - 39, h - 87, 33, 30};

    int dock_w = clamp_int(w - 200, 0, w);
    int dock_x = clamp_int(dock_w - 824, 0, dock_w), dock_y = h - 64;
    int controls_w = clamp_int(dock_w, 0, 112);
    int controls_x = dock_w - controls_w;
    hud.dock = (sc3k_ui_rect_t){0, dock_y, dock_w, 64};
    hud.dock_buttons[PAUSE_BTN] = (sc3k_ui_rect_t){controls_x, dock_y + 4, 22 * controls_w / 112, 22};
    hud.dock_buttons[PLAY_BTN] = (sc3k_ui_rect_t){controls_x + 28 * controls_w / 112,
        dock_y + 4, 26 * controls_w / 112, 22};
    hud.dock_buttons[SPEED_BTN] = (sc3k_ui_rect_t){controls_x + 3 * controls_w / 112,
        dock_y + 29, 48 * controls_w / 112, 23};
    hud.dock_buttons[QUERY_BTN] = (sc3k_ui_rect_t){controls_x + 62 * controls_w / 112,
        dock_y + 7, 40 * controls_w / 112, 39};
    if (controls_x > 7) {
        int field_w = controls_x - dock_x;
        hud.ticker = (sc3k_ui_rect_t){7, dock_y + 5, controls_x - 7 - field_w * 7 / 712, 17};
        const int edges[][2] = {{8, 367}, {371, 480}, {485, 633}, {638, 704}};
        for (int i = 0; i < 4; ++i) {
            int left = i == 0 ? 8 : dock_x + edges[i][0] * field_w / 712;
            int right = dock_x + edges[i][1] * field_w / 712;
            hud.fields[i] = (sc3k_ui_rect_t){left, dock_y + 24, right - left, 20};
        }
    }
    return hud;
}

bool sc3k_ui_point_over_hud(const sc3k_ui_state_t *ui, int fb_w, int fb_h, int sx, int sy)
{
    if (ui && ui->active_dialog != SC3K_DIALOG_NONE) return true;
    if (sx < 0 || sx >= fb_w || sy < 0 || sy >= fb_h) return false;
    const sc3k_ui_ctrl_t *c = ui ? &ui->ctrl : NULL;
    if (c && (c->menu_open || c->attach_open || c->query_popup_open)) return true;
    if (sx >= fb_w - 96 || (sy >= fb_h - 164 && sx >= fb_w - 160) ||
        (sy >= fb_h - 64 && sx < fb_w - 160) ||
        (sy >= fb_h - 88 && sx >= fb_w - 201)) return true;
    return c && c->initialized && c->active_drawer >= 0 &&
        hit(hud_layout(fb_w, fb_h, c->active_drawer).drawer, sx, sy);
}

static void adjust_item(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta, int idx, int delta)
{
    if (panel_mp_locked(ui)) return;
    bool host_paused = ui->net_multiplayer && !ui->net_client && ui->sim_paused;
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    unsigned player = player_index(ui);
    int n = meta && meta->active_map_size ? meta->active_map_size : 1;
    if (idx < 0 || idx >= count_items(c->active_panel)) return;
    switch (c->active_panel) {
    case SC3K_PANEL_TAXES:
        if (!meta) break;
        if (idx < 11) {
            sc3k_tax_matrix_t *t = &meta->players[player].taxes;
            uint8_t *fields[] = {&t->res_low,&t->res_med,&t->res_high,&t->com_svc_low,&t->com_svc_high,&t->com_off_med,&t->com_off_high,&t->ind_agri,&t->ind_dirty,&t->ind_mfg,&t->ind_ht};
            *fields[idx] = (uint8_t)clamp_int((int)*fields[idx] + delta, 0, 20);
        } else if (idx == 11) meta->ruleset = !meta->ruleset;
        else if (idx == 12) meta->players[player].auto_water_pipes = !meta->players[player].auto_water_pipes;
        else meta->players[player].auto_bulldoze = !meta->players[player].auto_bulldoze;
        break;
    case SC3K_PANEL_CIVIC:
        if (idx == 0) {
            c->civic_tile_x = (uint16_t)wrap((int)c->civic_tile_x + delta, n);
            c->civic_draft.tile_x = c->civic_tile_x;
            (void)sc3k_civic_get_budget(c->civic_tile_x, c->civic_tile_y, &c->civic_draft);
            c->civic_draft.tile_x = c->civic_tile_x;
        } else if (idx == 1) c->civic_draft.auto_scale_enabled = !c->civic_draft.auto_scale_enabled;
        else if (idx == 2) c->civic_draft.funding_percent = (uint8_t)clamp_int((int)c->civic_draft.funding_percent + delta * 5, 0, 150);
        else { c->civic_draft.tile_x = c->civic_tile_x; c->civic_draft.tile_y = c->civic_tile_y; (void)sc3k_civic_set_budget(&c->civic_draft); }
        break;
    case SC3K_PANEL_DISTRICTS:
        if (idx == 0) c->selected_district = (uint8_t)clamp_int((int)c->selected_district + delta, 0, 255);
        else if (meta) meta->districts[c->selected_district].policy_mask ^= 1u << (idx - 1);
        break;
    case SC3K_PANEL_TRANSIT:
        if (idx == 0) c->selected_line = (uint8_t)clamp_int((int)c->selected_line + delta, 0, 127);
        else if (idx == 1) c->transit_draft.transit_mode = (uint8_t)wrap((int)c->transit_draft.transit_mode + delta, 3);
        else if (idx == 2) c->transit_draft.headway_budget_pct = (uint8_t)clamp_int((int)c->transit_draft.headway_budget_pct + delta * 10, 10, 200);
        else if (meta && !host_paused) {
            c->transit_draft.stop_count = 2;
            double cx = (double)ui->viewports[0].cam_x;
            double cz = (double)ui->viewports[0].cam_z;
            if (isfinite(cx) && isfinite(cz) && (cx >= 1.0 || cz >= 1.0)) {
                double max_coord = (double)(n - 1);
                if (cx < 0.0) cx = 0.0;
                else if (cx > max_coord) cx = max_coord;
                if (cz < 0.0) cz = 0.0;
                else if (cz > max_coord) cz = max_coord;
                int bx = (int)cx;
                int by = (int)cz;
                c->transit_draft.stop_x[0] = (uint16_t)bx;
                c->transit_draft.stop_y[0] = (uint16_t)by;
                int bx2 = bx + 4 < n ? bx + 4 : bx >= 4 ? bx - 4 : (bx > 0 ? 0 : n - 1);
                c->transit_draft.stop_x[1] = (uint16_t)bx2;
                c->transit_draft.stop_y[1] = (uint16_t)by;
            } else {
                c->transit_draft.stop_x[0] = c->transit_draft.stop_y[0] = (uint16_t)clamp_int(2, 0, n - 1);
                c->transit_draft.stop_x[1] = (uint16_t)clamp_int(4, 0, n - 1);
                c->transit_draft.stop_y[1] = (uint16_t)clamp_int(2, 0, n - 1);
            }
            c->transit_draft.owner_player = (uint8_t)player;
            if (sc3k_transit_upsert_line(meta, c->selected_line, &c->transit_draft)) {
                ui->last_meta_edit.kind = SC3K_POLL_EDIT_TRANSIT;
                ui->last_meta_edit.slot = c->selected_line;
                ui->last_meta_edit.transit = meta->transit_lines[c->selected_line];
            }
        }
        break;
    case SC3K_PANEL_TRADE:
        if (idx == 0) c->selected_contract = (uint8_t)clamp_int((int)c->selected_contract + delta, 0, 63);
        else if (idx == 1) c->trade_draft.buyer_player = (uint8_t)clamp_int((int)c->trade_draft.buyer_player + delta, 0, 7);
        else if (idx == 2) c->trade_draft.resource_type = (uint8_t)clamp_int((int)c->trade_draft.resource_type + delta, 0, 4);
        else if (idx == 3) c->trade_draft.stance = (uint8_t)clamp_int((int)c->trade_draft.stance + delta, 0, 3);
        else if (idx == 4) c->trade_draft.breaker_open = !c->trade_draft.breaker_open;
        else if (idx == 5) c->trade_draft.price_per_unit = clamp_int((int)clamp_int(c->trade_draft.price_per_unit, 0, 500) + delta * 10, 0, 500);
        else if (meta && city && !host_paused) {
            c->trade_draft.contract_id = (uint16_t)(c->selected_contract + 1); c->trade_draft.seller_player = (uint8_t)player; c->trade_draft.max_units_per_month = 100;
            if (sc3k_trade_upsert_contract(meta, city, &c->trade_draft)) {
                uint8_t contract_slot = c->selected_contract;
                for (uint8_t s = 0; s < SC3K_MAX_CONTRACTS; ++s) {
                    if (meta->contracts[s].contract_id == c->trade_draft.contract_id) {
                        contract_slot = s;
                        break;
                    }
                }
                ui->last_meta_edit.kind = SC3K_POLL_EDIT_TRADE;
                ui->last_meta_edit.slot = contract_slot;
                ui->last_meta_edit.trade = c->trade_draft;
            }
        }
        break;
    case SC3K_PANEL_TOOLS:
        if (idx == 0) c->selected_blueprint = (uint8_t)clamp_int((int)c->selected_blueprint + delta, 0, 15);
        else if (idx == 1) c->rotation_idx = (uint8_t)wrap((int)c->rotation_idx + delta, 4);
        else if (idx == 2) c->ghost_mode = !c->ghost_mode;
        else if (idx == 3) ui->split_layout = (sc3k_split_layout_t)wrap((int)ui->split_layout + delta, 3);
        else if (idx == 4) { float s = isfinite(ui->ui_scale) ? ui->ui_scale : 1.0f; s += (float)delta * 0.125f; ui->ui_scale = s < 1.0f ? 1.0f : s > 2.0f ? 2.0f : s; }
        else ui->viewports[0].overlay_mask ^= 1u << (idx - 5);
        break;
    default: break;
    }
}

static int ui_text_cell(const sc3k_ui_state_t *ui, int w, int h);
static sc3k_ui_rect_t main_modal_rect(const sc3k_ui_state_t *ui, int w, int h);
static sc3k_ui_rect_t query_modal_rect(const sc3k_ui_state_t *ui, int w, int h);

static sc3k_ui_rect_t centered_modal(int w, int h, int max_w, int max_h)
{
    int mw = clamp_int(w, 0, max_w), mh = clamp_int(h, 0, max_h);
    return (sc3k_ui_rect_t){(w - mw) / 2, (h - mh) / 2, mw, mh};
}

static int ui_text_cell(const sc3k_ui_state_t *ui, int w, int h)
{
    return clamp_int((int)(sc3k_ui_effective_font_pt(ui, w, h) / 12.0f + 0.5f), 1, 2);
}
static sc3k_ui_rect_t main_modal_rect(const sc3k_ui_state_t *ui, int w, int h)
{
    int ms = ui_text_cell(ui, w, h);
    return centered_modal(w, h, 520 * ms, 440 * ms);
}
static sc3k_ui_rect_t query_modal_rect(const sc3k_ui_state_t *ui, int w, int h)
{
    int ms = ui_text_cell(ui, w, h);
    return centered_modal(w, h, 320 * ms, 200 * ms);
}

static sc3k_ui_rect_t modal_confirm(sc3k_ui_rect_t modal)
{
    int margin = modal.w >= 32 && modal.h >= 32 ? 8 : 0;
    int size = clamp_int(modal.h - margin, 1, 36);
    size = clamp_int(modal.w - margin, 1, size);
    return (sc3k_ui_rect_t){modal.x + modal.w - size - margin,
        modal.y + modal.h - size - margin, size, size};
}

static sc3k_ui_rect_t query_hist_button(sc3k_ui_rect_t modal)
{
    sc3k_ui_rect_t r = modal_confirm(modal);
    r.x -= r.w + 4;
    return r;
}

static sc3k_ui_rect_t query_sign_button(sc3k_ui_rect_t modal)
{
    sc3k_ui_rect_t r = query_hist_button(modal);
    r.x -= r.w + 4;
    return r;
}

static bool query_can_toggle_historical(const sc3k_ui_state_t *ui, const sc3k_city_state_t *city)
{
    int x = ui->ctrl.query_tile_x, y = ui->ctrl.query_tile_y;
    return !ui->net_multiplayer && ui->sim_ext && city && x >= 0 && y >= 0 &&
           x < SC3K_MAX_SIZE && y < SC3K_MAX_SIZE && city->building_id[y][x] != 0;
}

bool sc3k_ui_layout_rects(const sc3k_ui_state_t *ui, int w, int h, sc3k_ui_rect_t *tabs, sc3k_ui_rect_t *dec, sc3k_ui_rect_t *inc, size_t max, sc3k_ui_rect_t *menu, sc3k_ui_rect_t *confirm)
{
    if (tabs) memset(tabs, 0, 6 * sizeof(*tabs));
    if (dec) for (size_t i = 0; i < max; ++i) dec[i] = (sc3k_ui_rect_t){0};
    if (inc) for (size_t i = 0; i < max; ++i) inc[i] = (sc3k_ui_rect_t){0};
    if (menu) *menu = (sc3k_ui_rect_t){0};
    if (confirm) *confirm = (sc3k_ui_rect_t){0};
    if (!ui || w <= 0 || h <= 0) return false;
    if (menu) *menu = hud_layout(w, h, -1).pills[OPTIONS_PILL];
    int ms = ui_text_cell(ui, w, h);
    sc3k_ui_rect_t modal = main_modal_rect(ui, w, h);
    if (confirm) *confirm = modal_confirm(modal);
    int pad = modal.w >= 32 ? 8 : 0;
    int left = modal.x + pad, inner_w = modal.w - 2 * pad;
    int tab_y = clamp_int(modal.h / 6, 0, 32 * ms), tab_h = clamp_int(modal.h / 8, 1, 26 * ms);
    int gap = inner_w >= 48 ? 4 : 0;
    if (tabs) for (int i = 0; i < 6; ++i) {
        int x = inner_w * i / 6;
        int tw = inner_w * (i + 1) / 6 - x - gap;
        tabs[i] = (sc3k_ui_rect_t){left + x, modal.y + tab_y, clamp_int(tw, 1, inner_w), tab_h};
    }
    int row_y = clamp_int(tab_y + tab_h + 4, 0, modal.h - 1);
    int footer_h = clamp_int(modal.h / 6, 0, 60 * ms);
    int row_max = 22 * ms;
    int row_space = clamp_int(modal.h - row_y - footer_h, 1, 14 * row_max);
    int half = inner_w / 2;
    for (int i = 0; i < 14 && (size_t)i < max; ++i) {
        int y = row_y + row_space * i / 14;
        int rh = clamp_int(row_y + row_space * (i + 1) / 14 - y, 1, row_max);
        if (dec) dec[i] = (sc3k_ui_rect_t){left, modal.y + y, clamp_int(half, 1, inner_w), rh};
        if (inc) inc[i] = (sc3k_ui_rect_t){left + half, modal.y + y, inner_w - half, rh};
    }
    return true;
}

static int map_size(const sc3k_world_meta_t *meta)
{
    return meta && meta->active_map_size ? clamp_int(meta->active_map_size, 1, SC3K_MAX_SIZE) : 256;
}

/* Invert the minimap projection using the slopes above and below its widest row. */
static bool minimap_tile(sc3k_ui_rect_t map, int sx, int sy, int n, int *x, int *z)
{
    if (!hit(map, sx, sy)) return false;
    int dy = sy - map.y - 70;
    int dx = sx - map.x - 80;
    int rise = dy < 0 ? 56 : 72;
    if (abs(dx) * rise + abs(dy) * 67 > 67 * rise) return false;
    int denominator = 2 * 67 * rise;
    if (x) *x = clamp_int((67 * (rise + dy) - dx * rise) * n / denominator, 0, n - 1);
    if (z) *z = clamp_int((67 * (rise + dy) + dx * rise) * n / denominator, 0, n - 1);
    return true;
}

bool sc3k_ui_point_on_minimap(const sc3k_ui_state_t *ui, int w, int h, int x, int y)
{
    hud_layout_t hl = hud_layout(w, h, ui ? ui->ctrl.active_drawer : -1);
    for (int i = 0; i < MAP_BUTTONS; ++i)
        if (hit(hl.map_buttons[i], x, y)) return false;
    int tx = 0, tz = 0;
    return minimap_tile(hl.map, x, y, 1, &tx, &tz);
}

static void camera_jump(sc3k_ui_state_t *ui, float x, float z)
{
    float dx = x - ui->viewports[0].cam_x, dz = z - ui->viewports[0].cam_z;
    ui->cam_glide_x[0] = x; ui->cam_glide_z[0] = z;
    ui->cam_glide_active[0] = dx * dx + dz * dz > 4.0f;
    ui->cam_vel_x[0] = ui->cam_vel_z[0] = 0.0f;
    ui->viewports[0].cam_x = x; ui->viewports[0].cam_z = z;
}

static void update_device(sc3k_ui_ctrl_t *c, const sc3k_ui_event_t *ev)
{
    c->active_device = ev->kind == SC3K_UI_EV_HANDHELD_PADDLE ? SC3K_INPUT_HANDHELD : ev->source_device;
    switch (c->active_device) {
    case SC3K_INPUT_GAMEPAD: c->glyph_set = ev->is_steam_deck ? SC3K_GLYPH_STEAM_DECK : SC3K_GLYPH_GAMEPAD_XBOX; break;
    case SC3K_INPUT_HANDHELD: c->glyph_set = SC3K_GLYPH_STEAM_DECK; break;
    case SC3K_INPUT_TOUCH: c->glyph_set = SC3K_GLYPH_TOUCH; break;
    default: c->glyph_set = SC3K_GLYPH_MOUSE_KB; break;
    }
}

enum { ATTACH_ACTION_ROW = 5, ATTACH_ROW_COUNT = 6 };

/* Match the default owner colors used by the isometric renderer. */
static const uint32_t default_mayor_colors[SC3K_MAX_PLAYERS] = {
    0xffffad42u, 0xff5050ffu, 0xff63de56u, 0xff37deffu,
    0xffed63cdu, 0xff43a0ffu, 0xffe6eb42u, 0xffff8297u
};

void sc3k_ui_attach_open(sc3k_ui_state_t *ui, uint8_t joining_slot)
{
    if (!ui || ui->net_multiplayer) return;
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    if (joining_slot >= SC3K_MAX_PLAYERS) joining_slot = 1;
    c->attach_open = true;
    c->attach_focus = 0;
    c->attach_confirmed = false;
    c->attach_draft = (sc3k_player_attach_req_t){
        .joining_player_slot = joining_slot,
        .attach_direction = SC3K_ATTACH_EAST,
        .initial_span_chunks = 1,
        .mayor_color_rgba = default_mayor_colors[joining_slot]
    };
}

typedef struct {
    sc3k_ui_rect_t modal, title, grid;
    sc3k_ui_rect_t dec[ATTACH_ROW_COUNT], inc[ATTACH_ROW_COUNT];
    sc3k_ui_rect_t confirm, cancel;
} attach_layout_t;

static attach_layout_t attach_layout(int w, int h)
{
    attach_layout_t layout = {0};
    int mw = clamp_int(w, 0, 560);
    int mh = clamp_int(h, 0, 332);
    int x = (w - mw) / 2, y = (h - mh) / 2;
    layout.modal = (sc3k_ui_rect_t){x, y, mw, mh};

    int px = mw >= 32 ? 8 : 0, py = mh >= 32 ? 8 : 0;
    int inner_w = mw - 2 * px, inner_h = mh - 2 * py;
    int title_h = inner_h >= 112 ? 28 : 0;
    layout.title = (sc3k_ui_rect_t){x + px, y + py, inner_w, title_h};

    int top = y + py + title_h;
    int controls_h = inner_h - title_h;
    int rows_h = controls_h * ATTACH_ROW_COUNT / (ATTACH_ROW_COUNT + 1);
    int grid_limit = clamp_int(inner_w / 3, 0, rows_h);
    int grid_size = grid_limit / SC3K_GRID_CHUNKS * SC3K_GRID_CHUNKS;
    layout.grid = (sc3k_ui_rect_t){x + px, top + (rows_h - grid_size) / 2, grid_size, grid_size};

    int preview_w = grid_size > 0 ? grid_size + 4 : 0;
    int left = x + px + preview_w;
    int controls_w = inner_w - preview_w;
    int half = controls_w / 2;
    for (int i = 0; i < ATTACH_ROW_COUNT; ++i) {
        int row_top = controls_h * i / (ATTACH_ROW_COUNT + 1);
        int row_bottom = controls_h * (i + 1) / (ATTACH_ROW_COUNT + 1);
        layout.dec[i] = (sc3k_ui_rect_t){left, top + row_top, half, row_bottom - row_top};
        layout.inc[i] = (sc3k_ui_rect_t){left + half, top + row_top, controls_w - half, row_bottom - row_top};
    }
    layout.confirm = (sc3k_ui_rect_t){left, top + rows_h, half, controls_h - rows_h};
    layout.cancel = (sc3k_ui_rect_t){left + half, top + rows_h, controls_w - half, controls_h - rows_h};
    return layout;
}

bool sc3k_ui_attach_layout_rects(const sc3k_ui_state_t *ui, int w, int h,
                                sc3k_ui_rect_t item_dec[6], sc3k_ui_rect_t item_inc[6],
                                sc3k_ui_rect_t *confirm_btn, sc3k_ui_rect_t *cancel_btn)
{
    bool valid = ui && w > 0 && h > 0;
    attach_layout_t layout = valid ? attach_layout(w, h) : (attach_layout_t){0};
    if (item_dec) memcpy(item_dec, layout.dec, sizeof(layout.dec));
    if (item_inc) memcpy(item_inc, layout.inc, sizeof(layout.inc));
    if (confirm_btn) *confirm_btn = layout.confirm;
    if (cancel_btn) *cancel_btn = layout.cancel;
    return valid;
}

static void adjust_attach(sc3k_ui_ctrl_t *c, int delta)
{
    sc3k_player_attach_req_t *req = &c->attach_draft;
    switch (c->attach_focus) {
    case 0:
        req->target_neighbor_slot = (uint8_t)clamp_int(req->target_neighbor_slot + delta, 0, SC3K_MAX_PLAYERS - 1);
        break;
    case 1:
        req->attach_direction = (uint8_t)clamp_int(req->attach_direction + delta, SC3K_ATTACH_NORTH, SC3K_ATTACH_CUSTOM);
        break;
    case 2:
        req->anchor_chunk_x = (uint8_t)clamp_int(req->anchor_chunk_x + delta, 0, SC3K_GRID_CHUNKS - 1);
        break;
    case 3:
        req->anchor_chunk_y = (uint8_t)clamp_int(req->anchor_chunk_y + delta, 0, SC3K_GRID_CHUNKS - 1);
        break;
    case 4:
        req->initial_span_chunks = (uint8_t)clamp_int(req->initial_span_chunks + delta, 1, 2);
        break;
    }
}

static void confirm_attach(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta)
{
    if (ui->net_multiplayer) return;
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    const sc3k_player_attach_req_t *req = &c->attach_draft;
    if (city && meta && req->joining_player_slot < SC3K_MAX_PLAYERS &&
        sc3k_cadastral_attach_player(city, meta, req)) {
        c->attach_confirmed = true;
        ui->mayor_colors[req->joining_player_slot] = req->mayor_color_rgba;
        c->attach_open = false;
    }
}

bool sc3k_ui_attach_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city,
                                 sc3k_world_meta_t *meta, const sc3k_ui_event_t *ev, int w, int h)
{
    if (!ui || !ev) return false;
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    update_device(c, ev);
    if (!c->attach_open) return false;

    switch (ev->kind) {
    case SC3K_UI_EV_NAV_UP: case SC3K_UI_EV_NAV_DOWN:
        c->attach_focus = wrap(wrap(c->attach_focus, ATTACH_ROW_COUNT) +
                               (ev->kind == SC3K_UI_EV_NAV_DOWN ? 1 : -1), ATTACH_ROW_COUNT);
        return true;
    case SC3K_UI_EV_NAV_LEFT: case SC3K_UI_EV_NAV_RIGHT:
        adjust_attach(c, ev->kind == SC3K_UI_EV_NAV_LEFT ? -1 : 1);
        return true;
    case SC3K_UI_EV_ACCEPT:
        if (c->attach_focus == ATTACH_ACTION_ROW) confirm_attach(ui, city, meta);
        else adjust_attach(c, 1);
        return true;
    case SC3K_UI_EV_BACK:
        c->attach_open = false;
        return true;
    case SC3K_UI_EV_TOUCH_TAP: case SC3K_UI_EV_MOUSE_CLICK: {
        sc3k_ui_rect_t dec[ATTACH_ROW_COUNT], inc[ATTACH_ROW_COUNT], confirm, cancel;
        if (!sc3k_ui_attach_layout_rects(ui, w, h, dec, inc, &confirm, &cancel)) return false;
        if (hit(confirm, ev->x, ev->y)) {
            confirm_attach(ui, city, meta);
            return true;
        }
        if (hit(cancel, ev->x, ev->y)) {
            c->attach_open = false;
            return true;
        }
        for (int i = 0; i < ATTACH_ROW_COUNT; ++i) {
            bool decrement = hit(dec[i], ev->x, ev->y);
            if (!decrement && !hit(inc[i], ev->x, ev->y)) continue;
            c->attach_focus = i;
            if (i == ATTACH_ACTION_ROW) confirm_attach(ui, city, meta);
            else adjust_attach(c, decrement ? -1 : 1);
            return true;
        }
        return false;
    }
    default: return false;
    }
}

bool sc3k_ui_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta, sc3k_tool_command_t *out, const sc3k_ui_event_t *ev, int w, int h)
{
    if (!ui || !ev) return false;
    ui->last_meta_edit.kind = SC3K_POLL_EDIT_NONE;
    if (ui->active_dialog != SC3K_DIALOG_NONE) {
        sc3k_ui_dialog_handle_event(ui, city, meta, ev, w, h);
        return true;
    }
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    if (c->attach_open) return sc3k_ui_attach_handle_event(ui, city, meta, ev, w, h);
    if (c->query_popup_open) {
        if (ev->kind == SC3K_UI_EV_BACK || ev->kind == SC3K_UI_EV_ACCEPT) {
            c->query_popup_open = false;
            return true;
        }
        if (ev->kind == SC3K_UI_EV_TOUCH_TAP || ev->kind == SC3K_UI_EV_MOUSE_CLICK) {
            sc3k_ui_rect_t qmodal = query_modal_rect(ui, w, h);
            int x = c->query_tile_x, y = c->query_tile_y;
            if (!ui->net_multiplayer && ui->sim_ext && city && x >= 0 && y >= 0 &&
                x < SC3K_MAX_SIZE && y < SC3K_MAX_SIZE && hit(query_sign_button(qmodal), ev->x, ev->y)) {
                if (!sc3k_sim_ext_remove_signpost(ui->sim_ext, (uint16_t)x, (uint16_t)y)) {
                    char name[96] = "District Landmark";
                    uint16_t building = city->building_id[y][x];
                    if (building && (!sc3k_assets_get_building_name(ui->assets, building, name, sizeof(name)) || !name[0]))
                        snprintf(name, sizeof(name), "District Landmark");
                    (void)sc3k_sim_ext_set_signpost(ui->sim_ext, (uint16_t)x, (uint16_t)y, name);
                }
                sc3k_ui_push_sfx(ui, SC3K_SFX_CHECKBOX);
                return true;
            }
            if (query_can_toggle_historical(ui, city) && hit(query_hist_button(qmodal), ev->x, ev->y)) {
                sc3k_sim_ext_toggle_historical(ui->sim_ext, (uint16_t)c->query_tile_x, (uint16_t)c->query_tile_y);
                sc3k_ui_push_sfx(ui, SC3K_SFX_CHECKBOX);
                return true;
            }
            if (hit(modal_confirm(qmodal), ev->x, ev->y) || !hit(qmodal, ev->x, ev->y))
                c->query_popup_open = false;
            return true;
        }
        return true;
    }
    update_device(c, ev);
    if (!count_items(c->active_panel)) c->active_panel = SC3K_PANEL_TAXES;
    int count = count_items(c->active_panel);
    c->focus_index = clamp_int(c->focus_index, 0, count - 1);
    switch (ev->kind) {
    case SC3K_UI_EV_OPEN_MENU: c->menu_open = !c->menu_open; sc3k_ui_push_sfx(ui, c->menu_open ? SC3K_SFX_CLICK : SC3K_SFX_CLOSE); return true;
    case SC3K_UI_EV_TAB_PREV: case SC3K_UI_EV_TAB_NEXT:
        c->active_panel = (sc3k_ui_panel_id_t)(1 + wrap((int)c->active_panel - 1 + (ev->kind == SC3K_UI_EV_TAB_NEXT ? 1 : -1), 6)); c->menu_open = true; c->focus_index = 0; return true;
    case SC3K_UI_EV_NAV_UP: case SC3K_UI_EV_NAV_DOWN:
        c->focus_index = wrap(c->focus_index + (ev->kind == SC3K_UI_EV_NAV_DOWN ? 1 : -1), count); return true;
    case SC3K_UI_EV_NAV_LEFT: case SC3K_UI_EV_NAV_RIGHT: case SC3K_UI_EV_ACCEPT:
        adjust_item(ui, city, meta, c->focus_index, ev->kind == SC3K_UI_EV_NAV_LEFT ? -1 : 1); return true;
    case SC3K_UI_EV_BACK:
        if (c->radial_open || c->menu_open || c->active_drawer >= 0) sc3k_ui_push_sfx(ui, SC3K_SFX_CLOSE);
        if (c->radial_open) c->radial_open = false;
        else if (c->menu_open) c->menu_open = false;
        else if (c->active_drawer >= 0) c->active_drawer = -1;
        return true;
    case SC3K_UI_EV_RADIAL_TOGGLE: c->radial_open = !c->radial_open; return true;
    case SC3K_UI_EV_RADIAL_PICK:
        c->radial_cat = (uint8_t)ev->x; c->radial_item = (uint8_t)ev->y;
        if (out) {
            static const struct { uint8_t kind; uint16_t subtype; } radial[4][7] = {
                {{1,1},{1,2},{1,4},{1,101},{1,102},{1,103},{1,8}},
                {{2,1},{2,2},{2,3},{2,4},{2,5},{2,6},{3,1}},
                {{4,0x3001},{4,0x3002},{4,0x3003},{4,0x3004},{4,0x3005},{4,0x3006},{5,1}},
                {{7,0},{8,1},{8,2},{9,0},{6,0},{11,0},{0,0}}
            };
            memset(out, 0, sizeof(*out));
            out->player_slot = (uint8_t)player_index(ui);
            if (ev->x >= 0 && ev->x < 4 && ev->y >= 0 && ev->y < 7) {
                out->cmd_kind = radial[ev->x][ev->y].kind;
                out->tool_subtype = radial[ev->x][ev->y].subtype;
            }
        }
        if (ev->value) c->radial_open = false;
        return true;
    case SC3K_UI_EV_TOUCH_TAP: case SC3K_UI_EV_MOUSE_CLICK: {
        sc3k_ui_rect_t tabs[6], dec[14], inc[14], menu, confirm;
        if (!sc3k_ui_layout_rects(ui, w, h, tabs, dec, inc, 14, &menu, &confirm)) return false;
        if (c->menu_open) {
            if (hit(confirm, ev->x, ev->y)) { sc3k_ui_push_sfx(ui, SC3K_SFX_CLOSE); c->menu_open = false; return true; }
            for (int i = 0; i < 6; ++i) if (hit(tabs[i], ev->x, ev->y)) { c->active_panel = (sc3k_ui_panel_id_t)(i + 1); c->focus_index = 0; return true; }
            for (int i = 0; i < count; ++i) if (hit(dec[i], ev->x, ev->y) || hit(inc[i], ev->x, ev->y)) { c->focus_index = i; adjust_item(ui, city, meta, i, hit(dec[i], ev->x, ev->y) ? -1 : 1); return true; }
            return true;
        }
        hud_layout_t hl = hud_layout(w, h, c->active_drawer);
        for (int i = 0; i < PILL_COUNT; ++i) if (hit(hl.pills[i], ev->x, ev->y)) {
            sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
            if (i == OPTIONS_PILL) { c->menu_open = !c->menu_open; c->active_drawer = -1; }
            else if (i == 6) { c->active_drawer = -1; sc3k_ui_dialog_open(ui, SC3K_DIALOG_DISASTERS); }
            else c->active_drawer = c->active_drawer == i ? -1 : (int8_t)i;
            return true;
        }
        if (c->active_drawer >= 0 && hit(hl.drawer, ev->x, ev->y)) {
            bool hit_drawer = hit(hl.drawer, ev->x, ev->y);
            const drawer_item_t *item = NULL;
            for (int j = 0; j < drawers[c->active_drawer].count; ++j)
                if (hit(hl.tools[j], ev->x, ev->y)) { item = &drawers[c->active_drawer].items[j]; break; }
            if (item) {
                sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
                if (item->dialog != SC3K_DIALOG_NONE) { c->active_drawer = -1; sc3k_ui_dialog_open(ui, item->dialog); return true; }
                else if (item->panel != SC3K_PANEL_NONE) { c->active_panel = item->panel; c->menu_open = true; c->active_drawer = -1; return true; }
                else if (item->overlay != 0) { ui->viewports[0].overlay_mask ^= item->overlay; return true; }
                else if (item->query) { c->query_mode = !c->query_mode; c->active_drawer = -1; return true; }
                else { c->active_tool_cmd = item->cmd; c->active_tool_subtype = item->subtype; c->tool_selection_pending = true; c->query_mode = false; c->active_drawer = -1; return true; }
            }
            if (hit_drawer) return true;
        }
        int map_button = -1;
        for (int i = MAP_BUTTONS - 1; i >= 0; --i) {
            if (hit(hl.map_buttons[i], ev->x, ev->y)) {
                map_button = i;
                break;
            }
        }
        if (hit(hl.dock_buttons[PAUSE_BTN], ev->x, ev->y)) { ui->sim_paused = true; sc3k_ui_push_sfx(ui, SC3K_SFX_PAUSE); }
        else if (hit(hl.dock_buttons[PLAY_BTN], ev->x, ev->y)) { ui->sim_paused = false; sc3k_ui_push_sfx(ui, SC3K_SFX_PLAY); }
        else if (hit(hl.dock_buttons[SPEED_BTN], ev->x, ev->y)) { ui->sim_speed = (ui->sim_speed % 3u) + 1u; ui->sim_paused = false; sc3k_ui_push_sfx(ui, SC3K_SFX_SPEED); }
        else if (hit(hl.dock_buttons[QUERY_BTN], ev->x, ev->y)) { c->query_mode = !c->query_mode; sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK); }
        else if (map_button == ZOOM_IN) { ui->viewports[0].zoom = (uint8_t)clamp_int(ui->viewports[0].zoom + 1, 0, 4); sc3k_ui_push_sfx(ui, SC3K_SFX_ZOOM_IN); }
        else if (map_button == ZOOM_OUT) { ui->viewports[0].zoom = (uint8_t)clamp_int(ui->viewports[0].zoom - 1, 0, 4); sc3k_ui_push_sfx(ui, SC3K_SFX_ZOOM_OUT); }
        else if (map_button == ROTATE_LEFT) { ui->viewports[0].rot = (uint8_t)((ui->viewports[0].rot + 3u) & 3u); sc3k_ui_push_sfx(ui, SC3K_SFX_ROTATE); }
        else if (map_button == ROTATE_RIGHT) { ui->viewports[0].rot = (uint8_t)((ui->viewports[0].rot + 1u) & 3u); sc3k_ui_push_sfx(ui, SC3K_SFX_ROTATE); }
        else if (map_button == LAYERS) {
            sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
            size_t preset = 0;
            while (preset + 1 < sizeof(overlay_presets) / sizeof(overlay_presets[0]) && overlay_presets[preset] != ui->viewports[0].overlay_mask) ++preset;
            ui->viewports[0].overlay_mask = overlay_presets[(preset + 1) % (sizeof(overlay_presets) / sizeof(overlay_presets[0]))];
        } else if (hit(hl.fields[1], ev->x, ev->y)) { sc3k_ui_dialog_open(ui, SC3K_DIALOG_BUDGET); return true; }
        else if (hit(hl.ticker, ev->x, ev->y) || hit(hl.news, ev->x, ev->y)) {
            sc3k_ui_push_sfx(ui, SC3K_SFX_NEWS_CLICK);
            if (hit(hl.ticker, ev->x, ev->y) && ui->sim_ext) {
                for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
                    const sc3k_disaster_node_t *d = &ui->sim_ext->disasters[i];
                    if (d->active) {
                        camera_jump(ui, (float)d->x, (float)d->y);
                        return true;
                    }
                }
                if (ui->sim_ext->petition.active) { sc3k_ui_dialog_open(ui, SC3K_DIALOG_PETITION); return true; }
            }
            sc3k_ui_dialog_open(ui, SC3K_DIALOG_ADVISORS); return true;
        }
        else {
            int tx, tz;
            if (minimap_tile(hl.map, ev->x, ev->y, map_size(meta ? meta : ui->world_meta), &tx, &tz)) {
                camera_jump(ui, (float)tx + 0.5f, (float)tz + 0.5f);
            }
        }
        return sc3k_ui_point_over_hud(ui, w, h, ev->x, ev->y);
    }
    default: return false;
    }
}
void sc3k_format_calendar_date(uint32_t start_year, uint32_t start_day_of_year,
                               uint64_t elapsed_ticks, char *out, size_t cap)
{
    if (!out || !cap) return;
    static const unsigned dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint64_t base_day = (start_day_of_year >= 1u && start_day_of_year <= 365u) ? (uint64_t)(start_day_of_year - 1u) : 0u;
    uint64_t yr = (uint64_t)start_year + elapsed_ticks / 365u;
    unsigned rem = (unsigned)(base_day + (elapsed_ticks % 365u));
    if (rem >= 365u) {
        rem -= 365u;
        ++yr;
    }
    unsigned m = 0;
    while (m < 11u && rem >= dim[m]) {
        rem -= dim[m];
        ++m;
    }
    (void)snprintf(out, cap, "%u/%u/%" PRIu64, m + 1u, rem + 1u, yr);
}

void sc3k_calc_zone_census(const sc3k_city_state_t *city, const sc3k_world_meta_t *meta,
                          uint64_t *out_r, uint64_t *out_c, uint64_t *out_i)
{
    if (out_r) *out_r = 0;
    if (out_c) *out_c = 0;
    if (out_i) *out_i = 0;
    if (!city) return;
    unsigned limit = (meta && meta->active_map_size > 0 && meta->active_map_size <= SC3K_MAX_SIZE)
        ? meta->active_map_size : SC3K_MAX_SIZE;
    uint64_t totals[3] = {0};
    for (unsigned cy = 0; cy * SC3K_CHUNK_SIZE < limit; ++cy) {
        for (unsigned cx = 0; cx * SC3K_CHUNK_SIZE < limit; ++cx) {
            if (city->cadastral_status[cy][cx] != SC3K_CHUNK_OWNED_ACTIVE) continue;
            unsigned y_end = cy * SC3K_CHUNK_SIZE + SC3K_CHUNK_SIZE;
            if (y_end > limit) y_end = limit;
            unsigned x_end = cx * SC3K_CHUNK_SIZE + SC3K_CHUNK_SIZE;
            if (x_end > limit) x_end = limit;
            for (unsigned y = cy * SC3K_CHUNK_SIZE; y < y_end; ++y) {
                for (unsigned x = cx * SC3K_CHUNK_SIZE; x < x_end; ++x) {
                    uint8_t z = city->zone_type[y][x];
                    if (z >= 1u && z <= 3u && city->building_id[y][x] >= 0x0010u) {
                        uint8_t tier = city->wealth_tier[y][x];
                        tier = tier > 3u ? 3u : tier;
                        totals[z - 1u] += (uint64_t)(tier + 1u) * 100u;
                    }
                }
            }
        }
    }
    if (out_r) *out_r = totals[0];
    if (out_c) *out_c = totals[1];
    if (out_i) *out_i = totals[2];
}

int64_t sc3k_calc_sim_population(const sc3k_city_state_t *city, const sc3k_world_meta_t *meta)
{
    uint64_t r;
    sc3k_calc_zone_census(city, meta, &r, NULL, NULL);
    return r > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)r;
}

int64_t sc3k_display_population(const sc3k_city_info_t *info, const sc3k_city_state_t *city,
                                const sc3k_world_meta_t *meta)
{
    if (!city) return (info && info->valid) ? info->population : 0;
    int64_t cur = sc3k_calc_sim_population(city, meta);
    if (!info || !info->valid) return cur;
    if (info->initial_sim_pop <= 0) {
        return info->population > 0
            ? (info->population <= INT64_MAX - cur ? info->population + cur : INT64_MAX)
            : cur;
    }
    if (cur <= 0) return 0;
    if (cur == info->initial_sim_pop) return info->population;
    if (info->population <= 0) return 0;
    uint64_t base = (uint64_t)info->population;
    uint64_t init = (uint64_t)info->initial_sim_pop;
    uint64_t c = (uint64_t)cur;
    uint64_t q = base / init, rem = base % init;
    uint64_t frac = (rem <= (UINT64_MAX - init / 2u) / c)
        ? (rem * c + init / 2u) / init
        : (rem / 100u) * (c / 100u) / (init > 10000u ? init / 10000u : 1u);
    uint64_t scaled = (q <= UINT64_MAX / c && q * c <= UINT64_MAX - frac)
        ? q * c + frac : (uint64_t)INT64_MAX;
    return scaled > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)scaled;
}

void sc3k_format_i64_commas(int64_t val, char *out, size_t cap)
{
    if (!out || !cap) return;
    uint64_t mag = val < 0 ? (uint64_t)(-(val + 1)) + 1u : (uint64_t)val;
    char reversed[32];
    size_t len = 0;
    unsigned digits = 0;
    do {
        if (digits && digits % 3u == 0) reversed[len++] = ',';
        reversed[len++] = (char)('0' + mag % 10u);
        mag /= 10u;
        ++digits;
    } while (mag);
    if (val < 0) reversed[len++] = '-';
    size_t copy_len = len < cap ? len : cap - 1u;
    for (size_t i = 0; i < copy_len; ++i) out[i] = reversed[len - 1u - i];
    out[copy_len] = '\0';
}

void sc3k_ui_update_ticker(sc3k_ui_state_t *ui, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta, uint32_t dt)
{
    if (!ui) return;
    if (!meta) meta = ui->world_meta;
    uint64_t seed = meta ? meta->global_seed : 0;
    pthread_mutex_lock(&population_mutex);
    if (city) {
        uint16_t cur_month = meta ? meta->current_month_index : 0u;
        bool refresh_pop = !ui->display_population_valid || !meta ||
                           !population_identity_matches(ui, seed) ||
                           meta->ruleset != SC3K_RULESET_CLASSIC_3000 ||
                           !ui->city_info.valid || meta->current_tick == 0u ||
                           cur_month != ui->display_population_month;
        if (refresh_pop) {
            ui->display_population = sc3k_display_population(&ui->city_info, city, meta);
            ui->display_population_valid = true;
            ui->display_population_month = cur_month;
            population_ui = ui;
            population_seed = seed;
            population_info_pop = ui->city_info.valid ? ui->city_info.population : 0;
            population_initial_sim_pop = ui->city_info.valid ? ui->city_info.initial_sim_pop : 0;
            population_year = ui->city_info.valid ? ui->city_info.year : 0;
            population_doy = ui->city_info.valid ? ui->city_info.day_of_year : 0;
            if (ui->city_info.valid)
                memcpy(population_name, ui->city_info.city_name, sizeof(population_name));
            else
                population_name[0] = '\0';
        }
    }
    bool cached_population = ui->display_population_valid && (city || population_identity_matches(ui, seed));
    int64_t pop = cached_population ? ui->display_population
        : sc3k_display_population(&ui->city_info, city, meta);
    pthread_mutex_unlock(&population_mutex);
    unsigned player = player_index(ui);
    int64_t treasury = meta ? meta->players[player].treasury_simoleons : INT64_C(0);
    char pop_buf[32], funds_buf[32], date_buf[32];
    sc3k_format_i64_commas(pop, pop_buf, sizeof(pop_buf));
    sc3k_format_i64_commas(treasury, funds_buf, sizeof(funds_buf));
    sc3k_format_calendar_date(ui->city_info.valid ? ui->city_info.year : 2000u,
                              ui->city_info.valid ? ui->city_info.day_of_year : 1u,
                              meta ? meta->current_tick : 0u, date_buf, sizeof(date_buf));
    const sc3k_tax_matrix_t *t = meta ? &meta->players[player].taxes : NULL;
    unsigned r_tax = t ? t->res_low : 0u;
    unsigned c_tax = t ? t->com_svc_low : 0u;
    unsigned i_tax = t ? t->ind_mfg : 0u;
    const char *ruleset = meta && meta->ruleset ? "SC3500" : "CLASSIC";
    unsigned map_size = meta ? (unsigned)meta->active_map_size : 0u;
    const char *speed_status = ui->sim_paused ? "PAUSED" : ui->sim_speed <= 1 ? "TURTLE"
                             : ui->sim_speed == 2 ? "LLAMA" : "CHEETAH";
    static const char *const headlines[] = {
        "LLAMA SHORTAGE REPORTED DOWNTOWN", "BROCCOLI LOBBY DEMANDS SUBSIDIES",
        "RETICULATING SPLINES AT RECORD SPEED", "SIMS PRAISE NEW GREEN BOULEVARDS"
    };
    const char *headline;
    int headline_slot;
    ui->ticker_rot_timer = fmodf(ui->ticker_rot_timer + (float)dt, 70000.0f);
    if (ui->sim_ext && ui->sim_ext->latest_headline[0]) {
        headline = ui->sim_ext->latest_headline;
        headline_slot = 0;
    } else {
        unsigned slot = (unsigned)(ui->ticker_rot_timer / 10000.0f);
        headline_slot = (int)slot + 1;
        headline = slot == 0 && ui->sim_ext && ui->sim_ext->power_brownout ? "POWER BROWNOUT WARNING" :
                   slot == 1 && ui->sim_ext && ui->sim_ext->garbage_overflow ? "GARBAGE OVERFLOW WARNING" :
                   slot == 2 && ui->sim_ext && ui->sim_ext->aura >= 50 ? "CITIZENS PRAISE CITY QUALITY OF LIFE" :
                   headlines[slot % (sizeof(headlines) / sizeof(headlines[0]))];
        if (headline != headlines[slot % (sizeof(headlines) / sizeof(headlines[0]))])
            headline_slot += 7;
    }
    char cand[sizeof(ui->ctrl.ticker_text)];
    if (ui->city_info.valid) {
        char ytd_status[48] = "";
        if (meta && meta->ruleset == SC3K_RULESET_CLASSIC_3000) {
            int64_t ytd = sc3k_sim_get_classic_ytd_c(meta);
            char ytd_buf[32];
            sc3k_format_i64_commas(ytd, ytd_buf, sizeof(ytd_buf));
            (void)snprintf(ytd_status, sizeof(ytd_status), "  |  YTD: %c\xC2\xA7%s",
                           ytd < 0 ? '-' : '+', ytd < 0 ? ytd_buf + 1 : ytd_buf);
        }
        (void)snprintf(cand, sizeof(cand),
                       "%.96s  |  %.48s  |  MAYOR: %.32s  |  DATE: %s  |  POP: %s  |  FUNDS: \xC2\xA7%s%s"
                       "  |  TAX: R%u/C%u/I%u%%  |  %s  |  MAP: %u  |  %s",
                       headline, ui->city_info.city_name[0] ? ui->city_info.city_name : "CITY",
                       ui->city_info.mayor_name[0] ? ui->city_info.mayor_name : "UNKNOWN",
                       date_buf, pop_buf, funds_buf, ytd_status, r_tax, c_tax, i_tax, ruleset,
                       map_size, speed_status);
    } else {
        (void)snprintf(cand, sizeof(cand),
                       "%.96s  |  POP: %s  |  FUNDS: \xC2\xA7%s  |  DATE: %s  |  TAX: R%u/C%u/I%u%%"
                       "  |  %s  |  MAP: %u  |  %s",
                       headline, pop_buf, funds_buf, date_buf, r_tax, c_tax, i_tax, ruleset, map_size,
                       speed_status);
    }
    if (headline_slot != ui->ticker_last_slot ||
        (headline_slot == 0 && strcmp(ui->ticker_last_custom, headline) != 0)) {
        ui->ctrl.ticker_scroll = 0;
    }
    ui->ticker_last_slot = headline_slot;
    if (headline_slot == 0)
        snprintf(ui->ticker_last_custom, sizeof(ui->ticker_last_custom), "%s", headline);
    if (strcmp(ui->ctrl.ticker_text, cand) != 0) {
        memcpy(ui->ctrl.ticker_text, cand, strlen(cand) + 1);
    }
    ui->ctrl.ticker_scroll += dt;
}

/* Five column glyphs; lowercase uses the same strokes as uppercase. */
static const uint8_t letters[36][5] = {
 {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67},
 {62,81,73,69,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},{24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},{54,73,73,73,54},{6,73,73,41,30}
};
static void glyph(unsigned char ch, uint8_t out[5])
{
    memset(out, 0, 5);
    /* Lowercase glyphs are deliberately designed at the same 5x7 grid size. */
    static const uint8_t lower[26][5] = {
      {0,56,68,68,124},{127,72,68,68,56},{56,68,68,68,40},{56,68,68,72,127},
      {56,84,84,84,24},{8,126,9,1,2},{24,164,164,164,124},{127,8,4,4,120},
      {0,68,125,64,0},{64,128,132,125,0},{127,16,40,68,0},{0,65,127,64,0},
      {124,4,24,4,120},{124,8,4,4,120},{56,68,68,68,56},{252,36,36,36,24},
      {24,36,36,40,252},{124,8,4,4,8},{72,84,84,84,36},{4,63,68,64,32},
      {60,64,64,32,124},{28,32,64,32,28},{60,64,48,64,60},{68,40,16,40,68},
      {28,160,160,160,124},{68,100,84,76,68}
    };
    if (ch >= 'a' && ch <= 'z') { memcpy(out, lower[ch - 'a'], 5); return; }
    if (ch >= 'A' && ch <= 'Z') { memcpy(out, letters[ch - 'A'], 5); return; }
    if (ch >= '0' && ch <= '9') { memcpy(out, letters[26 + ch - '0'], 5); return; }
    switch (ch) {
    case '+': out[1]=8; out[2]=28; out[3]=8; break;
    case '&': out[0]=54; out[1]=73; out[2]=85; out[3]=34; out[4]=80; break;
    case '-': out[1]=out[2]=out[3]=8; break;
    case ':': out[2]=36; break;
    case '/': out[0]=96; out[1]=16; out[2]=8; out[3]=4; out[4]=3; break;
    case '%': out[0]=67; out[1]=35; out[2]=16; out[3]=8; out[4]=100; break;
    case '.': out[2]=64; break;
    case ',': out[2] = 32; out[1] = 64; break;
    case '_': for (int i=0;i<5;++i) out[i]=64; break;
    case '[': out[1]=127; out[2]=65; break;
    case ']': out[2]=65; out[3]=127; break;
    case '(': out[1]=62; out[2]=65; break;
    case ')': out[2]=65; out[3]=62; break;
    case '!': out[2]=95; break;
    case '?': out[0]=2; out[1]=1; out[2]=81; out[3]=9; out[4]=6; break;
    case '#': out[0]=20; out[1]=127; out[2]=20; out[3]=127; out[4]=20; break;
    case '$': out[0]=38; out[1]=73; out[2]=127; out[3]=73; out[4]=50; break;
    case 0xA7u: out[0]=42; out[1]=69; out[2]=85; out[3]=89; out[4]=34; break;
    case '|': out[2]=127; break;
    case '=': out[1]=20; out[2]=20; out[3]=20; break;
    default: if (ch != ' ') { out[0]=127; out[1]=65; out[2]=73; out[3]=65; out[4]=127; } break;
    }
}
static uint32_t blend(uint32_t bg, uint32_t fg, unsigned a);
static void box(uint32_t *fb,int w,int h,int x,int y,int bw,int bh,uint32_t color);
static const sc3k_sprite_t *ui_sprite(const sc3k_ui_state_t *ui, uint32_t type, uint32_t inst)
{ return ui->assets ? sc3k_assets_get_sprite_tgi(ui->assets, type, 0x62b9da24u, inst) : NULL; }
static void blit_sprite_sub(uint32_t *fb,int w,int h,const sc3k_sprite_t *sp,int sx,int sy,int sw,int sh,int dx,int dy)
{
    if (!sp || !sp->rgba || sw<=0 || sh<=0) return;
    for(int y=0;y<sh;y++) for(int x=0;x<sw;x++) { int px=sx+x,py=sy+y,xx=dx+x,yy=dy+y;
        if(px<0||py<0||px>=sp->width||py>=sp->height||xx<0||yy<0||xx>=w||yy>=h) continue;
        uint32_t p=sp->rgba[(size_t)py*sp->width+px]; unsigned a=p>>24; if(!a)continue;
        size_t at=(size_t)yy*w+xx; fb[at]=a==255?p:blend(fb[at],p,a);
    }
}
static void blit_sprite_scaled(uint32_t *fb,int w,int h,const sc3k_sprite_t *sp,int sx,int sy,int sw,int sh,sc3k_ui_rect_t d)
{
    if(!sp||!sp->rgba||sw<=0||sh<=0||d.w<=0||d.h<=0)return;
    for(int y=0;y<d.h;y++)for(int x=0;x<d.w;x++){int xx=d.x+x,yy=d.y+y;if(xx<0||yy<0||xx>=w||yy>=h)continue;
        int px=sx+x*sw/d.w,py=sy+y*sh/d.h;if(px<0||py<0||px>=sp->width||py>=sp->height)continue;
        uint32_t p=sp->rgba[(size_t)py*sp->width+px];unsigned a=p>>24;if(a)fb[(size_t)yy*w+xx]=a==255?p:blend(fb[(size_t)yy*w+xx],p,a);}
}
static void bevel_box(uint32_t *fb,int w,int h,sc3k_ui_rect_t r,uint32_t fill,uint32_t hi,uint32_t lo)
{ box(fb,w,h,r.x,r.y,r.w,r.h,fill);box(fb,w,h,r.x,r.y,r.w,1,hi);box(fb,w,h,r.x,r.y,1,r.h,hi);box(fb,w,h,r.x,r.y+r.h-1,r.w,1,lo);box(fb,w,h,r.x+r.w-1,r.y,1,r.h,lo); }
static void box(uint32_t *fb, int w, int h, int x, int y, int bw, int bh, uint32_t color)
{
    int x0 = clamp_int(x, 0, w), y0 = clamp_int(y, 0, h);
    int64_t xx = (int64_t)x + bw, yy = (int64_t)y + bh;
    int x1 = xx < 0 ? 0 : xx > w ? w : (int)xx;
    int y1 = yy < 0 ? 0 : yy > h ? h : (int)yy;
    if (x0 >= x1 || y0 >= y1) return;
#if defined(__SSE2__)
    __m128i pixels = _mm_set1_epi32((int)color);
#elif defined(__ARM_NEON)
    uint32x4_t pixels = vdupq_n_u32(color);
#endif
    for (int j = y0; j < y1; ++j) {
        uint32_t *row = fb + (size_t)j * (size_t)w;
        int i = x0;
#if defined(__SSE2__)
        for (; i <= x1 - 4; i += 4) _mm_storeu_si128((__m128i *)(void *)(row + i), pixels);
#elif defined(__ARM_NEON)
        for (; i <= x1 - 4; i += 4) vst1q_u32(row + i, pixels);
#endif
        for (; i < x1; ++i) row[i] = color;
    }
}
static uint32_t blend(uint32_t bg, uint32_t fg, unsigned a)
{
    uint32_t result = 0xff000000u;
    for (int shift = 0; shift < 24; shift += 8) {
        unsigned b = (bg >> shift) & 255u, f = (fg >> shift) & 255u;
        unsigned v = b * (255u - a) + f * a;
        result |= ((v + 1u + (v >> 8)) >> 8) << shift;
    }
    return result;
}
static void text_draw_clipped(uint32_t *fb,int w,int h,sc3k_ui_rect_t clip,int x,int y,const char *s,uint32_t color)
{
    for (; s && *s && x < w; ++s) {
        unsigned char ch = (unsigned char)*s;
        if (ch == 0xC2u && (unsigned char)s[1] == 0xA7u) {
            ch = 0xA7u;
            ++s;
        }
        uint8_t g[5];
        glyph(ch, g);
        for(int py=0;py<7;py++)for(int px=0;px<5;px++)if(g[px]&(1u<<py)){int dx=x+px,dy=y+py;
            if(dx>=0&&dy>=0&&dx<w&&dy<h&&dx>=clip.x&&dy>=clip.y&&(int64_t)dx<(int64_t)clip.x+clip.w&&(int64_t)dy<(int64_t)clip.y+clip.h)fb[(size_t)dy*w+dx]=color;}
        if (x > INT32_MAX - 6) break;
        x += 6;
    }
}
static void text_draw_sharp(uint32_t *fb,int w,int h,int x,int y,const char *s,uint32_t color)
{ text_draw_clipped(fb,w,h,(sc3k_ui_rect_t){0,0,w,h},x,y,s,color); }
void sc3k_ui_signpost_text(uint32_t *fb, int w, int h, int x, int y, int clip_x, int clip_y, int clip_w, int clip_h, const char *text)
{ text_draw_clipped(fb, w, h, (sc3k_ui_rect_t){clip_x, clip_y, clip_w, clip_h}, x, y, text, 0xff402810u); }
static int utf8_glyph_count(const char *s)
{
    int n = 0;
    for (; s && *s; ++s) { if ((unsigned char)*s == 0xC2u && (unsigned char)s[1] == 0xA7u) ++s; ++n; }
    return n;
}
static int fit_text_cell(int desired_cell, sc3k_ui_rect_t r, const char *s)
{
    int cell = clamp_int(desired_cell, 1, 2), n = utf8_glyph_count(s);
    while (cell > 1 && (7 * cell > r.h || (n > 0 && (n * 6 - 1) * cell > r.w - 4))) --cell;
    return cell;
}
static void text_draw_clipped_cell(uint32_t *fb, int w, int h, sc3k_ui_rect_t clip,
                                   int x, int y, const char *s, int cell, uint32_t color)
{
    cell = clamp_int(cell, 1, 4);
    if (cell == 1) {
        text_draw_clipped(fb, w, h, clip, x, y, s, color);
        return;
    }
    for (; s && *s && x < w; ++s) {
        unsigned char ch = (unsigned char)*s;
        if (ch == 0xC2u && (unsigned char)s[1] == 0xA7u) { ch = 0xA7u; ++s; }
        uint8_t g[5]; glyph(ch, g);
        for (int py = 0; py < 7; ++py) for (int px = 0; px < 5; ++px) if (g[px] & (1u << py))
            for (int sy = 0; sy < cell; ++sy) for (int sx = 0; sx < cell; ++sx) {
                int dx = x + px * cell + sx, dy = y + py * cell + sy;
                if (dx >= 0 && dy >= 0 && dx < w && dy < h && dx >= clip.x && dy >= clip.y &&
                    (int64_t)dx < (int64_t)clip.x + clip.w && (int64_t)dy < (int64_t)clip.y + clip.h)
                    fb[(size_t)dy * (size_t)w + (size_t)dx] = color;
            }
        if (x > INT32_MAX - 6 * cell) break;
        x += 6 * cell;
    }
}
static void text_center_cell(uint32_t *fb, int w, int h, sc3k_ui_rect_t r,
                             const char *s, int desired_cell, uint32_t color)
{
    int cell = fit_text_cell(desired_cell, r, s), n = utf8_glyph_count(s);
    int tw = n ? (n * 6 - 1) * cell : 0;
    text_draw_clipped_cell(fb, w, h, r, r.x + (r.w - tw) / 2, r.y + (r.h - 7 * cell) / 2, s, cell, color);
}
static void text_draw(uint32_t *fb,int w,int h,int x,int y,const char *s,float scale,uint32_t color)
{
    int cell = (int)(scale * 2.0f + 0.5f);
    cell = clamp_int(cell, 1, 4);
    for (; *s && x < w; ++s) {
        unsigned char ch = (unsigned char)*s;
        if (ch == 0xC2u && (unsigned char)s[1] == 0xA7u) {
            ch = 0xA7u;
            ++s;
        }
        uint8_t g[5];
        glyph(ch, g);
        for (int py = 0; py < 7 * cell; ++py) for (int px = 0; px < 5 * cell; ++px) {
            int64_t dx = (int64_t)x + px, dy = (int64_t)y + py;
            if (dx < 0 || dy < 0 || dx >= w || dy >= h) continue;
            float sx = ((float)px + 0.5f) / (float)cell, sy = ((float)py + 0.5f) / (float)cell;
            float best = 100.0f;
            for (int gy = 0; gy < 7; ++gy) for (int gx = 0; gx < 5; ++gx) if (g[gx] & (1u << gy)) {
                float ax = fabsf(sx - ((float)gx + 0.5f)) - 0.5f;
                float ay = fabsf(sy - ((float)gy + 0.5f)) - 0.5f;
                float ox = ax > 0.0f ? ax : 0.0f, oy = ay > 0.0f ? ay : 0.0f;
                float d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(ax, ay), 0.0f);
                if (d < best) best = d;
            }
            float coverage = 0.5f - best * (float)cell;
            if (coverage > 0.0f) {
                if (coverage > 1.0f) coverage = 1.0f;
                size_t pos = (size_t)dy * (size_t)w + (size_t)dx;
                fb[pos] = blend(fb[pos], color, (unsigned)(coverage * 255.0f));
            }
        }
        if (x > INT32_MAX - 6 * cell) break;
        x += 6 * cell;
    }
}

static void draw_centered_text(uint32_t *fb, int w, int h, sc3k_ui_rect_t r,
                               const char *label, int desired_cell, uint32_t color)
{
    text_center_cell(fb, w, h, r, label, desired_cell, color);
}

static void draw_sidebar(uint32_t *fb,int w,int h,const sc3k_ui_state_t *ui,hud_layout_t hl)
{
    uint32_t type=0x02f78c6du; int sh=hl.sidebar.h,px=hl.sidebar.x;
    for(int y=0;y<sh;y++){uint32_t t=(uint32_t)(((int64_t)y*28)/(sh?sh:1));uint32_t col=0xff000000u|((160u+t)<<16)|((178u+t)<<8)|160u;box(fb,w,h,px,y,hl.sidebar.w,1,col);}
    const sc3k_sprite_t *tile=ui_sprite(ui,0x01024768u,0x0000fffdu);
    if(tile)for(int y=0;y<sh;y+=64){int bh=sh-y<64?sh-y:64;int bw=hl.sidebar.w<96?hl.sidebar.w:96;blit_sprite_sub(fb,w,h,tile,0,16,bw,bh,px,y);}
    int panel_h=clamp_int(sh,0,417),panel_y=(sh-panel_h)/2;
    const sc3k_sprite_t *panel=ui_sprite(ui,type,0x0000ffffu);
    if(panel)blit_sprite_scaled(fb,w,h,panel,0,0,panel->width,panel->height,(sc3k_ui_rect_t){px,panel_y,hl.sidebar.w,panel_h});
    static const uint32_t pills[PILL_COUNT]={0x10010000u,0x10020000u,0x10030000u,0x10040000u,0x10050000u,0x10090000u,0x10060000u,0x10070000u,0x10080000u};
    static const char *const pill_labels[PILL_COUNT]={"Land","Zone","Road","Util","Civic","Emrg","Budg","Data","Menu"}; int cell=ui_text_cell(ui,w,h);
    for(int i=0;i<PILL_COUNT;i++){bool active=ui->ctrl.active_drawer==i||(ui->ctrl.has_hover&&hit(hl.pills[i],ui->ctrl.hover_x,ui->ctrl.hover_y));const sc3k_sprite_t *sp=ui_sprite(ui,type,pills[i]|(active&&i!=6?5u:1u));if(sp)blit_sprite_scaled(fb,w,h,sp,0,0,sp->width,sp->height,hl.pills[i]);else{bevel_box(fb,w,h,hl.pills[i],active?0xffffe4dcu:0xfffcb2a0u,0xfffff6f4u,0xffb05244u);text_center_cell(fb,w,h,hl.pills[i],pill_labels[i],cell,0xff501c14u);}}
    int d=ui->ctrl.active_drawer;if(d>=0&&d<PILL_COUNT&&hl.drawer.w>0){bevel_box(fb,w,h,hl.drawer,0xfffcb2a0u,0xffffe4dcu,0xffb05244u);for(int j=0;j<drawers[d].count;j++){const drawer_item_t *it=&drawers[d].items[j];bool sel=(it->cmd!=0&&it->cmd==ui->ctrl.active_tool_cmd&&it->subtype==ui->ctrl.active_tool_subtype)||(it->overlay!=0&&(ui->viewports[0].overlay_mask&it->overlay))||(it->query&&ui->ctrl.query_mode);int f=sel?2:0;if(ui->ctrl.has_hover&&hit(hl.tools[j],ui->ctrl.hover_x,ui->ctrl.hover_y))f=1;const sc3k_sprite_t *sp=ui_sprite(ui,type,it->icon);if(sp)blit_sprite_scaled(fb,w,h,sp,f*36,0,36,36,hl.tools[j]);else{bevel_box(fb,w,h,hl.tools[j],sel?0xffffc8c0u:0xfffff6f4u,0xffffe4dcu,0xffb05244u);text_center_cell(fb,w,h,hl.tools[j],it->label,cell,0xff501c14u);}}}
}
static uint64_t minimap_sample_hash(const sc3k_city_state_t *city, int n)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    int grid = n < 16 ? n : 16;
    int samples = grid * grid;
    int steps = grid > 1 ? grid - 1 : 1;
    for (int i = 0; i <= samples; ++i) {
        int x = i == samples ? n / 2 : (i % grid) * (n - 1) / steps;
        int z = i == samples ? n / 2 : (i / grid) * (n - 1) / steps;
        uint16_t building = city->building_id[z][x];
        const uint8_t fields[] = {
            city->zone_type[z][x], city->road_flags[z][x],
            (uint8_t)building, (uint8_t)((unsigned)building >> 8),
            city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE, city->terrain_height[z][x]
        };
        for (size_t j = 0; j < sizeof(fields); ++j) {
            hash ^= fields[j];
            hash *= UINT64_C(1099511628211);
        }
    }
    return hash;
}

static uint32_t minimap_color(const sc3k_city_state_t *city, int x, int z)
{
    if (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) return 0xffd86820u;
    if (city->road_flags[z][x]) return 0xff585858u;
    switch (city->zone_type[z][x]) {
    case 1: return 0xff38b838u;
    case 2: return 0xffd06828u;
    case 3: return 0xff28c8e0u;
    default: break;
    }
    if (city->building_id[z][x]) return 0xffb0a898u;
    unsigned a = city->terrain_height[z][x];
    return 0xff000000u | ((24u + a / 3) << 16) | ((96u + a / 3) << 8) | (32u + a / 4);
}

static void draw_minimap(uint32_t *fb,int w,int h,const sc3k_city_state_t *city,const sc3k_ui_state_t *ui,hud_layout_t hl)
{
    enum { MM_X = 13, MM_Y = 14, MM_W = 134, MM_H = 128 };
    static pthread_mutex_t mm_mutex = PTHREAD_MUTEX_INITIALIZER;
    static int16_t mm_tx[MM_H][MM_W], mm_tz[MM_H][MM_W];
    static uint32_t mm_px[MM_H][MM_W];
    static int mm_n = 0;
    static bool mm_valid = false;
    static const void *mm_city = NULL;
    static uint64_t mm_tick = 0, mm_dirty[4] = {0}, mm_hash = 0;
    static uint64_t mm_seed = 0, mm_rev = 0;

    if (w <= 0 || h <= 0) return;
    int mx=hl.map.x,my=hl.map.y;const uint32_t ids[]={0x22f96e32u,0x22f96e33u,0x22f96e34u};const int dx[]={0,72,0},dy[]={0,0,70},sw[]={72,88,160},sh[]={70,70,94};
    for(int i=0;i<3;i++){const sc3k_sprite_t *sp=ui_sprite(ui,0x02f78c6du,ids[i]);if(sp)blit_sprite_sub(fb,w,h,sp,0,0,sw[i],sh[i],mx+dx[i],my+dy[i]);else bevel_box(fb,w,h,(sc3k_ui_rect_t){mx+dx[i],my+dy[i],sw[i],sh[i]},0xfffcb2a0u,0xffffe4dcu,0xffb05244u);}
    int n=map_size(ui->world_meta);
    pthread_mutex_lock(&mm_mutex);
    if (n != mm_n) {
        sc3k_ui_rect_t map = {0, 0, hl.map.w, hl.map.h};
        for (int y = 0; y < MM_H; ++y) {
            for (int x = 0; x < MM_W; ++x) {
                int tx = -1, tz = -1;
                minimap_tile(map, MM_X + x, MM_Y + y, n, &tx, &tz);
                mm_tx[y][x] = (int16_t)tx;
                mm_tz[y][x] = (int16_t)tz;
            }
        }
        mm_n = n;
        mm_valid = false;
    }
    if (city) {
        uint64_t rev = atomic_load_explicit(&mm_revision, memory_order_relaxed);
        uint64_t tick = ui->world_meta ? ui->world_meta->current_tick : 0;
        uint64_t seed = ui->world_meta ? ui->world_meta->global_seed : 0;
        uint64_t sample_hash = minimap_sample_hash(city, n);
        if (!mm_valid || city != mm_city || tick != mm_tick || seed != mm_seed ||
            sample_hash != mm_hash || rev != mm_rev ||
            memcmp(mm_dirty, city->chunk_dirty_bits, sizeof(mm_dirty)) != 0) {
            for (int y = 0; y < MM_H; ++y) {
                for (int x = 0; x < MM_W; ++x) {
                    int tx = mm_tx[y][x], tz = mm_tz[y][x];
                    mm_px[y][x] = tx < 0 ? 0 : minimap_color(city, tx, tz);
                }
            }
            mm_city = city;
            mm_tick = tick;
            mm_seed = seed;
            mm_hash = sample_hash;
            mm_rev = rev;
            memcpy(mm_dirty, city->chunk_dirty_bits, sizeof(mm_dirty));
            mm_valid = true;
        }
        int px = mx + MM_X, py = my + MM_Y;
        int x0 = clamp_int(-px, 0, MM_W), x1 = clamp_int(w - px, 0, MM_W);
        int y0 = clamp_int(-py, 0, MM_H), y1 = clamp_int(h - py, 0, MM_H);
        for (int y = y0; y < y1; ++y) {
            uint32_t *dst_row = fb + (size_t)(py + y) * (size_t)w;
            for (int x = x0; x < x1; ++x) {
                uint32_t pixel = mm_px[y][x];
                if (pixel) dst_row[px + x] = pixel;
            }
        }
    } else {
        mm_valid = false;
        mm_city = NULL;
    }
    pthread_mutex_unlock(&mm_mutex);
    text_draw_sharp(fb,w,h,mx+78,my+3,"N",0xff40d8ffu);
    float fcx=isfinite(ui->viewports[0].cam_x)?ui->viewports[0].cam_x:(float)n*0.5f;
    float fcz=isfinite(ui->viewports[0].cam_z)?ui->viewports[0].cam_z:(float)n*0.5f;
    int cx=(int)fminf(fmaxf(fcx,0.0f),(float)(n-1)),cz=(int)fminf(fmaxf(fcz,0.0f),(float)(n-1));
    int sum=cx+cz-n,rise=sum<0?56:72;
    int vx=mx+80+(cz-cx)*67/(n?n:1),vy=my+70+sum*rise/(n?n:1);
    int zoom=clamp_int((int)ui->viewports[0].zoom,0,4),r=clamp_int(16>>zoom,3,14);
    for(int k=-r;k<=r;k++){int xx=vx+k,top=vy-r,bottom=vy+r;if(minimap_tile(hl.map,xx,top,n,NULL,NULL))box(fb,w,h,xx,top,1,1,0xff2828ffu);if(minimap_tile(hl.map,xx,bottom,n,NULL,NULL))box(fb,w,h,xx,bottom,1,1,0xff2828ffu);}
    for(int k=-r;k<=r;k++){int yy=vy+k,left=vx-r,right=vx+r;if(minimap_tile(hl.map,left,yy,n,NULL,NULL))box(fb,w,h,left,yy,1,1,0xff2828ffu);if(minimap_tile(hl.map,right,yy,n,NULL,NULL))box(fb,w,h,right,yy,1,1,0xff2828ffu);}
    static const uint32_t idsb[]={0x22f96e2du,0x22f96e2eu,0x22f96e2fu,0x22f96e30u,0x22f96e35u};static const char *const map_labels[MAP_BUTTONS]={"+","-","<",">","L"};int cell=ui_text_cell(ui,w,h);for(int i=0;i<MAP_BUTTONS;i++){const sc3k_sprite_t *sp=ui_sprite(ui,0x02f78c6du,idsb[i]);bool hovered=ui->ctrl.has_hover&&hit(hl.map_buttons[i],ui->ctrl.hover_x,ui->ctrl.hover_y);if(sp&&sp->width>=4){int fw=sp->width/4;int f=hovered?2:(i==LAYERS&&ui->viewports[0].overlay_mask?3:1);blit_sprite_scaled(fb,w,h,sp,f*fw,0,fw,sp->height,hl.map_buttons[i]);}else{bevel_box(fb,w,h,hl.map_buttons[i],hovered?0xffffe4dcu:0xfffcb2a0u,0xfffff6f4u,0xffb05244u);text_center_cell(fb,w,h,hl.map_buttons[i],map_labels[i],cell,0xff501c14u);}}
}

static void draw_rci_and_dock(uint32_t *fb,int w,int h,const sc3k_city_state_t *city,const sc3k_ui_state_t *ui,hud_layout_t hl)
{
    const sc3k_sprite_t *sp;
    int cell=ui_text_cell(ui,w,h);
    unsigned p = player_index(ui);
    const sc3k_ui_ctrl_t *c=&ui->ctrl;
    const sc3k_world_meta_t *m=ui->world_meta;
    int dock_w=clamp_int(w-200,0,w),dock_x=clamp_int(dock_w-824,0,dock_w),dock_y=h-64;
    box(fb,w,h,0,dock_y,w-160,64,0xfff8c8b8u);
    sp=ui_sprite(ui,0x02f78c6du,0x82790742u);
    if(sp)for(int x=0;x<dock_x;x+=16){int bw=dock_x-x<16?dock_x-x:16;blit_sprite_sub(fb,w,h,sp,0,0,bw,64,x,dock_y);}
    sp=ui_sprite(ui,0x01024768u,0x82790741u);
    if(sp)blit_sprite_scaled(fb,w,h,sp,0,0,824,64,(sc3k_ui_rect_t){dock_x,dock_y,dock_w-dock_x,64});
    box(fb,w,h,hl.ticker.x,hl.ticker.y,hl.ticker.w,hl.ticker.h,0xff000000u);
    const char *nul=memchr(c->ticker_text,'\0',sizeof(c->ticker_text)); size_t len=nul?(size_t)(nul-c->ticker_text):sizeof(c->ticker_text);
    if(len){size_t off=(c->ticker_scroll/120u)%len;while(off<len&&((unsigned char)c->ticker_text[off]&0xC0u)==0x80u)++off;if(off==len)off=0;const char *ticker=c->ticker_text+off;text_draw_clipped_cell(fb,w,h,hl.ticker,hl.ticker.x+4,hl.ticker.y+(hl.ticker.h-7*fit_text_cell(cell,hl.ticker,ticker))/2,ticker,fit_text_cell(cell,hl.ticker,ticker),0xff50f040u);}
    char pop[32],funds[32],date[32],buf[64];
    uint64_t seed = m ? m->global_seed : 0;
    pthread_mutex_lock(&population_mutex);
    bool cached_population = ui->display_population_valid && population_identity_matches(ui, seed);
    int64_t population = cached_population ? ui->display_population : 0;
    pthread_mutex_unlock(&population_mutex);
    if (!cached_population) population = sc3k_display_population(&ui->city_info, city, m);
    sc3k_format_i64_commas(population,pop,sizeof(pop));
    sc3k_format_i64_commas(m?m->players[p].treasury_simoleons:0,funds,sizeof(funds));
    sc3k_format_calendar_date(ui->city_info.valid?ui->city_info.year:2000u,ui->city_info.valid?ui->city_info.day_of_year:1u,m?m->current_tick:0u,date,sizeof(date));
    const char *name=ui->city_info.valid&&ui->city_info.city_name[0]?ui->city_info.city_name:"SimCity 3000";
    text_center_cell(fb,w,h,hl.fields[0],name,cell,0xff501c14u);
    snprintf(buf,sizeof(buf),"Pop: %s",pop);text_center_cell(fb,w,h,hl.fields[1],buf,cell,0xff501c14u);
    snprintf(buf,sizeof(buf),"\xC2\xA7 %s",funds);text_center_cell(fb,w,h,hl.fields[2],buf,cell,0xff501c14u);
    text_center_cell(fb,w,h,hl.fields[3],date,cell,0xff501c14u);
    if(ui->time_of_day)text_draw_clipped_cell(fb,w,h,hl.fields[3],hl.fields[3].x+2,hl.fields[3].y+2,ui->time_of_day==1?"DUSK":"NIGHT",1,0xff501c14u);
    const uint32_t ids[]={0x52fb06ebu,0x52fb06ecu,0x52fb06e4u,0x52fb06eau};
    const int sw[]={22,26,48,40},sh[]={22,22,23,39};
    for(int i=0;i<DOCK_BUTTONS;i++){
        uint32_t id=ids[i]; bool hovered=c->has_hover&&hit(hl.dock_buttons[i],c->hover_x,c->hover_y);
        if(i==PAUSE_BTN)id=ui->sim_paused?0x52fb06e0u:hovered?0x52fb06e1u:0x52fb06ebu;
        if(i==PLAY_BTN)id=!ui->sim_paused?0x52fb06e2u:hovered?0x52fb06e3u:0x52fb06ecu;
        if(i==SPEED_BTN)id=0x52fb06e4u+(unsigned)(ui->sim_paused?0:clamp_int((int)ui->sim_speed-1,0,3));
        int sx=0;if(i==QUERY_BTN){int qf=c->query_mode?3:hovered?2:1;sx=qf*40;}
        sp=ui_sprite(ui,0x02f78c6du,id);if(sp)blit_sprite_scaled(fb,w,h,sp,sx,0,sw[i],sh[i],hl.dock_buttons[i]);else{char label[8];const char *s=i==PAUSE_BTN?"||":i==PLAY_BTN?">":i==QUERY_BTN?"?":NULL;if(i==SPEED_BTN){snprintf(label,sizeof(label),"%dx",clamp_int((int)ui->sim_speed,1,3));s=label;}bevel_box(fb,w,h,hl.dock_buttons[i],hovered?0xffffe4dcu:0xfffcb2a0u,0xfffff6f4u,0xffb05244u);text_center_cell(fb,w,h,hl.dock_buttons[i],s?s:"",cell,0xff501c14u);}
    }
    sp=ui_sprite(ui,0x02f78c6du,0x42fb77f6u);
    if(sp)blit_sprite_scaled(fb,w,h,sp,0,0,41,88,hl.rci);else bevel_box(fb,w,h,hl.rci,0xfffcb2a0u,0xffffe4dcu,0xffb05244u);
    int demand[3]={m?m->players[p].demand_res:0,m?m->players[p].demand_com:0,m?m->players[p].demand_ind:0};
    const uint32_t colors[3]={0xff30c030u,0xffe06020u,0xff20d0e8u};
    for(int i=0;i<3;i++){int x=hl.rci.x+6+i*11,mid=hl.rci.y+58;bevel_box(fb,w,h,(sc3k_ui_rect_t){x,mid-12,6,24},0xfffff6f4u,0xffb05244u,0xffffdcd4u);int mag=clamp_int(demand[i],-128,127);if(mag<0)mag=-mag;int bh=mag*12/127;if(bh)box(fb,w,h,x+1,demand[i]>=0?mid-bh:mid+1,4,bh,colors[i]);}
    sp=ui_sprite(ui,0x02f78c6du,0x52fb06f0u);
    bool news_hover=c->has_hover&&hit(hl.news,c->hover_x,c->hover_y);if(sp)blit_sprite_scaled(fb,w,h,sp,(news_hover?2:1)*33,0,33,30,hl.news);else{bevel_box(fb,w,h,hl.news,news_hover?0xffffe4dcu:0xfffcb2a0u,0xfffff6f4u,0xffb05244u);text_center_cell(fb,w,h,hl.news,"News",cell,0xff501c14u);}
}

static void render_query_popup(uint32_t *fb,int w,int h,const sc3k_city_state_t *city,const sc3k_ui_state_t *ui)
{
    enum { QUERY_ROWS = 7 };
    sc3k_ui_rect_t modal = query_modal_rect(ui, w, h);
    sc3k_ui_rect_t confirm = modal_confirm(modal);
    int bottom = confirm.y > modal.y ? confirm.y : modal.y + modal.h;
    int content_h = bottom - modal.y;
    int ms = clamp_int(content_h / (7 * (QUERY_ROWS + 1)), 1, ui_text_cell(ui, w, h));
    int title_h = clamp_int(content_h - QUERY_ROWS * 7 * ms, 0, 26 * ms);
    int gap = clamp_int(content_h - title_h - QUERY_ROWS * 7 * ms, 0, 12 * ms);
    int by = clamp_int(modal.y + title_h + gap, 0, h);
    int bh = clamp_int(modal.h - title_h - gap, 0, bottom - by);
    int row_h = clamp_int(bh / QUERY_ROWS, 1, 18 * ms);
    bevel_box(fb,w,h,modal,0xfffcb2a0u,0xffffe4dcu,0xffb05244u);
    box(fb,w,h,modal.x,modal.y,modal.w,title_h,0xfff07e64u);
    text_center_cell(fb,w,h,(sc3k_ui_rect_t){modal.x,modal.y,modal.w,title_h},"Tile Query",ms,0xfffff6f4u);
    int x=ui->ctrl.query_tile_x,y=ui->ctrl.query_tile_y; char line[96];
    unsigned height=0,water=0,power=0,pipe=0,zone=0,land=0,pollution=0,traffic=0,wealth=0,crime=0,owner=0;int aura=0;uint16_t building=0;
    if(city&&x>=0&&y>=0&&x<SC3K_MAX_SIZE&&y<SC3K_MAX_SIZE){height=city->terrain_height[y][x];power=!!(city->utility_mask[y][x]&1u);water=!!(city->utility_mask[y][x]&2u);pipe=!!(city->utility_mask[y][x]&4u);zone=city->zone_type[y][x];building=city->building_id[y][x];land=city->land_value[y][x];pollution=city->pollution[y][x];traffic=city->traffic[y][x];wealth=city->wealth_tier[y][x];crime=city->crime[y][x];owner=city->cadastral_owner[y/SC3K_CHUNK_SIZE][x/SC3K_CHUNK_SIZE];if(ui->sim_ext)aura=sc3k_sim_ext_aura_at(ui->sim_ext,city,(unsigned)x,(unsigned)y);}
    const char *rows[QUERY_ROWS];
    snprintf(line,sizeof(line),"Tile (%d, %d)  Height %u",x,y,height);rows[0]=line;
    const char *zones[]={"None","Res","Com","Ind","Sub"};const char *tiers[]={"None","Low","Med","High"};
    char data[6][96],bname[96];snprintf(data[0],sizeof(data[0]),"Water %s  Power %s  Pipe %s",water?"Yes":"No",power?"Yes":"No",pipe?"Yes":"No");
    if(building && sc3k_assets_get_building_name(ui->assets,building,bname,sizeof(bname)))
        snprintf(data[1],sizeof(data[1]),"Zone %s  Wealth %s  Building %.48s",zone<5?zones[zone]:"None",wealth<4?tiers[wealth]:"High",bname);
    else snprintf(data[1],sizeof(data[1]),"Zone %s  Wealth %s  Building %04x",zone<5?zones[zone]:"None",wealth<4?tiers[wealth]:"High",building);
    snprintf(data[2],sizeof(data[2]),"Land %u  Pollution %u",land,pollution);snprintf(data[3],sizeof(data[3]),"Traffic %u  Crime %u",traffic,crime);if(ui->net_multiplayer)snprintf(data[4],sizeof(data[4]),"Aura %d  Owner %u",aura,owner);else snprintf(data[4],sizeof(data[4]),"Aura %d",aura);
    unsigned hazard = 0;
    bool historical = false;
    if (city && x >= 0 && y >= 0 && x < SC3K_MAX_SIZE && y < SC3K_MAX_SIZE) {
        hazard = sc3k_sim_ext_fire_hazard_at(ui->sim_ext, city, (unsigned)x, (unsigned)y);
        historical = sc3k_sim_ext_is_historical(ui->sim_ext, (uint16_t)x, (uint16_t)y);
    }
    snprintf(data[5], sizeof(data[5]), "Fire Hazard %u%s", hazard, historical ? "  [HISTORICAL]" : "");
    for(int i=0;i<QUERY_ROWS-1;i++)rows[i+1]=data[i];
    for (int i = 0; i < QUERY_ROWS; ++i) {
        int offset = clamp_int(i * row_h, 0, bh);
        sc3k_ui_rect_t row = {modal.x, by + offset, modal.w, clamp_int(bh - offset, 0, row_h)};
        int cell = fit_text_cell(ms, row, rows[i]);
        text_draw_clipped_cell(fb, w, h, row, row.x + 14 * ms, row.y, rows[i], cell, 0xff501c14u);
    }
    bevel_box(fb,w,h,confirm,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
    const sc3k_sprite_t *sp=ui_sprite(ui,0x82b9b75bu,0xc2b99d52u);if(sp)blit_sprite_scaled(fb,w,h,sp,0,0,22,22,confirm);else text_center_cell(fb,w,h,confirm,"OK",ms,0xff501c14u);
    if (query_can_toggle_historical(ui, city)) {
        sc3k_ui_rect_t hist = query_hist_button(modal);
        bevel_box(fb,w,h,hist,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
        text_center_cell(fb,w,h,hist,"HIST",fit_text_cell(ms,hist,"HIST"),0xff501c14u);
    }
    if (!ui->net_multiplayer && ui->sim_ext && city && x >= 0 && y >= 0 && x < SC3K_MAX_SIZE && y < SC3K_MAX_SIZE) {
        sc3k_ui_rect_t sign = query_sign_button(modal);
        bevel_box(fb,w,h,sign,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
        text_center_cell(fb,w,h,sign,"SIGN",fit_text_cell(ms,sign,"SIGN"),0xff501c14u);
    }
}

static bool chunk_owned_by(const sc3k_city_state_t *city, int x, int y, uint8_t owner)
{
    return x >= 0 && x < SC3K_GRID_CHUNKS && y >= 0 && y < SC3K_GRID_CHUNKS &&
           city->cadastral_status[y][x] == SC3K_CHUNK_OWNED_ACTIVE &&
           city->cadastral_owner[y][x] == owner;
}

static bool valid_attach_site(const sc3k_city_state_t *city, int x, int y, int span, uint8_t target)
{
    if (x < 0 || y < 0 || x + span > SC3K_GRID_CHUNKS || y + span > SC3K_GRID_CHUNKS)
        return false;
    bool touches = false;
    for (int cy = y; cy < y + span; ++cy) {
        for (int cx = x; cx < x + span; ++cx) {
            if (city->cadastral_status[cy][cx] == SC3K_CHUNK_OWNED_ACTIVE) return false;
            touches = touches || chunk_owned_by(city, cx - 1, cy, target) ||
                      chunk_owned_by(city, cx + 1, cy, target) ||
                      chunk_owned_by(city, cx, cy - 1, target) ||
                      chunk_owned_by(city, cx, cy + 1, target);
        }
    }
    return touches;
}

/* Mirror the cadastral attach search without mutating the city. */
static sc3k_ui_rect_t attach_candidate(const sc3k_city_state_t *city, const sc3k_player_attach_req_t *req)
{
    int span = req->initial_span_chunks;
    uint8_t target = req->target_neighbor_slot;
    if (req->joining_player_slot >= SC3K_MAX_PLAYERS || target >= SC3K_MAX_PLAYERS ||
        span < 1 || span > 2 || req->attach_direction > SC3K_ATTACH_CUSTOM)
        return (sc3k_ui_rect_t){0};

    int min_x = SC3K_GRID_CHUNKS, min_y = SC3K_GRID_CHUNKS, max_x = -1, max_y = -1;
    for (int y = 0; y < SC3K_GRID_CHUNKS; ++y) {
        for (int x = 0; x < SC3K_GRID_CHUNKS; ++x) {
            if (chunk_owned_by(city, x, y, req->joining_player_slot)) return (sc3k_ui_rect_t){0};
            if (!chunk_owned_by(city, x, y, target)) continue;
            if (x < min_x) min_x = x;
            if (x > max_x) max_x = x;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
        }
    }
    if (max_y < 0) return (sc3k_ui_rect_t){0};

    if (req->attach_direction == SC3K_ATTACH_CUSTOM) {
        int x = req->anchor_chunk_x, y = req->anchor_chunk_y;
        if (valid_attach_site(city, x, y, span, target))
            return (sc3k_ui_rect_t){x, y, span, span};
        return (sc3k_ui_rect_t){0};
    }

    for (int i = 0; i < SC3K_GRID_CHUNKS; ++i) {
        int x = i, y = i;
        switch (req->attach_direction) {
        case SC3K_ATTACH_NORTH: y = min_y - span; break;
        case SC3K_ATTACH_EAST: x = max_x + 1; break;
        case SC3K_ATTACH_SOUTH: y = max_y + 1; break;
        case SC3K_ATTACH_WEST: x = min_x - span; break;
        }
        if (valid_attach_site(city, x, y, span, target))
            return (sc3k_ui_rect_t){x, y, span, span};
    }
    return (sc3k_ui_rect_t){0};
}

static void draw_attach_preview(uint32_t *fb, int w, int h, sc3k_ui_rect_t grid,
                                const sc3k_city_state_t *city, const sc3k_ui_state_t *ui)
{
    int cell = grid.w / SC3K_GRID_CHUNKS;
    if (cell == 0) return;
    int fill = cell > 1 ? cell - 1 : cell;
    box(fb, w, h, grid.x, grid.y, grid.w, grid.h, 0xff1d1814u);
    for (int y = 0; y < SC3K_GRID_CHUNKS; ++y) {
        for (int x = 0; x < SC3K_GRID_CHUNKS; ++x) {
            uint32_t color = city->cadastral_status[y][x] == SC3K_CHUNK_HALO_PASSIVE ?
                             0xff524b42u : 0xff39342du;
            if (city->cadastral_status[y][x] == SC3K_CHUNK_OWNED_ACTIVE) {
                uint8_t owner = city->cadastral_owner[y][x];
                color = 0xfff0eee0u;
                if (owner < SC3K_MAX_PLAYERS)
                    color = ui->mayor_colors[owner] ? ui->mayor_colors[owner] : default_mayor_colors[owner];
            }
            box(fb, w, h, grid.x + x * cell, grid.y + y * cell, fill, fill, color);
        }
    }

    const sc3k_player_attach_req_t *req = &ui->ctrl.attach_draft;
    sc3k_ui_rect_t candidate = attach_candidate(city, req);
    if (candidate.w == 0) return;
    int x = grid.x + candidate.x * cell, y = grid.y + candidate.y * cell;
    int size = candidate.w * cell - (cell > 1);
    uint32_t color = req->mayor_color_rgba;
    box(fb, w, h, x, y, size, 1, color);
    box(fb, w, h, x, y + size - 1, size, 1, color);
    box(fb, w, h, x, y, 1, size, color);
    box(fb, w, h, x + size - 1, y, 1, size, color);
}

void sc3k_ui_attach_render(uint32_t *fb, int w, int h,
                           const sc3k_city_state_t *city, const sc3k_ui_state_t *ui)
{
    if (!fb || !ui || !ui->ctrl.attach_open || w <= 0 || h <= 0 ||
        (size_t)w > SIZE_MAX / sizeof(*fb) / (size_t)h) return;

    static const char *const labels[] = {"[-] NEIGHBOR", "[-] DIR", "[-] ANCHOR X", "[-] ANCHOR Y", "[-] SPAN"};
    static const char *const directions[] = {"NORTH", "EAST", "SOUTH", "WEST", "CUSTOM"};
    const sc3k_ui_ctrl_t *c = &ui->ctrl;
    const sc3k_player_attach_req_t *req = &c->attach_draft;
    const unsigned values[] = {req->target_neighbor_slot, req->attach_direction,
                               req->anchor_chunk_x, req->anchor_chunk_y, req->initial_span_chunks};
    const uint32_t ink = 0xff501c14u;
    int cell = ui_text_cell(ui, w, h);
    attach_layout_t layout = attach_layout(w, h);
    sc3k_ui_rect_t modal = layout.modal;
    bevel_box(fb,w,h,modal,0xfffcb2a0u,0xffffe4dcu,0xffb05244u);
    box(fb,w,h,layout.title.x,layout.title.y,layout.title.w,layout.title.h,0xfff07e64u);
    draw_centered_text(fb, w, h, layout.title, "NEIGHBOR ATTACH", cell, 0xfffff6f4u);
    if (city) draw_attach_preview(fb, w, h, layout.grid, city, ui);

    for (int i = 0; i < ATTACH_ROW_COUNT; ++i) {
        sc3k_ui_rect_t row = layout.dec[i];
        row.w += layout.inc[i].w;
        uint32_t bg = i == c->attach_focus ? 0xffffdcd4u : 0xfffff6f4u;
        box(fb, w, h, row.x, row.y, row.w, row.h > 1 ? row.h - 1 : row.h, bg);
        if (i == ATTACH_ACTION_ROW) {
            draw_centered_text(fb, w, h, row, "ATTACH", cell, ink);
            continue;
        }
        char value[24];
        if (i == 1 && req->attach_direction <= SC3K_ATTACH_CUSTOM)
            (void)snprintf(value, sizeof(value), "%s [+]", directions[req->attach_direction]);
        else
            (void)snprintf(value, sizeof(value), "%u [+]", values[i]);
        draw_centered_text(fb, w, h, layout.dec[i], labels[i], cell, ink);
        draw_centered_text(fb, w, h, layout.inc[i], value, cell, ink);
    }

    sc3k_ui_rect_t confirm = layout.confirm, cancel = layout.cancel;
    bevel_box(fb,w,h,confirm,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
    bevel_box(fb,w,h,cancel,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
    draw_centered_text(fb, w, h, confirm, "[ATTACH]", cell, ink);
    draw_centered_text(fb, w, h, cancel, "[CANCEL]", cell, ink);
}

static const char *const panel_names[6] = {"Budget", "Civic", "Districts", "Transit", "Trade", "Tools"};
static const char *const labels[6][14] = {
 {"RES LOW","RES MED","RES HIGH","SVC LOW","SVC HIGH","OFF MED","OFF HIGH","AGRI","DIRTY","MFG","HIGH TECH","RULESET","AUTO WATER","AUTO BULLDOZE"},
 {"TILE X","AUTO SCALE","FUNDING","APPLY"},
 {"DISTRICT","TRUCK BAN","HIGHRISE BAN","TECH TAX","FREE TRANSIT","GREEN FILTER","NIGHTLIFE"},
 {"LINE","MODE","HEADWAY","APPLY"},
 {"CONTRACT","BUYER","RESOURCE","STANCE","BREAKER","PRICE","APPLY"},
 {"BLUEPRINT","ROTATION","GHOST","SPLIT","SCALE","GRID","CONTOURS","BORDERS","LAND VALUE","POLLUTION","TRAFFIC","ROUTES","GHOSTS","ARROWS"}
};
static int item_value(const sc3k_ui_state_t *ui, const sc3k_world_meta_t *m, int i)
{
    const sc3k_ui_ctrl_t *c = &ui->ctrl;
    switch (c->active_panel) {
    case SC3K_PANEL_TAXES:
        if (!m) return 0;
        if (i < 11) { const sc3k_tax_matrix_t *t = &m->players[player_index(ui)].taxes; const uint8_t vals[] = {t->res_low,t->res_med,t->res_high,t->com_svc_low,t->com_svc_high,t->com_off_med,t->com_off_high,t->ind_agri,t->ind_dirty,t->ind_mfg,t->ind_ht}; return vals[i]; }
        return i == 11 ? m->ruleset : i == 12 ? m->players[player_index(ui)].auto_water_pipes : m->players[player_index(ui)].auto_bulldoze;
    case SC3K_PANEL_CIVIC: return i == 0 ? c->civic_tile_x : i == 1 ? c->civic_draft.auto_scale_enabled : c->civic_draft.funding_percent;
    case SC3K_PANEL_DISTRICTS: return i == 0 ? c->selected_district : m ? !!(m->districts[c->selected_district].policy_mask & (1u << (i-1))) : 0;
    case SC3K_PANEL_TRANSIT: return i == 0 ? c->selected_line : i == 1 ? c->transit_draft.transit_mode : c->transit_draft.headway_budget_pct;
    case SC3K_PANEL_TRADE: return i == 0 ? c->selected_contract : i == 1 ? c->trade_draft.buyer_player : i == 2 ? c->trade_draft.resource_type : i == 3 ? c->trade_draft.stance : i == 4 ? c->trade_draft.breaker_open : c->trade_draft.price_per_unit;
    case SC3K_PANEL_TOOLS: return i == 0 ? c->selected_blueprint : i == 1 ? c->rotation_idx : i == 2 ? c->ghost_mode : i == 3 ? (int)ui->split_layout : i == 4 ? (int)(sc3k_ui_effective_font_pt(ui, 1281, 801) * (100.0f / 12.0f)) : !!(ui->viewports[0].overlay_mask & (1u << (i-5)));
    default: return 0;
    }
}
void sc3k_ui_render(uint32_t *fb, int w, int h, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui)
{
    if (!fb || !ui || w <= 0 || h <= 0 || (size_t)w > SIZE_MAX / sizeof(*fb) / (size_t)h) return;
    const sc3k_ui_ctrl_t *c=&ui->ctrl; const sc3k_world_meta_t *m=ui->world_meta;
    int ms=ui_text_cell(ui,w,h);
    sc3k_ui_rect_t tabs[6],dec[14],inc[14],menu,confirm;
    (void)sc3k_ui_layout_rects(ui,w,h,tabs,dec,inc,14,&menu,&confirm);
    hud_layout_t hl=hud_layout(w,h,c->active_drawer);
    draw_rci_and_dock(fb,w,h,city,ui,hl);
    draw_sidebar(fb,w,h,ui,hl);
    draw_minimap(fb,w,h,city,ui,hl);
    if(c->menu_open&&count_items(c->active_panel)){
        sc3k_ui_rect_t modal=main_modal_rect(ui,w,h);int title_h=26*ms;
        bevel_box(fb,w,h,modal,0xfffcb2a0u,0xffffe4dcu,0xffb05244u);
        box(fb,w,h,modal.x,modal.y,modal.w,title_h,0xfff07e64u);
        text_center_cell(fb,w,h,(sc3k_ui_rect_t){modal.x,modal.y,modal.w,title_h},panel_names[c->active_panel-1],ms,0xfffff6f4u);
        for(int i=0;i<6;i++){bevel_box(fb,w,h,tabs[i],i+1==(int)c->active_panel?0xffffe4dcu:0xfffcb2a0u,0xfffff6f4u,0xfff07e64u);text_center_cell(fb,w,h,tabs[i],panel_names[i],ms,0xff501c14u);}
        char buf[128]; int count=count_items(c->active_panel);
        for(int i=0;i<count;i++){
            sc3k_ui_rect_t row = {dec[i].x, dec[i].y, dec[i].w + inc[i].w, dec[i].h > 1 ? dec[i].h - 1 : dec[i].h};
            box(fb,w,h,row.x,row.y,row.w,row.h,i == c->focus_index ? 0xffffc8c0u : (i & 1 ? 0xffffdcd4u : 0xfffff6f4u));
            if (i == c->focus_index) {
                box(fb,w,h,row.x,row.y,row.w,1,0xffb05244u);
                box(fb,w,h,row.x,row.y+row.h-1,row.w,1,0xffb05244u);
                box(fb,w,h,row.x,row.y,1,row.h,0xffb05244u);
                box(fb,w,h,row.x+row.w-1,row.y,1,row.h,0xffb05244u);
            }
            snprintf(buf,sizeof(buf),"[-] %s",labels[c->active_panel-1][i]);text_draw_clipped_cell(fb,w,h,dec[i],dec[i].x+3,dec[i].y+2,buf,fit_text_cell(ms,dec[i],buf),0xff501c14u);
            snprintf(buf,sizeof(buf),panel_mp_locked(ui)?"%d (MP LOCK)":"%d [+]",item_value(ui,m,i));
            bevel_box(fb,w,h,inc[i],0xfffff6f4u,0xfff07e64u,0xffffdcd4u);
            if((c->active_panel==SC3K_PANEL_TAXES&&i<11)||(c->active_panel==SC3K_PANEL_CIVIC&&i==2)){
                int max=c->active_panel==SC3K_PANEL_TAXES?20:150,val=clamp_int(item_value(ui,m,i),0,max),trackw=inc[i].w-8;
                int ty=inc[i].y+inc[i].h-7,tx=inc[i].x+4+trackw*val/max;
                box(fb,w,h,inc[i].x+4,ty,trackw,2,0xffb05244u);box(fb,w,h,inc[i].x+4,ty,trackw*val/max,2,0xff6b78c8u);
                bevel_box(fb,w,h,(sc3k_ui_rect_t){tx-3,ty-4,6,10},0xfffcb2a0u,0xffffe4dcu,0xffb05244u);
            }
            text_draw_clipped_cell(fb,w,h,inc[i],inc[i].x+3,inc[i].y+2,buf,fit_text_cell(ms,inc[i],buf),0xff501c14u);
        }
        if(c->active_panel==SC3K_PANEL_TAXES){
            int64_t funds=m?m->players[player_index(ui)].treasury_simoleons:0;
            int64_t ytd=m&&m->ruleset==SC3K_RULESET_CLASSIC_3000?sc3k_sim_get_classic_ytd_c(m):ui->city_info.initial_ytd_cashflow;
            char f[32],y[32];sc3k_format_i64_commas(funds,f,sizeof(f));sc3k_format_i64_commas(ytd,y,sizeof(y));
            sc3k_ui_rect_t r={dec[0].x,confirm.y,dec[0].w+inc[0].w,confirm.h};bevel_box(fb,w,h,r,0xfffff6f4u,0xfff07e64u,0xffffdcd4u);
            snprintf(buf,sizeof(buf),"Funds \xC2\xA7%s  YTD %s\xC2\xA7%s",f,ytd<0?"":"+",y);text_center_cell(fb,w,h,r,buf,ms,0xff501c14u);
        }else if(c->active_panel==SC3K_PANEL_TRADE&&city){uint8_t links=sc3k_border_check_links(city,(uint8_t)player_index(ui),c->trade_draft.buyer_player);sc3k_ui_rect_t r={dec[0].x,confirm.y,dec[0].w,confirm.h};bevel_box(fb,w,h,r,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);snprintf(buf,sizeof(buf),"LINKS P%u W%u R%u L%u",links&1u,(links>>1)&1u,(links>>2)&1u,(links>>3)&1u);text_center_cell(fb,w,h,r,buf,ms,0xff501c14u);}
        bevel_box(fb,w,h,confirm,0xfffcb2a0u,0xffffe4dcu,0xfff07e64u);
        const sc3k_sprite_t *sp=ui_sprite(ui,0x82b9b75bu,0xc2b99d52u);if(sp)blit_sprite_scaled(fb,w,h,sp,0,0,22,22,confirm);else text_center_cell(fb,w,h,confirm,"OK",ms,0xff501c14u);
    }
    if (c->radial_open) {
        int cx=w/2, cy=h/2, radius=clamp_int(w < h ? w/8 : h/8,0,100);
        for (int yy=-radius;yy<=radius;++yy) for (int xx=-radius;xx<=radius;++xx) {
            int d=xx*xx+yy*yy;
            if (d <= radius*radius && d >= (radius-3)*(radius-3)) box(fb,w,h,cx+xx,cy+yy,1,1,0xffc7aa72u);
        }
        text_draw(fb,w,h,cx-radius/2,cy,"TOOLS",1.0f,0xfff0eee0u);
    }
    if(c->query_popup_open)render_query_popup(fb,w,h,city,ui);
    if (c->attach_open) sc3k_ui_attach_render(fb, w, h, city, ui);
    if (ui->active_dialog != SC3K_DIALOG_NONE) sc3k_ui_dialog_render(fb, w, h, city, ui);
    if (c->has_hover && ui->active_dialog == SC3K_DIALOG_NONE && !c->menu_open && !c->attach_open && !c->query_popup_open && w > 8 && h > 8) {
        static const char *const pills[PILL_COUNT] = {"Landscape", "Zones", "Transport", "Utilities", "Civic", "Landmarks", "Options", "Advisors", "Files"};
        static const char *const dock[DOCK_BUTTONS] = {"Pause (P)", "Play", "Speed (1-3)", "Query (Q)"};
        static const char *const map[MAP_BUTTONS] = {"Zoom In (+)", "Zoom Out (-)", "Rotate CCW (Q)", "Rotate CW (E)", "Data Layers"};
        const char *label = NULL;
        sc3k_ui_rect_t target = {0};
        for (int i = 0; i < PILL_COUNT; ++i)
            if (hit(hl.pills[i], c->hover_x, c->hover_y)) { label = pills[i]; target = hl.pills[i]; break; }
        int d = c->active_drawer;
        if (!label && d >= 0 && d < PILL_COUNT && hl.drawer.w > 0)
            for (int i = 0; i < drawers[d].count; ++i)
                if (hit(hl.tools[i], c->hover_x, c->hover_y)) { label = drawers[d].items[i].label; target = hl.tools[i]; break; }
        for (int i = 0; !label && i < DOCK_BUTTONS; ++i)
            if (hit(hl.dock_buttons[i], c->hover_x, c->hover_y)) { label = dock[i]; target = hl.dock_buttons[i]; }
        for (int i = 0; !label && i < MAP_BUTTONS; ++i)
            if (hit(hl.map_buttons[i], c->hover_x, c->hover_y)) { label = map[i]; target = hl.map_buttons[i]; }
        if (label) {
            int tw = clamp_int((int)strlen(label) * 6 * ms + 12, 1, w - 8);
            int th = clamp_int(7 * ms + 8, 1, h - 8);
            int x = target.x + target.w + 4;
            if (x + tw > w - 4) x = target.x - tw - 4;
            sc3k_ui_rect_t tip = {clamp_int(x, 4, w - 4 - tw),
                clamp_int(target.y + (target.h - th) / 2, 4, h - 4 - th), tw, th};
            box(fb, w, h, tip.x, tip.y, tip.w, tip.h, 0xff3a2e26u);
            box(fb, w, h, tip.x + 1, tip.y + 1, tip.w - 2, tip.h - 2, 0xfff5eee8u);
            text_center_cell(fb, w, h, tip, label, ms, 0xff3a2e26u);
        }
    }
    {
        int right = w > 96 ? w - 96 : w;
        const char *labels[2] = {ui->sim_paused ? "PAUSED" : NULL,
                                 ui->net_multiplayer ? (ui->net_client ? "MP CLIENT" : "MP HOST") : NULL};
        const uint32_t fills[2] = {0xff382820u, 0xff203448u};
        const uint32_t inks[2] = {0xffffd880u, 0xff90e0ffu};
        for (int i = 0; i < 2; ++i) if (labels[i]) {
            int width = (int)strlen(labels[i]) * 6 + 12;
            right -= width + 6;
            sc3k_ui_rect_t badge = {right, 10, width, 15};
            box(fb, w, h, badge.x, badge.y, badge.w, badge.h, fills[i]);
            text_center_cell(fb, w, h, badge, labels[i], 1, inks[i]);
        }
    }
    if (ui->local_dragging && ui->active_dialog == SC3K_DIALOG_NONE) {
        int dx = abs((int)ui->local_drag_end_x - (int)ui->local_drag_start_x) + 1;
        int dz = abs((int)ui->local_drag_end_y - (int)ui->local_drag_start_y) + 1;
        char label[64] = "";
        if (ui->local_drag_cmd_kind == SC3K_CMD_BUILD_LINE)
            snprintf(label, sizeof(label), "%d TILES", dx > dz ? dx : dz);
        else if (ui->local_drag_cmd_kind == SC3K_CMD_PAINT_RECT ||
                 ui->local_drag_cmd_kind == SC3K_CMD_BULLDOZE_RECT ||
                 ui->local_drag_cmd_kind == SC3K_CMD_TERRAFORM)
            snprintf(label, sizeof(label), "%dx%d (%lld TILES)", dx, dz, (long long)dx * dz);
        if (label[0]) {
            int width = clamp_int((int)strlen(label) * 6 + 12, 1, w);
            sc3k_ui_rect_t badge = {(w - width) / 2, 38, width, 15};
            box(fb, w, h, badge.x, badge.y, badge.w, badge.h, 0xff382820u);
            text_center_cell(fb, w, h, badge, label, 1, 0xffffd880u);
        }
    }
    if (ui->toast_ttl_ms && ui->toast_msg[0]) {
        int width = clamp_int((int)strlen(ui->toast_msg) * 6 * ms + 20, 1, w);
        sc3k_ui_rect_t banner = {(w - width) / 2, 12, width, 7 * ms + 12};
        bevel_box(fb, w, h, banner, 0xffe6c58cu, 0xffffe5b0u, 0xff654523u);
        text_center_cell(fb, w, h, banner, ui->toast_msg, ms, 0xff402810u);
    }
}
