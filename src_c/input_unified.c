#include "sc3k_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(SC3K_HAS_SDL3) && SC3K_HAS_SDL3
/* Weak reference keeps the dedicated executable independent of SDL. */
extern void SDL_PumpEvents(void) __attribute__((weak));
#endif

bool sc3k_input_poll(sc3k_input_state_t *input)
{
    (void)input;
#if defined(SC3K_HAS_SDL3) && SC3K_HAS_SDL3
    if (SDL_PumpEvents) SDL_PumpEvents();
#endif
    return true;
}

void sc3k_input_init(sc3k_input_state_t *in, uint8_t slot, uint16_t size)
{
    if (!in) return;
    memset(in, 0, sizeof(*in));
    in->player_slot = slot;
    in->map_size = size;
    in->touch_crosshair_offset_y = -48;
    in->cmd_kind = SC3K_CMD_BUILD_LINE;
    in->tool_subtype = SC3K_ROAD_STREET;
    in->glyph_set = SC3K_GLYPH_MOUSE_KB;
}

void sc3k_input_snap_iso(uint16_t sx, uint16_t sy, uint16_t *ex, uint16_t *ey)
{
    if (!ex || !ey) return;
    int dx = (int)*ex - sx, dy = (int)*ey - sy;
    int ax = abs(dx), ay = abs(dy);
    if (2 * ay < ax) *ey = sy;
    else if (2 * ax < ay) *ex = sx;
    else {
        int step = ax < ay ? ax : ay;
        *ex = (uint16_t)((int)sx + (dx < 0 ? -step : step));
        *ey = (uint16_t)((int)sy + (dy < 0 ? -step : step));
    }
}

bool sc3k_input_pipette(sc3k_input_state_t *in, const sc3k_city_state_t *city, uint16_t x, uint16_t y)
{
    if (!in || !city || x >= in->map_size || y >= in->map_size ||
        x >= SC3K_MAX_SIZE || y >= SC3K_MAX_SIZE) return false;
    uint16_t building = city->building_id[y][x];
    uint8_t road = city->road_flags[y][x], zone = city->zone_type[y][x];
    uint8_t util = city->utility_mask[y][x];
    if (building) { in->cmd_kind = SC3K_CMD_PLACE_BUILDING; in->tool_subtype = building; }
    else if (road & (SC3K_ROAD_STREET | SC3K_ROAD_AVENUE | SC3K_ROAD_HIGHWAY | SC3K_ROAD_ONEWAY_N | SC3K_ROAD_ONEWAY_E)) {
        in->cmd_kind = SC3K_CMD_BUILD_LINE;
        in->tool_subtype = (road & SC3K_ROAD_HIGHWAY) ? SC3K_ROAD_HIGHWAY :
                           (road & SC3K_ROAD_ONEWAY_N) ? SC3K_ROAD_ONEWAY_N :
                           (road & SC3K_ROAD_ONEWAY_E) ? SC3K_ROAD_ONEWAY_E :
                           (road & SC3K_ROAD_AVENUE) ? SC3K_ROAD_AVENUE : SC3K_ROAD_STREET;
    } else if (zone >= 1u && zone <= 3u) { in->cmd_kind = SC3K_CMD_PAINT_RECT; in->tool_subtype = zone; }
    else if (util & (SC3K_UTILITY_RAIL | 1u | 4u)) {
        in->cmd_kind = SC3K_CMD_BUILD_LINE;
        in->tool_subtype = (util & SC3K_UTILITY_RAIL) ? 101 : (util & 1u) ? 102 : 103;
    } else return false;
    return true;
}

static uint16_t clamp_coord(int64_t v, uint16_t size)
{
    if (v < 0 || !size) return 0;
    if (v >= size) return (uint16_t)(size - 1);
    return (uint16_t)v;
}

static void end_anchor(sc3k_input_state_t *in)
{
    in->anchor_end_x = in->cursor_x;
    in->anchor_end_y = in->cursor_y;
    if (in->modifiers & SC3K_MOD_AXIS_SNAP)
        sc3k_input_snap_iso(in->anchor_start_x, in->anchor_start_y, &in->anchor_end_x, &in->anchor_end_y);
}

static void start_anchor(sc3k_input_state_t *in)
{
    in->anchor_start_x = in->cursor_x; in->anchor_start_y = in->cursor_y;
    end_anchor(in); in->dragging = true;
}

static bool commit(sc3k_input_state_t *in, sc3k_tool_command_t *out)
{
    uint16_t limit = in->map_size < SC3K_MAX_SIZE ? in->map_size : SC3K_MAX_SIZE;
    if (in->anchor_start_x >= limit || in->anchor_start_y >= limit ||
        in->anchor_end_x >= limit || in->anchor_end_y >= limit) {
        in->dragging = false; in->touch_has_anchors = false;
        return false;
    }
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->start_x = in->anchor_start_x; out->start_y = in->anchor_start_y;
    out->end_x = in->anchor_end_x; out->end_y = in->anchor_end_y;
    if (in->modifiers & SC3K_MOD_AXIS_SNAP)
        sc3k_input_snap_iso(out->start_x, out->start_y, &out->end_x, &out->end_y);
    out->tool_subtype = in->tool_subtype; out->cmd_kind = in->cmd_kind;
    out->modifiers = in->modifiers; out->player_slot = in->player_slot;
    out->reserved_pad[0] = out->reserved_pad[1] = out->reserved_pad[2] = 0;
    in->dragging = false; in->touch_has_anchors = false;
    return true;
}

typedef struct { uint8_t kind; uint16_t subtype; } radial_item;
static const radial_item radial[4][7] = {
    {{1,1},{1,2},{1,4},{1,101},{1,102},{1,103},{1,8}},
    {{2,1},{2,2},{2,3},{2,4},{2,5},{2,6},{3,1}},
    {{4,0x3001},{4,0x3002},{4,0x3003},{4,0x3004},{4,0x3005},{4,0x3006},{5,1}},
    {{7,0},{8,1},{8,2},{9,0},{6,0},{11,0},{0,0}}
};

bool sc3k_input_feed_event(sc3k_input_state_t *in, const sc3k_input_event_t *ev,
                           const sc3k_city_state_t *city, sc3k_tool_command_t *out_cmd)
{
    if (!in || !ev || ev->kind < SC3K_EV_MOUSE_MOVE || ev->kind > SC3K_EV_TOUCH_CONFIRM_BUTTON) return false;
    sc3k_input_device_t device;
    sc3k_glyph_set_t glyph;
    if (ev->kind <= SC3K_EV_MOUSE_PIPETTE) { device = SC3K_INPUT_MOUSE_KB; glyph = SC3K_GLYPH_MOUSE_KB; }
    else if (ev->kind <= SC3K_EV_GAMEPAD_CONFIRM) { device = SC3K_INPUT_GAMEPAD; glyph = SC3K_GLYPH_GAMEPAD_XBOX; }
    else if (ev->kind <= SC3K_EV_HANDHELD_PADDLE) { device = SC3K_INPUT_HANDHELD; glyph = SC3K_GLYPH_STEAM_DECK; }
    else { device = SC3K_INPUT_TOUCH; glyph = SC3K_GLYPH_TOUCH; }
    /* active_device owns the anchors for as long as dragging is set. */
    sc3k_input_device_t drag_source = in->active_device;
    if (in->dragging && device != drag_source) return false;
    if (in->active_device != device) ++in->device_swap_count;
    in->active_device = device; in->glyph_set = glyph;
    if (!in->map_size && !in->dragging) return false;
    switch (ev->kind) {
    case SC3K_EV_MOUSE_MOVE: case SC3K_EV_MOUSE_DOWN: case SC3K_EV_MOUSE_UP:
    case SC3K_EV_MOUSE_PIPETTE: case SC3K_EV_TOUCH_DOWN: case SC3K_EV_TOUCH_DRAG:
        if (ev->kind == SC3K_EV_MOUSE_PIPETTE &&
            (ev->a < 0 || ev->b < 0 || ev->a >= in->map_size || ev->b >= in->map_size ||
             ev->a >= SC3K_MAX_SIZE || ev->b >= SC3K_MAX_SIZE)) break;
        in->cursor_x = clamp_coord(ev->a, in->map_size);
        in->cursor_y = clamp_coord(ev->b, in->map_size);
        if (ev->kind == SC3K_EV_MOUSE_PIPETTE) { (void)sc3k_input_pipette(in, city, in->cursor_x, in->cursor_y); break; }
        if (ev->kind == SC3K_EV_MOUSE_DOWN || ev->kind == SC3K_EV_TOUCH_DOWN) {
            in->touch_has_anchors = ev->kind == SC3K_EV_TOUCH_DOWN;
            start_anchor(in);
        } else if (in->dragging) {
            end_anchor(in);
            if (ev->kind == SC3K_EV_MOUSE_UP) return commit(in, out_cmd);
        }
        break;
    case SC3K_EV_GAMEPAD_DPAD_STEP: case SC3K_EV_HANDHELD_TRACKPAD:
        in->cursor_x = clamp_coord((int64_t)in->cursor_x + ev->a, in->map_size);
        in->cursor_y = clamp_coord((int64_t)in->cursor_y + ev->b, in->map_size);
        if (in->dragging) end_anchor(in);
        break;
    case SC3K_EV_GAMEPAD_CONFIRM:
        if (ev->a == 1) start_anchor(in);
        else if (ev->a == 2) { start_anchor(in); return commit(in, out_cmd); }
        else if (ev->a == 0 && in->dragging) { end_anchor(in); return commit(in, out_cmd); }
        break;
    case SC3K_EV_GAMEPAD_LT_RADIAL:
        in->radial_open = ev->a != 0; in->radial_tier = 0; break;
    case SC3K_EV_GAMEPAD_RADIAL_PICK:
        if (!in->radial_open || ev->a < 0) break;
        if (in->radial_tier == 0 && ev->a < 4) {
            in->radial_category = (uint8_t)ev->a; in->radial_tier = 1;
        } else if (in->radial_tier == 1 && in->radial_category < 4 && ev->a < 7 && radial[in->radial_category][ev->a].kind) {
            radial_item item = radial[in->radial_category][ev->a];
            in->radial_sector = (uint8_t)ev->a; in->cmd_kind = item.kind;
            in->tool_subtype = item.subtype; in->radial_open = false;
        }
        break;
    case SC3K_EV_HANDHELD_PADDLE:
        if (ev->a == 0) in->modifiers ^= SC3K_MOD_AXIS_SNAP;
        else if (ev->a == 1) in->modifiers ^= SC3K_MOD_GHOST_PLANNING;
        else if (ev->a == 2) (void)sc3k_input_pipette(in, city, in->cursor_x, in->cursor_y);
        else if (ev->a == 3) in->modifiers = (uint8_t)((in->modifiers + SC3K_MOD_ROTATE_90) & 63u);
        if (in->dragging) end_anchor(in);
        break;
    case SC3K_EV_TOUCH_CONFIRM_BUTTON:
        if (in->dragging && in->touch_has_anchors) return commit(in, out_cmd);
        break;
    }
    return false;
}

static bool bp_valid(const char *path, uint8_t slot, uint16_t w, uint16_t h,
                     const uint8_t *zones, const uint8_t *roads,
                     const uint8_t *utils, const uint16_t *buildings)
{
    return path && slot < 16 && w >= 1 && w <= 16 && h >= 1 && h <= 16 &&
           zones && roads && utils && buildings;
}

enum { BP_TMP_PATH_CAP = 4096 };

static FILE *bp_open_tmp(const char *path, char tmp[BP_TMP_PATH_CAP], const char *mode)
{
    int len = snprintf(tmp, BP_TMP_PATH_CAP, "%s.tmp.%ld", path, (long)getpid());
    if (len < 0 || len >= BP_TMP_PATH_CAP) return NULL;
    return fopen(tmp, mode);
}

static bool bp_finish_save(FILE *f, const char *tmp, const char *path, bool ok)
{
    if (fflush(f) != 0 || ferror(f)) ok = false;
    if (fclose(f) != 0) ok = false;
    if (ok && rename(tmp, path) == 0) return true;
    remove(tmp);
    return false;
}

bool sc3k_blueprint_save_bin(const char *path, uint8_t slot, uint16_t w, uint16_t h,
                             const uint8_t *zones, const uint8_t *roads,
                             const uint8_t *utils, const uint16_t *buildings)
{
    if (!bp_valid(path, slot, w, h, zones, roads, utils, buildings)) return false;
    char tmp[BP_TMP_PATH_CAP];
    FILE *f = bp_open_tmp(path, tmp, "wbx");
    if (!f) return false;
    unsigned char header[8] = {'S','C','3','B',(unsigned char)w,0,(unsigned char)h,0};
    size_t n = (size_t)w * h;
    bool ok = fwrite(header, 1, sizeof(header), f) == sizeof(header) &&
              fwrite(zones, 1, n, f) == n && fwrite(roads, 1, n, f) == n &&
              fwrite(utils, 1, n, f) == n;
    for (size_t i = 0; ok && i < n; ++i) {
        unsigned char b[2] = {(unsigned char)buildings[i], (unsigned char)(buildings[i] >> 8)};
        ok = fwrite(b, 1, 2, f) == 2;
    }
    return bp_finish_save(f, tmp, path, ok);
}

bool sc3k_blueprint_load_bin(const char *path, uint8_t slot)
{
    if (!path || slot >= 16) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    unsigned char hdr[8], zones[256], roads[256], utils[256];
    uint16_t buildings[256];
    bool ok = fread(hdr, 1, 8, f) == 8 && memcmp(hdr, "SC3B", 4) == 0;
    uint16_t w = 0, h = 0;
    if (ok) { w = (uint16_t)(hdr[4] | ((unsigned)hdr[5] << 8)); h = (uint16_t)(hdr[6] | ((unsigned)hdr[7] << 8)); }
    ok = ok && w >= 1 && w <= 16 && h >= 1 && h <= 16;
    size_t n = (size_t)w * h;
    if (ok) ok = fread(zones, 1, n, f) == n && fread(roads, 1, n, f) == n && fread(utils, 1, n, f) == n;
    for (size_t i = 0; ok && i < n; ++i) {
        unsigned char b[2];
        if (fread(b, 1, 2, f) != 2) ok = false;
        else buildings[i] = (uint16_t)(b[0] | ((unsigned)b[1] << 8));
    }
    if (ok && (fgetc(f) != EOF || ferror(f))) ok = false;
    if (fclose(f) != 0) ok = false;
    if (ok) sc3k_blueprint_register(slot, w, h, zones, roads, utils, buildings);
    return ok;
}

static bool write_array(FILE *f, const char *name, const uint8_t *bytes,
                        const uint16_t *words, size_t n)
{
    if (fprintf(f, "%s = [", name) < 0) return false;
    for (size_t i = 0; i < n; ++i)
        if (fprintf(f, "%s%u", i ? ", " : "", words ? (unsigned)words[i] : (unsigned)bytes[i]) < 0) return false;
    return fputs("]\n", f) >= 0;
}

bool sc3k_blueprint_save_toml(const char *path, uint8_t slot, uint16_t w, uint16_t h,
                              const uint8_t *zones, const uint8_t *roads,
                              const uint8_t *utils, const uint16_t *buildings)
{
    if (!bp_valid(path, slot, w, h, zones, roads, utils, buildings)) return false;
    char tmp[BP_TMP_PATH_CAP];
    FILE *f = bp_open_tmp(path, tmp, "wx");
    if (!f) return false;
    size_t n = (size_t)w * h;
    bool ok = fprintf(f, "width = %u\nheight = %u\n", (unsigned)w, (unsigned)h) >= 0 &&
              write_array(f, "zones", zones, NULL, n) && write_array(f, "roads", roads, NULL, n) &&
              write_array(f, "utils", utils, NULL, n) && write_array(f, "buildings", NULL, buildings, n);
    return bp_finish_save(f, tmp, path, ok);
}

static char *skip_space(char *p)
{
    while (isspace((unsigned char)*p)) ++p;
    return p;
}

static bool parse_number(char **p, unsigned long max, unsigned long *out)
{
    char *s = skip_space(*p), *end;
    if (!isdigit((unsigned char)*s)) return false;
    unsigned long value = strtoul(s, &end, 10);
    if (value > max) return false;
    *out = value; *p = end;
    return true;
}

static bool parse_array(char *p, uint16_t *out, size_t *count, unsigned long max)
{
    p = skip_space(p);
    if (*p++ != '[') return false;
    size_t n = 0;
    p = skip_space(p);
    while (*p != ']') {
        unsigned long value;
        if (n == 256 || !parse_number(&p, max, &value)) return false;
        out[n++] = (uint16_t)value;
        p = skip_space(p);
        if (*p == ',') { p = skip_space(p + 1); continue; }
        if (*p != ']') return false;
    }
    p = skip_space(p + 1);
    if (*p && *p != '#') return false;
    *count = n;
    return true;
}

bool sc3k_blueprint_load_toml(const char *path, uint8_t slot)
{
    if (!path || slot >= 16) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[2048];
    uint16_t arrays[4][256], w = 0, h = 0;
    size_t counts[4] = {0, 0, 0, 0};
    unsigned seen = 0;
    bool ok = true;
    while (ok && fgets(line, sizeof(line), f)) {
        if (!strchr(line, '\n') && !feof(f)) { ok = false; break; }
        char *p = skip_space(line);
        if (!*p || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (!eq) { ok = false; break; }
        char *end = eq;
        while (end > p && isspace((unsigned char)end[-1])) --end;
        *end = '\0';
        char *value = eq + 1;
        int field = !strcmp(p, "width") ? 0 : !strcmp(p, "height") ? 1 :
                    !strcmp(p, "zones") ? 2 : !strcmp(p, "roads") ? 3 :
                    !strcmp(p, "utils") ? 4 : !strcmp(p, "buildings") ? 5 : -1;
        if (field < 0 || (seen & (1u << field))) { ok = false; break; }
        seen |= 1u << field;
        if (field < 2) {
            unsigned long v;
            if (!parse_number(&value, 16, &v) || !v) { ok = false; break; }
            value = skip_space(value);
            if (*value && *value != '#') { ok = false; break; }
            if (field == 0) w = (uint16_t)v; else h = (uint16_t)v;
        } else ok = parse_array(value, arrays[field - 2], &counts[field - 2], field == 5 ? 65535ul : 255ul);
    }
    if (ferror(f)) ok = false;
    if (fclose(f) != 0) ok = false;
    size_t n = (size_t)w * h;
    if (seen != 63 || !n) ok = false;
    for (size_t j = 0; j < 4; ++j) if (counts[j] != n) ok = false;
    if (ok) {
        uint8_t zones[256], roads[256], utils[256];
        for (size_t i = 0; i < n; ++i) {
            zones[i] = (uint8_t)arrays[0][i]; roads[i] = (uint8_t)arrays[1][i]; utils[i] = (uint8_t)arrays[2][i];
        }
        sc3k_blueprint_register(slot, w, h, zones, roads, utils, arrays[3]);
    }
    return ok;
}
