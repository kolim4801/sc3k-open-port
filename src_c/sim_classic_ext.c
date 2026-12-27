#include "sc3k_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* Snapshot fields are packed explicitly; no structure padding is transmitted. */
enum { EXT_SNAPSHOT_SIZE = 2209 };

static void ext_put(uint8_t **p, uint32_t v, unsigned n)
{
    for (unsigned i = 0; i < n; ++i) *(*p)++ = (uint8_t)(v >> (8 * i));
}

static uint32_t ext_get(const uint8_t **p, unsigned n)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= (uint32_t)*(*p)++ << (8 * i);
    return v;
}

static void ext_put_float(uint8_t **p, float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof bits);
    ext_put(p, bits, 4);
}

static float ext_get_float(const uint8_t **p)
{
    uint32_t bits = ext_get(p, 4);
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

static size_t signpost_text_len(const sc3k_signpost_t *sign)
{
    size_t len = 0;
    while (len < 31 && sign->text[len]) ++len;
    return len;
}

size_t sc3k_sim_ext_encode_snapshot(const sc3k_sim_ext_t *ext, uint8_t *out, size_t cap)
{
    if (!ext || !out) return 0;
    size_t history_count = ext->history_count > SC3K_HISTORY_MONTHS ? SC3K_HISTORY_MONTHS : ext->history_count;
    size_t history_head = ext->history_head >= SC3K_HISTORY_MONTHS ? SC3K_HISTORY_MONTHS - 1 : ext->history_head;
    size_t size = EXT_SNAPSHOT_SIZE + 10u + history_count * 40u;
    unsigned ref_count = 0;
    unsigned ref_limit = ext->custom_bld_ref_count;
    if (ref_limit > SC3K_MAX_CUSTOM_BLDS) ref_limit = SC3K_MAX_CUSTOM_BLDS;
    for (unsigned i = 0; i < ref_limit; ++i) {
        const sc3k_custom_bld_ref_t *ref = &ext->custom_bld_refs[i];
        const char *end = memchr(ref->filename, '\0', sizeof ref->filename);
        if (ref->occ_id < SC3K_CUSTOM_BLD_BASE ||
            ref->occ_id >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE ||
            !end || end == ref->filename) continue;
        size += 3u + (size_t)(end - ref->filename);
        ++ref_count;
    }
    unsigned historical_count = ext->historical_count;
    if (historical_count > SC3K_MAX_HISTORICAL) historical_count = SC3K_MAX_HISTORICAL;
    unsigned signpost_count = 0;
    size += 2u + (size_t)historical_count * 4u;
    for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i) if (ext->signposts[i].active) {
        ++signpost_count;
        size += 5u + signpost_text_len(&ext->signposts[i]);
    }
    if (cap < size) return 0;
    uint8_t *p = out;
#define PUT(v, n) ext_put(&p, (uint32_t)(v), (n))
    PUT(0x45585453u, 4); PUT(6u, 4);
    PUT(ext->rng_state, 4); PUT(ext->tick_count, 4); PUT(ext->last_month, 2);
    PUT(ext->auto_disasters, 1); PUT(ext->ordinances_mask, 4);
    for (unsigned i = 0; i < 6; ++i) PUT(ext->dept_funding[i], 1);
    PUT(ext->rewards_unlocked_mask, 4); PUT(ext->city_start_year, 4);
    PUT(ext->eq, 1); PUT(ext->le, 1); PUT(ext->aura, 1); PUT(ext->last_month_done, 1);
    PUT(ext->quake_shake_ticks, 2); PUT(ext->last_petition_month, 2);
    for (unsigned i = 0; i < 4; ++i) {
        const sc3k_loan_t *v = &ext->loans[i];
        PUT(v->active, 1); PUT(v->principal, 4); PUT(v->remaining, 4);
        PUT(v->monthly_payment, 4); PUT(v->months_left, 2);
    }
    for (unsigned i = 0; i < 3; ++i) {
        const sc3k_neighbor_deal_t *v = &ext->deals[i];
        PUT(v->resource, 1); PUT(v->mode, 1); PUT(v->monthly_cost, 4); PUT(v->capacity, 4);
    }
    for (unsigned i = 0; i < 8; ++i) {
        const sc3k_dispatch_marker_t *v = &ext->dispatches[i];
        PUT(v->kind, 1); PUT(v->x, 2); PUT(v->y, 2); PUT(v->active, 1);
    }
    const sc3k_scenario_goal_t *s = &ext->scenario;
    PUT(s->active, 1); PUT(s->status, 1);
    memcpy(p, s->title, sizeof s->title); p += sizeof s->title;
    memcpy(p, s->objective, sizeof s->objective); p += sizeof s->objective;
    PUT(s->start_month, 2); PUT(s->time_limit_months, 2);
    uint64_t pop = (uint64_t)s->target_pop, treasury = (uint64_t)s->target_treasury;
    PUT(pop, 4); PUT(pop >> 32, 4); PUT(treasury, 4); PUT(treasury >> 32, 4);
    PUT(s->max_avg_pollution, 1); PUT(s->max_avg_crime, 1); PUT(s->require_no_fires, 1);
    const sc3k_petition_t *q = &ext->petition;
    PUT(q->active, 1); PUT(q->kind, 1);
#define PUTSTR(field) do { memcpy(p, q->field, sizeof q->field); p += sizeof q->field; } while (0)
    PUTSTR(petitioner); PUTSTR(title); PUTSTR(message); PUTSTR(approve_label); PUTSTR(deny_label);
#undef PUTSTR
    PUT(q->aura_approve, 4); PUT(q->aura_deny, 4); PUT(q->cost_approve, 4);
    PUT(ext->tutorial_active, 1); PUT(ext->tutorial_mask, 1);
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
        const sc3k_disaster_node_t *v = &ext->disasters[i];
        PUT(v->kind, 1); PUT(v->x, 2); PUT(v->y, 2);
        ext_put_float(&p, v->fx); ext_put_float(&p, v->fy);
        ext_put_float(&p, v->vx); ext_put_float(&p, v->vy);
        PUT(v->ttl, 2); PUT(v->intensity, 1); PUT(v->active, 1);
    }
    PUT(ref_count, 1);
    for (unsigned i = 0; i < ref_limit; ++i) {
        const sc3k_custom_bld_ref_t *ref = &ext->custom_bld_refs[i];
        const char *end = memchr(ref->filename, '\0', sizeof ref->filename);
        if (ref->occ_id < SC3K_CUSTOM_BLD_BASE ||
            ref->occ_id >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE ||
            !end || end == ref->filename) continue;
        size_t name_len = (size_t)(end - ref->filename);
        PUT(ref->occ_id, 2); PUT(name_len, 1);
        memcpy(p, ref->filename, name_len); p += name_len;
    }
    PUT(historical_count, 1);
    for (unsigned i = 0; i < historical_count; ++i) {
        PUT(ext->historical_x[i], 2); PUT(ext->historical_y[i], 2);
    }
    PUT(signpost_count, 1);
    for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i) {
        const sc3k_signpost_t *sign = &ext->signposts[i];
        if (!sign->active) continue;
        size_t text_len = signpost_text_len(sign);
        PUT(sign->x, 2); PUT(sign->y, 2); PUT(text_len, 1);
        memcpy(p, sign->text, text_len); p += text_len;
    }
    PUT(ext->last_milestone_year, 4); PUT(ext->pop_milestone_tier, 1);
    PUT(ext->business_deals_mask & 31u, 1);
    PUT(history_count, 2); PUT(history_head, 2);
    for (size_t i = 0; i < history_count; ++i) {
        const sc3k_history_point_t *h = &ext->history[(history_head + SC3K_HISTORY_MONTHS - history_count + i) % SC3K_HISTORY_MONTHS];
        uint64_t value = (uint64_t)h->pop;
        PUT(value, 4); PUT(value >> 32, 4);
        value = (uint64_t)h->treasury;
        PUT(value, 4); PUT(value >> 32, 4);
        value = (uint64_t)h->cashflow;
        PUT(value, 4); PUT(value >> 32, 4);
        PUT(h->demand_r, 1); PUT(h->demand_c, 1); PUT(h->demand_i, 1);
        PUT(h->pollution, 1); PUT(h->crime, 1); PUT(h->land_value, 1); PUT(h->traffic, 1);
        PUT(h->power_pct, 1); PUT(h->water_pct, 1); PUT(h->eq, 1); PUT(h->le, 1);
        PUT(h->aura, 1); PUT(h->garbage_tons, 4);
    }
#undef PUT
    return (size_t)(p - out);
}

bool sc3k_sim_ext_decode_snapshot(sc3k_sim_ext_t *ext, const uint8_t *data, size_t len, uint16_t map_size)
{
    if (!ext || !data || len < EXT_SNAPSHOT_SIZE || !map_size || map_size > SC3K_MAX_SIZE) return false;
    const uint8_t *p = data;
#define GET(n) ext_get(&p, (n))
    if (GET(4) != 0x45585453u) return false;
    unsigned version = GET(4);
    if (version != 4u && version != 5u && version != 6u) return false;
    sc3k_sim_ext_t tmp = *ext;
    tmp.rng_state = GET(4); tmp.tick_count = GET(4); tmp.last_month = (uint16_t)GET(2);
    tmp.auto_disasters = GET(1) != 0; tmp.ordinances_mask = GET(4);
    for (unsigned i = 0; i < 6; ++i) { unsigned v = GET(1); tmp.dept_funding[i] = (uint8_t)(v > 120 ? 120 : v); }
    tmp.rewards_unlocked_mask = GET(4); tmp.city_start_year = GET(4);
    tmp.eq = (uint8_t)GET(1); tmp.le = (uint8_t)GET(1); tmp.aura = (int8_t)GET(1);
    tmp.last_month_done = GET(1) != 0; tmp.quake_shake_ticks = (uint16_t)GET(2);
    tmp.last_petition_month = (uint16_t)GET(2);
    for (unsigned i = 0; i < 4; ++i) {
        sc3k_loan_t *v = &tmp.loans[i];
        v->active = GET(1) != 0; v->principal = (int32_t)GET(4); v->remaining = (int32_t)GET(4);
        v->monthly_payment = (int32_t)GET(4); v->months_left = (uint16_t)GET(2);
    }
    for (unsigned i = 0; i < 3; ++i) {
        sc3k_neighbor_deal_t *v = &tmp.deals[i];
        v->resource = (uint8_t)GET(1); v->mode = (uint8_t)GET(1);
        v->monthly_cost = (int32_t)GET(4); v->capacity = (int32_t)GET(4);
    }
    for (unsigned i = 0; i < 8; ++i) {
        sc3k_dispatch_marker_t *v = &tmp.dispatches[i];
        v->kind = (uint8_t)GET(1); v->x = (uint16_t)GET(2); v->y = (uint16_t)GET(2); v->active = GET(1) != 0;
    }
    sc3k_scenario_goal_t *s = &tmp.scenario;
    s->active = GET(1) != 0; s->status = (uint8_t)GET(1);
    if (s->status > 2) s->status = 2;
    memcpy(s->title, p, sizeof s->title); p += sizeof s->title; s->title[sizeof s->title - 1] = 0;
    memcpy(s->objective, p, sizeof s->objective); p += sizeof s->objective; s->objective[sizeof s->objective - 1] = 0;
    s->start_month = (uint16_t)GET(2); s->time_limit_months = (uint16_t)GET(2);
    uint64_t pop = GET(4); pop |= (uint64_t)GET(4) << 32;
    uint64_t treasury = GET(4); treasury |= (uint64_t)GET(4) << 32;
    s->target_pop = (int64_t)pop; s->target_treasury = (int64_t)treasury;
    s->max_avg_pollution = (uint8_t)GET(1); s->max_avg_crime = (uint8_t)GET(1);
    s->require_no_fires = GET(1) != 0;
    sc3k_petition_t *q = &tmp.petition;
    q->active = GET(1) != 0; q->kind = (uint8_t)GET(1);
    if (q->kind > 4) q->kind = 4;
#define GETSTR(field) do { memcpy(q->field, p, sizeof q->field); p += sizeof q->field; q->field[sizeof q->field - 1] = '\0'; } while (0)
    GETSTR(petitioner); GETSTR(title); GETSTR(message); GETSTR(approve_label); GETSTR(deny_label);
#undef GETSTR
    q->aura_approve = (int32_t)GET(4); q->aura_deny = (int32_t)GET(4); q->cost_approve = (int32_t)GET(4);
    tmp.tutorial_active = GET(1) != 0; tmp.tutorial_mask = (uint8_t)GET(1);
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
        sc3k_disaster_node_t *v = &tmp.disasters[i];
        v->kind = (uint8_t)GET(1); v->x = (uint16_t)GET(2); v->y = (uint16_t)GET(2);
        v->fx = ext_get_float(&p); v->fy = ext_get_float(&p);
        v->vx = ext_get_float(&p); v->vy = ext_get_float(&p);
        v->ttl = (uint16_t)GET(2); v->intensity = (uint8_t)GET(1); v->active = GET(1) != 0;
        if (!v->active || v->kind < 1 || v->kind > SC3K_DISASTER_LOCUSTS || v->x >= map_size || v->y >= map_size ||
            !isfinite(v->fx) || !isfinite(v->fy) || !isfinite(v->vx) || !isfinite(v->vy) ||
            v->fx < 0.0f || v->fy < 0.0f || v->fx >= (float)map_size || v->fy >= (float)map_size ||
            fabsf(v->vx) > 16.0f || fabsf(v->vy) > 16.0f) memset(v, 0, sizeof *v);
    }
    unsigned ref_count = GET(1);
    if (ref_count > SC3K_MAX_CUSTOM_BLDS) return false;
    memset(tmp.custom_bld_refs, 0, sizeof tmp.custom_bld_refs);
    tmp.custom_bld_ref_count = ref_count;
    for (unsigned i = 0; i < ref_count; ++i) {
        if (len - (size_t)(p - data) < 3u) return false;
        unsigned occ = GET(2), name_len = GET(1);
        if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE ||
            name_len == 0 || name_len >= 48 || len - (size_t)(p - data) < name_len) return false;
        for (unsigned j = 0; j < i; ++j)
            if (tmp.custom_bld_refs[j].occ_id == occ) return false;
        tmp.custom_bld_refs[i].occ_id = (uint16_t)occ;
        memcpy(tmp.custom_bld_refs[i].filename, p, name_len);
        tmp.custom_bld_refs[i].filename[name_len] = '\0';
        p += name_len;
    }
    memset(tmp.signposts, 0, sizeof tmp.signposts);
    tmp.historical_count = 0;
    if (version >= 6) {
        if (len - (size_t)(p - data) < 1u) return false;
        unsigned count = GET(1);
        if (count > SC3K_MAX_HISTORICAL || len - (size_t)(p - data) < (size_t)count * 4u) return false;
        for (unsigned i = 0; i < count; ++i) {
            unsigned x = GET(2), y = GET(2);
            if (x >= map_size || y >= map_size) return false;
            tmp.historical_x[i] = (uint16_t)x; tmp.historical_y[i] = (uint16_t)y;
        }
        tmp.historical_count = (uint8_t)count;
        if (len - (size_t)(p - data) < 1u) return false;
        count = GET(1);
        if (count > SC3K_MAX_SIGNPOSTS) return false;
        for (unsigned i = 0; i < count; ++i) {
            if (len - (size_t)(p - data) < 5u) return false;
            unsigned x = GET(2), y = GET(2), text_len = GET(1);
            if (x >= map_size || y >= map_size || text_len > 31 ||
                len - (size_t)(p - data) < text_len || memchr(p, 0, text_len)) return false;
            sc3k_signpost_t *sign = &tmp.signposts[i];
            sign->x = (uint16_t)x; sign->y = (uint16_t)y; sign->active = true;
            memcpy(sign->text, p, text_len); sign->text[text_len] = '\0'; p += text_len;
        }
    }
    tmp.last_milestone_year = tmp.city_start_year;
    tmp.pop_milestone_tier = 0;
    if (len - (size_t)(p - data) < (version >= 6 ? 10u : version >= 5 ? 5u : 4u)) return false;
    if (version >= 6) {
        tmp.last_milestone_year = GET(4);
        tmp.pop_milestone_tier = (uint8_t)GET(1);
    }
    tmp.business_deals_mask = version >= 5 ? (uint8_t)(GET(1) & 31u) : 0;
    unsigned history_count = GET(2), history_head = GET(2);
    if (history_count > SC3K_HISTORY_MONTHS || history_head >= SC3K_HISTORY_MONTHS ||
        len - (size_t)(p - data) != (size_t)history_count * 40u) return false;
    tmp.history_count = history_count; tmp.history_head = history_head;
    memset(tmp.history, 0, sizeof tmp.history);
    for (unsigned i = 0; i < history_count; ++i) {
        sc3k_history_point_t *h = &tmp.history[(history_head + SC3K_HISTORY_MONTHS - history_count + i) % SC3K_HISTORY_MONTHS];
        uint64_t value = GET(4); value |= (uint64_t)GET(4) << 32; h->pop = (int64_t)value;
        value = GET(4); value |= (uint64_t)GET(4) << 32; h->treasury = (int64_t)value;
        value = GET(4); value |= (uint64_t)GET(4) << 32; h->cashflow = (int64_t)value;
        h->demand_r = (int8_t)GET(1); h->demand_c = (int8_t)GET(1); h->demand_i = (int8_t)GET(1);
        h->pollution = (uint8_t)GET(1); h->crime = (uint8_t)GET(1);
        h->land_value = (uint8_t)GET(1); h->traffic = (uint8_t)GET(1);
        h->power_pct = (uint8_t)GET(1); h->water_pct = (uint8_t)GET(1);
        h->eq = (uint8_t)GET(1); h->le = (uint8_t)GET(1); h->aura = (int8_t)GET(1);
        h->garbage_tons = GET(4);
    }
    if ((size_t)(p - data) != len) return false;
#undef GET
    *ext = tmp;
    return true;
}

static bool is_power_source(uint16_t id)
{
    return (id >= 0x00c8u && id <= 0x00cfu) || id == 0x1388u ||
        id == 0x272du || (id >= 0x2700u && id <= 0x272fu) ||
        (id >= 0x0100u && id <= 0x011fu) || (id >= 0x0200u && id <= 0x021fu) ||
        id == 0x0047u || id == 0x0e01u || id == 0x3001u;
}

static uint32_t power_source_capacity(uint16_t id, bool is_classic)
{
    if (!is_classic) return is_power_source(id) ? 1000u : 0u;
    switch (id) {
    case 0x00c8u: return 6000u;  /* Coal */
    case 0x00c9u: return 7000u;  /* Oil */
    case 0x00cau: return 3000u;  /* Gas */
    case 0x00cbu: return 16000u; /* Nuclear */
    case 0x00ccu: return 200u;   /* Wind */
    case 0x00cdu: return 5000u;  /* Solar */
    case 0x00ceu: return 14000u; /* Microwave */
    case 0x00cfu: return 50000u; /* Fusion */
    case 0x00e4u: return 5000u;  /* Waste-to-Energy */
    default: return is_power_source(id) ? 1000u : 0u;
    }
}

static bool is_water_source(uint16_t id)
{
    return id == 0x3002u || (id >= 0x00eau && id <= 0x00f4u) ||
        id == 0x1398u || (id >= 0x2d58u && id <= 0x2d75u) ||
        (id >= 0x2730u && id <= 0x273fu);
}

static bool is_developed_tile(uint8_t zt, uint16_t id)
{
    return (zt >= 1u && zt <= 3u && id != 0u) || zt == SC3K_ZONE_FOOTPRINT;
}

static const sc3k_ordinance_def_t ordinances[SC3K_ORDINANCE_COUNT] = {
    {"Power Conservation", "Reduce electricity consumption.", 2, 0, 0, 0, 0, 0, 0, -10, 0},
    {"Water Conservation", "Reduce water consumption.", 2, 0, 0, 0, 0, 0, 0, 0, -10},
    {"Clean Air Act", "Reduce air pollution.", 5, -8, 0, 0, 1, 1, 0, 0, 0},
    {"Trash Presort", "Reduce waste through sorting.", 3, 0, 0, 0, 0, 0, -8, 0, 0},
    {"Tire Recycling", "Recycle discarded tires.", 2, -2, 0, 0, 0, 0, -4, 0, 0},
    {"Paper Reduction", "Reduce paper waste.", 2, 0, 0, 0, 0, 0, -4, 0, 0},
    {"Junior Sports", "Provide youth sports programs.", 4, 0, -3, 1, 1, 1, 0, 0, 0},
    {"Neighborhood Watch", "Support community safety.", 3, 0, -5, 0, 0, 1, 0, 0, 0},
    {"Pro-Reading Campaign", "Promote literacy.", 3, 0, 0, 4, 0, 1, 0, 0, 0},
    {"Free Clinics", "Provide community health care.", 6, 0, 0, 0, 4, 1, 0, 0, 0},
    {"CPR Training", "Teach emergency first aid.", 2, 0, 0, 0, 2, 0, 0, 0, 0},
    {"Shuttle Service", "Offer public shuttle service.", 4, -2, 0, 0, 0, 1, 0, 0, 0},
    {"Parking Fines", "Collect fines for parking violations.", -3, 0, 0, 0, 0, -1, 0, 0, 0},
    {"Legalized Gambling", "Tax gambling establishments.", -6, 0, 5, 0, 0, -1, 0, 0, 0},
    {"Tourism Promotion", "Promote the city to visitors.", 4, 0, 0, 0, 0, 2, 0, 0, 0},
    {"Tourist Trap", "Collect revenue from visitors.", -4, 0, 1, 0, 0, -1, 0, 0, 0},
    {"Conservation Corps", "Fund environmental projects.", 4, -4, 0, 1, 0, 2, -2, 0, 0},
    {"Ind. Pollutant Fee", "Charge industrial polluters.", -4, -3, 0, 0, 0, 0, 0, 0, 0},
    {"Nuclear Free Zone", "Discourage nuclear power.", 2, -2, 0, 0, 1, 1, 0, 0, 0},
    {"Homeless Shelter", "Provide shelter and support.", 5, 0, -2, 0, 1, 2, 0, 0, 0},
    {"Youth Curfew", "Reduce youth crime at minor aura cost.", 2, 0, -4, 0, 0, -1, 0, 0, 0},
    {"Carpool Incentive", "Encourage carpooling to cut smog.", 3, -4, 0, 0, 0, 1, 0, 0, 0}
};

static const sc3k_business_deal_def_t business_deals[SC3K_BUSINESS_DEAL_COUNT] = {
    {"Casino Row", 300, 6, 0, -2}, {"Max Security Prison", 250, 4, 0, -4},
    {"Toxic Waste Plant", 400, 0, 10, -5}, {"Military Base", 350, 2, 4, -3},
    {"GigaMall", 450, 3, 5, -1}
};
const sc3k_business_deal_def_t *sc3k_sim_ext_get_business_deal_def(unsigned idx) { return idx < SC3K_BUSINESS_DEAL_COUNT ? &business_deals[idx] : NULL; }
void sc3k_sim_ext_toggle_business_deal(sc3k_sim_ext_t *ext, unsigned idx) { if (ext && idx < SC3K_BUSINESS_DEAL_COUNT) ext->business_deals_mask ^= (uint8_t)(1u << idx); }
int64_t sc3k_sim_ext_business_deal_monthly_income(const sc3k_sim_ext_t *ext) {
    int64_t total = 0;
    if (ext) for (unsigned i = 0; i < SC3K_BUSINESS_DEAL_COUNT; ++i) if (ext->business_deals_mask & (1u << i)) total += business_deals[i].monthly_income;
    return total;
}

const sc3k_ordinance_def_t *sc3k_sim_ext_get_ordinance_def(unsigned idx)
{
    return idx < SC3K_ORDINANCE_COUNT ? &ordinances[idx] : NULL;
}

int64_t sc3k_sim_ext_ordinance_monthly_net(const sc3k_sim_ext_t *ext, int64_t pop)
{
    if (!ext) return 0;
    if (pop < 1000) pop = 1000;
    __int128 net = 0;
    for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i)
        if (ext->ordinances_mask & (UINT32_C(1) << i))
            net -= (__int128)ordinances[i].cost_per_1k * pop / 1000;
    if (net > INT64_MAX) return INT64_MAX;
    if (net < INT64_MIN) return INT64_MIN;
    return (int64_t)net;
}

void sc3k_sim_ext_init(sc3k_sim_ext_t *ext, uint32_t seed, uint32_t start_year)
{
    if (!ext) return;
    memset(ext, 0, sizeof(*ext));
    ext->rng_state = seed ? seed : UINT32_C(0x5c300001);
    ext->city_start_year = start_year ? start_year : 2000;
    ext->last_milestone_year = ext->city_start_year;
    for (unsigned i = 0; i < SC3K_DEPT_COUNT; ++i) ext->dept_funding[i] = 100;
    for (unsigned i = 0; i < SC3K_DEAL_COUNT; ++i) ext->deals[i].resource = (uint8_t)i;
    ext->eq = 65;
    ext->le = 68;
}

void sc3k_sim_ext_reset(sc3k_sim_ext_t *ext, uint32_t seed, uint32_t start_year)
{
    sc3k_sim_ext_init(ext, seed, start_year);
}

static void mark_chunk_dirty(sc3k_city_state_t *city, unsigned x, unsigned z)
{
    unsigned bit = (z / SC3K_CHUNK_SIZE) * SC3K_GRID_CHUNKS + x / SC3K_CHUNK_SIZE;
    city->chunk_dirty_bits[bit / 64] |= UINT64_C(1) << (bit % 64);
}

void sc3k_sim_ext_capture_custom_blds(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, const sc3k_assets_t *assets)
{
    if (!ext || !city || !assets) return;
    ext->custom_bld_ref_count = 0;
    for (unsigned z = 0; z < SC3K_MAX_SIZE; ++z) for (unsigned x = 0; x < SC3K_MAX_SIZE; ++x) {
        uint16_t occ = city->building_id[z][x];
        if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE) continue;
        unsigned i = 0;
        while (i < ext->custom_bld_ref_count && ext->custom_bld_refs[i].occ_id != occ) ++i;
        if (i < ext->custom_bld_ref_count || i >= SC3K_MAX_CUSTOM_BLDS) continue;
        sc3k_custom_bld_ref_t *ref = &ext->custom_bld_refs[i];
        if (sc3k_assets_custom_bld_filename(assets, occ, ref->filename, sizeof(ref->filename))) {
            ref->occ_id = occ;
            ++ext->custom_bld_ref_count;
        }
    }
}

static void destroy_footprint_size(const sc3k_city_state_t *city, const sc3k_assets_t *assets,
                                   unsigned x, unsigned z, unsigned *tx, unsigned *tz);

static bool is_covered_by_other_anchor(const sc3k_city_state_t *city, const sc3k_assets_t *assets,
                                       unsigned x, unsigned z, unsigned skip_x, unsigned skip_z)
{
    for (unsigned dz = 0; dz < 15 && dz <= z; ++dz)
        for (unsigned dx = 0; dx < 15 && dx <= x; ++dx) {
            unsigned a = x - dx, b = z - dz, w, h;
            if ((a == skip_x && b == skip_z) || !city->building_id[b][a]) continue;
            destroy_footprint_size(city, assets, a, b, &w, &h);
            if (dx < w && dz < h) return true;
        }
    return false;
}

void sc3k_sim_ext_remap_custom_blds(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, const sc3k_assets_t *assets)
{
    if (!ext || !city) return;
    bool present = false;
    unsigned count = ext->custom_bld_ref_count;
    if (count > SC3K_MAX_CUSTOM_BLDS) count = SC3K_MAX_CUSTOM_BLDS;
    uint16_t old_ids[SC3K_MAX_CUSTOM_BLDS], new_ids[SC3K_MAX_CUSTOM_BLDS];
    for (unsigned i = 0; i < count; ++i) {
        uint16_t occ = ext->custom_bld_refs[i].occ_id;
        old_ids[i] = 0;
        new_ids[i] = 0;
        if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE) continue;
        bool duplicate = false;
        for (unsigned j = 0; j < i; ++j) if (old_ids[j] == occ) { duplicate = true; break; }
        if (duplicate) continue;
        old_ids[i] = occ;
        new_ids[i] = assets ? sc3k_assets_find_custom_bld_by_filename(assets, ext->custom_bld_refs[i].filename) : 0;
    }
    for (unsigned z = 0; z < SC3K_MAX_SIZE; ++z) for (unsigned x = 0; x < SC3K_MAX_SIZE; ++x) {
        uint16_t occ = city->building_id[z][x];
        if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE) continue;
        present = true;
        uint16_t mapped = 0;
        for (unsigned i = 0; i < count; ++i) if (occ == old_ids[i]) {
            mapped = new_ids[i];
            break;
        }
        if (occ != mapped) {
            city->building_id[z][x] = mapped;
            mark_chunk_dirty(city, x, z);
            if (!mapped && city->zone_type[z][x] == SC3K_ZONE_FOOTPRINT) {
                city->zone_type[z][x] = 0;
                city->wealth_tier[z][x] = 0;
            }
        }
    }
    if (assets && present) {
        for (unsigned z = 0; z < SC3K_MAX_SIZE; ++z) for (unsigned x = 0; x < SC3K_MAX_SIZE; ++x) {
            uint16_t occ = city->building_id[z][x];
            if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE) continue;
            unsigned i = 0;
            while (i < count && new_ids[i] != occ) ++i;
            if (i == count) continue;
            unsigned w, h;
            bool valid = true;
            destroy_footprint_size(city, assets, x, z, &w, &h);
            for (unsigned dz = 0; dz < h && valid; ++dz) for (unsigned dx = 0; dx < w; ++dx) {
                unsigned nx = x + dx, nz = z + dz;
                if (nx >= SC3K_MAX_SIZE || nz >= SC3K_MAX_SIZE ||
                    city->cadastral_status[nz / SC3K_CHUNK_SIZE][nx / SC3K_CHUNK_SIZE] != SC3K_CHUNK_OWNED_ACTIVE ||
                    ((dx || dz) && (city->building_id[nz][nx] || city->road_flags[nz][nx] ||
                     (city->utility_mask[nz][nx] & (SC3K_UTILITY_WATER_TILE | SC3K_UTILITY_RAIL)) ||
                     (city->zone_type[nz][nx] && city->zone_type[nz][nx] != SC3K_ZONE_FOOTPRINT) ||
                     is_covered_by_other_anchor(city, assets, nx, nz, x, z)))) {
                    valid = false;
                    break;
                }
            }
            if (!valid) {
                city->building_id[z][x] = 0;
                mark_chunk_dirty(city, x, z);
                continue;
            }
            for (unsigned dz = 0; dz < h; ++dz) for (unsigned dx = 0; dx < w; ++dx) if (dx || dz) {
                city->zone_type[z + dz][x + dx] = SC3K_ZONE_FOOTPRINT;
                city->wealth_tier[z + dz][x + dx] = 0;
                mark_chunk_dirty(city, x + dx, z + dz);
            }
        }
    }
    if (assets) {
        for (unsigned z = 0; z < SC3K_MAX_SIZE; ++z) for (unsigned x = 0; x < SC3K_MAX_SIZE; ++x) {
            if (city->building_id[z][x] || city->zone_type[z][x] != SC3K_ZONE_FOOTPRINT) continue;
            if (!is_covered_by_other_anchor(city, assets, x, z, SC3K_MAX_SIZE, SC3K_MAX_SIZE)) {
                city->zone_type[z][x] = 0;
                city->wealth_tier[z][x] = 0;
                mark_chunk_dirty(city, x, z);
            }
        }
    }
    ext->custom_bld_ref_count = 0;
    for (unsigned i = 0; i < count; ++i) if (new_ids[i]) {
        sc3k_custom_bld_ref_t ref = ext->custom_bld_refs[i];
        ref.occ_id = new_ids[i];
        ext->custom_bld_refs[ext->custom_bld_ref_count++] = ref;
    }
}

bool sc3k_sim_ext_is_historical(const sc3k_sim_ext_t *ext, uint16_t x, uint16_t y)
{
    if (!ext) return false;
    for (unsigned i = 0; i < ext->historical_count; ++i)
        if (ext->historical_x[i] == x && ext->historical_y[i] == y) return true;
    return false;
}

bool sc3k_sim_ext_toggle_historical(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y)
{
    if (!ext) return false;
    for (unsigned i = 0; i < ext->historical_count; ++i) {
        if (ext->historical_x[i] == x && ext->historical_y[i] == y) {
            --ext->historical_count;
            ext->historical_x[i] = ext->historical_x[ext->historical_count];
            ext->historical_y[i] = ext->historical_y[ext->historical_count];
            return false;
        }
    }
    if (ext->historical_count >= SC3K_MAX_HISTORICAL) return false;
    ext->historical_x[ext->historical_count] = x;
    ext->historical_y[ext->historical_count++] = y;
    return true;
}

bool sc3k_sim_ext_set_signpost(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y, const char *text)
{
    if (!ext || !text || !text[0] || x >= SC3K_MAX_SIZE || y >= SC3K_MAX_SIZE) return false;
    sc3k_signpost_t *slot = NULL;
    for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i) {
        sc3k_signpost_t *s = &ext->signposts[i];
        if (s->active && s->x == x && s->y == y) { slot = s; break; }
        if (!s->active && !slot) slot = s;
    }
    if (!slot) return false;
    slot->x = x; slot->y = y; slot->active = true;
    size_t len = 0;
    while (len < sizeof(slot->text) - 1 && text[len]) ++len;
    memmove(slot->text, text, len);
    slot->text[len] = '\0';
    return true;
}

bool sc3k_sim_ext_remove_signpost(sc3k_sim_ext_t *ext, uint16_t x, uint16_t y)
{
    if (!ext || x >= SC3K_MAX_SIZE || y >= SC3K_MAX_SIZE) return false;
    for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i)
        if (ext->signposts[i].active && ext->signposts[i].x == x && ext->signposts[i].y == y) {
            ext->signposts[i].active = false;
            return true;
        }
    return false;
}

static void destroy_cell(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, unsigned x, unsigned z)
{
    if (sc3k_sim_ext_is_historical(ext, (uint16_t)x, (uint16_t)z))
        sc3k_sim_ext_toggle_historical(ext, (uint16_t)x, (uint16_t)z);
    city->building_id[z][x] = 0;
    city->road_flags[z][x] = 0;
    city->zone_type[z][x] = 0;
    city->wealth_tier[z][x] = 0;
    city->utility_mask[z][x] &= (uint8_t)(SC3K_UTILITY_WATER_TILE | 4u | SC3K_UTILITY_SUBWAY);
    city->built_month_stamp[z][x] = UINT16_MAX;
    mark_chunk_dirty(city, x, z);
    meta->network_graph_dirty = 1;
}

static void destroy_footprint_size(const sc3k_city_state_t *city, const sc3k_assets_t *assets,
                                   unsigned x, unsigned z,
                                   unsigned *tx, unsigned *tz)
{
    uint8_t fx = 1, fz = 1;
    if (assets) sc3k_assets_get_occupant_footprint(assets, city->building_id[z][x], &fx, &fz);
    *tx = fx < 1 ? 1 : fx > 15 ? 15 : fx;
    *tz = fz < 1 ? 1 : fz > 15 ? 15 : fz;
    if ((city->utility_mask[z][x] >> SC3K_UTILITY_ROT_SHIFT) & 1u) {
        unsigned tmp = *tx;
        *tx = *tz;
        *tz = tmp;
    }
}

static void destroy_tile(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta,
                         const sc3k_assets_t *assets, unsigned x, unsigned z)
{
    unsigned ax = x, az = z, tx = 1, tz = 1;
    if (!city->building_id[z][x] && city->zone_type[z][x] == SC3K_ZONE_FOOTPRINT) {
        bool found = false;
        for (unsigned dz = 0; dz < 15 && dz <= z && !found; ++dz)
            for (unsigned dx = 0; dx < 15 && dx <= x; ++dx) {
                unsigned a = x - dx, b = z - dz, w, h;
                if (!city->building_id[b][a]) continue;
                destroy_footprint_size(city, assets, a, b, &w, &h);
                if (dx < w && dz < h) { ax = a; az = b; tx = w; tz = h; found = true; break; }
            }
    } else if (city->building_id[z][x]) {
        destroy_footprint_size(city, assets, x, z, &tx, &tz);
    }
    for (unsigned dz = 0; dz < tz && az + dz < meta->active_map_size; ++dz)
        for (unsigned dx = 0; dx < tx && ax + dx < meta->active_map_size; ++dx)
            if ((!dx && !dz) || city->zone_type[az + dz][ax + dx] == SC3K_ZONE_FOOTPRINT)
                destroy_cell(ext, city, meta, ax + dx, az + dz);
}

static bool spawn_node(sc3k_sim_ext_t *ext, uint8_t kind, unsigned x, unsigned y,
                       float vx, float vy, uint16_t ttl)
{
    if (kind == SC3K_DISASTER_FIRE || kind == SC3K_DISASTER_RIOT)
        for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i)
            if (ext->disasters[i].active && ext->disasters[i].kind == kind &&
                ext->disasters[i].x == x && ext->disasters[i].y == y)
                return false;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
        if (!ext->disasters[i].active) {
            ext->disasters[i] = (sc3k_disaster_node_t){
                .kind = kind, .x = (uint16_t)x, .y = (uint16_t)y,
                .fx = (float)x, .fy = (float)y, .vx = vx, .vy = vy,
                .ttl = ttl, .intensity = 1, .active = true
            };
            return true;
        }
    }
    return false;
}

bool sc3k_sim_ext_trigger_disaster(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                   sc3k_world_meta_t *meta, sc3k_disaster_kind_t kind,
                                   uint16_t x, uint16_t y)
{
    if (!ext || !city || !meta || kind < SC3K_DISASTER_FIRE ||
        kind > SC3K_DISASTER_LOCUSTS || !meta->active_map_size ||
        meta->active_map_size > SC3K_MAX_SIZE) return false;
    unsigned n = meta->active_map_size;
    if (x >= n) x = (uint16_t)(n - 1);
    if (y >= n) y = (uint16_t)(n - 1);
    const char *headline;
    if (kind == SC3K_DISASTER_EARTHQUAKE) {
        ext->quake_shake_ticks = 30;
        unsigned start = x > 2 ? (unsigned)x - 2 : 0;
        if (n >= 5 && start > n - 5) start = n - 5;
        for (unsigned i = 0; i < 5 && start + i < n; ++i) {
            unsigned z = (unsigned)y + (i / 2);
            if (z >= n) z = n - 1;
            (void)spawn_node(ext, SC3K_DISASTER_FIRE, start + i, z, 0, 0, 40);
        }
        ext->last_sfx_kind = SC3K_SFX_QUAKE;
        headline = "Earthquake strikes the city!";
    } else {
        float vx = 0, vy = 0;
        uint16_t ttl = 40;
        switch (kind) {
        case SC3K_DISASTER_FIRE: ext->last_sfx_kind = SC3K_SFX_SIREN_WARN; headline = "Fire reported!"; break;
        case SC3K_DISASTER_TORNADO: vx = 0.4f; vy = 0.25f; ttl = 60; ext->last_sfx_kind = SC3K_SFX_TORNADO; headline = "Tornado warning!"; break;
        case SC3K_DISASTER_RIOT: ttl = 50; ext->last_sfx_kind = SC3K_SFX_RIOT; headline = "Riot reported!"; break;
        case SC3K_DISASTER_UFO: vx = 0.5f; vy = 0.3f; ttl = 55; ext->last_sfx_kind = SC3K_SFX_UFO; headline = "UFO sighted!"; break;
        case SC3K_DISASTER_WHIRLPOOL: vx = 0.15f; vy = 0.15f; ttl = 55; ext->last_sfx_kind = SC3K_SFX_WHIRLPOOL; headline = "Whirlpool spotted offshore!"; break;
        case SC3K_DISASTER_SPACE_JUNK: ttl = 24; ext->last_sfx_kind = SC3K_SFX_SPACE_JUNK; headline = "Space junk impact reported!"; break;
        case SC3K_DISASTER_LOCUSTS: vx = 0.35f; vy = -0.2f; ttl = 65; ext->last_sfx_kind = SC3K_SFX_LOCUSTS; headline = "Plague of locusts sweeping the city!"; break;
        default: vx = 0.2f; vy = 0.15f; ttl = 70; ext->last_sfx_kind = SC3K_SFX_TOXIC_CLOUD; headline = "Toxic cloud warning!"; break;
        }
        if (!spawn_node(ext, (uint8_t)kind, x, y, vx, vy, ttl)) return false;
    }
    size_t len = strlen(headline);
    memcpy(ext->latest_headline, headline, len + 1);
    return true;
}

bool sc3k_sim_ext_place_dispatch(sc3k_sim_ext_t *ext, uint8_t kind, uint16_t x, uint16_t y)
{
    if (!ext || (kind != 1 && kind != 2)) return false;
    unsigned i = 0;
    while (i < SC3K_MAX_DISPATCHES && ext->dispatches[i].active) ++i;
    if (i == SC3K_MAX_DISPATCHES) {
        memmove(&ext->dispatches[0], &ext->dispatches[1],
                (SC3K_MAX_DISPATCHES - 1) * sizeof(ext->dispatches[0]));
        i = SC3K_MAX_DISPATCHES - 1;
    }
    ext->dispatches[i] = (sc3k_dispatch_marker_t){.kind = kind, .x = x, .y = y, .active = true};
    return true;
}

void sc3k_sim_ext_clear_dispatches(sc3k_sim_ext_t *ext)
{
    if (ext) memset(ext->dispatches, 0, sizeof(ext->dispatches));
}

void sc3k_sim_ext_toggle_ordinance(sc3k_sim_ext_t *ext, unsigned idx)
{
    if (ext && idx < SC3K_ORDINANCE_COUNT) ext->ordinances_mask ^= UINT32_C(1) << idx;
}

bool sc3k_sim_ext_take_loan(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, int32_t amount)
{
    if (!ext || !meta || (amount != 10000 && amount != 25000 && amount != 50000) ||
        meta->players[0].treasury_simoleons > INT64_MAX - amount) return false;
    for (unsigned i = 0; i < SC3K_MAX_LOANS; ++i) {
        if (!ext->loans[i].active) {
            int32_t total = amount + amount * 8 / 100 * 10 / 2;
            ext->loans[i] = (sc3k_loan_t){true, amount, total, total / 120, 120};
            meta->players[0].treasury_simoleons += amount;
            return true;
        }
    }
    return false;
}

bool sc3k_sim_ext_repay_loan(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, size_t idx)
{
    if (!ext || !meta || idx >= SC3K_MAX_LOANS || !ext->loans[idx].active ||
        ext->loans[idx].remaining < 0 || meta->players[0].treasury_simoleons < ext->loans[idx].remaining) return false;
    meta->players[0].treasury_simoleons -= ext->loans[idx].remaining;
    ext->loans[idx].remaining = 0;
    ext->loans[idx].active = false;
    return true;
}

void sc3k_sim_ext_set_neighbor_deal(sc3k_sim_ext_t *ext, unsigned resource, uint8_t mode)
{
    if (!ext || resource >= SC3K_DEAL_COUNT || mode > 2) return;
    static const int32_t capacities[SC3K_DEAL_COUNT] = {1000, 1000, 1000};
    static const int32_t costs[SC3K_DEAL_COUNT] = {500, 400, 300};
    sc3k_neighbor_deal_t *deal = &ext->deals[resource];
    deal->resource = (uint8_t)resource;
    deal->mode = mode;
    deal->capacity = mode ? capacities[resource] : 0;
    deal->monthly_cost = mode == 1 ? costs[resource] : mode == 2 ? -costs[resource] : 0;
}

void sc3k_sim_ext_set_dept_funding(sc3k_sim_ext_t *ext, unsigned dept, uint8_t pct)
{
    if (ext && dept < SC3K_DEPT_COUNT) ext->dept_funding[dept] = pct > 120 ? 120 : pct;
}

bool sc3k_sim_ext_apply_net_act(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                const sc3k_assets_t *assets, const sc3k_net_sim_ext_act_t *act)
{
    (void)info;
    (void)assets;
    if (!ext || !city || !meta || !act) return false;
    switch (act->op) {
    case SC3K_EXT_ACT_ORDINANCE:
        if (act->arg0 >= SC3K_ORDINANCE_COUNT) return false;
        sc3k_sim_ext_toggle_ordinance(ext, act->arg0);
        return true;
    case SC3K_EXT_ACT_DEPT_FUNDING: {
        if (act->arg0 >= SC3K_DEPT_COUNT || act->arg1 > 1) return false;
        int64_t raw = act->arg1 == 1
            ? (int64_t)ext->dept_funding[act->arg0] + (int64_t)act->value
            : (int64_t)act->value;
        int32_t value = raw < 0 ? 0 : raw > 120 ? 120 : (int32_t)raw;
        sc3k_sim_ext_set_dept_funding(ext, act->arg0, (uint8_t)value);
        return true;
    }
    case SC3K_EXT_ACT_TAKE_LOAN:
        return sc3k_sim_ext_take_loan(ext, meta, act->value);
    case SC3K_EXT_ACT_REPAY_LOAN:
        return sc3k_sim_ext_repay_loan(ext, meta, act->arg0);
    case SC3K_EXT_ACT_SET_DEAL:
        if (act->arg0 >= 10 && act->arg0 < 10 + SC3K_BUSINESS_DEAL_COUNT) { sc3k_sim_ext_toggle_business_deal(ext, act->arg0 - 10); return true; }
        if (act->arg0 >= SC3K_DEAL_COUNT || act->arg1 > 3) return false;
        sc3k_sim_ext_set_neighbor_deal(
            ext, act->arg0,
            act->arg1 == 3 ? (uint8_t)((ext->deals[act->arg0].mode + 1u) % 3u) : act->arg1);
        return true;
    case SC3K_EXT_ACT_DISASTER:
        return sc3k_sim_ext_trigger_disaster(ext, city, meta, (sc3k_disaster_kind_t)act->arg0, act->x, act->y);
    case SC3K_EXT_ACT_DISPATCH:
        return sc3k_sim_ext_place_dispatch(ext, act->arg0, act->x, act->y);
    case SC3K_EXT_ACT_PETITION:
        return sc3k_sim_ext_resolve_petition(ext, meta, act->arg0 != 0);
    default:
        return false;
    }
}

bool sc3k_ui_push_mp_ext(sc3k_ui_state_t *ui, const sc3k_net_sim_ext_act_t *act)
{
    if (ui && act && ui->mp_ext_queue_len < 8) {
        ui->mp_ext_queue[ui->mp_ext_queue_len++] = *act;
        return true;
    }
    return false;
}

static const sc3k_reward_info_t rewards[SC3K_REWARD_COUNT] = {
    {"Mayor's House", 0x00d6, 500, false}, {"City Hall", 0x00d5, 2000, false},
    {"Courthouse", 0x00d7, 5000, false}, {"Country Club", 0x00d9, 10000, false},
    {"Stadium", 0x00da, 20000, false}, {"Stock Exchange", 0x00db, 35000, false},
    {"Space Port", 0x00dc, 75000, false}, {"Performing Arts Center", 0x00d8, 12000, false},
    {"Geyser Park", 0x00d1, 1000, false}, {"University", 0x00d2, 15000, false},
    {"Medical Research Center", 0x00d3, 25000, false}, {"Science Center", 0x00d4, 45000, false}
};

static int clamp_int(int value, int lo, int hi)
{
    return value < lo ? lo : value > hi ? hi : value;
}

static int64_t clamp_i128(__int128 value)
{
    return value > INT64_MAX ? INT64_MAX : value < INT64_MIN ? INT64_MIN : (int64_t)value;
}

bool sc3k_sim_ext_apply_cheat(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const char *code, char *out_msg, size_t out_cap)
{
    if (!ext || !city || !meta || !code) return false;
    const char *msg = "CHEAT ACTIVATED";
    bool ok = true;
    if (!strcasecmp(code, "call cousin vinnie") || !strcasecmp(code, "i am weak"))
        meta->players[0].treasury_simoleons = clamp_i128((__int128)meta->players[0].treasury_simoleons + (!strcasecmp(code, "i am weak") ? 250000 : 50000));
    else if (!strcasecmp(code, "zyxwvu") || !strcasecmp(code, "pay tribute to your king")) ext->rewards_unlocked_mask |= (1u << SC3K_REWARD_COUNT) - 1u;
    else if (!strcasecmp(code, "i love red tape")) { for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i) if (ordinances[i].aura_delta >= 0) ext->ordinances_mask |= 1u << i; }
    else if (!strcasecmp(code, "nerdz rool")) { ext->eq = 150; ext->le = 90; ext->aura = (int8_t)clamp_int(ext->aura + 20, -100, 100); }
    else if (!strcasecmp(code, "ufo swarm") || !strcasecmp(code, "locust swarm")) {
        unsigned n = meta->active_map_size, count = !strcasecmp(code, "ufo swarm") ? 4 : 3;
        if (!n || n > SC3K_MAX_SIZE) ok = false;
        else for (unsigned i = 0; i < count; ++i) if (!sc3k_sim_ext_trigger_disaster(ext, city, meta, count == 4 ? SC3K_DISASTER_UFO : SC3K_DISASTER_LOCUSTS, (uint16_t)((i + 1) * (n - 1) / (count + 1)), (uint16_t)((i + 1) * (n - 1) / (count + 1)))) ok = false;
    } else if (!strcasecmp(code, "reticulating splines")) { msg = "RETICULATING SPLINES"; ext->last_sfx_kind = SC3K_SFX_PETITION_CHEER; }
    else { ok = false; msg = "UNKNOWN CHEAT CODE"; }
    if (out_msg && out_cap) snprintf(out_msg, out_cap, "%s", msg);
    return ok;
}

void sc3k_sim_ext_setup_scenario(sc3k_sim_ext_t *ext, const char *path_or_name, uint16_t cur_month)
{
    if (!ext) return;
    ext->scenario = (sc3k_scenario_goal_t){0};
    ext->tutorial_active = false;
    ext->tutorial_mask = 0;
    if (!path_or_name) return;
    const char *name = path_or_name;
    for (const char *p = path_or_name; *p; ++p)
        if (*p == '/' || *p == '\\') name = p + 1;
    static const char *tutorials[] = {"Tutorial on Getting Started", "Tutorial on Sea and Air", "Tutorial on Transportation"};
    for (unsigned i = 0; i < 3; ++i) {
        size_t len = strlen(tutorials[i]);
        if (!strncasecmp(name, tutorials[i], len) &&
            (name[len] == '\0' || !strcasecmp(name + len, ".SNR"))) {
            ext->tutorial_active = true; ext->scenario.active = true; ext->scenario.start_month = cur_month;
            snprintf(ext->scenario.title, sizeof ext->scenario.title, "%s", tutorials[i]);
            snprintf(ext->scenario.objective, sizeof ext->scenario.objective, "Complete the tutorial checklist.");
            return;
        }
    }
    static const struct {
        const char *name, *objective;
        uint16_t months;
        int64_t pop, treasury;
        uint8_t pollution, crime;
        bool no_fires;
    } goals[] = {
        {"London Fires", "Extinguish all fires and rebuild the city.", 24, 200000, 5000, 0, 0, true},
        {"Criminalville", "Reduce crime and restore the treasury.", 36, 0, 10000, 0, 40, false},
        {"Fall of the Wall", "Grow the city and restore its finances.", 48, 250000, 25000, 0, 0, false},
        {"Frankfurtfest", "Grow the city and build a healthy treasury.", 36, 150000, 50000, 0, 0, false},
        {"Lord of the Locusts", "Recover the population and treasury.", 24, 50000, 15000, 0, 0, false},
        {"Rags To Riches", "Build a treasury of 100,000 simoleons.", 60, 0, 100000, 0, 0, false},
        {"A Better Betterfeld", "Reduce pollution and grow the population.", 48, 120000, 0, 45, 0, false},
        {"Seoul World Cup", "Grow the population and treasury.", 36, 180000, 20000, 0, 0, false},
        {"Separation Anxiety", "Grow the population and treasury.", 48, 100000, 20000, 0, 0, false},
        {"Top of the World", "Grow the population and treasury.", 48, 80000, 25000, 0, 0, false}
    };
    for (size_t i = 0; i < sizeof(goals) / sizeof(goals[0]); ++i) {
        size_t len = strlen(goals[i].name);
        if (strncasecmp(name, goals[i].name, len) ||
            (name[len] != '\0' && strcasecmp(name + len, ".SNR"))) continue;
        sc3k_scenario_goal_t *s = &ext->scenario;
        s->active = true; s->start_month = cur_month; s->time_limit_months = goals[i].months;
        s->target_pop = goals[i].pop; s->target_treasury = goals[i].treasury;
        s->max_avg_pollution = goals[i].pollution; s->max_avg_crime = goals[i].crime;
        s->require_no_fires = goals[i].no_fires;
        snprintf(s->title, sizeof(s->title), "%s", goals[i].name);
        snprintf(s->objective, sizeof(s->objective), "%s", goals[i].objective);
        snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Scenario: %s! Press V for goals.", s->title);
        return;
    }
    for (const char *p = name; *p; ++p) if (strncasecmp(p, "Tutorial", 8) == 0) {
        ext->tutorial_active = true;
        snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Tutorial active! Press V for your checklist.");
        break;
    }
}

void sc3k_sim_ext_setup_scenario_assets(sc3k_sim_ext_t *ext, const char *path_or_name,
                                         uint16_t cur_month, const sc3k_assets_t *assets)
{
    if (!ext) return;
    memset(&ext->scenario, 0, sizeof ext->scenario);
    ext->tutorial_active = false;

    char first_title[sizeof ext->scenario.title] = {0};
    char candidate[sizeof ext->scenario.title] = {0};
    static const struct { uint32_t type_id; const char *name; } scenarios[] = {
        {0xfa47d792u, "A Better Betterfeld"}, {0x3a47d7d3u, "Criminalville"},
        {0xfa47d7e3u, "Fall of the Wall"}, {0xda47d878u, "Frankfurtfest"},
        {0x9a47d7f3u, "London Fires"}, {0x9a47d7feu, "Lord of the Locusts"},
        {0xba47d808u, "Rags To Riches"}, {0xba47d814u, "Seoul World Cup"},
        {0x1a47d81fu, "Separation Anxiety"}, {0x3a4a6724u, "Top of the World"},
        {0xfa47d837u, "Tutorial on Getting Started"}, {0xda47d85bu, "Tutorial on Sea and Air"},
        {0x3a47d82cu, "Tutorial on Transportation"}
    };
    sc3k_archive_t ar;
    size_t plen = path_or_name ? strlen(path_or_name) : 0;
    bool is_snr = plen >= 4 && !strcasecmp(path_or_name + plen - 4, ".SNR");
    if (is_snr && sc3k_archive_open(&ar, path_or_name)) {
        for (size_t i = 0; i < ar.entry_count; ++i) {
            const sc3k_tgi_entry_t *e = &ar.entries[i];
            if (e->group_id != 0x2026960bu || !e->type_id) continue;
            size_t j = 0;
            while (j < sizeof scenarios / sizeof scenarios[0] && scenarios[j].type_id != e->type_id) ++j;
            if (j < sizeof scenarios / sizeof scenarios[0]) {
                sc3k_sim_ext_setup_scenario(ext, scenarios[j].name, cur_month);
                if (assets) {
                    char loc_obj[sizeof ext->scenario.objective] = {0};
                    if (sc3k_assets_get_scenario_string(assets, e->type_id, 1, candidate, sizeof candidate) && candidate[0]) {
                        snprintf(ext->scenario.title, sizeof ext->scenario.title, "%s", candidate);
                        snprintf(ext->latest_headline, sizeof ext->latest_headline, "Scenario: %s! Press V for goals.", ext->scenario.title);
                    }
                    if (sc3k_assets_get_scenario_string(assets, e->type_id, 0, loc_obj, sizeof loc_obj) && loc_obj[0])
                        snprintf(ext->scenario.objective, sizeof ext->scenario.objective, "%s", loc_obj);
                }
                break;
            } else if (assets && sc3k_assets_get_scenario_string(assets, e->type_id, 1, candidate, sizeof candidate) && candidate[0]) {
                if (!first_title[0]) snprintf(first_title, sizeof first_title, "%s", candidate);
                sc3k_sim_ext_setup_scenario(ext, candidate, cur_month);
                if (ext->scenario.active || ext->tutorial_active) {
                    char loc_obj[sizeof ext->scenario.objective] = {0};
                    if (sc3k_assets_get_scenario_string(assets, e->type_id, 0, loc_obj, sizeof loc_obj) && loc_obj[0])
                        snprintf(ext->scenario.objective, sizeof ext->scenario.objective, "%s", loc_obj);
                    break;
                }
            }
        }
        sc3k_archive_close(&ar);
    }

    if (!ext->scenario.active && !ext->tutorial_active)
        sc3k_sim_ext_setup_scenario(ext, path_or_name, cur_month);
    if (!ext->scenario.active && !ext->tutorial_active && first_title[0])
        snprintf(ext->latest_headline, sizeof ext->latest_headline, "Scenario: %s", first_title);
}

void sc3k_sim_ext_start_scenario_events(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta)
{
    if (!ext || !city || !meta || !ext->scenario.active || ext->scenario.status != 0 || ext->tick_count != 0) return;
    sc3k_disaster_kind_t kind = SC3K_DISASTER_NONE;
    if (ext->scenario.time_limit_months > 0) {
        if (ext->scenario.require_no_fires) kind = SC3K_DISASTER_FIRE;
        else if (ext->scenario.max_avg_crime == 40) kind = SC3K_DISASTER_RIOT;
        else if (ext->scenario.target_pop == 50000 && ext->scenario.target_treasury == 15000) kind = SC3K_DISASTER_LOCUSTS;
    } else {
        if (!strcasecmp(ext->scenario.title, "London Fires")) kind = SC3K_DISASTER_FIRE;
        else if (!strcasecmp(ext->scenario.title, "Lord of the Locusts")) kind = SC3K_DISASTER_LOCUSTS;
        else if (!strcasecmp(ext->scenario.title, "Criminalville")) kind = SC3K_DISASTER_RIOT;
    }
    if (kind != SC3K_DISASTER_NONE)
        (void)sc3k_sim_ext_trigger_disaster(ext, city, meta, kind, meta->active_map_size / 2u, meta->active_map_size / 2u);
}

bool sc3k_sim_ext_resolve_petition(sc3k_sim_ext_t *ext, sc3k_world_meta_t *meta, bool approve)
{
    if (!ext || !meta || !ext->petition.active) return false;
    sc3k_petition_t *p = &ext->petition;
    if (approve) {
        if (p->cost_approve > 0 && meta->players[0].treasury_simoleons < p->cost_approve) return false;
        meta->players[0].treasury_simoleons = clamp_i128((__int128)meta->players[0].treasury_simoleons - p->cost_approve);
        if (p->kind == 0) {
            sc3k_tax_matrix_t *t = &meta->players[0].taxes;
            if (t->res_low > 0) --t->res_low;
            if (t->res_med > 0) --t->res_med;
            if (t->res_high > 0) --t->res_high;
        } else if (p->kind == 2) ext->ordinances_mask |= UINT32_C(1) << 2;
        else if (p->kind == 1 || p->kind == 3 || p->kind == 4) {
            unsigned dept = p->kind == 1 ? 3 : p->kind == 3 ? 0 : 4;
            ext->dept_funding[dept] = (uint8_t)clamp_int(ext->dept_funding[dept] + 10, 0, 120);
        }
        int64_t aura = (int64_t)ext->aura + p->aura_approve;
        ext->aura = (int8_t)(aura < -100 ? -100 : aura > 100 ? 100 : aura);
        ext->last_sfx_kind = p->kind == 0 ? SC3K_SFX_TAX_CHEER : SC3K_SFX_PETITION_CHEER;
        snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Petition approved! Citizens are cheering.");
    } else {
        int64_t aura = (int64_t)ext->aura + p->aura_deny;
        ext->aura = (int8_t)(aura < -100 ? -100 : aura > 100 ? 100 : aura);
        ext->last_sfx_kind = p->kind == 0 ? SC3K_SFX_TAX_BOO : SC3K_SFX_PETITION_BOO;
        snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Petition denied. Citizens voiced disapproval.");
    }
    p->active = false;
    return true;
}

void sc3k_sim_ext_update_tutorial(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city)
{
    if (!ext || !city || !ext->tutorial_active) return;
    unsigned n = ext->tutorial_map_size;
    if (n < 64 || n > SC3K_MAX_SIZE) n = 64;
    for (unsigned z = 0; z < n && (ext->tutorial_mask & 15u) != 15u; ++z)
        for (unsigned x = 0; x < n; ++x) {
            uint16_t id = city->building_id[z][x];
            if (city->road_flags[z][x]) ext->tutorial_mask |= 1u << 0;
            if (city->zone_type[z][x] >= 1 && city->zone_type[z][x] <= 3) ext->tutorial_mask |= 1u << 1;
            if (id == 0x3001u || (id >= 0x00c8u && id <= 0x00cfu) || id == 0x1388u ||
                id == 0x0047u || id == 0x0e01u) ext->tutorial_mask |= 1u << 2;
            if (city->utility_mask[z][x] & 4u) ext->tutorial_mask |= 1u << 3;
        }
}

static uint32_t ext_random(sc3k_sim_ext_t *ext)
{
    uint32_t x = ext->rng_state ? ext->rng_state : UINT32_C(0x5c300001);
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return ext->rng_state = x;
}

static bool near_dispatch(const sc3k_sim_ext_t *ext, unsigned x, unsigned z, unsigned kind)
{
    if (!ext) return false;
    for (unsigned i = 0; i < SC3K_MAX_DISPATCHES; ++i) {
        const sc3k_dispatch_marker_t *d = &ext->dispatches[i];
        int64_t dx = (int64_t)x - d->x, dz = (int64_t)z - d->y;
        if (d->active && d->kind == kind && dx * dx + dz * dz <= 36) return true;
    }
    return false;
}

static bool near_station(const sc3k_city_state_t *city, unsigned x, unsigned z, unsigned n)
{
    unsigned x0 = x > 6 ? x - 6 : 0, z0 = z > 6 ? z - 6 : 0;
    unsigned x1 = x + 6 < n ? x + 6 : n - 1, z1 = z + 6 < n ? z + 6 : n - 1;
    for (unsigned y = z0; y <= z1; ++y) for (unsigned a = x0; a <= x1; ++a) {
        int dx = (int)a - (int)x, dz = (int)y - (int)z;
        uint16_t id = city->building_id[y][a];
        if ((id == 0x3004 || id == 0x00d3) && dx * dx + dz * dz <= 36) return true;
    }
    return false;
}

bool sc3k_sim_ext_get_reward_info(const sc3k_sim_ext_t *ext, unsigned idx, sc3k_reward_info_t *out)
{
    if (!ext || !out || idx >= SC3K_REWARD_COUNT) return false;
    *out = rewards[idx];
    out->unlocked = (ext->rewards_unlocked_mask & (UINT32_C(1) << idx)) != 0;
    return true;
}

uint8_t sc3k_sim_ext_fire_hazard_at(const sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, unsigned x, unsigned z)
{
    if (!city || x >= SC3K_MAX_SIZE || z >= SC3K_MAX_SIZE) return 0;
    unsigned zone = city->zone_type[z][x];
    int risk = city->pollution[z][x] / 2;
    if (zone >= 1 && zone <= 3 && city->building_id[z][x]) risk += 100 + city->wealth_tier[z][x] * 12;
    if (city->utility_mask[z][x] & 2) risk -= 35;
    if (near_dispatch(ext, x, z, 1) || near_station(city, x, z, SC3K_MAX_SIZE)) risk -= 70 * (ext ? (int)ext->dept_funding[1] : 100) / 100;
    return (uint8_t)clamp_int(risk, 0, 255);
}

int8_t sc3k_sim_ext_aura_at(const sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, unsigned x, unsigned z)
{
    if (!city || x >= SC3K_MAX_SIZE || z >= SC3K_MAX_SIZE) return 0;
    int aura = (int)city->land_value[z][x] / 3 - (int)city->pollution[z][x] / 3 - (int)city->crime[z][x] / 3;
    unsigned x0 = x > 3 ? x - 3 : 0, z0 = z > 3 ? z - 3 : 0;
    unsigned x1 = x + 3 < SC3K_MAX_SIZE ? x + 3 : SC3K_MAX_SIZE - 1;
    unsigned z1 = z + 3 < SC3K_MAX_SIZE ? z + 3 : SC3K_MAX_SIZE - 1;
    for (unsigned y = z0; y <= z1; ++y) for (unsigned a = x0; a <= x1; ++a) {
        uint16_t id = city->building_id[y][a];
        if (id >= 6 && id <= 13) aura += 2;
        if (city->utility_mask[y][a] & SC3K_UTILITY_WATER_TILE) aura += 2;
        if (id == 0x3005 || id == 0x3006 || (id >= 0x00d1 && id <= 0x00dc && id != 0x00d2 && id != 0x00d3)) aura += 5;
        if (id == 0x3001 || id == 0x00cf) aura -= 15;
    }
    if (ext) {
        aura += ((int)ext->dept_funding[5] - 100) / 10;
        for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i)
            if (ext->ordinances_mask & (UINT32_C(1) << i)) aura += ordinances[i].aura_delta;
        for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
            const sc3k_disaster_node_t *d = &ext->disasters[i];
            int64_t dx = (int64_t)x - d->x, dz = (int64_t)z - d->y;
            if (d->active && dx * dx + dz * dz <= 36) aura -= 20;
        }
    }
    return (int8_t)clamp_int(aura, -100, 100);
}

static uint32_t consolidate_multitile_impl(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                          sc3k_world_meta_t *meta, const sc3k_assets_t *assets,
                                          uint8_t tileset, bool grown_only)
{
    if (!ext || !city || !meta || !assets || !meta->active_map_size || meta->active_map_size > SC3K_MAX_SIZE) return 0;
    unsigned n = meta->active_map_size, count = 0;
    for (unsigned sz = 3; sz >= 2; --sz) {
        for (unsigned z = 0; z + sz <= n && count < 8; ++z) for (unsigned x = 0; x + sz <= n && count < 8; ++x) {
            uint8_t zone = city->zone_type[z][x];
            if (zone < 1 || zone > 3) continue;
            bool valid = true;
            for (unsigned dz = 0; dz < sz && valid; ++dz) for (unsigned dx = 0; dx < sz; ++dx) {
                unsigned a = x + dx, b = z + dz;
                uint8_t u = city->utility_mask[b][a];
                if (sc3k_sim_ext_is_historical(ext, (uint16_t)a, (uint16_t)b) ||
                    city->zone_type[b][a] != zone || !city->building_id[b][a] || city->road_flags[b][a] ||
                    (grown_only && (city->building_id[b][a] < 0x0010u || city->building_id[b][a] > 0x0013u)) ||
                    (u & (SC3K_UTILITY_RAIL | SC3K_UTILITY_WATER_TILE)) || !(u & 1) || city->land_value[b][a] < (sz == 3 ? 120 : 60)) { valid = false; break; }
                uint8_t fx = 0, fz = 0;
                sc3k_assets_get_occupant_footprint(assets, city->building_id[b][a], &fx, &fz);
                if (fx > 1 || fz > 1) { valid = false; break; }
            }
            if (!valid) continue;
            uint16_t occ = sc3k_assets_pick_rci_building(assets, zone, city->wealth_tier[z][x], (uint8_t)sz, tileset, ext_random(ext));
            uint8_t fx = 0, fz = 0;
            sc3k_assets_get_occupant_footprint(assets, occ, &fx, &fz);
            if (!occ || fx != sz || fz != sz) continue;
            for (unsigned dz = 0; dz < sz; ++dz) for (unsigned dx = 0; dx < sz; ++dx) {
                unsigned a = x + dx, b = z + dz;
                if (dx || dz) { city->zone_type[b][a] = SC3K_ZONE_FOOTPRINT; city->building_id[b][a] = 0; }
                unsigned bit = (b / SC3K_CHUNK_SIZE) * SC3K_GRID_CHUNKS + a / SC3K_CHUNK_SIZE;
                city->chunk_dirty_bits[bit / 64] |= UINT64_C(1) << (bit % 64);
            }
            city->building_id[z][x] = occ;
            ++count;
        }
    }
    return count;
}

uint32_t sc3k_sim_ext_consolidate_multitile(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const sc3k_assets_t *assets, uint8_t tileset)
{
    return consolidate_multitile_impl(ext, city, meta, assets, tileset, false);
}

void sc3k_sim_ext_update_advisors(sc3k_sim_ext_t *ext, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta, const sc3k_city_info_t *info)
{
    if (!ext || !city || !meta) return;
    static const char *names[] = {"Constance Lee", "Gus Oddman", "Moe Biehl", "Karen Fawcett", "Maria Montoya", "Randall Shoop", "Sarah Klein"};
    static const char *roles[] = {"Finance", "Utilities", "Transportation", "Environment", "City Planning", "Public Safety", "Health & Education"};
    static const char *messages[7][3] = {
        {"City finances are in good shape.", "Watch spending and strengthen revenue.", "The treasury is in deficit; cut costs or raise revenue."},
        {"Power and water services are steady.", "Utilities need more capacity or maintenance.", "Utility capacity is inadequate; build more supply."},
        {"Traffic is moving smoothly.", "Traffic is building; improve transport links.", "Traffic is gridlocked; expand transit and roads."},
        {"The environment is healthy.", "Pollution or garbage needs attention.", "Pollution or garbage is threatening the city."},
        {"Development is progressing well.", "Consider new zones and city services.", "Development needs power, water and suitable zones."},
        {"Public safety is under control.", "Crime or emergencies need attention.", "Crime or an active disaster demands action."},
        {"Schools and health services are healthy.", "Invest in schools and health care.", "Education and health need urgent funding."}
    };
    const sc3k_history_point_t *h = ext->history_count ? &ext->history[(ext->history_head + SC3K_HISTORY_MONTHS - 1) % SC3K_HISTORY_MONTHS] : NULL;
    int severity[7] = {0};
    int64_t treasury = meta->players[0].treasury_simoleons;
    severity[0] = treasury < 0 ? 2 : treasury < 5000 ? 1 : 0;
    severity[1] = ext->power_brownout || (ext->water_demand && ext->water_capacity < ext->water_demand) ? 2 : ext->power_aging_plants || ext->salt_pumps ? 1 : 0;
    severity[2] = h ? (h->traffic >= 160 ? 2 : h->traffic >= 80 ? 1 : 0) : 0;
    severity[3] = ext->garbage_overflow || (h && h->pollution >= 160) ? 2 : (h && h->pollution >= 80) ? 1 : 0;
    severity[4] = h && h->pop > 0 && (h->power_pct < 50 || h->water_pct < 50) ? 2 : h && h->pop > 0 && (h->power_pct < 80 || h->water_pct < 80) ? 1 : 0;
    severity[5] = h && h->crime >= 160 ? 2 : h && h->crime >= 80 ? 1 : 0;
    bool headline_is_alert = false;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) if (ext->disasters[i].active) { severity[5] = 2; headline_is_alert = true; }
    severity[6] = ext->eq < 40 || ext->le < 55 ? 2 : ext->eq < 60 || ext->le < 65 ? 1 : 0;
    unsigned worst = 0;
    for (unsigned i = 0; i < SC3K_ADVISOR_COUNT; ++i) {
        ext->advisors[i].name = names[i]; ext->advisors[i].role = roles[i]; ext->advisors[i].severity = (uint8_t)severity[i];
        strncpy(ext->advisors[i].message, messages[i][severity[i]], sizeof(ext->advisors[i].message) - 1);
        ext->advisors[i].message[sizeof(ext->advisors[i].message) - 1] = '\0';
        if (severity[i] > severity[worst]) worst = i;
    }
    if (!ext->latest_headline[0] || !headline_is_alert) {
        static const char *headlines[] = {"Treasury counts its pennies", "Power struggle at City Hall", "Commuters take the scenic route", "Citizens demand a breath of fresh air", "City planners draw big plans", "Safety officials sound the alarm", "Students and doctors make the grade"};
        const char *headline = severity[worst] ? headlines[worst] : (info && info->population >= 50000 ? "Big city dreams become reality" : "Mayor reports city humming along");
        strncpy(ext->latest_headline, headline, sizeof(ext->latest_headline) - 1);
        ext->latest_headline[sizeof(ext->latest_headline) - 1] = '\0';
    }
}

static void apply_utility_imports(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                  sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                  uint32_t *powered, uint32_t *watered)
{
    uint32_t prev_p_cap = ext->power_capacity, prev_w_cap = ext->water_capacity;
    bool prev_brownout = ext->power_brownout;
    uint64_t power_total = 0;
    uint32_t water_cap = 0, developed = 0;
    int ord_power_pct = 0, ord_water_pct = 0;
    for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i) if (ext->ordinances_mask & (UINT32_C(1) << i)) {
        ord_power_pct += ordinances[i].power_pct;
        ord_water_pct += ordinances[i].water_pct;
    }
    for (unsigned z = 0; z < meta->active_map_size; ++z) for (unsigned x = 0; x < meta->active_map_size; ++x) {
        uint16_t id = city->building_id[z][x];
        power_total += power_source_capacity(id, meta->ruleset == 0);
        if (is_water_source(id)) water_cap += 1000u;
        if (is_developed_tile(city->zone_type[z][x], id)) ++developed;
    }
    uint32_t power_cap = (uint32_t)(power_total > UINT32_MAX ? UINT32_MAX : power_total);
    unsigned power_factor = (unsigned)clamp_int(100 + ord_power_pct, 50, INT_MAX);
    unsigned water_factor = (unsigned)clamp_int(100 + ord_water_pct, 50, INT_MAX);
    uint32_t *caps[] = {&power_cap, &water_cap};
    uint64_t demands[] = {(uint64_t)developed * power_factor / 100,
                          (uint64_t)developed * water_factor / 100};
    for (unsigned i = 0; i < 2; ++i) {
        const sc3k_neighbor_deal_t *deal = &ext->deals[i];
        if (deal->capacity < 0) continue;
        if (deal->mode == 1) {
            uint64_t supply = (uint64_t)*caps[i] + (uint32_t)deal->capacity;
            *caps[i] = (uint32_t)(supply > UINT32_MAX ? UINT32_MAX : supply);
        } else if (deal->mode == 2 && (uint64_t)*caps[i] >= demands[i] + (uint32_t)deal->capacity) {
            *caps[i] -= (uint32_t)deal->capacity;
        }
    }
    ext->power_capacity = power_cap;
    ext->water_capacity = water_cap;
    ext->power_demand = (uint32_t)((uint64_t)developed * power_factor / 100u);
    ext->water_demand = (uint32_t)((uint64_t)developed * water_factor / 100u);
    ext->power_brownout = ext->power_demand > ext->power_capacity;
    if (ext->power_capacity != prev_p_cap || ext->water_capacity != prev_w_cap || prev_brownout != ext->power_brownout) meta->network_graph_dirty = 1;
    if (prev_p_cap != ext->power_capacity || prev_w_cap != ext->water_capacity ||
        prev_brownout != ext->power_brownout)
        sc3k_sim_ext_update_advisors(ext, city, meta, info);
    uint64_t eff_power_cap = (uint64_t)power_cap * 100u / power_factor;
    uint64_t eff_water_cap = (uint64_t)water_cap * 100u / water_factor;
    int32_t power = ext->deals[0].mode == 1 && ext->deals[0].capacity > 0 ? ext->deals[0].capacity : 0;
    int32_t water = ext->deals[1].mode == 1 && ext->deals[1].capacity > 0 ? ext->deals[1].capacity : 0;
    *powered = *watered = 0;
    for (unsigned z = 0; z < meta->active_map_size; ++z) for (unsigned x = 0; x < meta->active_map_size; ++x) {
        if (!is_developed_tile(city->zone_type[z][x], city->building_id[z][x])) continue;
        if (power && !(city->utility_mask[z][x] & 1)) {
            city->utility_mask[z][x] |= 1;
            mark_chunk_dirty(city, x, z);
            --power;
        }
        if (water && !(city->utility_mask[z][x] & 2)) {
            city->utility_mask[z][x] |= 2;
            mark_chunk_dirty(city, x, z);
            --water;
        }
        *powered += !!(city->utility_mask[z][x] & 1);
        *watered += !!(city->utility_mask[z][x] & 2);
    }
    for (unsigned z = meta->active_map_size; z-- > 0;) for (unsigned x = meta->active_map_size; x-- > 0;) {
        if (!is_developed_tile(city->zone_type[z][x], city->building_id[z][x])) continue;
        uint8_t removed = 0;
        if (*powered > eff_power_cap && (city->utility_mask[z][x] & 1)) {
            removed |= 1;
            --*powered;
        }
        if (*watered > eff_water_cap && (city->utility_mask[z][x] & 2)) {
            removed |= 2;
            --*watered;
        }
        if (removed) {
            city->utility_mask[z][x] &= (uint8_t)~removed;
            mark_chunk_dirty(city, x, z);
        }
    }
}

static void abandon_classic_retail_lots(sc3k_sim_ext_t *ext, sc3k_city_state_t *city,
                                        const sc3k_world_meta_t *meta, const sc3k_assets_t *assets)
{
    if (!assets) return;
    unsigned n = meta->active_map_size;
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        uint16_t occ = city->building_id[z][x];
        unsigned zone = city->zone_type[z][x];
        if (zone < 1 || zone > 3 || occ < 0x0014u || occ >= SC3K_CUSTOM_BLD_BASE ||
            (occ >= 0x00c8u && occ <= 0x00efu) || (occ >= 0x2700u && occ <= 0x273fu) ||
            occ == 0x1388u || (occ >= 0x3000u && occ <= 0x300fu) || city->wealth_tier[z][x] != 0 ||
            is_power_source(occ) || is_water_source(occ) ||
            sc3k_sim_ext_is_historical(ext, (uint16_t)x, (uint16_t)z)) continue;
        bool powered = (city->utility_mask[z][x] & 1u) != 0;
        int demand = zone == 1 ? meta->players[0].demand_res :
                     zone == 2 ? meta->players[0].demand_com : meta->players[0].demand_ind;
        int chance = !powered ? 24 : (demand <= -60 ? clamp_int((-demand - 30) / 12, 1, 24) : 0);
        if (chance <= 0) continue;
        uint32_t h = (uint32_t)meta->current_month_index * 2654435761u ^ ((uint32_t)z << 16) ^
                     (uint32_t)x ^ ((uint32_t)occ * 2246822519u);
        h ^= h >> 13; h *= 1274126177u; h ^= h >> 16;
        if ((int)(h & 255u) >= chance) continue;
        unsigned w, ht;
        destroy_footprint_size(city, assets, x, z, &w, &ht);
        if (x + w > n || z + ht > n) continue;
        city->building_id[z][x] = 0;
        city->wealth_tier[z][x] = 0;
        city->built_month_stamp[z][x] = UINT16_MAX;
        city->utility_mask[z][x] &= (uint8_t)~(3u << SC3K_UTILITY_ROT_SHIFT);
        mark_chunk_dirty(city, x, z);
        for (unsigned dz = 0; dz < ht; ++dz) for (unsigned dx = 0; dx < w; ++dx) {
            if ((dx || dz) && !city->building_id[z + dz][x + dx] &&
                city->zone_type[z + dz][x + dx] == SC3K_ZONE_FOOTPRINT &&
                !is_covered_by_other_anchor(city, assets, x + dx, z + dz, x, z)) {
                city->zone_type[z + dz][x + dx] = zone;
                city->wealth_tier[z + dz][x + dx] = 0;
                city->built_month_stamp[z + dz][x + dx] = UINT16_MAX;
                city->utility_mask[z + dz][x + dx] &= (uint8_t)~(3u << SC3K_UTILITY_ROT_SHIFT);
                mark_chunk_dirty(city, x + dx, z + dz);
            }
        }
    }
}

void sc3k_sim_ext_step_tick(sc3k_sim_ext_t *ext, sc3k_city_state_t *city, sc3k_world_meta_t *meta, const sc3k_city_info_t *info, const sc3k_assets_t *assets, uint8_t tileset)
{
    if (!ext || !city || !meta || !meta->active_map_size || meta->active_map_size > SC3K_MAX_SIZE) return;
    unsigned n = meta->active_map_size;
    bool was_active = ext->quake_shake_ticks != 0;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) was_active |= ext->disasters[i].active;
    ++ext->tick_count;
    if (ext->quake_shake_ticks) --ext->quake_shake_ticks;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
        sc3k_disaster_node_t *d = &ext->disasters[i];
        if (!d->active) continue;
        if (d->x >= n || d->y >= n) { d->active = false; continue; }
        unsigned x = d->x, z = d->y;
        if (d->kind == SC3K_DISASTER_FIRE) {
            bool covered = near_dispatch(ext, x, z, 1) || near_station(city, x, z, n);
            unsigned rate = ext->dept_funding[1] / 20u;
            if (covered && rate > 0) d->ttl = d->ttl > rate ? d->ttl - rate : 0;
            else {
                if (d->ttl) --d->ttl;
                if ((ext_random(ext) & 15u) == 0) {
                    static const int dx[] = {1, -1, 0, 0}, dz[] = {0, 0, 1, -1};
                    unsigned dir = ext_random(ext) & 3u;
                    int a = (int)x + dx[dir], b = (int)z + dz[dir];
                    if (a >= 0 && b >= 0 && a < (int)n && b < (int)n && city->building_id[b][a]) {
                        uint16_t id = city->building_id[b][a];
                        unsigned zone = city->zone_type[b][a];
                        if ((zone >= 1 && zone <= 3) || (id >= 6 && id <= 13)) (void)spawn_node(ext, SC3K_DISASTER_FIRE, (unsigned)a, (unsigned)b, 0, 0, 40);
                    }
                }
                if (!d->ttl) destroy_tile(ext, city, meta, assets, x, z);
            }
        } else if (d->kind == SC3K_DISASTER_RIOT) {
            unsigned rate = ext->dept_funding[0] / 20u;
            if (near_dispatch(ext, x, z, 2) && rate > 0) d->ttl = d->ttl > rate ? d->ttl - rate : 0;
            else {
                city->crime[z][x] = (uint8_t)clamp_int(city->crime[z][x] + 4, 0, 255);
                mark_chunk_dirty(city, x, z);
                if (d->ttl) --d->ttl;
                if (!d->ttl && (ext_random(ext) & 3u) == 0) destroy_tile(ext, city, meta, assets, x, z);
            }
        } else {
            if (d->ttl) --d->ttl;
            d->fx += d->vx; d->fy += d->vy;
            if (!(d->fx >= 0 && d->fy >= 0 && d->fx < n && d->fy < n)) { d->active = false; continue; }
            d->x = (uint16_t)d->fx; d->y = (uint16_t)d->fy; x = d->x; z = d->y;
            if (d->kind == SC3K_DISASTER_TORNADO) destroy_tile(ext, city, meta, assets, x, z);
            else if (d->kind == SC3K_DISASTER_UFO && city->building_id[z][x] && (ext_random(ext) & 7u) == 0) destroy_tile(ext, city, meta, assets, x, z);
            else if (d->kind == SC3K_DISASTER_TOXIC_CLOUD) {
                city->pollution[z][x] = (uint8_t)clamp_int(city->pollution[z][x] + 8, 0, 255);
                mark_chunk_dirty(city, x, z);
            } else if (d->kind == SC3K_DISASTER_SPACE_JUNK && d->ttl == 1) {
                ext->quake_shake_ticks = 12; destroy_tile(ext, city, meta, assets, x, z);
                if (x + 1 < n) (void)spawn_node(ext, SC3K_DISASTER_FIRE, x + 1, z, 0, 0, 15);
                if (z + 1 < n) (void)spawn_node(ext, SC3K_DISASTER_FIRE, x, z + 1, 0, 0, 15);
            } else if (d->kind == SC3K_DISASTER_LOCUSTS) {
                unsigned id = city->building_id[z][x], zone = city->zone_type[z][x];
                if ((id >= 6 && id <= 13) || (id && zone >= 1 && zone <= 3 && city->wealth_tier[z][x] == 0)) destroy_tile(ext, city, meta, assets, x, z);
            } else if (d->kind == SC3K_DISASTER_WHIRLPOOL && (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE)) {
                static const int dx[] = {1, -1, 0, 0}, dz[] = {0, 0, 1, -1};
                for (unsigned j = 0; j < 4; ++j) { int a = (int)x + dx[j], b = (int)z + dz[j]; if (a >= 0 && b >= 0 && a < (int)n && b < (int)n && city->building_id[b][a]) destroy_tile(ext, city, meta, assets, (unsigned)a, (unsigned)b); }
            }
        }
        if (!d->ttl) d->active = false;
    }
    bool active = ext->quake_shake_ticks != 0;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) active |= ext->disasters[i].active;
    if (!active && ext->auto_disasters && ext_random(ext) % 2400 == 0) {
        unsigned kind = 1 + ext_random(ext) % 9, x = ext_random(ext) % n, z = ext_random(ext) % n;
        (void)sc3k_sim_ext_trigger_disaster(ext, city, meta, (sc3k_disaster_kind_t)kind, (uint16_t)x, (uint16_t)z);
        active = true;
    }
    if (was_active && !active) ext->latest_headline[0] = '\0';
    uint32_t powered, watered;
    apply_utility_imports(ext, city, meta, info, &powered, &watered);
    if (ext->tutorial_active && (ext->tick_count & 15u) == 0) {
        ext->tutorial_map_size = (uint16_t)n;
        sc3k_sim_ext_update_tutorial(ext, city);
    }
    if (meta->current_month_index == ext->last_month && ext->last_month_done) return;
    ext->last_month = meta->current_month_index;
    int eq_delta = 0, le_delta = 0, aura_delta = 0, pol_delta = 0, crime_delta = 0;
    int garbage_delta = 0, power_delta = 0, water_delta = 0;
    for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i) if (ext->ordinances_mask & (UINT32_C(1) << i)) {
        eq_delta += ordinances[i].eq_delta; le_delta += ordinances[i].le_delta; aura_delta += ordinances[i].aura_delta;
        pol_delta += ordinances[i].pol_delta; crime_delta += ordinances[i].crime_delta;
        garbage_delta += ordinances[i].garbage_delta; power_delta += ordinances[i].power_pct; water_delta += ordinances[i].water_pct;
    }
    for (unsigned i = 0; i < SC3K_BUSINESS_DEAL_COUNT; ++i) if (ext->business_deals_mask & (1u << i)) { aura_delta += business_deals[i].aura_delta; pol_delta += business_deals[i].pol_delta; crime_delta += business_deals[i].crime_delta; }
    crime_delta += (100 - (int)ext->dept_funding[0]) / 20;
    uint64_t pol = 0, crime = 0, land = 0, traffic = 0, developed = 0;
    uint64_t power_total = 0;
    unsigned pumps = 0, schools = 0, hospitals = 0;
    ext->power_aging_plants = ext->salt_pumps = ext->fresh_pumps = ext->seaport_count = ext->airport_count = 0;
    ext->landfill_cap = ext->incinerator_cap = 0;
    /* Retail occupant footprints come from the loaded asset catalog. */
    if (assets && meta->ruleset == 0 && (meta->pad == 0xC4u || meta->pad == 0xC3u)) abandon_classic_retail_lots(ext, city, meta, assets);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        uint16_t id = city->building_id[z][x];
        int new_pol = clamp_int(city->pollution[z][x] + pol_delta, 0, 255);
        int new_crime = clamp_int(city->crime[z][x] + crime_delta, 0, 255);
        if (new_pol != city->pollution[z][x] || new_crime != city->crime[z][x]) {
            city->pollution[z][x] = (uint8_t)new_pol; city->crime[z][x] = (uint8_t)new_crime;
            mark_chunk_dirty(city, x, z);
        }
        pol += city->pollution[z][x]; crime += city->crime[z][x]; land += city->land_value[z][x]; traffic += city->traffic[z][x];
        if (is_developed_tile(city->zone_type[z][x], id)) {
            ++developed;
        }
        power_total += power_source_capacity(id, meta->ruleset == 0);
        if (is_power_source(id)) {
            uint16_t stamp = city->built_month_stamp[z][x];
            if (stamp != UINT16_MAX && (uint16_t)(meta->current_month_index - stamp) > 540 && ext->power_aging_plants < 255) ++ext->power_aging_plants;
        }
        if (is_water_source(id)) {
            ++pumps; bool salt = false;
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                int a = (int)x + dx, b = (int)z + dz;
                if (a >= 0 && b >= 0 && a < (int)n && b < (int)n && (city->utility_mask[b][a] & SC3K_UTILITY_WATER_TILE) && (a == 0 || b == 0 || a == (int)n - 1 || b == (int)n - 1)) salt = true;
            }
            uint8_t *count = salt ? &ext->salt_pumps : &ext->fresh_pumps;
            if (*count < 255) ++*count;
        }
        if (id == 0x3005 || id == 0x00d1) ++hospitals;
        if (id == 0x3006 || id == 0x00d4) ++schools;
        if (id == 0x00e3) ext->landfill_cap += 1000;
        if (id == 0x00e4) ext->incinerator_cap += 500;
        if (id == 0x00e7 && ext->seaport_count < 255) ++ext->seaport_count;
        if (id == 0x00e8 && ext->airport_count < 255) ++ext->airport_count;
    }
    uint64_t tiles = (uint64_t)n * n;
    int64_t pop = sc3k_display_population(info, city, meta);
    if (pop < 0) pop = 0;
    ext->power_capacity = (uint32_t)(power_total > UINT32_MAX ? UINT32_MAX : power_total);
    ext->power_demand = (uint32_t)developed;
    ext->water_capacity = pumps * 1000u; ext->water_demand = (uint32_t)developed;
    ext->garbage_tons = (uint32_t)((uint64_t)pop / 100 > UINT32_MAX ? UINT32_MAX : (uint64_t)pop / 100);
    ext->power_demand = (uint32_t)((uint64_t)ext->power_demand * (unsigned)clamp_int(100 + power_delta, 50, INT_MAX) / 100);
    ext->water_demand = (uint32_t)((uint64_t)ext->water_demand * (unsigned)clamp_int(100 + water_delta, 50, INT_MAX) / 100);
    uint64_t tons = (uint64_t)ext->garbage_tons * (unsigned)clamp_int(100 + garbage_delta, 50, INT_MAX) / 100;
    ext->garbage_tons = (uint32_t)(tons > UINT32_MAX ? UINT32_MAX : tons);
    __int128 deal_net = sc3k_sim_ext_business_deal_monthly_income(ext);
    uint32_t *supplies[] = {&ext->power_capacity, &ext->water_capacity, &ext->landfill_cap};
    uint64_t demands[] = {ext->power_demand, ext->water_demand, ext->garbage_tons};
    for (unsigned i = 0; i < SC3K_DEAL_COUNT && i < 3; ++i) {
        const sc3k_neighbor_deal_t *deal = &ext->deals[i];
        if (deal->capacity < 0) continue;
        if (deal->mode == 1) {
            uint64_t supply = (uint64_t)*supplies[i] + deal->capacity;
            *supplies[i] = (uint32_t)(supply > UINT32_MAX ? UINT32_MAX : supply);
            deal_net -= (__int128)deal->monthly_cost;
        } else if (deal->mode == 2 && (uint64_t)*supplies[i] >= demands[i] + (uint32_t)deal->capacity) {
            *supplies[i] -= deal->capacity;
            deal_net -= (__int128)deal->monthly_cost;
        }
    }
    ext->power_brownout = ext->power_demand > ext->power_capacity;
    ext->garbage_overflow = (uint64_t)ext->garbage_tons > (uint64_t)ext->landfill_cap + ext->incinerator_cap;
    int eq = 55 + (schools ? 15 * (int)ext->dept_funding[3] / 100 : 0) + eq_delta, le = 65 + (hospitals ? 10 * (int)ext->dept_funding[2] / 100 : 0) - (int)(pol / tiles / 20) + le_delta, aura = (int)(land / tiles / 3) - (int)(pol / tiles / 3) - (int)(crime / tiles / 3) + aura_delta + ((int)ext->dept_funding[5] - 100) / 10;
    ext->eq = (uint8_t)clamp_int(eq, 0, 150); ext->le = (uint8_t)clamp_int(le, 40, 95); ext->aura = (int8_t)clamp_int(aura, -100, 100);
    for (unsigned i = 0; i < SC3K_REWARD_COUNT; ++i) if ((uint64_t)pop >= rewards[i].pop_req) ext->rewards_unlocked_mask |= UINT32_C(1) << i;
    ext->last_ord_net = sc3k_sim_ext_ordinance_monthly_net(ext, pop);
    __int128 loan_cost = 0;
    for (unsigned i = 0; i < SC3K_MAX_LOANS; ++i) {
        sc3k_loan_t *loan = &ext->loans[i];
        if (!loan->active) continue;
        if (loan->remaining <= 0) { loan->remaining = 0; loan->active = false; continue; }
        int32_t payment = loan->monthly_payment > 0 ? loan->monthly_payment : 0;
        if (payment > loan->remaining || loan->months_left <= 1) payment = loan->remaining;
        loan_cost += payment; loan->remaining -= payment;
        if (loan->months_left) --loan->months_left;
        if (!loan->remaining) loan->active = false;
    }
    ext->last_loan_cost = clamp_i128(loan_cost); ext->last_deal_net = clamp_i128(deal_net);
    __int128 net = (__int128)ext->last_ord_net + deal_net - loan_cost;
    bool has_info_budget = (info != NULL && info->valid && (info->monthly_dept_expense > 0 || info->dept_expense[0] > 0 || info->dept_funding[0] > 0 || info->dept_funding[1] > 0 || info->dept_funding[2] > 0 || info->dept_funding[3] > 0 || info->dept_funding[4] > 0 || info->dept_funding[5] > 0));
    for (unsigned k = 0; k < SC3K_DEPT_COUNT; ++k) {
        __int128 base_exp = has_info_budget ? (__int128)info->dept_expense[k] : (__int128)(pop > 0 ? pop : 0) / 500 + 20;
        if (has_info_budget)
            net -= base_exp * ((int)ext->dept_funding[k] - info->dept_funding[k]) / 100;
        else
            net -= base_exp * ext->dept_funding[k] / 100;
    }
    meta->players[0].treasury_simoleons = clamp_i128((__int128)meta->players[0].treasury_simoleons + net);
    ext->last_consolidations = consolidate_multitile_impl(ext, city, meta, assets, tileset, meta->ruleset == 0);
    int64_t cashflow = clamp_i128(net);
    if (ext->history_count > 0) {
        unsigned prev_idx = (ext->history_head + SC3K_HISTORY_MONTHS - 1) % SC3K_HISTORY_MONTHS;
        cashflow = clamp_i128((__int128)meta->players[0].treasury_simoleons - (__int128)ext->history[prev_idx].treasury);
    }
    sc3k_history_point_t *h = &ext->history[ext->history_head];
    *h = (sc3k_history_point_t){.pop = pop, .treasury = meta->players[0].treasury_simoleons, .cashflow = cashflow,
        .demand_r = meta->players[0].demand_res, .demand_c = meta->players[0].demand_com, .demand_i = meta->players[0].demand_ind,
        .pollution = (uint8_t)(pol / tiles), .crime = (uint8_t)(crime / tiles), .land_value = (uint8_t)(land / tiles), .traffic = (uint8_t)(traffic / tiles),
        .power_pct = developed ? (uint8_t)(powered * 100 / developed) : 100, .water_pct = developed ? (uint8_t)(watered * 100 / developed) : 100,
        .eq = ext->eq, .le = ext->le, .aura = ext->aura, .garbage_tons = ext->garbage_tons};
    if (ext->power_demand > ext->power_capacity) {
        unsigned pct = (unsigned)((uint64_t)ext->power_capacity * 100 / ext->power_demand);
        if (h->power_pct > pct) h->power_pct = (uint8_t)pct;
    }
    if (ext->water_demand > ext->water_capacity) {
        unsigned pct = (unsigned)((uint64_t)ext->water_capacity * 100 / ext->water_demand);
        if (h->water_pct > pct) h->water_pct = (uint8_t)pct;
    }
    ext->history_head = (ext->history_head + 1) % SC3K_HISTORY_MONTHS;
    if (ext->history_count < SC3K_HISTORY_MONTHS) ++ext->history_count;
    sc3k_sim_ext_update_advisors(ext, city, meta, info);
    ext->tutorial_map_size = (uint16_t)n;
    sc3k_sim_ext_update_tutorial(ext, city);
    if (ext->tutorial_active && ext->history_count >= 1) ext->tutorial_mask |= 1u << 5;
    if (!ext->petition.active && (uint32_t)meta->current_month_index >= (uint32_t)ext->last_petition_month + 6u) {
        static const struct { const char *name, *title, *message; int32_t cost; } petitions[] = {
            {"Maria Flores", "Lower residential taxes", "Please reduce residential taxes so families can afford to stay.", 0},
            {"David Chen", "Support our schools", "Our students need better funded schools. Please increase education funding.", 1000},
            {"Aisha Patel", "Clean up our air", "Please adopt the Clean Air Act to reduce pollution in our neighborhoods.", 500},
            {"Robert Miller", "Safer neighborhoods", "Please provide more funding to help keep our neighborhoods safe.", 1000},
            {"Elena Garcia", "Better transit", "Please invest more in transit so residents can get around the city.", 1000}
        };
        unsigned kind = h->pollution > 50 ? 2 : h->crime > 45 ? 3 :
            meta->players[0].taxes.res_low >= 10 ? 0 : ext->eq < 65 ? 1 : 4;
        sc3k_petition_t *p = &ext->petition;
        *p = (sc3k_petition_t){.active = true, .kind = (uint8_t)kind,
            .aura_approve = 5, .aura_deny = -5, .cost_approve = petitions[kind].cost};
        snprintf(p->petitioner, sizeof(p->petitioner), "%s", petitions[kind].name);
        snprintf(p->title, sizeof(p->title), "%s", petitions[kind].title);
        snprintf(p->message, sizeof(p->message), "%s", petitions[kind].message);
        snprintf(p->approve_label, sizeof(p->approve_label), "Approve");
        snprintf(p->deny_label, sizeof(p->deny_label), "Deny");
        ext->last_petition_month = meta->current_month_index;
        ext->last_sfx_kind = SC3K_SFX_PETITION_POLITE;
        snprintf(ext->latest_headline, sizeof(ext->latest_headline), "New citizen petition! Press V to review.");
    }
    sc3k_scenario_goal_t *s = &ext->scenario;
    if (s->active && s->status == 0) {
        bool has_fire = false;
        for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i)
            if (ext->disasters[i].active && ext->disasters[i].kind == SC3K_DISASTER_FIRE) has_fire = true;
        if (s->time_limit_months > 0 &&
            (uint32_t)meta->current_month_index >= (uint32_t)s->start_month + s->time_limit_months) {
            s->status = 2;
            ext->last_sfx_kind = SC3K_SFX_PETITION_BOO;
            snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Scenario failed — time limit expired.");
        } else if ((s->time_limit_months != 0 || !ext->tutorial_active || ext->tutorial_mask == 63u) &&
            (!s->target_pop || pop >= s->target_pop) &&
            (!s->target_treasury || meta->players[0].treasury_simoleons >= s->target_treasury) &&
            (!s->max_avg_pollution || h->pollution <= s->max_avg_pollution) &&
            (!s->max_avg_crime || h->crime <= s->max_avg_crime) &&
            (!s->require_no_fires || !has_fire)) {
            s->status = 1;
            ext->last_sfx_kind = SC3K_SFX_PETITION_CHEER;
            snprintf(ext->latest_headline, sizeof(ext->latest_headline), "Scenario victory! Goal achieved.");
        }
    }
    if (!active) {
        static const struct { uint32_t year; const char *headline; } tech[] = {
            {1910, "Subway transit technology is now available!"},
            {1930, "Highways are now available for city transport!"},
            {1955, "Natural Gas power plants are now available!"},
            {1965, "Nuclear power plants are now available!"},
            {1980, "Clean Wind power turbines are now available!"},
            {1990, "Solar power plants are now available!"},
            {2000, "Waste-to-Energy incinerators are now available!"},
            {2020, "Microwave power technology is now available!"},
            {2050, "Fusion power plants are now available!"}
        };
        static const struct { int64_t population; const char *headline; } milestones[] = {
            {2000, "Milestone: Your settlement is now a thriving Town!"},
            {10000, "Milestone: Your Town has grown into a City!"},
            {50000, "Milestone: Your City is now a bustling Metropolis!"},
            {100000, "Milestone: Megalopolis achieved!"},
            {500000, "Milestone: Grand Metropolis achieved!"}
        };
        uint32_t cur_year = ext->city_start_year + meta->current_month_index / 12u;
        for (size_t i = 0; i < sizeof tech / sizeof tech[0]; ++i) {
            if (tech[i].year > ext->last_milestone_year && tech[i].year <= cur_year) {
                snprintf(ext->latest_headline, sizeof ext->latest_headline, "%s", tech[i].headline);
                ext->last_sfx_kind = SC3K_SFX_PETITION_CHEER;
            }
        }
        if (cur_year > ext->last_milestone_year) ext->last_milestone_year = cur_year;
        while (ext->pop_milestone_tier < sizeof milestones / sizeof milestones[0] &&
               pop >= milestones[ext->pop_milestone_tier].population) {
            snprintf(ext->latest_headline, sizeof ext->latest_headline, "%s", milestones[ext->pop_milestone_tier].headline);
            ext->last_sfx_kind = SC3K_SFX_PETITION_CHEER;
            ++ext->pop_milestone_tier;
        }
    }
    ext->last_month_done = true;
}
