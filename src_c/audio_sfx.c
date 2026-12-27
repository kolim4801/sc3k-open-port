#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "sc3k_internal.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MAX_TRACKS 64
#define QUERY_COUNT 16
#define SFX_BYTES_MAX (16u * 1024u * 1024u)

struct sc3k_audio_bank {
    char music_dir[1024], sfx_dir[1024];
    char track_names[MAX_TRACKS][64], track_paths[MAX_TRACKS][1024];
    size_t track_count, track_index;
    bool shuffle;
    uint32_t rng_state;
    sc3k_audio_mixer_t *mixer;
    sc3k_xa_stream_t *current_music, *fading_music;
    sc3k_xa_stream_t *amb_stream[2];
    char amb_name[2][64];
    float amb_cur_gain[2];
    uint64_t last_play_ms[SC3K_SFX_COUNT];
    bool use_fixed_clock;
    uint64_t fixed_now_ms;
    const int16_t *voice_pcm[SC3K_MIXER_MAX_VOICES];
    float voice_pan_l[SC3K_MIXER_MAX_VOICES], voice_pan_r[SC3K_MIXER_MAX_VOICES];
    bool music_on, sfx_on;
    uint8_t music_pct, sfx_pct;
    struct { int16_t *pcm; size_t frames; uint16_t channels; uint64_t used; bool loaded, tried; } sfx[SC3K_SFX_COUNT];
    struct { char name[48]; int16_t *pcm; size_t frames; uint16_t channels; uint64_t used; } query_cache[QUERY_COUNT];
    char last_query_name[64];
    uint64_t clock;
    size_t decoded_bytes;
};

static bool find_file_ci(const char *base, const char *rel, char *out, size_t cap)
{
    char path[1024];
    if (!base || !rel || snprintf(path, sizeof(path), "%s", base) >= (int)sizeof(path)) return false;
    while (*rel) {
        while (*rel == '/') ++rel;
        if (!*rel) break;
        const char *end = strchr(rel, '/');
        size_t len = end ? (size_t)(end - rel) : strlen(rel);
        if (!len || len >= 256) return false;
        char component[256];
        memcpy(component, rel, len); component[len] = '\0';
        DIR *dir = opendir(path);
        if (!dir) return false;
        struct dirent *entry;
        bool found = false;
        while ((entry = readdir(dir))) {
            if (!strcasecmp(entry->d_name, component)) {
                size_t n = strlen(path), m = strlen(entry->d_name);
                if (n + 1 + m < sizeof(path)) {
                    path[n] = '/'; memcpy(path + n + 1, entry->d_name, m + 1); found = true;
                }
                break;
            }
        }
        closedir(dir);
        if (!found) return false;
        rel += len;
    }
    if (strlen(path) >= cap) return false;
    strcpy(out, path);
    return true;
}

static const char *const sfx_files[SC3K_SFX_COUNT][2] = {
    {"interface/Button.xa", "AUTOPLAY/BUTTON.WAV"}, {"interface/ButtonHi.xa", "AUTOPLAY/ROLLOVER.WAV"},
    {"interface/CHECKBOX.XA", NULL}, {"interface/CLOSE.XA", NULL}, {"interface/NEWSCLIK.XA", NULL},
    {"interface/nomon.xa", NULL}, {"interface/Bulldoze.xa", NULL}, {"interface/BLDPLOP.XA", NULL},
    {"interface/Zone.xa", NULL}, {"interface/UNZONE.XA", NULL}, {"interface/LAYROAD.XA", NULL},
    {"interface/Layrail.xa", NULL}, {"interface/BRIDGE.XA", NULL}, {"interface/LAYPIPE.XA", NULL},
    {"interface/LAYPWR.XA", NULL}, {"interface/LAYSBWY.XA", NULL}, {"interface/LAYTREE1.XA", NULL},
    {"interface/LAYWTER1.XA", NULL}, {"interface/RaizTer.xa", NULL}, {"interface/LwrTer.xa", NULL},
    {"interface/LvlTer.xa", NULL}, {"interface/PAUSESIM.XA", NULL}, {"interface/PLAYSIM.XA", NULL},
    {"interface/Speed.xa", NULL}, {"interface/Zmin.xa", NULL}, {"interface/Zmout.xa", NULL},
    {"interface/Maprot.xa", NULL}, {"interface/WRNSIREN.XA", NULL}, {"interface/DISFIRE.XA", NULL},
    {"interface/DISPOL.XA", NULL}, {"disasters/Nukeboom.xa", NULL}, {"disasters/Trnado.WAV", "disasters/WhirLoop.wav"},
    {"disasters/Riot.WAV", NULL}, {"disasters/UFO.WAV", NULL}, {"disasters/QKCARZM4.XA", NULL},
    {"interface/QTREE.XA", NULL}, {"interface/QWave.xa", NULL},
    {"petitioners/CHEERB1.XA", NULL}, {"petitioners/BOOC1.XA", NULL},
    {"petitioners/POLITEA1.XA", NULL}, {"petitioners/TAXCHEER.XA", NULL},
    {"petitioners/TAXBOO.XA", NULL}, {"AUTOPLAY/STARTUP1.WAV", NULL},
    {"disasters/WhirLoop.wav", "disasters/WhirDst1.XA"},
    {"disasters/SpJunk.wav", "disasters/SphitBg1.XA"},
    {"disasters/LocustSw.wav", "disasters/LocustBy.XA"},
    {"disasters/ToxCloud.wav", "disasters/TXICLOUD.XA"}
};

static bool active(const sc3k_audio_mixer_t *mix, const int16_t *pcm)
{
    if (mix && pcm) for (size_t i = 0; i < SC3K_MIXER_MAX_VOICES; ++i)
        if (mix->voices[i].pcm == pcm) return true;
    return false;
}

static void sync_mix_volumes(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    bank->mixer = mix;
    if (bank->fading_music && mix->prev_music != bank->fading_music) {
        sc3k_xa_stream_close(bank->fading_music); bank->fading_music = NULL;
    }
    if (mix->music != NULL)
        mix->music_gain = bank->music_on ? bank->music_pct / 100.0f : 0.0f;
    float g = bank->sfx_on ? bank->sfx_pct / 100.0f : 0.0f;
    for (size_t i = 0; i < SC3K_MIXER_MAX_VOICES; ++i) {
        if (mix->voices[i].pcm && mix->voices[i].pcm == bank->voice_pcm[i]) {
            mix->voices[i].left_gain = g * bank->voice_pan_l[i];
            mix->voices[i].right_gain = g * bank->voice_pan_r[i];
            if (!bank->sfx_on) mix->voices[i].pcm = bank->voice_pcm[i] = NULL;
        }
    }
    for (unsigned i = 0; i < 2; ++i)
        sc3k_audio_mixer_set_ambient(mix, i, bank->amb_stream[i], bank->amb_cur_gain[i] * g);
}

static bool play_sound(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix,
                       const int16_t *pcm, size_t frames, uint16_t channels, float pan, float dist_gain)
{
    size_t i = 0;
    while (i < SC3K_MIXER_MAX_VOICES && mix->voices[i].pcm) ++i;
    if (i == SC3K_MIXER_MAX_VOICES) {
        i = 0;
        for (size_t j = 1; j < SC3K_MIXER_MAX_VOICES; ++j)
            if (mix->voices[j].position > mix->voices[i].position) i = j;
    }
    if (!sc3k_audio_mixer_play_sfx(mix, pcm, frames, channels, bank->sfx_pct / 100.0f * dist_gain, pan)) return false;
    if (!(pan >= -1.0f)) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    bank->voice_pcm[i] = pcm;
    bank->voice_pan_l[i] = dist_gain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
    bank->voice_pan_r[i] = dist_gain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
    return true;
}

static bool evict_one(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    size_t slot = QUERY_COUNT;
    size_t fixed_slot = SC3K_SFX_COUNT;
    for (size_t i = 0; i < QUERY_COUNT; ++i)
        if (bank->query_cache[i].pcm && !active(mix, bank->query_cache[i].pcm) &&
            (slot == QUERY_COUNT || bank->query_cache[i].used < bank->query_cache[slot].used)) slot = i;
    for (size_t i = 0; i < SC3K_SFX_COUNT; ++i)
        if (bank->sfx[i].pcm && !active(mix, bank->sfx[i].pcm) &&
            (fixed_slot == SC3K_SFX_COUNT || bank->sfx[i].used < bank->sfx[fixed_slot].used)) fixed_slot = i;
    if (fixed_slot != SC3K_SFX_COUNT &&
        (slot == QUERY_COUNT || bank->sfx[fixed_slot].used < bank->query_cache[slot].used)) {
        bank->decoded_bytes -= bank->sfx[fixed_slot].frames * bank->sfx[fixed_slot].channels * sizeof(int16_t);
        free(bank->sfx[fixed_slot].pcm);
        memset(&bank->sfx[fixed_slot], 0, sizeof(bank->sfx[fixed_slot]));
        return true;
    }
    if (slot == QUERY_COUNT) return false;
    bank->decoded_bytes -= bank->query_cache[slot].frames * bank->query_cache[slot].channels * sizeof(int16_t);
    free(bank->query_cache[slot].pcm);
    memset(&bank->query_cache[slot], 0, sizeof(bank->query_cache[slot]));
    return true;
}

typedef enum { SOUND_OK, SOUND_PERMANENT, SOUND_TRANSIENT } sound_result_t;

static sound_result_t prepare_sound(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, const char *name,
                                    int16_t **pcm, size_t *frames, uint16_t *channels)
{
    char path[1024];
    if (!name) return SOUND_PERMANENT;
    errno = 0;
    if (!find_file_ci(bank->sfx_dir, name, path, sizeof(path)))
        return errno == ENOMEM ? SOUND_TRANSIENT : SOUND_PERMANENT;
    errno = 0;
    if (!sc3k_audio_decode_file_22k(path, pcm, frames, channels))
        return errno == ENOMEM ? SOUND_TRANSIENT : SOUND_PERMANENT;
    if (!*channels || *frames > SFX_BYTES_MAX / sizeof(int16_t) / *channels) { free(*pcm); *pcm = NULL; return SOUND_TRANSIENT; }
    size_t bytes = *frames * *channels * sizeof(int16_t);
    while (bytes > SFX_BYTES_MAX - bank->decoded_bytes)
        if (!evict_one(bank, mix)) { free(*pcm); *pcm = NULL; return SOUND_TRANSIENT; }
    return SOUND_OK;
}

static sound_result_t load_sound(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, const char *name,
                       int16_t **out_pcm, size_t *out_frames, uint16_t *out_channels)
{
    int16_t *pcm = NULL;
    size_t frames = 0;
    uint16_t ch = 0;
    sound_result_t result = prepare_sound(bank, mix, name, &pcm, &frames, &ch);
    if (result != SOUND_OK) return result;
    *out_pcm = pcm; *out_frames = frames; *out_channels = ch;
    bank->decoded_bytes += frames * ch * sizeof(int16_t);
    return SOUND_OK;
}

sc3k_audio_bank_t *sc3k_audio_bank_open(const char *data_dir)
{
    if (!data_dir) return NULL;
    sc3k_audio_bank_t *bank = calloc(1, sizeof(*bank));
    if (!bank) return NULL;
    bank->music_on = bank->sfx_on = true; bank->music_pct = 60; bank->sfx_pct = 80; bank->rng_state = 0x9e3779b9u;
    find_file_ci(data_dir, "Apps/Res/Sound/MUSIC", bank->music_dir, sizeof(bank->music_dir));
    find_file_ci(data_dir, "Apps/Res/Sound/Sfx", bank->sfx_dir, sizeof(bank->sfx_dir));
    DIR *dir = opendir(bank->music_dir);
    if (!dir) return bank;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (len < 3 || len >= sizeof(bank->track_names[0]) || strcasecmp(name + len - 3, ".xa")) continue;
        if (bank->track_count == MAX_TRACKS && strcmp(name, bank->track_names[MAX_TRACKS - 1]) >= 0)
            continue;
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/%s", bank->music_dir, name);
        if (n < 0 || (size_t)n >= sizeof(path)) continue;

        if (bank->track_count < MAX_TRACKS) ++bank->track_count;
        size_t i = bank->track_count - 1;
        for (; i > 0 && strcmp(name, bank->track_names[i - 1]) < 0; --i) {
            memcpy(bank->track_names[i], bank->track_names[i - 1], sizeof(bank->track_names[i]));
            memcpy(bank->track_paths[i], bank->track_paths[i - 1], sizeof(bank->track_paths[i]));
        }
        memcpy(bank->track_paths[i], path, (size_t)n + 1);
        memcpy(bank->track_names[i], name, len + 1);
    }
    closedir(dir);
    return bank;
}

void sc3k_audio_bank_close(sc3k_audio_bank_t *bank)
{
    if (!bank) return;
    if (bank->mixer) {
        sc3k_audio_mixer_t *mix = bank->mixer;
        if (mix->music == bank->current_music) mix->music = NULL;
        if (mix->prev_music == bank->fading_music) {
            mix->prev_music = NULL; mix->fade_pos = mix->fade_len = 0;
        }
        for (size_t i = 0; i < 2; ++i)
            if (mix->amb_stream[i] == bank->amb_stream[i]) sc3k_audio_mixer_set_ambient(mix, (unsigned)i, NULL, 0.0f);
        for (size_t i = 0; i < SC3K_MIXER_MAX_VOICES; ++i)
            if (mix->voices[i].pcm && mix->voices[i].pcm == bank->voice_pcm[i]) mix->voices[i].pcm = NULL;
    }
    sc3k_xa_stream_close(bank->current_music);
    sc3k_xa_stream_close(bank->fading_music);
    for (size_t i = 0; i < 2; ++i) sc3k_xa_stream_close(bank->amb_stream[i]);
    for (size_t i = 0; i < SC3K_SFX_COUNT; ++i) free(bank->sfx[i].pcm);
    for (size_t i = 0; i < QUERY_COUNT; ++i) free(bank->query_cache[i].pcm);
    free(bank);
}

void sc3k_audio_bank_set_volumes(sc3k_audio_bank_t *bank, bool music_on, uint8_t music_pct, bool sfx_on, uint8_t sfx_pct)
{
    if (!bank) return;
    bank->music_on = music_on; bank->music_pct = music_pct > 100 ? 100 : music_pct;
    bank->sfx_on = sfx_on; bank->sfx_pct = sfx_pct > 100 ? 100 : sfx_pct;
}
void sc3k_audio_bank_sync_volumes(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    if (!bank || !mix) return;
    sync_mix_volumes(bank, mix);
}
void sc3k_audio_bank_get_volumes(const sc3k_audio_bank_t *bank, bool *music_on, uint8_t *music_pct, bool *sfx_on, uint8_t *sfx_pct)
{
    if (!bank) return;
    if (music_on) *music_on = bank->music_on;
    if (music_pct) *music_pct = bank->music_pct;
    if (sfx_on) *sfx_on = bank->sfx_on;
    if (sfx_pct) *sfx_pct = bank->sfx_pct;
}
void sc3k_audio_bank_set_fixed_clock(sc3k_audio_bank_t *bank, bool enabled, uint64_t now_ms)
{
    if (!bank) return;
    bank->use_fixed_clock = enabled;
    bank->fixed_now_ms = now_ms;
}
static uint64_t now_ms(const sc3k_audio_bank_t *bank)
{
    if (bank->use_fixed_clock) return bank->fixed_now_ms;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

bool sc3k_audio_bank_play_sfx(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, sc3k_sfx_id_t id, float pan)
{
    return sc3k_audio_bank_play_sfx_at(bank, mix, id, pan, 1.0f);
}

bool sc3k_audio_bank_play_sfx_at(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, sc3k_sfx_id_t id, float pan, float dist_gain)
{
    if (!bank || !mix) return false;
    sync_mix_volumes(bank, mix);
    if ((unsigned)id >= SC3K_SFX_COUNT || !bank->sfx_on) return false;
    if (!(dist_gain > 0.01f)) return false;
    if (dist_gain > 1.0f) dist_gain = 1.0f;
    uint64_t now = now_ms(bank);
    if (id >= SC3K_SFX_BULLDOZE && id <= SC3K_SFX_LEVEL_TER &&
        now && bank->last_play_ms[id] && now - bank->last_play_ms[id] < 60) return false;
    if (!bank->sfx[id].loaded && !bank->sfx[id].tried) {
        bool transient = false;
        for (size_t i = 0; i < 2; ++i) {
            sound_result_t result = load_sound(bank, mix, sfx_files[id][i], &bank->sfx[id].pcm, &bank->sfx[id].frames, &bank->sfx[id].channels);
            if (result == SOUND_TRANSIENT) { transient = true; break; }
            if (result == SOUND_OK) { bank->sfx[id].loaded = true; bank->sfx[id].used = ++bank->clock; break; }
        }
        if (!bank->sfx[id].loaded && !transient) bank->sfx[id].tried = true;
    }
    if (!bank->sfx[id].pcm) {
        switch (id) {
        case SC3K_SFX_WHIRLPOOL: id = SC3K_SFX_TORNADO; break;
        case SC3K_SFX_SPACE_JUNK: id = SC3K_SFX_EXPLOSION; break;
        case SC3K_SFX_LOCUSTS: id = SC3K_SFX_RIOT; break;
        case SC3K_SFX_TOXIC_CLOUD: id = SC3K_SFX_SIREN_WARN; break;
        default: return false;
        }
        return sc3k_audio_bank_play_sfx_at(bank, mix, id, pan, dist_gain);
    }
    bank->sfx[id].used = ++bank->clock;
    bool played = play_sound(bank, mix, bank->sfx[id].pcm, bank->sfx[id].frames, bank->sfx[id].channels, pan, dist_gain);
    if (played) bank->last_play_ms[id] = now;
    return played;
}

static bool query_sound(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, const char *name, float pan, float dist_gain)
{
    size_t slot = QUERY_COUNT;
    for (size_t i = 0; i < QUERY_COUNT; ++i) {
        if (bank->query_cache[i].pcm && !strcmp(bank->query_cache[i].name, name)) { slot = i; break; }
    }
    if (slot == QUERY_COUNT) {
        int16_t *pcm = NULL;
        size_t frames = 0;
        uint16_t ch = 0;
        if (prepare_sound(bank, mix, name, &pcm, &frames, &ch) != SOUND_OK) return false;
        for (size_t i = 0; i < QUERY_COUNT; ++i) if (!bank->query_cache[i].pcm) { slot = i; break; }
        while (slot == QUERY_COUNT) {
            if (!evict_one(bank, mix)) { free(pcm); return false; }
            for (size_t i = 0; i < QUERY_COUNT; ++i) if (!bank->query_cache[i].pcm) { slot = i; break; }
        }
        bank->query_cache[slot].pcm = pcm;
        bank->query_cache[slot].frames = frames;
        bank->query_cache[slot].channels = ch;
        bank->decoded_bytes += frames * ch * sizeof(int16_t);
        snprintf(bank->query_cache[slot].name, sizeof(bank->query_cache[slot].name), "%s", name);
    }
    bank->query_cache[slot].used = ++bank->clock;
    bool played = play_sound(bank, mix, bank->query_cache[slot].pcm, bank->query_cache[slot].frames, bank->query_cache[slot].channels, pan, dist_gain);
    if (played) snprintf(bank->last_query_name, sizeof(bank->last_query_name), "%s", bank->query_cache[slot].name);
    return played;
}

bool sc3k_audio_bank_play_building_query(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water)
{
    return sc3k_audio_bank_play_query_spatial(bank, mix, occ_id, zone_type, is_water, 0.0f, 1.0f);
}

bool sc3k_audio_bank_play_query_spatial(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water, float pan, float dist_gain)
{
    return sc3k_audio_bank_play_query_spatial_powered(bank, mix, occ_id, zone_type, is_water, true, pan, dist_gain);
}

bool sc3k_audio_bank_play_query_spatial_powered(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, uint16_t occ_id, uint8_t zone_type, bool is_water, bool powered, float pan, float dist_gain)
{
    if (!bank || !mix) return false;
    bank->last_query_name[0] = '\0';
    sync_mix_volumes(bank, mix);
    if (!bank->sfx_on || !(dist_gain > 0.01f)) return false;
    if (dist_gain > 1.0f) dist_gain = 1.0f;
    if (is_water) return sc3k_audio_bank_play_sfx_at(bank, mix, SC3K_SFX_QUERY_WATER, pan, dist_gain);
    if (occ_id >= 6 && occ_id <= 13) return sc3k_audio_bank_play_sfx_at(bank, mix, SC3K_SFX_QUERY_TREE, pan, dist_gain);
    const char *name = NULL, *fallback = NULL;
    const char *fallback2 = NULL;
    switch (occ_id) {
    case 0x3001: case 0x00c8: case 0x00c9: case 0x00ca: case 0x00cb:
    case 0x00cc: case 0x00cd: case 0x00ce: case 0x00cf:
        name = "buildings/PGENER.XA"; break;
    case 0x3002: case 0x00eb: name = "buildings/WATRPUMP.XA"; break;
    case 0x3003: name = "buildings/POLICE.XA"; break;
    case 0x3004: name = "buildings/FIRESTN.XA"; break;
    case 0x3005: name = "buildings/HSPITAL.XA"; break;
    case 0x3006: name = "buildings/SCHOOL.XA"; fallback = "buildings/COLLEGE.XA"; break;
    case 0x00d1: name = "buildings/GYSER.XA"; fallback = "buildings/PARK.XA"; break;
    case 0x00d2: name = "buildings/CAMPUS.XA"; fallback = "buildings/SCHOOL.XA"; fallback2 = "buildings/COLLEGE.XA"; break;
    case 0x00d3: name = "buildings/MEDRES.XA"; fallback = "buildings/FIRESTN.XA"; break;
    case 0x00d4: name = "buildings/SCICNTR.XA"; fallback = "buildings/SCHOOL.XA"; fallback2 = "buildings/COLLEGE.XA"; break;
    case 0x00d5: name = "buildings/CITYHALL.XA"; break;
    case 0x00d6: name = "buildings/MAYOR.XA"; fallback = "buildings/COMGEN.XA"; break;
    case 0x00d7: name = "buildings/CRTHSE.XA"; break;
    case 0x00d8: name = "buildings/ARTCNTR.XA"; fallback = "buildings/COMGEN.XA"; break;
    case 0x00d9: name = "buildings/GOLF.XA"; fallback = "buildings/PARK.XA"; fallback2 = "buildings/COMGEN.XA"; break;
    case 0x00da: name = "buildings/SPRTSSTD.XA"; break;
    case 0x00e3: name = "buildings/LANDFILL.XA"; break;
    case 0x00e4: name = "buildings/GARBAGE.XA"; break;
    case 0x00e7: name = "buildings/SHIPYRD.XA"; break;
    case 0x00e8: name = "buildings/AIRPORT.XA"; break;
    case 0x00db: case 0x00dc:
        name = "buildings/COMGEN.XA"; fallback = "interface/BLDPLOP.XA"; break;
    default:
        if ((occ_id >= 0x2700 && occ_id <= 0x273f) ||
            (occ_id >= SC3K_CUSTOM_BLD_BASE && occ_id < SC3K_CUSTOM_BLD_BASE + SC3K_CUSTOM_BLD_RANGE)) {
            name = "buildings/LANDMRK.XA"; fallback = "buildings/COMGEN.XA"; break;
        }
        if (zone_type >= 1 && zone_type <= 3 && occ_id && !powered) name = "buildings/ABANGEN.XA";
        else if (zone_type == 1) name = "buildings/RESGEN.XA";
        else if (zone_type == 2) name = "buildings/COMGEN.XA";
        else if (zone_type == 3) { name = "buildings/INDGEN.XA"; fallback = "buildings/CONGEN.XA"; }
        if (name && !fallback) fallback = "interface/BLDPLOP.XA";
        break;
    }
    if (name && (query_sound(bank, mix, name, pan, dist_gain) ||
           (fallback && query_sound(bank, mix, fallback, pan, dist_gain)) ||
           (fallback2 && query_sound(bank, mix, fallback2, pan, dist_gain)) ||
           ((!fallback || strcmp(fallback, "interface/BLDPLOP.XA") != 0) &&
            query_sound(bank, mix, "interface/BLDPLOP.XA", pan, dist_gain)))) return true;
    return sc3k_audio_bank_play_sfx_at(bank, mix, SC3K_SFX_CLICK, pan, dist_gain);
}

const char *sc3k_audio_bank_last_query_name(const sc3k_audio_bank_t *bank) { return bank ? bank->last_query_name : NULL; }
size_t sc3k_audio_bank_track_count(const sc3k_audio_bank_t *bank) { return bank ? bank->track_count : 0; }
size_t sc3k_audio_bank_track_index(const sc3k_audio_bank_t *bank) { return bank ? bank->track_index : 0; }
const char *sc3k_audio_bank_track_name(const sc3k_audio_bank_t *bank, size_t idx) { return bank && idx < bank->track_count ? bank->track_names[idx] : NULL; }
void sc3k_audio_bank_set_shuffle(sc3k_audio_bank_t *bank, bool shuffle) { if (bank) bank->shuffle = shuffle; }
bool sc3k_audio_bank_get_shuffle(const sc3k_audio_bank_t *bank) { return bank && bank->shuffle; }

static bool select_track(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, size_t start, int direction)
{
    if (!bank || !mix || start >= bank->track_count) return false;
    bank->mixer = mix;
    for (size_t n = 0; n < bank->track_count; ++n) {
        size_t idx = direction > 0 ? (start + n) % bank->track_count : (start + bank->track_count - n) % bank->track_count;
        sc3k_xa_stream_t *stream = sc3k_xa_stream_open_file(bank->track_paths[idx], false);
        uint32_t rate = 0;
        if (stream) sc3k_xa_stream_info(stream, &rate, NULL, NULL);
        if (stream && rate == 22050) {
            if (bank->fading_music) {
                if (mix->prev_music == bank->fading_music) mix->prev_music = NULL;
                if (mix->music == bank->fading_music) mix->music = NULL;
                sc3k_xa_stream_close(bank->fading_music); bank->fading_music = NULL;
            }
            float gain = bank->music_on ? bank->music_pct / 100.0f : 0.0f;
            if (!bank->current_music || sc3k_xa_stream_at_end(bank->current_music)) {
                if (mix->music == bank->current_music) mix->music = NULL;
                if (mix->prev_music == bank->current_music) mix->prev_music = NULL;
                sc3k_xa_stream_close(bank->current_music);
                bank->current_music = NULL;
                sc3k_audio_mixer_set_music(mix, stream, gain);
            } else {
                if (mix->music != bank->current_music) {
                    if (mix->prev_music == bank->current_music) mix->prev_music = NULL;
                    sc3k_xa_stream_close(bank->current_music);
                    bank->current_music = NULL;
                }
                bank->fading_music = bank->current_music;
                sc3k_audio_mixer_crossfade_music(mix, stream, gain, 26460u);
            }
            bank->current_music = stream; bank->track_index = idx;
            return true;
        }
        sc3k_xa_stream_close(stream);
    }
    return false;
}
bool sc3k_audio_bank_jukebox_select(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, size_t idx) { return select_track(bank, mix, idx, 1); }
bool sc3k_audio_bank_jukebox_next(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    if (!bank || !bank->track_count) return false;
    size_t step = 1;
    if (bank->shuffle && bank->track_count > 1) {
        bank->rng_state ^= bank->rng_state << 13; bank->rng_state ^= bank->rng_state >> 17; bank->rng_state ^= bank->rng_state << 5;
        step = 1 + bank->rng_state % (bank->track_count - 1);
    }
    return select_track(bank, mix, (bank->track_index + step) % bank->track_count, 1);
}
bool sc3k_audio_bank_jukebox_prev(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    return bank && bank->track_count && select_track(bank, mix, (bank->track_index + bank->track_count - 1) % bank->track_count, -1);
}
void sc3k_audio_bank_jukebox_tick(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix)
{
    if (!bank || !mix) return;
    sync_mix_volumes(bank, mix);
    if (bank->current_music && sc3k_xa_stream_at_end(bank->current_music))
        (void)sc3k_audio_bank_jukebox_next(bank, mix);
}
void sc3k_ui_push_sfx_at(sc3k_ui_state_t *ui, uint8_t sfx_id, float pan, float dist_gain)
{
    if (ui && ui->sfx_queue_len < sizeof(ui->sfx_queue) && sfx_id < SC3K_SFX_COUNT) {
        size_t i = ui->sfx_queue_len++;
        ui->sfx_queue[i] = sfx_id; ui->sfx_pan_queue[i] = pan; ui->sfx_gain_queue[i] = dist_gain;
    }
}
void sc3k_ui_push_sfx(sc3k_ui_state_t *ui, uint8_t sfx_id)
{
    sc3k_ui_push_sfx_at(ui, sfx_id, 0.0f, 1.0f);
}

void sc3k_audio_bank_update_ambient(sc3k_audio_bank_t *bank, sc3k_audio_mixer_t *mix, int zoom, bool underground,
                                    float city_density, float water_frac, float tree_frac, float traffic_frac,
                                    bool has_airport, uint8_t active_disaster_kind)
{
    if (!bank || !mix) return;
    bank->mixer = mix;
    float g = bank->sfx_on ? bank->sfx_pct / 100.0f : 0.0f;
    if (!(city_density >= 0.0f)) city_density = 0.0f;
    if (city_density > 1.0f) city_density = 1.0f;
    const char *names[2];
    float target[2];
    if (underground) { names[0] = "ZONES/WIND/ZM2WIND4.XA"; target[0] = 0.35f; }
    else if (zoom <= 1) { names[0] = "ZONES/WIND/ZM1WIND4.XA"; target[0] = 0.25f; }
    else if (zoom == 2) { names[0] = "ZONES/WIND/ZM2WIND4.XA"; target[0] = 0.28f; }
    else { names[0] = "ZONES/ZOOM3/ZM3WIND4.XA"; target[0] = 0.30f; }
    if (active_disaster_kind == 1) { names[1] = "disasters/THUNDER.XA"; target[1] = 0.36f; }
    else if (active_disaster_kind == 2 || active_disaster_kind == 7) { names[1] = "disasters/WhirDst1.XA"; target[1] = 0.45f; }
    else if (active_disaster_kind == 3) { names[1] = "disasters/QKCARZM4.XA"; target[1] = 0.42f; }
    else if (active_disaster_kind == 4) { names[1] = "disasters/RIOT.XA"; target[1] = 0.38f; }
    else if (active_disaster_kind == 5) { names[1] = "disasters/UFOCIR.XA"; target[1] = 0.38f; }
    else if (active_disaster_kind == 6) { names[1] = "disasters/TXICLOUD.XA"; target[1] = 0.38f; }
    else if (active_disaster_kind == 8) { names[1] = "disasters/SphitBg1.XA"; target[1] = 0.40f; }
    else if (active_disaster_kind == 9) { names[1] = "disasters/LocustBy.XA"; target[1] = 0.38f; }
    else if (has_airport && zoom >= 2) { names[1] = "ZONES/AIRPORT/JETLP.XA"; target[1] = 0.22f; }
    else if ((traffic_frac > 0.20f && zoom >= 2) || (city_density > 0.35f && zoom >= 3)) {
        names[1] = "ZONES/TRAFFIC/TRAF12.XA"; target[1] = 0.14f + 0.16f * city_density;
    }
    else if (water_frac > 0.25f) { names[1] = "ZONES/WATER/WAVE11.XA"; target[1] = 0.24f; }
    else if (tree_frac > 0.30f) { names[1] = "ZONES/NATURE/CRICK7.XA"; target[1] = 0.22f; }
    else { names[1] = NULL; target[1] = 0.0f; }
    for (unsigned i = 0; i < 2; ++i) {
        const char *name = names[i] ? names[i] : "";
        if (strcmp(bank->amb_name[i], name)) {
            if (bank->amb_stream[i] && bank->amb_cur_gain[i] > 0.0f) {
                bank->amb_cur_gain[i] -= 0.04f;
                if (bank->amb_cur_gain[i] < 0.0f) bank->amb_cur_gain[i] = 0.0f;
                sc3k_audio_mixer_set_ambient(mix, i, bank->amb_stream[i], bank->amb_cur_gain[i] * g);
                continue;
            }
            sc3k_audio_mixer_set_ambient(mix, i, NULL, 0.0f);
            sc3k_xa_stream_close(bank->amb_stream[i]); bank->amb_stream[i] = NULL;
            bank->amb_cur_gain[i] = 0.0f;
            snprintf(bank->amb_name[i], sizeof(bank->amb_name[i]), "%s", name);
            char path[1024];
            if (*name && find_file_ci(bank->sfx_dir, name, path, sizeof(path))) {
                sc3k_xa_stream_t *stream = sc3k_xa_stream_open_file(path, true);
                uint32_t rate = 0;
                sc3k_xa_stream_info(stream, &rate, NULL, NULL);
                if (rate == 22050) bank->amb_stream[i] = stream;
                else sc3k_xa_stream_close(stream);
            }
        }
        if (bank->amb_cur_gain[i] < target[i]) {
            bank->amb_cur_gain[i] += 0.04f;
            if (bank->amb_cur_gain[i] > target[i]) bank->amb_cur_gain[i] = target[i];
        } else if (bank->amb_cur_gain[i] > target[i]) {
            bank->amb_cur_gain[i] -= 0.04f;
            if (bank->amb_cur_gain[i] < target[i]) bank->amb_cur_gain[i] = target[i];
        }
        sc3k_audio_mixer_set_ambient(mix, i, bank->amb_stream[i], bank->amb_cur_gain[i] * g);
    }
}

void sc3k_audio_bank_get_ambient_names(const sc3k_audio_bank_t *bank, const char **out_a, const char **out_b)
{
    if (out_a) *out_a = bank && bank->amb_name[0][0] ? bank->amb_name[0] : NULL;
    if (out_b) *out_b = bank && bank->amb_name[1][0] ? bank->amb_name[1] : NULL;
}
