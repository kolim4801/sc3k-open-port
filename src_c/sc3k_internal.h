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
    uint8_t all_neutral_districts,
    const uint32_t *pol_factor, const uint32_t *crime_factor, const int32_t *lv_bonus);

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
bool sc3k_refpack_compress(const uint8_t *src, size_t src_len,
                           uint8_t *dst, size_t dst_cap, size_t *out_len);
bool sc3k_minilzo_decompress(const uint8_t *src, size_t src_len,
                            uint8_t *dst, size_t dst_cap, size_t *out_len);

typedef struct {
    uint16_t width, height;
    int16_t origin_x, origin_y;
    uint32_t format;
    uint32_t *rgba;
    uint16_t *row_min_x, *row_max_x;
    uint16_t non_empty_y0, non_empty_y1;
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

#define SC3K_CUSTOM_BLD_BASE 0x8000u
#define SC3K_CUSTOM_BLD_RANGE 16384u
#define SC3K_MAX_CUSTOM_BLDS 64u

typedef struct { uint16_t occ_id; char filename[48]; } sc3k_custom_bld_ref_t;

typedef struct sc3k_assets sc3k_assets_t;
typedef struct sc3k_xa_stream sc3k_xa_stream_t;
typedef struct sc3k_audio_bank sc3k_audio_bank_t;
typedef struct sc3k_render_ctx sc3k_render_ctx_t;
typedef struct sc3k_input_state sc3k_input_state_t;
typedef struct sc3k_ui_state sc3k_ui_state_t;
typedef struct sc3k_sim_ext sc3k_sim_ext_t;
typedef struct sc3k_net_ctx sc3k_net_ctx_t;

typedef enum {
    SC3K_EXT_ACT_ORDINANCE = 1, SC3K_EXT_ACT_DEPT_FUNDING = 2,
    SC3K_EXT_ACT_TAKE_LOAN = 3, SC3K_EXT_ACT_REPAY_LOAN = 4,
    SC3K_EXT_ACT_SET_DEAL = 5, SC3K_EXT_ACT_DISASTER = 6,
    SC3K_EXT_ACT_DISPATCH = 7, SC3K_EXT_ACT_PETITION = 8
} sc3k_ext_act_op_t;

typedef struct {
    uint8_t op, arg0, arg1, pad;
    uint16_t x, y;
    int32_t value;
    uint32_t extra;
} sc3k_net_sim_ext_act_t;

typedef bool (*sc3k_net_sim_ext_cb_t)(void *user, const sc3k_net_sim_ext_act_t *act,
                                      sc3k_city_state_t *state, sc3k_world_meta_t *meta);
typedef size_t (*sc3k_net_sim_ext_encode_cb_t)(void *user, uint8_t *out, size_t cap);
typedef bool (*sc3k_net_sim_ext_decode_cb_t)(void *user, const uint8_t *data, size_t len);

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
size_t sc3k_assets_custom_bld_count(const sc3k_assets_t *assets);
bool sc3k_assets_custom_bld_filename(const sc3k_assets_t *assets, uint16_t occ_id, char *out, size_t cap);
uint16_t sc3k_assets_custom_bld_retail_fallback(const sc3k_assets_t *assets, uint16_t occ_id);
uint16_t sc3k_assets_find_custom_bld_by_filename(const sc3k_assets_t *assets, const char *filename);
bool sc3k_assets_custom_bld_info(const sc3k_assets_t *assets, size_t idx, uint16_t *occ_id,
                                 char *name_out, size_t name_cap, char *author_out, size_t author_cap);
const sc3k_sprite_t *sc3k_assets_custom_bld_thumb(sc3k_assets_t *assets, size_t idx);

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
bool sc3k_assets_get_building_name(const sc3k_assets_t *assets, uint16_t occ_id, char *out, size_t cap);
bool sc3k_assets_get_scenario_string(const sc3k_assets_t *assets, uint32_t type_id, uint32_t instance_id, char *out, size_t cap);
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
bool sc3k_load_sc3_city_ext(const char *path, sc3k_city_state_t *state,
                            sc3k_world_meta_t *meta, sc3k_city_info_t *info_out,
                            sc3k_sim_ext_t *ext_out);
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
bool sc3k_wav_decode_all(const uint8_t *src, size_t len, int16_t **pcm, size_t *frames, uint32_t *sample_rate, uint16_t *channels);
bool sc3k_audio_decode_file_22k(const char *path, int16_t **pcm, size_t *frames, uint16_t *channels);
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
    sc3k_xa_stream_t *music, *prev_music;
    size_t fade_pos, fade_len;
    sc3k_xa_stream_t *amb_stream[2];
    float amb_gain[2];
    float music_gain;
    sc3k_audio_voice_t voices[SC3K_MIXER_MAX_VOICES];
} sc3k_audio_mixer_t;
sc3k_xa_stream_t *sc3k_xa_stream_open_mem(const uint8_t *data, size_t len, bool loop);
sc3k_xa_stream_t *sc3k_xa_stream_open_file(const char *path, bool loop);
void sc3k_xa_stream_close(sc3k_xa_stream_t *stream);
bool sc3k_xa_stream_at_end(const sc3k_xa_stream_t *stream);
void sc3k_xa_stream_info(const sc3k_xa_stream_t *stream, uint32_t *sample_rate, uint16_t *channels, size_t *total_frames);
size_t sc3k_xa_stream_read_pcm(sc3k_xa_stream_t *stream, int16_t *out_pcm, size_t max_frames);
size_t sc3k_xa_stream_read_stereo(sc3k_xa_stream_t *stream, int16_t *out_stereo, size_t max_frames);
void sc3k_audio_mixer_init(sc3k_audio_mixer_t *mix);
void sc3k_audio_mixer_set_music(sc3k_audio_mixer_t *mix, sc3k_xa_stream_t *music, float gain);
void sc3k_audio_mixer_crossfade_music(sc3k_audio_mixer_t *mix, sc3k_xa_stream_t *music, float gain, size_t fade_frames);
void sc3k_audio_mixer_set_ambient(sc3k_audio_mixer_t *mix, unsigned slot, sc3k_xa_stream_t *stream, float gain);
bool sc3k_audio_mixer_play_sfx(sc3k_audio_mixer_t *mix, const int16_t *pcm, size_t frames, uint16_t channels, float gain, float pan);
void sc3k_audio_mixer_render(sc3k_audio_mixer_t *mix, int16_t *out_stereo, size_t frames);
typedef enum {
    SC3K_SFX_CLICK, SC3K_SFX_HOVER, SC3K_SFX_CHECKBOX, SC3K_SFX_CLOSE,
    SC3K_SFX_NEWS_CLICK, SC3K_SFX_ERROR, SC3K_SFX_BULLDOZE, SC3K_SFX_BUILD_PLOP,
    SC3K_SFX_ZONE, SC3K_SFX_UNZONE, SC3K_SFX_LAY_ROAD, SC3K_SFX_LAY_RAIL,
    SC3K_SFX_LAY_BRIDGE, SC3K_SFX_LAY_PIPE, SC3K_SFX_LAY_POWER, SC3K_SFX_LAY_SUBWAY,
    SC3K_SFX_LAY_TREE, SC3K_SFX_LAY_WATER, SC3K_SFX_RAISE_TER, SC3K_SFX_LOWER_TER,
    SC3K_SFX_LEVEL_TER, SC3K_SFX_PAUSE, SC3K_SFX_PLAY, SC3K_SFX_SPEED,
    SC3K_SFX_ZOOM_IN, SC3K_SFX_ZOOM_OUT, SC3K_SFX_ROTATE, SC3K_SFX_SIREN_WARN,
    SC3K_SFX_DISPATCH_FIRE, SC3K_SFX_DISPATCH_POLICE, SC3K_SFX_EXPLOSION,
    SC3K_SFX_TORNADO, SC3K_SFX_RIOT, SC3K_SFX_UFO, SC3K_SFX_QUAKE,
    SC3K_SFX_QUERY_TREE, SC3K_SFX_QUERY_WATER,
    SC3K_SFX_PETITION_CHEER, SC3K_SFX_PETITION_BOO, SC3K_SFX_PETITION_POLITE,
    SC3K_SFX_TAX_CHEER, SC3K_SFX_TAX_BOO, SC3K_SFX_STARTUP,
    SC3K_SFX_WHIRLPOOL, SC3K_SFX_SPACE_JUNK, SC3K_SFX_LOCUSTS, SC3K_SFX_TOXIC_CLOUD,
    SC3K_SFX_COUNT
} sc3k_sfx_id_t;
sc3k_audio_bank_t *sc3k_audio_bank_open(const char *data_dir);
void sc3k_audio_bank_close(sc3k_audio_bank_t *bank);
void sc3k_audio_bank_set_fixed_clock(sc3k_audio_bank_t *bank, bool enabled, uint64_t now_ms);
void sc3k_audio_bank_set_volumes(sc3k_audio_bank_t *bank, bool music_on, uint8_t music_pct, bool sfx_on, uint8_t sfx_pct);
void sc3k_audio_bank_sync_volumes(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix);
void sc3k_audio_bank_get_volumes(const sc3k_audio_bank_t *bank, bool *music_on, uint8_t *music_pct, bool *sfx_on, uint8_t *sfx_pct);
bool sc3k_audio_bank_play_sfx(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, sc3k_sfx_id_t id, float pan);
bool sc3k_audio_bank_play_sfx_at(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, sc3k_sfx_id_t id, float pan, float dist_gain);
bool sc3k_audio_bank_play_query_spatial(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water, float pan, float dist_gain);
bool sc3k_audio_bank_play_query_spatial_powered(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water, bool powered, float pan, float dist_gain);
void sc3k_audio_bank_update_ambient(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, int zoom, bool underground, float city_density, float water_frac, float tree_frac, float traffic_frac, bool has_airport, uint8_t active_disaster_kind);
void sc3k_audio_bank_get_ambient_names(const sc3k_audio_bank_t *bank, const char **out_a, const char **out_b);
bool sc3k_audio_bank_play_building_query(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water);
const char *sc3k_audio_bank_last_query_name(const sc3k_audio_bank_t *bank);
size_t sc3k_audio_bank_track_count(const sc3k_audio_bank_t *bank);
size_t sc3k_audio_bank_track_index(const sc3k_audio_bank_t *bank);
const char *sc3k_audio_bank_track_name(const sc3k_audio_bank_t *bank, size_t idx);
void sc3k_audio_bank_set_shuffle(sc3k_audio_bank_t *bank, bool shuffle);
bool sc3k_audio_bank_get_shuffle(const sc3k_audio_bank_t *bank);
bool sc3k_audio_bank_jukebox_select(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, size_t idx);
bool sc3k_audio_bank_jukebox_next(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix);
bool sc3k_audio_bank_jukebox_prev(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix);
void sc3k_audio_bank_jukebox_tick(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix);
void sc3k_ui_push_sfx(sc3k_ui_state_t *ui, uint8_t sfx_id);
void sc3k_ui_push_sfx_at(sc3k_ui_state_t *ui, uint8_t sfx_id, float pan, float dist_gain);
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
void sc3k_net_set_sim_ext_callback(sc3k_net_ctx_t *net, sc3k_net_sim_ext_cb_t cb, void *user);
void sc3k_net_set_sim_ext_sync_callbacks(sc3k_net_ctx_t *net, sc3k_net_sim_ext_encode_cb_t encode_cb,
                                          sc3k_net_sim_ext_decode_cb_t decode_cb, void *user);
bool sc3k_net_queue_sim_ext(sc3k_net_ctx_t *net, const sc3k_net_sim_ext_act_t *act);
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
uint64_t sc3k_net_ext_sync_tick(const sc3k_net_ctx_t *net, bool *valid_out);
uint64_t sc3k_net_rejected_count(const sc3k_net_ctx_t *net);
// Configure before the first step. Clients of a loaded city supply the same initial state.
void sc3k_net_configure_host(sc3k_net_ctx_t *net, uint8_t wait_peers, bool loaded_city);
void sc3k_assets_get_occupant_footprint(const sc3k_assets_t *assets, uint16_t occ_id, uint8_t *tiles_x, uint8_t *tiles_z);
uint16_t sc3k_assets_pick_rci_building(const sc3k_assets_t *assets, uint8_t zone,
                                       uint8_t density, uint8_t size, uint8_t tileset, uint32_t seed);
uint16_t sc3k_assets_pick_tree(const sc3k_assets_t *assets, uint8_t biome, uint32_t seed);
size_t sc3k_assets_landmark_count(const sc3k_assets_t *assets);
bool sc3k_assets_landmark_info(const sc3k_assets_t *assets, size_t idx, uint16_t *occ_id,
                               const char **name, uint8_t *tx, uint8_t *tz, int32_t *cost);
// 32 x 512 pixels, top-down, packed as R | (G << 8) | (B << 16) | 0xFF000000u.
const uint32_t *sc3k_assets_get_land_palette(sc3k_assets_t *assets, uint32_t palette_id);
bool sc3k_save_bmp_rgba(const char *path, const uint32_t *rgba, int width, int height, int stride_px);
bool sc3k_save_bmp_rgba_fd(int fd, const uint32_t *rgba, int width, int height, int stride_px);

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
    SC3K_OVERLAY_DISTRICTS  = 1u << 10,
    SC3K_OVERLAY_UNDERGROUND = 1u << 11,
    SC3K_OVERLAY_POWER_GRID  = 1u << 12,
    SC3K_OVERLAY_WATER_GRID  = 1u << 13,
    SC3K_OVERLAY_CRIME       = 1u << 14,
    SC3K_OVERLAY_FIRE_HAZARD = 1u << 15,
    SC3K_OVERLAY_AURA        = 1u << 16,
    SC3K_OVERLAY_SIGNPOSTS   = 1u << 17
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

typedef enum {
    SC3K_TERRAIN_FLAT = 0,
    SC3K_TERRAIN_HILLS = 1,
    SC3K_TERRAIN_MOUNTAINS = 2
} sc3k_terrain_style_t;

typedef enum {
    SC3K_WATER_NONE = 0,
    SC3K_WATER_RIVER = 1,
    SC3K_WATER_COAST = 2,
    SC3K_WATER_ISLAND = 3,
    SC3K_WATER_LAKE = 4
} sc3k_water_style_t;

typedef struct {
    uint16_t map_size;          /* 64, 128, 192, or 256 */
    uint32_t seed;
    uint8_t terrain_style;      /* sc3k_terrain_style_t */
    uint8_t water_style;        /* sc3k_water_style_t */
    uint8_t tree_density;       /* 0..100 */
    uint8_t difficulty;         /* 0=easy(50000), 1=med(20000), 2=hard(10000) */
    uint32_t start_year;        /* 1900, 1950, 2000 */
    char city_name[128];
    char mayor_name[128];
} sc3k_new_city_config_t;

typedef enum {
    SC3K_CAT_SAVES = 0,
    SC3K_CAT_CITIES = 1,
    SC3K_CAT_STARTER = 2,
    SC3K_CAT_SCENARIOS = 3,
    SC3K_CAT_TERRAINS = 4,
    SC3K_CAT_COUNT = 5
} sc3k_city_cat_t;

typedef struct {
    char name[128];
    char path[1024];
    uint8_t category;
} sc3k_city_entry_t;

typedef struct {
    sc3k_city_entry_t *entries;
    size_t count;
    size_t capacity;
} sc3k_city_catalog_t;

typedef enum { SC3K_DIALOG_NONE = 0, SC3K_DIALOG_BUDGET = 1, SC3K_DIALOG_CHARTS = 2, SC3K_DIALOG_DATAMAPS = 3, SC3K_DIALOG_ADVISORS = 4, SC3K_DIALOG_ORDINANCES = 5, SC3K_DIALOG_LOANS_DEALS = 6, SC3K_DIALOG_LANDMARKS = 7, SC3K_DIALOG_DISASTERS = 8, SC3K_DIALOG_FILES_LOAD = 9, SC3K_DIALOG_FILES_SAVE = 10, SC3K_DIALOG_NEW_CITY = 11, SC3K_DIALOG_JUKEBOX = 12, SC3K_DIALOG_PETITION = 13, SC3K_DIALOG_CHEAT = 14 } sc3k_dialog_id_t;
typedef enum { SC3K_UI_ACT_NONE = 0, SC3K_UI_ACT_LOAD_CITY = 1, SC3K_UI_ACT_SAVE_CITY = 2, SC3K_UI_ACT_NEW_CITY = 3, SC3K_UI_ACT_TRIGGER_DISASTER = 4, SC3K_UI_ACT_JUKEBOX_NEXT = 5, SC3K_UI_ACT_JUKEBOX_PREV = 6, SC3K_UI_ACT_JUKEBOX_SHUFFLE = 7, SC3K_UI_ACT_SNAPSHOT = 8, SC3K_UI_ACT_QUICKSAVE = 9, SC3K_UI_ACT_RUN_CHEAT = 10 } sc3k_ui_action_kind_t;

struct sc3k_ui_state {
    sc3k_ui_ctrl_t ctrl;
    float ticker_rot_timer;
    int ticker_last_slot;
    char ticker_last_custom[192];
    sc3k_net_sim_ext_act_t mp_ext_queue[8];
    size_t mp_ext_queue_len;
    sc3k_sim_ext_t *sim_ext;
    sc3k_assets_t *assets;
    sc3k_poll_edit_t last_meta_edit;
    sc3k_viewport_cam_t viewports[2];
    float cam_vel_x[2], cam_vel_z[2];
    bool cam_glide_active[2];
    float cam_glide_x[2], cam_glide_z[2];
    bool edge_pan_enabled;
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
    bool autosave_enabled;
    uint16_t last_autosave_month;
    uint8_t autosave_slot;
    bool hide_signposts;
    char toast_msg[96];
    uint32_t toast_ttl_ms;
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
    uint8_t local_tool_modifiers;
    uint8_t local_cursor_view;
    sc3k_city_info_t city_info;
    int64_t display_population;
    uint16_t display_population_month;
    bool display_population_valid;
    uint8_t sfx_queue[16];
    float sfx_pan_queue[16], sfx_gain_queue[16];
    uint8_t sfx_queue_len;
    sc3k_audio_bank_t *audio_bank;
    uint8_t time_of_day; /* 0=day, 1=dusk, 2=night */
    bool tod_cycle_enabled;
    float tod_phase; /* [0, 3): day, dusk, night */
    bool anim_enabled;
    uint32_t anim_frame_ms;
    uint8_t building_tileset; /* 0=All, 1=American, 2=European, 3=Asian */
    sc3k_dialog_id_t active_dialog;
    int32_t dialog_off_x, dialog_off_y;
    bool dialog_dragging;
    int32_t dialog_drag_x, dialog_drag_y;
    int dialog_tab, dialog_scroll, dialog_selected;
    int dialog_hover_x, dialog_hover_y;
    bool dialog_has_hover;
    uint8_t chart_series_mask;
    uint8_t dispatch_arm_kind;
    bool save_retail_compat;
    char save_name_buf[64];
    char quicksave_name[1024];
    sc3k_new_city_config_t new_city_draft;
    uint8_t new_city_text_field;
    sc3k_city_catalog_t *city_catalog;
    sc3k_ui_action_kind_t pending_action;
    char pending_path[1024];
    uint8_t pending_disaster_kind;
    char dialog_status_msg[128];
    char cheat_buf[96];
};

void sc3k_ui_dialog_open(sc3k_ui_state_t *ui, sc3k_dialog_id_t id);
void sc3k_ui_dialog_close(sc3k_ui_state_t *ui);
void sc3k_ui_dialog_scroll_wheel(sc3k_ui_state_t *ui, int delta);
void sc3k_ui_dialog_drag(sc3k_ui_state_t *ui, int x, int y, bool down, int fb_w, int fb_h);
bool sc3k_ui_dialog_text_active(const sc3k_ui_state_t *ui);
bool sc3k_ui_dialog_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const sc3k_ui_event_t *ev, int fb_w, int fb_h);
bool sc3k_ui_dialog_handle_text(sc3k_ui_state_t *ui, const char *utf8, bool backspace, bool submit);
bool sc3k_ui_dialog_submit_cheat(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta);
void sc3k_ui_dialog_render(uint32_t *fb, int fb_w, int fb_h, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui);

sc3k_ui_ctrl_t *sc3k_ui_get_ctrl(sc3k_ui_state_t *ui);
void sc3k_ui_init_state(sc3k_ui_state_t *ui, sc3k_world_meta_t *meta, int fb_w, int fb_h, float display_scale);
void sc3k_ui_step_camera_smooth(sc3k_ui_state_t *ui, const sc3k_world_meta_t *meta, float dt_sec);
bool sc3k_ui_point_on_minimap(const sc3k_ui_state_t *ui, int w, int h, int x, int y);
float sc3k_ui_compute_scale(int fb_w, int fb_h, float display_scale);
float sc3k_ui_effective_font_pt(const sc3k_ui_state_t *ui, int fb_w, int fb_h);
bool sc3k_ui_point_over_hud(const sc3k_ui_state_t *ui, int fb_w, int fb_h, int sx, int sy);
bool sc3k_ui_handle_event(sc3k_ui_state_t *ui, sc3k_city_state_t *city, sc3k_world_meta_t *meta, sc3k_tool_command_t *out_cmd, const sc3k_ui_event_t *ev, int fb_w, int fb_h);
bool sc3k_ui_layout_rects(const sc3k_ui_state_t *ui, int fb_w, int fb_h, sc3k_ui_rect_t *tab_rects_6, sc3k_ui_rect_t *item_dec_rects, sc3k_ui_rect_t *item_inc_rects, size_t max_items, sc3k_ui_rect_t *menu_btn, sc3k_ui_rect_t *confirm_btn);
void sc3k_ui_update_ticker(sc3k_ui_state_t *ui, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta, uint32_t dt_ms);
void sc3k_ui_render(uint32_t *fb, int fb_w, int fb_h, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui);
void sc3k_ui_signpost_text(uint32_t *fb, int w, int h, int x, int y, int clip_x, int clip_y, int clip_w, int clip_h, const char *text);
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

bool sc3k_save_sc3_city(const char *path, const sc3k_city_state_t *state,
                        const sc3k_world_meta_t *meta, const sc3k_city_info_t *info);
bool sc3k_save_sc3_city_ext(const char *path, const sc3k_city_state_t *state,
                            const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                            const sc3k_sim_ext_t *ext);
bool sc3k_save_sc3_city_ext_assets(const char *path, const sc3k_city_state_t *state,
                                   const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                   const sc3k_sim_ext_t *ext, const sc3k_assets_t *assets);
bool sc3k_save_sc3_city_retail_compat(const char *path, const sc3k_city_state_t *state,
                                      const sc3k_world_meta_t *meta, const sc3k_city_info_t *info);
bool sc3k_save_sc3_city_retail_compat_assets(const char *path, const sc3k_city_state_t *state,
                                             const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                             const sc3k_assets_t *assets);


bool sc3k_generate_new_city(sc3k_city_state_t *state, sc3k_world_meta_t *meta,
                            sc3k_city_info_t *info, const sc3k_new_city_config_t *cfg);


bool sc3k_catalog_scan(const char *data_dir, const char *save_dir, sc3k_city_catalog_t *out);
void sc3k_catalog_free(sc3k_city_catalog_t *cat);
bool sc3k_default_save_dir(char *out, size_t cap);

enum {
    SC3K_MAX_DISASTERS = 64, SC3K_MAX_DISPATCHES = 8, SC3K_MAX_HISTORICAL = 64, SC3K_MAX_SIGNPOSTS = 16,
    SC3K_ORDINANCE_COUNT = 22, SC3K_MAX_LOANS = 4, SC3K_DEAL_COUNT = 3, SC3K_BUSINESS_DEAL_COUNT = 5,
    SC3K_HISTORY_MONTHS = 120, SC3K_ADVISOR_COUNT = 7,
    SC3K_REWARD_COUNT = 12, SC3K_DEPT_COUNT = 6
};

typedef enum {
    SC3K_DISASTER_NONE = 0, SC3K_DISASTER_FIRE = 1,
    SC3K_DISASTER_TORNADO = 2, SC3K_DISASTER_EARTHQUAKE = 3,
    SC3K_DISASTER_RIOT = 4, SC3K_DISASTER_UFO = 5,
    SC3K_DISASTER_TOXIC_CLOUD = 6, SC3K_DISASTER_WHIRLPOOL = 7,
    SC3K_DISASTER_SPACE_JUNK = 8, SC3K_DISASTER_LOCUSTS = 9
} sc3k_disaster_kind_t;

typedef struct {
    uint8_t kind;
    uint16_t x, y;
    float fx, fy, vx, vy;
    uint16_t ttl;
    uint8_t intensity;
    bool active;
} sc3k_disaster_node_t;

typedef struct {
    uint8_t kind; /* 1=fire, 2=police */
    uint16_t x, y;
    bool active;
} sc3k_dispatch_marker_t;

typedef struct {
    const char *name;
    const char *desc;
    int16_t cost_per_1k; /* negative = revenue */
    int8_t pol_delta, crime_delta, eq_delta, le_delta, aura_delta, garbage_delta, power_pct, water_pct;
} sc3k_ordinance_def_t;

typedef struct {
    bool active;
    int32_t principal;
    int32_t remaining;
    int32_t monthly_payment;
    uint16_t months_left;
} sc3k_loan_t;

typedef struct {
    uint8_t resource; /* 0=power, 1=water, 2=garbage */
    uint8_t mode; /* 0=off, 1=buy, 2=sell */
    int32_t monthly_cost; /* negative = income */
    int32_t capacity;
} sc3k_neighbor_deal_t;

typedef struct {
    const char *name;
    int32_t monthly_income;
    int8_t crime_delta, pol_delta, aura_delta;
} sc3k_business_deal_def_t;

typedef struct {
    int64_t pop, treasury, cashflow;
    int8_t demand_r, demand_c, demand_i;
    uint8_t pollution, crime, land_value, traffic, power_pct, water_pct, eq, le;
    int8_t aura;
    uint32_t garbage_tons;
} sc3k_history_point_t;

typedef struct {
    const char *name;
    const char *role;
    uint8_t severity; /* 0=ok, 1=warn, 2=crit */
    char message[192];
} sc3k_advisor_msg_t;

typedef struct {
    const char *name;
    uint16_t occ_id;
    uint32_t pop_req;
    bool unlocked;
} sc3k_reward_info_t;

typedef struct {
    bool active;
    uint8_t status; /* 0 = in progress, 1 = won, 2 = lost */
    char title[48], objective[96];
    uint16_t start_month, time_limit_months;
    int64_t target_pop, target_treasury;
    uint8_t max_avg_pollution, max_avg_crime; /* 0 = unused */
    bool require_no_fires;
} sc3k_scenario_goal_t;

typedef struct {
    bool active;
    uint8_t kind; /* 0=lower tax, 1=schools, 2=clean air, 3=police, 4=transit */
    char petitioner[32], title[48], message[112];
    char approve_label[24], deny_label[24];
    int32_t aura_approve, aura_deny, cost_approve;
} sc3k_petition_t;

typedef struct { uint16_t x, y; char text[32]; bool active; } sc3k_signpost_t;

struct sc3k_sim_ext {
    sc3k_signpost_t signposts[SC3K_MAX_SIGNPOSTS];
    uint16_t historical_x[SC3K_MAX_HISTORICAL], historical_y[SC3K_MAX_HISTORICAL];
    uint8_t historical_count;
    bool txes_loaded;
    uint8_t custom_bld_ref_count;
    sc3k_custom_bld_ref_t custom_bld_refs[SC3K_MAX_CUSTOM_BLDS];
    uint32_t rng_state, tick_count;
    uint16_t last_month;
    bool last_month_done;
    bool auto_disasters;
    sc3k_disaster_node_t disasters[SC3K_MAX_DISASTERS];
    sc3k_dispatch_marker_t dispatches[SC3K_MAX_DISPATCHES];
    uint16_t quake_shake_ticks;
    uint8_t last_sfx_kind;
    uint32_t ordinances_mask;
    sc3k_loan_t loans[SC3K_MAX_LOANS];
    sc3k_neighbor_deal_t deals[SC3K_DEAL_COUNT];
    uint8_t business_deals_mask;
    uint8_t dept_funding[SC3K_DEPT_COUNT]; /* 0..120 */
    uint32_t power_capacity, power_demand;
    uint8_t power_aging_plants;
    bool power_brownout;
    uint32_t water_capacity, water_demand;
    uint8_t salt_pumps, fresh_pumps;
    uint32_t garbage_tons, landfill_cap, incinerator_cap;
    bool garbage_overflow;
    uint8_t eq, le;
    int8_t aura;
    uint8_t seaport_count, airport_count;
    uint32_t rewards_unlocked_mask;
    uint32_t city_start_year;
    uint32_t last_milestone_year;
    uint8_t pop_milestone_tier;
    sc3k_history_point_t history[SC3K_HISTORY_MONTHS];
    size_t history_count, history_head;
    sc3k_advisor_msg_t advisors[SC3K_ADVISOR_COUNT];
    char latest_headline[192];
    int64_t last_ord_net, last_loan_cost, last_deal_net;
    uint32_t last_consolidations;
    sc3k_scenario_goal_t scenario;
    sc3k_petition_t petition;
    bool tutorial_active;
    uint8_t tutorial_mask;
    uint16_t last_petition_month, tutorial_map_size;
};

size_t sc3k_sim_ext_encode_snapshot(const sc3k_sim_ext_t *ext, uint8_t *out, size_t cap);
const sc3k_business_deal_def_t *sc3k_sim_ext_get_business_deal_def(unsigned idx);
void sc3k_sim_ext_toggle_business_deal(sc3k_sim_ext_t *ext, unsigned idx);
int64_t sc3k_sim_ext_business_deal_monthly_income(const sc3k_sim_ext_t *ext);
bool sc3k_sim_ext_apply_cheat(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const char *code, char *out_msg, size_t out_cap);
bool sc3k_sim_ext_decode_snapshot(sc3k_sim_ext_t *ext, const uint8_t *data, size_t len, uint16_t map_size);
void sc3k_sim_ext_init(sc3k_sim_ext_t *ext, uint32_t seed, uint32_t start_year);
void sc3k_sim_ext_capture_custom_blds(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, const sc3k_assets_t *assets);
void sc3k_sim_ext_remap_custom_blds(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, const sc3k_assets_t *assets);
bool sc3k_sim_ext_apply_net_act(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                const sc3k_assets_t *assets, const sc3k_net_sim_ext_act_t *act);
bool sc3k_ui_push_mp_ext(sc3k_ui_state_t *ui, const sc3k_net_sim_ext_act_t *act);
void sc3k_sim_ext_reset(sc3k_sim_ext_t *ext, uint32_t seed, uint32_t start_year);
bool sc3k_sim_ext_is_historical(const sc3k_sim_ext_t *ext, uint16_t x, uint16_t y);
bool sc3k_sim_ext_toggle_historical(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y);
bool sc3k_sim_ext_set_signpost(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y, const char *text);
bool sc3k_sim_ext_remove_signpost(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y);
void sc3k_sim_ext_setup_scenario(sc3k_sim_ext_t *ext, const char *path_or_name, uint16_t cur_month);
void sc3k_sim_ext_setup_scenario_assets(sc3k_sim_ext_t *ext, const char *path_or_name, uint16_t cur_month, const sc3k_assets_t *assets);
void sc3k_sim_ext_start_scenario_events(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta);
bool sc3k_sim_ext_resolve_petition(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, bool approve);
void sc3k_sim_ext_update_tutorial(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city);
void sc3k_sim_ext_step_tick(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const sc3k_city_info_t *info, const sc3k_assets_t *assets, uint8_t tileset);
bool sc3k_sim_ext_trigger_disaster(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, sc3k_disaster_kind_t kind, uint16_t x, uint16_t y);
bool sc3k_sim_ext_place_dispatch(sc3k_sim_ext_t *ext, uint8_t kind, uint16_t x, uint16_t y);
void sc3k_sim_ext_clear_dispatches(sc3k_sim_ext_t *ext);
void sc3k_sim_ext_toggle_ordinance(sc3k_sim_ext_t *ext, unsigned idx);
bool sc3k_sim_ext_take_loan(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, int32_t amount);
bool sc3k_sim_ext_repay_loan(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, size_t idx);
void sc3k_sim_ext_set_neighbor_deal(sc3k_sim_ext_t *ext, unsigned resource, uint8_t mode);
void sc3k_sim_ext_set_dept_funding(sc3k_sim_ext_t *ext, unsigned dept, uint8_t pct);
uint32_t sc3k_sim_ext_consolidate_multitile(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const sc3k_assets_t *assets, uint8_t tileset);
const sc3k_ordinance_def_t *sc3k_sim_ext_get_ordinance_def(unsigned idx);
bool sc3k_sim_ext_get_reward_info(const sc3k_sim_ext_t *ext, unsigned idx, sc3k_reward_info_t *out);
void sc3k_sim_ext_update_advisors(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta, const sc3k_city_info_t *info);
int64_t sc3k_sim_ext_ordinance_monthly_net(const sc3k_sim_ext_t *ext, int64_t pop);
uint8_t sc3k_sim_ext_fire_hazard_at(const sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, unsigned x, unsigned z);
int8_t sc3k_sim_ext_aura_at(const sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, unsigned x, unsigned z);
