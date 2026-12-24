#include "sc3k_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sc3k_xa_stream {
    const uint8_t *data;
    uint8_t *owned;
    size_t len, offset, total_frames, position, block_frames, block_pos;
    uint32_t rate;
    uint16_t channels;
    bool loop;
    int32_t prev1[2], prev2[2];
    int16_t block[28 * 2];
};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

sc3k_xa_stream_t *sc3k_xa_stream_open_mem(const uint8_t *data, size_t len, bool loop)
{
    if (!data || len < 24 ||
        (memcmp(data, "XA\0\0", 4) && memcmp(data, "XAI\0", 4) && memcmp(data, "XAJ\0", 4)))
        return NULL;
    uint32_t size = le32(data + 4), rate = le32(data + 12);
    uint16_t channels = le16(data + 10);
    if (!size || size > (256u << 20) || le16(data + 8) != 1 ||
        (channels != 1 && channels != 2) || !rate || rate > 192000 ||
        le16(data + 22) != 16 || size % (2u * channels))
        return NULL;
    const size_t total_frames = size / (2u * channels);
    /* Each channel uses one control byte per block and one byte per frame pair. */
    const size_t blocks = total_frames / 28 + (total_frames % 28 != 0);
    const size_t steps = total_frames / 2 + (total_frames % 2 != 0);
    if (blocks + steps > (len - 24) / channels) return NULL;
    sc3k_xa_stream_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->data = data; s->len = len; s->offset = 24;
    s->total_frames = total_frames; s->rate = rate;
    s->channels = channels; s->loop = loop;
    return s;
}

sc3k_xa_stream_t *sc3k_xa_stream_open_file(const char *path, bool loop)
{
    if (!path) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    size_t len = (size_t)n;
    uint8_t *data = malloc(len ? len : 1);
    if (!data) { fclose(f); return NULL; }
    bool ok = fread(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    sc3k_xa_stream_t *s = ok ? sc3k_xa_stream_open_mem(data, len, loop) : NULL;
    if (!s) free(data); else s->owned = data;
    return s;
}

void sc3k_xa_stream_close(sc3k_xa_stream_t *s)
{
    if (s) { free(s->owned); free(s); }
}

void sc3k_xa_stream_info(const sc3k_xa_stream_t *s, uint32_t *rate, uint16_t *channels, size_t *frames)
{
    if (rate) *rate = s ? s->rate : 0;
    if (channels) *channels = s ? s->channels : 0;
    if (frames) *frames = s ? s->total_frames : 0;
}

static bool decode_block(sc3k_xa_stream_t *s)
{
    static const int32_t c1[4] = {0, 240, 460, 392};
    static const int32_t c2[4] = {0, 0, -208, -220};
    size_t chs = s->channels, available = s->len - s->offset;
    if (available < chs) return false;
    const uint8_t *p = s->data + s->offset;
    size_t steps = (available - chs) / chs;
    if (steps > 14) steps = 14;
    if (!steps) return false;
    for (size_t step = 0; step < steps; ++step) {
        for (size_t ch = 0; ch < chs; ++ch) {
            unsigned ctrl = p[ch], byte = p[chs + step * chs + ch];
            unsigned idx = (ctrl >> 4) & 3u;
            int32_t scale = (int32_t)1 << (20u - (ctrl & 15u));
            for (size_t half = 0; half < 2; ++half) {
                int32_t nib = (int32_t)(half ? byte & 15u : byte >> 4);
                if (nib >= 8) nib -= 16;
                int32_t value = nib * scale + s->prev1[ch] * c1[idx] + s->prev2[ch] * c2[idx] + 128;
                /* Division with floor matches an arithmetic right shift for negative values. */
                int32_t sample = value >= 0 ? value / 256 : -1 - ((-1 - value) / 256);
                if (sample < -32768) sample = -32768;
                if (sample > 32767) sample = 32767;
                s->prev2[ch] = s->prev1[ch]; s->prev1[ch] = sample;
                s->block[(step * 2 + half) * chs + ch] = (int16_t)sample;
            }
        }
    }
    s->offset += chs + steps * chs;
    s->block_pos = 0; s->block_frames = steps * 2;
    return true;
}

size_t sc3k_xa_stream_read_pcm(sc3k_xa_stream_t *s, int16_t *out, size_t max_frames)
{
    if (!s || !out || max_frames > SIZE_MAX / sizeof(*out) / s->channels) return 0;
    size_t done = 0;
    while (done < max_frames) {
        if (s->position == s->total_frames) {
            if (!s->loop) break;
            s->position = 0; s->offset = 24; s->block_pos = s->block_frames = 0;
            memset(s->prev1, 0, sizeof(s->prev1)); memset(s->prev2, 0, sizeof(s->prev2));
        }
        if (s->block_pos == s->block_frames && !decode_block(s)) break;
        size_t count = s->block_frames - s->block_pos;
        if (count > s->total_frames - s->position) count = s->total_frames - s->position;
        if (count > max_frames - done) count = max_frames - done;
        memcpy(out + done * s->channels, s->block + s->block_pos * s->channels,
               count * s->channels * sizeof(*out));
        done += count; s->position += count; s->block_pos += count;
    }
    return done;
}

size_t sc3k_xa_stream_read_stereo(sc3k_xa_stream_t *s, int16_t *out, size_t max_frames)
{
    if (!out || max_frames > SIZE_MAX / (2 * sizeof(*out))) return 0;
    size_t done = 0;
    if (s && s->channels == 2) done = sc3k_xa_stream_read_pcm(s, out, max_frames);
    else if (s) {
        int16_t mono[512];
        while (done < max_frames) {
            size_t count = max_frames - done;
            if (count > 512) count = 512;
            size_t got = sc3k_xa_stream_read_pcm(s, mono, count);
            for (size_t i = 0; i < got; ++i) out[(done + i) * 2] = out[(done + i) * 2 + 1] = mono[i];
            done += got;
            if (got < count) break;
        }
    }
    memset(out + done * 2, 0, (max_frames - done) * 2 * sizeof(*out));
    return done;
}

bool sc3k_xa_decode_all(const uint8_t *src, size_t len, int16_t **pcm, size_t *frames, uint32_t *rate, uint16_t *channels)
{
    if (!pcm || !frames || !rate || !channels) return false;
    *pcm = NULL; *frames = 0; *rate = 0; *channels = 0;
    sc3k_xa_stream_t *s = sc3k_xa_stream_open_mem(src, len, false);
    if (!s) return false;
    int16_t *buf = malloc(s->total_frames * s->channels * sizeof(*buf));
    if (!buf) { sc3k_xa_stream_close(s); return false; }
    if (sc3k_xa_stream_read_pcm(s, buf, s->total_frames) < s->total_frames) {
        free(buf);
        sc3k_xa_stream_close(s);
        return false;
    }
    *frames = s->total_frames;
    *rate = s->rate; *channels = s->channels; *pcm = buf;
    sc3k_xa_stream_close(s);
    return true;
}

static float unit(float x)
{
    if (!(x >= 0.0f)) return 0.0f;
    return x > 1.0f ? 1.0f : x;
}

void sc3k_audio_mixer_init(sc3k_audio_mixer_t *mix)
{
    if (mix) memset(mix, 0, sizeof(*mix));
}

void sc3k_audio_mixer_set_music(sc3k_audio_mixer_t *mix, sc3k_xa_stream_t *music, float gain)
{
    if (mix) { mix->music = music; mix->music_gain = unit(gain); }
}

bool sc3k_audio_mixer_play_sfx(sc3k_audio_mixer_t *mix, const int16_t *pcm, size_t frames, uint16_t channels, float gain, float pan)
{
    if (!mix || !pcm || !frames || (channels != 1 && channels != 2) ||
        frames > SIZE_MAX / sizeof(*pcm) / channels) return false;
    gain = unit(gain);
    if (!(pan >= -1.0f)) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    for (size_t i = 0; i < SC3K_MIXER_MAX_VOICES; ++i) {
        sc3k_audio_voice_t *v = &mix->voices[i];
        if (!v->pcm) {
            v->pcm = pcm; v->frames = frames; v->position = 0; v->channels = channels;
            v->left_gain = gain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
            v->right_gain = gain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
            return true;
        }
    }
    return false;
}

void sc3k_audio_mixer_render(sc3k_audio_mixer_t *mix, int16_t *out, size_t frames)
{
    if (!out || frames > SIZE_MAX / (2 * sizeof(*out))) return;
    while (frames) {
        size_t count = frames > 512 ? 512 : frames;
        int16_t music[512 * 2] = {0};
        if (mix && mix->music) sc3k_xa_stream_read_stereo(mix->music, music, count);
        for (size_t i = 0; i < count; ++i) {
            float l = mix ? music[i * 2] * mix->music_gain : 0.0f;
            float r = mix ? music[i * 2 + 1] * mix->music_gain : 0.0f;
            if (mix) for (size_t j = 0; j < SC3K_MIXER_MAX_VOICES; ++j) {
                sc3k_audio_voice_t *v = &mix->voices[j];
                if (!v->pcm) continue;
                l += v->pcm[v->position * v->channels] * v->left_gain;
                r += v->pcm[v->position * v->channels + (v->channels - 1)] * v->right_gain;
                if (++v->position == v->frames) v->pcm = NULL;
            }
            if (l > 32767.0f) l = 32767.0f;
            if (l < -32768.0f) l = -32768.0f;
            if (r > 32767.0f) r = 32767.0f;
            if (r < -32768.0f) r = -32768.0f;
            out[i * 2] = (int16_t)l; out[i * 2 + 1] = (int16_t)r;
        }
        out += count * 2; frames -= count;
    }
}
