#define _POSIX_C_SOURCE 200809L
#include "sc3k_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if SC3K_HAS_SDL3
#include <SDL3/SDL.h>

typedef struct sc3k_gamepad {
    SDL_Gamepad *pad;
    SDL_JoystickID id;
    float stick_x, stick_y;
    bool radial_trigger_down;
    struct sc3k_gamepad *next;
} sc3k_gamepad_t;
#endif

struct sc3k_platform {
    uint32_t *framebuffer;
    int width, height;
    float scale;
#if SC3K_HAS_SDL3
    bool sdl_initialized;
    bool text_input_active;
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    SDL_AudioStream *audio_stream;
    bool vsync_enabled;
    sc3k_gamepad_t *gamepads;
    bool mid_btn_down;
    float mid_drag_dist;
    int mouse_pan_view;
    uint8_t pan_btn_mask;
    bool touch_panning;
    int touch_pan_view;
    int drag_view;
    int active_view;
    SDL_TouchID touch_ids[8];
    SDL_FingerID touch_fingers[8];
    int touch_count;
    bool radial_trigger_down;
    uint8_t shift_held_mask;
    int mouse_x, mouse_y;
    bool has_mouse;
    bool window_unfocused;
    bool mouse_dragging;
    bool minimap_dragging;
    SDL_JoystickID drag_gamepad;
    bool has_drag_gamepad;
    uint64_t last_pan_ns;
    uint64_t last_wheel_zoom_ns;
    uint64_t last_wheel_event_ns;
    float wheel_y_accum;
    float kb_vel_x, kb_vel_y;
    int edge_pan_view;
    bool mouse_moved_since_focus;
#endif
};

#if SC3K_HAS_SDL3
static int wheel_zoom_step(sc3k_platform_t *plat, const SDL_MouseWheelEvent *wheel)
{
    float wy = wheel->direction == SDL_MOUSEWHEEL_FLIPPED ? -wheel->y : wheel->y;
    if (wy == 0.0f) return 0;
    uint64_t now = sc3k_monotonic_ns();
    if ((now && plat->last_wheel_event_ns && now >= plat->last_wheel_event_ns &&
         now - plat->last_wheel_event_ns > 250000000ULL) ||
        (wy > 0.0f && plat->wheel_y_accum < 0.0f) ||
        (wy < 0.0f && plat->wheel_y_accum > 0.0f)) plat->wheel_y_accum = 0.0f;
    plat->last_wheel_event_ns = now;
    plat->wheel_y_accum = fminf(1.0f, fmaxf(-1.0f, plat->wheel_y_accum + wy));
    if (plat->wheel_y_accum > -1.0f && plat->wheel_y_accum < 1.0f) return 0;
    if (now && plat->last_wheel_zoom_ns && now >= plat->last_wheel_zoom_ns &&
        now - plat->last_wheel_zoom_ns < 50000000ULL) return 0;
    int step = plat->wheel_y_accum > 0.0f ? 1 : -1;
    plat->wheel_y_accum -= (float)step;
    plat->last_wheel_zoom_ns = now;
    return step;
}

static int find_touch_finger(const sc3k_platform_t *plat, SDL_TouchID tid, SDL_FingerID fid)
{
    for (int i = 0; i < plat->touch_count; ++i)
        if (plat->touch_ids[i] == tid && plat->touch_fingers[i] == fid) return i;
    return -1;
}

static void add_touch_finger(sc3k_platform_t *plat, SDL_TouchID tid, SDL_FingerID fid)
{
    if (plat->touch_count >= 8 || find_touch_finger(plat, tid, fid) >= 0) return;
    plat->touch_ids[plat->touch_count] = tid;
    plat->touch_fingers[plat->touch_count] = fid;
    ++plat->touch_count;
}

static void remove_touch_finger(sc3k_platform_t *plat, int idx)
{
    for (int i = idx; i + 1 < plat->touch_count; ++i) {
        plat->touch_ids[i] = plat->touch_ids[i + 1];
        plat->touch_fingers[i] = plat->touch_fingers[i + 1];
    }
    --plat->touch_count;
}

static uint8_t view_player_slot(const sc3k_ui_state_t *ui, int view,
                                const sc3k_input_state_t *input)
{
    uint8_t slot = ui->viewports[view == 1 ? 1 : 0].active_player;
    if (slot < SC3K_MAX_PLAYERS)
        return slot;
    return input ? input->player_slot : 0;
}

static int active_view_for_ui(const sc3k_platform_t *plat, const sc3k_ui_state_t *ui)
{
    return (plat && ui && ui->split_layout != SC3K_SPLIT_NONE && plat->active_view == 1) ? 1 : 0;
}

static void refresh_display_scale(sc3k_platform_t *plat, sc3k_ui_state_t *ui)
{
    plat->scale = SDL_GetWindowDisplayScale(plat->window);
    if (plat->scale <= 0.0f)
        plat->scale = 1.0f;
    if (ui)
        ui->ui_scale = sc3k_ui_compute_scale(plat->width, plat->height, plat->scale);
}

static bool replace_streaming_texture(sc3k_platform_t *plat, int width, int height)
{
    SDL_Texture *texture = SDL_CreateTexture(plat->renderer, SDL_PIXELFORMAT_RGBA32,
                                             SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!texture)
        return false;
    (void)SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
    if (plat->texture) SDL_DestroyTexture(plat->texture);
    plat->texture = texture;
    return true;
}
#endif

static bool framebuffer_size(int width, int height, size_t *bytes)
{
    if (width <= 0 || height <= 0 || width > INT_MAX / 4 ||
        (size_t)width > SIZE_MAX / sizeof(uint32_t) / (size_t)height)
        return false;
    *bytes = (size_t)width * (size_t)height * sizeof(uint32_t);
    return true;
}

static void put16(unsigned char *p, uint16_t value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
}

static void put32(unsigned char *p, uint32_t value)
{
    p[0] = (unsigned char)value;
    p[1] = (unsigned char)(value >> 8);
    p[2] = (unsigned char)(value >> 16);
    p[3] = (unsigned char)(value >> 24);
}

static unsigned char *bmp_rgba_row(const uint32_t *rgba, int width, int height,
                                   int stride_px, size_t *row_size,
                                   size_t *image_size)
{
    if (!rgba || width <= 0 || height <= 0 || stride_px < width ||
        (size_t)width > (SIZE_MAX - 3) / 3 ||
        (size_t)stride_px > SIZE_MAX / sizeof(*rgba) / (size_t)height)
        return NULL;
    *row_size = ((size_t)width * 3 + 3) & ~(size_t)3;
    if (*row_size > (UINT32_MAX - 54u) / (size_t)height)
        return NULL;
    *image_size = *row_size * (size_t)height;
    return calloc(1, *row_size);
}

static bool write_bmp_rgba_file(FILE *file, const uint32_t *rgba, int width,
                                int height, int stride_px, unsigned char *row,
                                size_t row_size, size_t image_size)
{
    unsigned char header[54] = {0};
    bool ok = true;

    header[0] = 'B'; header[1] = 'M';
    put32(header + 2, (uint32_t)(54 + image_size));
    put32(header + 10, 54);
    put32(header + 14, 40);
    put32(header + 18, (uint32_t)width);
    put32(header + 22, (uint32_t)height);
    put16(header + 26, 1);
    put16(header + 28, 24);
    put32(header + 34, (uint32_t)image_size);
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header))
        ok = false;
    for (int y = height - 1; ok && y >= 0; --y) {
        for (int x = 0; x < width; ++x) {
            uint32_t px = rgba[(size_t)y * (size_t)stride_px + (size_t)x];
            size_t i = (size_t)x * 3;
            row[i] = (unsigned char)(px >> 16);
            row[i + 1] = (unsigned char)(px >> 8);
            row[i + 2] = (unsigned char)px;
        }
        if (fwrite(row, 1, row_size, file) != row_size)
            ok = false;
    }
    return ok;
}

bool sc3k_save_bmp_rgba_fd(int fd, const uint32_t *rgba, int width,
                           int height, int stride_px)
{
    size_t row_size, image_size;
    unsigned char *row = bmp_rgba_row(rgba, width, height, stride_px,
                                      &row_size, &image_size);
    FILE *file;
    bool ok;

    if (!row) { close(fd); return false; }
    file = fdopen(fd, "wb");
    if (!file) { close(fd); free(row); return false; }
    ok = write_bmp_rgba_file(file, rgba, width, height, stride_px, row,
                             row_size, image_size);
    if (fclose(file) != 0) ok = false;
    free(row);
    return ok;
}

bool sc3k_save_bmp_rgba(const char *path, const uint32_t *rgba, int width,
                        int height, int stride_px)
{
    size_t row_size, image_size;
    unsigned char *row;
    FILE *file;
    bool ok;

    if (!path) return false;
    row = bmp_rgba_row(rgba, width, height, stride_px, &row_size, &image_size);
    if (!row) return false;
    file = fopen(path, "wb");
    if (!file) { free(row); return false; }
    ok = write_bmp_rgba_file(file, rgba, width, height, stride_px, row,
                             row_size, image_size);
    if (fclose(file) != 0) ok = false;
    free(row);
    return ok;
}

sc3k_platform_t *sc3k_platform_create(const char *title, int width, int height,
                                      bool headless)
{
    size_t bytes;
    sc3k_platform_t *plat;
    if (!framebuffer_size(width, height, &bytes))
        return NULL;
    plat = calloc(1, sizeof(*plat));
    if (!plat)
        return NULL;
    plat->framebuffer = calloc(1, bytes);
    if (!plat->framebuffer) {
        free(plat);
        return NULL;
    }
    plat->width = width;
    plat->height = height;
    plat->scale = 1.0f;
#if SC3K_HAS_SDL3
    plat->edge_pan_view = -1;
    if (!headless) {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
            goto fail;
        plat->sdl_initialized = true;
        if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            SDL_AudioSpec spec = { .format = SDL_AUDIO_S16, .channels = 2, .freq = 22050 };
            plat->audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
            if (plat->audio_stream)
                (void)SDL_ResumeAudioStreamDevice(plat->audio_stream);
        }
        plat->window = SDL_CreateWindow(title, width, height,
                                        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!plat->window)
            goto fail;
        plat->renderer = SDL_CreateRenderer(plat->window, NULL);
        if (!plat->renderer)
            goto fail;
        (void)sc3k_platform_set_vsync(plat, 1);
        int pw = 0, ph = 0;
        if (SDL_GetWindowSizeInPixels(plat->window, &pw, &ph) &&
            pw > 0 && ph > 0 && (pw != width || ph != height)) {
            if (!framebuffer_size(pw, ph, &bytes))
                goto fail;
            uint32_t *pixels = calloc(1, bytes);
            if (!pixels)
                goto fail;
            free(plat->framebuffer);
            plat->framebuffer = pixels;
            plat->width = pw;
            plat->height = ph;
        }
        refresh_display_scale(plat, NULL);
        if (!replace_streaming_texture(plat, plat->width, plat->height))
            goto fail;
    }
#else
    (void)title;
    (void)headless;
#endif
    return plat;
#if SC3K_HAS_SDL3
fail:
    sc3k_platform_destroy(plat);
    return NULL;
#endif
}

void sc3k_platform_destroy(sc3k_platform_t *plat)
{
    if (!plat)
        return;
#if SC3K_HAS_SDL3
    if (plat->audio_stream) SDL_DestroyAudioStream(plat->audio_stream);
    while (plat->gamepads) {
        sc3k_gamepad_t *next = plat->gamepads->next;
        SDL_CloseGamepad(plat->gamepads->pad);
        free(plat->gamepads);
        plat->gamepads = next;
    }
    if (plat->texture) SDL_DestroyTexture(plat->texture);
    if (plat->renderer) SDL_DestroyRenderer(plat->renderer);
    if (plat->window) SDL_DestroyWindow(plat->window);
    if (plat->sdl_initialized) SDL_Quit();
#endif
    free(plat->framebuffer);
    free(plat);
}

bool sc3k_platform_audio_push(sc3k_platform_t *plat, const int16_t *stereo_i16, size_t frames)
{
#if SC3K_HAS_SDL3
    if (!plat || !stereo_i16 || !frames || !plat->audio_stream) return true;
    if (frames > (size_t)INT_MAX / (2 * sizeof(*stereo_i16))) return false;
    return SDL_PutAudioStreamData(plat->audio_stream, stereo_i16,
                                  (int)(frames * 2 * sizeof(*stereo_i16)));
#else
    (void)plat; (void)stereo_i16; (void)frames;
    return true;
#endif
}

int sc3k_platform_audio_queued_frames(const sc3k_platform_t *plat)
{
#if SC3K_HAS_SDL3
    if (!plat || !plat->audio_stream) return -1;
    int bytes = SDL_GetAudioStreamQueued(plat->audio_stream);
    return bytes < 0 ? -1 : bytes / 4;
#else
    (void)plat;
    return -1;
#endif
}

bool sc3k_platform_set_vsync(sc3k_platform_t *plat, int mode)
{
#if SC3K_HAS_SDL3
    if (!plat || !plat->renderer) return false;
    if (mode == 0) {
        if (!SDL_SetRenderVSync(plat->renderer, SDL_RENDERER_VSYNC_DISABLED))
            return false;
        plat->vsync_enabled = false;
    } else {
        if (!SDL_SetRenderVSync(plat->renderer, SDL_RENDERER_VSYNC_ADAPTIVE) &&
            !SDL_SetRenderVSync(plat->renderer, 1))
            return false;
        int v = 0;
        plat->vsync_enabled = !SDL_GetRenderVSync(plat->renderer, &v) || v != 0;
    }
    return true;
#else
    (void)plat; (void)mode;
    return false;
#endif
}

bool sc3k_platform_vsync_enabled(const sc3k_platform_t *plat)
{
#if SC3K_HAS_SDL3
    return plat && plat->vsync_enabled;
#else
    (void)plat;
    return false;
#endif
}

void sc3k_render_invalidate_cmd(
    sc3k_render_ctx_t *ctx, const sc3k_city_state_t *city, const sc3k_world_meta_t *meta,
    const sc3k_tool_command_t *cmd, uint16_t prev_map_size, const uint64_t prev_dirty[4])
{
    if (!ctx || !city || !meta || !cmd) return;
    if (cmd->cmd_kind == SC3K_CMD_UNDO_LAST || cmd->cmd_kind == SC3K_CMD_TERRAFORM ||
        cmd->cmd_kind == SC3K_CMD_STAMP_BLUEPRINT || cmd->cmd_kind == SC3K_CMD_COMMIT_GHOSTS ||
        meta->active_map_size != prev_map_size) {
        sc3k_render_invalidate_all(ctx);
        return;
    }

    uint64_t touched[4] = {0};
    int n = meta->active_map_size;
    if (n > SC3K_MAX_SIZE) n = SC3K_MAX_SIZE;
    if (n > 0) {
        int x0 = (cmd->start_x < cmd->end_x ? cmd->start_x : cmd->end_x) - 2;
        int z0 = (cmd->start_y < cmd->end_y ? cmd->start_y : cmd->end_y) - 2;
        int x1 = (cmd->start_x > cmd->end_x ? cmd->start_x : cmd->end_x) + 4;
        int z1 = (cmd->start_y > cmd->end_y ? cmd->start_y : cmd->end_y) + 4;
        if (x0 < 0) x0 = 0;
        if (z0 < 0) z0 = 0;
        if (x1 >= n) x1 = n - 1;
        if (z1 >= n) z1 = n - 1;
        if (x0 <= x1 && z0 <= z1) {
            for (int cz = z0 / SC3K_CHUNK_SIZE; cz <= z1 / SC3K_CHUNK_SIZE; ++cz) {
                for (int cx = x0 / SC3K_CHUNK_SIZE; cx <= x1 / SC3K_CHUNK_SIZE; ++cx) {
                    int idx = cz * SC3K_GRID_CHUNKS + cx;
                    touched[idx / 64] |= UINT64_C(1) << (idx % 64);
                }
            }
        }
    }
    for (size_t i = 0; i < 4; ++i)
        touched[i] |= city->chunk_dirty_bits[i] & ~(prev_dirty ? prev_dirty[i] : UINT64_C(0));
    sc3k_render_invalidate_chunks(ctx, touched, meta->active_map_size, false);
}

uint32_t *sc3k_platform_framebuffer(sc3k_platform_t *plat, int *out_w, int *out_h)
{
    if (out_w) *out_w = plat ? plat->width : 0;
    if (out_h) *out_h = plat ? plat->height : 0;
    return plat ? plat->framebuffer : NULL;
}

float sc3k_platform_display_scale(const sc3k_platform_t *plat)
{
    return plat ? plat->scale : 1.0f;
}

#if SC3K_HAS_SDL3
static float clamp_map(float value)
{
    if (!(value >= 0.0f)) return 0.0f;
    if (value > 1024.0f) return 1024.0f;
    return value;
}

static void pan(sc3k_viewport_cam_t *cam, float dx, float dz)
{
    cam->cam_x = clamp_map(cam->cam_x + dx);
    cam->cam_z = clamp_map(cam->cam_z + dz);
}

static void zoom(sc3k_viewport_cam_t *cam, int delta)
{
    int value = (int)cam->zoom + delta;
    if (value < 0) value = 0;
    if (value > 4) value = 4;
    cam->zoom = (uint8_t)value;
}

static void rotate(sc3k_viewport_cam_t *cam, int delta)
{
    cam->rot = (uint8_t)(((int)cam->rot + delta + 4) & 3);
}

static bool resize_framebuffer(sc3k_platform_t *plat, int width, int height)
{
    size_t bytes;
    uint32_t *pixels;
    if (!framebuffer_size(width, height, &bytes))
        return false;
    pixels = calloc(1, bytes);
    if (!pixels)
        return false;
    if (!replace_streaming_texture(plat, width, height)) {
        free(pixels);
        return false;
    }
    free(plat->framebuffer);
    plat->framebuffer = pixels;
    plat->width = width;
    plat->height = height;
    return true;
}

static bool resize_for_window_event(sc3k_platform_t *plat, const SDL_WindowEvent *event,
                                    sc3k_render_ctx_t *render, sc3k_ui_state_t *ui)
{
    int pw = 0, ph = 0;
    if (!plat->window || !SDL_GetWindowSizeInPixels(plat->window, &pw, &ph) ||
        pw <= 0 || ph <= 0) {
        pw = event->data1;
        ph = event->data2;
    }
    if (pw <= 0 || ph <= 0 || (pw == plat->width && ph == plat->height))
        return true;
    if (!resize_framebuffer(plat, pw, ph))
        return false;
    if (render)
        sc3k_render_resize(render, plat->framebuffer, pw, ph);
    if (ui && ui->active_dialog != SC3K_DIALOG_NONE) {
        int span_x = pw - (pw < 680 ? pw : 680);
        int span_y = ph - (ph < 460 ? ph : 460);
        int max_x = span_x - span_x / 2, max_y = span_y - span_y / 2;
        if (ui->dialog_off_x < -(span_x / 2)) ui->dialog_off_x = -(span_x / 2);
        if (ui->dialog_off_x > max_x) ui->dialog_off_x = max_x;
        if (ui->dialog_off_y < -(span_y / 2)) ui->dialog_off_y = -(span_y / 2);
        if (ui->dialog_off_y > max_y) ui->dialog_off_y = max_y;
    }
    return true;
}

static void add_gamepad(sc3k_platform_t *plat, SDL_JoystickID id)
{
    sc3k_gamepad_t *entry;
    for (entry = plat->gamepads; entry; entry = entry->next)
        if (entry->id == id) return;
    entry = calloc(1, sizeof(*entry));
    if (!entry) return;
    entry->pad = SDL_OpenGamepad(id);
    if (!entry->pad) {
        free(entry);
        return;
    }
    entry->id = id;
    entry->next = plat->gamepads;
    plat->gamepads = entry;
}

static void remove_gamepad(sc3k_platform_t *plat, SDL_JoystickID id)
{
    sc3k_gamepad_t **link = &plat->gamepads;
    while (*link) {
        sc3k_gamepad_t *entry = *link;
        if (entry->id == id) {
            *link = entry->next;
            SDL_CloseGamepad(entry->pad);
            free(entry);
            return;
        }
        link = &entry->next;
    }
}

static sc3k_gamepad_t *find_gamepad(sc3k_platform_t *plat, SDL_JoystickID id)
{
    for (sc3k_gamepad_t *gp = plat->gamepads; gp; gp = gp->next)
        if (gp->id == id) return gp;
    return NULL;
}

static bool any_gamepad_radial(const sc3k_platform_t *plat)
{
    for (const sc3k_gamepad_t *gp = plat->gamepads; gp; gp = gp->next)
        if (gp->radial_trigger_down) return true;
    return false;
}

static void handle_key(sc3k_ui_state_t *ui, int view, SDL_Keycode key)
{
    sc3k_viewport_cam_t *cam = &ui->viewports[view == 1 && ui->split_layout != SC3K_SPLIT_NONE ? 1 : 0];
    uint32_t overlay = 0;
    switch (key) {
    case SDLK_ESCAPE: ui->quit_requested = true; break;
    case SDLK_W: case SDLK_UP: pan(cam, 0, -8); break;
    case SDLK_S: case SDLK_DOWN: pan(cam, 0, 8); break;
    case SDLK_A: case SDLK_LEFT: pan(cam, -8, 0); break;
    case SDLK_D: case SDLK_RIGHT: pan(cam, 8, 0); break;
    case SDLK_Q: rotate(cam, -1); break;
    case SDLK_E: rotate(cam, 1); break;
    case SDLK_EQUALS: zoom(cam, 1); break;
    case SDLK_MINUS: zoom(cam, -1); break;
    case SDLK_TAB: ui->split_layout = (sc3k_split_layout_t)((ui->split_layout + 1) % 3); break;
    case SDLK_G: overlay = SC3K_OVERLAY_GRID; break;
    case SDLK_C: overlay = SC3K_OVERLAY_CONTOURS; break;
    case SDLK_B: overlay = SC3K_OVERLAY_BORDERS; break;
    case SDLK_L: overlay = SC3K_OVERLAY_LAND_VALUE; break;
    case SDLK_P: overlay = SC3K_OVERLAY_POLLUTION; break;
    case SDLK_T: overlay = SC3K_OVERLAY_TRAFFIC; break;
    case SDLK_R: overlay = SC3K_OVERLAY_ROUTES; break;
    case SDLK_V: overlay = SC3K_OVERLAY_GHOSTS; break;
    default: break;
    }
    cam->overlay_mask ^= overlay;
}

static bool gamepad_button(sc3k_viewport_cam_t *cam, uint8_t button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: pan(cam, 0, -8); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: pan(cam, 0, 8); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: pan(cam, -8, 0); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: pan(cam, 8, 0); break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: rotate(cam, -1); break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: rotate(cam, 1); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: zoom(cam, 1); break;
    case SDL_GAMEPAD_BUTTON_EAST: zoom(cam, -1); break;
    default: return false;
    }
    return true;
}
#endif

bool sc3k_platform_poll_basic(sc3k_platform_t *plat, sc3k_ui_state_t *ui)
{
    if (!plat || !ui) return false;
#if SC3K_HAS_SDL3
    if (plat->sdl_initialized) {
        SDL_Event event;
        sc3k_viewport_cam_t *cam = &ui->viewports[0];
        while (SDL_PollEvent(&event)) {
            bool converted = SDL_ConvertEventToRenderCoordinates(plat->renderer, &event);
            switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: ui->quit_requested = true; break;
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                if (!resize_for_window_event(plat, &event.window, NULL, ui)) return false;
                break;
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                refresh_display_scale(plat, ui);
                break;
            case SDL_EVENT_RENDER_DEVICE_RESET:
                if (!replace_streaming_texture(plat, plat->width, plat->height)) return false;
                break;
            case SDL_EVENT_KEY_DOWN: handle_key(ui, 0, event.key.key); break;
            case SDL_EVENT_MOUSE_MOTION:
                if (event.motion.state & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK))
                    pan(cam, -event.motion.xrel, -event.motion.yrel);
                break;
            case SDL_EVENT_MOUSE_WHEEL: {
                if (ui->active_dialog != SC3K_DIALOG_NONE || event.wheel.y == 0.0f) break;
                int step = wheel_zoom_step(plat, &event.wheel);
                if (step) zoom(cam, step);
                break;
            }
            case SDL_EVENT_FINGER_MOTION:
                pan(cam, -event.tfinger.dx * (converted ? 1.0f : (float)plat->width),
                    -event.tfinger.dy * (converted ? 1.0f : (float)plat->height));
                break;
            case SDL_EVENT_GAMEPAD_ADDED: add_gamepad(plat, event.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED: remove_gamepad(plat, event.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: (void)gamepad_button(cam, event.gbutton.button); break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (event.gaxis.value > 8000 || event.gaxis.value < -8000) {
                    float movement = (float)event.gaxis.value / 32768.0f * 8.0f;
                    if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) pan(cam, movement, 0);
                    if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) pan(cam, 0, movement);
                }
                break;
            default: break;
            }
        }
    }
#endif
    return !ui->quit_requested;
}

#if SC3K_HAS_SDL3
static bool ui_modal_open(const sc3k_ui_state_t *ui)
{
    return ui->ctrl.menu_open || ui->ctrl.attach_open || ui->ctrl.radial_open ||
           ui->ctrl.query_popup_open || ui->active_dialog != SC3K_DIALOG_NONE;
}

static void sync_text_input(sc3k_platform_t *plat, const sc3k_ui_state_t *ui)
{
    bool active = sc3k_ui_dialog_text_active(ui);
    if (!plat->window || active == plat->text_input_active) return;
    if (active ? SDL_StartTextInput(plat->window) : SDL_StopTextInput(plat->window))
        plat->text_input_active = active;
}

static void sync_local_cursor(const sc3k_platform_t *plat, sc3k_ui_state_t *ui, const sc3k_input_state_t *input)
{
    if (!ui || !input) return;
    ui->local_cursor_view = 0;
    if (ui->split_layout != SC3K_SPLIT_NONE) {
        if (input->dragging)
            ui->local_cursor_view = (input->active_device != SC3K_INPUT_GAMEPAD && plat && plat->drag_view == 1) ? 1 : 0;
        else if (plat && plat->active_view == 1)
            ui->local_cursor_view = 1;
    }
    ui->local_cursor_x = input->cursor_x;
    ui->local_cursor_y = input->cursor_y;
    ui->local_dragging = input->dragging;
    ui->local_drag_start_x = input->anchor_start_x;
    ui->local_drag_start_y = input->anchor_start_y;
    ui->local_drag_end_x = input->anchor_end_x;
    ui->local_drag_end_y = input->anchor_end_y;
    ui->local_drag_cmd_kind = input->cmd_kind;
    ui->local_tool_modifiers = input->modifiers;
    ui->local_cursor_active = !ui_modal_open(ui);
}

static void emit_edit(sc3k_poll_edit_t *out_edits, size_t max_edits, size_t *count,
                      sc3k_poll_edit_t edit)
{
    if (out_edits && edit.kind != SC3K_POLL_EDIT_NONE && *count < max_edits)
        out_edits[(*count)++] = edit;
}

static sc3k_viewport_cam_t *pointer_camera(sc3k_ui_state_t *ui, const sc3k_platform_t *plat,
                                           float x, float y)
{
    bool second = (ui->split_layout == SC3K_SPLIT_VERTICAL && x >= plat->width / 2) ||
                  (ui->split_layout == SC3K_SPLIT_HORIZONTAL && y >= plat->height / 2);
    return &ui->viewports[second];
}

static void pan_screen(sc3k_viewport_cam_t *cam, float dx, float dy)
{
    float tile_width = (float)(8 << cam->zoom);
    float x = (dx - 2.0f * dy) / tile_width;
    float z = (-dx - 2.0f * dy) / tile_width;
    switch (cam->rot & 3) {
    case 1: pan(cam, z, -x); break;
    case 2: pan(cam, -x, -z); break;
    case 3: pan(cam, -z, x); break;
    default: pan(cam, x, z); break;
    }
}

static void update_shift_modifier(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                                  sc3k_input_state_t *input, SDL_Keycode key, bool down)
{
    bool changed = false;
    uint8_t bit = key == SDLK_LSHIFT ? 1u : key == SDLK_RSHIFT ? 2u : 0u;
    if (!bit) return;
    uint8_t prev = plat->shift_held_mask;
    if (down) plat->shift_held_mask |= bit;
    else plat->shift_held_mask &= (uint8_t)~bit;
    if (!input) return;
    if (plat->shift_held_mask && !prev) {
        changed = !(input->modifiers & SC3K_MOD_AXIS_SNAP);
        input->modifiers |= SC3K_MOD_AXIS_SNAP;
    } else if (!plat->shift_held_mask && prev) {
        changed = (input->modifiers & SC3K_MOD_AXIS_SNAP) != 0;
        input->modifiers &= (uint8_t)~SC3K_MOD_AXIS_SNAP;
    }
    if (changed && input->dragging) {
        input->anchor_end_x = input->cursor_x;
        input->anchor_end_y = input->cursor_y;
        if (input->modifiers & SC3K_MOD_AXIS_SNAP)
            sc3k_input_snap_iso(input->anchor_start_x, input->anchor_start_y,
                                &input->anchor_end_x, &input->anchor_end_y);
        if (ui) sync_local_cursor(plat, ui, input);
    }
}

static bool point_over_hud(const sc3k_ui_state_t *ui, const sc3k_platform_t *plat, int sx, int sy)
{
    if (!ui || !plat || !ui->show_debug_hud) return false;
    return sc3k_ui_point_over_hud(ui, plat->width, plat->height, sx, sy);
}

static bool try_place_dispatch(sc3k_ui_state_t *ui, const sc3k_render_ctx_t *render,
                               const sc3k_city_state_t *city, int sx, int sy)
{
    uint16_t x, y;
    int view;
    if (!ui->dispatch_arm_kind || !render || !city ||
        !sc3k_render_screen_to_tile(render, city, ui, sx, sy, &x, &y, &view)) return false;
    if (ui->sim_ext && ui->net_multiplayer) {
        if (ui->net_client) {
            snprintf(ui->dialog_status_msg, sizeof ui->dialog_status_msg, "HOST ONLY IN MULTIPLAYER");
            ui->dispatch_arm_kind = 0;
            return true;
        }
        sc3k_net_sim_ext_act_t act = { .op = SC3K_EXT_ACT_DISPATCH, .arg0 = ui->dispatch_arm_kind, .x = x, .y = y };
        if (!sc3k_ui_push_mp_ext(ui, &act)) {
            snprintf(ui->dialog_status_msg, sizeof(ui->dialog_status_msg), "ACTION QUEUE FULL");
            return true;
        }
    } else if (ui->sim_ext) sc3k_sim_ext_place_dispatch(ui->sim_ext, ui->dispatch_arm_kind, x, y);
    sc3k_ui_push_sfx(ui, ui->dispatch_arm_kind == 1 ? SC3K_SFX_DISPATCH_FIRE : SC3K_SFX_DISPATCH_POLICE);
    ui->dispatch_arm_kind = 0;
    return true;
}

static void cancel_active_drag(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                               sc3k_input_state_t *input)
{
    plat->mouse_dragging = false;
    plat->has_drag_gamepad = false;
    plat->touch_count = 0;
    plat->touch_panning = false;
    if (input) {
        input->dragging = false;
        input->touch_has_anchors = false;
    }
    ui->local_dragging = false;
    if (ui_modal_open(ui)) ui->local_cursor_active = false;
}

static void apply_pending_ui_tool(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                                  sc3k_input_state_t *input, sc3k_tool_command_t *cmd)
{
    if (!ui->ctrl.tool_selection_pending) return;
    ui->ctrl.tool_selection_pending = false;
    if (ui->ctrl.active_tool_cmd == SC3K_CMD_UNDO_LAST) {
        cmd->cmd_kind = SC3K_CMD_UNDO_LAST;
        cmd->player_slot = view_player_slot(ui, active_view_for_ui(plat, ui), input);
    } else if (input) {
        input->cmd_kind = ui->ctrl.active_tool_cmd;
        input->tool_subtype = ui->ctrl.active_tool_subtype;
        ui->local_drag_cmd_kind = input->cmd_kind;
        cancel_active_drag(plat, ui, input);
    }
}

static sc3k_world_meta_t *editable_meta_for_ui(const sc3k_ui_state_t *ui, sc3k_world_meta_t *meta)
{
    return (ui && ui->net_multiplayer && !ui->net_client && ui->sim_paused) ? NULL : meta;
}

static void interactive_key(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                            sc3k_input_state_t *input, sc3k_city_state_t *city,
                            sc3k_world_meta_t *meta, const SDL_KeyboardEvent *key,
                            sc3k_tool_command_t *cmd, bool block_ui_mutate)
{
    int active_view = active_view_for_ui(plat, ui);
    sc3k_ui_event_t ev = { .source_device = SC3K_INPUT_MOUSE_KB };

    if (input && !input->dragging)
        input->player_slot = view_player_slot(ui, active_view, input);
    switch (key->key) {
    case SDLK_HOME: {
        if (key->repeat || ui_modal_open(ui)) return;
        float n = (float)(meta && meta->active_map_size ? meta->active_map_size : 1024);
        ui->cam_glide_x[active_view] = ui->cam_glide_z[active_view] = n * 0.5f;
        ui->cam_vel_x[active_view] = ui->cam_vel_z[active_view] = 0.0f;
        ui->cam_glide_active[active_view] = true;
        return;
    }
    case SDLK_F6:
        if (!key->repeat && !ui_modal_open(ui)) {
            ui->edge_pan_enabled = !ui->edge_pan_enabled;
            snprintf(ui->toast_msg, sizeof(ui->toast_msg), "EDGE PAN %s", ui->edge_pan_enabled ? "ON" : "OFF");
            ui->toast_ttl_ms = 2200;
        }
        return;
    case SDLK_ESCAPE:
        if (key->repeat) return;
        if (ui->ctrl.attach_open || ui->ctrl.radial_open || ui->ctrl.menu_open) {
            ev.kind = SC3K_UI_EV_BACK;
            break;
        }
        if (ui->ctrl.query_popup_open) {
            ui->ctrl.query_popup_open = false;
            return;
        }
        if (ui->ctrl.active_drawer >= 0) {
            ui->ctrl.active_drawer = -1;
            return;
        }
        if (ui->ctrl.query_mode) {
            ui->ctrl.query_mode = false;
            return;
        }
        ui->quit_requested = true;
        return;
    case SDLK_F1:
        if (!key->repeat) {
            ui->show_debug_hud = !ui->show_debug_hud;
            if (!ui->show_debug_hud) {
                ui->ctrl.menu_open = false;
                ui->ctrl.attach_open = false;
                ui->ctrl.radial_open = false;
                if (input) input->radial_open = false;
            }
        }
        return;
    case SDLK_M: case SDLK_F2:
        if (key->repeat) return;
        ui->show_debug_hud = true;
        ev.kind = SC3K_UI_EV_OPEN_MENU;
        break;
    case SDLK_F3:
        if (!key->repeat && !ui->net_multiplayer && !ui->ctrl.attach_open) {
            sc3k_ui_attach_open(ui, 1);
            cancel_active_drag(plat, ui, input);
            ui->ctrl.radial_open = false;
            if (input) input->radial_open = false;
            ui->show_debug_hud = true;
        }
        return;
    case SDLK_SPACE:
        if (!key->repeat && !ui->net_client) {
            ui->sim_paused = !ui->sim_paused;
            if (ui->net_multiplayer && ui->sim_paused)
                cancel_active_drag(plat, ui, input);
        }
        return;
    case SDLK_1: case SDLK_2: case SDLK_3:
        if (!ui->net_client) {
            ui->sim_speed = (uint8_t)(key->key - SDLK_1 + 1);
            ui->sim_paused = false;
        }
        return;
    case SDLK_PERIOD: if (!key->repeat && !ui->net_client) ui->sim_single_step = true; return;
    default:
        if (ui->ctrl.menu_open || ui->ctrl.attach_open) {
            switch (key->key) {
            case SDLK_UP: ev.kind = SC3K_UI_EV_NAV_UP; break;
            case SDLK_DOWN: ev.kind = SC3K_UI_EV_NAV_DOWN; break;
            case SDLK_LEFT: ev.kind = SC3K_UI_EV_NAV_LEFT; break;
            case SDLK_RIGHT: ev.kind = SC3K_UI_EV_NAV_RIGHT; break;
            case SDLK_RETURN: if (key->repeat) return; ev.kind = SC3K_UI_EV_ACCEPT; break;
            case SDLK_LEFTBRACKET: ev.kind = SC3K_UI_EV_TAB_PREV; break;
            case SDLK_RIGHTBRACKET: ev.kind = SC3K_UI_EV_TAB_NEXT; break;
            default: return;
            }
            break;
        }
        if (ui->ctrl.radial_open || (input && input->radial_open)) return;

        switch (key->key) {
        case SDLK_W: case SDLK_UP: case SDLK_S: case SDLK_DOWN:
        case SDLK_A: case SDLK_LEFT: case SDLK_D: case SDLK_RIGHT: return;
        case SDLK_U:
            if (!key->repeat) {
                ui->viewports[0].overlay_mask ^= SC3K_OVERLAY_UNDERGROUND;
                sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
            }
            break;
        case SDLK_4:
            if (key->repeat) break;
            if (input) {
                cancel_active_drag(plat, ui, input);
                input->cmd_kind = SC3K_CMD_BUILD_LINE;
                input->tool_subtype = SC3K_ROAD_STREET;
                ui->local_drag_cmd_kind = input->cmd_kind;
            }
            break;
        case SDLK_5: case SDLK_6: case SDLK_7:
            if (key->repeat) break;
            if (input) {
                cancel_active_drag(plat, ui, input);
                input->cmd_kind = SC3K_CMD_PAINT_RECT;
                input->tool_subtype = (uint16_t)(key->key - SDLK_5 + 1);
                ui->local_drag_cmd_kind = input->cmd_kind;
            }
            break;
        case SDLK_8:
            if (key->repeat) break;
            if (input) {
                cancel_active_drag(plat, ui, input);
                input->cmd_kind = SC3K_CMD_BULLDOZE_RECT;
                input->tool_subtype = 0;
                ui->local_drag_cmd_kind = input->cmd_kind;
            }
            break;
        case SDLK_Z:
            if (!key->repeat) {
                cmd->cmd_kind = SC3K_CMD_UNDO_LAST;
                cmd->player_slot = view_player_slot(ui, active_view, input);
            }
            break;
        case SDLK_I:
            if (key->repeat) break;
            if (input && ui->local_cursor_active && sc3k_input_pipette(input, city, input->cursor_x, input->cursor_y)) {
                cancel_active_drag(plat, ui, input);
                ui->local_drag_cmd_kind = input->cmd_kind;
            }
            break;
        default:
            if (!key->repeat || key->key == SDLK_EQUALS || key->key == SDLK_MINUS ||
                key->key == SDLK_Q || key->key == SDLK_E) handle_key(ui, active_view, key->key);
            break;
        }
        return;
    }

    if (sc3k_ui_handle_event(ui, block_ui_mutate ? NULL : city,
                             block_ui_mutate ? NULL : editable_meta_for_ui(ui, meta),
                             cmd, &ev, plat->width, plat->height) &&
        cmd->cmd_kind == 0)
        apply_pending_ui_tool(plat, ui, input, cmd);
    if (ui->ctrl.menu_open || ui->ctrl.attach_open) {
        ui->ctrl.radial_open = false;
        if (input) input->radial_open = false;
    }
    if (ui_modal_open(ui)) cancel_active_drag(plat, ui, input);
    if (ev.kind == SC3K_UI_EV_BACK && input && !ui->ctrl.radial_open)
        input->radial_open = false;
}

static void interactive_gamepad_button(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                                       sc3k_input_state_t *input, sc3k_city_state_t *city,
                                       sc3k_world_meta_t *meta, SDL_JoystickID which, uint8_t button,
                                       sc3k_tool_command_t *cmd, bool block_ui_mutate)
{
    sc3k_ui_event_t ev = { .source_device = SC3K_INPUT_GAMEPAD };
    sc3k_input_event_t world_ev = { .kind = SC3K_EV_GAMEPAD_DPAD_STEP };
    sc3k_viewport_cam_t *cam = &ui->viewports[0];

    if (button == SDL_GAMEPAD_BUTTON_START) {
        ui->show_debug_hud = true;
        ev.kind = SC3K_UI_EV_OPEN_MENU;
    } else if (ui->ctrl.menu_open || ui->ctrl.attach_open) {
        if (block_ui_mutate && button != SDL_GAMEPAD_BUTTON_EAST) return;
        switch (button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: ev.kind = SC3K_UI_EV_NAV_UP; break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: ev.kind = SC3K_UI_EV_NAV_DOWN; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: ev.kind = SC3K_UI_EV_NAV_LEFT; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: ev.kind = SC3K_UI_EV_NAV_RIGHT; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: ev.kind = SC3K_UI_EV_ACCEPT; break;
        case SDL_GAMEPAD_BUTTON_EAST: ev.kind = SC3K_UI_EV_BACK; break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: ev.kind = SC3K_UI_EV_TAB_PREV; break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: ev.kind = SC3K_UI_EV_TAB_NEXT; break;
        default: return;
        }
    } else if (ui->ctrl.query_popup_open &&
               (button == SDL_GAMEPAD_BUTTON_EAST || button == SDL_GAMEPAD_BUTTON_SOUTH)) {
        ev.kind = SC3K_UI_EV_BACK;
    } else {
        if (input && input->radial_open) {
            world_ev.kind = SC3K_EV_GAMEPAD_RADIAL_PICK;
            switch (button) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP: world_ev.a = 0; break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: world_ev.a = 1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: world_ev.a = 2; break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: world_ev.a = 3; break;
            case SDL_GAMEPAD_BUTTON_WEST: world_ev.a = 4; break;
            case SDL_GAMEPAD_BUTTON_SOUTH: world_ev.a = 5; break;
            case SDL_GAMEPAD_BUTTON_NORTH: world_ev.a = 6; break;
            default: return;
            }
            cancel_active_drag(plat, ui, input);
        } else {
            bool foreign_drag = input && input->dragging &&
                !(input->active_device == SC3K_INPUT_GAMEPAD && plat->has_drag_gamepad &&
                  which == plat->drag_gamepad);
            switch (button) {
            case SDL_GAMEPAD_BUTTON_DPAD_UP: if (foreign_drag) return; world_ev.b = -1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_DOWN: if (foreign_drag) return; world_ev.b = 1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_LEFT: if (foreign_drag) return; world_ev.a = -1; break;
            case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: if (foreign_drag) return; world_ev.a = 1; break;
            case SDL_GAMEPAD_BUTTON_SOUTH:
                if (!input) {
                    plat->active_view = 0;
                    (void)gamepad_button(cam, button);
                    return;
                }
                if (input->dragging) return;
                plat->mouse_dragging = false;
                plat->touch_count = 0;
                plat->touch_panning = false;
                input->touch_has_anchors = false;
                plat->drag_gamepad = which;
                plat->has_drag_gamepad = true;
                world_ev.kind = SC3K_EV_GAMEPAD_CONFIRM;
                world_ev.a = 1;
                break;
            case SDL_GAMEPAD_BUTTON_WEST:
                if (foreign_drag) return;
                plat->active_view = 0;
                if (input) input->player_slot = view_player_slot(ui, 0, input);
                zoom(cam, 1);
                return;
            default:
                if (foreign_drag) return;
                if (gamepad_button(cam, button)) {
                    plat->active_view = 0;
                    if (input) input->player_slot = view_player_slot(ui, 0, input);
                }
                return;
            }
        }
        plat->active_view = 0;
        if (input) {
            input->player_slot = view_player_slot(ui, 0, input);
            sc3k_input_feed_event(input, &world_ev, city, cmd);
            if (world_ev.kind == SC3K_EV_GAMEPAD_RADIAL_PICK)
                ui->local_drag_cmd_kind = input->cmd_kind;
            ui->ctrl.radial_open = input->radial_open;
            sync_local_cursor(plat, ui, input);
        } else {
            (void)gamepad_button(cam, button);
        }
        return;
    }
    plat->active_view = 0;
    if (input && !input->dragging)
        input->player_slot = view_player_slot(ui, 0, input);
    sc3k_ui_handle_event(ui, city, editable_meta_for_ui(ui, meta), cmd, &ev, plat->width, plat->height);
    if (ui->ctrl.menu_open || ui->ctrl.attach_open) {
        ui->ctrl.radial_open = false;
        if (input) input->radial_open = false;
    }
    if (ui_modal_open(ui)) {
        cancel_active_drag(plat, ui, input);
        if (input) input->player_slot = view_player_slot(ui, 0, input);
    }
}
typedef struct {
    sc3k_viewport_cam_t viewports[2];
    sc3k_split_layout_t split;
    int width, height;
} view_snapshot_t;

static view_snapshot_t capture_view(const sc3k_ui_state_t *ui, const sc3k_platform_t *plat)
{
    view_snapshot_t snapshot = { .viewports = { ui->viewports[0], ui->viewports[1] },
                                 .split = ui->split_layout,
                                 .width = plat->width, .height = plat->height };
    return snapshot;
}

static bool cam_moved(const sc3k_viewport_cam_t *a, const sc3k_viewport_cam_t *b)
{
    return a->cam_x != b->cam_x || a->cam_z != b->cam_z ||
           a->zoom != b->zoom || a->rot != b->rot;
}

static bool view_changed(const view_snapshot_t *before, const sc3k_ui_state_t *ui,
                         const sc3k_platform_t *plat)
{
    return before->split != ui->split_layout || before->width != plat->width ||
           before->height != plat->height || cam_moved(&before->viewports[0], &ui->viewports[0]) ||
           cam_moved(&before->viewports[1], &ui->viewports[1]);
}

static void refresh_mouse_cursor(sc3k_platform_t *plat, sc3k_ui_state_t *ui,
                                 sc3k_input_state_t *input, sc3k_render_ctx_t *render,
                                 const sc3k_city_state_t *city, bool from_mouse)
{
    if (!plat->has_mouse || !input || !render || !city) return;
    bool is_mouse_drag = plat->mouse_dragging && input->dragging &&
                         input->active_device == SC3K_INPUT_MOUSE_KB;
    if ((input->dragging && !is_mouse_drag) ||
        (!from_mouse && input->active_device != SC3K_INPUT_MOUSE_KB)) return;
    uint16_t x, y;
    int view;
    bool over_hud = ui_modal_open(ui) || point_over_hud(ui, plat, plat->mouse_x, plat->mouse_y);
    if (!over_hud && sc3k_render_screen_to_tile(render, city, ui, plat->mouse_x, plat->mouse_y, &x, &y, &view)) {
        if (!is_mouse_drag || view == plat->drag_view) {
            int slot_view = is_mouse_drag ? plat->drag_view : view;
            if (!is_mouse_drag && !plat->pan_btn_mask)
                plat->active_view = view;
            input->player_slot = view_player_slot(ui, slot_view, input);
            sc3k_input_event_t ev = { .kind = SC3K_EV_MOUSE_MOVE, .a = x, .b = y };
            sc3k_input_feed_event(input, &ev, city, NULL);
            sync_local_cursor(plat, ui, input);
        }
    } else if (!is_mouse_drag) {
        ui->local_cursor_active = false;
    }
}

static float normalize_stick_axis(Sint16 value)
{
    float mag = (fabsf((float)value) - 8000.0f) / (32767.0f - 8000.0f);
    if (mag <= 0.0f) return 0.0f;
    if (mag > 1.0f) mag = 1.0f;
    float curved = mag * mag;
    return value < 0 ? -curved : curved;
}

static void resync_gamepad_sticks(sc3k_platform_t *plat)
{
    for (sc3k_gamepad_t *gp = plat->gamepads; gp; gp = gp->next) {
        if (!gp->pad) continue;
        gp->stick_x = normalize_stick_axis(SDL_GetGamepadAxis(gp->pad, SDL_GAMEPAD_AXIS_LEFTX));
        gp->stick_y = normalize_stick_axis(SDL_GetGamepadAxis(gp->pad, SDL_GAMEPAD_AXIS_LEFTY));
    }
}

static bool poll_interactive(
    sc3k_platform_t *plat, sc3k_ui_state_t *ui, sc3k_input_state_t *input,
    sc3k_render_ctx_t *render, sc3k_city_state_t *city, sc3k_world_meta_t *meta,
    sc3k_poll_edit_t *out_edits, size_t max_edits, size_t *out_edit_count, bool worker_busy)
{
    size_t count = 0;
    bool block_ui_mutate = worker_busy;
    SDL_Event event;
    const sc3k_world_meta_t *saved_ui_meta = ui->world_meta;
    if (meta) ui->world_meta = meta;
    sync_text_input(plat, ui);
    while (plat->sdl_initialized && !ui->quit_requested &&
           (!out_edits || count < max_edits) && SDL_PollEvent(&event)) {
        bool converted = SDL_ConvertEventToRenderCoordinates(plat->renderer, &event);
        ui->last_meta_edit.kind = SC3K_POLL_EDIT_NONE;
        uint16_t prev_map_size = meta ? meta->active_map_size : 0;
        bool modal_was_open = ui_modal_open(ui);
        bool hud_was_visible = ui->show_debug_hud;
        view_snapshot_t before = capture_view(ui, plat);
        bool force_mouse_refresh = false;
        bool refresh_from_mouse = false;
        sc3k_tool_command_t cmd = {0};
        sc3k_input_event_t world_ev = {0};
        bool feed_input = false;
        bool clear_cursor = false;
        int view = 0;
        uint16_t x, y;

        switch (event.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: ui->quit_requested = true; break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            plat->has_mouse = false;
            ui->ctrl.has_hover = false;
            if (!input || !input->dragging) clear_cursor = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_HIDDEN:
        case SDL_EVENT_WINDOW_MINIMIZED:
            plat->window_unfocused = true;
            plat->has_mouse = false;
            ui->ctrl.has_hover = false;
            plat->mid_btn_down = false;
            plat->mid_drag_dist = 0.0f;
            plat->pan_btn_mask = 0;
            plat->touch_count = 0;
            plat->touch_panning = false;
            plat->mouse_dragging = false;
            plat->minimap_dragging = false;
            plat->has_drag_gamepad = false;
            plat->last_pan_ns = 0;
            plat->kb_vel_x = 0.0f;
            plat->kb_vel_y = 0.0f;
            plat->edge_pan_view = -1;
            plat->mouse_moved_since_focus = false;
            plat->radial_trigger_down = false;
            for (sc3k_gamepad_t *gp = plat->gamepads; gp; gp = gp->next) {
                gp->stick_x = 0.0f;
                gp->stick_y = 0.0f;
                gp->radial_trigger_down = false;
            }
            if (input) {
                input->dragging = false;
                input->touch_has_anchors = false;
                input->radial_open = false;
                if (plat->shift_held_mask) {
                    input->modifiers &= (uint8_t)~SC3K_MOD_AXIS_SNAP;
                    plat->shift_held_mask = 0;
                }
            } else {
                plat->shift_held_mask = 0;
            }
            ui->ctrl.radial_open = false;
            ui->local_dragging = false;
            clear_cursor = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            if (plat->window_unfocused)
                plat->last_pan_ns = 0;
            plat->window_unfocused = false;
            resync_gamepad_sticks(plat);
            break;
        case SDL_EVENT_WINDOW_SHOWN:
        case SDL_EVENT_WINDOW_RESTORED:
            if (!plat->window || SDL_GetKeyboardFocus() == plat->window) {
                if (plat->window_unfocused)
                    plat->last_pan_ns = 0;
                plat->window_unfocused = false;
                resync_gamepad_sticks(plat);
            }
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            if (!resize_for_window_event(plat, &event.window, render, ui)) {
                ui->world_meta = saved_ui_meta;
                return false;
            }
            break;
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
            refresh_display_scale(plat, ui);
            break;
        case SDL_EVENT_RENDER_DEVICE_RESET:
            if (!replace_streaming_texture(plat, plat->width, plat->height)) {
                ui->world_meta = saved_ui_meta;
                return false;
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (sc3k_ui_dialog_text_active(ui)) {
                if (event.key.key == SDLK_BACKSPACE) sc3k_ui_dialog_handle_text(ui, NULL, true, false);
                else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
                    if (sc3k_ui_dialog_handle_text(ui, NULL, false, true) && ui->active_dialog == SC3K_DIALOG_CHEAT) {
                        if (ui->net_multiplayer) {
                            snprintf(ui->dialog_status_msg, sizeof(ui->dialog_status_msg), "CHEATS DISABLED IN MULTIPLAYER");
                            sc3k_ui_push_sfx(ui, SC3K_SFX_ERROR);
                        } else ui->pending_action = SC3K_UI_ACT_RUN_CHEAT;
                    }
                }
                else if (event.key.key == SDLK_ESCAPE) sc3k_ui_dialog_close(ui);
                break;
            }
            if (!event.key.repeat) {
                bool ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;
                bool alt = (event.key.mod & SDL_KMOD_ALT) != 0;
                bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
                sc3k_dialog_id_t dialog = SC3K_DIALOG_NONE;
                if (ctrl && !alt && event.key.key == SDLK_Z && !ui_modal_open(ui) && !ui->net_multiplayer) {
                    cmd.cmd_kind = SC3K_CMD_UNDO_LAST;
                    cmd.player_slot = view_player_slot(ui, active_view_for_ui(plat, ui), input);
                    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "UNDID LAST ACTION");
                    ui->toast_ttl_ms = 2000;
                    sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
                    break;
                }
                if (event.key.key == SDLK_F7 && !ui_modal_open(ui) && !ui->net_multiplayer) {
                    ui->autosave_enabled = !ui->autosave_enabled;
                    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "%s", ui->autosave_enabled ? "AUTOSAVE ON (5 YR)" : "AUTOSAVE OFF");
                    ui->toast_ttl_ms = 2500;
                    sc3k_ui_push_sfx(ui, SC3K_SFX_CHECKBOX);
                    break;
                }
                if (event.key.key == SDLK_F12 && !ui_modal_open(ui)) {
                    ui->pending_action = SC3K_UI_ACT_SNAPSHOT;
                    sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
                    break;
                }
                if (event.key.key == SDLK_F4 && !ui_modal_open(ui) && !ui->net_multiplayer && meta) {
                    meta->players[0].auto_bulldoze = meta->players[0].auto_bulldoze ? 0u : 1u;
                    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "AUTO-BULLDOZE %s", meta->players[0].auto_bulldoze ? "ON" : "OFF");
                    ui->toast_ttl_ms = 2500;
                    sc3k_ui_push_sfx(ui, SC3K_SFX_CHECKBOX);
                    break;
                }
                if (!ctrl && !alt && shift && event.key.key == SDLK_S && !ui_modal_open(ui)) {
                    ui->hide_signposts = !ui->hide_signposts;
                    snprintf(ui->toast_msg, sizeof(ui->toast_msg), "SIGNPOSTS %s", ui->hide_signposts ? "HIDDEN" : "SHOWN");
                    ui->toast_ttl_ms = 2500;
                    break;
                }
                if (!ctrl && !alt && event.key.key == SDLK_P && !ui_modal_open(ui)) {
                    if (!ui->net_client) {
                        ui->sim_paused = !ui->sim_paused;
                        if (ui->net_multiplayer && ui->sim_paused) cancel_active_drag(plat, ui, input);
                        sc3k_ui_push_sfx(ui, ui->sim_paused ? SC3K_SFX_PAUSE : SC3K_SFX_PLAY);
                    }
                    break;
                }
                if ((event.key.key == SDLK_PAGEUP || event.key.key == SDLK_PAGEDOWN) && !ui_modal_open(ui)) {
                    rotate(&ui->viewports[active_view_for_ui(plat, ui)], event.key.key == SDLK_PAGEUP ? -1 : 1);
                    sc3k_ui_push_sfx(ui, SC3K_SFX_ROTATE);
                    break;
                }
                if (ctrl && !alt && event.key.key == SDLK_S && !ui_modal_open(ui)) {
                    if (!ui->net_multiplayer) ui->pending_action = SC3K_UI_ACT_QUICKSAVE;
                    break;
                }
                if ((event.key.key == SDLK_F9 || (ctrl && (event.key.mod & SDL_KMOD_ALT) && (event.key.mod & SDL_KMOD_SHIFT) && event.key.key == SDLK_C)) && !ui_modal_open(ui)) {
                    if (ui->net_multiplayer) snprintf(ui->dialog_status_msg, sizeof(ui->dialog_status_msg), "CHEATS DISABLED IN MULTIPLAYER");
                    else { sc3k_ui_dialog_open(ui, SC3K_DIALOG_CHEAT); cancel_active_drag(plat, ui, input); }
                    break;
                }
                if (ctrl && !ui_modal_open(ui)) {
                    if (event.key.key == SDLK_O || event.key.key == SDLK_L) dialog = SC3K_DIALOG_FILES_LOAD;
                    else if (event.key.key == SDLK_N) dialog = SC3K_DIALOG_NEW_CITY;
                } else if (!ctrl && !ui->ctrl.menu_open && !ui->ctrl.attach_open) {
                    if (event.key.key == SDLK_N && !ui_modal_open(ui)) {
                        ui->time_of_day = (uint8_t)((ui->time_of_day + 1u) % 3u);
                        ui->tod_cycle_enabled = false;
                        ui->tod_phase = (float)ui->time_of_day;
                        sc3k_ui_push_sfx(ui, SC3K_SFX_CLICK);
                        break;
                    }
                    switch (event.key.key) {
                    case SDLK_B: dialog = SC3K_DIALOG_BUDGET; break;
                    case SDLK_G: dialog = SC3K_DIALOG_CHARTS; break;
                    case SDLK_M: dialog = SC3K_DIALOG_DATAMAPS; break;
                    case SDLK_A: dialog = SC3K_DIALOG_ADVISORS; break;
                    case SDLK_O: dialog = SC3K_DIALOG_ORDINANCES; break;
                    case SDLK_L: dialog = SC3K_DIALOG_LANDMARKS; break;
                    case SDLK_F: dialog = SC3K_DIALOG_DISASTERS; break;
                    case SDLK_J: dialog = SC3K_DIALOG_JUKEBOX; break;
                    case SDLK_V: dialog = SC3K_DIALOG_PETITION; break;
                    default: break;
                    }
                }
                if (dialog != SC3K_DIALOG_NONE && (ctrl || ui->active_dialog == SC3K_DIALOG_NONE || ui->active_dialog == dialog)) {
                    if (ctrl && ui->net_multiplayer) break;
                    if (!ctrl && ui->active_dialog == dialog) sc3k_ui_dialog_close(ui);
                    else { ui->show_debug_hud = true; sc3k_ui_dialog_open(ui, dialog); }
                    if (ui_modal_open(ui)) cancel_active_drag(plat, ui, input);
                    break;
                }
                if (event.key.key == SDLK_ESCAPE && ui->active_dialog != SC3K_DIALOG_NONE) { sc3k_ui_dialog_close(ui); break; }
                if (event.key.key == SDLK_ESCAPE && ui->dispatch_arm_kind) { ui->dispatch_arm_kind = 0; break; }
            }
            if (ui->active_dialog != SC3K_DIALOG_NONE || (event.key.mod & SDL_KMOD_CTRL)) break;
            if (event.key.key == SDLK_LSHIFT || event.key.key == SDLK_RSHIFT)
                update_shift_modifier(plat, ui, input, event.key.key, true);
            else
                interactive_key(plat, ui, input, city, meta, &event.key, &cmd, block_ui_mutate);
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (sc3k_ui_dialog_text_active(ui)) sc3k_ui_dialog_handle_text(ui, event.text.text, false, false);
            break;
        case SDL_EVENT_KEY_UP:
            update_shift_modifier(plat, ui, input, event.key.key, false);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (event.button.which == SDL_TOUCH_MOUSEID) break;
            plat->mouse_x = (int)event.button.x;
            plat->mouse_y = (int)event.button.y;
            plat->has_mouse = true;
            if (event.button.button == SDL_BUTTON_LEFT) {
                int sx = (int)event.button.x, sy = (int)event.button.y;
                bool minimap = ui->show_debug_hud && !ui_modal_open(ui) &&
                    sc3k_ui_point_on_minimap(ui, plat->width, plat->height, sx, sy);
                sc3k_ui_event_t ev = { .kind = SC3K_UI_EV_MOUSE_CLICK,
                                       .source_device = SC3K_INPUT_MOUSE_KB, .x = sx, .y = sy };
                if (block_ui_mutate && ui->active_dialog != SC3K_DIALOG_NONE) break;
                if ((ui->show_debug_hud || ui->active_dialog != SC3K_DIALOG_NONE) &&
                    sc3k_ui_handle_event(ui, block_ui_mutate ? NULL : city,
                                         block_ui_mutate ? NULL : editable_meta_for_ui(ui, meta),
                                         &cmd, &ev, plat->width, plat->height)) {
                    if (ui->cam_glide_active[0] &&
                        ui->viewports[0].cam_x == ui->cam_glide_x[0] &&
                        ui->viewports[0].cam_z == ui->cam_glide_z[0]) {
                        ui->viewports[0].cam_x = before.viewports[0].cam_x;
                        ui->viewports[0].cam_z = before.viewports[0].cam_z;
                    }
                    plat->minimap_dragging = minimap;
                    apply_pending_ui_tool(plat, ui, input, &cmd);
                    if (ui_modal_open(ui)) cancel_active_drag(plat, ui, input);
                    break;
                }
                if (ui_modal_open(ui) || point_over_hud(ui, plat, sx, sy) ||
                    (input && input->dragging && !ui->ctrl.query_mode)) {
                    if (!input || !input->dragging) clear_cursor = true;
                    break;
                }
                if (try_place_dispatch(ui, render, city, sx, sy)) break;
                if ((input || ui->ctrl.query_mode) && render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, sx, sy, &x, &y, &view)) {
                    if (ui->ctrl.query_mode) {
                        ui->ctrl.query_popup_open = true;
                        ui->ctrl.query_tile_x = x;
                        ui->ctrl.query_tile_y = y;
                        cancel_active_drag(plat, ui, input);
                        break;
                    }
                    plat->mouse_dragging = true;
                    plat->has_drag_gamepad = false;
                    plat->touch_count = 0;
                    plat->touch_panning = false;
                    input->touch_has_anchors = false;
                    plat->drag_view = view;
                    plat->active_view = view;
                    input->player_slot = view_player_slot(ui, view, input);
                    world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_MOUSE_DOWN, .a = x, .b = y };
                    feed_input = true;
                } else if (!input || !input->dragging) clear_cursor = true;
            } else if (event.button.button == SDL_BUTTON_RIGHT || event.button.button == SDL_BUTTON_MIDDLE) {
                uint8_t bit = event.button.button == SDL_BUTTON_MIDDLE ? 2u : 1u;
                if (!plat->pan_btn_mask)
                    plat->mouse_pan_view = pointer_camera(ui, plat, event.button.x, event.button.y) == &ui->viewports[1];
                plat->active_view = plat->mouse_pan_view;
                plat->pan_btn_mask |= bit;
                if (bit == 2u) {
                    plat->mid_btn_down = true;
                    plat->mid_drag_dist = 0.0f;
                }
            }
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (event.motion.which == SDL_TOUCH_MOUSEID) break;
            if (ui->active_dialog != SC3K_DIALOG_NONE) {
                ui->dialog_hover_x = (int)event.motion.x;
                ui->dialog_hover_y = (int)event.motion.y;
                ui->dialog_has_hover = true;
            }
            if (ui->active_dialog != SC3K_DIALOG_NONE && ui->dialog_dragging)
                sc3k_ui_dialog_drag(ui, (int)event.motion.x, (int)event.motion.y, true, plat->width, plat->height);
            plat->mouse_moved_since_focus = true;
            plat->mouse_x = (int)event.motion.x;
            plat->mouse_y = (int)event.motion.y;
            plat->has_mouse = true;
            ui->ctrl.hover_x = plat->mouse_x;
            ui->ctrl.hover_y = plat->mouse_y;
            ui->ctrl.has_hover = true;
            if (plat->minimap_dragging) {
                if (!(event.motion.state & SDL_BUTTON_LMASK) || ui_modal_open(ui)) {
                    plat->minimap_dragging = false;
                } else if (sc3k_ui_point_on_minimap(ui, plat->width, plat->height, plat->mouse_x, plat->mouse_y)) {
                    sc3k_ui_event_t ev = { .kind = SC3K_UI_EV_MOUSE_CLICK, .source_device = SC3K_INPUT_MOUSE_KB,
                                           .x = plat->mouse_x, .y = plat->mouse_y };
                    sc3k_ui_handle_event(ui, block_ui_mutate ? NULL : city,
                                         block_ui_mutate ? NULL : editable_meta_for_ui(ui, meta),
                                         &cmd, &ev, plat->width, plat->height);
                    if (ui->cam_glide_active[0]) {
                        ui->viewports[0].cam_x = before.viewports[0].cam_x;
                        ui->viewports[0].cam_z = before.viewports[0].cam_z;
                    }
                }
                break;
            }
            if (event.motion.state & (SDL_BUTTON_RMASK | SDL_BUTTON_MMASK)) {
                if (!plat->pan_btn_mask) {
                    plat->mouse_pan_view = pointer_camera(ui, plat, event.motion.x, event.motion.y) == &ui->viewports[1];
                    plat->active_view = plat->mouse_pan_view;
                }
                plat->pan_btn_mask = (uint8_t)(((event.motion.state & SDL_BUTTON_RMASK) ? 1u : 0u) |
                                               ((event.motion.state & SDL_BUTTON_MMASK) ? 2u : 0u));
                int pv = (ui->split_layout != SC3K_SPLIT_NONE && plat->mouse_pan_view == 1) ? 1 : 0;
                if (!ui_modal_open(ui)) {
                    ui->cam_glide_active[pv] = false;
                    force_mouse_refresh = true;
                    refresh_from_mouse = true;
                    pan_screen(&ui->viewports[pv], event.motion.xrel, event.motion.yrel);
                }
                plat->mid_drag_dist += fabsf(event.motion.xrel) + fabsf(event.motion.yrel);
            } else {
                plat->pan_btn_mask = 0;
                bool is_mouse_drag = plat->mouse_dragging && input && input->dragging &&
                                     input->active_device == SC3K_INPUT_MOUSE_KB;
                if (input && input->dragging && !is_mouse_drag) break;
                if (!ui_modal_open(ui) && !point_over_hud(ui, plat, (int)event.motion.x, (int)event.motion.y) &&
                    input && render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, (int)event.motion.x,
                                               (int)event.motion.y, &x, &y, &view)) {
                    if (!is_mouse_drag || view == plat->drag_view) {
                        int slot_view = is_mouse_drag ? plat->drag_view : view;
                        if (!is_mouse_drag)
                            plat->active_view = view;
                        input->player_slot = view_player_slot(ui, slot_view, input);
                        world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_MOUSE_MOVE, .a = x, .b = y };
                        feed_input = true;
                    }
                } else if (!is_mouse_drag) clear_cursor = true;
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (event.button.which == SDL_TOUCH_MOUSEID) break;
            if (event.button.button == SDL_BUTTON_LEFT) plat->minimap_dragging = false;
            if (event.button.button == SDL_BUTTON_LEFT && ui->active_dialog != SC3K_DIALOG_NONE)
                sc3k_ui_dialog_drag(ui, 0, 0, false, plat->width, plat->height);
            if (event.button.button == SDL_BUTTON_RIGHT) plat->pan_btn_mask &= (uint8_t)~1u;
            if (event.button.button == SDL_BUTTON_MIDDLE) plat->pan_btn_mask &= (uint8_t)~2u;
            plat->mouse_x = (int)event.button.x;
            plat->mouse_y = (int)event.button.y;
            plat->has_mouse = true;
            bool is_mouse_drag = event.button.button == SDL_BUTTON_LEFT && plat->mouse_dragging &&
                                 input && input->dragging && input->active_device == SC3K_INPUT_MOUSE_KB;
            if (event.button.button == SDL_BUTTON_LEFT) plat->mouse_dragging = false;
            if (is_mouse_drag) {
                if (ui_modal_open(ui) || point_over_hud(ui, plat, (int)event.button.x, (int)event.button.y)) {
                    cancel_active_drag(plat, ui, input);
                    clear_cursor = true;
                    break;
                }
                view = pointer_camera(ui, plat, event.button.x, event.button.y) == &ui->viewports[1];
                bool on_map = render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, (int)event.button.x,
                                               (int)event.button.y, &x, &y, &view);
                if (on_map && view == plat->drag_view) {
                    input->player_slot = view_player_slot(ui, plat->drag_view, input);
                    world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_MOUSE_UP, .a = x, .b = y };
                    feed_input = true;
                } else {
                    input->dragging = false;
                    ui->local_dragging = false;
                    if (on_map) {
                        plat->active_view = view;
                        input->player_slot = view_player_slot(ui, view, input);
                        world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_MOUSE_MOVE, .a = x, .b = y };
                        feed_input = true;
                    } else clear_cursor = true;
                }
            } else if (event.button.button == SDL_BUTTON_MIDDLE) {
                if (!ui_modal_open(ui) && !point_over_hud(ui, plat, (int)event.button.x, (int)event.button.y) &&
                    plat->mid_btn_down && plat->mid_drag_dist < 4.0f && input && render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, (int)event.button.x,
                                               (int)event.button.y, &x, &y, &view)) {
                    plat->active_view = view;
                    input->player_slot = view_player_slot(ui, view, input);
                    cancel_active_drag(plat, ui, input);
                    world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_MOUSE_PIPETTE, .a = x, .b = y };
                    feed_input = true;
                }
                plat->mid_btn_down = false;
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
            if (event.wheel.which == SDL_TOUCH_MOUSEID) break;
            if (ui->active_dialog != SC3K_DIALOG_NONE) {
                sc3k_ui_dialog_scroll_wheel(ui, event.wheel.y > 0 ? 1 : event.wheel.y < 0 ? -1 : 0);
                break;
            }
            bool over_hud = point_over_hud(ui, plat, (int)event.wheel.mouse_x, (int)event.wheel.mouse_y);
            plat->mouse_x = (int)event.wheel.mouse_x;
            plat->mouse_y = (int)event.wheel.mouse_y;
            plat->has_mouse = true;
            if (!over_hud && !ui_modal_open(ui) && event.wheel.y != 0.0f) {
                int step = wheel_zoom_step(plat, &event.wheel);
                if (!step) break;
                force_mouse_refresh = true;
                refresh_from_mouse = true;
                sc3k_viewport_cam_t *wcam = pointer_camera(ui, plat, event.wheel.mouse_x, event.wheel.mouse_y);
                int view_idx = (wcam == &ui->viewports[1]) ? 1 : 0;
                plat->active_view = view_idx;
                uint8_t old_zoom = wcam->zoom;
                float wx0 = 0.0f, wz0 = 0.0f, wx1 = 0.0f, wz1 = 0.0f;
                bool have_anchor = render && city &&
                    sc3k_render_screen_to_world_f(render, city, ui, view_idx,
                                                  event.wheel.mouse_x, event.wheel.mouse_y, &wx0, &wz0);
                zoom(wcam, step);
                if (wcam->zoom != old_zoom) ui->cam_glide_active[view_idx] = false;
                if (have_anchor && wcam->zoom != old_zoom) {
                    for (int pass = 0; pass < 2; ++pass) {
                        if (!sc3k_render_screen_to_world_f(render, city, ui, view_idx,
                                                          event.wheel.mouse_x, event.wheel.mouse_y,
                                                          &wx1, &wz1)) break;
                        float limit = (float)(meta && meta->active_map_size ? meta->active_map_size : 1024);
                        wcam->cam_x = fminf(fmaxf(wcam->cam_x + wx0 - wx1, 0.0f), limit);
                        wcam->cam_z = fminf(fmaxf(wcam->cam_z + wz0 - wz1, 0.0f), limit);
                    }
                }
            }
            break;
        }
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            const SDL_TouchFingerEvent *finger = &event.tfinger;
            if (finger->touchID == SDL_MOUSE_TOUCHID) break;
            float scale_x = converted ? 1.0f : (float)plat->width;
            float scale_y = converted ? 1.0f : (float)plat->height;
            int sx = (int)(finger->x * scale_x);
            int sy = (int)(finger->y * scale_y);
            if (event.type == SDL_EVENT_FINGER_DOWN) {
                if (find_touch_finger(plat, finger->touchID, finger->fingerID) >= 0) break;
                if (plat->touch_count > 0) {
                    if (ui_modal_open(ui)) { cancel_active_drag(plat, ui, input); break; }
                    if (finger->touchID != plat->touch_ids[0]) break;
                    bool was_panning = plat->touch_panning;
                    add_touch_finger(plat, finger->touchID, finger->fingerID);
                    plat->touch_panning = true;
                    if (!was_panning) {
                        plat->touch_pan_view = (input && input->touch_has_anchors)
                            ? plat->drag_view
                            : (pointer_camera(ui, plat, (float)sx, (float)sy) == &ui->viewports[1]);
                        plat->active_view = plat->touch_pan_view;
                    }
                    if (input && input->touch_has_anchors) {
                        input->touch_has_anchors = false;
                        input->dragging = false;
                        ui->local_dragging = false;
                        clear_cursor = true;
                    }
                    break;
                }
                sc3k_ui_event_t ev = { .kind = SC3K_UI_EV_TOUCH_TAP,
                                       .source_device = SC3K_INPUT_TOUCH, .x = sx, .y = sy };
                if (block_ui_mutate && ui->active_dialog != SC3K_DIALOG_NONE) break;
                if ((ui->show_debug_hud || ui->active_dialog != SC3K_DIALOG_NONE) &&
                    sc3k_ui_handle_event(ui, block_ui_mutate ? NULL : city,
                                         block_ui_mutate ? NULL : editable_meta_for_ui(ui, meta),
                                         &cmd, &ev, plat->width, plat->height)) {
                    apply_pending_ui_tool(plat, ui, input, &cmd);
                    if (ui_modal_open(ui)) cancel_active_drag(plat, ui, input);
                    break;
                }
                if (ui_modal_open(ui) || point_over_hud(ui, plat, sx, sy) ||
                    (input && input->dragging && input->active_device != SC3K_INPUT_TOUCH)) break;
                if (try_place_dispatch(ui, render, city, sx, sy)) break;
                add_touch_finger(plat, finger->touchID, finger->fingerID);
                bool on_map = render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, sx, sy, &x, &y, &view);
                if (on_map && ui->ctrl.query_mode) {
                    ui->ctrl.query_popup_open = true;
                    ui->ctrl.query_tile_x = x;
                    ui->ctrl.query_tile_y = y;
                    cancel_active_drag(plat, ui, input);
                    break;
                }
                if (input && on_map) {
                    plat->touch_panning = false;
                    plat->mouse_dragging = false;
                    plat->has_drag_gamepad = false;
                    plat->drag_view = view;
                    plat->active_view = view;
                    input->player_slot = view_player_slot(ui, view, input);
                    world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_TOUCH_DOWN, .a = x, .b = y };
                    feed_input = true;
                } else {
                    plat->touch_panning = true;
                    plat->touch_pan_view = pointer_camera(ui, plat, (float)sx, (float)sy) == &ui->viewports[1];
                    plat->active_view = plat->touch_pan_view;
                    clear_cursor = true;
                }
            } else {
                int fi = find_touch_finger(plat, finger->touchID, finger->fingerID);
                if (fi < 0) break;
                if (event.type == SDL_EVENT_FINGER_MOTION && plat->touch_panning) {
                    if (ui_modal_open(ui)) { cancel_active_drag(plat, ui, input); break; }
                    float div = (float)(plat->touch_count > 1 ? plat->touch_count : 1);
                    int pv = (ui->split_layout != SC3K_SPLIT_NONE && plat->touch_pan_view == 1) ? 1 : 0;
                    ui->cam_glide_active[pv] = false;
                    pan_screen(&ui->viewports[pv],
                               finger->dx * scale_x / div, finger->dy * scale_y / div);
                    break;
                }
                if (event.type != SDL_EVENT_FINGER_MOTION) {
                    remove_touch_finger(plat, fi);
                    if (plat->touch_panning) {
                        if (plat->touch_count == 0) plat->touch_panning = false;
                        break;
                    }
                }
                if (event.type == SDL_EVENT_FINGER_CANCELED) {
                    if (input) {
                        input->touch_has_anchors = false;
                        input->dragging = false;
                    }
                    ui->local_dragging = false;
                    clear_cursor = true;
                    break;
                }
                if (!input || !input->touch_has_anchors || input->active_device != SC3K_INPUT_TOUCH) break;
                if (ui_modal_open(ui)) {
                    if (event.type == SDL_EVENT_FINGER_UP) cancel_active_drag(plat, ui, input);
                    break;
                }
                view = pointer_camera(ui, plat, (float)sx, (float)sy) == &ui->viewports[1];
                bool on_map = !point_over_hud(ui, plat, sx, sy) && render && city &&
                    sc3k_render_screen_to_tile(render, city, ui, sx, sy, &x, &y, &view);
                if (on_map && view == plat->drag_view) {
                    input->player_slot = view_player_slot(ui, plat->drag_view, input);
                    world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_TOUCH_DRAG, .a = x, .b = y };
                    sc3k_input_feed_event(input, &world_ev, city, &cmd);
                    sync_local_cursor(plat, ui, input);
                    if (event.type == SDL_EVENT_FINGER_UP) {
                        world_ev = (sc3k_input_event_t){ .kind = SC3K_EV_TOUCH_CONFIRM_BUTTON };
                        feed_input = true;
                        if (plat->touch_count == 0) clear_cursor = true;
                    }
                } else if (event.type == SDL_EVENT_FINGER_UP) {
                    input->touch_has_anchors = false;
                    input->dragging = false;
                    ui->local_dragging = false;
                    clear_cursor = true;
                }
            }
            break;
        }
        case SDL_EVENT_GAMEPAD_ADDED: add_gamepad(plat, event.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            remove_gamepad(plat, event.gdevice.which);
            if (plat->has_drag_gamepad && event.gdevice.which == plat->drag_gamepad) {
                plat->has_drag_gamepad = false;
                if (input && input->dragging && input->active_device == SC3K_INPUT_GAMEPAD) {
                    input->dragging = false;
                    ui->local_dragging = false;
                    clear_cursor = true;
                }
            }
            if (plat->radial_trigger_down && !any_gamepad_radial(plat)) {
                plat->radial_trigger_down = false;
                ui->ctrl.radial_open = false;
                if (input) input->radial_open = false;
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (plat->window_unfocused) break;
            interactive_gamepad_button(plat, ui, input, city, meta, event.gbutton.which,
                                       event.gbutton.button, &cmd, block_ui_mutate);
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (plat->window_unfocused) break;
            if (plat->has_drag_gamepad && event.gbutton.which == plat->drag_gamepad &&
                event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) {
                plat->active_view = 0;
                if (input) input->player_slot = view_player_slot(ui, 0, input);
                plat->has_drag_gamepad = false;
                if (ui_modal_open(ui)) cancel_active_drag(plat, ui, input);
                else if (input && input->dragging && input->active_device == SC3K_INPUT_GAMEPAD) {
                    world_ev.kind = SC3K_EV_GAMEPAD_CONFIRM;
                    feed_input = true;
                }
            }
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            if (plat->window_unfocused) break;
            sc3k_gamepad_t *gp = find_gamepad(plat, event.gaxis.which);
            if (!gp) break;
            if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) {
                gp->radial_trigger_down = event.gaxis.value > 16000;
                bool pressed = any_gamepad_radial(plat);
                if (pressed != plat->radial_trigger_down) {
                    plat->radial_trigger_down = pressed;
                    if (input && (!pressed || (!ui->ctrl.menu_open && !ui->ctrl.attach_open))) {
                        ui->ctrl.radial_open = pressed;
                        if (pressed) cancel_active_drag(plat, ui, input);
                        world_ev.kind = SC3K_EV_GAMEPAD_LT_RADIAL;
                        world_ev.a = pressed;
                        if (pressed) ui->show_debug_hud = true;
                        feed_input = true;
                    }
                }
            } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ||
                       event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                float v = normalize_stick_axis(event.gaxis.value);
                if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) gp->stick_x = v;
                else gp->stick_y = v;
            }
            break;
        }
        default: break;
        }

        if (meta && meta->active_map_size) {
            if (input) input->map_size = meta->active_map_size;
            if (render && meta->active_map_size != prev_map_size)
                sc3k_render_invalidate_all(render);
        }
        if (feed_input) {
            sc3k_input_feed_event(input, &world_ev, city, &cmd);
            sync_local_cursor(plat, ui, input);
        }
        if (input && !input->dragging && event.type != SDL_EVENT_MOUSE_MOTION)
            input->player_slot = view_player_slot(ui, active_view_for_ui(plat, ui), input);
        if (clear_cursor || ui_modal_open(ui)) ui->local_cursor_active = false;
        if (!clear_cursor && !ui_modal_open(ui) &&
            (force_mouse_refresh || view_changed(&before, ui, plat) || modal_was_open ||
             hud_was_visible != ui->show_debug_hud ||
             (meta && meta->active_map_size != prev_map_size)))
            refresh_mouse_cursor(plat, ui, input, render, city, refresh_from_mouse);
        bool host_paused = ui->net_multiplayer && !ui->net_client && ui->sim_paused;
        if (ui->last_meta_edit.kind != SC3K_POLL_EDIT_NONE) {
            if (!host_paused && out_edits)
                emit_edit(out_edits, max_edits, &count, ui->last_meta_edit);
            ui->last_meta_edit.kind = SC3K_POLL_EDIT_NONE;
        }
        if (!host_paused && cmd.cmd_kind) {
            if (out_edits) {
                emit_edit(out_edits, max_edits, &count,
                          (sc3k_poll_edit_t){ .kind = SC3K_POLL_EDIT_CMD, .cmd = cmd });
            } else if (!worker_busy && !ui->net_multiplayer && city && meta) {
                uint64_t prev_dirty[4];
                memcpy(prev_dirty, city->chunk_dirty_bits, sizeof(prev_dirty));
                if (sc3k_sim_apply_command(city, meta, &cmd) >= 0) {
                    ++count;
                    if (render)
                        sc3k_render_invalidate_cmd(render, city, meta, &cmd, prev_map_size, prev_dirty);
                    if (!clear_cursor && !ui_modal_open(ui))
                        refresh_mouse_cursor(plat, ui, input, render, city, false);
                }
            }
        }
        if (out_edit_count) *out_edit_count = count;
        sync_text_input(plat, ui);
    }
    float stick_x = 0.0f, stick_y = 0.0f;
    for (sc3k_gamepad_t *gp = plat->gamepads; gp; gp = gp->next) {
        stick_x += gp->stick_x;
        stick_y += gp->stick_y;
    }
    if (stick_x > 1.0f) stick_x = 1.0f;
    if (stick_x < -1.0f) stick_x = -1.0f;
    if (stick_y > 1.0f) stick_y = 1.0f;
    if (stick_y < -1.0f) stick_y = -1.0f;
    if (!plat->window_unfocused && !ui_modal_open(ui)) {
        uint64_t now = sc3k_monotonic_ns();
        float dt_s = 0.0f;
        if (plat->last_pan_ns && now > plat->last_pan_ns)
            dt_s = fminf((float)(now - plat->last_pan_ns) * 1.0e-9f, 0.05f);
        plat->last_pan_ns = now;

        const bool *keys = SDL_GetKeyboardState(NULL);
        float dir_x = (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) -
                      (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT]);
        float dir_y = (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN]) -
                      (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP]);
        if (dir_x != 0.0f && dir_y != 0.0f) {
            dir_x *= 0.70710678f;
            dir_y *= 0.70710678f;
        }
        if (dir_x != 0.0f || dir_y != 0.0f) {
            plat->edge_pan_view = -1;
        } else if (ui->edge_pan_enabled && plat->mouse_moved_since_focus && plat->has_mouse &&
                   plat->mouse_x >= 0 && plat->mouse_x < plat->width &&
                   plat->mouse_y >= 0 && plat->mouse_y < plat->height &&
                   !plat->mouse_dragging && !plat->pan_btn_mask &&
                   !point_over_hud(ui, plat, plat->mouse_x, plat->mouse_y)) {
            int pv = pointer_camera(ui, plat, (float)plat->mouse_x, (float)plat->mouse_y) == &ui->viewports[1];
            int x0 = ui->split_layout == SC3K_SPLIT_VERTICAL && pv ? plat->width / 2 : 0;
            int x1 = ui->split_layout == SC3K_SPLIT_VERTICAL && !pv ? plat->width / 2 : plat->width;
            int y0 = ui->split_layout == SC3K_SPLIT_HORIZONTAL && pv ? plat->height / 2 : 0;
            int y1 = ui->split_layout == SC3K_SPLIT_HORIZONTAL && !pv ? plat->height / 2 : plat->height;
            float ex = plat->mouse_x < x0 + 6 ? -1.0f : plat->mouse_x >= x1 - 6 ? 1.0f : 0.0f;
            float ey = plat->mouse_y < y0 + 6 ? -1.0f : plat->mouse_y >= y1 - 6 ? 1.0f : 0.0f;
            if (ex != 0.0f || ey != 0.0f) {
                sc3k_viewport_cam_t temp = ui->viewports[pv];
                temp.cam_x = temp.cam_z = 512.0f;
                pan_screen(&temp, -ex * 900.0f, -ey * 900.0f);
                float a = 1.0f - expf(-18.0f * dt_s);
                ui->cam_vel_x[pv] += (temp.cam_x - 512.0f - ui->cam_vel_x[pv]) * a;
                ui->cam_vel_z[pv] += (temp.cam_z - 512.0f - ui->cam_vel_z[pv]) * a;
                ui->cam_glide_active[pv] = false;
            }
        }

        float speed = 900.0f * (plat->shift_held_mask ? 1.6f : 1.0f);
        float target_x = dir_x * speed;
        float target_y = dir_y * speed;
        float alpha = dt_s > 0.0f ? (1.0f - expf(-18.0f * dt_s)) : 0.0f;
        plat->kb_vel_x += (target_x - plat->kb_vel_x) * alpha;
        plat->kb_vel_y += (target_y - plat->kb_vel_y) * alpha;
        if (target_x == 0.0f && fabsf(plat->kb_vel_x) < 1.0f) plat->kb_vel_x = 0.0f;
        if (target_y == 0.0f && fabsf(plat->kb_vel_y) < 1.0f) plat->kb_vel_y = 0.0f;

        bool did_pan = false;
        if (plat->kb_vel_x != 0.0f || plat->kb_vel_y != 0.0f) {
            sc3k_viewport_cam_t *cam = plat->edge_pan_view >= 0 && ui->split_layout != SC3K_SPLIT_NONE
                ? &ui->viewports[plat->edge_pan_view]
                : &ui->viewports[plat->edge_pan_view >= 0 ? 0 : active_view_for_ui(plat, ui)];
            ui->cam_glide_active[cam == &ui->viewports[1]] = false;
            pan_screen(cam,
                       -plat->kb_vel_x * dt_s, -plat->kb_vel_y * dt_s);
            did_pan = true;
        } else {
            plat->edge_pan_view = -1;
        }
        if (stick_x != 0.0f || stick_y != 0.0f) {
            ui->cam_glide_active[0] = false;
            pan_screen(&ui->viewports[0], -stick_x * 900.0f * dt_s, -stick_y * 900.0f * dt_s);
            did_pan = true;
        }
        if (did_pan) refresh_mouse_cursor(plat, ui, input, render, city, false);
    } else {
        plat->edge_pan_view = -1;
        plat->last_pan_ns = 0;
        plat->kb_vel_x = 0.0f;
        plat->kb_vel_y = 0.0f;
    }
    if (ui_modal_open(ui)) ui->local_cursor_active = false;
    ui->world_meta = saved_ui_meta;
    return !ui->quit_requested;
}
#endif

bool sc3k_platform_poll_interactive(
    sc3k_platform_t *plat, sc3k_ui_state_t *ui, sc3k_input_state_t *input,
    sc3k_render_ctx_t *render, sc3k_city_state_t *city, sc3k_world_meta_t *meta,
    sc3k_poll_edit_t *out_edits, size_t max_edits, size_t *out_edit_count)
{
    if (out_edit_count) *out_edit_count = 0;
    if (!plat || !ui || (out_edits && max_edits == 0)) return false;
#if SC3K_HAS_SDL3
    /* The single-player caller requests deferred edits while its worker is busy. */
    bool worker_busy = !ui->net_multiplayer && out_edits != NULL;
    return poll_interactive(plat, ui, input, render, city, meta,
                            out_edits, max_edits, out_edit_count, worker_busy);
#else
    (void)input;
    (void)render;
    (void)city;
    (void)meta;
    return !ui->quit_requested;
#endif
}

void sc3k_platform_refresh_cursor(
    sc3k_platform_t *plat, sc3k_ui_state_t *ui, sc3k_input_state_t *input,
    sc3k_render_ctx_t *render, const sc3k_city_state_t *city)
{
#if SC3K_HAS_SDL3
    if (!plat || !ui) return;
    if (ui_modal_open(ui)) {
        ui->local_cursor_active = false;
        return;
    }
    refresh_mouse_cursor(plat, ui, input, render, city, false);
#else
    (void)plat; (void)ui; (void)input; (void)render; (void)city;
#endif
}

bool sc3k_platform_present(sc3k_platform_t *plat)
{
    if (!plat) return false;
#if SC3K_HAS_SDL3
    if (plat->sdl_initialized) {
        int row_bytes = plat->width * 4;
        void *pixels;
        int pitch;
        if (SDL_LockTexture(plat->texture, NULL, &pixels, &pitch)) {
            if (pitch == row_bytes) {
                memcpy(pixels, plat->framebuffer, (size_t)row_bytes * plat->height);
            } else {
                uint8_t *dst = pixels;
                const uint8_t *src = (const uint8_t *)plat->framebuffer;
                for (int y = 0; y < plat->height; ++y)
                    memcpy(dst + (size_t)y * pitch, src + (size_t)y * row_bytes, (size_t)row_bytes);
            }
            SDL_UnlockTexture(plat->texture);
        } else if (!SDL_UpdateTexture(plat->texture, NULL, plat->framebuffer, row_bytes)) {
            return false;
        }
        return SDL_RenderClear(plat->renderer) &&
               SDL_RenderTexture(plat->renderer, plat->texture, NULL, NULL) &&
               SDL_RenderPresent(plat->renderer);
    }
#endif
    return true;
}
