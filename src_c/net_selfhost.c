#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"

#include <sys/socket.h>
#include <sys/uio.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

#define NET_MAGIC UINT32_C(0x53433337) /* v3: chunked EXT_SYNC + EXT_SYNC_ACK + ACT_SIM_EXT + JOIN_ACK ext_sync cap. */
enum { NET_HEADER_SIZE = 20, JOIN_REQ_SIZE = 12, CURSOR_SIZE = 12,
       JOIN_ACK_SIZE = 20 + 4 * SC3K_MAX_PLAYERS, ACTION_CAP = 64,
       LOCAL_QUEUE_CAP = 2 * ACTION_CAP, HISTORY_CAP = 128,
       COMMIT_CAP = SC3K_MAX_PLAYERS * ACTION_CAP + SC3K_MAX_PLAYERS - 1,
       TURN_PREFIX_SIZE = 19, UDP_PACKET_CAP = 1200, UDP_RECV_CAP = 65507,
       PAYLOAD_CAP = UDP_PACKET_CAP - NET_HEADER_SIZE, RETRY_NS = 10000000,
       EXT_SYNC_MAX_BYTES = 10500, EXT_SYNC_CHUNK_HDR = 8,
       EXT_SYNC_CHUNK_BYTES = 1000, EXT_SYNC_MAX_CHUNKS = 11 };
enum { JOIN_REQ = 1, JOIN_ACK, TURN_INPUT, TURN_COMMIT, CURSOR, EXT_SYNC, EXT_SYNC_ACK };
enum { ACT_ATTACH = 1, ACT_CMD, ACT_TRADE, ACT_PURCHASE, ACT_TRANSIT, ACT_SIM_EXT };

typedef struct {
    uint8_t msg_type, player_slot;
    uint16_t payload_len;
    uint32_t seq;
    uint64_t tick;
} net_header_t;

typedef struct {
    uint64_t global_seed, current_tick;
    uint8_t ruleset, assigned_slot;
    bool accepted, loaded_city, has_ext_sync;
    uint32_t mayor_colors[SC3K_MAX_PLAYERS];
} join_ack_t;

typedef struct {
    uint8_t kind;
    union {
        sc3k_player_attach_req_t attach;
        sc3k_tool_command_t cmd;
        sc3k_trade_contract_t trade;
        struct { uint8_t player_slot, cy, cx; } purchase;
        struct { uint8_t line_id; sc3k_transit_line_t line; } transit;
        sc3k_net_sim_ext_act_t sim_ext;
    };
} net_action_t;

typedef struct {
    bool active;
    struct sockaddr_in addr;
    sc3k_player_attach_req_t attach_req;
    bool attach_pending;
    uint64_t input_wait_ns;
    uint64_t last_acked_tick;
    bool ext_sync_acked, ext_sync_cached;
    uint64_t ext_sync_tick, last_ext_sync_ns;
    uint16_t ext_sync_len;
    uint8_t ext_sync_buf[EXT_SYNC_MAX_BYTES];
} net_peer_t;

typedef struct {
    bool valid;
    uint64_t tick;
    size_t count;
    net_action_t actions[ACTION_CAP];
} turn_input_t;

typedef struct {
    bool valid;
    uint64_t tick, hash;
} turn_hash_t;

typedef struct {
    bool valid;
    uint64_t tick;
    size_t count;
    turn_hash_t hash;
    net_action_t actions[COMMIT_CAP];
    uint8_t senders[COMMIT_CAP];
} turn_commit_t;

struct sc3k_net_ctx {
    sc3k_net_sim_ext_encode_cb_t sim_ext_encode_cb;
    sc3k_net_sim_ext_decode_cb_t sim_ext_decode_cb;
    void *sim_ext_sync_user;
    sc3k_net_sim_ext_cb_t sim_ext_cb;
    void *sim_ext_user;
    int fd;
    uint16_t bound_port;
    bool is_host;
    bool protocol_mismatch;
    bool mismatch_warned;
    bool transport_failed;
    bool ext_sync_valid;
    bool ext_sync_ready_to_decode;
    bool ext_start_set;
    uint64_t ext_start_tick;
    bool ext_baseline_valid;
    uint16_t ext_baseline_len;
    uint8_t ext_baseline_buf[EXT_SYNC_MAX_BYTES];
    uint64_t ext_sync_tick, ext_sync_inflight_tick;
    uint16_t ext_sync_total_len;
    uint16_t ext_sync_chunk_mask;
    uint8_t ext_sync_buf[EXT_SYNC_MAX_BYTES];
    uint8_t max_players, wait_peers;
    bool loaded_city;
    uint32_t hash_interval, next_seq;
    uint64_t current_tick;
    net_peer_t peers[SC3K_MAX_PLAYERS]; /* Slot 0 belongs to the host. */
    bool reclaim_valid[SC3K_MAX_PLAYERS];
    struct sockaddr_in reclaim_addr[SC3K_MAX_PLAYERS];
    uint64_t reclaim_tick[SC3K_MAX_PLAYERS];
    sc3k_player_attach_req_t client_attach_req;
    bool client_initialized, ack_loaded_city, ack_has_ext_sync;
    uint8_t ack_ruleset;
    uint64_t ack_seed, ack_tick, last_join_ns, last_input_ns;
    net_action_t local_actions[LOCAL_QUEUE_CAP];
    size_t local_count;
    uint64_t queued_seq;
    uint64_t local_seqs[LOCAL_QUEUE_CAP];
    uint64_t pending_seqs[ACTION_CAP];
    uint64_t committed_seq;
    uint64_t settled_max;
    uint64_t rejected_count;
    turn_input_t incoming[SC3K_MAX_PLAYERS];
    turn_input_t pending_input;
    turn_hash_t client_hash, pending_input_hash;
    turn_commit_t commit_ring[HISTORY_CAP];
    turn_hash_t hash_ring[HISTORY_CAP];
    sc3k_remote_cursor_t remote_cursors[SC3K_MAX_PLAYERS];
    bool remote_cursor_active[SC3K_MAX_PLAYERS];
    uint64_t remote_cursor_last_ns[SC3K_MAX_PLAYERS];
    uint32_t remote_cursor_seq[SC3K_MAX_PLAYERS];
    bool remote_cursor_seen[SC3K_MAX_PLAYERS];
    uint32_t mayor_colors[SC3K_MAX_PLAYERS];
    sc3k_city_state_t *scratch;
    sc3k_net_stats_t stats;
};

static const uint64_t CURSOR_TTL_NS = UINT64_C(2000000000);
static const uint64_t INPUT_TIMEOUT_NS = UINT64_C(10000000000);

static void expire_remote_cursors(sc3k_net_ctx_t *net)
{
    uint64_t now = sc3k_monotonic_ns();
    if (!now)
        return;
    for (size_t slot = 0; slot < SC3K_MAX_PLAYERS; ++slot) {
        if (net->remote_cursor_active[slot] && net->remote_cursor_last_ns[slot] &&
            now - net->remote_cursor_last_ns[slot] >= CURSOR_TTL_NS) {
            net->remote_cursors[slot] = (sc3k_remote_cursor_t){0};
            net->remote_cursor_active[slot] = false;
            net->remote_cursor_last_ns[slot] = 0;
        }
    }
}

static inline void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline uint16_t get_u16(const uint8_t *p)
{ return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

static inline void put_u32(uint8_t *p, uint32_t v)
{
    put_u16(p, (uint16_t)v);
    put_u16(p + 2, (uint16_t)(v >> 16));
}

static inline uint32_t get_u32(const uint8_t *p)
{ return get_u16(p) | ((uint32_t)get_u16(p + 2) << 16); }

static inline void put_u64(uint8_t *p, uint64_t v)
{
    put_u32(p, (uint32_t)v);
    put_u32(p + 4, (uint32_t)(v >> 32));
}

static inline uint64_t get_u64(const uint8_t *p)
{ return get_u32(p) | ((uint64_t)get_u32(p + 4) << 32); }

static inline void put_i32(uint8_t *p, int32_t v) { put_u32(p, (uint32_t)v); }
static inline int32_t get_i32(const uint8_t *p)
{
    uint32_t v = get_u32(p);
    return v <= INT32_MAX ? (int32_t)v : -1 - (int32_t)(UINT32_MAX - v);
}

static void put_header(uint8_t *p, net_header_t h)
{
    put_u32(p, NET_MAGIC);
    p[4] = h.msg_type;
    p[5] = h.player_slot;
    put_u16(p + 6, h.payload_len);
    put_u32(p + 8, h.seq);
    put_u64(p + 12, h.tick);
}

static bool get_header(const uint8_t *p, size_t len, net_header_t *h)
{
    if (len < NET_HEADER_SIZE || get_u32(p) != NET_MAGIC ||
        get_u16(p + 6) != len - NET_HEADER_SIZE)
        return false;
    *h = (net_header_t){ p[4], p[5], get_u16(p + 6), get_u32(p + 8), get_u64(p + 12) };
    return true;
}

/* Fixed-size payload codecs require the caller to check the payload length. */
static void put_join_req(uint8_t *p, const sc3k_player_attach_req_t *req)
{
    const uint8_t fields[] = { req->joining_player_slot, req->target_neighbor_slot,
        req->attach_direction, req->anchor_chunk_x, req->anchor_chunk_y, req->initial_span_chunks };
    memcpy(p, fields, sizeof fields);
    put_u16(p + 6, 0);
    put_u32(p + 8, req->mayor_color_rgba);
}

static sc3k_player_attach_req_t get_join_req(const uint8_t *p)
{
    return (sc3k_player_attach_req_t){ p[0], p[1], p[2], p[3], p[4], p[5], 0, get_u32(p + 8) };
}

static void put_join_ack(uint8_t *p, const join_ack_t *ack)
{
    put_u64(p, ack->global_seed);
    put_u64(p + 8, ack->current_tick);
    p[16] = ack->ruleset;
    p[17] = ack->assigned_slot;
    p[18] = ack->accepted;
    p[19] = (uint8_t)((ack->loaded_city ? 1u : 0u) | (ack->has_ext_sync ? 2u : 0u));
    for (size_t i = 0; i < SC3K_MAX_PLAYERS; ++i)
        put_u32(p + 20 + 4 * i, ack->mayor_colors[i]);
}

static void get_join_ack(const uint8_t *p, join_ack_t *ack)
{
    *ack = (join_ack_t){ .global_seed = get_u64(p), .current_tick = get_u64(p + 8),
        .ruleset = p[16], .assigned_slot = p[17], .accepted = p[18] != 0,
        .loaded_city = (p[19] & 1u) != 0, .has_ext_sync = (p[19] & 2u) != 0 };
    for (size_t i = 0; i < SC3K_MAX_PLAYERS; ++i)
        ack->mayor_colors[i] = get_u32(p + 20 + 4 * i);
}

static void put_cursor(uint8_t *p, const sc3k_remote_cursor_t *c)
{
    put_u16(p, c->cursor_tile_x);
    put_u16(p + 2, c->cursor_tile_y);
    put_u16(p + 4, c->preview_end_x);
    put_u16(p + 6, c->preview_end_y);
    put_u16(p + 8, c->active_tool_subtype);
    p[10] = c->player_slot;
    p[11] = c->is_dragging_preview;
}

static sc3k_remote_cursor_t get_cursor(const uint8_t *p)
{
    return (sc3k_remote_cursor_t){ get_u16(p), get_u16(p + 2), get_u16(p + 4),
        get_u16(p + 6), get_u16(p + 8), p[10], p[11] };
}

/* A one-byte action tag precedes the payload. Transit carries only its active stops. */
static size_t action_payload_size(uint8_t kind, uint8_t stops)
{
    switch (kind) {
    case ACT_ATTACH:   return JOIN_REQ_SIZE;
    case ACT_CMD:      return 16;
    case ACT_TRADE:    return 20;
    case ACT_PURCHASE: return 3;
    case ACT_TRANSIT:  return stops <= SC3K_MAX_LINE_STOPS ? 9 + 4 * (size_t)stops : 0;
    case ACT_SIM_EXT:  return 16;
    default:           return 0;
    }
}

static size_t action_wire_size(const net_action_t *a)
{
    size_t size = action_payload_size(a->kind, a->kind == ACT_TRANSIT ? a->transit.line.stop_count : 0);
    return size ? size + 1 : 0;
}

static bool action_equal(const net_action_t *a, const net_action_t *b)
{
    if (a->kind != b->kind)
        return false;
    switch (a->kind) {
    case ACT_ATTACH:
        return a->attach.joining_player_slot == b->attach.joining_player_slot &&
            a->attach.attach_direction == b->attach.attach_direction &&
            a->attach.initial_span_chunks == b->attach.initial_span_chunks;
    case ACT_CMD:
        return a->cmd.start_x == b->cmd.start_x && a->cmd.start_y == b->cmd.start_y &&
            a->cmd.end_x == b->cmd.end_x && a->cmd.end_y == b->cmd.end_y &&
            a->cmd.tool_subtype == b->cmd.tool_subtype && a->cmd.cmd_kind == b->cmd.cmd_kind &&
            a->cmd.modifiers == b->cmd.modifiers && a->cmd.player_slot == b->cmd.player_slot;
    case ACT_TRADE:
        return a->trade.contract_id == b->trade.contract_id &&
            a->trade.seller_player == b->trade.seller_player &&
            a->trade.buyer_player == b->trade.buyer_player &&
            a->trade.required_pipe_mask == b->trade.required_pipe_mask &&
            a->trade.resource_type == b->trade.resource_type && a->trade.stance == b->trade.stance &&
            a->trade.breaker_open == b->trade.breaker_open &&
            a->trade.max_units_per_month == b->trade.max_units_per_month &&
            a->trade.price_per_unit == b->trade.price_per_unit &&
            a->trade.cancellation_penalty == b->trade.cancellation_penalty;
    case ACT_PURCHASE:
        return a->purchase.player_slot == b->purchase.player_slot &&
            a->purchase.cy == b->purchase.cy && a->purchase.cx == b->purchase.cx;
    case ACT_SIM_EXT:
        return a->sim_ext.op == b->sim_ext.op && a->sim_ext.arg0 == b->sim_ext.arg0 &&
            a->sim_ext.arg1 == b->sim_ext.arg1 && a->sim_ext.pad == b->sim_ext.pad &&
            a->sim_ext.x == b->sim_ext.x && a->sim_ext.y == b->sim_ext.y &&
            a->sim_ext.value == b->sim_ext.value && a->sim_ext.extra == b->sim_ext.extra;
    case ACT_TRANSIT: {
        const sc3k_transit_line_t *x = &a->transit.line, *y = &b->transit.line;
        if (a->transit.line_id != b->transit.line_id || x->stop_count != y->stop_count ||
            x->stop_count > SC3K_MAX_LINE_STOPS || x->transit_mode != y->transit_mode ||
            x->headway_budget_pct != y->headway_budget_pct || x->owner_player != y->owner_player ||
            x->line_color_rgba != y->line_color_rgba)
            return false;
        for (size_t i = 0; i < x->stop_count; ++i)
            if (x->stop_x[i] != y->stop_x[i] || x->stop_y[i] != y->stop_y[i])
                return false;
        return true;
    }
    default:
        return false;
    }
}

static size_t put_action(uint8_t *p, size_t cap, const net_action_t *a)
{
    size_t size = action_wire_size(a);
    if (!size || cap < size)
        return 0;
    *p++ = a->kind;
    switch (a->kind) {
    case ACT_ATTACH:
        put_join_req(p, &a->attach);
        break;
    case ACT_CMD: {
        const sc3k_tool_command_t *c = &a->cmd;
        put_u16(p, c->start_x);
        put_u16(p + 2, c->start_y);
        put_u16(p + 4, c->end_x);
        put_u16(p + 6, c->end_y);
        put_u16(p + 8, c->tool_subtype);
        p[10] = c->cmd_kind;
        p[11] = c->modifiers;
        p[12] = c->player_slot;
        memset(p + 13, 0, 3);
        break;
    }
    case ACT_TRADE: {
        const sc3k_trade_contract_t *t = &a->trade;
        put_u16(p, t->contract_id);
        p[2] = t->seller_player;
        p[3] = t->buyer_player;
        p[4] = t->required_pipe_mask;
        p[5] = t->resource_type;
        p[6] = t->stance;
        p[7] = t->breaker_open;
        put_u32(p + 8, t->max_units_per_month);
        put_i32(p + 12, t->price_per_unit);
        put_i32(p + 16, t->cancellation_penalty);
        break;
    }
    case ACT_PURCHASE:
        p[0] = a->purchase.player_slot;
        p[1] = a->purchase.cy;
        p[2] = a->purchase.cx;
        break;
    case ACT_SIM_EXT:
        p[0] = a->sim_ext.op;
        p[1] = a->sim_ext.arg0;
        p[2] = a->sim_ext.arg1;
        p[3] = a->sim_ext.pad;
        put_u16(p + 4, a->sim_ext.x);
        put_u16(p + 6, a->sim_ext.y);
        put_i32(p + 8, a->sim_ext.value);
        put_u32(p + 12, a->sim_ext.extra);
        break;
    case ACT_TRANSIT: {
        const sc3k_transit_line_t *l = &a->transit.line;
        p[0] = a->transit.line_id;
        p[1] = l->stop_count;
        p[2] = l->transit_mode;
        p[3] = l->headway_budget_pct;
        p[4] = l->owner_player;
        put_u32(p + 5, l->line_color_rgba);
        for (size_t i = 0; i < l->stop_count; ++i) {
            put_u16(p + 9 + 4 * i, l->stop_x[i]);
            put_u16(p + 11 + 4 * i, l->stop_y[i]);
        }
        break;
    }
    }
    return size;
}

static size_t get_action(const uint8_t *p, size_t len, net_action_t *a)
{
    if (len < 2 || (*p == ACT_TRANSIT && len < 3))
        return 0;
    uint8_t kind = *p++;
    size_t size = action_payload_size(kind, kind == ACT_TRANSIT ? p[1] : 0);
    if (!size || len <= size)
        return 0;
    *a = (net_action_t){ .kind = kind };
    switch (kind) {
    case ACT_ATTACH:
        a->attach = get_join_req(p);
        break;
    case ACT_CMD:
        a->cmd = (sc3k_tool_command_t){ get_u16(p), get_u16(p + 2), get_u16(p + 4),
            get_u16(p + 6), get_u16(p + 8), p[10], p[11], p[12], {0} };
        break;
    case ACT_TRADE:
        a->trade = (sc3k_trade_contract_t){ get_u16(p), p[2], p[3], p[4], p[5], p[6], p[7],
            get_u32(p + 8), get_i32(p + 12), get_i32(p + 16) };
        break;
    case ACT_PURCHASE:
        a->purchase.player_slot = p[0];
        a->purchase.cy = p[1];
        a->purchase.cx = p[2];
        break;
    case ACT_SIM_EXT:
        a->sim_ext = (sc3k_net_sim_ext_act_t){ p[0], p[1], p[2], p[3],
            get_u16(p + 4), get_u16(p + 6), get_i32(p + 8), get_u32(p + 12) };
        break;
    case ACT_TRANSIT: {
        sc3k_transit_line_t *l = &a->transit.line;
        a->transit.line_id = p[0];
        l->stop_count = p[1];
        l->transit_mode = p[2];
        l->headway_budget_pct = p[3];
        l->owner_player = p[4];
        l->line_color_rgba = get_u32(p + 5);
        for (size_t i = 0; i < l->stop_count; ++i) {
            l->stop_x[i] = get_u16(p + 9 + 4 * i);
            l->stop_y[i] = get_u16(p + 11 + 4 * i);
        }
        break;
    }
    }
    return size + 1;
}

static bool same_endpoint(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void release_peer(sc3k_net_ctx_t *net, uint8_t slot)
{
    if (net->peers[slot].active)
        --net->stats.peer_count;
    net->peers[slot] = (net_peer_t){0};
    net->incoming[slot].valid = false;
    net->incoming[slot].count = 0;
    net->remote_cursor_active[slot] = false;
    net->remote_cursor_seen[slot] = false;
}

static bool send_packet(sc3k_net_ctx_t *net, struct sockaddr_in *addr, uint8_t type,
                        uint8_t slot, uint64_t tick, uint8_t *payload, uint16_t len)
{
    if (len > PAYLOAD_CAP || net->transport_failed)
        return false;
    uint8_t header[NET_HEADER_SIZE];
    put_header(header, (net_header_t){ type, slot, len, net->next_seq++, tick });
    struct iovec parts[] = { { header, sizeof header }, { payload, len } };
    struct msghdr msg = { .msg_name = addr, .msg_namelen = sizeof *addr,
                          .msg_iov = parts, .msg_iovlen = 2 };
    ssize_t sent;
    do {
        sent = sendmsg(net->fd, &msg, 0);
    } while (sent < 0 && errno == EINTR);
    if (sent < 0 && errno == EMSGSIZE) {
        fprintf(stderr, "Error: UDP packet exceeds transport size limit\n");
        if (net->is_host) {
            for (uint8_t i = 1; i < net->max_players; ++i) {
                if ((net->peers[i].active || net->peers[i].attach_pending) &&
                    same_endpoint(&net->peers[i].addr, addr)) {
                    if (net->peers[i].active) {
                        net->reclaim_valid[i] = true;
                        net->reclaim_addr[i] = net->peers[i].addr;
                        net->reclaim_tick[i] = net->peers[i].last_acked_tick;
                    }
                    release_peer(net, i);
                    break;
                }
            }
        } else {
            net->transport_failed = true;
            net->stats.connected = false;
        }
    }
    if (sent != (ssize_t)(sizeof header + len))
        return false;
    net->stats.bytes_sent += (uint64_t)sent;
    return true;
}

uint64_t sc3k_monotonic_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

_Static_assert(sizeof(sc3k_city_state_t) % alignof(sc3k_city_state_t) == 0,
               "aligned_alloc size multiple");

static sc3k_net_ctx_t *create_net(uint16_t port, uint32_t hash_interval)
{
    sc3k_net_ctx_t *net = calloc(1, sizeof *net);
    if (!net)
        return NULL;
    net->fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (net->fd < 0)
        goto fail;
    int flags = fcntl(net->fd, F_GETFL);
    if (flags < 0 || fcntl(net->fd, F_SETFL, flags | O_NONBLOCK) < 0 ||
        fcntl(net->fd, F_SETFD, FD_CLOEXEC) < 0)
        goto fail;
    struct sockaddr_in local = { .sin_family = AF_INET, .sin_port = htons(port),
                                 .sin_addr.s_addr = htonl(INADDR_ANY) };
    socklen_t len = sizeof local;
    if (bind(net->fd, (struct sockaddr *)&local, len) < 0 ||
        getsockname(net->fd, (struct sockaddr *)&local, &len) < 0)
        goto fail;
    net->scratch = aligned_alloc(alignof(sc3k_city_state_t), sizeof *net->scratch);
    if (!net->scratch)
        goto fail;
    net->bound_port = ntohs(local.sin_port);
    net->hash_interval = hash_interval;
    return net;
fail:
    sc3k_net_destroy(net);
    return NULL;
}

sc3k_net_ctx_t *sc3k_net_create_host(uint16_t port, uint8_t max_players, uint32_t hash_interval)
{
    if (!max_players || max_players > SC3K_MAX_PLAYERS)
        return NULL;
    sc3k_net_ctx_t *net = create_net(port, hash_interval);
    if (net) {
        net->is_host = true;
        net->max_players = max_players;
        net->stats.connected = true;
    }
    return net;
}

uint16_t sc3k_net_bound_port(const sc3k_net_ctx_t *net)
{ return net ? net->bound_port : 0; }

void sc3k_net_configure_host(sc3k_net_ctx_t *net, uint8_t wait_peers, bool loaded_city)
{
    if (net && net->is_host) {
        net->wait_peers = wait_peers < net->max_players ? wait_peers : net->max_players - 1;
        net->loaded_city = loaded_city;
    }
}

static void send_join_req(sc3k_net_ctx_t *net, uint64_t now)
{
    uint8_t payload[JOIN_REQ_SIZE];
    put_join_req(payload, &net->client_attach_req);
    send_packet(net, &net->peers[0].addr, JOIN_REQ, net->stats.assigned_slot,
                net->current_tick, payload, sizeof payload);
    net->last_join_ns = now;
}

sc3k_net_ctx_t *sc3k_net_create_client(const char *host_ip, uint16_t port,
                                      const sc3k_player_attach_req_t *attach_req,
                                      uint32_t hash_interval)
{
    struct sockaddr_in host = { .sin_family = AF_INET, .sin_port = htons(port) };
    if (!host_ip || !port || !attach_req || inet_pton(AF_INET, host_ip, &host.sin_addr) != 1)
        return NULL;
    sc3k_net_ctx_t *net = create_net(0, hash_interval);
    if (!net)
        return NULL;
    net->max_players = SC3K_MAX_PLAYERS;
    net->stats.assigned_slot = UINT8_MAX;
    net->peers[0].addr = host;
    net->client_attach_req = *attach_req;

    send_join_req(net, sc3k_monotonic_ns());
    return net;
}

void sc3k_net_destroy(sc3k_net_ctx_t *net)
{
    if (!net)
        return;
    if (net->fd >= 0)
        close(net->fd);
    free(net->scratch);
    free(net);
}

static bool queue_action(sc3k_net_ctx_t *net, const net_action_t *action)
{
    if (!net || net->local_count >= ACTION_CAP)
        return false;
    net->local_seqs[net->local_count] = ++net->queued_seq;
    net->local_actions[net->local_count++] = *action;
    return true;
}

void sc3k_net_set_sim_ext_callback(sc3k_net_ctx_t *net, sc3k_net_sim_ext_cb_t cb, void *user)
{
    if (net) {
        net->sim_ext_cb = cb;
        net->sim_ext_user = user;
    }
}

void sc3k_net_set_sim_ext_sync_callbacks(sc3k_net_ctx_t *net, sc3k_net_sim_ext_encode_cb_t encode_cb,
                                          sc3k_net_sim_ext_decode_cb_t decode_cb, void *user)
{
    if (net) { net->sim_ext_encode_cb = encode_cb; net->sim_ext_decode_cb = decode_cb; net->sim_ext_sync_user = user; }
}

bool sc3k_net_queue_sim_ext(sc3k_net_ctx_t *net, const sc3k_net_sim_ext_act_t *act)
{ return act && queue_action(net, &(net_action_t){ .kind = ACT_SIM_EXT, .sim_ext = *act }); }

bool sc3k_net_queue_command(sc3k_net_ctx_t *net, const sc3k_tool_command_t *cmd)
{ return cmd && queue_action(net, &(net_action_t){ .kind = ACT_CMD, .cmd = *cmd }); }

bool sc3k_net_queue_trade(sc3k_net_ctx_t *net, const sc3k_trade_contract_t *deal)
{ return deal && queue_action(net, &(net_action_t){ .kind = ACT_TRADE, .trade = *deal }); }

bool sc3k_net_queue_purchase(sc3k_net_ctx_t *net, uint8_t player_slot, uint8_t cy, uint8_t cx)
{
    return queue_action(net, &(net_action_t){ .kind = ACT_PURCHASE, .purchase = { player_slot, cy, cx } });
}

bool sc3k_net_queue_transit(sc3k_net_ctx_t *net, uint8_t line_id, const sc3k_transit_line_t *line)
{
    return line && line_id < SC3K_MAX_TRANSIT_LINES && line->stop_count <= SC3K_MAX_LINE_STOPS &&
        queue_action(net, &(net_action_t){ .kind = ACT_TRANSIT, .transit = { line_id, *line } });
}

bool sc3k_net_send_cursor(sc3k_net_ctx_t *net, const sc3k_remote_cursor_t *cursor)
{
    if (!net || !cursor || !net->stats.connected)
        return false;
    sc3k_remote_cursor_t local = *cursor;
    local.player_slot = net->stats.assigned_slot;
    uint8_t payload[CURSOR_SIZE];
    put_cursor(payload, &local);
    if (!net->is_host)
        return send_packet(net, &net->peers[0].addr, CURSOR, local.player_slot,
                           net->current_tick, payload, sizeof payload);

    bool ok = true;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        if (net->peers[slot].active &&
            !send_packet(net, &net->peers[slot].addr, CURSOR, local.player_slot,
                         net->current_tick, payload, sizeof payload))
            ok = false;
    }
    return ok;
}

void sc3k_net_get_remote_cursors(const sc3k_net_ctx_t *net,
                                 sc3k_remote_cursor_t out[SC3K_MAX_PLAYERS],
                                 bool active[SC3K_MAX_PLAYERS])
{
    uint64_t now = net ? sc3k_monotonic_ns() : 0;
    for (size_t slot = 0; slot < SC3K_MAX_PLAYERS; ++slot) {
        bool live = net && net->remote_cursor_active[slot] &&
                    (!now || !net->remote_cursor_last_ns[slot] ||
                     now - net->remote_cursor_last_ns[slot] < CURSOR_TTL_NS);
        if (out)
            out[slot] = live ? net->remote_cursors[slot] : (sc3k_remote_cursor_t){0};
        if (active)
            active[slot] = live;
    }
}

void sc3k_net_get_stats(const sc3k_net_ctx_t *net, sc3k_net_stats_t *out)
{
    if (out)
        *out = net ? net->stats : (sc3k_net_stats_t){0};
}

uint64_t sc3k_net_queued_seq(const sc3k_net_ctx_t *net)
{ return net ? net->queued_seq : 0; }

uint64_t sc3k_net_committed_seq(const sc3k_net_ctx_t *net)
{ return net ? net->committed_seq : 0; }

uint64_t sc3k_net_ext_sync_tick(const sc3k_net_ctx_t *net, bool *valid_out)
{
    if (valid_out) *valid_out = net && net->ext_sync_valid;
    return net && net->ext_sync_valid ? net->ext_sync_tick : 0;
}

uint64_t sc3k_net_rejected_count(const sc3k_net_ctx_t *net)
{ return net ? net->rejected_count : 0; }

static bool apply_action(sc3k_net_ctx_t *net, sc3k_city_state_t *state, sc3k_world_meta_t *meta,
                         const net_action_t *a)
{
    switch (a->kind) {
    case ACT_ATTACH:
        return sc3k_cadastral_attach_player(state, meta, &a->attach);
    case ACT_CMD:
        return sc3k_sim_apply_command(state, meta, &a->cmd) >= 0;
    case ACT_TRADE:
        return sc3k_trade_upsert_contract(meta, state, &a->trade);
    case ACT_PURCHASE:
        return sc3k_cadastral_purchase(state, meta, a->purchase.player_slot, a->purchase.cy, a->purchase.cx);
    case ACT_TRANSIT:
        return sc3k_transit_upsert_line(meta, a->transit.line_id, &a->transit.line);
    case ACT_SIM_EXT:
        return net->sim_ext_cb ? net->sim_ext_cb(net->sim_ext_user, &a->sim_ext, state, meta) : false;
    }
    return false;
}

/* Turns carry a count, a hash flag, the hash tick and value, then the actions. */
static uint16_t put_turn(uint8_t *p, size_t cap, const net_action_t *actions,
                         const uint8_t *senders, size_t count, turn_hash_t hash)
{
    if (cap < TURN_PREFIX_SIZE) return 0;
    put_u16(p, (uint16_t)count);
    p[2] = hash.valid;
    put_u64(p + 3, hash.tick);
    put_u64(p + 11, hash.hash);
    size_t pos = TURN_PREFIX_SIZE;
    for (size_t i = 0; i < count; ++i) {
        if (senders != NULL) {
            if (pos >= cap) return 0;
            p[pos++] = senders[i];
        }
        size_t used = put_action(p + pos, cap - pos, &actions[i]);
        if (!used)
            return 0;
        pos += used;
    }
    return (uint16_t)pos;
}

static bool get_turn(const uint8_t *p, size_t len, net_action_t *actions,
                     uint8_t *senders, size_t cap, size_t *count, turn_hash_t *hash)
{
    if (len < TURN_PREFIX_SIZE || p[2] > 1)
        return false;
    size_t n = get_u16(p);
    if (n > cap)
        return false;
    size_t pos = TURN_PREFIX_SIZE;
    for (size_t i = 0; i < n; ++i) {
        if (senders != NULL) {
            if (pos >= len) return false;
            senders[i] = p[pos++];
        }
        size_t used = get_action(p + pos, len - pos, &actions[i]);
        if (!used)
            return false;
        pos += used;
    }
    if (pos != len)
        return false;
    *count = n;
    *hash = (turn_hash_t){ p[2] != 0, get_u64(p + 3), get_u64(p + 11) };
    return true;
}

static void capture_ext_baseline(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta)
{
    net->ext_start_tick = meta->current_tick;
    net->ext_start_set = true;
    if (net->sim_ext_encode_cb) {
        size_t len = net->sim_ext_encode_cb(net->sim_ext_sync_user, net->ext_baseline_buf,
                                            sizeof net->ext_baseline_buf);
        net->ext_baseline_valid = len > 0 && len <= EXT_SYNC_MAX_BYTES;
        if (net->ext_baseline_valid)
            net->ext_baseline_len = (uint16_t)len;
    }
}

static void send_ext_sync_chunks(sc3k_net_ctx_t *net, net_peer_t *peer,
                                 const sc3k_world_meta_t *meta, uint64_t now)
{
    if (!net->ext_start_set)
        capture_ext_baseline(net, meta);
    if (!peer->ext_sync_cached && net->ext_baseline_valid) {
        memcpy(peer->ext_sync_buf, net->ext_baseline_buf, net->ext_baseline_len);
        peer->ext_sync_len = net->ext_baseline_len;
        peer->ext_sync_tick = net->ext_start_tick;
        peer->ext_sync_cached = true;
    }
    if (!peer->ext_sync_cached)
        return;
    for (unsigned offset = 0; offset < peer->ext_sync_len; offset += EXT_SYNC_CHUNK_BYTES) {
        unsigned len = peer->ext_sync_len - offset;
        if (len > EXT_SYNC_CHUNK_BYTES) len = EXT_SYNC_CHUNK_BYTES;
        uint8_t payload[EXT_SYNC_CHUNK_HDR + EXT_SYNC_CHUNK_BYTES];
        put_u16(payload, peer->ext_sync_len);
        put_u16(payload + 2, (uint16_t)offset);
        put_u16(payload + 4, (uint16_t)len);
        put_u16(payload + 6, 0);
        memcpy(payload + EXT_SYNC_CHUNK_HDR, peer->ext_sync_buf + offset, len);
        send_packet(net, &peer->addr, EXT_SYNC, 0, peer->ext_sync_tick, payload,
                    (uint16_t)(EXT_SYNC_CHUNK_HDR + len));
    }
    peer->last_ext_sync_ns = now;
}

static void retry_ext_sync(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta, uint64_t now)
{
    if (!net->is_host || !net->sim_ext_encode_cb) return;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        net_peer_t *peer = &net->peers[slot];
        if (peer->active && !peer->ext_sync_acked &&
            (!peer->ext_sync_cached || now - peer->last_ext_sync_ns >= RETRY_NS))
            send_ext_sync_chunks(net, peer, meta, now);
    }
}

static void send_join_ack(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta,
                          struct sockaddr_in *addr, uint8_t slot)
{
    join_ack_t ack = { .global_seed = meta->global_seed, .current_tick = meta->current_tick,
        .ruleset = meta->ruleset, .assigned_slot = slot, .accepted = slot != UINT8_MAX,
        .loaded_city = net->loaded_city, .has_ext_sync = net->sim_ext_encode_cb != NULL };
    memcpy(ack.mayor_colors, net->mayor_colors, sizeof ack.mayor_colors);
    uint8_t reply[JOIN_ACK_SIZE];
    put_join_ack(reply, &ack);
    send_packet(net, addr, JOIN_ACK, 0, meta->current_tick, reply, sizeof reply);
    if (slot > 0 && slot < net->max_players && net->peers[slot].active && net->sim_ext_encode_cb)
        send_ext_sync_chunks(net, &net->peers[slot], meta, sc3k_monotonic_ns());
}

static void recv_join_req(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta,
                          struct sockaddr_in *from, const uint8_t *payload)
{
    sc3k_player_attach_req_t req = get_join_req(payload);
    uint8_t slot = UINT8_MAX, requested = req.joining_player_slot;
    for (uint8_t i = 1; i < net->max_players; ++i) {
        const net_peer_t *peer = &net->peers[i];
        if (peer->active || peer->attach_pending) {
            if (same_endpoint(&peer->addr, from)) {
                if (peer->active)
                    send_join_ack(net, meta, from, i);
                return;
            }
        } else if (!meta->players[i].active_flag && (slot == UINT8_MAX || i == requested)) {
            slot = i;
        }
    }
    for (uint8_t i = 1; i < net->max_players; ++i) {
        const net_peer_t *peer = &net->peers[i];
        if (peer->active || peer->attach_pending || !meta->players[i].active_flag ||
            !net->reclaim_valid[i] || !same_endpoint(&net->reclaim_addr[i], from))
            continue;
        net->reclaim_valid[i] = false;
        uint64_t reclaim_tick = net->reclaim_tick[i];
        const turn_commit_t *commit = &net->commit_ring[reclaim_tick % HISTORY_CAP];
        if (meta->current_tick >= reclaim_tick &&
            meta->current_tick - reclaim_tick <= HISTORY_CAP &&
            (reclaim_tick == meta->current_tick || (commit->valid && commit->tick == reclaim_tick))) {
            net->peers[i] = (net_peer_t){ .active = true, .addr = *from,
                .input_wait_ns = 0, .last_acked_tick = reclaim_tick };
            ++net->stats.peer_count;
            net->incoming[i].valid = false;
            net->incoming[i].count = 0;
            send_join_ack(net, meta, from, i);
        } else {
            send_join_ack(net, meta, from, UINT8_MAX);
        }
        return;
    }
    if (slot == UINT8_MAX || net->stats.ticks_committed >= HISTORY_CAP ||
        (!net->loaded_city && meta->current_tick >= HISTORY_CAP) ||
        (net->sim_ext_encode_cb && net->ext_start_set &&
        (meta->current_tick < net->ext_start_tick ||
         meta->current_tick - net->ext_start_tick > HISTORY_CAP))) {
        send_join_ack(net, meta, from, UINT8_MAX);
        return;
    }
    if (req.initial_span_chunks < 1 || req.initial_span_chunks > 2 ||
        req.attach_direction > 4 || req.target_neighbor_slot >= net->max_players ||
        !meta->players[req.target_neighbor_slot].active_flag) {
        send_join_ack(net, meta, from, UINT8_MAX);
        return;
    }
    req.joining_player_slot = slot;
    net->peers[slot] = (net_peer_t){ .addr = *from, .attach_req = req, .attach_pending = true };
}

static void recv_join_ack(sc3k_net_ctx_t *net, const uint8_t *payload)
{
    join_ack_t ack;
    get_join_ack(payload, &ack);
    if (ack.accepted && net->transport_failed)
        return;
    if (ack.accepted && (ack.assigned_slot == 0 || ack.assigned_slot >= net->max_players))
        return;
    net->stats.connected = ack.accepted;
    net->stats.assigned_slot = ack.assigned_slot;
    net->ack_seed = ack.global_seed;
    net->ack_tick = ack.current_tick;
    net->ack_ruleset = ack.ruleset;
    net->ack_loaded_city = ack.loaded_city;
    net->ack_has_ext_sync = ack.has_ext_sync;
    memcpy(net->mayor_colors, ack.mayor_colors, sizeof net->mayor_colors);
}

static void recv_cursor(sc3k_net_ctx_t *net, uint8_t slot, uint32_t seq, uint8_t *payload)
{
    sc3k_remote_cursor_t cursor = get_cursor(payload);
    if (cursor.player_slot != slot)
        return;
    if (net->remote_cursor_seen[slot]) {
        uint32_t diff = seq - net->remote_cursor_seq[slot];
        if (diff == 0 || diff > UINT32_C(0x7fffffff))
            return;
    }
    net->remote_cursor_seen[slot] = true;
    net->remote_cursor_seq[slot] = seq;
    bool clear = cursor.cursor_tile_x == UINT16_MAX && cursor.cursor_tile_y == UINT16_MAX;
    if (clear) {
        net->remote_cursors[slot] = (sc3k_remote_cursor_t){0};
        net->remote_cursor_active[slot] = false;
        net->remote_cursor_last_ns[slot] = 0;
    } else {
        net->remote_cursors[slot] = cursor;
        net->remote_cursor_active[slot] = true;
        net->remote_cursor_last_ns[slot] = sc3k_monotonic_ns();
    }
    if (net->is_host) {
        for (uint8_t i = 1; i < net->max_players; ++i) {
            if (i != slot && net->peers[i].active)
                send_packet(net, &net->peers[i].addr, CURSOR, slot,
                            net->current_tick, payload, CURSOR_SIZE);
        }
    }
}

/* Slot zero broadcasts a commit. A remote slot requests a single replay. */
static void send_commit(sc3k_net_ctx_t *net, const turn_commit_t *commit, uint8_t slot)
{
    uint8_t payload[PAYLOAD_CAP];
    uint16_t len = put_turn(payload, sizeof payload, commit->actions, commit->senders,
                            commit->count, commit->hash);
    if (!len)
        return;
    for (uint8_t i = 1; i < net->max_players; ++i) {
        if (net->peers[i].active && (slot == 0 || slot == i))
            send_packet(net, &net->peers[i].addr, TURN_COMMIT, 0, commit->tick, payload, len);
    }
}

static void verify_hash(sc3k_net_ctx_t *net, uint64_t host_hash, uint64_t local_hash)
{
    net->stats.last_host_hash = host_hash;
    net->stats.last_local_hash = local_hash;
    if (host_hash != local_hash) {
        ++net->stats.desync_count;
        net->stats.desync_detected = true;
    }
}

static bool action_allowed_for_peer(const sc3k_world_meta_t *meta,
                                    uint8_t max_players,
                                    uint8_t sender_slot,
                                    const net_action_t *a)
{
    switch (a->kind) {
    case ACT_ATTACH:
        return false;
    case ACT_SIM_EXT:
        return sender_slot == 0;
    case ACT_CMD:
        return a->cmd.player_slot == sender_slot;
    case ACT_PURCHASE:
        return a->purchase.player_slot == sender_slot;
    case ACT_TRANSIT:
        return a->transit.line.owner_player == sender_slot &&
               a->transit.line_id < SC3K_MAX_TRANSIT_LINES &&
               (meta->transit_lines[a->transit.line_id].stop_count == 0 ||
                meta->transit_lines[a->transit.line_id].owner_player == sender_slot);
    case ACT_TRADE:
        if (a->trade.seller_player >= max_players ||
            a->trade.buyer_player >= max_players ||
            a->trade.seller_player == a->trade.buyer_player ||
            (a->trade.seller_player != sender_slot &&
             a->trade.buyer_player != sender_slot))
            return false;
        if (a->trade.contract_id != 0) {
            for (size_t i = 0; i < SC3K_MAX_CONTRACTS; ++i) {
                const sc3k_trade_contract_t *c = &meta->contracts[i];
                if (c->contract_id == a->trade.contract_id)
                    return c->seller_player == sender_slot ||
                           c->buyer_player == sender_slot;
            }
        }
        return true;
    default:
        return false;
    }
}

static void recv_turn_input(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta,
                            net_header_t h, const uint8_t *payload)
{
    retry_ext_sync(net, meta, sc3k_monotonic_ns());
    turn_hash_t hash;
    turn_input_t input = { .valid = true, .tick = h.tick };
    if (!get_turn(payload, h.payload_len, input.actions, NULL, ACTION_CAP, &input.count, &hash))
        return;

    if (h.tick <= meta->current_tick && h.tick > net->peers[h.player_slot].last_acked_tick)
        net->peers[h.player_slot].last_acked_tick = h.tick;

    size_t allowed_count = 0;
    for (size_t i = 0; i < input.count; ++i) {
        if (action_allowed_for_peer(meta, net->max_players, h.player_slot, &input.actions[i]))
            input.actions[allowed_count++] = input.actions[i];
    }
    input.count = allowed_count;

    if (hash.valid) {
        turn_hash_t host = net->hash_ring[hash.tick % HISTORY_CAP];
        if (host.valid && host.tick == hash.tick && host.hash != hash.hash)
            verify_hash(net, host.hash, hash.hash);
    }
    if (h.tick < meta->current_tick) {
        const turn_commit_t *commit = &net->commit_ring[h.tick % HISTORY_CAP];
        if (commit->valid && commit->tick == h.tick)
            send_commit(net, commit, h.player_slot);
    } else if (h.tick == meta->current_tick) {
        net->incoming[h.player_slot] = input;
    }
}

static void recv_turn_commit(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta,
                             net_header_t h, const uint8_t *payload)
{
    uint64_t tick = net->client_initialized || net->ack_loaded_city ? meta->current_tick : 0;
    if (h.tick < tick || h.tick - tick >= HISTORY_CAP)
        return;
    turn_commit_t *commit = &net->commit_ring[h.tick % HISTORY_CAP];
    if (commit->valid && commit->tick == h.tick)
        return;
    commit->tick = h.tick;
    commit->valid = get_turn(payload, h.payload_len, commit->actions, commit->senders, COMMIT_CAP,
                             &commit->count, &commit->hash);
    if (commit->valid) {
        for (size_t i = 0; i < commit->count; ++i) {
            if (commit->senders[i] >= net->max_players) {
                commit->valid = false;
                break;
            }
        }
    }
}

enum { RECV_PACKET_BUDGET = 256 };

static void recv_all(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta)
{
    uint8_t packet[UDP_RECV_CAP];
    for (unsigned count = 0; count < RECV_PACKET_BUDGET; ++count) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        ssize_t len = recvfrom(net->fd, packet, sizeof packet, 0,
                               (struct sockaddr *)&from, &from_len);
        if (len < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        net->stats.bytes_recv += (uint64_t)len;
        if (from_len != sizeof from || from.sin_family != AF_INET)
            continue;
        if ((size_t)len >= NET_HEADER_SIZE) {
            uint32_t magic = get_u32(packet);
            if (magic != NET_MAGIC &&
                (magic & UINT32_C(0xffffff00)) == UINT32_C(0x53433300)) {
                if (net->is_host) {
                    if (!net->mismatch_warned) {
                        fprintf(stderr, "Warning: ignoring peer with mismatched network protocol (got 0x%08x, expected 0x%08x)\n", (unsigned)magic, (unsigned)NET_MAGIC);
                        net->mismatch_warned = true;
                    }
                    if (packet[4] == JOIN_REQ && get_u16(packet + 6) == JOIN_REQ_SIZE &&
                        (size_t)len == NET_HEADER_SIZE + JOIN_REQ_SIZE) {
                        join_ack_t ack = { .assigned_slot = UINT8_MAX, .accepted = false };
                        uint8_t reply[JOIN_ACK_SIZE];
                        put_join_ack(reply, &ack);
                        send_packet(net, &from, JOIN_ACK, 0, meta->current_tick, reply, sizeof reply);
                    }
                } else if (same_endpoint(&net->peers[0].addr, &from)) {
                    if (!net->mismatch_warned) {
                        fprintf(stderr, "Error: host network protocol mismatch (got 0x%08x, expected 0x%08x)\n", (unsigned)magic, (unsigned)NET_MAGIC);
                        net->mismatch_warned = true;
                    }
                    net->protocol_mismatch = true;
                }
                continue;
            }
        }
        net_header_t h;
        if (!get_header(packet, (size_t)len, &h))
            continue;

        uint8_t *payload = packet + NET_HEADER_SIZE;
        uint8_t slot = h.player_slot;
        if (net->is_host) {
            if (h.msg_type == JOIN_REQ && h.payload_len == JOIN_REQ_SIZE) {
                recv_join_req(net, meta, &from, payload);
                continue;
            }
            if (slot == 0 || slot >= net->max_players)
                continue;
            if (!net->peers[slot].active) {
                if (h.msg_type == TURN_INPUT && net->reclaim_valid[slot] &&
                    same_endpoint(&net->reclaim_addr[slot], &from))
                    send_join_ack(net, meta, &from, UINT8_MAX);
                continue;
            }
            if (!same_endpoint(&net->peers[slot].addr, &from))
                continue;
            if (h.msg_type == TURN_INPUT)
                recv_turn_input(net, meta, h, payload);
            else if (h.msg_type == EXT_SYNC_ACK && h.payload_len == 0 &&
                     net->peers[slot].ext_sync_cached && h.tick == net->peers[slot].ext_sync_tick)
                net->peers[slot].ext_sync_acked = true;
        } else {
            if (!same_endpoint(&net->peers[0].addr, &from))
                continue;
            if (h.msg_type == JOIN_ACK && slot == 0 && h.payload_len == JOIN_ACK_SIZE)
                recv_join_ack(net, payload);
            else if (h.msg_type == TURN_COMMIT && slot == 0)
                recv_turn_commit(net, meta, h, payload);
            else if (h.msg_type == EXT_SYNC && slot == 0 && net->sim_ext_decode_cb) {
                if (net->ext_sync_valid) {
                    if (h.tick == net->ext_sync_tick)
                        send_packet(net, &net->peers[0].addr, EXT_SYNC_ACK, net->stats.assigned_slot, h.tick, NULL, 0);
                    continue;
                }
                if (h.tick != meta->current_tick) continue;
                if (h.payload_len < EXT_SYNC_CHUNK_HDR) continue;
                unsigned total = get_u16(payload), offset = get_u16(payload + 2);
                unsigned chunk_len = get_u16(payload + 4);
                unsigned idx = offset / EXT_SYNC_CHUNK_BYTES;
                if (total == 0 || total > EXT_SYNC_MAX_BYTES || offset % EXT_SYNC_CHUNK_BYTES != 0 ||
                    chunk_len == 0 || offset + chunk_len > total ||
                    chunk_len + EXT_SYNC_CHUNK_HDR != h.payload_len || idx >= EXT_SYNC_MAX_CHUNKS ||
                    chunk_len != (total - offset < EXT_SYNC_CHUNK_BYTES ? total - offset : EXT_SYNC_CHUNK_BYTES))
                    continue;
                if (net->ext_sync_total_len && h.tick < net->ext_sync_inflight_tick) continue;
                if (!net->ext_sync_total_len || h.tick > net->ext_sync_inflight_tick) {
                    net->ext_sync_inflight_tick = h.tick;
                    net->ext_sync_total_len = (uint16_t)total;
                    net->ext_sync_chunk_mask = 0;
                    net->ext_sync_ready_to_decode = false;
                }
                if (total != net->ext_sync_total_len) continue;
                memcpy(net->ext_sync_buf + offset, payload + EXT_SYNC_CHUNK_HDR, chunk_len);
                net->ext_sync_chunk_mask |= (uint16_t)(1u << idx);
                unsigned expected = (total + EXT_SYNC_CHUNK_BYTES - 1) / EXT_SYNC_CHUNK_BYTES;
                uint16_t mask = (uint16_t)((1u << expected) - 1u);
                if ((net->ext_sync_chunk_mask & mask) == mask) {
                    net->ext_sync_ready_to_decode = true;
                    if (net->client_initialized && meta->active_map_size > 0 &&
                        net->sim_ext_decode_cb(net->sim_ext_sync_user, net->ext_sync_buf, total)) {
                        net->ext_sync_ready_to_decode = false;
                        net->ext_sync_valid = true;
                        net->ext_sync_tick = net->ext_sync_inflight_tick;
                        send_packet(net, &net->peers[0].addr, EXT_SYNC_ACK, net->stats.assigned_slot, net->ext_sync_tick, NULL, 0);
                    }
                }
            }
        }
        if (h.msg_type == CURSOR && slot < net->max_players && h.payload_len == CURSOR_SIZE)
            recv_cursor(net, slot, h.seq, payload);
    }
    expire_remote_cursors(net);
}

static size_t append_actions(turn_commit_t *commit, size_t *remaining,
                             uint8_t sender_slot, const net_action_t *actions, size_t count)
{
    size_t i;
    for (i = 0; i < count; ++i) {
        size_t size = action_wire_size(&actions[i]) + 1;
        if (commit->count == COMMIT_CAP || size > *remaining) {
            *remaining = 0;
            break;
        }
        commit->senders[commit->count] = sender_slot;
        commit->actions[commit->count++] = actions[i];
        *remaining -= size;
    }
    return i;
}

static void step_commit(sc3k_net_ctx_t *net, sc3k_city_state_t **cur_state,
                        sc3k_city_state_t **alt_state, sc3k_world_meta_t *meta,
                        const turn_commit_t *commit)
{
    uint8_t local_slot = net->is_host ? 0 : net->stats.assigned_slot;
    for (size_t i = 0; i < commit->count; ++i) {
        const net_action_t *action = &commit->actions[i];
        bool applied = apply_action(net, *cur_state, meta, action);
        if (!applied && commit->senders[i] == local_slot && action->kind != ACT_ATTACH)
            ++net->rejected_count;
        if (!net->is_host || commit->senders[i] != 0 || action->kind != ACT_ATTACH)
            continue;
        uint8_t slot = action->attach.joining_player_slot;
        if (slot == 0 || slot >= net->max_players || !net->peers[slot].attach_pending)
            continue;
        net_peer_t *peer = &net->peers[slot];
        if (!applied) {
            send_join_ack(net, meta, &peer->addr, UINT8_MAX);
            release_peer(net, slot);
            continue;
        }
        peer->attach_pending = false;
        peer->active = true;
        peer->input_wait_ns = 0;
        peer->last_acked_tick = net->loaded_city ? (meta->current_tick - net->stats.ticks_committed) : 0;
        net->reclaim_valid[slot] = false;
        net->remote_cursors[slot] = (sc3k_remote_cursor_t){0};
        net->remote_cursor_active[slot] = false;
        net->remote_cursor_seen[slot] = false;
        net->remote_cursor_seq[slot] = 0;
        net->remote_cursor_last_ns[slot] = 0;
        net->mayor_colors[slot] = peer->attach_req.mayor_color_rgba;
        ++net->stats.peer_count;
        send_join_ack(net, meta, &peer->addr, slot);
    }
    sc3k_sim_step_tick(*cur_state, *alt_state, meta);
    sc3k_city_state_t *previous = *cur_state;
    *cur_state = *alt_state;
    *alt_state = previous;
    net->current_tick = meta->current_tick;
    ++net->stats.ticks_committed;
}

static bool step_host(sc3k_net_ctx_t *net, sc3k_city_state_t **cur_state,
                      sc3k_city_state_t **alt_state, sc3k_world_meta_t *meta)
{
    if (!net->ext_start_set)
        capture_ext_baseline(net, meta);
    uint64_t tick = meta->current_tick;
    uint64_t now = sc3k_monotonic_ns();
    unsigned pending_attach = 0;
    bool waiting = false;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        net_peer_t *peer = &net->peers[slot];
        pending_attach += peer->attach_pending;
        if (!peer->active)
            continue;
        if (net->incoming[slot].valid && net->incoming[slot].tick == tick) {
            peer->input_wait_ns = 0;
        } else if (peer->input_wait_ns == 0) {
            peer->input_wait_ns = now;
            waiting = true;
        } else if (now - peer->input_wait_ns >= INPUT_TIMEOUT_NS) {
            net->reclaim_valid[slot] = true;
            net->reclaim_addr[slot] = peer->addr;
            net->reclaim_tick[slot] = peer->last_acked_tick;
            send_join_ack(net, meta, &peer->addr, UINT8_MAX);
            release_peer(net, slot);
        } else {
            waiting = true;
        }
    }
    if (waiting || (net->stats.ticks_committed == 0 &&
                    net->stats.peer_count + pending_attach < net->wait_peers))
        return false;

    turn_commit_t *commit = &net->commit_ring[tick % HISTORY_CAP];
    commit->valid = true;
    commit->tick = tick;
    commit->count = 0;
    commit->hash = (turn_hash_t){0};
    size_t remaining = PAYLOAD_CAP - TURN_PREFIX_SIZE;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        net_peer_t *peer = &net->peers[slot];
        if (peer->attach_pending) {
            net_action_t attach = { .kind = ACT_ATTACH, .attach = peer->attach_req };
            if (append_actions(commit, &remaining, 0, &attach, 1) == 0)
                break;
        }
    }
    const net_action_t *srcs[SC3K_MAX_PLAYERS] = {0};
    size_t totals[SC3K_MAX_PLAYERS] = {0};
    size_t cursor[SC3K_MAX_PLAYERS] = {0};
    bool blocked[SC3K_MAX_PLAYERS] = {0};
    srcs[0] = net->local_actions;
    totals[0] = net->local_count;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        if (net->incoming[slot].valid) {
            srcs[slot] = net->incoming[slot].actions;
            totals[slot] = net->incoming[slot].count;
        }
    }
    uint8_t start = (uint8_t)(tick % net->max_players);
    bool progressed = true;
    while (progressed && commit->count < COMMIT_CAP) {
        progressed = false;
        for (uint8_t off = 0; off < net->max_players; ++off) {
            uint8_t slot = (uint8_t)((start + off) % net->max_players);
            if (blocked[slot] || cursor[slot] >= totals[slot])
                continue;
            size_t size = action_wire_size(&srcs[slot][cursor[slot]]) + 1;
            if (commit->count == COMMIT_CAP || size > remaining) {
                blocked[slot] = true;
                continue;
            }
            commit->senders[commit->count] = slot;
            commit->actions[commit->count++] = srcs[slot][cursor[slot]++];
            remaining -= size;
            progressed = true;
        }
    }
    size_t appended = cursor[0];
    uint64_t host_seq = appended ? net->local_seqs[appended - 1] : net->committed_seq;
    if (appended < net->local_count) {
        size_t left = net->local_count - appended;
        memmove(net->local_actions, &net->local_actions[appended], left * sizeof net->local_actions[0]);
        memmove(net->local_seqs, &net->local_seqs[appended], left * sizeof net->local_seqs[0]);
        net->local_count = left;
    } else
        net->local_count = 0;
    for (uint8_t slot = 1; slot < net->max_players; ++slot) {
        turn_input_t *input = &net->incoming[slot];
        input->valid = false;
        input->count = 0;
        net->peers[slot].input_wait_ns = 0;
    }

    step_commit(net, cur_state, alt_state, meta, commit);
    net->committed_seq = host_seq;
    tick = meta->current_tick;
    if (net->hash_interval && tick % net->hash_interval == 0) {
        uint64_t hash = sc3k_sim_hash_state(*cur_state, meta);
        commit->hash = (turn_hash_t){ true, tick, hash };
        net->hash_ring[tick % HISTORY_CAP] = commit->hash;
        net->stats.last_host_hash = net->stats.last_local_hash = hash;
    }
    send_commit(net, commit, 0);
    return true;
}

static bool step_client(sc3k_net_ctx_t *net, sc3k_city_state_t **cur_state,
                        sc3k_city_state_t **alt_state, sc3k_world_meta_t *meta)
{
    if (!net->stats.connected) {
        if (net->protocol_mismatch || net->transport_failed)
            return false;
        uint64_t now = sc3k_monotonic_ns();
        if (now - net->last_join_ns >= RETRY_NS)
            send_join_req(net, now);
        return false;
    }
    if (!net->client_initialized) {
        if (!net->ack_loaded_city)
            sc3k_sim_init(*cur_state, meta, net->ack_seed, net->ack_ruleset);
        net->current_tick = meta->current_tick;
        net->client_initialized = true;
    }

    if (net->ext_sync_ready_to_decode && net->sim_ext_decode_cb && meta->active_map_size > 0 &&
        net->sim_ext_decode_cb(net->sim_ext_sync_user, net->ext_sync_buf, net->ext_sync_total_len)) {
        net->ext_sync_ready_to_decode = false;
        net->ext_sync_valid = true;
        net->ext_sync_tick = net->ext_sync_inflight_tick;
        send_packet(net, &net->peers[0].addr, EXT_SYNC_ACK, net->stats.assigned_slot, net->ext_sync_tick, NULL, 0);
    }

    if (net->sim_ext_decode_cb && net->ack_has_ext_sync && !net->ext_sync_valid)
        return false;
    uint64_t tick = meta->current_tick;
    turn_commit_t *commit = &net->commit_ring[tick % HISTORY_CAP];
    if (commit->valid && commit->tick == tick) {
        bool has_pending = net->pending_input.valid && net->pending_input.tick == tick;
        net_action_t omitted_actions[ACTION_CAP];
        uint64_t omitted_seqs[ACTION_CAP];
        size_t omitted_count = 0;
        if (has_pending && net->pending_input.count > 0) {
            uint64_t batch_max = net->pending_seqs[net->pending_input.count - 1];
            size_t ci = 0;
            for (size_t pi = 0; pi < net->pending_input.count; ++pi) {
                size_t match = ci;
                while (match < commit->count &&
                       (commit->senders[match] != net->stats.assigned_slot ||
                        !action_equal(&net->pending_input.actions[pi], &commit->actions[match])))
                    ++match;
                if (match < commit->count) {
                    ci = match + 1;
                } else if (action_allowed_for_peer(meta, net->max_players,
                                                   net->stats.assigned_slot,
                                                   &net->pending_input.actions[pi])) {
                    omitted_actions[omitted_count] = net->pending_input.actions[pi];
                    omitted_seqs[omitted_count++] = net->pending_seqs[pi];
                } else {
                    ++net->rejected_count;
                }
            }
            if (batch_max > net->settled_max)
                net->settled_max = batch_max;
        }
        step_commit(net, cur_state, alt_state, meta, commit);
        commit->valid = false;
        if (has_pending) {
            if (omitted_count > 0) {
                size_t avail = LOCAL_QUEUE_CAP - net->local_count;
                size_t to_push = omitted_count < avail ? omitted_count : avail;
                if (omitted_count > to_push)
                    net->rejected_count += (uint64_t)(omitted_count - to_push);
                if (to_push) {
                    if (net->local_count) {
                        memmove(&net->local_actions[to_push], &net->local_actions[0],
                                net->local_count * sizeof(net->local_actions[0]));
                        memmove(&net->local_seqs[to_push], &net->local_seqs[0],
                                net->local_count * sizeof(net->local_seqs[0]));
                    }
                    memcpy(&net->local_actions[0], omitted_actions,
                           to_push * sizeof(net->local_actions[0]));
                    memcpy(&net->local_seqs[0], omitted_seqs,
                           to_push * sizeof(net->local_seqs[0]));
                    net->local_count += to_push;
                }
            }
            uint64_t target_committed = net->settled_max;
            if (net->local_count > 0) {
                if (net->local_seqs[0] == 0)
                    target_committed = net->committed_seq;
                else if (net->local_seqs[0] - 1 < target_committed)
                    target_committed = net->local_seqs[0] - 1;
            }
            if (target_committed > net->committed_seq)
                net->committed_seq = target_committed;
            net->pending_input.valid = false;
        }
        if (commit->hash.valid) {
            uint64_t local = sc3k_sim_hash_state(*cur_state, meta);
            verify_hash(net, commit->hash.hash, local);
            net->client_hash = (turn_hash_t){ true, commit->hash.tick, local };
        }
        return true;
    }

    uint64_t now = sc3k_monotonic_ns();
    turn_input_t *input = &net->pending_input;
    if (!input->valid || input->tick != tick) {
        input->valid = true;
        input->tick = tick;
        size_t remaining = PAYLOAD_CAP - TURN_PREFIX_SIZE;
        size_t take = 0;
        while (take < net->local_count && take < ACTION_CAP) {
            size_t size = action_wire_size(&net->local_actions[take]);
            if (size > remaining)
                break;
            remaining -= size;
            ++take;
        }
        input->count = take;
        memcpy(input->actions, net->local_actions, take * sizeof input->actions[0]);
        memcpy(net->pending_seqs, net->local_seqs, take * sizeof net->pending_seqs[0]);
        if (take < net->local_count) {
            size_t left = net->local_count - take;
            memmove(net->local_actions, &net->local_actions[take], left * sizeof net->local_actions[0]);
            memmove(net->local_seqs, &net->local_seqs[take], left * sizeof net->local_seqs[0]);
            net->local_count -= take;
        } else
            net->local_count = 0;
        net->pending_input_hash = net->client_hash;
        net->client_hash.valid = false;
    } else if (now - net->last_input_ns < RETRY_NS) {
        return false;
    }
    uint8_t payload[PAYLOAD_CAP];
    uint16_t len = put_turn(payload, sizeof payload, input->actions, NULL, input->count,
                            net->pending_input_hash);
    if (len)
        send_packet(net, &net->peers[0].addr, TURN_INPUT, net->stats.assigned_slot, tick, payload, len);
    net->last_input_ns = now;
    return false;
}

void sc3k_net_poll(sc3k_net_ctx_t *net, const sc3k_world_meta_t *meta)
{
    if (!net || !meta)
        return;
    recv_all(net, meta);
    retry_ext_sync(net, meta, sc3k_monotonic_ns());
}

bool sc3k_net_step_buffers(sc3k_net_ctx_t *net, sc3k_city_state_t **cur_state,
                           sc3k_city_state_t **alt_state, sc3k_world_meta_t *meta)
{
    if (!net || !cur_state || !*cur_state || !alt_state || !*alt_state || !meta)
        return false;
    recv_all(net, meta);
    retry_ext_sync(net, meta, sc3k_monotonic_ns());
    return net->is_host ? step_host(net, cur_state, alt_state, meta)
                        : step_client(net, cur_state, alt_state, meta);
}

bool sc3k_net_step(sc3k_net_ctx_t *net, sc3k_city_state_t *state, sc3k_world_meta_t *meta)
{
    if (!net)
        return false;
    sc3k_city_state_t *cur_state = state;
    sc3k_city_state_t *alt_state = net->scratch;
    bool committed = sc3k_net_step_buffers(net, &cur_state, &alt_state, meta);
    if (cur_state != state)
        memcpy(state, cur_state, sizeof *state);
    return committed;
}
