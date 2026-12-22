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
