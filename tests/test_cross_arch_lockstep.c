#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <time.h>
#include <errno.h>

extern void adainit(void);
extern void adafinal(void);
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }

static sc3k_city_state_t state_a, state_b;
static sc3k_world_meta_t meta;

static bool number(const char *s, uint64_t max, uint64_t *out)
{
    char *end;
    if (!*s || *s == '-' || *s == '+') return false;
    errno = 0;
    unsigned long long value = strtoull(s, &end, 0);
    if (errno || *end || value > max) return false;
    *out = (uint64_t)value;
    return true;
}

static bool command(sc3k_net_ctx_t *net, uint8_t player, uint8_t kind,
                    uint16_t subtype, uint16_t x, uint16_t y,
                    uint16_t ex, uint16_t ey, uint8_t modifiers)
{
    sc3k_tool_command_t cmd = {.player_slot = player, .cmd_kind = kind,
        .tool_subtype = subtype, .start_x = x, .start_y = y,
        .end_x = ex, .end_y = ey, .modifiers = modifiers};
    return sc3k_net_queue_command(net, &cmd);
}

static bool actions(sc3k_net_ctx_t *net, bool host, uint64_t tick)
{
    bool ok = true;
#define QUEUE(...) do { if (!command(net, __VA_ARGS__)) ok = false; } while (0)
    if (host && tick == 10) {
        QUEUE(0, SC3K_CMD_PLACE_BUILDING, 0x3001, 570, 460, 570, 460, 0);
        QUEUE(0, SC3K_CMD_PLACE_BUILDING, 0x3002, 570, 461, 570, 461, 0);
        QUEUE(0, SC3K_CMD_PLACE_BUILDING, 0x3005, 568, 464, 568, 464, 0);
    }
    if (tick == 20) {
        static const uint16_t types[] = {102, 103, 1, 101};
        for (uint16_t i = 0; i < 4; ++i)
            QUEUE(host ? 0 : 1, SC3K_CMD_BUILD_LINE, types[i],
                  host ? 570 : 576, (uint16_t)(460 + i),
                  host ? 575 : 582, (uint16_t)(460 + i), 0);
        if (host) {
            QUEUE(0, SC3K_CMD_PAINT_DISTRICT, 1, 568, 464, 575, 467, 0);
            QUEUE(0, SC3K_CMD_SET_JUNC_RULE, 1, 574, 462, 574, 462, 0);
        } else {
            for (uint16_t i = 0; i < 3; ++i)
                QUEUE(1, SC3K_CMD_PAINT_RECT, (uint16_t)(i + 1),
                      578, (uint16_t)(464 + i), 582, (uint16_t)(464 + i), 0);
            sc3k_remote_cursor_t cursor = {.cursor_tile_x = 576, .cursor_tile_y = 460,
                .preview_end_x = 582, .preview_end_y = 463, .active_tool_subtype = 1,
                .player_slot = 1, .is_dragging_preview = 1};
            if (!sc3k_net_send_cursor(net, &cursor)) ok = false;
        }
    }
    if (host && tick == 35)
        QUEUE(0, SC3K_CMD_BUILD_LINE, 1, 568, 470, 569, 470, 0);
    if (host && tick == 40) {
        QUEUE(0, SC3K_CMD_UNDO_LAST, 0, 0, 0, 0, 0, 0);
        sc3k_transit_line_t line = {.stop_x = {572, 579}, .stop_y = {462, 462},
            .stop_count = 2, .headway_budget_pct = 100, .owner_player = 0,
            .line_color_rgba = 0xffff8833u};
        if (!sc3k_net_queue_transit(net, 1, &line)) ok = false;
    }
    if (host && (tick == 40 || tick == 10000 || tick == 20000 ||
                 tick == 30000 || tick == 35000 || tick == 40000)) {
        sc3k_trade_contract_t deal = {.contract_id = tick == 40000 ? 2 : 1,
            .seller_player = 0, .buyer_player = 1,
            .required_pipe_mask = tick == 40000 ? SC3K_PIPE_ROAD : SC3K_PIPE_POWER,
            .resource_type = tick == 40000 ? 2 : 0,
            .stance = tick == 40000 ? SC3K_DEAL_EMBARGO_CUTOFF :
                      tick >= 20000 ? SC3K_DEAL_PREDATORY_TARIFF :
                      tick >= 10000 ? SC3K_DEAL_STANDARD_TRADE : SC3K_DEAL_COOP_AID,
            .breaker_open = tick == 30000, .max_units_per_month = 50,
            .price_per_unit = tick >= 10000 ? 10 : 0};
        if (!sc3k_net_queue_trade(net, &deal)) ok = false;
    }
#undef QUEUE
    return ok;
}

int main(int argc, char **argv)
{
    const char *role = NULL, *host_ip = "127.0.0.1";
    uint64_t port = 0, ticks = 50000, interval = 500, seed = UINT64_C(0xC3055A6453C35000);
    uint64_t timeout_sec = 360;
    for (int i = 1; i < argc; ++i) {
        if (i + 1 >= argc) { fprintf(stderr, "Missing option value\n"); return 2; }
        const char *opt = argv[i++], *value = argv[i];
        if (!strcmp(opt, "--role")) role = value;
        else if (!strcmp(opt, "--host")) host_ip = value;
        else if (!strcmp(opt, "--port")) { if (!number(value, UINT16_MAX, &port)) return 2; }
        else if (!strcmp(opt, "--ticks")) { if (!number(value, UINT64_MAX, &ticks) || !ticks) return 2; }
        else if (!strcmp(opt, "--hash-interval")) { if (!number(value, UINT32_MAX, &interval)) return 2; }
        else if (!strcmp(opt, "--seed")) { if (!number(value, UINT64_MAX, &seed)) return 2; }
        else if (!strcmp(opt, "--timeout-sec")) { if (!number(value, 3600, &timeout_sec) || !timeout_sec) return 2; }
        else { fprintf(stderr, "Unknown option: %s\n", opt); return 2; }
    }
    if (!role || (strcmp(role, "host") && strcmp(role, "client")) ||
        (!strcmp(role, "client") && !port)) {
        fprintf(stderr, "Usage: %s --role host|client [--host ip] [--port port] [--ticks n] [--hash-interval n] [--seed n] [--timeout-sec n]\n", argv[0]);
        return 2;
    }
    bool host = !strcmp(role, "host"), ok = true;
    adainit();
    sc3k_net_ctx_t *net;
    if (host) {
        sc3k_sim_init(&state_a, &meta, seed, SC3K_RULESET_HYBRID_SC3500);
        net = sc3k_net_create_host((uint16_t)port, 2, (uint32_t)interval);
        if (net) {
            sc3k_net_configure_host(net, 1, false);
            printf("READY PORT=%u\n", (unsigned)sc3k_net_bound_port(net));
            fflush(stdout);
        }
    } else {
        sc3k_player_attach_req_t req = {.joining_player_slot = 1, .target_neighbor_slot = 0,
            .attach_direction = SC3K_ATTACH_EAST, .initial_span_chunks = 1,
            .mayor_color_rgba = 0xff33cc55u};
        net = sc3k_net_create_client(host_ip, (uint16_t)port, &req, (uint32_t)interval);
    }
    if (!net) { fprintf(stderr, "Network creation failed\n"); adafinal(); return 1; }
    sc3k_city_state_t *cur = &state_a, *alt = &state_b;
    sc3k_net_stats_t stats = {0};
    uint64_t last_queued_tick = UINT64_MAX, start = sc3k_monotonic_ns();
    const struct timespec pause = {.tv_nsec = 20000};
    while (meta.current_tick < ticks && sc3k_monotonic_ns() - start < timeout_sec * UINT64_C(1000000000)) {
        sc3k_net_get_stats(net, &stats);
        if (meta.current_tick != last_queued_tick && (host || stats.connected)) {
            if (!actions(net, host, meta.current_tick)) { ok = false; break; }
            last_queued_tick = meta.current_tick;
        }
        if (!sc3k_net_step_buffers(net, &cur, &alt, &meta)) nanosleep(&pause, NULL);
    }
    if (host && meta.current_tick == ticks) {
        uint64_t end = sc3k_monotonic_ns() + UINT64_C(200000000);
        while (sc3k_monotonic_ns() < end) {
            if (sc3k_net_step_buffers(net, &cur, &alt, &meta)) { ok = false; break; }
            nanosleep(&pause, NULL);
        }
    }
    sc3k_net_get_stats(net, &stats);
    double bps = ((double)stats.bytes_sent + (double)stats.bytes_recv) / ((double)ticks / 20.0);
    printf("ROLE=%s TICKS=%" PRIu64 " HASH=0x%016" PRIx64 " DESYNCS=%" PRIu64 " AVG_BPS=%.2f\n",
           role, meta.current_tick, sc3k_sim_hash_state(cur, &meta), stats.desync_count, bps);
    if (meta.current_tick != ticks || stats.desync_count || bps >= 6000.0) ok = false;
    sc3k_net_destroy(net);
    adafinal();
    return ok ? 0 : 1;
}
