#define _POSIX_C_SOURCE 200809L
#include "sc3k_bridge.h"
#include "sc3k_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void)
{
    return "use_sigaltstack=0:detect_leaks=1";
}
#endif

extern void adainit(void);
extern void adafinal(void);

static sc3k_city_state_t state_a, state_b;
static sc3k_world_meta_t world_meta;
static sc3k_world_meta_t render_meta;
static sc3k_world_meta_t net_ui_meta;

enum { BACKLOG_CMD = 1, BACKLOG_TRANSIT, BACKLOG_TRADE };

typedef struct {
    uint8_t kind;
    uint8_t slot;
    bool track_trade;
    union {
        sc3k_tool_command_t cmd;
        sc3k_transit_line_t transit;
        sc3k_trade_contract_t trade;
    };
} net_backlog_item_t;

typedef struct {
    net_backlog_item_t *data;
    size_t head, count, cap;
} net_backlog_t;

typedef struct {
    uint16_t contract_id;
    uint64_t pending_seq;
    uint64_t edit_order;
    uint32_t backlog_count;
    sc3k_trade_contract_t deal;
} pending_trade_t;

static pending_trade_t *pending_trade_find(pending_trade_t trades[SC3K_MAX_CONTRACTS],
                                           uint16_t contract_id, bool create)
{
    if (!contract_id)
        return NULL;
    pending_trade_t *free_slot = NULL;
    for (size_t i = 0; i < SC3K_MAX_CONTRACTS; ++i) {
        if (trades[i].contract_id == contract_id)
            return &trades[i];
        if (!trades[i].contract_id && !free_slot)
            free_slot = &trades[i];
    }
    return create ? free_slot : NULL;
}

static bool net_backlog_push(net_backlog_t *q, const net_backlog_item_t *item)
{
    enum { NET_BACKLOG_MAX = 4096 };
    if (q->count >= NET_BACKLOG_MAX)
        return false;
    if (q->count == q->cap) {
        size_t next_cap = q->cap ? q->cap * 2 : 64;
        if (next_cap > NET_BACKLOG_MAX)
            next_cap = NET_BACKLOG_MAX;
        if (next_cap < q->cap || next_cap > SIZE_MAX / sizeof(*q->data))
            return false;
        net_backlog_item_t *next = malloc(next_cap * sizeof(*next));
        if (!next)
            return false;
        for (size_t i = 0; i < q->count; ++i)
            next[i] = q->data[(q->head + i) % q->cap];
        free(q->data);
        q->data = next;
        q->head = 0;
        q->cap = next_cap;
    }
    q->data[(q->head + q->count) % q->cap] = *item;
    ++q->count;
    return true;
}

static void net_backlog_drain(net_backlog_t *q, sc3k_net_ctx_t *net,
                              uint64_t pending_transit_seq[SC3K_MAX_TRANSIT_LINES],
                              uint32_t backlog_transit_count[SC3K_MAX_TRANSIT_LINES],
                              pending_trade_t pending_trades[SC3K_MAX_CONTRACTS])
{
    while (q->count > 0) {
        const net_backlog_item_t *it = &q->data[q->head];
        bool ok = false;
        if (it->kind == BACKLOG_CMD)
            ok = sc3k_net_queue_command(net, &it->cmd);
        else if (it->kind == BACKLOG_TRANSIT)
            ok = sc3k_net_queue_transit(net, it->slot, &it->transit);
        else if (it->kind == BACKLOG_TRADE)
            ok = sc3k_net_queue_trade(net, &it->trade);
        if (!ok)
            break;
        if (it->kind == BACKLOG_TRANSIT && it->slot < SC3K_MAX_TRANSIT_LINES) {
            if (backlog_transit_count[it->slot] > 0)
                --backlog_transit_count[it->slot];
            if (backlog_transit_count[it->slot] == 0)
                pending_transit_seq[it->slot] = sc3k_net_queued_seq(net);
        } else if (it->kind == BACKLOG_TRADE && it->track_trade) {
            pending_trade_t *pt = pending_trade_find(pending_trades, it->trade.contract_id, false);
            if (pt) {
                if (pt->backlog_count > 0)
                    --pt->backlog_count;
                if (pt->backlog_count == 0)
                    pt->pending_seq = sc3k_net_queued_seq(net);
            }
        }
        q->head = (q->head + 1) % q->cap;
        --q->count;
    }
    if (!q->count)
        q->head = 0;
}

static bool net_has_pending_edits(const net_backlog_t *backlog, const sc3k_net_ctx_t *net)
{
    return backlog->count > 0 || sc3k_net_committed_seq(net) < sc3k_net_queued_seq(net);
}

static void report_rejected_net_edits(const sc3k_net_ctx_t *net, uint64_t *last_rejected)
{
    if (!net || !last_rejected)
        return;
    uint64_t cur = sc3k_net_rejected_count(net);
    if (cur > *last_rejected) {
        fprintf(stderr, "Warning: %" PRIu64 " multiplayer edit(s) rejected and not applied\n",
                cur - *last_rejected);
        *last_rejected = cur;
    }
}

static void sync_city_render_cache(sc3k_render_ctx_t *render, const sc3k_world_meta_t *meta,
                                   const sc3k_city_state_t *front, const sc3k_city_state_t *back,
                                   uint8_t last_cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS]);

static bool flush_pending_net_edits(sc3k_net_ctx_t *net, const char *connect_spec,
                                    net_backlog_t *net_backlog, sc3k_render_ctx_t *render,
                                    sc3k_city_state_t **front, sc3k_city_state_t **back,
                                    sc3k_world_meta_t *committed_meta,
                                    uint8_t last_cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS],
                                    uint64_t pending_transit_seq[SC3K_MAX_TRANSIT_LINES],
                                    uint32_t backlog_transit_count[SC3K_MAX_TRANSIT_LINES],
                                    pending_trade_t pending_trades[SC3K_MAX_CONTRACTS],
                                    uint64_t *last_rejected_count)
{
    report_rejected_net_edits(net, last_rejected_count);
    if (!net || !net_has_pending_edits(net_backlog, net))
        return false;
    if (connect_spec) {
        sc3k_net_stats_t stats;
        sc3k_net_get_stats(net, &stats);
        if (!stats.connected) {
            fprintf(stderr, "Warning: exiting while disconnected with uncommitted multiplayer edits\n");
            return false;
        }
    }
    uint64_t flush_start = sc3k_monotonic_ns();
    const uint64_t flush_budget_ns = UINT64_C(2000000000);
    const struct timespec pause = { .tv_nsec = 1000000 };
    bool stepped = false;
    bool disconnected = false;
    while (net_has_pending_edits(net_backlog, net)) {
        net_backlog_drain(net_backlog, net, pending_transit_seq, backlog_transit_count, pending_trades);
        if (sc3k_net_step_buffers(net, front, back, committed_meta)) {
            stepped = true;
            sync_city_render_cache(render, committed_meta, *front, *back, last_cadastral_status);
            net_backlog_drain(net_backlog, net, pending_transit_seq, backlog_transit_count, pending_trades);
        }
        report_rejected_net_edits(net, last_rejected_count);
        if (!net_has_pending_edits(net_backlog, net))
            break;
        if (connect_spec) {
            sc3k_net_stats_t stats;
            sc3k_net_get_stats(net, &stats);
            if (!stats.connected) {
                disconnected = true;
                break;
            }
        }
        uint64_t flush_now = sc3k_monotonic_ns();
        if (!flush_start || !flush_now || flush_now - flush_start >= flush_budget_ns)
            break;
        (void)nanosleep(&pause, NULL);
    }
    report_rejected_net_edits(net, last_rejected_count);
    if (net_has_pending_edits(net_backlog, net)) {
        if (disconnected)
            fprintf(stderr, "Warning: exiting while disconnected with uncommitted multiplayer edits\n");
        else
            fprintf(stderr, "Warning: exiting with uncommitted multiplayer edits after flush timeout\n");
    }
    return stepped;
}

static void sync_net_ui_contracts(sc3k_world_meta_t *ui_meta,
                                  const sc3k_world_meta_t *committed_meta,
                                  uint64_t committed_seq,
                                  pending_trade_t pending_trades[SC3K_MAX_CONTRACTS])
{
    memcpy(ui_meta->contracts, committed_meta->contracts, sizeof(ui_meta->contracts));
    bool handled[SC3K_MAX_CONTRACTS] = {false};
    size_t unmatched[SC3K_MAX_CONTRACTS];
    size_t unmatched_count = 0;
    for (size_t k = 0; k < SC3K_MAX_CONTRACTS; ++k) {
        if (!pending_trades[k].contract_id)
            continue;
        if (pending_trades[k].backlog_count == 0 && committed_seq >= pending_trades[k].pending_seq) {
            pending_trades[k] = (pending_trade_t){0};
            continue;
        }
        if (pending_trades[k].deal.max_units_per_month == 0) {
            for (size_t j = 0; j < SC3K_MAX_CONTRACTS; ++j)
                if (ui_meta->contracts[j].contract_id == pending_trades[k].contract_id)
                    ui_meta->contracts[j] = (sc3k_trade_contract_t){0};
        }
    }
    for (size_t k = 0; k < SC3K_MAX_CONTRACTS; ++k) {
        if (!pending_trades[k].contract_id || !pending_trades[k].deal.max_units_per_month)
            continue;
        for (size_t j = 0; j < SC3K_MAX_CONTRACTS; ++j) {
            if (ui_meta->contracts[j].contract_id == pending_trades[k].contract_id) {
                ui_meta->contracts[j] = pending_trades[k].deal;
                handled[k] = true;
            }
        }
    }
    for (size_t k = 0; k < SC3K_MAX_CONTRACTS; ++k) {
        if (!pending_trades[k].contract_id || !pending_trades[k].deal.max_units_per_month || handled[k])
            continue;
        size_t pos = unmatched_count++;
        while (pos > 0 && pending_trades[unmatched[pos - 1]].edit_order > pending_trades[k].edit_order) {
            unmatched[pos] = unmatched[pos - 1];
            --pos;
        }
        unmatched[pos] = k;
    }
    for (size_t i = 0; i < unmatched_count; ++i) {
        for (size_t j = 0; j < SC3K_MAX_CONTRACTS; ++j) {
            if (!ui_meta->contracts[j].contract_id) {
                ui_meta->contracts[j] = pending_trades[unmatched[i]].deal;
                break;
            }
        }
    }
}

static void sync_net_ui_meta(sc3k_world_meta_t *ui_meta,
                             const sc3k_world_meta_t *committed_meta,
                             uint64_t committed_seq,
                             uint64_t pending_transit_seq[SC3K_MAX_TRANSIT_LINES],
                             pending_trade_t pending_trades[SC3K_MAX_CONTRACTS])
{
    sc3k_transit_line_t saved_transit[SC3K_MAX_TRANSIT_LINES];
    memcpy(saved_transit, ui_meta->transit_lines, sizeof(saved_transit));
    *ui_meta = *committed_meta;
    for (size_t k = 0; k < SC3K_MAX_TRANSIT_LINES; ++k) {
        if (!pending_transit_seq[k])
            continue;
        if (committed_seq >= pending_transit_seq[k])
            pending_transit_seq[k] = 0;
        else
            ui_meta->transit_lines[k] = saved_transit[k];
    }
    sync_net_ui_contracts(ui_meta, committed_meta, committed_seq, pending_trades);
}

static bool cursor_equal(const sc3k_remote_cursor_t *a, const sc3k_remote_cursor_t *b)
{
    return a->cursor_tile_x == b->cursor_tile_x &&
           a->cursor_tile_y == b->cursor_tile_y &&
           a->preview_end_x == b->preview_end_x &&
           a->preview_end_y == b->preview_end_y &&
           a->active_tool_subtype == b->active_tool_subtype &&
           a->player_slot == b->player_slot &&
           a->is_dragging_preview == b->is_dragging_preview;
}

static void sync_city_render_cache(
    sc3k_render_ctx_t *render, const sc3k_world_meta_t *meta,
    const sc3k_city_state_t *front, const sc3k_city_state_t *back,
    uint8_t last_cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS])
{
    if (memcmp(last_cadastral_status, front->cadastral_status,
               sizeof(front->cadastral_status)) != 0) {
        memcpy(last_cadastral_status, front->cadastral_status,
               sizeof(front->cadastral_status));
        sc3k_render_invalidate_all(render);
        return;
    }

    uint64_t dirty_bits[4];
    for (size_t i = 0; i < 4; ++i)
        dirty_bits[i] = front->chunk_dirty_bits[i] | back->chunk_dirty_bits[i];

    int n = meta->active_map_size;
    if (n <= 0) return;
    if (n > SC3K_MAX_SIZE) n = SC3K_MAX_SIZE;
    int chunks = (n + SC3K_CHUNK_SIZE - 1) / SC3K_CHUNK_SIZE;
    if (chunks > SC3K_GRID_CHUNKS) chunks = SC3K_GRID_CHUNKS;

    bool water_changed = false;
    for (int cy = 0; cy < chunks; ++cy) {
        for (int cx = 0; cx < chunks; ++cx) {
            int x0 = cx * SC3K_CHUNK_SIZE, y0 = cy * SC3K_CHUNK_SIZE;
            int y1 = y0 + SC3K_CHUNK_SIZE;
            if (y1 > n) y1 = n;
            int w_tiles = x0 + SC3K_CHUNK_SIZE <= n ? SC3K_CHUNK_SIZE : n - x0;
            int idx = cy * SC3K_GRID_CHUNKS + cx;
            uint64_t bit = UINT64_C(1) << (idx & 63);
            bool dirty = (dirty_bits[idx >> 6] & bit) != 0;
            for (int y = y0; y < y1 && (!dirty || !water_changed); ++y) {
                if (memcmp(&front->terrain_height[y][x0], &back->terrain_height[y][x0],
                           (size_t)w_tiles * sizeof(front->terrain_height[y][x0])) != 0) {
                    dirty = true;
                    water_changed = true;
                    break;
                }
                if (memcmp(&front->utility_mask[y][x0], &back->utility_mask[y][x0],
                           (size_t)w_tiles * sizeof(front->utility_mask[y][x0])) != 0) {
                    dirty = true;
                    if (!water_changed) {
                        for (int dx = 0; dx < w_tiles; ++dx) {
                            if (((front->utility_mask[y][x0 + dx] ^
                                  back->utility_mask[y][x0 + dx]) &
                                 SC3K_UTILITY_WATER_TILE) != 0) {
                                water_changed = true;
                                break;
                            }
                        }
                    }
                }
                if (!dirty &&
                    (memcmp(&front->building_id[y][x0], &back->building_id[y][x0],
                            (size_t)w_tiles * sizeof(uint16_t)) != 0 ||
                     memcmp(&front->road_flags[y][x0], &back->road_flags[y][x0],
                            (size_t)w_tiles) != 0 ||
                     memcmp(&front->zone_type[y][x0], &back->zone_type[y][x0],
                            (size_t)w_tiles) != 0))
                    dirty = true;
            }
            if (dirty) dirty_bits[idx >> 6] |= bit;
        }
    }
    if ((dirty_bits[0] | dirty_bits[1] | dirty_bits[2] | dirty_bits[3]) != 0)
        sc3k_render_invalidate_chunks(render, dirty_bits, n, water_changed);
}

typedef struct {
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    const sc3k_city_state_t *prev;
    sc3k_city_state_t *next;
    sc3k_world_meta_t meta;
    bool started, busy;
    bool pending, stop;
} sim_pipe_t;

static void *pipe_worker(void *arg)
{
    sim_pipe_t *pipe = arg;
    pthread_mutex_lock(&pipe->mutex);
    for (;;) {
        while (!pipe->pending && !pipe->stop)
            pthread_cond_wait(&pipe->cond, &pipe->mutex);
        if (pipe->stop) break;

        const sc3k_city_state_t *prev = pipe->prev;
        sc3k_city_state_t *next = pipe->next;
        pthread_mutex_unlock(&pipe->mutex);
        sc3k_sim_step_tick(prev, next, &pipe->meta);
        pthread_mutex_lock(&pipe->mutex);
        pipe->pending = false;
        pthread_cond_signal(&pipe->cond);
    }
    pthread_mutex_unlock(&pipe->mutex);
    return NULL;
}

static bool pipe_start(sim_pipe_t *pipe)
{
    if (pthread_mutex_init(&pipe->mutex, NULL) != 0) return false;
    if (pthread_cond_init(&pipe->cond, NULL) != 0) {
        pthread_mutex_destroy(&pipe->mutex);
        return false;
    }
    if (pthread_create(&pipe->thread, NULL, pipe_worker, pipe) != 0) {
        pthread_cond_destroy(&pipe->cond);
        pthread_mutex_destroy(&pipe->mutex);
        return false;
    }
    pipe->started = true;
    return true;
}

static void pipe_launch(sim_pipe_t *pipe, const sc3k_city_state_t *prev,
                        sc3k_city_state_t *next, const sc3k_world_meta_t *meta)
{
    pthread_mutex_lock(&pipe->mutex);
    pipe->prev = prev;
    pipe->next = next;
    pipe->meta = *meta;
    pipe->busy = true;
    pipe->pending = true;
    pthread_cond_signal(&pipe->cond);
    pthread_mutex_unlock(&pipe->mutex);
}

static void pipe_wait(sim_pipe_t *pipe)
{
    pthread_mutex_lock(&pipe->mutex);
    while (pipe->pending)
        pthread_cond_wait(&pipe->cond, &pipe->mutex);
    pthread_mutex_unlock(&pipe->mutex);
    pipe->busy = false;
}

static bool pipe_try_finish(sim_pipe_t *pipe)
{
    if (!pipe->busy) return false;
    pthread_mutex_lock(&pipe->mutex);
    bool done = !pipe->pending;
    if (done) pipe->busy = false;
    pthread_mutex_unlock(&pipe->mutex);
    return done;
}

static void finish_sim_step(const sim_pipe_t *pipe, sc3k_city_state_t **front,
                            sc3k_city_state_t **back, sc3k_world_meta_t *frame_meta,
                            sc3k_render_ctx_t *render,
                            uint8_t last_cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS],
                            bool headless, sc3k_platform_t *plat,
                            sc3k_ui_state_t *ui, sc3k_input_state_t *input)
{
    sc3k_city_state_t *prev = *front;
    *front = *back;
    *back = prev;
    world_meta = pipe->meta;
    sync_city_render_cache(render, &world_meta, *front, *back, last_cadastral_status);
    *frame_meta = world_meta;
    if (!headless) {
        input->map_size = world_meta.active_map_size;
        sc3k_platform_refresh_cursor(plat, ui, input, render, *front);
    }
}

static void pipe_shutdown(sim_pipe_t *pipe)
{
    if (!pipe->started) return;
    if (pipe->busy) pipe_wait(pipe);
    pthread_mutex_lock(&pipe->mutex);
    pipe->stop = true;
    pthread_cond_signal(&pipe->cond);
    pthread_mutex_unlock(&pipe->mutex);
    pthread_join(pipe->thread, NULL);
    pthread_cond_destroy(&pipe->cond);
    pthread_mutex_destroy(&pipe->mutex);
}

static bool number(const char *s, int min, int max, int *out)
{
    char *end;
    long value;
    errno = 0;
    value = strtol(s, &end, 10);
    if (errno || end == s || *end || value < min || value > max)
        return false;
    *out = (int)value;
    return true;
}

static bool nonuniform(const uint32_t *pixels, int width, int height)
{
    size_t count = (size_t)width * (size_t)height;
    for (size_t i = 1; i < count; ++i)
        if (pixels[i] != pixels[0]) return true;
    return false;
}

static bool screenshot(const char *prefix, const char *suffix,
                       const uint32_t *pixels, int width, int height)
{
    size_t length = strlen(prefix) + strlen(suffix) + 1;
    char *path = malloc(length);
    bool ok;
    if (!path) return false;
    (void)snprintf(path, length, "%s%s", prefix, suffix);
    ok = sc3k_save_bmp_rgba(path, pixels, width, height, width);
    if (!ok) fprintf(stderr, "Could not save screenshot: %s\n", path);
    free(path);
    return ok;
}

static void setup_m6_megacity(sc3k_city_state_t *a, sc3k_city_state_t *b,
                              sc3k_world_meta_t *meta)
{
    sc3k_sim_init(a, meta, UINT64_C(0x5C35000600041024), SC3K_RULESET_HYBRID_SC3500);
    meta->active_map_size = 1024;
    meta->active_player_count = 4;
    for (int i = 0; i < 4; ++i) {
        meta->players[i].treasury_simoleons = 50000000;
        meta->players[i].active_flag = 1;
    }
    for (int cy = 0; cy < 16; ++cy) for (int cx = 0; cx < 16; ++cx) {
        a->cadastral_status[cy][cx] = SC3K_CHUNK_OWNED_ACTIVE;
        a->cadastral_owner[cy][cx] = (uint8_t)((cy / 8) * 2 + cx / 8);
    }
    for (int y = 0; y < 1024; ++y) for (int x = 0; x < 1024; ++x) {
        uint8_t mayor = (uint8_t)((y / 512) * 2 + x / 512);
        a->district_id[y][x] = (uint8_t)(mayor + 1);
        if (x % 16 == 0 || y % 8 == 2) {
            a->road_flags[y][x] = (uint8_t)(x % 16 == 0 || y % 16 == 2 ? 2 : 1);
        } else {
            uint8_t zone = (uint8_t)((x / 8 + y / 8) % 3 + 1);
            a->zone_type[y][x] = zone;
            a->building_id[y][x] = (uint16_t)(0x1000 + zone);
        }
        if (x % 512 == 1 && y % 512 == 1) a->building_id[y][x] = 0x3001;
        if (x % 512 == 2 && y % 512 == 1) a->building_id[y][x] = 0x3002;
    }
    sc3k_transit_line_t line = {
        .stop_x = {256, 768}, .stop_y = {256, 256}, .stop_count = 2,
        .headway_budget_pct = 100, .line_color_rgba = 0xff4488ffu
    };
    (void)sc3k_transit_upsert_line(meta, 0, &line);
    line.stop_x[0] = 256; line.stop_x[1] = 768;
    line.stop_y[0] = 768; line.stop_y[1] = 768;
    line.owner_player = 2; line.line_color_rgba = 0xff44cc66u;
    (void)sc3k_transit_upsert_line(meta, 1, &line);
    memcpy(b, a, sizeof(*b));
    sc3k_sim_step_tick(a, b, meta);
    sc3k_sim_step_tick(b, a, meta);
}

int main(int argc, char **argv)
{
    const char *data_dir = "/srv/storage/games/simcity-3000-unlimited";
    const char *city_path = NULL, *prefix = NULL, *music_path = NULL;
    const char *connect_spec = NULL;
    char connect_ip[64];
    char *resolved_path = NULL;
    bool headless = false, gate = false, bench = false, interactive_flags = false;
    bool bench_m6 = false, hud = false, player_slot_set = false;
    bool start_paused = false, start_paused_set = false;
    bool wait_peers_set = false;
    bool sim_ticks_set = false;
    int zoom = 2, rot = 0, frames = 0, width = 1280, height = 800;
    int vsync_mode = 1;
    int workers = 0, sim_ticks = 0, host_port = 0, connect_port = 0, player_slot_arg = 1;
    int wait_peers = 0;
    sc3k_split_layout_t split = SC3K_SPLIT_NONE;
    sc3k_assets_t *assets = NULL;
    sc3k_platform_t *plat = NULL;
    sc3k_render_ctx_t *render = NULL;
    sc3k_net_ctx_t *net = NULL;
    sim_pipe_t pipe = {0};
    net_backlog_t net_backlog = {0};
    sc3k_xa_stream_t *music = NULL;
    sc3k_audio_mixer_t mixer;
    enum { MUSIC_RATE = 22050 }; /* SDL audio input rate */
    sc3k_ui_state_t ui = {0};
    sc3k_city_info_t city_info = {0};
    uint32_t *pixels;
    int fb_width, fb_height, result = 1;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--headless")) { headless = true; interactive_flags = true; }
        else if (!strcmp(arg, "--gate-m1")) { gate = true; interactive_flags = true; }
        else if (!strcmp(arg, "--bench-m1")) { bench = true; interactive_flags = true; }
        else if (!strcmp(arg, "--bench-m6")) { bench_m6 = true; interactive_flags = true; }
        else if (!strcmp(arg, "--hud")) { hud = true; interactive_flags = true; }
        else if (!strcmp(arg, "--paused")) { start_paused = true; start_paused_set = true; interactive_flags = true; }
        else if (!strcmp(arg, "--unpaused")) { start_paused = false; start_paused_set = true; interactive_flags = true; }
        else if (!strcmp(arg, "--data-dir") || !strcmp(arg, "--load-city") ||
                 !strcmp(arg, "--music") ||
                 !strcmp(arg, "--screenshot") || !strcmp(arg, "--zoom") ||
                 !strcmp(arg, "--rot") || !strcmp(arg, "--split") ||
                 !strcmp(arg, "--frames") || !strcmp(arg, "--vsync") || !strcmp(arg, "--width") ||
                 !strcmp(arg, "--height") || !strcmp(arg, "--workers") ||
                 !strcmp(arg, "--sim-ticks") || !strcmp(arg, "--host") ||
                 !strcmp(arg, "--connect") || !strcmp(arg, "--player-slot") ||
                 !strcmp(arg, "--wait-peers")) {
            if (++i == argc) { fprintf(stderr, "Missing value for %s\n", arg); return 1; }
            const char *value = argv[i];
            if (!strcmp(arg, "--data-dir")) data_dir = value;
            else if (!strcmp(arg, "--load-city")) city_path = value;
            else if (!strcmp(arg, "--music")) { music_path = value; interactive_flags = true; }
            else if (!strcmp(arg, "--screenshot")) { prefix = value; interactive_flags = true; }
            else if (!strcmp(arg, "--zoom")) { if (!number(value, 0, 4, &zoom)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--rot")) { if (!number(value, 0, 3, &rot)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--frames")) { if (!number(value, 1, INT_MAX, &frames)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--vsync")) { if (!number(value, 0, 1, &vsync_mode)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--width")) { if (!number(value, 1, INT_MAX, &width)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--height")) { if (!number(value, 1, INT_MAX, &height)) goto invalid; interactive_flags = true; }
            else if (!strcmp(arg, "--workers")) {
                if (!number(value, 0, 16, &workers)) goto invalid;
            } else if (!strcmp(arg, "--sim-ticks")) {
                if (!number(value, 0, 100000, &sim_ticks)) goto invalid;
                sim_ticks_set = true;
                interactive_flags = true;
            } else if (!strcmp(arg, "--host")) {
                if (!number(value, 1, 65535, &host_port)) goto invalid;
                interactive_flags = true;
            } else if (!strcmp(arg, "--connect")) {
                const char *colon = strrchr(value, ':');
                if (!colon || colon == value || (size_t)(colon - value) >= sizeof(connect_ip) ||
                    !number(colon + 1, 1, 65535, &connect_port)) goto invalid;
                size_t length = (size_t)(colon - value);
                memcpy(connect_ip, value, length);
                connect_ip[length] = '\0';
                connect_spec = value;
                interactive_flags = true;
            } else if (!strcmp(arg, "--wait-peers")) {
                if (!number(value, 0, SC3K_MAX_PLAYERS - 1, &wait_peers)) goto invalid;
                wait_peers_set = true;
                interactive_flags = true;
            } else if (!strcmp(arg, "--player-slot")) {
                if (!number(value, 1, SC3K_MAX_PLAYERS - 1, &player_slot_arg)) goto invalid;
                player_slot_set = true;
                interactive_flags = true;
            } else {
                if (!strcmp(value, "none")) split = SC3K_SPLIT_NONE;
                else if (!strcmp(value, "v")) split = SC3K_SPLIT_VERTICAL;
                else if (!strcmp(value, "h")) split = SC3K_SPLIT_HORIZONTAL;
                else goto invalid;
                interactive_flags = true;
            }
            continue;
invalid:
            fprintf(stderr, "Invalid value for %s: %s\n", arg, value);
            return 1;
        } else { fprintf(stderr, "Unknown option: %s\n", arg); return 1; }
    }
    if ((gate ? 1 : 0) + (bench ? 1 : 0) + (bench_m6 ? 1 : 0) > 1) {
        fprintf(stderr, "Choose only one gate or benchmark mode\n"); return 1;
    }
    if (host_port && connect_spec) {
        fprintf(stderr, "Choose either --host or --connect\n"); return 1;
    }
    if (wait_peers_set && !host_port) {
        fprintf(stderr, "--wait-peers requires --host\n"); return 1;
    }
    if (player_slot_set && !connect_spec) {
        fprintf(stderr, "--player-slot requires --connect\n"); return 1;
    }
    if (start_paused_set && (connect_spec || headless || gate || bench || bench_m6)) {
        fprintf(stderr, "--paused and --unpaused can only be used in interactive single-player or --host mode\n");
        return 1;
    }
    if ((host_port || connect_spec || player_slot_set || wait_peers_set) && (headless || gate || bench || bench_m6)) {
        fprintf(stderr, "Networking options cannot be used with --headless or a gate or benchmark\n"); return 1;
    }
    if (sim_ticks_set && (!headless || gate || bench || bench_m6)) {
        fprintf(stderr, "--sim-ticks can only be used with --headless\n");
        return 1;
    }
    if (bench_m6 && city_path) {
        fprintf(stderr, "--bench-m6 cannot be used with --load-city\n");
        return 1;
    }

    adainit();
    sc3k_parallel_set_workers(workers ? workers : sc3k_parallel_recommended_workers());
    sc3k_sim_init(&state_a, &world_meta, 0, SC3K_RULESET_CLASSIC_3000);
    sc3k_sim_init(&state_b, &world_meta, 0, SC3K_RULESET_CLASSIC_3000);
    bool no_display_smoke = !interactive_flags && !city_path &&
                            !getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY");
    if (no_display_smoke || (headless && !sim_ticks_set) || gate || bench || bench_m6)
        sc3k_sim_step_tick(&state_a, &state_b, &world_meta);
    if (no_display_smoke) {
        result = 0;
        goto cleanup;
    }
    if (music_path) {
        uint32_t rate;
        music = sc3k_xa_stream_open_file(music_path, true);
        if (!music) { fprintf(stderr, "Could not open XA music: %s\n", music_path); goto cleanup; }
        sc3k_xa_stream_info(music, &rate, NULL, NULL);
        if (rate != MUSIC_RATE) {
            fprintf(stderr, "XA music must use %d Hz: %s\n", MUSIC_RATE, music_path);
            goto cleanup;
        }
        sc3k_audio_mixer_init(&mixer);
        sc3k_audio_mixer_set_music(&mixer, music, 1.0f);
    }
    if (city_path && city_path[0] != '/' && access(city_path, F_OK) != 0) {
        size_t length = strlen(data_dir) + strlen(city_path) + 2;
        resolved_path = malloc(length);
        if (!resolved_path) { fprintf(stderr, "Out of memory\n"); goto cleanup; }
        (void)snprintf(resolved_path, length, "%s/%s", data_dir, city_path);
        city_path = resolved_path;
    }
    assets = sc3k_assets_open(data_dir);
    if (!assets) { fprintf(stderr, "Could not open assets in %s\n", data_dir); goto cleanup; }
    if ((gate || bench) && !city_path) { fprintf(stderr, "A city is required for M1 gate and benchmark\n"); goto cleanup; }
    if (city_path && !sc3k_load_sc3_city_info(city_path, &state_a, &world_meta, &city_info)) {
        fprintf(stderr, "Could not load city: %s\n", city_path);
        goto cleanup;
    }
    if (bench_m6) setup_m6_megacity(&state_a, &state_b, &world_meta);
    if (bench || bench_m6) { width = 1280; height = 800; }
    char title[160] = "SimCity 3000";
    if (city_info.valid && city_info.city_name[0])
        (void)snprintf(title, sizeof(title), "SimCity 3000 - %s", city_info.city_name);
    plat = sc3k_platform_create(title, width, height, headless || gate || bench || bench_m6);
    if (!plat) { fprintf(stderr, "Could not create platform\n"); goto cleanup; }
    if (!headless) (void)sc3k_platform_set_vsync(plat, vsync_mode);
    pixels = sc3k_platform_framebuffer(plat, &fb_width, &fb_height);
    render = sc3k_render_create(assets, pixels, fb_width, fb_height);
    ui.assets = assets;
    if (!render) { fprintf(stderr, "Could not create renderer\n"); goto cleanup; }
    ui.city_info = city_info;
    ui.display_population = city_info.population;
    ui.display_population_valid = false;
    ui.world_meta = &world_meta;
    ui.ui_scale = sc3k_platform_display_scale(plat);
    ui.split_layout = split;
    ui.viewports[0].cam_x = world_meta.active_map_size * 0.5f;
    ui.viewports[0].cam_z = world_meta.active_map_size * 0.5f;
    ui.viewports[0].zoom = (uint8_t)zoom;
    ui.viewports[0].rot = (uint8_t)rot;
    ui.viewports[1] = ui.viewports[0];

    if (!gate && !bench && !bench_m6) {
        sc3k_viewport_cam_t saved_vp0 = ui.viewports[0];
        sc3k_split_layout_t saved_split = ui.split_layout;
        sc3k_ui_init_state(&ui, &world_meta, fb_width, fb_height, ui.ui_scale);
        sc3k_ui_update_ticker(&ui, &state_a, &world_meta, 0);
        ui.split_layout = saved_split;
        ui.viewports[0] = saved_vp0;
        ui.viewports[1] = saved_vp0;
    }

    if (gate) {
        ui.split_layout = SC3K_SPLIT_NONE;
        for (int z = 0; z < 5; ++z) for (int r = 0; r < 4; ++r) {
            const char *suffix = NULL;
            ui.viewports[0].zoom = (uint8_t)z;
            ui.viewports[0].rot = (uint8_t)r;
            if (!sc3k_render_frame(render, &state_a, &ui) || !nonuniform(pixels, fb_width, fb_height)) {
                fprintf(stderr, "Gate render failed at zoom %d rotation %d\n", z, r); goto cleanup;
            }
            if (z == 0 && r == 0) suffix = "_z0_r0.bmp";
            if (z == 2 && r == 1) suffix = "_z2_r1.bmp";
            if (z == 3 && r == 0) suffix = "_z3_r0.bmp";
            if (z == 4 && r == 2) suffix = "_z4_r2.bmp";
            if (prefix && suffix && !screenshot(prefix, suffix, pixels, fb_width, fb_height)) goto cleanup;
        }
        ui.viewports[0].overlay_mask = SC3K_OVERLAY_GRID | SC3K_OVERLAY_CONTOURS |
                                       SC3K_OVERLAY_BORDERS | SC3K_OVERLAY_ARROWS;
        ui.viewports[1] = ui.viewports[0];
        ui.split_layout = SC3K_SPLIT_VERTICAL;
        if (!sc3k_render_frame(render, &state_a, &ui) || !nonuniform(pixels, fb_width, fb_height)) {
            fprintf(stderr, "Gate overlay render failed\n"); goto cleanup;
        }
        if (prefix && !screenshot(prefix, "_split.bmp", pixels, fb_width, fb_height)) goto cleanup;
        puts("GATE M1 PASS: 20 views + overlays + splitscreen clean");
    } else if (bench) {
        enum { N_ITERS = 30 };
        uint64_t total_ns = 0;
        bool passed = true;
        ui.split_layout = SC3K_SPLIT_NONE;
        for (int z = 0; z < 5; ++z) for (int r = 0; r < 4; ++r) {
            ui.viewports[0].zoom = (uint8_t)z; ui.viewports[0].rot = (uint8_t)r;
            if (!sc3k_render_frame(render, &state_a, &ui)) { fprintf(stderr, "Benchmark warmup failed\n"); goto cleanup; }
        }
        for (int z = 0; z < 5; ++z) {
            uint64_t start = sc3k_monotonic_ns(), elapsed;
            for (int r = 0; r < 4; ++r) for (int i = 0; i < N_ITERS; ++i) {
                ui.viewports[0].zoom = (uint8_t)z; ui.viewports[0].rot = (uint8_t)r;
                ui.viewports[0].cam_x = world_meta.active_map_size * 0.5f + (i & 1 ? 0.25f : 0.0f);
                if (!sc3k_render_frame(render, &state_a, &ui)) { fprintf(stderr, "Benchmark render failed\n"); goto cleanup; }
            }
            uint64_t end = sc3k_monotonic_ns();
            if (!start || end <= start) { fprintf(stderr, "Benchmark clock failed\n"); goto cleanup; }
            elapsed = end - start; total_ns += elapsed;
            double fps = (4.0 * N_ITERS * 1e9) / (double)elapsed;
            printf("BENCH M1: zoom=%d fps=%.1f\n", z, fps);
            if (fps < 120.0) passed = false;
        }
        double fps = (20.0 * N_ITERS * 1e9) / (double)total_ns;
        printf("BENCH M1 TOTAL: %.1f FPS\n", fps);
        if (fps < 120.0) passed = false;
        if (!passed) { fprintf(stderr, "Benchmark did not meet 120 FPS target\n"); goto cleanup; }
    } else if (bench_m6) {
        const sc3k_split_layout_t layouts[] = {SC3K_SPLIT_VERTICAL, SC3K_SPLIT_HORIZONTAL};
        const char *labels[] = {"SPLIT_V", "SPLIT_H"};
        bool passed = true;
        sc3k_ui_init_state(&ui, &world_meta, fb_width, fb_height, ui.ui_scale);
        ui.mayor_colors[0] = 0xff4488ffu; ui.mayor_colors[1] = 0xff44cc66u;
        ui.mayor_colors[2] = 0xffffaa33u; ui.mayor_colors[3] = 0xffdd5577u;
        ui.remote_cursors[0] = (sc3k_remote_cursor_t){
            .player_slot = 1, .cursor_tile_x = 514, .cursor_tile_y = 766,
            .is_dragging_preview = 1, .preview_end_x = 520, .preview_end_y = 772,
            .active_tool_subtype = 1
        };
        ui.remote_cursors[1] = (sc3k_remote_cursor_t){
            .player_slot = 2, .cursor_tile_x = 256, .cursor_tile_y = 256
        };
        ui.remote_cursor_active[0] = true; ui.remote_cursor_active[1] = true;
        ui.viewports[0].cam_x = 512.0f; ui.viewports[0].cam_z = 256.0f;
        ui.viewports[0].zoom = 2; ui.viewports[0].rot = 0;
        ui.viewports[1].cam_x = 512.0f; ui.viewports[1].cam_z = 768.0f;
        ui.viewports[1].zoom = 3; ui.viewports[1].rot = 1;
        ui.viewports[0].overlay_mask = SC3K_OVERLAY_BORDERS | SC3K_OVERLAY_TRANSIT | SC3K_OVERLAY_DISTRICTS;
        ui.viewports[1].overlay_mask = ui.viewports[0].overlay_mask;
        for (int layout = 0; layout < 2; ++layout) {
            ui.split_layout = layouts[layout];
            for (int i = 0; i < 4; ++i) {
                if (!sc3k_render_frame(render, i & 1 ? &state_b : &state_a, &ui)) {
                    fprintf(stderr, "M6 benchmark warmup failed\n"); goto cleanup;
                }
            }
            uint64_t start = sc3k_monotonic_ns();
            ui.viewports[0].cam_x = 512.0f;
            if (!sc3k_render_frame(render, &state_a, &ui)) {
                fprintf(stderr, "M6 benchmark render failed\n"); goto cleanup;
            }
            uint64_t first_end = sc3k_monotonic_ns();
            if (!start || first_end <= start) { fprintf(stderr, "M6 benchmark clock failed\n"); goto cleanup; }
            if (!nonuniform(pixels, fb_width, fb_height)) {
                fprintf(stderr, "M6 benchmark frame is uniform\n"); goto cleanup;
            }
            uint64_t rest_start = sc3k_monotonic_ns();
            for (int i = 1; i < 120; ++i) {
                ui.viewports[0].cam_x = 512.0f + (i & 1 ? 0.25f : 0.0f);
                if (!sc3k_render_frame(render, i & 1 ? &state_b : &state_a, &ui)) {
                    fprintf(stderr, "M6 benchmark render failed\n"); goto cleanup;
                }
            }
            uint64_t end = sc3k_monotonic_ns();
            if (!rest_start || end <= rest_start) { fprintf(stderr, "M6 benchmark clock failed\n"); goto cleanup; }
            if (!nonuniform(pixels, fb_width, fb_height)) {
                fprintf(stderr, "M6 benchmark frame is uniform\n"); goto cleanup;
            }
            double fps = 120.0 * 1e9 / (double)((first_end - start) + (end - rest_start));
            printf("BENCH M6 %s: %.1f FPS\n", labels[layout], fps);
            if (fps <= 60.0) passed = false;
        }
        if (!passed) { fprintf(stderr, "M6 benchmark did not exceed 60 FPS\n"); goto cleanup; }
        puts("GATE M6 SPLITSCREEN PASS");
    } else {
        const uint64_t ns_per_second = UINT64_C(1000000000);
        uint64_t last_audio_ns = 0, audio_remainder = 0;
        uint64_t last_ticker_ns = 0, ticker_remainder_ns = 0;
        uint64_t next_tick_ns = 0;
        uint64_t pending_transit_seq[SC3K_MAX_TRANSIT_LINES] = {0};
        pending_trade_t pending_trades[SC3K_MAX_CONTRACTS] = {0};
        uint64_t next_trade_edit_order = 0;
        uint64_t last_rejected_count = 0;
        bool net_edit_failed = false;
        uint32_t backlog_transit_count[SC3K_MAX_TRANSIT_LINES] = {0};
        sc3k_city_state_t *front = &state_a;
        sc3k_city_state_t *back = &state_b;
        sc3k_input_state_t input;
        bool client_connected = false;
        uint8_t cursor_clear_retransmits = 0;
        sc3k_remote_cursor_t last_sent_cursor = {0};
        bool has_last_cursor = false;
        uint64_t last_cursor_ns = 0;
        uint8_t last_cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS];
        memcpy(last_cadastral_status, front->cadastral_status, sizeof(last_cadastral_status));
        if (!headless && !gate && !bench && !bench_m6) ui.show_debug_hud = true;
        if (hud) ui.show_debug_hud = true;

        if (headless) {
            if (sim_ticks_set) {
                for (int tick = 0; tick < sim_ticks; ++tick) {
                    sc3k_sim_step_tick(front, back, &world_meta);
                    sc3k_city_state_t *prev = front;
                    front = back;
                    back = prev;
                }
                size_t buildings = 0, rci = 0, tiles = 0;
                for (int y = 0; y < SC3K_MAX_SIZE; ++y) {
                    for (int x = 0; x < SC3K_MAX_SIZE; ++x) {
                        uint16_t id = front->building_id[y][x];
                        uint8_t z = front->zone_type[y][x];
                        tiles += (id != 0);
                        rci += (z >= 1u && z <= 3u && id >= 0x0010u);
                        bool is_powerline = z == 0u && ((id >= 0x000eu && id <= 0x001cu) || id == 0x005cu ||
                                            id == 0x2734u || id == 0x2735u || id == 0x2bfeu ||
                                            id == 0x2bffu || (id >= 0x3ebdu && id <= 0x3ec0u));
                        buildings += (id != 0 && front->road_flags[y][x] == 0 &&
                                      !(front->utility_mask[y][x] & SC3K_UTILITY_RAIL) && !is_powerline);
                    }
                }
                int64_t live_pop = sc3k_display_population(&city_info, front, &world_meta);
                int64_t ytd = sc3k_sim_get_classic_ytd_c(&world_meta);
                int demand_r = (int)world_meta.players[0].demand_res;
                int demand_c = (int)world_meta.players[0].demand_com;
                int demand_i = (int)world_meta.players[0].demand_ind;
                if (city_info.valid) {
                    char date_buf[32];
                    sc3k_format_calendar_date(city_info.year, city_info.day_of_year,
                                              world_meta.current_tick, date_buf, sizeof(date_buf));
                    printf("CITY_SIM: city=%s mayor=%s date=%s pop=%" PRId64 " tick=%" PRIu64
                           " month=%u treasury=%" PRId64 " buildings=%zu rci=%zu tiles=%zu"
                           " ytd=%" PRId64 " demand=%d/%d/%d\n",
                           city_info.city_name, city_info.mayor_name, date_buf, live_pop,
                           world_meta.current_tick, (unsigned)world_meta.current_month_index,
                           world_meta.players[0].treasury_simoleons, buildings, rci, tiles,
                           ytd, demand_r, demand_c, demand_i);
                } else {
                    printf("CITY_SIM: tick=%" PRIu64 " month=%u treasury=%" PRId64
                           " pop=%" PRId64 " buildings=%zu rci=%zu tiles=%zu"
                           " ytd=%" PRId64 " demand=%d/%d/%d\n",
                           world_meta.current_tick, (unsigned)world_meta.current_month_index,
                           world_meta.players[0].treasury_simoleons, live_pop, buildings, rci, tiles,
                           ytd, demand_r, demand_c, demand_i);
                }
            }
            if (!frames) frames = 1;
        } else {
            enum { HASH_INTERVAL = 60 };
            bool default_pause = (city_path != NULL && !host_port && !connect_spec);
            ui.sim_paused = connect_spec ? false : (start_paused_set ? start_paused : default_pause);
            if (!ui.sim_speed) ui.sim_speed = 1;
            uint8_t slot = connect_spec ? (uint8_t)player_slot_arg : 0;
            ui.viewports[0].active_player = slot;
            ui.viewports[1].active_player = slot;
            ui.ctrl.attach_draft.joining_player_slot = slot;
            sc3k_input_init(&input, slot, world_meta.active_map_size);
            render_meta = world_meta;
            ui.world_meta = &render_meta;

            if (host_port) {
                net = sc3k_net_create_host((uint16_t)host_port, SC3K_MAX_PLAYERS, HASH_INTERVAL);
                if (!net) {
                    fprintf(stderr, "Could not host on port %d\n", host_port);
                    goto cleanup;
                }
                sc3k_net_configure_host(net, (uint8_t)wait_peers, city_path != NULL);
            } else if (connect_spec) {
                sc3k_player_attach_req_t attach = {
                    .joining_player_slot = slot,
                    .attach_direction = SC3K_ATTACH_EAST,
                    .initial_span_chunks = 1
                };
                net = sc3k_net_create_client(connect_ip, (uint16_t)connect_port, &attach, HASH_INTERVAL);
                if (!net) {
                    fprintf(stderr, "Could not create connection to %s\n", connect_spec);
                    goto cleanup;
                }
            } else if (!pipe_start(&pipe)) {
                fprintf(stderr, "Could not start simulation thread\n");
                goto cleanup;
            }
            ui.net_multiplayer = (net != NULL);
            if (net) net_ui_meta = world_meta;
            ui.net_client = (connect_spec != NULL);
        }

        if (connect_spec && !city_path)
            fprintf(stderr, "Note: connecting without --load-city (if host loaded a saved city, pass the same --load-city path).\n");

        uint32_t *rendered_pixels = NULL;
        int rendered_w = 0, rendered_h = 0;
        const sc3k_city_state_t *rendered_front = NULL;
        uint64_t rendered_tick = UINT64_MAX;
        bool frame_dirty = false;
        for (int i = 0; !frames || i < frames; i += frames != 0) {
            uint64_t frame_start = headless ? 0 : sc3k_monotonic_ns();
            if (pipe.busy) {
                if (headless || frames) {
                    pipe_wait(&pipe);
                    finish_sim_step(&pipe, &front, &back, &render_meta, render,
                                    last_cadastral_status, headless, plat, &ui, &input);
                } else if (pipe_try_finish(&pipe)) {
                    finish_sim_step(&pipe, &front, &back, &render_meta, render,
                                    last_cadastral_status, headless, plat, &ui, &input);
                }
            }

            bool last_frame = frames && i + 1 >= frames;
            if (!headless && !net && pipe.busy &&
                (ui.ctrl.menu_open || ui.ctrl.attach_open || ui.ctrl.radial_open || last_frame)) {
                pipe_wait(&pipe);
                finish_sim_step(&pipe, &front, &back, &render_meta, render,
                                last_cadastral_status, headless, plat, &ui, &input);
            }

            sc3k_poll_edit_t edits[16];
            size_t edit_count = 0;
            bool can_queue_edits = !net || !connect_spec || client_connected;
            bool queue_edits = net ? can_queue_edits : pipe.busy;
            if (!headless) input.map_size = world_meta.active_map_size;
            static sc3k_transit_line_t prev_transit[SC3K_MAX_TRANSIT_LINES];
            static sc3k_world_meta_t prev_net_ui_meta;
            if (net) {
                if (!can_queue_edits) prev_net_ui_meta = net_ui_meta;
                memcpy(prev_transit, net_ui_meta.transit_lines, sizeof(prev_transit));
            }
            uint16_t pre_poll_map_size = world_meta.active_map_size;
            bool polled = headless ? sc3k_platform_poll_basic(plat, &ui) :
                sc3k_platform_poll_interactive(plat, &ui, &input, render, front, net ? &net_ui_meta : &world_meta,
                                               queue_edits ? edits : NULL,
                                               queue_edits ? 16 : 0, &edit_count);
            if (!polled && !ui.quit_requested) {
                fprintf(stderr, "Platform polling failed\n"); goto cleanup;
            }
            if (!net && pipe.busy && edit_count > 0) {
                pipe_wait(&pipe);
                finish_sim_step(&pipe, &front, &back, &render_meta, render,
                                last_cadastral_status, headless, plat, &ui, &input);
                bool applied = false;
                bool meta_applied = false;
                for (size_t k = 0; k < edit_count; ++k) {
                    if (edits[k].kind == SC3K_POLL_EDIT_CMD) {
                        uint64_t prev_dirty[4];
                        memcpy(prev_dirty, front->chunk_dirty_bits, sizeof(prev_dirty));
                        if (sc3k_sim_apply_command(front, &world_meta, &edits[k].cmd) >= 0) {
                            sc3k_render_invalidate_cmd(render, front, &world_meta, &edits[k].cmd,
                                                      pre_poll_map_size, prev_dirty);
                            applied = true;
                        }
                    } else if (edits[k].kind == SC3K_POLL_EDIT_TRANSIT) {
                        if (edits[k].slot < SC3K_MAX_TRANSIT_LINES) {
                            (void)sc3k_transit_upsert_line(&world_meta, edits[k].slot, &edits[k].transit);
                            meta_applied = true;
                        }
                    } else if (edits[k].kind == SC3K_POLL_EDIT_TRADE) {
                        (void)sc3k_trade_upsert_contract(&world_meta, front, &edits[k].trade);
                        meta_applied = true;
                    }
                }
                if (meta_applied)
                    render_meta = world_meta;
                if (applied)
                    sc3k_platform_refresh_cursor(plat, &ui, &input, render, front);
            }
            frame_dirty = true;
            if (net && !can_queue_edits) {
                net_ui_meta = prev_net_ui_meta;
                edit_count = 0;
            }
            if (headless && ui.quit_requested) break;

            if (!headless) {
                uint64_t now = sc3k_monotonic_ns();
                if (!now) { fprintf(stderr, "Simulation clock failed\n"); goto cleanup; }
                unsigned speed = ui.sim_speed;
                if (speed < 1) speed = 1;
                if (speed > 3) speed = 3;
                bool tick_due = (!ui.sim_paused && now >= next_tick_ns) || ui.sim_single_step;
                if (net) {
                    if (can_queue_edits) {
                        net_backlog_drain(&net_backlog, net, pending_transit_seq, backlog_transit_count, pending_trades);
                        for (size_t k = 0; k < edit_count; ++k) {
                            if (edits[k].kind == SC3K_POLL_EDIT_CMD) {
                                if (net_backlog.count == 0 && sc3k_net_queue_command(net, &edits[k].cmd))
                                    continue;
                                net_backlog_item_t item = { .kind = BACKLOG_CMD, .cmd = edits[k].cmd };
                                if (!net_backlog_push(&net_backlog, &item)) {
                                    fprintf(stderr, "Could not buffer network command\n");
                                    net_edit_failed = true;
                                }
                            } else if (edits[k].kind == SC3K_POLL_EDIT_TRANSIT) {
                                uint8_t slot = edits[k].slot;
                                if (slot >= SC3K_MAX_TRANSIT_LINES)
                                    continue;
                                if (net_backlog.count == 0 && sc3k_net_queue_transit(net, slot, &edits[k].transit)) {
                                    pending_transit_seq[slot] = sc3k_net_queued_seq(net);
                                    prev_transit[slot] = edits[k].transit;
                                    net_ui_meta.transit_lines[slot] = edits[k].transit;
                                } else {
                                    net_backlog_item_t item = { .kind = BACKLOG_TRANSIT, .slot = slot, .transit = edits[k].transit };
                                    if (net_backlog_push(&net_backlog, &item)) {
                                        ++backlog_transit_count[slot];
                                        pending_transit_seq[slot] = UINT64_MAX;
                                        prev_transit[slot] = edits[k].transit;
                                        net_ui_meta.transit_lines[slot] = edits[k].transit;
                                    } else {
                                        net_ui_meta.transit_lines[slot] = prev_transit[slot];
                                        fprintf(stderr, "Could not queue network transit edit\n");
                                        net_edit_failed = true;
                                    }
                                }
                            } else if (edits[k].kind == SC3K_POLL_EDIT_TRADE) {
                                const sc3k_trade_contract_t *trade = &edits[k].trade;
                                pending_trade_t *pt = pending_trade_find(pending_trades, trade->contract_id, true);
                                bool queued = net_backlog.count == 0 && sc3k_net_queue_trade(net, trade);
                                if (!queued) {
                                    net_backlog_item_t item = {
                                        .kind = BACKLOG_TRADE, .track_trade = pt != NULL, .trade = *trade
                                    };
                                    if (!net_backlog_push(&net_backlog, &item)) {
                                        sync_net_ui_contracts(&net_ui_meta, &world_meta, sc3k_net_committed_seq(net), pending_trades);
                                        fprintf(stderr, "Could not queue network trade edit\n");
                                        net_edit_failed = true;
                                        continue;
                                    }
                                }
                                if (pt) {
                                    if (trade->max_units_per_month && !pt->deal.max_units_per_month)
                                        pt->edit_order = ++next_trade_edit_order;
                                    if (!queued)
                                        ++pt->backlog_count;
                                    pt->contract_id = trade->contract_id;
                                    pt->pending_seq = queued ? sc3k_net_queued_seq(net) : UINT64_MAX;
                                    pt->deal = *trade;
                                }
                            }
                        }
                    }
                    if (ui.quit_requested) break;
                    bool refresh_cursor = false;
                    if (connect_spec != NULL || tick_due) {
                        if (sc3k_net_step_buffers(net, &front, &back, &world_meta)) {
                            /* A committed turn can include both local and remote edits. */
                            sync_city_render_cache(render, &world_meta, front, back, last_cadastral_status);
                            ui.sim_single_step = false;
                            next_tick_ns = now + UINT64_C(50000000) / speed;
                            refresh_cursor = true;
                            if (can_queue_edits)
                                net_backlog_drain(&net_backlog, net, pending_transit_seq, backlog_transit_count, pending_trades);
                        }
                        if (connect_spec) {
                            sc3k_net_stats_t stats;
                            sc3k_net_get_stats(net, &stats);
                            if (stats.connected) {
                                if (!client_connected) {
                                    memcpy(last_cadastral_status, front->cadastral_status, sizeof(last_cadastral_status));
                                    sc3k_render_invalidate_all(render);
                                    refresh_cursor = true;
                                }
                                input.player_slot = stats.assigned_slot;
                                ui.viewports[0].active_player = stats.assigned_slot;
                                ui.viewports[1].active_player = stats.assigned_slot;
                                ui.ctrl.attach_draft.joining_player_slot = stats.assigned_slot;
                            }
                            client_connected = stats.connected;
                        }
                    } else {
                        sc3k_net_poll(net, &world_meta);
                    }
                    report_rejected_net_edits(net, &last_rejected_count);
                    sc3k_net_get_remote_cursors(net, ui.remote_cursors, ui.remote_cursor_active);
                    if (refresh_cursor)
                        sync_net_ui_meta(&net_ui_meta, &world_meta, sc3k_net_committed_seq(net), pending_transit_seq, pending_trades);
                    render_meta = net_ui_meta;
                    if (refresh_cursor) {
                        input.map_size = world_meta.active_map_size;
                        sc3k_platform_refresh_cursor(plat, &ui, &input, render, front);
                    }
                    if (ui.local_cursor_active) {
                        sc3k_remote_cursor_t cursor = {
                            .cursor_tile_x = input.dragging ? input.anchor_start_x : input.cursor_x,
                            .cursor_tile_y = input.dragging ? input.anchor_start_y : input.cursor_y,
                            .preview_end_x = input.anchor_end_x,
                            .preview_end_y = input.anchor_end_y,
                            .active_tool_subtype = input.tool_subtype,
                            .player_slot = input.player_slot,
                            .is_dragging_preview = input.dragging
                        };
                        if ((!has_last_cursor || !cursor_equal(&cursor, &last_sent_cursor) ||
                             now - last_cursor_ns >= UINT64_C(250000000)) &&
                            sc3k_net_send_cursor(net, &cursor)) {
                            last_sent_cursor = cursor;
                            has_last_cursor = true;
                            last_cursor_ns = now;
                            cursor_clear_retransmits = 3;
                        }
                    } else if (cursor_clear_retransmits > 0) {
                        sc3k_remote_cursor_t clear_cursor = {
                            .cursor_tile_x = UINT16_MAX,
                            .cursor_tile_y = UINT16_MAX,
                            .preview_end_x = UINT16_MAX,
                            .preview_end_y = UINT16_MAX,
                            .player_slot = input.player_slot
                        };
                        if ((has_last_cursor || now - last_cursor_ns >= UINT64_C(50000000)) &&
                            sc3k_net_send_cursor(net, &clear_cursor)) {
                            has_last_cursor = false;
                            last_cursor_ns = now;
                            --cursor_clear_retransmits;
                        }
                    }
                } else {
                    bool map_changed = world_meta.active_map_size != pre_poll_map_size ||
                        memcmp(last_cadastral_status, front->cadastral_status, sizeof(last_cadastral_status)) != 0;
                    if (map_changed) {
                        memcpy(last_cadastral_status, front->cadastral_status, sizeof(last_cadastral_status));
                        sc3k_render_invalidate_all(render);
                    }
                    render_meta = world_meta;
                    if (!ui.quit_requested && tick_due && !pipe.busy) {
                        ui.sim_single_step = false;
                        next_tick_ns = now + UINT64_C(50000000) / speed;
                        if (last_frame) {
                            sc3k_sim_step_tick(front, back, &world_meta);
                            sc3k_city_state_t *prev = front;
                            front = back;
                            back = prev;
                            sync_city_render_cache(render, &world_meta, front, back, last_cadastral_status);
                            render_meta = world_meta;
                            input.map_size = world_meta.active_map_size;
                            sc3k_platform_refresh_cursor(plat, &ui, &input, render, front);
                        } else {
                            pipe_launch(&pipe, front, back, &world_meta);
                        }
                    }
                }
                if (ui.quit_requested) break;
            }

            uint32_t ticker_dt_ms = 16;
            if (!headless) {
                uint64_t ticker_now = sc3k_monotonic_ns();
                if (!ticker_now) { fprintf(stderr, "Ticker clock failed\n"); goto cleanup; }
                ticker_dt_ms = 0;
                if (last_ticker_ns && ticker_now > last_ticker_ns) {
                    uint64_t elapsed = ticker_now - last_ticker_ns;
                    if (elapsed > ns_per_second / 4)
                        elapsed = ns_per_second / 4;
                    uint64_t total_ns = elapsed + ticker_remainder_ns;
                    ticker_dt_ms = (uint32_t)(total_ns / UINT64_C(1000000));
                    ticker_remainder_ns = total_ns % UINT64_C(1000000);
                }
                if (ticker_now >= last_ticker_ns)
                    last_ticker_ns = ticker_now;
            }
            sc3k_ui_update_ticker(&ui, front, ui.world_meta, ticker_dt_ms);
            pixels = sc3k_platform_framebuffer(plat, &fb_width, &fb_height);
            sc3k_render_resize(render, pixels, fb_width, fb_height);
            if (!sc3k_render_frame(render, front, &ui) || !sc3k_platform_present(plat)) {
                fprintf(stderr, "Frame render or presentation failed\n"); goto cleanup;
            }
            frame_dirty = false;
            rendered_pixels = pixels; rendered_w = fb_width; rendered_h = fb_height;
            rendered_front = front; rendered_tick = render_meta.current_tick;
            if (music) {
                int16_t audio[2 * (MUSIC_RATE / 10)];
                int queued = sc3k_platform_audio_queued_frames(plat);
                size_t audio_frames;
                if (queued >= 0) {
                    enum { AUDIO_TARGET_FRAMES = 2048 };
                    size_t max_frames = sizeof(audio) / (2 * sizeof(int16_t));
                    audio_frames = queued < AUDIO_TARGET_FRAMES ? (size_t)(AUDIO_TARGET_FRAMES - queued) : 0;
                    if (audio_frames > max_frames) audio_frames = max_frames;
                    last_audio_ns = 0;
                    audio_remainder = 0;
                } else {
                    uint64_t now = sc3k_monotonic_ns();
                    if (!now) { fprintf(stderr, "Audio clock failed\n"); goto cleanup; }
                    /* Prime the audio queue, then produce samples at the playback rate. */
                    audio_frames = 1024;
                    if (last_audio_ns) {
                        uint64_t elapsed = now - last_audio_ns;
                        if (elapsed > ns_per_second / 10) elapsed = ns_per_second / 10;
                        uint64_t samples = elapsed * MUSIC_RATE + audio_remainder;
                        audio_frames = (size_t)(samples / ns_per_second);
                        audio_remainder = samples % ns_per_second;
                    }
                    last_audio_ns = now;
                }
                if (audio_frames) {
                    sc3k_audio_mixer_render(&mixer, audio, audio_frames);
                    if (!sc3k_platform_audio_push(plat, audio, audio_frames)) {
                        fprintf(stderr, "Could not queue music audio\n"); goto cleanup;
                    }
                }
            }
            if (!frames && !headless && frame_start) {
                if (vsync_mode && !sc3k_platform_vsync_enabled(plat)) {
                    uint64_t elapsed = sc3k_monotonic_ns() - frame_start;
                    if (elapsed < UINT64_C(8333333)) {
                        uint64_t rem = UINT64_C(8333333) - elapsed;
                        const struct timespec delay = { .tv_nsec = (long)rem };
                        (void)nanosleep(&delay, NULL);
                    }
                } else if (!vsync_mode && sc3k_monotonic_ns() - frame_start < UINT64_C(1000000)) {
                    const struct timespec delay = { .tv_nsec = 1000000 };
                    (void)nanosleep(&delay, NULL);
                }
            }
        }
        bool flush_stepped = false;
        if (!headless && net && net_has_pending_edits(&net_backlog, net))
            flush_stepped = flush_pending_net_edits(net, connect_spec,
                                    &net_backlog, render, &front, &back,
                                    &world_meta, last_cadastral_status,
                                    pending_transit_seq, backlog_transit_count, pending_trades,
                                    &last_rejected_count);
        if (flush_stepped) {
            sync_net_ui_meta(&net_ui_meta, &world_meta, sc3k_net_committed_seq(net), pending_transit_seq, pending_trades);
            render_meta = net_ui_meta;
            ui.world_meta = &render_meta;
        } else if (net && frame_dirty) {
            render_meta = net_ui_meta;
            ui.world_meta = &render_meta;
        }
        if (!headless && net)
            report_rejected_net_edits(net, &last_rejected_count);
        if (!headless && net &&
            (net_has_pending_edits(&net_backlog, net) ||
             sc3k_net_rejected_count(net) > 0 || net_edit_failed))
            goto cleanup;
        if (prefix) {
            if (pipe.busy) {
                pipe_wait(&pipe);
                finish_sim_step(&pipe, &front, &back, &render_meta, render,
                                last_cadastral_status, headless, plat, &ui, &input);
                frame_dirty = true;
            }
            pixels = sc3k_platform_framebuffer(plat, &fb_width, &fb_height);
            if (!pixels || fb_width <= 0 || fb_height <= 0)
                goto cleanup;
            ui.world_meta = &render_meta;
            bool need_render = frame_dirty || flush_stepped || pixels != rendered_pixels ||
                fb_width != rendered_w || fb_height != rendered_h || front != rendered_front ||
                render_meta.current_tick != rendered_tick;
            if (need_render) {
                sc3k_ui_update_ticker(&ui, front, ui.world_meta, 0);
                if (pixels != rendered_pixels || fb_width != rendered_w || fb_height != rendered_h)
                    sc3k_render_resize(render, pixels, fb_width, fb_height);
                if (!sc3k_render_frame(render, front, &ui)) {
                    fprintf(stderr, "Frame render failed before screenshot\n");
                    goto cleanup;
                }
            }
            if (!screenshot(prefix, ".bmp", pixels, fb_width, fb_height))
                goto cleanup;
        }
    }
    result = 0;
cleanup:
    free(net_backlog.data);
    pipe_shutdown(&pipe);
    sc3k_net_destroy(net);
    sc3k_xa_stream_close(music);
    sc3k_render_destroy(render);
    sc3k_platform_destroy(plat);
    sc3k_assets_close(assets);
    free(resolved_path);
    adafinal();
    return result;
}
