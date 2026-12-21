/* =====================================================================
   matter.c : MATTER engine - continuum particles
   ---------------------------------------------------------------------
   Standalone split from PRIMORDIA; the whole force model was rewritten.

   Physical model (per fixed 1/60 s step)
   --------------------------------------
   * integration      symplectic Euler, substepped against fast particles
                      so nothing tunnels through the 2-unit wall paint
   * mass             m = mass_scale * 0.55 * size^2 (size handed out at
                      spawn); contact + pressure use real masses, so all
                      pair impulses are momentum conserving by construction
   * contact          mass weighted position separation + restitution
                      impulse along the normal + Coulomb-ish friction
                      impulse clamped by mu * jn  (walls too)
   * charge           F = k q_i q_j / (d^2 + 0.8) with a smooth
                      (1 - d/rc)^2 cutoff at rc = 2.4 world units; like
                      charges repel, opposite attract; central -> momentum
                      is conserved
   * pressure         soft density repulsion just outside contact range
                      (force prop. to 1 - (d - contact)/range), giving a
                      fluid-like incompressible feel without O(n^2)
   * bonds            real spring constraints between neighbours, up to
                      4 per particle, formed on pour / when BONDS is
                      engaged.  No bond damping: a bonded cluster keeps
                      its drift, spin and jiggle.  Bonds snap when
                      stretched past 4x rest + 3.
   * temperature      a thermal *floor*: particles below the thermal
                      speed get random agitation kicks, and every
                      particle gets heading jitter.  Nothing is ever
                      damped toward zero, so nothing falls asleep; the
                      balance against inelastic collisions/wall bounce
                      keeps a resting cloud at the temperature speed.
   * gravity/global toggles: gravity, bonds, freeze, wrap, bounce.

   Neighbours come from a counting-sorted uniform grid rebuilt every
   step (no O(n^2)).  Rendering splats particles into a persistent
   additive ink canvas (free motion trails + bloom).
   ===================================================================== */
#include "matter.h"
#include "rlgl.h"
#if defined(__ANDROID__)
#include <android/log.h>           /* measured gesture / tool evidence     */
#endif
#if !defined(__EMSCRIPTEN__) && (defined(__x86_64__) || defined(__i386__) || \
                                   defined(_M_X64) || defined(_M_IX86))
#include <emmintrin.h>            /* _mm_pause(): worker pool spin only  */
#endif
#ifdef _WIN32
/* kernel threads only: excluding GDI/USER keeps raylib's Rectangle,
   CloseWindow and DrawTextEx names intact (see common.c) */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define NOGDI
#define NOUSER
#include <windows.h>
#endif

static Matter M;
static bool g_ready = false;
#if defined(__EMSCRIPTEN__)
/* adaptive quality state: the effective cap ceiling and the render level
   are owned here (the EMA decision lives in main.c). */
static int g_web_cap_ceiling = 0;
static int g_web_qlevel = 0;
#endif
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* cooperative world build (see matter_web_world_step) */
static bool g_web_world_pending = false;
static int  g_web_world_phase = 0;      /* 1 = relax pass, 2 = settle step */
static int  g_web_world_iter = 0;
#endif
/* active brush tool (bottom-bar chips on desktop/web, TOOL cycle on Android).
   CTRL / SHIFT still override it for one stroke on the keyboard builds. */
static int g_tool = MAT_TOOL_POUR;
/* what the ERASE brush removes (particles / walls / both) */
static int g_erase_target = MAT_ERASE_PARTICLES;
/* evidence counters (reset with the world) */
static long long g_wall_erase_cells = 0;
static long long g_wall_erase_particles = 0;
int matter_erase_target(void) { return g_erase_target; }
void matter_set_erase_target(int target) {
    int t = clampi(target, 0, MAT_ERASE_TARGET_COUNT - 1);
    if (t != g_erase_target) {
        g_erase_target = t;
#if defined(__ANDROID__)
        __android_log_print(ANDROID_LOG_INFO, "MATTER", "android erase target: %s",
                            matter_erase_target_name(t));
#endif
    }
}
void matter_erase_target_cycle(void) {
    matter_set_erase_target((g_erase_target + 1) % MAT_ERASE_TARGET_COUNT);
}
const char *matter_erase_target_name(int target) {
    static const char *N[MAT_ERASE_TARGET_COUNT] = { "PARTICLES", "WALLS", "BOTH" };
    return N[clampi(target, 0, MAT_ERASE_TARGET_COUNT - 1)];
}
long long matter_wall_erase_cells(void) { return g_wall_erase_cells; }
long long matter_wall_erase_particles(void) { return g_wall_erase_particles; }

/* Which tool one dab uses.  Desktop/web keep the original modifiers as a
   direct override (CTRL = wall, SHIFT = erase, CTRL wins); elsewhere the
   selected chip/cycle is the whole story. */
static inline int effective_tool(bool ctrl, bool shift) {
#if defined(__ANDROID__)
    (void)ctrl; (void)shift;
#else
    if (ctrl)  return MAT_TOOL_WALL;
    if (shift) return MAT_TOOL_ERASE;
#endif
    return clampi(g_tool, 0, MAT_TOOL_COUNT - 1);
}
static void bond_remove(int id);
#if MAT_ENABLE_THREADS
static void pool_stop(void);
static void pool_free(void);
#endif

#define GW MAT_GW
#define GH MAT_GH
#define NCELLS (GW * GH)
/* Neighbour window half-width, in cells.  The force ranges (SWEEP_RC 4 for
   swept contacts, BOND_RC 2.6 for welding) are wider than one 2-unit cell,
   and a particle can sit anywhere inside its own cell, so a +-1 window can
   miss a pair 2..4 units away across a cell edge.  +-2 covers SWEEP_RC from
   any position in the cell; every consumer filters by its own exact range. */
#ifndef GRID_SPAN
#define GRID_SPAN 2
#endif
#define WC (M.wall_w * M.wall_h)
#define DT (1.0f / 60.0f)
#define CHARGE_RC 2.4f
#define CHARGE_RC2 (CHARGE_RC * CHARGE_RC)
#define SWEEP_RC 4.0f
#define SWEEP_RC2 (SWEEP_RC * SWEEP_RC)
#define PRESSURE_RANGE 2.0f
#define BOND_RC 2.6f
#define VMAX 120.0f
#define GRAVITY_G 480.0f
#define CONTACT_STIFF 700.0f   /* soft-sphere contact acceleration (1/s^2) */
#define COH_RANGE 3.0f         /* liquid cohesion reach beyond contact      */
#define PAIR_DAMP 14.0f        /* central liquid viscosity (1/s): damps
                                  compression waves, preserves coherent drift/spin */
#define BOND_DAMP 6.0f         /* central bond viscosity (1/s) - conserves
                                  total momentum and angular momentum, only
                                  damps stretch/compression jiggle          */
#define PI2 6.2831853f

/* Experimental worker pool (block-parallel / exact round scheduler).
   Off for the shipped build: the measurements in verify_perf show the
   exact pass is slower on dense worlds and the block pass changes the
   physics, so the deterministic serial pass is the production path.
   Build with -DMAT_ENABLE_THREADS=1 to experiment. */
#ifndef MAT_ENABLE_THREADS
#define MAT_ENABLE_THREADS 0
#endif

#ifdef MAT_PROF
#include <time.h>
double g_prof[6];
double g_pairs_checked, g_pairs_full;
static double g_prof_t;
#define PROF_BEGIN() (g_prof_t = (double)clock())
#define PROF_END(i)  (g_prof[i] += ((double)clock() - g_prof_t) / (double)CLOCKS_PER_SEC)
#else
#define PROF_BEGIN() ((void)0)
#define PROF_END(i)  ((void)0)
#endif

/* Phase profiler used by --bench / --perf.  The interactive step only
   pays one well-predicted branch per phase; every timer call is gated
   by g_prof_on so a normal session never reads the clock. */
static bool         g_prof_on = false;
static MatPhaseProf g_prof;

void matter_prof_reset(void) {
    memset(&g_prof, 0, sizeof(g_prof));
}

void matter_prof_enable(bool on) {
    g_prof_on = on;
}

void matter_prof_get(MatPhaseProf *out) {
    if (out) *out = g_prof;
}

/* render profiler (--probe): off in normal play, one predicted branch */
static bool       g_dprof_on = false;
static MatDrawProf g_dprof;

void matter_draw_prof_reset(void) { memset(&g_dprof, 0, sizeof(g_dprof)); }
void matter_draw_prof_enable(bool on) { g_dprof_on = on; }
void matter_draw_prof_get(MatDrawProf *out) { if (out) *out = g_dprof; }

/* ------------------------------------------------------------------ */
/* performance settings: particle-cap ladder + accuracy mode          */
/* ------------------------------------------------------------------ */
/* The ladder is the quick-preset list in SETTINGS.  The numeric field
   can still enter any value in [MAT_CAP_MIN, MAT_MAXP]; the ladder only
   decides the recommendation rung and the preset cycle.               */
const int MAT_CAP_LADDER[MAT_CAP_LADDER_N] = {
    3000, 8000, 12000, 16000, 20000, 24000, 32000, 40000, 48000, 64000
};

/* hardware detection + boot calibration state */
static MatHwInfo g_hw;

static int cap_ladder_round(int n) {
    int best = MAT_CAP_LADDER[0];
    for (int i = 0; i < MAT_CAP_LADDER_N; i++)
        if (MAT_CAP_LADDER[i] <= n) best = MAT_CAP_LADDER[i];
    return best;
}

/* Density capacity of a world size.  The world presets sit at about
   0.020 particles per unit^2; MAT_MAX_DENSITY is ~2.4x that, so the
   world remains a legitimate bound rather than an arbitrary number. */
int matter_world_capacity(int w, int h) {
    if (w <= 0 || h <= 0) return MAT_CAP_MIN;
    int cap = (int)((float)w * (float)h * MAT_MAX_DENSITY + 0.5f);
    cap = (cap / 1000) * 1000;          /* keep the UI values round */
    if (cap > MAT_MAXP) cap = MAT_MAXP;
    if (cap < 1000) cap = 1000;
    return cap;
}

int matter_world_capacity_for_size(int size_idx) {
    static const int SZ[MAT_SIZE_COUNT][2] = {
        { 512, 288 }, { 1024, 576 }, { 1536, 864 }
    };
    size_idx = clampi(size_idx, 0, MAT_SIZE_COUNT - 1);
    return matter_world_capacity(SZ[size_idx][0], SZ[size_idx][1]);
}

static void hw_detect(void) {
    if (g_hw.logical_cores > 0) return;
#if defined(__EMSCRIPTEN__)
    /* Web build: deterministic stubs instead of Win32 queries.
       The browser cannot see the real core count/RAM from C, and there is
       no calibration loop (see matter_boot_calibrate), so these numbers
       only feed the informational report and the caps.  4 logical cores /
       2 GB keeps every derived cap well under the fixed web recommendation
       of MAT_WEB_RECOMMEND; the recommendation itself is pinned below. */
    g_hw.logical_cores = 4;
    g_hw.physical_cores = 4;
    g_hw.ram_mb = 2048;
#elif defined(__ANDROID__)
    /* Android: the NDK has no cheap physical-core / RAM query here and the
       boot calibration is skipped (it would freeze the first frame for
       260 steps on a phone), so report a conservative phone profile.  It
       only feeds the informational report: the recommendation is pinned
       to MAT_ANDROID_RECOMMEND below. */
    g_hw.logical_cores = 8;
    g_hw.physical_cores = 4;
    g_hw.ram_mb = 4096;
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    g_hw.logical_cores = (int)si.dwNumberOfProcessors;
    g_hw.physical_cores = 0;
    DWORD len = 0;
    if (!GetLogicalProcessorInformation(NULL, &len) && len > 0) {
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION buf =
            (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION)malloc(len);
        if (buf && GetLogicalProcessorInformation(buf, &len)) {
            DWORD n = len / sizeof(*buf);
            for (DWORD i = 0; i < n; i++)
                if (buf[i].Relationship == RelationProcessorCore) g_hw.physical_cores++;
        }
        free(buf);
    }
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        g_hw.ram_mb = ms.ullTotalPhys / (1024ULL * 1024ULL);
#else
    g_hw.logical_cores = 4;
    g_hw.physical_cores = 4;
    g_hw.ram_mb = 8192;
#endif
    if (g_hw.logical_cores < 1) g_hw.logical_cores = 1;
    if (g_hw.physical_cores < 1) g_hw.physical_cores = g_hw.logical_cores;

    /* Hardware ceilings on top of the calibration answer.  They are
       deliberately generous (the calibration is the real measurement):
       they only stop a fast CPU with a tiny cache/RAM from claiming the
       full ceiling, and they make the rule visibly respond to the
       machine.  The hard ceiling is 64 k now, so a many-core box is
       allowed to recommend past the old 20 k limit -- but only the
       measured calibration may actually do so (see the uncalibrated
       clamp in matter_recommend_particles). */
    g_hw.core_cap = g_hw.physical_cores >= 8 ? 48000 :
                    g_hw.physical_cores >= 6 ? 32000 :
                    g_hw.physical_cores >= 4 ? 20000 :
                    g_hw.physical_cores >= 2 ? 12000 : MAT_CAP_MIN;
    g_hw.ram_cap  = g_hw.ram_mb >= 32000 ? 48000 :
                    g_hw.ram_mb >= 16000 ? 32000 :
                    g_hw.ram_mb >= 8000  ? 20000 :
                    g_hw.ram_mb >= 4000  ? 8000 : MAT_CAP_MIN;
#if defined(__EMSCRIPTEN__)
    /* A browser cannot measure the machine and the web build never runs
       the calibration block below, so the recommendation is a fixed,
       measured-on-this-port number instead of a hardware estimate.  It
       also keeps the core/RAM caps from under-reporting (the 2 GB stub
       would otherwise clamp the answer to MAT_CAP_MIN). */
    g_hw.core_cap    = MAT_WEB_RECOMMEND;
    g_hw.ram_cap     = MAT_WEB_RECOMMEND;
    g_hw.recommended = MAT_WEB_RECOMMEND;
#elif defined(__ANDROID__)
    /* same reasoning as web: no blocking calibration on a phone, a fixed
       8 000 recommendation that matches the default cap (so the SETTINGS
       row is green and PLAY never warns on a first run) */
    g_hw.core_cap    = MAT_ANDROID_RECOMMEND;
    g_hw.ram_cap     = MAT_ANDROID_RECOMMEND;
    g_hw.recommended = MAT_ANDROID_RECOMMEND;
#endif
}

int matter_recommend_particles(void) {
    hw_detect();
    if (g_hw.recommended > 0) return g_hw.recommended;
    int hw_only = g_hw.core_cap < g_hw.ram_cap ? g_hw.core_cap : g_hw.ram_cap;
    /* without the boot measurement the hardware-only answer is a safe
       default, not a promise: never recommend above the old 20 k ceiling
       before the machine has actually been timed */
    if (hw_only > MAT_CAP_DEFAULT) hw_only = MAT_CAP_DEFAULT;
    if (hw_only > MAT_MAXP) hw_only = MAT_MAXP;
    if (hw_only < MAT_CAP_MIN) hw_only = MAT_CAP_MIN;
    return cap_ladder_round(hw_only);
}

void matter_boot_calibrate(void) {
    if (!g_ready) return;
    hw_detect();
    g_hw.budget_ms = 14.0;            /* 16.67 frame - ~2.2 draw - ~0.5 slack */
    g_hw.compaction_margin = 1.40;    /* see below */
    g_hw.calib_count = M.count;
    g_hw.calib_steps = 30;
    g_hw.calib_ms = 0.0;
    g_hw.ms_per_1k = 0.0;
    g_hw.raw_recommend = 0;
#if defined(__EMSCRIPTEN__)
    /* Web build: no boot timing loop.  Native costs 170 warm + 3x30 timed
       steps (260 full steps) of blocking work before the first frame;
       through ASYNCIFY that would freeze the page for seconds and the
       result would time a browser/SwiftShader combination rather than the
       machine, so the recommendation is the fixed MAT_WEB_RECOMMEND and
       "calibrated" stays false (the report says so).  The title world is
       already spawned, so nothing has to be restored. */
    g_hw.calib_steps = 0;
    g_hw.raw_recommend = MAT_WEB_RECOMMEND;
    g_hw.recommended = MAT_WEB_RECOMMEND;
    g_hw.calibrated = false;
    return;
#elif defined(__ANDROID__)
    /* Android: the 260 blocking steps would freeze the first frame (and
       on a phone they would time a thermal/throttled moment, not the
       capability).  The Android build therefore boots with the fixed
       8 000 recommendation and "calibrated" false, exactly like web. */
    g_hw.calib_steps = 0;
    g_hw.raw_recommend = MAT_ANDROID_RECOMMEND;
    g_hw.recommended = MAT_ANDROID_RECOMMEND;
    g_hw.calibrated = false;
    return;
#else
    if (M.count >= 500) {
        /* Calibrate the EXACT pass even if FAST is configured: the
           recommendation is the safe cap for the default accuracy, and
           FAST users can always pick a higher rung manually. */
        int saved_accuracy = M.accuracy;
        if (saved_accuracy != MAT_ACC_EXACT) matter_set_accuracy(MAT_ACC_EXACT);
        /* Warm the droplet into the compacted state the owner actually
           plays; a fresh CLOT step is much cheaper than the settled one.
           The timed block measures the warm state, then a measured 1.40
           margin covers the further compaction over the next few
           thousand steps (development box, 12k: 7.0 ms at 300 steps,
           9.0 at 1000, 9.8 at 3000 -> settled/fresh ~= 1.40). */
        int warm = 170;
        for (int i = 0; i < warm; i++) matter_step();
        /* Best of three short blocks: the Ultra 7 in the development box
           turbos and throttles by ~20% between blocks, and a single block
           under a background load would under-recommend badly.  Taking the
           best block reports the machine's capability, not the moment's
           thermal state. */
        double best = 1e30;
        int steps = g_hw.calib_steps;
        for (int b = 0; b < 3; b++) {
            double t0 = perf_now_ms();
            for (int i = 0; i < steps; i++) matter_step();
            double ms = (perf_now_ms() - t0) / (double)steps;
            if (ms < best) best = ms;
        }
        g_hw.calib_ms = best;
        g_hw.ms_per_1k = g_hw.calib_ms * 1000.0 / (double)g_hw.calib_count;
        g_hw.ms_per_1k *= g_hw.compaction_margin;
        g_hw.raw_recommend = (int)(g_hw.budget_ms / g_hw.ms_per_1k * 1000.0 + 0.5);
        int capped = g_hw.raw_recommend;
        if (capped > g_hw.core_cap) capped = g_hw.core_cap;
        if (capped > g_hw.ram_cap) capped = g_hw.ram_cap;
        if (capped > MAT_MAXP) capped = MAT_MAXP;
        if (capped < MAT_CAP_MIN) capped = MAT_CAP_MIN;
        g_hw.recommended = cap_ladder_round(capped);
        g_hw.calibrated = true;
        /* calibration must not change the world the owner is about to see */
        matter_reset(M.seed);
        if (saved_accuracy != MAT_ACC_EXACT) matter_set_accuracy(saved_accuracy);
    } else {
        matter_recommend_particles();
        g_hw.recommended = matter_recommend_particles();
        g_hw.calibrated = false;
    }
#endif  /* !__EMSCRIPTEN__ */
}

const MatHwInfo *matter_hw_info(void) {
    hw_detect();
    return &g_hw;
}

void matter_hw_report(FILE *out) {
    if (!out) return;
    hw_detect();
    fprintf(out, "MATTER hardware detection + boot calibration\n");
    fprintf(out, "  CPU cores (physical/logical)  %d / %d\n",
            g_hw.physical_cores, g_hw.logical_cores);
    fprintf(out, "  installed RAM                 %llu MB\n", g_hw.ram_mb);
#if defined(__EMSCRIPTEN__)
    fprintf(out, "  platform                      browser / WebAssembly (deterministic stubs)\n");
    fprintf(out, "  calibration                   skipped on web "
                 "(no real core/RAM visibility, no blocking boot loop)\n");
    fprintf(out, "  RECOMMENDED                   %d particles (fixed web recommendation)\n",
            MAT_WEB_RECOMMEND);
#endif
    if (g_hw.calibrated) {
        fprintf(out, "  calibration world             %d particles, 170 warm + 3x%d timed steps\n",
                g_hw.calib_count, g_hw.calib_steps);
        fprintf(out, "  measured step                 %.3f ms  (best block; %.4f ms per 1000)\n",
                g_hw.calib_ms, g_hw.calib_ms * 1000.0 / (double)g_hw.calib_count);
        fprintf(out, "  compaction margin             x%.2f  (settled CLOT estimate %.4f ms/1k)\n",
                g_hw.compaction_margin, g_hw.ms_per_1k);
        fprintf(out, "  physics budget                %.2f ms of a 60 fps frame "
                     "(render + slack excluded)\n", g_hw.budget_ms);
        fprintf(out, "  raw recommendation            %d particles (calibration only)\n",
                g_hw.raw_recommend);
        fprintf(out, "  hardware caps                 cores %d, RAM %d\n",
                g_hw.core_cap, g_hw.ram_cap);
        fprintf(out, "  RECOMMENDED                   %d particles (cap ladder)\n",
                g_hw.recommended);
    } else {
        fprintf(out, "  calibration                   not run (hardware-only estimate)\n");
        fprintf(out, "  hardware caps                 cores %d, RAM %d\n",
                g_hw.core_cap, g_hw.ram_cap);
        fprintf(out, "  RECOMMENDED                   %d particles (hardware only)\n",
                matter_recommend_particles());
    }
    fflush(out);
}

int matter_max_particles(void) { return M.cap; }
int matter_configured_particles(void) { return M.cap_want; }

int matter_cap_warning_level(void) {
    int rec = matter_recommend_particles();
    int want = M.cap_want;
    if (rec <= 0 || want <= 0) return 0;
    /* level 2 = "far above" (1.5x): the boot warning.
       level 1 = above the measured safe recommendation (1.25x).        */
    if ((long long)want * 2 > (long long)rec * 3) return 2;
    if ((long long)want * 4 > (long long)rec * 5) return 1;
    return 0;
}

/* Move the live (effective) cap to the configured value, limited by the
   current world's density capacity.  Lowering it drops bonds that point
   at the removed tail and clamps the live count (the next spawn can
   reuse the slots). */
static void apply_cap_effective(void) {
    int cap = clampi(M.cap_want, 256, MAT_MAXP);
#if defined(__EMSCRIPTEN__)
    /* adaptive quality may impose a lower ceiling for this machine; the
       owner's configured value is never overwritten (the HUD shows the
       effective cap and SETTINGS keeps the chosen one). */
    if (g_web_cap_ceiling > 0 && cap > g_web_cap_ceiling) cap = g_web_cap_ceiling;
#endif
    int wcap = matter_world_capacity(M.w, M.h);
    if (cap > wcap) cap = wcap;
    if (cap < 256) cap = 256;
    if (cap == M.cap) return;
    int old = M.cap;
    M.cap = cap;
    if (M.count > M.cap) {
        for (int id = M.nbond - 1; id >= 0; id--) {
            if (M.bond[id].a >= M.cap || M.bond[id].b >= M.cap) bond_remove(id);
        }
        for (int i = M.cap; i < old && i < MAT_MAXP; i++) M.bdeg[i] = 0;
        M.count = M.cap;
    }
}

void matter_set_max_particles(int n) {
    if (!g_ready) return;
    M.cap_want = clampi(n, MAT_CAP_MIN, MAT_MAXP);
    apply_cap_effective();
}

int matter_accuracy(void) { return M.accuracy ? MAT_ACC_FAST : MAT_ACC_EXACT; }
int matter_accuracy_threads(void) { return M.accuracy ? matter_threads() : 1; }

const char *matter_accuracy_name(int mode) {
    return mode == MAT_ACC_FAST ? "FAST" : "EXACT";
}

void matter_set_accuracy(int mode) {
    if (!g_ready) return;
    M.accuracy = mode == MAT_ACC_FAST ? MAT_ACC_FAST : MAT_ACC_EXACT;
#if MAT_ENABLE_THREADS
    if (M.accuracy == MAT_ACC_FAST) {
        hw_detect();
        /* leave the main/render thread and one OS thread free; 8 workers
           was the measured sweet spot on the 12-core development box and
           12 threads oversubscribes (see verify_perf REPORT.md). */
        int n = g_hw.logical_cores - 2;
        if (n > 8) n = 8;
        if (n < 2) n = 2;
        matter_set_threads(n);
        if (matter_threads() < 2) matter_set_threads(1);
    } else {
        matter_set_threads(1);
    }
#else
    (void)mode;
    matter_set_threads(1);
#endif
}

Matter *matter_state(void) { return &M; }

/* ------------------------------------------------------------------ */
/* small helpers                                                      */
/* ------------------------------------------------------------------ */
static inline int cell_of(float x, float y) {
    int cx = (int)(x * (1.0f / MAT_CELL));
    int cy = (int)(y * (1.0f / MAT_CELL));
    return clampi(cy, 0, GH - 1) * GW + clampi(cx, 0, GW - 1);
}

static inline bool wall_at(float x, float y) {
    if (x < 0.0f || y < 0.0f || x >= (float)M.w || y >= (float)M.h) return false;
    int cx = (int)(x * 0.5f), cy = (int)(y * 0.5f);
    cx = clampi(cx, 0, M.wall_w - 1);
    cy = clampi(cy, 0, M.wall_h - 1);
    return M.wall[cy * M.wall_w + cx] != 0;
}

bool matter_wall_at(float x, float y) { return wall_at(x, y); }

/* wall-spawn rejects since the last world reset (see spawn_particle) */
static long long g_spawn_rejects = 0;
long long matter_spawn_rejects(void) { return g_spawn_rejects; }

/* The ink canvas is allocated at the current world resolution, not at the
   largest possible world: the per-frame fade and the texture upload then
   scale with the live world (a 1024x576 world uploads 2.4 MB instead of
   the old fixed 5.3 MB).  A size change reallocates and clears it. */
static size_t canvas_bytes(void) { return (size_t)M.w * (size_t)M.h * 4; }

static void canvas_ensure(void) {
    if (M.canvas && M.canvas_w == M.w && M.canvas_h == M.h) return;
    free(M.canvas);
    M.canvas = (uint8_t *)calloc(canvas_bytes(), 1);
    M.canvas_w = M.w;
    M.canvas_h = M.h;
    if (M.tex.id) {
        UnloadTexture(M.tex);
        memset(&M.tex, 0, sizeof(M.tex));
        M.tex_filter = -1;
    }
}

static void canvas_clear(void) {
    if (!M.canvas) return;
    canvas_ensure();
    if (M.canvas) memset(M.canvas, 0, canvas_bytes());
}

static void rand_dir(float *x, float *y) {
    float a = rng_range(&M.rng, 0.0f, PI2);
    *x = cosf(a); *y = sinf(a);
}

static void speed_clamp(MatP *p) {
    float sp2 = p->vx * p->vx + p->vy * p->vy;
    if (sp2 > VMAX * VMAX) {
        float s = VMAX / sqrtf(sp2);
        p->vx *= s; p->vy *= s;
    }
}

static bool finite_particle(const MatP *p) {
    return isfinite(p->x) && isfinite(p->y) && isfinite(p->vx) &&
           isfinite(p->vy) && isfinite(p->mass) && p->mass > 0.0f;
}

/* order parameters describe the current ensemble: whenever the world is
   replaced (reset, clear, load) the old sample's phase must not survive
   until the next 0.25 s stats tick. */
static void stats_clear(void) {
    M.avg_speed = 0.0f;
    M.avg_bond_strain = 0.0f;
    M.crystallinity = 0.0f;
    M.mean_coord = 0.0f;
    M.phase = 0;
}

static float restitution_e(void) { return (float)M.restitution / 100.0f; }
static float friction_mu(void)   { return (float)M.friction / 100.0f; }
static float charge_k(void)      { return 1.30f * (float)M.charge_str; }
static float pressure_k(void)    { return 1.80f * (float)M.pressure; }
static float cohesion_k(void)    { return 2.60f * (float)M.cohesion; }
static float bond_k(void)        { return 60.0f + 3.40f * (float)M.bond_stiff; }
static float thermal_speed(void) { return 0.20f * (float)M.heat; }

/* ------------------------------------------------------------------ */
/* particles + bonds                                                  */
/* ------------------------------------------------------------------ */
static void bond_reset(void) {
    memset(M.bdeg, 0, (size_t)M.cap);
    M.nbond = 0;
}

static int bond_add(int a, int b, float rest) {
    if (a < 0 || b < 0 || a >= M.count || b >= M.count || a == b) return -1;
    if (M.nbond >= M.bond_cap) return -1;
    if (M.bdeg[a] >= MAT_MAXDEG || M.bdeg[b] >= MAT_MAXDEG) return -1;
    int id = M.nbond++;
    MatBond *bd = &M.bond[id];
    bd->a = a; bd->b = b; bd->rest = rest; bd->pad = 0;
    bd->pa = M.bdeg[a];
    bd->pb = M.bdeg[b];
    M.blist[a * MAT_MAXDEG + bd->pa] = id;
    M.blist[b * MAT_MAXDEG + bd->pb] = id;
    M.bdeg[a]++;
    M.bdeg[b]++;
    return id;
}

static void bond_remove(int id) {
    if (id < 0 || id >= M.nbond) return;
    MatBond *bd = &M.bond[id];
    int a = bd->a, b = bd->b;
    int pa = bd->pa, la = --M.bdeg[a];
    if (pa != la) {
        int mv = M.blist[a * MAT_MAXDEG + la];
        M.blist[a * MAT_MAXDEG + pa] = mv;
        MatBond *m = &M.bond[mv];
        if (m->a == a) m->pa = (uint8_t)pa; else m->pb = (uint8_t)pa;
    }
    int pb = bd->pb, lb = --M.bdeg[b];
    if (pb != lb) {
        int mv = M.blist[b * MAT_MAXDEG + lb];
        M.blist[b * MAT_MAXDEG + pb] = mv;
        MatBond *m = &M.bond[mv];
        if (m->a == b) m->pa = (uint8_t)pb; else m->pb = (uint8_t)pb;
    }
    int last = --M.nbond;
    if (id != last) {
        M.bond[id] = M.bond[last];
        MatBond *m = &M.bond[id];
        M.blist[m->a * MAT_MAXDEG + m->pa] = id;
        M.blist[m->b * MAT_MAXDEG + m->pb] = id;
    }
}

static bool bond_exists(int a, int b) {
    int deg = M.bdeg[a];
    for (int k = 0; k < deg; k++) {
        int id = M.blist[a * MAT_MAXDEG + k];
        if (M.bond[id].a == b || M.bond[id].b == b) return true;
    }
    return false;
}

static void particle_remove(int i) {
    if (i < 0 || i >= M.count) return;
    while (M.bdeg[i] > 0) {
        bond_remove(M.blist[i * MAT_MAXDEG + (int)M.bdeg[i] - 1]);
    }
    int last = M.count - 1;
    if (i != last) {
        M.p[i] = M.p[last];
        int deg = M.bdeg[last];
        for (int k = 0; k < deg; k++) {
            int id = M.blist[last * MAT_MAXDEG + k];
            MatBond *bd = &M.bond[id];
            if (bd->a == last) bd->a = i; else bd->b = i;
            M.blist[i * MAT_MAXDEG + k] = id;
        }
        M.bdeg[i] = (uint8_t)deg;
        M.bdeg[last] = 0;
    } else {
        M.bdeg[i] = 0;
    }
    M.count--;
}

/* ------------------------------------------------------------------ */
/* neighbour grid (counting sort, rebuilt every step)                 */
/* ------------------------------------------------------------------ */
static void build_grid(void) {
    memset(M.g_off, 0, ((size_t)NCELLS + 1) * sizeof(int));
    for (int i = 0; i < M.count; i++) M.g_off[cell_of(M.p[i].x, M.p[i].y) + 1]++;
    for (int c = 0; c < NCELLS; c++) M.g_off[c + 1] += M.g_off[c];
    memcpy(M.g_cur, M.g_off, (size_t)NCELLS * sizeof(int));
    for (int i = 0; i < M.count; i++) {
        int c = cell_of(M.p[i].x, M.p[i].y);
        M.g_items[M.g_cur[c]++] = i;
    }
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                          */
/* ------------------------------------------------------------------ */
static void params_defaults(void);

/* Allocate the fixed engine state once.  Split out of matter_init() so the
   web and Android builds can allocate + spawn without also running the
   blocking 26-step settle (see matter_init_deferred). */
static void matter_alloc(void) {
    memset(&M, 0, sizeof(M));
    M.brush = 8;                       /* default brush radius (world units) */
    /* arrays are sized for the hard ceiling; the live cap starts at
       the old, comfortably playable 20 k and is raised by the user.
       The web build opens at MAT_WEB_DEFAULT_CAP, Android at
       MAT_ANDROID_DEFAULT_CAP (the same 8 k rung -- see matter.h). */
#if defined(__EMSCRIPTEN__)
    M.cap_want = MAT_WEB_DEFAULT_CAP;
    M.cap = MAT_WEB_DEFAULT_CAP;
#elif defined(__ANDROID__)
    M.cap_want = MAT_ANDROID_DEFAULT_CAP;
    M.cap = MAT_ANDROID_DEFAULT_CAP;
#else
    M.cap_want = MAT_CAP_DEFAULT;
    M.cap = MAT_CAP_DEFAULT;
#endif
    M.w = MAT_W_DEFAULT; M.h = MAT_H_DEFAULT;
    M.wall_w = MAT_WALL_W; M.wall_h = MAT_WALL_H;
    M.p = (MatP *)calloc((size_t)MAT_MAXP, sizeof(MatP));
    M.px = (float *)calloc((size_t)MAT_MAXP, sizeof(float));
    M.py = (float *)calloc((size_t)MAT_MAXP, sizeof(float));
    M.g_off = (int *)calloc((size_t)NCELLS + 1, sizeof(int));
    M.g_cur = (int *)calloc((size_t)NCELLS, sizeof(int));
    M.g_items = (int *)calloc((size_t)MAT_MAXP, sizeof(int));
    M.bond_cap = MAT_MAXBOND;
    M.bond = (MatBond *)calloc((size_t)M.bond_cap, sizeof(MatBond));
    M.blist = (int *)calloc((size_t)MAT_MAXP * MAT_MAXDEG, sizeof(int));
    M.bdeg = (uint8_t *)calloc((size_t)MAT_MAXP, sizeof(uint8_t));
    M.wall = (uint8_t *)calloc((size_t)WC, 1);
    M.wall_canvas = (uint8_t *)calloc((size_t)WC * 4, 1);
    M.tex_filter = -1;
    params_defaults();
#if defined(__EMSCRIPTEN__)
    M.cap = clampi(MAT_WEB_DEFAULT_CAP, 256, matter_world_capacity(M.w, M.h));
#elif defined(__ANDROID__)
    M.cap = clampi(MAT_ANDROID_DEFAULT_CAP, 256, matter_world_capacity(M.w, M.h));
#else
    M.cap = clampi(MAT_CAP_DEFAULT, 256, matter_world_capacity(M.w, M.h));
#endif
    g_ready = true;
}

void matter_init(uint32_t seed) {
    if (!g_ready) matter_alloc();
#if MAT_ENABLE_THREADS
    matter_set_threads(0);
#endif
    matter_reset(seed);
}

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* Web/Android boot: allocate + spawn immediately (cheap), then let the
   loading frames relax/settle the world in bounded slices.  matter_init()
   would block first paint for the whole 26-step settle on a slow CPU. */
void matter_init_deferred(uint32_t seed) {
    if (!g_ready) matter_alloc();
#if MAT_ENABLE_THREADS
    matter_set_threads(0);
#endif
    matter_reset(seed);        /* queues the cooperative build */
}
#endif

void matter_shutdown(void) {
    if (!g_ready) return;
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    g_web_world_pending = false;
    g_web_world_phase = 0;
    g_web_world_iter = 0;
#endif
#if MAT_ENABLE_THREADS
    pool_stop();
    pool_free();
#endif
    if (M.tex.id) UnloadTexture(M.tex);
    if (M.wall_tex.id) UnloadTexture(M.wall_tex);
    free(M.p); free(M.px); free(M.py);
    free(M.g_off); free(M.g_cur); free(M.g_items);
    free(M.bond); free(M.blist); free(M.bdeg);
    free(M.wall); free(M.canvas); free(M.wall_canvas);
    M.canvas = NULL;
    g_ready = false;
}

#if defined(__EMSCRIPTEN__)
/* ------------------------------------------------------------------ */
/* web quality levels                                                  */
/* ------------------------------------------------------------------ */
/* Four fixed rungs (see Tools/wasm/QUALITY_SPEC.md).  main.c owns the
   AUTO decision and the setting; matter.c owns only what the levers do
   to the renderer, in the spec's order of preference:
     * bloom / glow halo            - first thing to drop (MEDIUM and below)
     * the ink canvas + its 2.4 MB  - the batched quad LOD replaces it
       per-frame texture upload       (LOW and below)
     * an effective particle-cap    - LOW 4 000 / MINIMUM 3 000, never
       ceiling                        written into the configured value
   The simulation rules never change - only how much matter is in the
   world and how it is drawn.  The owner's configured cap is kept.      */
#define MAT_WEB_Q_MAX 3
void matter_web_set_quality(int level) {
    int prev = g_web_qlevel;
    g_web_qlevel = clampi(level, 0, MAT_WEB_Q_MAX);
    /* entering or leaving the batched-quad rung clears the ink canvas: the
       persistent accumulators from the other path would flash old matter */
    if (M.canvas && (prev < 2) != (g_web_qlevel < 2))
        memset(M.canvas, 0, canvas_bytes());
}
int matter_web_quality(void) { return g_web_qlevel; }
int matter_web_trails_on(void) { return g_web_qlevel < 2; }
int matter_web_bloom_on(void) { return g_web_qlevel < 1; }

void matter_web_set_cap_ceiling(int n) {
    g_web_cap_ceiling = n > 0 ? n : 0;
    if (g_ready) apply_cap_effective();
}
int matter_web_cap_ceiling(void) { return g_web_cap_ceiling; }
#endif

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* Design-pixel sizes (ui scale 1) of the three default panels, for the
   UI-scale fit in main.c (web) / the phone legibility rule (Android).
   Every measure function scales linearly with ui_s(), so dividing by the
   current s recovers the design size. */
void matter_web_panel_design(float *dw, float *dh, float *pw, float *ph,
                             float *ww, float *wh) {
    float s = ui_s();
    if (!(s > 0.01f)) s = 1.0f;
    float w = 0.0f, h = 0.0f;
    matter_measure_panel(&w, &h);
    if (dw) *dw = w / s;
    if (dh) *dh = h / s;
    matter_measure_window(0, &w, &h);
    if (pw) *pw = w / s;
    if (ph) *ph = h / s;
    matter_measure_window(1, &w, &h);
    if (ww) *ww = w / s;
    if (wh) *wh = h / s;
}
#endif

static void params_defaults(void) {
    M.mass_scale = 100;
    M.charge_str = 85;
    M.bond_stiff = 100;
    M.pressure   = 70;
    M.cohesion   = 80;
    M.restitution = 68;
    M.friction    = 32;
    M.heat        = 28;
    M.emit_speed  = 26;
    M.pglow       = 26;      /* soft glow, not a washout */
    M.timescale   = 100;
    M.sel         = MATP_MASS;
    M.mass_scale_cur = M.mass_scale;
    M.brush_charge = 0;
    M.emit_mode    = MAT_EMIT_CLOUD;
    M.world_preset = MAT_WORLD_CLOT;
    M.size_preset  = MAT_SIZE_MEDIUM;
    M.style        = MAT_STYLE_DOTS;
    M.psize        = 1;
    M.gravity = false;
    M.bonds   = false;
    M.freeze  = false;
    M.wrap    = false;
    M.bounce  = true;
    M.fit_requested = false;
#if defined(__EMSCRIPTEN__)
    /* web default: FAST.  With MAT_ENABLE_THREADS undefined there is no
       parallel pass to switch to, so on web this only selects the batched
       LOD renderer above 16 k; the physics is the same serial pass.  The
       label matches the recommendation the UI shows (see REPORT.md). */
    M.accuracy = MAT_WEB_DEFAULT_ACC;
#elif defined(__ANDROID__)
    /* Android default: FAST for the same reason (mobile GPU/CPU budget);
       the user can switch to EXACT in SETTINGS and the physics rules are
       identical either way in this serial build. */
    M.accuracy = MAT_ANDROID_DEFAULT_ACC;
#else
    M.accuracy = MAT_ACC_EXACT;
#endif
    M.render_lod = 0;
}

static int target_count(void) {
    float f = ((float)M.w * (float)M.h) / (1024.0f * 576.0f);
    int target = (int)(12000.0f * f + 0.5f);
    /* LARGE is the world the owner uses to push the cap: its nominal
       density (27 k) is below the ceiling, so fill to the configured cap
       instead of silently spawning less.  SMALL/MEDIUM keep their
       preset counts; the cap only clamps them down. */
    if (M.size_preset == MAT_SIZE_LARGE && M.cap > target) target = M.cap;
#if defined(__ANDROID__)
    /* Android boots at the 8 000 web-style cap, which is BELOW the MEDIUM
       preset count (12 000): the clamp would fill the world to the cap and
       leave the brush nowhere to put matter - the lab's core gesture (drag
       to pour) would silently do nothing.  Keep a quarter of the cap free
       on touch devices so there is always room to pour (desktop/web
       unchanged). */
    {
        int pour_margin = M.cap - M.cap / 4;
        if (pour_margin < 512) pour_margin = M.cap;
        if (target > pour_margin) target = pour_margin;
    }
#endif
    int lo = 1200;
    if (lo > M.cap) lo = M.cap;
    return clampi(target, lo, M.cap);
}

/* Spawn one particle.  A spawn whose CELL is inside a painted wall is
   rejected before any state is touched: pouring, emitting or a test hook
   must never create matter trapped inside a wall.  The caller decides how
   to handle the reject (the brush retries nearby, the tests count it). */
static bool spawn_particle(float x, float y, float vx, float vy, float charge) {
    if (M.count >= M.cap) return false;
    float cx = clampf(x, 1.0f, (float)M.w - 2.0f);
    float cy = clampf(y, 1.0f, (float)M.h - 2.0f);
    if (wall_at(cx, cy)) { g_spawn_rejects++; return false; }
    int i = M.count++;
    MatP *p = &M.p[i];
    float sz = rng_range(&M.rng, 0.82f, 1.26f);
    p->x = cx;
    p->y = cy;
    p->vx = vx; p->vy = vy;
    p->mass = ((float)M.mass_scale / 100.0f) * 0.55f * sz * sz;
    if (p->mass < 0.02f) p->mass = 0.02f;
    p->inv_mass = 1.0f / p->mass;
    p->rad = 0.42f * sz;
    p->charge = clampf(charge, -1.0f, 1.0f);
    speed_clamp(p);
    M.px[i] = p->x; M.py[i] = p->y;
    M.bdeg[i] = 0;
    return true;
}

void matter_clear_particles(void) {
    M.count = 0;
    bond_reset();
    canvas_clear();
    trace_clear(&M.speed_trace);
    stats_clear();
}

/* ------------------------------------------------------------------ */
/* world construction                                                  */
/* ------------------------------------------------------------------ */
/* The native reset is unchanged in behaviour: spawn positions, eight
   overlap-relaxation passes, eighteen damped settle steps, then give the
   world its launch velocity.  The sequence is split into single-iteration
   helpers so the web build can run the very same operations across loading
   frames - and so a PLAY/RESET after boot never freezes the page.        */
static bool world_begin(uint32_t seed) {
    M.seed = seed ? seed : (uint32_t)time(NULL);
    rng_seed(&M.rng, (uint64_t)M.seed * 2246822519u + 7u);
    M.count = 0;
    bond_reset();
    memset(M.wall, 0, (size_t)WC);
    M.wall_dirty = true;
    g_spawn_rejects = 0;
    g_wall_erase_cells = 0;
    g_wall_erase_particles = 0;
    canvas_clear();
    trace_clear(&M.speed_trace);
    stats_clear();
    M.mass_scale_cur = M.mass_scale;

    int base = target_count();
    float cx = (float)M.w * 0.5f, cy = (float)M.h * 0.5f;
    int preset = M.world_preset;

    if (preset == MAT_WORLD_EMPTY) return false;

    /* phase 1: positions only (velocities set after relaxation) */
    if (preset == MAT_WORLD_RAIN) {
        int n = base * 3 / 4;
        for (int i = 0; i < n; i++) {
            float x = rng_range(&M.rng, 2.0f, (float)M.w - 2.0f);
            float y = rng_range(&M.rng, 2.0f, (float)M.h * 0.35f);
            spawn_particle(x, y, 0.0f, 0.0f, (rng_u32(&M.rng) & 1) ? 1.0f : -1.0f);
        }
    } else if (preset == MAT_WORLD_RING) {
        int n = base * 2 / 3;
        float rad = fminf((float)M.w, (float)M.h) * 0.34f;
        for (int i = 0; i < n; i++) {
            float a = rng_range(&M.rng, 0.0f, PI2);
            float rr = rad + rng_range(&M.rng, -2.5f, 2.5f);
            spawn_particle(cx + cosf(a) * rr, cy + sinf(a) * rr, 0.0f, 0.0f,
                           (rng_u32(&M.rng) & 1) ? 1.0f : -1.0f);
        }
    } else {
        /* CLOT - a soft droplet in the middle of the world */
        float rad = sqrtf((float)base / (0.55f * 3.14159265f));
        for (int i = 0; i < base; i++) {
            float a = rng_range(&M.rng, 0.0f, PI2);
            float r = sqrtf(rng_f(&M.rng)) * rad;
            spawn_particle(cx + cosf(a) * r, cy + sinf(a) * r * 0.74f, 0.0f, 0.0f,
                           (rng_u32(&M.rng) & 1) ? 1.0f : -1.0f);
        }
    }
    return true;
}

/* one of the eight overlap-relaxation passes (was relax_packing(8)) */
static void relax_one(void) {
    if (M.count < 2) return;
    build_grid();
    for (int i = 0; i < M.count; i++) {
        MatP *a = &M.p[i];
        int ci = cell_of(a->x, a->y);
        int acx = ci % GW, acy = ci / GW;
        int x0 = acx > 0 ? acx - 1 : 0, x1 = acx < GW - 1 ? acx + 1 : GW - 1;
        int y0 = acy > 0 ? acy - 1 : 0, y1 = acy < GH - 1 ? acy + 1 : GH - 1;
        for (int yy = y0; yy <= y1; yy++) {
            for (int xx = x0; xx <= x1; xx++) {
                int cell = yy * GW + xx;
                for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                    int j = M.g_items[k];
                    if (j <= i) continue;
                    MatP *b = &M.p[j];
                    float dx = b->x - a->x, dy = b->y - a->y;
                    float d2 = dx * dx + dy * dy;
                    float rsum = a->rad + b->rad;
                    if (d2 >= rsum * rsum || d2 < 1e-8f) continue;
                    float d = sqrtf(d2);
                    float nx = dx / d, ny = dy / d;
                    float wsum = a->inv_mass + b->inv_mass;
                    float frac = 0.85f * (rsum - d) / wsum;
                    a->x -= nx * frac * a->inv_mass;
                    a->y -= ny * frac * a->inv_mass;
                    b->x += nx * frac * b->inv_mass;
                    b->y += ny * frac * b->inv_mass;
                }
            }
        }
    }
    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        p->x = clampf(p->x, p->rad + 0.5f, (float)M.w - p->rad - 0.5f);
        p->y = clampf(p->y, p->rad + 0.5f, (float)M.h - p->rad - 0.5f);
    }
}

/* the settle pass keeps its temporary physics flags across frames */
typedef struct {
    int heat, rest;
    bool gravity, freeze, wrap, bonds;
} SettleState;
static SettleState g_settle;

static void settle_begin(void) {
    if (M.count < 2) return;
    g_settle.heat = M.heat;
    g_settle.gravity = M.gravity;
    g_settle.freeze = M.freeze;
    g_settle.wrap = M.wrap;
    g_settle.bonds = M.bonds;
    g_settle.rest = M.restitution;
    M.heat = 0;
    M.gravity = false;
    M.freeze = false;
    M.wrap = false;
    M.bonds = false;
    M.restitution = 15;
}

/* one of the eighteen quasi-static settle steps */
static void settle_one(void) {
    if (M.count < 2) return;
    for (int i = 0; i < M.count; i++) {
        M.p[i].vx *= 0.45f;
        M.p[i].vy *= 0.45f;
    }
    matter_step();
}

static void settle_end(void) {
    if (M.count < 2) return;
    for (int i = 0; i < M.count; i++) {
        M.p[i].vx = 0.0f;
        M.p[i].vy = 0.0f;
        M.px[i] = M.p[i].x;
        M.py[i] = M.p[i].y;
    }
    M.heat = g_settle.heat;
    M.gravity = g_settle.gravity;
    M.freeze = g_settle.freeze;
    M.wrap = g_settle.wrap;
    M.bonds = g_settle.bonds;
    M.restitution = g_settle.rest;
}

/* phase 3: give the world its persistent initial motion */
static void world_launch(void) {
    float cx = (float)M.w * 0.5f, cy = (float)M.h * 0.5f;
    float base_spd = fmaxf((float)M.emit_speed, 14.0f);
    int preset = M.world_preset;
    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        float spd = base_spd * rng_range(&M.rng, 0.85f, 1.15f);
        if (preset == MAT_WORLD_RAIN) {
            p->vx = rng_range(&M.rng, -0.15f, 0.15f) * spd;
            p->vy = spd;
        } else if (preset == MAT_WORLD_RING) {
            float a = atan2f(p->y - cy, p->x - cx) + 1.5708f;
            p->vx = cosf(a) * spd;
            p->vy = sinf(a) * spd;
        } else {
            float va = rng_range(&M.rng, 0.0f, PI2);
            p->vx = cosf(va) * spd;
            p->vy = sinf(va) * spd;
        }
        speed_clamp(p);
        M.px[i] = p->x;
        M.py[i] = p->y;
    }
    if (M.bonds) matter_weld_bonds();
    M.mass_scale_cur = M.mass_scale;
}

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
static void matter_web_reset_async(uint32_t seed);
#endif

void matter_reset(uint32_t seed) {
    if (!g_ready) return;
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    matter_web_reset_async(seed);
#else
    if (!world_begin(seed)) return;
    if (M.count >= 2) {
        for (int i = 0; i < 8; i++) relax_one();
        settle_begin();
        for (int i = 0; i < 18; i++) settle_one();
        settle_end();
    }
    world_launch();
#endif
}

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* Queue the same build across loading frames.  Spawning stays synchronous
   (a few ms even at 4x); only the 26 physics passes are deferred. */
static void matter_web_reset_async(uint32_t seed) {
    if (g_web_world_pending && g_web_world_phase == 2) settle_end();
    g_web_world_pending = false;
    g_web_world_phase = 0;
    g_web_world_iter = 0;
    if (!g_ready) return;
    if (!world_begin(seed)) return;
    if (M.count < 2) { world_launch(); return; }
    g_web_world_phase = 1;
    g_web_world_pending = true;
}

bool matter_web_world_pending(void) { return g_web_world_pending; }

/* Run one relax pass or settle step.  Returns true once the world is ready;
   one call is bounded by a single physics step (~26 ms at 8 000 particles
   and 4x throttle, well inside the 50 ms frame rule). */
bool matter_web_world_step(void) {
    if (!g_web_world_pending) return true;
    if (g_web_world_phase == 1) {
        relax_one();
        if (++g_web_world_iter >= 8) {
            g_web_world_iter = 0;
            g_web_world_phase = 2;
            settle_begin();
        }
    } else if (g_web_world_phase == 2) {
        settle_one();
        if (++g_web_world_iter >= 18) {
            g_web_world_iter = 0;
            settle_end();
            world_launch();
            g_web_world_pending = false;
            g_web_world_phase = 0;
            M.fit_requested = true;
        }
    }
    return !g_web_world_pending;
}

float matter_web_world_progress(void) {
    if (!g_web_world_pending) return 1.0f;
    if (g_web_world_phase == 1) return 0.30f * (float)g_web_world_iter / 8.0f;
    return 0.30f + 0.70f * (float)g_web_world_iter / 18.0f;
}
#endif
void matter_set_size(int idx) {
    static const int SZ[MAT_SIZE_COUNT][2] = {
        { 512, 288 }, { 1024, 576 }, { 1536, 864 }
    };
    idx = clampi(idx, 0, MAT_SIZE_COUNT - 1);
    M.size_preset = idx;
    M.w = SZ[idx][0];
    M.h = SZ[idx][1];
    /* the world's density capacity re-limits the live cap; the
       configured value is kept so a larger world restores it */
    apply_cap_effective();
    M.fit_requested = true;
    matter_reset(M.seed);
}

void matter_set_fit_request(void) { M.fit_requested = true; }

void matter_cam_fit(float *world_w, float *world_h) {
    if (world_w) *world_w = (float)M.w;
    if (world_h) *world_h = (float)M.h;
}

void matter_reset_preset(int preset) {
    M.world_preset = clampi(preset, 0, MAT_WORLD_COUNT - 1);
    matter_reset(M.seed);
}

/* ------------------------------------------------------------------ */
/* spawning through the brush path (also used by tests / tour)        */
/* ------------------------------------------------------------------ */
static void bond_particle_to_neighbours(int i, int max_bonds) {
    if (!M.bonds || i < 0 || i >= M.count) return;
    MatP *p = &M.p[i];
    int ci = cell_of(p->x, p->y);
    int cx = ci % GW, cy = ci / GW;
    int x0 = cx >= GRID_SPAN ? cx - GRID_SPAN : 0;
    int x1 = cx + GRID_SPAN < GW ? cx + GRID_SPAN : GW - 1;
    int y0 = cy >= GRID_SPAN ? cy - GRID_SPAN : 0;
    int y1 = cy + GRID_SPAN < GH ? cy + GRID_SPAN : GH - 1;
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            int cell = yy * GW + xx;
            for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                int j = M.g_items[k];
                if (j == i) continue;
                if (M.bdeg[i] >= max_bonds || M.bdeg[i] >= MAT_MAXDEG) return;
                if (M.bdeg[j] >= MAT_MAXDEG) continue;
                MatP *q = &M.p[j];
                float dx = q->x - p->x, dy = q->y - p->y;
                float d2 = dx * dx + dy * dy;
                if (d2 > BOND_RC * BOND_RC || d2 < 1e-6f) continue;
                if (bond_exists(i, j)) continue;
                float d = sqrtf(d2);
                /* keep welded rest lengths near the contact distance: a
                   bond whose rest is much longer than the local packing
                   would push the whole cluster apart */
                float rsum = p->rad + q->rad;
                /* rest length just above contact so the welded network
                   relaxes into an open, low-density soft solid instead of
                   collapsing into a jammed pile (also keeps it fast)  */
                float rest = fminf(d, rsum + 0.9f);
                if (rest < rsum + 0.28f) rest = rsum + 0.28f;
                if (rest > BOND_RC) rest = BOND_RC;
                if (bond_add(i, j, rest) < 0) return;
            }
        }
    }
}

/* one step of thermally driven bond chemistry.
   Cold, dense neighbours weld together (nucleation); the network melts as
   the temperature rises.  Sampling keeps this O(count/6) per step.        */
static void dynamic_bonds(void) {
    if (!M.bonds || M.count < 2 || M.nbond >= M.bond_cap) return;
    Rng *rng = &M.rng;
    int tries = M.count / 6;
    float t = (float)M.heat / 200.0f;                 /* 0 cold .. 1 hot  */
    if (t > 0.35f && M.nbond > 0) {
        /* thermal melting: above ~70 the lattice shakes itself apart */
        int btries = M.nbond / 6;
        float brk = (t - 0.35f) * 0.008f;   /* gradual melt, not an explosion */
        for (int k = 0; k < btries && M.nbond > 0; k++) {
            int id = (int)(rng_u32(rng) % (uint32_t)M.nbond);
            if (rng_f(rng) < brk) bond_remove(id);
        }
    }
    float pmass = (float)M.pressure / 200.0f;
    float bond_p = (1.0f - t) * (0.25f + pmass) * 0.10f;
    if (bond_p <= 0.0f) return;
    int formed = 0;
    for (int k = 0; k < tries; k++) {
        int i = (int)(rng_u32(rng) % (uint32_t)M.count);
        if (M.bdeg[i] >= 3) continue;
        MatP *p = &M.p[i];
        int ci = cell_of(p->x, p->y);
        int cx = ci % GW, cy = ci / GW;
        /* same +-GRID_SPAN reach as the weld pass: BOND_RC is wider than one
           cell, so the random candidate cell must be drawn from the same
           window or thermally driven bonds would miss near neighbours */
        int span = 2 * GRID_SPAN + 1;
        int xx = cx + (int)(rng_u32(rng) % (uint32_t)span) - GRID_SPAN;
        int yy = cy + (int)(rng_u32(rng) % (uint32_t)span) - GRID_SPAN;
        if (xx < 0 || yy < 0 || xx >= GW || yy >= GH) continue;
        int cell = yy * GW + xx;
        if (M.g_off[cell + 1] <= M.g_off[cell]) continue;
        int j = M.g_items[M.g_off[cell] + (int)(rng_u32(rng) % (uint32_t)(M.g_off[cell + 1] - M.g_off[cell]))];
        if (j == i || M.bdeg[j] >= MAT_MAXDEG) continue;
        MatP *q = &M.p[j];
        float dx = q->x - p->x, dy = q->y - p->y;
        float d2 = dx * dx + dy * dy;
        if (d2 > BOND_RC * BOND_RC || d2 < 1e-6f) continue;
        if (bond_exists(i, j)) continue;
        /* local kinetic energy: only slow neighbours can lock together */
        float si = sqrtf(p->vx * p->vx + p->vy * p->vy);
        float sj = sqrtf(q->vx * q->vx + q->vy * q->vy);
        float local = clampf((si + sj) * 0.5f / 90.0f, 0.0f, 1.0f);
        if (rng_f(rng) > bond_p * (1.0f - local)) continue;
        float rsum = p->rad + q->rad;
        float rest = fminf(sqrtf(d2), rsum + 0.9f);
        if (rest < rsum + 0.28f) rest = rsum + 0.28f;
        if (rest > BOND_RC) rest = BOND_RC;
        if (bond_add(i, j, rest) >= 0) formed++;
    }
    if (formed) M.dynamic_bonds += formed;
}

void matter_weld_bonds(void) {
    if (!g_ready || M.count < 2) return;
    build_grid();
    for (int i = 0; i < M.count && M.nbond < M.bond_cap; i++) {
        if (M.bdeg[i] >= MAT_MAXDEG) continue;
        bond_particle_to_neighbours(i, MAT_MAXDEG);
    }
}

static void spawn_at(float wx, float wy, int count) {
    float spd = (float)M.emit_speed;
    Vector2 md = { 0, 0 };
    if (IsWindowReady()) md = GetMouseDelta();
    float drag_len = sqrtf(md.x * md.x + md.y * md.y);
    int first = M.count;
    int placed = 0, attempts = 0;
    /* A rejected spawn (its cell is wall) is retried at a fresh random
       offset.  Bounded so pouring dead-centre into a filled wall ends
       immediately instead of spinning; the RNG draws are deterministic,
       so the same seed + walls + input still produces the same world. */
    int max_attempts = count * 8;

    while (placed < count && M.count < M.cap && attempts < max_attempts) {
        attempts++;
        /* turn-55: the spawn offset is drawn FIRST and RADIAL / VORTEX aim
           from it.  The old code drew a second independent random vector for
           both patterns and used that as the direction, so RADIAL and VORTEX
           were statistically identical to CLOUD (and to each other) - an
           "outward" pour did not go outward and a "swirl" did not swirl. */
        float ox = rng_range(&M.rng, -2.4f, 2.4f);
        float oy = rng_range(&M.rng, -2.4f, 2.4f);
        float ol = sqrtf(ox * ox + oy * oy);
        float dx, dy;
        rand_dir(&dx, &dy);
        float dirx = dx, diry = dy;
        switch (M.emit_mode) {
            case MAT_EMIT_RADIAL:
                /* outward: along the offset from the pour point */
                if (ol > 0.05f) { dirx = ox / ol; diry = oy / ol; }
                break;
            case MAT_EMIT_VORTEX:
                /* tangential: the offset turned a quarter turn -> a swirl */
                if (ol > 0.05f) { dirx = -oy / ol; diry = ox / ol; }
                break;
            case MAT_EMIT_DRAG:
                if (drag_len > 0.5f) { dirx = md.x / drag_len; diry = md.y / drag_len; }
                break;
            default: break;
        }
        float personal = spd * rng_range(&M.rng, 0.85f, 1.15f);
        float charge;
        if (M.brush_charge == 0) charge = (rng_u32(&M.rng) & 1) ? 1.0f : -1.0f;
        else charge = (M.brush_charge == 1) ? 1.0f : -1.0f;
        if (spawn_particle(wx + ox, wy + oy, dirx * personal, diry * personal, charge))
            placed++;
    }
    if (M.bonds && M.count > first) {
        build_grid();
        for (int i = first; i < M.count; i++) bond_particle_to_neighbours(i, 2);
    }
}

void matter_spawn_test(float x, float y, int n) { spawn_at(x, y, n); }

void matter_test_add_particle(float x, float y, float vx, float vy, float charge) {
    if (!g_ready || M.count >= M.cap) return;
    if (!spawn_particle(x, y, vx, vy, charge)) return;
    MatP *p = &M.p[M.count - 1];
    p->mass = (float)M.mass_scale / 100.0f;
    if (p->mass < 0.02f) p->mass = 0.02f;
    p->inv_mass = 1.0f / p->mass;
    p->rad = 0.42f;
    p->charge = clampf(charge, -1.0f, 1.0f);
}

void matter_test_bond_pair(int a, int b, float rest) {
    if (!g_ready) return;
    bond_add(a, b, rest);
}

void matter_blast(float wx, float wy, float radius, float power) {
    float r2 = radius * radius;
    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        float dx = p->x - wx, dy = p->y - wy;
        float d2 = dx * dx + dy * dy;
        if (d2 > r2 || d2 < 1.0f) continue;
        float d = sqrtf(d2);
        float f = power * (1.0f - d / radius);
        p->vx += dx / d * f;
        p->vy += dy / d * f;
        speed_clamp(p);
    }
}

void matter_erase_at(float wx, float wy, float r) {
    float r2 = r * r;
    for (int i = M.count - 1; i >= 0; i--) {
        float dx = M.p[i].x - wx, dy = M.p[i].y - wy;
        if (dx * dx + dy * dy > r2) continue;
        particle_remove(i);
    }
}

/* Apply the wall brush footprint at a world point.  value 1 paints, 0 erases;
   the footprint is identical in both directions, so the eraser always opens
   exactly the cells the wall brush could have painted.  Returns the number of
   cells whose state actually changed. */
static int wall_cells_apply(float wx, float wy, float rad, uint8_t value) {
    int rx = (int)(rad * 0.5f) + 1;
    int bx = (int)(wx * 0.5f), by = (int)(wy * 0.5f);
    int changed = 0;
    for (int oy = -rx; oy <= rx; oy++) {
        for (int ox = -rx; ox <= rx; ox++) {
            if (ox * ox + oy * oy > rx * rx + 1) continue;
            int x = bx + ox, y = by + oy;
            if (x < 0 || y < 0 || x >= M.wall_w || y >= M.wall_h) continue;
            uint8_t *c = &M.wall[y * M.wall_w + x];
            if (*c == value) continue;
            *c = value;
            changed++;
        }
    }
    if (changed) M.wall_dirty = true;
    return changed;
}

void matter_paint_wall(float wx, float wy, float rad) {
    wall_cells_apply(wx, wy, rad, 1);
    /* Remove every particle whose CELL is now wall.  This is exact, unlike
       a radius erase: the painted cell block is square-ish and can reach
       further than the round brush radius at its corners, so a radius that
       merely matches the cursor could leave a particle trapped inside the
       new wall. */
    for (int i = M.count - 1; i >= 0; i--) {
        if (!wall_at(M.p[i].x, M.p[i].y)) continue;
        particle_remove(i);
    }
}

int matter_erase_walls_at(float wx, float wy, float rad) {
    if (!g_ready) return 0;
    int rx = (int)(rad * 0.5f) + 1;
    int bx = (int)(wx * 0.5f), by = (int)(wy * 0.5f);
    /* A particle can only be inside a wall cell after a load or a very fast
       tunnelling hit - the paint path removes them by cell.  If this dab
       opens such a cell, remove the trapped particle with the exact same
       cell rule instead of leaving it embedded when the wall disappears:
       no overlap explosion, no particle frozen inside a hole.  This scan
       also runs before the cells are cleared, so "was wall" is decidable. */
    for (int i = M.count - 1; i >= 0; i--) {
        if (!wall_at(M.p[i].x, M.p[i].y)) continue;
        int cx = (int)(M.p[i].x * 0.5f), cy = (int)(M.p[i].y * 0.5f);
        int ox = cx - bx, oy = cy - by;
        if (ox * ox + oy * oy > rx * rx + 1) continue;
        particle_remove(i);
        g_wall_erase_particles++;
    }
    int cleared = wall_cells_apply(wx, wy, rad, 0);
    g_wall_erase_cells += cleared;
    return cleared;
}

/* ------------------------------------------------------------------ */
/* physics step                                                       */
/* ------------------------------------------------------------------ */
/* momentum-conserving contact impulse: normal (restitution) + tangential
   (friction, clamped by mu * normal impulse) along n (from a to b).
   The pair loop keeps both velocities in registers for the duration of
   one pair (a particle never collides with itself), so these take the
   values by pointer instead of reaching through MatP.  The arithmetic
   is unchanged - same operations, same order, same rounding.           */
static inline void contact_impulse_v(float *ax, float *ay, float ainvm,
                                     float *bx, float *by, float binvm,
                                     float nx, float ny, float e1, float mu, float wsum) {
    float vn = (*bx - *ax) * nx + (*by - *ay) * ny;
    if (vn >= 0.0f) return;
    float jn = -e1 * vn / wsum;
    *ax -= nx * jn * ainvm;
    *ay -= ny * jn * ainvm;
    *bx += nx * jn * binvm;
    *by += ny * jn * binvm;
    if (mu > 0.0f) {
        float rvx = *bx - *ax;
        float rvy = *by - *ay;
        float vn2 = rvx * nx + rvy * ny;
        float tx = rvx - vn2 * nx;
        float ty = rvy - vn2 * ny;
        float tl = sqrtf(tx * tx + ty * ty);
        if (tl > 1e-5f) {
            tx /= tl; ty /= tl;
            /* Coulomb friction opposes b's tangential slip relative to a:
               the impulse pushes a along +t and b along -t (jt is negative,
               clamped by mu * jn).  Applying it the other way round would
               ADD tangential energy instead of removing it. */
            float jt = -tl / wsum;
            float jmax = mu * jn;
            if (-jt > jmax) jt = -jmax;
            *ax -= tx * jt * ainvm;
            *ay -= ty * jt * ainvm;
            *bx += tx * jt * binvm;
            *by += ty * jt * binvm;
        }
    }
}

static inline bool swept_contact_v(float *ax, float *ay, float ainvm,
                                   float *bx, float *by, float binvm,
                                   float dx, float dy, float dvx, float dvy,
                                   float relv2, float rsum,
                                   float e1, float mu, float wsum) {
    if (relv2 * (DT * DT) <= rsum * rsum) return false;
    float rvx = dvx * DT, rvy = dvy * DT;
    float denom = rvx * rvx + rvy * rvy;
    if (denom <= 1e-9f) return false;
    float t = -(dx * rvx + dy * rvy) / denom;
    if (t <= 0.0f || t >= 1.0f) return false;
    float mx = dx + rvx * t;
    float my = dy + rvy * t;
    if (mx * mx + my * my >= rsum * rsum) return false;
    float mn = sqrtf(mx * mx + my * my);
    float cnx, cny;
    if (mn > 1e-4f) { cnx = mx / mn; cny = my / mn; }
    else { float rl = sqrtf(relv2); cnx = -dvx / rl; cny = -dvy / rl; }
    contact_impulse_v(ax, ay, ainvm, bx, by, binvm, cnx, cny, e1, mu, wsum);
    return true;
}

#if MAT_ENABLE_THREADS
/* ==================================================================
   parallel pair pass - exact round schedule
   ------------------------------------------------------------------
   The serial pass updates bodies in a strict order: pair (i,j) with
   i < j is processed during i's cell scan, so each body sees its
   neighbours in one fixed sequence.  Reordering the pairs would change
   the floating-point result.

   This scheduler recovers the order without changing it.  Every pair
   gets a round r = max(last[i], last[j]) + 1 (last[] starts at -1).
   Pairs in one round are disjoint (if two pairs shared a body they
   would have different rounds), and a body's pairs keep their serial
   order across rounds.  Processing rounds in order, with pairs inside
   a round running in parallel, therefore produces exactly the serial
   arithmetic - verified by the before/after state hash.

   Coincident particles (which draw from the RNG inside the pair pass)
   or a full pair table make the step fall back to the serial loop.
   ================================================================== */
#define MAT_PAIR_CAP   1000000   /* pair table; ~16 MB of int arrays, far
                                    above the ~77 k pairs a 64 k LARGE
                                    world enumerates in practice */
#define MAT_PAIR_MIN   4000      /* below this the pool costs more than it saves */
#define MAT_MAX_THREAD 16

typedef struct {
    bool  ready;
    int   nthreads;                 /* including the calling/master thread */
    int   nworkers;
    int   mode;                     /* 0 exact rounds, 1 block-parallel */
    HANDLE sem;
    HANDLE th[MAT_MAX_THREAD];
    volatile LONG stop;
    volatile LONG bar_count, bar_gen;
    MatP *local[MAT_MAX_THREAD];    /* block mode: one private body array */
    int  *pi, *pj, *pr, *order;
    int  *round_start, *round_cur, *round_count;
    int  *last_round;
    int   max_rounds, pair_cap;
    int   rounds;
} PairPool;

static PairPool g_pool;
static bool  g_pair_bonded;
static bool  g_pair_parallel_ctx = false;   /* block mode: no RNG in the pair pass */
static float g_pair_e1 = 0.0f, g_pair_mu = 0.0f, g_pair_qk = 0.0f,
             g_pair_pk = 0.0f, g_pair_ck = 0.0f;

static void pool_barrier(void) {
    LONG gen = g_pool.bar_gen;
    if (InterlockedIncrement(&g_pool.bar_count) == (LONG)g_pool.nthreads) {
        g_pool.bar_count = 0;
        InterlockedIncrement(&g_pool.bar_gen);
        MemoryBarrier();
    } else {
        while (g_pool.bar_gen == gen) _mm_pause();
        MemoryBarrier();
    }
}

/* one pair, arithmetic identical to the serial inner loop (the serial
   pass keeps a's velocity in registers across its cell scan, which is
   the same value once stored at the end of each pair).               */
static void apply_pair_arr(MatP *base, int i, int j) {
    MatP *a = &base[i];
    MatP *b = &base[j];
    float amass = a->mass, ainvm = a->inv_mass;
    float arad = a->rad, aq = a->charge;
    float bmass = b->mass, binvm = b->inv_mass;
    float brad = b->rad, bq = b->charge;
    float avx = a->vx, avy = a->vy;
    float bvx = b->vx, bvy = b->vy;
    float dx = b->x - a->x, dy = b->y - a->y;
    float d2 = dx * dx + dy * dy;
    if (d2 > SWEEP_RC2) return;
    float wsum = ainvm + binvm;
    float dvx = bvx - avx, dvy = bvy - avy;
    float relv2 = dvx * dvx + dvy * dvy;
    float rsum = arad + brad;
    float d, nx, ny;

    if (d2 > CHARGE_RC2) {
        if (swept_contact_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                            dx, dy, dvx, dvy, relv2, rsum,
                            g_pair_e1, g_pair_mu, wsum)) {
            a->vx = avx; a->vy = avy;
            b->vx = bvx; b->vy = bvy;
        }
        return;
    }
    if (d2 < 1e-8f) {
        /* enumeration rejects these before a parallel step starts; the
           branch only exists so this function matches the serial code */
        float rl = sqrtf(relv2);
        if (rl > 1e-5f) { nx = -dvx / rl; ny = -dvy / rl; }
        else if (g_pair_parallel_ctx) { nx = 1.0f; ny = 0.0f; }
        else rand_dir(&nx, &ny);
        d = 1e-4f;
    } else {
        float invd = 1.0f / sqrtf(d2);
        d = d2 * invd;
        nx = dx * invd;
        ny = dy * invd;
    }

    float meff = 2.0f * amass * bmass / (amass + bmass);
    float dsub = d - rsum;
    if (d < rsum) {
        float overlap = rsum - d;
        if (overlap > 1.0f) overlap = 1.0f;
        float dv = CONTACT_STIFF * overlap * meff * DT;
        avx -= nx * dv * ainvm;
        avy -= ny * dv * ainvm;
        bvx += nx * dv * binvm;
        bvy += ny * dv * binvm;
        contact_impulse_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                          nx, ny, g_pair_e1, g_pair_mu, wsum);
    } else {
        swept_contact_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                        dx, dy, dvx, dvy, relv2, rsum,
                        g_pair_e1, g_pair_mu, wsum);
    }
    {
        float vrx = bvx - avx, vry = bvy - avy;
        float vreln = vrx * nx + vry * ny;
        float fd = PAIR_DAMP * meff * vreln;
        float dv = fd * DT;
        if (dv > 1.2f) dv = 1.2f;
        if (dv < -1.2f) dv = -1.2f;
        avx += nx * dv * ainvm;
        avy += ny * dv * ainvm;
        bvx -= nx * dv * binvm;
        bvy -= ny * dv * binvm;
    }
    float hold = (g_pair_bonded && M.bdeg[i] > 0 && M.bdeg[j] > 0) ? 0.22f : 1.0f;
    if (g_pair_pk > 0.0f && d < rsum + PRESSURE_RANGE) {
        float t = 1.0f - dsub / PRESSURE_RANGE;
        if (t > 0.0f) {
            float dv = g_pair_pk * hold * t * meff * DT;
            avx -= nx * dv * ainvm;
            avy -= ny * dv * ainvm;
            bvx += nx * dv * binvm;
            bvy += ny * dv * binvm;
        }
    }
    if (g_pair_ck > 0.0f && d > rsum) {
        float ramp = dsub * (1.0f / 1.5f);
        if (ramp > 1.0f) ramp = 1.0f;
        float t = ramp * (1.0f - dsub / COH_RANGE);
        float dv = g_pair_ck * hold * t * meff * DT;
        avx += nx * dv * ainvm;
        avy += ny * dv * ainvm;
        bvx -= nx * dv * binvm;
        bvy -= ny * dv * binvm;
    }
    if (g_pair_qk > 0.0f && d > rsum && aq != 0.0f && bq != 0.0f) {
        float wnd = 1.0f - d / CHARGE_RC;
        float ramp = dsub * 2.0f;
        if (ramp > 1.0f) ramp = 1.0f;
        float F = g_pair_qk * hold * ramp * aq * bq / (d2 + 0.80f) * wnd * wnd;
        float dv = F * DT;
        avx -= nx * dv * ainvm;
        avy -= ny * dv * ainvm;
        bvx += nx * dv * binvm;
        bvy += ny * dv * binvm;
    }
    a->vx = avx; a->vy = avy;
    b->vx = bvx; b->vy = bvy;
}

static void pair_job(int id) {
    int nt = g_pool.nthreads;
    for (int r = 0; r < g_pool.rounds; r++) {
        int s = g_pool.round_start[r];
        int e = g_pool.round_start[r + 1];
        int len = e - s;
        if (len > 0) {
            int chunk = (len + nt - 1) / nt;
            int k0 = s + id * chunk;
            int k1 = k0 + chunk;
            if (k0 > e) k0 = e;
            if (k1 > e) k1 = e;
            for (int k = k0; k < k1; k++) {
                int p = g_pool.order[k];
                apply_pair_arr(M.p, g_pool.pi[p], g_pool.pj[p]);
            }
        }
        pool_barrier();
    }
}

/* block-parallel pass: every thread replays the serial inner loop on a
   private copy of the body array for its own slice of i; the deltas are
   merged in thread order afterwards.  Deterministic run to run, but the
   impulse order across slices differs from the serial pass.           */
static void block_pair_range(MatP *p, int lo, int hi) {
    for (int i = lo; i < hi; i++) {
        MatP *a = &p[i];
        int ci = cell_of(a->x, a->y);
        int cx = ci % GW, cy = ci / GW;
        int x0 = cx >= GRID_SPAN ? cx - GRID_SPAN : 0;
        int x1 = cx + GRID_SPAN < GW ? cx + GRID_SPAN : GW - 1;
        int y0 = cy >= GRID_SPAN ? cy - GRID_SPAN : 0;
        int y1 = cy + GRID_SPAN < GH ? cy + GRID_SPAN : GH - 1;
        for (int yy = y0; yy <= y1; yy++) {
            for (int xx = x0; xx <= x1; xx++) {
                int cell = yy * GW + xx;
                for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                    int j = M.g_items[k];
                    if (j <= i) continue;
                    /* positions are unchanged in the per-thread copy, so the
                       compact shared copy is valid for the far-pair reject */
                    MatP *b = &p[j];
                    float dx = b->x - a->x, dy = b->y - a->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 > SWEEP_RC2) continue;
                    apply_pair_arr(p, i, j);
                }
            }
        }
    }
}

static void block_job(int id) {
    MatP *p = g_pool.local[id];
    memcpy(p, M.p, (size_t)M.count * sizeof(MatP));
    int lo = (int)((long long)M.count * id / g_pool.nthreads);
    int hi = (int)((long long)M.count * (id + 1) / g_pool.nthreads);
    block_pair_range(p, lo, hi);
    pool_barrier();
}

static void block_merge(void) {
    int nt = g_pool.nthreads, n = M.count;
    /* Block-Jacobi under-relaxation.  A body can receive the same contact
       impulse from several slices; summing them without relaxation heats
       the packing (measured +40% mean speed).  alpha = 0.5 restores the
       dissipation the serial pass gets by rejecting impulses against
       already-updated velocities: over 3000 steps mean speed, bond count,
       crystallinity and coordination match the serial run.               */
    float alpha = 0.5f;
    const char *ea = getenv("MATTER_BLOCK_ALPHA");
    if (ea && *ea) {
        alpha = (float)atof(ea);
        if (alpha < 0.05f) alpha = 0.05f;
        if (alpha > 1.0f) alpha = 1.0f;
    }
    for (int b = 0; b < n; b++) {
        float bx = M.p[b].vx, by = M.p[b].vy;
        float sx = 0.0f, sy = 0.0f;
        for (int t = 0; t < nt; t++) {
            sx += g_pool.local[t][b].vx - bx;
            sy += g_pool.local[t][b].vy - by;
        }
        M.p[b].vx = bx + alpha * sx;
        M.p[b].vy = by + alpha * sy;
    }
}

static bool block_parallel_step(void) {
    if (!g_pool.ready || g_pool.nthreads < 2 || g_pool.mode != 1) return false;
    if (M.count < MAT_PAIR_MIN) return false;
    double pt0 = g_prof_on ? perf_now_ms() : 0.0;
    g_pair_parallel_ctx = true;
    g_pair_bonded = M.bonds;
    g_pair_e1 = 1.0f + restitution_e();
    g_pair_mu = friction_mu();
    g_pair_qk = charge_k();
    g_pair_pk = pressure_k();
    g_pair_ck = cohesion_k();
    MemoryBarrier();
    ReleaseSemaphore(g_pool.sem, g_pool.nworkers, NULL);
    block_job(0);
    block_merge();
    g_pair_parallel_ctx = false;
    if (g_prof_on) g_prof.pair_apply_ms += perf_now_ms() - pt0;
    return true;
}

static DWORD WINAPI pair_worker_main(LPVOID param) {
    int id = (int)(intptr_t)param;
    for (;;) {
        if (WaitForSingleObject(g_pool.sem, INFINITE) != WAIT_OBJECT_0) break;
        if (g_pool.stop) break;
        if (g_pool.mode == 1) block_job(id);
        else pair_job(id);
    }
    return 0;
}

static void pool_stop(void) {
    if (g_pool.sem) {
        g_pool.stop = 1;
        for (int k = 0; k < g_pool.nworkers; k++)
            ReleaseSemaphore(g_pool.sem, 1, NULL);
        for (int k = 0; k < g_pool.nworkers; k++) {
            if (g_pool.th[k]) {
                WaitForSingleObject(g_pool.th[k], 3000);
                CloseHandle(g_pool.th[k]);
                g_pool.th[k] = NULL;
            }
        }
        CloseHandle(g_pool.sem);
        g_pool.sem = NULL;
    }
    g_pool.ready = false;
    g_pool.nthreads = 1;
    g_pool.nworkers = 0;
    g_pool.stop = 0;
    g_pool.bar_count = 0;
    g_pool.bar_gen = 0;
    /* Release the per-thread body copies here: pool_set() re-creates them
       every time FAST is re-enabled, and the old code overwrote the
       pointers without freeing them (16 MB leaked per FAST toggle).  The
       pair tables stay cached; pool_free() releases those at shutdown. */
    for (int k = 0; k < MAT_MAX_THREAD; k++) { free(g_pool.local[k]); g_pool.local[k] = NULL; }
}

static void pool_free(void) {
    for (int k = 0; k < MAT_MAX_THREAD; k++) { free(g_pool.local[k]); g_pool.local[k] = NULL; }
    free(g_pool.pi); free(g_pool.pj); free(g_pool.pr); free(g_pool.order);
    free(g_pool.round_start); free(g_pool.round_cur);
    free(g_pool.round_count); free(g_pool.last_round);
    memset(&g_pool, 0, sizeof(g_pool));
    g_pool.nthreads = 1;
}

static bool pool_alloc(void) {    if (g_pool.pi) return true;
    g_pool.pair_cap = MAT_PAIR_CAP;
    g_pool.max_rounds = MAT_MAXP * 2 + 8;
    g_pool.pi = (int *)malloc((size_t)g_pool.pair_cap * sizeof(int));
    g_pool.pj = (int *)malloc((size_t)g_pool.pair_cap * sizeof(int));
    g_pool.pr = (int *)malloc((size_t)g_pool.pair_cap * sizeof(int));
    g_pool.order = (int *)malloc((size_t)g_pool.pair_cap * sizeof(int));
    g_pool.round_start = (int *)calloc((size_t)g_pool.max_rounds + 2, sizeof(int));
    g_pool.round_cur = (int *)calloc((size_t)g_pool.max_rounds + 2, sizeof(int));
    g_pool.round_count = (int *)calloc((size_t)g_pool.max_rounds + 2, sizeof(int));
    g_pool.last_round = (int *)malloc((size_t)MAT_MAXP * sizeof(int));
    if (!g_pool.pi || !g_pool.pj || !g_pool.pr || !g_pool.order ||
        !g_pool.round_start || !g_pool.round_cur || !g_pool.round_count ||
        !g_pool.last_round) {
        free(g_pool.pi); free(g_pool.pj); free(g_pool.pr); free(g_pool.order);
        free(g_pool.round_start); free(g_pool.round_cur);
        free(g_pool.round_count); free(g_pool.last_round);
        memset(&g_pool, 0, sizeof(g_pool));
        g_pool.nthreads = 1;
        return false;
    }
    return true;
}

static void pool_set(int n, int mode) {
    if (n == 0) {
        const char *ex = getenv("MATTER_EXACT_THREADS");
        const char *env = getenv("MATTER_THREADS");
        if (ex && *ex) { n = atoi(ex); mode = 0; }
        else if (env && *env) n = atoi(env);
        else n = 1;   /* opt-in: the exact serial pass is the default */
    }
    n = clampi(n, 1, MAT_MAX_THREAD);
    if (n == g_pool.nthreads && mode == g_pool.mode &&
        (n == 1 || g_pool.ready)) return;
    pool_stop();
    g_pool.mode = mode;
    if (n <= 1) return;
    if (!pool_alloc()) return;
    g_pool.sem = CreateSemaphore(NULL, 0, MAT_MAX_THREAD * 2, NULL);
    if (!g_pool.sem) return;
    int want = n - 1;
    for (int k = 0; k < want; k++) {
        HANDLE t = CreateThread(NULL, 0, pair_worker_main,
                                (LPVOID)(intptr_t)(k + 1), 0, NULL);
        if (!t) break;
        g_pool.th[g_pool.nworkers++] = t;
    }
    if (g_pool.nworkers == 0) {
        CloseHandle(g_pool.sem);
        g_pool.sem = NULL;
        return;
    }
    g_pool.nthreads = g_pool.nworkers + 1;
    for (int k = 0; k < g_pool.nthreads; k++) {
        g_pool.local[k] = (MatP *)malloc((size_t)MAT_MAXP * sizeof(MatP));
        if (!g_pool.local[k]) {
            pool_stop();
            pool_free();
            return;
        }
    }
    g_pool.ready = true;
}

void matter_set_threads(int n)       { pool_set(n, 1); }
void matter_set_exact_threads(int n) { pool_set(n, 0); }

int matter_threads(void) { return g_pool.ready ? g_pool.nthreads : 1; }

static int enumerate_pairs(void) {
    int np = 0, cap = g_pool.pair_cap;
    int n = M.count;
    for (int i = 0; i < n; i++) {
        MatP *a = &M.p[i];
        int ci = cell_of(a->x, a->y);
        int cx = ci % GW, cy = ci / GW;
        int x0 = cx >= GRID_SPAN ? cx - GRID_SPAN : 0;
        int x1 = cx + GRID_SPAN < GW ? cx + GRID_SPAN : GW - 1;
        int y0 = cy >= GRID_SPAN ? cy - GRID_SPAN : 0;
        int y1 = cy + GRID_SPAN < GH ? cy + GRID_SPAN : GH - 1;
        for (int yy = y0; yy <= y1; yy++) {
            for (int xx = x0; xx <= x1; xx++) {
                int cell = yy * GW + xx;
                for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                    int j = M.g_items[k];
                    if (j <= i) continue;
                    MatP *b = &M.p[j];
                    float dx = b->x - a->x, dy = b->y - a->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 > SWEEP_RC2) continue;
                    if (d2 < 1e-8f) return -1;      /* RNG order: serial */
                    if (np >= cap) return -1;       /* table full: serial */
                    g_pool.pi[np] = i;
                    g_pool.pj[np] = j;
                    np++;
                }
            }
        }
    }
    return np;
}

static int schedule_pairs(int np) {
    int n = M.count;
    for (int i = 0; i < n; i++) g_pool.last_round[i] = -1;
    memset(g_pool.round_count, 0, (size_t)g_pool.max_rounds * sizeof(int));
    int rounds = 0;
    for (int p = 0; p < np; p++) {
        int i = g_pool.pi[p], j = g_pool.pj[p];
        int r = g_pool.last_round[i];
        if (g_pool.last_round[j] > r) r = g_pool.last_round[j];
        r++;
        if (r >= g_pool.max_rounds) return -1;
        g_pool.pr[p] = r;
        g_pool.round_count[r]++;
        g_pool.last_round[i] = r;
        g_pool.last_round[j] = r;
        if (r > rounds) rounds = r;
    }
    g_pool.round_start[0] = 0;
    for (int r = 0; r <= rounds; r++)
        g_pool.round_start[r + 1] = g_pool.round_start[r] + g_pool.round_count[r];
    memcpy(g_pool.round_cur, g_pool.round_start, (size_t)(rounds + 1) * sizeof(int));
    for (int p = 0; p < np; p++) {
        int r = g_pool.pr[p];
        g_pool.order[g_pool.round_cur[r]++] = p;
    }
    return rounds + 1;
}

/* returns true when the parallel pass ran; false asks the caller to run
   the serial pair_forces() instead (small worlds, coincident pairs,
   table overflow, no pool).                                           */
static bool pair_parallel_step(void) {
    if (!g_pool.ready || g_pool.nthreads < 2 || g_pool.mode != 0) return false;
    if (M.count < MAT_PAIR_MIN) return false;
    g_pair_parallel_ctx = false;
    double pt0 = g_prof_on ? perf_now_ms() : 0.0;
    int np = enumerate_pairs();
    if (np < 0) return false;
    if (g_prof_on) {
        double t = perf_now_ms();
        g_prof.pair_enum_ms += t - pt0;
        pt0 = t;
    }
    int rounds = schedule_pairs(np);
    if (rounds < 0) return false;
    if (g_prof_on) {
        double t = perf_now_ms();
        g_prof.pair_sched_ms += t - pt0;
        pt0 = t;
        g_prof.rounds += rounds;
        g_prof.npairs += np;
    }
    g_pool.rounds = rounds;
    g_pair_bonded = M.bonds;
    g_pair_e1 = 1.0f + restitution_e();
    g_pair_mu = friction_mu();
    g_pair_qk = charge_k();
    g_pair_pk = pressure_k();
    g_pair_ck = cohesion_k();
    MemoryBarrier();
    if (g_pool.rounds > 0) {
        ReleaseSemaphore(g_pool.sem, g_pool.nworkers, NULL);
        pair_job(0);
    }
    if (g_prof_on) g_prof.pair_apply_ms += perf_now_ms() - pt0;
    return true;
}

#else   /* !MAT_ENABLE_THREADS: the shipped, deterministic serial build */
void matter_set_threads(int n) { (void)n; }
void matter_set_exact_threads(int n) { (void)n; }
int  matter_threads(void) { return 1; }
#endif  /* MAT_ENABLE_THREADS */

static inline __attribute__((always_inline)) void pair_forces(void) {
    const float rc2 = CHARGE_RC2;
    const float e1 = 1.0f + restitution_e();
    const float mu = friction_mu();
    const float qk = charge_k();
    const float pk = pressure_k();
    const float ck = cohesion_k();
    const bool bonded = M.bonds;
    const int n = M.count;

    for (int i = 0; i < n; i++) {
        MatP *a = &M.p[i];
        const float amass = a->mass, ainvm = a->inv_mass;
        const float arad = a->rad, aq = a->charge;
        const float ax = a->x, ay = a->y;
        float avx = a->vx, avy = a->vy;
        const bool a_bonded = bonded && M.bdeg[i] > 0;
        int ci = cell_of(ax, ay);
        int cx = ci % GW, cy = ci / GW;
        int x0 = cx >= GRID_SPAN ? cx - GRID_SPAN : 0;
        int x1 = cx + GRID_SPAN < GW ? cx + GRID_SPAN : GW - 1;
        int y0 = cy >= GRID_SPAN ? cy - GRID_SPAN : 0;
        int y1 = cy + GRID_SPAN < GH ? cy + GRID_SPAN : GH - 1;
        for (int yy = y0; yy <= y1; yy++) {
            for (int xx = x0; xx <= x1; xx++) {
                int cell = yy * GW + xx;
                for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                    int j = M.g_items[k];
                    if (j <= i) continue;
#ifdef MAT_PROF
                    g_pairs_checked += 1.0;
#endif
                    MatP *b = &M.p[j];
                    float dx = b->x - ax, dy = b->y - ay;
                    float d2 = dx * dx + dy * dy;
                    if (d2 > SWEEP_RC2) continue;
#ifdef MAT_PROF
                    g_pairs_full += 1.0;
#endif
                    const float bmass = b->mass, binvm = b->inv_mass;
                    const float brad = b->rad, bq = b->charge;
                    /* every body has a finite positive mass; the old
                       wsum <= 1e-9 guard was dead weight on every pair */
                    float wsum = ainvm + binvm;
                    float dvx = b->vx - avx;
                    float dvy = b->vy - avy;
                    float relv2 = dvx * dvx + dvy * dvy;
                    float rsum = arad + brad;
                    float bvx = b->vx, bvy = b->vy;
                    float d, nx, ny;

                    if (d2 > rc2) {
                        /* outside the force range: only catch fast
                           pass-throughs.  No need for d or a normal here:
                           the swept test derives its own.                    */
                        if (swept_contact_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                                            dx, dy, dvx, dvy, relv2, rsum, e1, mu, wsum)) {
                            b->vx = bvx; b->vy = bvy;
                        }
                        continue;
                    }

                    if (d2 < 1e-8f) {
                        /* coincident particles: derive the normal from the
                           relative velocity so head-on overlaps bounce */
                        float rl = sqrtf(relv2);
                        if (rl > 1e-5f) { nx = -dvx / rl; ny = -dvy / rl; }
                        else rand_dir(&nx, &ny);
                        d = 1e-4f;
                    } else {
                        float invd = 1.0f / sqrtf(d2);
                        d = d2 * invd;
                        nx = dx * invd;
                        ny = dy * invd;
                    }

                    /* ---- contact: soft penalty + restitution + friction --
                       A position-correction/teleport contact would pump
                       energy into bonded networks, so the particle overlap
                       is resolved with a mass-weighted soft-sphere force
                       (momentum conserving) plus a restitution/friction
                       impulse along the normal.                              */
                    float meff = 2.0f * amass * bmass / (amass + bmass);
                    float dsub = d - rsum;              /* shared by pressure / cohesion / charge */
                    if (d < rsum) {
                        float overlap = rsum - d;
                        if (overlap > 1.0f) overlap = 1.0f;
                        float dv = CONTACT_STIFF * overlap * meff * DT;
                        avx -= nx * dv * ainvm;
                        avy -= ny * dv * ainvm;
                        bvx += nx * dv * binvm;
                        bvy += ny * dv * binvm;
                        contact_impulse_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                                          nx, ny, e1, mu, wsum);
                    } else {
                        swept_contact_v(&avx, &avy, ainvm, &bvx, &bvy, binvm,
                                        dx, dy, dvx, dvy, relv2, rsum, e1, mu, wsum);
                    }

                    /* ---- pair viscosity: central damping along the
                       normal.  Conserves total momentum and angular
                       momentum (rigid drift/spin has vrel.n == 0) while
                       it drains the compression waves that explicit
                       integration would otherwise amplify.  For this path
                       d <= CHARGE_RC < rsum + COH_RANGE, so the range test
                       is always true.                                      */
                    {
                        float vrx = bvx - avx;
                        float vry = bvy - avy;
                        float vreln = vrx * nx + vry * ny;
                        float fd = PAIR_DAMP * meff * vreln;
                        float dv = fd * DT;
                        /* cap the dashpot so a fast collision rebound is
                           governed by restitution, not by viscosity      */
                        if (dv > 1.2f) dv = 1.2f;
                        if (dv < -1.2f) dv = -1.2f;
                        avx += nx * dv * ainvm;
                        avy += ny * dv * ainvm;
                        bvx -= nx * dv * binvm;
                        bvy -= ny * dv * binvm;
                    }

                    /* bonded neighbours behave like a soft solid: the bond
                       network carries the load, so bulk pressure and charge
                       are strongly attenuated between bonded particles */
                    float hold = (a_bonded && M.bdeg[j] > 0) ? 0.22f : 1.0f;

                    /* ---- pressure: soft density repulsion --------------- */
                    if (pk > 0.0f && d < rsum + PRESSURE_RANGE) {
                        float t = 1.0f - dsub / PRESSURE_RANGE;
                        if (t > 0.0f) {
                            float dv = pk * hold * t * meff * DT;
                            avx -= nx * dv * ainvm;
                            avy -= ny * dv * ainvm;
                            bvx += nx * dv * binvm;
                            bvy += ny * dv * binvm;
                        }
                    }

                    /* ---- cohesion: liquid attraction just outside
                       contact, so drops hold together instead of boiling
                       off as a gas.  d <= CHARGE_RC < rsum + COH_RANGE
                       here, so only the inner ramp test remains.           */
                    if (ck > 0.0f && d > rsum) {
                        float ramp = dsub * (1.0f / 1.5f);
                        if (ramp > 1.0f) ramp = 1.0f;
                        float t = ramp * (1.0f - dsub / COH_RANGE);
                        float dv = ck * hold * t * meff * DT;
                        avx += nx * dv * ainvm;
                        avy += ny * dv * ainvm;
                        bvx -= nx * dv * binvm;
                        bvy -= ny * dv * binvm;
                    }

                    /* ---- charge: 1/d^2 with smooth cutoff.  Only acts
                       outside the contact shell.                            */
                    if (qk > 0.0f && d > rsum && aq != 0.0f && bq != 0.0f) {
                        float wnd = 1.0f - d / CHARGE_RC;
                        float ramp = dsub * 2.0f;   /* smooth out of the contact shell */
                        if (ramp > 1.0f) ramp = 1.0f;
                        float F = qk * hold * ramp * aq * bq / (d2 + 0.80f) * wnd * wnd;
                        float dv = F * DT;
                        avx -= nx * dv * ainvm;
                        avy -= ny * dv * ainvm;
                        bvx += nx * dv * binvm;
                        bvy += ny * dv * binvm;
                    }
                    b->vx = bvx; b->vy = bvy;
                }
            }
        }
        a->vx = avx; a->vy = avy;
    }
}

static void bond_forces(void) {
    if (!M.bonds || M.nbond == 0) return;
    float K = bond_k();
    for (int id = 0; id < M.nbond; id++) {
        MatBond *bd = &M.bond[id];
        MatP *a = &M.p[bd->a];
        MatP *b = &M.p[bd->b];
        float dx = b->x - a->x, dy = b->y - a->y;
        float d2 = dx * dx + dy * dy;
        float d = sqrtf(d2);
        float brk = bd->rest * 4.0f + 3.0f;
        if (d > brk || d < bd->rest * 0.18f) { bond_remove(id); id--; continue; }
        if (d < 1e-5f) continue;
        float stretch = d - bd->rest;
        if (stretch > 2.0f) stretch = 2.0f;
        if (stretch < -1.0f) stretch = -1.0f;
        float mu = a->mass * b->mass / (a->mass + b->mass);
        float f = K * mu * stretch;              /* force (mass * accel) */
        float nx = dx / d, ny = dy / d;
        float vreln = (b->vx - a->vx) * nx + (b->vy - a->vy) * ny;
        f += BOND_DAMP * mu * vreln;             /* central viscosity: damps
                                                    stretch only, keeps total
                                                    momentum and angular
                                                    momentum of the cluster  */
        float dv = f * DT;
        a->vx += nx * dv * a->inv_mass;
        a->vy += ny * dv * a->inv_mass;
        b->vx -= nx * dv * b->inv_mass;
        b->vy -= ny * dv * b->inv_mass;
    }
}

static void resolve_wall(MatP *p, float e, float fr) {
    if (p->x < 0.0f || p->y < 0.0f || p->x >= (float)M.w || p->y >= (float)M.h) return;
    int cx = (int)(p->x * 0.5f), cy = (int)(p->y * 0.5f);
    cx = clampi(cx, 0, M.wall_w - 1);
    cy = clampi(cy, 0, M.wall_h - 1);
    if (!M.wall[cy * M.wall_w + cx]) return;

    float dl = p->x - cx * 2.0f;
    float dr = (cx + 1) * 2.0f - p->x;
    float dtp = p->y - cy * 2.0f;
    float dbt = (cy + 1) * 2.0f - p->y;
    bool freeL = (cx > 0) && !M.wall[cy * M.wall_w + cx - 1];
    bool freeR = (cx < M.wall_w - 1) && !M.wall[cy * M.wall_w + cx + 1];
    bool freeU = (cy > 0) && !M.wall[(cy - 1) * M.wall_w + cx];
    bool freeD = (cy < M.wall_h - 1) && !M.wall[(cy + 1) * M.wall_w + cx];

    float nx = 0.0f, ny = 0.0f, dist = 1e9f;
    if (freeL && dl < dist) { dist = dl; nx = -1.0f; ny = 0.0f; }
    if (freeR && dr < dist) { dist = dr; nx = 1.0f; ny = 0.0f; }
    if (freeU && dtp < dist) { dist = dtp; nx = 0.0f; ny = -1.0f; }
    if (freeD && dbt < dist) { dist = dbt; nx = 0.0f; ny = 1.0f; }
    if (dist > 1e8f) {
        /* fully enclosed: restore previous position and bounce back */
        p->x = M.px[(int)(p - M.p)] + (rng_f(&M.rng) - 0.5f) * 0.2f;
        p->y = M.py[(int)(p - M.p)] + (rng_f(&M.rng) - 0.5f) * 0.2f;
        p->vx *= -0.35f;
        p->vy *= -0.35f;
        return;
    }
    if (nx < -0.5f)      p->x = cx * 2.0f - p->rad;
    else if (nx > 0.5f)  p->x = (cx + 1) * 2.0f + p->rad;
    else if (ny < -0.5f) p->y = cy * 2.0f - p->rad;
    else                 p->y = (cy + 1) * 2.0f + p->rad;

    float vn = p->vx * nx + p->vy * ny;
    if (vn < 0.0f) {
        p->vx -= (1.0f + e) * vn * nx;
        p->vy -= (1.0f + e) * vn * ny;
        p->vx *= (1.0f - 0.5f * fr);
        p->vy *= (1.0f - 0.5f * fr);
    }
}

static void bounds_one(MatP *p, float e, float fr) {
    if (M.wrap) {
        /* float rounding: (tiny negative) + w can round to exactly w, so
           re-check after the add and step to the largest float below w.
           Without this a particle can sit at x == w for one step, which
           breaks the [0,w) invariant (wall_at/cell_of see it as outside). */
        float w = (float)M.w, h = (float)M.h;
        if (p->x < 0.0f) {
            p->x += w;
            if (p->x >= w) p->x = nextafterf(w, 0.0f);
        } else if (p->x >= w) p->x -= w;
        if (p->y < 0.0f) {
            p->y += h;
            if (p->y >= h) p->y = nextafterf(h, 0.0f);
        } else if (p->y >= h) p->y -= h;
        if (wall_at(p->x, p->y)) resolve_wall(p, e, fr);
        return;
    }
    float r = p->rad;
    if (p->x < r) {
        p->x = r;
        if (M.bounce) { p->vx = fabsf(p->vx) * e; p->vy *= (1.0f - 0.5f * fr); }
        else p->vx = 0.0f;
    }
    if (p->x > (float)M.w - r) {
        p->x = (float)M.w - r;
        if (M.bounce) { p->vx = -fabsf(p->vx) * e; p->vy *= (1.0f - 0.5f * fr); }
        else p->vx = 0.0f;
    }
    if (p->y < r) {
        p->y = r;
        if (M.bounce) { p->vy = fabsf(p->vy) * e; p->vx *= (1.0f - 0.5f * fr); }
        else p->vy = 0.0f;
    }
    if (p->y > (float)M.h - r) {
        p->y = (float)M.h - r;
        if (M.bounce) { p->vy = -fabsf(p->vy) * e; p->vx *= (1.0f - 0.5f * fr); }
        else p->vy = 0.0f;
    }
    if (wall_at(p->x, p->y)) resolve_wall(p, e, fr);
}

static void integrate_and_bounds(void) {
    const float e = restitution_e();
    const float fr = friction_mu();
    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        M.px[i] = p->x;
        M.py[i] = p->y;
        if (M.gravity) p->vy += GRAVITY_G * DT;
        float sp = sqrtf(p->vx * p->vx + p->vy * p->vy);
        int sub = 1 + (int)(sp * DT);
        if (sub > 8) sub = 8;
        float sdt = DT / (float)sub;
        for (int k = 0; k < sub; k++) {
            p->x += p->vx * sdt;
            p->y += p->vy * sdt;
            bounds_one(p, e, fr);
        }
        speed_clamp(p);
        if (!finite_particle(p)) {
            p->x = (float)M.w * 0.5f;
            p->y = (float)M.h * 0.5f;
            p->vx = 0.0f; p->vy = 0.0f;
            p->mass = (float)M.mass_scale / 100.0f;
            if (p->mass < 0.02f) p->mass = 0.02f;
            p->inv_mass = 1.0f / p->mass;
            p->rad = 0.42f;
            p->charge = 0.0f;
            M.px[i] = p->x; M.py[i] = p->y;
        }
    }
}

static void thermal(void) {
    float vt = thermal_speed();
    if (vt <= 0.5f) return;
    float jitter = 0.010f + 0.045f * ((float)M.heat / 200.0f);
    double sum = 0.0;
    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        float sp2 = p->vx * p->vx + p->vy * p->vy;
        sum += sqrt((double)sp2);
        /* temperature is heading diffusion: it random-walks the direction
           without changing the speed, so motion is agitated but never
           damped toward zero (the owner's persistence requirement).     */
        float ang = (rng_f(&M.rng) - 0.5f) * 2.0f * jitter;
        float a2 = ang * ang;
        float ca = 1.0f - 0.5f * a2;
        float sa = ang - ang * a2 * 0.16666667f;
        float nvx = p->vx * ca - p->vy * sa;
        float nvy = p->vx * sa + p->vy * ca;
        p->vx = nvx; p->vy = nvy;
    }
    if (M.count == 0) return;
    float mean = (float)(sum / (double)M.count);
    if (mean < 0.05f) {
        /* frozen world: seed thermal motion instead of scaling zero */
        for (int i = 0; i < M.count; i++) {
            float ax, ay;
            rand_dir(&ax, &ay);
            float s2 = vt * rng_range(&M.rng, 0.6f, 1.4f);
            M.p[i].vx = ax * s2;
            M.p[i].vy = ay * s2;
        }
        return;
    }
    if (mean < vt) {
        /* thermal bath: if the kinetic temperature falls below the set
           point (dissipation by collisions/walls) scale the ensemble up
           gently.  Nothing is ever damped: a cluster faster than the set
           point keeps its motion, which is what persistence means here. */
        float ratio = vt / (mean > 1e-3f ? mean : 1e-3f);
        float scale = 1.0f + (ratio - 1.0f) * 0.12f;
        if (scale > 1.35f) scale = 1.35f;
        if (scale > 1.0001f) {
            for (int i = 0; i < M.count; i++) {
                M.p[i].vx *= scale;
                M.p[i].vy *= scale;
                /* the thermostat runs after integrate_and_bounds(), so
                   without this clamp its ensemble rescale can push a
                   VMAX particle past the documented 120 u/s envelope */
                speed_clamp(&M.p[i]);
            }
        }
    }
}

static void matter_step_prof(void);

void matter_step(void) {
    if (!g_ready) return;
    /* keep the profiled step out of the interactive hot path: one
       predictable branch, then the clean loop (the phase profiler used
       to add six branches and clock reads to every step). */
    if (g_prof_on) { matter_step_prof(); return; }
    if (M.mass_scale != M.mass_scale_cur) {
        float ratio = (float)M.mass_scale / (float)M.mass_scale_cur;
        for (int i = 0; i < M.count; i++) {
            MatP *p = &M.p[i];
            p->mass *= ratio;
            if (p->mass < 0.02f) p->mass = 0.02f;
            p->inv_mass = 1.0f / p->mass;
        }
        M.mass_scale_cur = M.mass_scale;
    }
    if (M.freeze) {
        for (int i = 0; i < M.count; i++) M.p[i].vx = M.p[i].vy = 0.0f;
        M.step_acc += 1.0;
        return;
    }
    if (M.count == 0) {
        M.step_acc += 1.0;
        return;
    }
    build_grid();
#if MAT_ENABLE_THREADS
    if (!block_parallel_step()) {
        if (!pair_parallel_step()) pair_forces();
    }
#else
    pair_forces();
#endif
    bond_forces();
    integrate_and_bounds();
    thermal();
    if (M.bonds) {                        /* nucleation / melting */
        build_grid();
        dynamic_bonds();
    }
    M.step_acc += 1.0;
}

static void matter_step_prof(void) {
    double t_step0 = perf_now_ms();
    double t0 = t_step0;
    g_prof.steps++;
    if (M.mass_scale != M.mass_scale_cur) {
        float ratio = (float)M.mass_scale / (float)M.mass_scale_cur;
        for (int i = 0; i < M.count; i++) {
            MatP *p = &M.p[i];
            p->mass *= ratio;
            if (p->mass < 0.02f) p->mass = 0.02f;
            p->inv_mass = 1.0f / p->mass;
        }
        M.mass_scale_cur = M.mass_scale;
    }
    if (M.freeze) {
        for (int i = 0; i < M.count; i++) M.p[i].vx = M.p[i].vy = 0.0f;
        M.step_acc += 1.0;
        g_prof.step_ms += perf_now_ms() - t_step0;
        return;
    }
    if (M.count == 0) {
        M.step_acc += 1.0;
        g_prof.step_ms += perf_now_ms() - t_step0;
        return;
    }
    double t1 = 0.0;
    build_grid();
    t1 = perf_now_ms(); g_prof.grid_ms += t1 - t0; t0 = t1;
#if MAT_ENABLE_THREADS
    if (!block_parallel_step()) {
        if (!pair_parallel_step()) pair_forces();
    }
#else
    pair_forces();
#endif
    t1 = perf_now_ms(); g_prof.pair_ms += t1 - t0; t0 = t1;
    bond_forces();
    t1 = perf_now_ms(); g_prof.bond_ms += t1 - t0; t0 = t1;
    integrate_and_bounds();
    t1 = perf_now_ms(); g_prof.integrate_ms += t1 - t0; t0 = t1;
    thermal();
    t1 = perf_now_ms(); g_prof.thermal_ms += t1 - t0; t0 = t1;
    if (M.bonds) {                        /* nucleation / melting */
        build_grid();
        dynamic_bonds();
    }
    t1 = perf_now_ms(); g_prof.dynbond_ms += t1 - t0;
    M.step_acc += 1.0;
    g_prof.step_ms += t1 - t_step0;
}

/* ------------------------------------------------------------------ */
/* stats                                                              */
/* ------------------------------------------------------------------ */
void matter_stats_tick(float dt) {
    static float acc = 0.0f;
    static double last_steps = 0.0, steps = 0.0;
    acc += dt;
    steps += M.step_acc - last_steps;
    last_steps = M.step_acc;
    if (acc < 0.25f) return;
    M.steps_per_sec = (float)(steps / (double)acc);
    acc = 0.0f;
    steps = 0.0;

    double sp = 0.0;
    for (int i = 0; i < M.count; i++)
        sp += sqrt((double)M.p[i].vx * M.p[i].vx + (double)M.p[i].vy * M.p[i].vy);
    M.avg_speed = M.count ? (float)(sp / M.count) : 0.0f;
    trace_push(&M.speed_trace, M.avg_speed);

    /* order parameters: how much of the sample is welded into a lattice */
    int coord3 = 0, degsum = 0;
    for (int i = 0; i < M.count; i++) {
        degsum += M.bdeg[i];
        if (M.bdeg[i] >= 3) coord3++;
    }
    M.crystallinity = M.count ? (float)coord3 / (float)M.count : 0.0f;
    M.mean_coord = M.count ? (float)degsum / (float)M.count : 0.0f;
    if (M.crystallinity > 0.55f)      M.phase = 3;   /* solid   */
    else if (M.crystallinity > 0.22f) M.phase = 2;   /* gel     */
    else if (M.mean_coord > 0.35f)    M.phase = 1;   /* liquid  */
    else                              M.phase = 0;   /* gas     */

    double strain = 0.0;
    int nb = 0;
    for (int id = 0; id < M.nbond; id++) {
        MatBond *bd = &M.bond[id];
        MatP *a = &M.p[bd->a];
        MatP *b = &M.p[bd->b];
        float dx = b->x - a->x, dy = b->y - a->y;
        float d = sqrtf(dx * dx + dy * dy);
        float r = bd->rest > 0.01f ? bd->rest : 0.01f;
        strain += fabs((double)d - r) / r;
        nb++;
    }
    M.avg_bond_strain = nb ? (float)(strain / nb) : 0.0f;
}

int matter_count(void) { return M.count; }
int matter_bond_count(void) { return M.nbond; }
int matter_cap(void) { return M.cap; }

/* ------------------------------------------------------------------ */
/* wall texture                                                       */
/* ------------------------------------------------------------------ */
static void wall_rebuild(void) {
    const Palette *p = pal();
    Color base = (Color){ (uint8_t)clampi(p->line.r + 26, 0, 255),
                          (uint8_t)clampi(p->line.g + 26, 0, 255),
                          (uint8_t)clampi(p->line.b + 26, 0, 255), 255 };
    uint8_t *d = M.wall_canvas;
    for (int i = 0; i < WC; i++) {
        if (M.wall[i]) { d[0] = base.r; d[1] = base.g; d[2] = base.b; d[3] = 255; }
        else { d[0] = 0; d[1] = 0; d[2] = 0; d[3] = 0; }
        d += 4;
    }
    if (!M.wall_tex.id) {
        Image img = { 0 };
        img.data = M.wall_canvas;
        img.width = M.wall_w;
        img.height = M.wall_h;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        img.mipmaps = 1;
        M.wall_tex = LoadTextureFromImage(img);
        SetTextureFilter(M.wall_tex, TEXTURE_FILTER_POINT);
    } else {
        UpdateTexture(M.wall_tex, M.wall_canvas);
    }
    M.wall_dirty = false;
}

/* ------------------------------------------------------------------ */
/* ink canvas                                                         */
/* ------------------------------------------------------------------ */
/* The old fade was 3 multiplies/shifts and 3 compares per pixel per
   frame (~1.3 M pixels at LARGE).  A 256-entry lookup table is exact
   for the same integer formula (v - v/16 - (v>0)), fits in L1 and turns
   the inner loop into three loads + three stores.                      */
static uint8_t g_fade_lut[256];
static bool g_fade_ready = false;

static void fade_lut_init(void) {
    if (g_fade_ready) return;
    for (int v = 0; v < 256; v++) {
        int r = v - (v >> 4) - (v > 0);
        g_fade_lut[v] = (uint8_t)(r < 0 ? 0 : r);
    }
    g_fade_ready = true;
}

static inline void canvas_put(uint8_t *e, int w, Color c) {
    /* a weight <= 0 means "no ink": the SOFT style's falloff reaches it at
       psize 3-4, and a negative weight would wrap the byte to a white ring */
    if (w <= 0) return;
    int half = w >> 1;
    int v0 = e[0] + ((c.r * w) >> 8) + half;
    int v1 = e[1] + ((c.g * w) >> 8) + half;
    int v2 = e[2] + ((c.b * w) >> 8) + half;
    e[0] = (uint8_t)(v0 > 255 ? 255 : v0);
    e[1] = (uint8_t)(v1 > 255 ? 255 : v1);
    e[2] = (uint8_t)(v2 > 255 ? 255 : v2);
    e[3] = 255;
}

static void canvas_add(int x, int y, int w, Color c) {
    if (x < 1 || y < 1 || x >= M.w - 1 || y >= M.h - 1) return;
    canvas_put(M.canvas + ((size_t)y * M.w + x) * 4, w, c);
}

static void canvas_fade(void) {
    if (M.freeze) {
        for (int y = 0; y < M.h; y++)
            memset(M.canvas + (size_t)y * M.w * 4, 0, (size_t)M.w * 4);
        return;
    }
    const uint8_t *lut = g_fade_lut;
    for (int y = 0; y < M.h; y++) {
        uint8_t *c = M.canvas + (size_t)y * M.w * 4;
        int x = 0;
        for (; x + 3 < M.w; x += 4, c += 16) {
            c[0] = lut[c[0]];  c[1] = lut[c[1]];  c[2] = lut[c[2]];
            c[4] = lut[c[4]];  c[5] = lut[c[5]];  c[6] = lut[c[6]];
            c[8] = lut[c[8]];  c[9] = lut[c[9]];  c[10] = lut[c[10]];
            c[12] = lut[c[12]]; c[13] = lut[c[13]]; c[14] = lut[c[14]];
        }
        for (; x < M.w; x++, c += 4) {
            c[0] = lut[c[0]]; c[1] = lut[c[1]]; c[2] = lut[c[2]];
        }
    }
}

static void canvas_splat(void) {
    int ps = clampi(M.psize, 1, 4);
    int ink = 64 / (ps * ps);
    int inkr = 30 / (ps * ps);
    int inks = 12 / ps;
    Color cpos = pal_charge(1.0f);
    Color cneg = pal_charge(-1.0f);

    /* default look: a 5-tap cross.  One bounds check and direct pointer
       stores instead of five canvas_add() calls per particle. */
    if (M.style == MAT_STYLE_DOTS && ps == 1) {
        for (int i = 0; i < M.count; i++) {
            MatP *p = &M.p[i];
            int x = (int)p->x, y = (int)p->y;
            if (x < 1 || y < 1 || x >= M.w - 1 || y >= M.h - 1) continue;
            Color c = p->charge >= 0.0f ? cpos : cneg;
            uint8_t *e = M.canvas + ((size_t)y * M.w + x) * 4;
            canvas_put(e, inks, c);
            canvas_put(e - 4, 4, c);
            canvas_put(e + 4, 4, c);
            canvas_put(e - (size_t)M.w * 4, 4, c);
            canvas_put(e + (size_t)M.w * 4, 4, c);
        }
        return;
    }

    for (int i = 0; i < M.count; i++) {
        MatP *p = &M.p[i];
        int x = (int)p->x, y = (int)p->y;
        if (x < 1 || y < 1 || x >= M.w - 1 || y >= M.h - 1) continue;
        Color c = p->charge >= 0.0f ? cpos : cneg;
        switch (M.style) {
            case MAT_STYLE_SQUARES: {
                for (int oy = 0; oy < ps; oy++)
                    for (int ox = 0; ox < ps; ox++)
                        canvas_add(x + ox, y + oy, ink, c);
                break;
            }
            case MAT_STYLE_RINGS: {
                int rad = ps + 1;
                for (int oy = -rad; oy <= rad; oy++)
                    for (int ox = -rad; ox <= rad; ox++) {
                        int dd = ox * ox + oy * oy;
                        if (dd > rad * rad || dd < (rad - 1) * (rad - 1)) continue;
                        canvas_add(x + ox, y + oy, inkr, c);
                    }
                canvas_add(x, y, 20, c);
                break;
            }
            case MAT_STYLE_SOFT: {
                int rad = ps;
                for (int oy = -rad; oy <= rad; oy++)
                    for (int ox = -rad; ox <= rad; ox++) {
                        int dd = ox * ox + oy * oy;
                        if (dd > rad * rad) continue;
                        canvas_add(x + ox, y + oy, 26 - dd * 3, c);
                    }
                break;
            }
            default: {
                canvas_add(x, y, inks, c);
                canvas_add(x - 1, y, 4, c);
                canvas_add(x + 1, y, 4, c);
                canvas_add(x, y - 1, 4, c);
                canvas_add(x, y + 1, 4, c);
                break;
            }
        }
    }
}

static void matter_paint_canvas(void) {
    canvas_ensure();
    if (!M.canvas) return;
    fade_lut_init();
    double t0 = g_dprof_on ? perf_now_ms() : 0.0;
    canvas_fade();
    double t1 = g_dprof_on ? perf_now_ms() : 0.0;
    canvas_splat();
    double t2 = g_dprof_on ? perf_now_ms() : 0.0;

    if (!M.tex.id || M.tex.width != M.w || M.tex.height != M.h) {
        if (M.tex.id) UnloadTexture(M.tex);
        Image img = { 0 };
        img.data = M.canvas;
        img.width = M.w;
        img.height = M.h;
        img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
        img.mipmaps = 1;
        M.tex = LoadTextureFromImage(img);
        M.tex_filter = -1;
    } else {
        UpdateTexture(M.tex, M.canvas);
    }
    if (g_dprof_on) {
        double t3 = perf_now_ms();
        g_dprof.fade_ms += t1 - t0;
        g_dprof.splat_ms += t2 - t1;
        g_dprof.upload_ms += t3 - t2;
    }
}

static void set_canvas_filter(int f) {
    if (M.tex_filter != f) {
        SetTextureFilter(M.tex, f);
        M.tex_filter = f;
    }
}

/* ------------------------------------------------------------------ */
/* render                                                             */
/* ------------------------------------------------------------------ */
/* FAST LOD at high counts: instead of a full-canvas fade + texture
   upload + bloom, emit every particle as a coloured quad into one
   raylib immediate-mode batch (a single draw call).  The persistent ink
   trails are not updated in this mode, so it is only used for FAST at
   more than 16 000 particles, where the frame budget matters more than
   the trail look.  EXACT and every world at or below 16 k keep the full
   ink/bloom path.                                                      */
static void draw_particles_batch(const Cam *cam) {
    int n = M.count;
    if (n <= 0) return;
    Color cpos = pal_charge(1.0f);
    Color cneg = pal_charge(-1.0f);
    float zoom = cam->zoom > 0.01f ? cam->zoom : 0.01f;
    float base = 1.4f + 0.35f * (float)clampi(M.psize, 1, 4);
    /* one raylib immediate-mode batch: DrawRectangleV accumulates into the
       shared vertex buffer, so the whole world is emitted with only a few
       internal draw calls (one per 8 k vertices) and no per-particle draw
       call.  Used only for the FAST >16 k LOD, where the persistent ink
       trails are traded for headroom. */
    BeginBlendMode(BLEND_ADDITIVE);
    for (int i = 0; i < n; i++) {
        const MatP *p = &M.p[i];
        Vector2 s = cam_to_screen(cam, p->x, p->y);
        float r = fmaxf(1.3f, (p->rad + 0.15f) * zoom * base);
        if (s.x < -r || s.y < -r || s.x > cam->vw + r || s.y > cam->vh + r) continue;
        Color c = p->charge >= 0.0f ? cpos : cneg;
        c.a = 190;
        DrawRectangleV((Vector2){ s.x - r, s.y - r },
                       (Vector2){ r * 2.0f, r * 2.0f }, c);
    }
    EndBlendMode();
}

static void draw_bonds(const Cam *cam) {    if (!M.bonds || M.nbond == 0) return;
    Color c = pal()->accent2;
    int drawn = 0;
    rlBegin(RL_LINES);
    for (int id = 0; id < M.nbond && drawn < 32000; id++) {
        MatBond *bd = &M.bond[id];
        MatP *a = &M.p[bd->a];
        MatP *b = &M.p[bd->b];
        Vector2 sa = cam_to_screen(cam, a->x, a->y);
        Vector2 sb = cam_to_screen(cam, b->x, b->y);
        if ((sa.x < -8 && sb.x < -8) || (sa.x > cam->vw + 8 && sb.x > cam->vw + 8)) continue;
        if ((sa.y < -8 && sb.y < -8) || (sa.y > cam->vh + 8 && sb.y > cam->vh + 8)) continue;
        float dx = b->x - a->x, dy = b->y - a->y;
        float d = sqrtf(dx * dx + dy * dy);
        float rr = bd->rest > 0.01f ? bd->rest : 0.01f;
        float strain = fabsf(d - rr) / rr;
        int al = (int)(22.0f + strain * 90.0f);
        if (al > 130) al = 130;
        if (al < 20) al = 20;
        rlColor4ub(c.r, c.g, c.b, (unsigned char)al);
        rlVertex2f(sa.x, sa.y);
        rlVertex2f(sb.x, sb.y);
        drawn++;
    }
    rlEnd();
}

/* World-space reach of the active brush tool, shared by the cursor ring and
   (by construction) the input radii in matter_handle_input(): wall paint and
   erase act at fmax(2, 2*brush) and fmax(4, 2*brush), while a pour always
   scatters within ~2.4 units and the brush only changes how much it emits. */
static float brush_reach_world(bool wall, bool erase) {
    if (wall)  return fmaxf(2.0f, (float)M.brush * 2.0f);
    if (erase) return fmaxf(4.0f, (float)M.brush * 2.0f);
    return 2.8f;
}

/* One ERASE dab.  The target decides whether particles, wall cells or both
   are removed; the reach is identical in every case so the cursor ring
   never lies about the area being edited. */
static void erase_dab_at(float wx, float wy) {
    float reach = brush_reach_world(false, true);
    if (g_erase_target != MAT_ERASE_WALLS) matter_erase_at(wx, wy, reach);
    if (g_erase_target != MAT_ERASE_PARTICLES) matter_erase_walls_at(wx, wy, reach);
}

/* One brush dab through the same three actions the drag path uses.  The
   tool state, the modifier override and the reach all live here so the
   mouse, the touch drag, the screenshot tour and --tooltest cannot drift
   apart. */
void matter_apply_tool_at(float wx, float wy, bool ctrl, bool shift) {
    switch (effective_tool(ctrl, shift)) {
        case MAT_TOOL_WALL:
            matter_paint_wall(wx, wy, brush_reach_world(true, false));
            break;
        case MAT_TOOL_ERASE:
            erase_dab_at(wx, wy);
            break;
        case MAT_TOOL_POUR:
        default:
            spawn_at(wx, wy, 1 + M.brush * M.brush / 8);
            break;
    }
}

int matter_tool(void) { return g_tool; }
void matter_set_tool(int tool) {
    int t = clampi(tool, 0, MAT_TOOL_COUNT - 1);
    if (t != g_tool) {
#if defined(__ANDROID__)
        __android_log_print(ANDROID_LOG_INFO, "MATTER", "android tool: %s",
                            matter_tool_name(t));
#endif
        g_tool = t;
    }
}
void matter_tool_cycle(void) {
    g_tool = (g_tool + 1) % MAT_TOOL_COUNT;
#if defined(__ANDROID__)
    __android_log_print(ANDROID_LOG_INFO, "MATTER", "android tool: %s",
                        matter_tool_name(g_tool));
#endif
}
const char *matter_tool_name(int tool) {
    static const char *N[MAT_TOOL_COUNT] = { "POUR", "WALL", "ERASE" };
    return N[clampi(tool, 0, MAT_TOOL_COUNT - 1)];
}

static void draw_brush_cursor(const Cam *cam) {
    if (g_ui_capture || !IsWindowReady()) return;
#if defined(__ANDROID__)
    /* a phone has no hover: only show the reach ring while a finger is
       actually on the glass, so the last touch does not leave a ring */
    if (ui_ptr_touch_count() == 0) return;
#endif
    Vector2 mp = ui_mouse();
    Vector2 tl = cam_to_screen(cam, 0.0f, 0.0f);
    Rectangle dst = { tl.x, tl.y, (float)M.w * cam->zoom, (float)M.h * cam->zoom };
    if (!CheckCollisionPointRec(mp, dst)) return;
    Vector2 wp = cam_from_screen(cam, mp);
    bool ctrl  = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    int tool = effective_tool(ctrl, shift);
    bool wall  = tool == MAT_TOOL_WALL;
    bool erase = tool == MAT_TOOL_ERASE;
    Color c;
    if (wall)       c = (Color){ 120, 235, 200, 200 };
    else if (erase) c = (Color){ 255, 120, 110, 200 };
    else            c = (Color){ 255, 220, 140, 150 };
    /* the ring is the real reach in world units: a 64-unit brush paints/
       erases a 128-unit hole, so a fixed 10/14 px circle would lie */
    float rad = fmaxf(6.0f, brush_reach_world(wall, erase) * cam->zoom);
    Vector2 s = cam_to_screen(cam, wp.x, wp.y);
    DrawCircleLinesV(s, rad, c);
    DrawCircleV(s, 1.5f, c);
}

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
/* The web build renders the world into a reduced offscreen target and the
   UI/HUD at canvas native resolution.  The cursor is screen-space UI (it
   reads ui_mouse() in canvas pixels), so main.c draws it on the UI layer
   with the full-resolution camera after the world blit.  Android draws
   one canvas pixel per screen pixel, so matter_draw() already draws it -
   the export exists only so the shared header is honest. */
void matter_draw_cursor(const Cam *cam) { draw_brush_cursor(cam); }
#endif

void matter_draw(const Cam *cam) {
    double td0 = g_dprof_on ? perf_now_ms() : 0.0;
    Vector2 tl = cam_to_screen(cam, 0, 0);
    Rectangle src = { 0, 0, (float)M.w, (float)M.h };
    Rectangle dst = { tl.x, tl.y, (float)M.w * cam->zoom, (float)M.h * cam->zoom };

    DrawRectangleGradientV((int)dst.x, (int)dst.y, (int)dst.width, (int)dst.height,
                           pal()->bg, pal()->bg2);

    /* quality LOD: FAST above 16k particles uses the one-draw-call quad
       batch instead of the ink canvas + bloom (see draw_particles_batch).
       On web the LOW/MINIMUM quality rungs force the same batch at any
       count: it removes the per-frame ink paint and 2.4 MB upload. */
    int lod = (M.accuracy == MAT_ACC_FAST && M.count > 16000) ? 1 : 0;
#if defined(__EMSCRIPTEN__)
    if (g_web_qlevel >= 2) lod = 1;
#endif
    static int prev_lod = 0;
    if (lod != prev_lod) {
        if (M.canvas) memset(M.canvas, 0, canvas_bytes());
        prev_lod = lod;
    }
    M.render_lod = lod;

    if (!lod) matter_paint_canvas();
    double tw0 = g_dprof_on ? perf_now_ms() : 0.0;
    if (M.wall_dirty || !M.wall_tex.id) wall_rebuild();
    double tw1 = g_dprof_on ? perf_now_ms() : 0.0;

    Rectangle wsrc = { 0, 0, (float)(M.w / 2), (float)(M.h / 2) };
    DrawTexturePro(M.wall_tex, wsrc, dst, (Vector2){ 0, 0 }, 0.0f, WHITE);

    double tb0 = g_dprof_on ? perf_now_ms() : 0.0;
    double tl0 = tb0;
    if (lod) {
        draw_particles_batch(cam);
    } else {
        set_canvas_filter(M.pglow <= 0 ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
        BeginBlendMode(BLEND_ADDITIVE);
        DrawTexturePro(M.tex, src, dst, (Vector2){ 0, 0 }, 0.0f, WHITE);
        EndBlendMode();

        /* The bloom is a soft halo: refreshing its downsample every second
           frame is visually identical at 60 fps and halves its CPU/upload
           cost.  The first two frames always update so screenshots taken
           right after startup are complete. */
        static unsigned long draw_seq = 0;
        draw_seq++;
        unsigned char balpha = fx_bloom_alpha(M.pglow);
#if defined(__EMSCRIPTEN__)
        if (g_web_qlevel >= 1) balpha = 0;   /* quality: bloom off from MEDIUM */
#endif
        if (balpha > 0) {
            if (draw_seq < 3 || (draw_seq & 1UL) == 0)
                fx_bloom_upload_stride(M.canvas, M.w, M.h, M.w);
            fx_bloom_draw(dst, balpha);
        }
    }
    double tb1 = g_dprof_on ? perf_now_ms() : 0.0;

    double tbo0 = g_dprof_on ? perf_now_ms() : 0.0;
    draw_bonds(cam);
    double tbo1 = g_dprof_on ? perf_now_ms() : 0.0;
    DrawRectangleLinesEx(dst, 1.0f, (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 90 });
#if !defined(__EMSCRIPTEN__)
    /* web: main.c draws the cursor on the native-resolution UI layer */
    draw_brush_cursor(cam);
#endif

    if (g_dprof_on) {
        g_dprof.wall_ms += tw1 - tw0;
        g_dprof.bonds_ms += tbo1 - tbo0;
        if (lod) g_dprof.lod_ms += tb1 - tl0;
        else     g_dprof.bloom_ms += tb1 - tb0;
        g_dprof.draw_ms += perf_now_ms() - td0;
        g_dprof.frames++;
    }
}

/* ------------------------------------------------------------------ */
/* parameter table + panel measurement/drawing                        */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *label;
    const char *desc;   /* read by the menu guide (matter_param_info) */
    int *value;
    int vmin, vmax, step;
    int fmt;      /* 0 = int, 1 = percent, 2 = u/s, 3 = x100 */
} ParamDef;

static const ParamDef PARAMS[MATP_COUNT] = {
    { "MASS SCALE",
      "Scales every particle's mass live. Heavy matter shrugs off the same "
      "impulse; light matter is thrown further. Mass is fixed at spawn from "
      "particle size, so this rescales the whole ensemble at once.",
      &M.mass_scale,     10, 400, 2, 3 },
    { "CHARGE",
      "Electrostatic strength. Like charges repel and opposite charges "
      "attract, with a smooth cutoff at 2.4 world units. At 0 the plasma is "
      "neutral and only contact, pressure and cohesion act.",
      &M.charge_str,      0, 200, 1, 0 },
    { "BOND STIFFNESS",
      "Spring constant of the bond network. High values make welded matter "
      "rigid and snappy; low values make it rubbery. Bonds still snap when "
      "stretched past four rest lengths.",
      &M.bond_stiff,      0, 200, 1, 0 },
    { "PRESSURE",
      "Soft density repulsion just outside contact. It stops a packed cloud "
      "collapsing to a point and gives the fluid its incompressible feel; too "
      "high and the world pushes itself apart.",
      &M.pressure,        0, 200, 1, 0 },
    { "COHESION",
      "Surface-tension attraction just beyond contact. It holds droplets and "
      "strands together instead of letting them boil off. CLOT is balanced "
      "against pressure.",
      &M.cohesion,        0, 200, 1, 0 },
    { "RESTITUTION",
      "Fraction of approach speed returned by a collision. 100% is a rubber "
      "ball, 0% is putty. Applies to particle-particle and particle-wall "
      "contacts.",
      &M.restitution,     0, 100, 1, 1 },
    { "FRICTION",
      "Cap on the tangential collision impulse, as a fraction of the normal "
      "impulse. Low friction slides, high friction grips and spins clusters "
      "up.",
      &M.friction,        0, 100, 1, 1 },
    { "TEMPERATURE",
      "A thermal set point, not a drag. It random-walks headings and gently "
      "re-energises an ensemble below 0.2 x value u/s. Nothing is damped to "
      "zero; 0 switches the thermostat off.",
      &M.heat,            0, 200, 1, 0 },
    { "EMIT SPEED",
      "Launch speed of particles poured by the brush, and the initial motion "
      "of a new preset. The 120 u/s cap matches the swept-collision limit.",
      &M.emit_speed,      0, 120, 2, 2 },
    { "GLOW",
      "Bloom strength over the persistent ink canvas. 0 is perfectly crisp "
      "with point filtering; 26% is the soft default. The curve starts at "
      "zero so low settings stay clean.",
      &M.pglow,           0, 100, 1, 1 },
    { "TIME SCALE",
      "Simulation steps per rendered frame, 1-400%. The step stays 1/60 s, "
      "so this changes how fast the world runs, not the physics. The RATE "
      "slider in the bottom bar is the same value.",
      &M.timescale,       1, 400, 2, 1 },
    { "BRUSH SIZE",
      "Reach of wall paint, erase and blast in world units, and how much "
      "matter one pour emits. The bracket keys step it; the ring under the "
      "pointer shows the paint/erase reach (a pour scatters ~2.4 units).",
      &M.brush,           1,  64, 1, 0 },
};

static const Color PARAM_COLORS[MATP_COUNT] = {
    /* turn-50: blue/violet against warm hues - never red against green.
       Every slider also carries its name and numeric value, so colour is
       only a secondary cue (mild red-green colour-blind owner). */
    { 255, 204, 132, 255 },   /* mass         - warm gold     */
    { 126, 196, 255, 255 },   /* charge       - sky blue      */
    { 176, 166, 255, 255 },   /* bond         - violet        */
    { 255, 174, 126, 255 },   /* pressure     - warm coral    */
    { 118, 220, 244, 255 },   /* cohesion     - cyan          */
    { 255, 226, 138, 255 },   /* restitution  - pale gold     */
    { 164, 180, 255, 255 },   /* friction     - periwinkle    */
    { 255, 152, 168, 255 },   /* temperature  - rose          */
    { 128, 228, 226, 255 },   /* emit speed   - aqua          */
    { 246, 232, 178, 255 },   /* glow         - parchment     */
    { 196, 174, 255, 255 },   /* time scale   - violet        */
    { 255, 160, 224, 255 },   /* brush        - pink          */
};

static void param_valtext(int i, char *buf, size_t n) {
    int v = *PARAMS[i].value;
    switch (PARAMS[i].fmt) {
        case 1: snprintf(buf, n, "%d%%", v); break;
        case 2: snprintf(buf, n, "%d u/s", v); break;
        case 3: snprintf(buf, n, "%.2fx", (double)((float)v / 100.0f)); break;
        default: snprintf(buf, n, "%d", v); break;
    }
}

int matter_param_count(void) { return MATP_COUNT; }

uint32_t matter_param_signature(void) {
    uint32_t sig = 2166136261u;
    for (int i = 0; i < MATP_COUNT; i++) {
        sig ^= (uint32_t)(*PARAMS[i].value + 1009);
        sig *= 16777619u;
    }
    return sig;
}

bool matter_param_info(int index, MatParamInfo *out) {
    if (!out || index < 0 || index >= MATP_COUNT) return false;
    const ParamDef *p = &PARAMS[index];
    memset(out, 0, sizeof(*out));
    out->label = p->label;
    out->desc = p->desc;
    out->value = *p->value;
    out->vmin = p->vmin;
    out->vmax = p->vmax;
    out->step = p->step;
    out->fmt = p->fmt;
    param_valtext(index, out->value_text, sizeof(out->value_text));
    switch (p->fmt) {
        case 1: snprintf(out->range_text, sizeof(out->range_text), "%d-%d%%", p->vmin, p->vmax); break;
        case 2: snprintf(out->range_text, sizeof(out->range_text), "%d-%d u/s", p->vmin, p->vmax); break;
        case 3: snprintf(out->range_text, sizeof(out->range_text), "%.2f-%.2fx",
                         (double)((float)p->vmin / 100.0f), (double)((float)p->vmax / 100.0f)); break;
        default: snprintf(out->range_text, sizeof(out->range_text), "%d-%d", p->vmin, p->vmax); break;
    }
    return true;
}

#if defined(__ANDROID__)
/* =====================================================================
   Touch sheets: DATA / PHYSICS / WORLD contents at phone scale
   ---------------------------------------------------------------------
   main.c owns the sheet (dim backdrop, rounded full-height surface,
   header, CLOSE target, scrolling and momentum).  These routines fill the
   content rectangle it hands over.  Sizes are in design pixels multiplied
   by ui_s(), which the mobile fit rule sets to ~2.4-3.0: a 64 px row is
   55-65 dp on the 420 dpi reference device, body text is 15-16 dp, and
   every slider uses its whole row as the hit area.
   ===================================================================== */
#define MM_PHYS_ROW   64.0f   /* design px, at ui_s 2.6-2.9 ~= 58-66 dp */
#define MM_BTN_H      52.0f
#define MM_GAP         8.0f
#define MM_TOP_PAD     6.0f

static float mm_s(void) { return ui_s(); }

/* At 145 % the slider labels + headline value no longer fit three across on
   either 2400x1080 or 2272x1080.  The grid drops to two columns, which keeps
   the whole label/value pair inside its cell; the sheet already scrolls. */
static int mm_phys_cols(void) {
    return ui_s() > 3.45f ? 2 : 3;
}
/* content is painted without a scissor (the render-texture scissor is
   unreliable on this build), so only fully visible rows are drawn/hit -
   a half-scrolled row disappears instead of bleeding into the header */
static bool mm_full(Rectangle r, Rectangle view) {
    return r.x >= view.x - 0.5f && r.x + r.width <= view.x + view.width + 0.5f &&
           r.y >= view.y - 0.5f && r.y + r.height <= view.y + view.height + 0.5f;
}
static bool mm_text_vis(Rectangle view, float y, float px) {
    return y >= view.y - 0.5f && y + px <= view.y + view.height + 0.5f;
}
static bool mm_point_in(Rectangle view, Vector2 m) {
    return CheckCollisionPointRec(m, view);
}

/* A row that touches the rows view may be drawn (the sheet repaints its
   header/footer over the overflow).  Rows whose bottom would leave the sheet
   are skipped so nothing can paint on the dim backdrop below it. */
static bool mm_row_drawable(Rectangle view, Rectangle r) {
    float s = mm_s();
    float margin = (s > 3.45f ? 12.0f : 16.0f) * s;
    float sheet_bottom = view.y + view.height + margin;
    return r.y < view.y + view.height && r.y + r.height > view.y &&
           r.y + r.height <= sheet_bottom + 0.5f;
}

static float mm_physics_base(void) {
    float s = mm_s();
    /* one label + the switch row + breathing room, then the slider grid */
    return (MM_TOP_PAD + 24.0f + MM_BTN_H + 20.0f) * s;
}

float matter_mobile_content_height(int tab) {
    float s = mm_s();
    if (tab == 1) {
        int cols = mm_phys_cols();
        int rows = (MATP_COUNT + cols - 1) / cols;
        return mm_physics_base() + (float)rows * MM_PHYS_ROW * s + 16.0f * s;
    }
    if (tab == 2) {
        if (ui_s() > 3.45f)
            return (MM_TOP_PAD + 24.0f + 2.0f * MM_BTN_H + MM_GAP +
                    20.0f + 24.0f + MM_BTN_H + 20.0f + MM_BTN_H + 18.0f) * s;
        return (MM_TOP_PAD + 24.0f + MM_BTN_H + 20.0f +
                24.0f + MM_BTN_H + 22.0f + MM_BTN_H + 12.0f) * s;
    }
    return (ui_s() > 3.45f ? 244.0f : 166.0f) * s;   /* DATA */
}

static void mm_phys_cell(int i, Rectangle view, float scroll,
                         Rectangle *out_cell) {
    float s = mm_s();
    int cols = mm_phys_cols();
    float gap = 10.0f * s;
    float colw = (view.width - gap * ((float)cols - 1.0f)) / (float)cols;
    int col = i % cols, row = i / cols;
    out_cell->x = view.x + (float)col * (colw + gap);
    out_cell->y = view.y - scroll + mm_physics_base() +
                  (float)row * MM_PHYS_ROW * s;
    out_cell->width = colw;
    out_cell->height = MM_PHYS_ROW * s - 6.0f * s;
}

static int mm_param_from_point(Rectangle view, float scroll, Vector2 m) {
    if (!CheckCollisionPointRec(m, view)) return -1;
    for (int i = 0; i < MATP_COUNT; i++) {
        Rectangle cell;
        mm_phys_cell(i, view, scroll, &cell);
        if (mm_full(cell, view) && CheckCollisionPointRec(m, cell)) return i;
    }
    return -1;
}

static void mm_set_param_from_cell(int idx, Rectangle cell, float x) {
    if (idx < 0 || idx >= MATP_COUNT) return;
    ParamDef *p = (ParamDef *)&PARAMS[idx];
    float pad = 18.0f * mm_s();
    float x0 = cell.x + pad, x1 = cell.x + cell.width - pad;
    float t = (x - x0) / fmaxf(1.0f, x1 - x0);
    t = clampf(t, 0.0f, 1.0f);
    int v = p->vmin + (int)lroundf(t * (float)(p->vmax - p->vmin));
    v = clampi(v, p->vmin, p->vmax);
    int old = *p->value;
    *p->value = v;
    M.sel = idx;
#if defined(__ANDROID__)
    if (old != v)
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
                            "android slider: %s %d -> %d", p->label, old, v);
#endif
}

/* one full-width slider row: the complete row is the hit area, the thumb is
   a real finger-sized bar and the value is shown at headline size */
static void mm_draw_slider(Rectangle cell, int idx) {
    float s = mm_s();
    ParamDef *p = (ParamDef *)&PARAMS[idx];
    char vt[32];
    param_valtext(idx, vt, sizeof(vt));

    Color accent = PARAM_COLORS[idx];
    DrawRectangleRounded(cell, 0.10f, 5,
                         (Color){ pal()->panel.r + 7, pal()->panel.g + 7,
                                  pal()->panel.b + 10, 190 });
    float tx = cell.x + 14.0f * s, tw = cell.width - 28.0f * s;
    ui_text(p->label, tx, cell.y + 7.0f * s, 14.5f * s, pal()->text);
    ui_text_r(vt, cell.x + cell.width - 14.0f * s, cell.y + 4.0f * s,
              18.0f * s, accent);

    float ty = cell.y + 44.0f * s;
    float th = 8.0f * s;
    DrawRectangleRounded((Rectangle){ tx, ty, tw, th }, 0.5f, 5,
                         (Color){ accent.r / 5, accent.g / 5, accent.b / 5, 235 });
    float t = p->vmax > p->vmin
            ? (float)(*p->value - p->vmin) / (float)(p->vmax - p->vmin) : 0.0f;
    t = clampf(t, 0.0f, 1.0f);
    if (t > 0.0f)
        DrawRectangleRounded((Rectangle){ tx, ty, tw * t, th }, 0.5f, 5, accent);
    float kx = tx + tw * t;
    DrawRectangleRounded((Rectangle){ kx - 5.0f * s, ty - 10.0f * s,
                                      10.0f * s, th + 20.0f * s },
                         0.5f, 5, M.sel == idx ? pal()->text : accent);
    DrawRectangleRoundedLines(cell, 0.10f, 5,
                              (Color){ pal()->line.r, pal()->line.g,
                                       pal()->line.b, 120 });
}

void matter_mobile_draw_physics(Rectangle view, float scroll) {
    float s = mm_s();
    static const char *toggle_names[5] = { "GRAVITY", "BONDS", "FREEZE", "WRAP", "BOUNCE" };
    bool vals[5] = { M.gravity, M.bonds, M.freeze, M.wrap, M.bounce };
    float y = view.y - scroll + MM_TOP_PAD * s;

    if (mm_text_vis(view, y, 13.0f * s))
        ui_text("SIMULATION SWITCHES", view.x, y, 14.0f * s, pal()->accent2);
    y += 24.0f * s;
    float gap = 6.0f * s;
    float bw = (view.width - gap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; i++) {
        Rectangle r = { view.x + (float)i * (bw + gap), y, bw, MM_BTN_H * s };
        if (mm_row_drawable(view, r))
            ui_button_draw(r, toggle_names[i], vals[i], pal()->accent, 15.0f * s);
    }

    for (int i = 0; i < MATP_COUNT; i++) {
        Rectangle cell;
        mm_phys_cell(i, view, scroll, &cell);
        if (mm_row_drawable(view, cell)) mm_draw_slider(cell, i);
    }
}

/* axis lock: a vertical drag belongs to the sheet's scroll, a horizontal
   drag to the slider.  The value only moves once the gesture is clearly
   horizontal, so scrolling never nudges a parameter by accident. */
static int   mm_param_press = -1;
static int   mm_param_axis = 0;          /* 0 undecided, 1 horizontal, 2 vertical */
static Vector2 mm_param_start = { 0, 0 };

void matter_mobile_input_physics(Rectangle view, float scroll) {
    float s = mm_s();
    Vector2 m = ui_mouse();
    bool pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    bool down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    bool released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);

    /* switches: tap only - a drag that starts here is a scroll and the
       switch must stay put (ui_tap_hit enforces the 12 dp / 600 ms rule) */
    float y = view.y - scroll + MM_TOP_PAD * s + 24.0f * s;
    float gap = 6.0f * s;
    float bw = (view.width - gap * 4.0f) / 5.0f;
    bool *flag[5] = { &M.gravity, &M.bonds, &M.freeze, &M.wrap, &M.bounce };
    static const char *toggle_names[5] = { "GRAVITY", "BONDS", "FREEZE", "WRAP", "BOUNCE" };
    for (int i = 0; i < 5; i++) {
        Rectangle r = { view.x + (float)i * (bw + gap), y, bw, MM_BTN_H * s };
        if (mm_full(r, view) && ui_tap_hit(r)) {
            *flag[i] = !(*flag[i]);
            if (i == 1 && M.bonds) matter_weld_bonds();
#if defined(__ANDROID__)
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                "android switch: %s %s", toggle_names[i],
                                *flag[i] ? "on" : "off");
#endif
            g_ui_capture = true;
            return;
        }
    }

    /* sliders: candidate on press, value only after a horizontal axis lock;
       a tap still jumps the value once on release */
    if (pressed) {
        int idx = mm_param_from_point(view, scroll, m);
        if (idx >= 0) {
            mm_param_press = idx;
            mm_param_axis = 0;
            mm_param_start = m;
            M.sel = idx;
            g_ui_capture = true;
            return;
        }
    }
    if (mm_param_press >= 0) {
        int ga = ui_gesture_axis();
        if (ga == UI_AXIS_HORIZONTAL)      mm_param_axis = 1;
        else if (ga == UI_AXIS_VERTICAL)   mm_param_axis = 2;
        if (mm_param_axis == 1) {
            Rectangle cell;
            mm_phys_cell(mm_param_press, view, scroll, &cell);
            mm_set_param_from_cell(mm_param_press, cell, m.x);
        }
        if (released) {
            if (mm_param_axis == 0) {
                /* clean tap: jump to the touched point exactly once */
                Rectangle cell;
                mm_phys_cell(mm_param_press, view, scroll, &cell);
                mm_set_param_from_cell(mm_param_press, cell, m.x);
            }
            mm_param_press = -1;
            mm_param_axis = 0;
        } else if (!down) {
            mm_param_press = -1;
            mm_param_axis = 0;
        }
    }
}

void matter_mobile_draw_data(Rectangle view, float scroll) {
    float s = mm_s();
    float x = view.x, w = view.width;
    const Matter *mm = &M;
    Color text = pal()->text, dim = pal()->dim;
    static const char *SZNAME[MAT_SIZE_COUNT] = { "SMALL", "MEDIUM", "LARGE" };
    static const char *PHASE[4] = { "GAS", "LIQUID", "GEL", "SOLID" };
    static const Color PHASE_COL[4] = {
        { 150, 200, 255, 255 }, { 120, 235, 210, 255 },
        { 200, 235, 120, 255 }, { 255, 170, 120, 255 }
    };
    int ph = clampi(M.phase, 0, 3);
    float y0 = view.y - scroll;

    if (s > 3.45f) {
        /* 145 % layout: two columns widen every readout line instead of
           letting the long crystallinity / rate strings run out of a third
           column.  The sheet scrolls to the speed trace. */
        float colw = (w - 24.0f * s) * 0.5f;
        float col2 = x + colw + 24.0f * s;
        float y = y0 + 2.0f * s;
        float px = 13.0f * s;

        if (mm_text_vis(view, y, px))
            ui_text("PARTICLES", x, y, px, dim);
        if (mm_text_vis(view, y + 16.0f * s, 44.0f * s))
            ui_text_r(F("%d", mm->count), x + colw, y + 16.0f * s,
                      44.0f * s, text);
        if (mm_text_vis(view, y + 62.0f * s, px))
            ui_text(F("of %d live cap", matter_cap()), x, y + 62.0f * s, px, dim);
        if (mm_text_vis(view, y + 86.0f * s, px))
            ui_text("PHASE", x, y + 86.0f * s, px, dim);
        if (mm_text_vis(view, y + 80.0f * s, 24.0f * s))
            ui_text_r(PHASE[ph], x + colw, y + 80.0f * s, 24.0f * s, PHASE_COL[ph]);
        Rectangle bar = { x, y + 110.0f * s, colw, 9.0f * s };
        if (mm_full(bar, view))
            ui_bar(bar, M.crystallinity, PHASE_COL[ph],
                   (Color){ PHASE_COL[ph].r / 6, PHASE_COL[ph].g / 6,
                            PHASE_COL[ph].b / 6, 200 });
        if (mm_text_vis(view, y + 124.0f * s, px))
            ui_text(F("crystallinity %.2f", M.crystallinity), x,
                    y + 124.0f * s, 12.5f * s, dim);
        if (mm_text_vis(view, y + 142.0f * s, px))
            ui_text(F("coordination %.2f", M.mean_coord), x,
                    y + 142.0f * s, 12.5f * s, dim);

        float px2 = 14.0f * s;
        if (mm_text_vis(view, y, px2))
            ui_text(F("physics %.0f steps/s", M.steps_per_sec), col2, y, px2, dim);
        if (mm_text_vis(view, y + 20.0f * s, px2))
            ui_text(F("world %dx%d  %s", M.w, M.h,
                      SZNAME[clampi(M.size_preset, 0, 2)]),
                    col2, y + 20.0f * s, px2, dim);
        if (mm_text_vis(view, y + 40.0f * s, px2))
            ui_text(F("%d bonds   strain %.02f", M.nbond, M.avg_bond_strain),
                    col2, y + 40.0f * s, px2, dim);
        if (mm_text_vis(view, y + 60.0f * s, px2))
            ui_text(F("%s   brush %d", matter_accuracy_name(matter_accuracy()), M.brush),
                    col2, y + 60.0f * s, px2, pal()->accent2);
        if (mm_text_vis(view, y + 84.0f * s, px))
            ui_text(F("rate %d%%   live %d / %d", M.timescale,
                      matter_count(), matter_cap()),
                    col2, y + 84.0f * s, px, pal()->accent2);

        Rectangle trace = { x, y + 166.0f * s, w, 70.0f * s };
        if (mm_full(trace, view))
            trace_draw(&M.speed_trace, trace, pal()->accent, pal()->accent,
                       "MEAN SPEED", F("%.0f u/s", M.avg_speed));
        return;
    }

    float third = (w - 48.0f * s) / 3.0f;
    float col2 = x + third + 24.0f * s;
    float col3 = col2 + third + 24.0f * s;

    /* 85-100 %: three dashboard columns; the whole readout fits one screen
       even with the reserved nav-bar strip */
    ui_text("PARTICLES", x, y0, 14.0f * s, dim);
    ui_text_r(F("%d", mm->count), x + third, y0 + 2.0f * s,
              54.0f * s, text);
    ui_text(F("of %d live cap", matter_cap()), x, y0 + 66.0f * s,
            14.0f * s, dim);

    float sy = y0 + 2.0f * s;
    ui_text(F("physics %.0f steps/s", M.steps_per_sec), col2, sy, 14.0f * s, dim);
    ui_text(F("world %dx%d  %s", M.w, M.h, SZNAME[clampi(M.size_preset, 0, 2)]),
            col2, sy + 20.0f * s, 14.0f * s, dim);
    ui_text(F("%d bonds   strain %.02f", M.nbond, M.avg_bond_strain),
            col2, sy + 40.0f * s, 14.0f * s, dim);
    ui_text(F("%s   brush %d", matter_accuracy_name(matter_accuracy()), M.brush),
            col2, sy + 60.0f * s, 14.0f * s, pal()->accent2);

    ui_text("PHASE", col3, sy, 14.0f * s, dim);
    ui_text_r(PHASE[ph], col3 + third, sy - 6.0f * s, 22.0f * s, PHASE_COL[ph]);
    ui_bar((Rectangle){ col3, sy + 30.0f * s, third, 9.0f * s },
           M.crystallinity, PHASE_COL[ph],
           (Color){ PHASE_COL[ph].r / 6, PHASE_COL[ph].g / 6,
                    PHASE_COL[ph].b / 6, 200 });
    ui_text(F("crystallinity %.2f   coordination %.2f",
              M.crystallinity, M.mean_coord), col3, sy + 46.0f * s,
            14.0f * s, dim);
    ui_text(F("rate %d%%   live %d / %d", M.timescale, matter_count(), matter_cap()),
            col3, sy + 66.0f * s, 14.0f * s, pal()->accent2);

    float trace_y = y0 + 92.0f * s;
    float trace_h = fminf(74.0f * s, view.y + view.height - trace_y - 4.0f * s);
    if (trace_h > 24.0f * s) {
        trace_draw(&M.speed_trace, (Rectangle){ x, trace_y, w, trace_h },
                   pal()->accent, pal()->accent, "MEAN SPEED",
                   F("%.0f u/s", M.avg_speed));
    }
}

/* the WORLD sheet: three selector groups plus pixel size, reseed and a
   trail clear.  Two columns keep it on one screen at either tested size. */
typedef struct {
    Rectangle style[MAT_STYLE_COUNT];
    Rectangle world[MAT_WORLD_COUNT];
    Rectangle size[MAT_SIZE_COUNT];
    Rectangle pixel[4];
    Rectangle reseed, clear;
} MobileWorldRects;

static bool mm_world_high(void) { return ui_s() > 3.45f; }

static void mm_world_rects(Rectangle view, float scroll, MobileWorldRects *R) {
    float s = mm_s();
    float gap = 8.0f * s;
    float colw = (view.width - 24.0f * s) * 0.5f;
    float lx = view.x, rx = view.x + colw + 24.0f * s;
    float y = view.y - scroll + MM_TOP_PAD * s;

    if (mm_world_high()) {
        /* 145 %: a 4-across row leaves ~210 px per label, so the two big
           groups become 2x2 grids.  Every label keeps its full wording. */
        float bw = (colw - gap) * 0.5f;
        for (int i = 0; i < MAT_STYLE_COUNT; i++)
            R->style[i] = (Rectangle){ lx + (float)(i % 2) * (bw + gap),
                                       y + 24.0f * s +
                                       (float)(i / 2) * (MM_BTN_H * s + gap),
                                       bw, MM_BTN_H * s };
        float by = y + 24.0f * s + 2.0f * MM_BTN_H * s + gap + 20.0f * s;
        float sw = (colw - gap * 2.0f) / 3.0f;
        for (int i = 0; i < MAT_SIZE_COUNT; i++)
            R->size[i] = (Rectangle){ lx + (float)i * (sw + gap), by + 24.0f * s,
                                      sw, MM_BTN_H * s };

        for (int i = 0; i < MAT_WORLD_COUNT; i++)
            R->world[i] = (Rectangle){ rx + (float)(i % 2) * (bw + gap),
                                       y + 24.0f * s +
                                       (float)(i / 2) * (MM_BTN_H * s + gap),
                                       bw, MM_BTN_H * s };
        float pw = (colw - gap * 3.0f) / 4.0f;
        for (int i = 0; i < 4; i++)
            R->pixel[i] = (Rectangle){ rx + (float)i * (pw + gap), by + 24.0f * s,
                                       pw, MM_BTN_H * s };

        float ay = by + 24.0f * s + MM_BTN_H * s + 20.0f * s;
        float aw = (colw - gap) * 0.5f;
        R->reseed = (Rectangle){ lx, ay, aw, MM_BTN_H * s };
        R->clear  = (Rectangle){ lx + aw + gap, ay, aw, MM_BTN_H * s };
        return;
    }

    /* 85-100 %: the original one-screen layout */
    float by = y + 24.0f * s + MM_BTN_H * s + 20.0f * s + 24.0f * s;
    float bw = (colw - gap * 3.0f) / 4.0f;
    for (int i = 0; i < MAT_STYLE_COUNT; i++)
        R->style[i] = (Rectangle){ lx + (float)i * (bw + gap), y + 24.0f * s,
                                   bw, MM_BTN_H * s };
    float sw = (colw - gap * 2.0f) / 3.0f;
    for (int i = 0; i < MAT_SIZE_COUNT; i++)
        R->size[i] = (Rectangle){ lx + (float)i * (sw + gap), by, sw, MM_BTN_H * s };

    float wy = y + 24.0f * s + MM_BTN_H * s + 20.0f * s + 24.0f * s;
    for (int i = 0; i < MAT_WORLD_COUNT; i++)
        R->world[i] = (Rectangle){ rx + (float)i * (bw + gap), y + 24.0f * s,
                                   bw, MM_BTN_H * s };
    float pw = (colw - gap * 3.0f) / 4.0f;
    for (int i = 0; i < 4; i++)
        R->pixel[i] = (Rectangle){ rx + (float)i * (pw + gap), wy, pw, MM_BTN_H * s };

    float ay = wy + MM_BTN_H * s + 20.0f * s;
    float aw = (colw - gap) * 0.5f;
    R->reseed = (Rectangle){ lx, ay, aw, MM_BTN_H * s };
    R->clear  = (Rectangle){ lx + aw + gap, ay, aw, MM_BTN_H * s };
}

static float mm_fit_px(const char *txt, float maxw, float px) {
    float unit = ui_w(txt, 1.0f);
    if (unit > 0.01f) px = fminf(px, (maxw * 0.92f) / unit);
    return fmaxf(12.0f * mm_s(), px);
}

void matter_mobile_draw_world(Rectangle view, float scroll) {
    float s = mm_s();
    MobileWorldRects R;
    mm_world_rects(view, scroll, &R);
    static const char *sn[MAT_STYLE_COUNT] = { "DOTS", "SQUARES", "RINGS", "SOFT" };
    static const char *wn[MAT_WORLD_COUNT] = { "CLOT", "RAIN", "RING", "EMPTY" };
    static const char *zn[MAT_SIZE_COUNT]  = { "SMALL", "MEDIUM", "LARGE" };
    float colw = (view.width - 24.0f * s) * 0.5f;
    float rx = view.x + colw + 24.0f * s;
    float y = view.y - scroll + MM_TOP_PAD * s;

    if (mm_text_vis(view, y, 13.0f * s)) {
        ui_text("PARTICLE STYLE", view.x, y, 14.0f * s, pal()->accent2);
        ui_text("STARTING WORLD", rx, y, 14.0f * s, pal()->accent2);
    }
    for (int i = 0; i < MAT_STYLE_COUNT; i++)
        if (mm_row_drawable(view, R.style[i]))
            ui_button_draw(R.style[i], sn[i], M.style == i, pal()->accent,
                           mm_fit_px(sn[i], R.style[i].width, 14.5f * s));
    for (int i = 0; i < MAT_WORLD_COUNT; i++)
        if (mm_row_drawable(view, R.world[i]))
            ui_button_draw(R.world[i], wn[i], M.world_preset == i,
                           pal()->accent2,
                           mm_fit_px(wn[i], R.world[i].width, 14.5f * s));

    float lab2 = R.size[0].y - 24.0f * s;
    if (mm_text_vis(view, lab2, 13.0f * s)) {
        ui_text("WORLD SIZE", view.x, lab2, 14.0f * s, pal()->accent2);
        ui_text("PIXEL SIZE", rx, lab2, 14.0f * s, pal()->accent2);
    }
    for (int i = 0; i < MAT_SIZE_COUNT; i++)
        if (mm_row_drawable(view, R.size[i]))
            ui_button_draw(R.size[i], zn[i], M.size_preset == i, pal()->accent,
                           mm_fit_px(zn[i], R.size[i].width, 14.5f * s));
    static const char *pixn[4] = { "1", "2", "3", "4" };
    for (int i = 0; i < 4; i++)
        if (mm_row_drawable(view, R.pixel[i]))
            ui_button_draw(R.pixel[i], pixn[i], M.psize == i + 1,
                           pal()->accent2, 15.0f * s);

    if (mm_row_drawable(view, R.reseed))
        ui_button_draw(R.reseed, "NEW SEED", false, pal()->accent,
                       mm_fit_px("NEW SEED", R.reseed.width, 14.5f * s));
    if (mm_row_drawable(view, R.clear))
        ui_button_draw(R.clear, "CLEAR TRAILS", false, pal()->accent2,
                       mm_fit_px("CLEAR TRAILS", R.clear.width, 14.5f * s));
}

void matter_mobile_input_world(Rectangle view, float scroll) {
    MobileWorldRects R;
    mm_world_rects(view, scroll, &R);
    for (int i = 0; i < MAT_STYLE_COUNT; i++)
        if (mm_full(R.style[i], view) && ui_button_hit(R.style[i])) M.style = i;
    for (int i = 0; i < MAT_WORLD_COUNT; i++) {
        if (mm_full(R.world[i], view) && ui_button_hit(R.world[i])) {
            M.world_preset = i;
            matter_reset(M.seed);
        }
    }
    for (int i = 0; i < MAT_SIZE_COUNT; i++)
        if (mm_full(R.size[i], view) && ui_button_hit(R.size[i])) matter_set_size(i);
    for (int i = 0; i < 4; i++)
        if (mm_full(R.pixel[i], view) && ui_button_hit(R.pixel[i])) M.psize = i + 1;
    if (mm_full(R.reseed, view) && ui_button_hit(R.reseed)) {
        uint32_t ns = M.seed * 1664525u + 1013904223u;
        if (ns == 0) ns = 1;
        matter_reset(ns);
    }
    if (mm_full(R.clear, view) && ui_button_hit(R.clear)) {
        if (M.canvas) memset(M.canvas, 0, (size_t)M.w * (size_t)M.h * 4u);
    }
}
#endif /* __ANDROID__ */

#define MAT_SLIDER_ROW UI_SLIDER_ROW

/* ------------------------------------------------------------------ */
/* desktop PHYSICS content layout (turn-52)                           */
/* ------------------------------------------------------------------ */
/* Normally the 12 sliders sit in one 36 px row each.  In a short, wide
   work area (a 1024x576 web canvas at UI SCALE 115-145 %, for example)
   the single column is taller than everything left between the bars, and
   the old auto fit answered by shrinking all three panels to 47-66 % -
   the higher the UI SCALE, the smaller the panel text became.  The wide
   layout splits the same 12 sliders into two columns of six (read top to
   bottom: MASS SCALE..RESTITUTION on the left, FRICTION..BRUSH SIZE on
   the right, the same split the FIELD GUIDE uses).  Draw, input and
   measure all go through phys_cell_desktop(), so hit boxes always land
   on the painted row.  layout_ui() picks whichever layout gives the
   larger effective panel scale; with a placed/pinned panel the classic
   single column is kept. */
static bool g_phys_wide = false;
void matter_set_phys_layout(bool wide) { g_phys_wide = wide; }
bool matter_phys_layout_wide(void) { return g_phys_wide; }

#define PHYS_WIDE_GAP 16.0f
static int phys_cols_desktop(void) { return g_phys_wide ? 2 : 1; }
static int phys_rows_desktop(void) {
    int cols = phys_cols_desktop();
    return (MATP_COUNT + cols - 1) / cols;
}
static Rectangle phys_cell_desktop(Rectangle r, int i) {
    float s = ui_s();
    int cols = phys_cols_desktop();
    int rows = phys_rows_desktop();
    float gap = cols > 1 ? PHYS_WIDE_GAP * s : 0.0f;
    float colw = (r.width - gap * (float)(cols - 1)) / (float)cols;
    int col = i / rows;
    int row = i % rows;
    return (Rectangle){ r.x + (float)col * (colw + gap),
                        r.y + (float)row * MAT_SLIDER_ROW * s, colw,
                        MAT_SLIDER_ROW * s };
}

/* shrink a button caption to its box when the window is very narrow */
static float lab_fit_px(const char *txt, float maxw, float px) {
    float unit = ui_w(txt, 1.0f);
    if (unit > 0.0001f) px = fminf(px, maxw / unit);
    return px;
}

/* turn-50: the desktop panels use the shared type scale: 15 px slider
   labels and values on 36 px rows, 12.5 px captions, 13.5 px button
   captions, 30 px tall keycap buttons.  Measure, draw and input share
   the row helpers below, so hits always land on what is painted. */
void matter_measure_window(int tab, float *w, float *h) {
    float s = ui_s();
    if (tab == 0) {
        float ww = 232.0f * s;
        for (int i = 0; i < MATP_COUNT; i++) {
            char vt[32];
            param_valtext(i, vt, sizeof(vt));
            float lw = ui_w(PARAMS[i].label, UI_T_BODY * s) +
                       ui_w(vt, UI_T_BODY * s) + 46.0f * s;
            if (lw > ww) ww = lw;
        }
        float f1 = ui_w("UP/DOWN select   LEFT/RIGHT adjust", UI_T_CAPTION * s);
        float f2 = ui_w("drag the track or use the wheel", UI_T_CAPTION * s);
        if (f1 > ww) ww = f1;
        if (f2 > ww) ww = f2;
        if (g_phys_wide) {
            *w = ww * 2.0f + PHYS_WIDE_GAP * s;
            *h = ((float)phys_rows_desktop() * MAT_SLIDER_ROW + 8.0f + 34.0f + 2.0f) * s;
        } else {
            *w = ww;
            *h = (MATP_COUNT * MAT_SLIDER_ROW + 8.0f + 34.0f + 2.0f) * s;
        }
    } else {
        *w = 252.0f * s;
        *h = 210.0f * s;   /* 3 label+button groups (22 + 30 + 36 each) + hint */
    }
}

/* the button grid of the WORLD panel: one layout, used by both passes */
static void world_button_rows(Rectangle r, Rectangle style[MAT_STYLE_COUNT],
                              Rectangle world[MAT_WORLD_COUNT], Rectangle size[MAT_SIZE_COUNT],
                              float *hint_y) {
    float s = ui_s();
    float bw = (r.width - 12.0f * s) / 4.0f;
    float y = r.y + 22.0f * s;
    for (int i = 0; i < MAT_STYLE_COUNT; i++)
        style[i] = (Rectangle){ r.x + i * (bw + 4.0f * s), y, bw, 30.0f * s };
    y += 30.0f * s + 36.0f * s;
    for (int i = 0; i < MAT_WORLD_COUNT; i++)
        world[i] = (Rectangle){ r.x + i * (bw + 4.0f * s), y, bw, 30.0f * s };
    y += 30.0f * s + 36.0f * s;
    float sw = (r.width - 8.0f * s) / 3.0f;
    for (int i = 0; i < MAT_SIZE_COUNT; i++)
        size[i] = (Rectangle){ r.x + i * (sw + 4.0f * s), y, sw, 30.0f * s };
    if (hint_y) *hint_y = y + 30.0f * s + 12.0f * s;
}

void matter_draw_window(Rectangle r, int tab) {
    float s = ui_s();
    if (tab == 0) {
        for (int i = 0; i < MATP_COUNT; i++) {
            Rectangle cell = phys_cell_desktop(r, i);
            char vt[32];
            param_valtext(i, vt, sizeof(vt));
            ui_slider_draw(cell, 20 + i, PARAMS[i].label, *PARAMS[i].value,
                           PARAMS[i].vmin, PARAMS[i].vmax, vt, NULL,
                           PARAM_COLORS[i], false, M.sel == i);
        }
        float fy = r.y + ((float)phys_rows_desktop() * MAT_SLIDER_ROW + 8.0f) * s;
        ui_text("UP/DOWN select   LEFT/RIGHT adjust", r.x, fy, UI_T_CAPTION * s,
                (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 240 });
        ui_text("drag the track or use the wheel", r.x, fy + 17.0f * s, UI_T_CAPTION * s,
                (Color){ pal()->accent2.r, pal()->accent2.g, pal()->accent2.b, 240 });
    } else {
        const char *sn[MAT_STYLE_COUNT] = { "DOTS", "SQUARES", "RINGS", "SOFT" };
        const char *wn[MAT_WORLD_COUNT] = { "CLOT", "RAIN", "RING", "EMPTY" };
        const char *zn[MAT_SIZE_COUNT]  = { "SMALL", "MEDIUM", "LARGE" };
        Rectangle style[MAT_STYLE_COUNT], world[MAT_WORLD_COUNT], size[MAT_SIZE_COUNT];
        float hint_y = 0.0f;
        world_button_rows(r, style, world, size, &hint_y);
        Color cap = pal()->accent2;
        cap.a = 240;
        ui_text("PARTICLE STYLE", r.x, r.y, UI_T_CAPTION * s, cap);
        for (int i = 0; i < MAT_STYLE_COUNT; i++)
            ui_button_draw(style[i], sn[i], M.style == i, pal()->accent,
                           lab_fit_px(sn[i], style[i].width - 8.0f * s, UI_T_SMALL * s));
        ui_text("STARTING WORLD", r.x, style[0].y + 44.0f * s, UI_T_CAPTION * s, cap);
        for (int i = 0; i < MAT_WORLD_COUNT; i++)
            ui_button_draw(world[i], wn[i], M.world_preset == i, pal()->accent2,
                           lab_fit_px(wn[i], world[i].width - 8.0f * s, UI_T_SMALL * s));
        ui_text("WORLD SIZE", r.x, world[0].y + 44.0f * s, UI_T_CAPTION * s, cap);
        for (int i = 0; i < MAT_SIZE_COUNT; i++)
            ui_button_draw(size[i], zn[i], M.size_preset == i, pal()->accent,
                           lab_fit_px(zn[i], size[i].width - 8.0f * s, UI_T_SMALL * s));
        ui_text("1-4 style   F6 pixel   F7 world   F8 size", r.x, hint_y, UI_T_MICRO * s,
                (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 235 });
    }
}

void matter_input_window(Rectangle r, int tab) {
    if (r.width <= 0.0f) return;
    if (tab == 0) {
        for (int i = 0; i < MATP_COUNT; i++) {
            Rectangle cell = phys_cell_desktop(r, i);
            ui_slider_interact(cell, 20 + i, PARAMS[i].value, PARAMS[i].vmin,
                               PARAMS[i].vmax, PARAMS[i].step, false);
        }
    } else {
        Rectangle style[MAT_STYLE_COUNT], world[MAT_WORLD_COUNT], size[MAT_SIZE_COUNT];
        world_button_rows(r, style, world, size, NULL);
        for (int i = 0; i < MAT_STYLE_COUNT; i++)
            if (ui_button_hit(style[i])) M.style = i;
        for (int i = 0; i < MAT_WORLD_COUNT; i++)
            if (ui_button_hit(world[i])) {
                M.world_preset = i;
                matter_reset(M.seed);
            }
        for (int i = 0; i < MAT_SIZE_COUNT; i++)
            if (ui_button_hit(size[i])) matter_set_size(i);
    }
}

void matter_measure_panel(float *w, float *h) {
    float s = ui_s();
    if (w) *w = 236.0f * s;
    if (h) *h = 276.0f * s;   /* + the phase / order-parameter block */
}

void matter_draw_panel(Rectangle r) {
    float s = ui_s();
    float x = r.x, y = r.y, w = r.width;
    /* turn-50: a dashboard card - caption + headline value, a taller
       speed trace, then quiet 13.5 px readout rows, then the phase block
       on its own two rows instead of one 9.5 px line. */
    ui_text("PARTICLES", x, y + 4.0f * s, UI_T_CAPTION * s, pal()->dim);
    ui_text_r(F("%d", M.count), x + w, y - 2.0f * s, 28.0f * s, pal()->text);
    y += 32.0f * s;
    trace_draw(&M.speed_trace, (Rectangle){ x, y, w, 86.0f * s }, pal()->accent, pal()->accent,
               "MEAN SPEED", F("%.0f u/s", M.avg_speed));
    y += 86.0f * s + 14.0f * s;
    ui_text(F("physics %.0f steps/s", M.steps_per_sec), x, y, UI_T_SMALL * s, pal()->dim);
    y += 21.0f * s;
    static const char *SZNAME[MAT_SIZE_COUNT] = { "SMALL", "MEDIUM", "LARGE" };
    ui_text(F("world %dx%d  %s", M.w, M.h, SZNAME[clampi(M.size_preset, 0, 2)]),
            x, y, UI_T_SMALL * s, pal()->dim);
    y += 21.0f * s;
    ui_text(F("%d bonds   strain %.02f", M.nbond, M.avg_bond_strain), x, y, UI_T_SMALL * s,
            M.bonds ? pal()->accent2 : pal()->dim);
    y += 21.0f * s + 9.0f * s;

    /* emergent state: the order parameters of the phase the sample is in */
    static const char *PHASE[4] = { "GAS", "LIQUID", "GEL", "SOLID" };
    /* colour-blind-safe phase ramp: blue -> cyan -> violet -> pink; the
       phase NAME is always drawn beside it, so colour is never the only cue */
    static const Color PHASE_COL[4] = {
        { 140, 195, 255, 255 }, { 110, 225, 240, 255 },
        { 180, 165, 255, 255 }, { 255, 175, 220, 255 }
    };
    int ph = clampi(M.phase, 0, 3);
    /* turn-51: the phase block is set off by a fading hairline and a small
       phase-coloured diamond, with a rounded, softly lit crystallinity bar */
    DrawRectangleGradientH((int)x, (int)(y - 5.0f * s), (int)w, 1,
                           (Color){ PHASE_COL[ph].r, PHASE_COL[ph].g, PHASE_COL[ph].b, 120 },
                           (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 40 });
    {
        float bx = x + 4.0f * s, by = y + 7.0f * s, br = 3.2f * s;
        DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                     (Vector2){ bx + br, by }, PHASE_COL[ph]);
        DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                     (Vector2){ bx - br, by }, PHASE_COL[ph]);
    }
    ui_text("PHASE", x + 12.0f * s, y, UI_T_CAPTION * s, pal()->dim);
    ui_text_r(PHASE[ph], x + w, y - 4.0f * s, UI_T_LEAD * s, PHASE_COL[ph]);
    y += 22.0f * s;
    {
        Rectangle bar = { x, y, w, 6.0f * s };
        DrawRectangleRounded(bar, 0.5f, 4,
                             (Color){ PHASE_COL[ph].r / 6, PHASE_COL[ph].g / 6,
                                      PHASE_COL[ph].b / 6, 210 });
        float pct = clampf(M.crystallinity, 0.0f, 1.0f);
        if (pct > 0.0f) {
            Rectangle f = { x, y, fmaxf(6.0f * s, w * pct), 6.0f * s };
            if (f.width > w) f.width = w;
            DrawRectangleRounded(f, 0.5f, 4, PHASE_COL[ph]);
            if (f.width > 8.0f * s)
                DrawRectangleRounded((Rectangle){ f.x + 2.0f * s, f.y + 1.0f * s,
                                                  f.width - 4.0f * s, 1.6f * s },
                                     0.5f, 3, (Color){ 255, 255, 255, 90 });
        }
    }
    y += 6.0f * s + 8.0f * s;
    /* two lines: the old single line was 9.5 px to fit 236 px */
    ui_text(F("crystallinity %.2f", M.crystallinity), x, y, UI_T_SMALL * s, pal()->dim);
    y += 19.0f * s;
    ui_text(F("coordination %.2f", M.mean_coord), x, y, UI_T_SMALL * s, pal()->dim);
}

/* ------------------------------------------------------------------ */
/* bottom bar: essential controls, auto laid out                      */
/* ------------------------------------------------------------------ */
/* Desktop keeps its 58 px bar and 18 px buttons unchanged.  Android uses
   a 64 design px bar with 52 design px controls (56-65 dp on the reference
   phone): TOOL, EMIT, CHARGE, RESET and a full-cell RATE slider.  The five
   simulation switches moved into the PHYSICS sheet, where they get the
   same finger-sized rows. */
#if defined(__ANDROID__)
#define BAR_TOP_PAD    6.0f
#define BAR_BTN_H     56.0f
#define BAR_HEIGHT    68.0f
#define BAR_LABEL_PX  15.5f
#else
#define BAR_TOP_PAD    7.0f
#define BAR_BTN_H     30.0f
#define BAR_LABEL_PX  12.5f
#endif

typedef struct {
    Rectangle chip[5];
#if defined(__ANDROID__)
    Rectangle tool;
#else
    Rectangle tool[MAT_TOOL_COUNT];
    Rectangle erase_chip[MAT_ERASE_TARGET_COUNT];
    bool erase_row;
#endif
    Rectangle emit, charge, reset, rate;
} BarLayout;
static BarLayout g_bl;
#if !defined(__ANDROID__)
static const char *BAR_CHIP_NAMES[5] = { "GRAVITY", "BONDS", "FREEZE", "WRAP", "BOUNCE" };
#endif

#if defined(__ANDROID__)
/* At UI SCALE 145 % the full "TOOL ERASE / EMIT VORTEX / CHARGE MIX" labels
   would run under the RATE cell, so the bar switches to a compact two-line
   button layout ("TOOL" over "POUR") and narrows RATE.  The bar height keeps
   its finger size; only the label lines become shorter, never smaller than
   the same legible type.  A last-resort width fit keeps everything on screen
   on narrower phones. */
static bool  g_bar_compact = false;
static float g_bar_s = 0.0f;

static float mobile_bar_fit_s(void) {
    float s = ui_s();
    /* natural compact row width at s = 1: 4 buttons + gaps + RATE */
    const float unit = 67.2f + 61.2f + 79.8f + 74.5f + 32.0f + 14.0f + 176.0f;
    float avail = (float)GetScreenWidth() - ui_safe_right();
    float fit = avail / unit;
    return fit < s ? fit : s;
}
#endif

/* turn-52 responsive desktop tool bar --------------------------------
   At UI SCALE 115-145 % on a 1024x576 / 1280x720 / 1600x900 canvas the
   single fixed row (5 switches + EMIT + CHARGE + RESET + 3 tools + BRUSH
   + RATE) is wider than the window: the brush label sat on top of the
   ERASE chip and the RATE card covered WALL/ERASE.  Two changes:
     1. when the single row no longer fits, the bar reflows into two rows
        (row 1: switches + EMIT/CHARGE/RESET; row 2: POUR/WALL/ERASE +
        BRUSH + RATE) and grows taller (96 design px; a third ERASE
        TARGET line adds 25 design px while ERASE is lit);
     2. if even the two rows are wider than a very narrow canvas, every
        bar metric is uniformly reduced by the small factor that makes
        the widest row fit (never below 0.5): on the 800x480 @ 145 % web
        canvas that is ~3 %, so the bar type stays > 15 px.
   g_bar_bs is the effective bar scale used by layout, draw, hit-test
   and the slider widgets (they read ui_s(), so the RATE cell is drawn /
   hit-tested inside a ui_scale_push(g_bar_bs / ui_s_base())). */
#if !defined(__ANDROID__)
static bool  g_bar_stacked = false;
static float g_bar_bs = 1.0f;

static float bar_tools_end(float s) {
    float lab = BAR_LABEL_PX * s;
    float x = 14.0f * s;
    static const char *TN[MAT_TOOL_COUNT] = { "POUR", "WALL", "ERASE" };
    for (int i = 0; i < MAT_TOOL_COUNT; i++)
        x += ui_button_w(TN[i], lab) + 10.0f * s + 4.0f * s;
    return x;   /* last tool end + trailing 4 px */
}
static float bar_single_end(float s) {
    float lab = BAR_LABEL_PX * s;
    float x = 14.0f * s;
    for (int i = 0; i < 5; i++)
        x += ui_button_w(BAR_CHIP_NAMES[i], lab) + 8.0f * s + 5.0f * s;
    x += 8.0f * s;
    x += ui_w("EMIT CLOUD", lab) + 20.0f * s + 5.0f * s;
    x += ui_w("CHARGE MIX", lab) + 20.0f * s + 5.0f * s;
    x += ui_w("RESET", lab) + 20.0f * s + 5.0f * s;
    x += 10.0f * s;
    static const char *TN[MAT_TOOL_COUNT] = { "POUR", "WALL", "ERASE" };
    for (int i = 0; i < MAT_TOOL_COUNT; i++)
        x += ui_button_w(TN[i], lab) + 10.0f * s + 4.0f * s;
    return x;
}
static float bar_brush_left(float width, float s) {
    float rate_left = width - ui_safe_right() - 14.0f * s - 250.0f * s;
    return rate_left - 26.0f * s - ui_w("BRUSH 64", 12.5f * s) - 12.0f * s;
}
static bool bar_single_fits(float width, float s) {
    return bar_single_end(s) <= bar_brush_left(width, s);
}
static float bar_row1_need(float s) {
    float lab = BAR_LABEL_PX * s;
    float x = 14.0f * s;
    for (int i = 0; i < 5; i++)
        x += ui_button_w(BAR_CHIP_NAMES[i], lab) + 8.0f * s + 5.0f * s;
    x += 8.0f * s;
    x += ui_w("EMIT CLOUD", lab) + 20.0f * s + 5.0f * s;
    x += ui_w("CHARGE MIX", lab) + 20.0f * s + 5.0f * s;
    x += ui_w("RESET", lab) + 20.0f * s + 5.0f * s;
    return x + 2.0f * s;
}
static float bar_row2_need(float s) {
    return bar_tools_end(s) + ui_w("BRUSH 64", 12.5f * s) + 12.0f * s +
           26.0f * s + 250.0f * s + 14.0f * s;
}
static float bar_eff_scale(float width, float s) {
    if (width < 8.0f || bar_single_fits(width, s)) return s;
    float avail = width - ui_safe_right();
    float need = fmaxf(bar_row1_need(s), bar_row2_need(s));
    if (need <= 1.0f) return s;
    return s * clampf(avail / need, 0.5f, 1.0f);
}
static float bar_stack_height(float bs) {
    float h = 96.0f * bs;
    if (matter_tool() == MAT_TOOL_ERASE) h += 25.0f * bs;
    return h;
}
#endif

float matter_bar_height(void) {
#if defined(__ANDROID__)
    return BAR_HEIGHT * mobile_bar_fit_s();
#else
    float s = ui_s();
    float vw = ui_vw();
    if (vw < 8.0f) vw = 1600.0f;
    if (!bar_single_fits(vw, s)) return bar_stack_height(bar_eff_scale(vw, s));
    return 68.0f * s;
#endif
}

void matter_bar_layout(Rectangle bar) {
    float s = ui_s();
#if defined(__ANDROID__)
    s = mobile_bar_fit_s();
    g_bar_s = s;
    for (int i = 0; i < 5; i++) g_bl.chip[i] = (Rectangle){ 0, 0, 0, 0 };
    /* full labels fit up to ~122 % on the reference widths; above that the
       compact two-line labels are used */
    float full_w = ui_w("TOOL ERASE", BAR_LABEL_PX * s) + 30.0f * s +
                   ui_w("EMIT VORTEX", BAR_LABEL_PX * s) + 24.0f * s +
                   ui_w("CHARGE MIX", BAR_LABEL_PX * s) + 24.0f * s +
                   ui_w("RESET", BAR_LABEL_PX * s) + 28.0f * s +
                   4.0f * 8.0f * s + 14.0f * s + 244.0f * s;
    float avail = bar.width - ui_safe_right();
    g_bar_compact = full_w > avail;
    float rate_w = (g_bar_compact ? 176.0f : 244.0f) * s;
    float x = bar.x + 14.0f * s;
    float y = bar.y + BAR_TOP_PAD * s;
    float h = BAR_BTN_H * s;
    float gap = 8.0f * s;
    {
        float w = ui_w(g_bar_compact ? "TOOL" : "TOOL ERASE", BAR_LABEL_PX * s) +
                  (g_bar_compact ? 30.0f : 30.0f) * s;
        g_bl.tool = (Rectangle){ x, y, w, h };
        x += w + gap;
    }
    {
        float w = ui_w(g_bar_compact ? "EMIT" : "EMIT VORTEX", BAR_LABEL_PX * s) + 24.0f * s;
        g_bl.emit = (Rectangle){ x, y, w, h };
        x += w + gap;
    }
    {
        float w = ui_w(g_bar_compact ? "CHARGE" : "CHARGE MIX", BAR_LABEL_PX * s) + 24.0f * s;
        g_bl.charge = (Rectangle){ x, y, w, h };
        x += w + gap;
    }
    {
        float w = ui_w("RESET", BAR_LABEL_PX * s) + 28.0f * s;
        g_bl.reset = (Rectangle){ x, y, w, h };
        x += w + gap;
    }
    g_bl.rate = (Rectangle){ bar.x + bar.width - ui_safe_right() - rate_w - 14.0f * s,
                             y, rate_w, h };
    (void)x;
#else
    g_bar_stacked = !bar_single_fits(bar.width, s);
    g_bar_bs = g_bar_stacked ? bar_eff_scale(bar.width, s) : s;
    float bs = g_bar_bs;
    float x = bar.x + 14.0f * bs;
    float y = bar.y + BAR_TOP_PAD * bs;
    float h = BAR_BTN_H * bs;
    float lab = BAR_LABEL_PX * bs;
    for (int i = 0; i < 5; i++) {
        float w = ui_button_w(BAR_CHIP_NAMES[i], lab) + 8.0f * bs;
        g_bl.chip[i] = (Rectangle){ x, y, w, h };
        x += w + 5.0f * bs;
    }
    x += 8.0f * bs;
    {
        float w = ui_w("EMIT CLOUD", lab) + 20.0f * bs;
        g_bl.emit = (Rectangle){ x, y, w, h };
        x += w + 5.0f * bs;
    }
    {
        float w = ui_w("CHARGE MIX", lab) + 20.0f * bs;
        g_bl.charge = (Rectangle){ x, y, w, h };
        x += w + 5.0f * bs;
    }
    {
        float w = ui_w("RESET", lab) + 20.0f * bs;
        g_bl.reset = (Rectangle){ x, y, w, h };
        x += w + 5.0f * bs;
    }
    /* three selectable brushes: the mouse equivalent of CTRL / SHIFT.
       Same row as the other controls while the single row fits; otherwise
       the second row (left of BRUSH + RATE). */
    {
        static const char *TN[MAT_TOOL_COUNT] = { "POUR", "WALL", "ERASE" };
        float ty = g_bar_stacked ? bar.y + (BAR_TOP_PAD + BAR_BTN_H + 6.0f) * bs : y;
        float tx = g_bar_stacked ? bar.x + 14.0f * bs : x + 10.0f * bs;
        for (int i = 0; i < MAT_TOOL_COUNT; i++) {
            float w = ui_button_w(TN[i], lab) + 10.0f * bs;
            g_bl.tool[i] = (Rectangle){ tx, ty, w, h };
            tx += w + 4.0f * bs;
        }
    }
    /* ERASE selected: the legend line becomes a live target row, so the
       answer to "erase what?" is on screen exactly when it matters. */
    g_bl.erase_row = (matter_tool() == MAT_TOOL_ERASE);
    for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++)
        g_bl.erase_chip[i] = (Rectangle){ 0, 0, 0, 0 };
    if (g_bl.erase_row) {
        float tx = bar.x + 14.0f * bs + ui_w("ERASE TARGET", 12.5f * bs) + 10.0f * bs;
        float ty = g_bar_stacked
                 ? bar.y + (BAR_TOP_PAD + BAR_BTN_H + 6.0f + 46.0f + 5.0f) * bs
                 : bar.y + 41.0f * bs;
        float th = 22.0f * bs;
        for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++) {
            const char *name = matter_erase_target_name(i);
            float w = ui_button_w(name, 11.5f * bs) + 12.0f * bs;
            g_bl.erase_chip[i] = (Rectangle){ tx, ty, w, th };
            tx += w + 4.0f * bs;
        }
    }
    {
        float rate_y = g_bar_stacked
                     ? bar.y + (BAR_TOP_PAD + BAR_BTN_H + 6.0f) * bs
                     : bar.y + 7.0f * bs;
        g_bl.rate = (Rectangle){ bar.x + bar.width - ui_safe_right() - 14.0f * bs - 250.0f * bs,
                                 rate_y, 250.0f * bs, 46.0f * bs };
    }
#endif
}

bool matter_bar_control_hit(Rectangle bar, Vector2 point) {
    if (bar.width <= 0.0f) return false;
    matter_bar_layout(bar);
#if defined(__ANDROID__)
    return CheckCollisionPointRec(point, g_bl.tool) ||
           CheckCollisionPointRec(point, g_bl.emit) ||
           CheckCollisionPointRec(point, g_bl.charge) ||
           CheckCollisionPointRec(point, g_bl.reset) ||
           CheckCollisionPointRec(point, g_bl.rate);
#else
    for (int i = 0; i < 5; i++)
        if (CheckCollisionPointRec(point, g_bl.chip[i])) return true;
    for (int i = 0; i < MAT_TOOL_COUNT; i++)
        if (CheckCollisionPointRec(point, g_bl.tool[i])) return true;
    if (g_bl.erase_row) {
        for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++)
            if (CheckCollisionPointRec(point, g_bl.erase_chip[i])) return true;
    }
    if (CheckCollisionPointRec(point, g_bl.emit) ||
        CheckCollisionPointRec(point, g_bl.charge) ||
        CheckCollisionPointRec(point, g_bl.reset)) return true;
    /* match ui_slider_interact()'s clickable track, not the whole cell */
    {
        float ratio = g_bar_bs / fmaxf(0.01f, ui_s_base());
        ui_scale_push(ratio);
        bool hit = CheckCollisionPointRec(point, ui_slider_hit_rect(g_bl.rate));
        ui_scale_pop();
        return hit;
    }
#endif
}

#if !defined(__ANDROID__)
Rectangle matter_tool_chip_rect(int index, Rectangle bar) {
    matter_bar_layout(bar);
    if (index < 0 || index >= MAT_TOOL_COUNT) return (Rectangle){ 0, 0, 0, 0 };
    return g_bl.tool[index];
}
Rectangle matter_erase_target_chip_rect(int index, Rectangle bar) {
    matter_bar_layout(bar);
    if (index < 0 || index >= MAT_ERASE_TARGET_COUNT) return (Rectangle){ 0, 0, 0, 0 };
    return g_bl.erase_chip[index];
}
bool matter_erase_target_row_visible(void) { return g_bl.erase_row; }
#endif

bool matter_bar_audit(Rectangle bar, float *min_gap_out) {
#if defined(__ANDROID__)
    (void)bar;
    if (min_gap_out) *min_gap_out = 0.0f;
    return true;
#else
    if (min_gap_out) *min_gap_out = 0.0f;
    if (bar.width <= 0.0f) return false;
    matter_bar_layout(bar);
    float s = g_bar_bs;
    Rectangle rs[24];
    int n = 0;
    for (int i = 0; i < 5; i++) rs[n++] = g_bl.chip[i];
    rs[n++] = g_bl.emit;
    rs[n++] = g_bl.charge;
    rs[n++] = g_bl.reset;
    for (int i = 0; i < MAT_TOOL_COUNT; i++) rs[n++] = g_bl.tool[i];
    /* the RATE cell plus its rounded card frame (8 px sides, 2 px top/bottom) */
    rs[n++] = (Rectangle){ g_bl.rate.x - 8.0f * s, g_bl.rate.y - 2.0f * s,
                           g_bl.rate.width + 16.0f * s, g_bl.rate.height + 4.0f * s };
    if (g_bl.erase_row)
        for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++) rs[n++] = g_bl.erase_chip[i];
    /* BRUSH label + its pink dot (drawn at rate.x - 26*s - text width) */
    {
        float bw = ui_w(F("BRUSH %d", matter_state()->brush), 12.5f * s);
        float bx = g_bl.rate.x - 26.0f * s - bw;
        float by = g_bar_stacked ? g_bl.rate.y + 16.0f * s : bar.y + 12.0f * s;
        rs[n++] = (Rectangle){ bx - 11.0f * s, by, bw + 11.0f * s, 12.5f * s };
    }
    bool ok = true;
    for (int i = 0; i < n; i++) {
        if (rs[i].x < bar.x - 0.5f || rs[i].x + rs[i].width > bar.x + bar.width + 0.5f ||
            rs[i].y < bar.y - 0.5f || rs[i].y + rs[i].height > bar.y + bar.height + 0.5f)
            ok = false;
    }
    float mg = 1e9f;
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            float gx = fmaxf(rs[i].x - (rs[j].x + rs[j].width),
                             rs[j].x - (rs[i].x + rs[i].width));
            float gy = fmaxf(rs[i].y - (rs[j].y + rs[j].height),
                             rs[j].y - (rs[i].y + rs[i].height));
            float gap = fmaxf(gx, gy);
            if (gap < mg) mg = gap;
            if (gap < -0.5f) ok = false;
        }
    }
    if (min_gap_out) *min_gap_out = mg;
    return ok;
#endif
}

#if defined(__ANDROID__)
static int g_mobile_rate_drag = 0;
static void mobile_rate_set(Vector2 m) {
    float s = mobile_bar_fit_s();
    float x0 = g_bl.rate.x + 18.0f * s;
    float x1 = g_bl.rate.x + g_bl.rate.width - 18.0f * s;
    float t = (m.x - x0) / fmaxf(1.0f, x1 - x0);
    M.timescale = clampi(1 + (int)lroundf(clampf(t, 0.0f, 1.0f) * 399.0f), 1, 400);
}
#endif

void matter_bar_input(Rectangle bar) {
    if (bar.width <= 0.0f) return;
    matter_bar_layout(bar);
#if defined(__ANDROID__)
    if (ui_button_hit(g_bl.emit)) M.emit_mode = (M.emit_mode + 1) % MAT_EMIT_COUNT;
    if (ui_button_hit(g_bl.charge)) M.brush_charge = (M.brush_charge + 1) % 3;
    if (ui_button_hit(g_bl.reset)) matter_reset(M.seed);
    if (ui_button_hit(g_bl.tool)) matter_tool_cycle();
    Vector2 m = ui_mouse();
    if (matter_tool() == MAT_TOOL_ERASE) {
        /* the RATE cell becomes the ERASE TARGET button while erasing: one
           finger-sized tap cycles PARTICLES -> WALLS -> BOTH.  RATE is not
           needed mid-erase, and the target is the one control that is. */
        if (ui_button_hit(g_bl.rate)) matter_erase_target_cycle();
    } else if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
               CheckCollisionPointRec(m, g_bl.rate)) {
        g_mobile_rate_drag = 1;
        mobile_rate_set(m);
        g_ui_capture = true;
    }
    if (g_mobile_rate_drag) {
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            mobile_rate_set(m);
            g_ui_capture = true;
        } else {
            g_mobile_rate_drag = 0;
        }
    }
#else
    bool *flag[5] = { &M.gravity, &M.bonds, &M.freeze, &M.wrap, &M.bounce };
    for (int i = 0; i < 5; i++) {
        if (ui_button_hit(g_bl.chip[i])) {
            *flag[i] = !(*flag[i]);
            if (i == 1 && M.bonds) matter_weld_bonds();
        }
    }
    if (ui_button_hit(g_bl.emit)) M.emit_mode = (M.emit_mode + 1) % MAT_EMIT_COUNT;
    if (ui_button_hit(g_bl.charge)) M.brush_charge = (M.brush_charge + 1) % 3;
    if (ui_button_hit(g_bl.reset)) matter_reset(M.seed);
    for (int i = 0; i < MAT_TOOL_COUNT; i++)
        if (ui_button_hit(g_bl.tool[i])) matter_set_tool(i);
    if (g_bl.erase_row) {
        for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++)
            if (ui_button_hit(g_bl.erase_chip[i])) matter_set_erase_target(i);
    }
    {
        float ratio = g_bar_bs / fmaxf(0.01f, ui_s_base());
        ui_scale_push(ratio);
        ui_slider_interact(g_bl.rate, 64, &M.timescale, 1, 400, 2, false);
        ui_scale_pop();
    }
#endif
}

#if defined(__ANDROID__)
/* compact two-line bar button: "TOOL" over the active mode */
static void mobile_bar_button(Rectangle r, const char *top, const char *sub,
                              bool lit, Color accent, float s) {
    Color bg = lit ? accent : (Color){ pal()->line.r, pal()->line.g,
                                       pal()->line.b, 140 };
    DrawRectangleRounded(r, 0.35f, 4, bg);
    float tpx = BAR_LABEL_PX * s;
    float spx = 9.5f * s;
    float th = (sub && *sub) ? tpx + spx + 1.0f * s : tpx;
    float y0 = r.y + (r.height - th) * 0.5f - tpx * 0.08f;
    Color fg = lit ? pal()->bg : pal()->dim;
    float tw = ui_w(top, tpx);
    ui_text(top, r.x + (r.width - tw) * 0.5f, y0, tpx, fg);
    if (sub && *sub) {
        float sw = ui_w(sub, spx);
        ui_text(sub, r.x + (r.width - sw) * 0.5f, y0 + tpx + 1.0f * s,
                spx, lit ? pal()->bg : (Color){ pal()->text.r, pal()->text.g,
                                                pal()->text.b, 230 });
    }
}
#endif

void matter_bar_draw(Rectangle bar) {
    float s = ui_s();
#if defined(__ANDROID__)
    matter_bar_layout(bar);      /* refreshes g_bar_s / g_bar_compact */
    s = g_bar_s;
#else
    matter_bar_layout(bar);      /* refreshes g_bar_stacked / g_bar_bs */
    s = g_bar_bs;
#endif
    DrawRectangleRec(bar, (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b,
#if defined(__ANDROID__)
                                   218
#else
                                   238
#endif
    });
    /* turn-51 chrome: lit from above - a faint theme wash fading down and
       an edge line that glows in the accent colour on the left, settling
       into a quiet hairline for the rest of the width */
    DrawRectangleGradientV((int)bar.x, (int)bar.y, (int)bar.width, (int)bar.height,
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 16 },
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 0 });
    {
        float gw = fminf(bar.width, 560.0f * s);
        DrawRectangleGradientH((int)bar.x, (int)bar.y, (int)gw, 1,
                               (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 220 },
                               (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
        if (bar.width > gw)
            DrawRectangle((int)(bar.x + gw), (int)bar.y, (int)(bar.width - gw), 1,
                          (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
    }
    matter_bar_layout(bar);

    static const char *EN[MAT_EMIT_COUNT] = { "CLOUD", "RADIAL", "VORTEX", "DRAG" };
    static const char *CN[3] = { "MIX", "(+)", "(-)" };
#if defined(__ANDROID__)
    int t = matter_tool();
    Color tc = t == MAT_TOOL_WALL  ? (Color){ 120, 235, 200, 255 } :
               t == MAT_TOOL_ERASE ? (Color){ 255, 120, 110, 255 } :
                                     (Color){ 255, 200, 120, 255 };
    if (g_bar_compact) {
        mobile_bar_button(g_bl.tool, "TOOL", matter_tool_name(t), true, tc, s);
        mobile_bar_button(g_bl.emit, "EMIT",
                          EN[clampi(M.emit_mode, 0, MAT_EMIT_COUNT - 1)],
                          M.emit_mode != 0, pal()->accent2, s);
        mobile_bar_button(g_bl.charge, "CHARGE",
                          CN[clampi(M.brush_charge, 0, 2)],
                          M.brush_charge != 0, (Color){ 255, 180, 120, 255 }, s);
        ui_button_draw(g_bl.reset, "RESET", false, pal()->accent, BAR_LABEL_PX * s);
    } else {
        ui_button_draw(g_bl.tool, F("TOOL %s", matter_tool_name(t)), true,
                       tc, BAR_LABEL_PX * s);
        ui_button_draw(g_bl.emit, F("EMIT %s", EN[clampi(M.emit_mode, 0, MAT_EMIT_COUNT - 1)]),
                       M.emit_mode != 0, pal()->accent2, BAR_LABEL_PX * s);
        ui_button_draw(g_bl.charge, F("CHARGE %s", CN[clampi(M.brush_charge, 0, 2)]),
                       M.brush_charge != 0, (Color){ 255, 180, 120, 255 }, BAR_LABEL_PX * s);
        ui_button_draw(g_bl.reset, "RESET", false, pal()->accent, BAR_LABEL_PX * s);
    }

    /* full-cell RATE control: label and value large, track and thumb sized
       for a fingertip instead of a mouse cursor.  While ERASE is selected
       the same cell becomes the ERASE TARGET button (tap = next target). */
    Rectangle r = g_bl.rate;
    if (t == MAT_TOOL_ERASE) {
        static const Color TCOL[MAT_ERASE_TARGET_COUNT] = {
            { 255, 120, 110, 255 }, { 120, 235, 200, 255 }, { 255, 200, 120, 255 }
        };
        int et = matter_erase_target();
        Color ec = TCOL[et];
        DrawRectangleRounded(r, 0.10f, 5,
                             (Color){ ec.r / 5, ec.g / 5, ec.b / 5, 215 });
        DrawRectangleRoundedLines(r, 0.10f, 5, (Color){ ec.r, ec.g, ec.b, 225 });
        ui_text("ERASE TARGET", r.x + 18.0f * s, r.y + 3.0f * s, 13.5f * s, pal()->dim);
        ui_text(matter_erase_target_name(et), r.x + 18.0f * s, r.y + 19.0f * s,
                22.0f * s, ec);
        ui_text("TAP TO CHANGE", r.x + 18.0f * s, r.y + 43.0f * s, 13.5f * s,
                (Color){ pal()->text.r, pal()->text.g, pal()->text.b, 230 });
    } else {
        DrawRectangleRounded(r, 0.10f, 5,
                             (Color){ pal()->panel.r + 8, pal()->panel.g + 8,
                                      pal()->panel.b + 12, 210 });
        ui_text("RATE", r.x + 18.0f * s, r.y + 5.0f * s, 14.0f * s, pal()->dim);
        ui_text_r(F("%d%%", M.timescale), r.x + r.width - 18.0f * s,
                  r.y + 1.0f * s, 24.0f * s, (Color){ 180, 160, 255, 255 });
        float tx = r.x + 18.0f * s, tw = r.width - 36.0f * s;
        float ty = r.y + 39.0f * s, th = 7.0f * s;
        DrawRectangleRounded((Rectangle){ tx, ty, tw, th }, 0.5f, 4,
                             (Color){ 55, 48, 85, 235 });
        float frac = (float)(M.timescale - 1) / 399.0f;
        if (frac > 0.0f)
            DrawRectangleRounded((Rectangle){ tx, ty, tw * frac, th }, 0.5f, 4,
                                 (Color){ 180, 160, 255, 255 });
        DrawRectangleRounded((Rectangle){ tx + tw * frac - 5.0f * s, ty - 9.0f * s,
                                          10.0f * s, th + 18.0f * s },
                             0.5f, 5, pal()->text);
    }
#else
    float lab = BAR_LABEL_PX * s;
    bool vals[5] = { M.gravity, M.bonds, M.freeze, M.wrap, M.bounce };
    for (int i = 0; i < 5; i++)
        ui_button_draw(g_bl.chip[i], BAR_CHIP_NAMES[i], vals[i], pal()->accent, lab);

    ui_button_draw(g_bl.emit, F("EMIT %s", EN[clampi(M.emit_mode, 0, MAT_EMIT_COUNT - 1)]),
                   M.emit_mode != 0, pal()->accent2, lab);
    ui_button_draw(g_bl.charge, F("CHARGE %s", CN[clampi(M.brush_charge, 0, 2)]),
                   M.brush_charge != 0, (Color){ 255, 186, 130, 255 }, lab);
    ui_button_draw(g_bl.reset, "RESET", false, pal()->accent, lab);

    /* selectable brushes: the active chip is filled in the tool colour, the
       same THREE modes Android cycles through with its TOOL button.
       turn-50 colour-blind pass: amber / blue / violet - three hues that
       stay apart for deuteranopes and protanopes, and every chip keeps its
       word label (POUR / WALL / ERASE) so colour is never the only cue. */
    {
        static const Color TOOL_COL[MAT_TOOL_COUNT] = {
            { 255, 205, 130, 255 }, { 120, 196, 255, 255 }, { 232, 150, 235, 255 }
        };
        int tool = matter_tool();
        for (int i = 0; i < MAT_TOOL_COUNT; i++)
            ui_button_draw(g_bl.tool[i], matter_tool_name(i), tool == i,
                           TOOL_COL[i], lab);
        /* turn-51: a quiet vertical divider sets the POUR / WALL / ERASE
           brush group apart from the simulation switches */
        if (!g_bar_stacked) {
            float dx = g_bl.reset.x + g_bl.reset.width + 7.5f * s;
            float dy = bar.y + 13.0f * s;
            DrawRectangle((int)dx, (int)dy, 1, (int)fmaxf(1.0f, 18.0f * s),
                          (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 190 });
        }
        /* ERASE selected: the legend line is replaced by the live target
           chips, so "erase what?" is one click away instead of a hidden mode */
        if (g_bl.erase_row) {
            static const Color TCOL[MAT_ERASE_TARGET_COUNT] = {
                { 232, 150, 235, 255 }, { 120, 196, 255, 255 }, { 255, 205, 130, 255 }
            };
            ui_text("ERASE TARGET", bar.x + 14.0f * s, g_bl.erase_chip[0].y + 4.0f * s,
                    12.5f * s, (Color){ pal()->text.r, pal()->text.g, pal()->text.b, 235 });
            int et = matter_erase_target();
            for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++)
                ui_button_draw(g_bl.erase_chip[i], matter_erase_target_name(i),
                               et == i, TCOL[i], 11.5f * s);
        }
    }
    /* RATE lives in its own small card so the bottom-right corner reads
       as a dedicated control surface, not a floating label */
    {
        Rectangle rc = { g_bl.rate.x - 8.0f * s, g_bl.rate.y - 2.0f * s,
                         g_bl.rate.width + 16.0f * s, g_bl.rate.height + 4.0f * s };
        DrawRectangleRounded(rc, 0.16f, 5,
                             (Color){ (unsigned char)(pal()->panel.r + 9),
                                      (unsigned char)(pal()->panel.g + 9),
                                      (unsigned char)(pal()->panel.b + 13), 150 });
        DrawRectangleRoundedLines(rc, 0.16f, 5,
                                  (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 170 });
        float dvx = g_bl.rate.x - 14.0f * s;
        DrawRectangle((int)dvx, (int)(g_bl.rate.y + 6.0f * s), 1, (int)fmaxf(1.0f, 42.0f * s),
                      (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 190 });
    }
    {
        float ratio = g_bar_bs / fmaxf(0.01f, ui_s_base());
        ui_scale_push(ratio);
        ui_slider_draw(g_bl.rate, 64, "RATE", M.timescale, 1, 400, F("%d%%", M.timescale),
                       "drag or wheel  (9 / 0)", (Color){ 190, 172, 255, 255 }, false, false);
        ui_scale_pop();
    }
    {
        const char *bl = F("BRUSH %d", M.brush);
        Color bc = (Color){ 255, 160, 224, 255 };
        float bw = ui_w(bl, 12.5f * s);
        float bx = g_bl.rate.x - 26.0f * s - bw;
        float by = g_bar_stacked ? g_bl.rate.y + 16.0f * s : bar.y + 12.0f * s;
        DrawCircleV((Vector2){ bx - 8.0f * s, by + 12.5f * s * 0.52f },
                    fmaxf(1.6f, 2.4f * s), bc);
        ui_text(bl, bx, by, 12.5f * s, bc);
    }
    if (!g_bl.erase_row && !g_bar_stacked && bar.width > 1240.0f * s) {
        ui_text("chips POUR / WALL / ERASE   (CTRL wall   SHIFT erase)   "
                "ERASE opens PARTICLES / WALLS / BOTH target   RIGHT blast   "
                "[ ] size   P charge",
                bar.x + 14.0f * s, bar.y + 44.0f * s, 11.5f * s,
                (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 240 });
    }
#endif
}

/* ------------------------------------------------------------------ */
/* input                                                              */
/* ------------------------------------------------------------------ */
int matter_brush_step(int dir) {
    float r0 = (float)M.brush;
    float d = (r0 < 10.0f) ? 1.0f : r0 * 0.13f;
    float r = r0 + (float)dir * d;
    if (r < 1.0f) r = 1.0f;
    if (r > 64.0f) r = 64.0f;
    if (r < 10.0f) r = floorf(r + 0.5f);
    M.brush = (int)r;
    return M.brush;
}

int matter_nbond(void) { return M.nbond; }
float matter_crystallinity(void) { return M.crystallinity; }
int matter_phase(void) { return M.phase; }

void matter_handle_keys(void) {
    /* CTRL+arrows belong to the panel layout (main.c layout_keys), not to
       the PHYSICS slider selection */
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (!ctrl) {
        if (IsKeyPressed(KEY_UP))    M.sel = (M.sel + MATP_COUNT - 1) % MATP_COUNT;
        if (IsKeyPressed(KEY_DOWN))  M.sel = (M.sel + 1) % MATP_COUNT;
        if (IsKeyPressed(KEY_LEFT))  ui_slider_nudge(PARAMS[M.sel].value, PARAMS[M.sel].vmin,
                                                     PARAMS[M.sel].vmax, PARAMS[M.sel].step, -1);
        if (IsKeyPressed(KEY_RIGHT)) ui_slider_nudge(PARAMS[M.sel].value, PARAMS[M.sel].vmin,
                                                     PARAMS[M.sel].vmax, PARAMS[M.sel].step, +1);
    }

    if (IsKeyPressed(KEY_G)) M.gravity = !M.gravity;
    if (IsKeyPressed(KEY_L)) {
        M.bonds = !M.bonds;
        if (M.bonds) { matter_weld_bonds(); dynamic_bonds(); }
    }
    if (IsKeyPressed(KEY_F)) M.freeze = !M.freeze;
    if (IsKeyPressed(KEY_B)) M.bounce = !M.bounce;
    if (IsKeyPressed(KEY_W)) M.wrap = !M.wrap;
    if (IsKeyPressed(KEY_P)) M.brush_charge = (M.brush_charge + 1) % 3;
    {
        static float brush_cd = 0.0f;
        brush_cd -= GetFrameTime();
        if (brush_cd < 0.0f) brush_cd = 0.0f;
        bool bu = IsKeyDown(KEY_RIGHT_BRACKET), bd = IsKeyDown(KEY_LEFT_BRACKET);
        bool fresh = (bu && IsKeyPressed(KEY_RIGHT_BRACKET)) || (bd && IsKeyPressed(KEY_LEFT_BRACKET));
        if ((bu || bd) && (fresh || brush_cd <= 0.0f)) {
            matter_brush_step(bu ? +1 : -1);
            brush_cd = 0.06f;
        }
    }
    if (IsKeyPressed(KEY_J)) M.emit_mode = (M.emit_mode + 1) % MAT_EMIT_COUNT;
    if (IsKeyPressed(KEY_R)) matter_reset(M.seed);
    if (IsKeyPressed(KEY_N)) {
        uint32_t ns = M.seed * 1664525u + 1013904223u;
        if (ns == 0) ns = 1;
        matter_reset(ns);
    }
    if (IsKeyPressed(KEY_C) && M.canvas)
        memset(M.canvas, 0, canvas_bytes());
    for (int i = 0; i < MAT_STYLE_COUNT; i++)
        if (IsKeyPressed(KEY_ONE + i)) M.style = i;
    if (IsKeyPressed(KEY_F6)) M.psize = 1 + (M.psize % 4);
    if (IsKeyPressed(KEY_F7)) matter_reset_preset((M.world_preset + 1) % MAT_WORLD_COUNT);
    if (IsKeyPressed(KEY_F8)) matter_set_size((M.size_preset + 1) % MAT_SIZE_COUNT);

    /* rate uses 9 / 0: the brackets drive the brush, the full stop steps the
       simulation and X is the blast, so the rate gets its own pair */
    if (IsKeyPressed(KEY_NINE)) M.timescale = clampi(M.timescale - 5, 1, 400);
    if (IsKeyPressed(KEY_ZERO)) M.timescale = clampi(M.timescale + 5, 1, 400);
}

void matter_handle_input(const Cam *cam, Rectangle top, Rectangle bottom) {
    Vector2 mp = ui_mouse();
    if (CheckCollisionPointRec(mp, top) || CheckCollisionPointRec(mp, bottom)) {
        g_ui_capture = true;
        return;
    }
    if (g_ui_capture || ui_slider_busy()) return;

    Vector2 tl = cam_to_screen(cam, 0.0f, 0.0f);
    Rectangle dst = { tl.x, tl.y, (float)M.w * cam->zoom, (float)M.h * cam->zoom };
    bool in_world = CheckCollisionPointRec(mp, dst);
    Vector2 w = cam_from_screen(cam, mp);
    bool ctrl  = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);

    /* keyboard equivalents at the cursor, so the whole vocabulary is
       reachable without synthetic mouse input (and on trackpads)   */
    if (in_world) {
        if (IsKeyPressed(KEY_V)) spawn_at(w.x, w.y, 40 + M.brush * 6);
        if (IsKeyPressed(KEY_X)) matter_blast(w.x, w.y, 60.0f + (float)M.brush * 2.0f, 180.0f);
        if (IsKeyPressed(KEY_E)) erase_dab_at(w.x, w.y);
    }

    if (!in_world) return;

    if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
        matter_apply_tool_at(w.x, w.y, ctrl, shift);
    }
    if (IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
        matter_blast(w.x, w.y, 60.0f + (float)M.brush * 2.0f, 180.0f);
    }
}

/* ------------------------------------------------------------------ */
/* save / load                                                        */
/* ------------------------------------------------------------------ */
#define MAT_MAGIC 0x4D415432u   /* "MAT2" */

typedef struct {
    uint32_t magic, version;
    uint32_t seed, count, nbond;
    int32_t w, h, size_preset, world_preset, style, psize;
    int32_t brush_charge, emit_mode;
    int32_t mass_scale, charge_str, bond_stiff, pressure, cohesion, restitution, friction;
    int32_t heat, emit_speed, pglow, timescale;
    uint8_t gravity, bonds, freeze, wrap, bounce;
} SaveHdr;

bool matter_save(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    SaveHdr h;
    memset(&h, 0, sizeof(h));
    h.magic = MAT_MAGIC; h.version = 4;
    h.seed = M.seed; h.count = (uint32_t)M.count; h.nbond = (uint32_t)M.nbond;
    h.w = M.w; h.h = M.h;
    h.size_preset = M.size_preset; h.world_preset = M.world_preset;
    h.style = M.style; h.psize = M.psize;
    h.brush_charge = M.brush_charge; h.emit_mode = M.emit_mode;
    h.mass_scale = M.mass_scale; h.charge_str = M.charge_str; h.bond_stiff = M.bond_stiff;
    h.pressure = M.pressure; h.cohesion = M.cohesion;
    h.restitution = M.restitution; h.friction = M.friction;
    h.heat = M.heat; h.emit_speed = M.emit_speed; h.pglow = M.pglow; h.timescale = M.timescale;
    h.gravity = M.gravity ? 1 : 0; h.bonds = M.bonds ? 1 : 0; h.freeze = M.freeze ? 1 : 0;
    h.wrap = M.wrap ? 1 : 0; h.bounce = M.bounce ? 1 : 0;
    bool ok = fwrite(&h, sizeof(h), 1, f) == 1;
    if (ok && M.count > 0) ok = fwrite(M.p, sizeof(MatP), (size_t)M.count, f) == (size_t)M.count;
    if (ok) {
        for (int id = 0; id < M.nbond; id++) {
            if (fwrite(&M.bond[id].a, sizeof(int), 1, f) != 1 ||
                fwrite(&M.bond[id].b, sizeof(int), 1, f) != 1 ||
                fwrite(&M.bond[id].rest, sizeof(float), 1, f) != 1) { ok = false; break; }
        }
    }
    if (ok) ok = fwrite(M.wall, 1, (size_t)WC, f) == (size_t)WC;
    fclose(f);
    return ok;
}

bool matter_load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    SaveHdr h;
    if (fread(&h, sizeof(h), 1, f) != 1 || h.magic != MAT_MAGIC || h.version != 4u ||
        h.count > (uint32_t)MAT_MAXP || h.nbond > (uint32_t)M.bond_cap ||
        (h.w != 512 && h.w != 1024 && h.w != 1536) ||
        (h.h != 288 && h.h != 576 && h.h != 864)) {
        fclose(f);
        return false;
    }
    /* the file's world size decides the effective cap before the particle
       buffer is filled; the configured cap still bounds it */
    int wcap = matter_world_capacity(h.w, h.h);
    int cap = clampi(M.cap_want, 256, MAT_MAXP);
    if (cap > wcap) cap = wcap;
    if (h.count > (uint32_t)cap) {
        fclose(f);
        return false;
    }

    /* Stage the whole file before touching the live world.  The old loader
       wrote straight into M.p/M.count and only then discovered a short
       read, so a truncated save left the current world replaced by a
       half-read one (a failed load must be a no-op). */
    MatP   *stage_p = NULL;
    int    *stage_a = NULL, *stage_b = NULL;
    float  *stage_r = NULL;
    uint8_t *stage_w = NULL;
    bool ok = true;
    if (h.count > 0) {
        stage_p = (MatP *)malloc((size_t)h.count * sizeof(MatP));
        if (!stage_p || fread(stage_p, sizeof(MatP), (size_t)h.count, f) != (size_t)h.count)
            ok = false;
    }
    if (ok && h.nbond > 0) {
        stage_a = (int *)malloc((size_t)h.nbond * sizeof(int));
        stage_b = (int *)malloc((size_t)h.nbond * sizeof(int));
        stage_r = (float *)malloc((size_t)h.nbond * sizeof(float));
        if (!stage_a || !stage_b || !stage_r) ok = false;
        for (uint32_t id = 0; ok && id < h.nbond; id++) {
            if (fread(&stage_a[id], sizeof(int), 1, f) != 1 ||
                fread(&stage_b[id], sizeof(int), 1, f) != 1 ||
                fread(&stage_r[id], sizeof(float), 1, f) != 1) ok = false;
        }
    }
    if (ok) {
        stage_w = (uint8_t *)malloc((size_t)WC);
        if (!stage_w || fread(stage_w, 1, (size_t)WC, f) != (size_t)WC) ok = false;
    }
    fclose(f);
    if (!ok) {
        free(stage_p); free(stage_a); free(stage_b); free(stage_r); free(stage_w);
        return false;
    }

    /* Commit: everything is in hand, nothing below can fail.  Set the live
       cap first so bond_reset() clears the whole degree table the file is
       allowed to use. */
    if (h.count > 0) memcpy(M.p, stage_p, (size_t)h.count * sizeof(MatP));
    M.cap = cap;
    M.count = (int)h.count;
    bond_reset();
    for (uint32_t id = 0; id < h.nbond; id++) {
        int a = stage_a[id], b = stage_b[id];
        if (a < 0 || b < 0 || a >= M.count || b >= M.count) continue;
        bond_add(a, b, stage_r[id]);
    }
    memcpy(M.wall, stage_w, (size_t)WC);
    free(stage_p); free(stage_a); free(stage_b); free(stage_r); free(stage_w);

    M.seed = h.seed;
    M.w = h.w; M.h = h.h;
    M.size_preset = clampi(h.size_preset, 0, MAT_SIZE_COUNT - 1);
    M.world_preset = clampi(h.world_preset, 0, MAT_WORLD_COUNT - 1);
    M.style = clampi(h.style, 0, MAT_STYLE_COUNT - 1);
    M.psize = clampi(h.psize, 1, 4);
    M.brush_charge = clampi(h.brush_charge, 0, 2);
    M.emit_mode = clampi(h.emit_mode, 0, MAT_EMIT_COUNT - 1);
    M.mass_scale = clampi(h.mass_scale, 10, 400);
    M.charge_str = clampi(h.charge_str, 0, 200);
    M.bond_stiff = clampi(h.bond_stiff, 0, 200);
    M.pressure = clampi(h.pressure, 0, 200);
    M.cohesion = clampi(h.cohesion, 0, 200);
    M.restitution = clampi(h.restitution, 0, 100);
    M.friction = clampi(h.friction, 0, 100);
    M.heat = clampi(h.heat, 0, 200);
    M.emit_speed = clampi(h.emit_speed, 0, 300);
    M.pglow = clampi(h.pglow, 0, 100);
    M.timescale = clampi(h.timescale, 1, 400);
    M.gravity = h.gravity != 0;
    M.bonds = h.bonds != 0;
    M.freeze = h.freeze != 0;
    M.wrap = h.wrap != 0;
    M.bounce = h.bounce != 0;
    M.wall_dirty = true;
    M.fit_requested = true;
    M.mass_scale_cur = M.mass_scale;
    if (M.canvas) canvas_clear();
    trace_clear(&M.speed_trace);
    stats_clear();
    rng_seed(&M.rng, (uint64_t)M.seed * 2246822519u + 7u);
    return true;
}






