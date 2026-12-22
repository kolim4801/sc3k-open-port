#include "sc3k_internal.h"
#include <stdio.h>
#include <string.h>

extern void adainit(void);
extern void adafinal(void);
#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }
#endif

static sc3k_city_state_t state_a, state_b, state_c, state_d;
static sc3k_world_meta_t meta_a, meta_b;
static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static void setup(sc3k_city_state_t *s, sc3k_world_meta_t *m)
{
    sc3k_sim_init(s, m, 0x123456789ABCDEF0ULL, SC3K_RULESET_HYBRID_SC3500);
    m->players[0].auto_bulldoze = 1;
    for (int y = 450; y <= 470; ++y) {
        for (int x = 450; x <= 470; ++x) {
            s->district_id[y][x] = (uint8_t)(x >= 460);
            s->utility_mask[y][x] = 3;
            s->zone_type[y][x] = (uint8_t)(1 + (x % 3));
            s->crime[y][x] = 80;
        }
    }
    for (int x = 450; x <= 470; ++x) {
        s->road_flags[460][x] = SC3K_ROAD_STREET;
        s->zone_type[460][x] = 3;
    }
    for (int y = 450; y <= 470; ++y)
        s->road_flags[y][460] = SC3K_ROAD_AVENUE;
    s->road_flags[460][460] |= SC3K_JUNC_PRIORITY_STOP | SC3K_JUNC_NO_TRAFFIC_LT;
    s->building_id[451][450] = 0x3001;
    s->building_id[451][452] = 0x3002;
    s->building_id[452][450] = 0x0001;
    m->network_graph_dirty = 0;
    sc3k_transit_line_t line = {0};
    line.stop_count = 2; line.headway_budget_pct = 100;
    line.stop_x[0] = 452; line.stop_y[0] = 460;
    line.stop_x[1] = 458; line.stop_y[1] = 460;
    CHECK(sc3k_transit_upsert_line(m, 0, &line));
}

static sc3k_city_state_t *run(sc3k_city_state_t *a, sc3k_city_state_t *b,
                              sc3k_world_meta_t *m, int ticks)
{
    for (int i = 0; i < ticks; ++i) {
        sc3k_sim_step_tick(a, b, m);
        sc3k_city_state_t *t = a; a = b; b = t;
    }
    return a;
}

static unsigned route_volume(const sc3k_city_state_t *s, int x, int y, int mode)
{
    sc3k_route_segment_t routes[32];
    size_t n = sc3k_query_tile_routes(s, (uint16_t)x, (uint16_t)y, routes, 32);
    unsigned total = 0;
    for (size_t i = 0; i < n; ++i)
        if (mode < 0 || routes[i].mode == mode) total += routes[i].volume;
    return total;
}

static void determinism(void)
{
    uint64_t hashes[3];
    const int intervals[3] = {100, 900, 9000};
    setup(&state_a, &meta_a);
    setup(&state_c, &meta_b);
    sc3k_city_state_t *a = &state_a, *b = &state_b;
    sc3k_parallel_set_workers(1);
    for (int i = 0; i < 3; ++i) {
        a = run(a, b, &meta_a, intervals[i]);
        b = a == &state_a ? &state_b : &state_a;
        hashes[i] = sc3k_sim_hash_state(a, &meta_a);
    }
    unsigned growth = 0, traffic = 0;
    for (int y = 450; y <= 470; ++y) for (int x = 450; x <= 470; ++x) {
        growth += a->zone_type[y][x] != 0 && a->building_id[y][x] >= 0x10 && a->building_id[y][x] < 0x3000;
        traffic += a->road_flags[y][x] != 0 && a->traffic[y][x] > 0;
    }
    CHECK(growth > 0); CHECK(traffic > 0);
    CHECK(route_volume(a, 452, 460, 2) > 0);
    unsigned commuter = 0;
    for (int y = 450; y <= 470; ++y)
        commuter += route_volume(a, 460, y, 1);
    for (int x = 461; x <= 470; ++x)
        commuter += route_volume(a, x, 460, 1);
    CHECK(commuter > 0);
    a = &state_c; b = &state_d;
    sc3k_parallel_set_workers(16);
    for (int i = 0; i < 3; ++i) {
        a = run(a, b, &meta_b, intervals[i]);
        b = a == &state_c ? &state_d : &state_c;
        CHECK(hashes[i] == sc3k_sim_hash_state(a, &meta_b));
    }
    sc3k_parallel_set_workers(1);
}

typedef struct {
    unsigned traffic, pollution, land, crime, high, transit;
    int64_t treasury;
} metrics_t;

static metrics_t policy_run(sc3k_city_state_t *a, sc3k_city_state_t *b,
                            sc3k_world_meta_t *m, uint32_t policy)
{
    setup(a, m);
    m->districts[0].policy_mask = policy;
    a = run(a, b, m, 32);
    metrics_t v = {0};
    for (int y = 450; y <= 470; ++y) for (int x = 450; x <= 470; ++x) {
        v.traffic += a->traffic[y][x];
        v.pollution += a->pollution[y][x];
        v.land += a->land_value[y][x];
        v.crime += a->crime[y][x];
        v.high += a->zone_type[y][x] != 0 && a->building_id[y][x] >= 0x10 &&
                  a->building_id[y][x] < 0x3000 && a->wealth_tier[y][x] > 1;
    }
    v.transit = route_volume(a, 452, 460, 2);
    v.treasury = m->players[0].treasury_simoleons;
    return v;
}

static void policies(void)
{
    const uint32_t flags[] = {SC3K_POLICY_HEAVY_TRUCK_BAN, SC3K_POLICY_HIGHRISE_BAN,
        SC3K_POLICY_TECH_TAX_HAVEN, SC3K_POLICY_FREE_TRANSIT,
        SC3K_POLICY_GREEN_FILTER, SC3K_POLICY_NIGHTLIFE_TOURISM};
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; ++i) {
        metrics_t base = policy_run(&state_a, &state_b, &meta_a, 0);
        metrics_t test = policy_run(&state_c, &state_d, &meta_b, flags[i]);
        switch (flags[i]) {
        case SC3K_POLICY_HEAVY_TRUCK_BAN: CHECK(test.traffic < base.traffic); break;
        case SC3K_POLICY_HIGHRISE_BAN: CHECK(test.high == 0 && base.high > 0); break;
        case SC3K_POLICY_TECH_TAX_HAVEN: CHECK(test.treasury != base.treasury); break;
        case SC3K_POLICY_FREE_TRANSIT: CHECK(test.transit > base.transit); CHECK(test.treasury != base.treasury); break;
        case SC3K_POLICY_GREEN_FILTER: CHECK(test.pollution < base.pollution); CHECK(test.land != base.land); CHECK(test.treasury != base.treasury); break;
        case SC3K_POLICY_NIGHTLIFE_TOURISM: CHECK(test.crime > base.crime); break;
        default: CHECK(0); break;
        }
    }
}

static void halo(void)
{
    setup(&state_a, &meta_a);
    CHECK(state_a.cadastral_status[7][6] == SC3K_CHUNK_HALO_PASSIVE);
    for (int y = 448; y < 512; ++y) for (int x = 384; x < 448; ++x) {
        state_a.zone_type[y][x] = 3;
        state_a.utility_mask[y][x] = 3;
        state_a.building_id[y][x] = 0;
    }
    state_a.pollution[460][448] = 255;
    sc3k_city_state_t *s = run(&state_a, &state_b, &meta_a, 2);
    CHECK(s->pollution[460][447] > 0);
    unsigned buildings = 0;
    for (int y = 448; y < 512; ++y) for (int x = 384; x < 448; ++x)
        buildings += s->building_id[y][x] != 0;
    CHECK(buildings == 0);
}

int main(void)
{
    adainit();
    determinism();
    policies();
    halo();
    adafinal();
    if (failures != 0) { fprintf(stderr, "M3 gate: %d failure(s)\n", failures); return 1; }
    puts("GATE M3 PASS");
    return 0;
}
