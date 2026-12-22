#define _POSIX_C_SOURCE 200809L
#include "sc3k_bridge.h"
#include "sc3k_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
static volatile sig_atomic_t stop_requested;
static const uint64_t ns_per_second = UINT64_C(1000000000);

static void request_stop(int signum)
{
    (void)signum;
    stop_requested = 1;
}

static bool parse_uint(const char *arg, uint64_t min, uint64_t max, uint64_t *out)
{
    if (*arg < '0' || *arg > '9')
        return false;
    char *end;
    errno = 0;
    uintmax_t value = strtoumax(arg, &end, 10);
    if (errno || *end || value < min || value > max)
        return false;
    *out = (uint64_t)value;
    return true;
}

int main(int argc, char **argv)
{
    uint64_t port = 3500, seed = 0, max_players = 4, tick_hz = 20;
    uint64_t max_ticks = 0, hash_interval = 60, wait_peers = 0;
    uint64_t workers = 0;
    uint8_t ruleset = SC3K_RULESET_HYBRID_SC3500;
    const char *city_path = NULL;
    const struct {
        const char *name;
        uint64_t min, max;
        uint64_t *out;
    } numeric_options[] = {
        { "--port", 0, UINT16_MAX, &port },
        { "--seed", 0, UINT64_MAX, &seed },
        { "--max-players", 1, SC3K_MAX_PLAYERS, &max_players },
        { "--tick-hz", 1, 1000, &tick_hz },
        { "--max-ticks", 0, UINT64_MAX, &max_ticks },
        { "--hash-interval", 0, UINT32_MAX, &hash_interval },
        { "--wait-peers", 0, SC3K_MAX_PLAYERS - 1, &wait_peers },
        { "--workers", 0, 16, &workers },
    };

    for (int i = 1; i < argc; ++i) {
        const char *option = argv[i];
        if (++i == argc) {
            fprintf(stderr, "Missing value for %s\n", option);
            return EXIT_FAILURE;
        }
        const char *value = argv[i];
        if (!strcmp(option, "--load-city")) {
            city_path = value;
        } else if (!strcmp(option, "--ruleset")) {
            if (!strcmp(value, "classic"))
                ruleset = SC3K_RULESET_CLASSIC_3000;
            else if (!strcmp(value, "hybrid"))
                ruleset = SC3K_RULESET_HYBRID_SC3500;
            else {
                fprintf(stderr, "Invalid value for %s: %s\n", option, value);
                return EXIT_FAILURE;
            }
        } else {
            size_t count = sizeof numeric_options / sizeof numeric_options[0];
            size_t j = 0;
            while (j < count && strcmp(option, numeric_options[j].name))
                ++j;
            if (j == count) {
                fprintf(stderr, "Unknown option: %s\n", option);
                return EXIT_FAILURE;
            }
            if (!parse_uint(value, numeric_options[j].min, numeric_options[j].max,
                            numeric_options[j].out)) {
                fprintf(stderr, "Invalid value for %s: %s\n", option, value);
                return EXIT_FAILURE;
            }
        }
    }

    int result = EXIT_FAILURE;
    adainit();
    sc3k_parallel_set_workers(workers ? (int)workers : sc3k_parallel_recommended_workers());

    struct sigaction action = { .sa_handler = request_stop };
    if (sigemptyset(&action.sa_mask) < 0 || sigaction(SIGINT, &action, NULL) < 0 ||
        sigaction(SIGTERM, &action, NULL) < 0) {
        perror("Could not install signal handlers");
        goto finalize;
    }

    bool loaded_city = city_path != NULL;
    if (loaded_city) {
        if (!sc3k_load_sc3_city_meta(city_path, &state_a, &world_meta, NULL, 0, NULL, NULL)) {
            fprintf(stderr, "Could not load city: %s\n", city_path);
            goto finalize;
        }
    } else {
        sc3k_sim_init(&state_a, &world_meta, seed, ruleset);
    }

    sc3k_net_ctx_t *net = sc3k_net_create_host((uint16_t)port, (uint8_t)max_players,
                                             (uint32_t)hash_interval);
    if (!net) {
        fprintf(stderr, "Could not create host on port %" PRIu64 "\n", port);
        goto finalize;
    }
    sc3k_net_configure_host(net, (uint8_t)wait_peers, loaded_city);

    sc3k_city_state_t *cur = &state_a, *alt = &state_b;
    const uint64_t poll_ns = UINT64_C(1000000);
    const uint64_t period = ns_per_second / tick_hz;
    uint64_t start = sc3k_monotonic_ns();
    uint64_t next_tick = start;
    uint64_t ticks = 0;
    result = EXIT_SUCCESS;
    while (!stop_requested && (!max_ticks || ticks < max_ticks)) {
        uint64_t now = sc3k_monotonic_ns();
        if (!now) {
            fprintf(stderr, "Could not read monotonic clock\n");
            result = EXIT_FAILURE;
            break;
        }
        if (now >= next_tick && sc3k_net_step_buffers(net, &cur, &alt, &world_meta)) {
            ++ticks;
            next_tick = now + period;
        } else {
            uint64_t delay = poll_ns;
            if (now < next_tick && next_tick - now < delay)
                delay = next_tick - now;
            const struct timespec sleep_time = { .tv_nsec = (long)delay };
            nanosleep(&sleep_time, NULL);
        }
    }

    sc3k_net_stats_t stats;
    sc3k_net_get_stats(net, &stats);
    uint64_t end = sc3k_monotonic_ns();
    double avg_bps = 0;
    if (start && end > start) {
        double bits = 8.0 * ((double)stats.bytes_sent + (double)stats.bytes_recv);
        avg_bps = bits * (double)ns_per_second / (double)(end - start);
    }
    printf("ticks=%" PRIu64 " desyncs=%" PRIu64 " bytes_sent=%" PRIu64
           " bytes_recv=%" PRIu64 " avg_bps=%.0f\n",
           stats.ticks_committed, stats.desync_count, stats.bytes_sent, stats.bytes_recv, avg_bps);
    sc3k_net_destroy(net);

finalize:
    adafinal();
    return result;
}
