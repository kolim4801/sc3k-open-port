#include "sc3k_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int x0, y0, x1, y1; } rect_t;
typedef struct {
    const sc3k_sprite_t *sprite;
    int x, y, left, right, depth;
    size_t order;
} slice_t;
typedef struct {
    slice_t *data, *tmp;
    uint32_t *counts;
    size_t count, capacity, tmp_cap, counts_cap;
} slice_buf_t;
typedef struct {
    uint8_t cx, cz, zoom, rot;
    uint16_t map_size;
    uint32_t dirty_epoch;
    int off_x, off_y, width, height;
    uint32_t *pixels;
    int min_y, max_y;
    uint16_t *row_x0, *row_x1;
    float ref_h;
    uint64_t used;
} mega_chunk_t;
typedef struct { mega_chunk_t chunks[64]; uint64_t clock; } chunk_bank_t;
struct sc3k_render_ctx {
    sc3k_assets_t *assets;
    uint32_t *framebuffer;
    int fb_width, fb_height;
    const uint32_t *land_palette;
    slice_buf_t slice_bufs[2];
    chunk_bank_t banks[2];
    uint32_t invalidate_epoch;
    uint64_t last_dirty_bits[4];
    uint64_t last_seed;
    uint64_t last_tick;
    bool water_valid;
    uint64_t chunk_terrain_hash[SC3K_GRID_CHUNKS * SC3K_GRID_CHUNKS];
    bool terrain_hashes_valid;
    float water_level;
    float min_land;
    bool has_water;
    int map_size;
    pthread_t split_thread;
    pthread_mutex_t split_mu;
    pthread_cond_t split_cv;
    bool split_sync_init, split_started, split_stop, split_has_job, split_done, split_ok;
    const sc3k_city_state_t *split_city;
    const sc3k_ui_state_t *split_ui;
    rect_t split_clip;
    int split_n;
};
typedef struct {
    sc3k_render_ctx_t *ctx;
    const sc3k_city_state_t *city;
    uint32_t *dst;
    int width, height, n, view, zoom, rot, hw, hh;
    rect_t clip;
    float center_x, center_y, cam_rx, cam_rz, ref_h, step;
} scene_t;

static pthread_once_t grain_once = PTHREAD_ONCE_INIT;
static uint8_t grass_lut[64][64], water_lut[64][64];

static void init_grain_luts(void)
{
    for (unsigned y = 0; y < 64; ++y) {
        for (unsigned x = 0; x < 64; ++x) {
            uint32_t grass = (x * 73u) ^ (y * 151u);
            uint32_t water = ((x >> 2) * 53u) ^ (y * 211u);
            grass_lut[y][x] = (uint8_t)(((grass * 2654435761u) >> 28) & 15u);
            water_lut[y][x] = (uint8_t)(((water * 2654435761u) >> 29) & 7u);
        }
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void rotate_point(float x, float z, int rot, int n, float *rx, float *rz)
{
    float m = (float)(n - 1);
    switch (rot) {
    case 1: *rx = m - z; *rz = x; break;
    case 2: *rx = m - x; *rz = m - z; break;
    case 3: *rx = z; *rz = m - x; break;
    default: *rx = x; *rz = z; break;
    }
}
static void unrotate(int x, int z, int rot, int n, int *wx, int *wz)
{
    switch (rot) {
    case 1: *wx = z; *wz = n - 1 - x; break;
    case 2: *wx = n - 1 - x; *wz = n - 1 - z; break;
    case 3: *wx = n - 1 - z; *wz = x; break;
    default: *wx = x; *wz = z; break;
    }
}
static void rotate_int(int x, int z, int rot, int n, int *rx, int *rz)
{
    unrotate(x, z, (4 - rot) % 4, n, rx, rz);
}

static float detect_water(const sc3k_city_state_t *city, int n, bool *has_water, float *min_land_out)
{
    int shore = 255, wet = 0, min_land = 255;
    bool found_water = false, found_land = false;
    for (int z = 0; z < n; ++z) for (int x = 0; x < n; ++x) {
        int h = city->terrain_height[z][x];
        if (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) {
            found_water = true;
            if (h > wet) wet = h;
        } else if (h < shore) {
            unsigned neighbors = 0;
            if (x) neighbors |= city->utility_mask[z][x - 1];
            if (z) neighbors |= city->utility_mask[z - 1][x];
            if (x + 1 < n) neighbors |= city->utility_mask[z][x + 1];
            if (z + 1 < n) neighbors |= city->utility_mask[z + 1][x];
            if (neighbors & SC3K_UTILITY_WATER_TILE) shore = h;
        }
        if (!(city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE)) {
            if (!found_land || h < min_land) {
                min_land = h;
                found_land = true;
            }
        }
    }
    if (has_water) *has_water = found_water;
    if (min_land_out) *min_land_out = found_land ? (float)min_land : 70.0f;
    return shore < 255 ? (float)shore : wet + 1.0f;
}

static uint64_t hash_chunk_terrain_water(const sc3k_city_state_t *city, int cx, int cz, int n)
{
    int x0 = cx * SC3K_CHUNK_SIZE, z0 = cz * SC3K_CHUNK_SIZE;
    int x1 = x0 + SC3K_CHUNK_SIZE < n ? x0 + SC3K_CHUNK_SIZE : n;
    int z1 = z0 + SC3K_CHUNK_SIZE < n ? z0 + SC3K_CHUNK_SIZE : n;
    uint64_t h = UINT64_C(14695981039346656037);
    for (int z = z0; z < z1; ++z) {
        for (int x = x0; x < x1; ++x) {
            uint64_t v = (uint64_t)city->terrain_height[z][x] |
                         ((uint64_t)((city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) != 0) << 8);
            h ^= v;
            h *= UINT64_C(1099511628211);
        }
    }
    return h;
}

static void refresh_terrain_hashes(sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city, int n)
{
    int chunks = (n + SC3K_CHUNK_SIZE - 1) / SC3K_CHUNK_SIZE;
    if (chunks > SC3K_GRID_CHUNKS) chunks = SC3K_GRID_CHUNKS;
    for (int cz = 0; cz < chunks; ++cz)
        for (int cx = 0; cx < chunks; ++cx)
            ctx->chunk_terrain_hash[cz * SC3K_GRID_CHUNKS + cx] =
                hash_chunk_terrain_water(city, cx, cz, n);
    ctx->terrain_hashes_valid = true;
}

static float height_at_city(const sc3k_city_state_t *city, int rot, int n, bool has_water,
                            float water_level, int rx, int rz)
{
    int x, z;
    unrotate(clampi(rx, 0, n - 1), clampi(rz, 0, n - 1), rot, n, &x, &z);
    if (has_water && (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE)) return water_level;
    return city->terrain_height[z][x];
}
static float vertex_height_at(const sc3k_city_state_t *city, int rot, int n, bool has_water,
                              float water_level, int x, int z)
{
    // Land and water must share shoreline vertices to avoid gaps.
    if (has_water) {
        for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
            int wx, wz;
            unrotate(x + dx, z + dz, rot, n, &wx, &wz);
            if (wx >= 0 && wz >= 0 && wx < n && wz < n &&
                (city->utility_mask[wz][wx] & SC3K_UTILITY_WATER_TILE))
                return water_level;
        }
    }
    return (height_at_city(city, rot, n, has_water, water_level, x, z) +
            height_at_city(city, rot, n, has_water, water_level, x - 1, z) +
            height_at_city(city, rot, n, has_water, water_level, x, z - 1) +
            height_at_city(city, rot, n, has_water, water_level, x - 1, z - 1)) * 0.25f;
}
static float vertex_height(const scene_t *s, int x, int z)
{
    return vertex_height_at(s->city, s->rot, s->n, s->ctx->has_water, s->ctx->water_level, x, z);
}
static void project(const scene_t *s, float x, float z, float h, float *sx, float *sy)
{
    *sx = s->center_x + ((z - s->cam_rz) - (x - s->cam_rx)) * s->hw;
    *sy = s->center_y + ((x - s->cam_rx) + (z - s->cam_rz)) * s->hh - (h - s->ref_h) * s->step;
}
typedef struct { float x, y; } point_t;
static float edge_cross(point_t a, point_t b, point_t p)
{
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}
static bool point_in_tri(point_t pt, point_t a, point_t b, point_t c)
{
    float e0 = edge_cross(a, b, pt), e1 = edge_cross(b, c, pt), e2 = edge_cross(c, a, pt);
    return fabsf(edge_cross(a, b, c)) > 1e-3f &&
           ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0));
}
static void fill_triangle_fast(const scene_t *s, point_t a, point_t b, point_t c, uint32_t color)
{
    float min_x = fminf(a.x, fminf(b.x, c.x)), max_x = fmaxf(a.x, fmaxf(b.x, c.x));
    float min_y = fminf(a.y, fminf(b.y, c.y)), max_y = fmaxf(a.y, fmaxf(b.y, c.y));
    if (max_x <= s->clip.x0 || min_x >= s->clip.x1 ||
        max_y <= s->clip.y0 || min_y >= s->clip.y1) return;
    if (a.y > b.y) { point_t t = a; a = b; b = t; }
    if (b.y > c.y) { point_t t = b; b = c; c = t; }
    if (a.y > b.y) { point_t t = a; a = b; b = t; }
    int y0 = (int)lrintf(a.y), y1 = (int)lrintf(b.y), y2 = (int)lrintf(c.y);
    if (y0 == y2) return;
    float long_step = (c.x - a.x) / (float)(y2 - y0);
    int start = clampi(y0, s->clip.y0, s->clip.y1);
    int end = clampi(y2, s->clip.y0, s->clip.y1);
    float long_x = a.x + (start - y0) * long_step;
    float upper_step = y1 > y0 ? (b.x - a.x) / (float)(y1 - y0) : 0.0f;
    float lower_step = y2 > y1 ? (c.x - b.x) / (float)(y2 - y1) : 0.0f;
    float short_x = start < y1 ? a.x + (start - y0) * upper_step
                               : b.x + (start - y1) * lower_step;
    for (int y = start; y < end; ++y) {
        if (y == y1) short_x = b.x;
        int xl = clampi((int)lrintf(fminf(long_x, short_x)), s->clip.x0, s->clip.x1);
        int xr = clampi((int)lrintf(fmaxf(long_x, short_x)), s->clip.x0, s->clip.x1);
        uint32_t *dst_row = s->dst + (size_t)y * (size_t)s->width;
        for (int x = xl; x < xr; ++x) dst_row[x] = color;
        long_x += long_step;
        short_x += y < y1 ? upper_step : lower_step;
    }
}
static void fill_triangle_lut(const scene_t *s, point_t a, point_t b, point_t c,
                              const uint32_t *shade, const uint8_t lut[64][64],
                              unsigned sox, unsigned soy)
{
    float min_x = fminf(a.x, fminf(b.x, c.x)), max_x = fmaxf(a.x, fmaxf(b.x, c.x));
    float min_y = fminf(a.y, fminf(b.y, c.y)), max_y = fmaxf(a.y, fmaxf(b.y, c.y));
    if (max_x <= s->clip.x0 || min_x >= s->clip.x1 ||
        max_y <= s->clip.y0 || min_y >= s->clip.y1) return;
    if (a.y > b.y) { point_t t = a; a = b; b = t; }
    if (b.y > c.y) { point_t t = b; b = c; c = t; }
    if (a.y > b.y) { point_t t = a; a = b; b = t; }
    int y0 = (int)lrintf(a.y), y1 = (int)lrintf(b.y), y2 = (int)lrintf(c.y);
    if (y0 == y2) return;
    float long_step = (c.x - a.x) / (float)(y2 - y0);
    int start = clampi(y0, s->clip.y0, s->clip.y1);
    int end = clampi(y2, s->clip.y0, s->clip.y1);
    float long_x = a.x + (start - y0) * long_step;
    float upper_step = y1 > y0 ? (b.x - a.x) / (float)(y1 - y0) : 0.0f;
    float lower_step = y2 > y1 ? (c.x - b.x) / (float)(y2 - y1) : 0.0f;
    float short_x = start < y1 ? a.x + (start - y0) * upper_step
                               : b.x + (start - y1) * lower_step;
    for (int y = start; y < end; ++y) {
        if (y == y1) short_x = b.x;
        int xl = clampi((int)lrintf(fminf(long_x, short_x)), s->clip.x0, s->clip.x1);
        int xr = clampi((int)lrintf(fmaxf(long_x, short_x)), s->clip.x0, s->clip.x1);
        uint32_t *dst_row = s->dst + (size_t)y * (size_t)s->width;
        const uint8_t *lrow = lut[((unsigned)y - soy) & 63u];
        for (int x = xl; x < xr; ++x) dst_row[x] = shade[lrow[((unsigned)x - sox) & 63u]];
        long_x += long_step;
        short_x += y < y1 ? upper_step : lower_step;
    }
}
static uint32_t mix_rgb(uint32_t a, uint32_t b, unsigned t);
static void draw_diamond(const scene_t *s, const point_t p[4], uint32_t color);
static void draw_line(const scene_t *s, point_t a, point_t b, uint32_t color);

static void terrain(const scene_t *s, int rx, int rz)
{
    int x, z; unrotate(rx, rz, s->rot, s->n, &x, &z);
    float h[4] = {vertex_height(s, rx, rz), vertex_height(s, rx, rz + 1),
                  vertex_height(s, rx + 1, rz + 1), vertex_height(s, rx + 1, rz)};
    bool water = (s->city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) != 0;
    if (water) for (int i = 0; i < 4; ++i) h[i] = s->ctx->water_level;
    point_t p[4];
    project(s, rx, rz, h[0], &p[0].x, &p[0].y);
    project(s, rx, rz + 1, h[1], &p[1].x, &p[1].y);
    project(s, rx + 1, rz + 1, h[2], &p[2].x, &p[2].y);
    project(s, rx + 1, rz, h[3], &p[3].x, &p[3].y);
    float min_x = fminf(fminf(p[0].x, p[1].x), fminf(p[2].x, p[3].x));
    float max_x = fmaxf(fmaxf(p[0].x, p[1].x), fmaxf(p[2].x, p[3].x));
    float min_y = fminf(fminf(p[0].y, p[1].y), fminf(p[2].y, p[3].y));
    float max_y = fmaxf(fmaxf(p[0].y, p[1].y), fmaxf(p[2].y, p[3].y));
    if (max_x <= s->clip.x0 || min_x >= s->clip.x1 ||
        max_y <= s->clip.y0 || min_y >= s->clip.y1) return;
    float base_h = s->ctx->has_water ? s->ctx->water_level : s->ctx->min_land;
    float avg_h = (h[0] + h[1] + h[2] + h[3]) * 0.25f;
    float elev = avg_h - base_h;
    if (elev < 0.0f) elev = 0.0f;
    float steep = fabsf(h[0] - h[2]) + fabsf(h[1] - h[3]);
    float lit = (h[1] + h[2]) - (h[0] + h[3]);
    int row = clampi(242 - (int)(elev * 1.8f) - (int)(steep * 1.4f), 0, 252);
    int col = clampi(18 + (int)(lit * 1.5f), 2, 30);
    uint32_t color = s->ctx->land_palette ? s->ctx->land_palette[row * 32 + col] : 0xff46845cu;
    if (water) {
        int depth = clampi((int)h[0] - s->city->terrain_height[z][x], 0, 48);
        unsigned r = (unsigned)clampi(46 - (depth * 24) / 48, 18, 52);
        unsigned g = (unsigned)clampi(104 - (depth * 52) / 48, 42, 114);
        unsigned b = (unsigned)clampi(168 - (depth * 66) / 48, 92, 178);
        color = 0xff000000u | (b << 16) | (g << 8) | r;
    }
    uint32_t zone_edge = 0;
    if (!water && s->city->building_id[z][x] == 0 && s->city->road_flags[z][x] == 0) {
        uint8_t zt = s->city->zone_type[z][x];
        uint32_t tint = 0, edge = 0;
        if (zt == 1) { tint = 0xff44c42eu; edge = 0xd0247818u; }
        else if (zt == 2) { tint = 0xffe6742au; edge = 0xd0a04416u; }
        else if (zt == 3) { tint = 0xff24c0e8u; edge = 0xd0147c9cu; }
        if (edge) { color = mix_rgb(color, tint, zt == 1 ? 165u : 145u); zone_edge = edge; }
    }
    if (s->city->cadastral_status[z / 64][x / 64] == SC3K_CHUNK_DORMANT)
        color = 0xff000000u | (((color & 0x00fefefeu) >> 1) + ((color & 0x00fcfcfcu) >> 2));
    if (s->zoom >= 2 && !zone_edge) {
        uint32_t shade[16];
        int r0 = (int)(color & 255u), g0 = (int)((color >> 8) & 255u);
        int b0 = (int)((color >> 16) & 255u);
        int shades = water ? 8 : 16, center = water ? 3 : 7;
        for (int i = 0; i < shades; ++i) {
            int d = i - center;
            uint32_t r = (uint32_t)clampi(r0 + d, 0, 255);
            uint32_t g = (uint32_t)clampi(g0 + d + (!water && d > 0), 0, 255);
            uint32_t b = (uint32_t)clampi(b0 + (water ? d : d / 2), 0, 255);
            shade[i] = 0xff000000u | (b << 16) | (g << 8) | r;
        }
        unsigned sox = (unsigned)lrintf(p[0].x) + (((unsigned)x * 13u) & 63u);
        unsigned soy = (unsigned)lrintf(p[0].y) + (((unsigned)z * 29u) & 63u);
        const uint8_t (*lut)[64] = water ? water_lut : grass_lut;
        fill_triangle_lut(s, p[0], p[1], p[2], shade, lut, sox, soy);
        fill_triangle_lut(s, p[0], p[2], p[3], shade, lut, sox, soy);
    } else {
        fill_triangle_fast(s, p[0], p[1], p[2], color);
        fill_triangle_fast(s, p[0], p[2], p[3], color);
    }
    if (zone_edge && s->zoom >= 1) draw_diamond(s, p, zone_edge);
    else if (!water && s->zoom >= 2 && s->city->building_id[z][x] == 0 && s->city->road_flags[z][x] == 0) {
        draw_line(s, p[0], p[1], 0x2c142814u);
        draw_line(s, p[0], p[3], 0x2c142814u);
    }
}
static bool add_slice(const scene_t *s, slice_t slice)
{
    slice_buf_t *buf = &s->ctx->slice_bufs[s->view];
    if (buf->count == buf->capacity) {
        size_t cap = buf->capacity ? buf->capacity * 2 : 256;
        if (cap < buf->capacity || cap > SIZE_MAX / sizeof(*buf->data)) return false;
        slice_t *p = realloc(buf->data, cap * sizeof(*p));
        if (!p) return false;
        buf->data = p; buf->capacity = cap;
    }
    buf->data[buf->count++] = slice;
    return true;
}
static int slice_cmp(const void *a, const void *b)
{
    const slice_t *x = a, *y = b;
    if (x->depth != y->depth) return x->depth < y->depth ? -1 : 1;
    return (x->order > y->order) - (x->order < y->order);
}
static bool count_sort_slices(slice_buf_t *buf)
{
    if (buf->count > UINT32_MAX) return false;
    int min_d = buf->data[0].depth, max_d = min_d;
    for (size_t i = 1; i < buf->count; ++i) {
        int d = buf->data[i].depth;
        if (d < min_d) min_d = d;
        if (d > max_d) max_d = d;
    }
    int64_t depth_range = (int64_t)max_d - (int64_t)min_d + 1;
    if (depth_range > 8192) return false;
    if (buf->tmp_cap < buf->count) {
        slice_t *tmp = realloc(buf->tmp, buf->capacity * sizeof(*tmp));
        if (!tmp) return false;
        buf->tmp = tmp;
        buf->tmp_cap = buf->capacity;
    }
    size_t range = (size_t)depth_range;
    if (buf->counts_cap < range) {
        uint32_t *counts = realloc(buf->counts, range * sizeof(*counts));
        if (!counts) return false;
        buf->counts = counts;
        buf->counts_cap = range;
    }
    uint32_t *counts = buf->counts;
    memset(counts, 0, range * sizeof(*counts));
    for (size_t i = 0; i < buf->count; ++i)
        ++counts[buf->data[i].depth - min_d];
    uint32_t offset = 0;
    for (size_t i = 0; i < range; ++i) {
        uint32_t count = counts[i];
        counts[i] = offset;
        offset += count;
    }
    for (size_t i = 0; i < buf->count; ++i) {
        slice_t slice = buf->data[i];
        buf->tmp[counts[slice.depth - min_d]++] = slice;
    }
    slice_t *old = buf->data;
    buf->data = buf->tmp;
    buf->tmp = old;
    size_t old_cap = buf->capacity;
    buf->capacity = buf->tmp_cap;
    buf->tmp_cap = old_cap;
    return true;
}
static void resolve_road_display(const sc3k_city_state_t *city, int wx, int wz, int n,
                                 uint16_t *out_occ, unsigned *out_rot)
{
    unsigned m = 0;
    if (wz > 0 && city->road_flags[wz - 1][wx]) m |= 1u;
    if (wx + 1 < n && city->road_flags[wz][wx + 1]) m |= 2u;
    if (wz + 1 < n && city->road_flags[wz + 1][wx]) m |= 4u;
    if (wx > 0 && city->road_flags[wz][wx - 1]) m |= 8u;
    switch (m) {
    case 0: case 2: case 8: case 10: *out_occ = 0x001Du; *out_rot = 0; break;
    case 1: case 4: case 5: *out_occ = 0x001Du; *out_rot = 1; break;
    case 3: *out_occ = 0x2BC3u; *out_rot = 2; break;
    case 6: *out_occ = 0x2BC3u; *out_rot = 3; break;
    case 12: *out_occ = 0x2BC3u; *out_rot = 0; break;
    case 9: *out_occ = 0x2BC3u; *out_rot = 1; break;
    case 7: *out_occ = 0x0027u; *out_rot = 2; break;
    case 11: *out_occ = 0x0027u; *out_rot = 1; break;
    case 13: *out_occ = 0x0027u; *out_rot = 0; break;
    case 14: *out_occ = 0x0027u; *out_rot = 3; break;
    default: *out_occ = 0x002Bu; *out_rot = 0; break;
    }
}
static uint16_t resolve_fallback_occupant(const sc3k_city_state_t *city, int wx, int wz,
                                          uint16_t occ, unsigned *out_rot)
{
    switch (occ) {
    case 0x3001: return 0x00CFu;
    case 0x3002: return 0x00EBu;
    case 0x3003: return 0x00D2u;
    case 0x3004: return 0x00D3u;
    case 0x3005: return 0x00D1u;
    case 0x3006: return 0x00D4u;
    default: break;
    }
    if (occ >= 0x0010u && occ <= 0x0013u) {
        uint32_t h = ((uint32_t)wx * 73856093u) ^ ((uint32_t)wz * 19349663u) ^
                     ((uint32_t)occ * 83492791u);
        *out_rot = (h >> 8) & 3u;
        uint8_t zt = city->zone_type[wz][wx];
        static const uint16_t r1[] = {0x0070u,0x0071u,0x0072u,0x0073u,0x0074u,0x0075u,0x0079u,0x0BC4u,0x0BC5u,0x0BD1u};
        static const uint16_t r2[] = {0x0076u,0x0077u,0x007Bu,0x0BC6u,0x0073u,0x0074u};
        static const uint16_t c[] = {0x007Cu,0x007Du,0x007Eu,0x007Fu,0x0082u,0x0083u,0x0FA3u,0x0FAEu};
        static const uint16_t i[] = {0x0084u,0x0085u,0x0086u,0x0087u,0x1389u,0x138Au,0x1398u,0x139Au};
        if (zt == 1) {
            if (occ == 0x0010u) return r1[h % (sizeof(r1) / sizeof(r1[0]))];
            return r2[h % (sizeof(r2) / sizeof(r2[0]))];
        }
        if (zt == 2) return c[h % (sizeof(c) / sizeof(c[0]))];
        if (zt == 3) return i[h % (sizeof(i) / sizeof(i[0]))];
        return 0x0073u;
    }
    return 0;
}
static void draw_slice(const scene_t *s, const slice_t *v)
{
    const sc3k_sprite_t *sp = v->sprite;
    int x0 = clampi(v->x + v->left, s->clip.x0, s->clip.x1);
    int x1 = clampi(v->x + v->right, s->clip.x0, s->clip.x1);
    int y0 = clampi(v->y, s->clip.y0, s->clip.y1);
    int y1 = clampi(v->y + sp->height, s->clip.y0, s->clip.y1);
    if (x0 >= x1) return;
    for (int y = y0; y < y1; ++y) {
        const uint32_t *src_row = sp->rgba + (size_t)(y - v->y) * sp->width;
        uint32_t *dst_row = s->dst + (size_t)y * (size_t)s->width;
        for (int x = x0; x < x1; ++x) {
            uint32_t pixel = src_row[x - v->x];
            if (pixel >> 24) dst_row[x] = pixel;
        }
    }
}
static bool render_region(scene_t *s, int x0, int z0, int x1, int z1)
{
    sc3k_render_ctx_t *ctx = s->ctx;
    slice_buf_t *buf = &s->ctx->slice_bufs[s->view];
    buf->count = 0;
    x0 = clampi(x0, 0, s->n); x1 = clampi(x1, 0, s->n);
    z0 = clampi(z0, 0, s->n); z1 = clampi(z1, 0, s->n);
    int extra = s->zoom >= 3 ? 12 : 0;
    int end_x = clampi(x1 + extra, 0, s->n), end_z = clampi(z1 + extra, 0, s->n);
    for (int rz = z0; rz < end_z; ++rz) for (int rx = x0; rx < end_x; ++rx) {
        int wx, wz; unrotate(rx, rz, s->rot, s->n, &wx, &wz);
        uint16_t occ = s->city->building_id[wz][wx];
        if (!occ) continue;
        unsigned tile_rot = (s->city->utility_mask[wz][wx] >> SC3K_UTILITY_ROT_SHIFT) & 3u;
        uint16_t draw_occ = occ; unsigned draw_rot = tile_rot;
        const sc3k_sprite_t *sp = NULL;
        if (occ == 0x001Du && (s->city->road_flags[wz][wx] & SC3K_ROAD_STREET) != 0) {
            uint16_t cand_occ; unsigned cand_rot;
            resolve_road_display(s->city, wx, wz, s->n, &cand_occ, &cand_rot);
            const sc3k_sprite_t *cand_sp = sc3k_assets_get_occupant_sprite(ctx->assets, cand_occ,
                (uint8_t)s->zoom, (uint8_t)((cand_rot + (unsigned)s->rot) & 3u));
            if (cand_sp && cand_sp->rgba) {
                draw_occ = cand_occ; draw_rot = cand_rot;
                sp = cand_sp;
            }
        }
        if (!sp) sp = sc3k_assets_get_occupant_sprite(ctx->assets, draw_occ,
            (uint8_t)s->zoom, (uint8_t)((draw_rot + (unsigned)s->rot) & 3u));
        if (!sp || !sp->rgba) {
            unsigned fb_rot = 0;
            uint16_t fb_occ = resolve_fallback_occupant(s->city, wx, wz, occ, &fb_rot);
            if (fb_occ) {
                const sc3k_sprite_t *fb_sp = sc3k_assets_get_occupant_sprite(ctx->assets, fb_occ,
                    (uint8_t)s->zoom, (uint8_t)((fb_rot + (unsigned)s->rot) & 3u));
                if (fb_sp && fb_sp->rgba) { draw_occ = fb_occ; sp = fb_sp; }
            }
        }
        if (!sp || !sp->rgba) continue;
        uint8_t tx, tz; sc3k_assets_get_occupant_footprint(ctx->assets, draw_occ, &tx, &tz);
        if (!tx) tx = 1;
        if (!tz) tz = 1;
        int ex, ez;
        rotate_int(clampi(wx + tx - 1, 0, s->n - 1), clampi(wz + tz - 1, 0, s->n - 1),
                   s->rot, s->n, &ex, &ez);
        int minx = rx < ex ? rx : ex, maxx = rx > ex ? rx : ex;
        int minz = rz < ez ? rz : ez, maxz = rz > ez ? rz : ez;
        float bx = s->center_x + ((minz - s->cam_rz) - (maxx + 1 - s->cam_rx)) * s->hw;
        float by = s->center_y + 0.5f * ((minx + maxx + 1 - 2 * s->cam_rx) +
                   (minz + maxz + 1 - 2 * s->cam_rz)) * s->hh -
                   (s->city->terrain_height[wz][wx] - s->ref_h) * s->step;
        int dx = (int)lrintf(bx) - sp->origin_x, dy = (int)lrintf(by) - sp->origin_y;
        if (dx >= s->clip.x1 || dx + sp->width <= s->clip.x0 ||
            dy >= s->clip.y1 || dy + sp->height <= s->clip.y0) continue;
        int umin = minz - maxx, umax = maxz - minx;
        for (int u = umin; u <= umax; ++u) {
            int left = (int)floorf(bx + ((float)(u - umin) + 0.5f) * s->hw) - dx;
            int right = (int)ceilf(bx + ((float)(u - umin) + 1.5f) * s->hw) - dx;
            if (u == umin) left = 0;
            if (u == umax) right = sp->width;
            left = clampi(left, 0, sp->width); right = clampi(right, 0, sp->width);
            if (left >= right) continue;
            int depth = 2 * maxz - u;
            if (2 * maxx + u < depth) depth = 2 * maxx + u;
            slice_t slice = {sp, dx, dy, left, right, depth, buf->count};
            if (!add_slice(s, slice)) return false;
        }
    }
    if (buf->count > 1 && !count_sort_slices(buf))
        qsort(buf->data, buf->count, sizeof(*buf->data), slice_cmp);
    size_t next = 0;
    for (int d = x0 + z0; d <= x1 + z1 - 2; ++d) {
        int lo = d - (z1 - 1); if (lo < x0) lo = x0;
        int hi = d - z0; if (hi >= x1) hi = x1 - 1;
        for (int x = lo; x <= hi; ++x) terrain(s, x, d - x);
        while (next < buf->count && buf->data[next].depth <= d)
            draw_slice(s, &buf->data[next++]);
    }
    while (next < buf->count) draw_slice(s, &buf->data[next++]);
    return true;
}
static uint32_t mix_rgb(uint32_t a, uint32_t b, unsigned t)
{
    uint32_t result = 0xff000000u;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned v = ((a >> shift) & 255) * (255 - t) + ((b >> shift) & 255) * t;
        result |= ((v + 127) / 255) << shift;
    }
    return result;
}

static void blend_pixel(const scene_t *s, int x, int y, uint32_t color)
{
    if (x < s->clip.x0 || x >= s->clip.x1 || y < s->clip.y0 || y >= s->clip.y1) return;
    uint32_t *p = &s->dst[(size_t)y * s->width + x];
    *p = mix_rgb(*p, color, color >> 24);
}

static void draw_line(const scene_t *s, point_t a, point_t b, uint32_t color)
{
    int x = (int)lrintf(a.x), y = (int)lrintf(a.y);
    int ex = (int)lrintf(b.x), ey = (int)lrintf(b.y);
    if ((x < s->clip.x0 && ex < s->clip.x0) || (x >= s->clip.x1 && ex >= s->clip.x1) ||
        (y < s->clip.y0 && ey < s->clip.y0) || (y >= s->clip.y1 && ey >= s->clip.y1)) return;
    int dx = abs(ex - x), dy = -abs(ey - y), err = dx + dy;
    int sx = x < ex ? 1 : -1, sy = y < ey ? 1 : -1;
    for (;;) {
        blend_pixel(s, x, y, color);
        if (x == ex && y == ey) break;
        int e = 2 * err;
        if (e >= dy) { err += dy; x += sx; }
        if (e <= dx) { err += dx; y += sy; }
    }
}

static void draw_diamond(const scene_t *s, const point_t p[4], uint32_t color)
{
    for (int i = 0; i < 4; ++i) draw_line(s, p[i], p[(i + 1) % 4], color);
}

// Each half of the projected quad spans one outer edge and the center diagonal.
static void fill_diamond_alpha(const scene_t *s, const point_t p[4], uint32_t color)
{
    int left = clampi((int)ceilf(p[3].x - 0.5f), s->clip.x0, s->clip.x1);
    int right = clampi((int)ceilf(p[1].x - 0.5f), s->clip.x0, s->clip.x1);
    for (int x = left; x < right; ++x) {
        float offset = x + 0.5f - p[0].x;
        float t = fabsf(offset) / s->hw, side = p[offset < 0 ? 3 : 1].y;
        float a = p[0].y + t * (side - p[0].y), b = p[2].y + t * (side - p[2].y);
        int top = clampi((int)ceilf(fminf(a, b) - 0.5f), s->clip.y0, s->clip.y1);
        int bottom = clampi((int)ceilf(fmaxf(a, b) - 0.5f), s->clip.y0, s->clip.y1);
        for (int y = top; y < bottom; ++y) blend_pixel(s, x, y, color);
    }
}

static void arrow(const scene_t *s, point_t a, point_t b, uint32_t color)
{
    float dx = b.x - a.x, dy = b.y - a.y, len = hypotf(dx, dy);
    if (len < 1) return;
    float scale = fminf(8, len * 0.45f) / len;
    dx *= scale;
    dy *= scale;
    draw_line(s, a, b, color);
    for (int k = -1; k <= 1; k += 2)
        draw_line(s, b, (point_t){b.x - dx + k * dy * 0.6f, b.y - dy - k * dx * 0.6f}, color);
}

static void road_marks(const scene_t *s, point_t c, unsigned flags)
{
    for (int i = 0; i < 2; ++i) {
        if (!(flags & (i ? SC3K_ROAD_ONEWAY_E : SC3K_ROAD_ONEWAY_N))) continue;
        int x, z;
        rotate_int(i + 1, i, s->rot, 3, &x, &z);
        float dx = (z - x) * s->hw * 0.45f, dy = (x + z - 2) * s->hh * 0.45f;
        arrow(s, (point_t){c.x - dx, c.y - dy}, (point_t){c.x + dx, c.y + dy}, 0xffffffffu);
    }
    if (!(flags & (SC3K_JUNC_NO_TRAFFIC_LT | SC3K_JUNC_PRIORITY_STOP))) return;
    int r = clampi(s->hh / 2, 2, 8);
    bool cross = (flags & SC3K_JUNC_NO_TRAFFIC_LT) != 0;
    for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) {
        int d = x * x + y * y;
        if (d <= r * r + r && d > r * r - r)
            blend_pixel(s, (int)lrintf(c.x) + x, (int)lrintf(c.y) + y, cross ? 0xff4040ffu : 0xff27bdffu);
    }
    if (cross) for (int k = -1; k <= 1; k += 2)
        draw_line(s, (point_t){c.x - r, c.y - k*r}, (point_t){c.x + r, c.y + k*r}, 0xff4040ffu);
}

static uint32_t owner_color(unsigned owner)
{
    static const uint32_t colors[8] = {0xffffad42u, 0xff5050ffu, 0xff63de56u, 0xff37deffu,
                                       0xffed63cdu, 0xff43a0ffu, 0xffe6eb42u, 0xffff8297u};
    return owner < 8 ? colors[owner] : 0xffffffffu;
}

static uint32_t mayor_color(const sc3k_ui_state_t *ui, unsigned owner)
{
    return owner < SC3K_MAX_PLAYERS && ui->mayor_colors[owner]
           ? ui->mayor_colors[owner] : owner_color(owner);
}

static point_t tile_center(const scene_t *s, int x, int z)
{
    int rx, rz;
    rotate_int(x, z, s->rot, s->n, &rx, &rz);
    float h = (s->city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE)
            ? s->ctx->water_level : s->city->terrain_height[z][x];
    point_t c;
    project(s, rx + 0.5f, rz + 0.5f, h, &c.x, &c.y);
    return c;
}

static void tile_diamond(const scene_t *s, int rx, int rz, bool water, point_t p[4])
{
    for (int i = 0; i < 4; ++i) {
        int vx = rx + (i >= 2), vz = rz + (i == 1 || i == 2);
        float h = water ? s->ctx->water_level : vertex_height(s, vx, vz);
        project(s, vx, vz, h, &p[i].x, &p[i].y);
    }
}

static void render_transit(const scene_t *s, const sc3k_ui_state_t *ui)
{
    for (int i = 0; i < SC3K_MAX_TRANSIT_LINES; ++i) {
        const sc3k_transit_line_t *line = &ui->world_meta->transit_lines[i];
        int count = clampi(line->stop_count, 0, SC3K_MAX_LINE_STOPS);
        if (count < 2) continue;
        uint32_t color = line->line_color_rgba ? line->line_color_rgba : mayor_color(ui, line->owner_player);
        point_t previous = {0};
        bool have_previous = false;
        for (int stop = 0; stop < count; ++stop) {
            int x = line->stop_x[stop], z = line->stop_y[stop];
            if (x >= s->n || z >= s->n) {
                have_previous = false;
                continue;
            }
            point_t center = tile_center(s, x, z);
            if (have_previous) draw_line(s, previous, center, color);
            previous = center;
            have_previous = true;
            int sx = (int)lrintf(center.x), sy = (int)lrintf(center.y);
            for (int dy = -2; dy <= 2; ++dy)
                for (int dx = -2; dx <= 2; ++dx)
                    blend_pixel(s, sx + dx, sy + dy, color);
        }
    }
}

static void render_remote_cursors(const scene_t *s, const sc3k_ui_state_t *ui, int view, rect_t bounds)
{
    for (unsigned player = 0; player < SC3K_MAX_PLAYERS; ++player) {
        if (!ui->remote_cursor_active[player] || player == ui->viewports[view].active_player) continue;
        const sc3k_remote_cursor_t *cursor = &ui->remote_cursors[player];
        int x = cursor->cursor_tile_x, z = cursor->cursor_tile_y;
        if (x >= s->n || z >= s->n) continue;
        int rx, rz;
        rotate_int(x, z, s->rot, s->n, &rx, &rz);
        uint32_t color = mayor_color(ui, player);
        point_t diamond[4];
        if (cursor->is_dragging_preview) {
            int end_x, end_z;
            rotate_int(cursor->preview_end_x, cursor->preview_end_y, s->rot, s->n, &end_x, &end_z);
            int x0 = clampi(rx < end_x ? rx : end_x, bounds.x0, bounds.x1);
            int x1 = clampi((rx > end_x ? rx : end_x) + 1, bounds.x0, bounds.x1);
            int z0 = clampi(rz < end_z ? rz : end_z, bounds.y0, bounds.y1);
            int z1 = clampi((rz > end_z ? rz : end_z) + 1, bounds.y0, bounds.y1);
            uint32_t preview = (color & 0x00ffffffu) | 0x66000000u;
            for (int pz = z0; pz < z1; ++pz) for (int px = x0; px < x1; ++px) {
                int wx, wz;
                unrotate(px, pz, s->rot, s->n, &wx, &wz);
                bool water = (s->city->utility_mask[wz][wx] & SC3K_UTILITY_WATER_TILE) != 0;
                tile_diamond(s, px, pz, water, diamond);
                fill_diamond_alpha(s, diamond, preview);
            }
        }
        bool water = (s->city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) != 0;
        tile_diamond(s, rx, rz, water, diamond);
        draw_diamond(s, diamond, color);
    }
}

static void preview_local_tile(const scene_t *s, rect_t bounds, int wx, int wz)
{
    int rx, rz;
    rotate_int(wx, wz, s->rot, s->n, &rx, &rz);
    if (rx < bounds.x0 || rx >= bounds.x1 || rz < bounds.y0 || rz >= bounds.y1) return;
    bool water = (s->city->utility_mask[wz][wx] & SC3K_UTILITY_WATER_TILE) != 0;
    point_t diamond[4];
    tile_diamond(s, rx, rz, water, diamond);
    fill_diamond_alpha(s, diamond, 0x44fff266u);
    draw_diamond(s, diamond, 0xd0fff266u);
}

static void render_overlays(const scene_t *s, const sc3k_ui_state_t *ui, int view, rect_t bounds)
{
    unsigned mask = ui->viewports[view].overlay_mask;
    const sc3k_city_state_t *city = s->city;
    if (mask & ~(SC3K_OVERLAY_ROUTES | SC3K_OVERLAY_TRANSIT)) {
        for (int rz = bounds.y0; rz < bounds.y1; ++rz) for (int rx = bounds.x0; rx < bounds.x1; ++rx) {
            int x, z;
            unrotate(rx, rz, s->rot, s->n, &x, &z);
            bool water = (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) != 0;
            point_t p[4];
            tile_diamond(s, rx, rz, water, p);
            float top = fminf(fminf(p[0].y, p[1].y), fminf(p[2].y, p[3].y));
            float bottom = fmaxf(fmaxf(p[0].y, p[1].y), fmaxf(p[2].y, p[3].y));
            if (p[1].x < s->clip.x0 || p[3].x >= s->clip.x1) continue;
            if (bottom + 8 < s->clip.y0 || top - 8 >= s->clip.y1) continue;
            if (mask & SC3K_OVERLAY_LAND_VALUE)
                fill_diamond_alpha(s, p, mix_rgb(0x49bde9, 0x58dd29, city->land_value[z][x]) & 0x67ffffffu);
            if (mask & SC3K_OVERLAY_POLLUTION)
                fill_diamond_alpha(s, p, mix_rgb(0x385d91, 0xbf339b, city->pollution[z][x]) & 0x67ffffffu);
            if (mask & SC3K_OVERLAY_TRAFFIC) {
                unsigned v = city->traffic[z][x];
                uint32_t color = v < 128 ? mix_rgb(0x40db31, 0x30eaff, v * 2)
                                         : mix_rgb(0x30eaff, 0x303bff, (v - 128) * 2);
                fill_diamond_alpha(s, p, color & 0x77ffffffu);
            }
            if ((mask & SC3K_OVERLAY_GHOSTS) && ui->world_meta && city->ghost_blueprint[z][x]) {
                fill_diamond_alpha(s, p, 0x66ffbc38u);
                draw_diamond(s, p, 0xd0fff2adu);
                draw_line(s, p[1], p[3], 0x90ffffffu);
            }
            if (mask & SC3K_OVERLAY_GRID) draw_diamond(s, p, 0x32ffffffu);
            if (mask & SC3K_OVERLAY_ARROWS) road_marks(s, tile_center(s, x, z), city->road_flags[z][x]);
            // p1-p2 lies at rz + 1, and p2-p3 lies at rx + 1.
            for (int i = 1; i <= 2; ++i) {
                int nx, nz;
                unrotate(rx + (i == 2), rz + (i == 1), s->rot, s->n, &nx, &nz);
                if (nx < 0 || nz < 0 || nx >= s->n || nz >= s->n) continue;
                point_t a = p[i], b = p[i + 1];
                if ((mask & SC3K_OVERLAY_CONTOURS) && city->terrain_height[z][x] != city->terrain_height[nz][nx])
                    draw_line(s, a, b, 0xd0bde5ffu);
                if ((mask & SC3K_OVERLAY_DISTRICTS) && city->district_id[z][x] != city->district_id[nz][nx])
                    draw_line(s, a, b, 0xffdf85ffu);
                if (!(mask & SC3K_OVERLAY_BORDERS)) continue;
                unsigned own = city->cadastral_owner[z / 64][x / 64];
                unsigned other = city->cadastral_owner[nz / 64][nx / 64];
                if (own == other) continue;
                for (int k = -2; k <= 2; ++k) {
                    uint32_t color = abs(k) == 2 ? 0xff32251cu : mayor_color(ui, k < 0 ? own : other);
                    draw_line(s, (point_t){a.x, a.y + k}, (point_t){b.x, b.y + k}, color);
                }
            }
        }
    }
    if ((mask & SC3K_OVERLAY_ROUTES) && ui->query_routes) {
        for (size_t i = 0; i < ui->query_route_count; ++i) {
            const sc3k_route_segment_t *r = &ui->query_routes[i];
            if (r->from_x >= s->n || r->from_y >= s->n || r->to_x >= s->n || r->to_y >= s->n) continue;
            arrow(s, tile_center(s, r->from_x, r->from_y), tile_center(s, r->to_x, r->to_y),
                  owner_color(r->mode % 8));
        }
    }
    if ((mask & SC3K_OVERLAY_TRANSIT) && ui->world_meta) render_transit(s, ui);
    render_remote_cursors(s, ui, view, bounds);
    if (ui->local_cursor_active && s->n > 0 &&
        (ui->split_layout == SC3K_SPLIT_NONE || view == (int)ui->local_cursor_view)) {
        int x = clampi(ui->local_cursor_x, 0, s->n - 1);
        int z = clampi(ui->local_cursor_y, 0, s->n - 1);
        int rx, rz;
        rotate_int(x, z, s->rot, s->n, &rx, &rz);
        point_t diamond[4];
        if (ui->local_dragging) {
            int start_x = clampi(ui->local_drag_start_x, 0, s->n - 1);
            int start_z = clampi(ui->local_drag_start_y, 0, s->n - 1);
            int end_x = clampi(ui->local_drag_end_x, 0, s->n - 1);
            int end_z = clampi(ui->local_drag_end_y, 0, s->n - 1);
            switch (ui->local_drag_cmd_kind) {
            case SC3K_CMD_BUILD_LINE: {
                int lx = start_x, lz = start_z;
                int dx = abs(end_x - start_x), dz = -abs(end_z - start_z);
                int sx_step = start_x < end_x ? 1 : -1;
                int sz_step = start_z < end_z ? 1 : -1;
                int err = dx + dz;
                for (;;) {
                    preview_local_tile(s, bounds, lx, lz);
                    if (lx == end_x && lz == end_z) break;
                    int e2 = 2 * err;
                    if (e2 >= dz) { err += dz; lx += sx_step; }
                    if (e2 <= dx) { err += dx; lz += sz_step; }
                }
                break;
            }
            case SC3K_CMD_PLACE_BUILDING:
            case SC3K_CMD_FLOOD_FILL_ZONE:
            case SC3K_CMD_STAMP_BLUEPRINT:
            case SC3K_CMD_SET_JUNC_RULE:
            case SC3K_CMD_QUERY_INSPECT:
                preview_local_tile(s, bounds, start_x, start_z);
                break;
            default: {
                int sx, sz, ex, ez;
                rotate_int(start_x, start_z, s->rot, s->n, &sx, &sz);
                rotate_int(end_x, end_z, s->rot, s->n, &ex, &ez);
                int x0 = clampi(ex < sx ? ex : sx, bounds.x0, bounds.x1);
                int x1 = clampi((ex > sx ? ex : sx) + 1, bounds.x0, bounds.x1);
                int z0 = clampi(ez < sz ? ez : sz, bounds.y0, bounds.y1);
                int z1 = clampi((ez > sz ? ez : sz) + 1, bounds.y0, bounds.y1);
                for (int pz = z0; pz < z1; ++pz) for (int px = x0; px < x1; ++px) {
                    int wx, wz;
                    unrotate(px, pz, s->rot, s->n, &wx, &wz);
                    bool water = (s->city->utility_mask[wz][wx] & SC3K_UTILITY_WATER_TILE) != 0;
                    tile_diamond(s, px, pz, water, diamond);
                    fill_diamond_alpha(s, diamond, 0x44fff266u);
                    draw_diamond(s, diamond, 0xd0fff266u);
                }
                break;
            }
            }
        }
        if (rx >= bounds.x0 && rx < bounds.x1 && rz >= bounds.y0 && rz < bounds.y1) {
            bool water = (s->city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) != 0;
            tile_diamond(s, rx, rz, water, diamond);
            draw_diamond(s, diamond, 0xfffff266u);
        }
    }
}

sc3k_render_ctx_t *sc3k_render_create(sc3k_assets_t *assets, uint32_t *framebuffer, int width, int height)
{
    pthread_once(&grain_once, init_grain_luts);
    sc3k_render_ctx_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->assets = assets; ctx->framebuffer = framebuffer; ctx->fb_width = width; ctx->fb_height = height;
    ctx->land_palette = sc3k_assets_get_land_palette(assets, 1); ctx->invalidate_epoch = 1;
    return ctx;
}
void sc3k_render_destroy(sc3k_render_ctx_t *ctx)
{
    if (!ctx) return;
    if (ctx->split_started) {
        pthread_mutex_lock(&ctx->split_mu);
        ctx->split_stop = true;
        pthread_cond_signal(&ctx->split_cv);
        pthread_mutex_unlock(&ctx->split_mu);
        pthread_join(ctx->split_thread, NULL);
    }
    if (ctx->split_sync_init) {
        pthread_cond_destroy(&ctx->split_cv);
        pthread_mutex_destroy(&ctx->split_mu);
    }
    for (int view = 0; view < 2; ++view) {
        for (size_t i = 0; i < 64; ++i) {
            mega_chunk_t *c = &ctx->banks[view].chunks[i];
            free(c->pixels);
            free(c->row_x0);
            free(c->row_x1);
        }
        free(ctx->slice_bufs[view].data);
        free(ctx->slice_bufs[view].tmp);
        free(ctx->slice_bufs[view].counts);
    }
    free(ctx);
}
void sc3k_render_resize(sc3k_render_ctx_t *ctx, uint32_t *framebuffer, int width, int height)
{
    if (!ctx) return;
    ctx->framebuffer = framebuffer; ctx->fb_width = width; ctx->fb_height = height;
}
void sc3k_render_invalidate_all(sc3k_render_ctx_t *ctx)
{
    sc3k_ui_invalidate_minimap();
    if (!ctx) return;
    ctx->water_valid = false;
    ctx->terrain_hashes_valid = false;
    for (int view = 0; view < 2; ++view) ctx->slice_bufs[view].count = 0;
    if (++ctx->invalidate_epoch == 0) {
        ctx->invalidate_epoch = 1;
        for (int view = 0; view < 2; ++view) for (size_t i = 0; i < 64; ++i)
            ctx->banks[view].chunks[i].dirty_epoch = 0;
    }
}

static void invalidate_chunk_mask(sc3k_render_ctx_t *ctx, const uint64_t dirty_bits[4], int n, bool invalidate_water)
{
    if (!ctx || !dirty_bits || n <= 0 || n > SC3K_MAX_SIZE ||
        !(dirty_bits[0] | dirty_bits[1] | dirty_bits[2] | dirty_bits[3])) return;
    sc3k_ui_invalidate_minimap();
    if (invalidate_water) { ctx->water_valid = false; ctx->terrain_hashes_valid = false; }
    for (int view = 0; view < 2; ++view) for (size_t i = 0; i < 64; ++i) {
        mega_chunk_t *c = &ctx->banks[view].chunks[i];
        if (c->dirty_epoch != ctx->invalidate_epoch) continue;
        int rx = c->cx * SC3K_CHUNK_SIZE, rz = c->cz * SC3K_CHUNK_SIZE;
        if ((int)c->map_size != n || rx >= n || rz >= n) {
            c->dirty_epoch = 0;
            continue;
        }

        // Cache coordinates are rotated, while dirty bits use world coordinates.
        int x0, z0, x1, z1;
        unrotate(rx, rz, c->rot, n, &x0, &z0);
        unrotate(clampi(rx + SC3K_CHUNK_SIZE - 1, 0, n - 1),
                 clampi(rz + SC3K_CHUNK_SIZE - 1, 0, n - 1), c->rot, n, &x1, &z1);
        int min_x = x0 < x1 ? x0 : x1, max_x = x0 > x1 ? x0 : x1;
        int min_z = z0 < z1 ? z0 : z1, max_z = z0 > z1 ? z0 : z1;
        enum { CHUNK_INVALIDATE_MARGIN = 15 };
        int cx0 = clampi((min_x > CHUNK_INVALIDATE_MARGIN ? min_x - CHUNK_INVALIDATE_MARGIN : 0) / SC3K_CHUNK_SIZE, 0, SC3K_GRID_CHUNKS - 1);
        int cx1 = clampi((max_x + CHUNK_INVALIDATE_MARGIN) / SC3K_CHUNK_SIZE, 0, SC3K_GRID_CHUNKS - 1);
        int cz0 = clampi((min_z > CHUNK_INVALIDATE_MARGIN ? min_z - CHUNK_INVALIDATE_MARGIN : 0) / SC3K_CHUNK_SIZE, 0, SC3K_GRID_CHUNKS - 1);
        int cz1 = clampi((max_z + CHUNK_INVALIDATE_MARGIN) / SC3K_CHUNK_SIZE, 0, SC3K_GRID_CHUNKS - 1);
        for (int cz = cz0; cz <= cz1; ++cz) for (int cx = cx0; cx <= cx1; ++cx) {
            int idx = cz * SC3K_GRID_CHUNKS + cx;
            if (dirty_bits[idx >> 6] & (UINT64_C(1) << (idx & 63)))
                c->dirty_epoch = 0;
        }
    }
}

static void invalidate_dirty_chunks(sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui, int n)
{
    uint64_t tick = ui && ui->world_meta ? ui->world_meta->current_tick : 0;
    bool changed = tick != ctx->last_tick;
    ctx->last_tick = tick;
    uint64_t dirty = 0;
    for (size_t i = 0; i < 4; ++i) {
        uint64_t bits = city->chunk_dirty_bits[i];
        changed |= bits != ctx->last_dirty_bits[i];
        dirty |= bits;
        ctx->last_dirty_bits[i] = bits;
    }
    if (!changed || !dirty) return;
    bool invalidate_water = !ctx->terrain_hashes_valid || ctx->map_size != n;
    if (!invalidate_water) {
        int chunks = (n + SC3K_CHUNK_SIZE - 1) / SC3K_CHUNK_SIZE;
        if (chunks > SC3K_GRID_CHUNKS) chunks = SC3K_GRID_CHUNKS;
        for (int cz = 0; cz < chunks; ++cz) {
            for (int cx = 0; cx < chunks; ++cx) {
                int idx = cz * SC3K_GRID_CHUNKS + cx;
                if (!(city->chunk_dirty_bits[idx >> 6] & (UINT64_C(1) << (idx & 63))))
                    continue;
                uint64_t h = hash_chunk_terrain_water(city, cx, cz, n);
                if (h != ctx->chunk_terrain_hash[idx]) {
                    ctx->chunk_terrain_hash[idx] = h;
                    invalidate_water = true;
                }
            }
        }
    }
    invalidate_chunk_mask(ctx, city->chunk_dirty_bits, n, invalidate_water);
}

void sc3k_render_invalidate_chunks(sc3k_render_ctx_t *ctx, const uint64_t dirty_bits[4], int map_size, bool invalidate_water)
{
    invalidate_chunk_mask(ctx, dirty_bits, map_size, invalidate_water);
}

static mega_chunk_t *get_chunk(scene_t *s, int cx, int cz)
{
    sc3k_render_ctx_t *ctx = s->ctx;
    chunk_bank_t *bank = &s->ctx->banks[s->view];
    mega_chunk_t *slot = NULL;
    for (int i = 0; i < 64; ++i) {
        mega_chunk_t *c = &bank->chunks[i];
        if (c->pixels && c->cx == cx && c->cz == cz && c->zoom == s->zoom && c->rot == s->rot && c->map_size == s->n) { slot = c; break; }
        if (!slot || c->used < slot->used) slot = c;
    }
    if (slot->pixels && slot->cx == cx && slot->cz == cz && slot->zoom == s->zoom &&
        slot->rot == s->rot && slot->map_size == s->n && slot->dirty_epoch == ctx->invalidate_epoch) {
        slot->used = ++bank->clock; return slot;
    }
    slot->dirty_epoch = 0;
    int headroom_top = 180 + (int)(160.0f * s->step);
    int width = 128 * s->hw + 16, height = 128 * s->hh + headroom_top + 64;
    size_t count = (size_t)width * (size_t)height;
    if (!slot->pixels || slot->width != width || slot->height != height) {
        slot->width = 0; slot->height = 0; slot->dirty_epoch = 0;
        uint32_t *p = realloc(slot->pixels, count * sizeof(*p));
        if (!p) return NULL;
        slot->pixels = p;
    }
    uint16_t *row = realloc(slot->row_x0, (size_t)height * sizeof(*row));
    if (!row) { slot->dirty_epoch = 0; return NULL; }
    slot->row_x0 = row;
    row = realloc(slot->row_x1, (size_t)height * sizeof(*row));
    if (!row) { slot->dirty_epoch = 0; return NULL; }
    slot->row_x1 = row;
    memset(slot->pixels, 0, count * sizeof(*slot->pixels));
    slot->cx = (uint8_t)cx; slot->cz = (uint8_t)cz; slot->zoom = (uint8_t)s->zoom;
    slot->rot = (uint8_t)s->rot; slot->map_size = (uint16_t)s->n;
    slot->width = width; slot->height = height; slot->off_x = width / 2; slot->off_y = headroom_top;
    slot->ref_h = ctx->has_water ? ctx->water_level : s->ref_h;
    slot->dirty_epoch = 0; slot->used = ++bank->clock;
    scene_t local = *s;
    local.dst = slot->pixels; local.width = width; local.height = height;
    local.clip = (rect_t){0, 0, width, height}; local.center_x = (float)slot->off_x;
    local.center_y = (float)slot->off_y; local.cam_rx = (float)(cx * 64); local.cam_rz = (float)(cz * 64); local.ref_h = slot->ref_h;
    if (!render_region(&local, cx * 64, cz * 64, cx * 64 + 64, cz * 64 + 64)) return NULL;
    slot->min_y = height; slot->max_y = 0;
    for (int y = 0; y < height; ++y) {
        const uint32_t *pixels = slot->pixels + (size_t)y * (size_t)width;
        int left = 0, right = width;
        while (left < right && !(pixels[left] >> 24)) ++left;
        while (right > left && !(pixels[right - 1] >> 24)) --right;
        slot->row_x0[y] = (uint16_t)left; slot->row_x1[y] = (uint16_t)right;
        if (left < right) {
            if (y < slot->min_y) slot->min_y = y;
            slot->max_y = y + 1;
        }
    }
    slot->dirty_epoch = ctx->invalidate_epoch;
    return slot;
}
static void composite(const scene_t *s, const mega_chunk_t *c, int cx, int cz)
{
    float px, py; project(s, (float)(cx * 64), (float)(cz * 64), c->ref_h, &px, &py);
    int dx = (int)lrintf(px) - c->off_x, dy = (int)lrintf(py) - c->off_y;
    int y0 = clampi(dy + c->min_y, s->clip.y0, s->clip.y1);
    int y1 = clampi(dy + c->max_y, s->clip.y0, s->clip.y1);
    for (int y = y0; y < y1; ++y) {
        int sy = y - dy;
        int x0 = clampi(dx + c->row_x0[sy], s->clip.x0, s->clip.x1);
        int x1 = clampi(dx + c->row_x1[sy], s->clip.x0, s->clip.x1);
        const uint32_t *src_row = c->pixels + (size_t)sy * (size_t)c->width;
        uint32_t *dst_row = s->dst + (size_t)y * (size_t)s->width;
        for (int x = x0; x < x1; ++x) {
            uint32_t p = src_row[x - dx];
            if (p >> 24) dst_row[x] = p;
        }
    }
}
static int render_map_size(const sc3k_ui_state_t *ui)
{
    int n = ui->world_meta && ui->world_meta->active_map_size ? ui->world_meta->active_map_size : 256;
    return clampi(n, 64, SC3K_MAX_SIZE);
}

static bool viewport_clips(const sc3k_render_ctx_t *ctx, sc3k_split_layout_t layout, rect_t *a, rect_t *b)
{
    *a = *b = (rect_t){0, 0, ctx->fb_width, ctx->fb_height};
    if (layout == SC3K_SPLIT_VERTICAL) { a->x1 /= 2; b->x0 = a->x1; return true; }
    if (layout == SC3K_SPLIT_HORIZONTAL) { a->y1 /= 2; b->y0 = a->y1; return true; }
    return false;
}

static float tile_height(const sc3k_city_state_t *city, int x, int z, float water_level)
{
    return (city->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) ? water_level : city->terrain_height[z][x];
}

static float sample_terrain_height(const sc3k_city_state_t *city, float wx, float wz,
                                   int n, float water_level)
{
    float cx = isfinite(wx) ? fminf(fmaxf(wx, 0.0f), (float)(n - 1)) : 0.0f;
    float cz = isfinite(wz) ? fminf(fmaxf(wz, 0.0f), (float)(n - 1)) : 0.0f;
    int ix0 = clampi((int)floorf(cx), 0, n - 1);
    int iz0 = clampi((int)floorf(cz), 0, n - 1);
    int ix1 = clampi(ix0 + 1, 0, n - 1);
    int iz1 = clampi(iz0 + 1, 0, n - 1);
    float fx = cx - (float)ix0, fz = cz - (float)iz0;
    float h00 = tile_height(city, ix0, iz0, water_level);
    float h10 = tile_height(city, ix1, iz0, water_level);
    float h01 = tile_height(city, ix0, iz1, water_level);
    float h11 = tile_height(city, ix1, iz1, water_level);
    float hx0 = h00 + (h10 - h00) * fx;
    float hx1 = h01 + (h11 - h01) * fx;
    return hx0 + (hx1 - hx0) * fz;
}

static scene_t camera_scene(const sc3k_city_state_t *city, const sc3k_viewport_cam_t *cam,
                            rect_t clip, int n, float water_level)
{
    int zoom = clampi(cam->zoom, 0, 4), rot = ((int)cam->rot % 4 + 4) % 4;
    scene_t s = {.city = city, .clip = clip, .n = n, .zoom = zoom, .rot = rot};
    s.hw = 4 << zoom; s.hh = 2 << zoom;
    s.step = zoom >= 2 ? (float)(1 << (zoom - 1)) : zoom == 1 ? 1.5f : 0.75f;
    s.center_x = ((float)clip.x0 + clip.x1) * 0.5f; s.center_y = ((float)clip.y0 + clip.y1) * 0.5f;
    float wx = isfinite(cam->cam_x) ? fminf(fmaxf(cam->cam_x, 0), n - 1) : 0;
    float wz = isfinite(cam->cam_z) ? fminf(fmaxf(cam->cam_z, 0), n - 1) : 0;
    rotate_point(wx, wz, rot, n, &s.cam_rx, &s.cam_rz);
    s.ref_h = sample_terrain_height(city, wx, wz, n, water_level);
    return s;
}

bool sc3k_render_screen_to_world_f(const sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
                                  const sc3k_ui_state_t *ui, int view, float screen_x, float screen_y,
                                  float *out_wx, float *out_wz)
{
    if (!ctx || !city || !ui || !out_wx || !out_wz || view < 0 || view > 1 ||
        ctx->fb_width <= 0 || ctx->fb_height <= 0 || !isfinite(screen_x) || !isfinite(screen_y))
        return false;
    rect_t a, b;
    bool split = viewport_clips(ctx, ui->split_layout, &a, &b);
    int camera_view = split && view == 1 ? 1 : 0;
    rect_t clip = camera_view ? b : a;
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) return false;
    int n = render_map_size(ui);
    uint64_t seed = ui->world_meta ? ui->world_meta->global_seed : 0;
    float water_level = ctx->water_valid && ctx->map_size == n && ctx->last_seed == seed
        ? ctx->water_level : detect_water(city, n, NULL, NULL);
    scene_t s = camera_scene(city, &ui->viewports[camera_view], clip, n, water_level);

    float h = s.ref_h;
    float wx = 0.0f, wz = 0.0f;
    for (int iter = 0; iter < 8; ++iter) {
        float u = (screen_x - s.center_x) / (float)s.hw + (s.cam_rz - s.cam_rx);
        float d = (screen_y - s.center_y + (h - s.ref_h) * s.step) / (float)s.hh +
                  (s.cam_rx + s.cam_rz);
        float rx = (d - u) * 0.5f, rz = (d + u) * 0.5f;
        float m = (float)(n - 1);
        switch (s.rot) {
        case 1: wx = rz; wz = m - rx; break;
        case 2: wx = m - rx; wz = m - rz; break;
        case 3: wx = m - rz; wz = rx; break;
        default: wx = rx; wz = rz; break;
        }
        float next_h = sample_terrain_height(city, wx, wz, n, water_level);
        if (fabsf(next_h - h) < 0.01f) break;
        h = next_h;
    }
    if (!isfinite(wx) || !isfinite(wz)) return false;
    *out_wx = wx;
    *out_wz = wz;
    return true;
}

bool sc3k_render_screen_to_tile(const sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
                               const sc3k_ui_state_t *ui, int screen_x, int screen_y,
                               uint16_t *out_x, uint16_t *out_y, int *out_view)
{
    if (!ctx || !city || !ui || !out_x || !out_y || ctx->fb_width <= 0 || ctx->fb_height <= 0 ||
        screen_x < 0 || screen_x >= ctx->fb_width || screen_y < 0 || screen_y >= ctx->fb_height)
        return false;
    rect_t a, b;
    bool split = viewport_clips(ctx, ui->split_layout, &a, &b);
    if (split) {
        int dx0 = b.x0 ? b.x0 - 1 : 0, dy0 = b.y0 ? b.y0 - 1 : 0;
        int dx1 = ui->split_layout == SC3K_SPLIT_VERTICAL ? b.x0 + 1 : b.x1;
        int dy1 = ui->split_layout == SC3K_SPLIT_HORIZONTAL ? b.y0 + 1 : b.y1;
        dx1 = clampi(dx1, 0, ctx->fb_width);
        dy1 = clampi(dy1, 0, ctx->fb_height);
        if (screen_x >= dx0 && screen_x < dx1 && screen_y >= dy0 && screen_y < dy1)
            return false;
    }
    int view = split && screen_x >= b.x0 && screen_x < b.x1 && screen_y >= b.y0 && screen_y < b.y1;
    rect_t clip = view ? b : a;
    int n = render_map_size(ui);
    uint64_t seed = ui->world_meta ? ui->world_meta->global_seed : 0;
    bool has_water;
    float water_level;
    if (ctx->water_valid && ctx->map_size == n && ctx->last_seed == seed) {
        has_water = ctx->has_water;
        water_level = ctx->water_level;
    } else {
        water_level = detect_water(city, n, &has_water, NULL);
    }
    scene_t s = camera_scene(city, &ui->viewports[view], clip, n, water_level);
    if (screen_x < s.clip.x0 || screen_x >= s.clip.x1 || screen_y < s.clip.y0 || screen_y >= s.clip.y1)
        return false;

    point_t pt = {(float)screen_x + 0.5f, (float)screen_y + 0.5f};
    float u = (pt.x - s.center_x) / s.hw;
    u += s.cam_rz - s.cam_rx;
    int u_lo = (int)floorf(u) - 2, u_hi = (int)ceilf(u) + 2;
    float cam_d = s.cam_rx + s.cam_rz;
    int d_lo = clampi((int)floorf(cam_d + (pt.y - s.center_y + (0.0f - s.ref_h) * s.step) / s.hh) - 2,
                      0, 2 * n - 2);
    int d_hi = clampi((int)ceilf(cam_d + (pt.y - s.center_y + (255.0f - s.ref_h) * s.step) / s.hh) + 2,
                      0, 2 * n - 2);
    for (int d = d_hi; d >= d_lo; --d) {
        for (int du = u_lo; du <= u_hi; ++du) {
            if ((d ^ du) & 1) continue;
            int rx = (d - du) / 2, rz = (d + du) / 2;
            if (rx < 0 || rx >= n || rz < 0 || rz >= n) continue;

            int wx, wz;
            unrotate(rx, rz, s.rot, n, &wx, &wz);
            float h[4] = {water_level, water_level, water_level, water_level};
            if (!(city->utility_mask[wz][wx] & SC3K_UTILITY_WATER_TILE)) {
                h[0] = vertex_height_at(city, s.rot, n, has_water, water_level, rx, rz);
                h[1] = vertex_height_at(city, s.rot, n, has_water, water_level, rx, rz + 1);
                h[2] = vertex_height_at(city, s.rot, n, has_water, water_level, rx + 1, rz + 1);
                h[3] = vertex_height_at(city, s.rot, n, has_water, water_level, rx + 1, rz);
            }
            point_t p[4];
            project(&s, rx, rz, h[0], &p[0].x, &p[0].y);
            project(&s, rx, rz + 1, h[1], &p[1].x, &p[1].y);
            project(&s, rx + 1, rz + 1, h[2], &p[2].x, &p[2].y);
            project(&s, rx + 1, rz, h[3], &p[3].x, &p[3].y);
            if (point_in_tri(pt, p[0], p[1], p[2]) || point_in_tri(pt, p[0], p[2], p[3])) {
                *out_x = (uint16_t)wx;
                *out_y = (uint16_t)wz;
                if (out_view) *out_view = view;
                return true;
            }
        }
    }
    return false;
}

static bool viewport(sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city,
                     const sc3k_ui_state_t *ui, int view, rect_t clip, int n)
{
    scene_t s = camera_scene(city, &ui->viewports[view], clip, n, ctx->water_level);
    s.ctx = ctx; s.dst = ctx->framebuffer; s.view = view;
    s.width = ctx->fb_width; s.height = ctx->fb_height;
    int zoom = s.zoom;
    float cam_u = s.cam_rz - s.cam_rx, cam_d = s.cam_rx + s.cam_rz;
    float margin = zoom >= 3 ? 14.0f : 24.0f;
    float u_min = floorf(cam_u + (clip.x0 - s.center_x) / s.hw) - 4.0f;
    float u_max = ceilf(cam_u + (clip.x1 - s.center_x) / s.hw) + 4.0f;
    float d_min = cam_d + (clip.y0 - s.center_y) / s.hh - margin;
    float d_max = cam_d + (clip.y1 - s.center_y) / s.hh + margin;
    int x0 = clampi((int)floorf((d_min - u_max) * 0.5f), 0, n);
    int x1 = clampi((int)ceilf((d_max - u_min) * 0.5f) + 1, 0, n);
    int z0 = clampi((int)floorf((d_min + u_min) * 0.5f), 0, n);
    int z1 = clampi((int)ceilf((d_max + u_max) * 0.5f) + 1, 0, n);
    if (zoom <= 2) {
        int cx0 = x0 / 64, cz0 = z0 / 64, cx1 = (x1 + 63) / 64, cz1 = (z1 + 63) / 64;
        for (int d = cx0 + cz0; d < cx1 + cz1 - 1; ++d)
            for (int cx = cx0; cx < cx1; ++cx) {
                int cz = d - cx; if (cz < cz0 || cz >= cz1) continue;
                mega_chunk_t *c = get_chunk(&s, cx, cz); if (!c) return false;
                composite(&s, c, cx, cz);
            }
    } else if (!render_region(&s, x0, z0, x1, z1)) return false;
    render_overlays(&s, ui, view, (rect_t){x0, z0, x1, z1});
    return true;
}

static void *split_worker_fn(void *arg)
{
    sc3k_render_ctx_t *ctx = arg;
    pthread_mutex_lock(&ctx->split_mu);
    for (;;) {
        while (!ctx->split_has_job && !ctx->split_stop)
            pthread_cond_wait(&ctx->split_cv, &ctx->split_mu);
        if (ctx->split_stop) break;
        const sc3k_city_state_t *city = ctx->split_city;
        const sc3k_ui_state_t *ui = ctx->split_ui;
        rect_t clip = ctx->split_clip;
        int n = ctx->split_n;
        ctx->split_has_job = false;
        pthread_mutex_unlock(&ctx->split_mu);

        bool ok = viewport(ctx, city, ui, 1, clip, n);

        pthread_mutex_lock(&ctx->split_mu);
        ctx->split_ok = ok;
        ctx->split_done = true;
        pthread_cond_signal(&ctx->split_cv);
    }
    pthread_mutex_unlock(&ctx->split_mu);
    return NULL;
}

static bool split_start(sc3k_render_ctx_t *ctx)
{
    if (pthread_mutex_init(&ctx->split_mu, NULL) != 0) return false;
    if (pthread_cond_init(&ctx->split_cv, NULL) != 0) {
        pthread_mutex_destroy(&ctx->split_mu);
        return false;
    }
    ctx->split_sync_init = true;
    ctx->split_started = pthread_create(&ctx->split_thread, NULL, split_worker_fn, ctx) == 0;
    return ctx->split_started;
}

bool sc3k_render_frame(sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city, const sc3k_ui_state_t *ui)
{
    if (!ctx || !city || !ui || !ctx->framebuffer || ctx->fb_width <= 0 || ctx->fb_height <= 0 ||
        (size_t)ctx->fb_width > SIZE_MAX / sizeof(uint32_t) / (size_t)ctx->fb_height) return false;
    int n = render_map_size(ui);
    uint64_t seed = ui->world_meta ? ui->world_meta->global_seed : 0;
    invalidate_dirty_chunks(ctx, city, ui, n);
    if (!ctx->water_valid || ctx->map_size != n || ctx->last_seed != seed) {
        bool same_world = ctx->map_size == n && ctx->last_seed == seed;
        bool new_has_water = false;
        float new_min_land = 70.0f;
        float new_water_level = detect_water(city, n, &new_has_water, &new_min_land);
        if (!same_world || new_has_water != ctx->has_water || new_water_level != ctx->water_level || new_min_land != ctx->min_land)
            sc3k_render_invalidate_all(ctx);
        ctx->has_water = new_has_water;
        ctx->water_level = new_water_level;
        ctx->min_land = new_min_land;
        ctx->last_seed = seed;
        ctx->map_size = n;
        ctx->water_valid = true;
        refresh_terrain_hashes(ctx, city, n);
    }
    size_t count = (size_t)ctx->fb_width * (size_t)ctx->fb_height;
    const uint64_t fill = UINT64_C(0xff202020ff202020);
    size_t i = 0;
    for (; i + 1 < count; i += 2)
        memcpy(ctx->framebuffer + i, &fill, sizeof(fill));
    if (i < count) ctx->framebuffer[i] = 0xff202020u;
    rect_t a, b;
    if (viewport_clips(ctx, ui->split_layout, &a, &b)) {
        // Keep using sequential rendering if worker startup fails.
        if (!ctx->split_started && !ctx->split_stop && !split_start(ctx)) ctx->split_stop = true;
        if (ctx->split_started) {
            pthread_mutex_lock(&ctx->split_mu);
            ctx->split_city = city;
            ctx->split_ui = ui;
            ctx->split_clip = b;
            ctx->split_n = n;
            ctx->split_done = false;
            ctx->split_has_job = true;
            pthread_cond_signal(&ctx->split_cv);
            pthread_mutex_unlock(&ctx->split_mu);
        }

        bool ok0 = viewport(ctx, city, ui, 0, a, n);
        bool ok1;
        if (ctx->split_started) {
            pthread_mutex_lock(&ctx->split_mu);
            while (!ctx->split_done)
                pthread_cond_wait(&ctx->split_cv, &ctx->split_mu);
            ok1 = ctx->split_ok;
            pthread_mutex_unlock(&ctx->split_mu);
        } else {
            ok1 = viewport(ctx, city, ui, 1, b, n);
        }
        if (!(ok0 && ok1)) return false;

        int x0 = b.x0 ? b.x0 - 1 : 0, y0 = b.y0 ? b.y0 - 1 : 0;
        int x1 = ui->split_layout == SC3K_SPLIT_VERTICAL ? b.x0 + 1 : b.x1;
        int y1 = ui->split_layout == SC3K_SPLIT_HORIZONTAL ? b.y0 + 1 : b.y1;
        x1 = clampi(x1, 0, ctx->fb_width);
        y1 = clampi(y1, 0, ctx->fb_height);
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x)
            ctx->framebuffer[(size_t)y * ctx->fb_width + x] = 0xff685850u;
    } else if (!viewport(ctx, city, ui, 0, a, n)) return false;
    if (ui->show_debug_hud)
        sc3k_ui_render(ctx->framebuffer, ctx->fb_width, ctx->fb_height, city, ui);
    return true;
}
