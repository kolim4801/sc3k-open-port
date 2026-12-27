#include "sc3k_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

extern void adainit(void);
extern void adafinal(void);
#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }
#endif

static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static sc3k_city_state_t *city;
static sc3k_world_meta_t *meta;
static sc3k_sim_ext_t *ext;
static sc3k_city_info_t info = {.valid = true, .population = 80000};

static void reset(void)
{
    memset(city, 0, sizeof(*city));
    memset(meta, 0, sizeof(*meta));
    meta->active_map_size = 64;
    meta->players[0].treasury_simoleons = 1000000;
    sc3k_sim_ext_init(ext, 123, 2000);
}

static void tick(void)
{
    sc3k_sim_ext_step_tick(ext, city, meta, &info, NULL, 0);
}

static void month(void)
{
    ++meta->current_month_index;
    tick();
}

static unsigned active(unsigned kind)
{
    unsigned n = 0;
    for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i)
        n += ext->disasters[i].active && ext->disasters[i].kind == kind;
    return n;
}

static void finance(void)
{
    reset();
    for (unsigned i = 0; i < SC3K_ORDINANCE_COUNT; ++i) {
        const sc3k_ordinance_def_t *d = sc3k_sim_ext_get_ordinance_def(i);
        CHECK(d != NULL);
        if (!d) continue;
        sc3k_sim_ext_toggle_ordinance(ext, i);
        CHECK(ext->ordinances_mask == (UINT32_C(1) << i));
        CHECK(sc3k_sim_ext_ordinance_monthly_net(ext, 1000) == -d->cost_per_1k);
        sc3k_sim_ext_toggle_ordinance(ext, i);
        CHECK(ext->ordinances_mask == 0);
    }
    CHECK(sc3k_sim_ext_get_ordinance_def(SC3K_ORDINANCE_COUNT) == NULL);
    const int32_t amounts[] = {10000, 25000, 50000, 10000};
    for (unsigned i = 0; i < SC3K_MAX_LOANS; ++i) {
        int64_t before = meta->players[0].treasury_simoleons;
        CHECK(sc3k_sim_ext_take_loan(ext, meta, amounts[i]));
        CHECK(meta->players[0].treasury_simoleons == before + amounts[i]);
        unsigned count = 0;
        for (unsigned j = 0; j < SC3K_MAX_LOANS; ++j) count += ext->loans[j].active;
        CHECK(count == i + 1);
    }
    int64_t before = meta->players[0].treasury_simoleons;
    CHECK(!sc3k_sim_ext_take_loan(ext, meta, 10000));
    CHECK(meta->players[0].treasury_simoleons == before);
    int32_t remaining = ext->loans[0].remaining;
    for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 0);
    month();
    for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 100);
    CHECK(ext->loans[0].remaining == remaining - ext->loans[0].monthly_payment);
    CHECK(ext->last_loan_cost > 0 && meta->players[0].treasury_simoleons == before - ext->last_loan_cost);
    remaining = ext->loans[0].remaining;
    before = meta->players[0].treasury_simoleons;
    CHECK(sc3k_sim_ext_repay_loan(ext, meta, 0));
    CHECK(!ext->loans[0].active && ext->loans[0].remaining == 0);
    CHECK(meta->players[0].treasury_simoleons == before - remaining);
    reset();
    for (unsigned i = 0; i < SC3K_DEAL_COUNT; ++i) {
        sc3k_sim_ext_set_neighbor_deal(ext, i, 2);
        month();
        CHECK(ext->last_deal_net == 0);
        city->building_id[1][1] = 0x3001;
        city->building_id[1][2] = 0x3002;
        city->building_id[1][3] = 0x00e3;
        city->building_id[1][4] = 0x00e3;
        for (unsigned mode = 1; mode <= 2; ++mode) {
            sc3k_sim_ext_set_neighbor_deal(ext, i, (uint8_t)mode);
            before = meta->players[0].treasury_simoleons;
            for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 0);
            month();
            for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 100);
            CHECK(ext->last_deal_net == -ext->deals[i].monthly_cost);
            CHECK(mode == 1 ? ext->last_deal_net < 0 : ext->last_deal_net > 0);
            CHECK(meta->players[0].treasury_simoleons == before + ext->last_deal_net);
        }
        sc3k_sim_ext_set_neighbor_deal(ext, i, 0);
        month();
        CHECK(ext->last_deal_net == 0 && ext->deals[i].capacity == 0);
        city->building_id[1][1] = city->building_id[1][2] = city->building_id[1][3] = city->building_id[1][4] = 0;
    }
    reset();
    info.population = 0;
    before = meta->players[0].treasury_simoleons;
    month();
    CHECK(meta->players[0].treasury_simoleons == before - 120);
    for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 50);
    before = meta->players[0].treasury_simoleons;
    month();
    CHECK(meta->players[0].treasury_simoleons == before - 60);
    info.population = 80000;
    for (unsigned d = 0; d < SC3K_DEPT_COUNT; ++d) sc3k_sim_ext_set_dept_funding(ext, d, 100);
    for (unsigned i = 0; i < SC3K_DEPT_COUNT; ++i) {
        sc3k_sim_ext_set_dept_funding(ext, i, 0);
        CHECK(ext->dept_funding[i] == 0);
        sc3k_sim_ext_set_dept_funding(ext, i, 255);
        CHECK(ext->dept_funding[i] == 120);
    }
}

static void disasters(void)
{
    reset();
    city->building_id[10][10] = 0x70;
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_FIRE, 10, 10));
    CHECK(sc3k_sim_ext_place_dispatch(ext, 1, 10, 10));
    for (int i = 0; i < 10; ++i) tick();
    CHECK(active(SC3K_DISASTER_FIRE) == 0 && city->building_id[10][10] == 0x70);
    reset();
    for (unsigned z = 0; z < 64; ++z) for (unsigned x = 0; x < 64; ++x) city->building_id[z][x] = 0x70;
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_TORNADO, 10, 10));
    for (int i = 0; i < 5; ++i) tick();
    CHECK(ext->disasters[0].x > 10 && city->building_id[10][10] == 0);
    reset();
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_EARTHQUAKE, 10, 10));
    CHECK(ext->quake_shake_ticks > 0 && active(SC3K_DISASTER_FIRE) > 0);
    reset();
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_RIOT, 10, 10));
    CHECK(sc3k_sim_ext_place_dispatch(ext, 2, 10, 10));
    for (int i = 0; i < 10; ++i) tick();
    CHECK(active(SC3K_DISASTER_RIOT) == 0 && city->crime[10][10] == 0);
    reset();
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_UFO, 10, 10));
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_TOXIC_CLOUD, 10, 10));
    CHECK(active(SC3K_DISASTER_UFO) == 1 && active(SC3K_DISASTER_TOXIC_CLOUD) == 1);
    for (int i = 0; i < 70; ++i) tick();
    CHECK(active(SC3K_DISASTER_UFO) == 0 && active(SC3K_DISASTER_TOXIC_CLOUD) == 0);
    CHECK(city->pollution[10][10] > 0);
}

static void parity_batch_one(void)
{
    CHECK(SC3K_ORDINANCE_COUNT == 22 && SC3K_REWARD_COUNT == 12);
    const char *tutorials[] = {"Tutorial on Getting Started.SNR", "Tutorial on Sea and Air.SNR", "Tutorial on Transportation.SNR"};
    for (unsigned i=0;i<3;i++) {
        reset(); sc3k_sim_ext_setup_scenario(ext,tutorials[i],0);
        CHECK(ext->tutorial_active && ext->scenario.active);
        month(); CHECK(ext->scenario.status == 0);
        ext->tutorial_mask=63u; month(); CHECK(ext->scenario.status == 1);
    }
    reset();
    for(unsigned i=0;i<SC3K_REWARD_COUNT;i++){sc3k_reward_info_t reward;CHECK(sc3k_sim_ext_get_reward_info(ext,i,&reward));CHECK(!reward.unlocked);}
    {sc3k_reward_info_t reward;CHECK(!sc3k_sim_ext_get_reward_info(ext,SC3K_REWARD_COUNT,&reward));}
    month();
    for(unsigned i=0;i<SC3K_REWARD_COUNT;i++){sc3k_reward_info_t reward;CHECK(sc3k_sim_ext_get_reward_info(ext,i,&reward));CHECK(reward.unlocked);}
    reset();
    int64_t income=0;
    for(unsigned i=0;i<SC3K_BUSINESS_DEAL_COUNT;i++){
        const sc3k_business_deal_def_t *d=sc3k_sim_ext_get_business_deal_def(i);CHECK(d != NULL);
        if(d)income+=d->monthly_income;
        sc3k_sim_ext_toggle_business_deal(ext,i);CHECK(ext->business_deals_mask == (uint8_t)((1u<<(i+1))-1u));
    }
    CHECK(sc3k_sim_ext_get_business_deal_def(SC3K_BUSINESS_DEAL_COUNT)==NULL);
    sc3k_sim_ext_toggle_business_deal(ext,SC3K_BUSINESS_DEAL_COUNT);CHECK(ext->business_deals_mask==31u);
    CHECK(sc3k_sim_ext_business_deal_monthly_income(ext)==income);
    month();CHECK(ext->last_deal_net==income);
    for(unsigned i=0;i<SC3K_BUSINESS_DEAL_COUNT;i++){
        sc3k_net_sim_ext_act_t act={.op=SC3K_EXT_ACT_SET_DEAL,.arg0=(uint8_t)(10+i)};
        CHECK(sc3k_sim_ext_apply_net_act(ext,city,meta,&info,NULL,&act));CHECK(!(ext->business_deals_mask&(1u<<i)));
        CHECK(sc3k_sim_ext_apply_net_act(ext,city,meta,&info,NULL,&act));CHECK(ext->business_deals_mask&(1u<<i));
    }
    const struct { sc3k_disaster_kind_t kind; sc3k_sfx_id_t sfx; } disasters[] = {
        {SC3K_DISASTER_WHIRLPOOL, SC3K_SFX_WHIRLPOOL},
        {SC3K_DISASTER_SPACE_JUNK, SC3K_SFX_SPACE_JUNK},
        {SC3K_DISASTER_LOCUSTS, SC3K_SFX_LOCUSTS}
    };
    for (size_t i = 0; i < sizeof disasters / sizeof disasters[0]; ++i) {
        CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, disasters[i].kind, 20, 20));
        CHECK(active(disasters[i].kind) == 1);
        CHECK(ext->last_sfx_kind == disasters[i].sfx);
    }
    uint16_t ttl[3];for(unsigned i=0;i<3;i++)ttl[i]=ext->disasters[i].ttl;
    tick();for(unsigned i=0;i<3;i++)CHECK(ext->disasters[i].active && ext->disasters[i].ttl==ttl[i]-1);
    uint8_t *snapshot=malloc(65536);sc3k_sim_ext_t *copy=calloc(1,sizeof(*copy));CHECK(snapshot && copy);
    ext->historical_count=1;ext->historical_x[0]=12;ext->historical_y[0]=34;
    ext->last_milestone_year=2050;ext->pop_milestone_tier=3;
    CHECK(sc3k_sim_ext_set_signpost(ext,23,45,"Park"));
    if(snapshot && copy){size_t n=sc3k_sim_ext_encode_snapshot(ext,snapshot,65536);CHECK(n>0);CHECK(n>=8 && snapshot[4]==6 && snapshot[5]==0 && snapshot[6]==0 && snapshot[7]==0);if(n && sc3k_sim_ext_decode_snapshot(copy,snapshot,n,64)){CHECK(copy->last_milestone_year==2050 && copy->pop_milestone_tier==3);CHECK(copy->business_deals_mask==31u);CHECK(copy->historical_count==1 && copy->historical_x[0]==12 && copy->historical_y[0]==34);CHECK(copy->signposts[0].active && copy->signposts[0].x==23 && copy->signposts[0].y==45 && !strcmp(copy->signposts[0].text,"Park"));for(unsigned i=0;i<3;i++){CHECK(copy->disasters[i].active && copy->disasters[i].kind==ext->disasters[i].kind);CHECK(copy->disasters[i].ttl==ext->disasters[i].ttl);}}else CHECK(0);
        if(n){CHECK(!sc3k_sim_ext_encode_snapshot(ext,snapshot,n-1));CHECK(sc3k_sim_ext_encode_snapshot(ext,snapshot,n)==n);CHECK(!sc3k_sim_ext_decode_snapshot(copy,snapshot,n-1,64));}
        ext->historical_x[0]=64;n=sc3k_sim_ext_encode_snapshot(ext,snapshot,65536);CHECK(n && !sc3k_sim_ext_decode_snapshot(copy,snapshot,n,64));ext->historical_x[0]=12;
        ext->signposts[0].y=64;n=sc3k_sim_ext_encode_snapshot(ext,snapshot,65536);CHECK(n && !sc3k_sim_ext_decode_snapshot(copy,snapshot,n,64));}
    free(snapshot);free(copy);
    reset();
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_TOXIC_CLOUD, 20, 20));
    CHECK(ext->last_sfx_kind == SC3K_SFX_TOXIC_CLOUD);
    reset();char msg[128];int64_t before=meta->players[0].treasury_simoleons;
    CHECK(sc3k_sim_ext_apply_cheat(ext,city,meta,"call cousin vinnie",msg,sizeof(msg)));CHECK(meta->players[0].treasury_simoleons==before+50000);
    CHECK(sc3k_sim_ext_apply_cheat(ext,city,meta,"zyxwvu",msg,sizeof(msg)));CHECK(ext->rewards_unlocked_mask==4095u);
    CHECK(sc3k_sim_ext_apply_cheat(ext,city,meta,"nerdz rool",msg,sizeof(msg)));CHECK(ext->eq==150 && ext->le==90);
    CHECK(sc3k_sim_ext_apply_cheat(ext,city,meta,"reticulating splines",msg,sizeof(msg)));CHECK(strcmp(msg,"RETICULATING SPLINES")==0);
    CHECK(!sc3k_sim_ext_apply_cheat(ext,city,meta,"unknown code",msg,sizeof(msg)));
}

static void metrics(void)
{
    reset();
    meta->current_month_index = 600;
    city->building_id[5][5] = 0x3001;
    city->built_month_stamp[5][5] = 1;
    city->building_id[1][1] = 0x3002;
    city->utility_mask[0][1] = SC3K_UTILITY_WATER_TILE;
    city->building_id[10][10] = 0x3002;
    city->building_id[11][10] = 0x00e3;
    city->building_id[12][10] = 0x3005;
    city->building_id[13][10] = 0x3006;
    for (unsigned i = 0; i < 3; ++i) {
        city->building_id[20][20 + i] = 0x70;
        city->zone_type[20][20 + i] = (uint8_t)(i + 1);
        city->utility_mask[20][20 + i] = 3;
        city->land_value[20][20 + i] = 90;
    }
    month();
    CHECK(ext->power_capacity == 1000 && ext->power_aging_plants == 1);
    CHECK(ext->salt_pumps == 1 && ext->fresh_pumps == 1 && ext->water_capacity == 2000);
    CHECK(ext->garbage_tons >= 800 && ext->landfill_cap == 1000);
    CHECK(ext->eq == 70 && ext->le == 75 && ext->aura >= 0);
    CHECK(ext->rewards_unlocked_mask == (UINT32_C(1) << SC3K_REWARD_COUNT) - 1);
    for (unsigned i = 0; i < 125; ++i) month();
    CHECK(ext->history_count == 120 && ext->history_head == 6);
    for (unsigned i = 0; i < SC3K_ADVISOR_COUNT; ++i)
        CHECK(ext->advisors[i].name && ext->advisors[i].role && ext->advisors[i].message[0]);
    CHECK(ext->latest_headline[0]);
}

static void consolidation(void)
{
    reset();
    for (unsigned z = 10; z < 12; ++z) for (unsigned x = 10; x < 12; ++x) {
        city->zone_type[z][x] = 1; city->building_id[z][x] = 0x70;
        city->utility_mask[z][x] = 1; city->land_value[z][x] = 100;
    }
    CHECK(sc3k_sim_ext_consolidate_multitile(ext, city, meta, NULL, 0) == 0);
    const char *data_dir = "/srv/storage/games/simcity-3000-unlimited";
    sc3k_assets_t *assets = access("/srv/storage/games/simcity-3000-unlimited/Apps/Res", F_OK) == 0 ? sc3k_assets_open(data_dir) : NULL;
    if (assets) {
        CHECK(sc3k_sim_ext_toggle_historical(ext, 11, 11));
        CHECK(sc3k_sim_ext_is_historical(ext, 11, 11));
        CHECK(sc3k_sim_ext_consolidate_multitile(ext, city, meta, assets, 0) == 0);
        CHECK(!sc3k_sim_ext_toggle_historical(ext, 11, 11));
        CHECK(!sc3k_sim_ext_is_historical(ext, 11, 11));
        CHECK(sc3k_sim_ext_consolidate_multitile(ext, city, meta, assets, 0) == 1);
        CHECK(city->zone_type[10][10] == 1 && city->building_id[10][10] != 0x70 && city->building_id[10][10] != 0);
        for (unsigned z = 10; z < 12; ++z) for (unsigned x = 10; x < 12; ++x)
            if (x != 10 || z != 10) CHECK(city->zone_type[z][x] == SC3K_ZONE_FOOTPRINT && city->building_id[z][x] == 0);
        sc3k_assets_close(assets);
    }
}

static void ordinance_effects(void)
{
    reset();
    for (unsigned x = 0; x < 20; ++x) {
        city->building_id[5][x] = 0x70;
        city->zone_type[5][x] = 1;
    }
    city->pollution[5][5] = 100;
    city->crime[5][5] = 100;
    month();
    uint32_t garbage = ext->garbage_tons, power = ext->power_demand, water = ext->water_demand;
    sc3k_sim_ext_toggle_ordinance(ext, 0);
    sc3k_sim_ext_toggle_ordinance(ext, 1);
    sc3k_sim_ext_toggle_ordinance(ext, 2);
    sc3k_sim_ext_toggle_ordinance(ext, 3);
    sc3k_sim_ext_toggle_ordinance(ext, 7);
    month();
    CHECK(city->pollution[5][5] == 92 && city->crime[5][5] == 95);
    CHECK(ext->garbage_tons == garbage * 92 / 100);
    CHECK(ext->power_demand == power * 90 / 100);
    CHECK(ext->water_demand == water * 90 / 100);
}

static void save_roundtrip(void)
{
    reset();
    CHECK(sc3k_sim_ext_take_loan(ext, meta, 25000));
    sc3k_sim_ext_toggle_ordinance(ext, 2);
    sc3k_sim_ext_set_neighbor_deal(ext, 1, 2);
    sc3k_sim_ext_set_dept_funding(ext, 3, 73);
    CHECK(sc3k_sim_ext_place_dispatch(ext, 1, 10, 11));
    const sc3k_disaster_kind_t disaster_kinds[] = {
        SC3K_DISASTER_WHIRLPOOL, SC3K_DISASTER_SPACE_JUNK, SC3K_DISASTER_LOCUSTS
    };
    for (unsigned i = 0; i < sizeof(disaster_kinds) / sizeof(disaster_kinds[0]); ++i)
        CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, disaster_kinds[i], 10 + i, 11));
    ext->rewards_unlocked_mask = 5;
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    size_t len = strlen(tmp) + sizeof("/sc3k-parity-XXXXXX");
    char *dir = malloc(len);
    sc3k_sim_ext_t *loaded = malloc(sizeof(*loaded));
    CHECK(dir && loaded);
    if (!dir || !loaded) { free(dir); free(loaded); return; }
    snprintf(dir, len, "%s/sc3k-parity-XXXXXX", tmp);
    if (!mkdtemp(dir)) { CHECK(0); free(dir); free(loaded); return; }
    size_t path_len = strlen(dir) + sizeof("/city.sc3");
    char *path = malloc(path_len);
    CHECK(path != NULL);
    if (path) {
        snprintf(path, path_len, "%s/city.sc3", dir);
        info.valid = true;
        info.monthly_dept_expense = 1500;
        const uint8_t base_fund[6] = {100, 95, 90, 85, 80, 75};
        const uint32_t base_exp[6] = {100, 200, 300, 400, 250, 250};
        memcpy(info.dept_funding, base_fund, sizeof(base_fund));
        memcpy(info.dept_expense, base_exp, sizeof(base_exp));
        bool saved = sc3k_save_sc3_city_ext(path, city, meta, &info, ext);
        CHECK(saved);
        sc3k_city_info_t reloaded_info = {0};
        bool ok = saved && sc3k_load_sc3_city_ext(path, city, meta, &reloaded_info, loaded);
        CHECK(ok);
        if (ok) {
            for (unsigned i = 0; i < sizeof(disaster_kinds) / sizeof(disaster_kinds[0]); ++i) {
                const sc3k_disaster_node_t *actual = &loaded->disasters[i];
                const sc3k_disaster_node_t *expected = &ext->disasters[i];
                CHECK(actual->active && actual->kind == disaster_kinds[i]);
                CHECK(actual->x == expected->x && actual->y == expected->y);
                CHECK(actual->fx == expected->fx && actual->fy == expected->fy);
                CHECK(actual->vx == expected->vx && actual->vy == expected->vy);
                CHECK(actual->ttl == expected->ttl && actual->intensity == expected->intensity);
            }
            CHECK(reloaded_info.valid);
            CHECK(reloaded_info.monthly_dept_expense == 1500);
            CHECK(memcmp(reloaded_info.dept_funding, base_fund, sizeof(base_fund)) == 0);
            CHECK(memcmp(reloaded_info.dept_expense, base_exp, sizeof(base_exp)) == 0);
            for (unsigned i = 0; i < SC3K_MAX_LOANS; ++i) {
                CHECK(loaded->loans[i].active == ext->loans[i].active);
                CHECK(loaded->loans[i].principal == ext->loans[i].principal);
                CHECK(loaded->loans[i].remaining == ext->loans[i].remaining);
                CHECK(loaded->loans[i].monthly_payment == ext->loans[i].monthly_payment);
                CHECK(loaded->loans[i].months_left == ext->loans[i].months_left);
            }
            CHECK(loaded->ordinances_mask == ext->ordinances_mask);
            CHECK(loaded->rewards_unlocked_mask == ext->rewards_unlocked_mask);
            CHECK(memcmp(loaded->dept_funding, ext->dept_funding, sizeof(ext->dept_funding)) == 0);
            for (unsigned i = 0; i < SC3K_DEAL_COUNT; ++i) {
                CHECK(loaded->deals[i].resource == ext->deals[i].resource && loaded->deals[i].mode == ext->deals[i].mode);
                CHECK(loaded->deals[i].capacity == ext->deals[i].capacity && loaded->deals[i].monthly_cost == ext->deals[i].monthly_cost);
            }
            for (unsigned i = 0; i < SC3K_MAX_DISPATCHES; ++i)
                CHECK(loaded->dispatches[i].active == ext->dispatches[i].active && loaded->dispatches[i].kind == ext->dispatches[i].kind && loaded->dispatches[i].x == ext->dispatches[i].x && loaded->dispatches[i].y == ext->dispatches[i].y);
        }
        if (access(path, F_OK) == 0) CHECK(unlink(path) == 0);
        free(path);
    }
    CHECK(rmdir(dir) == 0);
    free(dir); free(loaded);
}

static void multitile_disaster(void)
{
    reset();
    const char *data_dir = "/srv/storage/games/simcity-3000-unlimited";
    sc3k_assets_t *assets = access("/srv/storage/games/simcity-3000-unlimited/Apps/Res", F_OK) == 0 ? sc3k_assets_open(data_dir) : NULL;
    uint8_t fx = 1, fz = 1;
    uint16_t occupant = 0x70;
    if (assets) {
        occupant = sc3k_assets_pick_rci_building(assets, 1, 1, 2, 0, 1);
        CHECK(occupant != 0);
        sc3k_assets_get_occupant_footprint(assets, occupant, &fx, &fz);
        CHECK(fx == 2 && fz == 2);
    }
    if (!occupant || fx == 0 || fz == 0 || fx > 54 || fz > 54) {
        if (assets) sc3k_assets_close(assets);
        return;
    }
    city->building_id[10][10] = occupant;
    CHECK(sc3k_sim_ext_toggle_historical(ext, 10, 10));
    for (unsigned z = 10; z < 10u + fz; ++z) for (unsigned x = 10; x < 10u + fx; ++x)
        if (x != 10 || z != 10) city->zone_type[z][x] = SC3K_ZONE_FOOTPRINT;
    CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, SC3K_DISASTER_FIRE, 10, 10));
    for (unsigned i = 0; i < 60 && active(SC3K_DISASTER_FIRE); ++i)
        sc3k_sim_ext_step_tick(ext, city, meta, &info, assets, 0);
    CHECK(active(SC3K_DISASTER_FIRE) == 0);
    CHECK(!sc3k_sim_ext_is_historical(ext, 10, 10));
    for (unsigned z = 10; z < 10u + fz; ++z) for (unsigned x = 10; x < 10u + fx; ++x) {
        CHECK(city->building_id[z][x] == 0);
        CHECK(city->zone_type[z][x] != SC3K_ZONE_FOOTPRINT);
    }
    for (unsigned z = 0; z < 64; ++z) for (unsigned x = 0; x < 64; ++x)
        CHECK(city->zone_type[z][x] != SC3K_ZONE_FOOTPRINT);
    if (assets) sc3k_assets_close(assets);
}


static void rendering(void)
{
    reset();
    size_t bytes = 320u * 240u * sizeof(uint32_t);
    uint32_t *fb = calloc(1, bytes), *blank = calloc(1, bytes);
    sc3k_render_ctx_t *ctx = fb ? sc3k_render_create(NULL, fb, 320, 240) : NULL;
    CHECK(fb && blank && ctx);
    if (fb && blank && ctx) {
        sc3k_ui_state_t ui = {.world_meta = meta, .sim_ext = ext, .anim_enabled = true,
            .viewports = {{.cam_x = 16, .cam_z = 16, .zoom = 2}}};
        const unsigned kinds[] = {SC3K_DISASTER_FIRE, SC3K_DISASTER_TORNADO, SC3K_DISASTER_UFO, SC3K_DISASTER_TOXIC_CLOUD, SC3K_DISASTER_RIOT};
        for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; ++i)
            CHECK(sc3k_sim_ext_trigger_disaster(ext, city, meta, (sc3k_disaster_kind_t)kinds[i], (uint16_t)(15 + i), 16));
        CHECK(sc3k_sim_ext_place_dispatch(ext, 1, 15, 16));
        CHECK(sc3k_sim_ext_place_dispatch(ext, 2, 19, 16));
        const uint32_t overlays[] = {SC3K_OVERLAY_FIRE_HAZARD, SC3K_OVERLAY_AURA};
        for (unsigned i = 0; i < 2; ++i) {
            ui.viewports[0].overlay_mask = overlays[i];
            ui.sim_ext = NULL;
            sc3k_render_resize(ctx, blank, 320, 240);
            CHECK(sc3k_render_frame(ctx, city, &ui));
            ui.sim_ext = ext;
            sc3k_render_resize(ctx, fb, 320, 240);
            CHECK(sc3k_render_frame(ctx, city, &ui));
            CHECK(memcmp(fb, blank, bytes) != 0);
            bool varied = false;
            for (size_t p = 1; p < 320u * 240u; ++p) if (fb[p] != fb[0]) { varied = true; break; }
            CHECK(varied);
        }
    }
    sc3k_render_destroy(ctx);
    free(blank); free(fb);
}

static void renamed_retail_scenario(void)
{
    const char *data_dir = getenv("SC3K_DATA_DIR");
    if (!data_dir || !*data_dir) data_dir = "/srv/storage/games/simcity-3000-unlimited";
    char source[4096];
    int source_len = snprintf(source, sizeof source, "%s/Cities/Scenarios/London Fires.SNR", data_dir);
    if (source_len < 0 || (size_t)source_len >= sizeof source || access(source, F_OK) != 0) return;

    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    char dir[4096], path[sizeof dir + sizeof "/renamed_scenario.snr"];
    int n = snprintf(dir, sizeof dir, "%s/sc3k_scenario_XXXXXX", base);
    bool made_dir = n >= 0 && (size_t)n < sizeof dir && mkdtemp(dir);
    CHECK(made_dir);
    if (!made_dir) return;
    snprintf(path, sizeof path, "%s/renamed_scenario.snr", dir);

    FILE *in = fopen(source, "rb");
    FILE *out = in ? fopen(path, "wb") : NULL;
    bool copied = in && out;
    if (copied) {
        uint8_t bytes[8192];
        size_t count;
        while ((count = fread(bytes, 1, sizeof bytes, in)) != 0) {
            if (fwrite(bytes, 1, count, out) != count) {
                copied = false;
                break;
            }
        }
        if (ferror(in)) copied = false;
    }
    const bool made_file = out != NULL;
    if (out && fclose(out) != 0) copied = false;
    if (in && fclose(in) != 0) copied = false;
    CHECK(copied);

    if (copied) {
        sc3k_assets_t *assets = sc3k_assets_open(data_dir);
        CHECK(assets != NULL);
        if (assets) {
            reset();
            sc3k_sim_ext_setup_scenario_assets(ext, path, 0, assets);
            CHECK(ext->scenario.active && ext->scenario.title[0] != '\0' &&
                  ext->scenario.require_no_fires && ext->scenario.target_pop == 200000 &&
                  ext->scenario.target_treasury == 5000);
            sc3k_sim_ext_start_scenario_events(ext, city, meta);
            CHECK(active(SC3K_DISASTER_FIRE) == 1);
            sc3k_assets_close(assets);
        }
    }
    if (made_file) CHECK(unlink(path) == 0);
    CHECK(rmdir(dir) == 0);
}

static void scenario_petition_tutorial_and_tod(void)
{
    const struct {
        const char *title;
        bool tutorial, no_fires;
        int64_t population, treasury;
        uint8_t max_crime;
        sc3k_disaster_kind_t disaster;
    } title_cases[] = {
        {"London Fires", false, true, 200000, 5000, 0, SC3K_DISASTER_FIRE},
        {"london fires", false, true, 200000, 5000, 0, SC3K_DISASTER_FIRE},
        {"Lord of the Locusts", false, false, 50000, 15000, 0, SC3K_DISASTER_LOCUSTS},
        {"Criminalville", false, false, 0, 10000, 40, SC3K_DISASTER_RIOT},
        {"Rags To Riches", false, false, 0, 100000, 0, SC3K_DISASTER_NONE},
        {"Tutorial on Getting Started", true, false, 0, 0, 0, SC3K_DISASTER_NONE},
        {"Tutorial on Transportation", true, false, 0, 0, 0, SC3K_DISASTER_NONE}
    };
    for (size_t i = 0; i < sizeof title_cases / sizeof title_cases[0]; ++i) {
        reset();
        sc3k_sim_ext_setup_scenario(ext, title_cases[i].title, 0);
        CHECK(ext->scenario.active && !strcasecmp(ext->scenario.title, title_cases[i].title));
        CHECK(ext->tutorial_active == title_cases[i].tutorial && ext->tutorial_mask == 0);
        CHECK(ext->scenario.require_no_fires == title_cases[i].no_fires);
        CHECK(ext->scenario.target_pop == title_cases[i].population &&
              ext->scenario.target_treasury == title_cases[i].treasury &&
              ext->scenario.max_avg_crime == title_cases[i].max_crime);
        if (title_cases[i].disaster != SC3K_DISASTER_NONE) {
            sc3k_sim_ext_start_scenario_events(ext, city, meta);
            CHECK(active(title_cases[i].disaster) == 1);
        }
    }
    renamed_retail_scenario();

    reset();
    sc3k_sim_ext_setup_scenario(ext, "London Fires.SNR", 0);
    sc3k_sim_ext_start_scenario_events(ext, city, meta);
    CHECK(active(SC3K_DISASTER_FIRE) == 1);
    reset();
    sc3k_sim_ext_setup_scenario(ext, "Lord of the Locusts.SNR", 0);
    sc3k_sim_ext_start_scenario_events(ext, city, meta);
    CHECK(active(SC3K_DISASTER_LOCUSTS) == 1);
    reset();
    sc3k_sim_ext_setup_scenario(ext, "Rags To Riches.SNR", meta->current_month_index);
    CHECK(ext->scenario.active && ext->scenario.status == 0);
    meta->players[0].treasury_simoleons = 1000000;
    month();
    CHECK(ext->scenario.status == 1);

    reset();
    sc3k_sim_ext_setup_scenario(ext, "Rags To Riches.SNR", meta->current_month_index);
    meta->current_month_index = ext->scenario.start_month + ext->scenario.time_limit_months;
    meta->players[0].treasury_simoleons = 1000000;
    month();
    CHECK(ext->scenario.status == 2);

    reset();
    sc3k_sim_ext_setup_scenario(ext, "London Fires.SNR", meta->current_month_index);
    CHECK(ext->scenario.active && ext->scenario.status == 0);
    for (int i = 0; i < 25; ++i) month();
    CHECK(ext->scenario.status == 2);

    reset();
    sc3k_sim_ext_setup_scenario(ext, "TUTORIAL.SC3", meta->current_month_index);
    CHECK(ext->tutorial_active && ext->tutorial_mask == 0);
    city->road_flags[0][0] = 1;
    sc3k_sim_ext_update_tutorial(ext, city);
    CHECK(ext->tutorial_mask == (1u << 0));
    city->zone_type[0][1] = 1;
    sc3k_sim_ext_update_tutorial(ext, city);
    CHECK(ext->tutorial_mask == ((1u << 0) | (1u << 1)));
    city->building_id[0][2] = 0x3001;
    sc3k_sim_ext_update_tutorial(ext, city);
    CHECK(ext->tutorial_mask == 7u);
    city->utility_mask[0][3] = 4;
    sc3k_sim_ext_update_tutorial(ext, city);
    CHECK(ext->tutorial_mask == 15u);
    sc3k_ui_state_t tutorial_ui = {.sim_ext = ext};
    sc3k_ui_dialog_open(&tutorial_ui, SC3K_DIALOG_BUDGET);
    CHECK(ext->tutorial_mask == 31u);
    month();
    CHECK(ext->tutorial_mask == 63u);

    reset();
    ext->petition = (sc3k_petition_t){.active = true, .kind = 0, .cost_approve = 500};
    meta->players[0].taxes.res_low = 5;
    meta->players[0].treasury_simoleons = 100;
    CHECK(!sc3k_sim_ext_resolve_petition(ext, meta, true));
    CHECK(ext->petition.active && meta->players[0].treasury_simoleons == 100);
    meta->players[0].treasury_simoleons = 1000;
    CHECK(sc3k_sim_ext_resolve_petition(ext, meta, true));
    CHECK(!ext->petition.active && meta->players[0].treasury_simoleons == 500);
    CHECK(meta->players[0].taxes.res_low == 4 && ext->last_sfx_kind == SC3K_SFX_TAX_CHEER);
    ext->petition.active = true;
    CHECK(sc3k_sim_ext_resolve_petition(ext, meta, false));
    CHECK(!ext->petition.active && ext->last_sfx_kind == SC3K_SFX_TAX_BOO);

    reset();
    size_t bytes = 320u * 240u * sizeof(uint32_t);
    uint32_t *fb = calloc(1, bytes), *day = malloc(bytes);
    sc3k_render_ctx_t *ctx = fb ? sc3k_render_create(NULL, fb, 320, 240) : NULL;
    CHECK(fb && day && ctx);
    if (fb && day && ctx) {
        sc3k_ui_state_t ui = {.world_meta = meta, .sim_ext = ext,
            .viewports = {{.cam_x = 16, .cam_z = 16, .zoom = 2}}};
        for (unsigned i = 0; i < 3; ++i) {
            ui.time_of_day = (uint8_t)i;
            CHECK(sc3k_render_frame(ctx, city, &ui));
            if (i == 0) memcpy(day, fb, bytes);
            if (i == 2) CHECK(memcmp(day, fb, bytes) != 0);
        }
        const float phases[] = {0.0f, 0.5f, 1.5f, 2.5f};
        ui.tod_cycle_enabled = true;
        for (size_t i = 0; i < sizeof(phases) / sizeof(phases[0]); ++i) {
            ui.tod_phase = phases[i];
            CHECK(sc3k_render_frame(ctx, city, &ui));
            CHECK(isfinite(ui.tod_phase));
            if (i == 0) memcpy(day, fb, bytes);
            else CHECK(memcmp(day, fb, bytes) != 0);
        }
    }
    sc3k_render_destroy(ctx);
    free(day); free(fb);
}

static void smoothness(void)
{
    reset();
    sc3k_ui_state_t ui = {0};
    sc3k_ui_init_state(&ui, meta, 800, 600, 1.0f);
    ui.viewports[0].cam_x = 5; ui.viewports[0].cam_z = 8;
    ui.cam_glide_active[0] = true; ui.cam_glide_x[0] = 40; ui.cam_glide_z[0] = 30;
    ui.cam_vel_x[0] = 10; ui.cam_vel_z[0] = -10;
    for (int i = 0; i < 300; ++i) sc3k_ui_step_camera_smooth(&ui, meta, 0.016f);
    CHECK(!ui.cam_glide_active[0] && fabsf(ui.viewports[0].cam_x - 40) < 0.01f && fabsf(ui.viewports[0].cam_z - 30) < 0.01f);
    CHECK(ui.cam_vel_x[0] == 0 && ui.cam_vel_z[0] == 0);
    ui.viewports[0].cam_x = -10; ui.viewports[0].cam_z = 100;
    sc3k_ui_step_camera_smooth(&ui, meta, 0.016f);
    CHECK(ui.viewports[0].cam_x == 0 && ui.viewports[0].cam_z == meta->active_map_size);

    const sc3k_dialog_id_t dialogs[] = {SC3K_DIALOG_ORDINANCES, SC3K_DIALOG_LANDMARKS};
    for (size_t i = 0; i < sizeof(dialogs) / sizeof(dialogs[0]); ++i) {
        sc3k_ui_dialog_open(&ui, dialogs[i]);
        for (int j = 0; j < 100; ++j) sc3k_ui_dialog_scroll_wheel(&ui, -1);
        int max = ui.dialog_scroll;
        CHECK(max > 0);
        sc3k_ui_dialog_scroll_wheel(&ui, -1); CHECK(ui.dialog_scroll == max);
        for (int j = 0; j < 100; ++j) sc3k_ui_dialog_scroll_wheel(&ui, 1);
        CHECK(ui.dialog_scroll == 0);
        sc3k_ui_event_t nav = {.kind = SC3K_UI_EV_NAV_DOWN};
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &nav, 800, 600));
        CHECK(ui.dialog_scroll == 1);
        nav.kind = SC3K_UI_EV_NAV_UP;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &nav, 800, 600));
        CHECK(ui.dialog_scroll == 0);
    }
    const sc3k_dialog_id_t tabs[] = {SC3K_DIALOG_ADVISORS, SC3K_DIALOG_LANDMARKS, SC3K_DIALOG_FILES_LOAD};
    const int counts[] = {7, 3, 5};
    for (size_t i = 0; i < sizeof(tabs) / sizeof(tabs[0]); ++i) {
        sc3k_ui_dialog_open(&ui, tabs[i]);
        ui.dialog_tab = counts[i] - 1; ui.dialog_scroll = 2; ui.dialog_selected = 3;
        sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_TAB_NEXT};
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &ev, 800, 600));
        CHECK(ui.dialog_tab == 0 && ui.dialog_scroll == 0 && ui.dialog_selected == -1);
        ev.kind = SC3K_UI_EV_TAB_PREV; ui.dialog_scroll = 2; ui.dialog_selected = 3;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &ev, 800, 600));
        CHECK(ui.dialog_tab == counts[i] - 1 && ui.dialog_scroll == 0 && ui.dialog_selected == -1);
    }

    sc3k_audio_mixer_t mix;
    int16_t samples[SC3K_MIXER_MAX_VOICES + 1][32] = {{0}}, out[2];
    sc3k_audio_mixer_init(&mix);
    for (int i = 0; i < SC3K_MIXER_MAX_VOICES; ++i) {
        CHECK(sc3k_audio_mixer_play_sfx(&mix, samples[i], 32, 1, 1.0f, 0.0f));
        sc3k_audio_mixer_render(&mix, out, 1);
    }
    CHECK(sc3k_audio_mixer_play_sfx(&mix, samples[SC3K_MIXER_MAX_VOICES], 32, 1, 1.0f, 0.0f));
    CHECK(mix.voices[0].pcm == samples[SC3K_MIXER_MAX_VOICES] && mix.voices[0].position == 0);
    for (int i = 1; i < SC3K_MIXER_MAX_VOICES; ++i) CHECK(mix.voices[i].pcm == samples[i]);
}

static void test_net_actions(void)
{
    const sc3k_net_sim_ext_act_t acts[] = {
        {.op = SC3K_EXT_ACT_ORDINANCE, .arg0 = 0},
        {.op = SC3K_EXT_ACT_DEPT_FUNDING, .arg0 = 0, .value = 110},
        {.op = SC3K_EXT_ACT_TAKE_LOAN, .value = 10000},
        {.op = SC3K_EXT_ACT_REPAY_LOAN, .arg0 = 0},
        {.op = SC3K_EXT_ACT_SET_DEAL, .arg0 = 0, .arg1 = 1},
        {.op = SC3K_EXT_ACT_DISASTER, .arg0 = SC3K_DISASTER_FIRE, .x = 10, .y = 10},
        {.op = SC3K_EXT_ACT_DISPATCH, .arg0 = 1, .x = 10, .y = 10},
        {.op = SC3K_EXT_ACT_PETITION, .arg0 = 1}
    };
    size_t ca = _Alignof(sc3k_city_state_t), ma = _Alignof(sc3k_world_meta_t);
    sc3k_city_state_t *other_city = aligned_alloc(ca, (sizeof(*other_city) + ca - 1) / ca * ca);
    sc3k_world_meta_t *other_meta = aligned_alloc(ma, (sizeof(*other_meta) + ma - 1) / ma * ma);
    sc3k_sim_ext_t *other_ext = malloc(sizeof(*other_ext));
    CHECK(other_city && other_meta && other_ext);
    if (other_city && other_meta && other_ext) {
        reset();
        ext->petition = (sc3k_petition_t){.active = true, .kind = 0, .cost_approve = 500};
        memcpy(other_city, city, sizeof(*city));
        memcpy(other_meta, meta, sizeof(*meta));
        memcpy(other_ext, ext, sizeof(*ext));
        for (size_t i = 0; i < sizeof(acts) / sizeof(acts[0]); ++i) {
            CHECK(sc3k_sim_ext_apply_net_act(ext, city, meta, &info, NULL, &acts[i]));
            CHECK(sc3k_sim_ext_apply_net_act(other_ext, other_city, other_meta, &info, NULL, &acts[i]));
            CHECK(memcmp(ext, other_ext, sizeof(*ext)) == 0);
            CHECK(memcmp(city, other_city, sizeof(*city)) == 0);
            CHECK(memcmp(meta, other_meta, sizeof(*meta)) == 0);
            switch (acts[i].op) {
            case SC3K_EXT_ACT_ORDINANCE: CHECK(ext->ordinances_mask == 1); break;
            case SC3K_EXT_ACT_DEPT_FUNDING: CHECK(ext->dept_funding[0] == 110); break;
            case SC3K_EXT_ACT_TAKE_LOAN: CHECK(ext->loans[0].active); break;
            case SC3K_EXT_ACT_REPAY_LOAN: CHECK(!ext->loans[0].active); break;
            case SC3K_EXT_ACT_SET_DEAL: CHECK(ext->deals[0].mode == 1); break;
            case SC3K_EXT_ACT_DISASTER: CHECK(active(SC3K_DISASTER_FIRE) == 1); break;
            case SC3K_EXT_ACT_DISPATCH: CHECK(ext->dispatches[0].active); break;
            case SC3K_EXT_ACT_PETITION: CHECK(!ext->petition.active); break;
            }
        }
    }
    free(other_ext); free(other_meta); free(other_city);
}

static void test_ui_dialogs(void)
{
    uint32_t *fb = calloc(1920u * 1080u, sizeof(*fb));
    CHECK(fb != NULL);
    if (!fb) return;
    reset();
    const char *data_dir = "/srv/storage/games/simcity-3000-unlimited";
    bool has_assets = access("/srv/storage/games/simcity-3000-unlimited/Apps/Res", F_OK) == 0;
    sc3k_assets_t *assets = has_assets ? sc3k_assets_open(data_dir) : NULL;
    if (has_assets) CHECK(assets != NULL);
    const int sizes[][2] = {{1280, 800}, {1920, 1080}};
    for (size_t s = 0; s < 2; ++s) {
        int w = sizes[s][0], h = sizes[s][1];
        sc3k_ui_state_t ui = {0};
        sc3k_ui_init_state(&ui, meta, w, h, 1.0f);
        ui.sim_ext = ext;
        for (int a = 0; a < (assets ? 2 : 1); ++a) {
            ui.assets = a ? assets : NULL;
            sc3k_ui_dialog_open(&ui, SC3K_DIALOG_LANDMARKS);
            ui.dialog_tab = 2;
            memset(fb, 0, (size_t)w * h * sizeof(*fb));
            sc3k_ui_dialog_render(fb, w, h, city, &ui);
            CHECK(fb[(size_t)(h / 2 - 230) * w + w / 2 - 340] != 0);
        }
        ui.assets = NULL;
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_NONE);
        CHECK(ui.active_dialog == SC3K_DIALOG_NONE);
        sc3k_ui_dialog_render(fb, w, h, city, &ui);
        for (int id = 1; id <= SC3K_DIALOG_CHEAT; ++id) {
            memset(fb, 0, (size_t)w * h * sizeof(*fb));
            sc3k_ui_dialog_open(&ui, (sc3k_dialog_id_t)id);
            CHECK(sc3k_ui_point_over_hud(&ui, w, h, 10, 10));
            sc3k_ui_dialog_render(fb, w, h, city, &ui);
            bool varied = false;
            uint32_t first = fb[(size_t)(h / 2 - 230) * w + w / 2 - 340];
            for (int y = h / 2 - 230; y < h / 2 + 230 && !varied; ++y)
                for (int x = w / 2 - 340; x < w / 2 + 340; ++x)
                    if (fb[(size_t)y * w + x] != first) { varied = true; break; }
            CHECK(varied);
            sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_BACK};
            (void)sc3k_ui_handle_event(&ui, city, meta, NULL, &ev, w, h);
            CHECK(ui.active_dialog == SC3K_DIALOG_NONE);
        }
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_ADVISORS);
        sc3k_ui_event_t click = {.kind = SC3K_UI_EV_MOUSE_CLICK,
            .x = w / 2 - 340 + 490, .y = h / 2 - 230 + 400};
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_BUDGET);
        ui.sfx_queue_len = 0; click.x = w / 2 - 340 + 185; click.y = h / 2 - 230 + 50;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ui.sfx_queue_len == 1 && ui.sfx_queue[0] == SC3K_SFX_TAX_CHEER);
        click.x = w / 2 - 340 + 259;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ui.sfx_queue_len == 2 && ui.sfx_queue[1] == SC3K_SFX_TAX_BOO);
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_ADVISORS);
        click.x = w / 2 - 340 + 490; click.y = h / 2 - 230 + 400;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ui.active_dialog == SC3K_DIALOG_PETITION);
        ext->petition = (sc3k_petition_t){.active = true, .kind = 0, .cost_approve = 500};
        meta->players[0].treasury_simoleons = 100;
        click.x = w / 2 - 340 + 30; click.y = h / 2 - 230 + 260;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ext->petition.active && strcmp(ui.dialog_status_msg, "INSUFFICIENT FUNDS") == 0);
        ui.net_multiplayer = true;
        click.x = w / 2 - 340 + 210;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ext->petition.active && strcmp(ui.dialog_status_msg, "QUEUED FOR TURN") == 0 && ui.mp_ext_queue_len == 1 && ui.mp_ext_queue[0].op == SC3K_EXT_ACT_PETITION && ui.mp_ext_queue[0].arg0 == 0);
        ui.mp_ext_queue_len = 0;
        ui.net_multiplayer = false;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(!ext->petition.active && ext->last_sfx_kind == 0);
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_FILES_SAVE);
        CHECK(sc3k_ui_dialog_text_active(&ui));
        CHECK(!ui.save_retail_compat);
        ui.sfx_queue_len = 0;
        click.x = w / 2 - 340 + 20; click.y = h / 2 - 230 + 190;
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(ui.save_retail_compat && ui.sfx_queue_len == 1 && ui.sfx_queue[0] == SC3K_SFX_CHECKBOX);
        CHECK(sc3k_ui_dialog_handle_event(&ui, city, meta, &click, w, h));
        CHECK(!ui.save_retail_compat);
        ui.save_name_buf[0] = 0;
        (void)sc3k_ui_dialog_handle_text(&ui, "../bad", false, true);
        CHECK(ui.pending_action == SC3K_UI_ACT_NONE);
        while (ui.save_name_buf[0]) (void)sc3k_ui_dialog_handle_text(&ui, NULL, true, false);
        (void)sc3k_ui_dialog_handle_text(&ui, "good_city", false, true);
        CHECK(ui.pending_action == SC3K_UI_ACT_SAVE_CITY);
        sc3k_ui_dialog_open(&ui, SC3K_DIALOG_NEW_CITY);
        CHECK(!sc3k_ui_dialog_text_active(&ui));
        ui.new_city_text_field = 1;
        CHECK(sc3k_ui_dialog_text_active(&ui));
        (void)sc3k_ui_dialog_handle_text(&ui, NULL, false, true);
        CHECK(!sc3k_ui_dialog_text_active(&ui));
        sc3k_ui_dialog_close(&ui);
    }
    if (assets) sc3k_assets_close(assets);
    free(fb);
}

static void signposts_and_ticker(void)
{
    reset();
    CHECK(!sc3k_sim_ext_set_signpost(NULL, 0, 0, "A"));
    CHECK(!sc3k_sim_ext_set_signpost(ext, 0, 0, ""));
    CHECK(!sc3k_sim_ext_set_signpost(ext, SC3K_MAX_SIZE, 0, "A"));
    CHECK(!sc3k_sim_ext_set_signpost(ext, 0, SC3K_MAX_SIZE, "A"));
    for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i)
        CHECK(sc3k_sim_ext_set_signpost(ext, (uint16_t)i, 1, "First"));
    CHECK(!sc3k_sim_ext_set_signpost(ext, 40, 1, "Full"));
    CHECK(sc3k_sim_ext_set_signpost(ext, 0, 1, "Updated"));
    CHECK(strcmp(ext->signposts[0].text, "Updated") == 0);
    CHECK(sc3k_sim_ext_remove_signpost(ext, 0, 1));
    CHECK(!sc3k_sim_ext_remove_signpost(ext, 0, 1));
    CHECK(sc3k_sim_ext_set_signpost(ext, 40, 1, "New"));
    sc3k_ui_state_t ui = {0};
    sc3k_ui_init_state(&ui, meta, 800, 600, 1.0f);
    ui.sim_ext = ext;
    snprintf(ext->latest_headline, sizeof(ext->latest_headline), "PARITY HEADLINE");
    sc3k_ui_update_ticker(&ui, city, meta, 0);
    CHECK(strstr(ui.ctrl.ticker_text, "PARITY HEADLINE") != NULL);
}

static void milestone_headlines(void)
{
    reset();
    sc3k_sim_ext_init(ext, 123, 1900);
    sc3k_city_info_t local_info = {.valid = true, .population = 0};
    meta->current_month_index = 120;
    sc3k_sim_ext_step_tick(ext, city, meta, &local_info, NULL, 0);
    CHECK(strstr(ext->latest_headline, "Subway") != NULL);
    CHECK(ext->last_sfx_kind == SC3K_SFX_PETITION_CHEER);
    local_info.population = 2000;
    ext->last_sfx_kind = 0;
    ++meta->current_month_index;
    sc3k_sim_ext_step_tick(ext, city, meta, &local_info, NULL, 0);
    CHECK(strstr(ext->latest_headline, "thriving Town") != NULL);
    CHECK(ext->last_sfx_kind == SC3K_SFX_PETITION_CHEER);
}

int main(void)
{
    adainit();
    size_t ca = _Alignof(sc3k_city_state_t), ma = _Alignof(sc3k_world_meta_t);
    city = aligned_alloc(ca, (sizeof(*city) + ca - 1) / ca * ca);
    meta = aligned_alloc(ma, (sizeof(*meta) + ma - 1) / ma * ma);
    ext = malloc(sizeof(*ext));
    if (!city || !meta || !ext) { fprintf(stderr, "allocation failed\n"); ++failures; }
    else { finance(); disasters(); parity_batch_one(); metrics(); consolidation(); ordinance_effects(); save_roundtrip(); multitile_disaster(); rendering(); scenario_petition_tutorial_and_tod(); smoothness(); test_net_actions(); test_ui_dialogs(); signposts_and_ticker(); milestone_headlines(); }
    free(ext); free(meta); free(city);
    adafinal();
    if (failures) { fprintf(stderr, "parity: %d failure(s)\n", failures); return 1; }
    puts("parity: PASS");
    return 0;
}
