/* =====================================================================
   turn55_audit.c : MATTER turn-55 guide / preset / shortcut audit probe
   ---------------------------------------------------------------------
   White-box, in-process (compiles the shipped sources into one TU, same
   pattern as tests\final_probe.c).  It drives the REAL functions the game
   drives: matter_param_info(), matter_reset_preset()/matter_set_size(),
   matter_handle_keys(), handle_play_keys(), layout_keys(), camera_input(),
   matter_bar_input(), topbar_input(), the menu row actions and the guide
   layout.  Keyboard / mouse state is injected by redirecting the raylib
   input queries (IsKeyPressed, IsKeyDown, IsMouseButton*, GetMouseWheelMove,
   GetMouseDelta, GetCharPressed, GetFrameTime) to deterministic fakes while
   a section needs it; every other raylib call is the real one.

   Build: tests\build_turn55.bat   (console subsystem, project flags)
   Run:   turn55_audit.exe         (writes the report to stdout)
   ===================================================================== */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <stdarg.h>
#include <time.h>
#include "raylib.h"

/* ---- raylib input indirection (must exist before the macros) ---------- */
static bool (*real_IsKeyPressed)(int) = IsKeyPressed;
static bool (*real_IsKeyDown)(int) = IsKeyDown;
static bool (*real_IsMouseButtonPressed)(int) = IsMouseButtonPressed;
static bool (*real_IsMouseButtonDown)(int) = IsMouseButtonDown;
static bool (*real_IsMouseButtonReleased)(int) = IsMouseButtonReleased;
static float (*real_GetMouseWheelMove)(void) = GetMouseWheelMove;
static Vector2 (*real_GetMouseDelta)(void) = GetMouseDelta;
static int (*real_GetCharPressed)(void) = GetCharPressed;
static float (*real_GetFrameTime)(void) = GetFrameTime;

#define INJ_KEYS 512
static bool g_inject = false;
static unsigned char g_kdown[INJ_KEYS], g_kpressed[INJ_KEYS];
static unsigned char g_mdown[3], g_mpressed[3], g_mreleased[3];
static float g_wheel = 0.0f;
static Vector2 g_mdelta = { 0.0f, 0.0f };
static int g_chars[64], g_nchars = 0, g_chpos = 0;

static void frame_begin(void) {
    memset(g_kpressed, 0, sizeof(g_kpressed));
    memset(g_mpressed, 0, sizeof(g_mpressed));
    memset(g_mreleased, 0, sizeof(g_mreleased));
    g_wheel = 0.0f;
    g_mdelta = (Vector2){ 0.0f, 0.0f };
    g_nchars = 0; g_chpos = 0;
}
static void inj_start(void) {
    g_inject = true;
    memset(g_kdown, 0, sizeof(g_kdown));
    memset(g_mdown, 0, sizeof(g_mdown));
    frame_begin();
}
static void inj_stop(void) { g_inject = false; }

static bool fake_IsKeyPressed(int key) {
    if (g_inject && key >= 0 && key < INJ_KEYS) return g_kpressed[key] != 0;
    return real_IsKeyPressed(key);
}
static bool fake_IsKeyDown(int key) {
    if (g_inject && key >= 0 && key < INJ_KEYS) return g_kdown[key] != 0;
    return real_IsKeyDown(key);
}
static bool fake_IsMouseButtonPressed(int b) {
    if (g_inject && b >= 0 && b < 3) return g_mpressed[b] != 0;
    return real_IsMouseButtonPressed(b);
}
static bool fake_IsMouseButtonDown(int b) {
    if (g_inject && b >= 0 && b < 3) return g_mdown[b] != 0;
    return real_IsMouseButtonDown(b);
}
static bool fake_IsMouseButtonReleased(int b) {
    if (g_inject && b >= 0 && b < 3) return g_mreleased[b] != 0;
    return real_IsMouseButtonReleased(b);
}
static float fake_GetMouseWheelMove(void) {
    if (g_inject) return g_wheel;
    return real_GetMouseWheelMove();
}
static Vector2 fake_GetMouseDelta(void) {
    if (g_inject) return g_mdelta;
    return real_GetMouseDelta();
}
static int fake_GetCharPressed(void) {
    if (g_inject) return g_chpos < g_nchars ? g_chars[g_chpos++] : 0;
    return real_GetCharPressed();
}
static float fake_GetFrameTime(void) {
    if (g_inject) return 1.0f;
    return real_GetFrameTime();
}

#define IsKeyPressed fake_IsKeyPressed
#define IsKeyDown fake_IsKeyDown
#define IsMouseButtonPressed fake_IsMouseButtonPressed
#define IsMouseButtonDown fake_IsMouseButtonDown
#define IsMouseButtonReleased fake_IsMouseButtonReleased
#define GetMouseWheelMove fake_GetMouseWheelMove
#define GetMouseDelta fake_GetMouseDelta
#define GetCharPressed fake_GetCharPressed
#define GetFrameTime fake_GetFrameTime

#define main matter_app_main
#include "../src/common.c"
#include "../src/matter.c"
#include "../src/sim_music.c"
#include "../src/menu.c"
#include "../src/main.c"
#undef main

/* ------------------------------------------------------------------ */
/* logging + checks                                                    */
/* ------------------------------------------------------------------ */
static FILE *a_out = NULL;
static int a_checks = 0, a_fail = 0, a_section = 0;

static void alog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (a_out) {
        va_start(ap, fmt);
        vfprintf(a_out, fmt, ap);
        va_end(ap);
        fflush(a_out);
    }
}
static void asec(const char *title) {
    a_section++;
    alog("\n[%d] %s\n", a_section, title);
}
static void achk(int ok, const char *name, const char *fmt, ...) {
    a_checks++;
    if (!ok) a_fail++;
    char detail[512] = "";
    if (fmt && *fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(detail, sizeof(detail), fmt, ap);
        va_end(ap);
    }
    alog("  %s  %-62s  %s\n", ok ? "ok  " : "FAIL", name, detail);
}

/* ------------------------------------------------------------------ */
/* deterministic input helpers                                         */
/* ------------------------------------------------------------------ */
static void tap_key(int key) {
    frame_begin();
    if (key >= 0 && key < INJ_KEYS) { g_kdown[key] = 1; g_kpressed[key] = 1; }
}
static void tap_done(int key) {
    if (key >= 0 && key < INJ_KEYS) { g_kdown[key] = 0; g_kpressed[key] = 0; }
}
static void tap_mouse(Vector2 at) {
    g_mouse_canvas = at;
    frame_begin();
    g_mdown[MOUSE_BUTTON_LEFT] = 1;
    g_mpressed[MOUSE_BUTTON_LEFT] = 1;
}
static void mouse_up(void) {
    g_mdown[MOUSE_BUTTON_LEFT] = 0;
    g_mpressed[MOUSE_BUTTON_LEFT] = 0;
}
static Vector2 centre(Rectangle r) { return (Vector2){ r.x + r.width * 0.5f, r.y + r.height * 0.5f }; }

/* reset the play-mode state the shortcut handlers expect */
static void play_state_reset(void) {
    menu_close_to_play();
    g_paused = false;
    g_show_help = false;
    g_show_perf = false;
    g_want_shot = false;
    g_pan_data.visible = true; g_pan_phys.visible = true; g_pan_world.visible = true;
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    pal_set(THEME_ABYSS);
    layout_ui(1600.0f, 900.0f);
}

static void probe_panels_init(void) {
    ui_panel_reset(&g_pan_data, true);
    ui_panel_reset(&g_pan_phys, true);
    ui_panel_reset(&g_pan_world, true);
    ui_panel_attach(&g_pan_data, "panel_data", 14.0f, 74.0f);
    ui_panel_attach(&g_pan_phys, "panel_phys", 0.0f, 74.0f);
    ui_panel_attach(&g_pan_world, "panel_world", 0.0f, 74.0f);
}

/* ================================================================== */
/* 1. parameter table / constants (guide is generated from this)       */
/* ================================================================== */
static void sec_params(void) {
    asec("parameter table + documented constants");
    Matter *M = matter_state();
    achk(matter_param_count() == 12, "12 PHYSICS sliders (matter_param_count)", "%d", matter_param_count());
    static const char *labels[12] = {
        "MASS SCALE", "CHARGE", "BOND STIFFNESS", "PRESSURE", "COHESION",
        "RESTITUTION", "FRICTION", "TEMPERATURE", "EMIT SPEED", "GLOW",
        "TIME SCALE", "BRUSH SIZE"
    };
    static const int vmin[12] = { 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1 };
    static const int vmax[12] = { 400, 200, 200, 200, 200, 100, 100, 200, 120, 100, 400, 64 };
    static const int dflt[12] = { 100, 85, 100, 70, 80, 68, 32, 28, 26, 26, 100, 8 };
    static const char *range[12] = {
        "0.10-4.00x", "0-200", "0-200", "0-200", "0-200", "0-100%", "0-100%",
        "0-200", "0-120 u/s", "0-100%", "1-400%", "1-64"
    };
    static const char *valuetext[12] = {
        "1.00x", "85", "100", "70", "80", "68%", "32%", "28", "26 u/s", "26%", "100%", "8"
    };
    int okmeta = 0, okdesc = 0, okcol = 0;
    for (int i = 0; i < 12; i++) {
        MatParamInfo pi;
        if (!matter_param_info(i, &pi)) continue;
        if (pi.label && !strcmp(pi.label, labels[i]) && pi.vmin == vmin[i] && pi.vmax == vmax[i] &&
            pi.value == dflt[i] && !strcmp(pi.range_text, range[i]) &&
            !strcmp(pi.value_text, valuetext[i])) okmeta++;
        if (pi.desc && strlen(pi.desc) > 25) okdesc++;
        if (PARAM_COLORS[i].a == 255) okcol++;
        alog("      %-15s %-12s = %-9s default %d   | %s\n", pi.label, pi.range_text,
             pi.value_text, dflt[i], pi.desc ? pi.desc : "(none)");
    }
    achk(okmeta == 12, "all 12 rows: label, range, default, value/range text match README",
         "%d/12", okmeta);
    achk(okdesc == 12, "all 12 rows carry a guide description from matter_param_info", "%d/12", okdesc);
    achk(okcol == 12, "all 12 parameter colours are opaque (BRUSH row visible)", "%d/12", okcol);
    achk(!matter_param_info(-1, NULL) && !matter_param_info(12, &(MatParamInfo){ 0 }),
         "matter_param_info rejects out-of-range indices", "");
    achk(M->brush == 8 && M->pglow == 26 && M->heat == 28 && M->restitution == 68 &&
         M->mass_scale == 100 && M->timescale == 100,
         "fresh world starts on the documented PHYSICS defaults", "");
    achk(MAT_MAXP == 64000 && MAT_CAP_DEFAULT == 20000 && MAT_CAP_MIN == 3000,
         "cap constants 3 000 / 20 000 / 64 000", "%d/%d/%d", MAT_CAP_MIN, MAT_CAP_DEFAULT, MAT_MAXP);
    static const int ladder[10] = { 3000, 8000, 12000, 16000, 20000, 24000, 32000, 40000, 48000, 64000 };
    int lok = 1;
    for (int i = 0; i < MAT_CAP_LADDER_N; i++) if (MAT_CAP_LADDER[i] != ladder[i]) lok = 0;
    achk(MAT_CAP_LADDER_N == 10 && lok, "CAP PRESETS ladder = 3k,8k,12k,16k,20k,24k,32k,40k,48k,64k", "");
    achk(matter_world_capacity_for_size(MAT_SIZE_SMALL) == 7000 &&
         matter_world_capacity_for_size(MAT_SIZE_MEDIUM) == 28000 &&
         matter_world_capacity_for_size(MAT_SIZE_LARGE) == 64000,
         "density capacities SMALL 7 000 / MEDIUM 28 000 / LARGE 64 000", "%d/%d/%d",
         matter_world_capacity_for_size(0), matter_world_capacity_for_size(1),
         matter_world_capacity_for_size(2));
    achk(THEME_COUNT == 5 && MAT_STYLE_COUNT == 4 && MAT_WORLD_COUNT == 4 && MAT_SIZE_COUNT == 3 &&
         MAT_EMIT_COUNT == 4 && MAT_TOOL_COUNT == 3 && MAT_ERASE_TARGET_COUNT == 3,
         "counts: 5 themes, 4 styles, 4 worlds, 3 sizes, 4 emit, 3 tools, 3 erase targets", "");
    achk(VMAX == 120.0f && GRAVITY_G == 480.0f && CHARGE_RC == 2.4f,
         "physics constants quoted in guide/README: VMAX 120, gravity 480, charge rc 2.4", "");
    achk(MAT_ACC_EXACT == 0 && !strcmp(matter_accuracy_name(MAT_ACC_EXACT), "EXACT") &&
         !strcmp(matter_accuracy_name(MAT_ACC_FAST), "FAST"),
         "accuracy names EXACT / FAST", "%s/%s", matter_accuracy_name(0), matter_accuracy_name(1));
}

/* ================================================================== */
/* 2. themes and particle styles (all values reachable, distinct)       */
/* ================================================================== */
static void sec_themes_styles(void) {
    asec("themes (5) and particle styles (4) / pixel sizes (F6)");
    static const char *names[5] = { "ABYSS", "EMBER", "MATRIX", "NEON", "CANDY" };
    int okname = 1, okdistinct = 1;
    Color prev_accent = { 0, 0, 0, 0 };
    for (int i = 0; i < THEME_COUNT; i++) {
        pal_set((Theme)i);
        if (strcmp(pal()->name, names[i]) != 0) okname = 0;
        if (i > 0 && pal()->accent.r == prev_accent.r && pal()->accent.g == prev_accent.g &&
            pal()->accent.b == prev_accent.b) okdistinct = 0;
        prev_accent = pal()->accent;
        Color a = pal_species(255), b = pal_species(0);
        if (a.r == b.r && a.g == b.g && a.b == b.b) okdistinct = 0;
        alog("      theme %d = %-7s accent %3d,%3d,%3d  accent2 %3d,%3d,%3d  charge+ %3d,%3d,%3d  charge- %3d,%3d,%3d\n",
             i, pal()->name, pal()->accent.r, pal()->accent.g, pal()->accent.b,
             pal()->accent2.r, pal()->accent2.g, pal()->accent2.b,
             a.r, a.g, a.b, b.r, b.g, b.b);
    }
    achk(okname, "theme order/names ABYSS, EMBER, MATRIX, NEON, CANDY", "");
    achk(okdistinct, "the five themes have distinct accents and charge colours", "");
    pal_set(THEME_ABYSS);

    achk(MAT_STYLE_DOTS == 0 && MAT_STYLE_SQUARES == 1 && MAT_STYLE_RINGS == 2 &&
         MAT_STYLE_SOFT == 3 && MAT_STYLE_COUNT == 4, "style enum DOTS/SQUARES/RINGS/SOFT (0-3)", "");
    achk(KEY_ONE + 3 == KEY_FOUR, "keys 1..4 are contiguous for the style loop", "%d..%d",
         KEY_ONE, KEY_FOUR);
    Matter *M = matter_state();
    M->style = 0;
    for (int i = 0; i < 4; i++) { M->style = i; }
    achk(M->style == 3, "style field stores all 4 values", "");
    M->style = MAT_STYLE_DOTS;
    M->psize = 1;
    int seq[5];
    for (int i = 0; i < 5; i++) { M->psize = 1 + (M->psize % 4); seq[i] = M->psize; }
    achk(seq[0] == 2 && seq[1] == 3 && seq[2] == 4 && seq[3] == 1 && seq[4] == 2,
         "F6 pixel-size cycle 1 -> 2 -> 3 -> 4 -> 1", "%d %d %d %d", seq[0], seq[1], seq[2], seq[3]);
    M->psize = 1;
    pal_set(THEME_ABYSS);
}

/* ================================================================== */
/* 3. world presets x sizes                                            */
/* ================================================================== */
static int check_world_preset(int sz, int preset) {
    Matter *M = matter_state();
    matter_set_max_particles(20000);
    M->bonds = false; M->freeze = false; M->gravity = false; M->wrap = false;
    matter_set_size(sz);
    int w = M->w, h = M->h;
    matter_reset_preset(preset);
    int target = target_count();
    int want = preset == MAT_WORLD_EMPTY ? 0 :
               preset == MAT_WORLD_RAIN ? target * 3 / 4 :
               preset == MAT_WORLD_RING ? target * 2 / 3 : target;
    bool inside = true, finite = true;
    double cx = 0.0, cy = 0.0, vx = 0.0, vy = 0.0, rad = 0.0, ang = 0.0, spd = 0.0;
    for (int i = 0; i < M->count; i++) {
        MatP *p = &M->p[i];
        if (!(p->x >= 0.0f && p->x <= (float)w && p->y >= 0.0f && p->y <= (float)h)) inside = false;
        if (!isfinite(p->x) || !isfinite(p->y) || !isfinite(p->vx) || !isfinite(p->vy)) finite = false;
        cx += p->x; cy += p->y; vx += p->vx; vy += p->vy;
        double dx = p->x - w * 0.5, dy = p->y - h * 0.5;
        rad += sqrt(dx * dx + dy * dy);
        ang += dx * p->vy - dy * p->vx;
        spd += sqrt((double)p->vx * p->vx + (double)p->vy * p->vy);
    }
    if (M->count > 0) { cx /= M->count; cy /= M->count; vx /= M->count; vy /= M->count;
                        rad /= M->count; ang /= M->count; spd /= M->count; }
    char name[128];
    snprintf(name, sizeof(name), "%s %s count = %d (want %d) inside=%d finite=%d",
             sz == 0 ? "SMALL" : sz == 1 ? "MEDIUM" : "LARGE",
             preset == 0 ? "CLOT" : preset == 1 ? "RAIN" : preset == 2 ? "RING" : "EMPTY",
             M->count, want, (int)inside, (int)finite);
    bool ok = M->count == want && inside && finite && M->size_preset == sz && M->world_preset == preset;
    if (preset == MAT_WORLD_EMPTY) ok = ok && M->count == 0;
    if (preset == MAT_WORLD_RAIN) ok = ok && vy > 0.5 * 26.0 * 0.8 && cy < h * 0.45;
    if (preset == MAT_WORLD_RING) ok = ok && ang > 0.0 && fabs(rad - 0.34 * fminf((float)w, (float)h)) < 10.0;
    if (preset == MAT_WORLD_CLOT) ok = ok && fabs(cx - w * 0.5) < w * 0.06 && fabs(cy - h * 0.5) < h * 0.06;
    if (M->count > 0) ok = ok && spd > 0.7 * 26.0 && spd < 1.25 * 26.0;
    achk(ok, name, "centroid %.0f,%.0f  mean v %.1f,%.1f  R %.0f  L %.0f  speed %.1f",
         cx, cy, vx, vy, rad, ang, spd);
    return ok;
}

static void sec_worlds(void) {
    asec("all 4 world presets x 3 sizes through matter_reset_preset()/matter_set_size()");
    Matter *M = matter_state();
    matter_set_max_particles(20000);
    matter_set_size(MAT_SIZE_MEDIUM);
    achk(target_count() == 12000, "MEDIUM at 20 000 cap: 12 000 preset particles", "%d", target_count());
    matter_set_size(MAT_SIZE_SMALL);
    achk(target_count() == 3000, "SMALL at 20 000 cap: 3 000 preset particles", "%d", target_count());
    matter_set_size(MAT_SIZE_LARGE);
    achk(target_count() == 20000, "LARGE at 20 000 cap: fills to 20 000", "%d", target_count());
    for (int sz = 0; sz < MAT_SIZE_COUNT; sz++) {
        for (int p = 0; p < MAT_WORLD_COUNT; p++) check_world_preset(sz, p);
    }
    /* sizes change the world dims and request a refit */
    int dw = M->w;
    M->fit_requested = false;
    matter_set_size(MAT_SIZE_SMALL);
    achk(M->w == 512 && M->h == 288 && M->fit_requested, "SMALL = 512x288 and requests camera refit", "");
    matter_set_size(MAT_SIZE_MEDIUM);
    achk(M->w == 1024 && M->h == 576 && M->fit_requested, "MEDIUM = 1024x576 and requests refit", "");
    matter_set_size(MAT_SIZE_LARGE);
    achk(M->w == 1536 && M->h == 864 && M->fit_requested, "LARGE = 1536x864 and requests refit", "");
    (void)dw;

    /* configured cap is kept, live cap follows the density capacity */
    matter_set_max_particles(30000);
    matter_reset_preset(MAT_WORLD_CLOT);
    matter_set_size(MAT_SIZE_MEDIUM);
    achk(matter_configured_particles() == 30000 && matter_max_particles() == 28000 &&
         M->count == 12000, "30 000 configured in MEDIUM: live cap 28 000, preset count 12 000",
         "cap %d live %d count %d", matter_configured_particles(), matter_max_particles(), M->count);
    matter_set_size(MAT_SIZE_SMALL);
    achk(matter_configured_particles() == 30000 && matter_max_particles() == 7000 &&
         M->count == 3000, "30 000 configured in SMALL: live cap 7 000, preset 3 000",
         "cap %d live %d count %d", matter_configured_particles(), matter_max_particles(), M->count);
    matter_set_size(MAT_SIZE_LARGE);
    achk(matter_configured_particles() == 30000 && matter_max_particles() == 30000 &&
         M->count == 30000, "back to LARGE: live cap 30 000 and the world fills to it",
         "cap %d live %d count %d", matter_configured_particles(), matter_max_particles(), M->count);
    matter_set_max_particles(20000);
    matter_set_size(MAT_SIZE_MEDIUM);
    matter_reset_preset(MAT_WORLD_CLOT);
    achk(M->count == 12000 && M->w == 1024 && M->h == 576, "restored MEDIUM CLOT 20k default", "");
}

/* ================================================================== */
/* 4. brush / pour / wall / erase / blast real numbers                  */
/* ================================================================== */
static void sec_brush(void) {
    asec("BRUSH SIZE: step rule, range, pour/wall/erase/blast reach, emit patterns");
    Matter *M = matter_state();
    M->brush = 8;
    int seq[40], n = 0;
    seq[n++] = M->brush;
    for (int i = 0; i < 16; i++) seq[n++] = matter_brush_step(+1);
    int up[17]; memcpy(up, seq, sizeof(up));
    alog("      brush up from 8:");
    for (int i = 0; i < 17; i++) alog(" %d", up[i]);
    alog("\n");
    bool inc = true;
    for (int i = 1; i < 17; i++) if (up[i] < up[i - 1]) inc = false;
    achk(inc && up[1] == 9 && up[2] == 10, "[ ] up: 8 -> 9 -> 10 then increasing proportionally", "");
    for (int i = 0; i < 60; i++) matter_brush_step(+1);
    achk(M->brush == 64, "brush clamps at 64 going up", "%d", M->brush);
    for (int i = 0; i < 120; i++) matter_brush_step(-1);
    achk(M->brush == 1, "brush clamps at 1 going down", "%d", M->brush);
    /* reaches shared with the cursor ring */
    M->brush = 1;
    float w1 = brush_reach_world(true, false), e1 = brush_reach_world(false, true), p1 = brush_reach_world(false, false);
    M->brush = 8;
    float w8 = brush_reach_world(true, false), e8 = brush_reach_world(false, true);
    M->brush = 64;
    float w64 = brush_reach_world(true, false), e64 = brush_reach_world(false, true);
    achk(w1 == 2.0f && e1 == 4.0f && w8 == 16.0f && e8 == 16.0f && w64 == 128.0f && e64 == 128.0f,
         "reach wall = max(2,2b), erase = max(4,2b): 1->2/4, 8->16/16, 64->128/128",
         "%.0f/%.0f %.0f/%.0f %.0f/%.0f", w1, e1, w8, e8, w64, e64);
    achk(p1 == 2.8f, "pour ring reach is the fixed 2.8 u scatter (not the brush radius)", "%.1f", p1);

    /* pour: count = 1 + brush^2/8, positions within +-2.4 of the dab */
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_EMPTY;
    matter_reset(M->seed);
    matter_set_max_particles(64000);
    matter_set_size(MAT_SIZE_LARGE);   /* capacity enough for a 64-brush dab (513) */
    M->world_preset = MAT_WORLD_EMPTY;
    matter_reset(M->seed);
    int counts[3] = { 0, 0, 0 };
    float maxoff[3] = { 0, 0, 0 };
    int brushes[3] = { 1, 8, 32 };
    for (int k = 0; k < 3; k++) {
        matter_clear_particles();
        M->brush = brushes[k];
        M->emit_mode = MAT_EMIT_CLOUD; M->brush_charge = 0; M->bonds = false;
        float bx = 400.0f, by = 300.0f;
        matter_apply_tool_at(bx, by, false, false);
        counts[k] = M->count;
        for (int i = 0; i < M->count; i++) {
            float d = fmaxf(fabsf(M->p[i].x - bx), fabsf(M->p[i].y - by));
            if (d > maxoff[k]) maxoff[k] = d;
        }
    }
    achk(counts[0] == 1 && counts[1] == 9 && counts[2] == 129,
         "pour count for brush 1/8/32 = 1 + brush^2/8 -> 1/9/129", "%d/%d/%d",
         counts[0], counts[1], counts[2]);
    achk(maxoff[0] <= 2.41f && maxoff[1] <= 2.41f && maxoff[2] <= 2.41f && maxoff[1] > 1.5f,
         "pour scatter is a fixed +-2.4 u square at every brush (ring 2.8)", "max off %.2f %.2f %.2f",
         maxoff[0], maxoff[1], maxoff[2]);
    M->brush = 8;

    /* charge mix and emit patterns */
    matter_clear_particles();
    for (int i = 0; i < 64; i++) {
        int c = (i < 24) ? 0 : (i < 40 ? 1 : 2);
        M->brush_charge = c;
        M->count = 0;
        float bx = 500.0f, by = 300.0f;
        spawn_at(bx, by, 16);
        int pos = 0, neg = 0;
        for (int j = 0; j < M->count; j++) { if (M->p[j].charge > 0) pos++; else neg++; }
        if (c == 1 && neg != 0) achk(0, "CHARGE (+) pours only positive", "%d+ %d-", pos, neg);
        if (c == 2 && pos != 0) achk(0, "CHARGE (-) pours only negative", "%d+ %d-", pos, neg);
        if (c == 0 && (pos == 0 || neg == 0)) achk(0, "CHARGE MIX pours both signs", "%d+ %d-", pos, neg);
    }
    achk(1, "CHARGE MIX / (+) / (-) sign behaviour", "checked over 64 small pours");
    M->brush_charge = 0;
    /* RADIAL => v perpendicular to offset; VORTEX => tangential; DRAG => mouse delta */
    for (int mode = 0; mode < 4; mode++) {
        M->emit_mode = mode;
        matter_clear_particles();
        g_mouse_canvas = (Vector2){ 600, 400 };
        g_inject = true; frame_begin(); g_mdelta = (Vector2){ 40.0f, 0.0f };
        M->brush = 4;
        spawn_at(500.0f, 300.0f, 32);
        double dsum = 0.0, cross = 0.0, vx = 0.0, vy = 0.0;
        for (int i = 0; i < M->count; i++) {
            double dx = M->p[i].x - 500.0, dy = M->p[i].y - 300.0;
            double l = sqrt(dx * dx + dy * dy); if (l < 1e-6) continue;
            double dot = (dx * M->p[i].vx + dy * M->p[i].vy) / l;
            dsum += dot; cross += (dx * M->p[i].vy - dy * M->p[i].vx) / l;
            vx += M->p[i].vx; vy += M->p[i].vy;
        }
        int nn = M->count ? M->count : 1;

        alog("      emit mode %d: count %d  mean radial v %.2f  mean tangential %.2f  mean v %.1f,%.1f\n",
             mode, M->count, dsum / nn, cross / nn, vx / nn, vy / nn);
        if (mode == MAT_EMIT_CLOUD || mode == MAT_EMIT_DRAG) {
            /* CLOUD: random; DRAG: follows the injected mouse delta +x */
            if (mode == MAT_EMIT_DRAG)
                achk(vx / nn > 15.0 && fabs(vy / nn) < 1.0, "DRAG aims the pour along the mouse delta (+x)",
                     "mean v %.1f,%.1f", vx / nn, vy / nn);
        }
        if (mode == MAT_EMIT_RADIAL)
            achk(dsum / nn > 15.0, "RADIAL heads outward along the spawn offset", "radial %.1f", dsum / nn);
        if (mode == MAT_EMIT_VORTEX)
            achk(fabs(dsum / nn) < 2.0 && fabs(cross / nn) > 15.0, "VORTEX is tangential, not radial",
                 "radial %.1f tangential %.1f", dsum / nn, cross / nn);
        frame_begin();
    }
    g_inject = false;
    M->emit_mode = MAT_EMIT_CLOUD;

    /* wall size grows with brush, erase reach grows with brush, blast radius = 60+2b */
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_EMPTY;
    matter_reset(M->seed);
    M->brush = 1;
    matter_paint_wall(500, 300, brush_reach_world(true, false));
    /* matter_paint_wall returns void: count the wall cells that changed from 0 */
    size_t wcells = (size_t)M->wall_w * (size_t)M->wall_h; int wall1 = 0; for (size_t i = 0; i < wcells; i++) if (M->wall[i]) wall1++;
    memset(M->wall, 0, wcells); M->wall_dirty = true;
    M->brush = 8; matter_paint_wall(500, 300, brush_reach_world(true, false));
    int wall8 = 0; for (size_t i = 0; i < wcells; i++) if (M->wall[i]) wall8++;
    memset(M->wall, 0, wcells); M->wall_dirty = true;
    achk(wall1 > 0 && wall8 > wall1 * 4, "WALL reach grows with BRUSH (cells painted at brush 1 vs 8)",
         "%d vs %d wall cells (2 u cells)", wall1, wall8);
    alog("      wall cells at brush 1 = %d, at brush 8 = %d (a cell is 2x2 world u; brush 1 is NOT one cell)\n",
         wall1, wall8);

    /* erase reach: particle at 10 u is erased at brush 8 (reach 16) not at brush 4 (reach 8) */
    matter_clear_particles();
    M->brush = 4;
    matter_test_add_particle(510, 300, 0, 0, 1);
    erase_dab_at(500, 300);
    int after4 = M->count;
    M->brush = 8;
    matter_test_add_particle(510, 300, 0, 0, 1);
    erase_dab_at(500, 300);
    int after8 = M->count;
    achk(after4 == 1 && after8 == 0, "erase reach: 10 u particle survives brush 4 (reach 8), erased at brush 8 (reach 16)",
         "count %d -> %d", after4, after8);

    /* erase targets (brush 8: the painted block spans x 482..518 around 500 and
       the erase reach is 16, so a dab at 530 covers x 514..546: wall cell 516 is
       in reach, a particle at 540 is in reach, the wall centre 500 is not) */
    matter_clear_particles();
    matter_paint_wall(500, 300, 16.0f);
    matter_set_erase_target(MAT_ERASE_PARTICLES);
    matter_test_add_particle(540, 300, 0, 0, 1);
    bool pre_wall = matter_wall_at(516, 300);
    erase_dab_at(530, 300);
    achk(pre_wall && M->count == 0 && matter_wall_at(516, 300),
         "ERASE TARGET PARTICLES removes particles in reach, wall stays", "");
    matter_clear_particles();
    memset(M->wall, 0, wcells); M->wall_dirty = true;
    matter_paint_wall(500, 300, 16.0f);
    matter_test_add_particle(540, 300, 0, 0, 1);
    matter_set_erase_target(MAT_ERASE_WALLS);
    erase_dab_at(530, 300);
    achk(M->count == 1 && !matter_wall_at(516, 300) && matter_wall_at(500, 300),
         "ERASE TARGET WALLS removes wall in reach, particle untouched",
         "count %d wall516 %d wall500 %d", M->count, (int)matter_wall_at(516, 300),
         (int)matter_wall_at(500, 300));
    memset(M->wall, 0, wcells); M->wall_dirty = true;
    matter_paint_wall(500, 300, 16.0f);
    matter_set_erase_target(MAT_ERASE_BOTH);
    erase_dab_at(530, 300);
    achk(M->count == 0 && !matter_wall_at(516, 300),
         "ERASE TARGET BOTH removes particle and wall in reach", "");
    matter_set_erase_target(MAT_ERASE_PARTICLES);
    memset(M->wall, 0, wcells); M->wall_dirty = true;

    /* blast: radius argument = 60 + 2*brush; power 180 (the X / right-click call) */
    matter_clear_particles();
    matter_test_add_particle(544, 300, 0, 0, 1);   /* 44 from centre */
    matter_test_add_particle(570, 300, 0, 0, 1);   /* 70 from centre */
    matter_test_add_particle(580, 300, 0, 0, 1);   /* 80 */
    matter_blast(500, 300, 60 + 2.0f * 1, 180.0f);
    bool moved70_b1 = M->p[1].vx != 0.0f, moved44 = M->p[0].vx != 0.0f;
    matter_blast(500, 300, 60 + 2.0f * 8, 180.0f);
    bool moved70_b8 = M->p[1].vx != 0.0f;
    achk(moved44 && !moved70_b1 && moved70_b8, "blast radius = 60 + 2*brush (70 u hit at brush 8, not at brush 1)",
         "44:%d 70@b1:%d 70@b8:%d", (int)moved44, (int)moved70_b1, (int)moved70_b8);
    matter_clear_particles();
}

/* ================================================================== */
/* 5. keyboard shortcuts through the real handlers                      */
/* ================================================================== */
static void sec_keys(void) {
    asec("keyboard shortcuts through handle_play_keys()/matter_handle_keys()/layout_keys()/camera_input()");
    Matter *M = matter_state();
    inj_start();
    play_state_reset();

    /* --- handle_play_keys ------------------------------------------- */
    tap_key(KEY_F1); handle_play_keys(); tap_done(KEY_F1);
    bool h1 = g_show_help;
    tap_key(KEY_H); handle_play_keys(); tap_done(KEY_H);
    bool h2 = g_show_help;
    tap_key(KEY_F1); handle_play_keys(); tap_done(KEY_F1);
    bool h3 = g_show_help;
    tap_key(KEY_H); handle_play_keys(); tap_done(KEY_H);
    achk(h1 && !h2 && h3 && !g_show_help, "F1 / H toggle the help overlay", "");

    tap_key(KEY_F2); handle_play_keys(); tap_done(KEY_F2);
    bool d0 = g_pan_data.visible;
    tap_key(KEY_F2); handle_play_keys(); tap_done(KEY_F2);
    bool d1 = g_pan_data.visible;
    tap_key(KEY_F3); handle_play_keys(); tap_done(KEY_F3);
    bool p0 = g_pan_phys.visible;
    tap_key(KEY_F3); handle_play_keys(); tap_done(KEY_F3);
    tap_key(KEY_F4); handle_play_keys(); tap_done(KEY_F4);
    bool w0 = g_pan_world.visible;
    tap_key(KEY_F4); handle_play_keys(); tap_done(KEY_F4);
    achk(!d0 && d1 && !p0 && g_pan_phys.visible && !w0 && g_pan_world.visible,
         "F2 / F3 / F4 toggle DATA, PHYSICS, WORLD visibility", "");

    pal_set(THEME_ABYSS);
    Theme tseq[5];
    for (int i = 0; i < 5; i++) { tap_key(KEY_T); handle_play_keys(); tap_done(KEY_T); tseq[i] = pal_theme(); }
    achk(tseq[0] == THEME_EMBER && tseq[1] == THEME_MATRIX && tseq[2] == THEME_NEON &&
         tseq[3] == THEME_CANDY && tseq[4] == THEME_ABYSS, "T cycles all five themes and wraps", "");
    pal_set(THEME_ABYSS);

    tap_key(KEY_SPACE); handle_play_keys(); tap_done(KEY_SPACE);
    bool pz1 = g_paused;
    tap_key(KEY_SPACE); handle_play_keys(); tap_done(KEY_SPACE);
    achk(pz1 && !g_paused, "SPACE toggles pause", "");

    g_paused = true;
    double sacc0 = M->step_acc;
    tap_key(KEY_PERIOD); handle_play_keys(); tap_done(KEY_PERIOD);
    double sacc1 = M->step_acc;
    g_paused = false;
    tap_key(KEY_PERIOD); handle_play_keys(); tap_done(KEY_PERIOD);
    double sacc2 = M->step_acc;
    achk(sacc1 == sacc0 + 1.0 && sacc2 == sacc1, "'.' advances exactly one step while paused, nothing when live",
         "%.0f -> %.1f -> %.1f", sacc0, sacc1, sacc2);

    g_show_perf = false;
    tap_key(KEY_TAB); handle_play_keys(); tap_done(KEY_TAB);
    bool pf1 = g_show_perf;
    tap_key(KEY_TAB); handle_play_keys(); tap_done(KEY_TAB);
    achk(pf1 && !g_show_perf, "TAB toggles the performance overlay (no CTRL)", "");

    ui_scale_set_user(1.0f); ui_set_view(1600, 900);
    int us[5];
    for (int i = 0; i < 5; i++) {
        tap_key(KEY_F10); handle_play_keys(); tap_done(KEY_F10);
        us[i] = ui_pct(); ui_set_view(1600, 900);
    }
    achk(us[0] == 115 && us[1] == 130 && us[2] == 145 && us[3] == 85 && us[4] == 100,
         "F10 cycles UI SCALE 100->115->130->145->85->100", "%d %d %d %d %d", us[0], us[1], us[2], us[3], us[4]);
    ui_scale_set_user(1.0f); ui_set_view(1600, 900); layout_ui(1600, 900);

    frame_begin();
    tap_key(KEY_F12); handle_system_keys(); tap_done(KEY_F12);
    achk(g_want_shot, "F12 (system key handler) requests a screenshot", "");

    remove("verify/matter_world.prim");
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_CLOT; matter_reset(M->seed);
    int c_before = M->count;
    uint32_t seed_before = M->seed;
    tap_key(KEY_F5); handle_play_keys(); tap_done(KEY_F5);
    FILE *f = fopen("verify/matter_world.prim", "rb"); bool f5ok = f != NULL; if (f) fclose(f);
    matter_clear_particles();
    int c_mid = M->count;
    tap_key(KEY_F9); handle_play_keys(); tap_done(KEY_F9);
    achk(f5ok && c_before > 0 && c_mid == 0 && M->count == c_before && M->seed == seed_before,
         "F5 saves and F9 restores verify/matter_world.prim", "%d -> %d -> %d", c_before, c_mid, M->count);

    tap_key(KEY_ESCAPE); handle_play_keys(); tap_done(KEY_ESCAPE);
    bool escmenu = menu_is_open() && menu_screen() == MENU_PAUSE && g_paused;
    menu_close_to_play(); g_paused = false;
    achk(escmenu, "ESC opens the PAUSE menu", "");

    /* --- layout_keys (CTRL combos) ---------------------------------- */
    play_state_reset();
    ui_panel_layout_reset(); layout_ui(1600, 900);
    g_layout_focus = 0;
    g_kdown[KEY_LEFT_CONTROL] = 1;
    tap_key(KEY_TAB); handle_play_keys(); tap_done(KEY_TAB);
    int f1 = g_layout_focus;
    tap_key(KEY_TAB); handle_play_keys(); tap_done(KEY_TAB);
    int f2 = g_layout_focus;
    /* CTRL+LEFT moves the target panel by 12*ui_s */
    g_layout_focus = 1;                       /* PHYSICS: away from the canvas edge */
    float bx = g_layout_panels[g_layout_focus]->x;
    tap_key(KEY_LEFT); handle_play_keys(); tap_done(KEY_LEFT);
    float bx2 = g_layout_panels[g_layout_focus]->x;
    /* CTRL+SHIFT+LEFT scales down, CTRL+PAGEUP scales up, CTRL+ENTER collapses */
    g_kdown[KEY_LEFT_SHIFT] = 1;
    float sc0 = g_layout_panels[g_layout_focus]->scale;
    tap_key(KEY_LEFT); handle_play_keys(); tap_done(KEY_LEFT);
    float sc1 = g_layout_panels[g_layout_focus]->scale;
    g_kdown[KEY_LEFT_SHIFT] = 0;
    tap_key(KEY_PAGE_UP); handle_play_keys(); tap_done(KEY_PAGE_UP);
    float sc2 = g_layout_panels[g_layout_focus]->scale;
    bool col0 = g_layout_panels[g_layout_focus]->collapsed;
    tap_key(KEY_ENTER); handle_play_keys(); tap_done(KEY_ENTER);
    bool col1 = g_layout_panels[g_layout_focus]->collapsed;
    g_kdown[KEY_LEFT_CONTROL] = 0;
    achk(f1 == 1 && f2 == 2, "CTRL+TAB cycles the layout target DATA->PHYSICS->WORLD", "%d,%d", f1, f2);
    achk(fabsf((bx - bx2) - 12.0f * ui_s()) < 0.6f, "CTRL+LEFT moves the target panel 12 px (x ui_s)",
         "%.2f -> %.2f", bx, bx2);
    achk(fabsf(sc1 - (sc0 - 0.05f)) < 0.001f && fabsf(sc2 - (sc1 + 0.05f)) < 0.001f,
         "CTRL+SHIFT+LEFT / CTRL+PAGEUP scale the panel -/+ 0.05", "%.2f -> %.2f -> %.2f", sc0, sc1, sc2);
    achk(!col0 && col1, "CTRL+ENTER collapses the target panel", "");
    ui_panel_layout_reset(); layout_ui(1600, 900); g_layout_focus = 0;

    /* --- matter_handle_keys ----------------------------------------- */
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_CLOT;
    matter_reset(M->seed);
    bool g0 = M->gravity, b0 = M->bounce, f0 = M->freeze, w0f = M->wrap, l0 = M->bonds;
    tap_key(KEY_G); matter_handle_keys(); tap_done(KEY_G);
    bool g1 = M->gravity;
    tap_key(KEY_G); matter_handle_keys(); tap_done(KEY_G);
    tap_key(KEY_B); matter_handle_keys(); tap_done(KEY_B);
    bool b1 = M->bounce;
    tap_key(KEY_B); matter_handle_keys(); tap_done(KEY_B);
    tap_key(KEY_F); matter_handle_keys(); tap_done(KEY_F);
    bool fr1 = M->freeze;
    tap_key(KEY_F); matter_handle_keys(); tap_done(KEY_F);
    tap_key(KEY_W); matter_handle_keys(); tap_done(KEY_W);
    bool w1 = M->wrap;
    tap_key(KEY_W); matter_handle_keys(); tap_done(KEY_W);
    tap_key(KEY_L); matter_handle_keys(); tap_done(KEY_L);
    bool l1 = M->bonds; int nb_on = M->nbond;
    tap_key(KEY_L); matter_handle_keys(); tap_done(KEY_L);
    achk(g1 != g0 && b1 != b0 && fr1 != f0 && w1 != w0f && l1 != l0 && g0 == M->gravity &&
         b0 == M->bounce && f0 == M->freeze && w0f == M->wrap && l0 == M->bonds,
         "G / B / F / W / L toggle gravity, bounce, freeze, wrap, bonds both ways", "");
    achk(l1 && nb_on > 1000, "L on welds the CLOT into a real spring network", "%d bonds", nb_on);
    M->bonds = false; M->nbond = 0; bond_reset();

    int ch[4]; ch[0] = M->brush_charge;
    for (int i = 1; i < 4; i++) { tap_key(KEY_P); matter_handle_keys(); tap_done(KEY_P); ch[i] = M->brush_charge; }
    achk(ch[1] == 1 && ch[2] == 2 && ch[3] == 0, "P cycles brush charge MIX -> (+) -> (-) -> MIX", "%d %d %d", ch[1], ch[2], ch[3]);
    int em[5]; em[0] = M->emit_mode;
    for (int i = 1; i < 5; i++) { tap_key(KEY_J); matter_handle_keys(); tap_done(KEY_J); em[i] = M->emit_mode; }
    achk(em[1] == MAT_EMIT_RADIAL && em[2] == MAT_EMIT_VORTEX && em[3] == MAT_EMIT_DRAG && em[4] == MAT_EMIT_CLOUD,
         "J cycles emit pattern CLOUD -> RADIAL -> VORTEX -> DRAG -> CLOUD", "%d %d %d %d", em[1], em[2], em[3], em[4]);

    M->style = 0;
    int st[4];
    for (int i = 0; i < 4; i++) { tap_key(KEY_ONE + i); matter_handle_keys(); tap_done(KEY_ONE + i); st[i] = M->style; }
    achk(st[0] == 0 && st[1] == 1 && st[2] == 2 && st[3] == 3, "1-4 select DOTS / SQUARES / RINGS / SOFT", "%d %d %d %d", st[0], st[1], st[2], st[3]);
    M->psize = 1;
    int ps[5];
    for (int i = 0; i < 5; i++) { tap_key(KEY_F6); matter_handle_keys(); tap_done(KEY_F6); ps[i] = M->psize; }
    achk(ps[0] == 2 && ps[1] == 3 && ps[2] == 4 && ps[3] == 1 && ps[4] == 2,
         "F6 cycles pixel size 1 -> 2 -> 3 -> 4 -> 1", "%d %d %d %d", ps[0], ps[1], ps[2], ps[3]);
    int wp[5]; wp[0] = M->world_preset;
    for (int i = 1; i < 5; i++) { tap_key(KEY_F7); matter_handle_keys(); tap_done(KEY_F7); wp[i] = M->world_preset; }
    achk(wp[0] == MAT_WORLD_CLOT && wp[1] == MAT_WORLD_RAIN && wp[2] == MAT_WORLD_RING &&
         wp[3] == MAT_WORLD_EMPTY && wp[4] == MAT_WORLD_CLOT,
         "F7 cycles starting world CLOT -> RAIN -> RING -> EMPTY -> CLOT", "%d %d %d %d %d", wp[0], wp[1], wp[2], wp[3], wp[4]);
    int szs[4]; szs[0] = M->size_preset;
    for (int i = 1; i < 4; i++) { tap_key(KEY_F8); matter_handle_keys(); tap_done(KEY_F8); szs[i] = M->size_preset; }
    achk(szs[0] == MAT_SIZE_MEDIUM && szs[1] == MAT_SIZE_LARGE && szs[2] == MAT_SIZE_SMALL && szs[3] == MAT_SIZE_MEDIUM,
         "F8 cycles world size MEDIUM -> LARGE -> SMALL -> MEDIUM", "%d %d %d %d", szs[0], szs[1], szs[2], szs[3]);

    /* 9 / 0 rate, [ / ] brush (the F1 card used to call these the rate!) */
    M->timescale = 100; M->brush = 8;
    tap_key(KEY_NINE); matter_handle_keys(); tap_done(KEY_NINE);
    int r9 = M->timescale;
    tap_key(KEY_ZERO); matter_handle_keys(); tap_done(KEY_ZERO);
    int r0 = M->timescale;
    M->timescale = 3;
    tap_key(KEY_NINE); matter_handle_keys(); tap_done(KEY_NINE);
    int rlo = M->timescale;
    M->timescale = 398;
    tap_key(KEY_ZERO); matter_handle_keys(); tap_done(KEY_ZERO);
    int rhi = M->timescale;
    M->timescale = 100;
    tap_key(KEY_RIGHT_BRACKET); matter_handle_keys(); tap_done(KEY_RIGHT_BRACKET);
    int br_up = M->brush;
    tap_key(KEY_LEFT_BRACKET); matter_handle_keys(); tap_done(KEY_LEFT_BRACKET);
    int br_dn = M->brush;
    achk(r9 == 95 && r0 == 100 && rlo == 1 && rhi == 400, "9 / 0 step the RATE by 5 and clamp to 1..400", "%d %d %d %d", r9, r0, rlo, rhi);
    achk(br_up == 9 && br_dn == 8, "] / [ step the BRUSH, not the rate: 8 -> 9 -> 8", "%d %d (timescale %d)", br_up, br_dn, M->timescale);
    M->brush = 8;

    /* UP/DOWN slider select, LEFT/RIGHT adjust, CTRL+arrows excluded */
    M->sel = MATP_MASS;
    tap_key(KEY_DOWN); matter_handle_keys(); tap_done(KEY_DOWN);
    int s1 = M->sel;
    tap_key(KEY_UP); matter_handle_keys(); tap_done(KEY_UP);
    int s2 = M->sel;
    tap_key(KEY_UP); matter_handle_keys(); tap_done(KEY_UP);
    int s3 = M->sel;
    M->sel = MATP_GLOW;
    int pv0 = M->pglow;
    tap_key(KEY_RIGHT); matter_handle_keys(); tap_done(KEY_RIGHT);
    int pv1 = M->pglow;
    tap_key(KEY_LEFT); matter_handle_keys(); tap_done(KEY_LEFT);
    int pv2 = M->pglow;
    M->sel = MATP_GLOW;
    g_kdown[KEY_LEFT_CONTROL] = 1;
    tap_key(KEY_DOWN); matter_handle_keys(); tap_done(KEY_DOWN);
    int sel_ctrl = M->sel;
    g_kdown[KEY_LEFT_CONTROL] = 0;
    achk(s1 == MATP_CHARGE && s2 == MATP_MASS && s3 == MATP_BRUSH, "UP / DOWN move the PHYSICS slider selection and wrap",
         "%d %d %d", s1, s2, s3);
    achk(pv1 == pv0 + 1 && pv2 == pv0, "LEFT / RIGHT adjust the selected slider by its step (GLOW +-1)", "%d %d %d", pv0, pv1, pv2);
    achk(sel_ctrl == MATP_GLOW, "CTRL+DOWN is left to the panel layout, not the slider selector", "%d", sel_ctrl);
    M->sel = MATP_MASS; M->pglow = 26;

    /* R same seed / N new seed / C clear trails (fast EMPTY world) */
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_EMPTY;
    matter_reset(12345);
    uint32_t sd0 = M->seed;
    matter_test_add_particle(300, 200, 0, 0, 1);
    tap_key(KEY_R); matter_handle_keys(); tap_done(KEY_R);
    bool r_ok = M->seed == sd0 && M->count == 0 && M->world_preset == MAT_WORLD_EMPTY;
    tap_key(KEY_N); matter_handle_keys(); tap_done(KEY_N);
    uint32_t ns = sd0 * 1664525u + 1013904223u;
    bool n_ok = M->seed == ns && M->seed != sd0;
    achk(r_ok, "R resets the world with the same seed (EMPTY stays empty)", "seed %u", M->seed);
    achk(n_ok, "N reseeds deterministically: seed*1664525 + 1013904223", "seed %u -> %u", sd0, ns);
    canvas_ensure();
    if (M->canvas) memset(M->canvas, 77, canvas_bytes());
    tap_key(KEY_C); matter_handle_keys(); tap_done(KEY_C);
    int nz = 0; if (M->canvas) for (size_t i = 0; i < canvas_bytes(); i += 997) if (M->canvas[i]) nz++;
    achk(M->canvas != NULL && nz == 0, "C clears the trail canvas", "%d nonzero samples", nz);

    /* camera_input: O refit, = / - zoom */
    play_state_reset();
    camera_fit();
    float fit0 = g_cam.zoom;
    cam_zoom_at(&g_cam, (Vector2){ 800, 450 }, 2.0f, fit0 * 0.35f, 24.0f);
    float zoomed = g_cam.zoom;
    tap_key(KEY_O); camera_input(); tap_done(KEY_O);
    bool o_ok = fabsf(g_cam.zoom - fit0) < 0.001f;
    g_kdown[KEY_EQUAL] = 1; frame_begin();
    camera_input();
    float z_eq = g_cam.zoom;
    g_kdown[KEY_EQUAL] = 0; g_kdown[KEY_MINUS] = 1; frame_begin();
    camera_input();
    float z_minus = g_cam.zoom;
    g_kdown[KEY_MINUS] = 0;
    achk(zoomed > fit0 * 1.9f && o_ok, "O refits and recentres the camera", "%.4f -> %.4f -> %.4f", fit0, zoomed, g_cam.zoom);
    achk(fabsf(z_eq - z_minus * 1.03f) < 0.05f || fabsf(z_eq / (z_minus > 0 ? z_minus : 1) - 1.03f) < 0.01f,
         "= / - zoom the camera around the centre by 1.03x", "%.4f -> %.4f", z_eq, z_minus);
    /* wheel zoom keeps the world point under the pointer; right/middle drag pans */
    camera_fit();
    cam_zoom_at(&g_cam, (Vector2){ 800, 450 }, 2.0f, fit0 * 0.35f, 24.0f);
    Vector2 anchor = { 1000.0f, 400.0f };
    g_mouse_canvas = anchor; g_mouse_over_ui = false;
    Vector2 wb = cam_from_screen(&g_cam, anchor);
    frame_begin(); g_wheel = 1.0f;
    camera_input();
    Vector2 wa = cam_from_screen(&g_cam, anchor);
    bool anchor_ok = fabsf(wa.x - wb.x) < 0.05f && fabsf(wa.y - wb.y) < 0.05f;
    achk(anchor_ok, "wheel zoom keeps the world point under the pointer fixed",
         "(%.2f,%.2f) -> (%.2f,%.2f)", (double)wb.x, (double)wb.y, (double)wa.x, (double)wa.y);
    float cx0 = g_cam.cx, cy0 = g_cam.cy, zm = g_cam.zoom;
    frame_begin(); g_mdown[MOUSE_BUTTON_RIGHT] = 1; g_mdelta = (Vector2){ 20.0f, 10.0f };
    camera_input();
    bool pan_r = fabsf((cx0 - g_cam.cx) - 20.0f / zm) < 0.01f &&
                 fabsf((cy0 - g_cam.cy) - 10.0f / zm) < 0.01f;
    g_mdown[MOUSE_BUTTON_RIGHT] = 0;
    cx0 = g_cam.cx; cy0 = g_cam.cy;
    frame_begin(); g_mdown[MOUSE_BUTTON_MIDDLE] = 1; g_mdelta = (Vector2){ -12.0f, 6.0f };
    camera_input();
    bool pan_m = fabsf((cx0 - g_cam.cx) + 12.0f / zm) < 0.01f &&
                 fabsf((cy0 - g_cam.cy) - 6.0f / zm) < 0.01f;
    g_mdown[MOUSE_BUTTON_MIDDLE] = 0;
    achk(pan_r && pan_m, "right drag and middle drag pan the camera by the mouse delta / zoom",
         "right %d middle %d", (int)pan_r, (int)pan_m);
    inj_stop();
    play_state_reset();
    camera_fit();
}

/* ================================================================== */
/* 6. mouse hit-tests: bar buttons, top bar, panel widgets             */
/* ================================================================== */
static void sec_mouse(void) {
    asec("mouse hit-tests: bottom bar buttons, top bar tabs, WORLD/PHYSICS panel widgets, RATE slider");
    Matter *M = matter_state();
    inj_start();
    play_state_reset();
    ui_panel_layout_reset();
    layout_ui(1600.0f, 900.0f);
    matter_reset_preset(MAT_WORLD_CLOT);       /* the R/N/C tests left EMPTY selected */
    matter_bar_layout(g_bot_bar);

    bool st0[5] = { M->gravity, M->bonds, M->freeze, M->wrap, M->bounce };
    int toggled[5] = { 0, 0, 0, 0, 0 };
    for (int i = 0; i < 5; i++) {
        tap_mouse(centre(g_bl.chip[i]));
        matter_bar_input(g_bot_bar);
        mouse_up(); frame_begin();
        bool now[5] = { M->gravity, M->bonds, M->freeze, M->wrap, M->bounce };
        toggled[i] = now[i] != st0[i];
    }
    bool chok = toggled[0] && toggled[1] && toggled[2] && toggled[3] && toggled[4];
    bool chback = M->gravity != st0[0] && M->freeze != st0[2] && M->wrap != st0[3] &&
                  M->bounce != st0[4] && M->bonds != st0[1];
    achk(chok && chback, "clicking GRAVITY/BONDS/FREEZE/WRAP/BOUNCE chips toggles each flag",
         "toggled %d%d%d%d%d; bonds %d", toggled[0], toggled[1], toggled[2], toggled[3], toggled[4], (int)M->bonds);
    M->gravity = st0[0]; M->freeze = st0[2]; M->wrap = st0[3]; M->bounce = st0[4];
    if (M->bonds) { M->bonds = false; bond_reset(); }

    M->emit_mode = 0;
    tap_mouse(centre(g_bl.emit)); matter_bar_input(g_bot_bar); mouse_up(); frame_begin();
    int em1 = M->emit_mode;
    M->brush_charge = 0;
    tap_mouse(centre(g_bl.charge)); matter_bar_input(g_bot_bar); mouse_up(); frame_begin();
    int cg1 = M->brush_charge;
    achk(em1 == 1 && cg1 == 1, "EMIT chip cycles the pattern; CHARGE chip cycles the mix", "emit %d charge %d", em1, cg1);
    M->emit_mode = 0; M->brush_charge = 0;

    matter_clear_particles();
    int zero = M->count;
    tap_mouse(centre(g_bl.reset)); matter_bar_input(g_bot_bar); mouse_up(); frame_begin();
    achk(zero == 0 && M->count == target_count() && M->count > 1000, "RESET chip rebuilds the preset world",
         "0 -> %d (target %d)", M->count, target_count());

    int tools[3] = { -1, -1, -1 };
    for (int i = 0; i < 3; i++) {
        matter_bar_layout(g_bot_bar);
        tap_mouse(centre(g_bl.tool[i])); matter_bar_input(g_bot_bar); mouse_up(); frame_begin();
        tools[i] = matter_tool();
    }
    achk(tools[0] == MAT_TOOL_POUR && tools[1] == MAT_TOOL_WALL && tools[2] == MAT_TOOL_ERASE,
         "POUR / WALL / ERASE chips select the three tools", "%d %d %d", tools[0], tools[1], tools[2]);
    matter_bar_layout(g_bot_bar);
    bool row_vis = g_bl.erase_row;
    int ets[3] = { -1, -1, -1 };
    for (int i = 0; i < 3; i++) {
        matter_bar_layout(g_bot_bar);
        tap_mouse(centre(g_bl.erase_chip[i])); matter_bar_input(g_bot_bar); mouse_up(); frame_begin();
        matter_bar_layout(g_bot_bar);
        ets[i] = matter_erase_target();
    }
    achk(row_vis && ets[0] == 0 && ets[1] == 1 && ets[2] == 2,
         "ERASE TARGET row appears with ERASE and its chips select PARTICLES/WALLS/BOTH", "%d %d %d", ets[0], ets[1], ets[2]);
    matter_set_tool(MAT_TOOL_POUR);
    matter_set_erase_target(0);
    matter_bar_layout(g_bot_bar);
    achk(!g_bl.erase_row, "ERASE TARGET row hides again when another tool is selected", "");

    /* RATE slider: click halfway along its track -> 50 % of 1..400 */
    M->timescale = 100;
    matter_bar_layout(g_bot_bar);
    {
        Rectangle bar = ui_slider_bar(g_bl.rate);
        Vector2 at = { bar.x + bar.width * 0.5f, bar.y + bar.height * 0.5f };
        tap_mouse(at); matter_bar_input(g_bot_bar);
        int mid = M->timescale;
        mouse_up(); frame_begin();
        g_mreleased[MOUSE_BUTTON_LEFT] = 1;
        matter_bar_input(g_bot_bar);
        frame_begin();
        Rectangle bar2 = ui_slider_bar(g_bl.rate);
        tap_mouse((Vector2){ bar2.x + bar2.width * 0.25f, bar2.y + bar2.height * 0.5f });
        matter_bar_input(g_bot_bar);
        int quarter = M->timescale;
        mouse_up(); frame_begin(); g_mreleased[MOUSE_BUTTON_LEFT] = 1;
        matter_bar_input(g_bot_bar); frame_begin();
        achk(mid >= 198 && mid <= 202 && quarter >= 98 && quarter <= 102,
             "RATE slider click maps x to value (50% -> 200, 25% -> 100)", "mid %d quarter %d", mid, quarter);
    }
    M->timescale = 100;

    /* top bar tabs */
    topbar_layout();
    g_pan_data.visible = g_pan_phys.visible = g_pan_world.visible = true;
    tap_mouse(centre(g_tl.btn[0])); topbar_input(); mouse_up(); frame_begin();
    bool v0 = g_pan_data.visible;
    g_pan_data.visible = true;
    tap_mouse(centre(g_tl.btn[1])); topbar_input(); mouse_up(); frame_begin();
    bool v1 = g_pan_phys.visible;
    g_pan_phys.visible = true;
    tap_mouse(centre(g_tl.btn[2])); topbar_input(); mouse_up(); frame_begin();
    bool v2 = g_pan_world.visible;
    g_pan_world.visible = true;
    achk(!v0 && !v1 && !v2, "top bar DATA / PHYSICS / WORLD tabs toggle their panel", "");
    pal_set(THEME_ABYSS);
    tap_mouse(centre(g_tl.theme)); topbar_input(); mouse_up(); frame_begin();
    Theme th = pal_theme();
    tap_mouse(centre(g_tl.help)); topbar_input(); mouse_up(); frame_begin();
    bool hp = g_show_help;
    tap_mouse(centre(g_tl.help)); topbar_input(); mouse_up(); frame_begin();
    tap_mouse(centre(g_tl.menu)); bool mn = topbar_input(); mouse_up(); frame_begin();
    achk(th == THEME_EMBER && hp && !g_show_help && mn, "top bar THEME / HELP / MENU controls work",
         "theme %d help %d menu %d", (int)th, (int)hp, (int)mn);
    pal_set(THEME_ABYSS);

    /* --- WORLD panel buttons (window content hit-test) --------------- */
    play_state_reset();
    ui_panel_layout_reset();
    layout_ui(1600.0f, 900.0f);
    ui_pointer_set_chrome_hit(NULL);
    int wstyle = -1, wworld = -1, wsize = -1;
    int wcount = -1;
    Rectangle wc0 = { 0 };
    for (int pass = 0; pass < 3; pass++) {
        ui_pointer_test_begin();
        /* first find the content rect (no press) */
        ui_scale_push(ui_panel_effective_scale(&g_pan_world));
        ui_pointer_test_move(centre(g_pan_world.box));
        ui_pointer_begin_frame();
        wc0 = ui_panel_content(&g_pan_world);
        ui_scale_pop();
        Rectangle sr[4], wr[4], zr[3];
        float hy = 0;
        ui_scale_push(ui_panel_effective_scale(&g_pan_world));
        world_button_rows(wc0, sr, wr, zr, &hy);
        Vector2 pt = pass == 0 ? centre(sr[2]) : pass == 1 ? centre(wr[1]) : centre(zr[0]);
        ui_pointer_test_press(pt);
        g_mpressed[MOUSE_BUTTON_LEFT] = 1; g_mdown[MOUSE_BUTTON_LEFT] = 1;
        ui_pointer_begin_frame();
        Rectangle wc = ui_panel_input(&g_pan_world);
        matter_input_window(wc, 1);
        g_mpressed[MOUSE_BUTTON_LEFT] = 0; g_mdown[MOUSE_BUTTON_LEFT] = 0;
        ui_pointer_test_release(pt);
        ui_pointer_begin_frame();
        ui_pointer_test_end();
        ui_scale_pop();
        if (pass == 0) wstyle = M->style;
        if (pass == 1) { wworld = M->world_preset; wcount = M->count; }
        if (pass == 2) wsize = M->size_preset;
    }
    achk(wstyle == 2 && wworld == 1 && wcount == 9000 && wsize == 0,
         "WORLD panel buttons: RINGS style, RAIN world (9 000), SMALL size", "style %d world %d count %d size %d",
         wstyle, wworld, wcount, wsize);
    M->style = 0; matter_set_size(MAT_SIZE_MEDIUM); matter_reset_preset(0);
    play_state_reset(); ui_panel_layout_reset(); layout_ui(1600.0f, 900.0f);

    /* --- PHYSICS panel slider click ---------------------------------- */
    {
        UiPanel *pp = &g_pan_phys;
        ui_scale_push(ui_panel_effective_scale(pp));
        Rectangle pc = ui_panel_content(pp);
        Rectangle cell = phys_cell_desktop(pc, 0);   /* MASS SCALE */
        Rectangle bar = ui_slider_bar(cell);
        Vector2 pt = { bar.x + bar.width * 0.5f, bar.y + bar.height * 0.5f };
        ui_scale_pop();
        ui_pointer_test_begin();
        ui_pointer_test_press(pt);
        ui_pointer_begin_frame();
        tap_mouse(pt);
        ui_scale_push(ui_panel_effective_scale(pp));
        Rectangle rc = ui_panel_input(pp);
        if (rc.width > 0.0f) matter_input_window(rc, 0);
        ui_scale_pop();
        int mv = M->mass_scale;
        mouse_up(); frame_begin(); g_mreleased[MOUSE_BUTTON_LEFT] = 1;
        ui_scale_push(ui_panel_effective_scale(pp));
        Rectangle rc2 = ui_panel_input(pp);
        if (rc2.width > 0.0f) matter_input_window(rc2, 0);
        ui_scale_pop();
        ui_pointer_test_release(pt); ui_pointer_begin_frame(); ui_pointer_test_end();
        frame_begin();
        g_drag_id = -1; g_hover_id = -1;
        achk(mv >= 200 && mv <= 210, "PHYSICS MASS SCALE slider click at 50% -> about 2.05x", "%d", mv);
    }
    M->mass_scale = 100; M->mass_scale_cur = 100;
    ui_pointer_set_chrome_hit(NULL);
    inj_stop();
    play_state_reset(); ui_panel_layout_reset(); layout_ui(1600.0f, 900.0f);
    matter_set_size(MAT_SIZE_MEDIUM); M->world_preset = 0; matter_reset(M->seed);
}

/* ================================================================== */
/* 6b. play input: left-drag tools, modifiers, right-click blast, V/X/E */
/* ================================================================== */
static void sec_play_input(void) {
    asec("play input: V/X/E at the cursor, left-drag tools, CTRL/SHIFT override, right-click blast");
    Matter *M = matter_state();
    inj_start();
    play_state_reset();
    ui_panel_layout_reset();
    layout_ui(1600.0f, 900.0f);
    matter_set_size(MAT_SIZE_MEDIUM);
    M->world_preset = MAT_WORLD_EMPTY;
    matter_reset(M->seed);
    camera_fit();
    M->brush = 8; M->emit_mode = 0; M->brush_charge = 0; M->bonds = false;
    matter_set_tool(MAT_TOOL_POUR);
    matter_set_erase_target(0);
    Vector2 pt = cam_to_screen(&g_cam, 500.0f, 300.0f);
    g_mouse_canvas = pt;
    ui_begin_frame();
    g_ui_capture = false;
    tap_key(KEY_V);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    tap_done(KEY_V);
    achk(M->count == 40 + 8 * 6, "V emits a burst at the cursor: 40 + 6*brush particles", "%d", M->count);
    matter_clear_particles();
    matter_test_add_particle(510, 300, 0, 0, 1);
    frame_begin(); g_mouse_canvas = pt;
    tap_key(KEY_X);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    tap_done(KEY_X);
    achk(M->count == 1 && M->p[0].vx > 10.0f, "X blasts away from the cursor", "vx %.1f", (double)M->p[0].vx);
    frame_begin(); g_mouse_canvas = pt;
    tap_key(KEY_E);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    tap_done(KEY_E);
    achk(M->count == 0, "E erases at the cursor with the active ERASE TARGET", "%d", M->count);

    /* left drag with the lit chip */
    matter_set_tool(MAT_TOOL_POUR);
    frame_begin(); g_mouse_canvas = pt;
    tap_mouse(pt);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    mouse_up(); frame_begin();
    achk(M->count == 1 + 8 * 8 / 8 && M->count == 9, "left button down pours with the POUR chip (9 at brush 8)", "%d", M->count);
    matter_clear_particles();
    memset(M->wall, 0, (size_t)M->wall_w * (size_t)M->wall_h); M->wall_dirty = true;
    matter_set_tool(MAT_TOOL_WALL);
    frame_begin(); g_mouse_canvas = pt;
    tap_mouse(pt);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    mouse_up(); frame_begin();
    achk(matter_wall_at(500, 300), "left button down paints a wall with the WALL chip", "");
    matter_set_tool(MAT_TOOL_POUR);
    frame_begin(); g_mouse_canvas = pt;
    g_kdown[KEY_LEFT_SHIFT] = 1;
    matter_test_add_particle(505, 300, 0, 0, 1);
    tap_mouse(pt);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    mouse_up(); g_kdown[KEY_LEFT_SHIFT] = 0; frame_begin();
    achk(M->count == 0 && !matter_wall_at(520, 300), "SHIFT + left drag erases with the current target (POUR chip lit)", "");
    memset(M->wall, 0, (size_t)M->wall_w * (size_t)M->wall_h); M->wall_dirty = true;
    frame_begin(); g_mouse_canvas = pt;
    g_kdown[KEY_LEFT_CONTROL] = 1; g_kdown[KEY_LEFT_SHIFT] = 1;
    tap_mouse(pt);
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    mouse_up(); g_kdown[KEY_LEFT_CONTROL] = 0; g_kdown[KEY_LEFT_SHIFT] = 0; frame_begin();
    achk(matter_wall_at(500, 300), "CTRL + left drag paints wall and wins over SHIFT when both are held", "");
    memset(M->wall, 0, (size_t)M->wall_w * (size_t)M->wall_h); M->wall_dirty = true;
    matter_clear_particles();
    matter_test_add_particle(510, 300, 0, 0, 1);
    frame_begin(); g_mouse_canvas = pt;
    g_mdown[MOUSE_BUTTON_RIGHT] = 1; g_mpressed[MOUSE_BUTTON_RIGHT] = 1;
    matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
    g_mdown[MOUSE_BUTTON_RIGHT] = 0; g_mpressed[MOUSE_BUTTON_RIGHT] = 0; frame_begin();
    achk(M->p[0].vx != 0.0f || M->p[0].vy != 0.0f, "right click blasts at the pointer", "v %.2f,%.2f",
         (double)M->p[0].vx, (double)M->p[0].vy);
    inj_stop();
    play_state_reset();
    camera_fit();
    matter_set_size(MAT_SIZE_MEDIUM); matter_reset_preset(MAT_WORLD_CLOT);
}

/* ================================================================== */
/* 7. guide + settings layout (all pages build; guide scrolls to end)  */
/* ================================================================== */
static void sec_guide(void) {
    asec("FIELD GUIDE / SETTINGS / TITLE layout across UI scales");
    const float scales[4] = { 0.85f, 1.00f, 1.30f, 1.45f };
    for (int k = 0; k < 4; k++) {
        ui_scale_set_user(scales[k]);
        ui_set_view(1600.0f, 900.0f);
        MenuLayout L;
        build_guide(&L);
        float h1 = guide_column_left(L.guide_view.x, 0, L.guide_colw, false);
        float h2 = guide_column_right(L.guide_view.x + L.guide_colw + L.guide_gap, 0, L.guide_colw, false);
        bool ok = L.guide_h > 500.0f && L.guide_max > 0.0f && h1 > 200.0f && h2 > 200.0f &&
                  L.guide_view.height > 100.0f && L.guide_view.x >= L.panel.x &&
                  L.guide_view.x + L.guide_view.width <= L.panel.x + L.panel.width;
        achk(ok, "GUIDE content + viewport + scroll range build at a UI scale",
             "ui %d%%: left %.0f right %.0f view %.0f scroll %.0f", (int)(scales[k] * 100 + 0.5f),
             h1, h2, L.guide_view.height, L.guide_max);
        build_settings(&L);
        int nrows = 0;
        for (int i = 0; i < L.n; i++) if (L.row[i].focus >= 0) nrows++;
        achk(nrows == 14, "SETTINGS has 14 focus rows at this UI scale", "%d", nrows);
        build_title(&L);
        achk(L.n == 6, "TITLE has 6 rows", "%d", L.n);
        build_pause(&L);
        achk(L.n == 6, "PAUSE has 6 rows", "%d", L.n);
    }
    for (int k = 0; k < 2; k++) {
        float sc = k == 0 ? 1.00f : 1.45f;
        ui_scale_set_user(sc);
        ui_set_view(1024.0f, 576.0f);
        MenuLayout L2;
        build_guide(&L2);
        float h1 = guide_column_left(L2.guide_view.x, 0, L2.guide_colw, false);
        float h2 = guide_column_right(L2.guide_view.x + L2.guide_colw + L2.guide_gap, 0,
                                      L2.guide_colw, false);
        bool ok = L2.guide_h > 500.0f && L2.guide_max > 0.0f && h1 > 200.0f && h2 > 200.0f &&
                  L2.guide_view.height > 60.0f && L2.guide_view.x >= L2.panel.x &&
                  L2.guide_view.x + L2.guide_view.width <= L2.panel.x + L2.panel.width;
        achk(ok, "GUIDE content + viewport + scroll range build at 1024x576",
             "ui %d%%: left %.0f right %.0f view %.0f scroll %.0f", (int)(sc * 100 + 0.5f),
             h1, h2, L2.guide_view.height, L2.guide_max);
        build_settings(&L2);
        int nrows = 0;
        for (int i = 0; i < L2.n; i++) if (L2.row[i].focus >= 0) nrows++;
        achk(nrows == 14, "SETTINGS has 14 focus rows at 1024x576", "%d", nrows);
    }
    ui_scale_set_user(1.0f); ui_set_view(1600.0f, 900.0f);

    /* guide scrolling keys through update_guide */
    inj_start();
    MenuLayout L;
    build_guide(&L);
    g.scroll = 0.0f;
    Vector2 away = { -100.0f, -100.0f };
    tap_key(KEY_END); update_guide(&L, away, false); tap_done(KEY_END);
    float endscroll = g.scroll;
    tap_key(KEY_HOME); update_guide(&L, away, false); tap_done(KEY_HOME);
    float homescroll = g.scroll;
    tap_key(KEY_PAGE_DOWN); update_guide(&L, away, false); tap_done(KEY_PAGE_DOWN);
    float pgscroll = g.scroll;
    tap_key(KEY_DOWN); update_guide(&L, away, false); tap_done(KEY_DOWN);
    float dnscroll = g.scroll;
    g.scroll = 500.0f;
    frame_begin(); g_wheel = -2.0f; update_guide(&L, away, false); frame_begin();
    float whscroll = g.scroll;
    achk(fabsf(endscroll - L.guide_max) < 0.5f && homescroll == 0.0f && pgscroll > 100.0f &&
         dnscroll > pgscroll && whscroll > 500.0f,
         "GUIDE keys: END to max, HOME to 0, PAGEDOWN/arrow scroll down, wheel scrolls",
         "max %.0f end %.0f pg %.0f down %.0f wheel %.0f", L.guide_max, endscroll, pgscroll, dnscroll, whscroll);
    inj_stop();
    g.scroll = 0.0f;
}

/* ================================================================== */
/* 8. music keys from handle_system_keys (M / BACKSPACE / comma)       */
/* ================================================================== */
static void sec_music_keys(void) {
    asec("music keys: M mute, BACKSPACE next, comma previous - from play and from a menu");
    sm_init(SM_STYLE_MATTER, 4242u);
    if (sm_track_count() != 6) {
        achk(0, "sm_init rendered the six tracks", "%d", sm_track_count());
        return;
    }
    inj_start();
    play_state_reset();
    frame_begin();
    bool m0 = sm_muted();
    tap_key(KEY_M); handle_system_keys(); tap_done(KEY_M);
    bool m1 = sm_muted();
    tap_key(KEY_M); handle_system_keys(); tap_done(KEY_M);
    achk(m1 != m0 && sm_muted() == m0, "M toggles music mute in play", "");
    int i0 = sm_track_index();
    tap_key(KEY_BACKSPACE); handle_system_keys(); tap_done(KEY_BACKSPACE);
    int i1 = sm_track_index();
    tap_key(KEY_COMMA); handle_system_keys(); tap_done(KEY_COMMA);
    int i2 = sm_track_index();
    achk(i1 == (i0 + 1) % 6 && i2 == i0, "BACKSPACE skips to the next track, comma goes back",
         "%d -> %d -> %d", i0, i1, i2);
    /* from a menu screen (title): M still mutes and the key is not eaten */
    menu_open_title();
    frame_begin();
    bool mm0 = sm_muted();
    tap_key(KEY_M); handle_system_keys(); tap_done(KEY_M);
    bool mm1 = sm_muted();
    achk(mm1 != mm0, "M mutes from a menu screen too (music never stops for a menu)", "");
    if (sm_muted() != m0) sm_toggle_mute();
    /* while the MAX PARTICLES text field has focus BACKSPACE must edit, not skip */
    menu_open_settings();
    ui_num_begin(&g.num, 20000, UI_NUM_MAXLEN);
    int j0 = sm_track_index();
    frame_begin();
    tap_key(KEY_BACKSPACE); handle_system_keys(); tap_done(KEY_BACKSPACE);
    int j1 = sm_track_index();
    ui_num_cancel(&g.num);
    menu_close_to_play();
    achk(j1 == j0, "BACKSPACE while editing MAX PARTICLES does not skip the track", "%d -> %d", j0, j1);
    inj_stop();
    sm_shutdown();
    menu_close_to_play();
    g_paused = false;
}

/* ================================================================== */
/* main                                                                */
/* ================================================================== */
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    SetTraceLogLevel(LOG_NONE);
    char outpath[512];
    snprintf(outpath, sizeof(outpath), "turn55_audit_report.txt");
    a_out = fopen(outpath, "w");
    alog("MATTER turn-55 guide / preset / function audit probe\n");
    alog("compiled %s %s\n", __DATE__, __TIME__);

    matter_init(4242u);
    sec_params();

    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(1600, 900, "MATTER turn55 audit");
    bool win = IsWindowReady();
    if (win) {
        SetTargetFPS(0);
        ui_init();
        ui_scale_set_user(1.0f);
        ui_set_view(1600.0f, 900.0f);
        g_cam.vw = 1600.0f; g_cam.vh = 900.0f; g_cam.zoom = 1.0f;
        g_top_h = top_bar_height();
        g_bot_h = matter_bar_height();
        probe_panels_init();
        layout_ui(1600.0f, 900.0f);
        camera_fit();
        sec_themes_styles();
        sec_worlds();
        sec_brush();
        sec_keys();
        sec_mouse();
        sec_play_input();
        sec_guide();
        sec_music_keys();
    } else {
        alog("  FAIL  window could not be created - UI sections skipped\n");
        a_fail++;
    }

    alog("\nchecks: %d   failures: %d\n", a_checks, a_fail);
    alog("result: %s\n", a_fail ? "FAIL" : "PASS");
    matter_shutdown();
    if (win) { ui_shutdown(); CloseWindow(); }
    if (a_out) fclose(a_out);
    return a_fail ? 1 : 0;
}
