# Changelog

## v0.1.0

- Linux `x86_64` and `aarch64` release packages and source archive; `VERSION`, `tools/make-run.sh`, and `tools/make-release.sh` support release generation.
- `packaging/linux/install`: atomic no-replace hard-link publication without `--force` and a shared `HOME` wrapper lock.
- Verified `.run` installer end to end with retail data and the Berlin city; verified determinism and Megacity benchmarks on MSI Claw (`x86_64`) and Khadas VIM1S (`aarch64`).
- C23 + Ada 2022 M1–M6 engine architecture: 1024×1024 SoA zero-allocation core, deterministic x86_64/aarch64 simulation, Classic 3000 and Hybrid SC3500 rulesets, self-hosted lockstep, and splitscreen.
- Retail `SC3U.exe` parity work: annual `1/1` budget settlement, Gregorian month rollover, full `.sc3` budget tail and loans, R/C/I demand and meter, Classic `§10` bulldoze, paused startup, and building decay, abandonment, and density lifecycle.
- Lossless `0xC4` inline budget with `0xC3`→`0xC4` migration, `Settle_Classic_YTD` on attach, and `Cached_Meta` treasury synchronization.
