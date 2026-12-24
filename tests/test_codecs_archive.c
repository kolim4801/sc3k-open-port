#include "sc3k_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void)
{
    return "use_sigaltstack=0:detect_leaks=1";
}
#endif

extern void adainit(void);
extern void adafinal(void);

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); \
        return false; \
    } \
} while (0)

static bool test_codecs(void)
{
    const uint8_t ref24[] = {0x10, 0xfb, 0, 0, 7, 0xe0, 'A', 'B', 'C', 'D', 0, 0, 0xfc};
    const uint8_t ref32[] = {0x90, 0xfb, 0, 0, 0, 7, 0xe0, 'A', 'B', 'C', 'D', 0, 0, 0xfc};
    const uint8_t lzo[] = {0x15, 'A', 'B', 'C', 'D', 0x40, 0, 0x11, 0, 0};
    const uint8_t bad_ref[] = {0x10, 0xfb, 0, 0, 3, 0, 0, 0xfc};
    const uint8_t bad_lzo[] = {0x40, 0, 0x11, 0, 0};
    uint8_t out[32];
    size_t n = 0;

    CHECK(sc3k_refpack_decompress(ref24, sizeof ref24, out, sizeof out, &n));
    CHECK(n == 7 && memcmp(out, "ABCDDDD", 7) == 0);
    CHECK(sc3k_refpack_decompress(ref32, sizeof ref32, out, sizeof out, &n));
    CHECK(n == 7 && memcmp(out, "ABCDDDD", 7) == 0);
    CHECK(!sc3k_refpack_decompress(ref24, sizeof ref24 - 2, out, sizeof out, &n));
    CHECK(!sc3k_refpack_decompress(ref24, sizeof ref24, out, 6, &n));
    CHECK(!sc3k_refpack_decompress(bad_ref, sizeof bad_ref, out, sizeof out, &n));
    CHECK(sc3k_minilzo_decompress(lzo, sizeof lzo, out, sizeof out, &n));
    CHECK(n == 7 && memcmp(out, "ABCDDDD", 7) == 0);
    CHECK(!sc3k_minilzo_decompress(lzo, sizeof lzo - 1, out, sizeof out, &n));
    CHECK(!sc3k_minilzo_decompress(lzo, sizeof lzo, out, 6, &n));
    CHECK(!sc3k_minilzo_decompress(bad_lzo, sizeof bad_lzo, out, sizeof out, &n));
    return true;
}

static bool round2_city(bool partial, bool *loaded, sc3k_city_info_t *info)
{
    enum { TERRAIN = 8 + 2 * 65 * 65 + 517, SAVE = TERRAIN + 8 + 15 };
    uint8_t save[SAVE], file[12000] = {0};
    memset(save, 0, sizeof save);
    const uint8_t marker[] = {0xef, 0xbe, 0xad, 0xde};
    memcpy(save, marker, 4); memcpy(save + 4, "\x25\x06\x51\x40", 4);
    memcpy(save + TERRAIN, marker, 4); memcpy(save + TERRAIN + 4, marker, 4);
    memcpy(save + TERRAIN + 8, marker, 4);
    size_t size = TERRAIN + 8 + (partial ? 15 : 8), p = 68;
#define PUT32(at, v) do { uint32_t x_ = (v); for (unsigned j_ = 0; j_ < 4; ++j_) file[(at) + j_] = (uint8_t)(x_ >> (8 * j_)); } while (0)
    PUT32(0, 0x80c381d7u); PUT32(4, 0x035f62a4u); PUT32(8, 1); PUT32(16, 68);
    PUT32(24, 0x62f42635u); PUT32(36, 0); /* info offset filled below */
    p += 24; file[p++] = 0x10; file[p++] = 0xfb;
    file[p++] = (uint8_t)(size >> 16); file[p++] = (uint8_t)(size >> 8); file[p++] = (uint8_t)size;
    for (size_t i = 0; i < (size & ~(size_t)3); i += 4) {
        file[p++] = 0xe0; memcpy(file + p, save + i, 4); p += 4;
    }
    file[p++] = (uint8_t)(0xfc + (size & 3));
    memcpy(file + p, save + (size & ~(size_t)3), size & 3); p += size & 3;
    PUT32(20, p - 68); PUT32(36, p); PUT32(40, 44); PUT32(p + 36, 200); p += 44;
#undef PUT32
    const char *dir = getenv("TMPDIR"); if (!dir || !*dir) dir = "/tmp";
    char tmpdir[4096]; int n = snprintf(tmpdir, sizeof tmpdir, "%s/sc3k_round2_XXXXXX", dir);
    if (n < 0 || (size_t)n >= sizeof tmpdir || !mkdtemp(tmpdir)) return false;
    char path[sizeof tmpdir + sizeof "/city.sc3"];
    snprintf(path, sizeof path, "%s/city.sc3", tmpdir);
    FILE *fp = fopen(path, "wb");
    if (!fp) { rmdir(tmpdir); return false; }
    bool written = fwrite(file, 1, p, fp) == p; bool closed = fclose(fp) == 0;
    sc3k_city_state_t *state = calloc(1, sizeof *state);
    sc3k_world_meta_t *meta = calloc(1, sizeof *meta);
    *loaded = written && closed && state && meta && sc3k_load_sc3_city_info(path, state, meta, info);
    bool allocated = state && meta; free(state); free(meta); bool removed = unlink(path) == 0;
    bool dir_removed = rmdir(tmpdir) == 0;
    return written && closed && removed && dir_removed && allocated;
}

static bool test_round1_malformed_inputs(void)
{
    const uint8_t truncated_xa[] = {
        'X', 'A', 'I', 0,
        0x00, 0xc2, 0xeb, 0x0b, /* 200,000,000 decoded bytes, or 100,000,000 mono frames */
        1, 0, 1, 0, 0x22, 0x56, 0, 0, /* PCM, mono, 22050 Hz */
        0x44, 0xac, 0, 0, 2, 0, 16, 0,
        0, 0, 0
    };
    int16_t *pcm = NULL;
    size_t frames;
    uint32_t rate;
    uint16_t channels;
    const bool decoded = sc3k_xa_decode_all(truncated_xa, sizeof truncated_xa,
                                            &pcm, &frames, &rate, &channels);
    const bool rejected = !decoded && pcm == NULL;
    free(pcm);
    CHECK(rejected);
    CHECK(sc3k_xa_stream_open_mem(truncated_xa, sizeof truncated_xa, false) == NULL);
    bool loaded; sc3k_city_info_t info;
    CHECK(round2_city(true, &loaded, &info) && !loaded);
    CHECK(round2_city(false, &loaded, &info) && loaded && !info.valid);

    const uint8_t raw_sprite[] = {
        3, 0, 0, 0, 0, 0, 0, 0,
        2, 0, 0, 0, 2, 0, 0, 0, 8, 0, 0, 0,
        0x10, 0xfb, 0, 0x80 /* RefPack magic with only four raw pixel bytes */
    };
    const uint32_t pixels[] = {0x10101010u, 0xfbfbfbfbu, 0, 0x80808080u};
    sc3k_sprite_t sprite;
    CHECK(sc3k_decode_sprite_blob(raw_sprite, sizeof raw_sprite, &sprite));
    const bool matches = sprite.width == 2 && sprite.height == 2 && sprite.format == 0x003 &&
                         sprite.rgba && memcmp(sprite.rgba, pixels, sizeof pixels) == 0;
    sc3k_sprite_free(&sprite);
    CHECK(matches);

    const struct {
        uint8_t bytes[44];
        size_t len;
        bool expected_open;
    } archives[] = {
        { /* Zero-sized entry at offset zero, followed by a terminator. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0},
            44, true
        },
        { /* Second entry starts at 24 and its payload overlaps it by one byte. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
             4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 43, 0, 0, 0, 1, 0, 0, 0},
            44, false
        },
        { /* Magic followed by only 19 of the 20 directory entry bytes. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 24, 0, 0, 0, 1, 0, 0},
            23, false
        }
    };
    for (size_t i = 0; i < sizeof archives / sizeof archives[0]; ++i) {
        const char *tmp_dir = getenv("TMPDIR");
        if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
        char path[4096];
        const int path_len = snprintf(path, sizeof path, "%s/sc3k_round1_ixf_XXXXXX", tmp_dir);
        CHECK(path_len >= 0 && (size_t)path_len < sizeof path);
        const int fd = mkstemp(path);
        CHECK(fd >= 0);
        const bool written = write(fd, archives[i].bytes, archives[i].len) == (ssize_t)archives[i].len;
        const bool closed = close(fd) == 0;
        sc3k_archive_t archive = {0};
        const bool opened = written && closed && sc3k_archive_open(&archive, path);
        const bool index_ok = opened
            ? archive.entry_count == 1 && archive.entries &&
              archive.entries[0].type_id == 1 && archive.entries[0].instance_id == 2 &&
              archive.entries[0].group_id == 3 && archive.entries[0].offset == 0 &&
              archive.entries[0].size == 0
            : !archive.mapping && !archive.mapping_size && !archive.entries && !archive.entry_count;
        sc3k_archive_close(&archive);
        const bool removed = unlink(path) == 0;
        CHECK(written && closed && removed);
        CHECK(opened == archives[i].expected_open);
        CHECK(index_ok);
    }
    return true;
}

static bool test_ui_bitmaps(void)
{
    const uint8_t rgb565[] = {
        2, 0, 0, 0, 0, 0, 0, 0,
        2, 0, 0, 0, 2, 0, 0, 0, 7, 0, 0, 0, 19, 0, 0, 0,
        0x10, 0xfb, 0, 0, 8, 0xe1, 0x1f, 0xf8, 0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00, 0xfc
    };
    const uint8_t grayscale[] = {
        2, 0, 0, 0, 0, 0, 0, 0,
        3, 0, 0, 0, 1, 0, 0, 0, 3, 0, 0, 0, 7, 0, 0, 0,
        0x00, 0x80, 0xff
    };
    const uint32_t colors[] = {0u, 0xff0000ffu, 0xff00ff00u, 0xffff0000u};
    const uint32_t shades[] = {0u, 0x80808080u, 0xffffffffu};
    sc3k_sprite_t sprite;

    CHECK(sc3k_decode_sprite_blob(rgb565, sizeof rgb565, &sprite));
    bool matches = sprite.width == 2 && sprite.height == 2 && sprite.format == 2 &&
                   memcmp(sprite.rgba, colors, sizeof colors) == 0;
    sc3k_sprite_free(&sprite);
    CHECK(matches);

    CHECK(sc3k_decode_sprite_blob(grayscale, sizeof grayscale, &sprite));
    matches = sprite.width == 3 && sprite.height == 1 && sprite.format == 2 &&
              memcmp(sprite.rgba, shades, sizeof shades) == 0;
    sc3k_sprite_free(&sprite);
    CHECK(matches);
    return true;
}

static bool test_ui_bitmap_assets(void)
{
    const char *data_dir = "/srv/storage/games/simcity-3000-unlimited";
    if (access(data_dir, R_OK | X_OK) != 0)
        return true;

    sc3k_assets_t *assets = sc3k_assets_open(data_dir);
    CHECK(assets);
    const sc3k_sprite_t *first = sc3k_assets_get_sprite_tgi(assets, 0x01024768u, 0x62b9da24u, 0x82790741u);
    const sc3k_sprite_t *second = sc3k_assets_get_sprite_tgi(assets, 0x02f78c6du, 0x62b9da24u, 0x0000ffffu);
    const bool first_matches = first && first->width == 824 && first->height == 64;
    const bool second_matches = second && second->width == 96 && second->height == 417;
    sc3k_assets_close(assets);
    CHECK(first_matches);
    CHECK(second_matches);
    return true;
}

static bool valid_sprite(const sc3k_sprite_t *sprite)
{
    if (!sprite || !sprite->width || !sprite->height || !sprite->rgba)
        return false;
    for (size_t i = 0; i < (size_t)sprite->width * sprite->height; ++i)
        if (sprite->rgba[i] != 0)
            return true;
    return false;
}

static bool test_assets(sc3k_assets_t *assets, const char *data_dir)
{
    static const struct { uint32_t type, instance, format; } sprites[] = {
        {0x2, 0x900000, 0}, {0x5, 0x1d0000, 0},
        {0x9, 0x1b850000, 0}, {0x10, 0xdfdf0021, 0x3},
        {0x10004856, 0x48561001, 0x105}
    };
    static const uint16_t occupants[] = {0x1d, 0x0d, 0x2d36};
    static const struct { uint16_t id; uint8_t x, z; } footprints[] = {
        {0xd, 1, 1}, {0x8c, 2, 2}, {0x2713, 3, 3}, {0xfa5, 3, 3}
    };
    char path[4096];
    sc3k_archive_t archive = {0};
    bool found = false;

    for (size_t i = 0; i < sizeof sprites / sizeof sprites[0]; ++i) {
        const sc3k_sprite_t *s = sc3k_assets_get_sprite_tgi(assets, sprites[i].type, 0, sprites[i].instance);
        CHECK(valid_sprite(s));
        CHECK(!sprites[i].format || s->format == sprites[i].format);
    }
    for (size_t i = 0; i < sizeof occupants / sizeof occupants[0]; ++i)
        for (uint8_t zoom = 0; zoom < 5; ++zoom)
            for (uint8_t rot = 0; rot < 4; ++rot)
                CHECK(valid_sprite(sc3k_assets_get_occupant_sprite(assets, occupants[i], zoom, rot)));

    const sc3k_sprite_t *s = sc3k_assets_get_occupant_sprite(assets, 0x8c, 3, 0);
    CHECK(s && s->origin_x == 0 && s->origin_y == 78);
    s = sc3k_assets_get_occupant_sprite(assets, 0x6, 3, 0);
    CHECK(s && s->origin_x == -23 && s->origin_y == 18);

    const sc3k_sprite_t *s3 = sc3k_assets_get_occupant_sprite(assets, 0xd, 3, 0);
    const sc3k_sprite_t *s4 = sc3k_assets_get_occupant_sprite(assets, 0xd, 4, 0);
    CHECK(s3 && s4);
    CHECK(s4->width == s3->width * 2 && s4->height == s3->height * 2);
    CHECK(s4->origin_x == s3->origin_x * 2 && s4->origin_y == s3->origin_y * 2);

    for (size_t i = 0; i < sizeof footprints / sizeof footprints[0]; ++i) {
        uint8_t tx, tz;
        sc3k_assets_get_occupant_footprint(assets, footprints[i].id, &tx, &tz);
        CHECK(tx == footprints[i].x && tz == footprints[i].z);
    }

    const uint32_t *palette = sc3k_assets_get_land_palette(assets, 1);
    CHECK(palette);
    const size_t palette_indices[] = {0, 384 * 32 + 24};
    for (size_t i = 0; i < sizeof palette_indices / sizeof palette_indices[0]; ++i) {
        uint32_t px = palette[palette_indices[i]];
        CHECK((px & 0xff000000u) == 0xff000000u);
        CHECK((px & 0x00ff0000u) && (px & 0x0000ff00u) && (px & 0x000000ffu));
    }

    CHECK(snprintf(path, sizeof path, "%s/Apps/Res/Sprites/00000010_Smoke.DAT", data_dir) < (int)sizeof path);
    CHECK(sc3k_archive_open(&archive, path));
    for (size_t i = 0; i < archive.entry_count && !found; ++i) {
        const sc3k_tgi_entry_t *e = &archive.entries[i];
        const sc3k_sprite_t *s = sc3k_assets_get_sprite_tgi(assets, e->type_id, e->group_id, e->instance_id);
        if (s && s->format == 0x107 && valid_sprite(s))
            found = true;
    }
    sc3k_archive_close(&archive);
    CHECK(found);
    return true;
}

static bool test_cities(const char *data_dir, sc3k_city_state_t *state, sc3k_world_meta_t *meta)
{
    static const struct { const char *file, *name; unsigned size; int64_t population; } cities[] = {
        {"Berlin, Germany.sc3", "Berlin", 256, 794278},
        {"Mount Herrang.sc3", "Mount Herrang", 128, 23164},
        {"Roadless Paradise.sc3", "Roadless Paradise", 192, 0},
        {"Liverpool, England.sc3", NULL, 192, 0}
    };
    char path[4096], name[256];
    uint32_t year;
    int64_t population;
    for (size_t i = 0; i < sizeof cities / sizeof cities[0]; ++i) {
        CHECK(snprintf(path, sizeof path, "%s/Cities/%s", data_dir, cities[i].file) < (int)sizeof path);
        CHECK(sc3k_load_sc3_city_meta(path, state, meta, name, sizeof name, &year, &population));
        CHECK(meta->active_map_size == cities[i].size);
        if (cities[i].name) {
            CHECK(strcmp(name, cities[i].name) == 0);
            CHECK(population == cities[i].population);
        }
        if (i == 0) {
            size_t buildings = 0, roads = 0, pipes = 0, water = 0;
            unsigned min_height = 255, max_height = 0;
            CHECK(meta->ruleset == SC3K_RULESET_CLASSIC_3000);
            CHECK(year == 2067 && meta->players[0].treasury_simoleons == 117006);
            for (size_t y = 0; y < 256; ++y) {
                for (size_t x = 0; x < 256; ++x) {
                    unsigned h = state->terrain_height[y][x];
                    if (h < min_height) min_height = h;
                    if (h > max_height) max_height = h;
                    buildings += state->building_id[y][x] != 0;
                    roads += state->road_flags[y][x] != 0;
                    pipes += (state->utility_mask[y][x] & 7u) != 0;
                    water += (state->utility_mask[y][x] & SC3K_UTILITY_WATER_TILE) != 0;
                }
            }
            CHECK(buildings && roads && pipes && water);
            CHECK(min_height < max_height && max_height <= 255);
        }
    }
    return true;
}

static bool test_city_info_and_economy(const char *data_dir, sc3k_city_state_t *state,
                                       sc3k_city_state_t *state2, sc3k_world_meta_t *meta)
{
    char num_buf[64];
    sc3k_format_i64_commas(0, num_buf, sizeof num_buf);
    CHECK(strcmp(num_buf, "0") == 0);
    sc3k_format_i64_commas(794278, num_buf, sizeof num_buf);
    CHECK(strcmp(num_buf, "794,278") == 0);
    sc3k_format_i64_commas(-162, num_buf, sizeof num_buf);
    CHECK(strcmp(num_buf, "-162") == 0);
    sc3k_format_i64_commas(1000000, num_buf, sizeof num_buf);
    CHECK(strcmp(num_buf, "1,000,000") == 0);

    char path[4096], date_buf[32];
    sc3k_city_info_t info;

    CHECK(snprintf(path, sizeof path, "%s/Cities/Berlin, Germany.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    CHECK(strcmp(info.city_name, "Berlin") == 0);
    CHECK(strcmp(info.mayor_name, "Defacto") == 0);
    CHECK(info.year == 2067 && info.day_of_year == 40 && info.population == 794278);
    CHECK(info.monthly_tax_income == 10324 && info.monthly_dept_expense == 8664);
    CHECK(info.monthly_non_tax_income == 2371 && info.monthly_other_expense == 3796);
    CHECK(info.initial_ytd_cashflow == 257 && sc3k_sim_get_classic_ytd_c(meta) == 257);
    CHECK(meta->players[0].demand_res > 40 && meta->players[0].demand_com > 30 &&
          meta->players[0].demand_ind < -50);
    CHECK(info.initial_sim_pop > 0 && sc3k_display_population(&info, state, meta) == 794278);
    sc3k_format_calendar_date(info.year, info.day_of_year, 0, date_buf, sizeof date_buf);
    CHECK(strcmp(date_buf, "2/9/2067") == 0);
    sc3k_format_calendar_date(info.year, info.day_of_year, 1, date_buf, sizeof date_buf);
    CHECK(strcmp(date_buf, "2/10/2067") == 0);
    CHECK(meta->players[0].treasury_simoleons == 117006);
    CHECK(meta->players[0].taxes.res_low == 2 && meta->players[0].taxes.com_svc_low == 3 &&
          meta->players[0].taxes.ind_mfg == 3);

    size_t rci_buildings = 0, footprints = 0, zone_on_roads = 0;
    for (size_t y = 0; y < 256; ++y) {
        for (size_t x = 0; x < 256; ++x) {
            unsigned zone = state->zone_type[y][x];
            unsigned id = state->building_id[y][x];
            rci_buildings += (zone >= 1 && zone <= 3 && id >= 0x0010u);
            footprints += (zone == SC3K_ZONE_FOOTPRINT);
            zone_on_roads += (zone >= 1 && zone <= 3 && state->road_flags[y][x] != 0);
        }
    }
    CHECK(rci_buildings > 9000 && footprints > 5000 && zone_on_roads == 0 &&
          state->built_month_stamp[128][128] == UINT16_MAX);

    uint64_t berlin_h0 = sc3k_sim_hash_state(state, meta);
    sc3k_world_meta_t *meta2 = aligned_alloc(alignof(sc3k_world_meta_t), sizeof *meta2);
    CHECK(meta2 != NULL);
    if (meta2) {
        char other_path[4096];
        int path_len = snprintf(other_path, sizeof other_path, "%s/Cities/Mount Herrang.sc3", data_dir);
        bool path_valid = path_len >= 0 && (size_t)path_len < sizeof other_path;
        bool loaded = path_valid && sc3k_load_sc3_city_info(other_path, state2, meta2, NULL);
        bool different_seed = loaded && meta->global_seed != meta2->global_seed;
        bool berlin_unchanged = sc3k_sim_hash_state(state, meta) == berlin_h0;
        bool same_loaded = sc3k_load_sc3_city_info(path, state2, meta2, NULL);
        bool same_seed = same_loaded && meta2->global_seed == meta->global_seed;
        bool same_hash = same_loaded && sc3k_sim_hash_state(state2, meta2) == berlin_h0;
        sc3k_sim_reset_classic_budget_c(meta2);
        bool reset_isolated = same_loaded && sc3k_sim_hash_state(state2, meta2) != berlin_h0;
        bool berlin_still_unchanged = sc3k_sim_hash_state(state, meta) == berlin_h0;
        CHECK(path_valid);
        CHECK(loaded);
        CHECK(different_seed);
        CHECK(berlin_unchanged);
        CHECK(same_loaded);
        CHECK(same_seed);
        CHECK(same_hash);
        CHECK(reset_isolated);
        CHECK(berlin_still_unchanged);

        *meta2 = *meta;
        bool copy_hash = sc3k_sim_hash_state(state, meta2) == berlin_h0;
        sc3k_sim_reset_classic_budget_c(meta2);
        bool copy_reset_isolated = sc3k_sim_hash_state(state, meta2) != berlin_h0;
        bool berlin_after_copy_reset = sc3k_sim_hash_state(state, meta) == berlin_h0;
        CHECK(copy_hash);
        CHECK(copy_reset_isolated);
        CHECK(berlin_after_copy_reset);

        *meta2 = *meta;
        meta2->pad = 0xC2u;
        CHECK(sc3k_sim_get_classic_ytd_c(meta2) == 0 && sc3k_sim_hash_state(state, meta2) != berlin_h0);
        sc3k_sim_reset_classic_budget_c(meta2);
        bool high_ok = sc3k_sim_set_classic_budget_c(meta2, UINT32_MAX, UINT32_MAX, UINT32_MAX,
                                                     7, 7, 7, 0, 0, 0,
                                                     INT64_C(50000000000), INT64_C(900000000000), 0);
        CHECK(high_ok && meta2->pad == 0xC4u &&
              sc3k_sim_get_classic_ytd_c(meta2) == INT64_C(900000000000));
        sc3k_sim_reset_classic_budget_c(meta2);
        bool rejected_ok = sc3k_sim_set_classic_budget_c(meta2, UINT64_C(0x100000000), 0, 0,
                                                         7, 7, 7, 0, 0, 0, 0, 0, 0);
        CHECK(!rejected_ok && meta2->pad == 0u);

        if (path_valid) {
            sc3k_world_meta_t *metas[70] = {0};
            bool alloc_ok = true, all_loaded = true, all_same_hash = true;
            uint64_t mh_h0 = 0;
            for (size_t i = 0; i < 70; ++i) {
                metas[i] = aligned_alloc(alignof(sc3k_world_meta_t), sizeof *metas[i]);
                if (!metas[i]) {
                    alloc_ok = false;
                    break;
                }
                if (!sc3k_load_sc3_city_info(other_path, state2, metas[i], NULL)) {
                    all_loaded = false;
                    break;
                }
                uint64_t h = sc3k_sim_hash_state(state2, metas[i]);
                if (i == 0) mh_h0 = h;
                else if (h != mh_h0) all_same_hash = false;
            }
            for (size_t i = 0; i < 70; ++i)
                free(metas[i]);
            CHECK(alloc_ok && all_loaded && all_same_hash);
        }
        free(meta2);
    }

    sc3k_sim_step_tick(state, state2, meta);
    CHECK(meta->current_tick == 1 && meta->current_month_index == 0);
    CHECK(meta->players[0].treasury_simoleons == 117006);
    CHECK(sc3k_sim_get_classic_ytd_c(meta) == 257);
    int64_t pop1 = sc3k_display_population(&info, state2, meta);
    CHECK(pop1 >= 775000 && pop1 <= 800000);
    size_t powered_watered = 0;
    for (size_t y = 0; y < 256; ++y) {
        for (size_t x = 0; x < 256; ++x) {
            unsigned zone = state2->zone_type[y][x];
            unsigned id = state2->building_id[y][x];
            powered_watered += (zone >= 1 && zone <= 3 && id >= 0x0010u &&
                                (state2->utility_mask[y][x] & 3u) == 3u);
        }
    }
    CHECK(powered_watered > 9900);

    sc3k_city_state_t *front = state2, *back = state;
    for (unsigned tick = 1; tick < 326; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
        if (meta->current_tick == 19) {
            CHECK(meta->current_month_index == 0 && meta->players[0].treasury_simoleons == 117006);
            CHECK(sc3k_sim_get_classic_ytd_c(meta) == 257);
        } else if (meta->current_tick == 20) {
            CHECK(meta->current_month_index == 1 && meta->players[0].treasury_simoleons == 117006);
            CHECK(sc3k_sim_get_classic_ytd_c(meta) >= 300 && sc3k_sim_get_classic_ytd_c(meta) <= 650);
            CHECK(meta->players[0].demand_res > 0 && meta->players[0].demand_com > 0 &&
                  meta->players[0].demand_ind < 0);
        } else if (meta->current_tick == 30) {
            int64_t pop30 = sc3k_display_population(&info, front, meta);
            CHECK(pop30 >= 775000 && pop30 <= 800000);
        } else if (meta->current_tick == 325) {
            CHECK(meta->current_month_index == 10 && meta->players[0].treasury_simoleons == 117006);
        }
    }
    CHECK(meta->current_tick == 326 && meta->current_month_index == 11);
    CHECK(sc3k_sim_get_classic_ytd_c(meta) == 0);
    CHECK(meta->players[0].treasury_simoleons >= 117006 + 500 &&
          meta->players[0].treasury_simoleons <= 117006 + 3500);

    memset(front->building_id, 0, sizeof front->building_id);
    CHECK(sc3k_display_population(&info, front, meta) == 0);

    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    int d0 = meta->players[0].demand_res;
    meta->players[0].taxes.res_low = 4;
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 20; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
    }
    CHECK(meta->current_tick == 20 && sc3k_sim_get_classic_ytd_c(meta) > 5000 &&
          meta->players[0].demand_res < d0);

    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    bool found_empty = false;
    for (unsigned y = 0; y < meta->active_map_size && !found_empty; ++y) {
        for (unsigned x = 0; x < meta->active_map_size; ++x) {
            if (state->zone_type[y][x] == 0 && state->building_id[y][x] == 0 &&
                state->road_flags[y][x] == 0 && (state->utility_mask[y][x] & 0x30) == 0 &&
                state->cadastral_status[y / 64][x / 64] == SC3K_CHUNK_OWNED_ACTIVE) {
                sc3k_tool_command_t cmd = {.cmd_kind = SC3K_CMD_BUILD_LINE, .tool_subtype = 1,
                                           .start_x = x, .end_x = x, .start_y = y, .end_y = y};
                CHECK(sc3k_sim_apply_command(state, meta, &cmd) >= 0);
                cmd.cmd_kind = SC3K_CMD_BULLDOZE_RECT;
                cmd.tool_subtype = 0;
                CHECK(sc3k_sim_apply_command(state, meta, &cmd) == 10);
                found_empty = true;
                break;
            }
        }
    }
    CHECK(found_empty);

    CHECK(snprintf(path, sizeof path, "%s/Cities/Mount Herrang.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    CHECK(strcmp(info.mayor_name, "Leif Westerlund") == 0);
    CHECK(info.year == 2007 && info.day_of_year == 358);
    CHECK(info.monthly_tax_income == 686 && info.monthly_dept_expense == 275);
    CHECK(meta->players[0].taxes.res_low == 7 && meta->players[0].taxes.com_svc_low == 7 &&
          meta->players[0].taxes.ind_mfg == 7);
    CHECK(meta->players[0].treasury_simoleons == 57766 && sc3k_sim_get_classic_ytd_c(meta) == 4789);
    CHECK(meta->players[0].demand_res > 50 && meta->players[0].demand_ind < 0);
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 8; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
        if (meta->current_tick == 7)
            CHECK(meta->players[0].treasury_simoleons == 57766);
    }
    CHECK(meta->current_tick == 8 && sc3k_sim_get_classic_ytd_c(meta) == 0);
    CHECK(meta->players[0].treasury_simoleons >= 57766 + 5050 &&
          meta->players[0].treasury_simoleons <= 57766 + 5350);

    CHECK(snprintf(path, sizeof path, "%s/Cities/Roadless Paradise.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    CHECK(strcmp(info.mayor_name, "Gaspard de la Nuit") == 0);
    CHECK(info.year == 2000 && info.day_of_year == 1);
    CHECK(info.monthly_tax_income == 0 && info.monthly_dept_expense == 162);
    CHECK(meta->players[0].taxes.res_low == 7);
    CHECK(meta->players[0].treasury_simoleons == 24835 && sc3k_sim_get_classic_ytd_c(meta) == 0);
    CHECK(meta->players[0].demand_res == 0 && meta->players[0].demand_com == 0 &&
          meta->players[0].demand_ind == 0);
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 365; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
        if (meta->current_tick == 31) {
            CHECK(meta->players[0].treasury_simoleons == 24835);
            CHECK(sc3k_sim_get_classic_ytd_c(meta) == -162);
        }
    }
    CHECK(meta->current_tick == 365 && meta->players[0].treasury_simoleons == 22891);
    CHECK(sc3k_sim_get_classic_ytd_c(meta) == 0);

    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    bool found_patch = false;
    for (unsigned y = 0; y < meta->active_map_size && !found_patch; ++y) {
        for (unsigned x = 0; x + 2 < meta->active_map_size && !found_patch; ++x) {
            bool empty = true;
            for (unsigned tx = x; tx <= x + 2; ++tx) {
                if (state->cadastral_status[y / 64][tx / 64] != SC3K_CHUNK_OWNED_ACTIVE ||
                    (state->utility_mask[y][tx] & 0x30) != 0 || state->building_id[y][tx] != 0 ||
                    state->road_flags[y][tx] != 0 || state->zone_type[y][tx] != 0)
                    empty = false;
            }
            if (empty) {
                sc3k_tool_command_t cmd = {.cmd_kind = SC3K_CMD_PLACE_BUILDING, .tool_subtype = 0x3001,
                                           .start_x = x, .end_x = x, .start_y = y, .end_y = y};
                CHECK(sc3k_sim_apply_command(state, meta, &cmd) >= 0);
                cmd.cmd_kind = SC3K_CMD_PAINT_RECT;
                cmd.tool_subtype = 1;
                cmd.start_x = cmd.end_x = x + 1;
                CHECK(sc3k_sim_apply_command(state, meta, &cmd) >= 0);
                cmd.cmd_kind = SC3K_CMD_BUILD_LINE;
                cmd.start_x = cmd.end_x = x + 2;
                CHECK(sc3k_sim_apply_command(state, meta, &cmd) >= 0);
                found_patch = true;
            }
        }
    }
    CHECK(found_patch);
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 62; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
    }
    CHECK(meta->players[0].demand_res > 0);

    CHECK(snprintf(path, sizeof path, "%s/Cities/London, England.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    CHECK(info.monthly_other_expense == 3148 && info.monthly_non_tax_income == 1116);
    CHECK(info.initial_ytd_cashflow == -4053);
    CHECK(snprintf(path, sizeof path, "%s/Cities/Berlin, Germany.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    CHECK(meta->players[0].treasury_simoleons == 117006 && sc3k_sim_get_classic_ytd_c(meta) == 257);
    sc3k_player_attach_req_t attach_req = {
        .joining_player_slot = 1,
        .target_neighbor_slot = 0,
        .attach_direction = SC3K_ATTACH_EAST,
        .initial_span_chunks = 1
    };
    CHECK(sc3k_cadastral_attach_player(state, meta, &attach_req));
    CHECK(meta->players[0].treasury_simoleons == 117263 && sc3k_sim_get_classic_ytd_c(meta) == 0);
    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    sc3k_sim_reset_classic_budget_c(meta);
    uint64_t sim_r = 0, sim_c = 0, sim_i = 0;
    sc3k_calc_zone_census(state, meta, &sim_r, &sim_c, &sim_i);
    uint8_t payload[28] = {0};
    const uint64_t values[] = {4935, 3881, 1508, sim_r / 100, sim_c / 100, sim_i / 100,
                               8664, 2 | (3 << 5) | (3 << 10)};
    const unsigned offsets[] = {0, 4, 8, 12, 15, 18, 21, 26};
    const unsigned widths[] = {4, 4, 4, 3, 3, 3, 5, 2};
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned j = 0; j < widths[i]; ++j)
            payload[offsets[i] + j] = (uint8_t)(values[i] >> (8 * j));
    for (unsigned i = 0; i < 7; ++i) {
        meta->players[i + 1].taxes.pad[0] = payload[4 * i];
        meta->players[i + 1].taxes.pad[1] = payload[4 * i + 1];
        meta->players[i + 1].pad[0] = payload[4 * i + 2];
        meta->players[i + 1].pad[1] = payload[4 * i + 3];
    }
    meta->pad = 0xC3u;
    CHECK(sc3k_sim_get_classic_ytd_c(meta) == 0);
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 31; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
    }
    int64_t ytd = sc3k_sim_get_classic_ytd_c(meta);
    CHECK(meta->pad == 0xC4u && meta->players[0].treasury_simoleons == 117006 &&
          ytd >= 1500 && ytd <= 1850);

    CHECK(sc3k_load_sc3_city_info(path, state, meta, &info) && info.valid);
    meta->players[0].taxes.res_low = 18;
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 180; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
    }
    CHECK(meta->players[0].demand_res < -30 && sc3k_display_population(&info, front, meta) < 794278);
    return true;
}

int main(int argc, char **argv)
{
    const char *data_dir = argc > 1 ? argv[1] : "/srv/storage/games/simcity-3000-unlimited";
    char path[4096];
    struct stat st;
    sc3k_assets_t *assets = NULL;
    sc3k_city_state_t *state = NULL;
    sc3k_city_state_t *state2 = NULL;
    sc3k_world_meta_t *meta = NULL;
    bool passed;

    adainit();
    passed = test_codecs() && test_round1_malformed_inputs() &&
             test_ui_bitmaps() && test_ui_bitmap_assets();
    if (passed && snprintf(path, sizeof path, "%s/Apps/Res", data_dir) >= (int)sizeof path)
        passed = false;
    if (passed && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        assets = sc3k_assets_open(data_dir);
        state = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state);
        state2 = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state2);
        meta = aligned_alloc(alignof(sc3k_world_meta_t), sizeof *meta);
        if (!assets || !state || !state2 || !meta) {
            fputs("Unable to open assets or allocate city buffers\n", stderr);
            passed = false;
        } else {
            passed = test_assets(assets, data_dir) && test_cities(data_dir, state, meta) &&
                     test_city_info_and_economy(data_dir, state, state2, meta);
        }
    } else if (passed) {
        fprintf(stderr, "Skipping real data tests: %s/Apps/Res unavailable\n", data_dir);
    }
    if (assets) sc3k_assets_close(assets);
    free(meta);
    free(state2);
    free(state);
    adafinal();
    return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
