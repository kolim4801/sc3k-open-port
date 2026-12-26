#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#endif

#include "sc3k_internal.h"
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif

void sc3k_cpu_relax_c(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#else
    __asm__ volatile("" ::: "memory");
#endif
}

int sc3k_futex_wait_u32_c(volatile uint32_t *addr, uint32_t expected, uint32_t timeout_ms)
{
#if defined(__linux__)
    struct timespec ts;
    const struct timespec *pts = NULL;
    if (timeout_ms > 0u) {
        ts.tv_sec = (time_t)(timeout_ms / 1000u);
        ts.tv_nsec = (long)((timeout_ms % 1000u) * 1000000u);
        pts = &ts;
    }
    long r = syscall(SYS_futex, (uint32_t *)(uintptr_t)addr, FUTEX_WAIT_PRIVATE, expected, pts, NULL, 0);
    if (r == -1 && errno == ETIMEDOUT)
        return 0;
    return 1;
#else
    (void)addr;
    (void)expected;
    (void)timeout_ms;
    return 0;
#endif
}

void sc3k_futex_wake_u32_c(volatile uint32_t *addr, int count)
{
#if defined(__linux__)
    (void)syscall(SYS_futex, (uint32_t *)(uintptr_t)addr, FUTEX_WAKE_PRIVATE, count, NULL, NULL, 0);
#else
    (void)addr;
    (void)count;
#endif
}

int sc3k_parallel_recommended_workers(void)
{
#if defined(__linux__) && defined(_SC_NPROCESSORS_ONLN)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
#else
    long n = 4;
#endif
    if (n <= 1)
        return 1;
    if (n <= 4)
        return (int)n;
    if (n == 5)
        return 4;
    int w = (int)(n - 1);
    if (w < 4)
        w = 4;
    if (w > 6)
        w = 6;
    return w;
}

static int power_source(uint16_t id)
{
    return (id >= 0x00c8u && id <= 0x00cfu) || id == 0x1388u ||
        id == 0x272du || (id >= 0x2700u && id <= 0x273fu) ||
        (id >= 0x0100u && id <= 0x011fu) || (id >= 0x0200u && id <= 0x021fu) ||
        id == 0x0047u || id == 0x0e01u || id == 0x3001u;
}

static int water_source(uint16_t id)
{
    return id == 0x3002u || (id >= 0x00eau && id <= 0x00f4u) ||
        id == 0x1398u || (id >= 0x2d58u && id <= 0x2d75u) ||
        (id >= 0x2730u && id <= 0x273fu);
}

static uint8_t station_type(uint16_t id)
{
    switch (id) {
    case 0x3003: case 0x00d3: return 0;
    case 0x3004: case 0x00d2: return 1;
    case 0x3005: case 0x00d1: return 2;
    case 0x3006: case 0x00d4: case 0x00d6: case 0x00f5: case 0x1f94: return 3;
    default: return 4;
    }
}

static __attribute__((cold, noinline)) uint64_t pack_scalar_16(
    const sc3k_city_state_t *s, int y, int x, int chunk,
    uint32_t *count_out, uint16_t *sy, uint16_t *sx, uint8_t *sk)
{
    uint64_t result = 0;
    uint32_t cnt = *count_out;
    for (int k = 0; k < 16; ++k) {
        uint16_t id = s->building_id[y][x + k];
        uint8_t u = s->utility_mask[y][x + k];
        uint8_t z = s->zone_type[y][x + k];
        uint8_t r = s->road_flags[y][x + k];
        uint64_t bit = UINT64_C(1) << k;
        uint8_t kind = station_type(id);
        if (z || id || r || (u & 0x21u)) result |= bit;
        if (z || id || (u & 4u)) result |= bit << 16;
        if (power_source(id)) result |= bit << 32;
        if (water_source(id)) result |= bit << 48;
        if (kind < 4 && cnt < 16) {
            size_t i = (size_t)chunk * 16u + cnt;
            sy[i] = (uint16_t)y; sx[i] = (uint16_t)(x + k); sk[i] = kind;
            ++cnt;
        }
    }
    *count_out = cnt;
    return result;
}

#if defined(__ARM_NEON) && !defined(__SSE2__)
static uint16_t neon_mask(uint8x16_t bits)
{
    static const uint8_t weights[8] = {1, 2, 4, 8, 16, 32, 64, 128};
    uint8x16_t weighted = vandq_u8(bits, vcombine_u8(vld1_u8(weights), vld1_u8(weights)));
    return (uint16_t)(vaddv_u8(vget_low_u8(weighted)) |
                      ((uint16_t)vaddv_u8(vget_high_u8(weighted)) << 8));
}
#endif

void sc3k_networks_pack_row_strip_c(
    const sc3k_city_state_t *state, int cy, uint64_t *cond_power_r0c0,
    uint64_t *cond_water_r0c0, uint64_t *reach_power_r0c0,
    uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    uint64_t *old_power_r0c0, uint64_t *old_water_r0c0,
    uint8_t *row_power_nz, uint8_t *row_water_nz,
    uint64_t *pow_src_map, uint64_t *wat_src_map,
    uint16_t *station_y, uint16_t *station_x, uint8_t *station_kind,
    uint32_t *chunk_station_cnt)
{
    uint64_t ps = 0, ws = 0;
    uint32_t count[16] = {0};
    bool active[16];
    for (int cx = 0; cx < 16; ++cx)
        active[cx] = state->cadastral_status[cy][cx] != SC3K_CHUNK_DORMANT;
    for (int dy = 0; dy < 64; ++dy) {
        int y = cy * 64 + dy;
        uint64_t row_cp = 0, row_cw = 0;
        for (int cx = 0; cx < 16; ++cx) {
            uint64_t cp = 0, cw = 0, rp = 0, rw = 0, op = 0, ow = 0;
            if (active[cx]) for (int q = 0; q < 4; ++q) {
                int x = cx * 64 + q * 16;
#if defined(__SSE2__)
                __m128i z = _mm_load_si128((const __m128i *)&state->zone_type[y][x]);
                __m128i r = _mm_load_si128((const __m128i *)&state->road_flags[y][x]);
                __m128i u = _mm_load_si128((const __m128i *)&state->utility_mask[y][x]);
                unsigned opm = (unsigned)_mm_movemask_epi8(_mm_slli_epi16(u, 7)) & 0xffffu;
                unsigned owm = (unsigned)_mm_movemask_epi8(_mm_slli_epi16(u, 6)) & 0xffffu;
                __m128i b0 = _mm_load_si128((const __m128i *)&state->building_id[y][x]);
                __m128i b1 = _mm_load_si128((const __m128i *)&state->building_id[y][x + 8]);
                __m128i zero = _mm_setzero_si128();
                __m128i any = _mm_or_si128(_mm_or_si128(z, r), _mm_or_si128(_mm_and_si128(u, _mm_set1_epi8(0x27)), _mm_or_si128(b0, b1)));
                if (_mm_movemask_epi8(_mm_cmpeq_epi8(any, zero)) == 0xffff) continue;
                if (_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_and_si128(_mm_or_si128(b0, b1), _mm_set1_epi16((short)0xffc0)), zero)) == 0xffff) {
                    __m128i b = _mm_packs_epi16(b0, b1);
                    __m128i p = _mm_or_si128(_mm_or_si128(z, r), _mm_or_si128(b, _mm_and_si128(u, _mm_set1_epi8(0x21))));
                    __m128i w = _mm_or_si128(_mm_or_si128(z, b), _mm_and_si128(u, _mm_set1_epi8(4)));
                    unsigned pm = (unsigned)(~_mm_movemask_epi8(_mm_cmpeq_epi8(p, zero))) & 0xffffu;
                    unsigned wm = (unsigned)(~_mm_movemask_epi8(_mm_cmpeq_epi8(w, zero))) & 0xffffu;
                    cp |= (uint64_t)pm << (q * 16); cw |= (uint64_t)wm << (q * 16);
                    op |= (uint64_t)opm << (q * 16); ow |= (uint64_t)owm << (q * 16);
                    continue;
                }
#elif defined(__ARM_NEON)
                uint8x16_t z = vld1q_u8(&state->zone_type[y][x]);
                uint8x16_t r = vld1q_u8(&state->road_flags[y][x]);
                uint8x16_t u = vld1q_u8(&state->utility_mask[y][x]);
                unsigned opm = neon_mask(vtstq_u8(u, vdupq_n_u8(1)));
                unsigned owm = neon_mask(vtstq_u8(u, vdupq_n_u8(2)));
                uint16x8_t b0 = vld1q_u16(&state->building_id[y][x]);
                uint16x8_t b1 = vld1q_u16(&state->building_id[y][x + 8]);
                uint8x16_t any = vorrq_u8(vorrq_u8(z, r), vorrq_u8(vandq_u8(u, vdupq_n_u8(0x27)), vreinterpretq_u8_u16(vorrq_u16(b0, b1))));
                if (vmaxvq_u8(any) == 0) continue;
                if (vmaxvq_u16(vandq_u16(vorrq_u16(b0, b1), vdupq_n_u16(0xffc0))) == 0) {
                    uint8x16_t b = vcombine_u8(vmovn_u16(b0), vmovn_u16(b1));
                    uint8x16_t p = vorrq_u8(vorrq_u8(z, r), vorrq_u8(b, vandq_u8(u, vdupq_n_u8(0x21))));
                    uint8x16_t w = vorrq_u8(vorrq_u8(z, b), vandq_u8(u, vdupq_n_u8(4)));
                    cp |= (uint64_t)neon_mask(vmvnq_u8(vceqq_u8(p, vdupq_n_u8(0)))) << (q * 16);
                    cw |= (uint64_t)neon_mask(vmvnq_u8(vceqq_u8(w, vdupq_n_u8(0)))) << (q * 16);
                    op |= (uint64_t)opm << (q * 16);
                    ow |= (uint64_t)owm << (q * 16);
                    continue;
                }
#else
                unsigned opm = 0, owm = 0;
                for (int k = 0; k < 16; ++k) {
                    uint8_t u = state->utility_mask[y][x + k];
                    opm |= (unsigned)(u & 1u) << k;
                    owm |= (unsigned)((u >> 1) & 1u) << k;
                }
#endif
                op |= (uint64_t)opm << (q * 16);
                ow |= (uint64_t)owm << (q * 16);
                uint32_t c_tmp = count[cx];
                uint64_t res = pack_scalar_16(state, y, x, cy * 16 + cx, &c_tmp, station_y, station_x, station_kind);
                count[cx] = c_tmp;
                cp |= (res & UINT64_C(0xffff)) << (q * 16);
                cw |= ((res >> 16) & UINT64_C(0xffff)) << (q * 16);
                rp |= ((res >> 32) & UINT64_C(0xffff)) << (q * 16);
                rw |= ((res >> 48) & UINT64_C(0xffff)) << (q * 16);
            }
            size_t bp = (size_t)y * (size_t)bitplane_stride_u64 + (size_t)cx;
            size_t old_idx = (size_t)y * 16u + (size_t)cx;
            cond_power_r0c0[bp] = cp; cond_water_r0c0[bp] = cw;
            reach_power_r0c0[bp] = rp; reach_water_r0c0[bp] = rw;
            old_power_r0c0[old_idx] = op; old_water_r0c0[old_idx] = ow;
            row_cp |= cp; row_cw |= cw;
            if (rp) ps |= UINT64_C(1) << dy;
            if (rw) ws |= UINT64_C(1) << dy;
        }
        row_power_nz[y] = (uint8_t)(row_cp != 0);
        row_water_nz[y] = (uint8_t)(row_cw != 0);
    }
    pow_src_map[cy] = ps; wat_src_map[cy] = ws;
    for (int cx = 0; cx < 16; ++cx) chunk_station_cnt[cy * 16 + cx] = count[cx];
}

void sc3k_networks_pack_1024_c(
    const sc3k_city_state_t *state, uint64_t *cond_power_r0c0,
    uint64_t *cond_water_r0c0, uint64_t *reach_power_r0c0,
    uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    uint64_t *old_power_r0c0, uint64_t *old_water_r0c0,
    uint8_t *row_power_nz, uint8_t *row_water_nz,
    uint64_t *pow_src_map, uint64_t *wat_src_map,
    uint16_t *station_y, uint16_t *station_x, uint8_t *station_kind,
    uint32_t *chunk_station_cnt)
{
    for (int cy = 0; cy < 16; ++cy) {
        sc3k_networks_pack_row_strip_c(
            state, cy, cond_power_r0c0, cond_water_r0c0, reach_power_r0c0,
            reach_water_r0c0, bitplane_stride_u64, old_power_r0c0, old_water_r0c0,
            row_power_nz, row_water_nz, pow_src_map, wat_src_map,
            station_y, station_x, station_kind, chunk_station_cnt);
    }
}

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
static uint64_t spread8_bits(uint8_t m, uint64_t bit_val)
{
    uint64_t x = m;
    x = (x & UINT64_C(0x0f)) | ((x & UINT64_C(0xf0)) << 28);
    x = (x & UINT64_C(0x0000000300000003)) | ((x & UINT64_C(0x0000000c0000000c)) << 14);
    x = (x & UINT64_C(0x0001000100010001)) | ((x & UINT64_C(0x0002000200020002)) << 7);
    return x * bit_val;
}
#endif

void sc3k_networks_unpack_row_strip_c(
    sc3k_city_state_t *state, int cy, const uint64_t *reach_power_r0c0,
    const uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    const uint64_t *old_power_r0c0, const uint64_t *old_water_r0c0)
{
    int first_y = cy * 64;
    for (int y = first_y; y < first_y + 64; ++y) {
        const uint64_t *rp = reach_power_r0c0 + (size_t)y * (size_t)bitplane_stride_u64;
        const uint64_t *rw = reach_water_r0c0 + (size_t)y * (size_t)bitplane_stride_u64;
        const uint64_t *op = old_power_r0c0 + (size_t)y * 16u;
        const uint64_t *ow = old_water_r0c0 + (size_t)y * 16u;
        uint64_t diff[16], row_diff = 0;
        for (int cx = 0; cx < 16; ++cx) {
            diff[cx] = (rp[cx] ^ op[cx]) | (rw[cx] ^ ow[cx]);
            row_diff |= diff[cx];
        }
        if (!row_diff) continue;
        for (int cx = 0; cx < 16; ++cx) {
            uint64_t d = diff[cx];
            /* Dormant chunks have zero old and reach words. */
            if (!d) continue;
            uint64_t rp_w = rp[cx], rw_w = rw[cx];
            for (int s = 0; s < 8; ++s) {
                if (d & 0xffu) {
                    uint8_t *u = &state->utility_mask[y][cx * 64 + s * 8];
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                    uint64_t word;
                    memcpy(&word, u, sizeof word);
                    word = (word & ~UINT64_C(0x0303030303030303)) |
                        spread8_bits((uint8_t)rp_w, 1u) | spread8_bits((uint8_t)rw_w, 2u);
                    memcpy(u, &word, sizeof word);
#else
                    for (int k = 0; k < 8; ++k)
                        u[k] = (uint8_t)((u[k] & ~3u) | ((rp_w >> k) & 1u) | (((rw_w >> k) & 1u) << 1));
#endif
                }
                d >>= 8; rp_w >>= 8; rw_w >>= 8;
            }
        }
    }
}

void sc3k_networks_unpack_1024_c(
    sc3k_city_state_t *state, const uint64_t *reach_power_r0c0,
    const uint64_t *reach_water_r0c0, int bitplane_stride_u64,
    const uint64_t *old_power_r0c0, const uint64_t *old_water_r0c0)
{
    for (int cy = 0; cy < 16; ++cy) {
        sc3k_networks_unpack_row_strip_c(
            state, cy, reach_power_r0c0, reach_water_r0c0, bitplane_stride_u64,
            old_power_r0c0, old_water_r0c0);
    }
}

static inline uint64_t load_u64(const void *src)
{
    uint64_t word;
    memcpy(&word, src, sizeof word);
    return word;
}

static inline uint64_t diffusion_row_bits(const uint8_t *row)
{
    uint64_t bits = 0;
    for (uint32_t dx = 0; dx < SC3K_CHUNK_SIZE; dx += 8u)
        bits |= load_u64(row + dx);
    return bits;
}

static bool diffusion_interior_zero(const uint8_t grid[][SC3K_MAX_SIZE],
                                    uint32_t base_y, uint32_t base_x)
{
    uint64_t bits = 0;
    for (uint32_t y = base_y; y < base_y + SC3K_CHUNK_SIZE; ++y)
        bits |= diffusion_row_bits(grid[y] + base_x);
    return bits == 0;
}

static bool diffusion_halo_zero(const uint8_t grid[][SC3K_MAX_SIZE],
                                uint32_t base_y, uint32_t base_x)
{
    if (!diffusion_interior_zero(grid, base_y, base_x))
        return false;

    uint32_t end_y = base_y + SC3K_CHUNK_SIZE;
    uint32_t end_x = base_x + SC3K_CHUNK_SIZE;
    uint64_t bits = 0;
    if (base_y > 0)
        bits |= diffusion_row_bits(grid[base_y - 1u] + base_x);
    if (end_y < SC3K_MAX_SIZE)
        bits |= diffusion_row_bits(grid[end_y] + base_x);
    if (base_x > 0) {
        for (uint32_t y = base_y; y < end_y; ++y)
            bits |= grid[y][base_x - 1u];
    }
    if (end_x < SC3K_MAX_SIZE) {
        for (uint32_t y = base_y; y < end_y; ++y)
            bits |= grid[y][end_x];
    }
    return bits == 0;
}

static inline uint16_t diffuse_byte(uint8_t center, uint8_t north,
                                    uint8_t south, uint8_t west, uint8_t east)
{
    uint16_t avg = (uint16_t)(north + south + west + east) >> 2;
    return (uint16_t)(center * 3u + avg) >> 2;
}

static inline uint8_t clamp_land_value(int32_t value)
{
    if (value < 0)
        return 0;
    return (uint8_t)(value > 255 ? 255 : value);
}

#if defined(__SSE2__)
static inline __m128i diffuse_neutral_8(const uint8_t *n, const uint8_t *c,
                                        const uint8_t *s, int dx, __m128i zero)
{
    __m128i center = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(c + dx)), zero);
    __m128i sum = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(n + dx)), zero);
    sum = _mm_add_epi16(sum, _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(s + dx)), zero));
    sum = _mm_add_epi16(sum, _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(c + dx - 1)), zero));
    sum = _mm_add_epi16(sum, _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(c + dx + 1)), zero));
    sum = _mm_srli_epi16(sum, 2);
    return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(center, _mm_slli_epi16(center, 1)), sum), 2);
}
#endif

static inline void diffuse_neutral_pollution_row(
    int start, int end, const uint8_t *restrict pn, const uint8_t *restrict pc,
    const uint8_t *restrict ps, const uint8_t *restrict tr,
    const uint8_t *restrict sv, uint8_t *restrict dp, uint8_t *restrict dlv)
{
    int dx = start;
#if defined(__SSE2__)
    const __m128i zero = _mm_setzero_si128();
    for (; dx + 8 <= end; dx += 8) {
        __m128i traffic = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(tr + dx)), zero);
        __m128i service = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(sv + dx)), zero);
        __m128i pol = _mm_add_epi16(diffuse_neutral_8(pn, pc, ps, dx, zero), _mm_srli_epi16(traffic, 3));
        pol = _mm_min_epi16(pol, _mm_set1_epi16(255));
        __m128i lv = _mm_add_epi16(_mm_set1_epi16(128), _mm_slli_epi16(_mm_and_si128(service, _mm_set1_epi16(15)), 1));
        lv = _mm_sub_epi16(_mm_sub_epi16(lv, _mm_srli_epi16(traffic, 2)), _mm_srli_epi16(pol, 1));
        _mm_storel_epi64((__m128i *)(void *)(dp + dx), _mm_packus_epi16(pol, zero));
        _mm_storel_epi64((__m128i *)(void *)(dlv + dx), _mm_packus_epi16(lv, zero));
    }
#endif
    for (; dx < end; ++dx) {
        uint16_t pol = diffuse_byte(pc[dx], pn[dx], ps[dx], pc[dx - 1], pc[dx + 1])
            + (tr[dx] >> 3);
        if (pol > 255u)
            pol = 255u;
        dp[dx] = (uint8_t)pol;
        int16_t lv = (int16_t)(128 + 2 * (sv[dx] & 0x0F) - (tr[dx] >> 2) - (pol >> 1));
        dlv[dx] = clamp_land_value(lv);
    }
}

static inline void diffuse_neutral_row(
    int start, int end, const uint8_t *restrict pn, const uint8_t *restrict pc,
    const uint8_t *restrict ps, const uint8_t *restrict cn,
    const uint8_t *restrict cc, const uint8_t *restrict cs,
    const uint8_t *restrict fn, const uint8_t *restrict fc,
    const uint8_t *restrict fs, const uint8_t *restrict tr,
    const uint8_t *restrict sv, uint8_t *restrict dp, uint8_t *restrict dc,
    uint8_t *restrict df, uint8_t *restrict dlv)
{
    int dx = start;
#if defined(__SSE2__)
    const __m128i zero = _mm_setzero_si128();
    for (; dx + 8 <= end; dx += 8) {
        __m128i traffic = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(tr + dx)), zero);
        __m128i service = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(const void *)(sv + dx)), zero);
        __m128i pol = _mm_add_epi16(diffuse_neutral_8(pn, pc, ps, dx, zero), _mm_srli_epi16(traffic, 3));
        pol = _mm_min_epi16(pol, _mm_set1_epi16(255));
        __m128i crime = diffuse_neutral_8(cn, cc, cs, dx, zero);
        __m128i fire = diffuse_neutral_8(fn, fc, fs, dx, zero);
        __m128i lv = _mm_add_epi16(_mm_set1_epi16(128), _mm_slli_epi16(_mm_and_si128(service, _mm_set1_epi16(15)), 1));
        lv = _mm_sub_epi16(_mm_sub_epi16(lv, _mm_srli_epi16(traffic, 2)), _mm_srli_epi16(_mm_add_epi16(pol, crime), 1));
        _mm_storel_epi64((__m128i *)(void *)(dp + dx), _mm_packus_epi16(pol, zero));
        _mm_storel_epi64((__m128i *)(void *)(dc + dx), _mm_packus_epi16(crime, zero));
        _mm_storel_epi64((__m128i *)(void *)(df + dx), _mm_packus_epi16(fire, zero));
        _mm_storel_epi64((__m128i *)(void *)(dlv + dx), _mm_packus_epi16(lv, zero));
    }
#endif
    for (; dx < end; ++dx) {
        uint16_t pol = diffuse_byte(pc[dx], pn[dx], ps[dx], pc[dx - 1], pc[dx + 1])
            + (tr[dx] >> 3);
        if (pol > 255u)
            pol = 255u;
        uint16_t crime = diffuse_byte(cc[dx], cn[dx], cs[dx], cc[dx - 1], cc[dx + 1]);
        dp[dx] = (uint8_t)pol;
        dc[dx] = (uint8_t)crime;
        df[dx] = (uint8_t)diffuse_byte(fc[dx], fn[dx], fs[dx], fc[dx - 1], fc[dx + 1]);
        int16_t lv = (int16_t)(128 + 2 * (sv[dx] & 0x0F) - (tr[dx] >> 2)
                               - ((pol + crime) >> 1));
        dlv[dx] = clamp_land_value(lv);
    }
}

static void diffuse_scalar_row(
    const sc3k_city_state_t *prev, sc3k_city_state_t *next,
    uint32_t y, uint32_t start_x, uint32_t end_x, bool is_active,
    bool all_neutral_districts, const uint8_t *srv,
    const uint32_t *pol_factor, const uint32_t *crime_factor, const int32_t *lv_bonus)
{
    uint32_t north = y > 0 ? y - 1u : y;
    uint32_t south = y < SC3K_MAX_SIZE - 1u ? y + 1u : y;
    for (uint32_t x = start_x; x < end_x; ++x) {
        uint32_t west = x > 0 ? x - 1u : x;
        uint32_t east = x < SC3K_MAX_SIZE - 1u ? x + 1u : x;
        uint8_t district = all_neutral_districts ? 0 : prev->district_id[y][x];
        uint32_t pol_fac = all_neutral_districts ? 1000u : pol_factor[district];
        uint32_t crime_fac = all_neutral_districts ? 1000u : crime_factor[district];
        int32_t lv_add = all_neutral_districts ? 0 : lv_bonus[district];
        uint8_t traffic = next->traffic[y][x];
        uint32_t traffic_pol = traffic >> 3;
        uint32_t pollution = diffuse_byte(prev->pollution[y][x],
            prev->pollution[north][x], prev->pollution[south][x],
            prev->pollution[y][west], prev->pollution[y][east]);
        uint32_t crime = diffuse_byte(prev->crime[y][x],
            prev->crime[north][x], prev->crime[south][x],
            prev->crime[y][west], prev->crime[y][east]);

        if (traffic_pol != 0 && pol_fac != 1000u)
            traffic_pol = traffic_pol * pol_fac / 1000u;
        pollution += traffic_pol;
        if (pollution > 255u)
            pollution = 255u;
        if (crime != 0 && crime_fac != 1000u)
            crime = crime * crime_fac / 1000u;
        if (crime > 255u)
            crime = 255u;

        next->pollution[y][x] = (uint8_t)pollution;
        next->crime[y][x] = (uint8_t)crime;
        next->fire_risk[y][x] = (uint8_t)diffuse_byte(prev->fire_risk[y][x],
            prev->fire_risk[north][x], prev->fire_risk[south][x],
            prev->fire_risk[y][west], prev->fire_risk[y][east]);
        if (is_active) {
            next->land_value[y][x] = clamp_land_value(128 + lv_add + 2 * (srv[x] & 0x0F)
                - (traffic >> 2) - (int32_t)((pollution + crime) >> 1));
        } else {
            /* Ada reads Prev.Pollution after the store, including in-place calls. */
            uint32_t prior = prev->pollution[y][x];
            uint32_t increase = pollution > prior ? pollution - prior : 0;
            next->land_value[y][x] = clamp_land_value((int32_t)prev->land_value[y][x]
                - (int32_t)(increase >> 3));
        }
    }
}

void sc3k_sim_diffusion_chunk_c(
    const sc3k_city_state_t *prev, sc3k_city_state_t *next,
    uint32_t cy, uint32_t cx, uint8_t is_active, uint8_t copy_utility,
    uint8_t all_neutral_districts, const uint32_t *pol_factor,
    const uint32_t *crime_factor, const int32_t *lv_bonus)
{
    uint32_t base_y = cy * SC3K_CHUNK_SIZE;
    uint32_t base_x = cx * SC3K_CHUNK_SIZE;
    uint32_t end_y = base_y + SC3K_CHUNK_SIZE;
    uint32_t end_x = base_x + SC3K_CHUNK_SIZE;
    if (prev != next && copy_utility) {
        for (uint32_t y = base_y; y < end_y; ++y) {
            memcpy(next->utility_mask[y] + base_x, prev->utility_mask[y] + base_x, SC3K_CHUNK_SIZE);
            memcpy(next->service_reach[y] + base_x, prev->service_reach[y] + base_x, SC3K_CHUNK_SIZE);
        }
    }

    const uint8_t (*srv)[SC3K_MAX_SIZE] = copy_utility ? prev->service_reach : next->service_reach;
    bool pol_zero = diffusion_halo_zero(prev->pollution, base_y, base_x)
        && diffusion_interior_zero(next->traffic, base_y, base_x);
    bool crime_zero = diffusion_halo_zero(prev->crime, base_y, base_x);
    bool fire_zero = diffusion_halo_zero(prev->fire_risk, base_y, base_x);
    if (pol_zero && crime_zero && fire_zero && (!is_active ||
        (all_neutral_districts && diffusion_interior_zero(srv, base_y, base_x)))) {
        for (uint32_t y = base_y; y < end_y; ++y) {
            memset(next->pollution[y] + base_x, 0, SC3K_CHUNK_SIZE);
            memset(next->crime[y] + base_x, 0, SC3K_CHUNK_SIZE);
            memset(next->fire_risk[y] + base_x, 0, SC3K_CHUNK_SIZE);
            if (is_active)
                memset(next->land_value[y] + base_x, 0x80, SC3K_CHUNK_SIZE);
            else if (prev != next)
                memcpy(next->land_value[y] + base_x, prev->land_value[y] + base_x, SC3K_CHUNK_SIZE);
        }
        return;
    }

    bool vector_rows = prev != next && is_active && all_neutral_districts;
    int start = base_x == 0 ? 1 : 0;
    int end = end_x == SC3K_MAX_SIZE ? SC3K_CHUNK_SIZE - 1 : SC3K_CHUNK_SIZE;
    for (uint32_t y = base_y; y < end_y; ++y) {
        if (!vector_rows || y == 0 || y == SC3K_MAX_SIZE - 1u) {
            diffuse_scalar_row(prev, next, y, base_x, end_x, is_active,
                               all_neutral_districts, srv[y], pol_factor, crime_factor, lv_bonus);
            continue;
        }

        if (crime_zero && fire_zero) {
            memset(next->crime[y] + base_x, 0, SC3K_CHUNK_SIZE);
            memset(next->fire_risk[y] + base_x, 0, SC3K_CHUNK_SIZE);
            diffuse_neutral_pollution_row(start, end, prev->pollution[y - 1u] + base_x,
                prev->pollution[y] + base_x, prev->pollution[y + 1u] + base_x,
                next->traffic[y] + base_x, srv[y] + base_x,
                next->pollution[y] + base_x, next->land_value[y] + base_x);
        } else {
            diffuse_neutral_row(start, end, prev->pollution[y - 1u] + base_x,
                prev->pollution[y] + base_x, prev->pollution[y + 1u] + base_x,
                prev->crime[y - 1u] + base_x, prev->crime[y] + base_x,
                prev->crime[y + 1u] + base_x, prev->fire_risk[y - 1u] + base_x,
                prev->fire_risk[y] + base_x, prev->fire_risk[y + 1u] + base_x,
                next->traffic[y] + base_x, srv[y] + base_x, next->pollution[y] + base_x,
                next->crime[y] + base_x, next->fire_risk[y] + base_x, next->land_value[y] + base_x);
        }
        if (start != 0)
            diffuse_scalar_row(prev, next, y, base_x, base_x + 1u, true, true,
                               srv[y], pol_factor, crime_factor, lv_bonus);
        if (end != SC3K_CHUNK_SIZE)
            diffuse_scalar_row(prev, next, y, end_x - 1u, end_x, true, true,
                               srv[y], pol_factor, crime_factor, lv_bonus);
    }
}

void sc3k_sim_census_chunk_c(
    const sc3k_city_state_t *state, uint32_t base_y, uint32_t base_x,
    uint8_t is_classic, uint8_t all_zero_tax_delta, uint8_t need_tax,
    const uint8_t tax_rates[12], uint8_t classic_res_low,
    const int32_t *dist_tax_delta,
    uint32_t *out_pop_r, uint32_t *out_pop_c, uint32_t *out_pop_i,
    int64_t *out_tax_net)
{
    (void)is_classic;
    (void)classic_res_low;
    if (!need_tax) {
        uint32_t pr = 0, pc = 0, pi = 0;
        for (uint32_t y = base_y; y < base_y + SC3K_CHUNK_SIZE; ++y) {
            const uint8_t *restrict zrow = state->zone_type[y] + base_x;
            const uint16_t *restrict brow = state->building_id[y] + base_x;
            const uint8_t *restrict wrow = state->wealth_tier[y] + base_x;
            uint16_t r_sum = 0, c_sum = 0, i_sum = 0;
            for (uint32_t dx = 0; dx < SC3K_CHUNK_SIZE; ++dx) {
                uint8_t z = zrow[dx];
                uint8_t wt = wrow[dx];
                uint16_t u = (brow[dx] >= 0x0010u)
                    ? (uint16_t)((wt > 3u ? 3u : wt) + 1u) : 0u;
                r_sum += (uint16_t)((z == 1u) ? u : 0u);
                c_sum += (uint16_t)((z == 2u) ? u : 0u);
                i_sum += (uint16_t)((z == 3u) ? u : 0u);
            }
            pr += r_sum;
            pc += c_sum;
            pi += i_sum;
        }
        *out_pop_r = pr * 100u;
        *out_pop_c = pc * 100u;
        *out_pop_i = pi * 100u;
        *out_tax_net = 0;
        return;
    }

    if (all_zero_tax_delta) {
        uint32_t pr = 0, pc = 0, pi = 0;
        int64_t tax_total = 0;
        const uint16_t r0 = tax_rates[0], r1 = tax_rates[1], r2 = tax_rates[2], r3 = tax_rates[3];
        const uint16_t c0 = tax_rates[4], c1 = tax_rates[5], c2 = tax_rates[6], c3 = tax_rates[7];
        const uint16_t i0 = tax_rates[8], i1 = tax_rates[9], i2 = tax_rates[10], i3 = tax_rates[11];
        for (uint32_t y = base_y; y < base_y + SC3K_CHUNK_SIZE; ++y) {
            const uint8_t *restrict zrow = state->zone_type[y] + base_x;
            const uint16_t *restrict brow = state->building_id[y] + base_x;
            const uint8_t *restrict wrow = state->wealth_tier[y] + base_x;
            uint16_t r_sum = 0, c_sum = 0, i_sum = 0, tax_row = 0;
            for (uint32_t dx = 0; dx < SC3K_CHUNK_SIZE; ++dx) {
                uint8_t z = zrow[dx];
                uint8_t wt = wrow[dx];
                uint8_t t = wt > 3u ? 3u : wt;
                uint16_t u = brow[dx] >= 0x0010u ? (uint16_t)(t + 1u) : 0u;
                uint16_t tr = t == 0u ? r0 : (t == 1u ? r1 : (t == 2u ? r2 : r3));
                uint16_t tc = t == 0u ? c0 : (t == 1u ? c1 : (t == 2u ? c2 : c3));
                uint16_t ti = t == 0u ? i0 : (t == 1u ? i1 : (t == 2u ? i2 : i3));
                uint16_t rate = z == 1u ? tr : (z == 2u ? tc : (z == 3u ? ti : 0u));
                r_sum += (uint16_t)(z == 1u ? u : 0u);
                c_sum += (uint16_t)(z == 2u ? u : 0u);
                i_sum += (uint16_t)(z == 3u ? u : 0u);
                tax_row += (uint16_t)(u * rate);
            }
            pr += r_sum;
            pc += c_sum;
            pi += i_sum;
            tax_total += tax_row;
        }
        *out_pop_r = pr * 100u;
        *out_pop_c = pc * 100u;
        *out_pop_i = pi * 100u;
        *out_tax_net = tax_total;
        return;
    }

    uint32_t pop[3] = {0};
    int64_t tax_net = 0;
    uint32_t end_x = base_x + SC3K_CHUNK_SIZE;
    for (uint32_t y = base_y; y < base_y + SC3K_CHUNK_SIZE; ++y) {
        const uint8_t *zones = state->zone_type[y];
        const uint16_t *buildings = state->building_id[y];
        for (uint32_t block = base_x; block < end_x; block += 8u) {
            if (load_u64(zones + block) == 0)
                continue;
            for (uint32_t x = block; x < block + 8u; ++x) {
                uint32_t z = zones[x];
                if (z < 1u || z > 3u || buildings[x] < 0x0010u)
                    continue;
                uint32_t tier = state->wealth_tier[y][x];
                if (tier > 3u)
                    tier = 3u;
                uint32_t bin = (z - 1u) * 4u + tier;
                uint32_t population = (tier + 1u) * 100u;
                int32_t rate_bps = (int32_t)tax_rates[bin] * 100
                    + dist_tax_delta[state->district_id[y][x]];
                if (rate_bps < 0)
                    rate_bps = 0;
                pop[z - 1u] += population;
                tax_net += (int64_t)((int32_t)population * rate_bps / 10000);
            }
        }
    }

    *out_pop_r = pop[0];
    *out_pop_c = pop[1];
    *out_pop_i = pop[2];
    *out_tax_net = tax_net;
}

static inline void run_traffic_walk(
    const sc3k_city_state_t *next, uint32_t by, uint32_t bx, uint32_t map_size,
    int ty, int tx, const uint64_t road_row_mask[64], const uint8_t *dist_allow_heavy,
    uint8_t border_conn_mask, uint16_t load[64][64], uint32_t portal_out[4][64],
    uint64_t portal_out_mask[4], uint32_t sy, uint32_t sx, uint32_t vol,
    bool restrict_heavy, uint32_t *out_end_ly, uint32_t *out_end_lx)
{
    /* Walk order is N, E, S, W. Portal order is N, S, E, W. */
    static const int walk_y[4] = {-1, 0, 1, 0};
    static const int walk_x[4] = {0, 1, 0, -1};
    static const int portal_y[4] = {-1, 1, 0, 0};
    static const int portal_x[4] = {0, 0, 1, -1};
    int lpy = (int)(sy - by), lpx = (int)(sx - bx);
    int prev_ly = -1, prev_lx = -1;

    for (uint32_t step = 0; step < 8u; ++step) {
        uint32_t sum = load[lpy][lpx] + vol;
        load[lpy][lpx] = (uint16_t)(sum > 65535u ? 65535u : sum);
        int best = -1;
        if (!restrict_heavy) {
            int fallback = -1;
            /* The first move that reduces Manhattan distance wins. */
            do {
                if (lpy > 0 && (lpy - 1 != prev_ly || lpx != prev_lx)
                    && ((road_row_mask[lpy - 1] >> lpx) & 1ull) != 0) {
                    if (lpy > ty) {
                        best = 0;
                        break;
                    }
                    fallback = 0;
                }
                if (lpx < 63 && (lpy != prev_ly || lpx + 1 != prev_lx)
                    && ((road_row_mask[lpy] >> (lpx + 1)) & 1ull) != 0) {
                    if (lpx < tx) {
                        best = 1;
                        break;
                    }
                    if (fallback < 0)
                        fallback = 1;
                }
                if (lpy < 63 && (lpy + 1 != prev_ly || lpx != prev_lx)
                    && ((road_row_mask[lpy + 1] >> lpx) & 1ull) != 0) {
                    if (lpy < ty) {
                        best = 2;
                        break;
                    }
                    if (fallback < 0)
                        fallback = 2;
                }
                if (lpx > 0 && (lpy != prev_ly || lpx - 1 != prev_lx)
                    && ((road_row_mask[lpy] >> (lpx - 1)) & 1ull) != 0) {
                    if (lpx > tx) {
                        best = 3;
                        break;
                    }
                    if (fallback < 0)
                        fallback = 3;
                }
                best = fallback;
            } while (0);
        } else {
            int best_score = INT_MIN;
            for (int d = 0; d < 4; ++d) {
                int ny = lpy + walk_y[d];
                int nx = lpx + walk_x[d];
                if (ny < 0 || ny >= 64 || nx < 0 || nx >= 64
                    || (ny == prev_ly && nx == prev_lx)
                    || ((road_row_mask[ny] >> nx) & 1ull) == 0
                    || !dist_allow_heavy[next->district_id[by + ny][bx + nx]])
                    continue;
                int score = -abs(ny - ty) - abs(nx - tx);
                if (score > best_score) {
                    best = d;
                    best_score = score;
                }
            }
        }
        if (best < 0)
            break;
        prev_ly = lpy;
        prev_lx = lpx;
        lpy += walk_y[best];
        lpx += walk_x[best];
    }

    if (border_conn_mask != 0 && (lpy == 0 || lpy == 63 || lpx == 0 || lpx == 63)) {
        const bool crosses_border[4] = {
            lpy == 0 && by > 0,
            lpy == 63 && by + 64u < map_size,
            lpx == 63 && bx + 64u < map_size,
            lpx == 0 && bx > 0,
        };
        for (uint32_t d = 0; d < 4u; ++d) {
            if (!crosses_border[d] || (border_conn_mask & (1u << d)) == 0)
                continue;
            uint32_t ny = (uint32_t)((int)by + lpy + portal_y[d]);
            uint32_t nx = (uint32_t)((int)bx + lpx + portal_x[d]);
            if ((next->road_flags[ny][nx] & 0x3Fu) == 0
                || (restrict_heavy && !dist_allow_heavy[next->district_id[ny][nx]]))
                continue;
            uint32_t p = (uint32_t)(d < 2u ? lpx : lpy) & 63u;
            uint64_t pbit = 1ull << p;
            if ((portal_out_mask[d] & pbit) == 0ull) {
                portal_out[d][p] = vol;
                portal_out_mask[d] |= pbit;
            } else {
                portal_out[d][p] += vol;
            }
        }
    }

    *out_end_ly = (uint32_t)lpy;
    *out_end_lx = (uint32_t)lpx;
}

static void blend_full_road_row(const uint8_t *restrict prev_row,
                                const uint16_t *restrict load_row,
                                uint8_t *restrict next_row)
{
    for (uint32_t rdx = 0; rdx < 64u; ++rdx) {
        uint32_t v = (prev_row[rdx] * 7u + load_row[rdx] * 8u) >> 3;
        next_row[rdx] = (uint8_t)(v > 255u ? 255u : v);
    }
}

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
    sc3k_route_segment_t samples[8], uint32_t *out_sample_cnt)
{
    static const uint8_t vol_lut[8] = {0, 16, 8, 5, 4, 3, 2, 2};
    uint16_t load[64][64];
    memset(load, 0, sizeof(load));
    memset(portal_out_mask, 0, 4 * sizeof(uint64_t));

    uint32_t by = (chunk_idx / 16u) * 64u;
    uint32_t bx = (chunk_idx % 16u) * 64u;
    uint32_t first_dx = (16u + tick_slot - ((chunk_idx * 13u) & 15u)) & 15u;
    int ty = (int)target_y - (int)by;
    int tx = (int)target_x - (int)bx;
    uint32_t window_routes = 0;
    uint32_t sample_cnt = 0;
    int lane_sy[4] = {-1, -1, -1, -1};
    int lane_sx[4] = {-1, -1, -1, -1};
    uint32_t lane_vol[4] = {0, 0, 0, 0};

    for (uint32_t dy = 0; dy < 64u; ++dy) {
        uint32_t y = by + dy;
        if (y >= map_size)
            break;
        for (uint32_t step_x = 0; step_x < 4u; ++step_x) {
            uint32_t dx = first_dx + step_x * 16u;
            uint32_t x = bx + dx;
            if (x >= map_size)
                continue;

            uint16_t snap = snap_table[dy * 64u + dx];
            if (snap == 0u)
                continue;
            uint8_t z = next->zone_type[y][x];
            if ((snap & 0x8000u) == 0u && z == 0u && next->building_id[y][x] == 0u)
                continue;
            bool freight = z == 3u;
            bool restrict_heavy = freight && !all_allow_heavy;
            uint32_t sy = by + ((snap >> 6) & 63u);
            uint32_t sx = bx + (snap & 63u);
            uint32_t cap = (snap >> 12) & 7u;
            uint32_t vol = all_traffic_1000 ? vol_lut[cap]
                : (16u * dist_traffic_factor[next->district_id[y][x]]) / (1000u * cap);
            if (restrict_heavy && !dist_allow_heavy[next->district_id[sy][sx]])
                vol = 0;
            if (vol == 0)
                continue;

            ++window_routes;
            if (sample_cnt < 8u || restrict_heavy) {
                uint32_t end_ly, end_lx;
                run_traffic_walk(next, by, bx, map_size, ty, tx, road_row_mask,
                                 dist_allow_heavy, border_conn_mask, load, portal_out,
                                 portal_out_mask, sy, sx, vol, restrict_heavy, &end_ly, &end_lx);
                if (sample_cnt < 8u) {
                    samples[sample_cnt++] = (sc3k_route_segment_t){
                        .from_x = (uint16_t)sx,
                        .from_y = (uint16_t)sy,
                        .to_x = (uint16_t)(bx + end_lx),
                        .to_y = (uint16_t)(by + end_ly),
                        .volume = (uint16_t)(vol > 65535u ? 65535u : vol),
                        .mode = freight ? 4u : 1u,
                        .wealth_tier = next->wealth_tier[y][x],
                    };
                }
            } else if (lane_sy[step_x] == (int)sy && lane_sx[step_x] == (int)sx) {
                lane_vol[step_x] += vol;
            } else {
                if (lane_vol[step_x] > 0u) {
                    uint32_t dummy_y, dummy_x;
                    run_traffic_walk(next, by, bx, map_size, ty, tx, road_row_mask,
                                     dist_allow_heavy, border_conn_mask, load, portal_out,
                                     portal_out_mask, (uint32_t)lane_sy[step_x],
                                     (uint32_t)lane_sx[step_x], lane_vol[step_x], false,
                                     &dummy_y, &dummy_x);
                }
                lane_sy[step_x] = (int)sy;
                lane_sx[step_x] = (int)sx;
                lane_vol[step_x] = vol;
            }
        }
    }
    for (uint32_t s = 0; s < 4u; ++s) {
        if (lane_vol[s] > 0u) {
            uint32_t dummy_y, dummy_x;
            run_traffic_walk(next, by, bx, map_size, ty, tx, road_row_mask,
                             dist_allow_heavy, border_conn_mask, load, portal_out,
                             portal_out_mask, (uint32_t)lane_sy[s], (uint32_t)lane_sx[s],
                             lane_vol[s], false, &dummy_y, &dummy_x);
        }
    }

    uint32_t row_len = bx < map_size ? map_size - bx : 0u;
    if (row_len > 64u)
        row_len = 64u;
    for (uint32_t dy = 0; row_len != 0 && dy < 64u && by + dy < map_size; ++dy) {
        const uint8_t *prev_row = prev->traffic[by + dy] + bx;
        uint8_t *next_row = next->traffic[by + dy] + bx;
        uint64_t m = road_row_mask[dy];
        if (row_len == 64u && m == ~0ull) {
            if (prev != next) {
                blend_full_road_row(prev_row, load[dy], next_row);
            } else {
                for (uint32_t rdx = 0; rdx < 64u; ++rdx) {
                    uint32_t v = (prev_row[rdx] * 7u + load[dy][rdx] * 8u) >> 3;
                    next_row[rdx] = (uint8_t)(v > 255u ? 255u : v);
                }
            }
            continue;
        }
        if (prev != next) {
            memset(next_row, 0, row_len);
        } else {
            uint64_t non_road = (~m) & (row_len == 64u ? ~0ull : ((1ull << row_len) - 1ull));
            while (non_road != 0) {
                int dx = __builtin_ctzll(non_road);
                next_row[dx] = 0;
                non_road &= non_road - 1ull;
            }
        }
        while (m != 0) {
            int rdx = __builtin_ctzll(m);
            uint32_t val = (prev_row[rdx] * 7u + load[dy][rdx] * 8u) >> 3;
            next_row[rdx] = (uint8_t)(val > 255u ? 255u : val);
            m &= m - 1ull;
        }
    }

    *out_window_routes = window_routes;
    *out_sample_cnt = sample_cnt;
}
