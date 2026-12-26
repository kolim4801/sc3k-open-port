#include "sc3k_internal.h"

#include <math.h>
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

bool sc3k_xa_stream_at_end(const sc3k_xa_stream_t *s)
{
    return !s || (!s->loop && s->position >= s->total_frames);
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

bool sc3k_wav_decode_all(const uint8_t *src, size_t len, int16_t **pcm,
                         size_t *frames, uint32_t *rate, uint16_t *channels)
{
    if (pcm) *pcm = NULL;
    if (frames) *frames = 0;
    if (rate) *rate = 0;
    if (channels) *channels = 0;
    if (!pcm || !frames || !rate || !channels || !src || len < 12 ||
        memcmp(src, "RIFF", 4) || memcmp(src + 8, "WAVE", 4)) return false;
    uint32_t riff_size = le32(src + 4);
    if (riff_size < 4 || (uint64_t)riff_size + 8 > len) return false;
    size_t end = (size_t)riff_size + 8, pos = 12, data_len = 0;
    const uint8_t *data = NULL, *fmt = NULL;
    size_t fmt_len = 0;
    while (pos < end) {
        if (end - pos < 8) return false;
        size_t chunk_len = le32(src + pos + 4);
        const uint8_t *chunk = src + pos + 8;
        pos += 8;
        if (chunk_len > end - pos) return false;
        if (!memcmp(chunk - 8, "fmt ", 4) && !fmt) { fmt = chunk; fmt_len = chunk_len; }
        if (!memcmp(chunk - 8, "data", 4) && !data) { data = chunk; data_len = chunk_len; }
        pos += chunk_len;
        if (chunk_len & 1) {
            if (pos == end) return false;
            ++pos;
        }
    }
    if (!fmt || fmt_len < 16 || !data || le16(fmt) != 1) return false;
    uint16_t ch = le16(fmt + 2), bits = le16(fmt + 14);
    uint32_t hz = le32(fmt + 4);
    if ((ch != 1 && ch != 2) || (bits != 8 && bits != 16) ||
        hz < 1000 || hz > 192000) return false;
    size_t stride = ch * (bits / 8u);
    if (data_len % stride) return false;
    size_t count = data_len / (bits / 8u);
    if (count > SIZE_MAX / sizeof(int16_t)) return false;
    int16_t *out = malloc(count ? count * sizeof(*out) : sizeof(*out));
    if (!out) return false;
    for (size_t i = 0; i < count; ++i) {
        if (bits == 8) out[i] = (int16_t)(((int)data[i] - 128) * 256);
        else {
            uint16_t v = le16(data + i * 2);
            out[i] = (int16_t)(v < 32768 ? (int32_t)v : (int32_t)v - 65536);
        }
    }
    *pcm = out; *frames = data_len / stride; *rate = hz; *channels = ch;
    return true;
}

bool sc3k_audio_decode_file_22k(const char *path, int16_t **pcm, size_t *frames, uint16_t *channels)
{
    if (pcm) *pcm = NULL;
    if (frames) *frames = 0;
    if (channels) *channels = 0;
    if (!path || !pcm || !frames || !channels) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long n = ftell(f);
    if (n < 0 || n > (16L << 20) || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }
    size_t len = (size_t)n;
    uint8_t *data = malloc(len ? len : 1);
    if (!data) { fclose(f); return false; }
    bool ok = fread(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    int16_t *decoded = NULL;
    size_t count = 0;
    uint32_t hz = 0;
    uint16_t ch = 0;
    if (ok && len >= 4 && !memcmp(data, "RIFF", 4))
        ok = sc3k_wav_decode_all(data, len, &decoded, &count, &hz, &ch);
    else if (ok && len >= 4 && (!memcmp(data, "XA\0\0", 4) ||
             !memcmp(data, "XAI\0", 4) || !memcmp(data, "XAJ\0", 4)))
        ok = sc3k_xa_decode_all(data, len, &decoded, &count, &hz, &ch);
    else ok = false;
    free(data);
    if (!ok) { free(decoded); return false; }
    if (hz != 22050 && count) {
        if (count > (SIZE_MAX - hz + 1) / 22050) { free(decoded); return false; }
        size_t out_count = (count * 22050 + hz - 1) / hz;
        const size_t max_decoded_bytes = 16u * 1024u * 1024u;
        if (out_count > max_decoded_bytes / (sizeof(*decoded) * ch)) { free(decoded); return false; }
        int16_t *out = malloc(out_count * ch * sizeof(*out));
        if (!out) { free(decoded); return false; }
        size_t index = 0;
        uint32_t frac = 0;
        for (size_t i = 0; i < out_count; ++i) {
            size_t next = index + 1 < count ? index + 1 : index;
            for (size_t c = 0; c < ch; ++c) {
                int32_t a = decoded[index * ch + c], b = decoded[next * ch + c];
                out[i * ch + c] = (int16_t)(a + (b - a) * (int64_t)frac / 22050);
            }
            frac += hz;
            index += frac / 22050;
            frac %= 22050;
        }
        free(decoded); decoded = out; count = out_count;
    }
    *pcm = decoded; *frames = count; *channels = ch;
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
    if (mix) { mix->music = music; mix->music_gain = unit(gain); mix->prev_music = NULL; mix->fade_pos = mix->fade_len = 0; }
}

void sc3k_audio_mixer_crossfade_music(sc3k_audio_mixer_t *mix, sc3k_xa_stream_t *music, float gain, size_t fade_frames)
{
    if (!mix) return;
    if (mix->music && mix->music != music && fade_frames) {
        mix->prev_music = mix->music; mix->fade_pos = 0; mix->fade_len = fade_frames;
    } else { mix->prev_music = NULL; mix->fade_pos = mix->fade_len = 0; }
    mix->music = music; mix->music_gain = unit(gain);
}

void sc3k_audio_mixer_set_ambient(sc3k_audio_mixer_t *mix, unsigned slot, sc3k_xa_stream_t *stream, float gain)
{
    if (!mix || slot >= 2) return;
    mix->amb_stream[slot] = stream; mix->amb_gain[slot] = unit(gain);
}

static float soft_clip(float x)
{
    float magnitude = fabsf(x);
    if (magnitude <= 24576.0f) return x;
    float excess = magnitude - 24576.0f;
    float out = 24576.0f + excess / (1.0f + excess / 8191.0f);
    if (out > 32767.0f) out = 32767.0f;
    return x < 0.0f ? -out : out;
}

bool sc3k_audio_mixer_play_sfx(sc3k_audio_mixer_t *mix, const int16_t *pcm, size_t frames, uint16_t channels, float gain, float pan)
{
    if (!mix || !pcm || !frames || (channels != 1 && channels != 2) ||
        frames > SIZE_MAX / sizeof(*pcm) / channels) return false;
    gain = unit(gain);
    if (!(pan >= -1.0f)) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    size_t i = 0;
    while (i < SC3K_MIXER_MAX_VOICES && mix->voices[i].pcm) ++i;
    if (i == SC3K_MIXER_MAX_VOICES) {
        i = 0;
        for (size_t j = 1; j < SC3K_MIXER_MAX_VOICES; ++j)
            if (mix->voices[j].position > mix->voices[i].position) i = j;
    }
    sc3k_audio_voice_t *v = &mix->voices[i];
    v->pcm = pcm; v->frames = frames; v->position = 0; v->channels = channels;
    v->left_gain = gain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
    v->right_gain = gain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
    return true;
}

void sc3k_audio_mixer_render(sc3k_audio_mixer_t *mix, int16_t *out, size_t frames)
{
    if (!out || frames > SIZE_MAX / (2 * sizeof(*out))) return;
    while (frames) {
        size_t count = frames > 512 ? 512 : frames;
        int16_t music[512 * 2] = {0}, previous[512 * 2];
        bool has_fade = mix && mix->prev_music && mix->fade_len != 0;
        size_t active_voices[SC3K_MIXER_MAX_VOICES], active_count = 0;
        if (mix) for (size_t j = 0; j < SC3K_MIXER_MAX_VOICES; ++j)
            if (mix->voices[j].pcm) active_voices[active_count++] = j;
        int16_t ambient[2][512 * 2] = {{0}};
        if (mix && mix->music) sc3k_xa_stream_read_stereo(mix->music, music, count);
        if (has_fade) {
            memset(previous, 0, count * 2 * sizeof(*previous));
            sc3k_xa_stream_read_stereo(mix->prev_music, previous, count);
        }
        if (mix) for (size_t j = 0; j < 2; ++j)
            if (mix->amb_stream[j]) sc3k_xa_stream_read_stereo(mix->amb_stream[j], ambient[j], count);
        for (size_t i = 0; i < count; ++i) {
            float l = mix ? music[i * 2] * mix->music_gain : 0.0f;
            float r = mix ? music[i * 2 + 1] * mix->music_gain : 0.0f;
            if (mix && mix->prev_music && mix->fade_len) {
                float t = (float)mix->fade_pos / (float)mix->fade_len;
                float s = t * t * (3.0f - 2.0f * t);
                l = (previous[i * 2] * (1.0f - s) + music[i * 2] * s) * mix->music_gain;
                r = (previous[i * 2 + 1] * (1.0f - s) + music[i * 2 + 1] * s) * mix->music_gain;
                if (++mix->fade_pos >= mix->fade_len) {
                    mix->prev_music = NULL; mix->fade_pos = mix->fade_len = 0;
                }
            }
            if (mix) for (size_t j = 0; j < 2; ++j) {
                l += ambient[j][i * 2] * mix->amb_gain[j];
                r += ambient[j][i * 2 + 1] * mix->amb_gain[j];
            }
            for (size_t j = 0; j < active_count; ++j) {
                sc3k_audio_voice_t *v = &mix->voices[active_voices[j]];
                if (!v->pcm) continue;
                l += v->pcm[v->position * v->channels] * v->left_gain;
                r += v->pcm[v->position * v->channels + (v->channels - 1)] * v->right_gain;
                if (++v->position == v->frames) v->pcm = NULL;
            }
            if (!(fabsf(l) <= 24576.0f)) l = soft_clip(l);
            if (!(fabsf(r) <= 24576.0f)) r = soft_clip(r);
            out[i * 2] = (int16_t)l; out[i * 2 + 1] = (int16_t)r;
        }
        out += count * 2; frames -= count;
    }
}
