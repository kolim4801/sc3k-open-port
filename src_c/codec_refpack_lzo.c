#include "sc3k_internal.h"

#include <stdlib.h>
#include <string.h>

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint32_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | ((uint32_t)le16(p + 2) << 16);
}

typedef struct {
    const uint8_t *src;
    size_t remaining;
    uint8_t *dst;
    size_t capacity, used;
} decoder_t;

static const uint8_t *take(decoder_t *d, size_t n)
{
    if (n > d->remaining)
        return NULL;
    const uint8_t *p = d->src;
    d->src += n;
    d->remaining -= n;
    return p;
}

static bool literals(decoder_t *d, size_t n)
{
    if (n > d->capacity - d->used)
        return false;
    const uint8_t *p = take(d, n);
    if (!p)
        return false;
    memcpy(d->dst + d->used, p, n);
    d->used += n;
    return true;
}

static bool match(decoder_t *d, size_t distance, size_t n)
{
    if (!distance || distance > d->used || n > d->capacity - d->used)
        return false;
    uint8_t *out = d->dst + d->used;
    size_t copied = n < distance ? n : distance;
    memcpy(out, out - distance, copied);
    // Repeat the prefix already written, doubling it when possible.
    while (copied < n) {
        const size_t remaining = n - copied;
        const size_t count = remaining < copied ? remaining : copied;
        memcpy(out + copied, out, count);
        copied += count;
    }
    d->used += n;
    return true;
}

static bool refpack_header(const uint8_t *p, size_t n)
{
    return n >= 2 && (p[0] == 0x10 || p[0] == 0x90) && p[1] == 0xfb;
}

bool sc3k_refpack_decompress(const uint8_t *src, size_t src_len,
                             uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    if (!out_len)
        return false;
    *out_len = 0;
    if (!src || !dst || !refpack_header(src, src_len))
        return false;
    const size_t header = src[0] == 0x90 ? 6 : 5;
    if (src_len < header)
        return false;
    uint32_t size = 0;
    for (size_t i = 2; i < header; ++i)
        size = (size << 8) | src[i];
    if (size > dst_cap)
        return false;
    decoder_t d = {src + header, src_len - header, dst, size, 0};
    while (d.remaining) {
        const unsigned t = *take(&d, 1);
        size_t plain, length, distance;
        if (t < 0x80) {
            const uint8_t *p = take(&d, 1);
            if (!p)
                return false;
            plain = t & 3;
            length = 3 + ((t >> 2) & 7);
            distance = 1 + ((t & 0x60) << 3) + p[0];
        } else if (t < 0xc0) {
            const uint8_t *p = take(&d, 2);
            if (!p)
                return false;
            plain = p[0] >> 6;
            length = 4 + (t & 63);
            distance = 1 + ((p[0] & 63) << 8) + p[1];
        } else if (t < 0xe0) {
            const uint8_t *p = take(&d, 3);
            if (!p)
                return false;
            plain = t & 3;
            length = 5 + ((t & 12) << 6) + p[2];
            distance = 1 + ((t & 16) << 12) + (p[0] << 8) + p[1];
        } else if (t < 0xfc) {
            if (!literals(&d, 4 * (t - 0xdf)))
                return false;
            continue;
        } else {
            if (!literals(&d, t & 3) || d.used != size || d.remaining)
                return false;
            *out_len = d.used;
            return true;
        }
        if (!literals(&d, plain) || !match(&d, distance, length))
            return false;
    }
    return false;
}

enum { REFPACK_HASH_BITS = 15, REFPACK_HASH_SIZE = 1 << REFPACK_HASH_BITS };

static size_t refpack_hash(const uint8_t *p)
{
    const uint32_t key = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    const uint32_t mixed = key * UINT32_C(2654435761);
    return mixed >> (32 - REFPACK_HASH_BITS);
}

static bool refpack_emit_runs(const uint8_t *src, size_t *start, size_t end,
                              uint8_t *dst, size_t dst_cap, size_t *used)
{
    while (end - *start >= 4) {
        size_t count = (end - *start) & ~(size_t)3;
        if (count > 112)
            count = 112;
        if (count + 1 > dst_cap - *used)
            return false;
        dst[(*used)++] = (uint8_t)(0xdf + count / 4);
        memcpy(dst + *used, src + *start, count);
        *used += count;
        *start += count;
    }
    return true;
}

static size_t refpack_match_opcode(uint8_t op[4], size_t plain,
                                    size_t length, size_t distance)
{
    const size_t offset = distance - 1;
    if (length <= 10 && distance <= 1024) {
        op[0] = (uint8_t)(((offset >> 8) << 5) | ((length - 3) << 2) | plain);
        op[1] = (uint8_t)offset;
        return 2;
    }
    if (length <= 67 && distance <= 16384) {
        op[0] = (uint8_t)(0x80 | (length - 4));
        op[1] = (uint8_t)((plain << 6) | (offset >> 8));
        op[2] = (uint8_t)offset;
        return 3;
    }
    const size_t count = length - 5;
    op[0] = (uint8_t)(0xc0 | ((offset >> 16) << 4) | ((count >> 8) << 2) | plain);
    op[1] = (uint8_t)(offset >> 8);
    op[2] = (uint8_t)offset;
    op[3] = (uint8_t)count;
    return 4;
}

bool sc3k_refpack_compress(const uint8_t *src, size_t src_len,
                           uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    if (!out_len)
        return false;
    *out_len = 0;
    if ((!src && src_len) || !dst || src_len > UINT32_MAX)
        return false;

    const size_t header = src_len > 0xffffffu ? 6 : 5;
    if (dst_cap < header + 1)
        return false;

    uint32_t *positions = NULL;
    if (src_len >= 3) {
        positions = calloc(REFPACK_HASH_SIZE, sizeof(*positions));
        if (!positions)
            return false;
    }

    dst[0] = header == 6 ? 0x90 : 0x10;
    dst[1] = 0xfb;
    for (size_t i = 2; i < header; ++i)
        dst[i] = (uint8_t)(src_len >> (8 * (header - 1 - i)));

    size_t used = header;
    size_t literal_start = 0;
    for (size_t pos = 0; src_len - pos >= 3;) {
        const size_t hash = refpack_hash(src + pos);
        // Store positions plus one so that zero denotes an empty slot.
        const uint32_t entry = positions[hash];
        positions[hash] = (uint32_t)(pos + 1);
        if (!entry || pos - (entry - 1) > 131072) {
            ++pos;
            continue;
        }

        const size_t previous = entry - 1;
        const size_t distance = pos - previous;
        const size_t min_length = distance <= 1024 ? 3 : (distance <= 16384 ? 4 : 5);
        const size_t remaining = src_len - pos;
        const size_t limit = remaining < 1028 ? remaining : 1028;
        size_t length = 0;
        while (length < limit && src[previous + length] == src[pos + length])
            ++length;
        if (length < min_length) {
            ++pos;
            continue;
        }

        if (!refpack_emit_runs(src, &literal_start, pos, dst, dst_cap, &used))
            goto fail;
        const size_t plain = pos - literal_start;
        uint8_t op[4];
        const size_t op_len = refpack_match_opcode(op, plain, length, distance);
        if (op_len + plain > dst_cap - used)
            goto fail;
        memcpy(dst + used, op, op_len);
        memcpy(dst + used + op_len, src + literal_start, plain);
        used += op_len + plain;

        const size_t end = pos + length;
        // Matches can start at any position in the bytes just encoded.
        for (++pos; pos < end && src_len - pos >= 3; ++pos)
            positions[refpack_hash(src + pos)] = (uint32_t)(pos + 1);
        pos = end;
        literal_start = end;
    }

    if (!refpack_emit_runs(src, &literal_start, src_len, dst, dst_cap, &used))
        goto fail;
    const size_t plain = src_len - literal_start;
    if (1 + plain > dst_cap - used)
        goto fail;
    dst[used++] = (uint8_t)(0xfc | plain);
    if (plain)
        memcpy(dst + used, src + literal_start, plain);
    *out_len = used + plain;
    free(positions);
    return true;

fail:
    free(positions);
    return false;
}

static bool lzo_length(decoder_t *d, size_t field, size_t mask, size_t base, size_t *n)
{
    *n = base + field;
    if (field)
        return true;
    *n += mask;
    const uint8_t *p;
    while ((p = take(d, 1)) != NULL) {
        const unsigned b = *p;
        if (*n > SIZE_MAX - 255)
            return false;
        *n += b ? b : 255;
        if (b)
            return true;
    }
    return false;
}

bool sc3k_minilzo_decompress(const uint8_t *src, size_t src_len,
                            uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    if (!out_len)
        return false;
    *out_len = 0;
    if (!src || !dst || src_len < 3)
        return false;
    decoder_t d = {src, src_len, dst, dst_cap, 0};
    // Low opcodes depend on whether the previous literal run was 0, 1..3 or >=4.
    size_t previous = 0;
    if (src[0] > 17) {
        previous = src[0] - 17;
        ++d.src;
        --d.remaining;
        if (!literals(&d, previous))
            return false;
    }
    const uint8_t *token;
    while ((token = take(&d, 1)) != NULL) {
        const unsigned t = *token;
        size_t length, distance, tail;
        if (t < 16 && !previous) {
            if (!lzo_length(&d, t, 15, 3, &previous) || !literals(&d, previous))
                return false;
            continue;
        }
        if (t >= 64 || t < 16) {
            const uint8_t *p = take(&d, 1);
            if (!p)
                return false;
            tail = t & 3;
            if (t >= 64) {
                length = (t >> 5) + 1;
                distance = 1 + ((t >> 2) & 7) + (p[0] << 3);
            } else {
                length = previous >= 4 ? 3 : 2;
                distance = 1 + (t >> 2) + (p[0] << 2) + (previous >= 4 ? 2048 : 0);
            }
        } else {
            const unsigned mask = t >= 32 ? 31 : 7;
            if (!lzo_length(&d, t & mask, mask, 2, &length))
                return false;
            const uint8_t *p = take(&d, 2);
            if (!p)
                return false;
            const unsigned offset = le16(p);
            tail = offset & 3;
            distance = offset >> 2;
            if (t >= 32) {
                ++distance;
            } else {
                distance += (t & 8) << 11;
                if (!distance) {
                    if (t != 17 || offset || d.remaining)
                        return false;
                    *out_len = d.used;
                    return true;
                }
                distance += 16384;
            }
        }
        if (!match(&d, distance, length) || !literals(&d, tail))
            return false;
        previous = tail;
    }
    return false;
}

static uint32_t expand_pixel(uint16_t pixel, bool rgb565)
{
    const uint32_t r = (pixel >> (rgb565 ? 11 : 10)) & 31;
    const uint32_t g = (pixel >> 5) & (rgb565 ? 63u : 31u);
    const uint32_t b = pixel & 31;
    const uint32_t red = (r << 3) | (r >> 2);
    const uint32_t green = rgb565 ? (g << 2) | (g >> 4) : (g << 3) | (g >> 2);
    const uint32_t blue = (b << 3) | (b >> 2);
    return red | (green << 8) | (blue << 16) | 0xff000000u;
}

static bool decode_rows(const uint8_t *data, size_t len, sc3k_sprite_t *s)
{
    if (len < 16)
        return false;
    const size_t total = le32(data);
    const size_t iw = le16(data + 4), ih = le16(data + 6);
    const uint16_t key = le16(data + 12);
    const size_t pixels = 16 + ih * 8;
    if (!iw || iw > s->width || !ih || ih > s->height || pixels > len)
        return false;
    if (total) {
        if (total < pixels || total > len)
            return false;
        len = total;
    }

    // Row offsets count 16-bit pixels from the end of the row table.
    for (size_t y = 0; y < ih; ++y) {
        const uint8_t *row = data + 16 + 8 * y;
        const size_t offset = le32(row);
        const size_t pad = le16(row + 4);
        const size_t run = le16(row + 6) & 0x7fff;
        if (!run)
            continue;
        if (pad > iw || run > iw - pad || offset > (len - pixels) / 2)
            return false;
        const size_t start = pixels + 2 * offset;
        if (run > (len - start) / 2)
            return false;
        uint32_t *dst = s->rgba + y * s->width + pad;
        for (size_t x = 0; x < run; ++x) {
            const uint16_t pixel = le16(data + start + 2 * x);
            dst[x] = key && pixel == key ? 0 : expand_pixel(pixel, s->format == 0x107);
        }
    }
    return true;
}

static bool decode_dat_pixels(const uint8_t *data, size_t len, sc3k_sprite_t *sprite)
{
    if (sprite->format != 0x003)
        return decode_rows(data, len, sprite);
    const size_t count = (size_t)sprite->width * sprite->height;
    if (len != count)
        return false;
    for (size_t i = 0; i < count; ++i)
        sprite->rgba[i] = data[i] * 0x01010101u;
    return true;
}

bool sc3k_decode_sprite_blob(const uint8_t *blob, size_t blob_len, sc3k_sprite_t *out)
{
    if (!out)
        return false;
    *out = (sc3k_sprite_t){0};
    if (!blob || blob_len < 20)
        return false;

    const uint32_t fmt = le32(blob);
    if (fmt == 2u) {
        if (blob_len < 24)
            return false;
        const uint32_t w = le32(blob + 8), h = le32(blob + 12);
        const uint32_t pf = le32(blob + 16), comp_len = le32(blob + 20);
        if (!w || !h || w > 2048 || h > 2048 || (pf != 7u && pf != 3u) ||
            comp_len <= 4 || comp_len > blob_len - 20 || w > SIZE_MAX / h)
            return false;

        const size_t src_len = comp_len - 4;
        const size_t count = (size_t)w * (size_t)h;
        const size_t bpp = pf == 7u ? 2u : 1u;
        sc3k_sprite_t sprite = {.width = (uint16_t)w, .height = (uint16_t)h, .format = fmt};
        if (count > SIZE_MAX / bpp || count > SIZE_MAX / sizeof *sprite.rgba)
            return false;
        const size_t expected = count * bpp;
        uint8_t *unpacked = malloc(expected);
        if (!unpacked)
            return false;

        const uint8_t *src = blob + 24;
        size_t used = 0;
        if (!(refpack_header(src, src_len) &&
              sc3k_refpack_decompress(src, src_len, unpacked, expected, &used) &&
              used == expected)) {
            if (src_len != expected) {
                free(unpacked);
                return false;
            }
            memcpy(unpacked, src, expected);
        }

        sprite.rgba = malloc(count * sizeof *sprite.rgba);
        if (!sprite.rgba) {
            free(unpacked);
            return false;
        }
        if (pf == 7u) {
            for (size_t i = 0; i < count; ++i) {
                const uint16_t px = le16(unpacked + i * 2);
                sprite.rgba[i] = px == 0xf81fu ? 0u : expand_pixel(px, true);
            }
        } else {
            for (size_t i = 0; i < count; ++i)
                sprite.rgba[i] = (uint32_t)unpacked[i] * 0x01010101u;
        }
        free(unpacked);
        *out = sprite;
        return true;
    }

    // DAT stores 32-bit dimensions and counts the size word in its payload.
    const uint32_t w = le32(blob + 8), h = le32(blob + 12);
    size_t len = le32(blob + 16);
    if (!w || !h || w > 2048 || h > 2048 || len <= 4 || len > blob_len - 16)
        return false;
    len -= 4;
    if (fmt != 0x003 && fmt != 0x105 && fmt != 0x107)
        return false;

    const size_t count = (size_t)w * h;
    const size_t cap = fmt == 0x003 ? count : 16 + 8u * h + 2 * count;
    const uint8_t *data = blob + 20;
    const bool refpack = refpack_header(data, len);
    const bool raw = fmt == 0x003 ? len == count :
        len >= 16 && le16(data + 4) && le16(data + 4) <= w &&
        le16(data + 6) && le16(data + 6) <= h && (!le32(data) || le32(data) == len);
    sc3k_sprite_t sprite = {.width = w, .height = h, .format = fmt};
    sprite.rgba = calloc(count, sizeof *sprite.rgba);
    if (!sprite.rgba)
        return false;
    bool ok = false;
    if (refpack || !raw) {
        uint8_t *unpacked = malloc(cap);
        if (unpacked) {
            size_t used = 0;
            const bool decompressed = refpack
                ? sc3k_refpack_decompress(data, len, unpacked, cap, &used)
                : sc3k_minilzo_decompress(data, len, unpacked, cap, &used);
            ok = decompressed && decode_dat_pixels(unpacked, used, &sprite);
            free(unpacked);
        }
    }
    if (!ok && raw) {
        if (refpack)
            memset(sprite.rgba, 0, count * sizeof *sprite.rgba);
        ok = decode_dat_pixels(data, len, &sprite);
    }
    if (!ok) {
        free(sprite.rgba);
        return false;
    }
    *out = sprite;
    return true;
}

void sc3k_sprite_free(sc3k_sprite_t *s)
{
    if (s) {
        free(s->rgba);
        free(s->row_min_x);
        free(s->row_max_x);
        *s = (sc3k_sprite_t){0};
    }
}
