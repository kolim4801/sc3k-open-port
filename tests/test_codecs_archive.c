#include "sc3k_internal.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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

static bool test_audio_bank_and_wav(const char *data_dir)
{
    uint8_t mono[44 + 64] = {0}, stereo[44 + 64 * 4] = {0};
    int16_t *pcm = NULL;
    size_t frames = 0;
    uint32_t rate = 0;
    uint16_t channels = 0;
    char dir[4096] = {0}, path[4096 + sizeof "/audio.wav"] = {0};
    bool made_dir = false, made_file = false, ok = true;
    FILE *fp = NULL;
    sc3k_audio_bank_t *bank = NULL;
    sc3k_audio_mixer_t mix;
    struct stat st;
#define AUDIO_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); \
    ok = false; goto cleanup; } } while (0)
#define PUT_LE(buf, pos, value, bytes) do { \
    uint32_t v_ = (value); \
    for (unsigned j_ = 0; j_ < (bytes); ++j_) (buf)[(pos) + j_] = (uint8_t)(v_ >> (8 * j_)); \
} while (0)
    uint8_t *wavs[] = {mono, stereo};
    const uint32_t sizes[] = {sizeof mono, sizeof stereo};
    const uint32_t rates[] = {11025, 44100};
    const uint16_t chs[] = {1, 2}, bits[] = {8, 16};
    for (size_t i = 0; i < 2; ++i) {
        uint8_t *w = wavs[i];
        memcpy(w, "RIFF", 4); PUT_LE(w, 4, sizes[i] - 8, 4);
        memcpy(w + 8, "WAVEfmt ", 8); PUT_LE(w, 16, 16, 4);
        PUT_LE(w, 20, 1, 2); PUT_LE(w, 22, chs[i], 2);
        PUT_LE(w, 24, rates[i], 4);
        PUT_LE(w, 28, rates[i] * chs[i] * bits[i] / 8, 4);
        PUT_LE(w, 32, chs[i] * bits[i] / 8, 2); PUT_LE(w, 34, bits[i], 2);
        memcpy(w + 36, "data", 4); PUT_LE(w, 40, sizes[i] - 44, 4);
    }
    for (size_t i = 0; i < 64; ++i) {
        mono[44 + i] = (uint8_t)(i * 4);
        PUT_LE(stereo, 44 + i * 4, i * 300, 2);
        PUT_LE(stereo, 46 + i * 4, 65536 - i * 300, 2);
    }
#undef PUT_LE
    AUDIO_CHECK(sc3k_wav_decode_all(mono, sizeof mono, &pcm, &frames, &rate, &channels));
    AUDIO_CHECK(rate == 11025 && channels == 1 && frames == 64);
    for (size_t i = 0; i < frames; ++i)
        AUDIO_CHECK(pcm[i] == ((int)mono[44 + i] - 128) * 256);
    free(pcm); pcm = NULL;
    AUDIO_CHECK(sc3k_wav_decode_all(stereo, sizeof stereo, &pcm, &frames, &rate, &channels));
    AUDIO_CHECK(rate == 44100 && channels == 2 && frames == 64);
    for (size_t i = 0; i < frames; ++i)
        AUDIO_CHECK(pcm[i * 2] == (int)i * 300 && pcm[i * 2 + 1] == -(int)i * 300);
    free(pcm); pcm = NULL;
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    int n = snprintf(dir, sizeof dir, "%s/sc3k_audio_XXXXXX", tmp);
    AUDIO_CHECK(n >= 0 && (size_t)n < sizeof dir && mkdtemp(dir));
    made_dir = true;
    n = snprintf(path, sizeof path, "%s/audio.wav", dir);
    AUDIO_CHECK(n >= 0 && (size_t)n < sizeof path);
    fp = fopen(path, "wb");
    AUDIO_CHECK(fp != NULL);
    made_file = true;
    AUDIO_CHECK(fwrite(stereo, 1, sizeof stereo, fp) == sizeof stereo);
    int close_result = fclose(fp); fp = NULL;
    AUDIO_CHECK(close_result == 0);
    AUDIO_CHECK(sc3k_audio_decode_file_22k(path, &pcm, &frames, &channels));
    AUDIO_CHECK(frames == 32 && channels == 2);
    for (size_t i = 0; i < frames; ++i)
        AUDIO_CHECK(pcm[i * 2] == (int)i * 600 && pcm[i * 2 + 1] == -(int)i * 600);
    free(pcm); pcm = NULL;
    AUDIO_CHECK(sc3k_xa_stream_at_end(NULL));

    n = snprintf(path, sizeof path, "%s/Apps/Res", data_dir);
    AUDIO_CHECK(n >= 0 && (size_t)n < sizeof path);
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        bank = sc3k_audio_bank_open(data_dir);
        AUDIO_CHECK(bank != NULL && sc3k_audio_bank_track_count(bank) >= 10);
        sc3k_audio_mixer_init(&mix);
        AUDIO_CHECK(sc3k_audio_bank_jukebox_select(bank, &mix, 0));
        AUDIO_CHECK(sc3k_audio_bank_track_index(bank) == 0);
        int16_t samples[512 * 2];
        bool nonzero = false;
        for (size_t block = 0; block < 512 && !nonzero; ++block) {
            sc3k_audio_mixer_render(&mix, samples, 256);
            for (size_t i = 0; i < 256 * 2; ++i) nonzero |= samples[i] != 0;
        }
        AUDIO_CHECK(nonzero);
        AUDIO_CHECK(sc3k_audio_bank_jukebox_next(bank, &mix));
        AUDIO_CHECK(sc3k_audio_bank_track_index(bank) != 0);
        AUDIO_CHECK(sc3k_audio_bank_jukebox_prev(bank, &mix));
        AUDIO_CHECK(sc3k_audio_bank_track_index(bank) == 0);
        sc3k_audio_bank_set_volumes(bank, false, 50, true, 100);
        AUDIO_CHECK(sc3k_audio_bank_play_sfx(bank, &mix, SC3K_SFX_CLICK, 0.0f));
        AUDIO_CHECK(sc3k_audio_bank_play_sfx(bank, &mix, SC3K_SFX_BULLDOZE, 0.0f));
        AUDIO_CHECK(sc3k_audio_bank_play_building_query(bank, &mix, 0x3001, 0, false));
        sc3k_audio_mixer_render(&mix, samples, 512);
        nonzero = false;
        for (size_t i = 0; i < 512 * 2; ++i) nonzero |= samples[i] != 0;
        AUDIO_CHECK(nonzero);
    }
cleanup:
    if (fp && fclose(fp) != 0) ok = false;
    free(pcm);
    sc3k_audio_bank_close(bank);
    if (made_file) {
        snprintf(path, sizeof path, "%s/audio.wav", dir);
        if (unlink(path) != 0) ok = false;
    }
    if (made_dir && rmdir(dir) != 0) ok = false;
#undef AUDIO_CHECK
    return ok;
}

static bool resolve_rel_ci(const char *base_dir, const char *rel_path, char *out, size_t cap)
{
    int n = snprintf(out, cap, "%s", base_dir);
    if (n < 0 || (size_t)n >= cap) return false;
    while (*rel_path) {
        while (*rel_path == '/') ++rel_path;
        if (!*rel_path) break;
        const char *end = strchr(rel_path, '/');
        size_t len = end ? (size_t)(end - rel_path) : strlen(rel_path);
        if (len >= 256) return false;
        char component[256];
        memcpy(component, rel_path, len); component[len] = '\0';
        DIR *dir = opendir(out);
        if (!dir) return false;
        struct dirent *entry;
        bool found = false;
        while ((entry = readdir(dir))) {
            if (!strcasecmp(entry->d_name, component)) {
                size_t used = strlen(out), name_len = strlen(entry->d_name);
                if (used + 1 + name_len < cap) {
                    out[used] = '/';
                    memcpy(out + used + 1, entry->d_name, name_len + 1);
                    found = true;
                }
                break;
            }
        }
        closedir(dir);
        if (!found) return false;
        rel_path += len;
    }
    return true;
}

static bool has_rel_ci(const char *base_dir, const char *rel_path)
{
    char path[4096];
    return resolve_rel_ci(base_dir, rel_path, path, sizeof path);
}

static size_t count_music_xa_files(const char *data_dir)
{
    char path[1024];
    if (!resolve_rel_ci(data_dir, "Apps/Res/Sound/MUSIC", path, sizeof path)) return 0;
    DIR *dir = opendir(path);
    if (!dir) return 0;
    size_t count = 0;
    struct dirent *entry;
    while (count < 64 && (entry = readdir(dir))) {
        size_t len = strlen(entry->d_name);
        char full[1024];
        int n = snprintf(full, sizeof full, "%s/%s", path, entry->d_name);
        if (len >= 3 && len < 64 && !strcasecmp(entry->d_name + len - 3, ".xa") &&
            n >= 0 && (size_t)n < sizeof full) ++count;
    }
    closedir(dir);
    return count;
}

static bool has_sfx_file(const char *data_dir, const char *rel_path)
{
    char path[4096];
    int n = snprintf(path, sizeof path, "Apps/Res/Sound/Sfx/%s", rel_path);
    return n >= 0 && (size_t)n < sizeof path && has_rel_ci(data_dir, path);
}

static bool test_audio_v2(const char *data_dir)
{
    int16_t loud[16], out[512 * 2];
    sc3k_audio_mixer_t mix;
    sc3k_audio_bank_t *bank = NULL;
    const char *a, *b;
    bool ok = true;
    int limit = 32767;
#define AUDIO_V2_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); \
    ok = false; goto cleanup; } } while (0)
    for (size_t i = 0; i < 16; ++i) loud[i] = 32767;
    sc3k_audio_mixer_init(&mix);
    AUDIO_V2_CHECK(sc3k_audio_mixer_play_sfx(&mix, loud, 16, 1, 1.0f, 0.0f));
    AUDIO_V2_CHECK(sc3k_audio_mixer_play_sfx(&mix, loud, 16, 1, 1.0f, 0.0f));
    sc3k_audio_mixer_render(&mix, out, 16);
    for (size_t i = 0; i < 32; ++i)
        AUDIO_V2_CHECK(out[i] >= -limit && out[i] <= limit && out[i] > 24576);

    bank = sc3k_audio_bank_open(data_dir);
    const size_t track_count = sc3k_audio_bank_track_count(bank);
    size_t expected_tracks = count_music_xa_files(data_dir);
    AUDIO_V2_CHECK(track_count == expected_tracks);
    if (!bank) goto cleanup;
    if (track_count >= 2) {
        for (size_t i = 1; i < track_count; ++i) {
            a = sc3k_audio_bank_track_name(bank, i - 1);
            b = sc3k_audio_bank_track_name(bank, i);
            AUDIO_V2_CHECK(a && b && strcmp(a, b) < 0);
        }
        AUDIO_V2_CHECK(sc3k_audio_bank_jukebox_select(bank, &mix, 0));
        sc3k_audio_mixer_render(&mix, out, 32);
        AUDIO_V2_CHECK(sc3k_audio_bank_jukebox_select(bank, &mix, 1));
        AUDIO_V2_CHECK(mix.prev_music != NULL && mix.fade_len > 0);
        for (size_t frames = 0; frames < 27000 && mix.prev_music; ) {
            size_t chunk = 27000 - frames < 512 ? 27000 - frames : 512;
            sc3k_audio_mixer_render(&mix, out, chunk);
            frames += chunk;
        }
        AUDIO_V2_CHECK(mix.prev_music == NULL);
        sc3k_audio_bank_jukebox_tick(bank, &mix);
    }
    if (!has_rel_ci(data_dir, "Apps/Res/Sound/Sfx")) goto cleanup;
    if (has_rel_ci(data_dir, "Apps/Res/Sound/Sfx/Ambient")) {
        sc3k_audio_bank_update_ambient(bank, &mix, 1, false, 0.1f, 0.5f, 0.1f, 0.0f, false, 0);
        sc3k_audio_bank_get_ambient_names(bank, &a, &b);
        AUDIO_V2_CHECK(a != NULL && b != NULL);
        sc3k_audio_bank_update_ambient(bank, &mix, 1, true, 0.1f, 0.5f, 0.1f, 0.0f, false, 0);
        sc3k_audio_bank_get_ambient_names(bank, &a, &b);
        AUDIO_V2_CHECK(a != NULL);
        sc3k_audio_mixer_render(&mix, out, 64);
    }
    if (has_sfx_file(data_dir, "interface/Bulldoze.xa")) {
        sc3k_audio_bank_set_fixed_clock(bank, true, 1000);
        AUDIO_V2_CHECK(sc3k_audio_bank_play_sfx_at(bank, &mix, SC3K_SFX_BULLDOZE, -0.5f, 0.8f));
        sc3k_audio_bank_set_fixed_clock(bank, true, 1010);
        AUDIO_V2_CHECK(!sc3k_audio_bank_play_sfx_at(bank, &mix, SC3K_SFX_BULLDOZE, -0.5f, 0.8f));
        sc3k_audio_bank_set_fixed_clock(bank, true, 1070);
        AUDIO_V2_CHECK(sc3k_audio_bank_play_sfx_at(bank, &mix, SC3K_SFX_BULLDOZE, -0.5f, 0.8f));
        sc3k_audio_bank_set_fixed_clock(bank, false, 0);
    }

    const sc3k_sfx_id_t disaster_sfx[] = {
        SC3K_SFX_TORNADO, SC3K_SFX_WHIRLPOOL, SC3K_SFX_SPACE_JUNK,
        SC3K_SFX_LOCUSTS, SC3K_SFX_TOXIC_CLOUD
    };
    const char *disaster_files[][3] = {
        {"disasters/Trnado.WAV", "disasters/WhirLoop.wav", NULL},
        {"disasters/WhirLoop.wav", "disasters/WhirDst1.XA", "disasters/Trnado.WAV"},
        {"disasters/SpJunk.wav", "disasters/SphitBg1.XA", "disasters/Nukeboom.xa"},
        {"disasters/LocustSw.wav", "disasters/LocustBy.XA", "disasters/Riot.WAV"},
        {"disasters/ToxCloud.wav", "disasters/TXICLOUD.XA", "interface/WRNSIREN.XA"}
    };
    for (size_t i = 0; i < sizeof disaster_sfx / sizeof disaster_sfx[0]; ++i)
        for (size_t j = 0; j < 3 && disaster_files[i][j]; ++j)
            if (has_sfx_file(data_dir, disaster_files[i][j])) {
                AUDIO_V2_CHECK(sc3k_audio_bank_play_sfx_at(bank, &mix, disaster_sfx[i], -0.5f, 0.8f));
                break;
            }

    const struct { sc3k_disaster_kind_t kind; const char *file; } disaster_ambient[] = {
        {SC3K_DISASTER_TORNADO, "WhirDst1.XA"}, {SC3K_DISASTER_RIOT, "RIOT.XA"},
        {SC3K_DISASTER_TOXIC_CLOUD, "TXICLOUD.XA"}, {SC3K_DISASTER_LOCUSTS, "LocustBy.XA"}
    };
    for (size_t i = 0; i < sizeof disaster_ambient / sizeof disaster_ambient[0]; ++i) {
        /* Allow the previous slot to fade out before checking the new stream. */
        for (unsigned update = 0; update < 16; ++update)
            sc3k_audio_bank_update_ambient(bank, &mix, 1, false, 0.1f, 0.5f, 0.1f, 0.0f,
                                           false, disaster_ambient[i].kind);
        sc3k_audio_bank_get_ambient_names(bank, &a, &b);
        char path[256];
        snprintf(path, sizeof path, "disasters/%s", disaster_ambient[i].file);
        if (has_sfx_file(data_dir, path))
            AUDIO_V2_CHECK(b && mix.amb_stream[1] && strstr(b, disaster_ambient[i].file));
    }

    if (has_sfx_file(data_dir, "buildings/INDGEN.XA") || has_sfx_file(data_dir, "interface/BLDPLOP.XA"))
        AUDIO_V2_CHECK(sc3k_audio_bank_play_query_spatial_powered(bank, &mix, 0x0070, 3,
                                                                false, true, 0.25f, 0.8f));
    if (has_sfx_file(data_dir, "buildings/INDGEN.XA"))
        AUDIO_V2_CHECK(!strcmp(sc3k_audio_bank_last_query_name(bank), "buildings/INDGEN.XA"));
    const uint16_t query_occupants[] = {0x00d1, 0x00d2, 0x00d6, 0x00d8, 0x00d9, 0x2700};
    const char *query_names[] = {"buildings/GYSER.XA", "buildings/CAMPUS.XA", "buildings/MAYOR.XA",
                                 "buildings/ARTCNTR.XA", "buildings/GOLF.XA", "buildings/LANDMRK.XA"};
    for (size_t i = 0; i < sizeof query_occupants / sizeof query_occupants[0]; ++i) {
        if (has_sfx_file(data_dir, query_names[i]) ||
            (query_occupants[i] == 0x00d2 && has_sfx_file(data_dir, "buildings/COLLEGE.XA")) ||
            has_sfx_file(data_dir, "interface/BLDPLOP.XA"))
            AUDIO_V2_CHECK(sc3k_audio_bank_play_query_spatial_powered(bank, &mix, query_occupants[i], 0,
                                                                    false, true, 0.25f, 0.8f));
        if (has_sfx_file(data_dir, query_names[i]))
            AUDIO_V2_CHECK(!strcmp(sc3k_audio_bank_last_query_name(bank), query_names[i]));
    }
cleanup:
    sc3k_audio_bank_close(bank);
#undef AUDIO_V2_CHECK
    return ok;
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
    const char *dir = getenv("TMPDIR"); if (!dir || !*dir) dir = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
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
        uint8_t bytes[64];
        size_t len;
        bool expected_open;
        size_t expected_entries;
    } archives[] = {
        { /* Zero-sized entry at offset zero, followed by a terminator. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0},
            44, true, 1
        },
        { /* Tombstone, then a valid entry and a zero terminator. */
            {0xd7, 0x81, 0xc3, 0x80,
             0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
             0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0},
            64, true, 1
        },
        { /* Second entry starts at 24 and its payload overlaps it by one byte. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
             4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0, 43, 0, 0, 0, 1, 0, 0, 0},
            44, false, 0
        },
        { /* Magic followed by only 19 of the 20 directory entry bytes. */
            {0xd7, 0x81, 0xc3, 0x80,
             1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 24, 0, 0, 0, 1, 0, 0},
            23, false, 0
        }
    };
    for (size_t i = 0; i < sizeof archives / sizeof archives[0]; ++i) {
        const char *tmp_dir = getenv("TMPDIR");
        if (!tmp_dir || !*tmp_dir) tmp_dir = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
        char path[4096];
        const int path_len = snprintf(path, sizeof path, "%s/sc3k_round1_ixf_XXXXXX", tmp_dir);
        CHECK(path_len >= 0 && (size_t)path_len < sizeof path);
        const int fd = mkstemp(path);
        CHECK(fd >= 0);
        const bool written = write(fd, archives[i].bytes, archives[i].len) == (ssize_t)archives[i].len;
        const bool closed = close(fd) == 0;
        sc3k_archive_t archive = {0};
        const bool opened = written && closed && sc3k_archive_open(&archive, path);
        const bool index_ok = archive.entry_count == archives[i].expected_entries && (opened
            ? archive.entries &&
              archive.entries[0].type_id == 1 && archive.entries[0].instance_id == 2 &&
              archive.entries[0].group_id == 3 && archive.entries[0].offset == 0 &&
              archive.entries[0].size == 0
            : !archive.mapping && !archive.mapping_size && !archive.entries);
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

static bool test_custom_bld_roundtrip(sc3k_assets_t *assets, sc3k_city_state_t *s1,
                                      sc3k_city_state_t *s2, sc3k_world_meta_t *meta)
{
    if (!sc3k_assets_custom_bld_count(assets)) return true;
    bool ok = false, made_dir = false;
    char dir[4096], path[4128] = {0}, filename[48];
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    sc3k_city_info_t info = {0}, info2 = {0};
    sc3k_world_meta_t *meta2 = malloc(sizeof(*meta2));
    sc3k_sim_ext_t ext, ext2;
    sc3k_new_city_config_t cfg = {.seed = 12345, .tree_density = 50, .start_year = 2000, .map_size = 64};
    uint16_t occ;
#define CUSTOM_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); goto cleanup; \
} } while (0)
    CUSTOM_CHECK(meta2 && sc3k_assets_custom_bld_info(assets, 0, &occ, NULL, 0, NULL, 0));
    CUSTOM_CHECK(sc3k_assets_custom_bld_filename(assets, occ, filename, sizeof(filename)));
    CUSTOM_CHECK(sc3k_generate_new_city(s1, meta, &info, &cfg));
    sc3k_sim_ext_init(&ext, 1, 2000);
    for (unsigned z = 5; z < 9; ++z) for (unsigned x = 5; x < 9; ++x) {
        s1->building_id[z][x] = 0;
        s1->road_flags[z][x] = 0;
        s1->zone_type[z][x] = 0;
        s1->utility_mask[z][x] &= (uint8_t)~(SC3K_UTILITY_WATER_TILE | SC3K_UTILITY_RAIL | (1u << SC3K_UTILITY_ROT_SHIFT));
    }
    s1->building_id[5][5] = occ;
    sc3k_sim_ext_capture_custom_blds(&ext, s1, assets);
    CUSTOM_CHECK(ext.custom_bld_ref_count == 1 && !strcmp(ext.custom_bld_refs[0].filename, filename));
    s1->building_id[5][5] = SC3K_CUSTOM_BLD_BASE + 12345u;
    ext.custom_bld_refs[0].occ_id = s1->building_id[5][5];
    int n = snprintf(dir, sizeof(dir), "%s/sc3k_custom_XXXXXX", base);
    CUSTOM_CHECK(n >= 0 && (size_t)n < sizeof(dir) && mkdtemp(dir));
    made_dir = true;
    n = snprintf(path, sizeof(path), "%s/city.sc3", dir);
    CUSTOM_CHECK(n >= 0 && (size_t)n < sizeof(path));
    CUSTOM_CHECK(sc3k_save_sc3_city_ext(path, s1, meta, &info, &ext));
    CUSTOM_CHECK(sc3k_load_sc3_city_ext(path, s2, meta2, &info2, &ext2));
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == occ);
    for (unsigned z = 0; z <= 5; ++z)
        for (unsigned x = 0; x <= 6; ++x)
            if (x != 5 || z != 5) s2->building_id[z][x] = 0;
    s2->zone_type[4][4] = SC3K_ZONE_FOOTPRINT;
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == occ && s2->zone_type[4][4] == 0);
    s2->zone_type[5][6] = SC3K_ZONE_FOOTPRINT;
    strcpy(ext2.custom_bld_refs[0].filename, "nonexistent_missing.bld");
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == 0 && s2->zone_type[5][6] == 0);
    ext2.custom_bld_ref_count = 0;
    s2->building_id[5][5] = occ;
    s2->zone_type[5][6] = SC3K_ZONE_FOOTPRINT;
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == 0 && s2->zone_type[5][6] == 0);
    ext2.custom_bld_ref_count = 1;
    ext2.custom_bld_refs[0].occ_id = occ;
    strcpy(ext2.custom_bld_refs[0].filename, filename);
    s2->building_id[5][5] = occ;
    s2->building_id[10][10] = SC3K_CUSTOM_BLD_BASE + 999u;
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == occ && s2->building_id[10][10] == 0);
    for (size_t i = 0; i < sc3k_assets_custom_bld_count(assets); ++i) {
        uint16_t multi_occ;
        uint8_t fx = 1, fz = 1;
        CUSTOM_CHECK(sc3k_assets_custom_bld_info(assets, i, &multi_occ, NULL, 0, NULL, 0));
        sc3k_assets_get_occupant_footprint(assets, multi_occ, &fx, &fz);
        if (fx < 2 || fx > 4 || fz > 4) continue;
        for (unsigned z = 12; z < 16; ++z) for (unsigned x = 12; x < 16; ++x) {
            s2->building_id[z][x] = 0;
            s2->road_flags[z][x] = 0;
            s2->zone_type[z][x] = 0;
            s2->utility_mask[z][x] &= (uint8_t)~(SC3K_UTILITY_WATER_TILE | SC3K_UTILITY_RAIL | (1u << SC3K_UTILITY_ROT_SHIFT));
        }
        if (fz < 2) {
            s2->utility_mask[12][12] |= 1u << SC3K_UTILITY_ROT_SHIFT;
            uint8_t tmp = fx; fx = fz; fz = tmp;
        }
        s2->building_id[12][12] = multi_occ;
        sc3k_sim_ext_capture_custom_blds(&ext2, s2, assets);
        sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
        CUSTOM_CHECK(s2->building_id[12][12] == multi_occ);
        for (unsigned dz = 0; dz < fz; ++dz) for (unsigned dx = 0; dx < fx; ++dx)
            if (dx || dz) CUSTOM_CHECK(s2->zone_type[12 + dz][12 + dx] == SC3K_ZONE_FOOTPRINT);
        s2->building_id[13][12] = 1;
        sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
        CUSTOM_CHECK(s2->building_id[12][12] == 0 && s2->building_id[13][12] == 1);
        break;
    }

    /* A flat city isolates retail export from terrain and adjacent lots. */
    memset(s1, 0, sizeof *s1);
    uint8_t tx, tz, retail_tx, retail_tz;
    sc3k_assets_get_occupant_footprint(assets, occ, &tx, &tz);
    CUSTOM_CHECK(tx >= 1 && tx <= 4 && tz >= 1 && tz <= 4);
    s1->building_id[5][5] = occ;
    for (unsigned dz = 0; dz < tz; ++dz)
        for (unsigned dx = 0; dx < tx; ++dx)
            if (dx || dz) s1->zone_type[5 + dz][5 + dx] = SC3K_ZONE_FOOTPRINT;

    sc3k_sim_ext_t empty_ext;
    sc3k_sim_ext_init(&empty_ext, 1, 2000);
    CUSTOM_CHECK(empty_ext.custom_bld_ref_count == 0);
    CUSTOM_CHECK(sc3k_save_sc3_city_ext_assets(path, s1, meta, &info, &empty_ext, assets));
    CUSTOM_CHECK(sc3k_load_sc3_city_ext(path, s2, meta2, &info2, &ext2));
    CUSTOM_CHECK(ext2.custom_bld_ref_count == 1 && ext2.custom_bld_refs[0].occ_id == occ &&
                 strcmp(ext2.custom_bld_refs[0].filename, filename) == 0);
    CUSTOM_CHECK(s2->building_id[5][5] == occ);
    sc3k_sim_ext_remap_custom_blds(&ext2, s2, assets);
    CUSTOM_CHECK(s2->building_id[5][5] == occ);

    CUSTOM_CHECK(unlink(path) == 0);
    CUSTOM_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    CUSTOM_CHECK(access(path, F_OK) != 0);
    for (size_t i = 0; i < sc3k_assets_custom_bld_count(assets); ++i) {
        uint16_t candidate_occ;
        CUSTOM_CHECK(sc3k_assets_custom_bld_info(assets, i, &candidate_occ, NULL, 0, NULL, 0));
        uint16_t fallback = sc3k_assets_custom_bld_retail_fallback(assets, candidate_occ);
        if (!fallback) continue;
        CUSTOM_CHECK(fallback < SC3K_CUSTOM_BLD_BASE);
        memset(s1, 0, sizeof *s1);
        sc3k_assets_get_occupant_footprint(assets, candidate_occ, &tx, &tz);
        CUSTOM_CHECK(tx >= 1 && tx <= 4 && tz >= 1 && tz <= 4);
        s1->building_id[5][5] = candidate_occ;
        for (unsigned dz = 0; dz < tz; ++dz)
            for (unsigned dx = 0; dx < tx; ++dx)
                if (dx || dz) s1->zone_type[5 + dz][5 + dx] = SC3K_ZONE_FOOTPRINT;
        CUSTOM_CHECK(sc3k_save_sc3_city_retail_compat_assets(path, s1, meta, &info, assets));
        CUSTOM_CHECK(sc3k_load_sc3_city_ext(path, s2, meta2, &info2, &ext2));
        CUSTOM_CHECK(s2->building_id[5][5] == fallback && !ext2.txes_loaded);
        sc3k_assets_get_occupant_footprint(assets, s2->building_id[5][5], &retail_tx, &retail_tz);
        CUSTOM_CHECK(retail_tx == tx && retail_tz == tz);
        for (unsigned dz = 0; dz <= tz; ++dz)
            for (unsigned dx = 0; dx <= tx; ++dx)
                if (dx || dz)
                    CUSTOM_CHECK((s2->zone_type[5 + dz][5 + dx] == SC3K_ZONE_FOOTPRINT) ==
                                 (dx < tx && dz < tz));
        break;
    }

    ok = true;
cleanup:
    if (path[0] && unlink(path) != 0 && access(path, F_OK) == 0) ok = false;
    if (made_dir && rmdir(dir) != 0) ok = false;
    free(meta2);
#undef CUSTOM_CHECK
    return ok;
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

    static const char *const tombstone_archives[] = {
        "Frankfurfest.IXF", "Criminalville.IXF", "LordOfTheLocust.IXF",
        "TransportationTutorial.IXF", "SC3MBEStringsBuildings.IXF"
    };
    for (size_t i = 0; i < sizeof tombstone_archives / sizeof tombstone_archives[0]; ++i) {
        int n = snprintf(path, sizeof path, "%s/Apps/Res/Text/ENGLISH/%s", data_dir,
                         tombstone_archives[i]);
        CHECK(n >= 0 && (size_t)n < sizeof path);
        if (access(path, R_OK) != 0) continue;
        CHECK(sc3k_archive_open(&archive, path));
        const size_t entry_count = archive.entry_count;
        sc3k_archive_close(&archive);
        CHECK(entry_count > 0);
    }

    char name[256], author[256];
    uint16_t occ;
    CHECK(sc3k_assets_get_building_name(assets, 0x0090, name, sizeof name));
    CHECK(strcmp(name, "Even Keel Estate") == 0);
    CHECK(sc3k_assets_get_building_name(assets, 0x0006, name, sizeof name));
    CHECK(name[0] != '\0');
    const sc3k_sprite_t *portrait = sc3k_assets_get_sprite_tgi(assets, 0x52db60a0u, 0x62b9da24u, 0x00000101u);
    CHECK(portrait && portrait->rgba && portrait->width >= 4 && portrait->height > 0);
    if (sc3k_assets_custom_bld_count(assets) > 0) {
        size_t fallback_count = 0;
        for (size_t i = 0; i < sc3k_assets_custom_bld_count(assets); ++i) {
            uint16_t b_occ;
            uint8_t tx, tz, retail_tx, retail_tz;
            CHECK(sc3k_assets_custom_bld_info(assets, i, &b_occ, NULL, 0, NULL, 0));
            sc3k_assets_get_occupant_footprint(assets, b_occ, &tx, &tz);
            CHECK(tx >= 1 && tx <= 4 && tz == tx);
            for (uint8_t z = 0; z < 5; ++z)
                CHECK(valid_sprite(sc3k_assets_get_occupant_sprite(assets, b_occ, z, 0)));
            const uint16_t fallback = sc3k_assets_custom_bld_retail_fallback(assets, b_occ);
            if (fallback != 0) {
                CHECK(fallback < SC3K_CUSTOM_BLD_BASE);
                sc3k_assets_get_occupant_footprint(assets, fallback, &retail_tx, &retail_tz);
                CHECK(retail_tx == tx && retail_tz == tz);
                ++fallback_count;
            }
        }
        CHECK(fallback_count > 0);
        static const struct { const char *filename; uint8_t size; } known[] = {
            {"tutorial house.bld", 1}, {"dupont house.bld", 2},
            {"maxis towers.bld", 3}, {"longview park.bld", 4}
        };
        for (size_t i = 0; i < sizeof known / sizeof known[0]; ++i) {
            uint16_t b_occ = sc3k_assets_find_custom_bld_by_filename(assets, known[i].filename);
            if (b_occ) {
                uint8_t tx, tz, retail_tx, retail_tz;
                sc3k_assets_get_occupant_footprint(assets, b_occ, &tx, &tz);
                CHECK(tx == known[i].size && tz == known[i].size);
                const uint16_t fallback = sc3k_assets_custom_bld_retail_fallback(assets, b_occ);
                CHECK(fallback > 0 && fallback < SC3K_CUSTOM_BLD_BASE);
                sc3k_assets_get_occupant_footprint(assets, fallback, &retail_tx, &retail_tz);
                CHECK(retail_tx == tx && retail_tz == tz);
            }
        }
        CHECK(sc3k_assets_custom_bld_info(assets, 0, &occ, name, sizeof name, author, sizeof author));
        CHECK(occ >= SC3K_CUSTOM_BLD_BASE && occ < SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE && name[0] != '\0');
        const sc3k_sprite_t *thumb = sc3k_assets_custom_bld_thumb(assets, 0);
        CHECK(thumb && thumb->width > 0 && thumb->height > 0 && thumb->rgba);
        CHECK(sc3k_assets_get_occupant_sprite(assets, occ, 4, 0));
    }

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
                                       sc3k_city_state_t *state2, sc3k_world_meta_t *meta,
                                       const sc3k_assets_t *assets)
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
    CHECK(info.initial_ytd_cashflow == -5718);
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

    sc3k_sim_ext_t ext;
    CHECK(snprintf(path, sizeof path, "%s/Cities/Berlin, Germany.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_ext(path, state, meta, &info, &ext) && info.valid);
    const struct { unsigned tick; int64_t min_treasury, max_treasury; } year_ends[] = {
        {326, 117500, 119500}, {691, 118000, 120500}, {1056, 119000, 121500}
    };
    int64_t treasury[3];
    size_t year = 0;
    uint64_t census20[3] = {0};
    front = state;
    back = state2;
    for (unsigned tick = 1; tick <= 1056; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
        sc3k_sim_ext_step_tick(&ext, front, meta, &info, assets, 0);

        if (tick == 1) {
            size_t rci = 0;
            for (unsigned z = 0; z < meta->active_map_size; ++z)
                for (unsigned x = 0; x < meta->active_map_size; ++x) {
                    uint8_t zone = front->zone_type[z][x];
                    rci += zone >= 1 && zone <= 3 && front->building_id[z][x] >= 0x0010u;
                }
            CHECK(rci >= 10200 && meta->players[0].treasury_simoleons == 117006);
        } else if (tick == 20 || tick == 21) {
            uint64_t census[3];
            sc3k_calc_zone_census(front, meta, &census[0], &census[1], &census[2]);
            CHECK(ext.last_month_done && ext.last_month == meta->current_month_index);
            if (tick == 20) {
                CHECK(meta->current_month_index == 1);
                memcpy(census20, census, sizeof census20);
            } else {
                /* Allow ordinary daily growth and decay, within 1% per zone. */
                for (size_t z = 0; z < 3; ++z) {
                    uint64_t delta = census[z] > census20[z]
                        ? census[z] - census20[z] : census20[z] - census[z];
                    CHECK(census20[z] > 0 && delta <= census20[z] / 100);
                }
            }
        }
        if (year < sizeof year_ends / sizeof year_ends[0] && tick == year_ends[year].tick) {
            treasury[year] = meta->players[0].treasury_simoleons;
            CHECK(meta->current_tick == tick && sc3k_sim_get_classic_ytd_c(meta) == 0);
            CHECK(treasury[year] >= year_ends[year].min_treasury &&
                  treasury[year] <= year_ends[year].max_treasury);
            ++year;
        }
    }
    CHECK(year == sizeof year_ends / sizeof year_ends[0]);
    CHECK(treasury[2] - treasury[1] > treasury[1] - treasury[0]);

    CHECK(snprintf(path, sizeof path, "%s/Cities/Moscow, Russia.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_ext(path, state, meta, &info, &ext) && info.valid);
    sc3k_sim_step_tick(state, state2, meta);
    sc3k_sim_ext_step_tick(&ext, state2, meta, &info, assets, 0);
    CHECK(!ext.power_brownout && ext.power_capacity > ext.power_demand);

    CHECK(snprintf(path, sizeof path, "%s/Cities/Farmsville.sc3", data_dir) < (int)sizeof path);
    CHECK(sc3k_load_sc3_city_ext(path, state, meta, &info, &ext) && info.valid);
    front = state;
    back = state2;
    for (unsigned tick = 0; tick < 60; ++tick) {
        sc3k_sim_step_tick(front, back, meta);
        sc3k_city_state_t *previous = front;
        front = back;
        back = previous;
        sc3k_sim_ext_step_tick(&ext, front, meta, &info, assets, 0);
    }
    CHECK(sc3k_display_population(&info, front, meta) >= 35000);
    return true;
}

static bool test_save_and_new_city(const char *data_dir, sc3k_city_state_t *state,
                                   sc3k_city_state_t *state2, sc3k_world_meta_t *meta)
{
    uint8_t input[65536], compressed[131072], decoded[65536];
    size_t lengths[] = {0, 11, 65536, 32768};
    uint32_t random = 0x12345678u;
    for (unsigned test = 0; test < 4; ++test) {
        if (test == 1) memcpy(input, "hello world", 11);
        if (test == 2) memset(input, 'A', sizeof input);
        if (test == 3) for (size_t i = 0; i < lengths[test]; ++i) {
            random ^= random << 13; random ^= random >> 17; random ^= random << 5;
            input[i] = (uint8_t)random;
        }
        size_t compressed_len = 0, out_len = 0;
        CHECK(sc3k_refpack_compress(input, lengths[test], compressed, sizeof compressed, &compressed_len));
        CHECK(sc3k_refpack_decompress(compressed, compressed_len, decoded, sizeof decoded, &out_len));
        CHECK(out_len == lengths[test] && memcmp(input, decoded, out_len) == 0);
    }

    sc3k_new_city_config_t cfg = {.seed = 12345, .tree_density = 50, .start_year = 2000};
    sc3k_city_info_t info, info2;
    const unsigned sizes[] = {64, 128, 192, 256};
    const int treasury[] = {50000, 20000, 10000};
    for (unsigned i = 0; i < 4; ++i) {
        cfg.map_size = (uint16_t)sizes[i]; cfg.terrain_style = (uint8_t)(i % 3);
        cfg.water_style = (uint8_t)(i + 1); cfg.difficulty = (uint8_t)(i % 3);
        CHECK(sc3k_generate_new_city(state, meta, &info, &cfg));
        CHECK(meta->active_map_size == sizes[i] && meta->players[0].treasury_simoleons == treasury[i % 3]);
        CHECK(info.valid);
        unsigned water = 0, trees = 0;
        for (unsigned z = 0; z < sizes[i]; ++z) for (unsigned x = 0; x < sizes[i]; ++x) {
            water += !!(state->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE);
            trees += state->building_id[z][x] >= 6 && state->building_id[z][x] <= 13;
        }
        CHECK(water > 0 && trees > 0);
    }

    sc3k_world_meta_t *meta2 = malloc(sizeof *meta2);
    CHECK(meta2 != NULL);
    bool ok = false, made_dir = false;
    sc3k_city_catalog_t cat = {0};
    const char *base = getenv("TMPDIR");
    if (!base || !*base) base = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    char tmp_dir[4096], path[sizeof tmp_dir + 32], retail[4096];
    path[0] = '\0';
#define SAVE_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); goto cleanup; \
} } while (0)
    int n = snprintf(tmp_dir, sizeof tmp_dir, "%s/sc3k_save_XXXXXX", base);
    SAVE_CHECK(n >= 0 && (size_t)n < sizeof tmp_dir && mkdtemp(tmp_dir));
    made_dir = true;
    n = snprintf(path, sizeof path, "%s/city.sc3", tmp_dir);
    SAVE_CHECK(n >= 0 && (size_t)n < sizeof path);
    cfg.map_size = 64; cfg.water_style = SC3K_WATER_RIVER;
    SAVE_CHECK(sc3k_generate_new_city(state, meta, &info, &cfg));
    state->building_id[10][10] = 0x00cf;
    state->road_flags[12][12] = SC3K_ROAD_STREET; state->building_id[12][12] = 0x001d;
    state->utility_mask[13][12] |= 4; state->utility_mask[14][12] |= SC3K_UTILITY_SUBWAY;
    state->zone_type[14][14] = 1; state->wealth_tier[14][14] = 2; state->land_value[14][14] = 180;
    meta->players[0].taxes.res_low = 8; meta->players[0].taxes.com_svc_low = 10;
    meta->players[0].taxes.ind_agri = 12;
    meta->players[0].demand_res = 50; meta->players[0].demand_com = -25; meta->players[0].demand_ind = 80;
    meta->players[0].treasury_simoleons = 42000;
    strcpy(info.city_name, "Testville"); strcpy(info.mayor_name, "Alice");
    info.year = 2010; info.day_of_year = 45; info.population = 1234;
    SAVE_CHECK(sc3k_save_sc3_city(path, state, meta, &info));
    SAVE_CHECK(sc3k_load_sc3_city_info(path, state2, meta2, &info2));
    SAVE_CHECK(info2.valid && strcmp(info2.city_name, info.city_name) == 0 &&
               strcmp(info2.mayor_name, info.mayor_name) == 0 && info2.year == info.year &&
               info2.day_of_year == info.day_of_year && info2.population == info.population);
    SAVE_CHECK(meta2->players[0].treasury_simoleons == 42000 && state2->building_id[10][10] == 0x00cf &&
               state2->road_flags[12][12] == state->road_flags[12][12] &&
               (state2->utility_mask[13][12] & 4) && (state2->utility_mask[14][12] & SC3K_UTILITY_SUBWAY) &&
               state2->zone_type[14][14] == 1 && state2->wealth_tier[14][14] == 2 && state2->land_value[14][14] == 180);
    SAVE_CHECK(meta2->players[0].demand_res > 0);
    SAVE_CHECK(meta2->players[0].demand_com < 0);
    SAVE_CHECK(meta2->players[0].demand_ind > 0);
    for (unsigned z = 0; z < 64; ++z) for (unsigned x = 0; x < 64; ++x) {
        SAVE_CHECK(state2->terrain_height[z][x] == state->terrain_height[z][x]);
        SAVE_CHECK((state2->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE) ==
                   (state->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE));
    }
    SAVE_CHECK(meta2->players[0].taxes.res_low == 8);
    SAVE_CHECK(meta2->players[0].taxes.com_svc_low == 10);
    SAVE_CHECK(meta2->players[0].taxes.ind_agri == 12);
    {
        sc3k_sim_ext_t saved_ext, loaded_ext;
        sc3k_sim_ext_init(&saved_ext, 123, 1900);
        saved_ext.business_deals_mask = 21;
        saved_ext.historical_count = 1;
        saved_ext.historical_x[0] = 10; saved_ext.historical_y[0] = 11;
        SAVE_CHECK(sc3k_sim_ext_set_signpost(&saved_ext, 12, 13, "Town hall"));
        meta->current_month_index = 120;
        SAVE_CHECK(sc3k_save_sc3_city_ext(path, state, meta, &info, &saved_ext));
        sc3k_archive_t saved_archive;
        SAVE_CHECK(sc3k_archive_open(&saved_archive, path));
        bool v7 = false;
        for (size_t i = 0; i < saved_archive.entry_count; ++i) {
            const sc3k_tgi_entry_t *entry = &saved_archive.entries[i];
            if (entry->type_id == 0x53455854u && entry->size >= 8 &&
                entry->offset <= saved_archive.mapping_size &&
                saved_archive.mapping_size - entry->offset >= 8) {
                const uint8_t *p = saved_archive.mapping + entry->offset;
                v7 = p[4] == 7 && p[5] == 0 && p[6] == 0 && p[7] == 0;
            }
        }
        sc3k_archive_close(&saved_archive);
        SAVE_CHECK(v7);
        SAVE_CHECK(sc3k_load_sc3_city_ext(path, state2, meta2, &info2, &loaded_ext));
        SAVE_CHECK(loaded_ext.business_deals_mask == 21 && loaded_ext.historical_count == 1 &&
                   loaded_ext.historical_x[0] == 10 && loaded_ext.historical_y[0] == 11);
        SAVE_CHECK(loaded_ext.signposts[0].active && loaded_ext.signposts[0].x == 12 &&
                   loaded_ext.signposts[0].y == 13 && !strcmp(loaded_ext.signposts[0].text, "Town hall"));
        SAVE_CHECK(loaded_ext.last_milestone_year == 1910);
        loaded_ext.latest_headline[0] = '\0'; loaded_ext.last_sfx_kind = 0;
        ++meta2->current_month_index;
        sc3k_sim_ext_step_tick(&loaded_ext, state2, meta2, &info2, NULL, 0);
        SAVE_CHECK(!strstr(loaded_ext.latest_headline, "Subway") &&
                   loaded_ext.last_sfx_kind != SC3K_SFX_PETITION_CHEER);
    }
    n = snprintf(retail, sizeof retail, "%s/Apps/Res", data_dir);
    SAVE_CHECK(n >= 0 && (size_t)n < sizeof retail);
    struct stat st;
    if (stat(retail, &st) == 0 && S_ISDIR(st.st_mode)) {
        const char *cities[] = {"Cities/StarterTowns/Centerville.st3", "Cities/Terrains/Tokyo, Japan.sct",
                                "Cities/Scenarios/London Fires.SNR"};
        for (unsigned i = 0; i < 3; ++i) {
            n = snprintf(retail, sizeof retail, "%s/%s", data_dir, cities[i]);
            SAVE_CHECK(n >= 0 && (size_t)n < sizeof retail &&
                       sc3k_load_sc3_city_info(retail, state2, meta2, &info2));
            if (i < 2) {
                SAVE_CHECK(meta2->players[0].treasury_simoleons == 20000);
                SAVE_CHECK(info2.city_name[0] != '\0');
                SAVE_CHECK(!info2.valid);
            } else {
                SAVE_CHECK(info2.valid);
                SAVE_CHECK(strcmp(info2.city_name, "London") == 0);
            }
        }
        SAVE_CHECK(sc3k_catalog_scan(data_dir, tmp_dir, &cat));
        bool found[SC3K_CAT_COUNT] = {false};
        for (size_t i = 0; i < cat.count; ++i)
            if (cat.entries[i].category < SC3K_CAT_COUNT) found[cat.entries[i].category] = true;
        for (unsigned i = 0; i < SC3K_CAT_COUNT; ++i) SAVE_CHECK(found[i]);
    }
    ok = true;
cleanup:
    sc3k_catalog_free(&cat);
    if (path[0] && unlink(path) != 0 && access(path, F_OK) == 0) ok = false;
    if (made_dir && rmdir(tmp_dir) != 0) ok = false;
    free(meta2);
#undef SAVE_CHECK
    return ok;
}

static bool test_retail_compat_save(sc3k_city_state_t *s1, sc3k_city_state_t *s2,
                                    sc3k_world_meta_t *meta)
{
    sc3k_world_meta_t *meta2 = calloc(1, sizeof *meta2);
    sc3k_city_info_t info = {0}, info2 = {0};
    const char *base = getenv("TMPDIR");
    char dir[4096], path[sizeof dir + 16] = {0};
    bool ok = false, made_dir = false;
#define RETAIL_CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); goto cleanup; \
} } while (0)
    RETAIL_CHECK(meta2);
    memset(s1, 0, sizeof *s1);
    memset(s2, 0, sizeof *s2);
    memset(meta, 0, sizeof *meta);
    meta->active_map_size = 64;
    for (unsigned z = 0; z < 64; ++z) for (unsigned x = 0; x < 64; ++x) {
        s1->terrain_height[z][x] = (uint8_t)(2 * (x + z));
        if (z >= 20 && z < 24 && x >= 20 && x < 24)
            s1->utility_mask[z][x] |= SC3K_UTILITY_WATER_TILE;
    }
    s1->building_id[10][10] = 0x0090;
    s1->building_id[50][50] = 0x00d5;
    s1->utility_mask[50][50] |= 1u << SC3K_UTILITY_ROT_SHIFT;
    for (unsigned z = 50; z <= 52; ++z) for (unsigned x = 50; x <= 51; ++x)
        if (z != 50 || x != 50) s1->zone_type[z][x] = SC3K_ZONE_FOOTPRINT;
    s1->building_id[12][12] = 0x001d;
    s1->road_flags[12][12] = SC3K_ROAD_STREET;
    s1->utility_mask[13][12] |= 4u;
    s1->utility_mask[14][12] |= SC3K_UTILITY_SUBWAY;
    for (unsigned i = 0; i < 3; ++i) {
        s1->zone_type[30][30 + i] = (uint8_t)(i + 1);
        s1->wealth_tier[30][30 + i] = (uint8_t)i;
    }
    meta->players[0].taxes.res_low = meta->players[0].taxes.res_med = meta->players[0].taxes.res_high = 8;
    meta->players[0].taxes.com_svc_low = meta->players[0].taxes.com_svc_high =
        meta->players[0].taxes.com_off_med = meta->players[0].taxes.com_off_high = 10;
    meta->players[0].taxes.ind_agri = meta->players[0].taxes.ind_dirty =
        meta->players[0].taxes.ind_mfg = meta->players[0].taxes.ind_ht = 12;
    meta->players[0].demand_res = 50;
    meta->players[0].demand_com = -25;
    meta->players[0].demand_ind = 80;
    meta->players[0].treasury_simoleons = 12345;
    if (!base || !*base) base = access("/srv/storage/tmp", W_OK) == 0 ? "/srv/storage/tmp" : "/var/tmp";
    int n = snprintf(dir, sizeof dir, "%s/sc3k_retail_XXXXXX", base);
    RETAIL_CHECK(n >= 0 && (size_t)n < sizeof dir && mkdtemp(dir));
    made_dir = true;
    n = snprintf(path, sizeof path, "%s/city.sc3", dir);
    RETAIL_CHECK(n >= 0 && (size_t)n < sizeof path);
    RETAIL_CHECK(sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    RETAIL_CHECK(sc3k_load_sc3_city_info(path, s2, meta2, &info2));
    for (unsigned z = 0; z < 64; ++z) for (unsigned x = 0; x < 64; ++x)
        RETAIL_CHECK(s2->terrain_height[z][x] == s1->terrain_height[z][x]);
    for (unsigned z = 20; z < 24; ++z) for (unsigned x = 20; x < 24; ++x)
        RETAIL_CHECK(s2->utility_mask[z][x] & SC3K_UTILITY_WATER_TILE);
    RETAIL_CHECK(!(s2->utility_mask[19][21] & SC3K_UTILITY_WATER_TILE));
    RETAIL_CHECK(!(s2->utility_mask[24][21] & SC3K_UTILITY_WATER_TILE));
    RETAIL_CHECK(!(s2->utility_mask[21][19] & SC3K_UTILITY_WATER_TILE));
    RETAIL_CHECK(!(s2->utility_mask[21][24] & SC3K_UTILITY_WATER_TILE));
    RETAIL_CHECK(s2->building_id[10][10] == 0x0090);
    RETAIL_CHECK(s2->building_id[50][50] == 0x00d5);
    for (unsigned z = 50; z <= 52; ++z) for (unsigned x = 50; x <= 51; ++x)
        if (z != 50 || x != 50) RETAIL_CHECK(s2->zone_type[z][x] == SC3K_ZONE_FOOTPRINT);
    RETAIL_CHECK(s2->zone_type[50][52] == 0 && s2->zone_type[53][50] == 0);
    RETAIL_CHECK(s2->road_flags[12][12] & SC3K_ROAD_STREET);
    RETAIL_CHECK(s2->utility_mask[13][12] & 4u);
    RETAIL_CHECK(s2->utility_mask[14][12] & SC3K_UTILITY_SUBWAY);
    for (unsigned i = 0; i < 3; ++i) {
        RETAIL_CHECK(s2->zone_type[30][30 + i] == s1->zone_type[30][30 + i]);
        RETAIL_CHECK(s2->wealth_tier[30][30 + i] == i);
    }
    RETAIL_CHECK(meta2->players[0].taxes.res_low == 8 &&
                 meta2->players[0].taxes.com_svc_low == 10 && meta2->players[0].taxes.ind_agri == 12);
    RETAIL_CHECK(meta2->players[0].treasury_simoleons == 12345);
    meta->players[0].treasury_simoleons = (int64_t)INT32_MAX + 1;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    RETAIL_CHECK(sc3k_save_sc3_city_ext(path, s1, meta, &info, NULL));
    RETAIL_CHECK(sc3k_load_sc3_city_info(path, s2, meta2, &info2));
    RETAIL_CHECK(meta2->players[0].treasury_simoleons == (int64_t)INT32_MAX + 1);
    meta->players[0].treasury_simoleons = (int64_t)INT32_MIN - 1;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    meta->players[0].treasury_simoleons = 12345;
    info.population = (int64_t)UINT32_MAX + 1;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    info.population = 0;
    meta->active_map_size = 512;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    meta->active_map_size = 64;
    s1->wealth_tier[30][32] = 3;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    RETAIL_CHECK(sc3k_save_sc3_city_ext(path, s1, meta, &info, NULL));
    RETAIL_CHECK(sc3k_load_sc3_city_info(path, s2, meta2, &info2));
    RETAIL_CHECK(s2->wealth_tier[30][32] == 3);
    s1->wealth_tier[30][32] = 2;
    s1->building_id[50][52] = 0x0090;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    s1->building_id[50][52] = 0;
    s1->utility_mask[40][40] |= SC3K_UTILITY_WATER_TILE;
    RETAIL_CHECK(!sc3k_save_sc3_city_retail_compat(path, s1, meta, &info));
    RETAIL_CHECK(sc3k_save_sc3_city_ext(path, s1, meta, &info, NULL));
    RETAIL_CHECK(sc3k_load_sc3_city_info(path, s2, meta2, &info2));
    RETAIL_CHECK(s2->utility_mask[40][40] & SC3K_UTILITY_WATER_TILE);
    ok = true;
cleanup:
    if (path[0] && unlink(path) != 0 && access(path, F_OK) == 0) ok = false;
    if (made_dir && rmdir(dir) != 0) ok = false;
    free(meta2);
#undef RETAIL_CHECK
    return ok;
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
    passed = test_codecs() && test_audio_bank_and_wav(data_dir) && test_audio_v2(data_dir) && test_round1_malformed_inputs() &&
             test_ui_bitmaps() && test_ui_bitmap_assets();
    state = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state);
    state2 = aligned_alloc(alignof(sc3k_city_state_t), sizeof *state2);
    meta = aligned_alloc(alignof(sc3k_world_meta_t), sizeof *meta);
    if (!state || !state2 || !meta) {
        fputs("Unable to allocate city buffers\n", stderr);
        passed = false;
    }
    if (passed) passed = test_save_and_new_city(data_dir, state, state2, meta);
    if (passed) passed = test_retail_compat_save(state, state2, meta);
    if (passed && snprintf(path, sizeof path, "%s/Apps/Res", data_dir) >= (int)sizeof path)
        passed = false;
    if (passed && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        assets = sc3k_assets_open(data_dir);
        if (!assets || !state || !state2 || !meta) {
            fputs("Unable to open assets or allocate city buffers\n", stderr);
            passed = false;
        } else {
            passed = test_assets(assets, data_dir) && test_custom_bld_roundtrip(assets, state, state2, meta) && test_cities(data_dir, state, meta) &&
                     test_city_info_and_economy(data_dir, state, state2, meta, assets);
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
