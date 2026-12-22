# sc3k-open-port — C23 + Ada 2022 city simulation

> **v0.1.0 Early Preview — Active Development**  
> Build from source. GPL-3.0-or-later; zero game data is shipped. Supply your own legally owned *SimCity 3000 Unlimited* installation.

[Project Website](https://goodoldgames.dev/en/page/simcity-3000) · [Public Source Repo](https://github.com/kolim4801/sc3k-open-port) · [Original Game (GOG.com)](https://www.gog.com/en/game/simcity_3000_unlimited) · [Bug Forum](https://goodoldgames.dev/en/social/hashtag/bugreport?content_type=thread) · [Donate](https://goodoldgames.dev/en/page/donate)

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
