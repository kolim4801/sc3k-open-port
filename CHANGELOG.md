# Changelog

## v1.0.1

- **Classic simulation parity.** Fixed ping-pong dirty-chunk desynchronization between Ada and the C sidecar in `SC3K.Bridge.Sim_Step_Tick`. Preserved loaded `.sc3` land values in Classic budget mode and corrected the 24-byte shift in neighbor-deal expense offsets (`+404` YTD and `+428` monthly). Suppressed spurious day-1 monthly passes in loaded and new cities, and limited monthly auto-consolidation to newly grown placeholder lots (`0x0010`–`0x0013`). Added retail SC3KU power plant capacities, eliminating false brownouts such as Moscow's. Calibrated Classic negative-demand decay and regrowth at the neutral 7% tax rate, and implemented footprint-aware monthly retail RCI lot abandonment in `sim_classic_ext.c`.
- **Berlin parity and determinism.** Over three annual settlements, `Berlin, Germany.sc3` reached `§118,798` → `§119,394` → `§120,108` against retail `SC3U.exe`'s `§118,239` → `§118,852` → `§120,086` (`+§22` / `+0.02%` at year three), with a dip year of `+§596` and a rebound year of `+§714`. Preserved exact golden determinism (`SHA256=47d03d2d3f0687fee95065127f621a3fd2b9b97f7d2e14c9ecec8407dd412b08`).
- **Archives and scenarios.** Skipped `0xFFFFFFFF` tombstones in retail `.IXF`/`.DAT` indexes, fixing 58 archives including scenario text tables and `BAT.DAT`. Fixed case-insensitive title-only scenario event dispatch with or without the `.SNR` suffix. Wired `sc3k_sim_ext_setup_scenario_assets()` to resolve `.SNR` TGI string tables through `sc3k_assets_get_scenario_string()`, including for renamed scenario files. Corrected the `TXES` disaster upper bound for SC3KU disasters 7–9 (included since `fd39a0b`, verified by TXES 7–9 round-trip tests).
- **Custom buildings and save compatibility.** Decoded `0x07f0` isometric renders across all 17 retail `.bld` files, with `0x0ef1` fallback, and parsed building categories. Mapped custom placements to exact-footprint retail fallbacks in retail-compatible `.sc3` exports and companion retail blobs, failing closed when assets are missing. Preserved lossless native `TC3L` + `TXES` round-trips with automatic reference capture.
- **Audio parity.** Corrected Tornado SFX (`disasters/Trnado.WAV`) and added dedicated Whirlpool, Space Junk, Locusts, and Toxic Cloud SFX. Wired retail 22050 Hz disaster ambience (`WhirDst1.XA`, `RIOT.XA`, `TXICLOUD.XA`, `LocustBy.XA`, `UFOCIR.XA`, `SphitBg1.XA`, `QKCARZM4.XA`, and `THUNDER.XA`). Mapped industrial (`INDGEN.XA`), reward (`GYSER`, `CAMPUS`, `MEDRES`, `SCICNTR`, `MAYOR`, `ARTCNTR`, and `GOLF`), and landmark (`LANDMRK.XA`) query sounds, and sorted `MUSIC/` tracks deterministically.

## v1.0.0

- **60-Round Stable Release:** 20 SC3KU parity rounds, 20 smoothness rounds, and 20 zero-compromise performance rounds.
- **Classic 3000 Unlimited Parity:** Lossless `TC3L v3` + `TXES v7` saves and strict retail-compatible `.sc3` export; all 13 retail `.SNR` scenarios, including 3 interactive tutorials, opening disasters and briefing; citizen petitions (`V`); all 9 SC3KU disasters, including Whirlpool, Space Junk and Plague of Locusts; 22 ordinances, 12 rewards, 5 Business Deals, Historical building lock, city signposts (`Shift+S`), decade/population milestones, `Ctrl+Alt+Shift+C`/`F9` cheat console, full Landscape/Utilities/Civic drawers, clickable rolling news ticker, `F12` photo album, `F4` auto-bulldoze, custom `.bld` buildings, 4-frame advisor portraits, 19-track `.xa` jukebox, density/disaster ambient audio, query SFX, and MP `sim_ext` lockstep (`NET_MAGIC` v3, `EXTS` v6).
- **Smoothness:** Damped camera inertia/glide, zoom-to-cursor, minimap drag scrubbing, `F6` edge-pan, smooth shake decay, audio voice stealing and smoothstep crossfade, dialog wheel scroll/hover/keyboard navigation/resize clamping, multi-tile valid/invalid footprint preview, drag tile-count badge, HUD tooltips, smooth continuous Day/Dusk/Night cycle, `F7` 2-slot autosave ring, 100ms frame-delta clamp, trackpad zoom debounce, `Ctrl+Z` undo, and Save dialog native vs retail-compat toggle.
- **Zero-Compromise Performance:** Lock-free O(1) occupant sprite cache, per-row opaque sprite bounds, SSE2/ARM NEON masked `draw_slice()` blitter, per-view terrain vertex height cache, SIMD triangle/UI fills and time-of-day tint, division-free exact `mix_rgb`/`blend`, diagonal isometric frustum pre-clip, 64-bit word terrain hashing and SWAR water scans, active-voice audio fast path, and SSE2 bit-exact chunk diffusion. `BENCH M1 TOTAL`: `213.4 -> 358.3 FPS` (+68%); `zoom=4`: `181.2 -> 524.0 FPS` (2.9x); `BENCH M6 SPLIT_V`: `405.7 -> 635.8 FPS` (+57%). Frozen ABI, `0` hot-path allocations, zero-SDL3 dedicated server, and exact golden determinism `SHA256=47d03d2d3f0687fee95065127f621a3fd2b9b97f7d2e14c9ecec8407dd412b08`.

## v0.2.4

Five rounds of bug-hunt hardening (`69ec198`, `44a08ac`, `d91f420`).

- Ada simulation and bridge validate district bounds before traversal, unregister civic stations on building overwrite (`Cmd_Kind` `1`, `4`, `6`, and `8` subtype `4`), and shift civic stations safely and transit stops correctly during `256→1024` embeds. Flood fill fails closed above 4096 tiles, and trunk checks mask bit `0x20`.
- Blueprint road costs are rotation-invariant, and non-ghost placement resets `Wealth_Tier` and `Ghost_Blueprint`. Trade cancellation verifies both parties and transfers only the stored penalty. Undo preserves dirty flags on tick or sequence mismatch. Double-buffered `Cached_Meta`, `Traffic`, and `Transit` snapshots allocate no memory.
- Input and platform fixes enforce the gamepad `block_ui_mutate` guard, allow gamepad dismissal of Tile Query, prevent SDL3 touch coordinate double-scaling, handle `SDL_EVENT_RENDER_DEVICE_RESET` and `SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED`, accumulate fractional wheel input, retain the active splitscreen edge-pan viewport, and track drag device ownership.
- The C client decouples `sc3k_net_queue_trade` while preserving creation order, rejects `--bench-m6 --load-city`, flushes and renders before screenshots, and saves BIN/TOML blueprints atomically.
- Render and UI fixes clamp the splitscreen divider to framebuffer bounds even at `1×1`, normalize rotation, protect the minimap with a mutex, and key the population cache by stable identity. Minimap buttons are hit-tested in reverse draw order, `BACK` prioritizes modals, Tile Query leaves room for its OK button, and `radial[4][7]` exactly matches `src_c/input_unified.c`.
- Lockstep networking packs client `TURN_INPUT` messages within a 1200 B UDP payload budget and treats `EMSGSIZE` as non-retryable via `transport_failed`. It removes `SO_REUSEADDR`, gates joins and wait-peers on session `ticks_committed`, pre-validates provisional `ACT_ATTACH` commands and accepts or rejects them at commit, and expires peers after 10 s at the turn barrier with a disconnect ACK and same-endpoint slot reclaim.
- Archives and codecs enforce strict IXF/BMP/XA/RefPack validation. The `.sc3` loader detects early zone grids and 24-byte network summaries in saves including `Roadless Paradise.sc3` and `TUTORIAL.SC3`. GCC `-fanalyzer` and Clang `--analyze` reported zero warnings.
- Verification passed 19/19 `ctest` tests, 15/15 retail cities, loopback multiplayer, and 27,400+ ASan+UBSan+LSan fuzz cases. `qemu-aarch64` reported `GATE M1 PASS`, and the bit-identical determinism SHA-256 remained unchanged.

## v0.2.3

- Adaptive VSync (`SDL_SetRenderVSync` with `--vsync 0|1`), `SDL_LockTexture` presentation, `SDL_SCALEMODE_NEAREST`, HiDPI pixel-exact window sizing (`SDL_GetWindowSizeInPixels` and `SDL_ConvertEventToRenderCoordinates`), and smart 120 Hz fallback frame pacing when hardware VSync is unavailable.
- Smooth `dt`-driven held `WASD`/Arrow panning with exponential damping, non-HUD screen-edge scrolling, rotation-aware gamepad stick panning, and zoom-to-cursor mouse wheel anchoring (`sc3k_render_screen_to_world_f`).
- Smooth bilinear camera elevation interpolation across hills and slopes (`camera_scene`), surgical chunk invalidation on single-player edits (`sc3k_render_invalidate_cmd`), and non-blocking simulation worker handoff (`pipe_try_finish` with per-tick metadata snapshot).
- Precomputed 64×64 grass/water grain LUTs with per-tile shade tables, `O(N)` stable counting sort for sprite slices, hoisted scanline row pointers, and cached diamond minimap coordinates and pixels. `BENCH M1` `zoom=3`: `110.4` → `138.8 FPS`, `zoom=4`: `141.2` → `160.3 FPS`, `TOTAL`: `185.6 FPS`; `BENCH M6` `SPLIT_V`: `420.9 FPS`, `SPLIT_H`: `458.3 FPS` under shared host load.
- Queue-depth audio pacing using `SDL_GetAudioStreamQueued` (targeting ~93 ms buffered) to eliminate crackles after slow frames.
- Enabled native `aarch64` SDL3 GUI and Audio builds (`SC3K_AARCH64_SDL3=1` default in `sc3k_port.gpr`), keeping `sc3k-dedicated` zero-SDL3.

## v0.2.2

- Authentic SimCity 3000 above-ground terrain colors sampled from `PALLAND.BMP` rows `0..252` instead of the underground mud half, with `min_land` and `found_land` dry-map handling.
- Tile-anchored deterministic grass grain texture, subtle river ripple shimmer, deep-blue SC3K river water, and subtle dark-green isometric tile gridlines (`src_c/render_iso.c`).
- Boosted Residential unbuilt zone emerald tint blend (`165u`) for clear contrast over lush green meadow grass, with zero simulation or determinism hash impact.

## v0.2.1

- Authentic SimCity 3000 unbuilt zone ground tinting and isometric gridlines for Residential, Commercial, and Industrial zones (`zone_type` 1/2/3 in `src_c/render_iso.c`).
- Auto-connecting street display tiles (straight, corner, T-junction, and 4-way crosswalk retail tiles with valid `rgba` guard).
- Pure-renderer fallback retail sprites and accurate footprints for player-placed utilities (`0x00CF` Coal Power Plant, `0x00EB` Water Tower), civic stations (`0x00D1`–`0x00D4`), and newly sprouted 1×1 R/C/I buildings (`0x0010`–`0x0013`) with zero simulation or determinism hash impact.
- Fixed swapped Power/Water utility bit readout in the Tile Query popup (`src_c/ui_adaptive.c`).

## v0.2.0

- Authentic SimCity 3000 Unlimited runtime UI: a `fmt=2` bitmap decoder for `pf=7` RGB565 (`0xf81f` transparency) and `pf=3` grayscale, raw or RefPack-compressed, loads original UI sprites directly from the user's legal `Apps/Res/UI/Shared/*.ixf` archives. This is 100% clean-room; zero game assets are committed.
- Classic cloud sidebar with 9 glowing tool pills and pop-out circular icon drawers mapped to distinct engine tools, plus high-DPI scaling and sprite-less beveled fallbacks.
- Bottom cloud dock with green scrolling news ticker, 4 info boxes (city, pop, § funds, date), live R/C/I demand meter, Pause/Play/Speed LEDs, bright green `?` Query button, and News button.
- Interactive diamond minimap with water, zones, roads, and terrain; an exact camera-marker box synced to `minimap_tile()`; and zoom/rotate/layers 4-frame button strips.
- Periwinkle-blue Budget/Civic/Districts/Transit/Trade/Tools modal with focused-row highlight, slider tracks and knobs, Funds/YTD footer, `SYS` checkmark button, and Tile Query popup (mouse and touch).

## v0.1.0

- Linux `x86_64` and `aarch64` release packages and source archive; `VERSION`, `tools/make-run.sh`, and `tools/make-release.sh` support release generation.
- `packaging/linux/install`: atomic no-replace hard-link publication without `--force` and a shared `HOME` wrapper lock.
- Verified `.run` installer end to end with retail data and the Berlin city; verified determinism and Megacity benchmarks on MSI Claw (`x86_64`) and Khadas VIM1S (`aarch64`).
- C23 + Ada 2022 M1–M6 engine architecture: 1024×1024 SoA zero-allocation core, deterministic x86_64/aarch64 simulation, Classic 3000 and Hybrid SC3500 rulesets, self-hosted lockstep, and splitscreen.
- Retail `SC3U.exe` parity work: annual `1/1` budget settlement, Gregorian month rollover, full `.sc3` budget tail and loans, R/C/I demand and meter, Classic `§10` bulldoze, paused startup, and building decay, abandonment, and density lifecycle.
- Lossless `0xC4` inline budget with `0xC3`→`0xC4` migration, `Settle_Classic_YTD` on attach, and `Cached_Meta` treasury synchronization.
