#pragma once

#include "sc3k_bridge.h"
void sc3k_cpu_relax_c(void);
int sc3k_futex_wait_u32_c(volatile uint32_t *addr, uint32_t expected, uint32_t timeout_ms);
void sc3k_futex_wake_u32_c(volatile uint32_t *addr, int count);

void sc3k_networks_pack_row_strip_c(
    const sc3k_city_state_t *state, int cy, uint64_t *cond_power_r0c0,
    uint64_t *cond_water_r0c0, uint64_t *reach_power_r0c0,
    uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    uint64_t *old_power_r0c0, uint64_t *old_water_r0c0,
    uint8_t *row_power_nz, uint8_t *row_water_nz,
    uint64_t *pow_src_map, uint64_t *wat_src_map,
    uint16_t *station_y, uint16_t *station_x, uint8_t *station_kind,
    uint32_t *chunk_station_cnt);

void sc3k_networks_unpack_row_strip_c(
    sc3k_city_state_t *state, int cy, const uint64_t *reach_power_r0c0,
    const uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    const uint64_t *old_power_r0c0, const uint64_t *old_water_r0c0);

void sc3k_sim_diffusion_chunk_c(
    const sc3k_city_state_t *prev, sc3k_city_state_t *next,
    uint32_t cy, uint32_t cx, uint8_t is_active, uint8_t copy_utility,
    uint8_t all_neutral_districts, const uint32_t *pol_factor,
    const uint32_t *crime_factor, const int32_t *lv_bonus);

void sc3k_sim_census_chunk_c(
    const sc3k_city_state_t *state, uint32_t base_y, uint32_t base_x,
    uint8_t is_classic, uint8_t all_zero_tax_delta, uint8_t need_tax,
    const uint8_t tax_rates[12], uint8_t classic_res_low,
    const int32_t *dist_tax_delta,
    uint32_t *out_pop_r, uint32_t *out_pop_c, uint32_t *out_pop_i,
    int64_t *out_tax_net);

void sc3k_traffic_chunk_c(
    const sc3k_city_state_t *prev, sc3k_city_state_t *next,
    uint32_t chunk_idx, uint32_t map_size, uint32_t tick_slot,
    uint32_t target_y, uint32_t target_x,
    const uint64_t road_row_mask[64], const uint16_t snap_table[4096],
    uint8_t all_traffic_1000, uint8_t all_allow_heavy,
    const uint32_t *dist_traffic_factor, const uint8_t *dist_allow_heavy,
    uint8_t border_conn_mask,
    uint32_t *out_window_routes,
    uint32_t portal_out[4][64], uint64_t portal_out_mask[4],
    sc3k_route_segment_t samples[8], uint32_t *out_sample_cnt);

void sc3k_networks_pack_1024_c(
    const sc3k_city_state_t *state, uint64_t *cond_power_r0c0,
    uint64_t *cond_water_r0c0, uint64_t *reach_power_r0c0,
    uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    uint64_t *old_power_r0c0, uint64_t *old_water_r0c0,
    uint8_t *row_power_nz, uint8_t *row_water_nz,
    uint64_t *pow_src_map, uint64_t *wat_src_map,
    uint16_t *station_y, uint16_t *station_x, uint8_t *station_kind,
    uint32_t *chunk_station_cnt);

void sc3k_networks_unpack_1024_c(
    sc3k_city_state_t *state, const uint64_t *reach_power_r0c0,
    const uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    const uint64_t *old_power_r0c0, const uint64_t *old_water_r0c0);

bool sc3k_refpack_decompress(const uint8_t *src, size_t src_len,
                             uint8_t *dst, size_t dst_cap, size_t *out_len);
bool sc3k_minilzo_decompress(const uint8_t *src, size_t src_len,
                            uint8_t *dst, size_t dst_cap, size_t *out_len);

typedef struct {
    uint16_t width, height;
    int16_t origin_x, origin_y;
    uint32_t format;
    uint32_t *rgba;
} sc3k_sprite_t;

bool sc3k_decode_sprite_blob(const uint8_t *blob, size_t blob_len, sc3k_sprite_t *out);
void sc3k_sprite_free(sc3k_sprite_t *s);

typedef struct {
    uint32_t type_id, group_id, instance_id, offset, size;
} sc3k_tgi_entry_t;

typedef struct {
    const uint8_t *mapping;
    size_t mapping_size;
    sc3k_tgi_entry_t *entries;
    size_t entry_count;
} sc3k_archive_t;

typedef struct sc3k_assets sc3k_assets_t;
typedef struct sc3k_xa_stream sc3k_xa_stream_t;
typedef struct sc3k_render_ctx sc3k_render_ctx_t;
typedef struct sc3k_input_state sc3k_input_state_t;
typedef struct sc3k_ui_state sc3k_ui_state_t;
typedef struct sc3k_net_ctx sc3k_net_ctx_t;

typedef struct {
    uint64_t ticks_committed, bytes_sent, bytes_recv, desync_count;
    uint64_t last_host_hash, last_local_hash;
    uint32_t peer_count;
    uint8_t assigned_slot;
    bool connected, desync_detected;
} sc3k_net_stats_t;

typedef enum {
    SC3K_GLYPH_MOUSE_KB = 0, SC3K_GLYPH_GAMEPAD_XBOX = 1,
    SC3K_GLYPH_STEAM_DECK = 2, SC3K_GLYPH_TOUCH = 3
} sc3k_glyph_set_t;

typedef enum {
    SC3K_EV_MOUSE_MOVE = 0, SC3K_EV_MOUSE_DOWN, SC3K_EV_MOUSE_UP,
    SC3K_EV_MOUSE_PIPETTE, SC3K_EV_GAMEPAD_DPAD_STEP,
    SC3K_EV_GAMEPAD_LT_RADIAL, SC3K_EV_GAMEPAD_RADIAL_PICK,
    SC3K_EV_GAMEPAD_CONFIRM, SC3K_EV_HANDHELD_TRACKPAD,
    SC3K_EV_HANDHELD_PADDLE, SC3K_EV_TOUCH_DOWN, SC3K_EV_TOUCH_DRAG,
    SC3K_EV_TOUCH_CONFIRM_BUTTON
} sc3k_input_ev_kind_t;

typedef struct {
    sc3k_input_ev_kind_t kind;
    int32_t a, b;
    uint32_t flags;
} sc3k_input_event_t;

struct sc3k_input_state {
    uint8_t player_slot;
    uint16_t map_size;
    sc3k_input_device_t active_device;
    sc3k_glyph_set_t glyph_set;
    uint16_t cursor_x, cursor_y;
    uint16_t anchor_start_x, anchor_start_y;
    uint16_t anchor_end_x, anchor_end_y;
    bool dragging, radial_open;
    uint8_t radial_tier, radial_category, radial_sector;
    uint8_t cmd_kind;
    uint16_t tool_subtype;
    uint8_t modifiers;
    int16_t touch_crosshair_offset_y;
    bool touch_has_anchors;
    uint64_t device_swap_count;
};

void sc3k_input_init(sc3k_input_state_t *in, uint8_t player_slot, uint16_t map_size);
void sc3k_input_snap_iso(uint16_t sx, uint16_t sy, uint16_t *ex, uint16_t *ey);
bool sc3k_input_pipette(sc3k_input_state_t *in, const sc3k_city_state_t *city, uint16_t x, uint16_t y);
bool sc3k_input_feed_event(sc3k_input_state_t *in, const sc3k_input_event_t *ev,
                           const sc3k_city_state_t *city, sc3k_tool_command_t *out_cmd);
void sc3k_blueprint_register(uint8_t slot, uint16_t w, uint16_t h,
                             const uint8_t *zones, const uint8_t *roads,
                             const uint8_t *utils, const uint16_t *buildings);
bool sc3k_blueprint_save_toml(const char *path, uint8_t slot, uint16_t w, uint16_t h,
                              const uint8_t *zones, const uint8_t *roads,
                              const uint8_t *utils, const uint16_t *buildings);
bool sc3k_blueprint_load_toml(const char *path, uint8_t slot);
bool sc3k_blueprint_save_bin(const char *path, uint8_t slot, uint16_t w, uint16_t h,
                             const uint8_t *zones, const uint8_t *roads,
                             const uint8_t *utils, const uint16_t *buildings);
bool sc3k_blueprint_load_bin(const char *path, uint8_t slot);

bool sc3k_archive_open(sc3k_archive_t *archive, const char *path);
void sc3k_archive_close(sc3k_archive_t *archive);
sc3k_assets_t *sc3k_assets_open(const char *data_dir);
void sc3k_assets_close(sc3k_assets_t *assets);
// Returned data and sprites are owned by the asset manager until close.
const sc3k_sprite_t *sc3k_assets_get_sprite_tgi(sc3k_assets_t *assets, uint32_t type_id,
                                                uint32_t group_id, uint32_t instance_id);
// Zoom and rotation are zero-based.
const sc3k_sprite_t *sc3k_assets_get_occupant_sprite(sc3k_assets_t *assets, uint16_t occ_id,
                                                     uint8_t zoom, uint8_t rot);
const uint8_t *sc3k_assets_lookup(const sc3k_assets_t *assets, uint32_t type_id,
                                  uint32_t group_id, uint32_t instance_id, size_t *size);
bool sc3k_load_sc3_city(const char *path, sc3k_city_state_t *state, sc3k_world_meta_t *meta);
enum {
    SC3K_UTILITY_SUBWAY     = 1u << 3,
    SC3K_UTILITY_WATER_TILE = 1u << 4,
    SC3K_UTILITY_RAIL       = 1u << 5,
    SC3K_UTILITY_ROT_SHIFT  = 6,
    SC3K_UTILITY_ROT_MASK   = 3u << 6
};
enum {
    SC3K_ZONE_FOOTPRINT = 4
};
bool sc3k_load_sc3_city_meta(const char *path, sc3k_city_state_t *state,
                             sc3k_world_meta_t *meta, char *city_name_out,
                             size_t name_cap, uint32_t *year_out, int64_t *pop_out);
typedef struct {
    char city_name[128];
    char mayor_name[128];
    uint32_t year;
    uint32_t day_of_year;
    int64_t population;
    int64_t initial_sim_pop;
    bool valid;
    int64_t monthly_tax_income;
    int64_t monthly_dept_expense;
    int64_t monthly_non_tax_income;
    int64_t monthly_other_expense;
    int64_t initial_ytd_cashflow;
    uint8_t dept_funding[6];
    uint32_t dept_expense[6];
} sc3k_city_info_t;

bool sc3k_load_sc3_city_info(const char *path, sc3k_city_state_t *state,
                             sc3k_world_meta_t *meta, sc3k_city_info_t *info_out);
void sc3k_format_calendar_date(uint32_t start_year, uint32_t start_day_of_year,
                               uint64_t elapsed_ticks, char *out, size_t cap);
int64_t sc3k_calc_sim_population(const sc3k_city_state_t *city, const sc3k_world_meta_t *meta);
int64_t sc3k_display_population(const sc3k_city_info_t *info, const sc3k_city_state_t *city,
                                const sc3k_world_meta_t *meta);
void sc3k_sim_reset_classic_budget_c(sc3k_world_meta_t *meta);
bool sc3k_sim_set_classic_budget_c(
    sc3k_world_meta_t *meta,
    uint64_t r_inc, uint64_t c_inc, uint64_t i_inc,
    uint8_t r_tax, uint8_t c_tax, uint8_t i_tax,
    uint64_t sim_r, uint64_t sim_c, uint64_t sim_i,
    int64_t net_fixed_cost, int64_t initial_ytd, uint16_t start_day_0);
int64_t sc3k_sim_get_classic_ytd_c(const sc3k_world_meta_t *meta);
void sc3k_calc_zone_census(const sc3k_city_state_t *city, const sc3k_world_meta_t *meta,
                           uint64_t *out_r, uint64_t *out_c, uint64_t *out_i);
void sc3k_format_i64_commas(int64_t val, char *out, size_t cap);
bool sc3k_xa_decode_all(const uint8_t *src, size_t src_len, int16_t **pcm,
                        size_t *frames, uint32_t *sample_rate, uint16_t *channels);
bool sc3k_civic_set_budget(const sc3k_civic_budget_t *cfg);
bool sc3k_civic_get_budget(uint16_t x, uint16_t y, sc3k_civic_budget_t *out_cfg);
size_t sc3k_civic_count(void);

#define SC3K_MIXER_MAX_VOICES 16
typedef struct {
    const int16_t *pcm;
    size_t frames, position;
    uint16_t channels;
    float left_gain, right_gain;
} sc3k_audio_voice_t;
typedef struct sc3k_audio_mixer {
    sc3k_xa_stream_t *music;
    float music_gain;
    sc3k_audio_voice_t voices[SC3K_MIXER_MAX_VOICES];
} sc3k_audio_mixer_t;
sc3k_xa_stream_t *sc3k_xa_stream_open_mem(const uint8_t *data, size_t len, bool loop);
sc3k_xa_stream_t *sc3k_xa_stream_open_file(const char *path, bool loop);
void sc3k_xa_stream_close(sc3k_xa_stream_t *stream);
void sc3k_xa_stream_info(const sc3k_xa_stream_t *stream, uint32_t *sample_rate, uint16_t *channels, size_t *total_frames);
size_t sc3k_xa_stream_read_pcm(sc3k_xa_stream_t *stream, int16_t *out_pcm, size_t max_frames);
size_t sc3k_xa_stream_read_stereo(sc3k_xa_stream_t *stream, int16_t *out_stereo, size_t max_frames);
void sc3k_audio_mixer_init(sc3k_audio_mixer_t *mix);
void sc3k_audio_mixer_set_music(sc3k_audio_mixer_t *mix, sc3k_xa_stream_t *music, float gain);
bool sc3k_audio_mixer_play_sfx(sc3k_audio_mixer_t *mix, const int16_t *pcm, size_t frames, uint16_t channels, float gain, float pan);
void sc3k_audio_mixer_render(sc3k_audio_mixer_t *mix, int16_t *out_stereo, size_t frames);
bool sc3k_input_poll(sc3k_input_state_t *input);
void sc3k_ui_update(sc3k_ui_state_t *ui, const sc3k_input_state_t *input);
bool sc3k_render_frame(sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
                       const sc3k_ui_state_t *ui);
sc3k_net_ctx_t *sc3k_net_create_host(uint16_t port, uint8_t max_players, uint32_t hash_interval);
uint16_t sc3k_net_bound_port(const sc3k_net_ctx_t *net);
sc3k_net_ctx_t *sc3k_net_create_client(const char *host_ip, uint16_t port,
                                      const sc3k_player_attach_req_t *attach_req,
                                      uint32_t hash_interval);
void sc3k_net_destroy(sc3k_net_ctx_t *net);
bool sc3k_net_queue_command(sc3k_net_ctx_t *net, const sc3k_tool_command_t *cmd);
bool sc3k_net_queue_trade(sc3k_net_ctx_t *net, const sc3k_trade_contract_t *deal);
bool sc3k_net_queue_purchase(sc3k_net_ctx_t *net, uint8_t player_slot, uint8_t cy, uint8_t cx);
bool sc3k_net_queue_transit(sc3k_net_ctx_t *net, uint8_t line_id, const sc3k_transit_line_t *line);
bool sc3k_net_send_cursor(sc3k_net_ctx_t *net, const sc3k_remote_cursor_t *cursor);
void sc3k_net_get_remote_cursors(const sc3k_net_ctx_t *net,
                                 sc3k_remote_cursor_t out[SC3K_MAX_PLAYERS],
                                 bool active[SC3K_MAX_PLAYERS]);
bool sc3k_net_step_buffers(sc3k_net_ctx_t *net, sc3k_city_state_t **cur_state,
                           sc3k_city_state_t **alt_state, sc3k_world_meta_t *meta);
void sc3k_net_poll(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta);
bool sc3k_net_step(sc3k_net_ctx_t *net, sc3k_city_state_t *state, sc3k_world_meta_t *meta);
void sc3k_net_get_stats(const sc3k_net_ctx_t *net, sc3k_net_stats_t *out);
uint64_t sc3k_net_queued_seq(const sc3k_net_ctx_t *net);
uint64_t sc3k_net_committed_seq(const sc3k_net_ctx_t *net);
uint64_t sc3k_net_rejected_count(const sc3k_net_ctx_t *net);
// Configure before the first step. Clients of a loaded city supply the same initial state.
void sc3k_net_configure_host(sc3k_net_ctx_t *net, uint8_t wait_peers, bool loaded_city);
void sc3k_assets_get_occupant_footprint(const sc3k_assets_t *assets, uint16_t occ_id, uint8_t *tiles_x, uint8_t *tiles_z);
// 32 x 512 pixels, top-down, packed as R | (G << 8) | (B << 16) | 0xFF000000u.
const uint32_t *sc3k_assets_get_land_palette(sc3k_assets_t *assets, uint32_t palette_id);
bool sc3k_save_bmp_rgba(const char *path, const uint32_t *rgba, int width, int height, int stride_px);

typedef struct sc3k_platform sc3k_platform_t;

enum {
    SC3K_OVERLAY_GRID       = 1u << 0,
    SC3K_OVERLAY_CONTOURS   = 1u << 1,
    SC3K_OVERLAY_BORDERS    = 1u << 2,
    SC3K_OVERLAY_LAND_VALUE = 1u << 3,
    SC3K_OVERLAY_POLLUTION  = 1u << 4,
    SC3K_OVERLAY_TRAFFIC    = 1u << 5,
    SC3K_OVERLAY_ROUTES     = 1u << 6,
    SC3K_OVERLAY_GHOSTS     = 1u << 7,
    SC3K_OVERLAY_ARROWS     = 1u << 8,
    SC3K_OVERLAY_TRANSIT    = 1u << 9,
    SC3K_OVERLAY_DISTRICTS  = 1u << 10
};

typedef struct {
    float cam_x;
    float cam_z;
    uint8_t zoom;      // 0..4 (tile_w = 8 << zoom)
    uint8_t rot;       // 0..3 (0, 90, 180, 270 deg)
    uint32_t overlay_mask;
    uint8_t active_player;
} sc3k_viewport_cam_t;

typedef enum { SC3K_PANEL_NONE = 0, SC3K_PANEL_TAXES = 1, SC3K_PANEL_CIVIC = 2, SC3K_PANEL_DISTRICTS = 3, SC3K_PANEL_TRANSIT = 4, SC3K_PANEL_TRADE = 5, SC3K_PANEL_TOOLS = 6 } sc3k_ui_panel_id_t;
typedef enum { SC3K_UI_EV_NAV_UP = 0, SC3K_UI_EV_NAV_DOWN, SC3K_UI_EV_NAV_LEFT, SC3K_UI_EV_NAV_RIGHT, SC3K_UI_EV_TAB_PREV, SC3K_UI_EV_TAB_NEXT, SC3K_UI_EV_ACCEPT, SC3K_UI_EV_BACK, SC3K_UI_EV_OPEN_MENU, SC3K_UI_EV_RADIAL_TOGGLE, SC3K_UI_EV_RADIAL_PICK, SC3K_UI_EV_TOUCH_TAP, SC3K_UI_EV_TOUCH_DRAG, SC3K_UI_EV_MOUSE_CLICK, SC3K_UI_EV_HANDHELD_PADDLE } sc3k_ui_ev_kind_t;
typedef struct { int32_t x, y, w, h; } sc3k_ui_rect_t;
typedef struct { sc3k_ui_ev_kind_t kind; sc3k_input_device_t source_device; bool is_steam_deck; int32_t x, y, value; } sc3k_ui_event_t;
typedef struct {
    bool menu_open; sc3k_ui_panel_id_t active_panel; int focus_index;
    uint8_t selected_district, selected_line, selected_contract, selected_blueprint, rotation_idx;
    bool ghost_mode; uint16_t civic_tile_x, civic_tile_y;
    sc3k_civic_budget_t civic_draft; sc3k_transit_line_t transit_draft;
    sc3k_trade_contract_t trade_draft; sc3k_input_device_t active_device;
    sc3k_glyph_set_t glyph_set; bool radial_open; uint8_t radial_cat, radial_item;
    char ticker_text[512]; uint32_t ticker_scroll; bool initialized;
    bool attach_open;
    int attach_focus;
    sc3k_player_attach_req_t attach_draft;
    bool attach_confirmed;
    int8_t active_drawer;            /* -1 = none, 0..8 = open sidebar drawer */
    uint8_t active_tool_cmd;
    uint16_t active_tool_subtype;
    bool tool_selection_pending;
    bool query_mode;
    bool query_popup_open;
    uint16_t query_tile_x, query_tile_y;
    int32_t hover_x, hover_y;
    bool has_hover;
} sc3k_ui_ctrl_t;

typedef enum {
    SC3K_POLL_EDIT_NONE = 0,
    SC3K_POLL_EDIT_CMD = 1,
    SC3K_POLL_EDIT_TRANSIT = 2,
    SC3K_POLL_EDIT_TRADE = 3
} sc3k_poll_edit_kind_t;

typedef struct {
    sc3k_poll_edit_kind_t kind;
    uint8_t slot;
    union {
        sc3k_tool_command_t cmd;
        sc3k_transit_line_t transit;
        sc3k_trade_contract_t trade;
    };
} sc3k_poll_edit_t;

struct sc3k_ui_state {
    sc3k_ui_ctrl_t ctrl;
    sc3k_assets_t *assets;
    sc3k_poll_edit_t last_meta_edit;
    sc3k_viewport_cam_t viewports[2];
    sc3k_split_layout_t split_layout;
    float ui_scale;
    const sc3k_world_meta_t *world_meta;
    const sc3k_route_segment_t *query_routes;
    size_t query_route_count;
    bool show_debug_hud;
    bool quit_requested;
    sc3k_remote_cursor_t remote_cursors[SC3K_MAX_PLAYERS];
    bool remote_cursor_active[SC3K_MAX_PLAYERS];
    uint32_t mayor_colors[SC3K_MAX_PLAYERS];
    bool sim_paused;
    uint8_t sim_speed;
    bool sim_single_step;
    bool net_multiplayer;
    bool net_client;
    bool local_cursor_active;
    uint16_t local_cursor_x, local_cursor_y;
    bool local_dragging;
    uint16_t local_drag_start_x, local_drag_start_y;
    uint16_t local_drag_end_x, local_drag_end_y;
    uint8_t local_drag_cmd_kind;
    uint8_t local_cursor_view;
    sc3k_city_info_t city_info;
    int64_t display_population;
    uint16_t display_population_month;
    bool display_population_valid;
};

sc3k_ui_ctrl_t *sc3k_ui_get_ctrl(sc3k_ui_state_t *ui);
void sc3k_ui_init_state(sc3k_ui_state_t *ui, sc3k_world_meta_t *meta, int fb_w, int fb_h, float display_scale);
float sc3k_ui_compute_scale(int fb_w, int fb_h, float display_scale);
float sc3k_ui_effective_font_pt(const sc3k_ui_state_t *ui, int fb_w, int fb_h);
bool sc3k_ui_point_over_hud(const sc3k_ui_state_t *ui, int fb_w, int fb_h, int sx, int sy);
bool sc3k_ui_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta, sc3k_tool_command_t *out_cmd, const sc3k_ui_event_t *ev, int fb_w, int fb_h);
bool sc3k_ui_layout_rects(const sc3k_ui_state_t *ui, int fb_w, int fb_h, sc3k_ui_rect_t *tab_rects_6, sc3k_ui_rect_t *item_dec_rects, sc3k_ui_rect_t *item_inc_rects, size_t max_items, sc3k_ui_rect_t *menu_btn, sc3k_ui_rect_t *confirm_btn);
void sc3k_ui_update_ticker(sc3k_ui_state_t *ui, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta, uint32_t dt_ms);
void sc3k_ui_render(uint32_t *fb, int fb_w, int fb_h, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui);
void sc3k_ui_invalidate_minimap(void);
void sc3k_ui_attach_open(sc3k_ui_state_t *ui, uint8_t joining_slot);
bool sc3k_ui_attach_layout_rects(const sc3k_ui_state_t *ui, int fb_w, int fb_h,
                                sc3k_ui_rect_t item_dec[6], sc3k_ui_rect_t item_inc[6],
                                sc3k_ui_rect_t *confirm_btn, sc3k_ui_rect_t *cancel_btn);
bool sc3k_ui_attach_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city,
                                 sc3k_world_meta_t *meta, const sc3k_ui_event_t *ev, int fb_w, int fb_h);
void sc3k_ui_attach_render(uint32_t *fb, int fb_w, int fb_h,
                           const sc3k_city_state_t *city, const sc3k_ui_state_t *ui);

sc3k_platform_t *sc3k_platform_create(const char *title, int width, int height, bool headless);
void sc3k_platform_destroy(sc3k_platform_t *plat);
uint32_t *sc3k_platform_framebuffer(sc3k_platform_t *plat, int *out_w, int *out_h);
float sc3k_platform_display_scale(const sc3k_platform_t *plat);
bool sc3k_platform_poll_basic(sc3k_platform_t *plat, sc3k_ui_state_t *ui);
bool sc3k_platform_poll_interactive(
    sc3k_platform_t *plat, sc3k_ui_state_t *ui, sc3k_input_state_t *input,
    sc3k_render_ctx_t *render, sc3k_city_state_t *city, sc3k_world_meta_t *meta,
    sc3k_poll_edit_t *out_edits, size_t max_edits, size_t *out_edit_count);
void sc3k_platform_refresh_cursor(
    sc3k_platform_t *plat, sc3k_ui_state_t *ui, sc3k_input_state_t *input,
    sc3k_render_ctx_t *render, const sc3k_city_state_t *city);
bool sc3k_platform_present(sc3k_platform_t *plat);
bool sc3k_platform_set_vsync(sc3k_platform_t *plat, int mode);
bool sc3k_platform_vsync_enabled(const sc3k_platform_t *plat);
bool sc3k_platform_audio_push(sc3k_platform_t *plat, const int16_t *stereo_i16, size_t frames);
int sc3k_platform_audio_queued_frames(const sc3k_platform_t *plat);

sc3k_render_ctx_t *sc3k_render_create(sc3k_assets_t *assets, uint32_t *framebuffer, int width, int height);
void sc3k_render_destroy(sc3k_render_ctx_t *ctx);
void sc3k_render_resize(sc3k_render_ctx_t *ctx, uint32_t *framebuffer, int width, int height);
void sc3k_render_invalidate_all(sc3k_render_ctx_t *ctx);
void sc3k_render_invalidate_chunks(sc3k_render_ctx_t *ctx, const uint64_t dirty_bits[4], int map_size, bool invalidate_water);
void sc3k_render_invalidate_cmd(
    sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta,
    const sc3k_tool_command_t *cmd, uint16_t prev_map_size, const uint64_t prev_dirty[4]);
bool sc3k_render_screen_to_tile(
    const sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
    const sc3k_ui_state_t *ui, int screen_x, int screen_y,
    uint16_t *out_x, uint16_t *out_y, int *out_view);
bool sc3k_render_screen_to_world_f(
    const sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
    const sc3k_ui_state_t *ui, int view, float screen_x, float screen_y,
    float *out_wx, float *out_wz);
uint64_t sc3k_monotonic_ns(void);

void sc3k_cadastral_embed_256_to_1024(sc3k_city_state_t *state,
                                      sc3k_world_meta_t *meta, uint16_t orig_size);
void sc3k_networks_run_floodfill_c(sc3k_city_state_t *state, sc3k_world_meta_t *meta);
void sc3k_parallel_set_workers(int count);
int sc3k_parallel_get_workers(void);
int sc3k_parallel_recommended_workers(void);
uint64_t sc3k_traffic_active_commuters(void);
