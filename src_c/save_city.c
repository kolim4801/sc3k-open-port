#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "sc3k_internal.h"

#include <errno.h>
#include <dirent.h>
#include <math.h>
#include <strings.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct { uint8_t *data; size_t len, cap; bool ok; } buffer_t;

static bool buf_reserve(buffer_t *b, size_t n)
{
    if (!b->ok || n > SIZE_MAX - b->len) return b->ok = false;
    size_t need = b->len + n;
    if (need <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2) { cap = need; break; }
        cap *= 2;
    }
    void *p = realloc(b->data, cap);
    if (!p) return b->ok = false;
    b->data = p; b->cap = cap;
    return true;
}
static void buf_put_bytes(buffer_t *b, const void *p, size_t n)
{
    if (buf_reserve(b, n)) { if (n) memcpy(b->data + b->len, p, n); b->len += n; }
}
static void buf_put_zeros(buffer_t *b, size_t n)
{
    if (buf_reserve(b, n)) { memset(b->data + b->len, 0, n); b->len += n; }
}
static void buf_put_u8(buffer_t *b, uint8_t v) { buf_put_bytes(b, &v, 1); }
static void buf_put_u16(buffer_t *b, uint16_t v)
{
    buf_put_u8(b, (uint8_t)v); buf_put_u8(b, (uint8_t)(v >> 8));
}
static void buf_put_u32(buffer_t *b, uint32_t v)
{
    buf_put_u16(b, (uint16_t)v); buf_put_u16(b, (uint16_t)(v >> 16));
}
static void buf_put_f32(buffer_t *b, float v)
{
    uint32_t bits;
    _Static_assert(sizeof(bits) == sizeof(v), "float must be 32 bits");
    memcpy(&bits, &v, sizeof(bits));
    buf_put_u32(b, bits);
}
static void buf_put_u64(buffer_t *b, uint64_t v)
{
    buf_put_u32(b, (uint32_t)v); buf_put_u32(b, (uint32_t)(v >> 32));
}
static bool atomic_write(const char *path, const uint8_t *data, size_t len)
{
    size_t n = strlen(path);
    if (n > SIZE_MAX - 12) return false;
    char *tmp = malloc(n + 12);
    if (!tmp) return false;
    memcpy(tmp, path, n); memcpy(tmp + n, ".tmp.XXXXXX", 12);
    int fd = mkstemp(tmp);
    bool ok = fd >= 0;
    size_t pos = 0;
    while (ok && pos < len) {
        ssize_t written = write(fd, data + pos, len - pos);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) ok = false;
        else pos += (size_t)written;
    }
    if (ok && fsync(fd) != 0) ok = false;
    if (fd >= 0 && close(fd) != 0) ok = false;
    if (ok && rename(tmp, path) != 0) ok = false;
    if (!ok) unlink(tmp);
    free(tmp);
    return ok;
}

static bool power_line(uint16_t occ)
{
    return (occ >= 0x000e && occ <= 0x001c) || occ == 0x0047 || occ == 0x005c ||
           (occ >= 0x2734 && occ <= 0x2735) || (occ >= 0x2bfe && occ <= 0x2bff) ||
           (occ >= 0x3ebd && occ <= 0x3ec0);
}

static bool is_building_anchor(const sc3k_city_state_t *s, unsigned z, unsigned x)
{
    uint16_t occ = s->building_id[z][x];
    return occ && s->zone_type[z][x] != SC3K_ZONE_FOOTPRINT && !s->road_flags[z][x] &&
           !(s->utility_mask[z][x] & SC3K_UTILITY_RAIL) && !power_line(occ);
}

static uint32_t retail_packed(const sc3k_city_state_t *s, unsigned z, unsigned x)
{
    return (x & 0x7ffu) | ((z & 0x7ffu) << 11) |
           (((s->utility_mask[z][x] >> SC3K_UTILITY_ROT_SHIFT) & 3u) << 30);
}

static bool build_retail_blob(const sc3k_city_state_t *s, const sc3k_world_meta_t *meta,
                              const sc3k_city_info_t *info, unsigned n, bool strict_retail,
                              const sc3k_assets_t *assets, buffer_t *blob_out)
{
    static const uint16_t builtin_retail[4][3] = {
        {0x0073u, 0x007cu, 0x0084u}, {0x0bdfu, 0x0fb2u, 0x13acu},
        {0x0bd2u, 0x0faau, 0x13afu}, {0x0bd4u, 0x0fb6u, 0x13a0u}
    };
    buffer_t sec = {.ok = true};
    const sc3k_player_economy_t *p = &meta->players[0];
    /* treasury_simoleons is serialized in the companion 0x62f42635 info entry at offset 20. */
    size_t vertices = (size_t)(n + 1u) * (n + 1u), cells = (size_t)n * n;
    uint8_t *height = malloc(vertices), *water = calloc(vertices, 1), *grid = calloc(cells, 1);
    uint8_t *comp = NULL;
    bool ok = height && water && grid;
    if (!ok) goto done;
    for (unsigned tz = 0; tz <= n; ++tz) for (unsigned tx = 0; tx <= n; ++tx) {
        size_t v = (size_t)tz * (n + 1u) + tx;
        int hv;
        if (tz < n && tx < n) hv = s->terrain_height[tx][n - 1u - tz];
        else if (tz == n && tx < n)
            hv = n >= 2 ? 2 * (int)s->terrain_height[tx][0] - (int)s->terrain_height[tx][1]
                        : (int)s->terrain_height[tx][0];
        else if (tz < n && tx == n) {
            unsigned x = n - 1u - tz;
            hv = n >= 2 ? 2 * (int)s->terrain_height[n - 1u][x] - (int)s->terrain_height[n - 2u][x]
                        : (int)s->terrain_height[n - 1u][x];
        } else {
            hv = n >= 2 ? 3 * (int)s->terrain_height[n - 1u][0] - (int)s->terrain_height[n - 1u][1] -
                              (int)s->terrain_height[n - 2u][0]
                        : (int)s->terrain_height[n - 1u][0];
        }
        height[v] = (uint8_t)(hv < 0 ? 0 : hv > 255 ? 255 : hv);
        bool all_water = true;
        for (unsigned dz = 0; dz < 2; ++dz) for (unsigned dx = 0; dx < 2; ++dx) {
            if (tz < dz || tx < dx || tz - dz >= n || tx - dx >= n) continue;
            unsigned ax = n - 1u - (tz - dz), az = tx - dx;
            if (!(s->utility_mask[az][ax] & SC3K_UTILITY_WATER_TILE)) all_water = false;
        }
        if (all_water && height[v] < 255) water[v] = (uint8_t)(height[v] + 1u);
    }
    if (strict_retail) for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        if (!(s->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE)) continue;
        unsigned tz = n - 1u - x, tx = z;
        bool preserved = false;
        for (unsigned dz = 0; dz < 2; ++dz) for (unsigned dx = 0; dx < 2; ++dx) {
            size_t v = (size_t)(tz + dz) * (n + 1u) + tx + dx;
            if (water[v] > height[v]) preserved = true;
        }
        if (!preserved) { ok = false; goto done; }
    }
    buf_put_u32(&sec, 0xdeadbeefu); buf_put_u32(&sec, 0x40510625u);
    buf_put_bytes(&sec, height, vertices); buf_put_bytes(&sec, water, vertices);
    buf_put_u32(&sec, 0xdeadbeefu);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        uint16_t occ = s->building_id[z][x];
        if (!is_building_anchor(s, z, x)) continue;
        bool is_custom = occ >= SC3K_CUSTOM_BLD_BASE && occ < SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE;
        uint16_t retail_occ = is_custom && assets ? sc3k_assets_custom_bld_retail_fallback(assets, occ) : 0;
        if (is_custom && !retail_occ && strict_retail) { ok = false; goto done; }
        char custom_fn[48];
        bool full_fit = true;
        bool claimed[15][15] = {{false}};
        unsigned w, h, tx = 1, tz = 1, out_tx = 1, out_tz = 1;
        if (assets && (!is_custom || sc3k_assets_custom_bld_filename(assets, occ, custom_fn, sizeof custom_fn))) {
            uint8_t fx = 1, fz = 1;
            sc3k_assets_get_occupant_footprint(assets, occ, &fx, &fz);
            w = fx < 1 ? 1 : fx > 15 ? 15 : fx;
            h = fz < 1 ? 1 : fz > 15 ? 15 : fz;
            unsigned tile_rot = (s->utility_mask[z][x] >> SC3K_UTILITY_ROT_SHIFT) & 3u;
            tx = (tile_rot & 1u) ? h : w;
            tz = (tile_rot & 1u) ? w : h;
            if (x + tx > n || z + tz > n) {
                if (strict_retail) { ok = false; goto done; }
                full_fit = false;
                size_t idx = (size_t)z * n + x;
                if (!grid[idx]) { grid[idx] = 1; claimed[0][0] = true; }
            } else for (unsigned dz = 0; dz < tz; ++dz) for (unsigned dx = 0; dx < tx; ++dx) {
                size_t idx = (size_t)(z + dz) * n + x + dx;
                bool bad = grid[idx] != 0 || ((dx || dz) &&
                    (s->building_id[z + dz][x + dx] ||
                     s->zone_type[z + dz][x + dx] != SC3K_ZONE_FOOTPRINT));
                if (bad) {
                    full_fit = false;
                    if (strict_retail) { ok = false; goto done; }
                }
                if (!bad) { grid[idx] = 1; claimed[dz][dx] = true; }
            }
        } else {
        while (x + tx < n && tx < 15 && !s->building_id[z][x + tx] &&
               s->zone_type[z][x + tx] == SC3K_ZONE_FOOTPRINT &&
               !grid[(size_t)z * n + x + tx]) ++tx;
        while (z + tz < n && tz < 15) {
            bool row_ok = true;
            for (unsigned dx = 0; dx < tx; ++dx)
                if (s->building_id[z + tz][x + dx] ||
                    s->zone_type[z + tz][x + dx] != SC3K_ZONE_FOOTPRINT ||
                    grid[(size_t)(z + tz) * n + x + dx]) { row_ok = false; break; }
            if (!row_ok) break;
            ++tz;
        }
        bool ambiguous = (x > 0 && s->zone_type[z][x - 1] == SC3K_ZONE_FOOTPRINT) ||
                         (z > 0 && s->zone_type[z - 1][x] == SC3K_ZONE_FOOTPRINT);
        for (unsigned dz = 0; dz < tz && !ambiguous; ++dz) for (unsigned dx = 0; dx < tx && !ambiguous; ++dx) {
            if (!dx && !dz) continue;
            int cx = (int)(x + dx), cz = (int)(z + dz);
            const int offsets[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (unsigned i = 0; i < 4; ++i) {
                int nx = cx + offsets[i][0], nz = cz + offsets[i][1];
                if (nx < 0 || nz < 0 || nx >= (int)n || nz >= (int)n ||
                    (nx >= (int)x && nx < (int)(x + tx) && nz >= (int)z && nz < (int)(z + tz))) continue;
                if (s->zone_type[nz][nx] == SC3K_ZONE_FOOTPRINT ||
                    is_building_anchor(s, (unsigned)nz, (unsigned)nx)) { ambiguous = true; break; }
            }
        }
        if (ambiguous) {
            if (strict_retail) { ok = false; goto done; }
            tx = tz = 1;
            full_fit = false;
            size_t idx = (size_t)z * n + x;
            if (!grid[idx]) { grid[idx] = 1; claimed[0][0] = true; }
        } else for (unsigned dz = 0; dz < tz; ++dz)
            for (unsigned dx = 0; dx < tx; ++dx) {
                size_t idx = (size_t)(z + dz) * n + x + dx;
                if (!grid[idx]) { grid[idx] = 1; claimed[dz][dx] = true; }
                else full_fit = false;
            }
        unsigned tile_rot = (s->utility_mask[z][x] >> SC3K_UTILITY_ROT_SHIFT) & 3u;
        w = (tile_rot & 1u) ? tz : tx;
        h = (tile_rot & 1u) ? tx : tz;
        }
        out_tx = tx; out_tz = tz;
        uint16_t write_occ = occ;
        if (is_custom) {
            if (full_fit && retail_occ) write_occ = retail_occ;
            else {
                unsigned zone = s->zone_type[z][x];
                unsigned zone_idx = zone == 1 ? 0 : zone == 3 ? 2 : 1;
                if (full_fit && w == h && w >= 1 && w <= 4) {
                    write_occ = builtin_retail[w - 1][zone_idx];
                } else {
                    for (unsigned dz = 0; dz < out_tz && z + dz < n; ++dz)
                        for (unsigned dx = 0; dx < out_tx && x + dx < n; ++dx) {
                            if (!claimed[dz][dx]) continue;
                            buf_put_u32(&sec, retail_packed(s, z + dz, x + dx));
                            buf_put_u32(&sec, 1u | (1u << 6));
                            buf_put_u32(&sec, 0); buf_put_u32(&sec, 0x207edc0eu); buf_put_u32(&sec, 0);
                            buf_put_u16(&sec, builtin_retail[0][zone_idx]);
                        }
                    continue;
                }
            }
        }
        buf_put_u32(&sec, retail_packed(s, z, x)); buf_put_u32(&sec, w | (h << 6));
        buf_put_u32(&sec, 0); buf_put_u32(&sec, 0x207edc0eu); buf_put_u32(&sec, 0);
        buf_put_u16(&sec, write_occ);
    }
    if (strict_retail) for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x)
        if (s->zone_type[z][x] == SC3K_ZONE_FOOTPRINT && !grid[(size_t)z * n + x]) {
            ok = false; goto done;
        }
    buf_put_u32(&sec, 0xdeadbeefu);
    buf_put_u32(&sec, 0xdeadbeefu);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        uint8_t road = s->road_flags[z][x], u = s->utility_mask[z][x];
        uint16_t occ = s->building_id[z][x];
        if (!road && !(u & SC3K_UTILITY_RAIL) && !power_line(occ)) continue;
        uint32_t id = occ ? occ : (road & SC3K_ROAD_AVENUE) ? 0x2bc4u :
                      (road & SC3K_ROAD_HIGHWAY) ? 0x0049u : road ? 0x001du :
                      (u & SC3K_UTILITY_RAIL) ? 0x002cu : 0x000eu;
        buf_put_u32(&sec, retail_packed(s, z, x)); buf_put_u32(&sec, id);
    }
    buf_put_u32(&sec, 0);
    for (unsigned section = 0; section < 2; ++section) {
        buf_put_u32(&sec, 0xdeadbeefu);
        unsigned mask = section ? SC3K_UTILITY_SUBWAY : 4u;
        for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x)
            if (s->utility_mask[z][x] & mask) {
                buf_put_u32(&sec, retail_packed(s, z, x)); buf_put_u32(&sec, 1u);
            }
        buf_put_u32(&sec, 0);
    }
    buf_put_u32(&sec, 0xdeadbeefu); buf_put_u32(&sec, n); buf_put_u32(&sec, n);
    buf_put_zeros(&sec, cells);
    memset(grid, 0, cells);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x) {
        unsigned zone = s->zone_type[z][x], wealth = s->wealth_tier[z][x];
        if (zone >= 1 && zone <= 3) {
            /* load_zones() maps retail g1 offsets 0..2 to wealth tiers 0..2. */
            if (strict_retail && wealth > 2) { ok = false; goto done; }
            grid[(size_t)(n - 1u - x) * n + z] = (uint8_t)(1u + 4u * (zone - 1u) + (wealth < 2 ? wealth : 2));
        }
    }
    buf_put_bytes(&sec, grid, cells); buf_put_zeros(&sec, 2 * cells);
    buf_put_u32(&sec, 0xdeadbeefu); buf_put_zeros(&sec, 8); buf_put_u32(&sec, 3);
    const uint32_t kinds[] = {3000, 5000, 8000};
    if (strict_retail && (p->taxes.res_low > 20 || p->taxes.com_svc_low > 20 ||
        p->taxes.ind_agri > 20 || p->taxes.res_low != p->taxes.res_med ||
        p->taxes.res_low != p->taxes.res_high ||
        p->taxes.com_svc_low != p->taxes.com_svc_high ||
        p->taxes.com_svc_low != p->taxes.com_off_med ||
        p->taxes.com_svc_low != p->taxes.com_off_high ||
        p->taxes.ind_agri != p->taxes.ind_dirty ||
        p->taxes.ind_agri != p->taxes.ind_mfg ||
        p->taxes.ind_agri != p->taxes.ind_ht)) { ok = false; goto done; }
    const uint8_t taxes[] = {p->taxes.res_low, p->taxes.com_svc_low, p->taxes.ind_agri};
    for (unsigned k = 0; k < 3; ++k) {
        buf_put_u32(&sec, kinds[k]); buf_put_u8(&sec, taxes[k] < 20 ? taxes[k] : 20);
        buf_put_u32(&sec, (uint32_t)(info->monthly_tax_income / 3)); buf_put_zeros(&sec, 100);
    }
    buf_put_u32(&sec, 6);
    for (unsigned k = 0; k < 6; ++k) {
        buf_put_u32(&sec, k); buf_put_u8(&sec, info->dept_funding[k]);
        buf_put_u32(&sec, info->dept_expense[k]); buf_put_zeros(&sec, 108);
    }
    buf_put_zeros(&sec, 212);
    const int8_t demands[] = {p->demand_res, p->demand_com, p->demand_ind};
    for (unsigned k = 0; k < 3; ++k) {
        buf_put_u32(&sec, 0xdeadbeefu); buf_put_u32(&sec, 2); buf_put_u32(&sec, kinds[k]);
        buf_put_zeros(&sec, 25); buf_put_u32(&sec, (uint32_t)((int32_t)demands[k] * 2000 / 127));
    }
    buf_put_u32(&sec, 0xdeadbeefu); buf_put_zeros(&sec, 12);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x)
        grid[(size_t)(n - 1u - x) * n + z] = s->land_value[z][x];
    buf_put_bytes(&sec, grid, cells);
    ok = sec.ok && sec.len <= UINT32_MAX && sec.len <= (SIZE_MAX - 1024) / 2;
    if (ok) {
        size_t cap = sec.len * 2 + 1024, comp_len = 0;
        comp = malloc(cap);
        ok = comp && sc3k_refpack_compress(sec.data, sec.len, comp, cap, &comp_len);
        if (ok) {
            buf_put_zeros(blob_out, 16); buf_put_u32(blob_out, (uint32_t)sec.len);
            buf_put_zeros(blob_out, 4); buf_put_bytes(blob_out, comp, comp_len);
            ok = blob_out->ok;
        }
    }
done:
    free(height); free(water); free(grid); free(comp); free(sec.data);
    return ok;
}

static bool save_city_internal(const char *path, const sc3k_city_state_t *s,
                               const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                               const sc3k_sim_ext_t *ext, const sc3k_assets_t *assets, bool include_tc3l)
{
    if (!path || !s || !meta || !info) return false;
    const sc3k_player_economy_t *p = &meta->players[0];
    if (!include_tc3l &&
        (meta->active_map_size < 64 || meta->active_map_size > 256 ||
         meta->active_map_size % 64 != 0 ||
         p->treasury_simoleons < (int64_t)INT32_MIN ||
         p->treasury_simoleons > (int64_t)INT32_MAX ||
         info->population < 0 || info->population > (int64_t)UINT32_MAX)) return false;
    unsigned n = meta->active_map_size;
    n = n < 64 ? 64 : n > 256 ? 256 : (n + 63) / 64 * 64;
    buffer_t raw = {.ok = true}, inf = {.ok = true}, out = {.ok = true}, txes = {.ok = true}, blob = {.ok = true};
    uint8_t *comp = NULL;
    size_t comp_len = 0;
    if (include_tc3l) {
    buf_put_u32(&raw, 0x4c334354u); buf_put_u32(&raw, 3); buf_put_u32(&raw, n);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->terrain_height[z], n);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->utility_mask[z], n);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->road_flags[z], n);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x)
        buf_put_u16(&raw, s->building_id[z][x]);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->zone_type[z], n);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->wealth_tier[z], n);
    for (unsigned z = 0; z < n; ++z) buf_put_bytes(&raw, s->land_value[z], n);
    for (unsigned z = 0; z < n; ++z) for (unsigned x = 0; x < n; ++x)
        buf_put_u16(&raw, s->built_month_stamp[z][x]);
    const uint8_t taxes[] = {p->taxes.res_low, p->taxes.res_med, p->taxes.res_high,
        p->taxes.com_svc_low, p->taxes.com_svc_high, p->taxes.com_off_med,
        p->taxes.com_off_high, p->taxes.ind_agri, p->taxes.ind_dirty,
        p->taxes.ind_mfg, p->taxes.ind_ht};
    buf_put_bytes(&raw, taxes, sizeof(taxes));
    buf_put_u8(&raw, (uint8_t)p->demand_res); buf_put_u8(&raw, (uint8_t)p->demand_com);
    buf_put_u8(&raw, (uint8_t)p->demand_ind); buf_put_u8(&raw, 0);
    buf_put_u64(&raw, (uint64_t)info->monthly_tax_income);
    buf_put_u64(&raw, (uint64_t)info->monthly_dept_expense);
    buf_put_u64(&raw, (uint64_t)info->monthly_non_tax_income);
    buf_put_u64(&raw, (uint64_t)info->monthly_other_expense);
    buf_put_u64(&raw, (uint64_t)info->initial_ytd_cashflow);
    buf_put_bytes(&raw, info->dept_funding, 6);
    for (unsigned i = 0; i < 6; ++i) buf_put_u32(&raw, info->dept_expense[i]);
    buf_put_u64(&raw, meta->global_seed);
    buf_put_u64(&raw, (uint64_t)p->treasury_simoleons);
    buf_put_u64(&raw, meta->current_tick);
    buf_put_u16(&raw, meta->current_month_index);
    }
    size_t mayor_len = strnlen(info->mayor_name, sizeof(info->mayor_name));
    size_t city_len = strnlen(info->city_name, sizeof(info->city_name));
    buf_put_zeros(&inf, 16); buf_put_u32(&inf, (uint32_t)info->population);
    buf_put_u32(&inf, (uint32_t)p->treasury_simoleons); buf_put_u32(&inf, 0);
    buf_put_u32(&inf, info->day_of_year >= 1 && info->day_of_year <= 365 ? info->day_of_year : 1);
    buf_put_u32(&inf, info->year); buf_put_u32(&inf, (uint32_t)mayor_len);
    buf_put_bytes(&inf, info->mayor_name, mayor_len); buf_put_u32(&inf, (uint32_t)city_len);
    buf_put_bytes(&inf, info->city_name, city_len);
    /* Imported budget baseline (monthly_dept_expense, dept_funding, dept_expense) is already persisted in TC3L v3 above. */
    if (ext) {
        buf_put_u32(&txes, 0x53455854u); buf_put_u32(&txes, 7);
        buf_put_u32(&txes, ext->rng_state); buf_put_u32(&txes, ext->tick_count);
        buf_put_u16(&txes, ext->last_month); buf_put_u8(&txes, ext->auto_disasters);
        buf_put_u32(&txes, ext->ordinances_mask); buf_put_bytes(&txes, ext->dept_funding, 6);
        buf_put_u32(&txes, ext->rewards_unlocked_mask); buf_put_u32(&txes, ext->city_start_year);
        buf_put_u8(&txes, ext->eq); buf_put_u8(&txes, ext->le); buf_put_u8(&txes, (uint8_t)ext->aura);
        for (unsigned i = 0; i < 4; ++i) {
            const sc3k_loan_t *loan = &ext->loans[i];
            buf_put_u8(&txes, loan->active); buf_put_u32(&txes, (uint32_t)loan->principal);
            buf_put_u32(&txes, (uint32_t)loan->remaining); buf_put_u32(&txes, (uint32_t)loan->monthly_payment);
            buf_put_u16(&txes, loan->months_left);
        }
        for (unsigned i = 0; i < 3; ++i) {
            const sc3k_neighbor_deal_t *deal = &ext->deals[i];
            buf_put_u8(&txes, deal->resource); buf_put_u8(&txes, deal->mode);
            buf_put_u32(&txes, (uint32_t)deal->monthly_cost); buf_put_u32(&txes, (uint32_t)deal->capacity);
        }
        for (unsigned i = 0; i < 8; ++i) {
            const sc3k_dispatch_marker_t *dispatch = &ext->dispatches[i];
            buf_put_u8(&txes, dispatch->kind); buf_put_u16(&txes, dispatch->x);
            buf_put_u16(&txes, dispatch->y); buf_put_u8(&txes, dispatch->active);
        }
        uint8_t last_month_done = ext->last_month_done ? 1u : 0u;
        buf_put_u8(&txes, last_month_done);
        buf_put_u16(&txes, ext->quake_shake_ticks);
        for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
            const sc3k_disaster_node_t *d = &ext->disasters[i];
            buf_put_u8(&txes, d->kind); buf_put_u16(&txes, d->x); buf_put_u16(&txes, d->y);
            buf_put_f32(&txes, d->fx); buf_put_f32(&txes, d->fy);
            buf_put_f32(&txes, d->vx); buf_put_f32(&txes, d->vy);
            buf_put_u16(&txes, d->ttl); buf_put_u8(&txes, d->intensity); buf_put_u8(&txes, d->active);
        }
        buf_put_u32(&txes, ext->power_capacity); buf_put_u32(&txes, ext->power_demand);
        buf_put_u8(&txes, ext->power_aging_plants); buf_put_u8(&txes, ext->power_brownout);
        buf_put_u32(&txes, ext->water_capacity); buf_put_u32(&txes, ext->water_demand);
        buf_put_u8(&txes, ext->salt_pumps); buf_put_u8(&txes, ext->fresh_pumps);
        buf_put_u32(&txes, ext->garbage_tons); buf_put_u32(&txes, ext->landfill_cap);
        buf_put_u32(&txes, ext->incinerator_cap); buf_put_u8(&txes, ext->garbage_overflow);
        buf_put_u8(&txes, ext->seaport_count); buf_put_u8(&txes, ext->airport_count);
        buf_put_u64(&txes, (uint64_t)ext->last_ord_net);
        buf_put_u64(&txes, (uint64_t)ext->last_loan_cost);
        buf_put_u64(&txes, (uint64_t)ext->last_deal_net);
        buf_put_u16(&txes, (uint16_t)ext->history_count);
        buf_put_u16(&txes, (uint16_t)ext->history_head);
        for (unsigned i = 0; i < SC3K_HISTORY_MONTHS; ++i) {
            const sc3k_history_point_t *h = &ext->history[i];
            buf_put_u64(&txes, (uint64_t)h->pop); buf_put_u64(&txes, (uint64_t)h->treasury);
            buf_put_u64(&txes, (uint64_t)h->cashflow);
            buf_put_u8(&txes, (uint8_t)h->demand_r); buf_put_u8(&txes, (uint8_t)h->demand_c);
            buf_put_u8(&txes, (uint8_t)h->demand_i);
            buf_put_u8(&txes, h->pollution); buf_put_u8(&txes, h->crime);
            buf_put_u8(&txes, h->land_value); buf_put_u8(&txes, h->traffic);
            buf_put_u8(&txes, h->power_pct); buf_put_u8(&txes, h->water_pct);
            buf_put_u8(&txes, h->eq); buf_put_u8(&txes, h->le);
            buf_put_u8(&txes, (uint8_t)h->aura); buf_put_u32(&txes, h->garbage_tons);
        }
        const sc3k_scenario_goal_t *scenario = &ext->scenario;
        buf_put_u8(&txes, scenario->active); buf_put_u8(&txes, scenario->status);
        buf_put_bytes(&txes, scenario->title, 48); buf_put_bytes(&txes, scenario->objective, 96);
        buf_put_u16(&txes, scenario->start_month); buf_put_u16(&txes, scenario->time_limit_months);
        buf_put_u64(&txes, (uint64_t)scenario->target_pop); buf_put_u64(&txes, (uint64_t)scenario->target_treasury);
        buf_put_u8(&txes, scenario->max_avg_pollution); buf_put_u8(&txes, scenario->max_avg_crime);
        buf_put_u8(&txes, scenario->require_no_fires);
        const sc3k_petition_t *petition = &ext->petition;
        buf_put_u8(&txes, petition->active); buf_put_u8(&txes, petition->kind);
        buf_put_bytes(&txes, petition->petitioner, 32); buf_put_bytes(&txes, petition->title, 48);
        buf_put_bytes(&txes, petition->message, 112); buf_put_bytes(&txes, petition->approve_label, 24);
        buf_put_bytes(&txes, petition->deny_label, 24);
        buf_put_u32(&txes, (uint32_t)petition->aura_approve); buf_put_u32(&txes, (uint32_t)petition->aura_deny);
        buf_put_u32(&txes, (uint32_t)petition->cost_approve);
        buf_put_u8(&txes, ext->tutorial_active); buf_put_u8(&txes, ext->tutorial_mask);
        buf_put_u16(&txes, ext->last_petition_month);
        buf_put_u8(&txes, ext->business_deals_mask & 31u);
        sc3k_custom_bld_ref_t collected_refs[SC3K_MAX_CUSTOM_BLDS];
        unsigned ref_count = 0;
        for (unsigned z = 0; z < n && ref_count < SC3K_MAX_CUSTOM_BLDS; ++z)
        for (unsigned x = 0; x < n && ref_count < SC3K_MAX_CUSTOM_BLDS; ++x) {
            uint16_t occ = s->building_id[z][x];
            if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE)
                continue;
            unsigned i = 0;
            while (i < ref_count && collected_refs[i].occ_id != occ) ++i;
            if (i < ref_count) continue;
            sc3k_custom_bld_ref_t *ref = &collected_refs[ref_count];
            for (i = 0; i < ext->custom_bld_ref_count && i < SC3K_MAX_CUSTOM_BLDS; ++i) {
                if (ext->custom_bld_refs[i].occ_id == occ && ext->custom_bld_refs[i].filename[0]) {
                    *ref = ext->custom_bld_refs[i];
                    break;
                }
            }
            if (i < ext->custom_bld_ref_count && i < SC3K_MAX_CUSTOM_BLDS) ++ref_count;
            else if (assets && sc3k_assets_custom_bld_filename(assets, occ, ref->filename, sizeof ref->filename)) {
                ref->occ_id = occ;
                ++ref_count;
            }
        }
        buf_put_u8(&txes, (uint8_t)ref_count);
        for (unsigned i = 0; i < ref_count; ++i) {
            const sc3k_custom_bld_ref_t *ref = &collected_refs[i];
            size_t len = strnlen(ref->filename, 47);
            buf_put_u16(&txes, ref->occ_id); buf_put_u8(&txes, (uint8_t)len);
            buf_put_bytes(&txes, ref->filename, len);
        }
        unsigned historical_count = ext->historical_count;
        if (historical_count > SC3K_MAX_HISTORICAL) historical_count = SC3K_MAX_HISTORICAL;
        buf_put_u8(&txes, (uint8_t)historical_count);
        for (unsigned i = 0; i < historical_count; ++i) {
            buf_put_u16(&txes, ext->historical_x[i]); buf_put_u16(&txes, ext->historical_y[i]);
        }
        unsigned signpost_count = 0;
        for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i) signpost_count += ext->signposts[i].active;
        buf_put_u8(&txes, (uint8_t)signpost_count);
        for (unsigned i = 0; i < SC3K_MAX_SIGNPOSTS; ++i) {
            const sc3k_signpost_t *sign = &ext->signposts[i];
            if (!sign->active) continue;
            size_t len = strnlen(sign->text, 31);
            buf_put_u16(&txes, sign->x); buf_put_u16(&txes, sign->y);
            buf_put_u8(&txes, (uint8_t)len); buf_put_bytes(&txes, sign->text, len);
        }
    }
    size_t header_len = 64 + (include_tc3l ? 20 : 0) + (ext ? 20 : 0);
    bool ok = raw.ok && inf.ok && txes.ok && raw.len <= UINT32_MAX &&
              raw.len <= (SIZE_MAX - 1024) / 2 && build_retail_blob(s, meta, info, n, !include_tc3l, assets, &blob);
    if (ok && include_tc3l) {
        size_t cap = raw.len * 2 + 1024;
        comp = malloc(cap);
        ok = comp && sc3k_refpack_compress(raw.data, raw.len, comp, cap, &comp_len);
    }
    size_t offset = header_len;
    size_t lengths[] = {inf.len, blob.len, include_tc3l ? comp_len : 0, ext ? txes.len : 0};
    if (include_tc3l) {
        if (lengths[2] > UINT32_MAX - 4u) ok = false;
        else lengths[2] += 4;
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (lengths[i] > UINT32_MAX - offset) { ok = false; break; }
        offset += lengths[i];
    }
    if (ok) {
        buf_put_u32(&out, 0x80c381d7u);
        buf_put_u32(&out, 0x62f42635u); buf_put_u32(&out, 0); buf_put_u32(&out, 0xe2f42628u);
        buf_put_u32(&out, (uint32_t)header_len); buf_put_u32(&out, (uint32_t)inf.len);
        buf_put_u32(&out, 0x035f62a4u); buf_put_u32(&out, 1); buf_put_u32(&out, 0x035f62a4u);
        buf_put_u32(&out, (uint32_t)(header_len + inf.len)); buf_put_u32(&out, (uint32_t)blob.len);
        if (include_tc3l) {
            buf_put_u32(&out, 0x4c334354u); buf_put_u32(&out, 1); buf_put_u32(&out, 0x035f62a4u);
            buf_put_u32(&out, (uint32_t)(header_len + inf.len + blob.len));
            buf_put_u32(&out, (uint32_t)lengths[2]);
        }
        if (ext) {
            buf_put_u32(&out, 0x53455854u); buf_put_u32(&out, 1); buf_put_u32(&out, 0x035f62a4u);
            buf_put_u32(&out, (uint32_t)(header_len + inf.len + blob.len + lengths[2]));
            buf_put_u32(&out, (uint32_t)txes.len);
        }
        buf_put_zeros(&out, 20); buf_put_bytes(&out, inf.data, inf.len);
        buf_put_bytes(&out, blob.data, blob.len);
        if (include_tc3l) { buf_put_u32(&out, (uint32_t)raw.len); buf_put_bytes(&out, comp, comp_len); }
        buf_put_bytes(&out, txes.data, txes.len);
        ok = out.ok && atomic_write(path, out.data, out.len);
    }
    free(comp); free(raw.data); free(inf.data); free(out.data); free(txes.data); free(blob.data);
    return ok;
}

bool sc3k_save_sc3_city_ext_assets(const char *path, const sc3k_city_state_t *state,
                                   const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                   const sc3k_sim_ext_t *ext, const sc3k_assets_t *assets)
{ return save_city_internal(path, state, meta, info, ext, assets, true); }

bool sc3k_save_sc3_city_ext(const char *path, const sc3k_city_state_t *state,
                            const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                            const sc3k_sim_ext_t *ext)
{ return sc3k_save_sc3_city_ext_assets(path, state, meta, info, ext, NULL); }

bool sc3k_save_sc3_city_retail_compat_assets(const char *path, const sc3k_city_state_t *state,
                                             const sc3k_world_meta_t *meta, const sc3k_city_info_t *info,
                                             const sc3k_assets_t *assets)
{ return save_city_internal(path, state, meta, info, NULL, assets, false); }

bool sc3k_save_sc3_city_retail_compat(const char *path, const sc3k_city_state_t *state,
                                      const sc3k_world_meta_t *meta, const sc3k_city_info_t *info)
{ return sc3k_save_sc3_city_retail_compat_assets(path, state, meta, info, NULL); }

/* No-extension wrapper; callers owning sc3k_sim_ext_t must call sc3k_save_sc3_city_ext(). */
bool sc3k_save_sc3_city(const char *path, const sc3k_city_state_t *state,
                        const sc3k_world_meta_t *meta, const sc3k_city_info_t *info)
{ return sc3k_save_sc3_city_ext(path, state, meta, info, NULL); }

/* Stable coordinate hash, independent of the simulation's random stream. */
static uint32_t city_hash(uint32_t seed, unsigned x, unsigned z)
{
    uint32_t v = seed ^ (x * 0x9e3779b9u) ^ (z * 0x85ebca6bu);
    v ^= v >> 16; v *= 0x7feb352du;
    v ^= v >> 15; v *= 0x846ca68bu;
    return v ^ (v >> 16);
}

static float city_noise(uint32_t seed, unsigned x, unsigned z, unsigned scale)
{
    unsigned gx = x / scale, gz = z / scale;
    float fx = (float)(x % scale) / (float)scale;
    float fz = (float)(z % scale) / (float)scale;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fz = fz * fz * (3.0f - 2.0f * fz);
    float a = (float)(city_hash(seed, gx, gz) & 65535u) / 65535.0f;
    float b = (float)(city_hash(seed, gx + 1, gz) & 65535u) / 65535.0f;
    float c = (float)(city_hash(seed, gx, gz + 1) & 65535u) / 65535.0f;
    float d = (float)(city_hash(seed, gx + 1, gz + 1) & 65535u) / 65535.0f;
    return (a + (b - a) * fx) * (1.0f - fz) + (c + (d - c) * fx) * fz;
}

bool sc3k_generate_new_city(sc3k_city_state_t *state, sc3k_world_meta_t *meta,
                            sc3k_city_info_t *info, const sc3k_new_city_config_t *cfg)
{
    if (!state || !meta || !cfg) return false;
    unsigned n = cfg->map_size;
    if (n != 64 && n != 128 && n != 192 && n != 256) n = 128;
    uint32_t seed = cfg->seed ? cfg->seed : 0x5c300001u;
    sc3k_sim_init(state, meta, seed, SC3K_RULESET_CLASSIC_3000);
    memset(state->cadastral_status, SC3K_CHUNK_DORMANT, sizeof(state->cadastral_status));
    memset(state->cadastral_owner, SC3K_OWNER_UNCLAIMED, sizeof(state->cadastral_owner));
    memset(state->chunk_dirty_bits, 0, sizeof(state->chunk_dirty_bits));
    for (unsigned z = 0; z < n; ++z) {
        memset(state->utility_mask[z], 0, n * sizeof(state->utility_mask[z][0]));
        memset(state->road_flags[z], 0, n * sizeof(state->road_flags[z][0]));
        memset(state->building_id[z], 0, n * sizeof(state->building_id[z][0]));
        memset(state->zone_type[z], 0, n * sizeof(state->zone_type[z][0]));
        memset(state->wealth_tier[z], 0, n * sizeof(state->wealth_tier[z][0]));
        memset(state->land_value[z], 0, n * sizeof(state->land_value[z][0]));
        for (unsigned x = 0; x < n; ++x) {
            state->built_month_stamp[z][x] = UINT16_MAX;
            float noise = (2.0f * city_noise(seed, x, z, 32) +
                           city_noise(seed ^ 0xa53a9b1du, x, z, 16)) / 3.0f;
            unsigned base = cfg->terrain_style == 0 ? 70u : 68u;
            unsigned amplitude = cfg->terrain_style == 1 ? 38u :
                                 cfg->terrain_style == 2 ? 88u : 8u;
            state->terrain_height[z][x] = (uint8_t)(base + (unsigned)(noise * (float)amplitude));
            float dx = ((float)x + 0.5f - (float)n / 2.0f) / ((float)n / 2.0f);
            float dz = ((float)z + 0.5f - (float)n / 2.0f) / ((float)n / 2.0f);
            float shoreline = city_noise(seed ^ 0x713u, x, z, 32) - 0.5f;
            bool water = false;
            if (cfg->water_style == SC3K_WATER_RIVER) {
                float center = (float)n * 0.5f + (float)n * 0.12f *
                    sinf((float)x * 6.2831853f / (float)n + (float)(seed % 628u) / 100.0f);
                water = fabsf((float)z - center) <= 3.0f + city_noise(seed ^ 0x42u, x, 0, 32);
            } else if (cfg->water_style == SC3K_WATER_COAST) {
                water = (float)z < (float)n * (0.20f + 0.08f * shoreline);
            } else if (cfg->water_style == SC3K_WATER_ISLAND) {
                water = dx * dx + dz * dz > 0.45f + 0.15f * shoreline;
            } else if (cfg->water_style == SC3K_WATER_LAKE) {
                water = dx * dx + dz * dz < 0.10f + 0.05f * shoreline;
            }
            uint32_t h = city_hash(seed ^ 0xc13fa9a9u, x, z);
            if (water) {
                state->terrain_height[z][x] = (uint8_t)(18u + h % 7u);
                state->utility_mask[z][x] |= SC3K_UTILITY_WATER_TILE;
            } else if (h % 100u < cfg->tree_density) {
                state->building_id[z][x] = (uint16_t)(0x0006u + (h / 100u) % 8u);
            }
        }
    }
    for (unsigned z = 0; z < n / SC3K_CHUNK_SIZE; ++z) {
        for (unsigned x = 0; x < n / SC3K_CHUNK_SIZE; ++x) {
            unsigned bit = z * SC3K_GRID_CHUNKS + x;
            state->cadastral_status[z][x] = SC3K_CHUNK_OWNED_ACTIVE;
            state->cadastral_owner[z][x] = 0;
            state->chunk_dirty_bits[bit / 64] |= UINT64_C(1) << (bit % 64);
        }
    }
    meta->active_map_size = (uint16_t)n;
    meta->players[0].active_flag = 1;
    meta->players[0].treasury_simoleons = cfg->difficulty == 0 ? 50000 :
                                          cfg->difficulty == 2 ? 10000 : 20000;
    meta->active_player_count = 1;
    meta->network_graph_dirty = 1;
    if (info) {
        memset(info, 0, sizeof(*info));
        snprintf(info->city_name, sizeof(info->city_name), "%.*s", (int)sizeof(cfg->city_name),
                 cfg->city_name[0] ? cfg->city_name : "New City");
        snprintf(info->mayor_name, sizeof(info->mayor_name), "%.*s", (int)sizeof(cfg->mayor_name),
                 cfg->mayor_name[0] ? cfg->mayor_name : "Mayor");
        info->year = cfg->start_year ? cfg->start_year : 2000;
        info->day_of_year = 1;
        info->valid = true;
        memset(info->dept_funding, 100, sizeof(info->dept_funding));
    }
    return true;
}

bool sc3k_default_save_dir(char *out, size_t cap)
{
    if (!out || !cap) return false;
    const char *base = getenv("XDG_DATA_HOME");
    int n;
    if (base && base[0] == '/')
        n = snprintf(out, cap, "%s/sc3k-open-port/saves", base);
    else if ((base = getenv("HOME")) && base[0])
        n = snprintf(out, cap, "%s/.local/share/sc3k-open-port/saves", base);
    else
        n = snprintf(out, cap, "/tmp/sc3k-saves");
    return n >= 0 && (size_t)n < cap;
}

static int city_entry_compare(const void *a, const void *b)
{
    const sc3k_city_entry_t *left = a, *right = b;
    int diff = (int)left->category - (int)right->category;
    if (diff) return diff;
    diff = strcasecmp(left->name, right->name);
    return diff ? diff : strcmp(left->path, right->path);
}

static bool city_catalog_dir(sc3k_city_catalog_t *cat, const char *base,
                             const char *subdir, const char *ext, uint8_t category)
{
    if (!base || !base[0]) return true;
    char dir[1024];
    int len = snprintf(dir, sizeof(dir), "%s%s", base, subdir);
    if (len < 0 || (size_t)len >= sizeof(dir)) return true;
    DIR *dp = opendir(dir);
    if (!dp) return true;
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(dp)) != NULL) {
        const char *dot = strrchr(entry->d_name, '.');
        if (!dot || dot == entry->d_name || strcasecmp(dot, ext)) continue;
        char path[1024];
        len = snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if (len < 0 || (size_t)len >= sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (cat->count == cat->capacity) {
            size_t capacity = cat->capacity ? cat->capacity * 2 : 32;
            if (capacity < cat->capacity || capacity > SIZE_MAX / sizeof(*cat->entries)) { ok = false; break; }
            void *p = realloc(cat->entries, capacity * sizeof(*cat->entries));
            if (!p) { ok = false; break; }
            cat->entries = p;
            cat->capacity = capacity;
        }
        sc3k_city_entry_t *dst = &cat->entries[cat->count++];
        size_t name_len = (size_t)(dot - entry->d_name);
        if (name_len >= sizeof(dst->name)) name_len = sizeof(dst->name) - 1;
        memcpy(dst->name, entry->d_name, name_len);
        dst->name[name_len] = '\0';
        memcpy(dst->path, path, (size_t)len + 1);
        dst->category = category;
    }
    closedir(dp);
    return ok;
}

bool sc3k_catalog_scan(const char *data_dir, const char *save_dir, sc3k_city_catalog_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!city_catalog_dir(out, save_dir, "", ".sc3", SC3K_CAT_SAVES) ||
        !city_catalog_dir(out, data_dir, "/Cities", ".sc3", SC3K_CAT_CITIES) ||
        !city_catalog_dir(out, data_dir, "/Cities/StarterTowns", ".st3", SC3K_CAT_STARTER) ||
        !city_catalog_dir(out, data_dir, "/Cities/Scenarios", ".snr", SC3K_CAT_SCENARIOS) ||
        !city_catalog_dir(out, data_dir, "/Cities/Terrains", ".sct", SC3K_CAT_TERRAINS)) {
        sc3k_catalog_free(out);
        return false;
    }
    if (out->count > 1) qsort(out->entries, out->count, sizeof(*out->entries), city_entry_compare);
    return true;
}

void sc3k_catalog_free(sc3k_city_catalog_t *cat)
{
    if (!cat) return;
    free(cat->entries);
    memset(cat, 0, sizeof(*cat));
}
