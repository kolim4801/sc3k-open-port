# SimCity 3000 / SC3500 Clean-Room Engine-Port – Master-Spezifikation v2.5

> **Single Source of Truth für autonome KI-Agenten & Entwickler**
> - **Status:** Finale, konsolidierte Referenz (ersetzt alle älteren Entwürfe v1.0 – v2.4)
> - **Zielarchitektur:** Hybrid **C23** (Plattform, Codecs, Renderer, Input, Lockstep-Netzwerk) + **Ada 2022** (Deterministischer Multi-Core-Simulationskern)
> - **Asset-Policy:** Strikter Clean-Room-Ansatz. Lädt zur Laufzeit originale `.ixf`-, `.dat`-, `.sc3`- und `.xa`-Dateien aus einer vorhandenen *SimCity 3000 / SimCity 3000 Unlimited (Deutschland)*-Installation (Retail/GOG). Null eingebettete proprietäre Grafiken oder Sounds; null neue Grafik-Sprites erforderlich.

---

## 1. Architektur-Entscheidung & Leitplanken

Eine Städtebausimulation skaliert auf modernen Mehrkern-CPUs über **Cache-Lokalität (Structure of Arrays)**, **Zero-Heap-Allocation im Spiel-Loop** und **bitgenauen Determinismus**, nicht über handgeschriebenes Assembly.

| Kriterium | Assembly (`x86_64`) | Reines Ada 2022 | Gewählte Architektur: **C23 (I/O) + Ada 2022 (Core)** |
| :--- | :--- | :--- | :--- |
| **Multi-Core / Threading** | Manuell, extrem fehleranfällig | Nativ (`parallel for`, `task`, `protected`) | Nativ im Ada-Core, lock-freies Double-Buffering |
| **SIMD-Vektorisierung** | Handgeschrieben pro ISA (`AVX2`/`NEON`) | Automatisch über 64-Byte-aligned SoA | Automatisch durch GCC/GNAT & Clang auf allen Ziel-CPUs |
| **Portabilität** | Keine (Bindung an eine CPU-Familie) | Hoch (`x86_64`, `aarch64`, `riscv64`) | Nativ auf Desktop, Handhelds (Steam Deck/ARM) & Linux-Servern |
| **OS-, Codec- & GPU-I/O** | Fragiles manuelles ABI-Handling | Via `Interfaces.C` möglich, teils sperrig | Direkt in C23 (`mmap`, SDL3/KMS, Audio-Ringbuffer, UDP) |
| **Koordinaten-Sicherheit** | Keine Prüfung gegen 8-Bit-Überläufe | Starke Range-Typen (`0 .. 1023`) | Volle Checks im Debug-Build, Zero-Cost (`-gnatp`) im Release |

### Verbindliche Anti-Bloat-Regeln für alle Agenten
1. **Keine neuen Gebäude- oder Fahrzeug-Sprites:** Alle Erweiterungen aus *SimCity 4 Rush Hour* und modernen Städtebauspielen (*Cities: Skylines* / *Anno*) müssen ausschließlich über Ada-Simulationslogik und prozedurale C23-Vektor-/Shader-Overlays (Linien, Pfeile, SDF-Text, Alpha-Ghosting, Farb-Grading) realisiert werden.
2. **Kein kontinuierliches 3D-Freiform-Terraforming:** Das diskrete Höhenraster von SC3K bleibt erhalten, damit alle originalen 2D-Slope- und Brücken-Sprites zu 100 % passen.
3. **Keine neuen Verkehrsnetz-Grafiken:** Keine Monorail, Hochbahn oder Mautbrücken-Modelle. Stattdessen werden vorhandene Straßen-, Alleen-, Bus-, Schienen- und U-Bahn-Sprites um moderne Linien-, Vorfahrts- und Zoll-Mechaniken aufgewertet.
4. **Kein `malloc` / `realloc` im Tick-Loop:** Die gesamte 1024×1024-Welt wird beim Start statisch in zwei Ping-Pong-Arenen (`State_A`, `State_B`) reserviert.

---

## 2. Repository- & Modulstruktur für Multi-Agenten-Teams

Die Codebasis ist strikt entlang der einzigen FFI-Header-Datei `include/sc3k_bridge.h` getrennt, sodass C23- und Ada-Agenten unabhängig voneinander kompilieren und testen können:

```text
sc3k-open-port/
├── alire.toml                        # Alire Workspace-Manifest
├── sc3k_port.gpr                     # GNAT Projektdatei (Ada 2022 + C23 Linker-Steuerung)
├── CMakeLists.txt                    # C23 Plattform-, Codec-, UI- & Dedicated-Server-Build
├── include/
│   └── sc3k_bridge.h                 # EINZIGE FFI-Schnittstelle zwischen C23 und Ada 2022
├── src_c/                            # C23 Plattform-, Codec-, UI- & Netzwerk-Schicht
│   ├── platform_sdl3.c               # Fenster, DPI-Erkennung, GPU-Textur-Atlas, Audio-Callback
│   ├── archive_ixf_dat.c             # mmap-basierter Zero-Copy-Reader für .ixf, .dat und .sc3
│   ├── codec_refpack_lzo.c           # RefPack/QFS- (0x10FB/0x90FB) und MiniLZO-Dekompressor
│   ├── codec_xa_audio.c              # EA .xa ADPCM Stream-Decoder & Stereo-Split-Mixer
│   ├── render_iso.c                  # 2:1 Isometrie-Renderer, Vertical Slicing, Overlays, Splitscreen
│   ├── input_unified.c               # Maus/KB, Gamepad, Handheld (Trackpad/Gyro) & Multi-Touch
│   ├── ui_adaptive.c                 # SDF-HUD (100-200%), Radialmenüs, Blueprints, Handels-UI
│   └── net_selfhost.c                # Self-Hosted Lockstep-Host & Headless-Server (sc3k-dedicated)
├── src_ada/                          # Ada 2022 Deterministischer Multi-Core-Simulationskern
│   ├── sc3k.ads                      # Globale Konstanten, Basis-Subtypen & Ruleset-Profile
│   ├── sc3k-types.ads                # SoA-Speicherlayout, Bitmasken, Steuer- & Vertrags-Records
│   ├── sc3k-prng.ads / .adb          # Deterministischer Chunk-PRNG (xoshiro256**)
│   ├── sc3k-cadastral.ads / .adb     # 16x16 Sektor-Landkauf, Spieler-Hoheit & Beitritts-Anknüpfung
│   ├── sc3k-districts.ads / .adb     # Stadtbezirke (Districts) & lokale Richtlinien-Bitmasken
│   ├── sc3k-networks.ads / .adb      # 64-Bit Strom-/Wasser-Floodfill, Auto-Pipes & HPA*-Portale
│   ├── sc3k-transit.ads / .adb       # Echte ÖPNV-Linien (Bus/Schiene/U-Bahn) & Kreuzungs-Regeln
│   ├── sc3k-traffic.ads / .adb       # 16-Tick Rolling-Window Pendler-Routing & Route-Query-Export
│   ├── sc3k-trade.ads / .adb         # Physische Grenz-Pipelines, Verträge, Zölle, Embargos & Kredite
│   ├── sc3k-history.ads / .adb       # Singleplayer Delta-Undo & Multiplayer 100%-Rückerstattungs-Frist
│   ├── sc3k-simulation.ads / .adb    # Haupt-Tick-Pipeline (Passes A-D) mit Active-Chunk-Culling
│   └── sc3k-bridge.ads / .adb        # C-ABI Exporte (pragma Export, Convention => C)
└── tests/
    ├── test_determinism_sha256.adb   # 1-Thread vs. 16-Thread & x86_64 vs. ARM64 Bit-Identitätstest
    ├── test_codecs_archive.c         # Verifikation für IXF/DAT, RefPack, MiniLZO und .sc3-Import
    └── bench_megacity_1024.adb       # 1.048.576-Tiles Voll-Ausbau-Benchmark (< 4 ms Ziel)
```

---

## 3. Vollständiger FFI-Vertrag (`include/sc3k_bridge.h`)

Dieser Header definiert das exakte binäre Layout zwischen C23 und Ada 2022 ohne jegliche Kürzung:

```c
#ifndef SC3K_BRIDGE_H
#define SC3K_BRIDGE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- 1. Globale Gitter- & Limit-Konstanten --- */
#define SC3K_MAX_SIZE          1024
#define SC3K_CHUNK_SIZE        64
#define SC3K_GRID_CHUNKS       (SC3K_MAX_SIZE / SC3K_CHUNK_SIZE) /* 16 x 16 = 256 Sektoren */
#define SC3K_MAX_PLAYERS       8
#define SC3K_MAX_DISTRICTS     256
#define SC3K_MAX_TRANSIT_LINES 128
#define SC3K_MAX_LINE_STOPS    64
#define SC3K_MAX_CONTRACTS     64
#define SC3K_OWNER_UNCLAIMED   0xFF

/* --- 2. Regelsatz-Profil & Kataster-Status --- */
typedef enum {
    SC3K_RULESET_CLASSIC_3000  = 0, /* 100 % Originalverhalten für 1999er .sc3-Savegames */
    SC3K_RULESET_HYBRID_SC3500 = 1  /* Alle SC4-, Kataster-, QoL- & Co-op-Erweiterungen aktiv */
} sc3k_ruleset_t;

typedef enum {
    SC3K_CHUNK_DORMANT      = 0, /* Ungekauft, außerhalb des Halo-Rings (0 CPU-Zyklen) */
    SC3K_CHUNK_HALO_PASSIVE = 1, /* Ungekaufter 1-Chunk-Nachbarring: nur Umwelt-Diffusion & Transit */
    SC3K_CHUNK_OWNED_ACTIVE = 2  /* Gekauftes Hoheitsgebiet: volles Baurecht & Simulation */
} sc3k_chunk_status_t;

/* --- 3. Bitmasken für Straßen, Kreuzungen (TM:PE-Light) & Bezirks-Richtlinien --- */
typedef enum {
    SC3K_ROAD_NONE          = 0,
    SC3K_ROAD_STREET        = 1 << 0,
    SC3K_ROAD_AVENUE        = 1 << 1, /* Echte getrennte Richtungsfahrbahnen + doppelte Kapazität */
    SC3K_ROAD_HIGHWAY       = 1 << 2,
    SC3K_ROAD_ONEWAY_N      = 1 << 3,
    SC3K_ROAD_ONEWAY_E      = 1 << 4,
    SC3K_ROAD_TRUNK_LOCKED  = 1 << 5, /* Schreibgeschützte Überland-Trasse in ungekauftem Umland */
    SC3K_JUNC_NO_TRAFFIC_LT = 1 << 6, /* Ampel an Kreuzung manuell abgeschaltet */
    SC3K_JUNC_PRIORITY_STOP = 1 << 7  /* Hauptstraße hat Vorfahrt / Stoppschild für Nebenstraße + Kein Linksabbiegen */
} sc3k_road_flags_t;

typedef enum {
    SC3K_POLICY_NONE             = 0,
    SC3K_POLICY_HEAVY_TRUCK_BAN  = 1 << 0, /* Schwerlast-LKW müssen Bezirk im HPA*-Routing umfahren */
    SC3K_POLICY_HIGHRISE_BAN     = 1 << 1, /* Historischer Altstadt-/Vorort-Schutz (max. mittlere Bebauung) */
    SC3K_POLICY_TECH_TAX_HAVEN   = 1 << 2, /* Steuerbonus für saubere High-Tech-Industrie im Bezirk */
    SC3K_POLICY_FREE_TRANSIT     = 1 << 3, /* Kostenloser ÖPNV im Bezirk (+25 % Umstiegs-Attraktivität) */
    SC3K_POLICY_GREEN_FILTER     = 1 << 4, /* Pflicht-Abgasfilter (-30 % Industrie-Verschmutzung, höherer Unterhalt) */
    SC3K_POLICY_NIGHTLIFE_TOURISM= 1 << 5  /* Höhere Gewerbe-Nachfrage, leicht erhöhter Lärm/Kriminalität */
} sc3k_district_policy_mask_t;

/* --- 4. Eingabegeräte, Splitscreen & Deterministische Tool-Kommandos --- */
typedef enum {
    SC3K_INPUT_MOUSE_KB = 0,
    SC3K_INPUT_GAMEPAD  = 1,
    SC3K_INPUT_HANDHELD = 2,
    SC3K_INPUT_TOUCH    = 3
} sc3k_input_device_t;

typedef enum {
    SC3K_SPLIT_NONE       = 0,
    SC3K_SPLIT_VERTICAL   = 1, /* Links / Rechts (16:9 TV & 21:9 Ultrawide) */
    SC3K_SPLIT_HORIZONTAL = 2  /* Oben / Unten (jederzeit live im Spiel umschaltbar) */
} sc3k_split_layout_t;

typedef enum {
    SC3K_CMD_NONE             = 0,
    SC3K_CMD_BUILD_LINE       = 1,  /* Straßen, Alleen, Einbahn, Schienen, Strom, Wasser (inkl. Upgrade-in-Place) */
    SC3K_CMD_PAINT_RECT       = 2,  /* Zonen-Rechteck (inkl. direktem Dichte-Upgrade ohne Vorab-Abriss) */
    SC3K_CMD_FLOOD_FILL_ZONE  = 3,  /* Farbeimer: Füllt straßenumschlossenen Block passgenau mit Zone */
    SC3K_CMD_PLACE_BUILDING   = 4,  /* Einzel- oder Multi-Tile-Gebäude platzieren */
    SC3K_CMD_STAMP_BLUEPRINT  = 5,  /* Gespeicherten Copy-Paste-Blueprint (mit 0/90/180/270° Rotation) stempeln */
    SC3K_CMD_COMMIT_GHOSTS    = 6,  /* Geplante Ghost-Blueprints im markierten Bereich real bauen */
    SC3K_CMD_BULLDOZE_RECT    = 7,  /* Abriss (erstattet 100 % Baukosten, falls im selben Spielmonat gebaut) */
    SC3K_CMD_TERRAFORM        = 8,  /* Diskretes Anheben, Absenken, Ebnen, Wasser, Wald */
    SC3K_CMD_PAINT_DISTRICT   = 9,  /* Bezirks-Pinsel (weist Kacheln einer District_ID zu) */
    SC3K_CMD_SET_JUNC_RULE    = 10, /* Ampel / Stoppschild / Abbiegeverbot an Kreuzung umschalten */
    SC3K_CMD_UNDO_LAST        = 11, /* Singleplayer: Delta-Undo | Multiplayer: Sofort-Rückbau letzter Aktion */
    SC3K_CMD_QUERY_INSPECT    = 12  /* Gebäude-Budget, Statistik oder Route-Query-Abfrage (auch auf Nachbarland) */
} sc3k_cmd_kind_t;

typedef enum {
    SC3K_MOD_AXIS_SNAP      = 1 << 0, /* Magnetische 45°/90°-Arretierung auf Isometrie-Achse */
    SC3K_MOD_REVERSE_DIR    = 1 << 1, /* Kehrt Einbahnstraßen-Richtung oder Zonen-Front um */
    SC3K_MOD_COST_PREVIEW   = 1 << 2, /* Trockenlauf: Berechnet nur exakte Kosten & Kollision ohne Mutation */
    SC3K_MOD_GHOST_PLANNING = 1 << 3, /* Schreibt kostenlosen Planungs-Entwurf in ghost_blueprint statt zu bauen */
    SC3K_MOD_ROTATE_90      = 1 << 4, /* Rotation Bit 0 (0..3 * 90° für Gebäude & Blueprint-Stempel) */
    SC3K_MOD_ROTATE_180     = 1 << 5  /* Rotation Bit 1 */
} sc3k_cmd_modifiers_t;

typedef struct {
    uint16_t start_x, start_y;
    uint16_t end_x,   end_y;
    uint16_t tool_subtype;     /* Zonen-ID, Gebäude-ID, Blueprint-ID, District-ID oder Netzwerk-Typ */
    uint8_t  cmd_kind;         /* sc3k_cmd_kind_t */
    uint8_t  modifiers;        /* Bitmaske aus sc3k_cmd_modifiers_t */
    uint8_t  player_slot;      /* Ausführender Bürgermeister (0 .. SC3K_MAX_PLAYERS - 1) */
    uint8_t  reserved_pad[3];  /* Explizites Padding auf exakt 16 Bytes für Lockstep-Netzwerkpakete */
} sc3k_tool_command_t;

/* --- 5. Co-op Beitritts-Anknüpfung, Live-Ghost-Cursor & Bilaterale Handelsverträge --- */
typedef enum {
    SC3K_ATTACH_NORTH  = 0,
    SC3K_ATTACH_EAST   = 1,
    SC3K_ATTACH_SOUTH  = 2,
    SC3K_ATTACH_WEST   = 3,
    SC3K_ATTACH_CUSTOM = 4  /* Konkreter freier Sektor direkt an der Grenze des gewählten Wunsch-Nachbarn */
} sc3k_attach_dir_t;

typedef struct {
    uint8_t  joining_player_slot;  /* Neuer Bürgermeister (1..7) */
    uint8_t  target_neighbor_slot; /* Bestehender Spieler, an dessen Territorium angeknüpft wird (0..7) */
    uint8_t  attach_direction;     /* sc3k_attach_dir_t */
    uint8_t  anchor_chunk_x;       /* Gewählter Start-Sektor X (0..15) */
    uint8_t  anchor_chunk_y;       /* Gewählter Start-Sektor Y (0..15) */
    uint8_t  initial_span_chunks;  /* Startgröße (1 = 64x64, 2 = 128x128) */
    uint16_t pad;
    uint32_t mayor_color_rgba;     /* Farbe für Hoheitsgrenze, Wappen & Live-Geister-Bauvorschau */
} sc3k_player_attach_req_t;

typedef struct {
    uint16_t cursor_tile_x, cursor_tile_y;
    uint16_t preview_end_x, preview_end_y;
    uint16_t active_tool_subtype;
    uint8_t  player_slot;
    uint8_t  is_dragging_preview;  /* 1 = Nachbar sieht live die gezogene Straßen-/Leitungsvorschau */
} sc3k_remote_cursor_t;

typedef enum {
    SC3K_PIPE_POWER = 1 << 0, /* Hochspannungsleitung physisch an gemeinsamer Hoheitsgrenze verbunden */
    SC3K_PIPE_WATER = 1 << 1, /* Wasser-Hauptrohr physisch an gemeinsamer Hoheitsgrenze verbunden */
    SC3K_PIPE_ROAD  = 1 << 2, /* Straße / Allee / Autobahn physisch verbunden */
    SC3K_PIPE_RAIL  = 1 << 3  /* Schiene / U-Bahn physisch verbunden */
} sc3k_border_pipe_mask_t;

typedef enum {
    SC3K_DEAL_COOP_AID         = 0, /* Unterstützung: 0 % Zoll, Notstrom/Wasser zum Selbstkostenpreis, Zuschuss */
    SC3K_DEAL_STANDARD_TRADE   = 1, /* Regulärer monatlicher Liefer- oder Müllabnahmevertrag */
    SC3K_DEAL_PREDATORY_TARIFF = 2, /* Ökonomischer Hebel: Grenzmaut, Monopol-Wucherpreis, Abwerbe-Dumping */
    SC3K_DEAL_EMBARGO_CUTOFF   = 3  /* Wirtschaftskrieg: Komplette Grenzsperre / sofortiger Lieferstopp */
} sc3k_trade_stance_t;

typedef struct {
    uint16_t contract_id;
    uint8_t  seller_player;        /* Exportierender bzw. Zoll erhebender Bürgermeister (0..7) */
    uint8_t  buyer_player;         /* Importierender Nachbar-Bürgermeister (0..7) */
    uint8_t  required_pipe_mask;   /* Physische Voraussetzung (sc3k_border_pipe_mask_t) */
    uint8_t  resource_type;        /* 0: Strom (MW), 1: Wasser (m³), 2: Müll, 3: Pendler-Maut, 4: Kredit */
    uint8_t  stance;               /* sc3k_trade_stance_t */
    uint8_t  breaker_open;         /* 1 = Grenz-Trennschalter manuell gekappt -> sofortiger Blackout/Stau */
    uint32_t max_units_per_month;
    int32_t  price_per_unit;       /* Simoleons pro Einheit (0 = Nachbarschaftshilfe) */
    int32_t  cancellation_penalty; /* Vertragsstrafe bei Bruch */
} sc3k_trade_contract_t;

/* --- 6. Steuern (SC4 10-Klassen), Auto-Budgets, Bezirke & ÖPNV-Linien --- */
typedef struct {
    uint8_t res_low, res_med, res_high;          /* Wohnen § / §§ / §§§ (0..20 %) */
    uint8_t com_svc_low, com_svc_high;           /* Gewerbe-Dienstleistung § / §§ */
    uint8_t com_off_med, com_off_high;           /* Gewerbe-Büro §§ / §§§ */
    uint8_t ind_agri, ind_dirty, ind_mfg, ind_ht;/* Agrar, Schwerindustrie, Fertigung, High-Tech */
    uint8_t pad[2];
} sc3k_tax_matrix_t;

typedef struct {
    uint16_t tile_x, tile_y;
    uint8_t  auto_scale_enabled; /* 1 = skaliert automatisch mit lokaler Auslastung (Default), 0 = Manuell */
    uint8_t  funding_percent;    /* 0..150 % */
} sc3k_civic_budget_t;

typedef struct {
    uint32_t policy_mask;        /* sc3k_district_policy_mask_t */
    uint8_t  owner_player;       /* Zugehöriger Bürgermeister */
    char     name[27];           /* UTF-8 Bezirksname für SDF-Kartenlabel */
} sc3k_district_cfg_t;

typedef struct {
    uint16_t stop_x[SC3K_MAX_LINE_STOPS];
    uint16_t stop_y[SC3K_MAX_LINE_STOPS];
    uint8_t  stop_count;
    uint8_t  transit_mode;       /* 0: Bus-Linie, 1: S-Bahn/Schiene, 2: U-Bahn-Linie */
    uint8_t  headway_budget_pct; /* Fahrzeug-Takt / Kapazität (10..200 %) */
    uint8_t  owner_player;
    uint32_t line_color_rgba;    /* Linienfarbe für das Metro-Netzplan-Overlay */
} sc3k_transit_line_t;

typedef struct {
    uint16_t from_x, from_y;
    uint16_t to_x,   to_y;
    uint16_t volume;
    uint8_t  mode;               /* 0: Fußweg, 1: PKW/Allee, 2: Bus-Linie, 3: Bahn/U-Bahn, 4: Fracht/Müll */
    uint8_t  wealth_tier;        /* 0: Alle, 1: §, 2: §§, 3: §§§ */
} sc3k_route_segment_t;

/* --- 7. Statisches SoA-Welt-Gedächtnis (64-Byte Cache-Line Aligned für Auto-SIMD) --- */
typedef struct {
    alignas(64) uint8_t  terrain_height[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  zone_type[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  wealth_tier[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  road_flags[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  utility_mask[SC3K_MAX_SIZE][SC3K_MAX_SIZE];      /* Bit 0: Strom, Bit 1: Wasser, Bit 2: Rohr */
    alignas(64) uint8_t  pollution[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  crime[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  fire_risk[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  traffic[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  land_value[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint8_t  district_id[SC3K_MAX_SIZE][SC3K_MAX_SIZE];       /* 0 = Stadtweit, 1..255 = Bezirks-ID */
    alignas(64) uint8_t  service_reach[SC3K_MAX_SIZE][SC3K_MAX_SIZE];     /* Straßengebundene BFS-Abdeckung (2x4 Bit) */
    alignas(64) uint16_t building_id[SC3K_MAX_SIZE][SC3K_MAX_SIZE];
    alignas(64) uint16_t ghost_blueprint[SC3K_MAX_SIZE][SC3K_MAX_SIZE];   /* Kostenloser Planungs-Layer (40% Alpha) */
    alignas(64) uint16_t built_month_stamp[SC3K_MAX_SIZE][SC3K_MAX_SIZE]; /* Für 100%-Sofort-Rückerstattung im Baumonat */
    alignas(64) uint8_t  cadastral_status[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS];
    alignas(64) uint8_t  cadastral_owner[SC3K_GRID_CHUNKS][SC3K_GRID_CHUNKS];
    alignas(64) uint64_t chunk_dirty_bits[4];                             /* 256-Bit Dirty-Maske für HPA* & GPU-Cache */
} sc3k_city_state_t;

typedef struct {
    int64_t           treasury_simoleons;
    sc3k_tax_matrix_t taxes;
    int8_t            demand_res, demand_com, demand_ind;
    uint8_t           auto_water_pipes;  /* 1 = Verlegt Wasserrohre automatisch unter neuen Straßen (CS2-QoL) */
    uint8_t           auto_bulldoze;     /* 1 = Räumt Brandruinen & Schutt automatisch gegen Abrissgebühr */
    uint8_t           active_flag;       /* 1 = Bürgermeister-Slot ist in dieser Welt besetzt */
    uint8_t           pad[2];
} sc3k_player_economy_t;

typedef struct {
    uint64_t              global_seed;
    uint64_t              current_tick;
    uint16_t              current_month_index; /* Monoton steigender Spielmonat für Refund-Prüfung */
    uint16_t              active_map_size;     /* 64..1024 */
    uint8_t               ruleset;             /* sc3k_ruleset_t */
    uint8_t               network_graph_dirty; /* 1 = Netz geändert -> triggert Bitset-Floodfill & lokalen HPA* */
    uint8_t               active_player_count;
    uint8_t               pad;
    sc3k_player_economy_t players[SC3K_MAX_PLAYERS];
    sc3k_district_cfg_t   districts[SC3K_MAX_DISTRICTS];
    sc3k_transit_line_t   transit_lines[SC3K_MAX_TRANSIT_LINES];
    sc3k_trade_contract_t contracts[SC3K_MAX_CONTRACTS];
} sc3k_world_meta_t;

/* --- 8. Exportierte Ada-2022-Kernfunktionen (C-ABI) --- */
void    sc3k_sim_init(sc3k_city_state_t *state, sc3k_world_meta_t *meta, uint64_t seed, uint8_t ruleset);
void    sc3k_sim_step_tick(const sc3k_city_state_t *prev, sc3k_city_state_t *next, sc3k_world_meta_t *meta);
int64_t sc3k_sim_apply_command(sc3k_city_state_t *state, sc3k_world_meta_t *meta, const sc3k_tool_command_t *cmd);

int64_t sc3k_cadastral_quote_price(const sc3k_city_state_t *state, uint8_t player_slot, uint8_t cy, uint8_t cx);
bool    sc3k_cadastral_purchase(sc3k_city_state_t *state, sc3k_world_meta_t *meta, uint8_t player_slot, uint8_t cy, uint8_t cx);
bool    sc3k_cadastral_attach_player(sc3k_city_state_t *state, sc3k_world_meta_t *meta, const sc3k_player_attach_req_t *req);

uint8_t sc3k_border_check_links(const sc3k_city_state_t *state, uint8_t player_a, uint8_t player_b);
bool    sc3k_trade_upsert_contract(sc3k_world_meta_t *meta, const sc3k_city_state_t *state, const sc3k_trade_contract_t *deal);
bool    sc3k_transit_upsert_line(sc3k_world_meta_t *meta, uint8_t line_id, const sc3k_transit_line_t *line);
size_t  sc3k_query_tile_routes(const sc3k_city_state_t *state, uint16_t x, uint16_t y,
                               sc3k_route_segment_t *out_buf, size_t max_segments);
uint64_t sc3k_sim_hash_state(const sc3k_city_state_t *state, const sc3k_world_meta_t *meta);

#ifdef __cplusplus
}
#endif

#endif /* SC3K_BRIDGE_H */
```

---

## 4. Ada-2022-Referenzimplementierung des Simulationskerns

Die folgenden Ada-2022-Spezifikations- und Body-Dateien bilden das exakte Gegenstück zu `sc3k_bridge.h` – inklusive `Active_Chunk_List`-Culling, `parallel for`-Double-Buffering, Hoheitsschutz und Bezirks-Richtlinien.

### 4.1 `src_ada/sc3k-simulation.ads`

```ada
pragma Ada_2022;
with Interfaces; use Interfaces;

package SC3K.Simulation is
   pragma Preelaborate;

   Max_Size          : constant := 1024;
   Chunk_Size        : constant := 64;
   Grid_Chunks       : constant := Max_Size / Chunk_Size; -- 16 x 16 = 256 Sektoren
   Max_Players       : constant := 8;
   Max_Districts     : constant := 256;
   Max_Transit_Lines : constant := 128;
   Max_Line_Stops    : constant := 64;
   Max_Contracts     : constant := 64;
   Owner_Unclaimed   : constant Unsigned_8 := 16#FF#;

   type Tile_Coord  is range 0 .. Max_Size - 1;
   type Chunk_Coord is range 0 .. Grid_Chunks - 1;
   type Chunk_Flat  is range 0 .. (Grid_Chunks * Grid_Chunks) - 1;
   type Player_ID   is range 0 .. Max_Players - 1;

   type Ruleset_Profile is (Classic_SC3K, Hybrid_SC3500) with Size => 8;
   for Ruleset_Profile use (Classic_SC3K => 0, Hybrid_SC3500 => 1);

   type Chunk_Status is (Dormant, Halo_Passive, Owned_Active) with Size => 8;
   for Chunk_Status use (Dormant => 0, Halo_Passive => 1, Owned_Active => 2);

   subtype Byte_Val is Unsigned_8;
   subtype Word_Val is Unsigned_16;

   type Byte_Grid is array (Tile_Coord, Tile_Coord) of Byte_Val
     with Pack, Alignment => 64, Convention => C;

   type Word_Grid is array (Tile_Coord, Tile_Coord) of Word_Val
     with Pack, Alignment => 64, Convention => C;

   type Cadastral_Grid is array (Chunk_Coord, Chunk_Coord) of Chunk_Status
     with Pack, Alignment => 64, Convention => C;

   type Owner_Grid is array (Chunk_Coord, Chunk_Coord) of Byte_Val
     with Pack, Alignment => 64, Convention => C;

   type Dirty_Bitset is array (0 .. 3) of Unsigned_64
     with Alignment => 64, Convention => C;

   type Active_Chunk_List is array (Chunk_Flat range <>) of Chunk_Flat;

   type City_State is record
      Terrain_Height    : Byte_Grid;
      Zone_Type         : Byte_Grid;
      Wealth_Tier       : Byte_Grid;
      Road_Flags        : Byte_Grid;
      Utility_Mask      : Byte_Grid;
      Pollution         : Byte_Grid;
      Crime             : Byte_Grid;
      Fire_Risk         : Byte_Grid;
      Traffic           : Byte_Grid;
      Land_Value        : Byte_Grid;
      District_ID       : Byte_Grid;
      Service_Reach     : Byte_Grid;
      Building_ID       : Word_Grid;
      Ghost_Blueprint   : Word_Grid;
      Built_Month_Stamp : Word_Grid;
      Cadastral_Status  : Cadastral_Grid;
      Cadastral_Owner   : Owner_Grid;
      Chunk_Dirty_Bits  : Dirty_Bitset;
   end record with Convention => C;

   -- Prüft hart die territoriale Souveränität vor jeder Karten-Mutation
   function Has_Build_Authority
     (State       : City_State;
      Player_Slot : Byte_Val;
      Y, X        : Tile_Coord) return Boolean with Inline;

   procedure Step_Diffusion_And_Land_Value
     (Prev : in     City_State;
      Next : in out City_State);

end SC3K.Simulation;
```

### 4.2 `src_ada/sc3k-simulation.adb`

```ada
pragma Ada_2022;

package body SC3K.Simulation is

   function Clamp_Byte (Val : Integer) return Byte_Val with Inline is
   begin
      return Byte_Val (Integer'Max (0, Integer'Min (255, Val)));
   end Clamp_Byte;

   function Has_Build_Authority
     (State       : City_State;
      Player_Slot : Byte_Val;
      Y, X        : Tile_Coord) return Boolean
   is
      CY : constant Chunk_Coord := Chunk_Coord (Natural (Y) / Chunk_Size);
      CX : constant Chunk_Coord := Chunk_Coord (Natural (X) / Chunk_Size);
   begin
      return State.Cadastral_Status (CY, CX) = Owned_Active
        and then State.Cadastral_Owner (CY, CX) = Player_Slot;
   end Has_Build_Authority;

   function Compute_Neighbors_Avg
     (Grid : Byte_Grid;
      Y, X : Tile_Coord) return Integer with Inline
   is
      Y_North : constant Tile_Coord := (if Y > Tile_Coord'First then Y - 1 else Y);
      Y_South : constant Tile_Coord := (if Y < Tile_Coord'Last  then Y + 1 else Y);
      X_West  : constant Tile_Coord := (if X > Tile_Coord'First then X - 1 else X);
      X_East  : constant Tile_Coord := (if X < Tile_Coord'Last  then X + 1 else X);
   begin
      return (Integer (Grid (Y_North, X)) +
              Integer (Grid (Y_South, X)) +
              Integer (Grid (Y, X_West))  +
              Integer (Grid (Y, X_East))) / 4;
   end Compute_Neighbors_Avg;

   procedure Step_Diffusion_And_Land_Value
     (Prev : in     City_State;
      Next : in out City_State)
   is
      Work_Queue : Active_Chunk_List (0 .. 255);
      Work_Count : Natural := 0;
   begin
      -- 1. Kompakte Arbeitsliste: Dormant-Sektoren kosten exakt 0 CPU-Zyklen
      for CY in Chunk_Coord loop
         for CX in Chunk_Coord loop
            if Prev.Cadastral_Status (CY, CX) /= Dormant then
               Work_Queue (Chunk_Flat (Work_Count)) :=
                 Chunk_Flat (Natural (CY) * Grid_Chunks + Natural (CX));
               Work_Count := Work_Count + 1;
            end if;
         end loop;
      end loop;

      if Work_Count = 0 then
         return;
      end if;

      -- 2. Lock-freier, deterministischer Multi-Core-Pass über alle aktiven + Halo-Sektoren
      parallel for Idx in 0 .. Work_Count - 1 loop
         declare
            Flat   : constant Natural      := Natural (Work_Queue (Chunk_Flat (Idx)));
            CY     : constant Chunk_Coord  := Chunk_Coord (Flat / Grid_Chunks);
            CX     : constant Chunk_Coord  := Chunk_Coord (Flat mod Grid_Chunks);
            Status : constant Chunk_Status := Prev.Cadastral_Status (CY, CX);
            Base_Y : constant Tile_Coord   := Tile_Coord (CY) * Chunk_Size;
            Base_X : constant Tile_Coord   := Tile_Coord (CX) * Chunk_Size;
         begin
            for DY in Tile_Coord range 0 .. Chunk_Size - 1 loop
               for DX in Tile_Coord range 0 .. Chunk_Size - 1 loop
                  declare
                     Y       : constant Tile_Coord := Base_Y + DY;
                     X       : constant Tile_Coord := Base_X + DX;
                     Pol_Avg : constant Integer    := Compute_Neighbors_Avg (Prev.Pollution, Y, X);
                     Pol_New : constant Integer    := (Integer (Prev.Pollution (Y, X)) * 3 + Pol_Avg) / 4;
                  begin
                     Next.Pollution (Y, X) := Clamp_Byte (Pol_New);

                     if Status = Owned_Active then
                        declare
                           Svc_Bonus : constant Integer := Integer (Prev.Service_Reach (Y, X) and 16#0F#) * 2;
                           Penalty   : constant Integer := (Pol_New + Integer (Prev.Crime (Y, X))) / 2;
                           Val_New   : constant Integer :=
                             128 + Integer (Prev.Traffic (Y, X)) / 4 + Svc_Bonus - Penalty;
                        begin
                           Next.Land_Value (Y, X) := Clamp_Byte (Val_New);
                        end;
                     else
                        -- Halo_Passive: Umwelt diffundiert über Grenzen, aber kein Bodenwert-Tick
                        Next.Land_Value (Y, X) := Prev.Land_Value (Y, X);
                     end if;
                  end;
               end loop;
            end loop;
         end;
      end loop;
   end Step_Diffusion_And_Land_Value;

end SC3K.Simulation;
```

---

## 5. Die 4-Pass-Simulations-Pipeline & Mega-City-Skalierung (1024×1024)

Damit selbst eine komplett bebaute `1024×1024`-Metropolregion (alle 256 Sektoren aktiv, > 500.000 Pendler) konstant **unter 4,0 ms pro Tick** (Desktop 8-Core) bzw. **unter 8,0 ms** (15W-Handheld-APU) bleibt, arbeiten die vier Simulations-Passes streng ereignis- und zeitgestaffelt:

| Pass | Subsystem | Deterministisches Ausführungsmodell & Skalierungstrick |
| :--- | :--- | :--- |
| **Pass A** | **Strom-, Wasser- & Service-Netze** (`SC3K.Networks`) | Läuft **nur**, wenn `network_graph_dirty = 1` oder sich Kraftwerks-/Pumpenkapazitäten bzw. Grenz-Schalter (`breaker_open`) geändert haben (0,00 ms in 99 % aller Ticks). Nutzt 64-Bit-Maschinenworte (`uint64_t`) für den Leitungs-Floodfill (< 0,4 ms für die gesamte Karte) und einen straßengebundenen Kurzstrecken-BFS für `service_reach` (Feuerwehr, Polizei, Bildung, Gesundheit statt unrealistischem Luftlinien-Kreis). |
| **Pass B** | **Hierarchisches Verkehrs-, ÖPNV- & Müll-Routing** (`SC3K.Traffic` & `SC3K.Transit`) | **HPA\* (Hierarchical Pathfinding A\*) + 16-Tick Rolling Window:** Jeder `64×64`-Chunk cached Transitzeiten zwischen seinen Straßen-/Schienen-Randportalen. Eine Baustelle invalidiert über `chunk_dirty_bits` nur diesen einen Chunk (< 0,05 ms). Pendlerrouten werden per `(Chunk_ID * 13 + Tile_Idx) mod 16` über 16 Teil-Ticks gestaffelt (`parallel for`) und deren lokale Histogramme in fester Chunk-Ordnung deterministisch summiert. |
| **Pass C** | **Umwelt-Diffusion, Kriminalität & Bodenwert** (`SC3K.Simulation`) | Lock-freies `parallel for` über die kompakte `Work_Queue` (`Owned_Active` + `Halo_Passive`) von `Prev` nach `Next`. Unveränderliche Layer (`Terrain_Height`, `Building_ID`, `Road_Flags`, `District_ID`) werden nicht pro Tick blind über 18 MB kopiert, sondern nur bei gesetztem Dirty-Bit synchronisiert (spart > 70 % RAM-Bandbreite). |
| **Pass D** | **RCI-Wachstum, Steuern, Bezirke, Handel & Auto-Bulldoze** (`SC3K.Trade`, `SC3K.Districts`) | Verwendet pro Sektor einen isolierten `xoshiro256**`-PRNG, geseeded mit `Global_Seed xor Current_Tick xor Chunk_Flat_ID`. Wertet die 10er-Steuermatrix, `Auto_Scale`-Gebäudebudgets, Bezirks-Richtlinien (`HIGHRISE_BAN`, `TECH_TAX_HAVEN`), bilaterale Handelsflüsse und optionales `auto_bulldoze` für Brandruinen aus. |

---

## 6. Funktionsspezifikation aller Subsysteme

### 6.1 Hybrid-SC3500-Upgrades (SimCity 4 Rush Hour Backport)
* **Umschaltbares `Ruleset_Profile`:** Alte `.sc3`-Städte laden standardmäßig in `Classic_SC3K` (verhindert Stadtverfall durch strengere SC4-Pendlerregeln) und lassen sich jederzeit per Knopfdruck in `Hybrid_SC3500` migrieren.
* **Multimodales Quelle-Ziel-Routing & Route-Query:** Zeitgewichtete Pendlerketten (Fußweg → Haltestelle → Bus/Schiene/U-Bahn → Arbeitsplatz, getrennt nach §/§§/§§§). Ein Klick mit dem *Route-Query*-Werkzeug ruft `sc3k_query_tile_routes` auf und zeichnet live farbige Vektor-Stromlinien über die Karte.
* **Echte Alleen & Einbahnstraßen:** Zwei parallele Straßen verschmelzen nicht nur optisch zur Allee (Original-Sprites in `.ixf`/`.dat` vorhanden), sondern erhalten in `road_flags` getrennte Richtungsfahrbahnen, grüne Welle und doppelte Kapazität. Einbahnstraßen zeigen im Baumodus dezente Richtungspfeile.
* **10 Steuerklassen & `Auto_Scale`-Gebäudebudgets:** Separate Steuersätze für Wohnen (§/§§/§§§), Dienstleistung (§/§§), Büro (§§/§§§) sowie Agrar, Schwerindustrie, Fertigung und High-Tech. Schulen, Kliniken und Wachen skalieren ihr Budget standardmäßig automatisch mit der lokalen Auslastung (`auto_scale_enabled = 1`), erlauben bei Bedarf aber manuelles Feintuning wie in SC4.

### 6.2 Moderne Städtebau-Standards & Quality-of-Life (*Cities: Skylines* / *Anno*-Niveau)
* **Stadtbezirke & Richtlinien (`SC3K.Districts`):** Freies Aufmalen von Vierteln (`district_id`), dargestellt durch weiche Vektorkonturen und SDF-Namen. Unterstützt Schwerlastfahrverbote, Hochhaus-Stopp (Altstadtschutz), High-Tech-Steuerzonen, kostenlosen Bezirks-ÖPNV und Pflicht-Abgasfilter.
* **Echte ÖPNV-Linien (`SC3K.Transit`):** Statt blindem Haltestellen-Platzieren verbindet der Spieler bestehende Bus-, Bahn- oder U-Bahn-Stationen zu farbigen Ring- und Pendellinien inklusive Takt-Budget (`headway_budget_pct`) und Metro-Linien-Overlay.
* **Kreuzungs-Kontrolle („TM:PE-Light“):** Per Klick im Verkehrs-Overlay lassen sich an jeder Kreuzung Ampeln abschalten (`SC3K_JUNC_NO_TRAFFIC_LT`) oder Vorfahrtsstraßen mit Stoppschild/Linksabbiegeverbot für Nebenstraßen definieren (`SC3K_JUNC_PRIORITY_STOP`).
* **Ghost-Planungsmodus & Copy-Paste-Blueprints:** Mit `SC3K_MOD_GHOST_PLANNING` zeichnet der Spieler komplette Autobahnkreuze oder Stadtviertel kostenlos als 40-%-Alpha-Vorschau (`ghost_blueprint`) vor – im Co-op auch für den Nachbarn sichtbar – und baut sie erst per `SC3K_CMD_COMMIT_GHOSTS` real. Fertige Blöcke lassen sich als TOML/Binär-Stempel speichern und in 90°-Schritten drehen (`SC3K_CMD_STAMP_BLUEPRINT`).
* **Upgrade-in-Place, Block-Flood-Fill, Pipette & Höhenlinien:** Straßen lassen sich direkt zu Einbahnstraßen/Alleen und leichte Zonen direkt zu dichten Zonen übermalen (Preisdifferenz). Ein Farbeimer (`SC3K_CMD_FLOOD_FILL_ZONE`) füllt straßenumschlossene Häuserblöcke mit einem Klick; Pipette kopiert jedes bestehende Kartenobjekt; beim Straßen-/Schienenbau blendet der Renderer topografische Höhenlinien ein.
* **Auto-Wasserrohre, Auto-Bulldoze & Faire Baurückerstattung / Undo:** Optional verlegt `auto_water_pipes` beim Straßenbau automatisch Wasserrohre unter der Fahrbahn mit. `auto_bulldoze` räumt Schutt automatisch weg. Im Singleplayer bietet `SC3K.History` echtes mehrstufiges Delta-Undo; im Lockstep-Multiplayer erstattet der Abriss frisch gebauter Strukturen im selben Spielmonat (`built_month_stamp == current_month_index`) volle 100 % der Baukosten zurück.

### 6.3 Dynamisches Kataster- & Landkaufsystem (`SC3K.Cadastral`)
* **16×16 Sektoren à 64×64 Kacheln:** Neue Städte starten auf 1×1 oder 2×2 Sektoren; importierte 256×256-`.sc3`-Städte werden zentriert auf die Chunks `6..9` eingebettet und Flüsse, Küsten sowie Höhenlinien C1-stetig ins kaufbare 1024×1024-Umland fortgesetzt.
* **Dynamische Bodenpreise & `Halo_Passive`-Ring:** Sektorpreise berechnen sich live aus bebaubarer Flachfläche, Küstenbonus, Überland-Trassen (`Trunk_Corridors`) und angrenzendem `land_value`. Der ungekaufte 1-Chunk-Nachbarring (`Halo_Passive`) simuliert Luft-/Wasserverschmutzung passiv mit, sodass Umwelt-Dumping am Stadtrand das eigene Erweiterungsland entwertet.

### 6.4 Nahtlose Co-op-Welt („Shared Expansion Canvas“), Freie Anknüpfung & Handels-Diplomatie
* **Permanente gegenseitige Live-Sichtbarkeit ohne Ladebildschirme:** Alle Bürgermeister spielen auf derselben durchgehenden 1024×1024-Landschaft. Spieler 1 sieht Spieler 2 (und umgekehrt) jederzeit in Echtzeit wie eine organische Stadtexpansion wachsen – inklusive Zügen, Bränden, Staus sowie der halbtransparenten Geister-Bauvorschau (`sc3k_remote_cursor_t` & `ghost_blueprint`), um Straßen und Leitungen an der Grenze exakt aufeinander auszurichten.
* **Klare Hoheitsgrenzen & 100 % Eingriffsschutz:** Zweifarbige Gemeindegrenzen markieren jedes Spieler-Territorium. Kamera, Statistiken und Route-Query sind überall frei einsehbar, aber `Has_Build_Authority` im Ada-Kern blockiert jeden Bau-, Abriss-, Bezirks- oder Terraform-Befehl auf fremdem Hoheitsgebiet deterministisch.
* **Freie Angrenzungs-Wahl beim Beitritt (`sc3k_cadastral_attach_player`):** Tritt ein neuer Spieler lokal (Couch-Co-op) oder online (Self-Hosted) bei, wählt er auf einer interaktiven Weltübersicht frei aus, **an welches bestehende Spieler-Land** und an welche freie Nachbarkante (Nord/Ost/Süd/West oder Wunsch-Sektor) er seine Stadt andocken möchte.
* **Splitscreen (Vertikal & Horizontal) + 100 % Self-Hosted Lockstep:** Lokal auf einem Bildschirm jederzeit live zwischen vertikalem und horizontalem Splitscreen umschaltbar (geteilter GPU-Sprite-Atlas = null doppelter VRAM-Bedarf). Online oder im LAN über integrierten Listen-Host oder das grafikfreie Server-Binary `sc3k-dedicated` (< 6 KB/s Bandbreite dank 16-Byte-Command-Lockstep, periodischer `sc3k_sim_hash_state`-Desync-Check, 0 Cloud-/Account-Zwang).
* **Physisch gekoppelte Handels- & Wirtschaftskriegs-Mechanik (`SC3K.Trade`):** Handelsverträge werden erst freigeschaltet, wenn Strommasten, Wasserrohre, Straßen oder Schienen an exakt gegenüberliegenden Kacheln der gemeinsamen Hoheitsgrenze verbunden sind (`sc3k_border_check_links`). Unterstützt sowohl **Kooperation** (0-%-Zoll, Notstrom/Wasser zum Selbstkostenpreis, Aufbau-Zuschüsse, Müllabnahme) als auch **ökonomisches Ausspielen** (Grenzmaut auf Pendleralleen, Steuer-Dumping zum Abwerben von §§§-Bürgern, Monopol-Preiserhöhung, Müll-Embargo oder sofortiger Blackout per manuellem Grenz-Trennschalter `breaker_open = 1`).

### 6.5 Universeller Input & Handheld-UX (`input_unified.c` & `ui_adaptive.c`)
* **Zero-Frame-Hot-Swapping:** Maus/Keyboard, Gamepad (Player 1..4 im Splitscreen), Handhelds (Steam Deck / ROG Ally inkl. Trackpad, Gyro & Rückseiten-Paddles `L4`/`L5`/`R4`/`R5`) und Multi-Touch erzeugen identische `sc3k_tool_command_t`-Pakete und wechseln Button-Glyphen verzögerungsfrei im selben Frame.
* **Präzision ohne Maus:** Magnetisches 45°/90°-Isometrie-Snapping, D-Pad-Einzelkachel-Schritt für millimetergenaue Kreuzungen, zweistufiges Controller-Radialmenü (`LT`), SDF-Vektor-UI mit 100–200 % Skalierung (mind. `14pt` Schrift auf 1280×800-7-Zoll-Screens) und versetztes Touch-Fadenkreuz mit ziehbaren Start-/End-Ankern samt `[✓ Bauen]`-Bestätigung.

---

## 7. Build-Konfiguration (`sc3k_port.gpr` & Compiler-Flags)

Agenten müssen bei jeder Änderung zuerst das `Verification`-Profil fehler- und warnungsfrei durchlaufen lassen, bevor Benchmarks im `Release`-Profil gemessen werden:

```ada
project SC3K_Port is
   type Build_Mode_Type is ("Verification", "Release");
   Build_Mode : Build_Mode_Type := external ("SC3K_BUILD_MODE", "Verification");

   for Languages use ("Ada", "C");
   for Source_Dirs use ("src_ada", "src_c", "include");
   for Object_Dir use "obj/" & Build_Mode;
   for Exec_Dir use "bin";
   for Main use ("main_client.c", "main_dedicated.c");

   package Compiler is
      case Build_Mode is
         when "Verification" =>
            for Default_Switches ("Ada") use
              ("-gnat2022", "-gnata", "-gnato", "-gnatVa", "-fstack-check", "-g", "-O1");
            for Default_Switches ("C") use
              ("-std=c23", "-Wall", "-Wextra", "-Werror", "-g", "-O1",
               "-fsanitize=address,undefined");
         when "Release" =>
            -- Strikter IEEE/Integer-Determinismus ohne unkontrolliertes FMA-Contraction-Drifting
            for Default_Switches ("Ada") use
              ("-gnat2022", "-O3", "-gnatp", "-gnatn", "-flto", "-ffp-contract=off");
            for Default_Switches ("C") use
              ("-std=c23", "-O3", "-DNDEBUG", "-flto", "-ffp-contract=off");
      end case;
   end Compiler;
end SC3K_Port;
```

---

## 8. Verbindlicher 6-Meilenstein-Plan & Automatisierte Abnahmekriterien

1. **M1 – Archiv-Codecs & Isometrischer Viewer (C23):** `.ixf`/`.dat`-`mmap`-Indexer, RefPack-/MiniLZO-Entpacker, `.sc3`-Parser, Vertical-Slicing-Renderer mit Cached-Mega-Chunks und Basis-Kamerasteuerung (Maus, Stick, Touch).
   * *Gate M1:* Originalstadt (z. B. *Berlin.sc3*) rendert in allen 5 Zoomstufen und 4 Rotationen mit **> 120 FPS** ohne Speicherlecks (ASan clean).
2. **M2 – Unified Input, Bauwerkzeuge, QoL-Tools & Kataster (C23 + Ada-FFI):** Alle `sc3k_cmd_kind_t`-Werkzeuge inkl. Ghost-Planung, Blueprint-Stempel, Upgrade-in-Place, Block-Flood-Fill, Auto-Pipes, `SC3K.Cadastral` (Landkauf, `Halo_Passive`, 256→1024-`.sc3`-Einbettung) und 64-Bit-Strom-/Wasser-Floodfill.
   * *Gate M2:* Voll-Floodfill auf `1024×1024` dauert **< 0,5 ms**; exakt identisches Bau-Ergebnis über Maus, Controller-Radialmenü und Touch-Anker; 0 Heap-Allokationen im Tick.
3. **M3 – Paralleler Ada-2022-Kern, HPA\*-Verkehr, ÖPNV-Linien & Bezirke:** Umsetzung der Passes A–D mit `Work_Queue`, 16-Tick-Time-Slicing, HPA\*-Portalen, Kreuzungs-Flags, `SC3K.Transit`, `SC3K.Districts` und straßengebundenem `service_reach`.
   * *Gate M3:* 10.000 Ticks mit **1 Thread vs. 16 Threads** erzeugen einen **bitidentischen `sc3k_sim_hash_state` (SHA-256 / XXH3)**.
4. **M4 – Hybrid-SC3500-Ökonomie, `.xa`-Audio & Handheld-UX:** 10er-Steuermatrix, `Auto_Scale`-Gebäudebudgets, EA-`.xa`-Musik-Streaming, News-Ticker, SDF-UI-Skalierung (1280×800 Steam-Deck-Profil) und Delta-Undo / Baumonats-Rückerstattung.
   * *Gate M4:* Klassische `.sc3`-Savegames laufen unter `Classic_SC3K` ohne Stadtverfall; 100 % aller Menüs und Regler sind komplett ohne Maus (nur Gamepad sowie nur Touch) bedienbar.
5. **M5 – Seamless Co-op Canvas, Angrenzungs-Wahl, Splitscreen & Handels-Diplomatie:** Gemeinsame Live-Welt mit `Cadastral_Owner`-Hoheitsschutz, zweifarbigen Grenzen, `sc3k_remote_cursor_t`-Vorschau, interaktivem Beitritts-Nachbarwähler (`sc3k_cadastral_attach_player`), H/V-Splitscreen, `sc3k-dedicated` und `SC3K.Trade` (Hilfe, Zölle, Embargo, `breaker_open`).
   * *Gate M5:* Beide Spieler sehen sich permanent ohne Ladezonen; 100 % aller Bau-/Abrissversuche auf fremdem Land werden abgewiesen; **50.000 Cross-Architektur-Lockstep-Ticks (`x86_64` ↔ `aarch64`) mit 0 Desyncs**.
6. **M6 – Mega-City-Stresstest (1.048.576 Tiles Vollausbau):** Synthetischer Dauerlauf mit 256 gekauften und voll bebauten Sektoren (2–4 vernetzte Bürgermeister, > 500.000 aktive Pendlerrouten, laufende Grenz-Handelsverträge).
   * *Gate M6:* 99. Perzentil der Simulations-Tick-Zeit **< 4,0 ms** auf 8-Kern-Desktop-CPU und **< 8,0 ms** auf 15W-Handheld-APU bei konstanten > 60 FPS im Dual-Splitscreen.