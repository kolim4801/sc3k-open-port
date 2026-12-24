# sc3k-open-port — C23 + Ada 2022 city simulation with authentic SimCity 3000 Unlimited runtime UI

> **v0.2.4 Early Preview — Active Development**
> Linux `x86_64` and ARM64 (`aarch64`) `.run` and `.tar.gz` packages and a source archive are available. `x86_64` ships the full SDL3 GUI, Audio, Headless, and Dedicated Server; `aarch64` ships the full SDL3 GUI, Audio, Headless, and Dedicated Server (`SC3K_AARCH64_SDL3=1`, with zero-SDL3 `sc3k-dedicated`). Windows and macOS builds are not shipped yet. GPL-3.0-or-later; zero game data is shipped. Supply your own legally owned *SimCity 3000 Unlimited* installation.

[Project Website](https://goodoldgames.dev/en/page/simcity-3000) · [Public Source Repo](https://github.com/kolim4801/sc3k-open-port) · [Original Game (GOG.com)](https://www.gog.com/en/game/simcity_3000_unlimited) · [Bug Forum](https://goodoldgames.dev/en/social/hashtag/bugreport?content_type=thread) · [Donate](https://goodoldgames.dev/en/page/donate)

## Downloads (v0.2.4)

Download from [GitHub Releases](https://github.com/kolim4801/sc3k-open-port/releases/tag/v0.2.4). See also the [project website](https://goodoldgames.dev/en/page/simcity-3000).

- `sc3k-open-port-0.2.4-linux-x86_64.run` (~632 KiB) — self-extracting installer.
- `sc3k-open-port-0.2.4-linux-x86_64.tar.gz` (~631 KiB) — portable archive.
- `sc3k-open-port-0.2.4-linux-aarch64.run` (~617 KiB) — self-extracting full SDL3 GUI/headless/dedicated installer.
- `sc3k-open-port-0.2.4-linux-aarch64.tar.gz` (~616 KiB) — portable full SDL3 GUI/headless/dedicated archive.
- `sc3k-open-port-0.2.4-src.tar.gz` — committed clean-room source archive.
- `sc3k-open-port-0.2.4-SHA256SUMS.txt` — combined SHA-256 checksums for all five archives.

## Installer Quickstart (`.run`)

```sh
sha256sum -c sc3k-open-port-0.2.4-SHA256SUMS.txt --ignore-missing
sh ./sc3k-open-port-0.2.4-linux-x86_64.run --data-dir /path/to/simcity-3000-unlimited
"$HOME/.local/bin/sc3k-client" --load-city "/path/to/simcity-3000-unlimited/Cities/Berlin, Germany.sc3"
```

The installer also supports `--engine-only`, `--no-launcher`, and `--force`.

## Verified Real-Hardware Results (v0.2.4)

| System | Results |
| --- | --- |
| MSI Claw (`x86_64`, Intel LNL 8-core, 32 GB RAM) | `test_determinism_sha256` MATCH: `SHA256=47d03d2d3f0687fee95065127f621a3fd2b9b97f7d2e14c9ecec8407dd412b08`, `HASH=0x18fc382c9c21f3c6`. `bench_megacity_1024` (256 sectors, 1,048,576 commuters, 200 ticks): **`GATE M6 MEGACITY PASS`**; 8 workers `p50=1.486ms`, `p95=1.562ms`, `p99=2.124ms`, `max=2.178ms`; 4 workers `p50=2.583ms`, `p95=2.769ms`, `p99=3.775ms`, `max=3.831ms`; `SIM_HASH_STATE=12043826715168998684`. `test_m2_gate`: `floodfill_1024_ms=0.596ms`, `floodfill_delta_ms=0.309ms` (blueprint file assertions failed on Claw because `/srv/storage/tmp` does not exist there; floodfill target passed on delta `0.309ms`, raw `0.596ms` vs `0.5ms` limit). |
| Khadas VIM1S (`aarch64`, ARM Cortex-A35 4-core, 2 GB RAM) | `test_determinism_sha256` MATCH: `SHA256=47d03d2d3f0687fee95065127f621a3fd2b9b97f7d2e14c9ecec8407dd412b08`, `HASH=0x18fc382c9c21f3c6`. `bench_megacity_1024 --no-fail-timing --ticks 32` (256 sectors, 1,048,576 commuters): 4 workers `p50=22.797ms`, `p95=23.070ms`, `p99=27.647ms`, `max=27.647ms`; 8 workers `p50=24.135ms`, `p95=27.974ms`, `p99=28.143ms`, `max=28.143ms`; `SIM_HASH_STATE=17199452526867422924`. |
| `.run` Installer E2E (`x86_64`) | An isolated `HOME` installation against retail *SimCity 3000 Unlimited* data booted `Berlin, Germany.sc3`: `tick=1`, `pop=794,278`, `treasury=§117,006`, `ytd=+§257`. |
| `aio-rs` | 19/19 `ctest`, 15/15 retail cities, loopback MP, and 27,400+ ASan+UBSan+LSan fuzz cases passed. Zero GCC/Clang analyzer warnings. `qemu-aarch64` reported `GATE M1 PASS`. |

## Architecture

- Hybrid C23 + Ada 2022 engine with one frozen FFI header, `include/sc3k_bridge.h`.
- 1024×1024 cache-line-aligned SoA ping-pong arenas; zero heap allocations inside `sc3k_sim_step_tick`.
- Bit-identical `x86_64` / `aarch64` determinism: `SHA256=47d03d2d3f0687fee95065127f621a3fd2b9b97f7d2e14c9ecec8407dd412b08`.
- Classic 3000 and Hybrid SC3500 rulesets, with districts, transit lines, trade contracts, co-op cadastral sectors, splitscreen, delta undo, and self-hosted lockstep.

## Retail `SC3U.exe` parity

Verified Phase 1 headless results; demand values are R/C/I.

| City | Results |
| --- | --- |
| Berlin (`Berlin, Germany.sc3`) | `2/9/2067` `pop=794,278`, `§117,006`, `ytd=+§257`, `demand=72/55/-106` → `3/1/2067` `pop=795,493`, `§117,006`, `ytd=+§503` → `12/31/2067` `pop=796,783`, `§117,006`, `ytd=+§2,696` → `1/1/2068` `§119,928`, `ytd=§0` → `1/1/2069` `§122,577` → `1/1/2070` `§125,110` → `1/15/2072` `pop=800,199`, `§130,550`, `buildings=14,027` (`demand=34/22/90`). |
| Mount Herrang | `12/24/2007` `pop=23,164`, `§57,766`, `ytd=+§4,789`, `demand=89/1/-35` → `1/1/2008` `pop=23,301`, `§62,968`, `ytd=§0`. |
| Roadless Paradise | `1/1/2000` `pop=0`, `§24,835`, `demand=0/0/0` → `1/1/2001` `pop=0`, `§22,891`. |
| Seoul | `1/3/1999` `pop=498,577`, `§97,931`, `demand=58/44/53` → `1/3/2000` `pop=527,841`, `§73,734`. |

Retail `SC3U.exe` settles annually on `1/1/YYYY` (Berlin: `§117,006` → `§118,239` → `§118,852` → `§120,086`).

## Build and run

Install GCC/GNAT with C23 and Ada 2022 support, CMake, GPRbuild, and SDL3 development libraries. GPRbuild also supports `aarch64` cross-compilation with the appropriate cross toolchain.

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
./bin/Release/sc3k-client --data-dir /path/to/simcity-3000-unlimited --load-city "/path/to/simcity-3000-unlimited/Cities/Berlin, Germany.sc3"
```

The simulation starts paused; `--unpaused` overrides paused startup. The repository ships zero game files: users must provide their own *SimCity 3000 Unlimited* installation. See [LEGAL.md](LEGAL.md) and [LICENSE](LICENSE).
