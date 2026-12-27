#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | ((uint32_t)le16(p + 2) << 16);
}

void sc3k_archive_close(sc3k_archive_t *archive)
{
    if (!archive)
        return;
    if (archive->mapping_size)
        munmap((void *)archive->mapping, archive->mapping_size);
    free(archive->entries);
    *archive = (sc3k_archive_t){0};
}

static bool read_index(sc3k_archive_t *archive)
{
    const size_t size = archive->mapping_size;
    size_t limit = size;
    size_t capacity = 0;
    if (le32(archive->mapping) != 0x80c381d7u)
        return false;

    for (size_t pos = 4; pos < limit; pos += 20) {
        if (limit - pos < 20) return false;
        const uint8_t *p = archive->mapping + pos;
        sc3k_tgi_entry_t entry = {
            .type_id = le32(p),
            .instance_id = le32(p + 4),
            .group_id = le32(p + 8),
            .offset = le32(p + 12),
            .size = le32(p + 16)
        };
        if (!(entry.type_id | entry.instance_id | entry.group_id | entry.offset | entry.size))
            break;
        if (entry.type_id == UINT32_MAX && entry.instance_id == UINT32_MAX &&
            entry.group_id == UINT32_MAX && entry.offset == UINT32_MAX &&
            entry.size == UINT32_MAX)
            continue;
        if ((entry.size && entry.offset < pos + 20) || entry.offset > size || entry.size > size - entry.offset)
            return false;
        if (entry.size && entry.offset < limit)
            limit = entry.offset;
        if (archive->entry_count == capacity) {
            if (capacity > SIZE_MAX / sizeof(entry) / 2)
                return false;
            capacity = capacity ? capacity * 2 : 32;
            void *entries = realloc(archive->entries, capacity * sizeof(entry));
            if (!entries)
                return false;
            archive->entries = entries;
        }
        archive->entries[archive->entry_count++] = entry;
    }
    return true;
}

bool sc3k_archive_open(sc3k_archive_t *archive, const char *path)
{
    if (!archive)
        return false;
    *archive = (sc3k_archive_t){0};
    if (!path)
        return false;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 4 ||
        (uintmax_t)st.st_size > SIZE_MAX) {
        close(fd);
        return false;
    }
    size_t size = (size_t)st.st_size;
    void *mapping = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    int map_error = errno;
    close(fd);
    if (mapping == MAP_FAILED) {
        errno = map_error;
        return false;
    }
    archive->mapping = mapping;
    archive->mapping_size = size;
    errno = 0;
    if (!read_index(archive)) {
        int error = errno;
        sc3k_archive_close(archive);
        errno = error ? error : EINVAL;
        return false;
    }
    return true;
}

typedef struct archive_node {
    sc3k_archive_t archive;
    struct archive_node *next;
    bool occ_attrib;
} archive_node_t;

typedef struct {
    uint32_t type, instance;
    bool scale_2x;
} sprite_ref_t;

static sc3k_sprite_t sprite_decode_failed;

typedef struct {
    const sc3k_tgi_entry_t *entry;
    const uint8_t *data;
    _Atomic(sc3k_sprite_t *) sprite;
    _Atomic(sc3k_sprite_t *) sprite_2x;
} asset_slot_t;

enum { ZOOMS = 5, ROTATIONS = 4, VIEWS = ZOOMS * ROTATIONS };

typedef struct {
    uint32_t type, group;
    uint16_t id;
} alias_target_t;

enum { MAX_ALIAS_HOPS = 8 };

typedef struct {
    uint16_t id;
    char name[128];
    uint8_t tx, tz;
    int32_t cost;
} landmark_t;

typedef struct {
    uint16_t rci[3][3][4][3][16];
    uint8_t rci_count[3][3][4][3];
    uint16_t trees[32];
    uint8_t tree_count;
    landmark_t landmarks[32];
    uint8_t landmark_count;
} occ_catalog_t;

typedef struct {
    sc3k_archive_t archive;
    uint16_t occ_id;
    uint8_t tiles;
    uint32_t category;
    char name[64], author[48], filename[48];
    sc3k_sprite_t *thumb, *raw_views[ROTATIONS], *sprites[ZOOMS][ROTATIONS];
    _Atomic(const sc3k_sprite_t *) cached[ZOOMS][ROTATIONS];
    bool thumb_tried, sprite_tried[ROTATIONS];
} custom_bld_t;

struct sc3k_assets {
    archive_node_t *archives;
    asset_slot_t *slots;
    size_t capacity;
    sprite_ref_t *occupants[UINT16_MAX + 1u];
    uint8_t occ_tileset[UINT16_MAX + 1u];
    alias_target_t sprite_alias[UINT16_MAX + 1u];
    _Atomic(const sc3k_sprite_t *) *alias_cache[UINT16_MAX + 1u];
    _Atomic(_Atomic(const sc3k_sprite_t *) *) occ_direct_cache[UINT16_MAX + 1u];
    uint8_t footprint[UINT16_MAX + 1u];
    occ_catalog_t catalog;
    custom_bld_t custom_blds[SC3K_MAX_CUSTOM_BLDS];
    size_t custom_bld_count;
    uint32_t *palettes[5];
    uint32_t palette_ids[5];
    pthread_mutex_t sprite_mu;
    bool sprite_mu_init;
    uint64_t hash_k0, hash_k1;
};

static bool has_occ_sprite(const sc3k_assets_t *assets, uint16_t occ)
{
    return assets->occupants[occ] != NULL || assets->sprite_alias[occ].id != 0;
}

static unsigned catalog_density(uint16_t occ);

static void catalog_rci(sc3k_assets_t *assets, uint16_t occ, unsigned zone)
{
    if (!has_occ_sprite(assets, occ))
        return;
    for (unsigned i = 0; i < assets->catalog.landmark_count; ++i)
        if (assets->catalog.landmarks[i].id == occ)
            return;
    uint8_t tx, tz;
    sc3k_assets_get_occupant_footprint(assets, occ, &tx, &tz);
    if (tx > 4 || tz > 4)
        return;
    unsigned size = tx > tz ? tx : tz;
    if (size < 1)
        size = 1;
    unsigned density = catalog_density(occ);
    unsigned tileset_idx = assets->occ_tileset[occ] ? assets->occ_tileset[occ] - 1u : 0u;
    uint8_t *count = &assets->catalog.rci_count[zone][density][size - 1][tileset_idx];
    if (*count < 16)
        assets->catalog.rci[zone][density][size - 1][tileset_idx][(*count)++] = occ;
}

static void catalog_landmark(sc3k_assets_t *assets, uint16_t occ, const char *name, int32_t cost)
{
    occ_catalog_t *catalog = &assets->catalog;
    if (catalog->landmark_count == 32 || !has_occ_sprite(assets, occ))
        return;
    landmark_t *entry = &catalog->landmarks[catalog->landmark_count++];
    entry->id = occ;
    if (!sc3k_assets_get_building_name(assets, occ, entry->name, sizeof(entry->name)))
        snprintf(entry->name, sizeof(entry->name), "%s", name);
    sc3k_assets_get_occupant_footprint(assets, occ, &entry->tx, &entry->tz);
    entry->cost = cost;
}

static void build_occ_catalog(sc3k_assets_t *assets)
{
    static const struct { uint16_t first, last; unsigned zone; } ranges[] = {
        {0x0070, 0x007b, 0}, {0x0bc0, 0x0eff, 0},
        {0x007c, 0x0083, 1}, {0x0f00, 0x12ff, 1},
        {0x0084, 0x008f, 2}, {0x1300, 0x16ff, 2}
    };
    static const struct { uint16_t id; const char *name; } rewards[] = {
        {0x00d6, "Mayor's House"}, {0x00d5, "City Hall"},
        {0x00d7, "Courthouse"}, {0x00d9, "Country Club"},
        {0x00da, "Stadium"}, {0x00db, "Stock Exchange"}, {0x00dc, "Space Port"}
    };
    for (unsigned occ = 6; occ <= 13; ++occ)
        if (has_occ_sprite(assets, (uint16_t)occ))
            assets->catalog.trees[assets->catalog.tree_count++] = (uint16_t)occ;
    for (size_t i = 0; i < sizeof(rewards) / sizeof(rewards[0]); ++i)
        catalog_landmark(assets, rewards[i].id, rewards[i].name, 0);
    for (unsigned occ = 0x2700; occ <= 0x273f && assets->catalog.landmark_count < 32; ++occ)
        if (has_occ_sprite(assets, (uint16_t)occ)) {
            char fallback[32];
            snprintf(fallback, sizeof(fallback), "Landmark 0x%04x", occ);
            catalog_landmark(assets, (uint16_t)occ, fallback, 1000);
        }
    for (size_t i = 0; i < sizeof(ranges) / sizeof(ranges[0]); ++i)
        for (unsigned occ = ranges[i].first; occ <= ranges[i].last; ++occ)
            catalog_rci(assets, (uint16_t)occ, ranges[i].zone);
}

static uint64_t rotl64(uint64_t x, unsigned n)
{
    return (x << n) | (x >> (64 - n));
}

static uint64_t siphash24_u64x2(uint64_t k0, uint64_t k1, uint64_t m0, uint64_t m1)
{
    uint64_t v0 = UINT64_C(0x736f6d6570736575) ^ k0;
    uint64_t v1 = UINT64_C(0x646f72616e646f6d) ^ k1;
    uint64_t v2 = UINT64_C(0x6c7967656e657261) ^ k0;
    uint64_t v3 = UINT64_C(0x7465646279746573) ^ k1;
#define SIPROUND() do { \
    v0 += v1; v1 = rotl64(v1, 13); v1 ^= v0; v0 = rotl64(v0, 32); \
    v2 += v3; v3 = rotl64(v3, 16); v3 ^= v2; \
    v0 += v3; v3 = rotl64(v3, 21); v3 ^= v0; \
    v2 += v1; v1 = rotl64(v1, 17); v1 ^= v2; v2 = rotl64(v2, 32); \
} while (0)
    v3 ^= m0; SIPROUND(); SIPROUND(); v0 ^= m0;
    v3 ^= m1; SIPROUND(); SIPROUND(); v0 ^= m1;
    uint64_t last = UINT64_C(16) << 56;
    v3 ^= last; SIPROUND(); SIPROUND(); v0 ^= last;
    v2 ^= 0xff; SIPROUND(); SIPROUND(); SIPROUND(); SIPROUND();
#undef SIPROUND
    return v0 ^ v1 ^ v2 ^ v3;
}

static asset_slot_t *find_slot(const sc3k_assets_t *assets, uint32_t type,
                               uint32_t group, uint32_t instance)
{
    uint64_t hash = siphash24_u64x2(assets->hash_k0, assets->hash_k1,
                                    ((uint64_t)type << 32) | group, instance);
    size_t mask = assets->capacity - 1;
    size_t index = hash & mask;
    for (;;) {
        asset_slot_t *slot = &assets->slots[index];
        const sc3k_tgi_entry_t *e = slot->entry;
        if (!e || (e->type_id == type && e->group_id == group && e->instance_id == instance))
            return slot;
        index = (index + 1) & mask;
    }
}

static bool build_index(sc3k_assets_t *assets, size_t count)
{
    size_t capacity = 16;
    while (count > capacity / 2) {
        if (capacity > SIZE_MAX / 2)
            return false;
        capacity *= 2;
    }
    assets->slots = calloc(capacity, sizeof(*assets->slots));
    if (!assets->slots)
        return false;
    assets->capacity = capacity;
    for (size_t i = 0; i < capacity; ++i) {
        atomic_init(&assets->slots[i].sprite, NULL);
        atomic_init(&assets->slots[i].sprite_2x, NULL);
    }
    // Archives are linked newest first. Keep the last resource in scan order.
    for (archive_node_t *node = assets->archives; node; node = node->next) {
        const sc3k_archive_t *archive = &node->archive;
        for (size_t i = archive->entry_count; i > 0; --i) {
            const sc3k_tgi_entry_t *e = &archive->entries[i - 1];
            asset_slot_t *slot = find_slot(assets, e->type_id, e->group_id, e->instance_id);
            if (!slot->entry) {
                slot->entry = e;
                slot->data = archive->mapping + e->offset;
            }
        }
    }
    return true;
}

static bool is_attrib(const char *name)
{
    return !strcasecmp(name, "CSATTRIB.IXF") || !strcasecmp(name, "CSAttrib_2.IXF") ||
           !strcasecmp(name, "CSAttrib_German.IXF") || !strcasecmp(name, "CSAttrib_Holidays.IXF");
}

static bool read_attrib(sc3k_assets_t *assets, const sc3k_archive_t *archive, uint8_t src_tileset)
{
    for (size_t i = 0; i < archive->entry_count; ++i) {
        const sc3k_tgi_entry_t *e = &archive->entries[i];
        const uint8_t *blob = archive->mapping + e->offset;
        if (e->size < 24 || memcmp(blob, "BIN\r", 4))
            continue;
        size_t count = le16(blob + 22);
        if (24 + count * 15 > e->size || e->instance_id > UINT16_MAX)
            continue;
        uint16_t occ = (uint16_t)e->instance_id;
        for (size_t j = 0; j < count; ++j) {
            size_t offset = 24 + j * 15;
            if (offset > e->size || e->size - offset < 15)
                continue;
            const uint8_t *record = blob + offset;
            unsigned view = le16(record);
            if (view >= VIEWS) {
                if (j >= VIEWS)
                    continue;
                view = (unsigned)j;
            }
            sprite_ref_t ref = {le32(record + 2), le32(record + 6),
                                (le32(record + 10) & 2u) != 0};
            if (!ref.type && !ref.instance)
                continue;
            if (!assets->occupants[occ]) {
                assets->occupants[occ] = calloc(VIEWS, sizeof(ref));
                if (!assets->occupants[occ])
                    return false;
            }
            if (!assets->occupants[occ][view].type && !assets->occupants[occ][view].instance) {
                assets->occupants[occ][view] = ref;
                if (!assets->occ_tileset[occ])
                    assets->occ_tileset[occ] = src_tileset;
            }
        }
    }
    return true;
}

static bool is_occ_attrib(const char *name)
{
    return !strcasecmp(name, "OccupantAttribs.IXF") ||
           !strcasecmp(name, "HOLIDAYF.IXF") ||
           !strcasecmp(name, "OccupantAttribs_2.IXF") ||
           !strcasecmp(name, "OccupantAttribs_German.IXF") ||
           !strcasecmp(name, "OccupantAttribs_Holidays.IXF");
}

static void read_occ_attrib(sc3k_assets_t *assets, const sc3k_archive_t *archive)
{
    static const uint8_t field[] = {0x66, 0, 0, 0, 3, 0, 3, 0};
    for (size_t i = 0; i < archive->entry_count; ++i) {
        const sc3k_tgi_entry_t *e = &archive->entries[i];
        const uint8_t *blob = archive->mapping + e->offset;
        if (e->instance_id > UINT16_MAX || e->size < 24 ||
            assets->footprint[e->instance_id] || memcmp(blob, "TKB1", 4))
            continue;
        // Variable-length, unpadded TKB1 strings can precede tag 0x66.
        for (size_t pos = 4; pos <= e->size - 20; ++pos) {
            if (memcmp(blob + pos, field, sizeof(field)))
                continue;
            uint32_t x = le32(blob + pos + 8), z = le32(blob + pos + 16);
            x = x < 1 ? 1 : x > 15 ? 15 : x;
            z = z < 1 ? 1 : z > 15 ? 15 : z;
            assets->footprint[e->instance_id] = (uint8_t)(x | (z << 4));
            break;
        }
    }
}

static size_t tkb1_elem_size(uint16_t type)
{
    switch (type) {
    case 1: case 11: return 1;
    case 2: return 2;
    case 3: case 4: case 5: case 6: case 9: case 10: return 4;
    case 8: return 12;
    default: return 0;
    }
}

static bool extract_sprite_alias(const uint8_t *blob, size_t size, uint32_t *out_type,
                                 uint32_t *out_group, uint16_t *out_instance)
{
    if (size < 4 || memcmp(blob, "TKB1", 4))
        return false;
    bool has_alias = false;
    uint32_t alias_rt = 0, alias_rg = 0, alias_id = 0;
    size_t pos = 4;
    while (size - pos >= 8) {
        uint32_t tag = le32(blob + pos);
        uint16_t type = le16(blob + pos + 4), count = le16(blob + pos + 6);
        pos += 8;
        if (type == 7) {
            for (size_t i = 0; i < count; ++i) {
                if (size - pos < 4)
                    return false;
                uint32_t len = le32(blob + pos);
                pos += 4;
                if (len > size - pos)
                    return false;
                pos += len;
            }
        } else {
            size_t elem = tkb1_elem_size(type);
            if (!elem || count > (size - pos) / elem)
                return false;
            /* SC3K tag 0x67 maps an occupant to a single CSAttrib (group, type, id) target. */
            if (tag == 0x67u && type == 8 && count == 1 && !has_alias) {
                uint32_t rt = le32(blob + pos), rg = le32(blob + pos + 4);
                uint32_t aid = le32(blob + pos + 8);
                if ((rt == 0x6300u || rt == 0x6301u) && rg && aid && aid <= UINT16_MAX) {
                    alias_rt = rt; alias_rg = rg; alias_id = aid;
                    has_alias = true;
                }
            }
            pos += (size_t)count * elem;
        }
    }
    if (pos != size || !has_alias)
        return false;
    *out_type = alias_rg;
    *out_group = alias_rt;
    *out_instance = (uint16_t)alias_id;
    return true;
}

static bool is_occ_attrib_tgi(uint32_t type, uint32_t group)
{
    /* SC3K occupant TKB1 types share a single 16-bit occupant ID namespace:
       buildings (0x207edc0e/0x220055e1), networks (0xe223741f), flora (0xffd30c03). */
    return (type == 0x57eu &&
            (group == 0x207edc0eu || group == 0x220055e1u || group == 0xe223741fu)) ||
           (type == 0xa317745fu && group == 0xe223741fu) ||
           (type == 0x80f48961u && group == 0xffd30c03u);
}

static bool resolve_sprite_aliases(sc3k_assets_t *assets)
{
    for (archive_node_t *node = assets->archives; node; node = node->next) {
        if (!node->occ_attrib)
            continue;
        const sc3k_archive_t *archive = &node->archive;
        for (size_t i = archive->entry_count; i > 0; --i) {
            const sc3k_tgi_entry_t *e = &archive->entries[i - 1];
            uint32_t type, group;
            uint16_t alias;
            if (e->instance_id > UINT16_MAX || assets->sprite_alias[e->instance_id].id ||
                !is_occ_attrib_tgi(e->type_id, e->group_id) ||
                find_slot(assets, e->type_id, e->group_id, e->instance_id)->entry != e ||
                !extract_sprite_alias(archive->mapping + e->offset, e->size,
                                      &type, &group, &alias))
                continue;
            _Atomic(const sc3k_sprite_t *) *cache = malloc(VIEWS * sizeof(*cache));
            if (!cache)
                return false;
            for (size_t v = 0; v < VIEWS; ++v)
                atomic_init(&cache[v], NULL);
            assets->alias_cache[e->instance_id] = cache;
            assets->sprite_alias[e->instance_id] = (alias_target_t){type, group, alias};
        }
    }
    return true;
}

static char *join_path(const char *dir, const char *name)
{
    size_t a = strlen(dir), b = strlen(name);
    if (a > SIZE_MAX - b - 2)
        return NULL;
    char *path = malloc(a + b + 2);
    if (path) {
        memcpy(path, dir, a);
        path[a] = '/';
        memcpy(path + a + 1, name, b + 1);
    }
    return path;
}

static bool contains_case(const char *text, const char *needle)
{
    size_t len = strlen(needle);
    for (; *text; ++text)
        if (!strncasecmp(text, needle, len))
            return true;
    return false;
}

static bool add_file(sc3k_assets_t *assets, const char *path, const char *name, size_t *count)
{
    uint8_t src_tileset = 1;
    if (contains_case(name, "German") || contains_case(name, "Euro") ||
        contains_case(name, "MBE_0015"))
        src_tileset = 2;
    else if (contains_case(name, "Asian") || contains_case(name, "BST_0004"))
        src_tileset = 3;
    else {
        for (const char *p = path; (p = strchr(p, '/')) != NULL; ++p) {
            static const char prefix[] = "/BuildingSets/";
            if (strncasecmp(p, prefix, sizeof(prefix) - 1))
                continue;
            const char *subdir = p + sizeof(prefix) - 1;
            const char *end = strchr(subdir, '/');
            if (end && end - subdir == 8) {
                if (!strncasecmp(subdir, "6523f3d5", 8))
                    src_tileset = 2;
                else if (!strncasecmp(subdir, "e523f3fb", 8))
                    src_tileset = 3;
            }
            break;
        }
    }
    sc3k_archive_t archive;
    errno = 0;
    if (!sc3k_archive_open(&archive, path))
        return errno != ENOMEM;
    archive_node_t *node = malloc(sizeof(*node));
    if (!node || archive.entry_count > SIZE_MAX - *count) {
        free(node);
        sc3k_archive_close(&archive);
        return false;
    }
    *node = (archive_node_t){.archive = archive, .next = assets->archives,
                             .occ_attrib = is_occ_attrib(name)};
    assets->archives = node;
    *count += archive.entry_count;
    if (node->occ_attrib)
        read_occ_attrib(assets, &archive);
    return !is_attrib(name) || read_attrib(assets, &archive, src_tileset);
}

static bool walk_resources(sc3k_assets_t *assets, const char *dir, size_t *count)
{
    const char *base = strrchr(dir, '/');
    bool text_dir = strcasecmp(base ? base + 1 : dir, "Text") == 0;
    struct dirent **files;
    int n = scandir(dir, &files, NULL, alphasort);
    if (n < 0)
        return errno != ENOMEM;
    bool ok = true;
    bool prefer_english = false;
    if (text_dir) for (int i = 0; i < n; ++i) {
        if (strcasecmp(files[i]->d_name, "ENGLISH") != 0) continue;
        char *path = join_path(dir, files[i]->d_name);
        struct stat st;
        if (!path) { ok = false; break; }
        prefer_english = lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
        free(path);
        if (prefer_english) break;
    }
    for (int i = 0; i < n; ++i) {
        const char *name = files[i]->d_name;
        if (ok && strcmp(name, ".") && strcmp(name, "..")) {
            char *path = join_path(dir, name);
            struct stat st;
            if (!path)
                ok = false;
            else if (lstat(path, &st) == 0) {
                if (S_ISDIR(st.st_mode) && (!prefer_english || strcasecmp(name, "ENGLISH") == 0))
                    ok = walk_resources(assets, path, count);
                else if (S_ISREG(st.st_mode))
                    ok = add_file(assets, path, name, count);
            }
            free(path);
        }
        free(files[i]);
    }
    free(files);
    return ok;
}

static bool fill_random_keys(uint64_t keys[2])
{
    uint8_t *out = (uint8_t *)keys;
    size_t have = 0;
    while (have < sizeof(uint64_t) * 2) {
        ssize_t n = getrandom(out + have, sizeof(uint64_t) * 2 - have, 0);
        if (n > 0)
            have += (size_t)n;
        else if (n < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    if (have == sizeof(uint64_t) * 2)
        return true;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    while (have < sizeof(uint64_t) * 2) {
        ssize_t n = read(fd, out + have, sizeof(uint64_t) * 2 - have);
        if (n > 0)
            have += (size_t)n;
        else if (n < 0 && errno == EINTR)
            continue;
        else
            break;
    }
    close(fd);
    return have == sizeof(uint64_t) * 2;
}

static bool bld_find_entry(const sc3k_archive_t *a, uint32_t t, uint32_t g, uint32_t i,
                           const uint8_t **out_data, size_t *out_size)
{
    for (size_t n = 0; n < a->entry_count; ++n) {
        const sc3k_tgi_entry_t *e = &a->entries[n];
        if (e->type_id == t && e->group_id == g && e->instance_id == i) {
            *out_data = a->mapping + e->offset;
            *out_size = e->size;
            return true;
        }
    }
    return false;
}

static int find_custom_bld_by_occ(const sc3k_assets_t *assets, uint16_t occ)
{
    if (!assets) return -1;
    for (size_t i = 0; i < assets->custom_bld_count; ++i)
        if (assets->custom_blds[i].occ_id == occ) return (int)i;
    return -1;
}

static void load_custom_blds(sc3k_assets_t *assets, const char *data_dir)
{
    char *dir = join_path(data_dir, "Buildings");
    if (!dir) return;
    struct dirent **entries = NULL;
    int count = scandir(dir, &entries, NULL, alphasort);
    for (int n = 0; n < count; ++n) {
        const char *filename = entries[n]->d_name;
        size_t len = strlen(filename);
        if (assets->custom_bld_count < SC3K_MAX_CUSTOM_BLDS && len > 4 && len < sizeof(assets->custom_blds[0].filename) &&
            !strcasecmp(filename + len - 4, ".bld")) {
            char *path = join_path(dir, filename);
            struct stat st;
            custom_bld_t *b = &assets->custom_blds[assets->custom_bld_count];
            char norm[sizeof(b->filename)];
            uint32_t hash = 2166136261u;
            for (size_t i = 0; i < len; ++i) {
                unsigned char c = (unsigned char)filename[i];
                if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
                norm[i] = (char)c;
                hash = (hash ^ c) * 16777619u;
            }
            norm[len] = '\0';
            bool duplicate = false;
            for (size_t k = 0; k < assets->custom_bld_count; ++k) {
                if (strcmp(assets->custom_blds[k].filename, norm) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate && path && !stat(path, &st) && S_ISREG(st.st_mode) && sc3k_archive_open(&b->archive, path)) {
                memcpy(b->filename, norm, len + 1);
                unsigned slot = hash % SC3K_CUSTOM_BLD_RANGE;
                while (find_custom_bld_by_occ(assets, (uint16_t)(SC3K_CUSTOM_BLD_BASE + slot)) >= 0)
                    slot = (slot + 1u) % SC3K_CUSTOM_BLD_RANGE;
                b->occ_id = (uint16_t)(SC3K_CUSTOM_BLD_BASE + slot);
                b->tiles = 1;
                snprintf(b->name, sizeof(b->name), "%.*s", (int)(len - 4 > 63 ? 63 : len - 4), filename);
                snprintf(b->author, sizeof(b->author), "Custom");
                const uint8_t *data; size_t size;
                if (bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b0fu, 0x63fbe1ccu, &data, &size) && size >= 2) {
                    if (data[0] >= 1u && data[0] <= 4u) b->tiles = data[0];
                    size_t name_len = data[1], pos = 2;
                    if (name_len <= size - pos) {
                        size_t author_pos = pos + name_len;
                        if (author_pos < size && data[author_pos] <= size - author_pos - 1) {
                            size_t author_len = data[author_pos];
                            if (name_len) { size_t ncopy = name_len < sizeof(b->name) - 1 ? name_len : sizeof(b->name) - 1; memcpy(b->name, data + pos, ncopy); b->name[ncopy] = 0; }
                            if (author_len) { size_t ncopy = author_len < sizeof(b->author) - 1 ? author_len : sizeof(b->author) - 1; memcpy(b->author, data + author_pos + 1, ncopy); b->author[ncopy] = 0; }
                        }
                    }
                }
                if (bld_find_entry(&b->archive, 0xc3f8d4a9u, 0x644d7179u, 0xa44d71abu, &data, &size) && size >= 4)
                    b->category = le32(data);
                ++assets->custom_bld_count;
            }
            free(path);
        }
        free(entries[n]);
    }
    free(entries);
    free(dir);
}

static void sprite_compute_row_bounds(sc3k_sprite_t *sp)
{
    sp->non_empty_y0 = 0;
    sp->non_empty_y1 = sp->height;
    uint16_t *min_x = malloc((size_t)sp->height * sizeof(*min_x));
    uint16_t *max_x = malloc((size_t)sp->height * sizeof(*max_x));
    if (!min_x || !max_x) {
        free(min_x);
        free(max_x);
        return;
    }
    unsigned y0 = sp->height, y1 = 0;
    for (unsigned y = 0; y < sp->height; ++y) {
        unsigned lo = sp->width, hi = 0;
        for (unsigned x = 0; x < sp->width; ++x) {
            if (sp->rgba[(size_t)y * sp->width + x] >> 24) {
                if (lo == sp->width) lo = x;
                hi = x + 1;
            }
        }
        if (hi) {
            if (y0 == sp->height) y0 = y;
            y1 = y + 1;
        } else {
            lo = 0;
        }
        min_x[y] = (uint16_t)lo;
        max_x[y] = (uint16_t)hi;
    }
    if (!y1) y0 = 0;
    sp->row_min_x = min_x;
    sp->row_max_x = max_x;
    sp->non_empty_y0 = (uint16_t)y0;
    sp->non_empty_y1 = (uint16_t)y1;
}

static sc3k_sprite_t *decode_bld_blob(const uint8_t *p, size_t size, bool thumbnail)
{
    if (size <= 10 || le16(p) != (thumbnail ? 0x07f0u : 0x0ef1u)) return NULL;
    unsigned w = le16(p + 2), h = le16(p + 4);
    if (!w || w > 512 || !h || h > 512) return NULL;
    size_t pixels = (size_t)w * h, raw_len = pixels * (thumbnail ? 2u : 4u), out_len = 0;
    uint8_t *raw = malloc(raw_len);
    sc3k_sprite_t *sp = calloc(1, sizeof(*sp));
    if (!raw || !sp) { free(raw); free(sp); return NULL; }
    sp->rgba = malloc(pixels * sizeof(*sp->rgba));
    if (!sp->rgba || !sc3k_refpack_decompress(p + 10, size - 10, raw, raw_len, &out_len) || out_len != raw_len) {
        free(raw); free(sp->rgba); free(sp); return NULL;
    }
    sp->width = (uint16_t)w; sp->height = (uint16_t)h;
    sp->origin_x = (int16_t)(w / 2); sp->origin_y = (int16_t)(h * 3 / 4);
    /* 0x07f0 entries (G=0xe3f87b0e) are RGB565 isometric building renders; 0x0ef1 entries (G=0xe3f87b10) are BGRA BAT paint-swatch textures. Both pack to A<<24|B<<16|G<<8|R. */
    for (size_t k = 0; k < pixels; ++k) {
        if (thumbnail) {
            uint16_t v = le16(raw + 2 * k);
            uint32_t r = ((v >> 11) & 31u) * 255u / 31u, g = ((v >> 5) & 63u) * 255u / 63u, b = (v & 31u) * 255u / 31u;
            sp->rgba[k] = v == 0xf81fu ? 0u : 0xff000000u | (b << 16) | (g << 8) | r;
        } else {
            const uint8_t *q = raw + 4 * k;
            sp->rgba[k] = ((uint32_t)q[3] << 24) | ((uint32_t)q[0] << 16) | ((uint32_t)q[1] << 8) | q[2];
        }
    }
    free(raw);
    sprite_compute_row_bounds(sp);
    return sp;
}

static sc3k_sprite_t *scale_bld(const sc3k_sprite_t *raw, unsigned zoom)
{
    unsigned factor = 16u >> zoom;
    unsigned w = raw->width / factor, h = raw->height / factor;
    if (!w) w = 1;
    if (!h) h = 1;
    sc3k_sprite_t *sp = calloc(1, sizeof(*sp));
    if (!sp) return NULL;
    sp->rgba = malloc((size_t)w * h * sizeof(*sp->rgba));
    if (!sp->rgba) { free(sp); return NULL; }
    sp->width = (uint16_t)w; sp->height = (uint16_t)h;
    sp->origin_x = (int16_t)((int)raw->origin_x * (int)w / raw->width);
    sp->origin_y = (int16_t)((int)raw->origin_y * (int)h / raw->height);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x)
            sp->rgba[(size_t)y * w + x] = raw->rgba[(size_t)(y * raw->height / h) * raw->width + x * raw->width / w];
    sprite_compute_row_bounds(sp);
    return sp;
}

size_t sc3k_assets_custom_bld_count(const sc3k_assets_t *assets)
{
    return assets ? assets->custom_bld_count : 0;
}

bool sc3k_assets_custom_bld_filename(const sc3k_assets_t *assets, uint16_t occ_id, char *out, size_t cap)
{
    int idx = find_custom_bld_by_occ(assets, occ_id);
    if (idx < 0 || !out || !cap) return false;
    snprintf(out, cap, "%s", assets->custom_blds[idx].filename);
    return true;
}

uint16_t sc3k_assets_find_custom_bld_by_filename(const sc3k_assets_t *assets, const char *filename)
{
    if (!assets || !filename) return 0;
    for (size_t i = 0; i < assets->custom_bld_count; ++i)
        if (!strcasecmp(assets->custom_blds[i].filename, filename)) return assets->custom_blds[i].occ_id;
    return 0;
}

bool sc3k_assets_custom_bld_info(const sc3k_assets_t *assets, size_t idx, uint16_t *occ_id,
                                 char *name_out, size_t name_cap, char *author_out, size_t author_cap)
{
    if (!assets || idx >= assets->custom_bld_count) return false;
    const custom_bld_t *b = &assets->custom_blds[idx];
    if (occ_id) *occ_id = b->occ_id;
    if (name_out && name_cap) snprintf(name_out, name_cap, "%s", b->name);
    if (author_out && author_cap) snprintf(author_out, author_cap, "%s", b->author);
    return true;
}

const sc3k_sprite_t *sc3k_assets_custom_bld_thumb(sc3k_assets_t *assets, size_t idx)
{
    if (!assets || idx >= assets->custom_bld_count) return NULL;
    pthread_mutex_lock(&assets->sprite_mu);
    custom_bld_t *b = &assets->custom_blds[idx];
    if (!b->thumb_tried) {
        b->thumb_tried = true;
        for (size_t n = 0; n < b->archive.entry_count; ++n) {
            const sc3k_tgi_entry_t *e = &b->archive.entries[n];
            const uint8_t *p = b->archive.mapping + e->offset;
            if (e->size > 10 && le16(p) == 0x07f0u) {
                b->thumb = decode_bld_blob(p, e->size, true);
                if (b->thumb) break;
            }
        }
    }
    const sc3k_sprite_t *result = b->thumb;
    pthread_mutex_unlock(&assets->sprite_mu);
    return result;
}

/* Retail SC3KU BAT .bld files store the 0x07f0 isometric building render under G=0xe3f87b0e (I=0xe3f8d655, or per-rotation I=0..3 when present), while G=0xe3f87b10 (0x0ef1) holds flat BAT wall/roof paint swatches (I=0..N), not directional views. Only fall back to G=0xe3f87b10 if no G=0xe3f87b0e isometric render exists. */
static const sc3k_sprite_t *custom_bld_sprite(sc3k_assets_t *assets, size_t idx, unsigned zoom, unsigned rot)
{
    custom_bld_t *b = &assets->custom_blds[idx];
    const sc3k_sprite_t *cached = atomic_load_explicit(&b->cached[zoom][rot], memory_order_acquire);
    if (cached) return cached;
    pthread_mutex_lock(&assets->sprite_mu);
    if (!b->sprite_tried[rot]) {
        const uint8_t *data; size_t size;
        sc3k_sprite_t *raw = NULL;
        errno = 0;
        if (bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b0eu, rot, &data, &size))
            raw = decode_bld_blob(data, size, true);
        if (!raw && errno != ENOMEM &&
            bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b0eu, 0xe3f8d655u, &data, &size))
            raw = decode_bld_blob(data, size, true);
        for (unsigned r = 0; r < 4 && !raw && errno != ENOMEM; ++r)
            if (r != rot && bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b0eu, r, &data, &size))
                raw = decode_bld_blob(data, size, true);
        if (!raw && errno != ENOMEM &&
            bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b10u, rot, &data, &size))
            raw = decode_bld_blob(data, size, false);
        for (unsigned r = 0; r < 4 && !raw && errno != ENOMEM; ++r)
            if (r != rot && bld_find_entry(&b->archive, 0xc3f8d4a9u, 0xe3f87b10u, r, &data, &size))
                raw = decode_bld_blob(data, size, false);
        b->raw_views[rot] = raw;
        b->sprite_tried[rot] = raw || errno != ENOMEM;
    }
    if (zoom < 4 && b->raw_views[rot] && !b->sprites[zoom][rot])
        b->sprites[zoom][rot] = scale_bld(b->raw_views[rot], zoom);
    const sc3k_sprite_t *result = zoom == 4 ? b->raw_views[rot] : b->sprites[zoom][rot];
    if (result) atomic_store_explicit(&b->cached[zoom][rot], result, memory_order_release);
    pthread_mutex_unlock(&assets->sprite_mu);
    return result;
}

sc3k_assets_t *sc3k_assets_open(const char *data_dir)
{
    if (!data_dir || !*data_dir)
        return NULL;
    char *root = join_path(data_dir, "Apps/Res");
    if (!root)
        return NULL;
    sc3k_assets_t *assets = calloc(1, sizeof(*assets));
    bool seeded = false;
    if (assets) {
        for (size_t i = 0; i <= UINT16_MAX; ++i)
            atomic_init(&assets->occ_direct_cache[i], NULL);
        for (size_t i = 0; i < SC3K_MAX_CUSTOM_BLDS; ++i)
            for (unsigned z = 0; z < ZOOMS; ++z)
                for (unsigned r = 0; r < ROTATIONS; ++r)
                    atomic_init(&assets->custom_blds[i].cached[z][r], NULL);
        uint64_t keys[2] = {0, 0};
        seeded = fill_random_keys(keys);
        assets->hash_k0 = keys[0];
        assets->hash_k1 = keys[1];
        assets->sprite_mu_init = pthread_mutex_init(&assets->sprite_mu, NULL) == 0;
    }
    size_t count = 0;
    bool ok = assets && seeded && assets->sprite_mu_init &&
              walk_resources(assets, root, &count) && count &&
              build_index(assets, count) && resolve_sprite_aliases(assets);
    free(root);
    if (!ok) {
        sc3k_assets_close(assets);
        return NULL;
    }
    build_occ_catalog(assets);
    load_custom_blds(assets, data_dir);
    return assets;
}

static uint32_t catalog_hash(uint32_t value)
{
    value ^= value >> 16;
    value *= UINT32_C(0x7feb352d);
    value ^= value >> 15;
    value *= UINT32_C(0x846ca68b);
    return value ^ (value >> 16);
}

static unsigned catalog_density(uint16_t occ)
{
    static const struct { uint16_t first, last; } bands[] = {
        {0x0070, 0x007b}, {0x007c, 0x0083}, {0x0084, 0x008f},
        {0x0bc0, 0x0eff}, {0x0f00, 0x12ff}, {0x1300, 0x16ff}
    };
    for (size_t i = 0; i < sizeof(bands) / sizeof(bands[0]); ++i)
        if (occ >= bands[i].first && occ <= bands[i].last)
            return (occ - bands[i].first) * 3u / (bands[i].last - bands[i].first + 1u);
    unsigned density = (occ - 0x1700u) / 0x0500u;
    return density > 2 ? 2 : density;
}

uint16_t sc3k_assets_pick_rci_building(const sc3k_assets_t *assets, uint8_t zone,
                                       uint8_t density, uint8_t size, uint8_t tileset, uint32_t seed)
{
    static const uint16_t defaults[] = {0x0073, 0x007c, 0x0084};
    unsigned z = zone >= 1 && zone <= 3 ? zone - 1u : 0;
    unsigned s = size >= 1 && size <= 4 ? size - 1u : 0;
    if (assets) {
        unsigned d = density > 2 ? 2 : density;
        for (;;) {
            for (unsigned stage = 0; stage < 3; ++stage) {
                unsigned count = 0;
                for (unsigned di = 0; di < 3; ++di) {
                    if (stage < 2 && di != d)
                        continue;
                    for (unsigned ti = 0; ti < 3; ++ti) {
                        if (stage == 0 && tileset != 0 && ti + 1 != tileset)
                            continue;
                        count += assets->catalog.rci_count[z][di][s][ti];
                    }
                }
                if (!count)
                    continue;
                unsigned index = catalog_hash(seed) % count;
                for (unsigned di = 0; di < 3; ++di) {
                    if (stage < 2 && di != d)
                        continue;
                    for (unsigned ti = 0; ti < 3; ++ti) {
                        if (stage == 0 && tileset != 0 && ti + 1 != tileset)
                            continue;
                        unsigned n = assets->catalog.rci_count[z][di][s][ti];
                        if (index < n)
                            return assets->catalog.rci[z][di][s][ti][index];
                        index -= n;
                    }
                }
            }
            if (s == 0)
                break;
            --s;
        }
    }
    return defaults[z];
}

uint16_t sc3k_assets_pick_tree(const sc3k_assets_t *assets, uint8_t biome, uint32_t seed)
{
    if (!assets || !assets->catalog.tree_count)
        return 0x0006;
    unsigned count = assets->catalog.tree_count;
    uint32_t hash = catalog_hash(seed);
    unsigned index = (hash & 1u) ? biome % count : (hash >> 1) % count;
    return assets->catalog.trees[index];
}

size_t sc3k_assets_landmark_count(const sc3k_assets_t *assets)
{
    return assets ? assets->catalog.landmark_count : 0;
}

bool sc3k_assets_landmark_info(const sc3k_assets_t *assets, size_t idx, uint16_t *occ_id,
                               const char **name, uint8_t *tx, uint8_t *tz, int32_t *cost)
{
    if (!assets || idx >= assets->catalog.landmark_count)
        return false;
    const landmark_t *entry = &assets->catalog.landmarks[idx];
    if (occ_id) *occ_id = entry->id;
    if (name) *name = entry->name;
    if (tx) *tx = entry->tx;
    if (tz) *tz = entry->tz;
    if (cost) *cost = entry->cost;
    return true;
}

void sc3k_assets_close(sc3k_assets_t *assets)
{
    if (!assets)
        return;
    for (size_t i = 0; i < assets->custom_bld_count; ++i) {
        custom_bld_t *b = &assets->custom_blds[i];
        sc3k_archive_close(&b->archive);
        if (b->thumb) { sc3k_sprite_free(b->thumb); free(b->thumb); }
        for (unsigned r = 0; r < ROTATIONS; ++r) {
            if (b->raw_views[r]) { sc3k_sprite_free(b->raw_views[r]); free(b->raw_views[r]); }
            for (unsigned z = 0; z < ZOOMS; ++z)
                if (b->sprites[z][r]) { sc3k_sprite_free(b->sprites[z][r]); free(b->sprites[z][r]); }
        }
    }
    for (size_t i = 0; i < assets->capacity; ++i) {
        sc3k_sprite_t *sprite = atomic_load_explicit(&assets->slots[i].sprite, memory_order_relaxed);
        if (sprite && sprite != &sprite_decode_failed) {
            sc3k_sprite_free(sprite);
            free(sprite);
        }
        sprite = atomic_load_explicit(&assets->slots[i].sprite_2x, memory_order_relaxed);
        if (sprite && sprite != &sprite_decode_failed) {
            sc3k_sprite_free(sprite);
            free(sprite);
        }
    }
    for (size_t i = 0; i < 5; ++i)
        free(assets->palettes[i]);
    free(assets->slots);
    for (size_t i = 0; i <= UINT16_MAX; ++i) {
        free(assets->occupants[i]);
        free(assets->alias_cache[i]);
        free(atomic_load_explicit(&assets->occ_direct_cache[i], memory_order_relaxed));
    }
    while (assets->archives) {
        archive_node_t *node = assets->archives;
        assets->archives = node->next;
        sc3k_archive_close(&node->archive);
        free(node);
    }
    if (assets->sprite_mu_init)
        pthread_mutex_destroy(&assets->sprite_mu);
    free(assets);
}

const uint8_t *sc3k_assets_lookup(const sc3k_assets_t *assets, uint32_t type,
                                  uint32_t group, uint32_t instance, size_t *size)
{
    const asset_slot_t *slot = assets ? find_slot(assets, type, group, instance) : NULL;
    if (size)
        *size = slot && slot->entry ? slot->entry->size : 0;
    return slot ? slot->data : NULL;
}

static bool copy_printable(const uint8_t *data, size_t size, char *out, size_t cap)
{
    size_t n = 0;
    for (size_t i = 0; i < size && n + 1 < cap; ++i) {
        uint8_t c = data[i];
        if (c >= 0x20 && c <= 0x7e) out[n++] = (char)c;
        else if (c >= 0x80) out[n++] = ' ';
    }
    while (n && out[n - 1] == ' ') --n;
    out[n] = '\0';
    return n != 0;
}

static bool copy_len_string(const uint8_t *data, size_t size, char *out, size_t cap)
{
    if (!data || size < 4) return false;
    uint32_t len = le32(data);
    if (!len || len > size - 4) return false;
    return copy_printable(data + 4, len, out, cap);
}

bool sc3k_assets_get_building_name(const sc3k_assets_t *assets, uint16_t occ_id, char *out, size_t cap)
{
    if (!assets || !out || !cap) return false;
    out[0] = '\0';
    int idx = find_custom_bld_by_occ(assets, occ_id);
    if (idx >= 0) {
        snprintf(out, cap, "%s", assets->custom_blds[idx].name);
        return true;
    }
    size_t size = 0;
    const uint8_t *data = sc3k_assets_lookup(assets, 0xa1096a4fu, 0x2026960bu, occ_id, &size);
    if (data && copy_len_string(data, size, out, cap)) return true;
    data = sc3k_assets_lookup(assets, 0x453bbde0u, 0x2026960bu, 400000u + occ_id, &size);
    return data && copy_len_string(data, size, out, cap);
}

bool sc3k_assets_get_scenario_string(const sc3k_assets_t *assets, uint32_t type_id, uint32_t instance_id, char *out, size_t cap)
{
    if (!assets || !out || !cap) return false;
    out[0] = '\0';
    size_t size = 0;
    const uint8_t *data = sc3k_assets_lookup(assets, type_id, 0x2026960bu, instance_id, &size);
    if (data && copy_len_string(data, size, out, cap)) return true;
    if (type_id != 0xe22b51c4u) return false;
    data = sc3k_assets_lookup(assets, type_id, 0x822b51aau, instance_id, &size);
    return data && copy_printable(data, size, out, cap);
}

static const sc3k_sprite_t *get_sprite_tgi_ex(sc3k_assets_t *assets, uint32_t type,
                                               uint32_t group, uint32_t instance, bool *oom)
{
    if (oom)
        *oom = false;
    if (!assets)
        return NULL;
    asset_slot_t *slot = find_slot(assets, type, group, instance);
    if (!slot->entry)
        return NULL;
    sc3k_sprite_t *cached = atomic_load_explicit(&slot->sprite, memory_order_acquire);
    if (cached)
        return cached == &sprite_decode_failed ? NULL : cached;
    pthread_mutex_lock(&assets->sprite_mu);
    cached = atomic_load_explicit(&slot->sprite, memory_order_relaxed);
    if (cached) {
        pthread_mutex_unlock(&assets->sprite_mu);
        return cached == &sprite_decode_failed ? NULL : cached;
    }
    sc3k_sprite_t *sprite = calloc(1, sizeof(*sprite));
    if (!sprite) {
        if (oom)
            *oom = true;
        pthread_mutex_unlock(&assets->sprite_mu);
        return NULL;
    }
    errno = 0;
    if (!sc3k_decode_sprite_blob(slot->data, slot->entry->size, sprite)) {
        int error = errno;
        sc3k_sprite_free(sprite);
        free(sprite);
        if (error == ENOMEM && oom)
            *oom = true;
        if (error != ENOMEM)
            atomic_store_explicit(&slot->sprite, &sprite_decode_failed, memory_order_release);
        pthread_mutex_unlock(&assets->sprite_mu);
        return NULL;
    }
    size_t len;
    const uint8_t *origin = sc3k_assets_lookup(assets, type, 1, instance, &len);
    if (origin && len == 8) {
        sprite->origin_x = (int16_t)le16(origin);
        sprite->origin_y = (int16_t)le16(origin + 2);
    }
    sprite_compute_row_bounds(sprite);
    atomic_store_explicit(&slot->sprite, sprite, memory_order_release);
    pthread_mutex_unlock(&assets->sprite_mu);
    return sprite;
}

const sc3k_sprite_t *sc3k_assets_get_sprite_tgi(sc3k_assets_t *assets, uint32_t type,
                                                uint32_t group, uint32_t instance)
{
    return get_sprite_tgi_ex(assets, type, group, instance, NULL);
}

static const sc3k_sprite_t *resolve_sprite_ref(sc3k_assets_t *assets, sprite_ref_t ref, bool *oom)
{
    if (oom)
        *oom = false;
    if (!ref.type && !ref.instance)
        return NULL;
    const sc3k_sprite_t *base = get_sprite_tgi_ex(assets, ref.type, 0, ref.instance, oom);
    if (!base || !ref.scale_2x)
        return base;
    asset_slot_t *slot = find_slot(assets, ref.type, 0, ref.instance);
    sc3k_sprite_t *cached = atomic_load_explicit(&slot->sprite_2x, memory_order_acquire);
    if (cached)
        return cached == &sprite_decode_failed ? NULL : cached;
    pthread_mutex_lock(&assets->sprite_mu);
    cached = atomic_load_explicit(&slot->sprite_2x, memory_order_relaxed);
    if (cached) {
        pthread_mutex_unlock(&assets->sprite_mu);
        return cached == &sprite_decode_failed ? NULL : cached;
    }
    if (base->width > UINT16_MAX / 2 || base->height > UINT16_MAX / 2 ||
        base->origin_x < INT16_MIN / 2 || base->origin_x > INT16_MAX / 2 ||
        base->origin_y < INT16_MIN / 2 || base->origin_y > INT16_MAX / 2 ||
        (size_t)(base->width * 2u) * (size_t)(base->height * 2u) > SIZE_MAX / sizeof(*base->rgba)) {
        atomic_store_explicit(&slot->sprite_2x, &sprite_decode_failed, memory_order_release);
        pthread_mutex_unlock(&assets->sprite_mu);
        return NULL;
    }
    sc3k_sprite_t *scaled = calloc(1, sizeof(*scaled));
    if (!scaled) {
        if (oom)
            *oom = true;
        pthread_mutex_unlock(&assets->sprite_mu);
        return NULL;
    }
    scaled->width = (uint16_t)(base->width * 2u);
    scaled->height = (uint16_t)(base->height * 2u);
    scaled->origin_x = (int16_t)(base->origin_x * 2);
    scaled->origin_y = (int16_t)(base->origin_y * 2);
    scaled->format = base->format;
    size_t pixels = (size_t)scaled->width * scaled->height;
    if (!(scaled->rgba = malloc(pixels * sizeof(*scaled->rgba)))) {
        if (oom)
            *oom = true;
        free(scaled);
        pthread_mutex_unlock(&assets->sprite_mu);
        return NULL;
    }
    for (size_t y = 0; y < base->height; ++y) {
        uint32_t *row = scaled->rgba + 2 * y * scaled->width;
        for (size_t x = 0; x < base->width; ++x)
            row[2 * x] = row[2 * x + 1] = base->rgba[y * base->width + x];
        memcpy(row + scaled->width, row, (size_t)scaled->width * sizeof(*row));
    }
    sprite_compute_row_bounds(scaled);
    atomic_store_explicit(&slot->sprite_2x, scaled, memory_order_release);
    pthread_mutex_unlock(&assets->sprite_mu);
    return scaled;
}

static const sc3k_sprite_t *resolve_slot_bin_view(sc3k_assets_t *assets,
                                                  const asset_slot_t *slot,
                                                  unsigned view, bool *oom)
{
    *oom = false;
    if (!slot || !slot->entry)
        return NULL;
    const uint8_t *blob = slot->data;
    const size_t size = slot->entry->size;
    if (!blob || size < 24 || memcmp(blob, "BIN\r", 4))
        return NULL;
    size_t count = le16(blob + 22);
    if (count > (size - 24) / 15)
        return NULL;
    for (size_t j = 0; j < count; ++j) {
        const uint8_t *record = blob + 24 + j * 15;
        unsigned rec_view = le16(record);
        if (rec_view >= VIEWS) {
            if (j >= VIEWS)
                continue;
            rec_view = (unsigned)j;
        }
        if (rec_view != view)
            continue;
        sprite_ref_t ref = {le32(record + 2), le32(record + 6),
                            (le32(record + 10) & 2u) != 0};
        if (!ref.type && !ref.instance)
            continue;
        const sc3k_sprite_t *sprite = resolve_sprite_ref(assets, ref, oom);
        if (sprite || *oom)
            return sprite;
    }
    return NULL;
}

static const sc3k_sprite_t *resolve_occupant_sprite(sc3k_assets_t *assets, uint16_t occ,
                                                    uint8_t zoom, uint8_t rot, bool *out_oom)
{
    int idx = find_custom_bld_by_occ(assets, occ);
    if (idx >= 0) {
        const sc3k_sprite_t *sprite = custom_bld_sprite(assets, (size_t)idx, zoom, rot);
        if (!sprite) *out_oom = true;
        return sprite;
    }
    unsigned view = (zoom % ZOOMS) * ROTATIONS + rot % ROTATIONS;
    bool oom = false;
    const sc3k_sprite_t *sprite = assets->occupants[occ]
        ? resolve_sprite_ref(assets, assets->occupants[occ][view], &oom) : NULL;
    if (oom) *out_oom = true;
    if (sprite || oom || !assets->alias_cache[occ])
        return sprite;
    const sc3k_sprite_t *cached =
        atomic_load_explicit(&assets->alias_cache[occ][view], memory_order_acquire);
    if (cached)
        return cached == &sprite_decode_failed ? NULL : cached;
    alias_target_t seen[MAX_ALIAS_HOPS];
    unsigned seen_count = 0;
    uint16_t cur = occ;
    for (unsigned hop = 0; hop < MAX_ALIAS_HOPS; ++hop) {
        alias_target_t al = assets->sprite_alias[cur];
        if (!al.id)
            break;
        bool cycle = false;
        for (unsigned k = 0; k < seen_count; ++k) {
            if (seen[k].type == al.type && seen[k].group == al.group && seen[k].id == al.id) {
                cycle = true;
                break;
            }
        }
        if (cycle)
            break;
        seen[seen_count++] = al;
        const asset_slot_t *slot = find_slot(assets, al.type, al.group, al.id);
        sprite = resolve_slot_bin_view(assets, slot, view, &oom);
        if (sprite) {
            atomic_store_explicit(&assets->alias_cache[occ][view], sprite,
                                  memory_order_release);
            return sprite;
        }
        if (oom) {
            *out_oom = true;
            return NULL;
        }
        cur = al.id;
    }
    atomic_store_explicit(&assets->alias_cache[occ][view], &sprite_decode_failed,
                          memory_order_release);
    return NULL;
}

const sc3k_sprite_t *sc3k_assets_get_occupant_sprite(sc3k_assets_t *assets, uint16_t occ,
                                                     uint8_t zoom, uint8_t rot)
{
    if (!assets) return NULL;
    zoom %= ZOOMS;
    rot %= ROTATIONS;
    unsigned view = (unsigned)zoom * ROTATIONS + (unsigned)rot;
    _Atomic(const sc3k_sprite_t *) *table =
        atomic_load_explicit(&assets->occ_direct_cache[occ], memory_order_acquire);
    if (table) {
        const sc3k_sprite_t *cached = atomic_load_explicit(&table[view], memory_order_acquire);
        if (cached) return cached == &sprite_decode_failed ? NULL : cached;
    }
    bool oom = false;
    const sc3k_sprite_t *result = resolve_occupant_sprite(assets, occ, zoom, rot, &oom);
    if (!oom) {
        pthread_mutex_lock(&assets->sprite_mu);
        table = atomic_load_explicit(&assets->occ_direct_cache[occ], memory_order_relaxed);
        if (!table) {
            table = malloc(VIEWS * sizeof(*table));
            if (table) {
                for (unsigned i = 0; i < VIEWS; ++i) atomic_init(&table[i], NULL);
                atomic_store_explicit(&assets->occ_direct_cache[occ], table, memory_order_release);
            }
        }
        if (table)
            atomic_store_explicit(&table[view], result ? result : &sprite_decode_failed,
                                  memory_order_release);
        pthread_mutex_unlock(&assets->sprite_mu);
    }
    return result;
}

uint16_t sc3k_assets_custom_bld_retail_fallback(const sc3k_assets_t *assets, uint16_t occ_id)
{
    int idx = find_custom_bld_by_occ(assets, occ_id);
    if (idx < 0) return 0;
    const custom_bld_t *b = &assets->custom_blds[idx];
    uint8_t tiles = b->tiles;
    if (tiles < 1 || tiles > 4) return 0;

    if (b->category == 0x212u) {
        for (unsigned i = 0; i < assets->catalog.landmark_count; ++i) {
            const landmark_t *landmark = &assets->catalog.landmarks[i];
            if (landmark->tx == tiles && landmark->tz == tiles &&
                landmark->id > 0 && landmark->id < SC3K_CUSTOM_BLD_BASE)
                return landmark->id;
        }
    }

    uint8_t zone = 2;
    switch (b->category) {
    case 0x208u: zone = 1; break;
    case 0x20au: zone = 3; break;
    }
    uint8_t fx, fz;
    uint16_t cand = sc3k_assets_pick_rci_building(assets, zone, 1, tiles, 0, occ_id);
    if (cand > 0 && cand < SC3K_CUSTOM_BLD_BASE) {
        sc3k_assets_get_occupant_footprint(assets, cand, &fx, &fz);
        if (fx == tiles && fz == tiles) return cand;
    }

    unsigned z = zone - 1u;
    unsigned s = tiles - 1u;
    for (unsigned d = 0; d < 3; ++d) {
        for (unsigned t = 0; t < 3; ++t) {
            for (unsigned i = 0; i < assets->catalog.rci_count[z][d][s][t]; ++i) {
                cand = assets->catalog.rci[z][d][s][t][i];
                if (!cand || cand >= SC3K_CUSTOM_BLD_BASE) continue;
                sc3k_assets_get_occupant_footprint(assets, cand, &fx, &fz);
                if (fx == tiles && fz == tiles) return cand;
            }
        }
    }
    return 0;
}

void sc3k_assets_get_occupant_footprint(const sc3k_assets_t *assets, uint16_t occ,
                                         uint8_t *tiles_x, uint8_t *tiles_z)
{
    int bi = assets ? find_custom_bld_by_occ(assets, occ) : -1;
    if (bi >= 0) {
        uint8_t t = assets->custom_blds[bi].tiles ? assets->custom_blds[bi].tiles : 1u;
        if (tiles_x) *tiles_x = t;
        if (tiles_z) *tiles_z = t;
        return;
    }
    uint8_t size = assets ? assets->footprint[occ] : 0;
    if (tiles_x)
        *tiles_x = size ? size & 15u : 1;
    if (tiles_z)
        *tiles_z = size ? size >> 4 : 1;
}

const uint32_t *sc3k_assets_get_land_palette(sc3k_assets_t *assets, uint32_t palette_id)
{
    if (!assets)
        return NULL;
    size_t index = 0;
    for (; index < 5 && assets->palettes[index]; ++index)
        if (assets->palette_ids[index] == palette_id)
            return assets->palettes[index];
    if (index == 5)
        return NULL;
    size_t size;
    const uint8_t *bmp = sc3k_assets_lookup(assets, 0x455a72b1u, 0x62b9da24u,
                                            palette_id, &size);
    if (!bmp || size < 54 || memcmp(bmp, "BM", 2) ||
        le32(bmp + 14) < 40 || le32(bmp + 14) > size - 14 ||
        le32(bmp + 18) != 32 || (le32(bmp + 22) != 512 &&
        le32(bmp + 22) != (uint32_t)-512) || le16(bmp + 26) != 1 ||
        le16(bmp + 28) != 24 || le32(bmp + 30) != 0)
        return NULL;
    size_t offset = le32(bmp + 10);
    const size_t stride = (32u * 3u + 3u) & ~3u;
    if (offset < 54 || offset > size || size - offset < stride * 512u)
        return NULL;
    uint32_t *pixels = malloc(32u * 512u * sizeof(*pixels));
    if (!pixels)
        return NULL;
    bool bottom_up = le32(bmp + 22) == 512;
    for (size_t y = 0; y < 512; ++y) {
        const uint8_t *row = bmp + offset + (bottom_up ? 511 - y : y) * stride;
        for (size_t x = 0; x < 32; ++x) {
            const uint8_t *bgr = row + x * 3;
            pixels[y * 32 + x] = bgr[2] | ((uint32_t)bgr[1] << 8) |
                                 ((uint32_t)bgr[0] << 16) | 0xff000000u;
        }
    }
    assets->palette_ids[index] = palette_id;
    assets->palettes[index] = pixels;
    return pixels;
}

enum { SAVE_LIMIT = 8 * 1024 * 1024 };

typedef struct {
    const uint8_t *data;
    size_t size;
} section_t;

static section_t city_entry(const sc3k_archive_t *archive, uint32_t type)
{
    for (size_t i = 0; i < archive->entry_count; ++i) {
        const sc3k_tgi_entry_t *e = &archive->entries[i];
        if (e->type_id == type && (type != 0x035f62a4u || e->instance_id == 1))
            return (section_t){archive->mapping + e->offset, e->size};
    }
    return (section_t){0};
}

static void read_city_info(section_t info, sc3k_city_info_t *out)
{
    if (!out)
        return;
    *out = (sc3k_city_info_t){0};
    out->day_of_year = 1;
    out->year = 2000;
    if (info.size >= 42 && (info.data[40] == 0x10 || info.data[40] == 0x90) && info.data[41] == 0xfb)
        return;
    if (info.size < 20)
        return;
    out->valid = true;
    out->population = (int64_t)le32(info.data + 16);
    if (info.size >= 32) {
        uint32_t day = le32(info.data + 28);
        out->day_of_year = (day >= 1u && day <= 365u) ? day : 1u;
    }
    if (info.size >= 36)
        out->year = le32(info.data + 32);
    if (info.size < 40)
        return;
    size_t mayor_len = le32(info.data + 36);
    if (info.size < 44 || mayor_len > info.size - 44) {
        out->valid = false;
        return;
    }
    size_t pos = 40 + mayor_len;
    size_t city_len = le32(info.data + pos);
    pos += 4;
    if (city_len > info.size - pos) {
        out->valid = false;
        return;
    }
    size_t copied = mayor_len < sizeof(out->mayor_name) ? mayor_len : sizeof(out->mayor_name) - 1;
    memcpy(out->mayor_name, info.data + 40, copied);
    out->mayor_name[copied] = '\0';
    copied = city_len < sizeof(out->city_name) ? city_len : sizeof(out->city_name) - 1;
    memcpy(out->city_name, info.data + pos, copied);
    out->city_name[copied] = '\0';
}

static size_t next_marker(section_t save, size_t pos)
{
    for (; save.size - pos >= 4; ++pos) {
        if (save.data[pos] == 0xef && le32(save.data + pos) == 0xdeadbeefu)
            return pos;
    }
    return save.size;
}

static unsigned completed_months_from_doy(uint32_t day_of_year)
{
    static const unsigned days_per_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned month = 0;
    while (month < 11u && day_of_year > days_per_month[month]) {
        day_of_year -= days_per_month[month];
        ++month;
    }
    return month;
}

static bool valid_side(uint32_t side)
{
    return side >= 64 && side <= 256 && side % 64 == 0;
}

static unsigned terrain_side(size_t span)
{
    for (unsigned n = 64; n <= 256; n += 64) {
        if (span == 2 * (n + 1) * (n + 1) + n * n / 8 + 13)
            return n;
    }
    return 0;
}

static void load_terrain(sc3k_city_state_t *state, const uint8_t *height, unsigned n)
{
    /* SC3K .sc3 saves store 2D terrain/overlay grids rotated 90 deg relative to packed (x, z) building and network coordinates. */
    size_t stride = n + 1;
    const uint8_t *water = height + stride * stride;
    for (unsigned z = 0; z < n; ++z) {
        for (unsigned x = 0; x < n; ++x) {
            unsigned tz = n - 1u - x;
            unsigned tx = z;
            size_t i = (size_t)tz * stride + tx;
            size_t j = i + stride;
            state->terrain_height[z][x] =
                (uint8_t)((height[i] + height[i + 1] + height[j] + height[j + 1]) / 4);
            state->utility_mask[z][x] = 0;
            state->road_flags[z][x] = 0;
            state->building_id[z][x] = 0;
            state->zone_type[z][x] = 0;
            state->wealth_tier[z][x] = 0;
            state->built_month_stamp[z][x] = UINT16_MAX;
            if (height[i] < water[i] || height[i + 1] < water[i + 1] ||
                height[j] < water[j] || height[j + 1] < water[j + 1])
                state->utility_mask[z][x] |= SC3K_UTILITY_WATER_TILE;
        }
    }
}

static void load_buildings(sc3k_city_state_t *state, section_t block, unsigned n)
{
    for (size_t pos = 4; pos + 22 <= block.size; ++pos) {
        const uint8_t *record = block.data + pos;
        uint32_t tag = le32(record + 12);
        if (tag != 0x207edc0eu && tag != 0x220055e1u)
            continue;
        uint32_t packed = le32(record);
        unsigned x = packed & 0x7ffu;
        unsigned z = (packed >> 11) & 0x7ffu;
        unsigned tile_rot = (packed >> 30) & 3u;
        if (x < n && z < n) {
            uint32_t f1 = le32(record + 4);
            unsigned w = f1 & 0x3fu;
            unsigned h = (f1 >> 6) & 0x3fu;
            unsigned tx = (tile_rot & 1u) ? h : w;
            unsigned tz = (tile_rot & 1u) ? w : h;
            if (tx == 0 || tx > 15)
                tx = 1;
            if (tz == 0 || tz > 15)
                tz = 1;
            state->zone_type[z][x] = 0;
            state->building_id[z][x] = le16(record + 20);
            state->utility_mask[z][x] = (uint8_t)((state->utility_mask[z][x] & ~SC3K_UTILITY_ROT_MASK) | (tile_rot << SC3K_UTILITY_ROT_SHIFT));
            for (unsigned dz = 0; dz < tz && z + dz < n; ++dz) {
                for (unsigned dx = 0; dx < tx && x + dx < n; ++dx) {
                    if ((dz || dx) && !state->building_id[z + dz][x + dx])
                        state->zone_type[z + dz][x + dx] = SC3K_ZONE_FOOTPRINT;
                }
            }
        }
    }
}

static bool load_network(sc3k_city_state_t *state, section_t block, unsigned number, unsigned n)
{
    if (block.size == 0 || block.size == 4)
        return true;
    if (block.size < 8 || (block.size - 8) % 8 != 0)
        return false;
    size_t limit = block.size - 4;
    for (size_t pos = 4; pos + 8 <= limit; pos += 8) {
        uint32_t packed = le32(block.data + pos);
        unsigned x = packed & 0x7ffu;
        unsigned z = (packed >> 11) & 0x7ffu;
        uint32_t occ = le32(block.data + pos + 4);
        if (x >= n || z >= n || !occ)
            continue;
        if (number == 4) {
            state->utility_mask[z][x] |= 1u << 2;
            continue;
        }
        if (number == 5) {
            state->utility_mask[z][x] |= SC3K_UTILITY_SUBWAY;
            continue;
        }
        if (number != 3)
            continue;
        unsigned tile_rot = (packed >> 30) & 3u;
        uint16_t occ16 = (uint16_t)(occ & 0xFFFFu);
        if (!occ16)
            continue;
        if (!state->building_id[z][x]) {
            state->building_id[z][x] = occ16;
            state->utility_mask[z][x] = (uint8_t)((state->utility_mask[z][x] & ~SC3K_UTILITY_ROT_MASK) | (tile_rot << SC3K_UTILITY_ROT_SHIFT));
        }
        if ((occ16 >= 0x2bc4 && occ16 <= 0x2bc6) ||
            (occ16 >= 0x2bd1 && occ16 <= 0x2bd6))
            state->road_flags[z][x] |= SC3K_ROAD_AVENUE | SC3K_ROAD_STREET;
        else if (occ16 == 0x0049 || (occ16 >= 0x2bd7 && occ16 <= 0x2bfa) ||
                 (occ16 >= 0x36c4 && occ16 <= 0x370e) ||
                 (occ16 >= 0x3a97 && occ16 <= 0x3b31) ||
                 (occ16 >= 0x3e94 && occ16 <= 0x3ea3) ||
                 (occ16 >= 0x3eaa && occ16 <= 0x3eb7))
            state->road_flags[z][x] |= SC3K_ROAD_HIGHWAY;
        else if ((occ16 >= 0x002c && occ16 <= 0x003c) || occ16 == 0x005a ||
                 occ16 == 0x005b || (occ16 >= 0x006c && occ16 <= 0x006f) ||
                 occ16 == 0x2d4e || occ16 == 0x2d83 || occ16 == 0x2d84 ||
                 (occ16 >= 0x3e82 && occ16 <= 0x3e8b) || occ16 == 0x3ea4 ||
                 occ16 == 0x3ea6 || occ16 == 0x3ea8 || occ16 == 0x3ea9 ||
                 occ16 == 0x3ebc)
            state->utility_mask[z][x] |= SC3K_UTILITY_RAIL;
        else if ((occ16 >= 0x000e && occ16 <= 0x001c) || occ16 == 0x0047 ||
                 occ16 == 0x005c || occ16 == 0x2734 || occ16 == 0x2735 ||
                 occ16 == 0x2bfe || occ16 == 0x2bff ||
                 (occ16 >= 0x3ebd && occ16 <= 0x3ec0))
            state->utility_mask[z][x] |= 1u << 0;
        else
            state->road_flags[z][x] |= SC3K_ROAD_STREET;
    }
    return true;
}

static void load_land_value(sc3k_city_state_t *state, section_t save, size_t pos, unsigned n)
{
    /* SC3K .sc3 saves store 2D terrain/overlay grids rotated 90 deg relative to packed (x, z) building and network coordinates. */
    const size_t cells = n * n;
    const uint8_t *grid = NULL;
    for (unsigned index = 6; pos < save.size; ++index) {
        size_t end = next_marker(save, pos + 4);
        size_t span = end - pos;
        if (span >= cells + 12 && span <= cells + 64 && (!grid || index == 30)) {
            grid = save.data + end - cells;
            if (index == 30)
                break;
        }
        pos = end;
    }
    if (grid) {
        for (unsigned z = 0; z < n; ++z)
            for (unsigned x = 0; x < n; ++x)
                state->land_value[z][x] = grid[(size_t)(n - 1u - x) * n + z];
    }
}

static void load_zones(sc3k_city_state_t *state, section_t block, unsigned n)
{
    size_t cells = (size_t)n * n;
    if (block.size < 12 + 4 * cells)
        return;
    const uint8_t *g1 = block.data + 12 + cells;
    for (unsigned z = 0; z < n; ++z) {
        for (unsigned x = 0; x < n; ++x) {
            if (state->zone_type[z][x] == SC3K_ZONE_FOOTPRINT ||
                state->road_flags[z][x] != 0 ||
                (state->utility_mask[z][x] & (SC3K_UTILITY_RAIL | 1u)) != 0)
                continue;
            uint8_t v = g1[(size_t)(n - 1u - x) * n + z];
            if (v >= 0x01u && v <= 0x03u) {
                state->zone_type[z][x] = 1;
                state->wealth_tier[z][x] = (uint8_t)(v - 1u);
            } else if (v >= 0x05u && v <= 0x07u) {
                state->zone_type[z][x] = 2;
                state->wealth_tier[z][x] = (uint8_t)(v - 5u);
            } else if (v >= 0x09u && v <= 0x0bu) {
                state->zone_type[z][x] = 3;
                state->wealth_tier[z][x] = (uint8_t)(v - 9u);
            }
        }
    }
}

typedef struct {
    bool found;
    uint8_t r_tax, c_tax, i_tax;
    uint32_t r_inc, c_inc, i_inc;
    uint32_t r_ytd, c_ytd, i_ytd;
    uint8_t dept_funding[6];
    uint32_t dept_expense[6];
    int64_t dept_exp_total;
    int64_t dept_exp_ytd;
    uint32_t ord_exp_ytd, ord_inc_ytd, ord_exp_mo, ord_inc_mo;
    uint32_t transit_inc_ytd, transit_inc_mo;
    uint32_t nd_inc_ytd, bd_inc_ytd, nd_exp_ytd;
    uint32_t nd_inc_mo, bd_inc_mo, nd_exp_mo;
    uint64_t loan_exp_mo, loan_exp_ytd;
} sc3k_parsed_budget_t;

static uint64_t compute_city_world_seed(unsigned n, section_t info,
                                        const sc3k_parsed_budget_t *budget,
                                        uint64_t sim_r, uint64_t sim_c, uint64_t sim_i,
                                        int64_t net_fixed_cost, int64_t initial_ytd_cashflow,
                                        uint16_t start_day_0)
{
    uint64_t h = UINT64_C(0x5C300001CBF29CE4);
    const uint64_t prime = UINT64_C(0x100000001B3);
    uint64_t values[] = {
        n, budget ? (uint64_t)budget->found : 0,
        budget ? budget->r_inc : 0, budget ? budget->c_inc : 0,
        budget ? budget->i_inc : 0, budget ? budget->r_tax : 0,
        budget ? budget->c_tax : 0, budget ? budget->i_tax : 0,
        budget ? (uint64_t)budget->dept_exp_total : 0, sim_r, sim_c, sim_i,
        (uint64_t)net_fixed_cost, (uint64_t)initial_ytd_cashflow, start_day_0
    };
    for (unsigned j = 0; j < 8; ++j)
        h = (h ^ (uint8_t)(values[0] >> (j * 8))) * prime;
    if (info.data) {
        size_t length = info.size < 128 ? info.size : 128;
        for (size_t i = 0; i < length; ++i)
            h = (h ^ info.data[i]) * prime;
    }
    size_t first = budget ? 1 : 9;
    for (size_t i = first; i < sizeof(values) / sizeof(values[0]); ++i)
        for (unsigned j = 0; j < 8; ++j)
            h = (h ^ (uint8_t)(values[i] >> (j * 8))) * prime;
    if (h == 0u || h == UINT64_C(0x5C300001))
        h ^= 1u;
    return h;
}

static void load_budget_taxes(sc3k_world_meta_t *meta, section_t save, size_t start_pos,
                              unsigned completed_months, sc3k_parsed_budget_t *out_budget)
{
    if (out_budget)
        *out_budget = (sc3k_parsed_budget_t){0};
    for (size_t pos = start_pos; pos < save.size;) {
        size_t end = next_marker(save, pos + 4);
        size_t span = end - pos;
        const uint8_t *d = save.data + pos;
        pos = end;
        if (span < 343)
            continue;
        for (size_t q = span - 335; q >= 8; --q) {
            if (d[q] != 3u || le32(d + q) != 3u || le32(d + q + 4) != 3000u ||
                le32(d + q + 4 + 109) != 5000u || le32(d + q + 4 + 218) != 8000u ||
                le32(d + q + 4 + 327) != 6u)
                continue;
            uint8_t r_tax = d[q + 8];
            uint8_t c_tax = d[q + 8 + 109];
            uint8_t i_tax = d[q + 8 + 218];
            if (r_tax > 22u || c_tax > 22u || i_tax > 22u)
                continue;
            r_tax = r_tax > 20u ? 20u : r_tax;
            c_tax = c_tax > 20u ? 20u : c_tax;
            i_tax = i_tax > 20u ? 20u : i_tax;
            if (out_budget) {
                const size_t dept_end = 335u + 6u * 117u;
                if (span - q < dept_end)
                    continue;
                const uint8_t *tail = d + q + dept_end;
                size_t tail_len = span - q - dept_end;
                if (tail_len < 212u)
                    continue;
                uint32_t n_loans = le32(tail + 208);
                if (n_loans > 1024u || n_loans > (tail_len - 212u) / 25u)
                    continue;
                out_budget->found = true;
                out_budget->r_tax = r_tax;
                out_budget->c_tax = c_tax;
                out_budget->i_tax = i_tax;
                out_budget->r_inc = le32(d + q + 9);
                out_budget->c_inc = le32(d + q + 9 + 109);
                out_budget->i_inc = le32(d + q + 9 + 218);
                out_budget->r_ytd = le32(d + q + 9 + 96);
                out_budget->c_ytd = le32(d + q + 118 + 96);
                out_budget->i_ytd = le32(d + q + 227 + 96);
                for (unsigned k = 0; k < 6u; ++k) {
                    size_t doff = q + 335 + (size_t)k * 117;
                    out_budget->dept_funding[k] = d[doff + 4];
                    out_budget->dept_expense[k] = le32(d + doff + 5);
                    out_budget->dept_exp_total += (int64_t)out_budget->dept_expense[k];
                    out_budget->dept_exp_ytd += (int64_t)le32(d + doff + 5 + 104);
                }
                out_budget->ord_exp_ytd = le32(tail);
                out_budget->ord_inc_ytd = le32(tail + 8);
                out_budget->ord_exp_mo = le32(tail + 16);
                out_budget->ord_inc_mo = le32(tail + 24);
                for (uint32_t li = 0; li < n_loans; ++li) {
                    const uint8_t *rec = tail + 212 + (size_t)li * 25u;
                    uint32_t already_paid = le32(rec + 17);
                    uint32_t monthly_pay = le32(rec + 21);
                    out_budget->loan_exp_mo += (uint64_t)monthly_pay;
                    uint64_t est = (uint64_t)monthly_pay * (uint64_t)completed_months;
                    out_budget->loan_exp_ytd += est < already_paid ? est : already_paid;
                }
                size_t p = 212u + (size_t)n_loans * 25u;
                size_t rem = tail_len - p;
                if (rem >= 312u) {
                    out_budget->transit_inc_ytd = le32(tail + p + 300);
                    out_budget->transit_inc_mo = le32(tail + p + 308);
                }
                if (rem >= 460u) {
                    out_budget->nd_inc_ytd = le32(tail + p + 412);
                    out_budget->bd_inc_ytd = le32(tail + p + 420);
                    out_budget->nd_exp_ytd = le32(tail + p + 404);
                    out_budget->nd_inc_mo = le32(tail + p + 436);
                    out_budget->bd_inc_mo = le32(tail + p + 444);
                    out_budget->nd_exp_mo = le32(tail + p + 428);
                }
            }
            sc3k_tax_matrix_t *taxes = &meta->players[0].taxes;
            taxes->res_low = taxes->res_med = taxes->res_high = r_tax;
            taxes->com_svc_low = taxes->com_svc_high = taxes->com_off_med = taxes->com_off_high = c_tax;
            taxes->ind_agri = taxes->ind_dirty = taxes->ind_mfg = taxes->ind_ht = i_tax;
            return;
        }
    }
}

static void load_rci_demand(sc3k_world_meta_t *meta, section_t save, size_t start_pos)
{
    for (size_t pos = start_pos; pos < save.size;) {
        size_t end = next_marker(save, pos + 4);
        size_t span = end - pos;
        const uint8_t *sec = save.data + pos;
        pos = end;
        if (span < 41u || le32(sec + 4) != 2u)
            continue;
        uint32_t kind = le32(sec + 8);
        if (kind != 3000u && kind != 5000u && kind != 8000u)
            continue;
        int32_t raw = (int32_t)le32(sec + 37);
        if (raw < -2000) raw = -2000;
        if (raw > 2000) raw = 2000;
        int8_t demand = (int8_t)((raw * 127) / 2000);
        if (kind == 3000u)
            meta->players[0].demand_res = demand;
        else if (kind == 5000u)
            meta->players[0].demand_com = demand;
        else
            meta->players[0].demand_ind = demand;
    }
}

static bool is_zone_grid(section_t s, unsigned n)
{
    return s.size >= 12 + 4 * (size_t)n * n && le32(s.data + 4) == n && le32(s.data + 8) == n;
}

static unsigned load_sections(sc3k_city_state_t *state, sc3k_world_meta_t *meta, section_t save,
                              unsigned completed_months, sc3k_parsed_budget_t *out_budget)
{
    if (out_budget)
        *out_budget = (sc3k_parsed_budget_t){0};
    section_t blocks[6] = {0};
    size_t pos = next_marker(save, 0);
    size_t later = save.size;
    unsigned n = 0;
    for (unsigned index = 0; pos < save.size; ++index) {
        size_t end = next_marker(save, pos + 4);
        size_t span = end - pos;
        if (index < 6)
            blocks[index] = (section_t){save.data + pos, span};
        if (index == 6)
            later = pos;
        if (span >= 8) {
            uint32_t side = le32(save.data + pos + 4);
            if (valid_side(side) && span > side * side * 4 && (!n || index == 7))
                n = side;
        }
        pos = end;
    }
    size_t terrain_hdr_off;
    if (blocks[0].size >= 8 && le32(blocks[0].data + 4) == 0x40510625u)
        terrain_hdr_off = 4;
    else if (blocks[0].size >= 25 && le32(blocks[0].data + 4) == 13u &&
             memcmp(blocks[0].data + 8, "DirtBag Start", 13) == 0 &&
             le32(blocks[0].data + 21) == 0x40510625u)
        terrain_hdr_off = 21;
    else
        return 0;
    if (!n)
        n = terrain_side(blocks[0].size - (terrain_hdr_off - 4));
    if (!n || blocks[0].size < terrain_hdr_off + 4 + 2 * (n + 1) * (n + 1))
        return 0;
    unsigned zone_index = UINT_MAX;
    pos = next_marker(save, 0);
    for (unsigned index = 0; index <= 6 && pos < save.size; ++index) {
        size_t end = next_marker(save, pos + 4);
        if (is_zone_grid((section_t){save.data + pos, end - pos}, n)) {
            zone_index = index;
            break;
        }
        pos = end;
    }
    sc3k_sim_init(state, meta, 0x5C300001ULL, SC3K_RULESET_CLASSIC_3000);
    load_terrain(state, blocks[0].data + terrain_hdr_off + 4, n);
    load_buildings(state, blocks[1], n);
    for (unsigned i = 3; i <= 5; ++i) {
        if (i == zone_index || (blocks[i].size == 24 && i + 1 == zone_index))
            break;
        if (!load_network(state, blocks[i], i, n))
            return 0;
    }
    load_land_value(state, save, later, n);
    for (pos = next_marker(save, 0); pos < save.size;) {
        size_t end = next_marker(save, pos + 4);
        section_t block = {save.data + pos, end - pos};
        if (is_zone_grid(block, n)) {
            load_zones(state, block, n);
            break;
        }
        pos = end;
    }
    if (later < save.size)
        load_budget_taxes(meta, save, later, completed_months, out_budget);
    load_rci_demand(meta, save, later < save.size ? later : next_marker(save, 0));
    return n;
}

static unsigned unpack_city(sc3k_city_state_t *state, sc3k_world_meta_t *meta, section_t blob,
                            unsigned completed_months, sc3k_parsed_budget_t *out_budget)
{
    if (out_budget)
        *out_budget = (sc3k_parsed_budget_t){0};
    if (blob.size <= 24)
        return 0;
    size_t capacity = le32(blob.data + 16);
    if (capacity > SAVE_LIMIT)
        return 0;
    if (!capacity)
        capacity = SAVE_LIMIT;
    uint8_t *buffer = malloc(capacity);
    if (!buffer)
        return 0;
    size_t length = 0;
    unsigned n = 0;
    if (sc3k_refpack_decompress(blob.data + 24, blob.size - 24, buffer, capacity, &length) &&
        length <= capacity)
        n = load_sections(state, meta, (section_t){buffer, length}, completed_months, out_budget);
    free(buffer);
    return n;
}

static void activate_city(sc3k_city_state_t *state, sc3k_world_meta_t *meta, unsigned n)
{
    memset(state->cadastral_status, SC3K_CHUNK_DORMANT, sizeof(state->cadastral_status));
    memset(state->cadastral_owner, SC3K_OWNER_UNCLAIMED, sizeof(state->cadastral_owner));
    memset(state->chunk_dirty_bits, 0, sizeof(state->chunk_dirty_bits));
    unsigned chunks = n / SC3K_CHUNK_SIZE;
    for (unsigned z = 0; z < chunks; ++z) {
        for (unsigned x = 0; x < chunks; ++x) {
            unsigned bit = z * SC3K_GRID_CHUNKS + x;
            state->cadastral_status[z][x] = SC3K_CHUNK_OWNED_ACTIVE;
            state->cadastral_owner[z][x] = 0;
            state->chunk_dirty_bits[bit / 64] |= UINT64_C(1) << (bit % 64);
        }
    }
    meta->active_map_size = (uint16_t)n;
    meta->ruleset = SC3K_RULESET_CLASSIC_3000;
    meta->network_graph_dirty = 1;
    meta->players[0].active_flag = 1;
    meta->active_player_count = 1;
}

static bool load_sc3_city_from_archive(sc3k_archive_t *archive, const char *path,
                                        sc3k_city_state_t *state, sc3k_world_meta_t *meta,
                                        sc3k_city_info_t *info_out)
{
    section_t info = city_entry(archive, 0x62f42635u);
    section_t blob = city_entry(archive, 0x035f62a4u);
    section_t tc3l = city_entry(archive, 0x4c334354u);
    sc3k_city_info_t parsed_info = {0};
    read_city_info(info, &parsed_info);
    if (tc3l.data) {
        if (tc3l.size < 5) return false;
        size_t raw_len = le32(tc3l.data), out_len = 0;
        if (raw_len < 12 || raw_len > SAVE_LIMIT) return false;
        uint8_t *raw = malloc(raw_len);
        if (!raw) return false;
        bool ok = sc3k_refpack_decompress(tc3l.data + 4, tc3l.size - 4, raw, raw_len, &out_len) &&
                  out_len == raw_len && le32(raw) == 0x4c334354u &&
                  (le32(raw + 4) == 1 || le32(raw + 4) == 2 || le32(raw + 4) == 3);
        uint32_t version = ok ? le32(raw + 4) : 0;
        unsigned side = ok ? le32(raw + 8) : 0;
        ok = ok && valid_side(side) && raw_len == 12 + 8 * (size_t)side * side + 85 +
             (version >= 2 ? 16 : 0) + (version >= 3 ? 2 * (size_t)side * side + 10 : 0);
        if (!ok) { free(raw); return false; }
        size_t seed_pos = raw_len - (version >= 3 ? 26 : 16);
        uint64_t saved_seed = version >= 2 ? (uint64_t)le32(raw + seed_pos) |
            ((uint64_t)le32(raw + seed_pos + 4) << 32) : 0x5C300001ULL;
        sc3k_sim_init(state, meta, saved_seed, SC3K_RULESET_CLASSIC_3000);
        size_t pos = 12;
        for (unsigned z = 0; z < side; ++z) { memcpy(state->terrain_height[z], raw + pos, side); pos += side; }
        for (unsigned z = 0; z < side; ++z) { memcpy(state->utility_mask[z], raw + pos, side); pos += side; }
        for (unsigned z = 0; z < side; ++z) { memcpy(state->road_flags[z], raw + pos, side); pos += side; }
        for (unsigned z = 0; z < side; ++z) for (unsigned x = 0; x < side; ++x) {
            state->building_id[z][x] = (uint16_t)(raw[pos] | ((uint16_t)raw[pos + 1] << 8)); pos += 2;
        }
        for (unsigned z = 0; z < side; ++z) { memcpy(state->zone_type[z], raw + pos, side); pos += side; }
        for (unsigned z = 0; z < side; ++z) { memcpy(state->wealth_tier[z], raw + pos, side); pos += side; }
        for (unsigned z = 0; z < side; ++z) { memcpy(state->land_value[z], raw + pos, side); pos += side; }
        if (version >= 3) for (unsigned z = 0; z < side; ++z) for (unsigned x = 0; x < side; ++x) {
            state->built_month_stamp[z][x] = (uint16_t)(raw[pos] | ((uint16_t)raw[pos + 1] << 8)); pos += 2;
        }
        activate_city(state, meta, side);
        sc3k_player_economy_t *player = &meta->players[0];
        player->taxes.res_low = raw[pos++]; player->taxes.res_med = raw[pos++];
        player->taxes.res_high = raw[pos++]; player->taxes.com_svc_low = raw[pos++];
        player->taxes.com_svc_high = raw[pos++]; player->taxes.com_off_med = raw[pos++];
        player->taxes.com_off_high = raw[pos++]; player->taxes.ind_agri = raw[pos++];
        player->taxes.ind_dirty = raw[pos++]; player->taxes.ind_mfg = raw[pos++];
        player->taxes.ind_ht = raw[pos++];
        player->demand_res = (int8_t)raw[pos++]; player->demand_com = (int8_t)raw[pos++];
        player->demand_ind = (int8_t)raw[pos++]; ++pos;
        int64_t *fields[] = {&parsed_info.monthly_tax_income, &parsed_info.monthly_dept_expense,
            &parsed_info.monthly_non_tax_income, &parsed_info.monthly_other_expense,
            &parsed_info.initial_ytd_cashflow};
        for (unsigned i = 0; i < 5; ++i) {
            uint64_t value = (uint64_t)le32(raw + pos) | ((uint64_t)le32(raw + pos + 4) << 32);
            memcpy(fields[i], &value, sizeof(value)); pos += 8;
        }
        memcpy(parsed_info.dept_funding, raw + pos, 6); pos += 6;
        for (unsigned i = 0; i < 6; ++i) { parsed_info.dept_expense[i] = le32(raw + pos); pos += 4; }
        if (version >= 2) {
            uint64_t bits = (uint64_t)le32(raw + pos) | ((uint64_t)le32(raw + pos + 4) << 32);
            saved_seed = bits; pos += 8;
            bits = (uint64_t)le32(raw + pos) | ((uint64_t)le32(raw + pos + 4) << 32);
            int64_t saved_treasury;
            memcpy(&saved_treasury, &bits, sizeof(saved_treasury));
            meta->global_seed = saved_seed;
            player->treasury_simoleons = saved_treasury;
            pos += 8;
            if (version >= 3) {
                meta->current_tick = (uint64_t)le32(raw + pos) | ((uint64_t)le32(raw + pos + 4) << 32);
                pos += 8;
                meta->current_month_index = (uint16_t)(raw[pos] | ((uint16_t)raw[pos + 1] << 8));
            }
        } else if (parsed_info.valid && info.size >= 24)
            player->treasury_simoleons = (int32_t)le32(info.data + 20);
        uint64_t sim_r = 0, sim_c = 0, sim_i = 0;
        sc3k_calc_zone_census(state, meta, &sim_r, &sim_c, &sim_i);
        parsed_info.initial_sim_pop = (int64_t)sim_r;
        sc3k_parsed_budget_t empty_budget = {0};
        uint16_t start_day = parsed_info.valid ? (uint16_t)(parsed_info.day_of_year - 1u) : 0;
        if (version == 1)
            meta->global_seed = compute_city_world_seed(side, info, &empty_budget, sim_r, sim_c, sim_i,
                                                        0, parsed_info.initial_ytd_cashflow, start_day);
        if (info_out) *info_out = parsed_info;
        free(raw);
        return true;
    }
    uint16_t start_day_0 = (parsed_info.valid && parsed_info.day_of_year >= 1u &&
                            parsed_info.day_of_year <= 365u)
        ? (uint16_t)(parsed_info.day_of_year - 1u) : 0u;
    unsigned completed_months = parsed_info.valid ? completed_months_from_doy(parsed_info.day_of_year) : 0u;
    sc3k_parsed_budget_t budget = {0};
    unsigned n = unpack_city(state, meta, blob, completed_months, &budget);
    if (n) {
        activate_city(state, meta, n);
        uint64_t sim_r = 0, sim_c = 0, sim_i = 0;
        sc3k_calc_zone_census(state, meta, &sim_r, &sim_c, &sim_i);
        int64_t net_fixed_cost = 0, initial_ytd = 0;
        if (budget.found) {
            if (budget.loan_exp_mo > (uint64_t)(INT64_MAX / 4) ||
                budget.loan_exp_ytd > (uint64_t)(INT64_MAX / 4)) {
                return false;
            }
            int64_t non_tax_inc_mo = (int64_t)budget.ord_inc_mo + budget.transit_inc_mo +
                                     budget.nd_inc_mo + budget.bd_inc_mo;
            int64_t other_exp_mo = (int64_t)budget.ord_exp_mo + budget.nd_exp_mo +
                                   (int64_t)budget.loan_exp_mo;
            net_fixed_cost = (budget.dept_exp_total + other_exp_mo) - non_tax_inc_mo;
            int64_t ytd_inc = (int64_t)budget.r_ytd + budget.c_ytd + budget.i_ytd +
                              budget.ord_inc_ytd + budget.transit_inc_ytd +
                              budget.nd_inc_ytd + budget.bd_inc_ytd;
            int64_t ytd_exp = budget.dept_exp_ytd + budget.ord_exp_ytd + budget.nd_exp_ytd +
                              (int64_t)budget.loan_exp_ytd;
            initial_ytd = ytd_inc - ytd_exp;
            if (!sc3k_sim_set_classic_budget_c(meta, budget.r_inc, budget.c_inc, budget.i_inc,
                                               budget.r_tax, budget.c_tax, budget.i_tax,
                                               sim_r, sim_c, sim_i,
                                               net_fixed_cost, initial_ytd, start_day_0)) {
                return false;
            }
            if (parsed_info.valid) {
                parsed_info.monthly_tax_income = (int64_t)budget.r_inc + budget.c_inc + budget.i_inc;
                parsed_info.monthly_dept_expense = budget.dept_exp_total;
                parsed_info.monthly_non_tax_income = non_tax_inc_mo;
                parsed_info.monthly_other_expense = other_exp_mo;
                parsed_info.initial_ytd_cashflow = initial_ytd;
                memcpy(parsed_info.dept_funding, budget.dept_funding, sizeof(parsed_info.dept_funding));
                memcpy(parsed_info.dept_expense, budget.dept_expense, sizeof(parsed_info.dept_expense));
            }
        } else sc3k_sim_reset_classic_budget_c(meta);
        meta->global_seed = compute_city_world_seed(n, info, &budget, sim_r, sim_c, sim_i,
                                                    net_fixed_cost, initial_ytd, start_day_0);
        if (parsed_info.valid && info.size >= 24) {
            meta->players[0].treasury_simoleons = (int32_t)le32(info.data + 20);
        } else if (!parsed_info.valid) {
            meta->players[0].treasury_simoleons = 20000;
            const char *slash = strrchr(path, '/');
            const char *base = slash ? slash + 1 : path;
            const char *dot = strrchr(base, '.');
            size_t nlen = (dot && dot > base) ? (size_t)(dot - base) : strlen(base);
            if (nlen >= sizeof(parsed_info.city_name)) nlen = sizeof(parsed_info.city_name) - 1;
            memcpy(parsed_info.city_name, base, nlen);
            parsed_info.city_name[nlen] = '\0';
            snprintf(parsed_info.mayor_name, sizeof(parsed_info.mayor_name), "Mayor");
        }
        if (parsed_info.valid)
            parsed_info.initial_sim_pop = (int64_t)sim_r;
        if (info_out)
            *info_out = parsed_info;
    }
    return n != 0;
}

bool sc3k_load_sc3_city_info(const char *path, sc3k_city_state_t *state,
                             sc3k_world_meta_t *meta, sc3k_city_info_t *info_out)
{
    if (info_out)
        *info_out = (sc3k_city_info_t){0};
    if (!path || !state || !meta)
        return false;
    sc3k_archive_t archive;
    if (!sc3k_archive_open(&archive, path))
        return false;
    bool ok = load_sc3_city_from_archive(&archive, path, state, meta, info_out);
    sc3k_archive_close(&archive);
    return ok;
}

static void init_loaded_milestones(sc3k_sim_ext_t *ext, const sc3k_city_info_t *info,
                                   const sc3k_city_state_t *state, const sc3k_world_meta_t *meta)
{
    static const int64_t thresholds[] = {2000, 10000, 50000, 100000, 500000};
    int64_t pop = sc3k_display_population(info, state, meta);
    ext->last_milestone_year = ext->city_start_year + meta->current_month_index / 12u;
    ext->pop_milestone_tier = 0;
    while (ext->pop_milestone_tier < sizeof thresholds / sizeof thresholds[0] &&
           pop >= thresholds[ext->pop_milestone_tier]) ++ext->pop_milestone_tier;
}

bool sc3k_load_sc3_city_ext(const char *path, sc3k_city_state_t *state,
                            sc3k_world_meta_t *meta, sc3k_city_info_t *info_out,
                            sc3k_sim_ext_t *ext_out)
{
    if (info_out)
        *info_out = (sc3k_city_info_t){0};
    if (!path || !state || !meta) return false;
    sc3k_archive_t archive;
    if (!sc3k_archive_open(&archive, path)) return false;
    sc3k_city_info_t info;
    if (!load_sc3_city_from_archive(&archive, path, state, meta, &info)) {
        sc3k_archive_close(&archive); return false;
    }
    if (info_out) *info_out = info;
    if (!ext_out) {
        sc3k_archive_close(&archive); return true;
    }
    sc3k_sim_ext_init(ext_out, (uint32_t)meta->global_seed, info.valid ? info.year : 2000);
    section_t txes = city_entry(&archive, 0x53455854u);
    if (!txes.data) {
        ext_out->last_month = meta->current_month_index;
        if (meta->ruleset == 0) ext_out->last_month_done = true;
        if (info.valid && (info.monthly_dept_expense > 0 || info.dept_expense[0] > 0 ||
            info.dept_funding[0] > 0 || info.dept_funding[1] > 0 ||
            info.dept_funding[2] > 0 || info.dept_funding[3] > 0 ||
            info.dept_funding[4] > 0 || info.dept_funding[5] > 0)) {
            for (unsigned k = 0; k < 6; ++k)
                ext_out->dept_funding[k] = info.dept_funding[k] > 120 ? 120 : info.dept_funding[k];
        }
        init_loaded_milestones(ext_out, &info, state, meta);
        sc3k_sim_ext_update_advisors(ext_out, state, meta, info_out ? info_out : &info);
        sc3k_archive_close(&archive); return true;
    }
    if (txes.size < 8 || le32(txes.data) != 0x53455854u) {
        sc3k_archive_close(&archive); return false;
    }
    uint32_t version = le32(txes.data + 4);
    const size_t v5_base_size = 181 + SC3K_MAX_DISASTERS * 25 + 63 + SC3K_HISTORY_MONTHS * 40 + 427;
    if (!((version == 1 && txes.size == 178) || (version == 2 && txes.size == 179) ||
          (version == 3 && txes.size == 181 + SC3K_MAX_DISASTERS * 25) ||
          (version == 4 && txes.size == v5_base_size - 427) ||
          (version == 5 && txes.size >= v5_base_size) ||
          (version == 6 && txes.size >= v5_base_size + 2) ||
          (version == 7 && txes.size >= v5_base_size + 4))) {
        sc3k_archive_close(&archive); return false;
    }
    ext_out->business_deals_mask = version >= 6 ? (txes.data[v5_base_size] & 31u) : 0;
    if ((version == 5 && txes.size > v5_base_size) || version >= 6) {
        size_t pos = v5_base_size + (version >= 6 ? 1u : 0u);
        unsigned count = txes.data[pos++];
        if (count > SC3K_MAX_CUSTOM_BLDS) { sc3k_archive_close(&archive); return false; }
        for (unsigned i = 0; i < count; ++i) {
            if (txes.size - pos < 3) { sc3k_archive_close(&archive); return false; }
            uint16_t occ = le16(txes.data + pos); pos += 2;
            if (occ < SC3K_CUSTOM_BLD_BASE || occ >= SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE) {
                sc3k_archive_close(&archive); return false;
            }
            for (unsigned j = 0; j < i; ++j) if (ext_out->custom_bld_refs[j].occ_id == occ) {
                sc3k_archive_close(&archive); return false;
            }
            unsigned len = txes.data[pos++];
            if (!len || len >= 48 || len > txes.size - pos || memchr(txes.data + pos, 0, len)) {
                sc3k_archive_close(&archive); return false;
            }
            ext_out->custom_bld_refs[i].occ_id = occ;
            memcpy(ext_out->custom_bld_refs[i].filename, txes.data + pos, len);
            ext_out->custom_bld_refs[i].filename[len] = '\0'; pos += len;
        }
        if (version == 7) {
            if (pos >= txes.size) { sc3k_archive_close(&archive); return false; }
            unsigned historical = txes.data[pos++];
            if (historical > SC3K_MAX_HISTORICAL || txes.size - pos < (size_t)historical * 4u) { sc3k_archive_close(&archive); return false; }
            for (unsigned i = 0; i < historical; ++i) {
                uint16_t x = le16(txes.data + pos), y = le16(txes.data + pos + 2); pos += 4;
                if (x >= meta->active_map_size || y >= meta->active_map_size) continue;
                unsigned j = ext_out->historical_count++;
                ext_out->historical_x[j] = x; ext_out->historical_y[j] = y;
            }
            if (pos >= txes.size) { sc3k_archive_close(&archive); return false; }
            unsigned signs = txes.data[pos++];
            if (signs > SC3K_MAX_SIGNPOSTS) { sc3k_archive_close(&archive); return false; }
            for (unsigned i = 0; i < signs; ++i) {
                if (txes.size - pos < 5u) { sc3k_archive_close(&archive); return false; }
                uint16_t x = le16(txes.data + pos), y = le16(txes.data + pos + 2); pos += 4;
                unsigned len = txes.data[pos++];
                if (len > 31 || len > txes.size - pos || memchr(txes.data + pos, 0, len)) { sc3k_archive_close(&archive); return false; }
                if (x < meta->active_map_size && y < meta->active_map_size) {
                    sc3k_signpost_t *sign = &ext_out->signposts[i];
                    sign->x = x; sign->y = y; sign->active = true;
                    memcpy(sign->text, txes.data + pos, len); sign->text[len] = '\0';
                }
                pos += len;
            }
        }
        if (pos != txes.size) { sc3k_archive_close(&archive); return false; }
        ext_out->custom_bld_ref_count = (uint8_t)count;
    }
    const uint8_t *p = txes.data + 8;
    ext_out->rng_state = le32(p); p += 4;
    ext_out->tick_count = le32(p); p += 4;
    ext_out->last_month = le16(p); p += 2;
    ext_out->auto_disasters = *p++ != 0;
    ext_out->ordinances_mask = le32(p); p += 4;
    memcpy(ext_out->dept_funding, p, 6); p += 6;
    for (unsigned k = 0; k < 6u; ++k)
        if (ext_out->dept_funding[k] > 120u) ext_out->dept_funding[k] = 120u;
    ext_out->rewards_unlocked_mask = le32(p); p += 4;
    ext_out->city_start_year = le32(p); p += 4;
    ext_out->eq = *p++; ext_out->le = *p++; ext_out->aura = (int8_t)*p++;
    for (unsigned i = 0; i < 4; ++i) {
        sc3k_loan_t *loan = &ext_out->loans[i];
        loan->active = *p++ != 0;
        loan->principal = (int32_t)le32(p); p += 4;
        loan->remaining = (int32_t)le32(p); p += 4;
        loan->monthly_payment = (int32_t)le32(p); p += 4;
        loan->months_left = le16(p); p += 2;
    }
    for (unsigned i = 0; i < 3; ++i) {
        sc3k_neighbor_deal_t *deal = &ext_out->deals[i];
        deal->resource = *p++; deal->mode = *p++;
        deal->monthly_cost = (int32_t)le32(p); p += 4;
        deal->capacity = (int32_t)le32(p); p += 4;
    }
    for (unsigned i = 0; i < 8; ++i) {
        sc3k_dispatch_marker_t *dispatch = &ext_out->dispatches[i];
        dispatch->kind = *p++; dispatch->x = le16(p); p += 2;
        dispatch->y = le16(p); p += 2; dispatch->active = *p++ != 0;
    }
    ext_out->last_month_done = version >= 2 ? (*p++ != 0) : (ext_out->tick_count > 0);
    if (version >= 3) {
        ext_out->quake_shake_ticks = le16(p); p += 2;
        for (unsigned i = 0; i < SC3K_MAX_DISASTERS; ++i) {
            sc3k_disaster_node_t *d = &ext_out->disasters[i];
            d->kind = *p++; d->x = le16(p); p += 2; d->y = le16(p); p += 2;
            uint32_t bits;
            _Static_assert(sizeof(bits) == sizeof(d->fx), "float must be 32 bits");
            bits = le32(p); p += 4; memcpy(&d->fx, &bits, sizeof(bits));
            bits = le32(p); p += 4; memcpy(&d->fy, &bits, sizeof(bits));
            bits = le32(p); p += 4; memcpy(&d->vx, &bits, sizeof(bits));
            bits = le32(p); p += 4; memcpy(&d->vy, &bits, sizeof(bits));
            d->ttl = le16(p); p += 2; d->intensity = *p++; d->active = *p++ != 0;
            if (!d->active || d->kind < 1 || d->kind > SC3K_DISASTER_LOCUSTS ||
                d->x >= meta->active_map_size || d->y >= meta->active_map_size ||
                !isfinite(d->fx) || !isfinite(d->fy) || !isfinite(d->vx) || !isfinite(d->vy) ||
                d->fx < 0.0f || d->fx >= (float)meta->active_map_size ||
                d->fy < 0.0f || d->fy >= (float)meta->active_map_size ||
                fabsf(d->vx) > 16.0f || fabsf(d->vy) > 16.0f)
                *d = (sc3k_disaster_node_t){0};
        }
    }
    if (version >= 4) {
        ext_out->power_capacity = le32(p); p += 4;
        ext_out->power_demand = le32(p); p += 4;
        ext_out->power_aging_plants = *p++; ext_out->power_brownout = *p++ != 0;
        ext_out->water_capacity = le32(p); p += 4;
        ext_out->water_demand = le32(p); p += 4;
        ext_out->salt_pumps = *p++; ext_out->fresh_pumps = *p++;
        ext_out->garbage_tons = le32(p); p += 4;
        ext_out->landfill_cap = le32(p); p += 4;
        ext_out->incinerator_cap = le32(p); p += 4;
        ext_out->garbage_overflow = *p++ != 0;
        ext_out->seaport_count = *p++; ext_out->airport_count = *p++;
        ext_out->last_ord_net = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
        ext_out->last_loan_cost = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
        ext_out->last_deal_net = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
        ext_out->history_count = le16(p); p += 2;
        ext_out->history_head = le16(p); p += 2;
        if (ext_out->history_count > SC3K_HISTORY_MONTHS) ext_out->history_count = SC3K_HISTORY_MONTHS;
        if (ext_out->history_head >= SC3K_HISTORY_MONTHS) ext_out->history_head = SC3K_HISTORY_MONTHS - 1;
        for (unsigned i = 0; i < SC3K_HISTORY_MONTHS; ++i) {
            sc3k_history_point_t *h = &ext_out->history[i];
            h->pop = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
            h->treasury = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
            h->cashflow = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
            h->demand_r = (int8_t)*p++; h->demand_c = (int8_t)*p++; h->demand_i = (int8_t)*p++;
            h->pollution = *p++; h->crime = *p++; h->land_value = *p++; h->traffic = *p++;
            h->power_pct = *p++; h->water_pct = *p++; h->eq = *p++; h->le = *p++;
            h->aura = (int8_t)*p++; h->garbage_tons = le32(p); p += 4;
        }
    }
    if (version >= 5) {
        sc3k_scenario_goal_t *s = &ext_out->scenario;
        s->active = *p++ != 0; s->status = *p++; if (s->status > 2) s->status = 2;
        memcpy(s->title, p, 48); p += 48; s->title[47] = 0;
        memcpy(s->objective, p, 96); p += 96; s->objective[95] = 0;
        s->start_month = le16(p); p += 2; s->time_limit_months = le16(p); p += 2;
        s->target_pop = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
        s->target_treasury = (int64_t)((uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32); p += 8;
        s->max_avg_pollution = *p++; s->max_avg_crime = *p++; s->require_no_fires = *p++ != 0;
        sc3k_petition_t *q = &ext_out->petition;
        q->active = *p++ != 0; q->kind = *p++; if (q->kind > 4) q->kind = 4;
        memcpy(q->petitioner, p, 32); p += 32; q->petitioner[31] = 0;
        memcpy(q->title, p, 48); p += 48; q->title[47] = 0;
        memcpy(q->message, p, 112); p += 112; q->message[111] = 0;
        memcpy(q->approve_label, p, 24); p += 24; q->approve_label[23] = 0;
        memcpy(q->deny_label, p, 24); p += 24; q->deny_label[23] = 0;
        q->aura_approve = (int32_t)le32(p); p += 4; q->aura_deny = (int32_t)le32(p); p += 4;
        q->cost_approve = (int32_t)le32(p); p += 4;
        ext_out->tutorial_active = *p++ != 0; ext_out->tutorial_mask = *p++;
        ext_out->last_petition_month = le16(p);
    }
    ext_out->txes_loaded = true;
    init_loaded_milestones(ext_out, &info, state, meta);
    sc3k_sim_ext_update_advisors(ext_out, state, meta, info_out ? info_out : &info);
    sc3k_archive_close(&archive);
    return true;
}

bool sc3k_load_sc3_city_meta(const char *path, sc3k_city_state_t *state,
                             sc3k_world_meta_t *meta, char *city_name_out,
                             size_t name_cap, uint32_t *year_out, int64_t *pop_out)
{
    sc3k_city_info_t info;
    if (!sc3k_load_sc3_city_info(path, state, meta, &info))
        return false;
    if (city_name_out && name_cap) {
        size_t copied = info.valid ? strlen(info.city_name) : 0;
        if (copied >= name_cap)
            copied = name_cap - 1;
        memcpy(city_name_out, info.city_name, copied);
        city_name_out[copied] = '\0';
    }
    if (year_out)
        *year_out = info.valid ? info.year : 0;
    if (pop_out)
        *pop_out = info.valid ? info.population : 0;
    return true;
}

bool sc3k_load_sc3_city(const char *path, sc3k_city_state_t *state, sc3k_world_meta_t *meta)
{
    return sc3k_load_sc3_city_info(path, state, meta, NULL);
}
