#include "sc3k_bridge.h"

#include <stdio.h>
#include <stdlib.h>

#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void)
{
    return "use_sigaltstack=0:detect_leaks=1";
}
#endif

extern void adainit(void);
extern void adafinal(void);
extern size_t sc3k_abi_test_sizes(sc3k_city_state_t *state,
                                 const sc3k_world_meta_t *meta,
                                 size_t *layout, size_t capacity);

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); \
            return false;                                                       \
        }                                                                       \
    } while (0)

#define SIZE(type) { #type " size", sizeof(type) }
#define ALIGNMENT(type) { #type " alignment", alignof(type) }
#define OFFSET(type, field) { #type "." #field, offsetof(type, field) }

static const struct {
    const char *name;
    size_t value;
} expected[] = {
    SIZE(sc3k_city_state_t),
    ALIGNMENT(sc3k_city_state_t),
    OFFSET(sc3k_city_state_t, terrain_height),
    OFFSET(sc3k_city_state_t, zone_type),
    OFFSET(sc3k_city_state_t, wealth_tier),
    OFFSET(sc3k_city_state_t, road_flags),
    OFFSET(sc3k_city_state_t, utility_mask),
    OFFSET(sc3k_city_state_t, pollution),
    OFFSET(sc3k_city_state_t, crime),
    OFFSET(sc3k_city_state_t, fire_risk),
    OFFSET(sc3k_city_state_t, traffic),
    OFFSET(sc3k_city_state_t, land_value),
    OFFSET(sc3k_city_state_t, district_id),
    OFFSET(sc3k_city_state_t, service_reach),
    OFFSET(sc3k_city_state_t, building_id),
    OFFSET(sc3k_city_state_t, ghost_blueprint),
    OFFSET(sc3k_city_state_t, built_month_stamp),
    OFFSET(sc3k_city_state_t, cadastral_status),
    OFFSET(sc3k_city_state_t, cadastral_owner),
    OFFSET(sc3k_city_state_t, chunk_dirty_bits),
    SIZE(sc3k_world_meta_t),
    OFFSET(sc3k_world_meta_t, global_seed),
    OFFSET(sc3k_world_meta_t, current_tick),
    OFFSET(sc3k_world_meta_t, current_month_index),
    OFFSET(sc3k_world_meta_t, active_map_size),
    OFFSET(sc3k_world_meta_t, ruleset),
    OFFSET(sc3k_world_meta_t, network_graph_dirty),
    OFFSET(sc3k_world_meta_t, active_player_count),
    OFFSET(sc3k_world_meta_t, pad),
    OFFSET(sc3k_world_meta_t, players),
    OFFSET(sc3k_world_meta_t, districts),
    OFFSET(sc3k_world_meta_t, transit_lines),
    OFFSET(sc3k_world_meta_t, contracts),
    SIZE(sc3k_tool_command_t),
    OFFSET(sc3k_tool_command_t, start_x),
    OFFSET(sc3k_tool_command_t, start_y),
    OFFSET(sc3k_tool_command_t, end_x),
    OFFSET(sc3k_tool_command_t, end_y),
    OFFSET(sc3k_tool_command_t, tool_subtype),
    OFFSET(sc3k_tool_command_t, cmd_kind),
    OFFSET(sc3k_tool_command_t, modifiers),
    OFFSET(sc3k_tool_command_t, player_slot),
    OFFSET(sc3k_tool_command_t, reserved_pad),
    SIZE(sc3k_tax_matrix_t),
    OFFSET(sc3k_tax_matrix_t, res_low),
    OFFSET(sc3k_tax_matrix_t, res_med),
    OFFSET(sc3k_tax_matrix_t, res_high),
    OFFSET(sc3k_tax_matrix_t, com_svc_low),
    OFFSET(sc3k_tax_matrix_t, com_svc_high),
    OFFSET(sc3k_tax_matrix_t, com_off_med),
    OFFSET(sc3k_tax_matrix_t, com_off_high),
    OFFSET(sc3k_tax_matrix_t, ind_agri),
    OFFSET(sc3k_tax_matrix_t, ind_dirty),
    OFFSET(sc3k_tax_matrix_t, ind_mfg),
    OFFSET(sc3k_tax_matrix_t, ind_ht),
    OFFSET(sc3k_tax_matrix_t, pad),
    SIZE(sc3k_player_economy_t),
    OFFSET(sc3k_player_economy_t, treasury_simoleons),
    OFFSET(sc3k_player_economy_t, taxes),
    OFFSET(sc3k_player_economy_t, demand_res),
    OFFSET(sc3k_player_economy_t, demand_com),
    OFFSET(sc3k_player_economy_t, demand_ind),
    OFFSET(sc3k_player_economy_t, auto_water_pipes),
    OFFSET(sc3k_player_economy_t, auto_bulldoze),
    OFFSET(sc3k_player_economy_t, active_flag),
    OFFSET(sc3k_player_economy_t, pad),
    SIZE(sc3k_district_cfg_t),
    OFFSET(sc3k_district_cfg_t, policy_mask),
    OFFSET(sc3k_district_cfg_t, owner_player),
    OFFSET(sc3k_district_cfg_t, name),
    SIZE(sc3k_transit_line_t),
    OFFSET(sc3k_transit_line_t, stop_x),
    OFFSET(sc3k_transit_line_t, stop_y),
    OFFSET(sc3k_transit_line_t, stop_count),
    OFFSET(sc3k_transit_line_t, transit_mode),
    OFFSET(sc3k_transit_line_t, headway_budget_pct),
    OFFSET(sc3k_transit_line_t, owner_player),
    OFFSET(sc3k_transit_line_t, line_color_rgba),
    SIZE(sc3k_trade_contract_t),
    OFFSET(sc3k_trade_contract_t, contract_id),
    OFFSET(sc3k_trade_contract_t, seller_player),
    OFFSET(sc3k_trade_contract_t, buyer_player),
    OFFSET(sc3k_trade_contract_t, required_pipe_mask),
    OFFSET(sc3k_trade_contract_t, resource_type),
    OFFSET(sc3k_trade_contract_t, stance),
    OFFSET(sc3k_trade_contract_t, breaker_open),
    OFFSET(sc3k_trade_contract_t, max_units_per_month),
    OFFSET(sc3k_trade_contract_t, price_per_unit),
    OFFSET(sc3k_trade_contract_t, cancellation_penalty),
    SIZE(sc3k_player_attach_req_t),
    OFFSET(sc3k_player_attach_req_t, joining_player_slot),
    OFFSET(sc3k_player_attach_req_t, target_neighbor_slot),
    OFFSET(sc3k_player_attach_req_t, attach_direction),
    OFFSET(sc3k_player_attach_req_t, anchor_chunk_x),
    OFFSET(sc3k_player_attach_req_t, anchor_chunk_y),
    OFFSET(sc3k_player_attach_req_t, initial_span_chunks),
    OFFSET(sc3k_player_attach_req_t, pad),
    OFFSET(sc3k_player_attach_req_t, mayor_color_rgba),
    SIZE(sc3k_remote_cursor_t),
    OFFSET(sc3k_remote_cursor_t, cursor_tile_x),
    OFFSET(sc3k_remote_cursor_t, cursor_tile_y),
    OFFSET(sc3k_remote_cursor_t, preview_end_x),
    OFFSET(sc3k_remote_cursor_t, preview_end_y),
    OFFSET(sc3k_remote_cursor_t, active_tool_subtype),
    OFFSET(sc3k_remote_cursor_t, player_slot),
    OFFSET(sc3k_remote_cursor_t, is_dragging_preview),
    SIZE(sc3k_route_segment_t),
    OFFSET(sc3k_route_segment_t, from_x),
    OFFSET(sc3k_route_segment_t, from_y),
    OFFSET(sc3k_route_segment_t, to_x),
    OFFSET(sc3k_route_segment_t, to_y),
    OFFSET(sc3k_route_segment_t, volume),
    OFFSET(sc3k_route_segment_t, mode),
    OFFSET(sc3k_route_segment_t, wealth_tier),
    SIZE(sc3k_civic_budget_t),
    OFFSET(sc3k_civic_budget_t, tile_x),
    OFFSET(sc3k_civic_budget_t, tile_y),
    OFFSET(sc3k_civic_budget_t, auto_scale_enabled),
    OFFSET(sc3k_civic_budget_t, funding_percent),
};

static_assert(sizeof(sc3k_tool_command_t) == 16);
static_assert(alignof(sc3k_city_state_t) == 64);

static bool test_abi_layout(sc3k_city_state_t *state_a,
                            sc3k_city_state_t *state_b, sc3k_world_meta_t *meta)
{
    size_t actual[sizeof expected / sizeof expected[0]] = {0};
    const size_t count = sizeof actual / sizeof actual[0];

    CHECK((uintptr_t)state_a % 64 == 0);
    CHECK((uintptr_t)state_b % 64 == 0);
    sc3k_sim_init(state_a, meta, 41, SC3K_RULESET_CLASSIC_3000);
    sc3k_sim_init(state_b, meta, 42, SC3K_RULESET_HYBRID_SC3500);
    uint8_t unchanged = state_a->terrain_height[7][3];
    CHECK(meta->global_seed == 42);
    CHECK(meta->ruleset == SC3K_RULESET_HYBRID_SC3500);
    CHECK(meta->current_tick == 0);
    CHECK(state_a->cadastral_owner[0][0] == SC3K_OWNER_UNCLAIMED);

    state_a->terrain_height[3][7] = 0x5A;
    CHECK(sc3k_abi_test_sizes(state_a, meta, actual, count) == count);
    for (size_t i = 0; i < count; ++i) {
        if (expected[i].value != actual[i]) {
            fprintf(stderr, "%s: C=%zu Ada=%zu\n",
                    expected[i].name, expected[i].value, actual[i]);
            return false;
        }
    }
    for (size_t i = 2; i < 20; ++i) {
        CHECK(actual[i] % 64 == 0);
    }
    CHECK(state_a->terrain_height[3][7] == 0xA5);
    CHECK(state_a->terrain_height[7][3] == unchanged);

    state_a->cadastral_status[0][0] = SC3K_CHUNK_OWNED_ACTIVE;
    state_a->pollution[0][0] = 100;
    state_a->pollution[0][SC3K_CHUNK_SIZE] = 80;
    state_a->land_value[0][SC3K_CHUNK_SIZE] = 37;
    sc3k_sim_step_tick(state_a, state_b, meta);
    CHECK(meta->current_tick == 1);
    CHECK(state_b->terrain_height[3][7] == 0xA5);
    // North and west clamp to the corner, giving a neighbor average of 50.
    CHECK(state_b->pollution[0][0] == 87);
    CHECK(state_b->land_value[0][0] == 85);
    CHECK(state_a->pollution[0][0] == 100);
    CHECK(state_b->cadastral_status[0][1] == SC3K_CHUNK_DORMANT);
    CHECK(state_b->pollution[0][SC3K_CHUNK_SIZE] == 80);
    CHECK(state_b->land_value[0][SC3K_CHUNK_SIZE] == 37);
    CHECK(state_b->cadastral_status[0][0] == SC3K_CHUNK_OWNED_ACTIVE);
    return true;
}

int main(void)
{
    sc3k_city_state_t *state_a = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state_a);
    sc3k_city_state_t *state_b = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state_b);
    sc3k_world_meta_t *meta = malloc(sizeof *meta);
    bool passed = false;

    if (state_a && state_b && meta) {
        adainit();
        passed = test_abi_layout(state_a, state_b, meta);
        adafinal();
    } else {
        fputs("Unable to allocate simulation buffers\n", stderr);
    }

    free(meta);
    free(state_b);
    free(state_a);
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
