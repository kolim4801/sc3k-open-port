# Changelog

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
