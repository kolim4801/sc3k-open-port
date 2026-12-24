#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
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

struct sc3k_assets {
    archive_node_t *archives;
    asset_slot_t *slots;
    size_t capacity;
    sprite_ref_t *occupants[UINT16_MAX + 1u];
    alias_target_t sprite_alias[UINT16_MAX + 1u];
    _Atomic(const sc3k_sprite_t *) *alias_cache[UINT16_MAX + 1u];
    uint8_t footprint[UINT16_MAX + 1u];
    uint32_t *palettes[5];
    uint32_t palette_ids[5];
    pthread_mutex_t sprite_mu;
    bool sprite_mu_init;
    uint64_t hash_k0, hash_k1;
};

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

static bool read_attrib(sc3k_assets_t *assets, const sc3k_archive_t *archive)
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
            if (!assets->occupants[occ][view].type && !assets->occupants[occ][view].instance)
                assets->occupants[occ][view] = ref;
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

static bool add_file(sc3k_assets_t *assets, const char *path, const char *name, size_t *count)
{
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
    return !is_attrib(name) || read_attrib(assets, &archive);
}

static bool walk_resources(sc3k_assets_t *assets, const char *dir, size_t *count)
{
    struct dirent **files;
    int n = scandir(dir, &files, NULL, alphasort);
    if (n < 0)
        return errno != ENOMEM;
    bool ok = true;
    for (int i = 0; i < n; ++i) {
        const char *name = files[i]->d_name;
        if (ok && strcmp(name, ".") && strcmp(name, "..")) {
            char *path = join_path(dir, name);
            struct stat st;
            if (!path)
                ok = false;
            else if (lstat(path, &st) == 0) {
                if (S_ISDIR(st.st_mode))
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
    return assets;
}

void sc3k_assets_close(sc3k_assets_t *assets)
{
    if (!assets)
        return;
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
    for (size_t y = 0; y < scaled->height; ++y)
        for (size_t x = 0; x < scaled->width; ++x)
            scaled->rgba[y * scaled->width + x] =
                base->rgba[(y / 2) * base->width + x / 2];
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

const sc3k_sprite_t *sc3k_assets_get_occupant_sprite(sc3k_assets_t *assets, uint16_t occ,
                                                     uint8_t zoom, uint8_t rot)
{
    if (!assets)
        return NULL;
    unsigned view = (zoom % ZOOMS) * ROTATIONS + rot % ROTATIONS;
    bool oom = false;
    const sc3k_sprite_t *sprite = assets->occupants[occ]
        ? resolve_sprite_ref(assets, assets->occupants[occ][view], &oom) : NULL;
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
        if (oom)
            return NULL;
        cur = al.id;
    }
    atomic_store_explicit(&assets->alias_cache[occ][view], &sprite_decode_failed,
                          memory_order_release);
    return NULL;
}

void sc3k_assets_get_occupant_footprint(const sc3k_assets_t *assets, uint16_t occ,
                                         uint8_t *tiles_x, uint8_t *tiles_z)
{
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
                    out_budget->nd_exp_ytd = le32(tail + p + 428);
                    out_budget->nd_inc_mo = le32(tail + p + 436);
                    out_budget->bd_inc_mo = le32(tail + p + 444);
                    out_budget->nd_exp_mo = le32(tail + p + 452);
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
    if (!n)
        n = terrain_side(blocks[0].size);
    if (!n || !blocks[0].data || blocks[0].size < 8 + 2 * (n + 1) * (n + 1) ||
        le32(blocks[0].data + 4) != 0x40510625u)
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
    load_terrain(state, blocks[0].data + 8, n);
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
    section_t info = city_entry(&archive, 0x62f42635u);
    section_t blob = city_entry(&archive, 0x035f62a4u);
    sc3k_city_info_t parsed_info = {0};
    read_city_info(info, &parsed_info);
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
                sc3k_archive_close(&archive);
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
                sc3k_archive_close(&archive);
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
        if (info.size >= 24)
            meta->players[0].treasury_simoleons = (int32_t)le32(info.data + 20);
        if (parsed_info.valid)
            parsed_info.initial_sim_pop = (int64_t)sim_r;
        if (info_out)
            *info_out = parsed_info;
    }
    sc3k_archive_close(&archive);
    return n != 0;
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
