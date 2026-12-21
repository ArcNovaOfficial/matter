/* =====================================================================
   matter.h : MATTER engine - continuum particles with mass, charge,
              bonded soft solids, pressure and temperature.
   ---------------------------------------------------------------------
   Standalone split from PRIMORDIA.  Physics is a neighbour-grid force
   model (no O(n^2)): mass-weighted contact impulses with restitution
   and friction, inverse-square-ish charge with a smooth cutoff, spring
   bonds with real degrees, soft pressure repulsion and a thermal floor
   thermostat.  Walls are a paintable 2-unit layer, the canvas is a
   persistent additive ink buffer used for trails + bloom.
   ===================================================================== */
#ifndef MATTER_MATTER_H
#define MATTER_MATTER_H

#include "common.h"

#define MAT_MAXP     64000            /* hard ceiling (arrays / pair pool)   */
#define MAT_CAP_DEFAULT 20000         /* boot default: the old 20k ceiling   */
#define MAT_CAP_MIN  3000             /* lowest selectable cap               */

/* Web build defaults (see docs/verify_web/REPORT.md).
   The browser has no threads (MAT_ENABLE_THREADS is deliberately not
   defined) and runs the same serial pair pass through WASM.  Measured on
   this port: 21.3 ms/step at 8 000 settled particles, 38.0 ms at 12 000
   (headless Edge, 1280x720), so the web build opens at 8 000 -- the
   playable rung -- with SIM ACCURACY FAST and world MEDIUM.  The native
   20 000 default is untouched; the UI still changes both values. */
#if defined(__EMSCRIPTEN__)
#define MAT_WEB_DEFAULT_CAP 8000
#define MAT_WEB_RECOMMEND   8000
/* expanded where used, so the MatAccuracy enum below is already visible */
#define MAT_WEB_DEFAULT_ACC MAT_ACC_FAST
#endif

/* Android build defaults (see docs/verify_android/REPORT.md).
   A phone GPU/CPU has no desktop-class budget, the emulator is software
   rendered, and the same high-DPI panel costs more fill rate than a
   1600x900 window.  The Android build therefore opens with the web
   port's sensible values -- MAX PARTICLES 8 000, SIM ACCURACY FAST,
   world MEDIUM (1024x576, the default below) -- and skips the blocking
   boot calibration so the fixed recommendation matches.  Every value is
   still editable in SETTINGS; the physics rules are unchanged. */
#if defined(__ANDROID__)
#define MAT_ANDROID_DEFAULT_CAP 8000
#define MAT_ANDROID_RECOMMEND   8000
#define MAT_ANDROID_DEFAULT_ACC MAT_ACC_FAST
#endif
#define MAT_CELL     2.0f             /* neighbour grid cell (world units) */
#define MAT_MAX_W    1536
#define MAT_MAX_H    864
#define MAT_GW       768              /* MAT_MAX_W / MAT_CELL */
#define MAT_GH       432              /* MAT_MAX_H / MAT_CELL */
#define MAT_WALL_W   768              /* paint layer: 2 world units per cell */
#define MAT_WALL_H   432
/* Bond pool scales with the particle ceiling (up to MAT_MAXDEG per body).
   256 000 MatBond records = 4 MB; the old 48 000 pool assumed a 20 k cap. */
#define MAT_MAXDEG   4                /* bonds per particle */
#define MAT_MAXBOND  (MAT_MAXP * MAT_MAXDEG)
#define MAT_W_DEFAULT 1024
#define MAT_H_DEFAULT 576
/* Maximum live particle density (particles per world unit^2).  The world
   size therefore caps the setting: SMALL 7 000, MEDIUM 28 000, LARGE
   64 000 at the same density.  The preset densities are ~0.020; the user
   can run up to ~2.4x that before the world is full. */
#define MAT_MAX_DENSITY 0.0483f

typedef enum {
    MAT_STYLE_DOTS = 0, MAT_STYLE_SQUARES, MAT_STYLE_RINGS, MAT_STYLE_SOFT, MAT_STYLE_COUNT
} MatStyle;
typedef enum {
    MAT_EMIT_CLOUD = 0, MAT_EMIT_RADIAL, MAT_EMIT_VORTEX, MAT_EMIT_DRAG, MAT_EMIT_COUNT
} MatEmit;
typedef enum {
    MAT_WORLD_CLOT = 0, MAT_WORLD_RAIN, MAT_WORLD_RING, MAT_WORLD_EMPTY, MAT_WORLD_COUNT
} MatWorld;
typedef enum {
    MAT_SIZE_SMALL = 0, MAT_SIZE_MEDIUM, MAT_SIZE_LARGE, MAT_SIZE_COUNT
} MatSize;
typedef enum {
    MATP_MASS = 0, MATP_CHARGE, MATP_BOND, MATP_PRESSURE, MATP_COHESION, MATP_REST,
    MATP_FRICTION, MATP_TEMP, MATP_EMIT, MATP_GLOW, MATP_RATE, MATP_BRUSH, MATP_COUNT
} MatParam;

/* Read-only description of one PHYSICS-panel slider.  The menu guide is
   generated from this so its wording cannot drift from the panel. */
typedef struct {
    const char *label;
    const char *desc;
    int value, vmin, vmax, step, fmt;
    char value_text[32];
    char range_text[32];
} MatParamInfo;

typedef struct {
    float x, y;           /* position                                   */
    float vx, vy;         /* velocity (world units / s)                 */
    float mass, inv_mass; /* mass and 1/mass                            */
    float rad;            /* contact radius (world units)               */
    float charge;         /* -1 .. +1                                   */
} MatP;

typedef struct {
    int a, b;             /* particle indices                            */
    float rest;           /* spring rest length                          */
    uint8_t pa, pb;       /* slot in a's / b's bond list                 */
    uint16_t pad;
} MatBond;

typedef struct {
    int count, cap;
    int cap_want;         /* configured MAX PARTICLES (may exceed cap)  */
    int w, h, wall_w, wall_h;
    MatP *p;
    float *px, *py;       /* previous positions (wall recovery)          */

    /* neighbour grid: counting sort, rebuilt every step */
    int *g_off, *g_cur, *g_items;

    /* bonds: fixed slots per particle + flat bond pool */
    MatBond *bond;
    int nbond, bond_cap;
    int *blist;           /* cap * MAT_MAXDEG */
    uint8_t *bdeg;

    /* walls: 2 world units per cell */
    uint8_t *wall;

    /* ink canvas (world resolution, exact size so the per-frame fade and
       texture upload only touch live pixels) */
    uint8_t *canvas;
    int canvas_w, canvas_h;
    Texture2D tex;
    int tex_filter;       /* TEXTURE_FILTER_* currently set            */
    uint8_t *wall_canvas;
    Texture2D wall_tex;
    bool wall_dirty;

    /* physics knobs (0..200 except where noted) */
    int mass_scale;       /* 10..400 == 0.10 .. 4.00                    */
    int charge_str;       /* 0..200                                     */
    int bond_stiff;       /* 0..200                                     */
    int pressure;         /* 0..200                                     */
    int cohesion;         /* 0..200                                     */
    int restitution;      /* 0..100 percent                             */
    int friction;         /* 0..100 percent                             */
    int heat;             /* 0..200 temperature                         */
    int emit_speed;       /* 0..300 world units / s                     */
    int pglow;            /* 0..100 bloom                               */
    int timescale;        /* 1..400 percent                             */
    int sel;              /* selected slider (keyboard)                 */
    int brush;            /* brush radius in world units, 1..64         */
    int mass_scale_cur;    /* last mass scale applied to the particles   */

    int brush_charge;     /* 0 mix, 1 positive, 2 negative              */
    int emit_mode;        /* MatEmit                                    */
    int world_preset;     /* MatWorld                                   */
    int size_preset;      /* MatSize                                    */
    int style;            /* MatStyle                                   */
    int psize;            /* 1..4                                       */
    bool gravity, bonds, freeze, wrap, bounce;
    bool fit_requested;   /* world size changed -> app must refit camera */

    /* performance settings (persisted in matter.cfg by menu.c) */
    int accuracy;         /* MatAccuracy: 0 = EXACT, 1 = FAST            */
    int render_lod;       /* 0 = full trails+bloom, 1 = lean draw (auto) */

    /* stats */
    float avg_speed;
    float avg_bond_strain;
    float crystallinity;   /* fraction of particles welded into a lattice  */
    float mean_coord;      /* mean bond degree                             */
    int   phase;           /* 0 gas, 1 liquid, 2 gel, 3 solid              */
    int   dynamic_bonds;   /* bonds formed / broken this second            */
    Trace speed_trace;
    float steps_per_sec;
    double step_acc;

    Rng rng;
    uint32_t seed;
} Matter;

Matter *matter_state(void);
void matter_init(uint32_t seed);
void matter_shutdown(void);
void matter_reset(uint32_t seed);
void matter_reset_preset(int preset);
void matter_set_size(int idx);
void matter_step(void);
void matter_stats_tick(float dt);
int  matter_count(void);
int  matter_bond_count(void);
int  matter_cap(void);

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* ---- cooperative boot / panel-fit helpers --------------------------
   matter_init_deferred() allocates + spawns but leaves the 26-step
   settle to matter_web_world_step(), which the loading frames pump with
   a small budget (one step per call).  Every later matter_reset() on web
   AND Android goes through the same queue, so PLAY/RESET do not freeze
   the first frame.  (The names keep the "web" prefix because the web port
   introduced them; the Android port reuses the identical code path.) */
void  matter_init_deferred(uint32_t seed);
bool  matter_web_world_pending(void);
bool  matter_web_world_step(void);          /* true when the world is ready */
float matter_web_world_progress(void);      /* 0..1 for the loading text    */
/* design-pixel content size of the default panel stack (ui scale 1);
   main.c uses it to pick the largest UI scale that still fits the
   canvas without overlapping panels */
void  matter_web_panel_design(float *dw, float *dh, float *pw, float *ph,
                              float *ww, float *wh);
#endif
#if defined(__EMSCRIPTEN__)
/* quality levels (web): 0 HIGH, 1 MEDIUM, 2 LOW, 3 MINIMUM */
void  matter_web_set_quality(int level);
int   matter_web_quality(void);
int   matter_web_trails_on(void);           /* ink canvas + texture upload  */
int   matter_web_bloom_on(void);
void  matter_web_set_cap_ceiling(int n);    /* 0 = no ceiling               */
int   matter_web_cap_ceiling(void);
#endif
/* Brush tool: 0 pour, 1 paint wall, 2 erase.  Android selects it with the
   cycling TOOL button; desktop/web show three chips in the bottom bar.
   CTRL / SHIFT remain direct overrides on desktop and web (CTRL wins over
   SHIFT), so the old keyboard vocabulary still works with any chip lit. */
enum { MAT_TOOL_POUR = 0, MAT_TOOL_WALL, MAT_TOOL_ERASE, MAT_TOOL_COUNT };
int  matter_tool(void);
void matter_set_tool(int tool);
void matter_tool_cycle(void);
const char *matter_tool_name(int tool);
/* What the ERASE brush removes: particles (the original behaviour), wall
   cells, or both.  Shown as a three-chip row under the tool chips on
   desktop/web and as a TARGET button in the RATE cell on Android while
   ERASE is selected.  Default is PARTICLES so the old gesture is unchanged. */
enum { MAT_ERASE_PARTICLES = 0, MAT_ERASE_WALLS, MAT_ERASE_BOTH,
       MAT_ERASE_TARGET_COUNT };
int  matter_erase_target(void);
void matter_set_erase_target(int target);
void matter_erase_target_cycle(void);
const char *matter_erase_target_name(int target);
/* One brush dab at a world point, through the same code the mouse / touch
   drag runs.  ctrl/shift model the desktop modifier override; touch passes
   false for both.  Exported for the screenshot tour and --tooltest. */
void matter_apply_tool_at(float wx, float wy, bool ctrl, bool shift);
/* true when the world point falls in a painted wall cell (2 unit grid) */
bool matter_wall_at(float wx, float wy);
/* number of particle spawns rejected because their cell was wall, since
   the last world reset.  Evidence for --tooltest / diagnostics. */
long long matter_spawn_rejects(void);

#if defined(__ANDROID__)
/* ---- native-resolution mobile sheets ---------------------------------
   The desktop floating panels are replaced on Android by one-at-a-time
   sheets drawn at the phone UI scale.  main.c owns the sheet chrome,
   scrolling and close target; these functions own the contents, their
   measured heights and their touch hit tests.  All rectangles passed in
   are screen pixels and are already at the final positions. */
float matter_mobile_content_height(int tab);      /* 0 DATA, 1 PHYSICS, 2 WORLD */
void  matter_mobile_draw_data(Rectangle view, float scroll);
void  matter_mobile_draw_physics(Rectangle view, float scroll);
void  matter_mobile_input_physics(Rectangle view, float scroll);
void  matter_mobile_draw_world(Rectangle view, float scroll);
void  matter_mobile_input_world(Rectangle view, float scroll);
#endif
/* the brush ring is screen-space UI: drawn by main.c at canvas resolution */
void  matter_draw_cursor(const Cam *cam);


/* ---- performance settings (MAX PARTICLES / SIM ACCURACY) ----------
   The editable cap lives in [MAT_CAP_MIN, MAT_MAXP] and is additionally
   capped by the live world's density capacity (matter_world_capacity):
   SMALL 7 000, MEDIUM 28 000, LARGE 64 000.  The configured value is
   kept even when the current world limits the live cap, so selecting
   LARGE restores it.  Lowering the live cap clamps the particle count
   and the preset target count immediately.  Accuracy EXACT is the
   default, bit-identical to the original serial pass.  FAST switches to
   the block-parallel pair pass (run-to-run deterministic, statistically
   matched, not bit-identical) -- see docs/verify_settings2/REPORT.md. */
#define MAT_CAP_LADDER_N 10
extern const int MAT_CAP_LADDER[MAT_CAP_LADDER_N];
typedef enum { MAT_ACC_EXACT = 0, MAT_ACC_FAST = 1 } MatAccuracy;

int  matter_max_particles(void);          /* live (effective) cap           */
int  matter_configured_particles(void);   /* value the user asked for       */
void matter_set_max_particles(int n);     /* clamp want, then live world    */
int  matter_world_capacity(int w, int h); /* density limit for a world size */
int  matter_world_capacity_for_size(int size_idx);
int  matter_cap_warning_level(void);      /* 0 safe, 1 above rec, 2 far above */
int  matter_accuracy(void);
void matter_set_accuracy(int mode);
int  matter_accuracy_threads(void);
const char *matter_accuracy_name(int mode);

/* hardware detection + one-off boot calibration; returns the recommended
   particle count (a MAT_CAP_LADDER value).  The calibration log is written
   to verify/hw_calibration.txt and printed by --hwinfo. */
typedef struct {
    int  physical_cores, logical_cores;
    unsigned long long ram_mb;
    int  calib_count;
    int  calib_steps;
    double calib_ms;          /* mean ms/step during calibration          */
    double ms_per_1k;         /* normalised step cost (settled estimate)  */
    double compaction_margin; /* CLOT settling factor applied to calib    */
    double budget_ms;         /* physics slice of a 60 fps frame          */
    int  raw_recommend;       /* calibration answer before hardware caps  */
    int  core_cap, ram_cap;
    int  recommended;         /* final ladder value                       */
    bool calibrated;
} MatHwInfo;

const MatHwInfo *matter_hw_info(void);
int  matter_recommend_particles(void);   /* computes hardware-only if needed */
void matter_boot_calibrate(void);        /* interactive boot: time real steps */
void matter_hw_report(FILE *out);        /* detection + calibration log     */

/* ---- render profiler (--probe / performance report) --------------- */
typedef struct {
    double fade_ms;      /* persistent ink canvas fade                   */
    double splat_ms;     /* particle splat into the ink canvas           */
    double upload_ms;    /* ink canvas -> GPU texture                    */
    double wall_ms;      /* wall layer rebuild (only when dirty)         */
    double bonds_ms;     /* bond line batch                              */
    double bloom_ms;     /* bloom downsample/upload + draw               */
    double lod_ms;       /* FAST >16k: direct batched particle quads     */
    double draw_ms;      /* whole matter_draw()                          */
    long long frames;
} MatDrawProf;

void matter_draw_prof_reset(void);
void matter_draw_prof_enable(bool on);
void matter_draw_prof_get(MatDrawProf *out);

/* physics helpers exposed for the headless tests / tour / bench */
void matter_spawn_test(float x, float y, int n);
void matter_test_add_particle(float x, float y, float vx, float vy, float charge);
void matter_test_bond_pair(int a, int b, float rest);
void matter_weld_bonds(void);
void matter_blast(float wx, float wy, float radius, float power);
void matter_erase_at(float wx, float wy, float r);
void matter_paint_wall(float wx, float wy, float rad);
/* Clear wall cells in the same footprint WALL paints, and return how many
   cells changed (0 when the brush touched no wall).  Any particle occupying
   a cell this dab opens is removed by the same exact cell rule paint uses,
   so the "no particle is ever inside a wall" invariant survives the edit.
   Particles merely enclosed by the wall are untouched and become free. */
int  matter_erase_walls_at(float wx, float wy, float rad);
/* Evidence counters for --tooltest / the Android logcat proof. */
long long matter_wall_erase_cells(void);     /* cells cleared since reset */
long long matter_wall_erase_particles(void); /* trapped particles removed  */
void matter_clear_particles(void);
void matter_cam_fit(float *world_w, float *world_h);

/* rendering ------------------------------------------------------- */
void matter_draw(const Cam *cam);

/* ui: every panel exposes a measure + a draw; layout is built in main */
void matter_measure_panel(float *w, float *h);
void matter_draw_panel(Rectangle r);

void matter_measure_window(int tab, float *w, float *h);
void matter_draw_window(Rectangle r, int tab);
void matter_input_window(Rectangle r, int tab);
/* turn-52: the desktop PHYSICS panel has a single-column and a wide
   two-column content layout.  layout_ui() tries both (with the responsive
   auto fit) and keeps whichever leaves the three default panels at the
   larger effective scale, so a short window at a big UI SCALE keeps its
   type legible instead of shrinking the sliders to half size. */
void matter_set_phys_layout(bool wide);
bool matter_phys_layout_wide(void);

float matter_bar_height(void);
void  matter_bar_layout(Rectangle bar);
void  matter_bar_input(Rectangle bar);
void  matter_bar_draw(Rectangle bar);
/* true only on a control the bottom-bar input actually acts on (the five
   chips, EMIT, CHARGE, RESET and the RATE slider track).  main.c feeds
   this to ui_pointer_set_chrome_hit(), so the rest of the bar lets a press
   through to a panel tucked underneath. */
bool  matter_bar_control_hit(Rectangle bar, Vector2 point);
/* turn-52 geometry audit (used by --uibench): every bottom-bar control,
   the RATE card, the BRUSH readout and (when ERASE is lit) the target
   chips must sit inside the bar with no pairwise overlap.  Returns true
   when that holds; *min_gap_out receives the smallest separation found. */
bool  matter_bar_audit(Rectangle bar, float *min_gap_out);
#if !defined(__ANDROID__)
/* the three desktop/web brush chip rectangles, for --tooltest geometry */
Rectangle matter_tool_chip_rect(int index, Rectangle bar);
/* the ERASE TARGET chip rectangles (visible only while ERASE is selected) */
Rectangle matter_erase_target_chip_rect(int index, Rectangle bar);
bool matter_erase_target_row_visible(void);
#endif

/* input (world) --------------------------------------------------- */
void matter_handle_keys(void);
int  matter_brush_step(int dir);
int   matter_nbond(void);
float matter_crystallinity(void);
int   matter_phase(void);          /* physics hotkeys + slider keyboard */
void matter_handle_input(const Cam *cam, Rectangle top, Rectangle bottom);
void matter_set_fit_request(void);

/* additive, read-only metadata accessor used by the menu guide (see menu.c):
   the guide's slider rows are generated from the same PARAMS table that
   draws the PHYSICS panel, so labels, ranges and descriptions cannot drift. */
/* ---- phase profiler (benchmark / --perf) -------------------------
   Enabled explicitly, so the interactive step pays one predictable
   branch per phase and nothing else.  Times are wall clock, summed
   over the profiled steps; pair counters count candidate visits. */
typedef struct {
    double grid_ms;        /* neighbourhood: counting-sorted grid build  */
    double pair_ms;        /* collisions + charge + pressure + cohesion  */
    double bond_ms;        /* spring bond forces                         */
    double integrate_ms;   /* symplectic Euler + walls + clamp           */
    double thermal_ms;     /* thermostat (RNG heading jitter)            */
    double dynbond_ms;     /* nucleation / melting grid + pass           */
    double step_ms;        /* whole matter_step()                        */
    double pair_enum_ms;   /* parallel path: pair enumeration             */
    double pair_sched_ms;  /* parallel path: round scheduling + buckets   */
    double pair_apply_ms;  /* parallel path: force application + barriers */
    long long steps;
    long long rounds;      /* parallel round count (summed over steps)   */
    long long npairs;      /* enumerated pairs (summed over steps)       */
} MatPhaseProf;

void matter_prof_reset(void);
void matter_prof_enable(bool on);
void matter_prof_get(MatPhaseProf *out);

/* worker pool: 0 = auto (off unless MATTER_THREADS is set), 1 =
   single-threaded.  n > 1 runs the block-parallel pair pass: run-to-run
   deterministic, but the per-body impulse order differs from the serial
   pass, so the state hash diverges (it is an opt-in throughput mode).
   matter_set_exact_threads() selects the round-scheduled pass instead,
   which is bit-identical to serial but slower on dense worlds. */
void matter_set_threads(int n);
void matter_set_exact_threads(int n);
int  matter_threads(void);

int  matter_param_count(void);
bool matter_param_info(int index, MatParamInfo *out);
/* cheap signature of the slider values (no formatting): the UI caches the
   PHYSICS panel measurement and re-measures only when this changes */
uint32_t matter_param_signature(void);

/* save / load ----------------------------------------------------- */
bool matter_save(const char *path);
bool matter_load(const char *path);

#endif
