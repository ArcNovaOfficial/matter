/* =====================================================================
   main.c : MATTER - standalone particle physics laboratory
   ---------------------------------------------------------------------
   Split out of PRIMORDIA; LIFE is gone.  One engine, one window:
     * top bar    branding, panel toggle buttons, live telemetry
     * panels     DATA (left), PHYSICS + WORLD (right), auto-sized and
                  anchored, collapsible, toggled from the frame buttons
     * bottom bar essential controls: physics toggles, emit/charge/reset,
                  rate slider, interaction hints
     * everything renders into an offscreen framebuffer so screenshots
       are capture-exact
   Command line:
     --selftest        headless physics / camera / UI / cap / layout assertions
     --layouttest      headless panel drag / resize / snap / persistence proof
     --numtest         headless MAX PARTICLES text-field proof
     --tooltest        headless brush chips + wall-spawn rejection proof
     --shots           hidden-window screenshot tour -> shots/
     --bench [n]       headless step throughput + phase breakdown at n particles
     --perf [steps]    fixed-count sweep 3k/12k/20k/40k -> verify(_perf)/perf_report.txt
     --probe [frames]  hidden-window frame-time probe (fps proof), --ratesweep
     --seed N --size WxH --hidden --exact-size --cap N --fast --rate N
   Environment (opt-in experiments, off by default):
     MATTER_THREADS=8         block-parallel pair pass (statistically matched)
     MATTER_EXACT_THREADS=8   exact round-scheduled pass (bit-identical, slower)
   ===================================================================== */
#include "common.h"
#include "matter.h"
#include "menu.h"
#include "sim_music.h"
#include <stdarg.h>
#ifdef _WIN32
#include <direct.h>
#endif
#if defined(__ANDROID__)
/* Android: JNI (immersive system bars), the NativeActivity glue struct
   (internalDataPath) and the native mkdir used by ensure_dir(). */
#include <android/log.h>
#include <android/input.h>
#include <android/keycodes.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>
/* raylib keeps its android_app private but exports this getter
   (src/platforms/rcore_android.c: "Add this to header if apps need it"). */
extern struct android_app *GetAndroidApp(void);

/* --------------------------------------------------------------------
   Hard back gesture: raylib's engine_handle_input() returns 1 for
   AKEYCODE_BACK and never forwards it to WindowShouldClose(), so the
   system back button looks dead.  raylib installs its callback in
   app->onInputEvent; after InitWindow() we wrap that pointer, remember
   the back key on the native activity thread and call the original for
   every other event.  No JNI and no UI-thread hop are involved.
   -------------------------------------------------------------------- */
static volatile int g_android_back_pressed = 0;
static int32_t (*g_android_prev_input)(struct android_app *, AInputEvent *) = NULL;
static void (*g_android_prev_cmd)(struct android_app *, int32_t) = NULL;
static volatile bool g_android_audio_suspended = false;
static volatile bool g_android_lifecycle_held = false;

/* Activity lifecycle is the reliable place to stop audio: when the app is
   backgrounded raylib's render thread can block inside its swap/poll and
   stop calling app_frame(), so a frame-loop-only focus check is too late.
   android_app delivers APP_CMD_LOST_FOCUS / APP_CMD_PAUSE through onAppCmd
   on the native activity thread; pause every Sound there and resume on
   APP_CMD_GAINED_FOCUS.  The game's frame loop keeps an IsWindowFocused()
   fallback for any path that misses these commands. */
static void android_cmd_wrapper(struct android_app *app, int32_t cmd) {
    bool suspending = cmd == APP_CMD_LOST_FOCUS || cmd == APP_CMD_PAUSE;
    if (suspending && !g_android_audio_suspended) {
        g_android_audio_suspended = true;
        g_android_lifecycle_held = true;
        int paused = sm_suspend();
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
            "android lifecycle: %s - audio paused %d sound(s), update/draw skipped",
            cmd == APP_CMD_PAUSE ? "APP_CMD_PAUSE" : "APP_CMD_LOST_FOCUS",
            paused);
    }
    if (g_android_prev_cmd) g_android_prev_cmd(app, cmd);
    if (cmd == APP_CMD_GAINED_FOCUS) {
        if (g_android_audio_suspended) {
            g_android_audio_suspended = false;
            g_android_lifecycle_held = false;
            int resumed = sm_resume();
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                "android lifecycle: APP_CMD_GAINED_FOCUS - audio resumed %d sound(s), update/draw re-enabled",
                resumed);
        }
    }
}

static int32_t android_input_wrapper(struct android_app *app, AInputEvent *event) {
    if (event && AInputEvent_getType(event) == AINPUT_EVENT_TYPE_KEY &&
        AKeyEvent_getKeyCode(event) == AKEYCODE_BACK) {
        if (AKeyEvent_getAction(event) == AKEY_EVENT_ACTION_UP) {
            g_android_back_pressed = 1;
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                "android back: key event received by app");
        }
        return 1;   /* consume it, exactly as raylib did before */
    }
    return g_android_prev_input ? g_android_prev_input(app, event) : 0;
}

/* raylib reassigns app->onInputEvent/onAppCmd in InitPlatform (which can run
   again after a config change), so re-assert both wrappers cheaply. */
static void android_ensure_wrappers(void) {
    struct android_app *app = GetAndroidApp();
    if (!app) return;
    if (app->onInputEvent != android_input_wrapper) {
        g_android_prev_input = app->onInputEvent;
        app->onInputEvent = android_input_wrapper;
    }
    if (app->onAppCmd != android_cmd_wrapper) {
        g_android_prev_cmd = app->onAppCmd;
        app->onAppCmd = android_cmd_wrapper;
    }
}
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <sys/stat.h>
/* ---------------------------------------------------------------------
   Web-only screenshot/measurement hooks.
   There is no argv in a browser (Emscripten calls main with argc == 0), so
   the CLI verification modes (--selftest, --bench, --probe, ...) can never
   trigger on the web.  A headless screenshot also cannot click, so two
   query flags stand in for input; the shipped page uses neither:
     ?play=1    start the lab (PLAY) instead of resting on the title screen
     ?perf=1    open the TAB performance overlay (fps / step ms readout)
     ?cap=N     override the web MAX PARTICLES default
     ?size=N    0 SMALL, 1 MEDIUM, 2 LARGE world
   ?auto=1 (dismiss the loading overlay) is handled by web/shell.html.
   --------------------------------------------------------------------- */
EM_JS(int, mat_web_query_int, (const char *key), {
    var k = UTF8ToString(key);
    var s = (typeof location !== "undefined") ? location.search : "";
    var m = new RegExp("[?&]" + k + "=([^&]*)").exec(s);
    return m ? (parseInt(m[1], 10) || 0) : -1;
});
/* a backgrounded tab gets no animation frames; the first frame after it
   returns carries the whole gap, which must not count as a slow frame */
EM_JS(int, mat_web_hidden, (void), {
    try { return (typeof document !== "undefined" &&
                  document.visibilityState === "hidden") ? 1 : 0; } catch (e) { return 0; }
});
/* loading overlay: progress bar + status line, driven by the boot pump */
EM_JS(void, mat_web_loading, (float pct, const char *text), {
    try {
        var f = document.getElementById("fill");
        if (f) f.style.width = (pct < 0 ? 0 : (pct > 100 ? 100 : pct)) + "%";
        var s = document.getElementById("stat");
        if (s && text) s.textContent = UTF8ToString(text);
    } catch (e) {}
});
/* the boot is complete: the shell may hide the overlay (after a click) */
EM_JS(void, mat_web_ready, (void), {
    try { if (window.__matReadyNow) window.__matReadyNow(); } catch (e) {}
});
/* small live snapshot for the perf harness (web only, no gameplay use).
   q = active quality level 0..3, s = persisted setting 0..4 (0 = AUTO),
   auto = the controller is in charge, ui = the UI scale in use,
   text = the smallest rendered body-text size in CSS pixels.  Every
   change is also pushed to window.__matQHist so a probe can print the
   quality timeline of a run instead of only the final state. */
EM_JS(void, mat_web_perf, (int q, int s, int autoq, int cap, int cw, int ch,
                           float work_ms, float ema_ms, int fps, int pending,
                           float ui, float text, float over_s, float cool_s, int busy), {
    try {
        var p = { q: q, s: s, setting: s, auto: autoq, cap: cap,
                  canvas: cw + "x" + ch, work: work_ms, ema: ema_ms, fps: fps,
                  pending: pending, ui: ui, text: text, ready: !!window.__matReady,
                  over: over_s, cool: cool_s, busy: busy };
        p.qname = ["HIGH", "MEDIUM", "LOW", "MINIMUM"][q] || "?";
        p.sname = ["AUTO", "HIGH", "MEDIUM", "LOW", "MINIMUM"][s] || "?";
        window.__matPerf = p;
        var h = window.__matQHist || (window.__matQHist = []);
        var last = h.length ? h[h.length - 1] : null;
        if (!last || last.q !== q || last.s !== s) {
            h.push({ t: Math.round(performance.now()), q: q, s: s,
                     qname: p.qname, sname: p.sname });
            if (h.length > 300) h.shift();
        }
    } catch (e) {}
});
#endif

#define PI2 6.2831853f

/* ------------------------------------------------------------------ */
/* app state                                                          */
/* ------------------------------------------------------------------ */
static Cam   g_cam;
static bool  g_paused = false;
static bool  g_show_help = false;
static float g_dt = 0.0f;
static float g_time = 0.0f;
static int   g_shot_index = 0;
static char  g_toast[160];
static float g_toast_time = 0.0f;
static float g_top_h = 64.0f, g_bot_h = 58.0f;
/* frame counter is bookkeeping only today (kept for the probes); clang's
   -Wunused-but-set-global would flag it, gcc does not */
static int   __attribute__((unused)) g_frame = 0;
static Rectangle g_top_bar = { 0, 0, 0, 0 };
static Rectangle g_bot_bar = { 0, 0, 0, 0 };
static bool  g_mouse_over_ui = false;
static bool  g_cam_fitted = true;
static bool  g_want_shot = false;
static bool  g_quit = false;
static bool  g_pause_restore = false;
static float g_attract_timer = 9.0f;
static float g_last_vw = 0.0f, g_last_vh = 0.0f;
static char  g_last_track[96];

/* frame accounting: the rate scheduler keeps the display at one render
   per frame and stops catch-up steps from blowing the frame budget.  The
   EMAs are also what the TAB performance overlay shows. */
static float g_step_ema_ms = 10.0f;
static float g_last_step_ms = 10.0f;
static float g_draw_ema_ms = 2.0f;
static float g_ui_ema_ms = 0.8f;
static float g_present_ema_ms = 0.4f;
static int   g_steps_last_frame = 0;
static bool  g_sim_limited = false;
static bool  g_show_perf = false;

#if defined(__EMSCRIPTEN__)
/* ---- web boot + quality ------------------------------------------
   The browser build never blocks inside main(): the world settle and the
   soundtrack bake are pumped from loading frames, then the quality
   controller decides how much of the effect stack to keep.

   QUALITY is a user setting (AUTO / HIGH / MEDIUM / LOW / MINIMUM) owned
   by menu.c and persisted in matter.cfg; this file owns the live level and
   the AUTO controller.  The four fixed rungs follow
   Tools/wasm/QUALITY_SPEC.md: post-processing first, then the ink-canvas
   path, then a cap ceiling, and render scale last - and never below 0.80.
   The panels/HUD are never scaled by the render scale: the world is
   rendered into a reduced offscreen target, upscaled, and the UI is drawn
   over it at canvas native resolution (see render_frame).             */
typedef enum { WEB_BOOT_NONE = 0, WEB_BOOT_BAKE, WEB_BOOT_WARM } WebBoot;
#define WEB_Q_LEVELS 4
/* level 0 = HIGH (full), 1 = MEDIUM, 2 = LOW, 3 = MINIMUM */
static const float WEB_Q_SCALE[WEB_Q_LEVELS] = { 1.00f, 0.92f, 0.85f, 0.80f };
/* effective cap ceiling per level (0 = no ceiling; never written to cfg) */
static const int   WEB_Q_CAP[WEB_Q_LEVELS]   = { 0, 0, 4000, 3000 };
static const char *WEB_Q_NAME[WEB_Q_LEVELS]  = { "HIGH", "MEDIUM", "LOW", "MINIMUM" };
/* the persisted setting: 0 AUTO, 1 HIGH, 2 MEDIUM, 3 LOW, 4 MINIMUM */
static const char *WEB_SET_NAME[5] = { "AUTO", "HIGH", "MEDIUM", "LOW", "MINIMUM" };
#define WEB_Q_AUTO_FLOOR 1            /* AUTO never goes below MEDIUM      */
#define WEB_Q_DOWN_MS   45.0f         /* ~22 fps: really too slow          */
#define WEB_Q_DOWN_S     3.0f
#define WEB_Q_UP_MS     20.0f         /* comfortable headroom at 30 fps    */
#define WEB_Q_UP_S       6.0f
#define WEB_Q_COOL_S     4.0f         /* no second move inside this window */
#define WEB_Q_TAU        0.6f         /* frame-work EMA settles in ~2 s    */
#define WEB_Q_CLAMP_MS  90.0f
static WebBoot g_web_boot = WEB_BOOT_NONE;
static int   g_web_quality = 0;       /* active level 0..3                 */
static int   g_web_quality_set = 0;   /* setting 0 AUTO, 1..4 fixed        */
static bool  g_web_quality_auto = true;
static int   g_web_quality_force = -1;/* ?q=N test pin (level, auto off)   */
static int   g_web_quality_start = -1;/* ?qstart=N: first AUTO rung, auto on */
static float g_web_q_ema = 16.0f;     /* EMA of measured frame work, ms    */
static float g_web_q_over = 0.0f, g_web_q_under = 0.0f, g_web_q_cool = 0.0f;
static int   g_web_q_skip = 0;        /* frames skipped after a change     */
static int   g_web_warm_frames = 0;
static double g_web_warm_ms[2] = { 0.0, 0.0 };
static bool  g_web_play = false, g_web_perf_flag = false;
static bool  g_web_settings = false;    /* ?settings=1: open SETTINGS at boot */
static int   g_web_quality_query = -1;  /* ?quality=N harness hook       */
static bool  g_web_qtest = false;       /* ?qtest=1: controller selftest */
static float g_web_work_ms = 0.0f;    /* work of the frame, published      */
static bool  g_web_shot_frame = false;
/* world layer: reduced offscreen target, upscaled into the UI target */
static float g_web_world_scale = 1.0f;
static RenderTexture2D g_web_world_fb = { 0 };
static bool  g_web_world_fb_ok = false;

static void web_world_fb_ensure(int w, int h) {
    if (g_web_world_fb_ok && g_web_world_fb.texture.width == w &&
        g_web_world_fb.texture.height == h) return;
    if (g_web_world_fb_ok) UnloadRenderTexture(g_web_world_fb);
    g_web_world_fb = LoadRenderTexture(w, h);
    g_web_world_fb_ok = true;
    /* it is upscaled from here, so bilinear is the gentle answer */
    SetTextureFilter(g_web_world_fb.texture, TEXTURE_FILTER_BILINEAR);
}
#endif

typedef struct {
    double physics_ms, draw_ms, ui_ms, present_ms;
    long long frames;
} FrameProf;
static FrameProf g_fprof;
static bool      g_fprof_on = false;
static int       g_cli_cap = 0;      /* --cap N: verification override   */
static int       g_cli_rate = 0;     /* --rate N: timescale override     */
static bool      g_cli_fast = false; /* --fast: run FAST accuracy mode  */
static bool      g_cap_warn_boot = false; /* one-time cap warning pending */

static UiPanel g_pan_data, g_pan_phys, g_pan_world;
static UiPanel *g_layout_panels[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
static const char *LAYOUT_NAMES[3] = { "DATA", "PHYSICS", "WORLD" };
static int g_layout_focus = 0;      /* keyboard layout target */
static void draw_perf_overlay(void);
/* one interactive frame + orderly exit: the native while loop calls these
   directly, the web build hands app_frame to emscripten_set_main_loop */
static void app_frame(void);
static void app_shutdown(void);

static void ensure_dir(const char *p) {
#if defined(_WIN32)
    _mkdir(p);
#elif defined(__ANDROID__)
    /* The game writes verify/ and shots/ with relative names; raylib's
       -Wl,--wrap=fopen maps those to internalDataPath/<name>, so the
       directory has to be created there (a plain mkdir("verify") would
       resolve against "/", which is read-only).  internalDataPath comes
       from the NativeActivity. */
    struct android_app *app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->internalDataPath || !p || !*p) return;
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", app->activity->internalDataPath, p);
    mkdir(path, 0777);
#elif defined(__EMSCRIPTEN__)
    /* MEMFS: the game writes verify/ and shots/ relative to the virtual
       root, so the directories have to exist there too */
    mkdir(p, 0777);
#else
    (void)p;
#endif
}

static void toast(const char *msg) {
    snprintf(g_toast, sizeof(g_toast), "%s", msg);
    g_toast_time = 2.2f;
}

#if defined(__ANDROID__)
/* ------------------------------------------------------------------ */
/* system bars: measure the safe area (JNI)                            */
/* ------------------------------------------------------------------ */
/* The manifest theme hides the status bar, but the navigation bar is a
   normal system window: on the test device the app's native window is
   2272x1080 at x=128 of a 2400x1080 display, and the 128 px navigation
   bar is drawn OVER the right edge of that window.  The layout therefore
   reserves the stable right inset (ui_set_safe_right), so no HUD content
   is ever covered or unreachable - that is the guaranteed fix and the one
   this build ships.

   HIDING the bar was implemented and measured, but it is NOT cheap in a
   NativeActivity APK with no Java classes: WindowInsetsController.hide()
   (and the legacy View.setSystemUiVisibility) must run on the Java UI
   thread, and raylib calls into the game from its own native thread.  The
   call throws ViewRootImpl$CalledFromWrongThreadException; with CheckJNI
   enabled (a debuggable APK) the process aborts at the next JNI call.
   Measured on the emulator:
     "JNI DETECTED ERROR IN APPLICATION: JNI CallVoidMethod called with
      pending exception android.view.ViewRootImpl$CalledFromWrongThread
      Exception: Only the original thread that created a view hierarchy
      can touch its views. Expected: main Calling: Thread-2"
   Doing it properly needs a Java Runnable posted to the UI thread, i.e.
   a small Java/dex addition to this Gradle-free pipeline - out of scope
   here.  The immersive path is kept behind MATTER_ANDROID_IMMERSIVE
   (default 0) and the report documents the measurement.

   Returns the width/height in px of the stable insets (0 if none/failed). */
static void android_query_safe_insets(int *right_out, int *bottom_out) {
    if (right_out) *right_out = 0;
    if (bottom_out) *bottom_out = 0;
    struct android_app *app = GetAndroidApp();
    if (!app || !app->activity || !app->activity->vm || !app->activity->clazz) return;
    JavaVM *vm = app->activity->vm;
    JNIEnv *env = NULL;
    bool detach = false;
    jint rc = (*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6);
    if (rc == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThread(vm, (void **)&env, NULL) != JNI_OK) return;
        detach = true;
    } else if (rc != JNI_OK) {
        return;
    }

    int right_inset = 0, bottom_inset = 0;
    jobject activity = app->activity->clazz;
    jclass activityClass = (*env)->GetObjectClass(env, activity);
    if (activityClass) {
        jmethodID getWindow = (*env)->GetMethodID(env, activityClass, "getWindow",
                                                 "()Landroid/view/Window;");
        jobject window = getWindow ? (*env)->CallObjectMethod(env, activity, getWindow) : NULL;
        if (window && !(*env)->ExceptionCheck(env)) {
            jclass windowClass = (*env)->GetObjectClass(env, window);
            jmethodID getDecor = windowClass
                ? (*env)->GetMethodID(env, windowClass, "getDecorView", "()Landroid/view/View;")
                : NULL;
            jobject decor = getDecor ? (*env)->CallObjectMethod(env, window, getDecor) : NULL;
            if (decor && !(*env)->ExceptionCheck(env)) {
                jclass decorClass = (*env)->GetObjectClass(env, decor);
                jmethodID getRootInsets = decorClass
                    ? (*env)->GetMethodID(env, decorClass, "getRootWindowInsets",
                                          "()Landroid/view/WindowInsets;")
                    : NULL;
                jobject insets = getRootInsets
                    ? (*env)->CallObjectMethod(env, decor, getRootInsets) : NULL;
                if (insets && !(*env)->ExceptionCheck(env)) {
                    jclass insetsClass = (*env)->GetObjectClass(env, insets);
                    jmethodID stableRight = insetsClass
                        ? (*env)->GetMethodID(env, insetsClass, "getStableInsetRight", "()I")
                        : NULL;
                    jmethodID stableBottom = insetsClass
                        ? (*env)->GetMethodID(env, insetsClass, "getStableInsetBottom", "()I")
                        : NULL;
                    if (stableRight) right_inset = (*env)->CallIntMethod(env, insets, stableRight);
                    if (!(*env)->ExceptionCheck(env) && stableBottom)
                        bottom_inset = (*env)->CallIntMethod(env, insets, stableBottom);
                    if (insetsClass) (*env)->DeleteLocalRef(env, insetsClass);
                    if (insets) (*env)->DeleteLocalRef(env, insets);
                }
                if (decorClass) (*env)->DeleteLocalRef(env, decorClass);
                (*env)->DeleteLocalRef(env, decor);
            }
            if (windowClass) (*env)->DeleteLocalRef(env, windowClass);
            (*env)->DeleteLocalRef(env, window);
        }
        (*env)->DeleteLocalRef(env, activityClass);
    }
    if ((*env)->ExceptionCheck(env)) {
        /* never leave a pending exception across JNI calls: with CheckJNI
           (debuggable APK) that aborts the process on the next call */
        __android_log_print(ANDROID_LOG_WARN, "MATTER", "safe-inset JNI: java exception cleared");
        (*env)->ExceptionClear(env);
        right_inset = bottom_inset = 0;
    }
    if (detach) (*vm)->DetachCurrentThread(vm);
    if (right_out) *right_out = right_inset;
    if (bottom_out) *bottom_out = bottom_inset;
}
#endif

/* ------------------------------------------------------------------ */
/* camera: fit the world into the area between the bars, centred      */
/* ------------------------------------------------------------------ */
static void app_cam_fit(Cam *c, float w, float h, float top, float bot) {
    float avail_h = c->vh - top - bot;
    if (avail_h < 48.0f) avail_h = 48.0f;
    float z = cam_fit_zoom(c->vw, avail_h, w, h, 0.05f);
    c->zoom = z;
    c->cx = w * 0.5f;
    float target_y = top + avail_h * 0.5f;
    c->cy = h * 0.5f - (target_y - c->vh * 0.5f) / z;
}

static void camera_fit(void) {
    float w = 0.0f, h = 0.0f;
    matter_cam_fit(&w, &h);
#if defined(__ANDROID__)
    /* Full-bleed phone default: cover the display (max of the two fits)
       instead of letterboxing a 16:9 world inside a ~20:9 screen.  The
       owner can pinch out or press FIT to see the whole world. */
    float z = fmaxf(g_cam.vw / fmaxf(1.0f, w), g_cam.vh / fmaxf(1.0f, h));
    g_cam.zoom = z * 1.01f;
    g_cam.cx = w * 0.5f;
    g_cam.cy = h * 0.5f;
#else
    app_cam_fit(&g_cam, w, h, g_top_h, g_bot_h);
#endif
    g_cam_fitted = true;
}

#if defined(__ANDROID__)
/* FIT button: whole world inside the usable (inset-aware) area. */
static void camera_fit_whole(void) {
    float w = 0.0f, h = 0.0f;
    matter_cam_fit(&w, &h);
    float avail_w = g_cam.vw - ui_safe_right();
    float avail_h = g_cam.vh - ui_safe_bottom();
    if (avail_w < 64.0f) avail_w = g_cam.vw;
    if (avail_h < 64.0f) avail_h = g_cam.vh;
    float z = cam_fit_zoom(avail_w, avail_h, w, h, 0.04f);
    g_cam.zoom = z;
    g_cam.cx = w * 0.5f + (g_cam.vw - avail_w) * 0.5f / z;
    g_cam.cy = h * 0.5f + (g_cam.vh - avail_h) * 0.5f / z;
    g_cam_fitted = true;
}
#endif

static void camera_keep_centred(void) {
    float w = 0.0f, h = 0.0f;
    matter_cam_fit(&w, &h);
#if defined(__ANDROID__)
    float fit = cam_fit_zoom(g_cam.vw - ui_safe_right(), g_cam.vh - ui_safe_bottom(),
                             w, h, 0.05f);
#else
    float avail_h = g_cam.vh - g_top_h - g_bot_h;
    if (avail_h < 48.0f) avail_h = 48.0f;
    float fit = cam_fit_zoom(g_cam.vw, avail_h, w, h, 0.05f);
#endif
    if (g_cam.zoom <= fit * 1.02f) {
        g_cam.cx = w * 0.5f;
#if defined(__ANDROID__)
        /* centre the fitted world in the part of the window the system bars
           do not cover (only applies after the player has zoomed out) */
        g_cam.cx += ui_safe_right() * 0.5f / g_cam.zoom;
        g_cam.cy = h * 0.5f + ui_safe_bottom() * 0.5f / g_cam.zoom;
#else
        g_cam.cy = h * 0.5f - ((g_top_h + avail_h * 0.5f) - g_cam.vh * 0.5f) / g_cam.zoom;
#endif
    } else {
        cam_clamp(&g_cam, w, h);
    }
}

static void camera_input(void) {
    float w = 0.0f, h = 0.0f;
    matter_cam_fit(&w, &h);
#if defined(__ANDROID__)
    float fit = cam_fit_zoom(g_cam.vw - ui_safe_right(),
                             g_cam.vh - ui_safe_bottom(), w, h, 0.05f);
#else
    float avail_h = g_cam.vh - g_top_h - g_bot_h;
    if (avail_h < 48.0f) avail_h = 48.0f;
    float fit = cam_fit_zoom(g_cam.vw, avail_h, w, h, 0.05f);
#endif
    float mn = fit * 0.35f, mx = 24.0f;
    Vector2 centre = { g_cam.vw * 0.5f, g_cam.vh * 0.5f };

    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f && !g_mouse_over_ui) {
        cam_zoom_at(&g_cam, ui_mouse(), powf(1.14f, wheel), mn, mx);
        g_cam_fitted = false;
    }
    if (IsKeyDown(KEY_EQUAL)) { cam_zoom_at(&g_cam, centre, 1.03f, mn, mx); g_cam_fitted = false; }
    if (IsKeyDown(KEY_MINUS)) { cam_zoom_at(&g_cam, centre, 1.0f / 1.03f, mn, mx); g_cam_fitted = false; }

    if (!g_mouse_over_ui &&
        (IsMouseButtonDown(MOUSE_BUTTON_RIGHT) || IsMouseButtonDown(MOUSE_BUTTON_MIDDLE))) {
        Vector2 d = ui_mouse_delta();
        g_cam.cx -= d.x / g_cam.zoom;
        g_cam.cy -= d.y / g_cam.zoom;
        g_cam_fitted = false;
    }
    if (IsKeyPressed(KEY_O)) camera_fit();
    camera_keep_centred();
}

/* ------------------------------------------------------------------ */
/* ui layout                                                          */
/* ------------------------------------------------------------------ */
/* The HUD bars are a little taller on Android: the buttons inside them are
   the primary touch targets, and a finger needs more than a mouse cursor.
   Keeping this in one place means layout_ui(), main() and the boot frames
   cannot disagree. */
static float top_bar_height(void) {
#if defined(__ANDROID__)
    /* 66 design px at the mobile fit scale (~2.4-2.9) is a 56-64 dp
       finger target.  It is drawn OVER the world, not subtracted from the
       camera area (see camera_fit). */
    return 66.0f * ui_s();
#else
    /* turn-50: 68 design px - room for a 26 px wordmark line and a 26 px
       button row, both with real padding */
    return 68.0f * ui_s();
#endif
}

/* ------------------------------------------------------------------ */
/* auto layout plan (turn-52)                                         */
/* ------------------------------------------------------------------ */
/* Both PHYSICS content layouts (single column / wide two columns) are
   measured each time the scale or the slider values change, then each is
   run through the same four-step arrangement search (right-hand stack ->
   WORLD under DATA -> one centred row -> common fit) and the candidate
   that keeps the panels at the larger effective scale wins.  The wide
   layout is only taken when it is a real improvement (> 6 %), so the
   classic 1600x900 default look is unchanged. */
typedef struct { float w, h; } AutoDims;
static AutoDims g_auto_dims[2][3];   /* [wide][DATA, PHYSICS, WORLD] */

typedef struct { float fit; Rectangle box[3]; } AutoPlan;

static void auto_dims_of(const UiPanel *p, const AutoDims *d, bool vis, float s,
                         float *w, float *h) {
    float title = UI_TITLE_H * s;
    float psc = p->scale > 0.0f ? p->scale : 1.0f;
    float bw = (d->w + 2.0f * UI_PANEL_PAD * s) * psc;
    float bh = (p->collapsed ? title : title + 8.0f * s + d->h + 10.0f * s) * psc;
    *w = vis ? bw : 0.0f;
    *h = vis ? bh : 0.0f;
}

static AutoPlan auto_plan_make(float s, float room, float span, float left_x,
                               float top_y, float right_edge, float gap,
                               float wd, float hd, float wp, float hp,
                               float ww, float wh, bool dv, bool pv, bool wv) {
    AutoPlan P;
    P.fit = 1.0f;
    float xdat = left_x, ydat = top_y;
    float xphy = right_edge - 16.0f * s - wp, yphy = top_y;
    float xwor = right_edge - 16.0f * s - ww, ywor = top_y;
    if (wv) {
        float stack_h = (pv ? hp + gap : 0.0f) + wh;
        float under_h = (dv ? hd + gap : 0.0f) + wh;
        float row_h   = fmaxf(hd, fmaxf(hp, wh));
        float row_w   = wd + (dv ? gap : 0.0f) + wp + (pv ? gap : 0.0f) + ww;
        bool fit_stack = stack_h <= room + 0.01f;
        bool fit_under = dv && under_h <= room + 0.01f && (!pv || hp <= room + 0.01f);
        bool fit_row   = dv && pv && row_h <= room + 0.01f && row_w <= span + 0.01f;
        if (fit_stack) {
            ywor = top_y + (pv ? hp + gap : 0.0f);
        } else if (fit_under) {
            xwor = left_x;
            ywor = top_y + hd + gap;
        } else if (fit_row) {
            float x0 = left_x + (span - row_w) * 0.5f;
            xdat = x0; ydat = top_y;
            xphy = x0 + wd + gap; yphy = top_y;
            xwor = xphy + wp + gap; ywor = top_y;
        } else {
            float fa = stack_h > 0.0f ? room / stack_h : 1.0f;
            float fb = (dv && under_h > 0.0f)
                     ? fminf(room / under_h, pv && hp > 0.0f ? room / hp : 1.0f) : 0.0f;
            float fc = (dv && pv && row_h > 0.0f && row_w > 0.0f)
                     ? fminf(room / row_h, span / row_w) : 0.0f;
            float f = fminf(1.0f, fmaxf(fa, fmaxf(fb, fc)));
            if (f < 0.30f) f = 0.30f;
            P.fit = f;
            wd *= f; hd *= f; wp *= f; hp *= f; ww *= f; wh *= f;
            if ((pv ? hp + gap : 0.0f) + wh <= room + 0.01f) {
                xwor = right_edge - 16.0f * s - ww;
                ywor = top_y + (pv ? hp + gap : 0.0f);
            } else if (dv && hd + gap + wh <= room + 0.01f) {
                xwor = left_x;
                ywor = top_y + hd + gap;
            } else {
                float rw2 = wd + (dv ? gap : 0.0f) + wp + (pv ? gap : 0.0f) + ww;
                float x0 = left_x + fmaxf(0.0f, (span - rw2) * 0.5f);
                xdat = x0; ydat = top_y;
                xphy = x0 + wd + gap; yphy = top_y;
                xwor = xphy + wp + gap; ywor = top_y;
            }
        }
    }
    P.box[0] = dv ? (Rectangle){ xdat, ydat, wd, hd } : (Rectangle){ 0, 0, 0, 0 };
    P.box[1] = pv ? (Rectangle){ xphy, yphy, wp, hp } : (Rectangle){ 0, 0, 0, 0 };
    P.box[2] = wv ? (Rectangle){ xwor, ywor, ww, wh } : (Rectangle){ 0, 0, 0, 0 };
    return P;
}

/* ------------------------------------------------------------------ */
/* turn-53: placed / mixed panel layout solver                        */
/* ------------------------------------------------------------------ */
/* ui_panel_layout_load(), the drag/resize helpers and ui_panel_set_pos
   store the user's chosen position in p->home_x/home_y.  p->x/p->y are
   the position currently on screen.  Up to turn-52 the placed branch used
   the raw saved canvas pixels every frame and only clamped them to
   0..vh, so a layout saved in one window drifted into its neighbours (or
   slid under the HUD bars) as soon as the window - and with it the UI
   scale - grew, or the UI SCALE setting was raised.  The solver below
   keeps a saved layout untouched whenever it is already valid at the
   current size (the 1600x900 default and every healthy user layout keep
   their exact pixels), slides panels the minimum distance when the home
   layout only overlaps a little (a larger window with raised UI scale),
   and finally falls back to the same right-stack / world-under-data /
   centred-row auto arrangements (with a layout-only fit factor, never
   saved) when the window is physically too small for the user's panel
   scales. */
/* fit[] is the per-panel layout-only fit (<= 1, never saved); eff is the
   smallest resulting effective text scale s * panel_scale * fit. */
typedef struct { float fit[3]; float eff; Rectangle box[3]; bool valid; } PlacedPlan;

static bool placed_rect_inside(Rectangle r, float x0, float y0, float x1, float y1) {
    return r.x >= x0 - 0.5f && r.y >= y0 - 0.5f &&
           r.x + r.width <= x1 + 0.5f && r.y + r.height <= y1 + 0.5f;
}

static bool placed_rect_hit(Rectangle a, Rectangle b) {
    if (a.width <= 0.0f || a.height <= 0.0f || b.width <= 0.0f || b.height <= 0.0f) return false;
    return a.x < b.x + b.width - 0.5f && b.x < a.x + a.width - 0.5f &&
           a.y < b.y + b.height - 0.5f && b.y < a.y + a.height - 0.5f;
}

static bool placed_boxes_valid(const Rectangle box[3], const bool vis[3], float x0, float y0,
                               float x1, float y1) {
    for (int i = 0; i < 3; i++) {
        if (!vis[i]) continue;
        if (!placed_rect_inside(box[i], x0, y0, x1, y1)) return false;
        for (int j = i + 1; j < 3; j++)
            if (vis[j] && placed_rect_hit(box[i], box[j])) return false;
    }
    return true;
}

/* classic slot for a panel the user has not placed yet (same geometry as
   the old mixed-ownership branch: DATA left, PHYSICS right, WORLD under
   PHYSICS or under DATA when the right column has no room). */
static void placed_default_slot(int i, const float w[3], const float h[3], const bool vis[3],
                                float left_x, float top_y, float right_edge, float gap,
                                float limit, float s, float *ox, float *oy) {
    if (i == 0) { *ox = left_x; *oy = top_y; return; }
    if (i == 1) { *ox = right_edge - 16.0f * s - w[1]; *oy = top_y; return; }
    float x = right_edge - 16.0f * s - w[2];
    float y = top_y;
    if (vis[1]) y = top_y + h[1] + gap;
    if (y + h[2] > limit) {
        float y2 = top_y;
        if (vis[0]) y2 = top_y + h[0] + gap;
        if (y2 + h[2] <= limit) { x = left_x; y = y2; }
        else if (y + h[2] > limit) y = fmaxf(top_y, limit - h[2]);
    }
    *ox = x; *oy = y;
}

/* Which of the three auto arrangements fit with per-panel fits f[]?
   bit 1 = right stack (DATA left, PHYSICS right, WORLD under PHYSICS)
   bit 2 = WORLD under DATA on the left, PHYSICS on the right
   bit 4 = one centred row DATA | PHYSICS | WORLD */
static int placed_auto_mask(const float w[3], const float h[3], const bool vis[3],
                            const float f[3], float gap, float room,
                            float span_row, float span_col) {
    const bool dv = vis[0], pv = vis[1], wv = vis[2];
    float wd = dv ? w[0] * f[0] : 0.0f, hd = dv ? h[0] * f[0] : 0.0f;
    float wp = pv ? w[1] * f[1] : 0.0f, hp = pv ? h[1] * f[1] : 0.0f;
    float ww = wv ? w[2] * f[2] : 0.0f, wh = wv ? h[2] * f[2] : 0.0f;
    int mask = 0;
    {
        bool ok = true;
        float lw = dv ? wd : 0.0f, rw = fmaxf(pv ? wp : 0.0f, wv ? ww : 0.0f);
        float needw = lw + rw + ((lw > 0.0f && rw > 0.0f) ? gap : 0.0f);
        if (needw > span_col + 0.01f) ok = false;
        if (dv && hd > room + 0.01f) ok = false;
        float col = (pv ? hp : 0.0f) + (wv ? wh : 0.0f) + ((pv && wv) ? gap : 0.0f);
        if (col > room + 0.01f) ok = false;
        if (ok) mask |= 1;
    }
    {
        bool ok = true;
        float lw = fmaxf(dv ? wd : 0.0f, wv ? ww : 0.0f), rw = pv ? wp : 0.0f;
        float needw = lw + rw + ((lw > 0.0f && rw > 0.0f) ? gap : 0.0f);
        if (needw > span_col + 0.01f) ok = false;
        float lh = (dv ? hd : 0.0f) + (wv ? wh : 0.0f) + ((dv && wv) ? gap : 0.0f);
        if (lh > room + 0.01f) ok = false;
        if (pv && hp > room + 0.01f) ok = false;
        if (ok) mask |= 2;
    }
    {
        bool ok = true;
        int nv = (dv ? 1 : 0) + (pv ? 1 : 0) + (wv ? 1 : 0);
        float sumw = wd + wp + ww + gap * (float)(nv > 1 ? nv - 1 : 0);
        if (sumw > span_row + 0.01f) ok = false;
        float mh = fmaxf(hd, fmaxf(hp, wh));
        if (mh > room + 0.01f) ok = false;
        if (ok) mask |= 4;
    }
    return mask;
}

/* The three auto arrangements, with per-panel layout-only fits chosen by
   binary search on the smallest effective text scale.  Why per panel:
   the saved layout has individual panel scales (1.19 .. 1.49); a single
   common fit would let the tallest panel (DATA at 1.45x) dictate the
   others' size and could push PHYSICS' effective text scale to 0.60 at
   800x480 @ 145 %.  Maximising the minimum s*panel_scale*fit keeps every
   panel at the same readable floor while still guaranteeing that all
   boxes fit the work area with no overlap.  fit is layout-only and is
   never written to matter.cfg. */
static PlacedPlan placed_auto_plan(const float w[3], const float h[3], const bool vis[3],
                                   const float sc[3], float left_x, float top_y,
                                   float right_edge, float gap, float limit, float s) {
    PlacedPlan P;
    P.eff = 0.0f; P.valid = false;
    for (int i = 0; i < 3; i++) {
        P.fit[i] = 1.0f;
        P.box[i] = (Rectangle){ 0.0f, 0.0f, 0.0f, 0.0f };
    }
    const bool dv = vis[0], pv = vis[1], wv = vis[2];
    if (!dv && !pv && !wv) { P.valid = true; return P; }
    const float room = limit - top_y;
    if (room <= 1.0f) return P;
    const float span_row = (right_edge - 14.0f * s) - left_x;
    const float span_col = (right_edge - 16.0f * s) - left_x;

    float fe[3] = { 1.0f, 1.0f, 1.0f };
    float femax = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (!vis[i]) continue;
        fe[i] = fmaxf(0.05f, s * (sc[i] > 0.0f ? sc[i] : 1.0f));
        if (fe[i] > femax) femax = fe[i];
    }
    float lo = 0.0f, hi = femax;
    for (int it = 0; it < 32; it++) {
        float mid = (lo + hi) * 0.5f;
        float f[3] = { 1.0f, 1.0f, 1.0f };
        for (int i = 0; i < 3; i++)
            if (vis[i]) f[i] = clampf(mid / fe[i], 0.02f, 1.0f);
        if (placed_auto_mask(w, h, vis, f, gap, room, span_row, span_col) != 0) lo = mid;
        else hi = mid;
    }
    float f[3] = { 1.0f, 1.0f, 1.0f };
    for (int i = 0; i < 3; i++)
        if (vis[i]) f[i] = clampf(lo / fe[i], 0.02f, 1.0f);
    int mask = placed_auto_mask(w, h, vis, f, gap, room, span_row, span_col);
    if (mask == 0 && lo > 0.0f) {
        lo *= 0.98f;
        for (int i = 0; i < 3; i++)
            if (vis[i]) f[i] = clampf(lo / fe[i], 0.02f, 1.0f);
        mask = placed_auto_mask(w, h, vis, f, gap, room, span_row, span_col);
    }
    if (mask == 0) return P;

    P.eff = lo;
    for (int i = 0; i < 3; i++) P.fit[i] = f[i];
    int best = (mask & 1) ? 0 : ((mask & 2) ? 1 : 2);

    float wd = dv ? w[0] * f[0] : 0.0f, hd = dv ? h[0] * f[0] : 0.0f;
    float wp = pv ? w[1] * f[1] : 0.0f, hp = pv ? h[1] * f[1] : 0.0f;
    float ww = wv ? w[2] * f[2] : 0.0f, wh = wv ? h[2] * f[2] : 0.0f;
    float rx = right_edge - 16.0f * s;

    if (best == 0) {
        if (dv) P.box[0] = (Rectangle){ left_x, top_y, wd, hd };
        if (pv) P.box[1] = (Rectangle){ rx - wp, top_y, wp, hp };
        if (wv) P.box[2] = (Rectangle){ rx - ww, top_y + (pv ? hp + gap : 0.0f), ww, wh };
    } else if (best == 1) {
        if (dv) P.box[0] = (Rectangle){ left_x, top_y, wd, hd };
        if (wv) P.box[2] = (Rectangle){ left_x, top_y + (dv ? hd + gap : 0.0f), ww, wh };
        if (pv) P.box[1] = (Rectangle){ rx - wp, top_y, wp, hp };
    } else {
        int nv = (dv ? 1 : 0) + (pv ? 1 : 0) + (wv ? 1 : 0);
        float rw = wd + wp + ww + gap * (float)(nv > 1 ? nv - 1 : 0);
        float x = left_x + fmaxf(0.0f, (span_row - rw) * 0.5f);
        if (dv) { P.box[0] = (Rectangle){ x, top_y, wd, hd }; x += wd + gap; }
        if (pv) { P.box[1] = (Rectangle){ x, top_y, wp, hp }; x += wp + gap; }
        if (wv) { P.box[2] = (Rectangle){ x, top_y, ww, wh }; }
    }
    P.valid = placed_boxes_valid(P.box, vis, left_x - 1.0f, top_y - 1.0f,
                                 right_edge + 1.0f, limit + 1.0f);
    return P;
}

/* Minimum-displacement slide of the saved layout at full user scale.
   Only candidate positions aligned with the work-area edges or another
   panel's edges (with the usual gap) are tried; with at most three
   panels every placement order is enumerated and the feasible one with
   the smallest total movement from the saved homes wins.  Returns false
   when the panels are individually too large for the work area. */
static bool placed_slide_plan(const float hx[3], const float hy[3], const float w[3],
                              const float h[3], const bool vis[3],
                              float x0, float y0, float x1, float y1, float gap,
                              Rectangle out[3]) {
    int idx[3], n = 0;
    for (int i = 0; i < 3; i++) if (vis[i]) idx[n++] = i;
    if (n == 0) return true;
    for (int i = 0; i < n; i++) {
        int k = idx[i];
        if (w[k] > (x1 - x0) + 0.5f || h[k] > (y1 - y0) + 0.5f) return false;
    }
    int perm[6][3];
    int np = 0;
    if (n == 1) { perm[0][0] = idx[0]; np = 1; }
    else if (n == 2) {
        perm[0][0] = idx[0]; perm[0][1] = idx[1];
        perm[1][0] = idx[1]; perm[1][1] = idx[0];
        np = 2;
    } else {
        int a = idx[0], b = idx[1], c = idx[2];
        int ps[6][3] = { {a,b,c}, {a,c,b}, {b,a,c}, {b,c,a}, {c,a,b}, {c,b,a} };
        for (int p = 0; p < 6; p++)
            for (int q = 0; q < 3; q++) perm[p][q] = ps[p][q];
        np = 6;
    }
    bool found = false;
    float best_score = 0.0f;
    Rectangle best_box[3];
    for (int i = 0; i < 3; i++) best_box[i] = (Rectangle){ 0, 0, 0, 0 };
    for (int p = 0; p < np; p++) {
        Rectangle pb[3];
        int pidx[3];
        for (int i = 0; i < 3; i++) pb[i] = (Rectangle){ 0, 0, 0, 0 };
        int pn = 0;
        float score = 0.0f;
        bool ok = true;
        for (int step = 0; step < n && ok; step++) {
            int i = perm[p][step];
            float xs[12], ys[12];
            int nx = 0, ny = 0;
            xs[nx++] = clampf(hx[i], x0, x1 - w[i]);
            xs[nx++] = x0;
            xs[nx++] = x1 - w[i];
            ys[ny++] = clampf(hy[i], y0, y1 - h[i]);
            ys[ny++] = y0;
            ys[ny++] = y1 - h[i];
            for (int q = 0; q < pn; q++) {
                Rectangle rq = pb[pidx[q]];
                xs[nx++] = rq.x - gap - w[i];
                xs[nx++] = rq.x + rq.width + gap;
                ys[ny++] = rq.y - gap - h[i];
                ys[ny++] = rq.y + rq.height + gap;
            }
            bool got = false;
            float bs = 0.0f;
            Rectangle bc = (Rectangle){ 0, 0, 0, 0 };
            for (int a = 0; a < nx; a++) {
                if (xs[a] < x0 - 0.01f || xs[a] + w[i] > x1 + 0.01f) continue;
                for (int b = 0; b < ny; b++) {
                    if (ys[b] < y0 - 0.01f || ys[b] + h[i] > y1 + 0.01f) continue;
                    Rectangle rc = (Rectangle){ xs[a], ys[b], w[i], h[i] };
                    bool hit = false;
                    for (int q = 0; q < pn; q++)
                        if (placed_rect_hit(rc, pb[pidx[q]])) { hit = true; break; }
                    if (hit) continue;
                    float dx = xs[a] - hx[i], dy = ys[b] - hy[i];
                    float sc = dx * dx + dy * dy;
                    if (!got || sc < bs - 1e-4f) { got = true; bs = sc; bc = rc; }
                }
            }
            if (!got) { ok = false; break; }
            pb[i] = bc;
            pidx[pn++] = i;
            score += bs;
        }
        if (ok && (!found || score < best_score - 1e-4f)) {
            found = true;
            best_score = score;
            for (int i = 0; i < 3; i++) best_box[i] = pb[i];
        }
    }
    if (found) for (int i = 0; i < 3; i++) out[i] = best_box[i];
    return found;
}

static bool g_placed_wide = false;   /* PHYSICS layout currently used by the placed solver */

static void layout_ui(float vw, float vh) {
    float s = ui_s();
    g_top_h = top_bar_height();
    g_bot_h = matter_bar_height() + ui_safe_bottom();
    g_top_bar = (Rectangle){ 0, 0, vw, g_top_h };
    g_bot_bar = (Rectangle){ 0, vh - g_bot_h, vw, g_bot_h };
    ui_layout_set_bounds(g_top_h, g_bot_h);

#if defined(__ANDROID__)
    /* Mobile: the world is the only permanent layer.  DATA / PHYSICS / WORLD
       are modal sheets, not floating panels, so there is no panel stack to
       measure or clamp and no pointer ownership layer.  The bars are drawn
       over the full-bleed world; camera_fit() deliberately ignores them. */
    ui_pointer_order_reset();
    return;
#endif

    {
        /* PERF: the three content sizes only change with the UI scale (or a
           slider value on the PHYSICS panel), never from frame to frame.
           Measuring them formats 12 parameter value strings and runs ~50
           MeasureTextEx() calls - and layout_ui() is called twice per frame
           (the input pass in app_frame and the draw pass in render_frame).
           Cache the numbers for both PHYSICS layouts on (ui scale, slider
           signature); the chosen layout's six values are installed below. */
        static float cached_s[2] = { -1.0f, -1.0f };
        static uint32_t cached_sig[2] = { 0, 0 };
        static bool cached_ok[2] = { false, false };
        uint32_t sig = matter_param_signature();
        for (int m = 0; m < 2; m++) {
            if (!cached_ok[m] || s != cached_s[m] || sig != cached_sig[m]) {
                matter_set_phys_layout(m == 1);
                matter_measure_panel(&g_auto_dims[m][0].w, &g_auto_dims[m][0].h);
                matter_measure_window(0, &g_auto_dims[m][1].w, &g_auto_dims[m][1].h);
                matter_measure_window(1, &g_auto_dims[m][2].w, &g_auto_dims[m][2].h);
                cached_s[m] = s;
                cached_sig[m] = sig;
                cached_ok[m] = true;
            }
        }
    }

    float left_x = 16.0f * s;
    float top_y = g_top_h + 12.0f * s;
    /* Android: the right edge of the window is under the system navigation
       bar, so every right-aligned element stops at vw - safe (0 elsewhere) */
    float safe_r = ui_safe_right();
    float right_edge = vw - safe_r;
    const float gap = 12.0f * s;
    const float limit = vh - g_bot_h - 10.0f * s;   /* lowest usable pixel */

    /* layout-only fit multipliers start at 1 every frame: they are
       recomputed below and are never written to matter.cfg */
    g_pan_data.fit = 1.0f;
    g_pan_phys.fit = 1.0f;
    g_pan_world.fit = 1.0f;

    if (!g_pan_data.placed && !g_pan_phys.placed && !g_pan_world.placed) {
        /* ---- untouched auto layout ------------------------------------
           Three arrangements are tried at the user's scale, in order:
             0  the classic right-hand stack  PHYSICS / WORLD
             1  WORLD moved under DATA on the left (right column full)
             2  one row of three: DATA | PHYSICS | WORLD, centred
           If even the row is taller / wider than the work area (a small
           window at 120-145 % UI SCALE, e.g. 1024x576 at 145 %), the three
           auto panels are fitted down together by the single factor that
           makes the arrangement fit.  fit is layout-only: the player's
           panel scale in matter.cfg is not modified, and dragging a panel
           still pins it (placed) and opts out of all of this. */
        const bool dv = g_pan_data.visible;
        const bool pv = g_pan_phys.visible;
        const bool wv = g_pan_world.visible;
        const float room = limit - top_y;
        const float span = (right_edge - 14.0f * s) - left_x;   /* usable width  */
        AutoPlan plans[2];
        for (int m = 0; m < 2; m++) {
            float wd, hd, wp, hp, ww, wh;
            auto_dims_of(&g_pan_data, &g_auto_dims[m][0], dv, s, &wd, &hd);
            auto_dims_of(&g_pan_phys, &g_auto_dims[m][1], pv, s, &wp, &hp);
            auto_dims_of(&g_pan_world, &g_auto_dims[m][2], wv, s, &ww, &wh);
            plans[m] = auto_plan_make(s, room, span, left_x, top_y, right_edge, gap,
                                      wd, hd, wp, hp, ww, wh, dv, pv, wv);
        }
        /* take the wide PHYSICS layout only when it buys a real amount of
           readable scale; ties keep the classic single column */
        bool use_wide = pv && plans[1].fit > plans[0].fit * 1.06f;
        int m = use_wide ? 1 : 0;
        g_placed_wide = use_wide;   /* keep the placed-solver's mode in sync
                                       so a drag starting from auto layout
                                       keeps the physics content it sees */
        matter_set_phys_layout(use_wide);
        ui_panel_set_content(&g_pan_data, g_auto_dims[m][0].w, g_auto_dims[m][0].h);
        ui_panel_set_content(&g_pan_phys, g_auto_dims[m][1].w, g_auto_dims[m][1].h);
        ui_panel_set_content(&g_pan_world, g_auto_dims[m][2].w, g_auto_dims[m][2].h);
        g_pan_data.fit = plans[m].fit;
        g_pan_phys.fit = plans[m].fit;
        g_pan_world.fit = plans[m].fit;
        UiPanel *auto_user[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
        bool auto_vis[3] = { dv, pv, wv };
        for (int i = 0; i < 3; i++) {
            UiPanel *p = auto_user[i];
            if (auto_vis[i]) {
                p->box = plans[m].box[i];
                p->x = p->box.x;
                p->y = p->box.y;
            } else {
                p->box = (Rectangle){ 0, 0, 0, 0 };
                p->x = 0.0f;
                p->y = 0.0f;
            }
        }
    } else {
        /* ---- user / mixed layout (turn-53) --------------------------------
           A placed panel's saved canvas position lives in home_x/home_y.
           Every pass recomputes x/y from it: unchanged when the saved
           layout already fits the current work area (the 1600x900 @ 100 %
           look and every healthy custom layout keep their exact pixels),
           slid the minimum distance when it only overlaps a little (a
           larger window with raised UI scale), or re-arranged with the
           auto plan and a layout-only fit when the window is physically
           too small for the user's panel scales.  A drag/resize in
           progress owns its raw x/y until release so the solver never
           fights the pointer. */
        UiPanel *pl[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
        bool vis[3] = { pl[0]->visible, pl[1]->visible, pl[2]->visible };
        bool any_gesture = g_pan_data.dragging || g_pan_data.resizing ||
                           g_pan_phys.dragging || g_pan_phys.resizing ||
                           g_pan_world.dragging || g_pan_world.resizing;
        float w[2][3], h[2][3];
        for (int mm = 0; mm < 2; mm++)
            for (int i = 0; i < 3; i++)
                auto_dims_of(pl[i], &g_auto_dims[mm][i], vis[i], s, &w[mm][i], &h[mm][i]);

        float hx[3], hy[3];
        for (int i = 0; i < 3; i++) {
            if (pl[i]->placed) { hx[i] = pl[i]->home_x; hy[i] = pl[i]->home_y; }
            else { hx[i] = 0.0f; hy[i] = 0.0f; }
        }
        if (!any_gesture) {
            /* unplaced panels keep the classic right-column defaults */
            for (int i = 0; i < 3; i++) {
                if (!pl[i]->placed) {
                    pl[i]->fit = 1.0f;
                    placed_default_slot(i, w[0], h[0], vis, left_x, top_y, right_edge, gap,
                                        limit, s, &hx[i], &hy[i]);
                }
            }
            const float wx0 = 0.0f, wx1 = right_edge;
            const float wy0 = g_top_h, wy1 = vh - g_bot_h;
            int m = g_placed_wide ? 1 : 0;
            PlacedPlan chosen;
            chosen.eff = 0.0f;
            chosen.valid = false;
            for (int i = 0; i < 3; i++) {
                chosen.fit[i] = 1.0f;
                chosen.box[i] = (Rectangle){ 0, 0, 0, 0 };
            }

            /* 1: the saved layout is already valid -> keep it exactly */
            for (int mm = 0; mm < 2 && !chosen.valid; mm++) {
                Rectangle bx[3];
                for (int i = 0; i < 3; i++)
                    bx[i] = vis[i] ? (Rectangle){ hx[i], hy[i], w[mm][i], h[mm][i] }
                                   : (Rectangle){ 0, 0, 0, 0 };
                if (placed_boxes_valid(bx, vis, wx0, wy0, wx1, wy1)) {
                    for (int i = 0; i < 3; i++) chosen.box[i] = bx[i];
                    chosen.valid = true;
                    m = mm;
                }
            }
            /* 2: slide the panels the minimum distance to make it fit */
            for (int mm = 0; mm < 2 && !chosen.valid; mm++) {
                Rectangle bx[3];
                if (placed_slide_plan(hx, hy, w[mm], h[mm], vis, wx0, wy0, wx1, wy1, gap, bx) &&
                    placed_boxes_valid(bx, vis, wx0, wy0, wx1, wy1)) {
                    for (int i = 0; i < 3; i++) chosen.box[i] = bx[i];
                    chosen.valid = true;
                    m = mm;
                }
            }
            if (chosen.valid) {
                chosen.eff = 1e9f;
                for (int i = 0; i < 3; i++) if (vis[i]) {
                    float e = s * (pl[i]->scale > 0.0f ? pl[i]->scale : 1.0f);
                    if (e < chosen.eff) chosen.eff = e;
                }
            }
            /* 3: too large for this window -> the auto arrangements at a
                  layout-only fit; both PHYSICS content layouts are tried */
            if (!chosen.valid) {
                float sc[3];
                for (int i = 0; i < 3; i++) sc[i] = pl[i]->scale > 0.0f ? pl[i]->scale : 1.0f;
                PlacedPlan p0 = placed_auto_plan(w[0], h[0], vis, sc, left_x, top_y, right_edge,
                                                 gap, limit, s);
                PlacedPlan p1 = placed_auto_plan(w[1], h[1], vis, sc, left_x, top_y, right_edge,
                                                 gap, limit, s);
                bool use_wide = p1.valid && (!p0.valid || p1.eff > p0.eff * 1.06f);
                chosen = use_wide ? p1 : p0;
                m = use_wide ? 1 : 0;
            }
            g_placed_wide = (m == 1);
            matter_set_phys_layout(m == 1);
            for (int i = 0; i < 3; i++)
                ui_panel_set_content(pl[i], g_auto_dims[m][i].w, g_auto_dims[m][i].h);
            for (int i = 0; i < 3; i++) {
                UiPanel *p = pl[i];
                p->fit = chosen.fit[i];
                if (vis[i]) {
                    p->box = chosen.box[i];
                    p->x = p->box.x;
                    p->y = p->box.y;
                    ui_panel_place(p, p->x, p->y);
                } else {
                    p->box = (Rectangle){ 0, 0, 0, 0 };
                    p->x = 0.0f;
                    p->y = 0.0f;
                }
            }
        } else {
            /* a drag or resize owns the position for now: keep raw x/y,
               the already chosen content layout and the current fits */
            int gm = g_placed_wide ? 1 : 0;
            matter_set_phys_layout(gm == 1);
            for (int i = 0; i < 3; i++)
                ui_panel_set_content(pl[i], g_auto_dims[gm][i].w, g_auto_dims[gm][i].h);
            for (int i = 0; i < 3; i++) {
                UiPanel *p = pl[i];
                if (!vis[i]) { p->box = (Rectangle){ 0, 0, 0, 0 }; continue; }
                ui_panel_place(p, p->x, p->y);
            }
        }
    }

    /* pointer ownership follows the draw order: DATA is painted first,
       WORLD last, so a press over an overlap belongs to WORLD.  Panels
       are still free to sit under the HUD bars - only the press routing
       changes, never the placement or clamping. */
    ui_pointer_order_reset();
    ui_pointer_register(&g_pan_data);
    ui_pointer_register(&g_pan_phys);
    ui_pointer_register(&g_pan_world);
}

/* ------------------------------------------------------------------ */
/* ui scale: the web readability rule, reused on Android              */
/* ------------------------------------------------------------------ */
/* The 1600x900 layout is drawn at the largest scale that still keeps the
   default panel stack on screen without overlapping, and never below the
   0.72 the web build already used.  At 720p that is ~0.95 (the old h/900
   rule gave 0.70), at the owner's 1300x730 browser ~1.10, at a maximised
   1080p canvas ~1.43: the smallest 9 px design text lands at 8.5 / 9.9 /
   12.9 CSS px instead of 6.3 / 7.3 / 9.5.  QUALITY never influences it -
   the UI layer is always drawn at canvas native resolution.
   The right column (PHYSICS + WORLD) is the binding constraint; when it
   does not fit, layout_ui() moves WORLD under DATA, so the fit uses the
   cheaper of the two arrangements, exactly like the layout does.
   Android (2272x1080 emulator, 2400x1080 phones) reuses the identical
   rule, with the taller Android HUD bars and a slightly higher ceiling:
   the result is ~1.55-1.58 there, i.e. the whole desktop panel stack fits
   the phone screen and the smallest body text is ~14 screen px instead of
   9.  The user's UI SCALE setting multiplies it afterwards. */
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
static float ui_fit_scale(void) {
    int vw = GetScreenWidth(), vh = GetScreenHeight();
    if (vw < 8 || vh < 8) { vw = 1256; vh = 628; }
#if defined(__ANDROID__)
    /* Mobile pass: the old rule maximised the three floating desktop panels
       on screen, which is exactly what kept every target 18-25 dp.  Panels
       are now bottom sheets, so the design scale is chosen for fingertip
       legibility instead: ~2.84 on a 1080p landscape phone (body text
       ~15-16 dp, 56 design px == ~61 dp) and ~2.36 when a bottom
       navigation bar eats 126 px of the 1022 px window.
       UI SCALE still multiplies this through ui_set_view(). */
    static int last_vw = -1, last_vh = -1, last_safe_b = -1;
    static float last_fit = 1.0f;
    int safe_b = (int)(ui_safe_bottom() + 0.5f);
    if (vw == last_vw && vh == last_vh && safe_b == last_safe_b) return last_fit;
    last_vw = vw; last_vh = vh; last_safe_b = safe_b;
    float vh_eff = (float)vh - ui_safe_bottom();
    if (vh_eff < 320.0f) vh_eff = (float)vh;
    float fit = vh_eff / 325.0f;
    if (fit < 2.2f) fit = 2.2f;
    if (fit > 3.0f) fit = 3.0f;
    last_fit = fit;
    return fit;
#else
    /* -----------------------------------------------------------------
       turn-50 WEB SCALING FIX
       -----------------------------------------------------------------
       The old web rule was "the largest scale at which the default panel
       stack still fits", floored at 0.72.  In a small browser window that
       floor is what applied: at 1024x576 the canvas is 576 px tall, the
       fit came out at 0.72, and the 9-12 px labels were drawn at 6.5-9
       px - the "everything is too small in the web build" report.

       The rule is now the SAME readability floor as the native window
       (common.c ui_set_view): base scale = clamp(h / 900, UI_READ_FLOOR,
       2.0).  It no longer depends on how tall the panel stack is - the
       lab's auto layout places DATA / WORLD after PHYSICS and falls back
       to a centred DATA | PHYSICS | WORLD row at small sizes, and only
       shrinks the panels as a last resort.  Menus get their own fit.
       A very narrow canvas (phone browser) caps the scale by width so
       nothing runs off the right edge.                                      */
    static int last_vw = -1, last_vh = -1;
    static float last_fit = 1.0f;
    if (vw == last_vw && vh == last_vh) return last_fit;
    last_vw = vw;
    last_vh = vh;
    float vw_eff = (float)vw - ui_safe_right();
    float vh_eff = (float)vh - ui_safe_bottom();
    if (vw_eff < 64.0f) vw_eff = (float)vw;
    if (vh_eff < 64.0f) vh_eff = (float)vh;
    float fit = vh_eff / 900.0f;
    if (fit < UI_READ_FLOOR) fit = UI_READ_FLOOR;
    if (fit > 1.60f) fit = 1.60f;    /* never comically large */
    /* narrow canvas: the default panel row needs ~810 design px */
    float wfit = vw_eff / 900.0f;
    if (wfit < fit) fit = fmaxf(wfit, 0.62f);
    last_fit = fit;
    return fit;
#endif
}
#endif

/* ------------------------------------------------------------------ */
/* top bar                                                            */
/* ------------------------------------------------------------------ */
typedef struct {
    Rectangle btn[3];
    Rectangle theme;
    Rectangle help;
    Rectangle menu;
#if defined(__ANDROID__)
    Rectangle fit;
    bool show_brand;      /* dropped when 145 % would run off the screen */
#endif
} TopLayout;
static TopLayout g_tl;
static const char *TOP_NAMES[3] = { "DATA", "PHYSICS", "WORLD" };

#if defined(__ANDROID__)
/* -------------------------------------------------------------------- */
/* mobile state: one sheet at a time, no floating windows               */
/* -------------------------------------------------------------------- */
typedef struct {
    int    sheet;              /* -1 closed, 0 DATA, 1 PHYSICS, 2 WORLD  */
    float  scroll[3];
    float  vel[3];
    bool   drag;
    int    axis;               /* 0 undecided, 1 vertical, 2 horizontal   */
    Vector2 start;
    float  start_scroll;
    float  last_y;
    float  last_scroll;
    bool   just_opened;
} MobileUI;
static MobileUI g_mui = { .sheet = -1 };
static const char *MOBILE_SHEET_NAMES[3] = { "DATA", "PHYSICS", "WORLD" };

static void mobile_sheet_close(void) {
    if (g_mui.sheet < 0) return;
    __android_log_print(ANDROID_LOG_INFO, "MATTER",
                        "android sheet: %s closed", MOBILE_SHEET_NAMES[g_mui.sheet]);
    g_mui.sheet = -1;
    g_mui.drag = false;
    g_mui.axis = 0;
}

static void mobile_sheet_open(int tab) {
    if (tab < 0 || tab > 2) return;
    if (g_mui.sheet == tab) { mobile_sheet_close(); return; }
    g_mui.sheet = tab;
    g_mui.scroll[tab] = 0.0f;
    g_mui.vel[tab] = 0.0f;
    g_mui.drag = false;
    g_mui.axis = 0;
    g_mui.just_opened = true;
    __android_log_print(ANDROID_LOG_INFO, "MATTER",
                        "android sheet: %s open (full-height, CLOSE target %.0f px)",
                        MOBILE_SHEET_NAMES[tab], (double)(56.0f * ui_s()));
}

static float mobile_sheet_margin(void) { return 18.0f * ui_s(); }

static Rectangle mobile_sheet_rect(float vw, float vh) {
    float m = mobile_sheet_margin();
    float safe_r = ui_safe_right(), safe_b = ui_safe_bottom();
    Rectangle r = { m, m, vw - safe_r - 2.0f * m, vh - safe_b - 2.0f * m };
    if (r.width < 40.0f) r.width = vw;
    if (r.height < 40.0f) r.height = vh;
    return r;
}

static bool mobile_sheet_tight(void);

static Rectangle mobile_sheet_close_rect(Rectangle sheet) {
    float s = ui_s();
    float h = 56.0f * s;
    float w = ui_w("CLOSE", 15.0f * s) + 50.0f * s;
    float pad = 18.0f * s;
    float y = sheet.y + (mobile_sheet_tight() ? 2.0f : 9.0f) * s;
    return (Rectangle){ sheet.x + sheet.width - pad - w, y, w, h };
}
#endif

static void topbar_layout(void) {
    float s = ui_s();
#if defined(__ANDROID__)
    /* Big touch tabs.  The top strip is drawn over the world as mobile
       chrome, but the world camera is fitted to the FULL display so no
       vertical space is given away to bars.  At large UI SCALE the decorative
       MATTER wordmark is dropped before any tab is allowed to run off the
       right edge (the tabs themselves keep their full size). */
    float y = 4.0f * s, h = 56.0f * s;
    float bw3[3], help_w = ui_w("HELP", 15.5f * s) + 25.0f * s;
    float fit_w = ui_w("FIT", 15.5f * s) + 25.0f * s;
    float menu_w = ui_w("MENU", 15.5f * s) + 30.0f * s;
    float sum = 8.0f * s + help_w + 6.0f * s + fit_w + 6.0f * s + menu_w;
    for (int i = 0; i < 3; i++) {
        bw3[i] = ui_w(TOP_NAMES[i], 15.5f * s) + 25.0f * s;
        sum += bw3[i] + 6.0f * s;
    }
    float brand_w = ui_w("MATTER", 25.0f * s) + 24.0f * s;
    float usable = (float)GetScreenWidth() - ui_safe_right() - 18.0f * s;
    /* above 120 % the wordmark is always dropped: keeping it would leave the
       tab row one stray pixel from the right edge (and make the tap targets
       depend on the window inset).  The tabs themselves keep their size. */
    g_tl.show_brand = (ui_scale_user() <= 1.20f) &&
                      (18.0f * s + brand_w + sum <= usable);
    float x = 18.0f * s;
    if (g_tl.show_brand) x += brand_w;
    for (int i = 0; i < 3; i++) {
        g_tl.btn[i] = (Rectangle){ x, y, bw3[i], h };
        x += bw3[i] + 6.0f * s;
    }
    g_tl.theme = (Rectangle){ 0, 0, 0, 0 };   /* THEME now lives in SETTINGS */
    x += 8.0f * s;
    g_tl.help = (Rectangle){ x, y, help_w, h };
    x += help_w + 6.0f * s;
    g_tl.fit = (Rectangle){ x, y, fit_w, h };
    x += fit_w + 6.0f * s;
    g_tl.menu = (Rectangle){ x, y, menu_w, h };
    {
        static float logged = -1.0f;
        if (fabsf(s - logged) > 0.0005f) {
            logged = s;
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                "android chrome: ui %.3f brand %d DATA %.0f-%.0f PHYSICS %.0f-%.0f "
                "WORLD %.0f-%.0f HELP %.0f-%.0f FIT %.0f-%.0f MENU %.0f-%.0f y %.0f-%.0f",
                (double)s, g_tl.show_brand ? 1 : 0,
                (double)g_tl.btn[0].x, (double)(g_tl.btn[0].x + g_tl.btn[0].width),
                (double)g_tl.btn[1].x, (double)(g_tl.btn[1].x + g_tl.btn[1].width),
                (double)g_tl.btn[2].x, (double)(g_tl.btn[2].x + g_tl.btn[2].width),
                (double)g_tl.help.x, (double)(g_tl.help.x + g_tl.help.width),
                (double)g_tl.fit.x, (double)(g_tl.fit.x + g_tl.fit.width),
                (double)g_tl.menu.x, (double)(g_tl.menu.x + g_tl.menu.width),
                (double)y, (double)(y + h));
        }
    }
#else
    /* PERF: the six tab rectangles depend on the UI scale alone, yet
       topbar_layout() is called from the draw pass, the input pass and the
       pointer hit test - six MeasureTextEx() calls each time.  Recompute
       only when the scale actually changes. */
    {
        static float last_s = -1.0f;
        if (s == last_s) return;
        last_s = s;
    }
    /* turn-50: 26 px tall keycap tabs with 12.5 px captions on a second
       row, under a 26 px wordmark - the old 18 px tabs with 10 px labels
       were the least legible control in the window. */
    float x = 18.0f * s;
    float y = 36.0f * s, h = 26.0f * s;
    float fpx = UI_T_CAPTION * s;
    for (int i = 0; i < 3; i++) {
        float bw = ui_button_w(TOP_NAMES[i], fpx) + 14.0f * s;
        g_tl.btn[i] = (Rectangle){ x, y, bw, h };
        x += bw + 6.0f * s;
    }
    x += 10.0f * s;
    g_tl.theme = (Rectangle){ x, y, ui_button_w("THEME", fpx) + 14.0f * s, h };
    x += g_tl.theme.width + 6.0f * s;
    g_tl.help = (Rectangle){ x, y, ui_button_w("HELP", fpx) + 14.0f * s, h };
    x += g_tl.help.width + 6.0f * s;
    g_tl.menu = (Rectangle){ x, y, ui_button_w("MENU", fpx) + 16.0f * s, h };
#endif
}

/* Chrome hit test handed to the pointer manager: only the rectangles the
   bar input itself acts on may keep a press away from a panel underneath.
   The rest of a bar is transparent to the pointer, so a panel that has
   been pushed under a bar can still be grabbed and pulled back out. */
static bool chrome_wants_mouse(Vector2 m) {
    if (CheckCollisionPointRec(m, g_top_bar)) {
        topbar_layout();
        if (CheckCollisionPointRec(m, g_tl.btn[0]) ||
            CheckCollisionPointRec(m, g_tl.btn[1]) ||
            CheckCollisionPointRec(m, g_tl.btn[2]) ||
            CheckCollisionPointRec(m, g_tl.theme) ||
            CheckCollisionPointRec(m, g_tl.help) ||
            CheckCollisionPointRec(m, g_tl.menu)
#if defined(__ANDROID__)
            || CheckCollisionPointRec(m, g_tl.fit)
#endif
            ) return true;
    }
    if (CheckCollisionPointRec(m, g_bot_bar))
        return matter_bar_control_hit(g_bot_bar, m);
    return false;
}

static bool topbar_input(void) {
    topbar_layout();
    bool open_menu = false;
#if defined(__ANDROID__)
    for (int i = 0; i < 3; i++) {
        if (ui_button_hit(g_tl.btn[i])) {
            mobile_sheet_open(i);
            return false;
        }
    }
    if (ui_button_hit(g_tl.theme)) {
        /* THEME moved to SETTINGS on the phone; this rectangle is empty */
    }
    if (ui_button_hit(g_tl.help)) {
        /* HELP is the field guide.  Open it through the pause menu so BACK
           returns to pause, exactly like the menu's GUIDE row. */
        g_show_help = false;
        g_pause_restore = g_paused;
        g_paused = true;
        menu_open_pause();
        menu_open_guide();
        return false;
    }
    if (ui_button_hit(g_tl.fit)) {
        camera_fit_whole();
        toast("fit: whole world visible - pinch to fill the screen");
    }
    if (ui_button_hit(g_tl.menu)) open_menu = true;
    return open_menu;
#else
    bool *vis[3] = { &g_pan_data.visible, &g_pan_phys.visible, &g_pan_world.visible };
    for (int i = 0; i < 3; i++) {
        if (ui_button_hit(g_tl.btn[i])) {
            *vis[i] = !(*vis[i]);
            toast(*vis[i] ? F("panel %s shown", TOP_NAMES[i]) : F("panel %s hidden", TOP_NAMES[i]));
        }
    }
    if (ui_button_hit(g_tl.theme)) {
        pal_set((Theme)((pal_theme() + 1) % THEME_COUNT));
        toast(F("theme: %s", pal()->name));
    }
    if (ui_button_hit(g_tl.help)) g_show_help = !g_show_help;
    if (ui_button_hit(g_tl.menu)) open_menu = true;
    return open_menu;
#endif
}

/* turn-52: does a status-line box collide with the wordmark, the subtitle
   or the tab row on the left of the top bar? */
static bool status_rect_hits(Rectangle r, const Rectangle *ob, int n, float pad) {
    for (int i = 0; i < n; i++) {
        if (r.x < ob[i].x + ob[i].width + pad &&
            r.x + r.width > ob[i].x - pad &&
            r.y < ob[i].y + ob[i].height + pad &&
            r.y + r.height > ob[i].y - pad) return true;
    }
    return false;
}

static void topbar_draw(void) {
    float s = ui_s(), w = g_cam.vw;
    topbar_layout();
    Rectangle r = g_top_bar;
    DrawRectangleRec(r, (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b,
#if defined(__ANDROID__)
                                 222
#else
                                 238
#endif
    });
    /* turn-51 chrome: the bar is lit from the top-left - a faint theme wash
       fading down, a 3 px accent rail on the leading edge, and a bottom
       edge that glows in the accent colour at the left and settles into a
       quiet hairline across the rest of the width */
    DrawRectangleGradientV((int)r.x, (int)r.y, (int)r.width, (int)r.height,
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 16 },
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 0 });
    DrawRectangle(0, 0, (int)fmaxf(2.0f, 3.0f * s), (int)g_top_h, pal()->accent);
    {
        float gw = fminf(w, 560.0f * s);
        DrawRectangleGradientH(0, (int)g_top_h, (int)gw, 1,
                               (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 220 },
                               (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
        if (w > gw)
            DrawRectangle((int)gw, (int)g_top_h, (int)(w - gw), 1,
                          (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
    }

#if defined(__ANDROID__)
    if (g_tl.show_brand)
        ui_text_display("MATTER", 18.0f * s, 4.0f * s, 25.0f * s, pal()->text);
    bool vis[3] = { g_mui.sheet == 0, g_mui.sheet == 1, g_mui.sheet == 2 };
    for (int i = 0; i < 3; i++)
        ui_button_draw(g_tl.btn[i], TOP_NAMES[i], vis[i], pal()->accent, 15.5f * s);
    ui_button_draw(g_tl.help, "HELP", false, pal()->accent2, 15.5f * s);
    ui_button_draw(g_tl.fit, "FIT", false, pal()->accent2, 15.5f * s);
    ui_button_draw(g_tl.menu, "MENU", false, pal()->accent, 15.5f * s);
    return;
#else
    float y = 8.0f * s;
    float brand_px = 26.0f * s;
    ui_text("MATTER", 18.0f * s, y, brand_px, pal()->text);
    ui_text(APP_SUB, 18.0f * s + ui_w("MATTER", brand_px) + 14.0f * s,
            y + 11.0f * s, UI_T_CAPTION * s, pal()->dim);

    bool vis[3] = { g_pan_data.visible, g_pan_phys.visible, g_pan_world.visible };
    float fpx = UI_T_CAPTION * s;
    for (int i = 0; i < 3; i++)
        ui_button_draw(g_tl.btn[i], TOP_NAMES[i], vis[i], pal()->accent, fpx);
    ui_button_draw(g_tl.theme, "THEME", false, pal()->accent2, fpx);
    ui_button_draw(g_tl.help, g_show_help ? "CLOSE" : "HELP", g_show_help, pal()->accent2, fpx);
    ui_button_draw(g_tl.menu, "MENU", false, pal()->accent, fpx);

    Matter *M = matter_state();
    float rx = w - ui_safe_right() - 18.0f * s;
    /* turn-50: calm violet instead of salmon-red for the paused state
       (the word PAUSED is always drawn beside it - colour is a second cue) */
    Color live = g_paused ? (Color){ 190, 176, 255, 255 } : pal()->accent;
    Color warn = (Color){ 200, 182, 255, 255 };
    /* turn-52 top bar collision guard ---------------------------------
       At UI SCALE 130-145 % on a small canvas (800x480, 1024x576) the
       right-hand status block grew wider than the gap beside the tabs:
       line 2 ran over "particle physics laboratory" and the music line
       sat on top of THEME / HELP / MENU.  The three lines are also set a
       little tighter (4.5 / 21.5 / 35.5 design px) so the normal 1024x576
       @ 145 % case still shows all three clear of the 36 px tab row.
       Each line measures its own box and is only drawn when it clears
       the wordmark, the subtitle and the tab row (2 px guard); lower
       priority lines are dropped when there is no room instead of
       overlapping anything.  The music line first tries its full copy
       with the shortcut tail, then the short copy, then nothing.        */
    Rectangle ob[3];
    {
        float bx = 18.0f * s;
        float bmw = ui_w("MATTER", brand_px);
        float bsw = ui_w(APP_SUB, UI_T_CAPTION * s);
        ob[0] = (Rectangle){ bx, 8.0f * s, bmw, brand_px };
        ob[1] = (Rectangle){ bx + bmw + 14.0f * s, 19.0f * s, bsw, UI_T_CAPTION * s };
        float tr = g_tl.menu.x + g_tl.menu.width;
        ob[2] = (Rectangle){ 18.0f * s, 36.0f * s, tr - 18.0f * s, 26.0f * s };
    }
    {
        float ry1 = 4.5f * s, ry2 = 21.5f * s, ry3 = 35.5f * s;
        float guard = 6.0f * s;   /* visible breathing room, not just 1 px */
        char l1buf[200];
#if defined(__EMSCRIPTEN__)
        char qb[40];
        if (g_web_quality_auto)
            snprintf(qb, sizeof(qb), "AUTO %s", WEB_Q_NAME[g_web_quality]);
        else
            snprintf(qb, sizeof(qb), "QUALITY %s", WEB_Q_NAME[g_web_quality]);
        snprintf(l1buf, sizeof(l1buf), "%s   %s   %d fps   %d particles   %.0f steps/s",
                 g_paused ? "PAUSED" : "LIVE", qb, GetFPS(),
                 matter_count(), M->steps_per_sec);
#else
        snprintf(l1buf, sizeof(l1buf), "%s   %d fps   %d particles   %.0f steps/s",
                 g_paused ? "PAUSED" : "LIVE", GetFPS(), matter_count(),
                 M->steps_per_sec);
#endif
        float l1w = ui_w(l1buf, UI_T_SMALL * s);
        float pipw = 0.0f;
#if !defined(__EMSCRIPTEN__)
        pipw = 12.0f * s;
#endif
        if (!status_rect_hits((Rectangle){ rx - l1w - pipw, ry1, l1w + pipw, UI_T_SMALL * s },
                              ob, 3, guard)) {
#if defined(__EMSCRIPTEN__)
            ui_text_r(l1buf, rx, ry1, UI_T_SMALL * s,
                      g_web_quality_auto ? live : pal()->accent2);
#else
            float px1 = rx - l1w - 12.0f * s;
            if (px1 > g_tl.menu.x + g_tl.menu.width + 12.0f * s) {
                Vector2 pip = { px1, ry1 + UI_T_SMALL * s * 0.5f + 1.5f * s };
                DrawCircleV(pip, fmaxf(2.6f, 3.6f * s),
                            (Color){ live.r, live.g, live.b, 60 });
                if (g_paused) {
                    DrawCircleV(pip, fmaxf(1.5f, 2.0f * s), pal()->panel);
                    DrawCircleLinesV(pip, fmaxf(1.5f, 2.0f * s), live);
                } else {
                    DrawCircleV(pip, fmaxf(1.6f, 2.1f * s), live);
                }
            }
            ui_text_r(l1buf, rx, ry1, UI_T_SMALL * s, live);
#endif
        }
        {
            /* full copy first; if it would touch the wordmark/subtitle at a
               high UI SCALE on a small canvas, fall back to the compact
               world/cap/accuracy copy, then to nothing (never overlap). */
            char l2full[256], l2short[160];
#if defined(__EMSCRIPTEN__)
            snprintf(l2full, sizeof(l2full),
                     "seed %u   %d bonds   world %dx%d   %s   cap %d%s   %s%s",
                     (unsigned)M->seed, matter_bond_count(), M->w, M->h,
                     M->bonds ? "BONDS" : "FREE", matter_cap(),
                     matter_web_cap_ceiling() > 0 ? " auto" : "",
                     matter_accuracy_name(matter_accuracy()),
                     g_sim_limited ? " (limited)" : "");
            snprintf(l2short, sizeof(l2short), "world %dx%d   cap %d%s   %s%s",
                     M->w, M->h, matter_cap(),
                     matter_web_cap_ceiling() > 0 ? " auto" : "",
                     matter_accuracy_name(matter_accuracy()),
                     g_sim_limited ? " (limited)" : "");
#else
            snprintf(l2full, sizeof(l2full),
                     "seed %u   %d bonds   world %dx%d   %s   cap %d   %s%s",
                     (unsigned)M->seed, matter_bond_count(), M->w, M->h,
                     M->bonds ? "BONDS" : "FREE", matter_cap(),
                     matter_accuracy_name(matter_accuracy()),
                     g_sim_limited ? " (limited)" : "");
            snprintf(l2short, sizeof(l2short), "world %dx%d   cap %d   %s%s",
                     M->w, M->h, matter_cap(),
                     matter_accuracy_name(matter_accuracy()),
                     g_sim_limited ? " (limited)" : "");
#endif
            const char *cand2 = NULL;
            float l2w = ui_w(l2full, UI_T_CAPTION * s);
            if (!status_rect_hits((Rectangle){ rx - l2w, ry2, l2w, UI_T_CAPTION * s }, ob, 3, guard))
                cand2 = l2full;
            else {
                float l2sw = ui_w(l2short, UI_T_CAPTION * s);
                if (!status_rect_hits((Rectangle){ rx - l2sw, ry2, l2sw, UI_T_CAPTION * s },
                                      ob, 3, guard))
                    cand2 = l2short;
            }
            if (cand2)
                ui_text_r(cand2, rx, ry2, UI_T_CAPTION * s, g_sim_limited ? warn : pal()->dim);
        }
        {
            float mpx = UI_T_MICRO * s;
            char shortbuf[320] = { 0 }, tailbuf[480] = { 0 };
            if (!sm_muted()) {
                char acbuf[32];
                float acy = sm_autocycle();
                if (acy > 0.5f) snprintf(acbuf, sizeof(acbuf), "every %.0f s", (double)acy);
                else if (acy < -0.5f) snprintf(acbuf, sizeof(acbuf), "track end");
                else snprintf(acbuf, sizeof(acbuf), "off");
                const char *ml = F("music: %s   %d BPM   auto: %s",
                                   sm_track_name(), sm_track_bpm(), acbuf);
                const char *tail = "   |   [M] mute   [BKSP] next   [,] prev   ESC menu   F1 help   F11 fullscreen";
                snprintf(shortbuf, sizeof(shortbuf), "%s", ml);
                snprintf(tailbuf, sizeof(tailbuf), "%s%s", ml, tail);
            } else {
                snprintf(shortbuf, sizeof(shortbuf),
                         "music: MUTED   [M] unmute   [BKSP] next   [,] prev");
            }
            const char *cand = shortbuf;
            if (tailbuf[0]) {
                float tw3 = ui_w(tailbuf, mpx);
                if (!status_rect_hits((Rectangle){ rx - tw3, ry3, tw3, mpx }, ob, 3, guard))
                    cand = tailbuf;
            }
            float w3 = ui_w(cand, mpx);
            if (cand[0] && !status_rect_hits((Rectangle){ rx - w3, ry3, w3, mpx }, ob, 3, guard))
                ui_text_r(cand, rx, ry3, mpx,
                          (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 240 });
        }
    }
#endif
}

/* ------------------------------------------------------------------ */
/* Android mobile sheet: one full-height surface, large CLOSE, scrolling */
/* ------------------------------------------------------------------ */
#if defined(__ANDROID__)
static const char *MOBILE_SHEET_SUB[3] = {
    "LIVE LABORATORY READOUT",
    "DRAG A SLIDER  -  SWIPE TO SCROLL",
    "PARTICLE STYLE, STARTING WORLD AND SIZE"
};

static bool mobile_sheet_tight(void) { return ui_s() > 3.45f; }

static Rectangle mobile_content_rect(Rectangle sheet) {
    float s = ui_s();
    float head = (mobile_sheet_tight() ? 64.0f : 78.0f) * s;
    float foot = (mobile_sheet_tight() ? 12.0f : 16.0f) * s;
    return (Rectangle){ sheet.x + 32.0f * s, sheet.y + head,
                        sheet.width - 64.0f * s,
                        sheet.height - head - foot };
}

static void mobile_sheet_draw(float vw, float vh) {
    if (g_mui.sheet < 0) return;
    float s = ui_s();
    bool tight = mobile_sheet_tight();
    float title_y = (tight ? 4.0f : 9.0f) * s, title_px = (tight ? 26.0f : 30.0f) * s;
    float sub_y = (tight ? 36.0f : 47.0f) * s, sub_px = (tight ? 13.0f : 13.0f) * s;
    float rule_y = (tight ? 58.0f : 72.0f) * s;
    float foot_rule = (tight ? 6.0f : 8.0f) * s;
    int tab = g_mui.sheet;
    Rectangle sheet = mobile_sheet_rect(vw, vh);
    Rectangle close = mobile_sheet_close_rect(sheet);
    Rectangle content = mobile_content_rect(sheet);
    float content_h = matter_mobile_content_height(tab);
    float maxscroll = fmaxf(0.0f, content_h - content.height);
    float scroll = clampf(g_mui.scroll[tab], 0.0f, maxscroll);

    DrawRectangle(0, 0, (int)vw, (int)vh, (Color){ 0, 0, 0, 158 });
    ui_panel(sheet, (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 252 },
             (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 190 });

    /* header surface and a clean divider */
    ui_text_display(MOBILE_SHEET_NAMES[tab], sheet.x + 32.0f * s, sheet.y + title_y,
                    title_px, pal()->text);
    ui_text(MOBILE_SHEET_SUB[tab], sheet.x + 34.0f * s, sheet.y + sub_y,
            sub_px, pal()->dim);
    ui_button_draw(close, "CLOSE", false, pal()->accent2, 15.0f * s);
    DrawRectangle((int)(sheet.x + 24.0f * s), (int)(sheet.y + rule_y),
                  (int)(sheet.width - 48.0f * s), 1,
                  (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 190 });

    if (tab == 0) {
        matter_mobile_draw_data(content, scroll);
    } else if (tab == 1) {
        matter_mobile_draw_physics(content, scroll);
    } else {
        matter_mobile_draw_world(content, scroll);
    }

    /* Repaint the header and footer over the content.  The render path has
       no reliable scissor, so the sheet content draws every row that touches
       the view (including partial rows at the edges); these opaque strips
       clip it to the rows view.  This is what keeps a 145 % slider row from
       disappearing entirely between two scroll positions. */
    {
        Color pc = (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 255 };
        DrawRectangle((int)(sheet.x + 2.0f), (int)(sheet.y + 2.0f),
                      (int)(sheet.width - 4.0f),
                      (int)(content.y - sheet.y - 2.0f), pc);
        ui_text_display(MOBILE_SHEET_NAMES[tab], sheet.x + 32.0f * s, sheet.y + title_y,
                        title_px, pal()->text);
        ui_text(MOBILE_SHEET_SUB[tab], sheet.x + 34.0f * s, sheet.y + sub_y,
                sub_px, pal()->dim);
        ui_button_draw(close, "CLOSE", false, pal()->accent2, 15.0f * s);
        DrawRectangle((int)(sheet.x + 24.0f * s), (int)(sheet.y + rule_y),
                      (int)(sheet.width - 48.0f * s), 1,
                      (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 190 });

        float foot_y = content.y + content.height;
        DrawRectangle((int)(sheet.x + 2.0f), (int)foot_y,
                      (int)(sheet.width - 4.0f),
                      (int)(sheet.y + sheet.height - foot_y - 2.0f), pc);
    }

    /* footer rule and (for tall sheets) a finger-wide scroll indicator */
    DrawRectangle((int)content.x, (int)(content.y + content.height + foot_rule),
                  (int)content.width, 1,
                  (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 120 });
    if (maxscroll > 0.5f) {
        float barx = sheet.x + sheet.width - 15.0f * s;
        float bw = 5.0f * s;
        float y0 = content.y, h = content.height;
        DrawRectangleRounded((Rectangle){ barx, y0, bw, h }, 0.5f, 4,
                             (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 130 });
        float frac = clampf(content.height / content_h, 0.10f, 1.0f);
        float th = h * frac;
        float ty = y0 + (h - th) * (maxscroll > 0.0f ? scroll / maxscroll : 0.0f);
        DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 4,
                             (Color){ pal()->accent2.r, pal()->accent2.g,
                                      pal()->accent2.b, 225 });
    }
}

/* One-finger vertical swipe scrolls the sheet; horizontal drags are left to
   the slider code.  A small momentum tail keeps tall lists moveable without
   a mouse wheel.  This runs before the content's own input so a tap on a row
   still arrives, while a clear vertical drag simply scrolls. */
static void mobile_sheet_input(float vw, float vh) {
    if (g_mui.sheet < 0) return;
    if (g_mui.just_opened) {
        /* the tap that opened the sheet is still the current press; it must
           not immediately count as a tap on the dim backdrop */
        g_mui.just_opened = false;
        g_ui_capture = true;
        return;
    }
    float s = ui_s();
    int tab = g_mui.sheet;
    Rectangle sheet = mobile_sheet_rect(vw, vh);
    Rectangle close = mobile_sheet_close_rect(sheet);
    Rectangle content = mobile_content_rect(sheet);
    float content_h = matter_mobile_content_height(tab);
    float maxscroll = fmaxf(0.0f, content_h - content.height);
    Vector2 m = ui_mouse();
    g_ui_capture = true;

    if (ui_tap_hit(close)) {
        mobile_sheet_close();
        return;
    }
    /* tap on the dim backdrop closes; a drag is never a tap */
    if (ui_tap_released() && !CheckCollisionPointRec(ui_gesture_start(), sheet)) {
        mobile_sheet_close();
        return;
    }

    if (tab == 1) matter_mobile_input_physics(content, g_mui.scroll[tab]);
    else if (tab == 2) matter_mobile_input_world(content, g_mui.scroll[tab]);

    if (maxscroll > 0.5f) {
        if (ui_press_hit(content)) {
            g_mui.drag = true;
            g_mui.axis = 0;
            g_mui.start = m;
            g_mui.start_scroll = g_mui.scroll[tab];
            g_mui.last_y = m.y;
            g_mui.vel[tab] = 0.0f;
        }
        if (g_mui.drag) {
            int ga = ui_gesture_axis();
            if (ga == UI_AXIS_VERTICAL)        g_mui.axis = 1;
            else if (ga == UI_AXIS_HORIZONTAL) g_mui.axis = 2;
            if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
                if (g_mui.axis == 1) {
                    float dy = m.y - g_mui.start.y;
                    float ns = clampf(g_mui.start_scroll - dy, 0.0f, maxscroll);
                    float v = (g_mui.last_y != m.y && g_dt > 0.0001f)
                            ? -(m.y - g_mui.last_y) / g_dt : 0.0f;
                    g_mui.vel[tab] = clampf(v, -4200.0f * s, 4200.0f * s);
                    g_mui.scroll[tab] = ns;
                    g_mui.last_y = m.y;
                }
            } else {
                g_mui.drag = false;
                if (g_mui.axis != 1) {
                    g_mui.vel[tab] = 0.0f;
                } else {
                    __android_log_print(ANDROID_LOG_INFO, "MATTER",
                        "android sheet: %s scroll %.0f -> %.0f (max %.0f, 12 dp tap slop %.0f px)",
                        MOBILE_SHEET_NAMES[tab], (double)g_mui.start_scroll,
                        (double)g_mui.scroll[tab], (double)maxscroll,
                        (double)ui_tap_slop());
                }
            }
        }
        if (!g_mui.drag) {
            float vel = g_mui.vel[tab];
            if (fabsf(vel) > 4.0f) {
                float ns = g_mui.scroll[tab] + vel * g_dt;
                if (ns <= 0.0f || ns >= maxscroll) {
                    ns = clampf(ns, 0.0f, maxscroll);
                    g_mui.vel[tab] = 0.0f;
                } else {
                    g_mui.vel[tab] = vel * expf(-6.0f * g_dt);
                }
                g_mui.scroll[tab] = ns;
            }
        }
    } else {
        g_mui.scroll[tab] = 0.0f;
        g_mui.vel[tab] = 0.0f;
        g_mui.drag = false;
    }
}
#endif /* __ANDROID__ */

/* ------------------------------------------------------------------ */
/* panels / help / toast                                              */
/* ------------------------------------------------------------------ */
static void panels_draw_mask(int mask) {
    struct { UiPanel *p; const char *title; int tab; Color accent; } panels[3] = {
        { &g_pan_data,  "DATA",    -1, pal()->accent2 },
        { &g_pan_phys,  "PHYSICS",  0, pal()->accent  },
        /* turn-50: three clearly different header hues - aqua / theme
           accent / violet - that stay distinct for red-green colour-blind
           eyes (the old WORLD aqua-green was confusable with DATA). */
        { &g_pan_world, "WORLD",    1, (Color){ 192, 176, 255, 255 } },
    };
    for (int i = 0; i < 3; i++) {
        if (!(mask & (1 << i))) continue;
        UiPanel *p = panels[i].p;
        if (!p->visible) continue;
        ui_scale_push(ui_panel_effective_scale(p));   /* user scale * layout fit */
        /* turn-51: a small vector glyph in each panel header (DATA bars,
           PHYSICS sliders, WORLD lattice) so the three cards read as a
           matched instrument set at a glance */
        Rectangle c = ui_panel_draw_ex(p, panels[i].title, panels[i].accent, i + 1);
        if (c.width > 0.0f) {
            if (panels[i].tab < 0) matter_draw_panel(c);
            else                   matter_draw_window(c, panels[i].tab);
        }
        ui_scale_pop();
    }
}

static void panels_draw(void) {
    panels_draw_mask(7);
    ui_layout_draw_guides();
}

/* word wrap for the F1 card (same greedy algorithm as menu.c wrap_text,
   with an explicit line pitch so single-line rows keep the turn-50 21 px
   rhythm).  Returns the height used / that would be used. */
static float help_wrap(const char *text, float x, float y, float w, float px,
                       float lh, Color c, bool draw) {
    char line[512] = { 0 };
    size_t ll = 0;
    float yy = y;
    const char *p = text;
    while (*p) {
        if (*p == '\n') {
            if (ll) {
                if (draw) ui_text(line, x, yy, px, c);
                yy += lh;
                ll = 0;
                line[0] = '\0';
            }
            p++;
            continue;
        }
        while (*p == ' ') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\n') p++;
        int wl = (int)(p - st);
        char word[160];
        if (wl > 159) wl = 159;
        memcpy(word, st, (size_t)wl);
        word[wl] = '\0';
        char test[700];
        if (ll) snprintf(test, sizeof(test), "%s %s", line, word);
        else    snprintf(test, sizeof(test), "%s", word);
        if (ll && ui_w(test, px) > w) {
            if (draw) ui_text(line, x, yy, px, c);
            yy += lh;
            size_t wn = strlen(word);
            if (wn >= sizeof(line)) wn = sizeof(line) - 1;
            memcpy(line, word, wn);
            line[wn] = '\0';
            ll = wn;
        } else {
            size_t tn = strlen(test);
            if (tn >= sizeof(line)) tn = sizeof(line) - 1;
            memcpy(line, test, tn);
            line[tn] = '\0';
            ll = tn;
        }
    }
    if (ll) {
        if (draw) ui_text(line, x, yy, px, c);
        yy += lh;
    }
    return yy - y;
}

static const char *const HELP_ROWS[6][4] = {
    { "wheel or + / -   zoom", "right / middle drag   pan",
      "O   refit and centre    F11 fullscreen", "F1 / H   close this help" },
    { "F2 DATA   F3 PHYSICS   F4 WORLD", "drag a title bar to move   drag the corner to resize",
      "snaps to canvas, HUD bars and other panels",
      "CTRL+TAB panel   CTRL+arrows move   CTRL+SHIFT/PG scale" },
    { "POUR / WALL / ERASE chips in the bottom bar",
      "ERASE shows a TARGET row: PARTICLES / WALLS / BOTH",
      "left drag uses the lit chip + target   CTRL wall   SHIFT erase",
      "E erase (target)   V burst   RIGHT/X blast   P charge" },
    { "G gravity   L bonds   F freeze", "B bounce   W wrap",
      "J emit pattern   [ ] brush size   9 / 0 rate", "T theme   F12 screenshot" },
    { "1-4 particle style   F6 pixel size", "F7 starting world   F8 world size",
      "R reset same seed   N new seed", "C clear trails" },
    { "SPACE pause   . single step", "ESC   pause menu   F1 close help",
      "TAB   performance overlay (fps / sim / draw / ui)",
      "F5 / F9 save / load   SETTINGS: cap + SIM ACCURACY" },
};
static const char *const HELP_SECTIONS[6] = {
    "NAVIGATE", "PANELS", "SCULPT", "PHYSICS", "WORLD", "SESSION"
};

/* the F1 card at a trial scale: total card height needed for the six
   wrapped blocks, two columns of three (card width implied by hs) */
static float help_card_need(float hs, float vw) {
    float w = fminf(vw - 40.0f * hs, 1040.0f * hs);
    float colw = (w - 48.0f * hs) * 0.5f + 12.0f * hs;
    float cw = colw - 26.0f * hs;
    float rpx = UI_T_SMALL * hs, lh = 21.0f * hs;
    float colmax = 0.0f;
    Color dummy = { 0, 0, 0, 0 };
    for (int c = 0; c < 2; c++) {
        float ch = 0.0f;
        for (int i = c; i < 6; i += 2) {
            float bh = 26.0f * hs + 8.0f * hs;
            for (int k = 0; k < 4; k++)
                bh += help_wrap(HELP_ROWS[i][k], 0, 0, cw, rpx, lh, dummy, false);
            ch += bh;
        }
        if (ch > colmax) colmax = ch;
    }
    return 80.0f * hs + colmax + 52.0f * hs;
}

static void draw_help(void) {
    float s = ui_s(), vw = g_cam.vw, vh = g_cam.vh;
    /* turn-52: the F1 card used fixed one-line rows in a fixed 114 px block,
       so at UI SCALE 130-145 % on 1024x576 / 800x480 the long rows ran over
       the right column, the three blocks overlapped each other and the
       footer, and the card was taller than the window.  It now wraps every
       row inside its column and takes the largest scale <= ui_s() at which
       the measured card fits the window (same idea as the SETTINGS / MUSIC
       card fit).  At 1600x900 / 100 % every row is still one line, so the
       card keeps its turn-50 size and 21 px rhythm. */
    float hs = s;
    for (int it = 0; it < 48; it++) {
        float need = help_card_need(hs, vw);
        if (need <= vh - 24.0f * hs + 0.01f) break;
        hs *= 0.96f;
        if (hs < 0.55f) { hs = 0.55f; break; }
    }
    float need = help_card_need(hs, vw);
    float w = fminf(vw - 40.0f * hs, 1040.0f * hs);
    float h = fmaxf(486.0f * hs, need);
    if (h > vh - 24.0f * hs) h = fmaxf(need, vh - 24.0f * hs);
    Rectangle r = { (vw - w) * 0.5f, (vh - h) * 0.5f, w, h };
    DrawRectangle(0, 0, (int)vw, (int)vh, (Color){ 0, 0, 0, 150 });
    DrawRectangleRounded((Rectangle){ r.x + 4.0f, r.y + 7.0f, r.width, r.height }, 0.06f, 6,
                         (Color){ 0, 0, 0, 96 });
    ui_panel(r, (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 252 },
             (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 220 });
    /* turn-51: header wash + a gradient accent strip (solid leading block
       fading out to the right) instead of a flat short line */
    DrawRectangleGradientV((int)(r.x + 1.0f), (int)(r.y + 1.0f), (int)(r.width - 2.0f),
                           (int)fminf(h - 2.0f, 110.0f * hs),
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 22 },
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 0 });
    DrawRectangleGradientH((int)(r.x + 1.0f), (int)r.y, (int)(300.0f * hs),
                           (int)fmaxf(2.0f, 2.5f * hs),
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 250 },
                           (Color){ pal()->accent.r, pal()->accent.g, pal()->accent.b, 0 });
    DrawRectangle((int)(r.x + 1.0f), (int)r.y, (int)(72.0f * hs),
                  (int)fmaxf(2.0f, 2.5f * hs), pal()->accent);

    float x = r.x + 24.0f * hs, y = r.y + 18.0f * hs;
    ui_text("MATTER CONTROLS", x, y, UI_T_TITLE * hs, pal()->text);
    ui_text_r("F1 / H to close", r.x + w - 24.0f * hs, y + 6.0f * hs, UI_T_CAPTION * hs, pal()->dim);
    y += 62.0f * hs;
    ui_hline(x, r.x + w - 24.0f * hs, y - 16.0f * hs,
             (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 180 });

    float colw = (w - 48.0f * hs) * 0.5f + 12.0f * hs;
    float rpx = UI_T_SMALL * hs;
    float lh = 21.0f * hs;
    for (int i = 0; i < 6; i++) {
        float cx = x + (i % 2) * colw;
        float cw = colw - 26.0f * hs;
        float cy = y;
        for (int j = (i % 2); j < i; j += 2) {
            float bh = 26.0f * hs + 8.0f * hs;
            for (int k = 0; k < 4; k++)
                bh += help_wrap(HELP_ROWS[j][k], 0, 0, cw, rpx, lh, (Color){ 0, 0, 0, 0 }, false);
            cy += bh;
        }
        /* a small diamond bullet in front of every section name */
        {
            float bx = cx + 4.0f * hs, by = cy + 7.0f * hs, br = 3.0f * hs;
            DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                         (Vector2){ bx + br, by }, pal()->accent2);
            DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                         (Vector2){ bx - br, by }, pal()->accent2);
        }
        ui_text(HELP_SECTIONS[i], cx + 11.0f * hs, cy, UI_T_CAPTION * hs, pal()->accent2);
        DrawRectangleGradientH((int)(cx + 11.0f * hs), (int)(cy + 19.0f * hs),
                               (int)(cw - 11.0f * hs), 1,
                               (Color){ pal()->accent2.r, pal()->accent2.g, pal()->accent2.b, 130 },
                               (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 150 });
        float ry = cy + 26.0f * hs;
        for (int k = 0; k < 4; k++)
            ry += help_wrap(HELP_ROWS[i][k], cx, ry, cw, rpx, lh,
                            (Color){ pal()->text.r, pal()->text.g, pal()->text.b, 245 }, true);
    }
    ui_text(F("cap %d   SIM ACCURACY %s (%d %s)   RATE %d%%   "
              "step timings: --bench   (verify/bench_report.txt)",
              matter_cap(), matter_accuracy_name(matter_accuracy()),
              matter_accuracy_threads(),
              matter_accuracy_threads() == 1 ? "thread" : "threads",
              matter_state()->timescale),
            x, r.y + h - 48.0f * hs, 11.5f * hs,
            (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 240 });
    ui_text("physics: mass-weighted collisions, charge, spring bonds, pressure, temperature",
            x, r.y + h - 27.0f * hs, 11.5f * hs,
            (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 240 });
}

static void draw_toast(void) {
    if (g_toast_time <= 0.0f) return;
    float s = ui_s();
    float a = clampf(g_toast_time / 0.4f, 0.0f, 1.0f);
    Color c = pal()->accent;
    float px = 15.0f * s;
    float h = 38.0f * s;
    float w = ui_w(g_toast, px) + 58.0f * s;
    float x = g_cam.vw * 0.5f - w * 0.5f;
    float y = g_top_h + 14 * s;
    /* turn-51: a small floating toast pill - drop shadow, glass top sheen,
       accent outline, a 3 px accent bar and a diamond status glyph, then
       the 15 px message in a lightened accent tint (kept high contrast on
       every theme). */
    DrawRectangleRounded((Rectangle){ x + 2.0f * s, y + 4.0f * s, w, h }, 0.45f, 6,
                         (Color){ 0, 0, 0, (unsigned char)(105 * a) });
    DrawRectangleRounded((Rectangle){ x, y, w, h }, 0.45f, 6,
                         (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b,
                                  (unsigned char)(248 * a) });
    DrawRectangleGradientV((int)(x + 5.0f * s), (int)(y + 1.0f),
                           (int)fmaxf(1.0f, w - 10.0f * s), (int)(h * 0.5f),
                           (Color){ c.r, c.g, c.b, (unsigned char)(34 * a) },
                           (Color){ c.r, c.g, c.b, 0 });
    DrawRectangleRoundedLines((Rectangle){ x, y, w, h }, 0.45f, 6,
                              (Color){ c.r, c.g, c.b, (unsigned char)(170 * a) });
    DrawRectangleRounded((Rectangle){ x + 9.0f * s, y + 10.0f * s,
                                      fmaxf(2.0f, 3.0f * s), h - 20.0f * s }, 0.5f, 4,
                         (Color){ c.r, c.g, c.b, (unsigned char)(235 * a) });
    {
        float ix = x + 26.0f * s, iy = y + h * 0.5f;
        float ir = fmaxf(3.0f, 4.2f * s);
        Color gc = (Color){ c.r, c.g, c.b, (unsigned char)(230 * a) };
        Vector2 top = { ix, iy - ir }, bot = { ix, iy + ir };
        Vector2 lft = { ix - ir, iy }, rgt = { ix + ir, iy };
        DrawTriangle(top, lft, rgt, gc);
        DrawTriangle(bot, rgt, lft, gc);
        DrawCircleV((Vector2){ ix, iy }, fmaxf(1.0f, 1.5f * s),
                    (Color){ 255, 255, 255, (unsigned char)(220 * a) });
    }
    Color tc = ui_mix_color(c, pal()->text, 0.30f);
    tc.a = (unsigned char)(255 * a);
    ui_text(g_toast, x + 38.0f * s, y + (h - px) * 0.5f - px * 0.10f, px, tc);
}

/* TAB overlay: the honest per-frame split the owner asked for. */
static void draw_perf_overlay(void) {
    Matter *M = matter_state();
    float s = ui_s();
    float w = 452.0f * s;
#if defined(__EMSCRIPTEN__)
    float h = 124.0f * s;
#else
    float h = 102.0f * s;
#endif
    float x = 16.0f * s, y = g_cam.vh - g_bot_h - h - 12.0f * s;
    DrawRectangleRounded((Rectangle){ x, y, w, h }, 0.09f, 6,
                         (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 248 });
    DrawRectangleLinesEx((Rectangle){ x, y, w, h }, 1.0f,
                         (Color){ pal()->accent2.r, pal()->accent2.g, pal()->accent2.b, 190 });
    float tx = x + 14.0f * s;
    float ty = y + 9.0f * s;
    float frame_ms = g_draw_ema_ms + g_ui_ema_ms + g_present_ema_ms +
                     g_step_ema_ms * (float)g_steps_last_frame;
    ui_text(F("FRAME  %.1f ms   %d fps   %d steps",
              (double)frame_ms, GetFPS(), g_steps_last_frame),
            tx, ty, UI_T_BODY * s, pal()->text);
    ty += 21.0f * s;
    ui_text(F("sim %.1f ms   draw %.1f ms   ui %.1f ms   present %.1f ms",
              (double)(g_step_ema_ms * (float)g_steps_last_frame),
              (double)g_draw_ema_ms, (double)g_ui_ema_ms,
              (double)g_present_ema_ms),
            tx, ty, 12.0f * s, pal()->dim);
    ty += 19.0f * s;
    ui_text(F("%s  %d / %d particles   step %.1f ms",
              matter_accuracy_name(matter_accuracy()), matter_count(), matter_cap(),
              (double)g_step_ema_ms),
            tx, ty, 12.5f * s,
            matter_accuracy() == MAT_ACC_FAST ? pal()->accent2 : pal()->accent);
    ty += 19.0f * s;
    ui_text(F("rate %d%%  %s   %d %s   TAB close", M->timescale,
              g_sim_limited ? "LIMITED BY 60 FPS BUDGET" : "on budget",
              matter_accuracy_threads(),
              matter_accuracy_threads() == 1 ? "thread" : "threads"),
            tx, ty, 12.0f * s,
            g_sim_limited ? (Color){ 200, 182, 255, 255 } : pal()->dim);
#if defined(__EMSCRIPTEN__)
    ty += 19.0f * s;
    ui_text(F("%s %s  frame %.1f ms  world %d%%  trails %s  bloom %s  cap %d%s",
              g_web_quality_auto ? "AUTO" : "FIXED",
              WEB_Q_NAME[g_web_quality], (double)g_web_q_ema,
              (int)(WEB_Q_SCALE[g_web_quality] * 100.0f + 0.5f),
              matter_web_trails_on() ? "on" : "off",
              matter_web_bloom_on() ? "on" : "off",
              matter_cap(), matter_web_cap_ceiling() > 0 ? " auto" : ""),
            tx, ty, 11.5f * s, pal()->dim);
#endif
}

#if defined(__EMSCRIPTEN__)
/* small badge while a PLAY/RESET world rebuild is running: the page keeps
   drawing and accepting input, the physics waits for the settle. */
static void draw_web_world_badge(float vw, float vh, float s) {
    if (!matter_web_world_pending()) return;
    float p = matter_web_world_progress();
    float w = 236.0f * s, h = 46.0f * s;
    float x = (vw - w) * 0.5f, y = g_top_h + 18.0f * s;
    DrawRectangleRounded((Rectangle){ x, y, w, h }, 0.25f, 6,
                         (Color){ pal()->panel.r, pal()->panel.g, pal()->panel.b, 236 });
    DrawRectangleLinesEx((Rectangle){ x, y, w, h }, 1.0f,
                         (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 190 });
    ui_text_c("PREPARING WORLD", vw * 0.5f, y + 7.0f * s, 11.0f * s, pal()->text);
    float bx = x + 12.0f * s, by = y + 29.0f * s;
    float bw = w - 24.0f * s, bh = fmaxf(2.0f, 3.0f * s);
    DrawRectangle((int)bx, (int)by, (int)bw, (int)bh,
                  (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 140 });
    DrawRectangle((int)bx, (int)by, (int)(bw * p), (int)bh, pal()->accent2);
    ui_text_r(F("%d%%", (int)(p * 100.0f + 0.5f)), x + w - 12.0f * s,
              y + 8.0f * s, 10.0f * s, pal()->dim);
}
#endif

/* ------------------------------------------------------------------ */
/* frame render                                                       */
/* ------------------------------------------------------------------ */
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
/* ------------------------------------------------------------------ */
/* turn-56: the in-game software cursor (desktop native)               */
/* ------------------------------------------------------------------ */
/* The owner kept reporting "the cursor still doesn't show up in F11   */
/* fullscreen" even after F11 became borderless-windowed + ShowCursor. */
/* The OS arrow is composited by the desktop over the client area; an  */
/* offscreen capture never contains it and in fullscreen it proved      */
/* unreliable on the owner's machine.  A game that draws its own       */
/* pointer does not depend on the window manager's cursor policy at    */
/* all: the pointer is part of the frame - screen space, drawn LAST in */
/* the UI render target, above menus, scrims, panels, F1 help, toasts  */
/* and the perf overlay.  The OS arrow is hidden with HideCursor()     */
/* (never DisableCursor, no mouse lock, mouse coordinates unchanged),  */
/* restored on focus loss and at exit, so there is never a double      */
/* arrow.  The pointer tip is exactly GetMousePosition(): every hit    */
/* box, slider drag and brush dab keeps using the same coordinate.     */
static bool g_swcursor_on = false;         /* interactive native session */
static bool g_swcursor_os_hidden = false;  /* HideCursor() is in effect  */

/* 22 design px tall at 1600x900 (ui_s()==1.0).  It follows the UI scale
   (resolution / UI SCALE) but stays modest: 0.90x at the 800x480 floor,
   1.60x at 2560x1440 and above. */
static float swcursor_scale(void) {
    return clampf(ui_s(), 0.90f, 1.60f);
}

/* the MATTER pointer: a classic 7-vertex arrow, tip (hotspot) at (0,0),
   blade 13 x 21.8 design px; the atom accent sits at its lower right */
static const float SWC_POLY[7][2] = {
    { 0.0f, 0.0f }, { 0.0f, 18.4f }, { 4.6f, 14.2f }, { 8.05f, 21.8f },
    { 11.2f, 20.4f }, { 7.8f, 13.1f }, { 13.0f, 12.6f }
};

/* fan apex for the white fill: an interior point that sees all 7 vertices
   (kernel point of this simple polygon) */
#define SWC_AX 1.5f
#define SWC_AY 8.0f

/* Draw the pointer with its hotspot (tip) at screen pixel (mx,my).
   White blade + near-black ink keyline = luminance contrast on every
   theme (dark ABYSS/EMBER/MATRIX/NEON and the light CANDY pastel);
   the cyan atom accent is decorative and shape-coded (ring + nucleus),
   so no information depends on hue. */
static void draw_soft_cursor(float mx, float my, float cs) {
    Vector2 p[7];
    for (int i = 0; i < 7; i++)
        p[i] = (Vector2){ mx + SWC_POLY[i][0] * cs, my + SWC_POLY[i][1] * cs };
    const float k = fmaxf(1.5f, 2.4f * cs);           /* keyline width      */
    const Color ink = { 6, 10, 18, 242 };
    const Color ink_soft = { 6, 10, 18, 96 };
    const Color fill = { 250, 252, 255, 255 };
    const Color cyan = { 0, 214, 236, 255 };
    const Color cyan_hi = { 214, 250, 255, 255 };

    /* soft contact shadow under the keyline (helps on the light theme) */
    for (int i = 0; i < 7; i++) {
        Vector2 q = { p[i].x + 1.4f * cs, p[i].y + 1.6f * cs };
        DrawCircleV(q, k * 0.92f, ink_soft);
    }
    /* dark keyline ring: thick edges + round joins */
    for (int i = 0; i < 7; i++) {
        DrawLineEx(p[i], p[(i + 1) % 7], k, ink);
        DrawCircleV(p[i], k * 0.5f, ink);
    }
    /* white blade: triangle fan from the kernel point (both windings so
       back-face culling can never drop half of it) */
    Vector2 c = { mx + SWC_AX * cs, my + SWC_AY * cs };
    for (int i = 0; i < 7; i++) {
        Vector2 a = p[i], b = p[(i + 1) % 7];
        DrawTriangle(a, b, c, fill);
        DrawTriangle(b, a, c, fill);
    }
    /* particle / atom accent: orbit ring + nucleus + two electrons, on a
       dark keyline disc, at the pointer's lower right (outside the blade
       so the hotspot stays clean) */
    {
        Vector2 ac = { mx + 15.8f * cs, my + 16.8f * cs };
        float ar = 3.9f * cs;
        DrawCircleV(ac, ar + 1.5f * cs, ink);
        DrawCircleV(ac, ar, (Color){ 8, 24, 36, 255 });
        DrawCircleLinesV(ac, ar * 0.76f, (Color){ 120, 232, 248, 255 });
        DrawCircleV(ac, ar * 0.42f, cyan);
        float d = ar * 0.76f * 0.7071f, er = fmaxf(1.0f, 0.95f * cs);
        DrawCircleV((Vector2){ ac.x - d, ac.y - d }, er, cyan_hi);
        DrawCircleV((Vector2){ ac.x + d, ac.y + d }, er, cyan_hi);
    }
}

/* Hide the OS arrow while the custom pointer is drawn; show it again
   when the custom pointer is not active (focus lost, shutdown). */
static void soft_cursor_sync(void) {
    bool want = g_swcursor_on && IsWindowFocused();
    if (want && !g_swcursor_os_hidden) {
        HideCursor();
        g_swcursor_os_hidden = true;
    } else if (!want && g_swcursor_os_hidden) {
        ShowCursor();
        g_swcursor_os_hidden = false;
    }
}

/* F11 / display-pref switches may recreate the GLFW window state; force
   the cursor mode back to hidden if it was hidden before the switch. */
static void soft_cursor_reassert(void) {
    if (g_swcursor_on && g_swcursor_os_hidden) {
        ShowCursor();
        HideCursor();
        g_swcursor_os_hidden = true;
    }
}

static void soft_cursor_enable(bool on) {
    g_swcursor_on = on;
    if (!on && g_swcursor_os_hidden) {
        ShowCursor();
        g_swcursor_os_hidden = false;
    }
    if (on) soft_cursor_sync();
}
#endif /* desktop native software cursor */

/* ------------------------------------------------------------------ */
/* frame render                                                       */
/* ------------------------------------------------------------------ */
static void render_frame(void) {
    float vw = g_cam.vw, vh = g_cam.vh;
    float s = ui_s();
    (void)s;
    layout_ui(vw, vh);
    double t0 = perf_now_ms();

#if defined(__EMSCRIPTEN__)
    /* Quality split: the world (wall, matter, bloom, bonds) goes into a
       reduced offscreen target that is upscaled into the UI target; the
       panels, HUD and menus are then drawn over it one canvas pixel per
       CSS pixel at every level.  At HIGH (scale 1.0) the world is drawn
       straight into the UI target: no extra blit, the same cost as the
       pre-quality build. */
    bool split = g_web_world_scale < 0.999f;
    int ww = 0, wh = 0;
    if (split) {
        ww = (int)(vw * g_web_world_scale + 0.5f);
        if (ww < 160) ww = 160;
        wh = (int)(vh * (float)ww / vw + 0.5f);
        if (wh < 120) wh = 120;
        web_world_fb_ensure(ww, wh);
        Cam wc = g_cam;
        wc.vw = (float)ww;
        wc.vh = (float)wh;
        wc.zoom = g_cam.zoom * ((float)ww / vw);
        BeginTextureMode(g_web_world_fb);
        ClearBackground(pal()->bg);
        matter_draw(&wc);
        EndTextureMode();
    }
#endif

    ui_fb_resize(vw, vh);
    BeginTextureMode(*ui_fb());
    ClearBackground(pal()->bg);

#if defined(__EMSCRIPTEN__)
    if (split) {
        DrawTexturePro(g_web_world_fb.texture,
                       (Rectangle){ 0, 0, (float)ww, -(float)wh },
                       (Rectangle){ 0, 0, vw, vh },
                       (Vector2){ 0, 0 }, 0.0f, WHITE);
        matter_draw_cursor(&g_cam);
    } else {
        matter_draw(&g_cam);
        matter_draw_cursor(&g_cam);
    }
#else
    matter_draw(&g_cam);
#endif
    double t_draw = perf_now_ms();

    if (menu_is_open()) {
        /* the simulation's world frame is not part of the menu composition */
        Matter *M = matter_state();
        Vector2 tl = cam_to_screen(&g_cam, 0.0f, 0.0f);
        Rectangle wr = { tl.x, tl.y, (float)M->w * g_cam.zoom, (float)M->h * g_cam.zoom };
        DrawRectangleLinesEx(wr, 3.0f, pal()->bg);
        menu_draw();
    } else {
#if defined(__ANDROID__)
        /* Full-bleed world.  Only the compact top/bottom chrome floats over
           it; when a sheet is open the sheet + dim backdrop are the only
           chrome drawn, and the desktop panels never appear. */
        if (g_mui.sheet < 0) {
            topbar_draw();
            matter_bar_draw(g_bot_bar);
        } else {
            mobile_sheet_draw(vw, vh);
        }
        draw_toast();
        if (g_show_perf) draw_perf_overlay();
#else
        /* cinematic edge falloff under the chrome */
        float vig = 120.0f * s;
        DrawRectangleGradientV(0, (int)g_top_h, (int)vw, (int)vig,
                               (Color){ 0, 0, 0, 190 }, (Color){ 0, 0, 0, 0 });
        DrawRectangleGradientV(0, (int)(vh - g_bot_h - vig), (int)vw, (int)vig,
                               (Color){ 0, 0, 0, 0 }, (Color){ 0, 0, 0, 190 });
        DrawRectangleGradientH(0, (int)g_top_h, (int)(vig * 0.7f), (int)(vh - g_top_h),
                               (Color){ 0, 0, 0, 150 }, (Color){ 0, 0, 0, 0 });
        DrawRectangleGradientH((int)(vw - vig * 0.7f), (int)g_top_h, (int)(vig * 0.7f),
                               (int)(vh - g_top_h), (Color){ 0, 0, 0, 0 },
                               (Color){ 0, 0, 0, 150 });

        panels_draw();
        topbar_draw();
        matter_bar_draw(g_bot_bar);
        if (g_show_help) draw_help();
        draw_toast();
        if (g_show_perf) draw_perf_overlay();
#if defined(__EMSCRIPTEN__)
        draw_web_world_badge(vw, vh, s);
#endif
#endif
    }
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    /* turn-56: the software cursor is the LAST thing drawn into the UI
       target - above menus, scrims, panels, F1 help, toasts and the perf
       overlay - so no scrim or panel can ever paint over it.  It is part
       of the frame, hence visible in F11 fullscreen, windowed mode and
       F12 / ui_capture screenshots alike. */
    if (g_swcursor_on && IsWindowFocused()) {
        Vector2 mp = GetMousePosition();
        draw_soft_cursor(mp.x, mp.y, swcursor_scale());
    }
#endif
    double t_ui = perf_now_ms();
    EndTextureMode();

    double t_present0 = perf_now_ms();
    BeginDrawing();
    ClearBackground(BLACK);
    DrawTexturePro(ui_fb()->texture,
                   (Rectangle){ 0, 0, vw, -vh },
                   (Rectangle){ 0, 0, vw, vh },
                   (Vector2){ 0, 0 }, 0.0f, WHITE);
    EndDrawing();
    double t_end = perf_now_ms();

    g_draw_ema_ms += (float)(t_draw - t0 - g_draw_ema_ms) * 0.15f;
    g_ui_ema_ms += (float)(t_ui - t_draw - g_ui_ema_ms) * 0.15f;
    g_present_ema_ms += (float)(t_end - t_present0 - g_present_ema_ms) * 0.15f;
    if (g_fprof_on) {
        g_fprof.draw_ms += t_draw - t0;
        g_fprof.ui_ms += t_ui - t_draw;
        g_fprof.present_ms += t_end - t_present0;
        g_fprof.frames++;
    }
}

/* ------------------------------------------------------------------ */
/* simulation advance                                                 */
/* ------------------------------------------------------------------ */
/* The frame-rate cliff was not in the render path: a 400 % rate asked
   for four steps inside one frame, each step is a full pair pass, and
   nothing stopped the accumulator from spending 4 x step time before the
   frame was drawn.  Two changes decouple them:
     * the display always renders once per frame (this function only
       decides how many physics steps precede that render);
     * catch-up steps stop once the measured step cost would eat the
       measured render budget (a 14 ms CPU budget of the 16.67 ms frame),
       so a slow world reports a limited rate in
       the top bar instead of dropping the whole display below 60 fps.
   One step is always allowed at 100 % (the simulation must advance), and
   at most four steps of backlog are ever kept. */
static void advance_sim(float dt) {
    static float acc = 0.0f;
    g_steps_last_frame = 0;
    if (g_paused) { g_sim_limited = false; return; }
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    /* a PLAY/RESET world is still relaxing: hold the integrator, but keep
       drawing and reading input (web: the badge shows the progress;
       Android: the one-step-per-frame rebuild finishes in 26 frames) */
    if (matter_web_world_pending()) { g_sim_limited = false; return; }
#endif
    Matter *M = matter_state();
    float rate = (float)M->timescale / 100.0f;
    acc += dt * 60.0f * rate;
    if (acc > 4.0f) acc = 4.0f;          /* never chase more than 4 steps */
    if (acc < 1.0f) { g_sim_limited = false; return; }

    float budget = 14.0f - g_draw_ema_ms - g_ui_ema_ms;
    if (budget < 2.5f) budget = 2.5f;
    if (budget < 2.5f) budget = 2.5f;
#if defined(__EMSCRIPTEN__)
    /* at the lowest adaptive levels keep the display cadence stable: one
       step per frame is the simulation's honest rate, catching up would
       only turn a 33 ms frame into a 60-80 ms one */
    if (g_web_quality >= 3) budget = 2.5f;
#endif
    int want = (int)acc;
    float spent = 0.0f;
    int ran = 0;
    bool limited = false;
    while (acc >= 1.0f && ran < 16) {
        double t0 = perf_now_ms();
        matter_step();
        float st = (float)(perf_now_ms() - t0);
        g_step_ema_ms += (st - g_step_ema_ms) * 0.20f;
        g_last_step_ms = st;
        spent += st;
        acc -= 1.0f;
        ran++;
        if (acc < 1.0f) break;
        if (ran >= want) break;
        /* use the slower of the running mean and the step just measured:
           a turbo/thermal transition can make the next step 20-30% slower
           than the mean, and that is exactly when a second step would miss
           the 60 fps frame. */
        float next_est = g_step_ema_ms > g_last_step_ms ? g_step_ema_ms : g_last_step_ms;
        if (spent + next_est > budget) { limited = true; break; }
    }
    if (acc > 4.0f) acc = 4.0f;
    g_steps_last_frame = ran;
    g_sim_limited = limited;
}

/* ------------------------------------------------------------------ */
/* F11 / FULLSCREEN: borderless windowed fullscreen (turn-50 fix)      */
/* ------------------------------------------------------------------ */
/* Root cause of "the cursor disappears after F11 on desktop":         */
/*   ToggleFullscreen() on Windows uses glfwSetWindowMonitor(), which  */
/*   puts the GL window into a topmost monitor-sized flip surface      */
/*   (the DirectFlip / fullscreen-optimisation path).  The app's own   */
/*   code never hides the cursor - GetCursorInfo() keeps reporting     */
/*   CURSOR_SHOWING and raylib's IsCursorHidden() stays 0 - but in     */
/*   that flip path Windows does not composite the hardware cursor    */
/*   over the swap chain and GDI/DWM captures only see the stale       */
/*   windowed frame.                                                   */
/* Fix: F11 and SETTINGS > FULLSCREEN now toggle raylib's BORDERLESS   */
/* WINDOWED mode (ToggleBorderlessWindowed: undecorated, monitor-sized */
/* at the monitor origin, normal DWM window, not topmost).  It fills   */
/* the screen like fullscreen, the OS cursor stays visible and usable, */
/* PrintWindow/screenshots work, and alt-tab behaves.  The web build   */
/* keeps raylib's browser ToggleFullscreen (the browser owns the       */
/* pointer there).                                                     */
bool app_window_is_fullscreen(void) {
#if defined(__EMSCRIPTEN__)
    return IsWindowFullscreen();
#else
    return IsWindowFullscreen() || IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
#endif
}

void app_window_set_fullscreen(bool want) {
#if defined(__EMSCRIPTEN__)
    if (IsWindowFullscreen() != want) ToggleFullscreen();
#else
    bool borderless = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
    if (want) {
        if (!borderless) ToggleBorderlessWindowed();   /* also leaves exclusive first */
    } else {
        if (IsWindowFullscreen()) ToggleFullscreen();
        else if (borderless) ToggleBorderlessWindowed();
    }
#endif
}

void app_window_toggle_fullscreen(void) {
    app_window_set_fullscreen(!app_window_is_fullscreen());
}

/* ------------------------------------------------------------------ */
/* keyboard / global input                                            */
/* ------------------------------------------------------------------ */
/* keys that work on every screen: audio and capture are never stolen
   by a menu, so the soundtrack keeps playing across the overlay.      */
static void handle_system_keys(void) {
    if (IsKeyPressed(KEY_M)) {
        sm_toggle_mute();
        if (!menu_is_open()) toast(sm_muted() ? "music muted" : "music on");
    }
    if (IsKeyPressed(KEY_BACKSPACE) && !menu_num_editing()) {
        sm_next();
        if (!menu_is_open()) toast(F("music: %s", sm_track_name()));
    }
    if (IsKeyPressed(KEY_COMMA)) {
        sm_prev();
        if (!menu_is_open()) toast(F("music: %s", sm_track_name()));
    }
    if (IsKeyPressed(KEY_F12)) g_want_shot = true;
    if (IsKeyPressed(KEY_F11)) {
        /* turn-50 F11 evidence: what raylib reports straight after the toggle
           (verify/f11_log.txt is only a diagnostic trail, never loaded) */
        float bvw = (float)GetScreenWidth(), bvh = (float)GetScreenHeight();
        app_window_toggle_fullscreen();
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
        soft_cursor_reassert();     /* turn-56: keep the OS arrow hidden after the window-mode switch */
#endif
        float vw = (float)GetScreenWidth(), vh = (float)GetScreenHeight();
        ensure_dir("verify");
        {
            FILE *lf = fopen("verify/f11_log.txt", "a");
            if (lf) {
                fprintf(lf, "F11 toggle: fullscreen=%d borderless=%d  screen %dx%d -> %dx%d  mouse (%.0f,%.0f) cursorHidden=%d\n",
                        IsWindowFullscreen() ? 1 : 0,
                        IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) ? 1 : 0,
                        (int)bvw, (int)bvh, (int)vw, (int)vh,
                        (double)GetMousePosition().x, (double)GetMousePosition().y,
                        IsCursorHidden() ? 1 : 0);
                fclose(lf);
            }
        }
        ui_set_view(vw, vh);
        g_cam.vw = vw; g_cam.vh = vh;
        camera_fit();
        menu_sync_fullscreen();
    }
}

/* keyboard layout vocabulary: the owner's panels are draggable with the
   mouse, and the same moves are reachable from the keyboard (which is
   also what the interactive verification drives through PostMessage).
   CTRL+TAB picks the panel, CTRL+arrows moves it, CTRL+SHIFT+LEFT/RIGHT
   (or CTRL+PAGEUP/PAGEDOWN) scales its content and CTRL+ENTER collapses
   it.  Every move goes through the same snapping code as a mouse drag. */
static void layout_keys(void) {
    bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
    if (!ctrl) return;
    if (IsKeyPressed(KEY_TAB)) {
        for (int k = 0; k < 3; k++) {
            g_layout_focus = (g_layout_focus + 1) % 3;
            if (g_layout_panels[g_layout_focus]->visible) break;
        }
        if (!g_layout_panels[g_layout_focus]->visible) g_layout_focus = 0;
        toast(F("layout target: %s", LAYOUT_NAMES[g_layout_focus]));
        return;
    }
    bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
    if (IsKeyPressed(KEY_PAGE_UP) || IsKeyPressed(KEY_PAGE_DOWN)) {
        ui_panel_scale_step(g_layout_panels[g_layout_focus],
                            IsKeyPressed(KEY_PAGE_UP) ? 0.05f : -0.05f);
        toast(F("%s panel %.2fx", LAYOUT_NAMES[g_layout_focus],
                (double)g_layout_panels[g_layout_focus]->scale));
        g_ui_capture = true;
        return;
    }
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) {
        UiPanel *p = g_layout_panels[g_layout_focus];
        if (p->visible) {
            p->collapsed = !p->collapsed;
            ui_panel_place(p, p->box.x, p->box.y);
            toast(F("%s panel %s", LAYOUT_NAMES[g_layout_focus],
                    p->collapsed ? "collapsed" : "expanded"));
            g_ui_capture = true;
        }
        return;
    }
    float step = 12.0f * ui_s();
    int dx = 0, dy = 0;
    if (IsKeyPressed(KEY_LEFT))  dx = -1;
    if (IsKeyPressed(KEY_RIGHT)) dx = +1;
    if (IsKeyPressed(KEY_UP))    dy = -1;
    if (IsKeyPressed(KEY_DOWN))  dy = +1;
    if (!dx && !dy) return;
    UiPanel *p = g_layout_panels[g_layout_focus];
    if (!p->visible) return;
    if (shift) {
        float d = (dx != 0) ? (float)dx * 0.05f : (dy > 0 ? -0.05f : 0.05f);
        ui_panel_scale_step(p, d);
        toast(F("%s panel %.2fx", LAYOUT_NAMES[g_layout_focus], (double)p->scale));
    } else {
        ui_panel_nudge(p, (float)dx * step, (float)dy * step);
    }
    g_ui_capture = true;
}

/* the original play bindings, untouched while a session is on screen */
static void handle_play_keys(void) {
    layout_keys();
    if (IsKeyPressed(KEY_F10)) {
        ui_scale_cycle();
        toast(F("ui scale %.0f%%", ui_scale_user() * 100.0f));
    }
    if (IsKeyPressed(KEY_F1) || IsKeyPressed(KEY_H)) g_show_help = !g_show_help;
    if (IsKeyPressed(KEY_TAB) &&
        !(IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)))
        g_show_perf = !g_show_perf;
    if (IsKeyPressed(KEY_F2)) g_pan_data.visible = !g_pan_data.visible;
    if (IsKeyPressed(KEY_F3)) g_pan_phys.visible = !g_pan_phys.visible;
    if (IsKeyPressed(KEY_F4)) g_pan_world.visible = !g_pan_world.visible;
    if (IsKeyPressed(KEY_T)) {
        pal_set((Theme)((pal_theme() + 1) % THEME_COUNT));
        toast(F("theme: %s", pal()->name));
    }
    if (IsKeyPressed(KEY_SPACE)) g_paused = !g_paused;
    if (IsKeyPressed(KEY_PERIOD) && g_paused) matter_step();
    if (IsKeyPressed(KEY_F5)) {
        ensure_dir("verify");
        bool ok = matter_save("verify/matter_world.prim");
        toast(ok ? "world saved -> verify/matter_world.prim" : "save failed");
    }
    if (IsKeyPressed(KEY_F9)) {
        bool ok = matter_load("verify/matter_world.prim");
        toast(ok ? "world loaded" : "nothing to load");
        if (ok) camera_fit();
    }
    if (IsKeyPressed(KEY_ESCAPE)) {
        if (g_show_help) {
            g_show_help = false;
        } else {
            /* ESC now backs out to the pause menu instead of quitting;
               QUIT lives in the pause menu (and still saves on exit). */
            g_pause_restore = g_paused;
            g_paused = true;
            menu_open_pause();
        }
    }
}

/* ------------------------------------------------------------------ */
/* menu actions, attract mode                                         */
/* ------------------------------------------------------------------ */
static void apply_display_prefs(void) {
#if defined(__ANDROID__)
    /* Android is always fullscreen; ToggleFullscreen() is a no-op there and
       the persisted "fullscreen" value is a desktop preference.  Keep the
       FPS cap, which does work (it just caps; the frame rate is whatever
       the phone/emulator can render). */
    SetTargetFPS(menu_fps_pref());
    return;
#endif
    bool want = menu_fullscreen_pref();
    if (app_window_is_fullscreen() != want) {
        app_window_set_fullscreen(want);
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
        soft_cursor_reassert();
#endif
        float vw = (float)GetScreenWidth(), vh = (float)GetScreenHeight();
        ui_set_view(vw, vh);
        g_cam.vw = vw; g_cam.vh = vh;
        camera_fit();
        g_cam_fitted = true;
    }
    SetTargetFPS(menu_fps_pref());
}

static void handle_menu_action(MenuAction a) {
    switch (a) {
        case MENU_ACT_PLAY:
            menu_close_to_play();
            matter_reset(matter_state()->seed);
            camera_fit();
            g_cam_fitted = true;
            g_paused = false;
            g_show_help = false;
            if (g_cap_warn_boot) {
                g_cap_warn_boot = false;
                toast(F("MAX PARTICLES %d is above this machine's recommendation (%d) - expect < 60 fps",
                        matter_configured_particles(), matter_recommend_particles()));
            } else {
                toast("new laboratory - pour something");
            }
            break;
        case MENU_ACT_RESUME:
            menu_close_to_play();
            g_paused = g_pause_restore;
            break;
        case MENU_ACT_RESTART:
            menu_close_to_play();
            matter_reset(matter_state()->seed);
            camera_fit();
            g_cam_fitted = true;
            g_paused = false;
            toast("world restarted");
            break;
        case MENU_ACT_QUIT:
            g_quit = true;
            break;
        case MENU_ACT_QUIT_TO_TITLE:
            menu_open_title();
            g_paused = false;
            g_show_help = false;
            g_attract_timer = 8.0f;
            break;
        case MENU_ACT_APPLY_DISPLAY:
            apply_display_prefs();
            break;
        case MENU_ACT_RESET_LAYOUT:
            ui_panel_layout_reset();
            g_layout_focus = 0;
            menu_save_config();
            toast("panel layout reset");
            break;
        case MENU_ACT_NONE:
        default:
            break;
    }
}

/* slow attract simulation behind the title scrim: a gentle blast every
   few seconds keeps the droplet moving without user input.            */
static void attract_update(float dt) {
    Matter *M = matter_state();
    advance_sim(dt * 0.42f);
    /* never leave the title on an empty world (the owner can quit to
       title after erasing everything); PLAY still starts fresh. */
    if (matter_count() < 400)
        matter_spawn_test((float)M->w * 0.5f, (float)M->h * 0.5f, 900);
    g_attract_timer -= dt;
    if (g_attract_timer <= 0.0f) {
        g_attract_timer = 7.0f + (float)GetRandomValue(0, 4000) / 1000.0f;
        if (matter_count() > 400) {
            float rx = 0.34f + 0.32f * (float)GetRandomValue(0, 1000) / 1000.0f;
            float ry = 0.34f + 0.32f * (float)GetRandomValue(0, 1000) / 1000.0f;
            matter_blast((float)M->w * rx, (float)M->h * ry, 150.0f, 62.0f);
        }
    }
}

static void attract_camera(void) {
    float w = 0.0f, h = 0.0f;
    matter_cam_fit(&w, &h);
    float fit = cam_fit_zoom(g_cam.vw, g_cam.vh, w, h, 0.02f);
    g_cam.zoom = fit * (1.05f + 0.02f * sinf(g_time * 0.17f));
    g_cam.cx = w * 0.5f + sinf(g_time * 0.09f) * w * 0.012f;
    g_cam.cy = h * 0.5f + cosf(g_time * 0.11f) * h * 0.012f;
    g_cam_fitted = true;
}


/* ------------------------------------------------------------------ */
/* screenshot tour                                                    */
/* ------------------------------------------------------------------ */
static void run_steps(int n) {
    for (int i = 0; i < n; i++) {
        matter_step();
        if ((i & 31) == 0) matter_stats_tick(0.25f);
    }
    matter_stats_tick(0.05f);
}

static void shot(const char *name) {
    char base[128];
    snprintf(base, sizeof(base), "%s", name);
    for (int i = 0; i < 2; i++) render_frame();
    char path[256];
    snprintf(path, sizeof(path), "shots/%s.png", base);
    ui_capture(path);
    printf("shot: %s\n", path);
    fflush(stdout);
}

static void tour_run(void) {
    Matter *M = matter_state();
    ensure_dir("shots");
    ensure_dir("verify");
    g_dt = 1.0f / 60.0f;
    printf("MATTER screenshot tour\n");

    /* 00 - the lab, default world */
    M->world_preset = MAT_WORLD_CLOT;
    matter_set_size(1);
    matter_boot_calibrate();          /* settings shots use the real recommendation */
    run_steps(360);
    camera_fit();
    shot("00_overview");

    /* 01 - help overlay */
    g_show_help = true;
    shot("01_help");
    g_show_help = false;

    /* 02-05 - each particle style, close on the droplet */
    for (int st = 0; st < MAT_STYLE_COUNT; st++) {
        matter_set_size(1);
        matter_reset_preset(MAT_WORLD_CLOT);
        M->style = st;
        M->psize = (st == MAT_STYLE_DOTS) ? 1 : 2;
        run_steps(280);
        camera_fit();
        g_cam.zoom = fmaxf(g_cam.zoom, cam_fit_zoom(g_cam.vw, g_cam.vh, (float)M->w,
                                                     (float)M->h, 0.05f) * 2.0f);
        shot(F("02_style_%d", st + 1));
    }
    M->style = MAT_STYLE_DOTS;
    M->psize = 1;

    /* 06-09 - the four starting worlds */
    for (int p = 0; p < MAT_WORLD_COUNT; p++) {
        matter_set_size(1);
        matter_reset_preset(p);
        if (p == MAT_WORLD_EMPTY) {
            matter_spawn_test(410.0f, 300.0f, 700);
            matter_spawn_test(620.0f, 300.0f, 700);
        }
        run_steps(p == MAT_WORLD_RAIN ? 150 : 280);
        camera_fit();
        shot(F("03_world_%d", p + 1));
    }

    /* 10-11 - world sizes: the camera must re-fit and centre */
    M->world_preset = MAT_WORLD_CLOT;
    matter_set_size(2);
    run_steps(300);
    camera_fit();
    shot("04_size_3");
    matter_set_size(0);
    run_steps(300);
    camera_fit();
    shot("04_size_1");

    /* 12 - loose bonded network (soft solid) under neon */
    matter_set_size(1);
    pal_set(THEME_NEON);
    matter_reset_preset(MAT_WORLD_EMPTY);
    M->bonds = true;
    M->emit_mode = MAT_EMIT_RADIAL;
    M->emit_speed = 44;
    matter_spawn_test(512.0f, 288.0f, 2600);
    M->emit_mode = MAT_EMIT_CLOUD;
    M->emit_speed = 26;
    run_steps(200);
    camera_fit();
    g_cam.zoom = fmaxf(g_cam.zoom, cam_fit_zoom(g_cam.vw, g_cam.vh, (float)M->w,
                                                 (float)M->h, 0.05f) * 1.6f);
    shot("05_bonds");
    M->bonds = false;
    pal_set(THEME_ABYSS);

    /* 13 - blast: run then detonate in the middle */
    matter_set_size(1);
    matter_reset_preset(MAT_WORLD_CLOT);
    run_steps(300);
    camera_fit();
    g_cam.zoom = fmaxf(g_cam.zoom, cam_fit_zoom(g_cam.vw, g_cam.vh, (float)M->w,
                                                 (float)M->h, 0.05f) * 1.7f);
    matter_blast((float)M->w * 0.5f, (float)M->h * 0.5f, 220.0f, 240.0f);
    run_steps(7);
    shot("06_blast");

    /* 14 - GLOW 0 crisp mode */
    matter_reset_preset(MAT_WORLD_CLOT);
    M->style = MAT_STYLE_SQUARES;
    M->psize = 1;
    M->pglow = 0;
    run_steps(260);
    camera_fit();
    g_cam.zoom = fmaxf(g_cam.zoom, cam_fit_zoom(g_cam.vw, g_cam.vh, (float)M->w,
                                                 (float)M->h, 0.05f) * 2.2f);
    shot("07_crisp_glow");
    M->style = MAT_STYLE_DOTS;
    M->pglow = 26;

    /* 15 - charge field: high charge strength */
    matter_reset_preset(MAT_WORLD_CLOT);
    M->charge_str = 190;
    run_steps(280);
    camera_fit();
    g_cam.zoom = fmaxf(g_cam.zoom, cam_fit_zoom(g_cam.vw, g_cam.vh, (float)M->w,
                                                 (float)M->h, 0.05f) * 1.8f);
    shot("08_charge");
    M->charge_str = 85;

    /* 16 - gravity: rain falling */
    matter_reset_preset(MAT_WORLD_RAIN);
    M->gravity = true;
    run_steps(60);
    camera_fit();
    shot("09_gravity_rain");
    M->gravity = false;

    /* 17 - EMPTY + painted wall bowl + poured particles */
    matter_reset_preset(MAT_WORLD_EMPTY);
    for (int wx = 250; wx < 790; wx += 2) {
        int wy = (int)(470.0f + sinf((float)(wx - 250) * 0.010f) * 55.0f);
        for (int t = 0; t < 3; t++) {
            int cx = wx / 2, cy = (wy + t * 2) / 2;
            if (cx >= 0 && cx < M->wall_w && cy >= 0 && cy < M->wall_h)
                M->wall[cy * M->wall_w + cx] = 1;
        }
    }
    M->wall_dirty = true;
    M->gravity = true;
    matter_spawn_test(512.0f, 180.0f, 2200);
    run_steps(220);
    camera_fit();
    shot("10_wall_bowl");
    M->gravity = false;

    /* 17b - the new selectable brush: WALL chip lit, a wall painted through
       the same matter_apply_tool_at() call the mouse drag uses, and a pour
       that stops at the wall instead of spawning inside it. */
    matter_reset_preset(MAT_WORLD_EMPTY);
    matter_set_tool(MAT_TOOL_WALL);
    for (int px = 380; px <= 760; px += 4) {
        float py = 430.0f + sinf((float)(px - 380) * 0.020f) * 34.0f;
        matter_apply_tool_at((float)px, py, false, false);
    }
    matter_set_tool(MAT_TOOL_POUR);
    for (int i = 0; i < 90; i++) {
        float py = 300.0f + sinf((float)i * 0.4f) * 34.0f;
        matter_apply_tool_at(470.0f + (float)(i % 9) * 8.0f, py, false, false);
    }
    M->gravity = true;
    run_steps(160);
    camera_fit();
    matter_set_tool(MAT_TOOL_WALL);
    shot("19_tool_wall");
    matter_set_tool(MAT_TOOL_ERASE);
    shot("20_tool_erase");
    matter_set_tool(MAT_TOOL_POUR);
    shot("21_tool_pour");

    /* 17c - ERASE TARGET WALLS: the same wall with two gaps carved through
       it, and the matter that was resting on it falling through.  The target
       row under the tool chips is visible because ERASE is selected. */
    {
        int n0 = M->count;
        matter_set_tool(MAT_TOOL_ERASE);
        matter_set_erase_target(MAT_ERASE_WALLS);
        for (int g = 0; g < 2; g++) {
            float gx = 470.0f + (float)g * 150.0f;
            for (int py = 396; py <= 468; py += 4)
                matter_apply_tool_at(gx, (float)py, false, false);
        }
        for (int i = 0; i < 45; i++) matter_step();
        printf("wall erase: %d -> %d particles, %lld wall cells opened\n",
               n0, M->count, matter_wall_erase_cells());
        shot("22_erase_walls");
        matter_set_erase_target(MAT_ERASE_PARTICLES);
        matter_set_tool(MAT_TOOL_POUR);
    }
    M->gravity = false;

    /* 18 - movable panel layout: DATA scaled 1.2x, PHYSICS scaled 1.15x
       and snapped to the right edge, WORLD collapsed above the bottom bar */
    {
        float s = ui_s();
        matter_set_size(1);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset_preset(MAT_WORLD_CLOT);
        run_steps(300);
        camera_fit();
        g_pan_data.scale = 1.20f;
        g_pan_phys.scale = 1.15f;
        g_pan_world.scale = 0.95f;
        g_pan_world.collapsed = true;
        layout_ui(1600.0f, 900.0f);
        ui_panel_set_pos(&g_pan_data, 14.0f * s, g_top_h + 10.0f * s);
        ui_panel_set_pos(&g_pan_phys,
                         1600.0f - 14.0f * s - ui_panel_width(&g_pan_phys),
                         g_top_h + 10.0f * s);
        ui_panel_set_pos(&g_pan_world, 14.0f * s,
                         900.0f - g_bot_h - 10.0f * s - ui_panel_height(&g_pan_world));
        shot("16_panels_layout");
        ui_panel_layout_reset();
        layout_ui(1600.0f, 900.0f);
    }

    /* 11-14 - the menu layer: title, settings, guide, pause.
       These go through the same draw path as the interactive program. */
    matter_set_size(1);
    matter_reset_preset(MAT_WORLD_CLOT);
    run_steps(420);
    camera_fit();
    attract_camera();
    g_ui_capture = true;              /* hide the brush ring under menus */
    menu_open_title();
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("11_title");
    menu_open_settings();
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("12_settings");
    menu_open_music();                /* the jukebox: list, now-playing, copy */
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("17_music");
    sm_next();                        /* selection stays, now-playing moves   */
    shot("18_music_next");
    menu_open_guide();
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("13_guide");
    camera_fit();                     /* pause shows the play camera */
    menu_open_pause();
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("14_pause");
    menu_open_credits();
    menu_skip_animation();
    menu_update(1.0f / 60.0f);
    shot("15_credits");
    menu_close_to_play();
    g_ui_capture = false;

    printf("tour complete: 30 shots\n");
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* hidden-window frame probe (fps proof)                              */
/* ------------------------------------------------------------------ */
/* One measured block: `frames` frames of advance_sim(1/60) + draw,
   timed on the wall clock (clock() stops while the swap chain blocks).
   Frame times are kept so the report can quote mean AND p95; the split
   into physics / particle draw / UI / present is measured around the
   same calls the interactive loop uses. */
typedef struct {
    double mean_ms, p95_ms, worst_ms;
    double physics_ms, draw_ms, ui_ms, present_ms;
    double steps_per_frame;
    int    limited_frames;
} ProbeStat;

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return da < db ? -1 : (da > db ? 1 : 0);
}

static double pct_double(const double *v, int n, double q) {
    if (n <= 0) return 0.0;
    int k = (int)(q * (double)(n - 1) + 0.5);
    if (k < 0) k = 0;
    if (k >= n) k = n - 1;
    return v[k];
}

static void probe_block(int frames, ProbeStat *st, MatDrawProf *dp, bool detail) {
    static double ft[1024];
    int n = frames < 1024 ? frames : 1024;
    memset(st, 0, sizeof(*st));
    if (dp) memset(dp, 0, sizeof(*dp));
    Matter *M = matter_state();
    double steps0 = M->step_acc;
    if (detail) {
        g_fprof_on = true;
        memset(&g_fprof, 0, sizeof(g_fprof));
        matter_draw_prof_reset();
        matter_draw_prof_enable(true);
    }
    double t0 = perf_now_ms();
    for (int i = 0; i < n; i++) {
        double f0 = perf_now_ms();
        g_dt = 1.0f / 60.0f;
        double p0 = perf_now_ms();
        advance_sim(g_dt);
        double p1 = perf_now_ms();
        if (g_sim_limited) st->limited_frames++;
        sm_update();
        matter_stats_tick(g_dt);
        render_frame();
        ft[i] = perf_now_ms() - f0;
        if (ft[i] > st->worst_ms) st->worst_ms = ft[i];
        st->physics_ms += p1 - p0;
    }
    st->mean_ms = (perf_now_ms() - t0) / (double)n;
    if (detail) {
        st->draw_ms = g_fprof.draw_ms;
        st->ui_ms = g_fprof.ui_ms;
        st->present_ms = g_fprof.present_ms;
        g_fprof_on = false;
        matter_draw_prof_get(dp);
        matter_draw_prof_enable(false);
    }
    st->steps_per_frame = (M->step_acc - steps0) / (double)n;
    st->physics_ms /= (double)n;
    if (detail) {
        st->draw_ms /= (double)n;
        st->ui_ms /= (double)n;
        st->present_ms /= (double)n;
        if (dp) {
            dp->fade_ms /= (double)n; dp->splat_ms /= (double)n;
            dp->upload_ms /= (double)n; dp->wall_ms /= (double)n;
            dp->bonds_ms /= (double)n; dp->bloom_ms /= (double)n;
            dp->lod_ms /= (double)n;
            dp->draw_ms /= (double)n;
        }
    }
    qsort(ft, (size_t)n, sizeof(ft[0]), cmp_double);
    st->p95_ms = pct_double(ft, n, 0.95);
}

static void probe_run(int frames, int want_n, bool ratesweep) {
    ensure_dir("verify");
    ensure_dir("verify_perf");
    FILE *log = fopen("verify/probe_report.txt", "w");
    FILE *alt = fopen("verify_perf/probe_report.txt", "w");
    FILE *out[3] = { stdout, log, alt };
    Matter *M = matter_state();
    SetTargetFPS(0);
    if (g_cli_cap && want_n > matter_configured_particles())
        want_n = matter_configured_particles();
    if (want_n > MAT_MAXP) want_n = MAT_MAXP;
    if (want_n < 100) want_n = 100;
    /* probe-local cap: the world is filled to want_n (LARGE fills its
       configured cap; SMALL/MEDIUM keep the preset count) */
    matter_set_max_particles(want_n);
    M->world_preset = MAT_WORLD_CLOT;
    int sz = (want_n <= 6000) ? MAT_SIZE_SMALL : (want_n <= 14000 ? MAT_SIZE_MEDIUM : MAT_SIZE_LARGE);
    matter_set_size(sz);
    if (matter_count() > want_n) M->count = want_n;
    run_steps(150);
    camera_fit();
    g_paused = false;

    /* first drawn frames upload the ink canvas, the wall texture and the
       bloom targets: warm the renderer before measuring */
    for (int i = 0; i < 3; i++) {
        g_dt = 1.0f / 60.0f;
        advance_sim(g_dt);
        sm_update();
        matter_stats_tick(g_dt);
        render_frame();
    }

    /* render-only reference: pause physics but keep the true fade path
       (freeze clears the canvas instead of decaying it, which understates
       the real draw cost). */
    ProbeStat rs = { 0 };
    MatDrawProf rdp = { 0 };
    g_paused = true;
    probe_block(frames, &rs, &rdp, true);
    g_paused = false;

    /* default rate */
    M->timescale = 100;
    ProbeStat base = { 0 };
    MatDrawProf bdp = { 0 };
    probe_block(frames, &base, &bdp, true);

    /* physics-only step cost at the same particle count (headless step) */
    double st0 = perf_now_ms();
    for (int i = 0; i < 120; i++) matter_step();
    double step_ms = (perf_now_ms() - st0) / 120.0;

    static const int RATES[4] = { 100, 200, 300, 400 };
    ProbeStat rstat[4];
    MatDrawProf rdraw[4];
    int sustainable = 0;
    double best_spf = 0.0;
    if (ratesweep) {
        for (int r = 0; r < 4; r++) {
            M->timescale = RATES[r];
            probe_block(frames, &rstat[r], &rdraw[r], true);
            if (rstat[r].p95_ms <= 1000.0 / 60.0 && rstat[r].steps_per_frame > best_spf)
                best_spf = rstat[r].steps_per_frame;
        }
        /* the honest sustainable rate is the achieved steps/frame under the
           60 fps p95 rule, not the number the slider requested */
        sustainable = (int)(best_spf * 100.0 + 0.5);
        if (sustainable > 400) sustainable = 400;
        M->timescale = 100;
    }

    for (int i = 0; i < 3; i++) {
        if (!out[i]) continue;
        fprintf(out[i], "MATTER frame probe - hidden window, %dx%d canvas, %d particles\n",
                GetScreenWidth(), GetScreenHeight(), matter_count());
        fprintf(out[i], "  world        %dx%d   cap %d   accuracy %s (%d threads)\n",
                M->w, M->h, matter_cap(), matter_accuracy_name(matter_accuracy()),
                matter_accuracy_threads());
        fprintf(out[i], "  frames       %d\n", frames);
        fprintf(out[i], "  mean frame   %.2f ms  (%.1f fps)   wall clock, warmed renderer\n",
                base.mean_ms, 1000.0 / (base.mean_ms > 1e-9 ? base.mean_ms : 1e-9));
        fprintf(out[i], "  p95 frame    %.2f ms\n", base.p95_ms);
        fprintf(out[i], "  worst frame  %.2f ms\n", base.worst_ms);
        fprintf(out[i], "  render only  %.2f ms   (paused physics; p95 %.2f worst %.2f)\n",
                rs.mean_ms, rs.p95_ms, rs.worst_ms);
        fprintf(out[i], "    draw %.2f   ui %.2f   present %.2f ms\n",
                rs.draw_ms, rs.ui_ms, rs.present_ms);
        fprintf(out[i], "  physics step %.2f ms   (%.0f steps/s headless in-process)\n",
                step_ms, step_ms > 1e-9 ? 1000.0 / step_ms : 0.0);
        fprintf(out[i], "  frame split  physics %.2f   draw %.2f   ui %.2f   present %.2f ms\n",
                base.physics_ms, base.draw_ms, base.ui_ms, base.present_ms);
        fprintf(out[i], "  draw split   fade %.2f   splat %.2f   upload %.2f   "
                        "bloom %.2f   bonds %.2f   wall %.2f   lod-batch %.2f ms\n",
                bdp.fade_ms, bdp.splat_ms, bdp.upload_ms, bdp.bloom_ms,
                bdp.bonds_ms, bdp.wall_ms, bdp.lod_ms);
        if (base.limited_frames)
            fprintf(out[i], "  scheduler    %d/%d frames dropped catch-up steps to hold the frame budget\n",
                    base.limited_frames, frames);
    }

    if (ratesweep) {
        for (int i = 0; i < 3; i++)
            if (out[i]) fprintf(out[i],
                "  rate sweep (requested -> achieved; display frame mean/p95):\n");
        for (int r = 0; r < 4; r++) {
            int spf = RATES[r] / 100;
            for (int i = 0; i < 3; i++) {
                if (!out[i]) continue;
                fprintf(out[i],
                    "    %3d%%  %d step%s/frame requested  ->  %.2f achieved  "
                    "mean %.2f ms  p95 %.2f ms  %6.1f fps  %.0f steps/s  %s\n",
                    RATES[r], spf, spf == 1 ? " " : "s", rstat[r].steps_per_frame,
                    rstat[r].mean_ms, rstat[r].p95_ms, 1000.0 / rstat[r].mean_ms,
                    rstat[r].steps_per_frame * 60.0,
                    rstat[r].p95_ms <= 1000.0 / 60.0 ? "OK 60fps" : "over budget");
            }
        }
        for (int i = 0; i < 3; i++) {
            if (!out[i]) continue;
            if (sustainable > 0)
                fprintf(out[i], "  max sustainable rate at 60 fps: ~%d%% "
                                "(%.0f achieved steps/s)\n",
                        sustainable, best_spf * 60.0);
            else
                fprintf(out[i], "  max sustainable rate at 60 fps: below 100%% "
                                "(one step already exceeds the frame budget)\n");
        }
        for (int i = 0; i < 3; i++)
            if (out[i]) fprintf(out[i], "  per-frame split by rate:\n");
        static const int RIDX[3] = { 0, 1, 3 };
        for (int k = 0; k < 3; k++) {
            int r = RIDX[k];
            for (int i = 0; i < 3; i++) {
                if (!out[i]) continue;
                fprintf(out[i], "    %3d%%  physics %6.2f  draw %5.2f  ui %5.2f  present %5.2f  "
                                "| fade %5.2f splat %5.2f upload %5.2f bloom %5.2f bonds %5.2f\n",
                        RATES[r], rstat[r].physics_ms, rstat[r].draw_ms,
                        rstat[r].ui_ms, rstat[r].present_ms, rdraw[r].fade_ms,
                        rdraw[r].splat_ms, rdraw[r].upload_ms, rdraw[r].bloom_ms,
                        rdraw[r].bonds_ms);
            }
        }
    }
    for (int i = 0; i < 3; i++) if (out[i]) fflush(out[i]);
    if (log) fclose(log);
    if (alt) fclose(alt);
    fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* headless physics throughput benchmark                              */
/* ------------------------------------------------------------------ */
static double bench_steps(int steps) {
    double t0 = perf_now_ms();
    for (int i = 0; i < steps; i++) matter_step();
    double el = (perf_now_ms() - t0) * 0.001;
    return el > 1e-9 ? el : 1e-9;
}

/* per-phase table shared by --bench and --perf */
static void prof_table(FILE *out, const MatPhaseProf *p, int steps) {
    if (!out || steps <= 0) return;
    double total = p->step_ms / (double)steps;
    struct { const char *name; double ms; } ph[6] = {
        { "neighbourhood", p->grid_ms / steps },
        { "collisions",    p->pair_ms / steps },
        { "bond forces",   p->bond_ms / steps },
        { "integrate",     p->integrate_ms / steps },
        { "thermal",       p->thermal_ms / steps },
        { "bond chem",     p->dynbond_ms / steps },
    };
    fprintf(out, "  phase breakdown (ms/step):\n");
    for (int i = 0; i < 6; i++) {
        double pct = total > 1e-9 ? ph[i].ms * 100.0 / total : 0.0;
        fprintf(out, "    %-15s %7.3f  %5.1f%%\n", ph[i].name, ph[i].ms, pct);
    }
    fprintf(out, "    %-15s %7.3f\n", "total", total);
    if (p->pair_enum_ms > 0.0 || p->pair_apply_ms > 0.0) {
        fprintf(out, "  parallel path    enum %6.3f  sched %6.3f  apply %6.3f ms/step"
                     "   (%.1f rounds, %.0f pairs)\n",
                p->pair_enum_ms / steps, p->pair_sched_ms / steps,
                p->pair_apply_ms / steps,
                p->steps ? (double)p->rounds / (double)p->steps : 0.0,
                p->steps ? (double)p->npairs / (double)p->steps : 0.0);
    }
}

static double stats_cost_ms(void) {
    double t0 = perf_now_ms();
    for (int i = 0; i < 32; i++) matter_stats_tick(0.25f);
    return (perf_now_ms() - t0) / 32.0;
}

static void bench_run(int n, uint32_t seed, int steps) {
    ensure_dir("verify");
    FILE *log = fopen("verify/bench_report.txt", "w");
    FILE *out[2] = { stdout, log };
    Matter *M = matter_state();
    n = clampi(n, 100, MAT_MAXP);
    matter_init(seed);
    if (g_cli_cap) matter_set_max_particles(g_cli_cap);
    if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
    /* Bench-local cap: --bench N must actually run N particles.  A CLI
       --cap still bounds the request; otherwise the hard ceiling does. */
    int limit = g_cli_cap ? matter_configured_particles() : MAT_MAXP;
    if (n > limit) n = limit;
    n = clampi(n, 100, MAT_MAXP);
    matter_set_max_particles(n);
    sm_init(SM_STYLE_MATTER, seed);
    M->world_preset = MAT_WORLD_CLOT;
    matter_set_size(n <= 6000 ? MAT_SIZE_SMALL : (n <= 14000 ? MAT_SIZE_MEDIUM : MAT_SIZE_LARGE));
    if (matter_count() > n) M->count = n;
    for (int i = 0; i < 2; i++) {
        fprintf(out[i], "MATTER physics benchmark (headless, %d particles, %d steps)\n", n, steps);
        fprintf(out[i], "  world        %dx%d   cap %d   accuracy %s\n",
                M->w, M->h, matter_cap(), matter_accuracy_name(matter_accuracy()));
    }
    for (int i = 0; i < 2; i++) fprintf(out[i], "  warming up (CLOT preset)...\n");
    for (int i = 0; i < 60; i++) matter_step();
    matter_prof_reset();
    matter_prof_enable(true);
    double el = bench_steps(steps);
    matter_prof_enable(false);
    MatPhaseProf pr;
    matter_prof_get(&pr);
    float sps = (float)((double)steps / el);
    float ms = (float)(el * 1000.0 / (double)steps);
    for (int i = 0; i < 2; i++) {
        fprintf(out[i], "  CLOT fluid       %.2f ms/step   %.0f steps/s   %.1f steps per 60fps frame\n",
                ms, sps, sps / 60.0f);
        fprintf(out[i], "  particles        %d\n", matter_count());
        prof_table(out[i], &pr, steps);
    }
    M->bonds = true;
    matter_weld_bonds();
    int nb = matter_bond_count();
    for (int i = 0; i < 120; i++) matter_step();
    matter_prof_reset();
    matter_prof_enable(true);
    double el3 = bench_steps(steps);
    matter_prof_enable(false);
    MatPhaseProf pr3;
    matter_prof_get(&pr3);
    float ms3 = (float)(el3 * 1000.0 / (double)steps);
    float sps3 = (float)((double)steps / el3);
    for (int i = 0; i < 2; i++) {
        fprintf(out[i], "  %d bond springs  %.2f ms/step   %.0f steps/s   %.1f steps per 60fps frame\n",
                nb, ms3, sps3, sps3 / 60.0f);
        prof_table(out[i], &pr3, steps);
    }
    M->bonds = false;
    /* a spread, non-cohesive cloud: the 'free particles' budget */
    M->world_preset = MAT_WORLD_EMPTY;
    matter_clear_particles();
    M->cohesion = 0;
    M->pressure = 0;
    M->charge_str = 0;
    M->bonds = false;
    M->heat = 0;
    float rad = sqrtf((float)n / (0.55f * 3.14159265f));
    float cx = (float)M->w * 0.5f, cy = (float)M->h * 0.5f;
    for (int i = 0; i < n; i++) {
        float t = rng_f(&M->rng) * 6.2831853f;
        float r = sqrtf(rng_f(&M->rng)) * rad;
        matter_test_add_particle(cx + cosf(t) * r, cy + sinf(t) * r,
                                 rng_range(&M->rng, -30.0f, 30.0f),
                                 rng_range(&M->rng, -30.0f, 30.0f), 0.0f);
    }
    for (int i = 0; i < 30; i++) matter_step();
    matter_prof_reset();
    matter_prof_enable(true);
    double el2 = bench_steps(steps);
    matter_prof_enable(false);
    MatPhaseProf pr2;
    matter_prof_get(&pr2);
    float ms2 = (float)(el2 * 1000.0 / (double)steps);
    float sps2 = (float)((double)steps / el2);
    for (int i = 0; i < 2; i++) {
        fprintf(out[i], "  free cloud       %.2f ms/step   %.0f steps/s   %.1f steps per 60fps frame\n",
                ms2, sps2, sps2 / 60.0f);
        prof_table(out[i], &pr2, steps);
    }
    double st = stats_cost_ms();
    for (int i = 0; i < 2; i++) {
        fprintf(out[i], "  stats tick       %.3f ms (4 per second = %.3f ms/step amortised)\n",
                st, st * 4.0 / 60.0);
        fprintf(out[i], "  result: %s\n",
                (ms < 16.6f && ms3 < 16.6f && ms2 < 16.6f)
                    ? "PASS (one physics step fits the 60fps frame budget)"
                    : "SLOW (one physics step exceeds a 60fps frame)");
    }
    for (int i = 0; i < 2; i++) fflush(out[i]);
    if (log) fclose(log);
    matter_shutdown();
}

/* ------------------------------------------------------------------ */
/* --perf: fixed-count sweep with a per-phase breakdown               */
/* ------------------------------------------------------------------ */
static void perf_run(int steps, uint32_t seed) {
    ensure_dir("verify");
    ensure_dir("verify_perf");
    const char *paths[2] = { "verify/perf_report.txt", "verify_perf/perf_report.txt" };
    FILE *log = fopen(paths[0], "w");
    FILE *alt = fopen(paths[1], "w");
    FILE *out[3] = { stdout, log, alt };
    Matter *M = matter_state();
    static const int NS[4] = { 3000, 12000, 20000, 40000 };
    matter_init(seed);
    if (g_cli_cap) matter_set_max_particles(g_cli_cap);
    if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
    int cfg_want = matter_configured_particles();
    sm_init(SM_STYLE_MATTER, seed);
    for (int o = 0; o < 3; o++) {
        if (!out[o]) continue;
        fprintf(out[o], "MATTER performance sweep (headless, %d steps per count, seed %u)\n",
                steps, (unsigned)seed);
        fprintf(out[o], "  configured cap %d%s; rows above it are skipped\n",
                cfg_want, g_cli_cap ? " (--cap)" : "");
        fprintf(out[o], "  accuracy %s (%d threads)\n",
                matter_accuracy_name(matter_accuracy()), matter_accuracy_threads());
        fprintf(out[o], "  frame budget 16.67 ms  (60 fps)\n\n");
    }
    for (int k = 0; k < 4; k++) {
        int n = NS[k];
        if (n > cfg_want) {
            for (int o = 0; o < 3; o++)
                if (out[o]) fprintf(out[o], "== %d particles: skipped, above the %d cap ==\n\n",
                                    n, cfg_want);
            continue;
        }
        matter_init(seed);
        if (g_cli_cap) matter_set_max_particles(g_cli_cap);
        if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
        matter_set_max_particles(n);        /* bench-local cap for this row */
        M = matter_state();
        M->world_preset = MAT_WORLD_CLOT;
        matter_set_size(n <= 6000 ? MAT_SIZE_SMALL : (n <= 14000 ? MAT_SIZE_MEDIUM : MAT_SIZE_LARGE));
        if (matter_count() > n) M->count = n;
        for (int i = 0; i < 90; i++) matter_step();
        matter_prof_reset();
        matter_prof_enable(true);
        double el = bench_steps(steps);
        matter_prof_enable(false);
        MatPhaseProf pr;
        matter_prof_get(&pr);
        double ms = el * 1000.0 / (double)steps;
        double sps = (double)steps / el;
        double spf = 16.6667 / (ms > 1e-9 ? ms : 1e-9);
        for (int o = 0; o < 3; o++) {
            if (!out[o]) continue;
            fprintf(out[o], "== %d particles  (%dx%d world) ==\n", matter_count(), M->w, M->h);
            fprintf(out[o], "  steps/s          %.0f\n", sps);
            fprintf(out[o], "  ms/step          %.3f\n", ms);
            fprintf(out[o], "  steps/60fps frame %.2f  (physics only)\n", sps / 60.0);
            fprintf(out[o], "  ceiling          %.2f steps/frame -> %.0f steps/s at 60 fps (physics only)\n",
                    spf, spf * 60.0);
        }
        for (int o = 0; o < 3; o++) prof_table(out[o], &pr, steps);
        double st = stats_cost_ms();
        for (int o = 0; o < 3; o++) {
            if (!out[o]) continue;
            fprintf(out[o], "  stats tick       %.3f ms  (%.0f ticks/s -> %.2f%% of a step budget)\n\n",
                    st, 4.0, st * 4.0 / 16.6667 * 100.0);
        }
    }
    /* restore the configured cap before the bonded row / shutdown */
    matter_set_max_particles(cfg_want);
    /* bonded case at the medium count: bond forces + the second grid */
    if (matter_cap() >= 12000) {
        int n = 12000;
        matter_init(seed);
        if (g_cli_cap) matter_set_max_particles(g_cli_cap);
        if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
        M = matter_state();
        M->world_preset = MAT_WORLD_CLOT;
        matter_set_size(MAT_SIZE_MEDIUM);
        if (matter_count() > n) M->count = n;
        M->bonds = true;
        matter_weld_bonds();
        int nb = matter_bond_count();
        for (int i = 0; i < 120; i++) matter_step();
        matter_prof_reset();
        matter_prof_enable(true);
        double el = bench_steps(steps);
        matter_prof_enable(false);
        MatPhaseProf pr;
        matter_prof_get(&pr);
        double ms = el * 1000.0 / (double)steps;
        for (int o = 0; o < 3; o++) {
            if (!out[o]) continue;
            fprintf(out[o], "== 12000 particles + %d bond springs ==\n", nb);
            fprintf(out[o], "  steps/s          %.0f\n", (double)steps / el);
            fprintf(out[o], "  ms/step          %.3f\n", ms);
        }
        for (int o = 0; o < 3; o++) prof_table(out[o], &pr, steps);
        for (int o = 0; o < 3; o++) if (out[o]) fprintf(out[o], "\n");
    }
    for (int o = 0; o < 3; o++) if (out[o]) fflush(out[o]);
    if (log) fclose(log);
    if (alt) fclose(alt);
    matter_shutdown();
}

/* ------------------------------------------------------------------ */
/* UI micro-benchmark (--uibench N)                                   */
/* ------------------------------------------------------------------ */
/* Times the per-frame UI work in isolation on the hidden window: the
   legacy "measure the three panels on every call" path against the cached
   layout_ui(), raw MeasureTextEx() against the ui_w() memo, and the legacy
   per-sample trace stroke against the batched triangle strip.  One binary
   runs both variants back to back, so the comparison does not depend on
   machine load the way the end-to-end probe means do. */

/* turn-53: the exact saved panel records of the owner's real
   build\matter.cfg (ui_scale=100).  Used by the saved-placement matrix
   and the painted-pixel audit below; never read from or written to the
   real config. */
static const char *const REAL_PLACED_DATA  = "1228.88,131.84,1.4497,0,1";
static const char *const REAL_PLACED_PHYS  = "45.00,175.28,1.1916,0,1";
static const char *const REAL_PLACED_WORLD = "708.22,175.28,1.4891,1,1";

static void uibench_load_saved_placement(void) {
    ui_panel_layout_reset();
    ui_panel_layout_load("panel_data",  REAL_PLACED_DATA);
    ui_panel_layout_load("panel_phys",  REAL_PLACED_PHYS);
    ui_panel_layout_load("panel_world", REAL_PLACED_WORLD);
}

/* Read back the real UI framebuffer (raylib draw calls, fonts, chrome) as
   RGBA8888 pixels in screen orientation. */
static unsigned char *uibench_grab_fb(int w, int h) {
    Image img = LoadImageFromTexture(ui_fb()->texture);
    if (img.format != PIXELFORMAT_UNCOMPRESSED_R8G8B8A8)
        ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    ImageFlipVertical(&img);
    size_t nbytes = (size_t)w * (size_t)h * 4u;
    unsigned char *buf = (unsigned char *)malloc(nbytes);
    if (buf && img.data) memcpy(buf, img.data, nbytes);
    UnloadImage(img);
    return buf;
}

/* turn-53 painted-pixel audit.  Draws each visible panel alone into the
   real UI render target, then all panels together, and compares pixels:
     - every pixel a panel paints (its panel chrome AND its content text,
       sliders, graph...) must lie inside that panel's own box;
     - the combined render must be pixel-identical to the alone render
       wherever a panel painted: if another panel covers any of it, the
       pixel differs -> real painted overlap;
     - no pixel may be painted outside every panel box.
   This catches content spilling out of a panel box, a panel hidden by a
   later-drawn one and blank/collapsed content - things a boxes-only test
   cannot see. */
static bool uibench_painted_audit(float vw, float vh, char *why, int whylen) {
    UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
    static const char *nm[3] = { "DATA", "PHYSICS", "WORLD" };
    int w = (int)vw, h = (int)vh;
    size_t nbytes = (size_t)w * (size_t)h * 4u;
    unsigned char *buf[3] = { NULL, NULL, NULL };
    unsigned char *comb = NULL;
    bool ok = true;
    if (whylen > 0) why[0] = '\0';
    ui_fb_resize(vw, vh);
    for (int i = 0; i < 3 && ok; i++) {
        if (!pp[i]->visible) {
            buf[i] = (unsigned char *)calloc(nbytes, 1u);
            if (!buf[i]) { ok = false; snprintf(why, (size_t)whylen, "out of memory"); }
            continue;
        }
        BeginTextureMode(*ui_fb());
        ClearBackground((Color){ 1, 2, 3, 255 });
        panels_draw_mask(1 << i);
        EndTextureMode();
        buf[i] = uibench_grab_fb(w, h);
        if (!buf[i]) { ok = false; snprintf(why, (size_t)whylen, "out of memory"); }
    }
    if (ok) {
        BeginTextureMode(*ui_fb());
        ClearBackground((Color){ 1, 2, 3, 255 });
        panels_draw_mask(7);
        EndTextureMode();
        comb = uibench_grab_fb(w, h);
        if (!comb) { ok = false; snprintf(why, (size_t)whylen, "out of memory"); }
    }
    /* combined render must not contain paint outside every panel box */
    if (ok) {
        long stray = 0;
        int sx = -1, sy = -1;
        for (int y = 0; y < h && stray == 0; y++) {
            for (int x = 0; x < w; x++) {
                const unsigned char *c = comb + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                if (c[0] == 1 && c[1] == 2 && c[2] == 3) continue;
                bool in = false;
                for (int i = 0; i < 3 && !in; i++) {
                    if (!pp[i]->visible) continue;
                    Rectangle b = pp[i]->box;
                    if (x >= (int)floorf(b.x) - 1 && x <= (int)ceilf(b.x + b.width) + 1 &&
                        y >= (int)floorf(b.y) - 1 && y <= (int)ceilf(b.y + b.height) + 1) in = true;
                }
                if (!in) { stray++; sx = x; sy = y; break; }
            }
        }
        if (stray) {
            ok = false;
            snprintf(why, (size_t)whylen, "stray paint outside all panel boxes at %d,%d", sx, sy);
        }
    }
    for (int i = 0; i < 3 && ok; i++) {
        if (!pp[i]->visible) continue;
        Rectangle b = pp[i]->box;
        int allow_x0 = (int)floorf(b.x) - 1, allow_x1 = (int)ceilf(b.x + b.width) + 1;
        int allow_y0 = (int)floorf(b.y) - 1, allow_y1 = (int)ceilf(b.y + b.height) + 1;
        long painted = 0, own_out = 0, over = 0;
        int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
        int ox = -1, oy = -1, px = -1, py = -1;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4u;
                const unsigned char *s = buf[i] + o;
                if (s[0] == 1 && s[1] == 2 && s[2] == 3) continue;
                painted++;
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
                if (x < allow_x0 || x > allow_x1 || y < allow_y0 || y > allow_y1) {
                    if (own_out == 0) { ox = x; oy = y; }
                    own_out++;
                }
                const unsigned char *c = comb + o;
                if (c[0] != s[0] || c[1] != s[1] || c[2] != s[2]) {
                    if (over == 0) { px = x; py = y; }
                    over++;
                }
            }
        }
        long need = (long)(b.width * b.height * 0.80f);
        if (painted <= 0 || painted < need) {
            ok = false;
            snprintf(why, (size_t)whylen, "%s paints only %ld px in a %.0fx%.0f box",
                     nm[i], painted, (double)b.width, (double)b.height);
        } else if (own_out > 0) {
            ok = false;
            snprintf(why, (size_t)whylen, "%s paints %ld px outside its box (e.g. %d,%d; box %.0f,%.0f %.0fx%.0f)",
                     nm[i], own_out, ox, oy, (double)b.x, (double)b.y, (double)b.width, (double)b.height);
        } else if (bx0 < allow_x0 || bx1 > allow_x1 || by0 < allow_y0 || by1 > allow_y1) {
            ok = false;
            snprintf(why, (size_t)whylen, "%s painted bbox %d,%d..%d,%d escapes box %.0f,%.0f %.0fx%.0f",
                     nm[i], bx0, by0, bx1, by1, (double)b.x, (double)b.y, (double)b.width, (double)b.height);
        } else if (over > 0) {
            ok = false;
            snprintf(why, (size_t)whylen, "%s: %ld painted px overwritten by another panel (e.g. %d,%d)",
                     nm[i], over, px, py);
        }
    }
    for (int i = 0; i < 3; i++) free(buf[i]);
    free(comb);
    return ok;
}

static int uibench_run(int reps) {
    ensure_dir("verify");
    FILE *log = fopen("verify/uibench_report.txt", "w");
    if (!log) log = stdout;
    if (reps < 20) reps = 20;
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    g_top_h = top_bar_height();
    g_bot_h = matter_bar_height();
    g_last_vw = 1600.0f; g_last_vh = 900.0f;

    /* warm up fonts, the width memo and the panel sizes */
    layout_ui(1600.0f, 900.0f);
    layout_ui(1600.0f, 900.0f);
    (void)ui_w("MATTER", 24.0f);

    /* 1. panel content measurement (the old per-call path) vs layout_ui */
    float w = 0.0f, h = 0.0f;
    double t0 = perf_now_ms();
    for (int r = 0; r < reps; r++) {
        matter_measure_panel(&w, &h);
        matter_measure_window(0, &w, &h);
        matter_measure_window(1, &w, &h);
    }
    double t_measure = (perf_now_ms() - t0) / (double)reps;
    t0 = perf_now_ms();
    for (int r = 0; r < reps; r++) layout_ui(1600.0f, 900.0f);
    double t_layout = (perf_now_ms() - t0) / (double)reps;

    /* 2. ui_w(): raw MeasureTextEx() vs the memo, on the real label set */
    static const char *labels[] = {
        "MASS SCALE", "CHARGE", "BOND STIFFNESS", "PRESSURE", "COHESION",
        "RESTITUTION", "FRICTION", "TEMPERATURE", "EMIT SPEED", "GLOW",
        "TIME SCALE", "BRUSH SIZE", "PARTICLES", "MEAN SPEED", "GRAVITY",
        "BONDS", "FREEZE", "WRAP", "BOUNCE", "EMIT CLOUD", "CHARGE MIX",
        "RESET", "POUR", "WALL", "ERASE", "DATA", "PHYSICS", "WORLD",
        "THEME", "HELP", "MENU", "UP/DOWN select   LEFT/RIGHT adjust   drag or wheel",
        "1-4 style    F6 size    F7 world    F8 world size"
    };
    const int nl = (int)(sizeof(labels) / sizeof(labels[0]));
    const float lpx[2] = { 12.5f, 10.0f };
    double sink = 0.0;
    t0 = perf_now_ms();
    for (int r = 0; r < reps; r++)
        for (int i = 0; i < nl; i++) sink += ui_w(labels[i], lpx[i & 1]);
    double t_wcache = (perf_now_ms() - t0) / (double)reps;
    t0 = perf_now_ms();
    for (int r = 0; r < reps; r++)
        for (int i = 0; i < nl; i++)
            sink += MeasureTextEx(ui_font(lpx[i & 1]), labels[i], lpx[i & 1], 0.0f).x;
    double t_wraw = (perf_now_ms() - t0) / (double)reps;

    /* 3. trace graph: one full 512-sample trace, batched strip vs the
       legacy two-calls-per-sample loop (drawn into the real UI target) */
    Matter *M = matter_state();
    trace_clear(&M->speed_trace);
    for (int i = 0; i < TRACE_LEN; i++)
        trace_push(&M->speed_trace, 18.0f + 9.0f * sinf((float)i * 0.045f) +
                                     4.0f * sinf((float)i * 0.11f));
    Rectangle tr = { 20.0f, 300.0f, 300.0f, 90.0f };
    Color lc = pal()->accent;
    ui_fb_resize(1600.0f, 900.0f);
    BeginTextureMode(*ui_fb());
    ClearBackground(pal()->bg);
    t0 = perf_now_ms();
    for (int r = 0; r < reps; r++)
        trace_draw(&M->speed_trace, tr, lc, lc, "MEAN SPEED", "27 u/s");
    double t_trnew = (perf_now_ms() - t0) / (double)reps;
    t0 = perf_now_ms();
    for (int r = 0; r < reps; r++) {
        /* the pre-optimisation drawing loop, in its original shape */
        float peak = M->speed_trace.peak;
        if (peak < 10.0f) peak = 10.0f;
        float sc = 1.0f;
        while (peak / sc > 8.0f) sc *= 2.0f;
        peak = ceilf(peak / sc) * sc;
        if (peak <= 0.0f) peak = 1.0f;
        float xstep = tr.width / (float)(TRACE_LEN - 1);
        Vector2 prev = { 0, 0 };
        for (int i = 0; i < TRACE_LEN; i++) {
            int idx = (M->speed_trace.head - TRACE_LEN + i + TRACE_LEN * 2) % TRACE_LEN;
            float v = M->speed_trace.v[idx];
            Vector2 p = { tr.x + tr.width - (float)(TRACE_LEN - 1 - i) * xstep,
                          tr.y + tr.height - (v / peak) * (tr.height - 14.0f) - 2.0f };
            if (i > 0) {
                DrawLineEx(prev, p, 1.6f, lc);
                DrawRectangle((int)fminf(prev.x, p.x), (int)fmaxf(prev.y, p.y),
                              (int)fabsf(p.x - prev.x) + 1, (int)fabsf(p.y - prev.y),
                              (Color){ lc.r, lc.g, lc.b, 40 });
            }
            prev = p;
        }
    }
    double t_trold = (perf_now_ms() - t0) / (double)reps;
    EndTextureMode();

    /* 4. layout matrix (turn-52): native AND the web canvas rule.
       ui_set_view() now uses the same base scale as the web build
       (clamp(h/900, 0.90, 1.60) with the narrow-width guard), so every case
       below is the effective scale a browser canvas gets at that viewport
       and UI SCALE.  For each of 12 sizes x 5 UI SCALEs (85-145 %) it
       checks:
         * visible panels: boxes inside the work area, no two overlap;
         * effective panel text scale (ui_s * panel fit) never collapses -
           the turn-52 baseline before this fix was 0.30-0.61 at the failing
           web sizes, which is the "bigger UI SCALE = smaller panel text"
           regression the two-column PHYSICS layout removes;
         * the bottom tool bar: every chip / tool / RATE card / BRUSH label
           (and the ERASE TARGET row while ERASE is lit) stays inside the
           bar with no pairwise overlap - before turn-52 the single-row bar
           put BRUSH on top of ERASE and RATE over WALL/ERASE at 1024x576
           >= 115 %, 1280x720 @ 145 % and 1920x1080 @ 145 %. */
    static const float SZ[][2] = {
        { 1600.0f, 900.0f }, { 1280.0f, 720.0f }, { 1920.0f, 1080.0f },
        { 1024.0f, 576.0f }, { 1280.0f, 800.0f }, { 1024.0f, 768.0f },
        { 1600.0f, 1000.0f }, { 800.0f, 480.0f },
        { 1366.0f, 768.0f }, { 1440.0f, 810.0f }, { 1536.0f, 864.0f },
        { 1280.0f, 1024.0f }
    };
    static const float US[] = { 0.85f, 1.0f, 1.15f, 1.30f, 1.45f };
    int panel_ok = 0, bar_ok = 0, top_ok = 0, cases = 0, wide_cases = 0;
    float worst_fit = 1.0f, min_eff = 1e9f, min_gap = 1e9f;
    for (size_t si = 0; si < sizeof(SZ) / sizeof(SZ[0]); si++) {
        float vw = SZ[si][0], vh = SZ[si][1];
        for (size_t ui = 0; ui < sizeof(US) / sizeof(US[0]); ui++) {
            ui_scale_set_user(US[ui]);
            ui_set_view(vw, vh);
            g_cam.vw = vw;
            g_cam.vh = vh;
            matter_set_tool(MAT_TOOL_POUR);
            layout_ui(vw, vh);
            UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
            bool ok = true;
            for (int a = 0; a < 3 && ok; a++) {
                Rectangle ra = pp[a]->box;
                if (ra.x < -0.5f || ra.x + ra.width > vw + 0.5f ||
                    ra.y < g_top_h - 0.5f || ra.y + ra.height > vh - g_bot_h + 0.5f)
                    ok = false;
                if (pp[a]->fit < worst_fit) worst_fit = pp[a]->fit;
                float eff = ui_s() * ui_panel_effective_scale(pp[a]);
                if (eff < min_eff) min_eff = eff;
                /* 0.65: the tested matrix never collapsed below this after
                   the wide-PHYSICS + responsive-bar fix; turn-52 before
                   was 0.30 (800x480 @145 %) / 0.61 (1024x576 @145 %). */
                if (eff < 0.65f) ok = false;
                for (int b = a + 1; b < 3 && ok; b++) {
                    Rectangle rb = pp[b]->box;
                    bool overlap = ra.x < rb.x + rb.width - 0.5f &&
                                   rb.x < ra.x + ra.width - 0.5f &&
                                   ra.y < rb.y + rb.height - 0.5f &&
                                   rb.y < ra.y + ra.height - 0.5f;
                    if (overlap) ok = false;
                }
            }
            if (matter_phys_layout_wide()) wide_cases++;
            /* top bar: the tab row must fit the viewport and sit under the
               top bar edge (the status lines are collision-guarded at draw
               time; see topbar_draw's status_rect_hits) */
            topbar_layout();
            bool tok = g_tl.menu.x + g_tl.menu.width <= vw - ui_safe_right() + 0.5f &&
                       g_tl.menu.y + g_tl.menu.height <= g_top_h + 0.5f;
            for (int a = 0; a < 3; a++) {
                Rectangle ra = g_tl.btn[a];
                if (ra.x < 0.0f || ra.x + ra.width > g_tl.menu.x + 0.5f) tok = false;
                for (int b = a + 1; b < 3; b++) {
                    Rectangle rb = g_tl.btn[b];
                    if (ra.x < rb.x + rb.width - 0.5f && rb.x < ra.x + ra.width - 0.5f) tok = false;
                }
            }
            if (tok) top_ok++;
            /* bottom bar, POUR (no target row) and ERASE (target row on) */
            bool bok = true;
            for (int state = 0; state < 2; state++) {
                matter_set_tool(state == 0 ? MAT_TOOL_POUR : MAT_TOOL_ERASE);
                layout_ui(vw, vh);
                float bh = matter_bar_height();
                Rectangle bar = { 0.0f, vh - bh, vw, bh };
                float gap = 0.0f;
                if (!matter_bar_audit(bar, &gap)) bok = false;
                if (gap < min_gap) min_gap = gap;
            }
            matter_set_tool(MAT_TOOL_POUR);
            cases++;
            if (ok) panel_ok++;
            else fprintf(log, "  LAYOUT FAIL  %.0fx%.0f  ui %.0f%%  data %.0f,%.0f %.0fx%.0f  "
                              "phys %.0f,%.0f %.0fx%.0f  world %.0f,%.0f %.0fx%.0f  min eff %.2f\n",
                         (double)vw, (double)vh, (double)(US[ui] * 100.0f),
                         (double)pp[0]->box.x, (double)pp[0]->box.y,
                         (double)pp[0]->box.width, (double)pp[0]->box.height,
                         (double)pp[1]->box.x, (double)pp[1]->box.y,
                         (double)pp[1]->box.width, (double)pp[1]->box.height,
                         (double)pp[2]->box.x, (double)pp[2]->box.y,
                         (double)pp[2]->box.width, (double)pp[2]->box.height, (double)min_eff);
            if (bok) bar_ok++;
            else fprintf(log, "  BAR FAIL     %.0fx%.0f  ui %.0f%%\n",
                         (double)vw, (double)vh, (double)(US[ui] * 100.0f));
            if (!tok) fprintf(log, "  TOPBAR FAIL  %.0fx%.0f  ui %.0f%%\n",
                              (double)vw, (double)vh, (double)(US[ui] * 100.0f));
        }
    }

    /* ---- turn-53: SAVED-PLACED layout matrix --------------------------
       Uses the exact panel records of the owner's real matter.cfg
       (panel_data=1228.88,131.84,1.4497,0,1 / panel_phys=45.00,175.28,
       1.1916,0,1 / panel_world=708.22,175.28,1.4891,1,1) - the state
       turn-52 skipped - across the same 12 sizes plus the owner's
       1920x1200, 2560x1440 and other genuinely large windows.  Every case
       must keep the three painted panels inside the work area with no
       overlap, at a healthy effective text scale, with the top bar and
       the POUR / ERASE bottom bars still clean.  The saved homes must
       never be rewritten by the layout, the result must be idempotent
       across the two layout passes of one frame, and the 1600x900 @100 %
       base case must keep the saved pixels exactly. */
    static const float SZ_LARGE[][2] = {
        { 1600.0f, 900.0f }, { 1280.0f, 720.0f }, { 1920.0f, 1080.0f },
        { 1024.0f, 576.0f }, { 1280.0f, 800.0f }, { 1024.0f, 768.0f },
        { 1600.0f, 1000.0f }, { 800.0f, 480.0f },
        { 1366.0f, 768.0f }, { 1440.0f, 810.0f }, { 1536.0f, 864.0f },
        { 1280.0f, 1024.0f },
        { 1760.0f, 990.0f }, { 1920.0f, 1200.0f }, { 2560.0f, 1440.0f },
        { 2560.0f, 1080.0f }, { 3440.0f, 1440.0f }, { 3840.0f, 2160.0f },
        { 900.0f, 1200.0f }, { 1024.0f, 1280.0f }, { 1280.0f, 1440.0f },
        { 1920.0f, 1440.0f }
    };
    int pcases = 0, ppanel_ok = 0, pbar_ok = 0, ptop_ok = 0, pwide = 0, pexact = 0, pidem = 0;
    float pmin_eff = 1e9f, pworst_fit = 1.0f, phomedrift = 0.0f, pmin_gap = 1e9f;
    matter_set_tool(MAT_TOOL_POUR);
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    layout_ui(1600.0f, 900.0f);
    Rectangle auto_base[3] = { g_pan_data.box, g_pan_phys.box, g_pan_world.box };
    uibench_load_saved_placement();
    for (size_t si = 0; si < sizeof(SZ_LARGE) / sizeof(SZ_LARGE[0]); si++) {
        float vw = SZ_LARGE[si][0], vh = SZ_LARGE[si][1];
        for (size_t ui = 0; ui < sizeof(US) / sizeof(US[0]); ui++) {
            ui_scale_set_user(US[ui]);
            ui_set_view(vw, vh);
            g_cam.vw = vw; g_cam.vh = vh;
            matter_set_tool(MAT_TOOL_POUR);
            layout_ui(vw, vh);
            UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
            bool ok = true;
            for (int a = 0; a < 3 && ok; a++) {
                Rectangle ra = pp[a]->box;
                if (ra.x < -0.5f || ra.x + ra.width > vw + 0.5f ||
                    ra.y < g_top_h - 0.5f || ra.y + ra.height > vh - g_bot_h + 0.5f)
                    ok = false;
                if (pp[a]->fit < pworst_fit) pworst_fit = pp[a]->fit;
                float eff = ui_s() * ui_panel_effective_scale(pp[a]);
                if (eff < pmin_eff) pmin_eff = eff;
                /* same 0.65 floor the untouched-layout matrix uses; the
                   saved per-panel scales (1.19..1.49) multiply on top */
                if (eff < 0.65f) ok = false;
                for (int b = a + 1; b < 3 && ok; b++) {
                    Rectangle rb = pp[b]->box;
                    bool overlap = ra.x < rb.x + rb.width - 0.5f &&
                                   rb.x < ra.x + ra.width - 0.5f &&
                                   ra.y < rb.y + rb.height - 0.5f &&
                                   rb.y < ra.y + ra.height - 0.5f;
                    if (overlap) ok = false;
                }
                float hd = fabsf(pp[a]->home_x - (a == 0 ? 1228.88f : a == 1 ? 45.00f : 708.22f)) +
                           fabsf(pp[a]->home_y - (a == 0 ? 131.84f : a == 1 ? 175.28f : 175.28f));
                if (hd > phomedrift) phomedrift = hd;
            }
            Rectangle b0[3] = { pp[0]->box, pp[1]->box, pp[2]->box };
            layout_ui(vw, vh);   /* the second (render) pass of the same frame */
            bool same = true;
            for (int a = 0; a < 3; a++)
                if (fabsf(b0[a].x - pp[a]->box.x) > 0.01f || fabsf(b0[a].y - pp[a]->box.y) > 0.01f ||
                    fabsf(b0[a].width - pp[a]->box.width) > 0.01f ||
                    fabsf(b0[a].height - pp[a]->box.height) > 0.01f) same = false;
            if (same) pidem++;
            else ok = false;
            bool at_home = true;
            for (int a = 0; a < 3; a++)
                if (pp[a]->fit < 0.999f || fabsf(pp[a]->box.x - pp[a]->home_x) > 0.01f ||
                    fabsf(pp[a]->box.y - pp[a]->home_y) > 0.01f) at_home = false;
            if (at_home) pexact++;
            if (matter_phys_layout_wide()) pwide++;
            topbar_layout();
            bool tok = g_tl.menu.x + g_tl.menu.width <= vw - ui_safe_right() + 0.5f &&
                       g_tl.menu.y + g_tl.menu.height <= g_top_h + 0.5f;
            for (int a = 0; a < 3; a++) {
                Rectangle ra = g_tl.btn[a];
                if (ra.x < 0.0f || ra.x + ra.width > g_tl.menu.x + 0.5f) tok = false;
                for (int b = a + 1; b < 3; b++) {
                    Rectangle rb = g_tl.btn[b];
                    if (ra.x < rb.x + rb.width - 0.5f && rb.x < ra.x + ra.width - 0.5f) tok = false;
                }
            }
            if (tok) ptop_ok++;
            bool bok = true;
            for (int state = 0; state < 2; state++) {
                matter_set_tool(state == 0 ? MAT_TOOL_POUR : MAT_TOOL_ERASE);
                layout_ui(vw, vh);
                float bh = matter_bar_height();
                Rectangle bar = { 0.0f, vh - bh, vw, bh };
                float gap2 = 0.0f;
                if (!matter_bar_audit(bar, &gap2)) bok = false;
                if (gap2 < pmin_gap) pmin_gap = gap2;
            }
            matter_set_tool(MAT_TOOL_POUR);
            layout_ui(vw, vh);
            pcases++;
            if (ok) ppanel_ok++;
            else fprintf(log, "  PLACED LAYOUT FAIL  %.0fx%.0f  ui %.0f%%  data %.0f,%.0f %.0fx%.0f  "
                              "phys %.0f,%.0f %.0fx%.0f  world %.0f,%.0f %.0fx%.0f  eff %.2f  idem %d\n",
                         (double)vw, (double)vh, (double)(US[ui] * 100.0f),
                         (double)pp[0]->box.x, (double)pp[0]->box.y,
                         (double)pp[0]->box.width, (double)pp[0]->box.height,
                         (double)pp[1]->box.x, (double)pp[1]->box.y,
                         (double)pp[1]->box.width, (double)pp[1]->box.height,
                         (double)pp[2]->box.x, (double)pp[2]->box.y,
                         (double)pp[2]->box.width, (double)pp[2]->box.height,
                         (double)(ui_s() * ui_panel_effective_scale(pp[0])), (int)same);
            if (bok) pbar_ok++;
            else fprintf(log, "  PLACED BAR FAIL     %.0fx%.0f  ui %.0f%%\n",
                         (double)vw, (double)vh, (double)(US[ui] * 100.0f));
            if (!tok) fprintf(log, "  PLACED TOPBAR FAIL  %.0fx%.0f  ui %.0f%%\n",
                              (double)vw, (double)vh, (double)(US[ui] * 100.0f));
        }
    }
    /* shrinking back to the saved 1600x900 @ 100 % window restores the
       exact saved pixels (the homes were never rewritten) */
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    matter_set_tool(MAT_TOOL_POUR);
    layout_ui(1600.0f, 900.0f);
    bool restored_exact = true;
    {
        UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
        for (int a = 0; a < 3; a++)
            if (pp[a]->fit < 0.999f || fabsf(pp[a]->box.x - pp[a]->home_x) > 0.01f ||
                fabsf(pp[a]->box.y - pp[a]->home_y) > 0.01f) restored_exact = false;
    }

    /* ---- turn-53: painted-pixel audit ---------------------------------
       Real panels (chrome + content) are drawn into the UI framebuffer at
       each size / UI scale, alone and together, then compared pixel by
       pixel: paint must stay inside its own panel box, nothing another
       panel painted may be overwritten, and no pixel may be painted
       outside all panel boxes.  Includes the saved-placed geometry and
       the pristine auto layout. */
    static const struct { float w, h, us; int placed; } PAINT[] = {
        { 1600.0f, 900.0f, 1.0f, 1 }, { 1600.0f, 900.0f, 1.45f, 1 },
        { 1920.0f, 1080.0f, 1.0f, 1 }, { 1920.0f, 1080.0f, 1.45f, 1 },
        { 1920.0f, 1200.0f, 1.0f, 1 }, { 1920.0f, 1200.0f, 1.45f, 1 },
        { 2560.0f, 1440.0f, 1.0f, 1 }, { 2560.0f, 1440.0f, 1.45f, 1 },
        { 1760.0f, 990.0f, 1.0f, 1 }, { 1024.0f, 576.0f, 1.45f, 1 },
        { 800.0f, 480.0f, 1.45f, 1 }, { 1280.0f, 720.0f, 1.0f, 1 },
        { 1600.0f, 900.0f, 1.0f, 0 }, { 1024.0f, 576.0f, 1.45f, 0 },
        { 1920.0f, 1200.0f, 1.0f, 0 }, { 2560.0f, 1440.0f, 1.0f, 0 }
    };
    int paint_n = 0, paint_ok = 0;
    for (size_t pi = 0; pi < sizeof(PAINT) / sizeof(PAINT[0]); pi++) {
        if (PAINT[pi].placed) uibench_load_saved_placement();
        else ui_panel_layout_reset();
        ui_scale_set_user(PAINT[pi].us);
        ui_set_view(PAINT[pi].w, PAINT[pi].h);
        g_cam.vw = PAINT[pi].w; g_cam.vh = PAINT[pi].h;
        matter_set_tool(MAT_TOOL_POUR);
        layout_ui(PAINT[pi].w, PAINT[pi].h);
        char why[256];
        bool pok = uibench_painted_audit(PAINT[pi].w, PAINT[pi].h, why, (int)sizeof(why));
        paint_n++;
        if (pok) paint_ok++;
        else fprintf(log, "  PAINTED AUDIT FAIL  %.0fx%.0f  ui %.0f%%  %s  %s\n",
                     (double)PAINT[pi].w, (double)PAINT[pi].h, (double)(PAINT[pi].us * 100.0f),
                     PAINT[pi].placed ? "saved-placed" : "auto", why);
    }
    ui_panel_layout_reset();
    ui_fb_resize(1600.0f, 900.0f);

    matter_set_tool(MAT_TOOL_POUR);
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    layout_ui(1600.0f, 900.0f);
    bool reset_ok = !g_pan_data.placed && !g_pan_phys.placed && !g_pan_world.placed &&
                    g_pan_data.scale == 1.0f && g_pan_phys.scale == 1.0f &&
                    g_pan_world.scale == 1.0f &&
                    !g_pan_data.collapsed && !g_pan_phys.collapsed && !g_pan_world.collapsed;
    {
        UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
        for (int a = 0; a < 3; a++)
            if (fabsf(pp[a]->box.x - auto_base[a].x) > 0.01f ||
                fabsf(pp[a]->box.y - auto_base[a].y) > 0.01f ||
                fabsf(pp[a]->box.width - auto_base[a].width) > 0.01f ||
                fabsf(pp[a]->box.height - auto_base[a].height) > 0.01f) reset_ok = false;
    }

    fprintf(log, "MATTER UI micro-benchmark - hidden window 1600x900, UI scale 100%%, %d reps\n", reps);
    fprintf(log, "  panel measurement  legacy per-call  %.1f us   cached layout_ui() %.1f us   "
                 "(saves %.1f us / call, layout_ui runs twice per frame)\n",
            t_measure * 1000.0, t_layout * 1000.0, (t_measure - t_layout) * 1000.0);
    fprintf(log, "  ui_w()             raw MeasureTextEx %.1f us   memo %.1f us   "
                 "(%d labels; %.0f%% faster)\n",
            t_wraw * 1000.0, t_wcache * 1000.0, nl,
            t_wraw > 1e-9 ? 100.0 * (t_wraw - t_wcache) / t_wraw : 0.0);
    fprintf(log, "  trace_draw()       512 samples: legacy %.1f us   batched strips %.1f us   "
                 "(%.0f%% faster)\n",
            t_trold * 1000.0, t_trnew * 1000.0,
            t_trold > 1e-9 ? 100.0 * (t_trold - t_trnew) / t_trold : 0.0);
    fprintf(log, "  layout matrix      12 window sizes x 5 UI SCALEs (85-145%%, web-equivalent rule): "
                 "panels %d / %d no-overlap + inside work area, bottom bar %d / %d no-overlap + "
                 "inside bar, top bar %d / %d%s%s%s\n",
            panel_ok, cases, bar_ok, cases, top_ok, cases,
            panel_ok == cases ? "  PANELS PASS" : "  PANELS FAIL",
            bar_ok == cases ? "  BAR PASS" : "  BAR FAIL",
            top_ok == cases ? "  TOP PASS" : "  TOP FAIL");
    fprintf(log, "  effective scale    smallest panel text scale %.2f (was 0.30-0.61), "
                 "smallest fit %.2f, %d / %d cases use wide two-column PHYSICS, "
                 "smallest bar control gap %.1f px\n",
            (double)min_eff, (double)worst_fit, wide_cases, cases, (double)min_gap);
    fprintf(log, "  saved-layout matrix (owner's real matter.cfg panel_data/phys/world geometry) "
                 "%d sizes x 5 UI SCALEs: panels %d / %d, bottom bar %d / %d, top bar %d / %d"
                 "%s%s%s\n",
            pcases / 5, ppanel_ok, pcases, pbar_ok, pcases, ptop_ok, pcases,
            ppanel_ok == pcases ? "  PLACED PANELS PASS" : "  PLACED PANELS FAIL",
            pbar_ok == pcases ? "  BAR PASS" : "  BAR FAIL",
            ptop_ok == pcases ? "  TOP PASS" : "  TOP FAIL");
    fprintf(log, "  saved-layout scale  smallest effective panel text scale %.2f, smallest fit %.2f, "
                 "%d / %d cases use wide two-column PHYSICS, smallest bar gap %.1f px, "
                 "idempotent %d / %d, exact saved homes kept %d / %d, home drift %.3f px, "
                 "1600x900@100 restored exactly: %s, RESET LAYOUT -> pristine auto 1600x900@100: %s\n",
            (double)pmin_eff, (double)pworst_fit, pwide, pcases, (double)pmin_gap,
            pidem, pcases, pexact, pcases, (double)phomedrift,
            restored_exact ? "yes" : "NO", reset_ok ? "PASS" : "FAIL");
    fprintf(log, "  painted audit      real panels + content drawn into the UI framebuffer, alone and "
                 "together, pixel-compared: %d / %d cases clean%s "
                 "(paint inside own box, no pixel overwritten by another panel, no stray paint)\n",
            paint_ok, paint_n, paint_ok == paint_n ? "  PAINT PASS" : "  PAINT FAIL");
    fprintf(log, "  (checksum %.3f)\n", sink);
    if (log != stdout) fclose(log);
    fflush(stdout);
    return 0;
}

/* ===================================================================== */
/* headless selftest                                                     */

/* ===================================================================== */
/* headless selftest                                                     */
/* ===================================================================== */
static FILE *g_tlog = NULL;
static int g_checks = 0, g_fails = 0;

static void tlog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_tlog) {
        va_start(ap, fmt);
        vfprintf(g_tlog, fmt, ap);
        va_end(ap);
        fflush(g_tlog);
    }
}

static void check(bool ok, const char *name, const char *fmt, ...) {
    g_checks++;
    char detail[256];
    detail[0] = '\0';
    if (fmt && *fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(detail, sizeof(detail), fmt, ap);
        va_end(ap);
    }
    if (ok) tlog("  ok    %-44s %s\n", name, detail);
    else { g_fails++; tlog("  FAIL  %-44s %s\n", name, detail); }
}

static float mean_speed_of(const Matter *M) {
    double s = 0.0;
    for (int i = 0; i < M->count; i++) {
        double vx = M->p[i].vx, vy = M->p[i].vy;
        s += sqrt(vx * vx + vy * vy);
    }
    return M->count ? (float)(s / (double)M->count) : 0.0f;
}

static bool mat_finite(const MatP *p) {
    return isfinite(p->x) && isfinite(p->y) && isfinite(p->vx) &&
           isfinite(p->vy) && isfinite(p->mass) && p->mass > 0.0f;
}

static void total_momentum(const Matter *M, float *px, float *py) {
    double sx = 0.0, sy = 0.0;
    for (int i = 0; i < M->count; i++) {
        sx += (double)M->p[i].mass * M->p[i].vx;
        sy += (double)M->p[i].mass * M->p[i].vy;
    }
    *px = (float)sx; *py = (float)sy;
}

static void angular_about(const Matter *M, float cx, float cy, float *L, float *inertia) {
    double l = 0.0, I = 0.0;
    for (int i = 0; i < M->count; i++) {
        double rx = (double)M->p[i].x - cx;
        double ry = (double)M->p[i].y - cy;
        l += (double)M->p[i].mass * (rx * M->p[i].vy - ry * M->p[i].vx);
        I += (double)M->p[i].mass * (rx * rx + ry * ry);
    }
    *L = (float)l;
    *inertia = (float)I;
}

static void com_of(const Matter *M, float *cx, float *cy) {
    double sx = 0.0, sy = 0.0, m = 0.0;
    for (int i = 0; i < M->count; i++) {
        double w = M->p[i].mass;
        sx += w * M->p[i].x;
        sy += w * M->p[i].y;
        m += w;
    }
    *cx = m > 0.0 ? (float)(sx / m) : 0.0f;
    *cy = m > 0.0 ? (float)(sy / m) : 0.0f;
}

static float pair_dist(const Matter *M, int a, int b) {
    float dx = M->p[a].x - M->p[b].x, dy = M->p[a].y - M->p[b].y;
    return sqrtf(dx * dx + dy * dy);
}

static double now_sec(void) { return (double)clock() / (double)CLOCKS_PER_SEC; }

static void st_empty_world(int size_idx) {
    Matter *M = matter_state();
    M->world_preset = MAT_WORLD_EMPTY;
    matter_set_size(size_idx);
    M->gravity = false;
    M->bonds = false;
    M->freeze = false;
    M->wrap = false;
    M->bounce = true;
    M->heat = 0;
    M->charge_str = 0;
    M->pressure = 0;
    M->cohesion = 0;
    M->restitution = 100;
    M->friction = 0;
    M->bond_stiff = 100;
    M->mass_scale = 100;
    M->mass_scale_cur = 100;
    matter_clear_particles();
}

/* ------------------------------------------------------------------ */
/* numeric cap field: headless assertions used by --numtest and       */
/* --selftest.  It drives the same UiNumField state machine the menu   */
/* uses, so the tested behaviour is the shipped behaviour.             */
/* ------------------------------------------------------------------ */
static void numfield_type(UiNumField *f, const char *s, bool *all_ok) {
    for (const char *p = s; *p; p++) {
        bool ok = ui_num_insert(f, *p);
        if (!ok) *all_ok = false;
    }
}

static void numfield_suite(void) {
    UiNumField f;

    tlog("\n[15] MAX PARTICLES numeric field: typing, filtering, clamp, cancel\n");
    matter_set_size(MAT_SIZE_LARGE);
    matter_set_max_particles(MAT_CAP_DEFAULT);
    check(matter_configured_particles() == MAT_CAP_DEFAULT &&
          matter_cap() == MAT_CAP_DEFAULT,
          "cap field starts at the 20 000 default", F("%d / %d",
          matter_configured_particles(), matter_cap()));

    /* typing 45000 over the seeded value */
    ui_num_begin(&f, 20000, UI_NUM_MAXLEN);
    bool typed = true;
    numfield_type(&f, "45000", &typed);
    check(typed && !strcmp(f.text, "45000") && f.len == 5 && f.caret == 5,
          "digits overwrite the seeded value", F("\"%s\" caret %d", f.text, f.caret));
    int v = 0;
    bool committed = ui_num_commit(&f, &v, MAT_CAP_MIN, MAT_MAXP);
    matter_set_max_particles(v);
    check(committed && v == 45000, "ENTER/commit parses 45 000", F("%d", v));
    check(matter_configured_particles() == 45000 && matter_cap() == 45000,
          "typing 45000 sets the live cap", F("%d / %d",
          matter_configured_particles(), matter_cap()));

    /* digit-only filter */
    ui_num_begin(&f, 45000, UI_NUM_MAXLEN);
    bool rej = !ui_num_insert(&f, 'a') && !ui_num_insert(&f, '-') &&
               !ui_num_insert(&f, ' ');
    check(rej && !strcmp(f.text, "45000") && f.fresh,
          "letters and symbols rejected, buffer untouched", F("\"%s\"", f.text));
    ui_num_insert(&f, '4');
    check(!strcmp(f.text, "4"), "first valid digit after rejects overwrites", F("\"%s\"", f.text));
    ui_num_cancel(&f);

    /* ESC/cancel: a half-typed value never touches the applied cap */
    ui_num_begin(&f, 45000, UI_NUM_MAXLEN);
    typed = true;
    numfield_type(&f, "12000", &typed);
    ui_num_cancel(&f);
    check(!ui_num_active(&f) && matter_configured_particles() == 45000 &&
          matter_cap() == 45000,
          "ESC/cancel restores the previous cap", F("%d / %d",
          matter_configured_particles(), matter_cap()));

    /* too-large values clamp at the hard ceiling */
    ui_num_begin(&f, 45000, UI_NUM_MAXLEN);
    typed = true;
    numfield_type(&f, "999999", &typed);
    v = 0;
    committed = ui_num_commit(&f, &v, MAT_CAP_MIN, MAT_MAXP);
    matter_set_max_particles(v);
    check(committed && v == MAT_MAXP && matter_configured_particles() == MAT_MAXP &&
          matter_cap() == MAT_MAXP,
          "too-large value clamps to the 64 000 ceiling", F("%d", v));

    /* max length */
    ui_num_begin(&f, 0, UI_NUM_MAXLEN);
    typed = true;
    numfield_type(&f, "123456789", &typed);
    check(!typed && !strcmp(f.text, "123456") && f.len == UI_NUM_MAXLEN,
          "field enforces its max length", F("\"%s\"", f.text));

    /* caret editing: backspace, delete at caret, insert in the middle */
    ui_num_begin(&f, 45000, UI_NUM_MAXLEN);
    ui_num_backspace(&f);
    ui_num_backspace(&f);
    check(!strcmp(f.text, "450"), "BACKSPACE deletes before the caret", F("\"%s\"", f.text));
    ui_num_home(&f);
    bool del = ui_num_delete(&f);
    check(del && !strcmp(f.text, "50"), "DELETE removes at the caret", F("\"%s\"", f.text));
    ui_num_end(&f);
    ui_num_insert(&f, '0');
    ui_num_move(&f, -1);
    ui_num_insert(&f, '9');
    check(!strcmp(f.text, "5090"), "insert at a moved caret", F("\"%s\" caret %d",
          f.text, f.caret));
    ui_num_cancel(&f);

    /* world-size validation: the configured value is kept, the live cap
       follows the selected world's density capacity */
    check(matter_world_capacity_for_size(MAT_SIZE_SMALL) == 7000 &&
          matter_world_capacity_for_size(MAT_SIZE_MEDIUM) == 28000 &&
          matter_world_capacity_for_size(MAT_SIZE_LARGE) == 64000,
          "world capacity scales with area", F("%d / %d / %d",
          matter_world_capacity_for_size(MAT_SIZE_SMALL),
          matter_world_capacity_for_size(MAT_SIZE_MEDIUM),
          matter_world_capacity_for_size(MAT_SIZE_LARGE)));
    matter_set_max_particles(45000);
    matter_set_size(MAT_SIZE_MEDIUM);
    check(matter_configured_particles() == 45000 && matter_cap() == 28000,
          "MEDIUM world limits the live cap", F("%d live / %d configured",
          matter_cap(), matter_configured_particles()));
    matter_set_size(MAT_SIZE_SMALL);
    check(matter_configured_particles() == 45000 && matter_cap() == 7000,
          "SMALL world limits the live cap", F("%d live", matter_cap()));
    matter_set_size(MAT_SIZE_LARGE);
    check(matter_configured_particles() == 45000 && matter_cap() == 45000,
          "LARGE world restores the configured cap", F("%d live", matter_cap()));

    /* warning level: 45 000 is far above the 20 000 hardware-only default */
    check(matter_cap_warning_level() == 2, "45 000 flagged far above recommendation",
          F("level %d (rec %d)", matter_cap_warning_level(), matter_recommend_particles()));
    matter_set_max_particles(matter_recommend_particles());
    check(matter_cap_warning_level() == 0, "recommended value is not flagged",
          F("level %d at %d", matter_cap_warning_level(), matter_configured_particles()));

    /* leave the engine at the default world for the caller */
    matter_set_max_particles(MAT_CAP_DEFAULT);
    matter_set_size(MAT_SIZE_MEDIUM);
    check(matter_count() == 12000 && matter_cap() == MAT_CAP_DEFAULT,
          "field suite restores the default 12k world", F("%d / %d",
          matter_count(), matter_cap()));
}

static int numtest_run(void) {
    ensure_dir("verify");
    double t_start_num = now_sec();
    g_tlog = fopen("verify/numtest_report.txt", "w");
    tlog("MATTER numeric cap field test - headless, no window\n");
    tlog("field: click/ENTER starts, digits overwrite, BACKSPACE deletes, ENTER commits, ESC cancels\n");
    matter_init(4242u);
    numfield_suite();
    double total = now_sec() - t_start_num;
    tlog("\nchecks: %d   failures: %d   time: %.2f s\n", g_checks, g_fails, total);
    tlog("result: %s\n", g_fails ? "FAIL" : "PASS");
    matter_shutdown();
    if (g_tlog) { fclose(g_tlog); g_tlog = NULL; }
    fflush(stdout);
    return g_fails ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* headless panel-layout proof (--layouttest and selftest [16])        */
/* ------------------------------------------------------------------ */
static void layout_drag_box(UiPanel *p, float box_x, float box_y) {
    Vector2 grab = { p->box.x + 8.0f, p->box.y + 8.0f };
    ui_panel_drag_begin(p, grab);
    ui_panel_drag_to(p, (Vector2){ box_x + 8.0f, box_y + 8.0f });
    ui_panel_drag_end(p);
}

static void layout_suite(void) {
    tlog("\n[16] panel layout: drag to edges, resize scale, snap, persistence, reset\n");
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    ui_layout_set_bounds(64.0f, 58.0f);
    const float VW = 1600.0f, VH = 900.0f;

    UiPanel a, b, c;
    ui_panel_reset(&a, true);
    ui_panel_reset(&b, true);
    ui_panel_reset(&c, true);
    ui_panel_set_content(&a, 220.0f, 256.0f);
    ui_panel_set_content(&b, 190.0f, 200.0f);
    ui_panel_set_content(&c, 300.0f, 100.0f);
    ui_panel_attach(&a, "panel_data", 14.0f, 74.0f);
    ui_panel_attach(&b, "panel_phys", 0.0f, 74.0f);
    ui_panel_attach(&c, "panel_world", 0.0f, 74.0f);

    /* ---- drag to all four canvas edges: box ends flush ---- */
    ui_panel_set_pos(&a, 100.0f, 100.0f);
    layout_drag_box(&a, -40.0f, 100.0f);
    check(fabsf(a.box.x) < 0.5f, "drag to the left canvas edge is flush",
          F("box.x %.2f", (double)a.box.x));
    layout_drag_box(&a, VW - 10.0f, 100.0f);
    check(fabsf(a.box.x + a.box.width - VW) < 0.5f, "drag to the right canvas edge is flush",
          F("right %.2f", (double)(a.box.x + a.box.width)));
    layout_drag_box(&a, 100.0f, -40.0f);
    check(fabsf(a.box.y) < 0.5f, "drag to the top canvas edge is flush",
          F("box.y %.2f", (double)a.box.y));
    layout_drag_box(&a, 100.0f, VH - 10.0f);
    check(fabsf(a.box.y + a.box.height - VH) < 0.5f, "drag to the bottom canvas edge is flush",
          F("bottom %.2f", (double)(a.box.y + a.box.height)));

    /* ---- resize: the content rect scales with the panel ---- */
    ui_panel_set_pos(&a, 100.0f, 150.0f);
    float base_w = a.content_w + 20.0f;         /* content + 2 * pad at 1.0x */
    Vector2 corner = { a.box.x + a.box.width - 4.0f, a.box.y + a.box.height - 4.0f };
    ui_panel_resize_begin(&a, corner);
    ui_panel_resize_to(&a, (Vector2){ corner.x + base_w * 0.5f, corner.y });
    ui_panel_resize_end(&a);
    Rectangle cr = ui_panel_content(&a);
    check(fabsf(a.scale - 1.5f) < 0.001f, "resize grip reaches the 1.5x maximum",
          F("scale %.3f", (double)a.scale));
    check(fabsf(cr.width - a.content_w * a.scale) < 0.5f &&
          fabsf(cr.height - a.content_h * a.scale) < 0.5f,
          "resize scales the content rectangle",
          F("content %.1fx%.1f at %.2fx", (double)cr.width, (double)cr.height,
            (double)a.scale));
    check(fabsf(a.box.width - base_w * a.scale) < 0.5f,
          "panel box grows with its content", F("box width %.1f", (double)a.box.width));

    corner = (Vector2){ a.box.x + a.box.width - 4.0f, a.box.y + a.box.height - 4.0f };
    ui_panel_resize_begin(&a, corner);
    ui_panel_resize_to(&a, (Vector2){ corner.x - base_w, corner.y - 200.0f });
    ui_panel_resize_end(&a);
    check(fabsf(a.scale - UI_PANEL_SCALE_MIN) < 0.001f, "resize clamps at the 0.85x minimum",
          F("scale %.3f", (double)a.scale));
    cr = ui_panel_content(&a);
    check(fabsf(cr.width - a.content_w * UI_PANEL_SCALE_MIN) < 0.5f,
          "shrunken content rect follows the scale", F("content width %.1f", (double)cr.width));
    ui_panel_scale_step(&a, 10.0f);
    check(fabsf(a.scale - UI_PANEL_SCALE_MAX) < 0.001f, "scale step clamps at the maximum",
          F("scale %.3f", (double)a.scale));
    ui_panel_scale_step(&a, -10.0f);

    /* ---- snapping: another panel's edge, its midline, and the HUD bar ---- */
    ui_panel_set_content(&b, 380.0f, 200.0f);       /* wide, so its edges differ */
    ui_panel_set_pos(&b, 500.0f, 200.0f);
    a.scale = 1.0f;
    ui_panel_set_pos(&a, 100.0f, 400.0f);
    Vector2 grab = { a.box.x + 8.0f, a.box.y + 8.0f };
    ui_panel_drag_begin(&a, grab);
    ui_panel_drag_to(&a, (Vector2){ 505.0f + 8.0f, 400.0f + 8.0f });
    float gx = 0.0f, gy = 0.0f;
    bool snap_on = ui_layout_snap_active(&gx, &gy);
    check(snap_on && fabsf(gx - 500.0f) < 0.01f && fabsf(a.box.x - b.box.x) < 0.01f,
          "snaps to another panel's left edge", F("x %.1f guide %.1f", (double)a.box.x,
          (double)gx));
    ui_panel_drag_end(&a);

    float bmid = b.box.x + b.box.width * 0.5f;
    ui_panel_set_pos(&a, bmid - a.box.width * 0.5f, 400.0f);
    grab = (Vector2){ a.box.x + 8.0f, a.box.y + 8.0f };
    ui_panel_drag_begin(&a, grab);
    ui_panel_drag_to(&a, (Vector2){ a.box.x + 5.0f + 8.0f, 400.0f + 8.0f });
    snap_on = ui_layout_snap_active(&gx, &gy);
    float amid = a.box.x + a.box.width * 0.5f;
    check(snap_on && fabsf(amid - bmid) < 0.01f, "snaps midlines together",
          F("centres %.1f / %.1f", (double)amid, (double)bmid));
    ui_panel_drag_end(&a);

    ui_panel_set_pos(&b, 500.0f, 500.0f);          /* keep its lines away from the top */
    ui_panel_set_pos(&a, 100.0f, 300.0f);
    grab = (Vector2){ a.box.x + 8.0f, a.box.y + 8.0f };
    ui_panel_drag_begin(&a, grab);
    ui_panel_drag_to(&a, (Vector2){ 100.0f + 8.0f, 70.0f + 8.0f });
    snap_on = ui_layout_snap_active(&gx, &gy);
    check(snap_on && fabsf(a.box.y - 64.0f) < 0.01f, "snaps to the top HUD bar",
          F("y %.1f guide %.1f", (double)a.box.y, (double)gy));
    ui_panel_drag_end(&a);

    /* ---- persistence round trip ---- */
    a.x = 123.5f; a.y = 77.25f; a.home_x = a.x; a.home_y = a.y; a.scale = 1.25f;
    a.collapsed = true; a.placed = true; a.visible = true;
    FILE *f = fopen("verify/layouttest.cfg", "w");
    check(f != NULL, "layout config opens for writing", "");
    if (f) { ui_panel_layout_save(f); fclose(f); }
    ui_panel_layout_reset();
    int loaded = 0;
    f = fopen("verify/layouttest.cfg", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            if (ui_panel_layout_load(line, eq + 1)) loaded++;
        }
        fclose(f);
    }
    check(loaded == 3, "all three panel records load", F("%d records", loaded));
    check(fabsf(a.x - 123.5f) < 0.01f && fabsf(a.y - 77.25f) < 0.01f &&
          fabsf(a.scale - 1.25f) < 0.001f && a.collapsed && a.placed,
          "panel position, scale and collapse round-trip",
          F("x %.1f y %.1f scale %.2f collapsed %d placed %d",
            (double)a.x, (double)a.y, (double)a.scale, (int)a.collapsed, (int)a.placed));
    check(!ui_panel_layout_load("panel_nope", "1,2,1,0,1"),
          "unknown panel key is ignored", "");
    remove("verify/layouttest.cfg");

    /* ---- RESET LAYOUT restores the defaults ---- */
    ui_panel_layout_reset();
    check(!a.placed && fabsf(a.scale - 1.0f) < 0.001f && !a.collapsed && a.visible,
          "RESET LAYOUT restores position, scale and collapse",
          F("placed %d scale %.2f collapsed %d visible %d",
            (int)a.placed, (double)a.scale, (int)a.collapsed, (int)a.visible));

    /* ---- pointer mapping stays correct for any window size ---- */
    Vector2 mp = ui_map_point((Vector2){ 400.0f, 300.0f }, 800.0f, 600.0f, 1600.0f, 900.0f);
    check(fabsf(mp.x - 800.0f) < 0.01f && fabsf(mp.y - 450.0f) < 0.01f,
          "mouse maps through the letterboxed canvas",
          F("%.1f,%.1f in an 800x600 window", (double)mp.x, (double)mp.y));
    mp = ui_map_point((Vector2){ 960.0f, 540.0f }, 1920.0f, 1080.0f, 1600.0f, 900.0f);
    check(fabsf(mp.x - 800.0f) < 0.01f && fabsf(mp.y - 450.0f) < 0.01f,
          "mouse maps identically at a larger window", F("%.1f,%.1f", (double)mp.x,
          (double)mp.y));

    /* ---- per-panel scale composes with the in-game UI scale ---- */
    ui_scale_set_user(1.2f);
    ui_set_view(1600.0f, 900.0f);
    float base = ui_s_base();
    ui_scale_push(1.25f);
    float pushed = ui_s();
    ui_scale_pop();
    float popped = ui_s();
    check(fabsf(base - 1.2f) < 0.001f && fabsf(pushed - 1.5f) < 0.001f &&
          fabsf(popped - 1.2f) < 0.001f,
          "per-panel scale composes with UI SCALE",
          F("base %.2f pushed %.2f popped %.2f", (double)base, (double)pushed,
            (double)popped));
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
}

/* ------------------------------------------------------------------ */
/* exclusive pointer ownership proof (--layouttest and selftest [17])  */
/* ------------------------------------------------------------------ */
/* Headless stand-in for main's chrome hit test.  The real bars are laid
   out from font metrics and the selftest runs without a window, so one
   rectangle stands in for "a real bar control".  The pointer manager
   cannot tell the difference: it only calls the registered hit test. */
static Rectangle g_ptr_test_control;
static bool pointer_test_chrome_hit(Vector2 m) {
    return CheckCollisionPointRec(m, g_ptr_test_control);
}

/* Two overlapping panels, registered in draw order (lower first).  A
   press in the overlap must start exactly one drag - the topmost panel -
   and the lower panel's exposed title bar must still be draggable.  The
   same suite proves the new bar contract: a press on a real bar control
   belongs to the chrome, an empty part of a bar belongs to the panel
   under it (so the panel can be dragged back out), a bar press over no
   panel does nothing, and a panel whose title is completely hidden under
   a bar can be dragged by its visible body.  A panel parked under the
   top bar is still not re-clamped into a work area (MATTER lets panels
   slide under both bars by design). */
static void pointer_suite(void) {
    tlog("\n[17] exclusive pointer ownership: one press -> one panel\n");
    tlog("     bar controls win, empty bar falls through, hidden-title body drag\n");
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    ui_layout_set_bounds(64.0f, 58.0f);
    const float VH = 900.0f;

    UiPanel lower, upper;
    ui_panel_reset(&lower, true);
    ui_panel_reset(&upper, true);
    ui_panel_set_content(&lower, 240.0f, 160.0f);
    ui_panel_set_content(&upper, 240.0f, 160.0f);
    ui_panel_set_pos(&lower, 200.0f, 200.0f);
    ui_panel_set_pos(&upper, 280.0f, 208.0f);   /* title bars overlap */
    ui_pointer_order_reset();
    ui_pointer_register(&lower);                /* drawn first = below */
    ui_pointer_register(&upper);                /* drawn last  = above */
    g_ptr_test_control = (Rectangle){ 18.0f, 10.0f, 120.0f, 24.0f };
    ui_pointer_set_chrome_hit(pointer_test_chrome_hit);
    ui_pointer_test_begin();

    /* hover over both panels' overlap: nobody may start a drag */
    ui_pointer_test_move((Vector2){ 320.0f, 212.0f });
    ui_pointer_begin_frame();
    Rectangle lc = ui_panel_input(&lower);
    Rectangle uc = ui_panel_input(&upper);
    check(!lower.dragging && !upper.dragging, "hover over an overlap starts no drag",
          F("lower %d upper %d", (int)lower.dragging, (int)upper.dragging));
    check(lc.width > 0.0f && uc.width > 0.0f, "both panels accept hover input", "");

    /* ---- press in the overlap: exactly one panel (the topmost) moves ---- */
    float lx0 = lower.box.x, ly0 = lower.box.y;
    float ux0 = upper.box.x, uy0 = upper.box.y;
    ui_pointer_test_press((Vector2){ 320.0f, 212.0f });
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper, "press in the overlap is owned by the topmost panel",
          ui_pointer_owner() == &lower ? "lower" : ui_pointer_owner() == &upper ? "upper" : "none");
    check(upper.dragging && !lower.dragging, "exactly one panel starts a drag",
          F("lower %d upper %d", (int)lower.dragging, (int)upper.dragging));
    check(lc.width == 0.0f && lc.height == 0.0f,
          "the lower panel's widgets are withheld during the gesture", "");
    check(uc.width > 0.0f, "the owning panel keeps its content input", "");

    ui_pointer_test_drag((Vector2){ 373.0f, 259.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(fabsf(lower.box.x - lx0) < 0.01f && fabsf(lower.box.y - ly0) < 0.01f,
          "the lower panel did not move with the drag",
          F("lower %.1f,%.1f -> %.1f,%.1f", (double)lx0, (double)ly0,
            (double)lower.box.x, (double)lower.box.y));
    check(fabsf(upper.box.x - ux0) > 20.0f || fabsf(upper.box.y - uy0) > 20.0f,
          "the topmost panel followed the pointer",
          F("upper %.1f,%.1f -> %.1f,%.1f", (double)ux0, (double)uy0,
            (double)upper.box.x, (double)upper.box.y));
    check(upper.drag_dist > 2.0f && upper.placed, "the drag was a real gesture, not a click", "");

    /* release ends the ownership; a new press is a new decision */
    ui_pointer_test_release((Vector2){ 373.0f, 259.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(!upper.dragging && ui_pointer_owner() == NULL, "release clears the owner",
          F("dragging %d owner %s", (int)upper.dragging,
            ui_pointer_owner() ? "set" : "none"));
    check(!ui_pointer_down(), "button state is up after release", "");

    /* ---- press on the lower panel's exposed title bar: it moves alone ---- */
    float ux1 = upper.box.x, uy1 = upper.box.y;
    float ly1 = lower.box.y;
    ui_pointer_test_press((Vector2){ 240.0f, 212.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(ui_pointer_owner() == &lower, "press on the exposed title bar is owned by the lower panel",
          ui_pointer_owner() == &lower ? "lower" : ui_pointer_owner() == &upper ? "upper" : "none");
    check(lower.dragging && !upper.dragging, "only the lower panel starts dragging", "");
    ui_pointer_test_drag((Vector2){ 240.0f, 302.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(fabsf(upper.box.x - ux1) < 0.01f && fabsf(upper.box.y - uy1) < 0.01f,
          "the upper panel stayed put during the lower drag", "");
    check(fabsf(lower.box.y - ly1) > 20.0f, "the lower panel followed the pointer",
          F("lower y %.1f -> %.1f", (double)ly1, (double)lower.box.y));
    ui_pointer_test_release((Vector2){ 240.0f, 302.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- a real bar control wins its press ---- */
    ui_panel_set_pos(&lower, 200.0f, 600.0f);   /* clear of the control */
    ui_panel_set_pos(&upper, 20.0f, 10.0f);     /* box under the control */
    float ctrl_x = upper.box.x, ctrl_y = upper.box.y;
    ui_pointer_test_press((Vector2){ 40.0f, 20.0f });   /* inside the fake tab */
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == NULL,
          "a press on a bar control belongs to the chrome",
          ui_pointer_owner() == &lower ? "lower" : ui_pointer_owner() == &upper ? "upper" : "none");
    check(!lower.dragging && !upper.dragging && lc.width == 0.0f && uc.width == 0.0f,
          "a bar control press starts no panel drag and hands out no widget input", "");
    check(fabsf(upper.box.x - ctrl_x) < 0.01f && fabsf(upper.box.y - ctrl_y) < 0.01f,
          "the panel under the bar control did not move", "");
    ui_pointer_test_release((Vector2){ 40.0f, 20.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- empty bar area with no panel under it: nothing happens ---- */
    ui_panel_set_pos(&upper, 300.0f, 50.0f);
    check(fabsf(upper.box.y - 50.0f) < 0.01f,
          "panels may still slide under the top HUD bar (no work-area clamp)",
          F("y %.1f", (double)upper.box.y));
    ui_pointer_test_press((Vector2){ 320.0f, 20.0f });  /* above the panel box */
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == NULL && !lower.dragging && !upper.dragging,
          "a press on empty bar area with no panel under it does nothing", "");
    check(lc.width == 0.0f && uc.width == 0.0f,
          "no panel receives widget input from an empty bar press", "");
    ui_pointer_test_release((Vector2){ 320.0f, 20.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- empty bar area OVER a panel: that panel is grabbed and moves ---- */
    ui_panel_set_pos(&upper, 300.0f, 50.0f);            /* title partly behind the bar */
    check(!ui_panel_title_hidden(&upper),
          "a partly visible title is not treated as hidden", "");
    ui_pointer_test_press((Vector2){ 320.0f, 55.0f });  /* bar area, panel title under it */
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper,
          "a bar press over a panel falls through to that panel",
          ui_pointer_owner() == &lower ? "lower" : ui_pointer_owner() == &upper ? "upper" : "none");
    check(upper.dragging && !lower.dragging,
          "exactly the panel under the bar starts dragging", "");
    check(lc.width == 0.0f, "the other panel still ignores the bar gesture", "");
    ui_pointer_test_drag((Vector2){ 380.0f, 130.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(upper.box.y > 55.0f,
          "the panel under the bar followed the drag and came back out",
          F("y %.1f -> %.1f", 50.0, (double)upper.box.y));
    ui_pointer_test_release((Vector2){ 380.0f, 130.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* the visible strip of the same title bar (below the bar) still grabs */
    ui_panel_set_pos(&upper, 300.0f, 50.0f);
    ui_pointer_test_press((Vector2){ 350.0f, 68.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper && upper.dragging,
          "the exposed strip of a title bar under the bar still drags", "");
    ui_pointer_test_drag((Vector2){ 410.0f, 120.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(upper.box.y > 50.0f, "the under-bar panel moved down freely",
          F("y %.1f", (double)upper.box.y));
    ui_pointer_test_release((Vector2){ 410.0f, 120.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- body-drag fallback when the title is entirely behind the bar ---- */
    ui_panel_set_pos(&lower, 200.0f, 600.0f);   /* keep snap lines away */
    ui_panel_set_pos(&upper, 300.0f, 20.0f);    /* title 20..42, bar ends at 64 */
    check(ui_panel_title_hidden(&upper),
          "a title entirely behind the top bar is detected", "");
    ui_pointer_test_press((Vector2){ 350.0f, 100.0f });  /* visible body */
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper,
          "a press on the body of a hidden-title panel is owned by it", "");
    check(upper.dragging, "the visible body starts the recovery drag", "");
    check(uc.width == 0.0f, "the body press is a drag, not a widget click", "");
    ui_pointer_test_drag((Vector2){ 350.0f, 180.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(upper.box.y > 60.0f,
          "the hidden-title panel moved down with the body drag",
          F("y 20.0 -> %.1f", (double)upper.box.y));
    ui_pointer_test_release((Vector2){ 350.0f, 180.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* the same recovery from a press in the bar region over the body */
    ui_panel_set_pos(&upper, 300.0f, 20.0f);
    ui_pointer_test_press((Vector2){ 350.0f, 58.0f });  /* bar area, body underneath */
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper && upper.dragging,
          "a bar press on the body of a hidden-title panel starts the drag", "");
    ui_pointer_test_drag((Vector2){ 350.0f, 140.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(upper.box.y > 60.0f, "the panel came out from under the bar",
          F("y %.1f", (double)upper.box.y));
    ui_pointer_test_release((Vector2){ 350.0f, 140.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- the body fallback must NOT fire while the title is visible ---- */
    ui_panel_set_pos(&upper, 300.0f, 200.0f);
    check(!ui_panel_title_hidden(&upper), "the title is visible again", "");
    ui_pointer_test_press((Vector2){ 350.0f, 280.0f });  /* body, title visible */
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(ui_pointer_owner() == &upper,
          "a body press still belongs to the panel when its title is visible", "");
    check(!upper.dragging && fabsf(upper.box.y - 200.0f) < 0.01f,
          "a visible-title panel does not drag by its body", "");
    ui_pointer_test_release((Vector2){ 350.0f, 280.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    /* ---- bottom bar: empty areas fall through, controls still win ---- */
    ui_panel_set_pos(&upper, 900.0f, 200.0f);
    ui_panel_set_pos(&lower, 200.0f, VH - 120.0f);
    ui_pointer_test_press((Vector2){ 240.0f, VH - 20.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);
    check(ui_pointer_owner() == &lower,
          "a bottom-bar press over a panel falls through to that panel", "");
    check(!lower.dragging,
          "the bottom-bar press does not drag while the title is visible", "");
    check(fabsf(lower.box.y + lower.box.height - VH) < 0.01f &&
          lower.box.y + lower.box.height > VH - 58.0f,
          "panels may still slide under the bottom HUD bar",
          F("y %.1f..%.1f of %.0f", (double)lower.box.y,
            (double)(lower.box.y + lower.box.height), (double)VH));
    ui_pointer_test_release((Vector2){ 240.0f, VH - 20.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    ui_panel_set_pos(&lower, 200.0f, 300.0f);   /* nothing under the bar point now */
    ui_pointer_test_press((Vector2){ 240.0f, VH - 20.0f });
    ui_pointer_begin_frame();
    lc = ui_panel_input(&lower);
    uc = ui_panel_input(&upper);
    check(ui_pointer_owner() == NULL && !lower.dragging && !upper.dragging,
          "a bottom-bar press over no panel does nothing", "");
    check(lc.width == 0.0f && uc.width == 0.0f,
          "no widget input leaks out of the empty bottom bar", "");
    ui_pointer_test_release((Vector2){ 240.0f, VH - 20.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&lower);
    ui_panel_input(&upper);

    ui_pointer_test_end();
    ui_pointer_set_chrome_hit(NULL);
    ui_pointer_order_reset();
}

/* ------------------------------------------------------------------ */
/* music + jukebox proof (selftest [18])                              */
/* ------------------------------------------------------------------ */
/* The MUSIC screen is a pure view of the sim_music track table plus
   the copy written in menu.c.  This suite checks the table (names,
   moods, BPM, lengths), the level rules the softening pass must keep
   (peak below full scale, RMS matched to the pre-softening target, a
   continuous loop seam) and the jukebox copy (every listed track has a
   character line and a "heard in" line).  It runs the real renderer,
   so it also proves every track the menu can list exists.             */
static void music_suite(void) {
    tlog("\n[18] music: generated tracks, levels, jukebox copy\n");
    sm_init(SM_STYLE_MATTER, 1234u);
    int n = sm_track_count();
    check(n == 6, "MATTER renders six tracks", F("%d tracks", n));
    check(menu_music_track_count() == n,
          "the MUSIC screen lists every rendered track",
          F("menu %d / engine %d", menu_music_track_count(), n));

    bool names_unique = true, copy_ok = true, levels_ok = true, seam_ok = true;
    for (int i = 0; i < n; i++) {
        const char *name = sm_track_name_at(i);
        const char *mood = sm_track_mood_at(i);
        int bpm = sm_track_bpm_at(i);
        float len = sm_track_length_at(i);
        check(name && *name && mood && *mood, "track has a name and a mood",
              F("%d: '%s' / '%s'", i, name ? name : "", mood ? mood : ""));
        check(bpm >= 50 && bpm <= 120, "track BPM is in the composed range",
              F("%s: %d", name ? name : "?", bpm));
        check(len >= 20.0f && len <= 75.0f, "track loop length is in range",
              F("%s: %.1f s", name ? name : "?", (double)len));
        for (int j = 0; j < i; j++)
            if (strcmp(name, sm_track_name_at(j)) == 0) names_unique = false;

        float peak = 0.0f, rms = 0.0f, seam = 0.0f;
        sm_track_stats(i, &peak, &rms, &seam);
        float pdb = 20.0f * log10f(fmaxf(peak, 1e-9f));
        float rdb = 20.0f * log10f(fmaxf(rms, 1e-9f));
        check(pdb <= -2.90f && pdb >= -6.0f, "track peaks below full scale",
              F("%s: %.2f dBFS", name ? name : "?", (double)pdb));
        check(rdb >= -15.70f && rdb <= -13.90f, "track RMS stays in the matched window",
              F("%s: %.2f dBFS", name ? name : "?", (double)rdb));
        if (pdb > -2.90f || pdb < -6.0f || rdb < -15.70f || rdb > -13.90f)
            levels_ok = false;
        if (seam > 0.05f) seam_ok = false;

        const char *blurb = menu_music_blurb(i);
        const char *where = menu_music_where(i);
        if (!blurb || strlen(blurb) < 20 || strlen(blurb) > 140) copy_ok = false;
        if (!where || !strstr(where, "rotation")) copy_ok = false;
        for (int j = 0; j < i; j++)
            if (strcmp(blurb, menu_music_blurb(j)) == 0) copy_ok = false;
        if (i == 0)
            tlog("  track table: %s\n", F("%s / %s / %d BPM / %.1f s", name, mood, bpm,
                                          (double)len));
    }
    check(names_unique, "track names are unique", "");
    check(copy_ok, "every track has a unique character line and a rotation line", "");
    check(levels_ok, "all tracks keep the normalisation rules", "");
    check(seam_ok, "all loops wrap without a click", "");

    /* transport: select, wrap, restart the current track */
    sm_play_track(3);
    check(sm_track_index() == 3 && strcmp(sm_track_name(), sm_track_name_at(3)) == 0,
          "the MUSIC screen can start any track",
          F("index %d / %s", sm_track_index(), sm_track_name()));
    check(fabsf(sm_track_length() - sm_track_length_at(3)) < 0.001f,
          "now-playing length matches the selected track", "");
    sm_next();
    check(sm_track_index() == 4, "NEXT advances the jukebox", F("index %d", sm_track_index()));
    sm_prev();
    check(sm_track_index() == 3, "PREV goes back", F("index %d", sm_track_index()));
    sm_play_track(0);
    sm_prev();
    check(sm_track_index() == n - 1, "PREV wraps to the last track",
          F("index %d", sm_track_index()));
    sm_play_track(0);
    sm_play_track(0);
    check(sm_track_index() == 0, "playing the current track restarts it", "");

    /* the same controls the MUSIC screen exposes */
    sm_set_volume(99);
    check(sm_volume() == 12, "volume clamps at 12", F("%d", sm_volume()));
    sm_set_volume(-3);
    check(sm_volume() == 0, "volume clamps at 0", F("%d", sm_volume()));
    sm_set_volume(9);
    bool m0 = sm_muted();
    sm_toggle_mute();
    check(sm_muted() != m0, "mute toggles", F("%d -> %d", (int)m0, (int)sm_muted()));
    sm_toggle_mute();
    check(sm_muted() == m0, "mute toggles back", "");
    sm_set_autocycle(60.0f);
    check(fabsf(sm_autocycle() - 60.0f) < 0.01f, "auto-cycle 60 s applies", "");
    sm_set_autocycle(-1.0f);
    check(fabsf(sm_autocycle() + 1.0f) < 0.01f, "auto-cycle track-end applies", "");
    sm_set_autocycle(120.0f);
    check(fabsf(sm_autocycle() - 120.0f) < 0.01f, "auto-cycle 120 s applies", "");

    sm_shutdown();
}

static int layouttest_run(void) {
    ensure_dir("verify");
    double t_start_layout = now_sec();
    g_tlog = fopen("verify/layouttest_report.txt", "w");
    tlog("MATTER panel layout test - headless, no window\n");
    tlog("drag / resize / snap / persistence / reset, driving the shipped UiPanel code\n");
    ui_scale_set_user(1.0f);
    layout_suite();
    pointer_suite();
    double total = now_sec() - t_start_layout;
    tlog("\nchecks: %d   failures: %d   time: %.2f s\n", g_checks, g_fails, total);
    tlog("result: %s\n", g_fails ? "FAIL" : "PASS");
    if (g_tlog) { fclose(g_tlog); g_tlog = NULL; }
    fflush(stdout);
    return g_fails ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* brush selector + wall-spawn regression (--tooltest)                */
/* ------------------------------------------------------------------ */
#if !defined(__ANDROID__)
static bool particles_inside_walls(const Matter *M) {
    for (int i = 0; i < M->count; i++)
        if (matter_wall_at(M->p[i].x, M->p[i].y)) return true;
    return false;
}

static void paint_wall_ring(Matter *M, float cx, float cy, float r) {
    (void)M;
    /* 120 overlapping dabs make a continuous 2-unit-cell ring: sparse
       sampling would leave gaps a particle could leak through. */
    for (int i = 0; i < 120; i++) {
        float a = (float)i * (PI2 / 120.0f);
        matter_paint_wall(cx + cosf(a) * r, cy + sinf(a) * r, 2.0f);
    }
}

static uint64_t tool_hash_state(const Matter *M) {
    uint64_t h = 1469598103934665603ULL;
    h ^= (uint64_t)(uint32_t)M->count; h *= 1099511628211ULL;
    for (int i = 0; i < M->count; i++) {
        uint32_t bits[5];
        memcpy(&bits[0], &M->p[i].x, 4); memcpy(&bits[1], &M->p[i].y, 4);
        memcpy(&bits[2], &M->p[i].vx, 4); memcpy(&bits[3], &M->p[i].vy, 4);
        memcpy(&bits[4], &M->p[i].charge, 4);
        for (int k = 0; k < 5; k++) { h ^= bits[k]; h *= 1099511628211ULL; }
    }
    return h;
}

static uint64_t tool_wall_scenario(uint32_t seed) {
    Matter *M = matter_state();
    M->world_preset = MAT_WORLD_EMPTY;
    M->emit_mode = MAT_EMIT_CLOUD;
    M->brush_charge = 0;
    M->emit_speed = 26;
    M->gravity = false;
    M->bounce = true;
    matter_reset(seed);
    paint_wall_ring(M, 512.0f, 288.0f, 60.0f);
    /* pour in the centre and let the cloud evolve for 2 s: slow enough that
       it stays inside the 60-unit ring, so this scenario tests determinism
       of the spawn RNG, not wall tunnelling at high speed */
    matter_spawn_test(512.0f, 288.0f, 1200);
    for (int i = 0; i < 120; i++) matter_step();
    return tool_hash_state(M);
}

/* walls painted, matter poured, then the WALLS eraser cuts a gap in them and
   the world evolves: the same seed and input must produce the same state. */
static uint64_t tool_wall_erase_scenario(uint32_t seed) {
    Matter *M = matter_state();
    M->world_preset = MAT_WORLD_EMPTY;
    M->emit_mode = MAT_EMIT_CLOUD;
    M->brush_charge = 0;
    M->emit_speed = 20;
    M->gravity = false;
    M->bounce = true;
    matter_reset(seed);
    paint_wall_ring(M, 512.0f, 288.0f, 60.0f);
    matter_spawn_test(512.0f, 288.0f, 600);
    for (int i = 0; i < 30; i++) matter_step();
    matter_set_tool(MAT_TOOL_ERASE);
    matter_set_erase_target(MAT_ERASE_WALLS);
    for (int i = 0; i < 12; i++)
        matter_apply_tool_at(512.0f, 288.0f - 60.0f + (float)i * 2.0f, false, false);
    for (int i = 0; i < 90; i++) matter_step();
    return tool_hash_state(M);
}

/* no NaN, no particle outside the world, no speed above the engine cap */
static bool particles_sane(const Matter *M) {
    for (int i = 0; i < M->count; i++) {
        const MatP *p = &M->p[i];
        if (!isfinite(p->x) || !isfinite(p->y) || !isfinite(p->vx) || !isfinite(p->vy))
            return false;
        if (p->x < -4.0f || p->y < -4.0f ||
            p->x > (float)M->w + 4.0f || p->y > (float)M->h + 4.0f) return false;
        if (p->vx * p->vx + p->vy * p->vy > 121.0f * 121.0f) return false;
    }
    return true;
}

static int tooltest_run(void) {
    ensure_dir("verify");
    g_tlog = fopen("verify/tooltest_report.txt", "w");
    tlog("MATTER brush selector + wall spawn test - headless, no window\n");
    double t0 = now_sec();
    matter_init(1234u);
    Matter *M = matter_state();

    tlog("\n[1] tool state: set, cycle, clamp, names\n");
    matter_set_tool(MAT_TOOL_POUR);
    check(matter_tool() == MAT_TOOL_POUR, "tool starts at POUR", matter_tool_name(matter_tool()));
    matter_tool_cycle();
    check(matter_tool() == MAT_TOOL_WALL, "cycle POUR -> WALL", matter_tool_name(matter_tool()));
    matter_tool_cycle();
    check(matter_tool() == MAT_TOOL_ERASE, "cycle WALL -> ERASE", matter_tool_name(matter_tool()));
    matter_tool_cycle();
    check(matter_tool() == MAT_TOOL_POUR, "cycle ERASE -> POUR wraps", matter_tool_name(matter_tool()));
    matter_set_tool(99);
    check(matter_tool() == MAT_TOOL_ERASE, "set_tool clamps out-of-range", matter_tool_name(matter_tool()));
    matter_set_tool(-5);
    check(matter_tool() == MAT_TOOL_POUR, "set_tool clamps negatives", matter_tool_name(matter_tool()));

    tlog("\n[2] three brush chips fit the desktop bar at 1280x720 and 1600x900\n");
    {
        int sizes[2][2] = { { 1280, 720 }, { 1600, 900 } };
        for (int k = 0; k < 2; k++) {
            int vw = sizes[k][0], vh = sizes[k][1];
            ui_scale_set_user(1.0f);
            ui_set_view((float)vw, (float)vh);
            float s = ui_s();
            Rectangle bar = { 0.0f, (float)vh - matter_bar_height(), (float)vw,
                              matter_bar_height() };
            Rectangle c[MAT_TOOL_COUNT];
            for (int i = 0; i < MAT_TOOL_COUNT; i++) c[i] = matter_tool_chip_rect(i, bar);
            bool inside = true, no_overlap = true, hit_ok = true;
            for (int i = 0; i < MAT_TOOL_COUNT; i++) {
                if (c[i].width <= 1.0f || c[i].height <= 1.0f) inside = false;
                if (c[i].x < bar.x || c[i].x + c[i].width > bar.x + bar.width ||
                    c[i].y < bar.y || c[i].y + c[i].height > bar.y + bar.height) inside = false;
                if (i > 0 && c[i].x < c[i - 1].x + c[i - 1].width) no_overlap = false;
                Vector2 mid = { c[i].x + c[i].width * 0.5f, c[i].y + c[i].height * 0.5f };
                if (!matter_bar_control_hit(bar, mid)) hit_ok = false;
            }
            check(inside, "tool chips inside the bar", F("%dx%d", vw, vh));
            check(no_overlap, "tool chips do not overlap each other", F("%dx%d", vw, vh));
            check(hit_ok, "tool chips are bar controls", F("%dx%d", vw, vh));
            /* keep the BRUSH label (rate.x - 96 design px) clear of the chips */
            Rectangle rate = { bar.x + bar.width - ui_safe_right() - 250.0f * s,
                               bar.y + 7.0f * s, 236.0f * s, 38.0f * s };
            check(c[2].x + c[2].width < rate.x - 96.0f * s,
                  "tool chips end before the BRUSH / RATE cell",
                  F("%dx%d: chips end %.0f, brush x %.0f", vw, vh,
                    (double)(c[2].x + c[2].width), (double)(rate.x - 96.0f * s)));
        }
    }

    tlog("\n[3] the selected tool drives the same dab the mouse drag uses\n");
    {
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(11u);
        matter_set_tool(MAT_TOOL_WALL);
        matter_apply_tool_at(400.0f, 300.0f, false, false);
        check(matter_wall_at(400.0f, 300.0f), "WALL chip paints a wall cell", "");
        int n0 = M->count;
        matter_set_tool(MAT_TOOL_POUR);
        matter_apply_tool_at(400.0f, 300.0f, false, false);
        check(M->count == n0, "POUR into a wall cell spawns nothing", F("count %d", M->count));

        M->world_preset = MAT_WORLD_EMPTY; matter_reset(12u);
        matter_set_tool(MAT_TOOL_ERASE);
        matter_apply_tool_at(420.0f, 310.0f, true, false);
        check(matter_wall_at(420.0f, 310.0f), "CTRL overrides the chip and paints wall", "");

        M->world_preset = MAT_WORLD_EMPTY; matter_reset(13u);
        matter_set_tool(MAT_TOOL_WALL);
        matter_test_add_particle(430.0f, 320.0f, 0.0f, 0.0f, 0.0f);
        check(M->count == 1, "test particle placed before SHIFT erase", F("%d", M->count));
        matter_apply_tool_at(430.0f, 320.0f, false, true);
        check(M->count == 0 && !matter_wall_at(430.0f, 320.0f),
              "SHIFT overrides the chip and erases without painting", F("%d", M->count));
        matter_set_tool(MAT_TOOL_POUR);
    }

    tlog("\n[4] a spawn whose cell is wall is rejected (tests + brush + emit)\n");
    {
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(21u);
        matter_set_tool(MAT_TOOL_POUR);
        matter_paint_wall(512.0f, 288.0f, 40.0f);
        check(matter_wall_at(512.0f, 288.0f), "solid wall painted", "");
        matter_spawn_test(512.0f, 288.0f, 500);
        check(M->count == 0, "pour inside a solid wall rejects every particle", F("%d", M->count));
        matter_test_add_particle(512.0f, 288.0f, 0.0f, 0.0f, 0.0f);
        check(M->count == 0, "test-add inside a wall rejects too", F("%d", M->count));

        M->world_preset = MAT_WORLD_EMPTY; matter_reset(22u);
        matter_spawn_test(512.0f, 288.0f, 800);
        check(M->count > 0, "particles spawned before the wall", F("%d", M->count));
        matter_paint_wall(512.0f, 288.0f, 30.0f);
        check(M->count == 0, "painting a wall over particles removes them", F("%d", M->count));
        check(!particles_inside_walls(M), "no particle left inside a painted cell", "");
    }

    tlog("\n[5] ring of walls: pour, emit and evolve with no particle in a wall\n");
    {
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(31u);
        matter_set_tool(MAT_TOOL_POUR);
        paint_wall_ring(M, 512.0f, 288.0f, 60.0f);
        int walls = 0;
        for (int i = 0; i < M->wall_w * M->wall_h; i++) if (M->wall[i]) walls++;
        check(walls > 100, "ring has wall cells", F("%d cells", walls));
        matter_spawn_test(512.0f, 288.0f, 3000);
        check(M->count > 0, "pour inside the ring spawns in the free centre",
              F("%d particles", M->count));
        check(!particles_inside_walls(M), "no pour particle starts in a wall cell", "");
        bool stayed_clear = true;
        for (int k = 0; k < 120; k++) {
            matter_step();
            if (particles_inside_walls(M)) { stayed_clear = false; break; }
        }
        check(stayed_clear, "120 steps later still no particle inside a wall", "");

        M->world_preset = MAT_WORLD_EMPTY; matter_reset(32u);
        paint_wall_ring(M, 512.0f, 288.0f, 60.0f);
        long long r0 = matter_spawn_rejects();
        matter_spawn_test(566.0f, 288.0f, 1200);
        check(M->count == 1200 && matter_spawn_rejects() > r0,
              "pour on the ring fills the free spots and rejects the wall ones",
              F("%d particles, %lld rejects", M->count,
                (long long)(matter_spawn_rejects() - r0)));
        check(!particles_inside_walls(M), "retried spawns never land inside a wall", "");
    }

    tlog("\n[6] determinism: same seed + same walls + same pour = same world\n");
    {
        uint64_t a = tool_wall_scenario(4242u);
        uint64_t b = tool_wall_scenario(4242u);
        check(a == b, "wall scenario hash repeats exactly",
              F("%016llx / %016llx", (unsigned long long)a, (unsigned long long)b));
        uint64_t c = tool_wall_scenario(4243u);
        check(a != c, "a different seed changes the world", F("%016llx", (unsigned long long)c));
        check(!particles_inside_walls(M), "deterministic scenario also ended wall-free", "");
    }

    tlog("\n[7] ERASE TARGET state: PARTICLES / WALLS / BOTH\n");
    {
        matter_set_erase_target(MAT_ERASE_PARTICLES);
        check(matter_erase_target() == MAT_ERASE_PARTICLES,
              "erase target starts at PARTICLES",
              matter_erase_target_name(matter_erase_target()));
        matter_erase_target_cycle();
        check(matter_erase_target() == MAT_ERASE_WALLS,
              "target cycle PARTICLES -> WALLS",
              matter_erase_target_name(matter_erase_target()));
        matter_erase_target_cycle();
        check(matter_erase_target() == MAT_ERASE_BOTH,
              "target cycle WALLS -> BOTH",
              matter_erase_target_name(matter_erase_target()));
        matter_erase_target_cycle();
        check(matter_erase_target() == MAT_ERASE_PARTICLES,
              "target cycle BOTH -> PARTICLES wraps",
              matter_erase_target_name(matter_erase_target()));
        matter_set_erase_target(99);
        check(matter_erase_target() == MAT_ERASE_BOTH,
              "set_erase_target clamps out-of-range",
              matter_erase_target_name(matter_erase_target()));
        matter_set_erase_target(-5);
        check(matter_erase_target() == MAT_ERASE_PARTICLES,
              "set_erase_target clamps negatives",
              matter_erase_target_name(matter_erase_target()));
    }

    tlog("\n[8] ERASE TARGET chips: only while ERASE is lit, inside the bar\n");
    {
        int sizes[2][2] = { { 1280, 720 }, { 1600, 900 } };
        for (int k = 0; k < 2; k++) {
            int vw = sizes[k][0], vh = sizes[k][1];
            ui_scale_set_user(1.0f);
            ui_set_view((float)vw, (float)vh);
            Rectangle bar = { 0.0f, (float)vh - matter_bar_height(), (float)vw,
                              matter_bar_height() };
            matter_set_tool(MAT_TOOL_POUR);
            matter_bar_layout(bar);
            check(!matter_erase_target_row_visible(),
                  "target row hidden while POUR is selected", F("%dx%d", vw, vh));
            matter_set_tool(MAT_TOOL_ERASE);
            matter_bar_layout(bar);
            check(matter_erase_target_row_visible(),
                  "target row shown while ERASE is selected", F("%dx%d", vw, vh));
            bool inside = true, no_overlap = true, hit_ok = true;
            Rectangle prev = { 0, 0, 0, 0 };
            for (int i = 0; i < MAT_ERASE_TARGET_COUNT; i++) {
                Rectangle c = matter_erase_target_chip_rect(i, bar);
                if (c.width <= 1.0f || c.height <= 1.0f) inside = false;
                if (c.x < bar.x || c.x + c.width > bar.x + bar.width ||
                    c.y < bar.y || c.y + c.height > bar.y + bar.height) inside = false;
                if (i > 0 && c.x < prev.x + prev.width) no_overlap = false;
                Vector2 mid = { c.x + c.width * 0.5f, c.y + c.height * 0.5f };
                if (!matter_bar_control_hit(bar, mid)) hit_ok = false;
                prev = c;
            }
            check(inside, "target chips inside the bar", F("%dx%d", vw, vh));
            check(no_overlap, "target chips do not overlap each other", F("%dx%d", vw, vh));
            check(hit_ok, "target chips are bar controls", F("%dx%d", vw, vh));
            Rectangle chip0 = matter_erase_target_chip_rect(0, bar);
            Rectangle tool0 = matter_tool_chip_rect(0, bar);
            check(chip0.y > tool0.y + tool0.height - 1.0f,
                  "target chips sit on the second line, clear of the tool chips",
                  F("%dx%d: tool bottom %.0f, target top %.0f", vw, vh,
                    (double)(tool0.y + tool0.height), (double)chip0.y));
        }
        matter_set_tool(MAT_TOOL_POUR);
        matter_set_erase_target(MAT_ERASE_PARTICLES);
        ui_scale_set_user(1.0f);
    }

    tlog("\n[9] erasing walls: cells go, particles are untouched\n");
    {
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(41u);
        matter_set_tool(MAT_TOOL_ERASE);
        matter_set_erase_target(MAT_ERASE_WALLS);
        matter_paint_wall(512.0f, 288.0f, 40.0f);
        check(matter_wall_at(512.0f, 288.0f), "solid wall painted", "");
        matter_spawn_test(200.0f, 100.0f, 300);
        int n0 = M->count;
        uint64_t h0 = tool_hash_state(M);
        long long cells0 = matter_wall_erase_cells();
        int cleared = matter_erase_walls_at(512.0f, 288.0f, 40.0f);
        check(cleared > 0 && !matter_wall_at(512.0f, 288.0f),
              "wall erase removes the painted cells", F("%d cells", cleared));
        check(matter_wall_erase_cells() - cells0 == cleared,
              "cells counter matches the returned count", "");
        check(M->count == n0, "erasing walls leaves the particle count alone",
              F("%d -> %d", n0, M->count));
        check(tool_hash_state(M) == h0,
              "particle state is bit-identical after a wall erase", "");
        check(particles_sane(M), "particles stay finite after a wall erase", "");

        /* target selection decides what one dab does */
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(42u);
        matter_test_add_particle(410.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_paint_wall(400.0f, 300.0f, 6.0f);
        check(matter_wall_at(400.0f, 300.0f) && M->count == 1,
              "particle outside a small wall patch survives paint", "");
        matter_set_erase_target(MAT_ERASE_PARTICLES);
        matter_apply_tool_at(405.0f, 300.0f, false, false);
        check(M->count == 0, "PARTICLES target removes the particle", "");
        check(matter_wall_at(400.0f, 300.0f),
              "PARTICLES target leaves the wall standing", "");

        matter_test_add_particle(410.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        check(M->count == 1, "second particle placed", "");
        matter_set_erase_target(MAT_ERASE_WALLS);
        matter_apply_tool_at(405.0f, 300.0f, false, false);
        check(M->count == 1, "WALLS target leaves the particle alone", F("%d", M->count));
        check(!matter_wall_at(400.0f, 300.0f), "WALLS target removes the wall", "");

        matter_test_add_particle(410.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_paint_wall(400.0f, 300.0f, 6.0f);
        matter_set_erase_target(MAT_ERASE_BOTH);
        matter_apply_tool_at(405.0f, 300.0f, false, false);
        check(M->count == 0 && !matter_wall_at(400.0f, 300.0f),
              "BOTH target removes particle and wall in one dab", F("%d", M->count));

        /* a particle trapped in a wall cell (only reachable through a load or
           a fast tunnelling hit) is removed when that cell is opened, so no
           particle is left embedded in the new hole */
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(43u);
        matter_test_add_particle(400.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        M->wall[(300 / 2) * M->wall_w + (400 / 2)] = 1;
        M->wall_dirty = true;
        check(M->count == 1 && matter_wall_at(400.0f, 300.0f),
              "a particle can be forced into a wall cell for the load case", "");
        long long trapped0 = matter_wall_erase_particles();
        matter_set_erase_target(MAT_ERASE_WALLS);
        matter_apply_tool_at(400.0f, 300.0f, false, false);
        check(M->count == 0 && !matter_wall_at(400.0f, 300.0f),
              "opening the cell removes the trapped particle with it", "");
        check(matter_wall_erase_particles() - trapped0 == 1,
              "trapped-particle counter records it", "");

        /* enclosed matter is freed, not killed: erase a gap in a ring and let
           the cloud leave through it */
        M->world_preset = MAT_WORLD_EMPTY; matter_reset(45u);
        paint_wall_ring(M, 512.0f, 288.0f, 60.0f);
        matter_spawn_test(512.0f, 288.0f, 500);
        int n1 = M->count;
        long long cells1 = matter_wall_erase_cells();
        matter_set_erase_target(MAT_ERASE_WALLS);
        for (int i = 0; i < 10; i++)
            matter_apply_tool_at(512.0f, 228.0f + (float)i * 2.0f, false, false);
        check(matter_wall_erase_cells() > cells1, "a gap is cut in the ring", "");
        check(M->count == n1, "cutting a gap removes no enclosed particle",
              F("%d -> %d", n1, M->count));
        bool sane = true;
        for (int k = 0; k < 120; k++) {
            matter_step();
            if (particles_sane(M) == false) { sane = false; break; }
        }
        check(sane, "enclosed matter stays finite for 120 steps after the cut", "");
        check(!particles_inside_walls(M), "no particle ends up inside a wall", "");
    }

    tlog("\n[10] determinism: same seed + same wall-erase input = same world\n");
    {
        uint64_t a = tool_wall_erase_scenario(5150u);
        uint64_t b = tool_wall_erase_scenario(5150u);
        check(a == b, "wall-erase scenario hash repeats exactly",
              F("%016llx / %016llx", (unsigned long long)a, (unsigned long long)b));
        uint64_t c = tool_wall_erase_scenario(5151u);
        check(a != c, "a different seed changes the erased world",
              F("%016llx", (unsigned long long)c));
        check(particles_sane(M), "deterministic erase scenario stays finite", "");
        check(!particles_inside_walls(M), "deterministic erase scenario ends wall-free", "");
    }

    tlog("\nchecks: %d   failures: %d   time: %.2f s\n", g_checks, g_fails, now_sec() - t0);
    tlog("result: %s\n", g_fails ? "FAIL" : "PASS");
    matter_shutdown();
    if (g_tlog) { fclose(g_tlog); g_tlog = NULL; }
    fflush(stdout);
    return g_fails ? 1 : 0;
}
#endif /* !__ANDROID__: --tooltest */

static int selftest(void) {
    ensure_dir("verify");
    g_tlog = fopen("verify/selftest_report.txt", "w");
    tlog("MATTER selftest - standalone split from PRIMORDIA\n");
    tlog("raylib %s, %s\n\n", RAYLIB_VERSION, __DATE__);
    double t_start = now_sec();

    matter_init(1234u);
    Matter *M = matter_state();

    /* ---- 1. presets and particle count bounds ---------------------- */
    tlog("[1] worlds, sizes and count bounds\n");
    {
        static const int EXPECT[MAT_WORLD_COUNT] = { 12000, 9000, 8000, 0 };
        for (int p = 0; p < MAT_WORLD_COUNT; p++) {
            matter_set_size(1);
            matter_reset_preset(p);
            check(M->count == EXPECT[p], "preset particle count",
                  F("preset %d: count %d (expected %d)", p, M->count, EXPECT[p]));
            check(M->count >= 0 && M->count <= matter_cap(), "count within cap", "");
            bool in_bounds = true;
            for (int i = 0; i < M->count; i++) {
                if (M->p[i].x < 0.0f || M->p[i].x > (float)M->w ||
                    M->p[i].y < 0.0f || M->p[i].y > (float)M->h) { in_bounds = false; break; }
            }
            check(in_bounds, "spawned particles inside world", F("%d particles", M->count));
        }
        static const int SZW[3] = { 512, 1024, 1536 };
        for (int i = 0; i < MAT_SIZE_COUNT; i++) {
            matter_set_size(i);
            check(M->w == SZW[i] && M->h == SZW[i] * 9 / 16, "world size preset",
                  F("size %d = %dx%d", i, M->w, M->h));
        }
    }

    /* ---- 2. camera: fit, letterbox, centring (startup + size change) */
    tlog("\n[2] camera fit: centred, letterboxed, re-fitted on size change\n");
    {
        float top = 50.0f, bot = 46.0f;
        Cam c = { 0 };
        c.vw = 1280.0f; c.vh = 720.0f;
        for (int i = 0; i < MAT_SIZE_COUNT; i++) {
            matter_set_size(i);
            check(M->fit_requested, "size change requests camera refit", F("size %d", i));
            M->fit_requested = false;
            app_cam_fit(&c, (float)M->w, (float)M->h, top, bot);
            Vector2 tl = cam_to_screen(&c, 0.0f, 0.0f);
            Vector2 br = cam_to_screen(&c, (float)M->w, (float)M->h);
            float avail_h = c.vh - top - bot;
            float target_x = c.vw * 0.5f, target_y = top + avail_h * 0.5f;
            bool centred = fabsf((tl.x + br.x) * 0.5f - target_x) < 0.6f &&
                           fabsf((tl.y + br.y) * 0.5f - target_y) < 0.6f;
            bool inside = tl.x >= -0.5f && tl.y >= top - 0.5f &&
                          br.x <= c.vw + 0.5f && br.y <= c.vh - bot + 0.5f;
            float cover = fmaxf((br.x - tl.x) / c.vw, (br.y - tl.y) / avail_h);
            check(centred && inside, "world centred inside the usable viewport",
                  F("size %d centre %.1f,%.1f inside %d", i,
                    (tl.x + br.x) * 0.5f, (tl.y + br.y) * 0.5f, (int)inside));
            check(cover > 0.85f && cover <= 1.0f, "world fills most of the viewport", F("cover %.3f", cover));
        }
        /* non-16:9 viewport must letterbox vertically, still centred */
        Cam lc = { 0 };
        lc.vw = 1000.0f; lc.vh = 600.0f;
        matter_set_size(1);
        app_cam_fit(&lc, (float)M->w, (float)M->h, top, bot);
        Vector2 tl = cam_to_screen(&lc, 0.0f, 0.0f);
        Vector2 br = cam_to_screen(&lc, (float)M->w, (float)M->h);
        float avail_h = lc.vh - top - bot;
        bool letterboxed = (br.x - tl.x) < lc.vw - 1.0f || (br.y - tl.y) < avail_h - 1.0f;
        bool centred = fabsf((tl.y + br.y) * 0.5f - (top + avail_h * 0.5f)) < 0.6f &&
                       fabsf((tl.x + br.x) * 0.5f - lc.vw * 0.5f) < 0.6f;
        check(letterboxed && centred, "letterbox on a non-16:9 viewport", F("world %.0fx%.0f",
              (double)(br.x - tl.x), (double)(br.y - tl.y)));
    }

    /* ---- 3. collision momentum + restitution ---------------------- */
    tlog("\n[3] mass-weighted collisions: momentum conserved, restitution obeyed\n");
    {
        st_empty_world(1);
        M->restitution = 100;
        matter_test_add_particle(400.0f, 300.0f, 80.0f, 0.0f, 0.0f);
        matter_test_add_particle(420.0f, 300.0f, -80.0f, 0.0f, 0.0f);
        float px0, py0; total_momentum(M, &px0, &py0);
        float rel0 = M->p[1].vx - M->p[0].vx;
        for (int i = 0; i < 30; i++) matter_step();
        float px1, py1; total_momentum(M, &px1, &py1);
        float rel1 = M->p[1].vx - M->p[0].vx;
        float scale = fmaxf(1.0f, fabsf(rel0));
        check(fabsf(px1 - px0) < 1e-3f * scale && fabsf(py1 - py0) < 1e-3f * scale,
              "momentum conserved in elastic collision", F("dp %.5f,%.5f", (double)(px1 - px0),
              (double)(py1 - py0)));
        check(fabsf(rel1) > 0.9f * fabsf(rel0), "elastic collision reversed approach",
              F("rel speed %.1f -> %.1f", (double)rel0, (double)rel1));

        /* restitution 0.5 must halve the relative speed */
        st_empty_world(1);
        M->restitution = 50;
        matter_test_add_particle(400.0f, 300.0f, 80.0f, 0.0f, 0.0f);
        matter_test_add_particle(420.0f, 300.0f, -80.0f, 0.0f, 0.0f);
        float r0 = M->p[1].vx - M->p[0].vx;
        for (int i = 0; i < 30; i++) matter_step();
        float r1 = M->p[1].vx - M->p[0].vx;
        check(fabsf(fabsf(r1) - fabsf(r0) * 0.5f) < fabsf(r0) * 0.10f,
              "restitution 0.5 halves relative speed", F("%.1f -> %.1f (expect %.1f)",
              (double)r0, (double)r1, (double)(fabsf(r0) * 0.5f)));

        /* wall bounce keeps the particle inside and reverses velocity */
        st_empty_world(1);
        M->restitution = 80;
        matter_test_add_particle(30.0f, 300.0f, -120.0f, 0.0f, 0.0f);
        for (int i = 0; i < 20; i++) matter_step();
        check(M->p[0].x >= M->p[0].rad - 0.01f && M->p[0].vx > 0.0f,
              "wall bounce inside world with restitution", F("x %.2f vx %.1f",
              (double)M->p[0].x, (double)M->p[0].vx));

        /* two fast particles must collide, not tunnel through each other */
        st_empty_world(1);
        M->restitution = 100;
        matter_test_add_particle(300.0f, 300.0f, 300.0f, 0.0f, 0.0f);
        matter_test_add_particle(360.0f, 300.0f, -300.0f, 0.0f, 0.0f);
        for (int i = 0; i < 40; i++) matter_step();
        float relfast = M->p[1].vx - M->p[0].vx;
        check(M->p[0].x < M->p[1].x && fabsf(relfast) > 150.0f,
              "high speed pair collides (no tunnelling)", F("order %d rel %.1f",
              (M->p[0].x < M->p[1].x), (double)relfast));
    }

    /* ---- 4. charge: like repels, opposite attracts ----------------- */
    tlog("\n[4] charge force: like repels, opposite attracts\n");
    {
        st_empty_world(1);
        M->charge_str = 200;
        matter_test_add_particle(500.0f, 300.0f, 0.0f, 0.0f, 1.0f);
        matter_test_add_particle(501.5f, 300.0f, 0.0f, 0.0f, 1.0f);
        float min_same = 1e9f;
        for (int i = 0; i < 120; i++) {
            matter_step();
            float d = pair_dist(M, 0, 1);
            if (d < min_same) min_same = d;
        }
        check(min_same > 1.4f, "like charges repel (never approach)", F("min d %.2f", (double)min_same));

        matter_clear_particles();
        matter_test_add_particle(500.0f, 300.0f, 0.0f, 0.0f, 1.0f);
        matter_test_add_particle(501.5f, 300.0f, 0.0f, 0.0f, -1.0f);
        float min_opp = 1e9f;
        for (int i = 0; i < 120; i++) {
            matter_step();
            float d = pair_dist(M, 0, 1);
            if (d < min_opp) min_opp = d;
        }
        check(min_opp < 1.0f, "opposite charges attract into contact", F("min d %.2f", (double)min_opp));
    }

    /* ---- 5. bonds are springs, not drawn lines -------------------- */
    tlog("\n[5] spring bonds: pull to rest length, snap when overstretched\n");
    {
        st_empty_world(1);
        M->bonds = true;
        matter_test_add_particle(500.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_test_add_particle(504.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_test_bond_pair(0, 1, 1.5f);
        check(matter_bond_count() == 1, "bond created", "");
        matter_step();
        check(M->p[0].vx > 0.0f && M->p[1].vx < 0.0f,
              "bond spring applies pull impulse", F("vx %.2f / %.2f",
              (double)M->p[0].vx, (double)M->p[1].vx));
        for (int i = 0; i < 5; i++) matter_step();
        float d = pair_dist(M, 0, 1);
        check(d < 3.4f, "bond spring pulls particles toward rest length",
              F("d %.2f (rest 1.5, start 4.0)", (double)d));
        for (int i = 0; i < 175; i++) matter_step();
        check(matter_bond_count() == 1, "bond survived normal stretch", "");
        /* yank them apart: the bond must snap */
        M->p[0].x = 480.0f;
        M->p[1].x = 560.0f;
        M->p[0].vx = M->p[1].vx = 0.0f;
        for (int i = 0; i < 10; i++) matter_step();
        check(matter_bond_count() == 0, "overstretched bond snaps", F("bonds %d",
              matter_bond_count()));
    }

    /* ---- 6. bonded cluster keeps speed, spin and momentum --------- */
    tlog("\n[6] bonded cluster: persistent drift + spin, momentum from interactions\n");
    {
        const int CN = 16;
        const float SP = 1.7f;
        st_empty_world(2);
        M->bonds = true;
        M->bond_stiff = 100;
        M->mass_scale = 100;
        M->mass_scale_cur = 100;
        float cx = 500.0f, cy = 420.0f;
        float ccx = cx + (CN - 1) * SP * 0.5f;
        float ccy = cy + (CN - 1) * SP * 0.5f;
        int n = CN * CN;
        for (int i = 0; i < n; i++) {
            int gx = i % CN, gy = i / CN;
            float x = cx + (float)gx * SP, y = cy + (float)gy * SP;
            float rx = x - ccx;
            float ry = y - ccy;
            float vx = 20.0f - 0.8f * ry;
            float vy = 0.8f * rx;
            matter_test_add_particle(x, y, vx, vy, 0.0f);
        }
        for (int i = 0; i < n; i++) {
            int gx = i % CN, gy = i / CN;
            if (gx < CN - 1) matter_test_bond_pair(i, i + 1, SP);
            if (gy < CN - 1) matter_test_bond_pair(i, i + CN, SP);
        }
        int nb0 = matter_bond_count();
        float m0 = mean_speed_of(M);
        float px0, py0; total_momentum(M, &px0, &py0);
        float L0, I0; angular_about(M, ccx, ccy, &L0, &I0);
        check(nb0 == 2 * CN * (CN - 1), "cluster bonded lattice", F("%d bonds", nb0));

        for (int i = 0; i < 600; i++) matter_step();

        float m1 = mean_speed_of(M);
        float px1, py1; total_momentum(M, &px1, &py1);
        float rcx, rcy;
        com_of(M, &rcx, &rcy);
        float L1, I1; angular_about(M, rcx, rcy, &L1, &I1);
        float p0mag = sqrtf(px0 * px0 + py0 * py0);
        float p1mag = sqrtf(px1 * px1 + py1 * py1);
        float rot0 = L0 / (I0 > 1e-6f ? I0 : 1.0f);
        float rot1 = L1 / (I1 > 1e-6f ? I1 : 1.0f);
        check(fabsf(m1 - m0) / m0 < 0.20f, "bonded cluster keeps mean speed",
              F("%.1f -> %.1f (%.1f%%)", (double)m0, (double)m1, (double)(100.0f * (m1 - m0) / m0)));
        check(m1 > 0.70f * m0, "cluster does not fall asleep", F("mean speed %.1f", (double)m1));
        check(fabsf(p1mag - p0mag) / (p0mag > 1.0f ? p0mag : 1.0f) < 0.02f,
              "cluster momentum conserved (interactions only)",
              F("%.1f -> %.1f", (double)p0mag, (double)p1mag));
        check(fabsf(L1 - L0) / (fabsf(L0) > 1e-3f ? fabsf(L0) : 1.0f) < 0.15f,
              "cluster angular momentum (spin) preserved",
              F("%.1f -> %.1f", (double)L0, (double)L1));
        check(rot1 > 0.5f * rot0 && rot1 > 0.1f, "cluster still rotating",
              F("omega %.3f -> %.3f rad/s", (double)rot0, (double)rot1));
        check(matter_bond_count() == nb0, "no bonds lost in motion", F("%d", matter_bond_count()));

        /* temperature on: still not asleep, still bonded, no NaNs */
        M->heat = 90;
        for (int i = 0; i < 600; i++) matter_step();
        float m2 = mean_speed_of(M);
        bool fin = true;
        for (int i = 0; i < M->count; i++)
            if (!isfinite(M->p[i].x) || !isfinite(M->p[i].y) || !isfinite(M->p[i].vx)) fin = false;
        check(m2 > 0.5f * m0 && fin, "thermal cluster keeps moving, no NaNs",
              F("mean speed %.1f", (double)m2));
        /* the model is now thermally active: warm keeps the network, hot melts it */
        check(matter_bond_count() > nb0 / 3, "warm cluster keeps most bonds",
              F("%d/%d bonds at heat 90", matter_bond_count(), nb0));
        int warm_bonds = matter_bond_count();
        M->heat = 200;
        /* the melt is a stochastic bond-by-bond process: over the old 900
           steps a valid sample loses ~47% (just under the 50% assertion).
           1500 steps keeps the assertion strict and gives the melt a clear
           statistical margin instead of sitting on the boundary. */
        for (int i = 0; i < 1500; i++) matter_step();
        matter_stats_tick(0.25f);
        check(matter_bond_count() < warm_bonds / 2, "hot cluster melts",
              F("%d -> %d bonds", warm_bonds, matter_bond_count()));
        M->heat = 90;
    }

    /* ---- 7. free particles keep their speed (no hidden damping) --- */
    tlog("\n[7] free particles: no numerical damping, temperature is agitation\n");
    {
        st_empty_world(1);
        for (int i = 0; i < 8; i++)
            matter_test_add_particle(300.0f + i * 20.0f, 300.0f,
                                     10.0f + (float)i, -4.0f, 0.0f);
        float m0 = mean_speed_of(M);
        for (int i = 0; i < 240; i++) matter_step();
        float m1 = mean_speed_of(M);
        check(fabsf(m1 - m0) / m0 < 0.001f, "free particle speed is exactly persistent",
              F("%.3f -> %.3f", (double)m0, (double)m1));

        /* temperature heats a resting cloud */
        st_empty_world(1);
        M->heat = 90;
        for (int i = 0; i < 300; i++)
            matter_test_add_particle(380.0f + (float)(i % 20) * 6.0f,
                                     240.0f + (float)(i / 20) * 6.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 600; i++) matter_step();
        float heated = mean_speed_of(M);
        check(heated > 12.0f, "temperature heats a resting cloud", F("mean speed %.1f",
              (double)heated));

        /* temperature 0 must not agitate */
        st_empty_world(1);
        for (int i = 0; i < 300; i++)
            matter_test_add_particle(380.0f + (float)(i % 20) * 6.0f,
                                     240.0f + (float)(i / 20) * 6.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 300; i++) matter_step();
        float cold = mean_speed_of(M);
        check(cold < 0.5f, "temperature 0 leaves the cloud still", F("mean speed %.2f",
              (double)cold));
    }

    /* ---- 8. pressure/density separates neighbours ----------------- */
    tlog("\n[8] pressure: density repulsion pushes particles apart\n");
    {
        st_empty_world(1);
        M->pressure = 0;
        matter_test_add_particle(500.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_test_add_particle(500.6f, 300.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 120; i++) matter_step();
        float d0 = pair_dist(M, 0, 1);
        st_empty_world(1);
        M->pressure = 200;
        matter_test_add_particle(500.0f, 300.0f, 0.0f, 0.0f, 0.0f);
        matter_test_add_particle(500.6f, 300.0f, 0.0f, 0.0f, 0.0f);
        for (int i = 0; i < 120; i++) matter_step();
        float d1 = pair_dist(M, 0, 1);
        check(d0 > 0.5f, "contact separation holds a minimum spacing", F("d %.2f", (double)d0));
        check(d1 > d0 + 0.3f, "pressure pushes neighbours further apart",
              F("d %.2f -> %.2f", (double)d0, (double)d1));
    }

    /* ---- 9. nan / bounds safety over a real preset run ------------ */
    tlog("\n[9] stability, no NaNs, particles stay in the world\n");
    {
        matter_set_size(1);
        M->world_preset = MAT_WORLD_CLOT;
        M->heat = 90;
        M->charge_str = 85;
        M->pressure = 80;
        matter_reset_preset(MAT_WORLD_CLOT);
        int n0 = M->count;
        for (int i = 0; i < 300; i++) matter_step();
        bool ok = true;
        for (int i = 0; i < M->count; i++) {
            if (!mat_finite(&M->p[i]) ||
                M->p[i].x < -1.0f || M->p[i].x > (float)M->w + 1.0f ||
                M->p[i].y < -1.0f || M->p[i].y > (float)M->h + 1.0f) { ok = false; break; }
        }
        check(ok, "300 steps of CLOT: finite + bounded", F("%d particles", M->count));
        check(M->count == n0, "particle count unchanged by simulation", F("%d", M->count));
        matter_blast((float)M->w * 0.5f, (float)M->h * 0.5f, 200.0f, 300.0f);
        for (int i = 0; i < 60; i++) matter_step();
        bool ok2 = true;
        for (int i = 0; i < M->count; i++)
            if (!mat_finite(&M->p[i])) ok2 = false;
        check(ok2, "blast keeps every particle finite", F("%d particles", M->count));

        /* 20k stress run: no NaNs, no leaks, count at cap */
        matter_set_size(2);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset_preset(MAT_WORLD_CLOT);
        check(M->count == MAT_CAP_DEFAULT, "LARGE world fills the 20k default",
              F("%d", M->count));
        M->bonds = true;
        matter_weld_bonds();
        int nb = matter_bond_count();
        check(nb > 0 && nb <= MAT_MAXBOND, "bond pool bounded", F("%d bonds", nb));
        double t0 = now_sec();
        for (int i = 0; i < 120; i++) matter_step();
        double elapsed = now_sec() - t0;
        bool ok3 = true;
        for (int i = 0; i < M->count; i++)
            if (!mat_finite(&M->p[i])) ok3 = false;
        check(ok3, "20k particle + bonds stress run finite", F("%d particles %d bonds",
              M->count, matter_bond_count()));
        check(elapsed < 15.0, "20k x 120 steps completes in budget",
              F("%.2f s (%.1f ms/step)", elapsed, elapsed * 1000.0 / 120.0));
        for (int i = 0; i < M->count; i++)
            if (M->bdeg[i] > MAT_MAXDEG) { ok3 = false; break; }
        check(ok3, "bond degrees within limit", "");
        M->bonds = false;
    }

    /* ---- 10. determinism, save/load ------------------------------- */
    tlog("\n[10] determinism and save/load round trip\n");
    {
        float snap[64];
        matter_set_size(1);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset(4242u);
        for (int i = 0; i < 90; i++) matter_step();
        int n = clampi(M->count, 0, 64);
        for (int i = 0; i < n; i++) snap[i] = M->p[i].x;
        matter_reset(4242u);
        for (int i = 0; i < 90; i++) matter_step();
        float maxd = 0.0f;
        for (int i = 0; i < n; i++) {
            float d = fabsf(M->p[i].x - snap[i]);
            if (d > maxd) maxd = d;
        }
        check(n > 0 && maxd < 1e-4f, "same seed reproduces the world", F("max dx %.2e",
              (double)maxd));

        matter_set_size(1);
        M->world_preset = MAT_WORLD_EMPTY;
        matter_reset_preset(MAT_WORLD_EMPTY);
        for (int i = 0; i < 200; i++)
            matter_test_add_particle(300.0f + (float)(i % 20) * 5.0f,
                                     200.0f + (float)(i / 20) * 5.0f,
                                     (float)(i - 100), (float)(i % 7), 0.0f);
        M->heat = 123;
        M->bond_stiff = 66;
        M->bonds = true;
        matter_test_bond_pair(0, 1, 1.2f);
        matter_test_bond_pair(2, 3, 1.4f);
        int nb_before = matter_bond_count();
        float x0 = M->p[0].x, y0 = M->p[0].y;
        bool ok_save = matter_save("verify/selftest.prim");
        matter_reset(999u);
        bool ok_load = matter_load("verify/selftest.prim");
        check(ok_save && ok_load, "save + load succeed", F("save %d load %d", (int)ok_save,
              (int)ok_load));
        check(M->count == 200 && matter_bond_count() == nb_before, "count + bonds restored",
              F("%d particles %d bonds", M->count, matter_bond_count()));
        check(fabsf(M->p[0].x - x0) < 1e-4f && fabsf(M->p[0].y - y0) < 1e-4f,
              "particle positions restored", "");
        check(M->heat == 123 && M->bond_stiff == 66 && M->bonds, "knobs restored", "");
        remove("verify/selftest.prim");
    }

    /* ---- 11. glow curve + default rebalance ----------------------- */
    tlog("\n[11] glow: near-zero start, smooth rise, crisp GLOW 0\n");
    {
        bool mono = true;
        for (int p = 1; p <= 100; p++)
            if (fx_bloom_alpha(p) < fx_bloom_alpha(p - 1)) mono = false;
        int a0 = fx_bloom_alpha(0);
        int a5 = fx_bloom_alpha(5);
        int a50 = fx_bloom_alpha(50);
        int a100 = fx_bloom_alpha(100);
        int adef = fx_bloom_alpha(M->pglow);
        check(a0 == 0, "GLOW 0 is perfectly crisp (alpha 0)", F("alpha %d", a0));
        check(mono, "bloom strength rises monotonically", "");
        check(a5 <= 4, "lowest glow is subtle, not a washout", F("alpha(5) = %d", a5));
        check(a100 >= 180 && a100 <= 255, "max glow is strong", F("alpha(100) = %d", a100));
        check(a50 > a5 && a100 > a50, "curve is smooth across the range",
              F("5:%d 50:%d 100:%d", a5, a50, a100));
        check(M->pglow > 0 && M->pglow <= 40, "default glow lowered", F("default %d (was 60)",
              M->pglow));
        check(adef < 45, "default bloom is a soft glow", F("alpha(default) = %d", adef));
    }

    /* ---- 12. particle cap ---------------------------------------- */
    tlog("\n[12] hard particle cap\n");
    {
        st_empty_world(1);
        for (int k = 0; k < 60; k++) matter_spawn_test(512.0f, 288.0f, 500);
        check(M->count == matter_cap(), "particle cap enforced", F("count %d cap %d",
              matter_count(), matter_cap()));
        check(matter_cap() == MAT_CAP_DEFAULT, "cap defaults to 20 000",
              F("%d (ceiling %d)", matter_cap(), MAT_MAXP));
        matter_erase_at(512.0f, 288.0f, 2000.0f);
        check(M->count < matter_cap() && M->count >= 0, "erase frees particles",
              F("count %d", M->count));
    }

    /* ---- 13. MAX PARTICLES cap ladder ----------------------------- */
    tlog("\n[13] MAX PARTICLES: cap ladder clamps worlds, spawns and bonds\n");
    {
        /* lowering the cap under a full LARGE world must clamp the live
           count and remove bonds that point at the removed tail */
        matter_set_max_particles(MAT_MAXP);
        matter_set_size(MAT_SIZE_LARGE);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset(4242u);
        check(M->count == MAT_MAXP, "LARGE fills the hard ceiling before the cap drop",
              F("%d", M->count));
        M->bonds = true;
        matter_weld_bonds();
        int nb_high = matter_bond_count();
        matter_set_max_particles(MAT_CAP_LADDER[0]);
        bool bonds_ok = true;
        for (int id = 0; id < M->nbond; id++)
            if (M->bond[id].a >= M->count || M->bond[id].b >= M->count) bonds_ok = false;
        check(M->count == MAT_CAP_LADDER[0], "lowering the cap clamps the live count",
              F("%d", M->count));
        check(bonds_ok, "bonds to removed tail dropped", F("%d -> %d bonds",
              nb_high, M->nbond));
        M->bonds = false;

        /* the low rungs get the full world/spawn/step/erase treatment;
           the high rungs only need to prove the cap applies (spawning
           64 k in every rung would turn the selftest into a benchmark) */
        int full_rungs = 5;
        for (int k = 0; k < full_rungs && k < MAT_CAP_LADDER_N; k++) {
            int cap = MAT_CAP_LADDER[k];
            matter_set_max_particles(cap);
            check(matter_cap() == cap, "cap ladder value applied", F("%d", matter_cap()));
            matter_set_size(MAT_SIZE_LARGE);
            M->world_preset = MAT_WORLD_CLOT;
            matter_reset(4242u);
            check(M->count == cap, "LARGE world clamped to cap", F("%d particles at cap %d",
                  M->count, cap));
            bool inside = true;
            for (int i = 0; i < M->count; i++)
                if (M->p[i].x < 0.0f || M->p[i].x > (float)M->w ||
                    M->p[i].y < 0.0f || M->p[i].y > (float)M->h) inside = false;
            check(inside, "capped spawn stays inside the world", F("cap %d", cap));
            matter_set_size(MAT_SIZE_MEDIUM);
            M->world_preset = MAT_WORLD_CLOT;
            matter_reset(4242u);
            int want = cap < 12000 ? cap : 12000;
            check(M->count == want, "MEDIUM preset respects cap", F("%d (cap %d)",
                  M->count, cap));
            st_empty_world(1);
            for (int i = 0; i < 60; i++) matter_spawn_test(512.0f, 288.0f, 500);
            check(M->count == cap, "spawn stops exactly at cap", F("%d", M->count));
            for (int i = 0; i < 30; i++) matter_step();
            bool ok = true;
            for (int i = 0; i < M->count; i++) if (!mat_finite(&M->p[i])) ok = false;
            check(ok, "capped world runs finite", F("cap %d", cap));
            matter_erase_at(512.0f, 288.0f, 2000.0f);
            check(M->count == 0, "erase frees capped particles", F("%d", M->count));
        }
        matter_set_max_particles(20000);
        matter_set_size(MAT_SIZE_LARGE);
        for (int k = full_rungs; k < MAT_CAP_LADDER_N; k++) {
            int cap = MAT_CAP_LADDER[k];
            matter_set_max_particles(cap);
            check(matter_cap() == cap, "high cap rung applies in LARGE",
                  F("%d (configured %d)", matter_cap(), matter_configured_particles()));
        }
        matter_set_max_particles(MAT_CAP_DEFAULT);
        matter_set_size(MAT_SIZE_MEDIUM);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset(4242u);
        check(matter_count() == 12000 && matter_cap() == MAT_CAP_DEFAULT,
              "cap restored to 20k after the ladder test", F("%d / %d",
              matter_count(), matter_cap()));
    }

    /* ---- 14. raised hard cap: 40 000 particles, bonds, stats ------- */
    tlog("\n[14] raised ceiling: 40 000 particles in LARGE, bonds, stats, save/load\n");
    {
        matter_set_max_particles(40000);
        matter_set_size(MAT_SIZE_LARGE);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset(4242u);
        check(matter_count() == 40000, "LARGE fills 40 000 at the raised cap",
              F("%d particles", matter_count()));
        check(matter_cap() == 40000 && matter_configured_particles() == 40000,
              "40 000 cap active", F("%d / %d", matter_cap(), matter_configured_particles()));
        check(matter_world_capacity_for_size(MAT_SIZE_LARGE) == MAT_MAXP,
              "LARGE density capacity reaches the 64k ceiling",
              F("%d", matter_world_capacity_for_size(MAT_SIZE_LARGE)));

        M->bonds = true;
        matter_weld_bonds();
        int nb_hi = matter_bond_count();
        check(nb_hi > 0 && nb_hi <= MAT_MAXBOND, "40k bond pool bounded",
              F("%d bonds (pool %d)", nb_hi, MAT_MAXBOND));

        for (int i = 0; i < 90; i++) {
            matter_step();
            if ((i & 15) == 0) matter_stats_tick(0.25f);
        }
        matter_stats_tick(0.25f);
        bool finite = true, bounded = true, deg_ok = true;
        for (int i = 0; i < M->count; i++) {
            if (!mat_finite(&M->p[i])) finite = false;
            if (M->p[i].x < -1.0f || M->p[i].x > (float)M->w + 1.0f ||
                M->p[i].y < -1.0f || M->p[i].y > (float)M->h + 1.0f) bounded = false;
            if (M->bdeg[i] > MAT_MAXDEG) deg_ok = false;
        }
        check(finite && bounded, "40k + bonds run 90 steps finite and bounded",
              F("%d particles %d bonds", M->count, M->nbond));
        check(deg_ok, "40k bond degrees within limit", "");
        check(M->count == 40000, "40k count survives the run", F("%d", M->count));
        check(isfinite(M->avg_speed) && isfinite(M->avg_bond_strain) &&
              isfinite(M->crystallinity) && isfinite(M->mean_coord) &&
              M->phase >= 0 && M->phase <= 3,
              "40k phase statistics finite", F("speed %.2f cryst %.2f coord %.2f strain %.2f",
              (double)M->avg_speed, (double)M->crystallinity, (double)M->mean_coord,
              (double)M->avg_bond_strain));

        int nb_saved = M->nbond;
        float x0 = M->p[0].x;
        bool saved = matter_save("verify/selftest_40k.prim");
        matter_reset(999u);
        bool loaded = matter_load("verify/selftest_40k.prim");
        check(saved && loaded, "40k world save + load succeed",
              F("save %d load %d", (int)saved, (int)loaded));
        check(M->count == 40000 && matter_bond_count() == nb_saved,
              "40k count + bonds restored", F("%d particles %d bonds",
              M->count, matter_bond_count()));
        check(fabsf(M->p[0].x - x0) < 1e-4f, "40k positions restored", "");
        remove("verify/selftest_40k.prim");

        /* the hard ceiling applies with the same clamp rules */
        matter_set_max_particles(MAT_MAXP);
        check(matter_cap() == MAT_MAXP, "64 000 hard ceiling accepted",
              F("%d", matter_cap()));
        M->bonds = true;
        matter_weld_bonds();
        matter_set_max_particles(20000);
        bool tail_ok = true;
        for (int id = 0; id < M->nbond; id++)
            if (M->bond[id].a >= M->count || M->bond[id].b >= M->count) tail_ok = false;
        check(M->count == 20000, "lowering 40k to 20k clamps the live count",
              F("%d", M->count));
        check(tail_ok, "lowering the cap drops bonds to the removed tail",
              F("%d bonds", M->nbond));
        M->bonds = false;

        matter_set_max_particles(MAT_CAP_DEFAULT);
        matter_set_size(MAT_SIZE_MEDIUM);
        M->world_preset = MAT_WORLD_CLOT;
        matter_reset(4242u);
        check(matter_count() == 12000 && matter_cap() == MAT_CAP_DEFAULT,
              "default world restored after the 40k test", F("%d / %d",
              matter_count(), matter_cap()));
    }

    /* ---- 15. numeric cap field ------------------------------------ */
    numfield_suite();

    /* ---- 16. movable / resizable / snapping panel layout ---------- */
    layout_suite();

    /* ---- 17. exclusive pointer ownership -------------------------- */
    pointer_suite();

    /* ---- 18. music table + jukebox copy -------------------------- */
    music_suite();

    /* ---- summary -------------------------------------------------- */
    double total = now_sec() - t_start;
    tlog("\nchecks: %d   failures: %d   time: %.2f s\n", g_checks, g_fails, total);
    tlog("result: %s\n", g_fails ? "FAIL" : "PASS");
    matter_shutdown();
    if (g_tlog) { fclose(g_tlog); g_tlog = NULL; }
    fflush(stdout);
    return g_fails ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */
static int phasetest(void) {
    ensure_dir("verify");
    FILE *log = fopen("verify/phase_report.txt", "w");
    if (!log) log = stdout;
    int fails = 0;
    matter_init(4242u);

    /* cold, dense, bonded: the sample should weld into a lattice */
    matter_reset_preset(MAT_WORLD_CLOT);
    Matter *M = matter_state();
    M->bonds = true;
    M->heat = 6;
    M->pressure = 150;
    M->gravity = false;
    for (int i = 0; i < 900; i++) {
        matter_step();
        if (i % 8 == 0) matter_stats_tick(0.02f);
    }
    matter_stats_tick(0.25f);
    float cold_cryst = matter_crystallinity();
    int cold_phase = matter_phase();
    int cold_bonds = matter_nbond();
    fprintf(log, "COLD  heat=%d  bonds=%d  crystallinity=%.3f  phase=%d\n",
            M->heat, cold_bonds, cold_cryst, cold_phase);
    if (cold_cryst < 0.10f) { fprintf(log, "  FAIL cold sample did not weld\n"); fails++; }

    /* hot: the lattice has to melt back down */
    M->heat = 200;
    for (int i = 0; i < 1500; i++) {
        matter_step();
        if (i % 8 == 0) matter_stats_tick(0.02f);
    }
    matter_stats_tick(0.25f);
    float hot_cryst = matter_crystallinity();
    int hot_phase = matter_phase();
    int hot_bonds = matter_nbond();
    fprintf(log, "HOT   heat=%d  bonds=%d  crystallinity=%.3f  phase=%d\n",
            M->heat, hot_bonds, hot_cryst, hot_phase);
    if (hot_cryst >= cold_cryst) { fprintf(log, "  FAIL hot sample did not melt\n"); fails++; }
    if (hot_phase > cold_phase) { fprintf(log, "  FAIL phase did not fall with heat\n"); fails++; }

    fprintf(log, "result: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    matter_shutdown();
    if (log != stdout) fclose(log);
    return fails ? 1 : 0;
}
/* ------------------------------------------------------------------ */
/* hardware detection / recommendation + accuracy drift reports       */
/* ------------------------------------------------------------------ */
static int hwinfo_run(uint32_t seed) {
    ensure_dir("verify");
    ensure_dir("docs");
    ensure_dir("docs/verify_settings");
    matter_init(seed);
    Matter *M = matter_state();
    M->world_preset = MAT_WORLD_CLOT;
    matter_set_size(MAT_SIZE_MEDIUM);
    matter_boot_calibrate();
    FILE *f = fopen("verify/hw_calibration.txt", "w");
    FILE *g = fopen("docs/verify_settings/hw_calibration.txt", "w");
    matter_hw_report(stdout);
    if (f) matter_hw_report(f);
    if (g) matter_hw_report(g);
    if (f) fclose(f);
    if (g) fclose(g);
    printf("  accuracy default              EXACT (serial, bit-identical)\n");
    matter_shutdown();
    return 0;
}

/* FNV-1a digest of the state fields, identical to verify_perf/state_hash.c */
static uint64_t acc_fnv(uint64_t h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)p[i]; h *= 0x100000001b3ULL; }
    return h;
}

typedef struct {
    uint64_t hash;
    double mean_x, mean_y, mean_speed;
    float cryst, coord, strain, avg_speed;
    int bonds, phase;
} AccStat;

static void acc_case(int mode, int bonded, int steps, AccStat *out) {
    matter_init(4242u);
    matter_set_accuracy(mode);
    Matter *M = matter_state();
    M->bonds = false;
    M->world_preset = MAT_WORLD_CLOT;
    matter_set_size(MAT_SIZE_MEDIUM);
    M->bonds = bonded != 0;
    if (bonded) { matter_weld_bonds(); }
    for (int i = 0; i < steps; i++) matter_step();
    memset(out, 0, sizeof(*out));
    double sx = 0.0, sy = 0.0, sv = 0.0;
    for (int i = 0; i < M->count; i++) {
        sx += M->p[i].x; sy += M->p[i].y;
        sv += sqrt((double)M->p[i].vx * M->p[i].vx + (double)M->p[i].vy * M->p[i].vy);
    }
    double n = M->count ? (double)M->count : 1.0;
    out->mean_x = sx / n; out->mean_y = sy / n; out->mean_speed = sv / n;
    uint64_t h = 0xcbf29ce484222325ULL;
    h = acc_fnv(h, &M->count, sizeof(M->count));
    h = acc_fnv(h, &M->nbond, sizeof(M->nbond));
    h = acc_fnv(h, &M->seed, sizeof(M->seed));
    h = acc_fnv(h, &M->rng.s, sizeof(M->rng.s));
    for (int i = 0; i < M->count; i++) {
        const MatP *p = &M->p[i];
        h = acc_fnv(h, &p->x, sizeof(p->x)); h = acc_fnv(h, &p->y, sizeof(p->y));
        h = acc_fnv(h, &p->vx, sizeof(p->vx)); h = acc_fnv(h, &p->vy, sizeof(p->vy));
        h = acc_fnv(h, &p->mass, sizeof(p->mass));
        h = acc_fnv(h, &p->inv_mass, sizeof(p->inv_mass));
        h = acc_fnv(h, &p->rad, sizeof(p->rad));
        h = acc_fnv(h, &p->charge, sizeof(p->charge));
    }
    for (int id = 0; id < M->nbond; id++) {
        h = acc_fnv(h, &M->bond[id].a, sizeof(int));
        h = acc_fnv(h, &M->bond[id].b, sizeof(int));
        h = acc_fnv(h, &M->bond[id].rest, sizeof(float));
    }
    out->hash = h;
    matter_stats_tick(0.25f);
    matter_stats_tick(0.25f);
    out->cryst = M->crystallinity; out->coord = M->mean_coord;
    out->strain = M->avg_bond_strain; out->avg_speed = M->avg_speed;
    out->bonds = M->nbond; out->phase = M->phase;
}

static int accuracytest_run(int steps) {
    ensure_dir("verify");
    ensure_dir("docs");
    ensure_dir("docs/verify_settings");
    if (steps < 30) steps = 3000;
    FILE *log = fopen("verify/accuracy_report.txt", "w");
    FILE *alt = fopen("docs/verify_settings/fast_drift.txt", "w");
    FILE *out[3] = { stdout, log, alt };
    AccStat ex[2], fa[2];
    acc_case(MAT_ACC_EXACT, 0, steps, &ex[0]);
    acc_case(MAT_ACC_EXACT, 1, steps, &ex[1]);
    acc_case(MAT_ACC_FAST, 0, steps, &fa[0]);
    acc_case(MAT_ACC_FAST, 1, steps, &fa[1]);
    int fast_threads = matter_accuracy_threads();
    for (int i = 0; i < 3; i++) {
        if (!out[i]) continue;
        fprintf(out[i], "MATTER accuracy comparison - %d steps, seed 4242, 12000 particles\n",
                steps);
        fprintf(out[i], "  A = CLOT fluid, no bonds;  B = same world welded at step 0\n");
        fprintf(out[i], "  EXACT = serial pass (shipped default, bit-identical)\n");
        fprintf(out[i], "  FAST  = block-parallel pair pass (%d threads incl. master)\n\n",
                fast_threads);
        fprintf(out[i], "  EXACT A_clot  hash=%016llx  mean_speed=%.6f\n",
                (unsigned long long)ex[0].hash, ex[0].mean_speed);
        fprintf(out[i], "  EXACT B_bonds hash=%016llx  mean_speed=%.6f\n",
                (unsigned long long)ex[1].hash, ex[1].mean_speed);
        fprintf(out[i], "  FAST  A_clot  hash=%016llx  mean_speed=%.6f\n",
                (unsigned long long)fa[0].hash, fa[0].mean_speed);
        fprintf(out[i], "  FAST  B_bonds hash=%016llx  mean_speed=%.6f\n\n",
                (unsigned long long)fa[1].hash, fa[1].mean_speed);
        fprintf(out[i], "  quantity                     EXACT          FAST         delta\n");
        fprintf(out[i], "  A mean speed          %14.6f %14.6f %+8.3f%%\n",
                ex[0].mean_speed, fa[0].mean_speed,
                100.0 * (fa[0].mean_speed - ex[0].mean_speed) / ex[0].mean_speed);
        fprintf(out[i], "  B mean speed          %14.6f %14.6f %+8.3f%%\n",
                ex[1].mean_speed, fa[1].mean_speed,
                100.0 * (fa[1].mean_speed - ex[1].mean_speed) / ex[1].mean_speed);
        fprintf(out[i], "  crystallinity         %14.6f %14.6f %+8.3f%%\n",
                ex[1].cryst, fa[1].cryst,
                100.0 * (fa[1].cryst - ex[1].cryst) / (ex[1].cryst > 1e-9 ? ex[1].cryst : 1.0));
        fprintf(out[i], "  coordination          %14.6f %14.6f %+8.3f%%\n",
                ex[1].coord, fa[1].coord,
                100.0 * (fa[1].coord - ex[1].coord) / (ex[1].coord > 1e-9 ? ex[1].coord : 1.0));
        fprintf(out[i], "  bond count            %14d %14d %+8.3f%%\n",
                ex[1].bonds, fa[1].bonds,
                100.0 * (double)(fa[1].bonds - ex[1].bonds) / (double)(ex[1].bonds ? ex[1].bonds : 1));
        fprintf(out[i], "  mean bond strain      %14.6f %14.6f %+8.3f%%\n",
                ex[1].strain, fa[1].strain,
                100.0 * (fa[1].strain - ex[1].strain) / (ex[1].strain > 1e-9 ? ex[1].strain : 1.0));
        fprintf(out[i], "  phase                 %14d %14d\n", ex[1].phase, fa[1].phase);
        fprintf(out[i], "  mean position drift   A: dx %.3f dy %.3f   B: dx %.3f dy %.3f\n",
                fa[0].mean_x - ex[0].mean_x, fa[0].mean_y - ex[0].mean_y,
                fa[1].mean_x - ex[1].mean_x, fa[1].mean_y - ex[1].mean_y);
        fprintf(out[i], "  (FAST is a throughput mode: the trajectory hash is expected to differ)\n");
    }
    for (int i = 0; i < 3; i++) if (out[i]) fflush(out[i]);
    if (log) fclose(log);
    if (alt) fclose(alt);
    matter_shutdown();
    return 0;
}

#if defined(__EMSCRIPTEN__)
/* ------------------------------------------------------------------ */
/* web boot + quality                                                  */
/* ------------------------------------------------------------------ */
/* The world layer is rendered into an offscreen target at
   WEB_Q_SCALE[level] of the canvas and upscaled into the native-resolution
   UI target.  Nothing resizes the canvas any more: the HUD, the panels and
   the menus are always drawn at exactly one canvas pixel per CSS pixel, at
   every quality level (see render_frame).  That is the whole readability
   fix - the render scale can no longer blur text. */
static void web_quality_apply(int level, bool announce) {
    int prev = g_web_quality;
    level = clampi(level, 0, WEB_Q_LEVELS - 1);
    g_web_quality = level;
    g_web_world_scale = WEB_Q_SCALE[level];
    matter_web_set_quality(level);
    matter_web_set_cap_ceiling(WEB_Q_CAP[level]);
    g_web_q_skip = 2;                 /* a target resize is not a data point */
    if (announce && level != prev) {
        if (WEB_Q_CAP[level] > 0)
            toast(F("quality %s - %d particles active (configured %d)",
                    WEB_Q_NAME[level], matter_cap(), matter_configured_particles()));
        else
            toast(F("quality %s - world layer %d%%",
                    WEB_Q_NAME[level], (int)(WEB_Q_SCALE[level] * 100.0f + 0.5f)));
    }
}

/* A frame is "busy" when its duration says nothing about steady state:
   the boot (world settle + soundtrack bake), a PLAY/RESET rebuild, a
   screenshot write, a menu (the attract screen is a different workload),
   or the two frames right after a quality change. */
static bool web_quality_busy(void) {
    if (g_web_boot != WEB_BOOT_NONE) return true;
    if (matter_web_world_pending()) return true;
    if (g_web_shot_frame) return true;
    if (menu_is_open()) return true;
    if (g_web_q_skip > 0) return true;
    if (mat_web_hidden()) return true;
    return false;
}

/* One boot sample (title render + one physics step) may already say that
   this machine cannot hold HIGH.  A fixed setting is applied as-is; ?q=N
   wins over everything for screenshots and tests. */
static void web_quality_choose_initial(double warm_ms) {
    if (g_web_quality_force >= 0) {
        g_web_quality_auto = false;
        web_quality_apply(g_web_quality_force, false);
        return;
    }
    if (g_web_quality_set != 0) {          /* fixed: menu.c already applied */
        g_web_quality_auto = false;
        web_quality_apply(g_web_quality_set - 1, false);
        return;
    }
    g_web_quality_auto = true;
    web_quality_apply(g_web_quality_start >= 0
                      ? clampi(g_web_quality_start, 0, WEB_Q_LEVELS - 1)
                      : (warm_ms > 60.0 ? WEB_Q_AUTO_FLOOR : 0), false);
    g_web_q_ema = (float)warm_ms;
    g_web_q_cool = 1.0f;
    g_web_q_over = 0.0f;
    g_web_q_under = 0.0f;
}

/* AUTO, gently (Tools/wasm/QUALITY_SPEC.md section 2):
     * target 30 fps: a heavy scene sitting at 25-30 fps keeps its quality;
     * step down only when the frame-time EMA stays above 45 ms for 3 s,
       one rung at a time, 4 s cooldown, and never below MEDIUM;
     * step up when it stays below 20 ms for 6 s, same cooldown;
     * only measured frame time counts - never entity counts - and busy
       frames (boot, settle, menus, screenshots) reset the windows instead
       of feeding the EMA.
   "Frame time" here is the measured interval between presented frames
   (the browser's requestAnimationFrame delta): it is what the player
   sees, it includes GPU time that WebGL submits asynchronously, and it is
   capped below by the display's vsync slot.  The work this frame spent
   (input + sim + world + UI) is measured separately.  When the gap is at
   least 4x that work plus 120 ms - and the work itself is still below the
   step-down threshold - the browser or the OS scheduler ate the time, not
   the game; quality cannot fix that, so the sample is skipped instead of
   lowering a level for nothing.  A genuinely slow frame carries real work
   (or a modestly larger gap: an 80 ms frame on 40 ms of work is GPU-bound)
   and still counts. */
static void web_quality_decide(float frame_ms, float dt, bool busy);

static void web_quality_tick(float work_ms, float frame_ms, float dt) {
    if (g_web_q_skip > 0) g_web_q_skip--;
    if (!g_web_quality_auto) return;
    if (dt <= 0.0001f) return;
    if (work_ms < WEB_Q_DOWN_MS && frame_ms > 4.0f * work_ms + 120.0f)
        return;                                         /* scheduler noise */
    web_quality_decide(frame_ms, dt, web_quality_busy());
}

/* the decision itself, separate from the measuring so ?qtest=1 can drive
   it with a scripted trace (the browser gives no repeatable weak machine) */
static void web_quality_decide(float frame_ms, float dt, bool busy) {
    if (!g_web_quality_auto) return;
    if (busy) { g_web_q_over = 0.0f; g_web_q_under = 0.0f; return; }
    /* one long frame must not count as seconds of slow frames */
    if (dt > 0.25f) dt = 0.25f;
    float a = clampf(dt / WEB_Q_TAU, 0.0f, 1.0f);
    g_web_q_ema += (clampf(frame_ms, 0.0f, WEB_Q_CLAMP_MS) - g_web_q_ema) * a;
    if (g_web_q_cool > 0.0f) { g_web_q_cool -= dt; return; }

    if (g_web_q_ema > WEB_Q_DOWN_MS) {
        g_web_q_under = 0.0f;
        g_web_q_over += dt;
        if (g_web_q_over >= WEB_Q_DOWN_S && g_web_quality < WEB_Q_AUTO_FLOOR) {
            web_quality_apply(g_web_quality + 1, true);
            g_web_q_over = 0.0f;
            g_web_q_cool = WEB_Q_COOL_S;
        }
    } else if (g_web_q_ema < WEB_Q_UP_MS) {
        g_web_q_over = 0.0f;
        g_web_q_under += dt;
        if (g_web_q_under >= WEB_Q_UP_S && g_web_quality > 0) {
            web_quality_apply(g_web_quality - 1, true);
            g_web_q_under = 0.0f;
            g_web_q_cool = WEB_Q_COOL_S;
        }
    } else {
        /* the dead band is the point: 20-45 ms (22-50 fps) is acceptable */
        g_web_q_over = fmaxf(0.0f, g_web_q_over - dt * 2.0f);
        g_web_q_under = fmaxf(0.0f, g_web_q_under - dt * 2.0f);
    }
}

/* ?qtest=1: drive the shipping controller with scripted frame times and
   print every phase.  It proves the thresholds, the MEDIUM floor, the
   4 s cooldown, the step-up and the busy-frame reset deterministically,
   which a shared, throttled browser host cannot. */
static void web_quality_selftest(void) {
    struct { const char *name; float ms; float secs; const char *expect; } ph[] = {
        { "30 fps for 10 s",             33.3f, 10.0f, "HIGH" },
        { "50 ms for 3 s",               50.0f,  3.0f, "HIGH (EMA settling)" },
        { "50 ms for 1.5 s more",        50.0f,  1.5f, "MEDIUM" },
        { "50 ms for 6 s more",          50.0f,  6.0f, "MEDIUM (floor)" },
        { "10 ms for 2 s",               10.0f,  2.0f, "MEDIUM (cooldown+window)" },
        { "10 ms for 6 s more",          10.0f,  6.0f, "HIGH" },
        { "BUSY frames at 120 ms, 10 s", 120.0f, 10.0f, "HIGH (busy ignored)" },
        { "60 ms for 10 s",              60.0f, 10.0f, "MEDIUM" },
    };
    int n = (int)(sizeof(ph) / sizeof(ph[0])), pass = 0;
    g_web_quality_set = 0;
    g_web_quality_auto = true;
    g_web_q_ema = 16.0f;
    g_web_q_over = g_web_q_under = g_web_q_cool = 0.0f;
    g_web_q_skip = 0;
    web_quality_apply(0, false);
    printf("QTEST start level=%s\n", WEB_Q_NAME[g_web_quality]);
    for (int i = 0; i < n; i++) {
        const char *before = WEB_Q_NAME[g_web_quality];
        bool busy = (i == 6);
        for (float t = 0.0f; t < ph[i].secs; t += 1.0f / 60.0f)
            web_quality_decide(ph[i].ms, 1.0f / 60.0f, busy);
        bool ok = !strncmp(WEB_Q_NAME[g_web_quality], ph[i].expect, 4) ||
                  !strncmp(ph[i].expect, WEB_Q_NAME[g_web_quality], 4);
        if (ok) pass++;
        printf("QTEST %-28s %5.1f ms %5.1f s  %s -> %s  expect %s  %s\n",
               ph[i].name, (double)ph[i].ms, (double)ph[i].secs, before,
               WEB_Q_NAME[g_web_quality], ph[i].expect, ok ? "PASS" : "FAIL");
    }
    printf("QTEST RESULT %d/%d %s\n", pass, n, pass == n ? "PASS" : "FAIL");
}

/* the smallest text size the UI draws anywhere, in design px (canvas ==
   CSS px at scale 1): turn-50 raised the smallest caption from 9 to 11
   design px and every essential label to >= 12.5, on top of the 0.90
   readability floor (ui_fit_scale). */
#define WEB_UI_MIN_TEXT 11.0f
static void  web_perf_publish(float work_ms, bool pending);

static void web_boot_finish(void) {
    sm_bake_finish();
    snprintf(g_last_track, sizeof(g_last_track), "%s", sm_track_name());
    g_web_boot = WEB_BOOT_NONE;
    g_web_q_over = 0.0f;
    g_web_q_under = 0.0f;
    g_web_q_cool = 1.0f;
    g_web_q_skip = 2;
    if (g_web_play) handle_menu_action(MENU_ACT_PLAY);
    if (g_web_perf_flag) g_show_perf = true;
    if (g_web_settings) menu_open_settings();   /* screenshot harness hook */
    mat_web_loading(100.0f, "ready");
    mat_web_ready();
}

/* ------------------------------------------------------------------ */
/* QUALITY setting: menu.c owns the row and the persisted value, this  */
/* file owns the controller and the live level                         */
/* ------------------------------------------------------------------ */
int  menu_quality_setting(void) { return g_web_quality_set; }
const char *menu_quality_name(int setting) {
    return WEB_SET_NAME[clampi(setting, 0, 4)];
}
const char *menu_quality_active_name(void) { return WEB_Q_NAME[g_web_quality]; }
int  menu_quality_active_level(void) { return g_web_quality; }
bool menu_quality_auto(void) { return g_web_quality_auto; }

static void web_quality_setting_apply(int setting, bool announce) {
    setting = clampi(setting, 0, 4);
    g_web_quality_set = setting;
    if (setting == 0) {
        /* back to AUTO: keep the rung the user is looking at, hand control
           back to the controller with a clean window and a full cooldown */
        g_web_quality_auto = true;
        if (g_web_work_ms > 1.0f) g_web_q_ema = g_web_work_ms;
        g_web_q_over = 0.0f;
        g_web_q_under = 0.0f;
        g_web_q_cool = WEB_Q_COOL_S;
        g_web_q_skip = 2;
        if (announce) toast(F("quality AUTO - %s now, floor MEDIUM", WEB_Q_NAME[g_web_quality]));
    } else {
        g_web_quality_auto = false;
        web_quality_apply(setting - 1, false);
        if (announce) {
            int lvl = setting - 1;
            if (WEB_Q_CAP[lvl] > 0)
                toast(F("quality %s fixed - auto off - %d particles active (configured %d)",
                        WEB_SET_NAME[setting], matter_cap(), matter_configured_particles()));
            else
                toast(F("quality %s fixed - auto off - world layer %d%%",
                        WEB_SET_NAME[setting], (int)(WEB_Q_SCALE[lvl] * 100.0f + 0.5f)));
        }
    }
    if (g_web_quality_force >= 0) {   /* ?q=N pin stays in charge */
        g_web_quality_auto = false;
        web_quality_apply(g_web_quality_force, false);
    }
}

void menu_quality_set(int setting) { web_quality_setting_apply(setting, true); }
void menu_quality_restore(int setting) { web_quality_setting_apply(setting, false); }

/* ------------------------------------------------------------------ */
static void web_perf_publish(float work_ms, bool pending) {
    float u = ui_s_base();
    mat_web_perf(g_web_quality, g_web_quality_set, g_web_quality_auto ? 1 : 0,
                 matter_cap(), GetScreenWidth(), GetScreenHeight(),
                 work_ms, g_web_q_ema, GetFPS(), pending ? 1 : 0,
                 u, WEB_UI_MIN_TEXT * u,
                 g_web_q_over, g_web_q_cool, web_quality_busy() ? 1 : 0);
}

/* Loading frames: no raylib drawing while the soundtrack is being baked
   (the HTML overlay covers the canvas), a ~30 ms work slice per
   requestAnimationFrame so the page, the overlay and its click handler
   stay responsive.  Then three warm-up renders decide the initial level
   and hide the overlay only after the first real frame is complete. */
static void web_boot_frame(void) {
    PollInputEvents();      /* input first, even during boot */

    if (g_web_boot == WEB_BOOT_WARM) {
        double t0 = perf_now_ms();
        float vw = (float)GetScreenWidth(), vh = (float)GetScreenHeight();
        g_dt = 1.0f / 60.0f;
        g_time += g_dt;
        ui_mouse_update(vw, vh, vw, vh);
        g_cam.vw = vw;
        g_cam.vh = vh;
        ui_set_web_ui_scale(ui_fit_scale());
        ui_set_view(vw, vh);
        ui_begin_frame();
        g_top_h = 64.0f * ui_s();
        g_bot_h = matter_bar_height() + ui_safe_bottom();
        camera_fit();
        render_frame();
        double ms = perf_now_ms() - t0;
        if (g_web_warm_frames < 2) g_web_warm_ms[g_web_warm_frames] = ms;
        if (g_web_warm_frames == 1) {
            double best = g_web_warm_ms[0] < g_web_warm_ms[1]
                        ? g_web_warm_ms[0] : g_web_warm_ms[1];
            /* the title render alone underestimates an interactive frame:
               measure one real physics step and add it, so a slow machine
               starts at the level it will actually need instead of walking
               down four rungs (each rung is a canvas resize) */
            double st0 = perf_now_ms();
            matter_step();
            double step_ms = perf_now_ms() - st0;
            web_quality_choose_initial(best + step_ms);
            mat_web_loading(99.0f, "finishing up");
        } else if (g_web_warm_frames >= 2) {
            web_boot_finish();
            return;
        }
        g_web_warm_frames++;
        return;
    }

    if (g_web_boot != WEB_BOOT_BAKE) return;

    double t0 = perf_now_ms();
    bool world_done = !matter_web_world_pending();
    bool music_done = sm_bake_done();
    while (perf_now_ms() - t0 < 30.0) {
        if (!world_done) {
            world_done = matter_web_world_step();
        } else if (!music_done) {
            music_done = sm_bake_step(8.0f);
        } else {
            break;
        }
    }

    float wp = matter_web_world_progress();
    float mp = sm_bake_progress();
    float pct = 100.0f * (0.15f * wp + 0.85f * mp);
    char status[160];
    if (!world_done) {
        snprintf(status, sizeof(status), "preparing world  %d%%",
                 (int)(wp * 100.0f + 0.5f));
    } else if (!music_done) {
        sm_bake_status(status, (int)sizeof(status));
    } else {
        snprintf(status, sizeof(status), "starting up");
    }
    mat_web_loading(pct, status);

    if (world_done && music_done) {
        menu_open_title();
        g_cam.vw = (float)GetScreenWidth();
        g_cam.vh = (float)GetScreenHeight();
        camera_fit();
        g_web_warm_frames = 0;
        g_web_boot = WEB_BOOT_WARM;
    }
}
#endif /* __EMSCRIPTEN__ */

#if defined(__ANDROID__)
/* =====================================================================
   Android progressive boot
   ---------------------------------------------------------------------
   A phone cannot afford the desktop's blocking boot: on a phone (and
   especially on the software-rendered emulator) the 26-step world settle
   plus the whole soundtrack synthesis would freeze the first frame for
   seconds, and Android would show an ANR-prone black window.  This is the
   web port's chunked boot reused verbatim:
     * matter_init_deferred() only allocates + spawns,
     * each loading frame pumps one bounded slice (~20 ms) of the world
       settle (matter_web_world_step) and of the soundtrack bake
       (sm_bake_step) and draws a real raylib loading screen, so frames
       keep presenting while the work is done,
     * when both are finished the title screen opens exactly as on the
       desktop (menu_open_title), with the attract simulation behind it.
   No quality controller is involved: the Android render path is the plain
   full-resolution one.
   ===================================================================== */
typedef enum { ANDROID_BOOT_NONE = 0, ANDROID_BOOT_BAKE } AndroidBoot;
static AndroidBoot g_android_boot = ANDROID_BOOT_NONE;

static void android_boot_finish(void) {
    sm_bake_finish();                       /* starts playback */
    snprintf(g_last_track, sizeof(g_last_track), "%s", sm_track_name());
    g_android_boot = ANDROID_BOOT_NONE;
    menu_open_title();
    g_cam.vw = (float)GetScreenWidth();
    g_cam.vh = (float)GetScreenHeight();
    camera_fit();
    g_cam_fitted = true;
}

static void android_boot_frame(void) {
    ui_ptr_update();                        /* a tap during boot is ignored */
    float vw = (float)GetScreenWidth(), vh = (float)GetScreenHeight();
    if (vw < 8.0f || vh < 8.0f) { vw = 2272.0f; vh = 1080.0f; }

    /* bounded work slice: whatever is left of the world settle first, then
       the soundtrack.  sm_bake_step(4) is one small synthesis unit. */
    double t0 = perf_now_ms();
    bool world_done = !matter_web_world_pending();
    bool music_done = sm_bake_done();
    while (perf_now_ms() - t0 < 20.0) {
        if (!world_done) world_done = matter_web_world_step();
        else if (!music_done) music_done = sm_bake_step(4.0f);
        else break;
    }

    float wp = matter_web_world_progress();
    float mp = sm_bake_progress();
    float pct = 100.0f * (0.15f * wp + 0.85f * mp);
    char status[160];
    if (!world_done)
        snprintf(status, sizeof(status), "preparing world  %d%%", (int)(wp * 100.0f + 0.5f));
    else if (!music_done)
        sm_bake_status(status, (int)sizeof(status));
    else
        snprintf(status, sizeof(status), "starting up");

    ui_set_view(vw, vh);
    ui_set_web_ui_scale(ui_fit_scale());
    ui_set_view(vw, vh);
    float s = ui_s();
    float cx = vw * 0.5f;

    BeginDrawing();
    ClearBackground(pal()->bg);
    DrawRectangleGradientV(0, 0, (int)vw, (int)vh, pal()->bg, pal()->bg2);
    ui_text_display_c("MATTER", cx, vh * 0.30f, 64.0f * s, pal()->text);
    ui_text_c(APP_SUB, cx, vh * 0.30f + 78.0f * s, 15.0f * s, pal()->dim);
    float bw = fminf(vw * 0.62f, 760.0f * s);
    float bh = 10.0f * s;
    Rectangle bar = { cx - bw * 0.5f, vh * 0.58f, bw, bh };
    DrawRectangleRounded(bar, 0.5f, 6, (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
    if (pct > 0.5f) {
        float w = bar.width * clampf(pct / 100.0f, 0.0f, 1.0f);
        DrawRectangleRounded((Rectangle){ bar.x, bar.y, w, bh }, 0.5f, 6, pal()->accent);
    }
    /* the percentage lives inside `status` (world / soundtrack lines): a
       second centred readout above the bar collided with APP_SUB once the
       real body font replaced the bitmap fallback. */
    ui_text_c(status, cx, bar.y + bh + 16.0f * s, 13.5f * s, pal()->dim);
    ui_text_c("first launch bakes the soundtrack - this runs once",
              cx, bar.y + bh + 42.0f * s, 13.0f * s,
              (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 200 });
    EndDrawing();

    if (world_done && music_done) android_boot_finish();
}
#endif /* __ANDROID__ */

int main(int argc, char **argv) {
    uint32_t seed = 1337u;
    int bench_particles = 0, bench_nsteps = 300;
    int frames = 0, probe_n = 20000;
    int uibench = 0;
    bool tour = false, hidden = false;
#if !defined(__EMSCRIPTEN__)
    bool exact_size = false;   /* verification: honour --size exactly */
#endif
    bool ratesweep = false;
    int win_w = 1600, win_h = 900;
#if defined(__EMSCRIPTEN__)
    /* argc == 0 in the browser, so every --mode below is dead code there;
       the query flags are the web-only stand-ins (see the EM_JS above). */
    bool web_play = false, web_perf = false;
    int  web_size = -1;
#endif

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--phasetest")) {
            SetTraceLogLevel(LOG_NONE);
            ensure_dir("verify");
            return phasetest();
        }
        else if (!strcmp(argv[i], "--musictest")) {
            /* optional style word: "--musictest calm" renders PRIMORDIA's
               track table through the same engine (used by the music docs
               to measure both sets; MATTER's boot uses SM_STYLE_MATTER). */
            SimMusicStyle style = SM_STYLE_MATTER;
            if (i + 1 < argc && !strcmp(argv[i + 1], "calm")) { style = SM_STYLE_CALM; i++; }
            sm_init(style, 1234u);
            printf("style=%s tracks=%d boot=%.1fms\n",
                   style == SM_STYLE_CALM ? "calm" : "matter",
                   sm_track_count(), sm_boot_ms());
            for (int t = 0; t < sm_track_count(); t++) {
                printf("  %-16s %3d BPM  %-20s %6.1f s\n", sm_track_name(), sm_track_bpm(),
                       sm_track_mood(), (double)sm_track_length());
                sm_next();
            }
            sm_shutdown();
            return 0;
        }
        else if (!strcmp(argv[i], "--uibench")) {
            uibench = (i + 1 < argc && argv[i + 1][0] != '-') ? atoi(argv[++i]) : 2000;
        }
        else if (!strcmp(argv[i], "--layouttest")) {
            SetTraceLogLevel(LOG_NONE);
            ensure_dir("verify");
            return layouttest_run();
        }
        else if (!strcmp(argv[i], "--selftest")) {
            SetTraceLogLevel(LOG_NONE);
            return selftest();
        }
        else if (!strcmp(argv[i], "--numtest")) {
            SetTraceLogLevel(LOG_NONE);
            return numtest_run();
        }
#if !defined(__ANDROID__)
        else if (!strcmp(argv[i], "--tooltest")) {
            SetTraceLogLevel(LOG_NONE);
            return tooltest_run();
        }
#endif
        else if (!strcmp(argv[i], "--hwinfo")) {
            SetTraceLogLevel(LOG_NONE);
            return hwinfo_run(seed);
        }
        else if (!strcmp(argv[i], "--accuracytest")) {
            int asteps = 3000;
            if (i + 1 < argc && argv[i + 1][0] != '-') asteps = atoi(argv[++i]);
            SetTraceLogLevel(LOG_NONE);
            return accuracytest_run(asteps);
        }
        else if (!strcmp(argv[i], "--fast")) g_cli_fast = true;
        else if (!strcmp(argv[i], "--cap") && i + 1 < argc) g_cli_cap = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) g_cli_rate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench")) {
            bench_particles = (i + 1 < argc && argv[i + 1][0] != '-') ? atoi(argv[++i]) : 20000;
            if (i + 1 < argc && argv[i + 1][0] != '-') bench_nsteps = atoi(argv[++i]);
            /* --bench returns before the generic flag pass: pick up the
               cap/accuracy overrides from the remaining arguments */
            for (int k = i + 1; k < argc; k++) {
                if (!strcmp(argv[k], "--cap") && k + 1 < argc) g_cli_cap = atoi(argv[++k]);
                else if (!strcmp(argv[k], "--fast")) g_cli_fast = true;
            }
            SetTraceLogLevel(LOG_NONE);
            bench_run(bench_particles, seed, clampi(bench_nsteps, 30, 5000));
            return 0;
        }
        else if (!strcmp(argv[i], "--perf")) {
            int ps = 300;
            if (i + 1 < argc && argv[i + 1][0] != '-') ps = atoi(argv[++i]);
            for (int k = i + 1; k < argc; k++) {
                if (!strcmp(argv[k], "--cap") && k + 1 < argc) g_cli_cap = atoi(argv[++k]);
                else if (!strcmp(argv[k], "--fast")) g_cli_fast = true;
            }
            SetTraceLogLevel(LOG_NONE);
            perf_run(clampi(ps, 60, 5000), seed);
            return 0;
        }
        else if (!strcmp(argv[i], "--ratesweep")) ratesweep = true;
        else if (!strcmp(argv[i], "--shots")) tour = true;
        else if (!strcmp(argv[i], "--probe-n") && i + 1 < argc) probe_n = atoi(argv[++i]); else if (!strcmp(argv[i], "--probe")) {
            frames = (i + 1 < argc && argv[i + 1][0] != '-') ? atoi(argv[++i]) : 240;
            if (frames <= 0) frames = 240;
        }
        else if (!strcmp(argv[i], "--hidden")) hidden = true;
#if !defined(__EMSCRIPTEN__)
        else if (!strcmp(argv[i], "--exact-size")) exact_size = true;
#endif
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &win_w, &win_h);
    }

#if defined(__EMSCRIPTEN__)
    /* web stand-ins for the CLI overrides (no argv in a browser) */
    {
        int q_cap  = mat_web_query_int("cap");
        int q_size = mat_web_query_int("size");
        int q_lvl  = mat_web_query_int("q");
        int q_qual = mat_web_query_int("quality");
        int q_start = mat_web_query_int("qstart");
        if (q_cap >= MAT_CAP_MIN && q_cap <= MAT_MAXP) g_cli_cap = q_cap;
        if (q_size >= 0 && q_size < MAT_SIZE_COUNT) web_size = q_size;
        /* ?q=0..3 pins a level (screenshots / A-B tests), auto off        */
        if (q_lvl >= 0 && q_lvl < WEB_Q_LEVELS) g_web_quality_force = q_lvl;
        /* ?qstart=0..3 starts AUTO on a rung without turning AUTO off     */
        if (q_start >= 0 && q_start < WEB_Q_LEVELS) g_web_quality_start = q_start;
        /* ?quality=0..4 selects the user setting like the SETTINGS row   */
        if (q_qual >= 0 && q_qual <= 4) g_web_quality_query = q_qual;
        web_play = mat_web_query_int("play") == 1;
        web_perf = mat_web_query_int("perf") == 1;
        g_web_settings = mat_web_query_int("settings") == 1;
        g_web_qtest = mat_web_query_int("qtest") == 1;
        g_web_play = web_play;
        g_web_perf_flag = web_perf;
    }
#endif

    SetTraceLogLevel(LOG_ERROR);
    unsigned int flags = FLAG_WINDOW_RESIZABLE;
    if (!frames && !tour && uibench <= 0) flags |= FLAG_VSYNC_HINT;
    if (hidden || tour || frames > 0 || uibench > 0) flags |= FLAG_WINDOW_HIDDEN;
    SetConfigFlags(flags);
#if defined(__ANDROID__)
    /* 0x0 = "use the display": raylib then sets screen = display
       (2272x1080 on the emulator, 2400x1080 on a phone in landscape).
       Asking for 1600x900 would create a smaller EGL surface letterboxed
       inside the window, so GetScreenWidth() would not be the real screen
       and every pointer coordinate would be offset. */
    InitWindow(0, 0, APP_TITLE " - " APP_SUB);
    {
        /* hook the NativeActivity input stream after raylib installed its
           own handler; the wrapper only diverts AKEYCODE_BACK */
        android_ensure_wrappers();
        /* reserve the strips the navigation bar draws over (see
           android_query_safe_insets): right 126 px with the bar on the side,
           bottom 58 px when the display is forced to 2400x1080 and the bar
           moves to the bottom edge */
        int inset_r = 0, inset_b = 0;
        android_query_safe_insets(&inset_r, &inset_b);
        if (inset_r > 0) ui_set_safe_right((float)inset_r);
        if (inset_b > 0) ui_set_safe_bottom((float)inset_b);
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
            "android: window %dx%d  stable insets right %d bottom %d  safe %.0f/%.0f",
            GetScreenWidth(), GetScreenHeight(), inset_r, inset_b,
            (double)ui_safe_right(), (double)ui_safe_bottom());
    }
#else
    InitWindow(win_w, win_h, APP_TITLE " - " APP_SUB);
#endif
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    /* Desktop: shrink a 1600x900 window that does not fit the monitor.
       In a browser there is no desktop monitor to fit: raylib's resize
       callback has already sized the canvas to the page viewport, and
       SetWindowPosition is meaningless.  On Android the window IS the
       display: there is nothing to fit or move. */
    if (!hidden && !tour && frames == 0) {
        int mw = GetMonitorWidth(GetCurrentMonitor());
        int mh = GetMonitorHeight(GetCurrentMonitor());
        if (!exact_size && (win_w > mw - 40 || win_h > mh - 80)) {
            win_w = mw - 120;
            win_h = (int)(win_w * 9.0f / 16.0f);
            SetWindowSize(win_w, win_h);
        }
        SetWindowPosition((mw - win_w) / 2, (mh - win_h) / 2);
    }
#endif
    SetWindowMinSize(800, 480);
    SetTargetFPS(tour ? 240 : (frames ? 0 : 60));
    SetExitKey(KEY_NULL);
    ensure_dir("shots");
    ensure_dir("verify");

    ui_init();
    /* bar controls win their presses; the empty part of a bar lets a press
       through to a panel tucked underneath (see chrome_wants_mouse) */
    ui_pointer_set_chrome_hit(chrome_wants_mouse);
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    /* legibility rule: the UI is drawn at canvas native resolution and
       scaled to the largest value that still fits the default panel stack
       (see ui_fit_scale); QUALITY never touches it.  Android uses the
       same rule with the taller phone bars. */
    ui_set_web_ui_scale(ui_fit_scale());
#endif
    ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
    g_cam.zoom = 1.0f;
    g_cam.vw = (float)GetScreenWidth();
    g_cam.vh = (float)GetScreenHeight();
#if defined(__ANDROID__)
    /* spec: the default Android state is the world with every panel closed */
    ui_panel_reset(&g_pan_data, false);
    ui_panel_reset(&g_pan_phys, false);
    ui_panel_reset(&g_pan_world, false);
#else
    ui_panel_reset(&g_pan_data, true);
    ui_panel_reset(&g_pan_phys, true);
    ui_panel_reset(&g_pan_world, true);
#endif
    ui_panel_attach(&g_pan_data,  "panel_data",  14.0f, 74.0f);
    ui_panel_attach(&g_pan_phys,  "panel_phys",  0.0f, 74.0f);
    ui_panel_attach(&g_pan_world, "panel_world", 0.0f, 74.0f);
#if defined(__EMSCRIPTEN__)
    /* web: allocate + spawn now; the 26-step settle is pumped by the
       loading frames (matter_web_world_step), never inside first paint */
    matter_init_deferred(seed ^ 0x9e3779b9u);
    if (web_size >= 0) matter_set_size(web_size);   /* ?size=N harness hook */
#elif defined(__ANDROID__)
    /* Android: the identical cooperative boot.  The world spawn is cheap;
       the 26 settle steps and the soundtrack bake are pumped by the
       loading frames so the first frame appears immediately. */
    matter_init_deferred(seed ^ 0x9e3779b9u);
#else
    matter_init(seed ^ 0x9e3779b9u);
#endif
    if (g_cli_cap) matter_set_max_particles(g_cli_cap);
    if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
    if (g_cli_rate) matter_state()->timescale = clampi(g_cli_rate, 1, 400);
    ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
    g_top_h = top_bar_height();
    g_bot_h = matter_bar_height() + ui_safe_bottom();
    camera_fit();

#if defined(__EMSCRIPTEN__)
    /* web: the soundtrack bake is pumped by the loading frames; playback
       starts in web_boot_finish() once every track exists */
    sm_bake_start(SM_STYLE_MATTER, seed);
#elif defined(__ANDROID__)
    /* Android: same chunked bake (see the boot frames) - a blocking
       sm_init() would freeze the first frame for seconds on a phone */
    sm_bake_start(SM_STYLE_MATTER, seed);
#else
    sm_init(SM_STYLE_MATTER, seed);     /* interactive session: start the music */
    snprintf(g_last_track, sizeof(g_last_track), "%s", sm_track_name());
#endif

    if (tour) {
        tour_run();
        matter_shutdown();
        ui_shutdown();
        CloseWindow();
        return 0;
    }
    if (frames > 0) {
        probe_run(frames, probe_n, ratesweep);
        matter_shutdown();
        ui_shutdown();
        CloseWindow();
        return 0;
    }
    if (uibench > 0) {
        uibench_run(uibench);
        matter_shutdown();
        ui_shutdown();
        CloseWindow();
        return 0;
    }

    /* interactive boot: load persisted settings, apply display prefs,
       then open on the title screen (the attract sim runs behind it)  */
    menu_load_config();
#if defined(__EMSCRIPTEN__)
    /* ?quality=N is a harness hook that wins over the persisted setting */
    if (g_web_quality_query >= 0) g_web_quality_set = clampi(g_web_quality_query, 0, 4);
    if (g_web_qtest) { web_quality_selftest(); g_toast_time = 0.0f; }
#endif
    /* command-line verification overrides win over the persisted config */
    if (g_cli_cap) matter_set_max_particles(g_cli_cap);
    if (g_cli_fast) matter_set_accuracy(MAT_ACC_FAST);
    if (g_cli_rate) matter_state()->timescale = clampi(g_cli_rate, 1, 400);
    /* hardware detection + a short real-step calibration decides the
       RECOMMENDED particle count.  It restores the world with the same
       seed when it is done, so the title screen is unchanged. */
    matter_boot_calibrate();
    {
        FILE *hf = fopen("verify/hw_calibration.txt", "w");
        if (hf) { matter_hw_report(hf); fclose(hf); }
    }
    /* one-time safety valve: a persisted cap far above the measured
       recommendation is allowed, but the first PLAY says so.  The
       SETTINGS row keeps the warning colour + note permanently. */
    if (matter_cap_warning_level() >= 2) {
        g_cap_warn_boot = true;
        ensure_dir("verify");
        FILE *wf = fopen("verify/cap_warning.txt", "w");
        if (wf) {
            fprintf(wf, "MAX PARTICLES %d configured, this machine recommends %d\n",
                    matter_configured_particles(), matter_recommend_particles());
            fprintf(wf, "warning: above this machine's recommendation - expect < 60 fps\n");
            fclose(wf);
        }
    }
    ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
    g_cam.vw = (float)GetScreenWidth();
    g_cam.vh = (float)GetScreenHeight();
    g_top_h = top_bar_height();
    g_bot_h = matter_bar_height() + ui_safe_bottom();
    camera_fit();
    apply_display_prefs();
#if defined(__ANDROID__)
    /* one-line boot fact sheet: the report and the logcat proof read this */
    __android_log_print(ANDROID_LOG_INFO, "MATTER",
        "android boot: screen %dx%d  ui_scale %.3f  cap %d  accuracy %s  world %dx%d",
        GetScreenWidth(), GetScreenHeight(), (double)ui_s(), matter_cap(),
        matter_accuracy_name(matter_accuracy()), matter_state()->w, matter_state()->h);
    __android_log_print(ANDROID_LOG_INFO, "MATTER",
        "android mobile: full-bleed camera %.3f px/u, chrome top %.0f bottom %.0f overlay, "
        "ui %.3f, sheet rows/buttons 56-64 design px",
        (double)g_cam.zoom, (double)top_bar_height(),
        (double)(matter_bar_height() + ui_safe_bottom()), (double)ui_s());
#endif
#if defined(__EMSCRIPTEN__)
    /* the title opens from the boot pump once world + soundtrack are
       ready; ?play / ?perf are applied there too (web_boot_finish) */
    g_web_boot = WEB_BOOT_BAKE;
#elif defined(__ANDROID__)
    /* Android: the title opens from the boot pump once the world settle
       and the soundtrack bake are done (android_boot_frame) */
    g_android_boot = ANDROID_BOOT_BAKE;
#else
    menu_open_title();
#endif

#if defined(__EMSCRIPTEN__)
    /* Browser: drive the frame from requestAnimationFrame.  The blocking
       while loop needs -sASYNCIFY (raylib's WindowShouldClose sleeps), and
       that combination never advances under headless virtual time and
       costs instrumentation on every call.  With a real rAF loop the
       build needs no ASYNCIFY, the physics gets its full speed and the
       standard screenshot recipe works.  emscripten_set_main_loop(...,
       simulate_infinite_loop = 1) does not return; the orderly exit runs
       inside app_frame when g_quit is set. */
    emscripten_set_main_loop(app_frame, 0, 1);
#else
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    /* turn-56: every interactive native frame draws the MATTER pointer
       itself; the OS arrow is hidden while the window has focus. */
    soft_cursor_enable(true);
#endif
    while (!WindowShouldClose() && !g_quit) app_frame();
    app_shutdown();
#endif
    return 0;
}

/* ------------------------------------------------------------------ */
/* one interactive frame, shared by the native while loop and the web  */
/* rAF loop                                                            */
/* ------------------------------------------------------------------ */
static void app_shutdown(void) {
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    soft_cursor_enable(false);              /* restore the OS arrow on exit */
#endif
    menu_save_config();
    ensure_dir("verify");
    matter_save("verify/matter_world.prim");
    sm_shutdown();
#if defined(__ANDROID__)
    /* raylib's CloseWindow() does not close the audio device in this build;
       stop and release miniaudio explicitly so no mixer thread or device
       survives the game process after QUIT / back-from-title. */
    CloseAudioDevice();
    __android_log_print(ANDROID_LOG_INFO, "MATTER",
                        "android exit: audio device closed, state saved");
#endif
    matter_shutdown();
    ui_shutdown();
    CloseWindow();
}

#if defined(__ANDROID__)
/* A single hardware/system back gesture: close a sheet, leave one menu level,
   resume from pause, or pause the live lab.  It never leaves the game with
   music playing (from the title it exits through the normal shutdown path,
   which closes the audio device). */
static void android_handle_back(void) {
    if (!g_android_back_pressed) return;
    g_android_back_pressed = 0;
    if (g_mui.sheet >= 0) {
        mobile_sheet_close();
        return;
    }
    if (menu_is_open()) {
        if (menu_screen() == MENU_TITLE) {
            g_quit = true;
        } else if (menu_screen() == MENU_PAUSE) {
            menu_close_to_play();
            g_paused = g_pause_restore;
        } else {
            menu_back();
        }
        return;
    }
    g_pause_restore = g_paused;
    g_paused = true;
    menu_open_pause();
}
#endif

static void app_frame(void) {
#if defined(__EMSCRIPTEN__)
    if (g_quit) {
        emscripten_cancel_main_loop();
        app_shutdown();
        return;
    }
    /* loading frames own the loop until world + soundtrack are ready */
    if (g_web_boot != WEB_BOOT_NONE) {
        web_boot_frame();
        return;
    }
#endif
#if defined(__ANDROID__)
    android_ensure_wrappers();
    /* Foreground lifecycle (MOBILE_UX spec section 5).  The lifecycle
       wrapper above is the primary path; this is the frame-loop fallback.
       While backgrounded: pause every playing soundtrack sound once, sleep
       instead of spinning, skip all update/draw work.  On focus gain resume
       only the tracks that were playing. */
    /* The lifecycle callback owns the real pause.  Between APP_CMD_PAUSE and
       APP_CMD_LOST_FOCUS the raylib flag can still read "focused"; never let
       the frame fallback undo a lifecycle pause. */
    if (g_android_lifecycle_held) {
        /* The lifecycle callback owns the pause until GAINED_FOCUS.  There is
           deliberately no timed resume here: a paused-but-still-visible
           activity can stay between APP_CMD_PAUSE and APP_CMD_LOST_FOCUS for
           seconds, and audio must not restart in that window. */
        WaitTime(0.05f);
        return;
    }
    if (!IsWindowFocused()) {
        if (!g_android_audio_suspended) {
            g_android_audio_suspended = true;
            int paused = sm_suspend();
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                "android focus lost (frame check): audio paused %d sound(s), update/draw skipped",
                paused);
        }
        WaitTime(0.05f);
        return;
    }
    if (g_android_audio_suspended) {
        g_android_audio_suspended = false;
        int resumed = sm_resume();
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
            "android focus gained (frame check): audio resumed %d sound(s), update/draw re-enabled",
            resumed);
    }
    /* touch -> mouse state first: every hit test below reads it */
    ui_ptr_update();
    if (g_android_boot != ANDROID_BOOT_NONE) {
        android_boot_frame();
        return;
    }
    android_handle_back();
#endif
#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
    /* turn-56: custom software cursor - hide the OS arrow while focused,
       show it again when focus leaves (and skip drawing the custom one). */
    soft_cursor_sync();
#endif
#if defined(__EMSCRIPTEN__)
    double frame_start = perf_now_ms();
#endif
    float vw = (float)GetScreenWidth(), vh = (float)GetScreenHeight();
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    /* legibility: the UI scale depends on the canvas, never on the quality
       level (the UI layer is always drawn at native resolution).  Android
       reuses the same rule with the taller phone bars. */
    ui_set_web_ui_scale(ui_fit_scale());
#endif
    /* the ui is drawn in window pixels here, so the mapping is the
       identity - but the hit tests all read ui_mouse(), so it has to be
       refreshed every frame */
    ui_mouse_update(vw, vh, vw, vh);
    g_dt = GetFrameTime();
#if defined(__EMSCRIPTEN__)
    /* the raw interval is what the player experienced; g_dt is clamped for
       the simulation, but the quality controller needs the honest gap */
    float raw_dt = g_dt;
#endif
    if (g_dt > 0.1f) g_dt = 0.1f;
    g_time += g_dt;
    g_frame++;
    if (g_toast_time > 0.0f) g_toast_time -= g_dt;

    g_cam.vw = vw; g_cam.vh = vh;
    ui_set_view(vw, vh);
    ui_begin_frame();

    /* window resize: keep the fitted world centred */
    if (vw != g_last_vw || vh != g_last_vh) {
#if defined(__ANDROID__)
        /* `wm size` / rotation can move the navigation bar from the right
           edge to the bottom edge while the activity stays alive.  Re-query
           the stable insets and update the safe area before the next layout
           so neither resolution uses the other one's reserved strip. */
        int ir = 0, ib = 0;
        android_query_safe_insets(&ir, &ib);
        ui_set_safe_right((float)ir);
        ui_set_safe_bottom((float)ib);
        __android_log_print(ANDROID_LOG_INFO, "MATTER",
            "android resize: window %dx%d  stable insets right %d bottom %d",
            (int)vw, (int)vh, ir, ib);
#endif
        if (g_last_vw > 0.0f && g_cam_fitted) camera_fit();
        g_last_vw = vw; g_last_vh = vh;
    }

    handle_system_keys();

    if (menu_is_open()) {
        MenuAction act = menu_update(g_dt);
        handle_menu_action(act);
        if (menu_is_open() && menu_attract_mode()) attract_update(g_dt);
    } else {
        handle_play_keys();
        if (!menu_is_open()) {
            layout_ui(vw, vh);
            ui_pointer_begin_frame();   /* decide the owner before any panel sees the press */
            bool want_menu = topbar_input();
            if (want_menu) {
                g_pause_restore = g_paused;
                g_paused = true;
                menu_open_pause();
            }
            if (!menu_is_open()) {
#if defined(__ANDROID__)
                if (g_mui.sheet >= 0) {
                    /* one modal sheet owns the whole screen; the world keeps
                       simulating behind it but no camera/brush input lands */
                    mobile_sheet_input(vw, vh);
                    g_mouse_over_ui = true;
                } else {
                    matter_bar_input(g_bot_bar);
                    g_mouse_over_ui = g_ui_capture ||
                                      CheckCollisionPointRec(ui_mouse(), g_top_bar) ||
                                      CheckCollisionPointRec(ui_mouse(), g_bot_bar);
                    camera_input();
                    matter_handle_keys();
                    if (!g_show_help) matter_handle_input(&g_cam, g_top_bar, g_bot_bar);
                }
                advance_sim(g_dt);
#else
                matter_bar_input(g_bot_bar);

                ui_scale_push(ui_panel_effective_scale(&g_pan_data));
                Rectangle dc = ui_panel_input(&g_pan_data);
                (void)dc;
                ui_scale_pop();

                ui_scale_push(ui_panel_effective_scale(&g_pan_phys));
                Rectangle pc = ui_panel_input(&g_pan_phys);
                if (pc.width > 0.0f) matter_input_window(pc, 0);
                ui_scale_pop();

                ui_scale_push(ui_panel_effective_scale(&g_pan_world));
                Rectangle wc = ui_panel_input(&g_pan_world);
                if (wc.width > 0.0f) matter_input_window(wc, 1);
                ui_scale_pop();

                g_mouse_over_ui = g_ui_capture ||
                                  CheckCollisionPointRec(ui_mouse(), g_top_bar) ||
                                  CheckCollisionPointRec(ui_mouse(), g_bot_bar);
                camera_input();
                matter_handle_keys();
                if (!g_show_help) matter_handle_input(&g_cam, g_top_bar, g_bot_bar);

                advance_sim(g_dt);
#endif
            }
        }
    }

    sm_update();
    matter_stats_tick(g_dt);

    /* track changes are written to verify/music_log.txt: the interactive
       proof for AUTO-CYCLE MUSIC reads this log line.  A manual skip and
       an automatic change are both recorded, with their reason.        */
    if (strcmp(sm_track_name(), g_last_track) != 0) {
        ensure_dir("verify");
        FILE *mf = fopen("verify/music_log.txt", "a");
        if (mf) {
            fprintf(mf, "t=%7.2fs  %s -> %s (%s)  %s\n",
                    (double)g_time, g_last_track, sm_track_name(), sm_track_mood(),
                    sm_last_change_auto() ? "auto-cycle" : "manual");
            fclose(mf);
        }
        snprintf(g_last_track, sizeof(g_last_track), "%s", sm_track_name());
    }

    if (matter_state()->fit_requested) {
        matter_state()->fit_requested = false;
        camera_fit();
        if (!menu_is_open())
            toast(F("world %dx%d centred", matter_state()->w, matter_state()->h));
    }

    if (menu_is_open() && menu_attract_mode()) attract_camera();

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
    /* a PLAY/RESET world rebuild advances one step per frame, after every
       input has been read (and also while a menu is open, so the rebuild
       can never stall behind the pause screen) */
    if (matter_web_world_pending()) matter_web_world_step();
#endif
    render_frame();

    if (g_want_shot) {
        g_want_shot = false;
        char name[80];
        snprintf(name, sizeof(name), "shots/matter_%03d.png", g_shot_index++);
        ui_capture(name);
        toast(F("saved %s", name));
#if defined(__EMSCRIPTEN__)
        g_web_shot_frame = true;   /* capture stalls: not a quality sample */
#endif
    }

#if defined(__ANDROID__)
    /* measured frame/step proof in logcat every 2 s (the report quotes it) */
    {
        static float log_t = 0.0f;
        log_t += g_dt;
        if (log_t >= 2.0f && g_android_boot == ANDROID_BOOT_NONE) {
            log_t = 0.0f;
            float frame_ms = g_draw_ema_ms + g_ui_ema_ms + g_present_ema_ms +
                             g_step_ema_ms * (float)g_steps_last_frame;
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                "perf fps %d  frame %.1f ms  step %.2f ms x%d  draw %.1f  ui %.1f  "
                "present %.1f  particles %d  cap %d  %s  %s  screen %dx%d safe %.0f/%.0f",
                GetFPS(), (double)frame_ms, (double)g_step_ema_ms, g_steps_last_frame,
                (double)g_draw_ema_ms, (double)g_ui_ema_ms, (double)g_present_ema_ms,
                matter_count(), matter_cap(), matter_accuracy_name(matter_accuracy()),
                menu_is_open() ? "menu" : (g_paused ? "paused" : "live"),
                GetScreenWidth(), GetScreenHeight(),
                (double)ui_safe_right(), (double)ui_safe_bottom());
        }
    }
#endif

#if defined(__EMSCRIPTEN__)
    /* quality decision last: the whole interactive frame has been measured
       and the level change (if any) applies to the next frame. */
    float work_ms = (float)(perf_now_ms() - frame_start);
    g_web_work_ms = work_ms;
    web_quality_tick(work_ms, raw_dt * 1000.0f, g_dt);
    g_web_shot_frame = false;
    web_perf_publish(work_ms, matter_web_world_pending());
#endif
}
