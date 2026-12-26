#include "sc3k_internal.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void adainit(void);
extern void adafinal(void);
extern bool sc3k_history_undo_last(sc3k_city_state_t *state, sc3k_world_meta_t *meta,
                                  uint8_t player);
#if defined(__SANITIZE_ADDRESS__)
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "use_sigaltstack=0:detect_leaks=1"; }
#endif

static sc3k_city_state_t state_a, state_b;
static sc3k_world_meta_t meta_a;
static uint32_t fb[1280 * 800];
static int failures;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static sc3k_city_state_t *step(sc3k_city_state_t *a, int n)
{
    sc3k_city_state_t *b = a == &state_a ? &state_b : &state_a;
    for (int i = 0; i < n; ++i) {
        sc3k_sim_step_tick(a, b, &meta_a);
        sc3k_city_state_t *t = a; a = b; b = t;
    }
    return a;
}

static void test_xa_audio(void)
{
    static const char *sfx = "/srv/storage/games/simcity-3000-unlimited/Apps/Res/Sound/Sfx/disasters/Pstatue.xa";
    static const char *music[] = {
        "/srv/storage/games/simcity-3000-unlimited/Apps/Res/Sound/MUSIC/3KJ1M.XA",
        "/srv/storage/games/simcity-3000-unlimited/Apps/Res/Sound/MUSIC/3KP1.XA"};
    uint8_t bad[32] = "BAD!";
    int16_t *pcm = NULL;
    size_t frames = 0;
    uint32_t rate = 0;
    uint16_t channels = 0;
    CHECK(!sc3k_xa_decode_all(bad, sizeof bad, &pcm, &frames, &rate, &channels));
    sc3k_xa_stream_t *stream = sc3k_xa_stream_open_mem(bad, sizeof bad, false);
    CHECK(stream == NULL);
    sc3k_xa_stream_close(stream);
    free(pcm);
    pcm = NULL;
    if (access(sfx, R_OK) == 0) {
        FILE *f = fopen(sfx, "rb");
        CHECK(f != NULL);
        if (f) {
            CHECK(fseek(f, 0, SEEK_END) == 0);
            long len = ftell(f);
            CHECK(len > 0);
            CHECK(fseek(f, 0, SEEK_SET) == 0);
            uint8_t *data = len > 0 ? malloc((size_t)len) : NULL;
            CHECK(data != NULL);
            if (data) {
                bool read_ok = fread(data, 1, (size_t)len, f) == (size_t)len;
                CHECK(read_ok);
                bool ok = read_ok && sc3k_xa_decode_all(data, (size_t)len, &pcm, &frames, &rate, &channels);
                CHECK(ok);
                if (ok) {
                    CHECK(rate == 22050 && channels == 2 && frames > 0);
                    stream = sc3k_xa_stream_open_file(sfx, false);
                    CHECK(stream != NULL);
                    if (stream) {
                        int16_t chunk[512 * 2];
                        size_t pos = 0; int peak = 0;
                        while (pos < frames) {
                            size_t want = frames - pos < 512 ? frames - pos : 512;
                            size_t got = sc3k_xa_stream_read_pcm(stream, chunk, want);
                            CHECK(got == want);
                            if (!got) break;
                            for (size_t i = 0; i < got * channels; ++i) {
                                CHECK(chunk[i] == pcm[pos * channels + i]);
                                int v = chunk[i]; if (v < 0) v = -v;
                                if (v > peak) peak = v;
                            }
                            pos += got;
                        }
                        CHECK(pos == frames && peak > 1000);
                        sc3k_xa_stream_close(stream);
                    }
                }
                free(data);
            }
            CHECK(fclose(f) == 0);
        }
    }
    for (size_t i = 0; i < 2; ++i) if (access(music[i], R_OK) == 0) {
        stream = sc3k_xa_stream_open_file(music[i], true);
        CHECK(stream != NULL);
        if (!stream) continue;
        sc3k_xa_stream_info(stream, &rate, &channels, &frames);
        enum { CHUNK_FRAMES = 512, PROBE_FRAMES = 8 * CHUNK_FRAMES };
        CHECK(rate == 22050 && channels == i + 1 && frames > PROBE_FRAMES);
        int16_t start[PROBE_FRAMES * 2];
        int16_t wrapped[(PROBE_FRAMES + 1) * 2];
        sc3k_audio_mixer_t mix;
        sc3k_audio_mixer_init(&mix);
        sc3k_audio_mixer_set_music(&mix, stream, 1.0f);
        bool nonzero = false;
        size_t pos = 0;
        while (pos < PROBE_FRAMES && !nonzero) {
            int16_t *chunk = start + pos * 2;
            sc3k_audio_mixer_render(&mix, chunk, CHUNK_FRAMES);
            for (size_t j = 0; j < CHUNK_FRAMES * 2; ++j) nonzero |= chunk[j] != 0;
            pos += CHUNK_FRAMES;
        }
        CHECK(nonzero);
        if (frames > PROBE_FRAMES) {
            size_t probe_frames = pos;
            while (pos < frames - 1) {
                size_t want = frames - 1 - pos;
                if (want > PROBE_FRAMES) want = PROBE_FRAMES;
                size_t got = sc3k_xa_stream_read_stereo(stream, wrapped, want);
                if (got != want) break;
                pos += got;
            }
            CHECK(pos == frames - 1);
            if (pos == frames - 1) {
                CHECK(sc3k_xa_stream_read_stereo(stream, wrapped, probe_frames + 1) == probe_frames + 1);
                CHECK(memcmp(wrapped + 2, start, probe_frames * 2 * sizeof(*start)) == 0);
            }
        }
        sc3k_xa_stream_close(stream);
    }
    free(pcm);
    int16_t beep[64], samples[128];
    for (size_t i = 0; i < 64; ++i) beep[i] = 16000;
    sc3k_audio_mixer_t mix;
    for (int pan = -1; pan <= 1; pan += 2) {
        sc3k_audio_mixer_init(&mix);
        CHECK(sc3k_audio_mixer_play_sfx(&mix, beep, 64, 1, 1.0f, (float)pan));
        sc3k_audio_mixer_render(&mix, samples, 64);
        int sum_l = 0, sum_r = 0;
        for (size_t i = 0; i < 64; ++i) {
            sum_l += abs((int)samples[2 * i]);
            sum_r += abs((int)samples[2 * i + 1]);
        }
        if (pan < 0) CHECK(sum_l > sum_r * 2 + 1000 && sum_r == 0);
        else CHECK(sum_r > sum_l * 2 + 1000 && sum_l == 0);
    }
}

static int64_t apply(uint8_t kind, uint16_t subtype, uint16_t x, uint16_t y, uint16_t ex, uint16_t ey)
{
    sc3k_tool_command_t c = {.cmd_kind = kind, .tool_subtype = subtype,
        .start_x = x, .start_y = y, .end_x = ex, .end_y = ey};
    return sc3k_sim_apply_command(&state_a, &meta_a, &c);
}

static void test_hybrid_economy_and_civic(void)
{
    int64_t treasury[2]; uint64_t hashes[2];
    for (int run = 0; run < 2; ++run) {
        sc3k_sim_init(&state_a, &meta_a, 0xA4B5C6D7ULL, SC3K_RULESET_HYBRID_SC3500);
        state_a.cadastral_status[0][0] = SC3K_CHUNK_OWNED_ACTIVE;
        state_a.cadastral_owner[0][0] = 0;
        CHECK(apply(SC3K_CMD_PLACE_BUILDING, 0x3005, 10, 10, 10, 10) > 0);
        CHECK(sc3k_civic_count() >= 1);
        CHECK(apply(SC3K_CMD_PAINT_RECT, 1, 6, 6, 14, 14) >= 0);
        (void)step(&state_a, 2);
        sc3k_civic_budget_t cfg = {0};
        CHECK(sc3k_civic_get_budget(10, 10, &cfg));
        CHECK(cfg.auto_scale_enabled == 1 && cfg.funding_percent > 50);
        cfg.auto_scale_enabled = 0; cfg.funding_percent = run == 0 ? 150 : 50;
        CHECK(sc3k_civic_set_budget(&cfg));
        (void)step(&state_a, 30);
        treasury[run] = meta_a.players[0].treasury_simoleons;
        hashes[run] = sc3k_sim_hash_state(&state_a, &meta_a);
    }
    CHECK(treasury[0] < treasury[1]);
    CHECK(hashes[0] != hashes[1]);
    uint64_t hash = sc3k_sim_hash_state(&state_a, &meta_a);
    int64_t money = meta_a.players[0].treasury_simoleons;
    CHECK(apply(SC3K_CMD_BUILD_LINE, 1, 20, 20, 20, 20) > 0);
    CHECK(sc3k_sim_hash_state(&state_a, &meta_a) != hash);
    CHECK(apply(SC3K_CMD_UNDO_LAST, 0, 20, 20, 20, 20) == 0);
    CHECK(sc3k_sim_hash_state(&state_a, &meta_a) == hash);
    CHECK(meta_a.players[0].treasury_simoleons == money);
    money = meta_a.players[0].treasury_simoleons;
    CHECK(apply(SC3K_CMD_BUILD_LINE, 1, 21, 20, 21, 20) == 10);
    CHECK(apply(SC3K_CMD_BULLDOZE_RECT, 0, 21, 20, 21, 20) == 0);
    CHECK(meta_a.players[0].treasury_simoleons == money);
    CHECK(apply(SC3K_CMD_BUILD_LINE, 1, 22, 20, 22, 20) == 10);
    (void)step(&state_a, 30);
    money = meta_a.players[0].treasury_simoleons;
    CHECK(apply(SC3K_CMD_BULLDOZE_RECT, 0, 22, 20, 22, 20) == 10);
    CHECK(meta_a.players[0].treasury_simoleons == money - 10);
}

static size_t buildings(const sc3k_city_state_t *s)
{
    size_t n = 0;
    for (size_t y = 0; y < SC3K_MAX_SIZE; ++y)
        for (size_t x = 0; x < SC3K_MAX_SIZE; ++x) n += s->building_id[y][x] != 0;
    return n;
}

static void test_classic_sc3_five_years(void)
{
    const char *path = "/srv/storage/games/simcity-3000-unlimited/Cities/Berlin, Germany.sc3";
    if (access(path, R_OK) != 0) return;
    bool ok = sc3k_load_sc3_city(path, &state_a, &meta_a);
    CHECK(ok); if (!ok) return;
    CHECK(meta_a.ruleset == SC3K_RULESET_CLASSIC_3000);
    size_t b0 = buildings(&state_a);
    int64_t t0 = meta_a.players[0].treasury_simoleons;
    sc3k_parallel_set_workers(1);
    sc3k_city_state_t *s = step(&state_a, 1800);
    CHECK(buildings(s) >= b0);
    CHECK(meta_a.players[0].treasury_simoleons >= t0);
    uint64_t hashes[2];
    for (int i = 0; i < 2; ++i) {
        ok = sc3k_load_sc3_city(path, &state_a, &meta_a);
        CHECK(ok); if (!ok) return;
        s = step(&state_a, 180);
        hashes[i] = sc3k_sim_hash_state(s, &meta_a);
    }
    CHECK(hashes[0] == hashes[1]);
    ok = sc3k_load_sc3_city(path, &state_a, &meta_a);
    CHECK(ok); if (!ok) return;
    meta_a.ruleset = SC3K_RULESET_HYBRID_SC3500;
    sc3k_cadastral_embed_256_to_1024(&state_a, &meta_a, 256);
    (void)step(&state_a, 30);
    CHECK(meta_a.active_map_size == 1024);
}

static void check_ui_sweep(const sc3k_ui_state_t *ui)
{
    const sc3k_tax_matrix_t *t = &meta_a.players[0].taxes;
    const uint8_t taxes[] = {t->res_low, t->res_med, t->res_high, t->com_svc_low,
        t->com_svc_high, t->com_off_med, t->com_off_high, t->ind_agri,
        t->ind_dirty, t->ind_mfg, t->ind_ht};
    for (size_t i = 0; i < sizeof taxes / sizeof taxes[0]; ++i) CHECK(taxes[i] == 8);
    CHECK(meta_a.ruleset == 0 && meta_a.players[0].auto_water_pipes == 1 &&
          meta_a.players[0].auto_bulldoze == 1);
    sc3k_civic_budget_t cfg = {0};
    CHECK(sc3k_civic_get_budget(ui->ctrl.civic_tile_x, ui->ctrl.civic_tile_y, &cfg));
    CHECK(cfg.auto_scale_enabled == 0 && cfg.funding_percent == 105);
    CHECK(ui->ctrl.selected_district == 1 && meta_a.districts[1].policy_mask == 0x3Fu);
    CHECK(ui->ctrl.selected_line == 1 && meta_a.transit_lines[1].stop_count == 2 &&
          meta_a.transit_lines[1].transit_mode == 1 && meta_a.transit_lines[1].headway_budget_pct == 110);
    const sc3k_trade_contract_t *d = &ui->ctrl.trade_draft;
    CHECK(ui->ctrl.selected_contract == 1 && d->contract_id == 2 && d->seller_player == 0 &&
          d->buyer_player == 1 && d->required_pipe_mask == 0 && d->resource_type == 1 &&
          d->stance == 1 && d->breaker_open == 1 && d->max_units_per_month == 100 &&
          d->price_per_unit == 20 && d->cancellation_penalty == 0);
    CHECK(ui->ctrl.selected_blueprint == 1 && ui->ctrl.rotation_idx == 1 && ui->ctrl.ghost_mode &&
          ui->split_layout == SC3K_SPLIT_VERTICAL && ui->ui_scale > 1.25f &&
          ui->viewports[0].overlay_mask == 0x1FFu);
}

static void tap_rect(sc3k_ui_state_t *ui, sc3k_tool_command_t *cmd, sc3k_ui_rect_t r)
{
    sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_TOUCH_TAP, .source_device = SC3K_INPUT_TOUCH,
                          .x = r.x + r.w / 2, .y = r.y + r.h / 2};
    CHECK(sc3k_ui_handle_event(ui, &state_a, &meta_a, cmd, &ev, 1280, 800));
}

static void test_adaptive_ui_mouse_free(void)
{
    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    sc3k_ui_state_t ui = {0};
    sc3k_ui_init_state(&ui, &meta_a, 1280, 800, 1.0f);
    CHECK(sc3k_ui_effective_font_pt(&ui, 1280, 800) >= 14.0f);
    sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_OPEN_MENU, .source_device = SC3K_INPUT_GAMEPAD};
    sc3k_tool_command_t cmd = {0};
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(ui.ctrl.glyph_set == SC3K_GLYPH_GAMEPAD_XBOX);
    ev.kind = SC3K_UI_EV_NAV_DOWN; ev.is_steam_deck = true;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(ui.ctrl.glyph_set == SC3K_GLYPH_STEAM_DECK);
    ev.kind = SC3K_UI_EV_HANDHELD_PADDLE;
    (void)sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800);
    CHECK(ui.ctrl.glyph_set == SC3K_GLYPH_STEAM_DECK);
    ev.kind = SC3K_UI_EV_NAV_DOWN; ev.source_device = SC3K_INPUT_TOUCH;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(ui.ctrl.glyph_set == SC3K_GLYPH_TOUCH);
    ev.source_device = SC3K_INPUT_MOUSE_KB;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(ui.ctrl.glyph_set == SC3K_GLYPH_MOUSE_KB);
    sc3k_ui_update_ticker(&ui, &state_a, &meta_a, 250);
    CHECK(ui.ctrl.ticker_text[0] != '\0');
    memset(fb, 0, sizeof fb);
    sc3k_ui_render(fb, 1280, 800, &state_a, &ui);
    bool different = false;
    for (size_t i = 1; i < sizeof fb / sizeof fb[0]; ++i) different |= fb[i] != fb[0];
    CHECK(different);

    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    memset(&ui, 0, sizeof ui);
    sc3k_ui_init_state(&ui, &meta_a, 1280, 800, 1.0f);
    ev = (sc3k_ui_event_t){.source_device = SC3K_INPUT_GAMEPAD, .is_steam_deck = false};
    const int counts[] = {14, 4, 7, 4, 7, 14};
    for (int panel = 0; panel < 6; ++panel) {
        if (panel) {
            ev.kind = SC3K_UI_EV_TAB_NEXT;
            CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
        }
        for (int i = 0; i < counts[panel]; ++i) {
            if (i) {
                ev.kind = SC3K_UI_EV_NAV_DOWN;
                CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
            }
            if (panel == 1 && i == 0) continue;
            bool accept = (panel == 0 && i >= 11) || (panel == 1 && (i == 1 || i == 3)) ||
                          (panel == 2 && i > 0) || (panel == 3 && i == 3) ||
                          (panel == 4 && (i == 4 || i == 6)) || (panel == 5 && i >= 5);
            ev.kind = accept ? SC3K_UI_EV_ACCEPT : SC3K_UI_EV_NAV_RIGHT;
            CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
        }
    }
    check_ui_sweep(&ui);
    ev.kind = SC3K_UI_EV_RADIAL_TOGGLE;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(ui.ctrl.radial_open);
    ev.kind = SC3K_UI_EV_RADIAL_PICK; ev.x = 0; ev.y = 1; ev.value = 1;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1280, 800));
    CHECK(cmd.cmd_kind == SC3K_CMD_BUILD_LINE && !ui.ctrl.radial_open);

    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    memset(&ui, 0, sizeof ui);
    sc3k_ui_init_state(&ui, &meta_a, 1280, 800, 1.0f);
    sc3k_ui_rect_t tabs[6], dec[14], inc[14], menu, confirm;
    CHECK(sc3k_ui_layout_rects(&ui, 1280, 800, tabs, dec, inc, 14, &menu, &confirm));
    tap_rect(&ui, &cmd, menu);
    CHECK(ui.ctrl.menu_open);
    for (int panel = 0; panel < 6; ++panel) {
        tap_rect(&ui, &cmd, tabs[panel]);
        CHECK(sc3k_ui_layout_rects(&ui, 1280, 800, tabs, dec, inc, 14, &menu, &confirm));
        for (int i = 0; i < counts[panel]; ++i) tap_rect(&ui, &cmd, inc[i]);
    }
    check_ui_sweep(&ui);
    tap_rect(&ui, &cmd, confirm);
    CHECK(!ui.ctrl.menu_open);
}

static void check_round1_blueprints(void)
{
    const uint8_t zone = 0, util = 0;
    const uint8_t road = SC3K_ROAD_STREET | SC3K_ROAD_ONEWAY_N | SC3K_ROAD_TRUNK_LOCKED;
    const uint16_t building = 0;
    const uint8_t slot = 4;
    const char *tmp_dir = getenv("TMPDIR");
    if (!tmp_dir || !*tmp_dir) tmp_dir = "/tmp";
    char dir[4096];
    const int dir_len = snprintf(dir, sizeof dir, "%s/sc3k_bp_XXXXXX", tmp_dir);
    if (dir_len < 0 || (size_t)dir_len >= sizeof dir) {
        CHECK(false);
        return;
    }
    if (!mkdtemp(dir)) {
        CHECK(false);
        return;
    }

    char bin[sizeof dir + sizeof "/road.bin"], toml[sizeof dir + sizeof "/road.toml"];
    snprintf(bin, sizeof bin, "%s/road.bin", dir);
    snprintf(toml, sizeof toml, "%s/road.toml", dir);
    CHECK(sc3k_blueprint_save_bin(bin, slot, 1, 1, &zone, &road, &util, &building));
    CHECK(sc3k_blueprint_save_toml(toml, slot, 1, 1, &zone, &road, &util, &building));
    CHECK(sc3k_blueprint_load_toml(toml, slot));
    bool loaded = sc3k_blueprint_load_bin(bin, slot);
    CHECK(loaded);

    unlink(bin);
    unlink(toml);
    DIR *entries = opendir(dir);
    CHECK(entries != NULL);
    if (entries) {
        struct dirent *entry;
        while ((entry = readdir(entries)) != NULL) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            CHECK(strstr(entry->d_name, ".tmp.") == NULL);
            CHECK(unlinkat(dirfd(entries), entry->d_name, 0) == 0);
        }
        CHECK(closedir(entries) == 0);
    }
    CHECK(rmdir(dir) == 0);
    if (!loaded) return;

    sc3k_tool_command_t stamp = {.cmd_kind = SC3K_CMD_STAMP_BLUEPRINT, .tool_subtype = slot,
        .start_x = 20, .start_y = 10, .end_x = 20, .end_y = 10};
    int64_t costs[2];
    for (size_t i = 0; i < 2; ++i) {
        const uint16_t x = stamp.start_x, y = stamp.start_y;
        state_a.wealth_tier[y][x] = 3;
        state_a.ghost_blueprint[y][x] = 1;
        costs[i] = sc3k_sim_apply_command(&state_a, &meta_a, &stamp);
        CHECK(costs[i] > 0);
        CHECK(state_a.road_flags[y][x] ==
              (SC3K_ROAD_STREET | (i == 0 ? SC3K_ROAD_ONEWAY_N : SC3K_ROAD_ONEWAY_E)));
        CHECK(state_a.wealth_tier[y][x] == 0);
        CHECK(state_a.ghost_blueprint[y][x] == 0);
        ++stamp.start_x;
        ++stamp.end_x;
        stamp.modifiers = SC3K_MOD_ROTATE_90;
    }
    CHECK(costs[0] == costs[1]);
}

static void check_round1_input(void)
{
    sc3k_input_state_t in;
    sc3k_input_init(&in, 0, meta_a.active_map_size);
    sc3k_tool_command_t cmd = {0};
    sc3k_input_event_t ev = {.kind = SC3K_EV_MOUSE_PIPETTE, .a = in.map_size, .b = 10};
    /* A clamped pipette event would select this building. */
    state_a.building_id[10][in.map_size - 1] = 0x3005;
    CHECK(!sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    CHECK(in.cursor_x == 0 && in.cursor_y == 0);
    CHECK(in.cmd_kind == SC3K_CMD_BUILD_LINE && in.tool_subtype == SC3K_ROAD_STREET);
    CHECK(cmd.cmd_kind == SC3K_CMD_NONE);
    state_a.building_id[10][in.map_size - 1] = 0;

    ev = (sc3k_input_event_t){.kind = SC3K_EV_MOUSE_DOWN, .a = 10, .b = 11};
    CHECK(!sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    ev = (sc3k_input_event_t){.kind = SC3K_EV_TOUCH_CONFIRM_BUTTON, .a = 30, .b = 31};
    CHECK(!sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    CHECK(in.dragging && in.active_device == SC3K_INPUT_MOUSE_KB);
    CHECK(in.anchor_end_x == 10 && in.anchor_end_y == 11 && cmd.cmd_kind == SC3K_CMD_NONE);
    ev = (sc3k_input_event_t){.kind = SC3K_EV_MOUSE_UP, .a = 12, .b = 13};
    CHECK(sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    CHECK(!in.dragging && cmd.cmd_kind == SC3K_CMD_BUILD_LINE);
    CHECK(cmd.start_x == 10 && cmd.start_y == 11 && cmd.end_x == 12 && cmd.end_y == 13);

    cmd = (sc3k_tool_command_t){0};
    ev = (sc3k_input_event_t){.kind = SC3K_EV_TOUCH_DOWN, .a = 14, .b = 15};
    CHECK(!sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    ev = (sc3k_input_event_t){.kind = SC3K_EV_MOUSE_UP, .a = 30, .b = 31};
    CHECK(!sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    CHECK(in.dragging && in.touch_has_anchors && in.active_device == SC3K_INPUT_TOUCH);
    CHECK(in.anchor_end_x == 14 && in.anchor_end_y == 15 && cmd.cmd_kind == SC3K_CMD_NONE);
    ev = (sc3k_input_event_t){.kind = SC3K_EV_TOUCH_CONFIRM_BUTTON};
    CHECK(sc3k_input_feed_event(&in, &ev, &state_a, &cmd));
    CHECK(!in.dragging && cmd.cmd_kind == SC3K_CMD_BUILD_LINE);
    CHECK(cmd.start_x == 14 && cmd.start_y == 15 && cmd.end_x == 14 && cmd.end_y == 15);
}

static void check_round1_render(void)
{
    sc3k_render_ctx_t *ctx = sc3k_render_create(NULL, fb, 64, 64);
    CHECK(ctx != NULL);
    if (!ctx) return;

    sc3k_ui_state_t ui = {.world_meta = &meta_a,
        .viewports = {{.cam_x = 20, .cam_z = 20, .rot = 5},
                      {.cam_x = 20, .cam_z = 20, .rot = 255}}};
    CHECK(sc3k_render_frame(ctx, &state_a, &ui));
    ui.viewports[0].rot = 255;
    CHECK(sc3k_render_frame(ctx, &state_a, &ui));

    uint32_t *pixel = calloc(1, sizeof *pixel);
    CHECK(pixel != NULL);
    if (pixel) {
        sc3k_render_resize(ctx, pixel, 1, 1);
        const sc3k_split_layout_t splits[] = {SC3K_SPLIT_VERTICAL, SC3K_SPLIT_HORIZONTAL};
        for (size_t i = 0; i < sizeof splits / sizeof splits[0]; ++i) {
            uint16_t x, y;
            int view;
            ui.split_layout = splits[i];
            CHECK(sc3k_render_frame(ctx, &state_a, &ui));
            /* The sole pixel belongs to the split divider. */
            CHECK(!sc3k_render_screen_to_tile(ctx, &state_a, &ui, 0, 0, &x, &y, &view));
        }
    }
    sc3k_render_destroy(ctx);
    free(pixel);
}

static void test_round1_regressions(void)
{
    enum { classic_size = 256, offset = (1024 - classic_size) / 2 };
    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    meta_a.active_map_size = classic_size;
    state_a.cadastral_status[0][0] = SC3K_CHUNK_OWNED_ACTIVE;
    state_a.cadastral_status[0][1] = SC3K_CHUNK_OWNED_ACTIVE;
    state_a.cadastral_owner[0][0] = 0;
    state_a.cadastral_owner[0][1] = 0;

    /* Two dry, empty, adjacent chunks give 8192 eligible tiles. */
    for (size_t y = 0; y < SC3K_CHUNK_SIZE; ++y) {
        memset(state_a.terrain_height[y], 64, 2 * SC3K_CHUNK_SIZE);
        memset(state_a.utility_mask[y], 0, 2 * SC3K_CHUNK_SIZE);
    }
    /* Fund the entire fill so a rejection cannot be caused by insufficient funds. */
    meta_a.players[0].treasury_simoleons = 15 * 2 * SC3K_CHUNK_SIZE * SC3K_CHUNK_SIZE;
    int64_t treasury = meta_a.players[0].treasury_simoleons;
    CHECK(apply(SC3K_CMD_FLOOD_FILL_ZONE, 1, 0, 0, 0, 0) < 0);
    size_t committed = 0;
    for (size_t y = 0; y < classic_size; ++y)
        for (size_t x = 0; x < classic_size; ++x) committed += state_a.zone_type[y][x] != 0;
    CHECK(committed == 0);
    CHECK(meta_a.players[0].treasury_simoleons == treasury);

    CHECK(apply(SC3K_CMD_PAINT_DISTRICT, 3, 10, 10, 10, 10) >= 0);
    CHECK(state_a.district_id[10][10] == 3);

    const struct { uint8_t kind; uint16_t subtype, building; } overwrites[] = {
        {SC3K_CMD_BUILD_LINE, SC3K_ROAD_STREET, 0x001d},
        {SC3K_CMD_PLACE_BUILDING, 0x3001, 0x3001},
        {SC3K_CMD_COMMIT_GHOSTS, 0, 0x001d},
        {SC3K_CMD_TERRAFORM, 4, 0x0006},
    };
    const size_t civic_count = sc3k_civic_count();
    for (size_t i = 0; i < sizeof overwrites / sizeof overwrites[0]; ++i) {
        const uint16_t x = 10 + i, y = 10;
        CHECK(apply(SC3K_CMD_PLACE_BUILDING, 0x3005, x, y, x, y) > 0);
        CHECK(sc3k_civic_count() == civic_count + 1);
        if (overwrites[i].kind == SC3K_CMD_COMMIT_GHOSTS)
            state_a.ghost_blueprint[y][x] = 0x4000 | SC3K_ROAD_STREET | SC3K_ROAD_TRUNK_LOCKED;
        CHECK(apply(overwrites[i].kind, overwrites[i].subtype, x, y, x, y) > 0);
        CHECK(state_a.building_id[y][x] == overwrites[i].building);
        CHECK(sc3k_civic_count() == civic_count);
        if (overwrites[i].kind == SC3K_CMD_COMMIT_GHOSTS)
            CHECK(state_a.road_flags[y][x] == SC3K_ROAD_STREET);
    }

    check_round1_blueprints();
    check_round1_input();
    check_round1_render();

    const uint16_t undo_x = SC3K_CHUNK_SIZE + 2, undo_y = 10;
    const size_t chunk = (undo_y / SC3K_CHUNK_SIZE) * SC3K_GRID_CHUNKS + undo_x / SC3K_CHUNK_SIZE;
    CHECK(apply(SC3K_CMD_BUILD_LINE, SC3K_ROAD_STREET, undo_x, undo_y, undo_x, undo_y) > 0);
    const uint64_t tick = meta_a.current_tick;
    sc3k_city_state_t *next = step(&state_a, 1);
    CHECK(meta_a.current_tick == tick + 1);
    memset(next->chunk_dirty_bits, 0, sizeof next->chunk_dirty_bits);
    meta_a.network_graph_dirty = 0;
    CHECK(sc3k_history_undo_last(next, &meta_a, 0));
    CHECK(meta_a.network_graph_dirty == 1);
    CHECK((next->chunk_dirty_bits[chunk / 64] & (UINT64_C(1) << (chunk % 64))) != 0);
    CHECK(next->road_flags[undo_y][undo_x] == 0);

    const sc3k_tool_command_t station = {.cmd_kind = SC3K_CMD_PLACE_BUILDING,
        .tool_subtype = 0x3005, .start_x = 25, .start_y = 26, .end_x = 25, .end_y = 26};
    CHECK(sc3k_sim_apply_command(next, &meta_a, &station) > 0);
    sc3k_civic_budget_t budget = {0};
    CHECK(sc3k_civic_get_budget(station.start_x, station.start_y, &budget));
    budget.auto_scale_enabled = 0;
    budget.funding_percent = 135;
    CHECK(sc3k_civic_set_budget(&budget));
    CHECK(sc3k_civic_count() == civic_count + 1);
    sc3k_cadastral_embed_256_to_1024(NULL, &meta_a, classic_size);
    sc3k_cadastral_embed_256_to_1024(next, NULL, classic_size);
    CHECK(meta_a.active_map_size == classic_size);
    sc3k_transit_line_t line = {.stop_x = {10, 20}, .stop_y = {11, 21},
                                .stop_count = 2, .headway_budget_pct = 100};
    CHECK(sc3k_transit_upsert_line(&meta_a, 0, &line));
    sc3k_cadastral_embed_256_to_1024(next, &meta_a, classic_size);
    CHECK(meta_a.transit_lines[0].stop_x[0] == 10 + offset && meta_a.transit_lines[0].stop_y[0] == 11 + offset &&
          meta_a.transit_lines[0].stop_x[1] == 20 + offset && meta_a.transit_lines[0].stop_y[1] == 21 + offset);
    CHECK(meta_a.active_map_size == 1024);
    CHECK(sc3k_civic_count() == civic_count + 1);
    CHECK(sc3k_civic_get_budget(station.start_x + offset, station.start_y + offset, &budget));
    CHECK(budget.tile_x == station.start_x + offset && budget.tile_y == station.start_y + offset);
    CHECK(budget.auto_scale_enabled == 0 && budget.funding_percent == 135);
    CHECK(sc3k_civic_get_budget(station.start_x, station.start_y, &budget));
    CHECK(budget.auto_scale_enabled == 1 && budget.funding_percent == 100);
}

static void test_round2_ui_regressions(void)
{
    static sc3k_world_meta_t meta_b;
    sc3k_ui_state_t ui = {0};
    sc3k_tool_command_t cmd = {0};
    sc3k_ui_event_t ev = {.kind = SC3K_UI_EV_MOUSE_CLICK, .x = 899, .y = 726};
    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    sc3k_ui_init_state(&ui, &meta_a, 1024, 768, 1.0f);
    uint8_t rot = ui.viewports[0].rot, zoom = ui.viewports[0].zoom;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
    CHECK(ui.viewports[0].rot == ((rot + 3u) & 3u) && ui.viewports[0].zoom == zoom);

    ui.ctrl.active_drawer = 0; ui.ctrl.menu_open = true;
    ev.kind = SC3K_UI_EV_BACK;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
    CHECK(!ui.ctrl.menu_open && ui.ctrl.active_drawer == 0);

    ev = (sc3k_ui_event_t){.kind = SC3K_UI_EV_RADIAL_PICK, .x = 0, .y = 0};
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
    CHECK(cmd.cmd_kind == SC3K_CMD_BUILD_LINE);
    uint16_t subtype = cmd.tool_subtype;
    ev.y = 1;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
    CHECK(cmd.cmd_kind == SC3K_CMD_BUILD_LINE && cmd.tool_subtype != subtype);
    ev.y = 2;
    CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
    CHECK(cmd.cmd_kind == SC3K_CMD_BUILD_LINE && cmd.tool_subtype == 4);
    static const uint16_t expected[] = {101, 102, 103, 8};
    for (ev.y = 3; ev.y < 7; ++ev.y) {
        CHECK(sc3k_ui_handle_event(&ui, &state_a, &meta_a, &cmd, &ev, 1024, 768));
        CHECK(cmd.cmd_kind == SC3K_CMD_BUILD_LINE && cmd.tool_subtype == expected[ev.y - 3]);
    }

    ui.ctrl.active_drawer = -1; meta_a.active_map_size = 128;
    ev = (sc3k_ui_event_t){.kind = SC3K_UI_EV_MOUSE_CLICK, .x = 944, .y = 674};
    CHECK(sc3k_ui_handle_event(&ui, &state_a, NULL, &cmd, &ev, 1024, 768));
    CHECK(ui.viewports[0].cam_x >= 63.0f && ui.viewports[0].cam_x <= 65.0f &&
          ui.viewports[0].cam_z >= 63.0f && ui.viewports[0].cam_z <= 65.0f);

    ui.city_info.valid = true; ui.city_info.population = 12345;
    strcpy(ui.city_info.city_name, "Old City");
    meta_a.current_tick = 1;
    sc3k_ui_update_ticker(&ui, &state_a, &meta_a, 0);
    CHECK(ui.display_population_valid);
    ui.city_info.population = 67890;
    strcpy(ui.city_info.city_name, "New City");
    ++meta_a.global_seed;
    sc3k_ui_update_ticker(&ui, NULL, &meta_a, 0);
    CHECK(strstr(ui.ctrl.ticker_text, "New City") && strstr(ui.ctrl.ticker_text, "POP: 67,890"));
    sc3k_sim_init(&state_b, &meta_b, 2, SC3K_RULESET_HYBRID_SC3500);
    meta_b.current_tick = 1; meta_b.current_month_index = meta_a.current_month_index;
    sc3k_ui_init_state(&ui, &meta_b, 1024, 768, 1.0f);
    CHECK(!ui.display_population_valid ||
          ui.display_population == sc3k_display_population(&ui.city_info, &state_b, &meta_b));
}

static void test_bridges_tunnels_and_underground(void)
{
    sc3k_sim_init(&state_a, &meta_a, 1, SC3K_RULESET_HYBRID_SC3500);
    meta_a.active_map_size = 64;
    meta_a.players[0].treasury_simoleons = 50000;
    state_a.cadastral_status[0][0] = SC3K_CHUNK_OWNED_ACTIVE;
    state_a.cadastral_owner[0][0] = 0;
    for (int x = 5; x <= 8; ++x) state_a.utility_mask[10][x] |= SC3K_UTILITY_WATER_TILE;

    CHECK(apply(1, 105, 4, 10, 9, 10) == 300);
    for (int x = 4; x <= 9; ++x) {
        CHECK(state_a.building_id[10][x] == 0x0022);
        CHECK(state_a.road_flags[10][x] & 1);
    }
    CHECK(apply(1, 106, 4, 11, 9, 11) == 360);
    for (int x = 4; x <= 9; ++x) {
        CHECK(state_a.building_id[11][x] == 0x0036);
        CHECK(state_a.utility_mask[11][x] & SC3K_UTILITY_RAIL);
    }
    CHECK(apply(1, 107, 12, 12, 14, 12) == 240);
    for (int x = 12; x <= 14; ++x) CHECK(state_a.building_id[12][x] == 0x0024);
    CHECK(apply(1, 108, 16, 12, 16, 12) == 100);
    CHECK(state_a.building_id[12][16] == 0x2BF0);
    CHECK((state_a.road_flags[12][16] & 5) == 5);
    CHECK(apply(11, 0, 0, 0, 0, 0) == 0);
    CHECK(state_a.building_id[12][16] == 0 && state_a.road_flags[12][16] == 0);

    CHECK(apply(1, 103, 20, 20, 24, 20) == 25);
    CHECK(apply(1, 104, 20, 20, 24, 20) == 200);
    state_a.utility_mask[20][20] |= 2;
    state_a.utility_mask[20][21] |= 2;

    const size_t bytes = 320u * 240u * sizeof(uint32_t);
    uint32_t *buf_a = calloc(1, bytes), *buf_b = calloc(1, bytes);
    CHECK(buf_a != NULL && buf_b != NULL);
    sc3k_render_ctx_t *ctx = buf_a ? sc3k_render_create(NULL, buf_a, 320, 240) : NULL;
    CHECK(ctx != NULL);
    if (ctx && buf_b) {
        sc3k_ui_state_t ui = {.world_meta = &meta_a,
            .viewports = {{.cam_x = 16, .cam_z = 16, .zoom = 2}}};
        CHECK(sc3k_render_frame(ctx, &state_a, &ui));
        sc3k_render_resize(ctx, buf_b, 320, 240);
        ui.viewports[0].overlay_mask = SC3K_OVERLAY_UNDERGROUND;
        CHECK(sc3k_render_frame(ctx, &state_a, &ui));
        CHECK(memcmp(buf_a, buf_b, bytes) != 0);
        const uint32_t overlays[] = {SC3K_OVERLAY_POWER_GRID, SC3K_OVERLAY_WATER_GRID,
            SC3K_OVERLAY_CRIME, SC3K_OVERLAY_FIRE_HAZARD, SC3K_OVERLAY_AURA};
        for (size_t i = 0; i < sizeof overlays / sizeof overlays[0]; ++i) {
            ui.viewports[0].overlay_mask = overlays[i];
            CHECK(sc3k_render_frame(ctx, &state_a, &ui));
        }
    }
    sc3k_render_destroy(ctx);
    free(buf_a);
    free(buf_b);
}

int main(void)
{
    adainit();
    test_xa_audio();
    test_hybrid_economy_and_civic();
    test_classic_sc3_five_years();
    test_adaptive_ui_mouse_free();
    test_round1_regressions();
    test_round2_ui_regressions();
    test_bridges_tunnels_and_underground();
    adafinal();
    if (failures) { fprintf(stderr, "M4 gate: %d failure(s)\n", failures); return 1; }
    puts("GATE M4 PASS");
    return 0;
}
