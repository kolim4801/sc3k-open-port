#include "sc3k_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void adainit(void);
extern void adafinal(void);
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

int main(void)
{
    adainit();
    test_xa_audio();
    test_hybrid_economy_and_civic();
    test_classic_sc3_five_years();
    test_adaptive_ui_mouse_free();
    adafinal();
    if (failures) { fprintf(stderr, "M4 gate: %d failure(s)\n", failures); return 1; }
    puts("GATE M4 PASS");
    return 0;
}
