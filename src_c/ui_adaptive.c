#include "sc3k_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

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
    sc3k_ui_update_ticker(ui, NULL, meta, 0);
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

bool sc3k_ui_layout_rects(const sc3k_ui_state_t *ui, int w, int h, sc3k_ui_rect_t *tabs, sc3k_ui_rect_t *dec, sc3k_ui_rect_t *inc, size_t max, sc3k_ui_rect_t *menu, sc3k_ui_rect_t *confirm)
{
    if (tabs) memset(tabs, 0, 6 * sizeof(*tabs));
    if (dec) for (size_t i = 0; i < max; ++i) dec[i] = (sc3k_ui_rect_t){0};
    if (inc) for (size_t i = 0; i < max; ++i) inc[i] = (sc3k_ui_rect_t){0};
    if (menu) *menu = (sc3k_ui_rect_t){0};
    if (confirm) *confirm = (sc3k_ui_rect_t){0};
    if (!ui || w <= 0 || h <= 0) return false;
    int mx = w > 12 ? 12 : 0, my = h > 10 ? 10 : 0;
    int mh = clamp_int(h - my, 0, 32), mw = clamp_int(w - mx, 0, 80);
    if (menu) *menu = (sc3k_ui_rect_t){mx, my, mw, mh};
    int tx = mx + mw + 4, tw = w > tx ? (w - tx) / 6 : 0, ty = my;
    if (tw < 20) { tx = 0; tw = w / 6; ty = clamp_int(my + mh, 0, h); }
    int th = clamp_int(h - ty, 0, 32);
    if (tabs) for (int i = 0; i < 6; ++i) tabs[i] = (sc3k_ui_rect_t){tx + i * tw, ty, tw, th};
    int top = clamp_int(ty + th + 4, 64, h > 64 ? h : 64);
    int bottom = h > 40 ? h - 40 : 0;
    int count = count_items(ui->ctrl.active_panel);
    int available = bottom > top ? bottom - top : 0;
    int row = count ? available / (count + 1) : 0;
    if (row > 40) row = 40;
    int panel_w = w > 24 ? w - 24 : w;
    if (panel_w > 640) panel_w = 640;
    int left = w > 24 ? 12 : 0, half = panel_w / 2;
    for (int i = 0; i < count && (size_t)i < max; ++i) {
        if (dec) dec[i] = (sc3k_ui_rect_t){left, top + i * row, half, row};
        if (inc) inc[i] = (sc3k_ui_rect_t){left + half, top + i * row, panel_w - half, row};
    }
    if (confirm && row > 0) *confirm = (sc3k_ui_rect_t){left + half, top + count * row, panel_w - half, row};
    return true;
}
static bool hit(sc3k_ui_rect_t r, int x, int y)
{ return r.w > 0 && r.h > 0 && x >= r.x && y >= r.y && (int64_t)x < (int64_t)r.x + r.w && (int64_t)y < (int64_t)r.y + r.h; }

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
    sc3k_ui_ctrl_t *c = &ui->ctrl;
    if (c->attach_open) return sc3k_ui_attach_handle_event(ui, city, meta, ev, w, h);
    update_device(c, ev);
    if (!count_items(c->active_panel)) c->active_panel = SC3K_PANEL_TAXES;
    int count = count_items(c->active_panel);
    c->focus_index = clamp_int(c->focus_index, 0, count - 1);
    switch (ev->kind) {
    case SC3K_UI_EV_OPEN_MENU: c->menu_open = !c->menu_open; return true;
    case SC3K_UI_EV_TAB_PREV: case SC3K_UI_EV_TAB_NEXT:
        c->active_panel = (sc3k_ui_panel_id_t)(1 + wrap((int)c->active_panel - 1 + (ev->kind == SC3K_UI_EV_TAB_NEXT ? 1 : -1), 6)); c->menu_open = true; c->focus_index = 0; return true;
    case SC3K_UI_EV_NAV_UP: case SC3K_UI_EV_NAV_DOWN:
        c->focus_index = wrap(c->focus_index + (ev->kind == SC3K_UI_EV_NAV_DOWN ? 1 : -1), count); return true;
    case SC3K_UI_EV_NAV_LEFT: case SC3K_UI_EV_NAV_RIGHT: case SC3K_UI_EV_ACCEPT:
        adjust_item(ui, city, meta, c->focus_index, ev->kind == SC3K_UI_EV_NAV_LEFT ? -1 : 1); return true;
    case SC3K_UI_EV_BACK: if (c->radial_open) c->radial_open = false; else c->menu_open = false; return true;
    case SC3K_UI_EV_RADIAL_TOGGLE: c->radial_open = !c->radial_open; return true;
    case SC3K_UI_EV_RADIAL_PICK:
        c->radial_cat = (uint8_t)ev->x; c->radial_item = (uint8_t)ev->y;
        if (out) { memset(out, 0, sizeof(*out)); out->player_slot = (uint8_t)player_index(ui); out->cmd_kind = ev->x == 0 ? SC3K_CMD_BUILD_LINE : SC3K_CMD_PAINT_RECT; out->tool_subtype = 1; }
        if (ev->value) c->radial_open = false;
        return true;
    case SC3K_UI_EV_TOUCH_TAP: case SC3K_UI_EV_MOUSE_CLICK: {
        sc3k_ui_rect_t tabs[6], dec[14], inc[14], menu, confirm;
        if (!sc3k_ui_layout_rects(ui, w, h, tabs, dec, inc, 14, &menu, &confirm)) return false;
        if (hit(menu, ev->x, ev->y)) { c->menu_open = !c->menu_open; return true; }
        for (int i = 0; i < 6; ++i) if (hit(tabs[i], ev->x, ev->y)) { c->active_panel = (sc3k_ui_panel_id_t)(i + 1); c->menu_open = true; c->focus_index = 0; return true; }
        if (c->menu_open) {
            if (hit(confirm, ev->x, ev->y)) { c->menu_open = false; return true; }
            for (int i = 0; i < count; ++i) if (hit(dec[i], ev->x, ev->y) || hit(inc[i], ev->x, ev->y)) { c->focus_index = i; adjust_item(ui, city, meta, i, hit(dec[i], ev->x, ev->y) ? -1 : 1); return true; }
        }
        return false;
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
    if (city) {
        uint16_t cur_month = meta ? meta->current_month_index : 0u;
        bool refresh_pop = !ui->display_population_valid || !meta ||
                           meta->ruleset != SC3K_RULESET_CLASSIC_3000 ||
                           !ui->city_info.valid || meta->current_tick == 0u ||
                           cur_month != ui->display_population_month;
        if (refresh_pop) {
            ui->display_population = sc3k_display_population(&ui->city_info, city, meta);
            ui->display_population_valid = true;
            ui->display_population_month = cur_month;
        }
    }
    unsigned player = player_index(ui);
    int64_t treasury = meta ? meta->players[player].treasury_simoleons : INT64_C(0);
    int64_t pop = ui->display_population_valid ? ui->display_population
        : sc3k_display_population(&ui->city_info, city, meta);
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
    if (ui->city_info.valid) {
        char ytd_status[48] = "";
        if (meta && meta->ruleset == SC3K_RULESET_CLASSIC_3000) {
            int64_t ytd = sc3k_sim_get_classic_ytd_c(meta);
            char ytd_buf[32];
            sc3k_format_i64_commas(ytd, ytd_buf, sizeof(ytd_buf));
            (void)snprintf(ytd_status, sizeof(ytd_status), "  |  YTD: %c\xC2\xA7%s",
                           ytd < 0 ? '-' : '+', ytd < 0 ? ytd_buf + 1 : ytd_buf);
        }
        (void)snprintf(ui->ctrl.ticker_text, sizeof(ui->ctrl.ticker_text),
                       "%s  |  MAYOR: %s  |  DATE: %s  |  POP: %s  |  FUNDS: \xC2\xA7%s%s"
                       "  |  TAX: R%u/C%u/I%u%%  |  %s  |  MAP: %u  |  %s",
                       ui->city_info.city_name[0] ? ui->city_info.city_name : "CITY",
                       ui->city_info.mayor_name[0] ? ui->city_info.mayor_name : "UNKNOWN",
                       date_buf, pop_buf, funds_buf, ytd_status, r_tax, c_tax, i_tax, ruleset,
                       map_size, speed_status);
    } else {
        (void)snprintf(ui->ctrl.ticker_text, sizeof(ui->ctrl.ticker_text),
                       "POP: %s  |  FUNDS: \xC2\xA7%s  |  DATE: %s  |  TAX: R%u/C%u/I%u%%"
                       "  |  %s  |  MAP: %u  |  %s",
                       pop_buf, funds_buf, date_buf, r_tax, c_tax, i_tax, ruleset, map_size,
                       speed_status);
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
    if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 'a' + 'A');
    if (ch >= 'A' && ch <= 'Z') { memcpy(out, letters[ch - 'A'], 5); return; }
    if (ch >= '0' && ch <= '9') { memcpy(out, letters[26 + ch - '0'], 5); return; }
    switch (ch) {
    case '+': out[1]=8; out[2]=28; out[3]=8; break;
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
static void box(uint32_t *fb, int w, int h, int x, int y, int bw, int bh, uint32_t color)
{
    int x0 = clamp_int(x, 0, w), y0 = clamp_int(y, 0, h);
    int64_t xx = (int64_t)x + bw, yy = (int64_t)y + bh;
    int x1 = xx < 0 ? 0 : xx > w ? w : (int)xx;
    int y1 = yy < 0 ? 0 : yy > h ? h : (int)yy;
    for (int j = y0; j < y1; ++j) for (int i = x0; i < x1; ++i) fb[(size_t)j * (size_t)w + (size_t)i] = color;
}
static uint32_t blend(uint32_t bg, uint32_t fg, unsigned a)
{
    uint32_t result = 0xff000000u;
    for (int shift = 0; shift < 24; shift += 8) {
        unsigned b = (bg >> shift) & 255u, f = (fg >> shift) & 255u;
        result |= ((b * (255u - a) + f * a) / 255u) << shift;
    }
    return result;
}
static void text_draw(uint32_t *fb, int w, int h, int x, int y, const char *s, float scale, uint32_t color)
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
            /* Signed distance to the union of the glyph's square strokes. */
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
                               const char *label, uint32_t color)
{
    int glyph_width = (int)strlen(label) * 6 - 1;
    int cell = clamp_int((r.w - 4) / glyph_width, 0, clamp_int((r.h - 2) / 7, 0, 3));
    if (cell == 0) return;
    text_draw(fb, w, h, r.x + (r.w - glyph_width * cell) / 2,
              r.y + (r.h - 7 * cell) / 2, label, 0.5f * (float)cell, color);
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
    const uint32_t ink = 0xfff0eee0u;
    attach_layout_t layout = attach_layout(w, h);
    sc3k_ui_rect_t modal = layout.modal;
    box(fb, w, h, modal.x, modal.y, modal.w, modal.h, 0xff30251du);
    draw_centered_text(fb, w, h, layout.title, "NEIGHBOR ATTACH", ink);
    if (city) draw_attach_preview(fb, w, h, layout.grid, city, ui);

    for (int i = 0; i < ATTACH_ROW_COUNT; ++i) {
        sc3k_ui_rect_t row = layout.dec[i];
        row.w += layout.inc[i].w;
        uint32_t bg = i == c->attach_focus ? 0xff806344u : 0xff39342du;
        box(fb, w, h, row.x, row.y, row.w, row.h > 1 ? row.h - 1 : row.h, bg);
        if (i == ATTACH_ACTION_ROW) {
            draw_centered_text(fb, w, h, row, "ATTACH", ink);
            continue;
        }
        char value[24];
        if (i == 1 && req->attach_direction <= SC3K_ATTACH_CUSTOM)
            (void)snprintf(value, sizeof(value), "%s [+]", directions[req->attach_direction]);
        else
            (void)snprintf(value, sizeof(value), "%u [+]", values[i]);
        draw_centered_text(fb, w, h, layout.dec[i], labels[i], ink);
        draw_centered_text(fb, w, h, layout.inc[i], value, ink);
    }

    sc3k_ui_rect_t confirm = layout.confirm, cancel = layout.cancel;
    box(fb, w, h, confirm.x, confirm.y, confirm.w, confirm.h, 0xff76553du);
    box(fb, w, h, cancel.x, cancel.y, cancel.w, cancel.h, 0xff51463au);
    draw_centered_text(fb, w, h, confirm, "[ATTACH]", ink);
    draw_centered_text(fb, w, h, cancel, "[CANCEL]", ink);
}

static const char *const panel_names[6] = {"TAXES", "CIVIC", "DISTRICTS", "TRANSIT", "TRADE", "TOOLS"};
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
    float scale = sc3k_ui_effective_font_pt(ui, w, h) / 12.0f;
    const sc3k_ui_ctrl_t *c = &ui->ctrl;
    const sc3k_world_meta_t *m = ui->world_meta;
    const char *badge = c->glyph_set == SC3K_GLYPH_TOUCH ? "TOUCH" : c->glyph_set == SC3K_GLYPH_STEAM_DECK ? "DECK" : c->glyph_set == SC3K_GLYPH_GAMEPAD_XBOX ? "PAD" : "KB";
    sc3k_ui_rect_t tabs[6], dec[14], inc[14], menu, confirm;
    (void)sc3k_ui_layout_rects(ui, w, h, tabs, dec, inc, 14, &menu, &confirm);
    box(fb,w,h,0,0,w,48,0xff30251du);
    box(fb,w,h,menu.x,menu.y,menu.w,menu.h,0xff76553du);
    text_draw(fb,w,h,menu.x+3,menu.y+3,"MENU",scale,0xfff0eee0u);
    char buf[256];
    unsigned player = player_index(ui);
    int64_t treasury = m ? m->players[player].treasury_simoleons : INT64_C(0);
    int64_t pop = ui->display_population_valid ? ui->display_population
        : sc3k_display_population(&ui->city_info, city, m);
    char pop_buf[32], funds_buf[32], date_buf[32];
    sc3k_format_i64_commas(pop, pop_buf, sizeof(pop_buf));
    sc3k_format_i64_commas(treasury, funds_buf, sizeof(funds_buf));
    sc3k_format_calendar_date(ui->city_info.valid ? ui->city_info.year : 2000u,
                              ui->city_info.valid ? ui->city_info.day_of_year : 1u,
                              m ? m->current_tick : 0u, date_buf, sizeof(date_buf));
    if (ui->city_info.valid) {
        (void)snprintf(buf, sizeof(buf), "%s   POP %s   \xC2\xA7%s   %s   %s %d%%",
                       ui->city_info.city_name[0] ? ui->city_info.city_name : "CITY",
                       pop_buf, funds_buf, date_buf, badge, (int)(scale * 100.0f));
    } else {
        (void)snprintf(buf, sizeof(buf), "POP %s   \xC2\xA7%s   %s   %s %d%%",
                       pop_buf, funds_buf, date_buf, badge, (int)(scale * 100.0f));
    }
    text_draw(fb,w,h,menu.x + menu.w + 8, 17, buf, 1.0f, 0xfff0eee0u);
    if (m && w >= 640) {
        int rx = w - 72, ry = 4, rw = 60, rh = 40;
        const int8_t demands[] = {
            m->players[player].demand_res, m->players[player].demand_com, m->players[player].demand_ind
        };
        const uint32_t colors[] = {0xff55cc44u, 0xffff9944u, 0xff33bbddu};
        const char *const letters_rci[] = {"R", "C", "I"};
        box(fb, w, h, rx, ry, rw, rh, 0xff1d1814u);
        box(fb, w, h, rx + 2, ry + 15, rw - 4, 1, 0xff6a5e52u);
        for (int idx = 0; idx < 3; ++idx) {
            int bx = rx + 6 + idx * 18;
            int mag = demands[idx] < 0 ? -(int)demands[idx] : (int)demands[idx];
            int bh = mag == 0 ? 0 : clamp_int(mag * 12 / 127, 1, 12);
            if (bh > 0) {
                int by = demands[idx] >= 0 ? ry + 15 - bh : ry + 16;
                box(fb, w, h, bx, by, 12, bh, colors[idx]);
            }
            text_draw(fb, w, h, bx + 3, ry + 30, letters_rci[idx], 0.5f, colors[idx]);
        }
    }
    if (c->menu_open && count_items(c->active_panel)) {
        for (int i=0;i<6;++i) { box(fb,w,h,tabs[i].x,tabs[i].y,tabs[i].w,tabs[i].h,i+1 == (int)c->active_panel ? 0xff916c42u : 0xff51463au); text_draw(fb,w,h,tabs[i].x+2,tabs[i].y+tabs[i].h/2,panel_names[i],1.0f,0xfff0eee0u); }
        int count = count_items(c->active_panel);
        for (int i=0;i<count;++i) {
            box(fb,w,h,dec[i].x,dec[i].y,dec[i].w+inc[i].w,dec[i].h > 1 ? dec[i].h-1 : dec[i].h,i == c->focus_index ? 0xff806344u : 0xff39342du);
            (void)snprintf(buf,sizeof(buf),"[-] %s",labels[c->active_panel-1][i]);
            text_draw(fb,w,h,dec[i].x+3,dec[i].y+2,buf,1.0f,0xfff0eee0u);
            (void)snprintf(buf,sizeof(buf),panel_mp_locked(ui) ? "%d (MP LOCK)" : "%d [+]",item_value(ui,m,i));
            text_draw(fb,w,h,inc[i].x+3,inc[i].y+2,buf,1.0f,0xfff0eee0u);
        }
        if (c->active_panel == SC3K_PANEL_TRADE && city) {
            uint8_t links = sc3k_border_check_links(city, (uint8_t)player_index(ui), c->trade_draft.buyer_player);
            sc3k_ui_rect_t footer = {dec[0].x, confirm.y, dec[0].w, confirm.h};
            box(fb, w, h, footer.x, footer.y, footer.w, footer.h, 0xff39342du);
            (void)snprintf(buf, sizeof(buf), "LINKS P%u W%u R%u L%u",
                           links & 1u, (links >> 1) & 1u, (links >> 2) & 1u, (links >> 3) & 1u);
            draw_centered_text(fb, w, h, footer, buf, 0xfff0eee0u);
        }
        box(fb,w,h,confirm.x,confirm.y,confirm.w,confirm.h,0xff76553du);
        text_draw(fb,w,h,confirm.x+3,confirm.y+2,"CLOSE",1.0f,0xfff0eee0u);
    }
    if (c->radial_open) {
        int cx=w/2, cy=h/2, radius=clamp_int(w < h ? w/8 : h/8,0,100);
        for (int yy=-radius;yy<=radius;++yy) for (int xx=-radius;xx<=radius;++xx) {
            int d=xx*xx+yy*yy;
            if (d <= radius*radius && d >= (radius-3)*(radius-3)) box(fb,w,h,cx+xx,cy+yy,1,1,0xffc7aa72u);
        }
        text_draw(fb,w,h,cx-radius/2,cy,"TOOLS",1.0f,0xfff0eee0u);
    }
    int ticker_y = h > 32 ? h-32 : 0;
    box(fb,w,h,0,ticker_y,w,32,0xff30251du);
    const char *nul = memchr(c->ticker_text, '\0', sizeof(c->ticker_text));
    size_t len = nul ? (size_t)(nul - c->ticker_text) : sizeof(c->ticker_text);
    if (len) {
        size_t offset = (c->ticker_scroll / 120u) % len;
        while (offset < len && ((unsigned char)c->ticker_text[offset] & 0xC0u) == 0x80u) ++offset;
        if (offset == len) offset = 0;
        text_draw(fb, w, h, 4, ticker_y + 9, c->ticker_text + offset, 1.0f, 0xfff0eee0u);
    }
    if (c->attach_open) sc3k_ui_attach_render(fb, w, h, city, ui);
}
