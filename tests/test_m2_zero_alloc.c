#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"
#include <stdio.h>
#include <stdlib.h>

extern void adainit(void);
extern void adafinal(void);
extern void *__real_malloc(size_t size);
extern void *__real_calloc(size_t nmemb, size_t size);
extern void *__real_realloc(void *ptr, size_t size);
static volatile int g_forbid_heap = 0;
static volatile size_t g_heap_allocs = 0;
void *__wrap_malloc(size_t size) { if (g_forbid_heap) ++g_heap_allocs; return __real_malloc(size); }
void *__wrap_calloc(size_t nmemb, size_t size) { if (g_forbid_heap) ++g_heap_allocs; return __real_calloc(nmemb, size); }
void *__wrap_realloc(void *ptr, size_t size) { if (g_forbid_heap) ++g_heap_allocs; return __real_realloc(ptr, size); }
static sc3k_city_state_t state_a, state_b;
static sc3k_world_meta_t meta;
int main(void)
{
    adainit();
    sc3k_sim_init(&state_a,&meta,0x999ULL,SC3K_RULESET_HYBRID_SC3500);
    const uint8_t zones[1]={1}, empty[1]={0}; const uint16_t buildings[1]={0};
    sc3k_blueprint_register(1,1,1,zones,empty,empty,buildings);
    sc3k_city_state_t *a=&state_a,*b=&state_b;
    sc3k_player_attach_req_t req={.joining_player_slot=1,.target_neighbor_slot=0,
        .attach_direction=SC3K_ATTACH_EAST,.initial_span_chunks=1};
    sc3k_trade_contract_t deal={.contract_id=1,.seller_player=0,.buyer_player=1,
        .resource_type=0,.stance=SC3K_DEAL_STANDARD_TRADE,.max_units_per_month=50,.price_per_unit=10};
    int m5_failed=0;
    g_forbid_heap=1;
    if(!sc3k_cadastral_attach_player(a,&meta,&req)) m5_failed=1;
    const uint16_t types[]={102,103,1};
    for(unsigned j=0;j<sizeof(types)/sizeof(types[0]);++j) {
        for(uint8_t player=0;player<2;++player) {
            sc3k_tool_command_t c={.player_slot=player,.cmd_kind=SC3K_CMD_BUILD_LINE,
                .tool_subtype=types[j],.start_x=(uint16_t)(575+player),
                .end_x=(uint16_t)(575+player),.start_y=(uint16_t)(460+j),.end_y=(uint16_t)(460+j)};
            if(sc3k_sim_apply_command(a,&meta,&c)<0) m5_failed=1;
        }
    }
    if((sc3k_border_check_links(a,0,1)&(SC3K_PIPE_POWER|SC3K_PIPE_WATER|SC3K_PIPE_ROAD)) !=
       (SC3K_PIPE_POWER|SC3K_PIPE_WATER|SC3K_PIPE_ROAD)) m5_failed=1;
    if(!sc3k_trade_upsert_contract(&meta,a,&deal)) m5_failed=1;
    for(int i=0;i<1000;++i) {
        if(i==500) {
            deal.breaker_open=1;
            if(!sc3k_trade_upsert_contract(&meta,a,&deal)) m5_failed=1;
        }
        if(i%20==0) {
            static const uint8_t kinds[]={SC3K_CMD_BUILD_LINE,SC3K_CMD_PAINT_RECT,SC3K_CMD_FLOOD_FILL_ZONE,SC3K_CMD_PLACE_BUILDING,SC3K_CMD_STAMP_BLUEPRINT,SC3K_CMD_PAINT_RECT,SC3K_CMD_COMMIT_GHOSTS,SC3K_CMD_BULLDOZE_RECT,SC3K_CMD_UNDO_LAST,SC3K_CMD_TERRAFORM,SC3K_CMD_PAINT_DISTRICT,SC3K_CMD_SET_JUNC_RULE};
            unsigned n=(unsigned)(i/20)% (sizeof(kinds)/sizeof(kinds[0]));
            sc3k_tool_command_t c={0}; c.cmd_kind=kinds[n]; c.tool_subtype=1;
            c.start_x=455; c.end_x=455; c.start_y=455; c.end_y=455;
            if(n==3) c.tool_subtype=0x3003;
            if(n==5) c.modifiers=SC3K_MOD_GHOST_PLANNING;
            (void)sc3k_sim_apply_command(a,&meta,&c);
            (void)sc3k_cadastral_quote_price(a,0,7,6);
            (void)sc3k_cadastral_purchase(a,&meta,0,7,6);
        }
        sc3k_sim_step_tick(a,b,&meta);
        sc3k_city_state_t *t=a; a=b; b=t;
    }
    g_forbid_heap=0;
    size_t allocations=g_heap_allocs;
    adafinal();
    if(allocations!=0) { fprintf(stderr,"M2 zero-alloc: %zu heap allocations\n",allocations); return 1; }
    if(m5_failed) { fprintf(stderr,"M5 zero-alloc setup or trade failed\n"); return 1; }
    puts("GATE M2 ZERO-ALLOC PASS: 0 heap allocations over 1000 ticks");
    return 0;
}
