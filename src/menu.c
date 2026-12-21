/* =====================================================================
   menu.c : MATTER title screen, pause menu, settings, guide, credits
   ---------------------------------------------------------------------
   Design rules used throughout:
     * the simulation is drawn by main.c first; this module only lays a
       scrim and the menu over it, so the attract world stays visible;
     * one palette, one font family, one set of ui_text helpers;
     * every list has a shared, sliding focus highlight and both mouse
       and keyboard drive it;
     * the guide's slider rows are generated from matter_param_info(),
       which reads the same PARAMS table the PHYSICS panel draws.
   ===================================================================== */
#include "menu.h"
#include "matter.h"
#include "sim_music.h"
#if defined(__ANDROID__)
#include <android/log.h>           /* measured gesture evidence            */
#endif

#define MENU_PI 6.2831853f

/* ------------------------------------------------------------------ */
/* state                                                              */
/* ------------------------------------------------------------------ */
typedef enum {
    RK_ACTION = 0, RK_SLIDER, RK_TOGGLE, RK_CYCLE, RK_HEADER
} RowKind;

typedef struct {
    Rectangle r;
    RowKind   kind;
    int       focus;          /* -1 for a section header               */
    const char *label;
    char      value[64];
    int       vi, vmin, vmax, step;
} MenuRow;

typedef struct {
    Rectangle panel;
    MenuRow   row[24];
    int       n, nfocus;
    Rectangle note;           /* settings footnote                     */
    Rectangle back_btn;       /* guide header button                   */
    Rectangle guide_view;
    float     guide_h, guide_max, guide_colw, guide_gap;
} MenuLayout;

static struct {
    MenuScreen screen, parent;
    int        focus;
    float      fade, sel_y, sel_h, scroll;
    float      t;
    int        drag_row;
    bool       guide_drag;
    float      guide_drag_y;
    bool       scripted;
    bool       cfg_dirty;
    bool       cfg_enabled;
    int        fullscreen;    /* preference, applied by main.c         */
    int        fps;           /* 60 / 120 / 144 / 0 (vsync)            */
    int        max_particles; /* configured MAX PARTICLES (want)       */
    int        accuracy;      /* MAT_ACC_EXACT / MAT_ACC_FAST          */
    UiNumField num;           /* MAX PARTICLES text field state        */
    bool       cap_warn_banner;   /* one-time "above recommendation"    */
    bool       cap_warned;        /* banner already shown this session  */
    int        music_sel;         /* highlighted jukebox row            */
    int        music_drag;        /* volume slider drag (-1 = off)      */
    int        mobile_settings_tab; /* Android: 0..4 setting sections   */
    float      settings_scroll;     /* Android: settings page scroll    */
    bool       settings_drag;
    float      settings_drag_y;
    float      settings_scroll_start;
    float      ui_freeze_s;         /* Android: layout frozen mid-drag  */
    bool       ui_freeze;
    bool       mouse_valid;         /* hover needs a real move since the screen opened */
    Vector2    last_mouse;
} g = { .fps = 60, .max_particles = 20000, .accuracy = 0,
        .sel_y = -1000.0f, .sel_h = 40.0f, .music_drag = -1 };

static const char *TITLE_NAMES[6] = {
    "PLAY", "SETTINGS", "MUSIC", "GUIDE", "CREDITS", "QUIT"
};
static const char *TITLE_DESC[6] = {
    "start a fresh laboratory",
    "audio, display and performance",
    "the jukebox: every generated track",
    "every control and every slider",
    "how this program was made",
    "save the world and exit"
};
static const char *PAUSE_NAMES[6] = {
    "RESUME", "SETTINGS", "MUSIC", "GUIDE", "RESTART", "QUIT TO TITLE"
};

static const int FPS_OPTS[4] = { 60, 120, 144, 0 };
static const char *FPS_LABELS[4] = { "60 FPS", "120 FPS", "144 FPS", "VSYNC" };

/* AUTO-CYCLE row: seconds per track, or -1 for "after each track ends" */
static const float AUTOCYCLE_VALUES[4] = { 0.0f, 60.0f, 120.0f, -1.0f };
static const char *AUTOCYCLE_LABELS[4] = { "OFF", "60 S", "120 S", "TRACK END" };

static int autocycle_index(void) {
    float v = sm_autocycle();
    for (int i = 0; i < 4; i++) if (fabsf(v - AUTOCYCLE_VALUES[i]) < 0.5f) return i;
    return 2;
}

/* ------------------------------------------------------------------ */
/* tiny helpers                                                       */
/* ------------------------------------------------------------------ */
static int  wrapi(int v, int n);
static void mark_dirty(void);
static Color ca(Color c, float a);

/* The menu pages are laid out inside the usable area: on Android the system
   navigation bar is drawn over the native window (right edge with the bar
   on the side, bottom edge when it is at the bottom), and a page centered on
   the raw window would run under it.  0 on desktop/web. */
static float menu_vw(void) { return ui_vw() - ui_safe_right(); }
static float menu_vh(void) { return ui_vh() - ui_safe_bottom(); }

static float msc(void) {
    float s = ui_s();
#if defined(__ANDROID__)
    /* Phone menus: 2.4-2.9x design units at 100 %, i.e. 14-17 dp body text
       and 52-60 dp rows at the reference 420/440 dpi.  The old hard 2.9 cap
       silently stopped the UI growing at ~105 % on a 2272x1080 phone; the
       scale now follows UI SCALE and the layouts that cannot reflow (title,
       pause, music) take a per-screen fit below, with an on-screen note.
       Settings/guide/credits reflow by scrolling, so they scale fully. */
    s *= 0.92f;
    if (s < 1.9f) s = 1.9f;
    return s;
#else
    if (s < 0.80f) s = 0.80f;
    float cap = (menu_vh() - 24.0f) / 620.0f;
    if (cap < 0.62f) cap = 0.62f;
    return fminf(s, cap);
#endif
}

/* SETTINGS (turn-50): two columns of grouped cards.  Left: AUDIO /
   INTERFACE / DISPLAY.  Right: PERFORMANCE / SYSTEM.  The whole page is
   ~610 design px tall at 100 % - 606 px with the web QUALITY row - so it
   fits 1024x576 at the 0.90 readability floor without shrinking type. */
#define SETTINGS_PAGE_H 610.0f
static float settings_s(void) {
#if defined(__ANDROID__)
    /* While the UI SCALE slider is being dragged the page keeps the scale it
       had at pointer-down.  Otherwise every value step would re-lay the row
       under the finger out and feed the new geometry back into the drag. */
    if (g.ui_freeze) return g.ui_freeze_s;
    return msc();
#else
    float s = msc();
    float fit = (menu_vh() - 12.0f) / SETTINGS_PAGE_H;
    if (fit < s) s = fit;
    /* turn-56: narrow portrait windows (900x1200) at a raised UI SCALE
       cannot hold two 940*s columns: at 115-145 % the labels ran into the
       value column and the footnote left the panel.  Fit the page scale to
       the width as well (msc itself only knows the height). */
    float wfit = menu_vw() / 850.0f;
    if (wfit < s) s = wfit;
    if (s < 0.62f) s = 0.62f;
    return s;
#endif
}

#if defined(__ANDROID__)
/* Five settings sections become five tap tabs; only the active section's
   rows are built.  DISPLAY and SYSTEM lost their desktop-only rows
   (FULLSCREEN, RESET LAYOUT); see the footer note on those tabs. */
#define MSEC_COUNT 5
static const char *MSEC_NAMES[MSEC_COUNT] = { "AUDIO", "INTERFACE", "DISPLAY", "PERFORMANCE", "SYSTEM" };
static const int MSEC_N[MSEC_COUNT] = { 3, 2, 1, 4, 1 };
static const int MSEC_IDS[MSEC_COUNT][4] = {
    { 0, 1, 2, -1 },
    { 3, 4, -1, -1 },
    { 6, -1, -1, -1 },
    { 7, 8, 9, 10 },
    { 11, -1, -1, -1 }
};

/* Header / rows / footer positions.  At 145 % the type is large, so the
   header gets proportionally tighter and the rows area scrolls; this keeps
   both the 2400x1080 and 2272x1080 windows usable without shrinking text. */
typedef struct {
    float pad, title_px, sub_px, title_y, sub_y;
    float tab_y, tab_h, rows_y, view_h, footer_y;
} SettingsMetrics;

static SettingsMetrics settings_metrics(void) {
    float s = settings_s();
    Rectangle p = { 20.0f * s, 12.0f * s,
                    menu_vw() - 40.0f * s, menu_vh() - 24.0f * s };
    bool tight = s > 3.2f;
    SettingsMetrics m;
    m.pad      = 22.0f * s;
    m.title_px = (tight ? 27.0f : 34.0f) * s;
    m.sub_px   = (tight ? 13.0f : 14.0f) * s;
    m.title_y  = p.y + (tight ? 6.0f : 12.0f) * s;
    m.sub_y    = p.y + (tight ? 34.0f : 50.0f) * s;
    m.tab_y    = p.y + (tight ? 52.0f : 74.0f) * s;
    m.tab_h    = (tight ? 42.0f : 52.0f) * s;
    m.rows_y   = p.y + (tight ? 98.0f : 140.0f) * s;
    m.footer_y = p.y + p.height - (tight ? 18.0f : 28.0f) * s;
    m.view_h   = m.footer_y - m.rows_y - 8.0f * s;
    if (m.view_h < 40.0f) m.view_h = 40.0f;
    return m;
}

static Rectangle mobile_settings_panel(void) {
    float s = settings_s(), vw = menu_vw(), vh = menu_vh();
    return (Rectangle){ 20.0f * s, 12.0f * s, vw - 40.0f * s, vh - 24.0f * s };
}

static Rectangle mobile_settings_back(Rectangle p) {
    float s = settings_s();
    bool tight = s > 3.2f;
    float h = (tight ? 48.0f : 56.0f) * s;
    float w = ui_w("CLOSE", 15.0f * s) + 52.0f * s;
    return (Rectangle){ p.x + p.width - 22.0f * s - w,
                        p.y + (tight ? 3.0f : 7.0f) * s, w, h };
}

static void mobile_settings_tabs(Rectangle *out) {
    Rectangle p = mobile_settings_panel();
    SettingsMetrics mt = settings_metrics();
    float s = settings_s();
    float gap = 8.0f * s;
    float w = (p.width - 2.0f * mt.pad - gap * (MSEC_COUNT - 1)) / (float)MSEC_COUNT;
    for (int i = 0; i < MSEC_COUNT; i++)
        out[i] = (Rectangle){ p.x + mt.pad + (float)i * (w + gap),
                              mt.tab_y, w, mt.tab_h };
    {
        static float logged = -1.0f;
        if (fabsf(s - logged) > 0.0005f) {
            logged = s;
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                "android settings: scale %.3f tabs y %.0f-%.0f centers %.0f %.0f %.0f %.0f %.0f "
                "rows y %.0f view %.0f footer %.0f",
                (double)s, (double)mt.tab_y, (double)(mt.tab_y + mt.tab_h),
                (double)(out[0].x + out[0].width * 0.5f),
                (double)(out[1].x + out[1].width * 0.5f),
                (double)(out[2].x + out[2].width * 0.5f),
                (double)(out[3].x + out[3].width * 0.5f),
                (double)(out[4].x + out[4].width * 0.5f),
                (double)mt.rows_y, (double)mt.view_h, (double)mt.footer_y);
        }
    }
}

/* One column's worth of rows for a section; rows alternate columns. */
static float settings_content_h(int tab) {
    float s = settings_s();
    float col[2] = { 0.0f, 0.0f };
    tab = clampi(tab, 0, MSEC_COUNT - 1);
    for (int i = 0; i < MSEC_N[tab]; i++) {
        int id = MSEC_IDS[tab][i];
        if (id < 0) continue;
        col[i & 1] += (id == 7 ? 84.0f : 58.0f) * s + 8.0f * s;
    }
    return fmaxf(col[0], col[1]);
}

static float settings_max_scroll(int tab) {
    SettingsMetrics mt = settings_metrics();
    return fmaxf(0.0f, settings_content_h(tab) - mt.view_h);
}

static Rectangle mobile_settings_view(int tab) {
    SettingsMetrics mt = settings_metrics();
    (void)tab;
    return (Rectangle){ 20.0f * settings_s() + 14.0f * settings_s(), mt.rows_y,
                        menu_vw() - (40.0f + 28.0f) * settings_s(), mt.view_h };
}
#endif

static bool cap_is_preset(int cap) {    for (int i = 0; i < MAT_CAP_LADDER_N; i++)
        if (MAT_CAP_LADDER[i] == cap) return true;
    return false;
}

static int cap_ladder_index(int cap) {
    int best = 0;
    for (int i = 1; i < MAT_CAP_LADDER_N; i++)
        if (abs(MAT_CAP_LADDER[i] - cap) < abs(MAT_CAP_LADDER[best] - cap)) best = i;
    return best;
}

static int cap_want(void) { return matter_configured_particles(); }
static int cap_effective(void) { return matter_max_particles(); }

static void apply_cap(int want) {
    want = clampi(want, MAT_CAP_MIN, MAT_MAXP);
    matter_set_max_particles(want);
    g.max_particles = matter_configured_particles();
    mark_dirty();
}

static float g_cap_field_x = 0.0f;   /* set while the settings row is drawn */

/* text cursor for the mouse: nearest caret slot to the click position */
static void cap_set_caret_from_mouse(float mx) {
    if (!ui_num_active(&g.num)) return;
    float s = settings_s();
    float base = g_cap_field_x + 9.0f * s;
    float px = 15.0f * s;
    int best = 0;
    float bd = 1e9f;
    for (int k = 0; k <= g.num.len; k++) {
        char pre[UI_NUM_MAXLEN + 1];
        memcpy(pre, g.num.text, (size_t)k);
        pre[k] = '\0';
        float x = base + ui_w(pre, px);
        float d = fabsf(mx - x);
        if (d < bd) { bd = d; best = k; }
    }
    ui_num_set_caret(&g.num, best);
}

static Rectangle cap_field_rect(const MenuRow *r) {
    float s = settings_s();
#if defined(__ANDROID__)
    /* at 145 % the fixed 170 design-px field would sit on top of the
       MAX PARTICLES label; take only the space the label leaves */
    float label_w = ui_w(r->label, 17.0f * s) + 16.0f * s + 24.0f * s;
    float fw = fminf(170.0f * s, r->r.width - label_w - 14.0f * s);
    fw = fmaxf(85.0f * s, fw);
    float fh = 42.0f * s;
    return (Rectangle){ r->r.x + r->r.width - 14.0f * s - fw,
                        r->r.y + 8.0f * s, fw, fh };
#else
    float fw = 186.0f * s, fh = 32.0f * s;
    return (Rectangle){ r->r.x + r->r.width - 14.0f * s - fw,
                        r->r.y + 4.0f * s, fw, fh };
#endif
}

/* 16000 -> "16 000" (thin space groups of three, easier to scan) */
static void fmt_count_buf(int v, char *b, size_t n) {
    if (v >= 1000) snprintf(b, n, "%d %03d", v / 1000, v % 1000);
    else snprintf(b, n, "%d", v);
}

static const char *fmt_count(int v) {
    static char b[32];
    fmt_count_buf(v, b, sizeof(b));
    return b;
}

/* ---- MAX PARTICLES editing helpers -------------------------------- */
static bool cap_shift(void) {
    return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
}

static void cap_begin_edit(void) {
    ui_num_begin(&g.num, cap_want(), UI_NUM_MAXLEN);
}

static void cap_nudge(int dir) {
    int step = cap_shift() ? 100 : 1000;
    int want = cap_want() + dir * step;
    want = clampi(want, MAT_CAP_MIN, MAT_MAXP);
    apply_cap(want);
}

static void cap_commit_edit(void) {
    int v = 0;
    if (ui_num_commit(&g.num, &v, MAT_CAP_MIN, MAT_MAXP)) apply_cap(v);
}

static void cap_apply_preset(int dir) {
    int cur = cap_ladder_index(cap_want());
    if (!cap_is_preset(cap_want())) {
        /* first click on a typed value snaps to the nearest preset */
        apply_cap(MAT_CAP_LADDER[cur]);
        return;
    }
    int idx = wrapi(cur + dir, MAT_CAP_LADDER_N);
    apply_cap(MAT_CAP_LADDER[idx]);
}

/* warning copy for the tall MAX PARTICLES row:
   line a = world-capacity limit, line b = machine recommendation.
   Returns the colour level (2 red, 1 amber, 0 normal).                 */
static int cap_warning_text(char *a, size_t na, char *b, size_t nb, bool *limited) {
    static const char *SZN[MAT_SIZE_COUNT] = { "SMALL", "MEDIUM", "LARGE" };
    int want = cap_want();
    int eff = cap_effective();
    int rec = matter_recommend_particles();
    int lvl = matter_cap_warning_level();
    char wv[24], ev[24], rv[24];
    a[0] = '\0';
    b[0] = '\0';
    *limited = eff < want;
    if (eff < want) {
        int sz = matter_state()->size_preset;
        fmt_count_buf(matter_world_capacity_for_size(sz), wv, sizeof(wv));
        fmt_count_buf(eff, ev, sizeof(ev));
        snprintf(a, na, "%s holds %s - live cap %s; select a larger world for the rest",
                 SZN[clampi(sz, 0, MAT_SIZE_COUNT - 1)], wv, ev);
    }
    if (lvl >= 1) {
        fmt_count_buf(rec, rv, sizeof(rv));
        snprintf(b, nb, "above this machine's recommendation (%s) - expect < 60 fps", rv);
    }
    if (*limited && lvl >= 2) return 2;
    if (lvl >= 1 || *limited) return lvl >= 2 ? 2 : 1;
    return 0;
}

static Color cap_warn_colour(int level, bool limited, float fade) {
    if (level >= 2) return ca((Color){ 255, 104, 96, 255 }, fade);
    if (level >= 1 || limited) return ca((Color){ 255, 190, 90, 255 }, fade);
    return ca(pal()->accent2, fade);
}

static void set_accuracy(int mode) {
    g.accuracy = mode == MAT_ACC_FAST ? MAT_ACC_FAST : MAT_ACC_EXACT;
    matter_set_accuracy(g.accuracy);
    mark_dirty();
}

static float guide_s(void) {
    /* The field guide follows UI SCALE like every other page.  It used to
       read only the window height, so at UI SCALE 145 % the title, menus and
       lab panels grew while the guide stayed exactly as it was at 100 % (and
       at 85 % it never shrank).  The guide reflows and scrolls, so growing
       the type only costs scroll distance; the clip rectangle, scrollbar and
       scroll limits all read guide_s() and follow. */
    /* turn-56: base this on the same width-guarded base scale every other
       screen gets (ui_s without the user multiplier), not on vh alone.
       On 900x1200 the old vh/900 rule asked for 1.333 while the rest of
       the UI was 1.0, so at UI SCALE 115-145 % the guide's two columns
       were too narrow for their own 30-32 px type and the intro line and
       PARAMS rows ran into the right column. */
    float base = ui_s() / fmaxf(0.01f, ui_scale_user());
    float gs = clampf(base, 0.92f, 1.45f) * ui_scale_user();
    if (gs < 0.78f) gs = 0.78f;
    return gs;
}

static Color ca(Color c, float a) {
    a = clampf(a, 0.0f, 1.0f);
    c.a = (unsigned char)((float)c.a * a + 0.5f);
    return c;
}

/* turn-56: shrink ONE text run so it fits maxw (never enlarges it).  The
   desktop menus pre-fit their whole page scale to the window; this is the
   last-resort guard for prose lines and value columns that still run wide
   on a narrow portrait window with a raised UI SCALE (900x1200 @ 115-145 %). */
static float fit_px(const char *text, float px, float maxw) {
    if (!text || !*text || maxw <= 0.0f) return px;
    float w = ui_w(text, px);
    if (w > maxw && w > 0.01f) {
        px *= maxw / w;
        if (px < 7.0f) px = 7.0f;
    }
    return px;
}

static int wrapi(int v, int n) {
    if (n <= 0) return 0;
    v %= n;
    return v < 0 ? v + n : v;
}

static bool key_enter(void) {
    return IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER);
}

static int music_pct(void) {
    return (sm_volume() * 100 + 6) / 12;
}

static int ui_pct(void) {
    return clampi((int)(ui_scale_user() * 100.0f + 0.5f), 85, 145);
}

#if defined(__ANDROID__)
/* The 100 % menu scale (without the user multiplier).  Fitted screens show
   their effective percentage relative to this, so the note is honest even
   when the phone itself is already scaled by the panel fit. */
static float msc_at_one(void) {
    return (ui_s() / fmaxf(0.85f, ui_scale_user())) * 0.92f;
}

/* fixed-height screens (title, pause, music) take the largest scale that
   still fits; everything else reflows and uses the full UI SCALE value */
static float mobile_fit_h(float design_h) {
    float avail = menu_vh() - 20.0f;
    float fit = avail / design_h;
    float s = msc();
    return fit < s ? fit : s;
}

static void mobile_fit_note(float x, float y, float used, float requested,
                            float base, bool right_aligned, float fade) {
    if (used >= requested - 0.01f) return;  /* nothing was clamped */
    int req = ui_pct();
    int got = (int)(used / fmaxf(0.01f, base) * 100.0f + 0.5f);
    char b[128];
    snprintf(b, sizeof(b), "UI %d%% - this screen is fitted to %d%%", req, got);
    float px = 13.0f * used;
    float w = ui_w(b, px);
    if (right_aligned) x -= w;
    ui_text(b, x, y, px, ca(pal()->accent2, 0.9f * fade));
}

/* six title cards and a 3x2 pause grid are fixed-height; they take the
   largest scale that keeps every card and the footer on screen */
static float title_s(void) { return mobile_fit_h(336.0f); }
static float pause_s(void) { return mobile_fit_h(316.0f); }
#endif

static int fps_index(void) {
    for (int i = 0; i < 4; i++) if (FPS_OPTS[i] == g.fps) return i;
    return 0;
}

static bool fps_valid(int v) {
    for (int i = 0; i < 4; i++) if (FPS_OPTS[i] == v) return true;
    return false;
}

static void mark_dirty(void) { g.cfg_dirty = true; }

/* ------------------------------------------------------------------ */
/* guide clipping: raylib's scissor is unreliable inside a render      */
/* texture on this build, so the guide culls lines against its view    */
/* rectangle explicitly instead.                                       */
/* ------------------------------------------------------------------ */
static bool  g_clip_on = false;
static float g_clip_y0 = 0.0f, g_clip_y1 = 0.0f;

static bool clip_ok(float y, float h) {
    /* whole-line containment: a half-scrolled line must not bleed into
       the fixed header or footer, so it is dropped until it fits.     */
    return !g_clip_on || (y >= g_clip_y0 && y + h <= g_clip_y1);
}

/* ------------------------------------------------------------------ */
/* text: tracked wordmark, wrapped paragraphs                         */
/* ------------------------------------------------------------------ */
static float tracked_w(const char *s, float px, float tracking) {
    float w = 0.0f;
    char b[2] = { 0, 0 };
    for (const char *p = s; *p; p++) {
        b[0] = *p;
        w += ui_w_display(b, px) + tracking;
    }
    return w > 0.0f ? w - tracking : 0.0f;
}

static void tracked_text(const char *s, float x, float y, float px, float tracking, Color c) {
    char b[2] = { 0, 0 };
    for (const char *p = s; *p; p++) {
        b[0] = *p;
        ui_text_display(b, x, y, px, c);
        x += ui_w_display(b, px) + tracking;
    }
}

/* turn-51: tracked display text whose letters blend from colour a on the
   first glyph to colour b on the last - gives the wordmark a quiet
   left-to-right sheen (and a soft shadow pass when used for depth) */
static void tracked_text_grad(const char *s, float x, float y, float px, float tracking,
                              Color a, Color b) {
    int n = (int)strlen(s);
    if (n <= 0) return;
    char ch[2] = { 0, 0 };
    for (int i = 0; i < n; i++) {
        ch[0] = s[i];
        float t = (n > 1) ? (float)i / (float)(n - 1) : 0.0f;
        Color c = {
            (unsigned char)((float)a.r + ((float)b.r - (float)a.r) * t),
            (unsigned char)((float)a.g + ((float)b.g - (float)a.g) * t),
            (unsigned char)((float)a.b + ((float)b.b - (float)a.b) * t),
            a.a
        };
        ui_text_display(ch, x, y, px, c);
        x += ui_w_display(ch, px) + tracking;
    }
}

/* word wrap; returns the height it used / would use */
static float wrap_text(const char *text, float x, float y, float w, float px,
                       Color c, bool draw) {
    const float lh = px * 1.32f;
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
            if (draw && clip_ok(yy, lh)) ui_text(line, x, yy, px, c);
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
        if (draw && clip_ok(yy, lh)) ui_text(line, x, yy, px, c);
        yy += lh;
    }
    return yy - y;
}

/* ------------------------------------------------------------------ */
/* drawn logo mark: three animated particle orbits                    */
/* ------------------------------------------------------------------ */
static void orbit_mark(float cx, float cy, float r, float t, float fade) {
    Color a1 = ca(pal()->accent, 0.46f * fade);
    Color a2 = ca(pal()->accent2, 0.95f * fade);
    Color dim = ca(pal()->accent, 0.24f * fade);
    float s = msc();

    /* turn-51: a soft two-stop bloom behind the mark gives the wordmark a
       lit emblem instead of a flat line drawing */
    {
        Color gi = ca(pal()->accent, 0.22f * fade);
        Color go = ca(pal()->accent, 0.0f);
        DrawCircleGradient((Vector2){ cx, cy }, r * 1.85f, gi, go);
        Color ci = ca(pal()->accent2, 0.20f * fade);
        Color co = ca(pal()->accent2, 0.0f);
        DrawCircleGradient((Vector2){ cx, cy }, r * 0.85f, ci, co);
    }

    for (int ring = 0; ring < 3; ring++) {
        float tilt = -0.62f + (float)ring * 0.62f;
        float ecc = 0.34f + (float)ring * 0.11f;
        float spin = t * (0.10f + (float)ring * 0.035f) + (float)ring * 1.7f;
        float px = 0.0f, py = 0.0f;
        for (int i = 0; i <= 48; i++) {
            float a = spin + (float)i * MENU_PI * 2.0f / 48.0f;
            float lx = cosf(a) * r;
            float ly = sinf(a) * r * ecc;
            float x = cx + lx * cosf(tilt) - ly * sinf(tilt);
            float yy = cy + lx * sinf(tilt) + ly * cosf(tilt);
            if (i > 0) DrawLineEx((Vector2){ px, py }, (Vector2){ x, yy },
                                  (ring == 1 ? 1.25f : 0.8f) + 0.6f * s,
                                  ring == 1 ? a2 : a1);
            px = x; py = yy;
        }
        /* two particles per orbit with a small fading tail dot */
        for (int k = 0; k < 2; k++) {
            float a = t * (0.55f + (float)ring * 0.2f) * (k == 0 ? 1.0f : -0.72f) +
                      (float)ring * 2.1f + (k == 0 ? 0.0f : MENU_PI);
            for (int tail = 2; tail >= 0; tail--) {
                float aa = a - (float)tail * 0.16f * (k == 0 ? 1.0f : -1.0f);
                float lx = cosf(aa) * r, ly = sinf(aa) * r * ecc;
                float mx = cx + lx * cosf(tilt) - ly * sinf(tilt);
                float my = cy + lx * sinf(tilt) + ly * cosf(tilt);
                if (tail == 0) {
                    DrawCircleV((Vector2){ mx, my }, fmaxf(3.0f, 4.6f * s),
                                ca(pal()->accent2, 0.18f * fade));
                    DrawCircleV((Vector2){ mx, my }, fmaxf(1.4f, 1.9f * s), a2);
                } else {
                    DrawCircleV((Vector2){ mx, my }, fmaxf(0.8f, 1.1f * s),
                                ca(pal()->accent2, 0.30f * fade / (float)tail));
                }
            }
        }
    }
    /* nucleus: glow, solid core and a white hot centre */
    {
        Color ng = ca(pal()->accent2, 0.30f * fade);
        Color no = ca(pal()->accent2, 0.0f);
        DrawCircleGradient((Vector2){ cx, cy }, r * 0.36f, ng, no);
    }
    DrawCircleV((Vector2){ cx, cy }, fmaxf(2.0f, r * 0.105f), a2);
    DrawCircleV((Vector2){ cx, cy }, fmaxf(1.0f, r * 0.045f), ca((Color){ 255, 255, 255, 255 }, fade));
    DrawCircleLinesV((Vector2){ cx, cy }, r * 0.24f, dim);
}

/* turn-51: the right-hand "matter field" reticle on the title screen.
   A large, calm orbital diagram - soft accent bloom, concentric field
   rings, a full tick ring with majors, slow dashed sweep arcs, three
   tilted orbits with trailing particles and a few fixed stars.  It is
   decorative only and sits in low alphas, so the attract cloud and the
   menu column stay the focus. */
static void title_motif(float cx, float cy, float R, float t, float fade, float s) {
    Color a1 = ca(pal()->accent, 0.30f * fade);
    Color a2 = ca(pal()->accent2, 0.42f * fade);
    Color faint = ca(pal()->accent, 0.15f * fade);
    Color faint2 = ca(pal()->accent2, 0.16f * fade);

    {
        Color gi = ca(pal()->accent, 0.075f * fade);
        Color go = ca(pal()->accent, 0.0f);
        DrawCircleGradient((Vector2){ cx, cy }, R * 1.55f, gi, go);
        Color ci = ca(pal()->accent2, 0.05f * fade);
        Color co = ca(pal()->accent2, 0.0f);
        DrawCircleGradient((Vector2){ cx, cy }, R * 0.62f, ci, co);
    }

    /* concentric field rings + dashed inner ring */
    DrawCircleLinesV((Vector2){ cx, cy }, R, a1);
    DrawCircleLinesV((Vector2){ cx, cy }, R * 0.74f, faint);
    DrawCircleLinesV((Vector2){ cx, cy }, R * 0.46f, faint2);
    for (int i = 0; i < 36; i++) {
        float ang = (float)i * MENU_PI / 18.0f + t * 0.018f;
        Vector2 p0 = { cx + cosf(ang) * R * 0.60f, cy + sinf(ang) * R * 0.60f };
        Vector2 p1 = { cx + cosf(ang + 0.07f) * R * 0.60f, cy + sinf(ang + 0.07f) * R * 0.60f };
        DrawLineEx(p0, p1, fmaxf(1.0f, 1.0f * s), ca(pal()->accent, 0.20f * fade));
    }

    /* tick ring: 72 ticks around the outer circle, every sixth a major */
    for (int i = 0; i < 72; i++) {
        float ang = (float)i * MENU_PI * 2.0f / 72.0f - MENU_PI * 0.5f;
        bool major = (i % 6) == 0;
        float r0 = R + 3.0f * s;
        float r1 = R + (major ? 12.0f : 6.0f) * s;
        DrawLineEx((Vector2){ cx + cosf(ang) * r0, cy + sinf(ang) * r0 },
                   (Vector2){ cx + cosf(ang) * r1, cy + sinf(ang) * r1 },
                   fmaxf(1.0f, (major ? 1.5f : 1.0f) * s),
                   major ? a2 : ca(pal()->accent, 0.24f * fade));
    }

    /* two slow dashed sweep arcs hugging the outer ring */
    for (int arc = 0; arc < 2; arc++) {
        float base = t * (arc == 0 ? 0.06f : -0.042f) + (float)arc * 2.6f;
        for (int k = 0; k < 8; k++) {
            float a0 = base + (float)k * 0.05f;
            float a1a = a0 + 0.028f;
            float rr = R - 3.0f * s;
            DrawLineEx((Vector2){ cx + cosf(a0) * rr, cy + sinf(a0) * rr },
                       (Vector2){ cx + cosf(a1a) * rr, cy + sinf(a1a) * rr },
                       fmaxf(1.2f, 1.9f * s), ca(pal()->accent2, 0.60f * fade));
        }
    }

    /* three tilted orbits with trailing particles */
    for (int ring = 0; ring < 3; ring++) {
        float tilt = -0.95f + (float)ring * 0.72f;
        float ecc = 0.32f + (float)ring * 0.10f;
        float spin = t * (0.05f + (float)ring * 0.02f) + (float)ring * 1.3f;
        float rr = R * (0.80f - (float)ring * 0.06f);
        Color rc = ca(pal()->accent, (ring == 1 ? 0.36f : 0.22f) * fade);
        float ppx = 0.0f, ppy = 0.0f;
        for (int i = 0; i <= 48; i++) {
            float ang = spin + (float)i * MENU_PI * 2.0f / 48.0f;
            float lx = cosf(ang) * rr, ly = sinf(ang) * rr * ecc;
            float x = cx + lx * cosf(tilt) - ly * sinf(tilt);
            float yy = cy + lx * sinf(tilt) + ly * cosf(tilt);
            if (i > 0) DrawLineEx((Vector2){ ppx, ppy }, (Vector2){ x, yy },
                                  fmaxf(0.9f, 1.1f * s), rc);
            ppx = x; ppy = yy;
        }
        for (int k = 0; k < 2; k++) {
            float a = t * (0.22f + (float)ring * 0.07f) * (k == 0 ? 1.0f : -0.8f) +
                      (float)ring * 2.1f + (k == 0 ? 0.0f : MENU_PI);
            for (int tail = 2; tail >= 0; tail--) {
                float aa = a - (float)tail * 0.17f * (k == 0 ? 1.0f : -1.0f);
                float lx = cosf(aa) * rr, ly = sinf(aa) * rr * ecc;
                float mx = cx + lx * cosf(tilt) - ly * sinf(tilt);
                float my = cy + lx * sinf(tilt) + ly * cosf(tilt);
                if (tail == 0) {
                    DrawCircleV((Vector2){ mx, my }, fmaxf(3.0f, 4.6f * s),
                                ca(pal()->accent2, 0.20f * fade));
                    DrawCircleV((Vector2){ mx, my }, fmaxf(1.4f, 2.0f * s),
                                ca(pal()->accent2, 0.92f * fade));
                } else {
                    DrawCircleV((Vector2){ mx, my }, fmaxf(0.9f, 1.3f * s),
                                ca(pal()->accent2, 0.34f * fade / (float)tail));
                }
            }
        }
    }

    /* fixed field stars scattered around the reticle (deterministic) */
    {
        static const float ST[12][2] = {
            { -1.22f, -0.72f }, { 1.18f, -0.86f }, { 1.32f, 0.38f }, { -1.05f, 0.92f },
            { 0.46f, -1.28f }, { -0.62f, -1.22f }, { 0.92f, 1.24f }, { -0.86f, 0.52f },
            { 0.34f, 1.30f }, { -1.30f, 0.16f }, { 1.06f, -0.28f }, { -0.32f, -0.98f }
        };
        for (int i = 0; i < 12; i++) {
            float tw = 0.65f + 0.35f * sinf(t * 0.9f + (float)i * 1.7f);
            DrawCircleV((Vector2){ cx + ST[i][0] * R, cy + ST[i][1] * R },
                        fmaxf(0.8f, (i % 3 == 0 ? 1.8f : 1.1f) * s),
                        ca(pal()->accent2, (i % 3 == 0 ? 0.62f : 0.36f) * tw * fade));
        }
    }

    /* centre crosshair (the orbits have no nucleus here - they are a field) */
    {
        float l = 9.0f * s;
        DrawLineEx((Vector2){ cx - l, cy }, (Vector2){ cx + l, cy }, fmaxf(1.0f, 1.0f * s), a2);
        DrawLineEx((Vector2){ cx, cy - l }, (Vector2){ cx, cy + l }, fmaxf(1.0f, 1.0f * s), a2);
        DrawCircleLinesV((Vector2){ cx, cy }, 4.0f * s, a2);
    }

    /* editorial caption under the reticle */
    {
        const char *cap = "FIG. 01   -   LIVE MATTER FIELD";
        float px = UI_T_MICRO * s;
        float tw = tracked_w(cap, px, 0.18f * px);
        float ty = cy + R + 36.0f * s;
        tracked_text(cap, cx - tw * 0.5f, ty, px, 0.18f * px, ca(pal()->dim, 0.95f * fade));
        float ly = ty + px * 0.5f;
        DrawLineEx((Vector2){ cx - tw * 0.5f - 46.0f * s, ly },
                   (Vector2){ cx - tw * 0.5f - 12.0f * s, ly },
                   fmaxf(1.0f, 1.0f * s), ca(pal()->accent, 0.5f * fade));
        DrawLineEx((Vector2){ cx + tw * 0.5f + 12.0f * s, ly },
                   (Vector2){ cx + tw * 0.5f + 46.0f * s, ly },
                   fmaxf(1.0f, 1.0f * s), ca(pal()->accent, 0.5f * fade));
    }
}

/* ------------------------------------------------------------------ */
/* chrome                                                             */
/* ------------------------------------------------------------------ */
static void draw_scrim(float strength, float fade, bool title_gradient) {
    /* the scrim dims the WHOLE window, including the system-bar strip */
    float vw = ui_vw(), vh = ui_vh();
    DrawRectangle(0, 0, (int)vw, (int)vh,
                  (Color){ 0, 0, 0, (unsigned char)(strength * fade) });
    if (title_gradient) {
        /* turn-51: the left column keeps a strong scrim for the wordmark
           while the gradient releases sooner so the attract cloud shows
           its real theme colour in the middle of the screen */
        DrawRectangleGradientH(0, 0, (int)(vw * 0.74f), (int)vh,
                               (Color){ 0, 0, 0, (unsigned char)(126.0f * fade) },
                               (Color){ 0, 0, 0, 0 });
    }
    DrawRectangleGradientV(0, 0, (int)vw, (int)(vh * 0.18f),
                           (Color){ 0, 0, 0, (unsigned char)(80.0f * fade) },
                           (Color){ 0, 0, 0, 0 });
    DrawRectangleGradientV(0, (int)(vh * 0.80f), (int)vw, (int)(vh * 0.20f),
                           (Color){ 0, 0, 0, 0 },
                           (Color){ 0, 0, 0, (unsigned char)(90.0f * fade) });
}

static void corner_marks(float inset, float len, Color c) {
    /* Android: keep the decorative frame inside the safe area, not under the
       navigation bar (already excluded by menu_vw) */
    float vw = menu_vw(), vh = menu_vh();
    DrawLineEx((Vector2){ inset, inset }, (Vector2){ inset + len, inset }, 1.0f, c);
    DrawLineEx((Vector2){ inset, inset }, (Vector2){ inset, inset + len }, 1.0f, c);
    DrawLineEx((Vector2){ vw - inset, inset }, (Vector2){ vw - inset - len, inset }, 1.0f, c);
    DrawLineEx((Vector2){ vw - inset, inset }, (Vector2){ vw - inset, inset + len }, 1.0f, c);
    DrawLineEx((Vector2){ inset, vh - inset }, (Vector2){ inset + len, vh - inset }, 1.0f, c);
    DrawLineEx((Vector2){ inset, vh - inset }, (Vector2){ inset, vh - inset - len }, 1.0f, c);
    DrawLineEx((Vector2){ vw - inset, vh - inset }, (Vector2){ vw - inset - len, vh - inset }, 1.0f, c);
    DrawLineEx((Vector2){ vw - inset, vh - inset }, (Vector2){ vw - inset, vh - inset - len }, 1.0f, c);
}

static void screen_panel(Rectangle p, float fade, Color accent) {
    Color fill = pal()->panel;
    fill.a = 255;
    float s = msc();
    /* turn-51: every centered page gets a deeper soft shadow and a header
       wash spilling from the top-left accent strip, so SETTINGS / GUIDE /
       CREDITS / MUSIC / PAUSE read as lit glass cards, not flat boxes */
    DrawRectangleRounded((Rectangle){ p.x + 4.0f, p.y + 7.0f, p.width, p.height }, 0.06f, 6,
                         (Color){ 0, 0, 0, (unsigned char)(90.0f * fade) });
    ui_panel(p, ca(fill, fade), ca(accent, 0.85f * fade));
    float wash_h = fminf(p.height * 0.24f, 130.0f * s);
    DrawRectangleGradientV((int)(p.x + 1.0f), (int)(p.y + 1.0f),
                           (int)fmaxf(1.0f, p.width - 2.0f), (int)wash_h,
                           ca(accent, 0.075f * fade), ca(accent, 0.0f));
    float lead = fmaxf(48.0f, 52.0f * s);
    float tail = fminf(p.width * 0.35f, 240.0f * s);
    DrawRectangle((int)(p.x + 1.0f), (int)p.y, (int)lead, 2, ca(accent, 0.95f * fade));
    if (tail > lead + 1.0f)
        DrawRectangleGradientH((int)(p.x + 1.0f + lead), (int)p.y, (int)(tail - lead), 2,
                               ca(accent, 0.80f * fade), ca(accent, 0.0f));
    DrawRectangle((int)(p.x + 1.0f), (int)p.y,
                  (int)fminf(lead - 2.0f, 18.0f * s), 2,
                  ca((Color){ 255, 255, 255, 255 }, 0.55f * fade));
}

/* ------------------------------------------------------------------ */
/* config: matter.cfg next to the executable                          */
/* ------------------------------------------------------------------ */
static void config_path(char *buf, int n) {
#if defined(__EMSCRIPTEN__)
    /* No executable directory in a browser (raylib returns "/").  A plain
       relative name lands in the Emscripten MEMFS root for this session;
       the shell mirrors it to localStorage so settings survive a reload
       (see web/shell.html). */
    snprintf(buf, (size_t)n, "matter.cfg");
#elif defined(__ANDROID__)
    /* Android: GetApplicationDirectory() resolves /proc/self/exe, i.e.
       /system/bin/ - read-only.  A plain relative name is the correct
       answer: raylib's -Wl,--wrap=fopen redirects it to
       internalDataPath/matter.cfg (/data/data/<pkg>/files), which is the
       app's private, persistent storage.  Verified with
       `adb shell run-as com.arcnova.matter ls -l files`. */
    snprintf(buf, (size_t)n, "matter.cfg");
#else
    const char *dir = GetApplicationDirectory();
    if (dir && *dir) {
        int l = (int)strlen(dir);
        if (dir[l - 1] == '/' || dir[l - 1] == '\\') snprintf(buf, (size_t)n, "%smatter.cfg", dir);
        else snprintf(buf, (size_t)n, "%s/matter.cfg", dir);
    } else {
        snprintf(buf, (size_t)n, "matter.cfg");
    }
#endif
}

void menu_load_config(void) {
    int vol = 9, muted = 0, ui = 100, theme = 0, full = 0, fps = 60, autocycle = 120;
#if defined(__EMSCRIPTEN__)
    /* no cfg on a first visit: the web defaults from matter.h apply */
    int maxp = MAT_WEB_DEFAULT_CAP, accuracy = (MAT_WEB_DEFAULT_ACC == MAT_ACC_FAST) ? 1 : 0;
    int quality = 0;              /* QUALITY defaults to AUTO */
#elif defined(__ANDROID__)
    /* no cfg on a first launch: the Android defaults from matter.h apply
       (8 000 particles, SIM ACCURACY FAST).  A saved matter.cfg overrides
       them, so a value changed in SETTINGS survives the relaunch. */
    int maxp = MAT_ANDROID_DEFAULT_CAP;
    int accuracy = (MAT_ANDROID_DEFAULT_ACC == MAT_ACC_FAST) ? 1 : 0;
#else
    int maxp = 20000, accuracy = 0;
#endif
    char path[512];
    config_path(path, (int)sizeof(path));
    FILE *f = fopen(path, "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            char key[64];
            int v;
            /* new format: every line is key=value; scalar settings are
               integers, panel layout records are comma lists.  Unknown
               keys are ignored, so old and new matter.cfg files both
               load (backward-compatible parser).  Panel records MUST be
               tested first: their first field is an integer too. */
            if (!strncmp(line, "panel_", 6)) {
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                char *val = eq + 1;
                size_t vl = strlen(val);
                while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r' ||
                                  val[vl - 1] == ' ' || val[vl - 1] == '\t')) val[--vl] = '\0';
                ui_panel_layout_load(line, val);
                continue;
            }
            if (sscanf(line, "%63[^=]=%d", key, &v) == 2) {
                if (!strcmp(key, "music_volume")) vol = v;
                else if (!strcmp(key, "music_muted")) muted = v;
                else if (!strcmp(key, "music_autocycle")) autocycle = v;
                else if (!strcmp(key, "ui_scale")) ui = v;
                else if (!strcmp(key, "theme")) theme = v;
                else if (!strcmp(key, "fullscreen")) full = v;
                else if (!strcmp(key, "fps_limit")) fps = v;
                else if (!strcmp(key, "max_particles")) maxp = v;
                else if (!strcmp(key, "sim_accuracy")) accuracy = v;
#if defined(__EMSCRIPTEN__)
                else if (!strcmp(key, "quality")) quality = v;
#endif
                continue;
            }
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *val = eq + 1;
            while (*val == ' ' || *val == '\t') val++;
            size_t vl = strlen(val);
            while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r' ||
                              val[vl - 1] == ' ' || val[vl - 1] == '\t')) val[--vl] = '\0';
            ui_panel_layout_load(line, val);
        }
        fclose(f);
    }
    sm_set_volume(clampi(vol, 0, 12));
    if ((muted != 0) != sm_muted()) sm_toggle_mute();
    if (autocycle != 0 && autocycle != 60 && autocycle != 120 && autocycle != -1) autocycle = 120;
    sm_set_autocycle((float)autocycle);
    ui_scale_set_user((float)clampi(ui, 85, 145) / 100.0f);
    pal_set((Theme)clampi(theme, 0, THEME_COUNT - 1));
    g.fullscreen = full ? 1 : 0;
    g.fps = fps_valid(fps) ? fps : 60;
    /* MAX PARTICLES is now a free numeric setting: keep the configured
       value (the world's density capacity only limits the live cap), so
       a 45 000 setting survives a boot in MEDIUM and applies in LARGE. */
    int want_cap = clampi(maxp, MAT_CAP_MIN, MAT_MAXP);
    g.max_particles = want_cap;
    matter_set_max_particles(g.max_particles);
    g.accuracy = accuracy == 1 ? MAT_ACC_FAST : MAT_ACC_EXACT;
    matter_set_accuracy(g.accuracy);
#if defined(__EMSCRIPTEN__)
    /* a fixed quality level survives the reload and disables AUTO; the
       level itself is applied by main.c's boot once the window is up */
    menu_quality_restore(clampi(quality, 0, 4));
#endif
    g.num.active = false;
    g.cap_warn_banner = false;
    g.cap_warned = false;
    g.cfg_dirty = false;
    g.cfg_enabled = true;
}

void menu_save_config(void) {
    if (!g.cfg_enabled) return;
    char path[512];
    config_path(path, (int)sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# MATTER settings - written by the settings menu\n");
    fprintf(f, "music_volume=%d\n", sm_volume());
    fprintf(f, "music_muted=%d\n", sm_muted() ? 1 : 0);
    fprintf(f, "music_autocycle=%.0f\n", (double)sm_autocycle());
    fprintf(f, "ui_scale=%d\n", ui_pct());
    fprintf(f, "theme=%d\n", (int)pal_theme());
    fprintf(f, "fullscreen=%d\n", g.fullscreen ? 1 : 0);
    fprintf(f, "fps_limit=%d\n", g.fps);
    fprintf(f, "max_particles=%d\n", matter_configured_particles());
    fprintf(f, "sim_accuracy=%d\n", g.accuracy);
#if defined(__EMSCRIPTEN__)
    fprintf(f, "quality=%d\n", menu_quality_setting());
#endif
    /* panel layout: key=x,y,scale,collapsed,placed (see common.c) */
    ui_panel_layout_save(f);
    fclose(f);
    g.cfg_dirty = false;
}

bool menu_fullscreen_pref(void) { return g.fullscreen != 0; }
int  menu_fps_pref(void) { return g.fps; }

void menu_sync_fullscreen(void) {
    /* turn-50: F11 / FULLSCREEN uses borderless-windowed fullscreen on
       desktop so the OS cursor stays visible; count that as fullscreen */
    int f = (IsWindowFullscreen() || IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) ? 1 : 0;
    if (f != g.fullscreen) { g.fullscreen = f; mark_dirty(); }
}

/* ------------------------------------------------------------------ */
/* screen transitions                                                 */
/* ------------------------------------------------------------------ */
static void enter_screen(MenuScreen s, MenuScreen parent) {
    if (g.screen != s) {
        g.fade = g.scripted ? 1.0f : 0.0f;
        g.sel_y = -1000.0f;
        g.scroll = 0.0f;
        g.drag_row = -1;
        g.guide_drag = false;
        g.focus = 0;
        g.settings_scroll = 0.0f;
        g.settings_drag = false;
        g.ui_freeze = false;
    }
    g.screen = s;
    g.parent = parent;
    g.last_mouse = ui_mouse();
    /* a screen that opens under a resting cursor must not treat that cursor
       as "moved": the first menu frame compares against a last_mouse that
       may be stale (0,0 before the first ui_mouse_update), which used to
       hand keyboard focus to whatever row the pointer happened to sit on
       (e.g. the title opening with the pointer over GUIDE, then ENTER opened
       the guide instead of PLAY).  Require one real mouse movement. */
    g.mouse_valid = false;
}

void menu_open_title(void)   { enter_screen(MENU_TITLE, MENU_TITLE); }
void menu_open_pause(void)   { enter_screen(MENU_PAUSE, MENU_PAUSE); }
void menu_open_credits(void) { enter_screen(MENU_CREDITS, MENU_TITLE); }

void menu_open_settings(void) {
    MenuScreen parent = (g.screen == MENU_PAUSE || g.parent == MENU_PAUSE) ? MENU_PAUSE : MENU_TITLE;
    enter_screen(MENU_SETTINGS, parent);
    g.num.active = false;
#if defined(__ANDROID__)
    g.mobile_settings_tab = 0;
    g.focus = 0;
#endif
    /* one-time boot warning: only if the configured cap is far above the
       measured recommendation (1.5x).  The row keeps a persistent colour
       + note; the banner appears once per session. */
    g.cap_warn_banner = false;
    if (!g.cap_warned && matter_cap_warning_level() >= 2) {
        g.cap_warn_banner = true;
        g.cap_warned = true;
    }
}

void menu_open_music(void) {
    MenuScreen parent = (g.screen == MENU_PAUSE || g.parent == MENU_PAUSE) ? MENU_PAUSE : MENU_TITLE;
    enter_screen(MENU_MUSIC, parent);
    int n = sm_track_count();
    int cur = sm_track_index();
    if (cur < 0 || cur >= n) cur = 0;
    g.music_sel = (n > 0) ? cur : 0;
    g.focus = (n > 0) ? g.music_sel : 0;
    g.music_drag = -1;
}

void menu_open_guide(void) {
    MenuScreen parent = (g.screen == MENU_PAUSE || g.parent == MENU_PAUSE) ? MENU_PAUSE : MENU_TITLE;
    enter_screen(MENU_GUIDE, parent);
}

void menu_close_to_play(void) {
    g.screen = MENU_NONE;
    g.parent = MENU_NONE;
    g.drag_row = -1;
    g.guide_drag = false;
    g.music_drag = -1;
    g.fade = 0.0f;
}

void menu_back(void) {
    if (g.screen == MENU_SETTINGS) {
        /* leaving the page commits nothing that was still being typed:
           the field's value is only applied on ENTER / click-outside */
        ui_num_cancel(&g.num);
        g.cap_warn_banner = false;
        menu_save_config();
    }
    if (g.screen == MENU_MUSIC) {
        /* volume / mute / auto-cycle live on this page too */
        g.music_drag = -1;
        menu_save_config();
    }
    if (g.screen == MENU_NONE || g.screen == MENU_TITLE) return;
    if (g.screen == MENU_PAUSE) { menu_close_to_play(); return; }
    MenuScreen parent = g.parent == MENU_PAUSE ? MENU_PAUSE : MENU_TITLE;
    enter_screen(parent, parent);
}

bool menu_num_editing(void) { return ui_num_active(&g.num); }

bool menu_is_open(void) { return g.screen != MENU_NONE; }
MenuScreen menu_screen(void) { return g.screen; }

bool menu_attract_mode(void) {
    return g.screen != MENU_NONE && g.screen != MENU_PAUSE && g.parent == MENU_TITLE;
}

void menu_skip_animation(void) {
    g.scripted = true;
    g.fade = 1.0f;
}

/* ------------------------------------------------------------------ */
/* layout builders                                                    */
/* ------------------------------------------------------------------ */
static void add_header(MenuLayout *L, const char *label, float x, float *y,
                       float w, float h) {
    MenuRow *r = &L->row[L->n++];
    memset(r, 0, sizeof(*r));
    r->r = (Rectangle){ x, *y, w, h };
    r->kind = RK_HEADER;
    r->focus = -1;
    r->label = label;
    *y += h;
}

static void add_row(MenuLayout *L, int focus, RowKind kind, const char *label,
                    float x, float *y, float w, float h,
                    int vmin, int vmax, int step, int vi, const char *value) {
    MenuRow *r = &L->row[L->n++];
    memset(r, 0, sizeof(*r));
    r->r = (Rectangle){ x, *y, w, h };
    r->kind = kind;
    r->focus = focus;
    r->label = label;
    r->vmin = vmin;
    r->vmax = vmax;
    r->step = step;
    r->vi = vi;
    if (value) snprintf(r->value, sizeof(r->value), "%s", value);
    if (focus + 1 > L->nfocus) L->nfocus = focus + 1;
    *y += h;
}

/* turn-50 title geometry: one vertical rhythm for the wordmark block,
   the six rows and the description line.  Shared by build_title() and
   draw_title() so hit boxes always match the painted rows.  The block
   is 596 design px tall and is centred in the window; the title gets
   its own fit cap instead of borrowing msc()'s. */
typedef struct {
    float s, x, top, word_px, rule_y, tag_y, menu_y, row_h, row_w, desc_y, hint_px;
} TitleGeo;

static void title_geom(TitleGeo *G, float vh) {
    float s = ui_s();
    /* turn-56: the 596-unit block ends 543.8*s below its top; the footer
       rule sits at vh - 66*s, so the old (vh-20)/596 cap let the focus
       description touch / overdraw that rule on the shortest windows
       (800x480 at 100 %, 1024x576 and 800x600 at 145 %).  Fit the block
       AND the footer strip: s <= (vh - 2) / 624. */
    float cap = (vh - 2.0f) / 624.0f;
    if (cap < 0.60f) cap = 0.60f;
    if (s > cap) s = cap;
    G->s = s;
    G->x = fmaxf(menu_vw() * 0.065f, 40.0f * s);
    G->top = fmaxf((vh - 596.0f * s) * 0.5f, 14.0f * s);
    G->word_px = 96.0f * s;
    G->rule_y = G->top + 28.0f * s + G->word_px * 1.05f;
    G->tag_y = G->rule_y + 26.0f * s;
    G->row_h = 46.0f * s;
    G->menu_y = G->tag_y + 2.0f * 28.0f * s + 24.0f * s;
    G->row_w = fminf(480.0f * s, menu_vw() * 0.46f);
    G->desc_y = G->menu_y + 6.0f * G->row_h + 18.0f * s;
    G->hint_px = fmaxf(11.0f, 12.5f * s);
}

static void build_title(MenuLayout *L) {
    memset(L, 0, sizeof(*L));
#if defined(__ANDROID__)
    /* Landscape phone: brand on the left, six full-height tap cards on the
       right.  The list is centred and never needs a scroll. */
    float s = title_s(), vw = menu_vw(), vh = menu_vh();
    float row_w = fminf(700.0f * s, vw * 0.47f);
    float row_h = 56.0f * s;
    float total = row_h * 6.0f;
    float x = vw - 48.0f * s - row_w;
    float menu_y = (vh - total) * 0.5f;
    for (int i = 0; i < 6; i++) {
        add_row(L, i, RK_ACTION, TITLE_NAMES[i], x, &menu_y, row_w,
                row_h - 4.0f * s, 0, 0, 0, 0, NULL);
        menu_y += 4.0f * s;      /* the gap add_row() does not add */
    }
    L->panel = (Rectangle){ x, (vh - total) * 0.5f, row_w, total };
#else
    TitleGeo G;
    title_geom(&G, menu_vh());
    float s = G.s, x = G.x, menu_y = G.menu_y, row_h = G.row_h, row_w = G.row_w;
    for (int i = 0; i < 6; i++) {
        add_row(L, i, RK_ACTION, TITLE_NAMES[i], x, &menu_y, row_w, row_h - 4.0f * s,
                0, 0, 0, 0, NULL);
    }
    L->panel = (Rectangle){ x, G.top, row_w, 0 };
#endif
}

static void build_pause(MenuLayout *L) {
    memset(L, 0, sizeof(*L));
#if defined(__ANDROID__)
    /* six actions as a 3 x 2 grid of large cards: all primary targets stay
       comfortably above 48 dp even after the bottom navigation inset */
    float s = pause_s(), vw = menu_vw(), vh = menu_vh();
    float W = fminf(760.0f * s, vw - 60.0f * s);
    float pad = 20.0f * s, gap = 10.0f * s;
    float row_h = 56.0f * s;
    float headerh = 96.0f * s, footerh = 32.0f * s;
    float H = headerh + 3.0f * row_h + 2.0f * gap + footerh;
    float x = (vw - W) * 0.5f, y = (vh - H) * 0.5f;
    L->panel = (Rectangle){ x, y, W, H };
    float rw = (W - 2.0f * pad - gap) * 0.5f;
    float yy = y + headerh;
    for (int i = 0; i < 6; i++) {
        int col = i & 1, row = i / 2;
        float rx = x + pad + (float)col * (rw + gap);
        float ry = yy + (float)row * (row_h + gap);
        add_row(L, i, RK_ACTION, PAUSE_NAMES[i], rx, &ry, rw, row_h,
                0, 0, 0, 0, NULL);
    }
#else
    float s = msc(), vw = menu_vw(), vh = menu_vh();
    float w = fminf(480.0f * s, vw - 60.0f * s);
    float h = 464.0f * s;
    float x = (vw - w) * 0.5f, y = (vh - h) * 0.5f;
    L->panel = (Rectangle){ x, y, w, h };
    float rx = x + 24.0f * s, rw = w - 48.0f * s;
    float yy = y + 118.0f * s;
    float row_h = 46.0f * s;
    for (int i = 0; i < 6; i++)
        add_row(L, i, RK_ACTION, PAUSE_NAMES[i], rx, &yy, rw, row_h - 4.0f * s,
                0, 0, 0, 0, NULL);
#endif
}

#if defined(__ANDROID__)
static void mobile_add_setting(MenuLayout *L, int focus, float x, float *y,
                               float w, float s) {
    float h = (focus == 7 ? 84.0f : 58.0f) * s;
    switch (focus) {
        case 0: add_row(L, 0, RK_SLIDER, "MUSIC VOLUME", x, y, w, h,
                        0, 12, 1, sm_volume(), F("%d%%", music_pct())); break;
        case 1: add_row(L, 1, RK_TOGGLE, "MUSIC MUTE", x, y, w, h,
                        0, 1, 1, sm_muted() ? 1 : 0, sm_muted() ? "MUTED" : "ON"); break;
        case 2: add_row(L, 2, RK_CYCLE, "AUTO-CYCLE MUSIC", x, y, w, h,
                        0, 3, 1, autocycle_index(),
                        F("< %s >", AUTOCYCLE_LABELS[autocycle_index()])); break;
        case 3: add_row(L, 3, RK_SLIDER, "UI SCALE", x, y, w, h,
                        85, 145, 5, ui_pct(), F("%d%%", ui_pct())); break;
        case 4: add_row(L, 4, RK_CYCLE, "THEME", x, y, w, h,
                        0, THEME_COUNT - 1, 1, (int)pal_theme(),
                        F("< %s >", pal()->name)); break;
        case 5: add_row(L, 5, RK_TOGGLE, "FULLSCREEN", x, y, w, h,
                        0, 1, 1, g.fullscreen, g.fullscreen ? "ON" : "OFF"); break;
        case 6: add_row(L, 6, RK_CYCLE, "FRAME LIMIT", x, y, w, h,
                        0, 3, 1, fps_index(), F("< %s >", FPS_LABELS[fps_index()])); break;
        case 7: add_row(L, 7, RK_CYCLE, "MAX PARTICLES", x, y, w, h,
                        MAT_CAP_MIN, MAT_MAXP, 1000, cap_ladder_index(cap_want()), ""); break;
        case 8: add_row(L, 8, RK_CYCLE, "CAP PRESETS", x, y, w, h,
                        0, MAT_CAP_LADDER_N - 1, 1, cap_ladder_index(cap_want()),
                        F("< %s >", cap_is_preset(cap_want()) ? fmt_count(cap_want()) : "CUSTOM")); break;
        case 9: add_row(L, 9, RK_ACTION, "USE RECOMMENDED", x, y, w, h,
                        0, 0, 0, 0, fmt_count(matter_recommend_particles())); break;
        case 10: add_row(L, 10, RK_CYCLE, "SIM ACCURACY", x, y, w, h,
                         0, 1, 1, matter_accuracy(),
                         F("< %s >", matter_accuracy_name(matter_accuracy()))); break;
        case 11: add_row(L, 11, RK_ACTION, "RESET DEFAULTS", x, y, w, h,
                         0, 0, 0, 0, "RESET"); break;
        case 12: add_row(L, 12, RK_ACTION, "RESET LAYOUT", x, y, w, h,
                         0, 0, 0, 0, "RESET"); break;
        default: break;
    }
    /* add_row() already advances y by h; add only the visual gap here */
    *y += 8.0f * s;
}
#endif

static void build_settings(MenuLayout *L) {
    memset(L, 0, sizeof(*L));
#if defined(__ANDROID__)
    float s = settings_s();
    Rectangle p = mobile_settings_panel();
    SettingsMetrics mt = settings_metrics();
    float pad = mt.pad, gap = 12.0f * s;
    float colw = (p.width - 2.0f * pad - gap) * 0.5f;
    int tab = clampi(g.mobile_settings_tab, 0, MSEC_COUNT - 1);
    float maxs = settings_max_scroll(tab);
    g.settings_scroll = clampf(g.settings_scroll, 0.0f, maxs);
    float y0 = mt.rows_y - g.settings_scroll;
    float yl = y0, yr = y0;
    for (int i = 0; i < MSEC_N[tab]; i++) {
        int id = MSEC_IDS[tab][i];
        if (id < 0) continue;
        bool left = (i % 2) == 0;
        mobile_add_setting(L, id, left ? p.x + pad : p.x + pad + colw + gap,
                           left ? &yl : &yr, colw, s);
    }
    L->panel = p;
    L->note = (Rectangle){ p.x + pad, mt.footer_y,
                           p.width - 2.0f * pad, 20.0f * s };
#else
    float s = settings_s(), vw = menu_vw(), vh = menu_vh();
    /* Two columns of grouped cards: AUDIO / INTERFACE / DISPLAY on the
       left, PERFORMANCE / SYSTEM on the right.  All row geometry is in
       design px * s; every number is shared with draw_settings(). */
    float W = fminf(940.0f * s, vw - 48.0f * s);
    float pad = 26.0f * s, gap = 24.0f * s;
    float colw = (W - 2.0f * pad - gap) * 0.5f;
    float headh = 30.0f * s, rowh = 44.0f * s, caprowh = 72.0f * s, grpgap = 8.0f * s;
    float headerh = 98.0f * s, footerh = 60.0f * s;
    float left_h = 3.0f * headh + 7.0f * rowh + 2.0f * grpgap;
    float right_h = 2.0f * headh + 7.0f * rowh + caprowh + grpgap;
#if defined(__EMSCRIPTEN__)
    right_h += rowh;          /* QUALITY row (web only) */
#endif
    float H = headerh + fmaxf(left_h, right_h) + footerh;
    float x = (vw - W) * 0.5f, y = (vh - H) * 0.5f;
    L->panel = (Rectangle){ x, y, W, H };
    float lx = x + pad, rx = x + pad + colw + gap;
    float yl = y + headerh, yr = y + headerh;

    add_header(L, "AUDIO", lx, &yl, colw, headh);
    add_row(L, 0, RK_SLIDER, "MUSIC VOLUME", lx, &yl, colw, rowh,
            0, 12, 1, sm_volume(), F("%d%%", music_pct()));
    add_row(L, 1, RK_TOGGLE, "MUSIC MUTE", lx, &yl, colw, rowh,
            0, 1, 1, sm_muted() ? 1 : 0, sm_muted() ? "MUTED" : "ON");
    add_row(L, 2, RK_CYCLE, "AUTO-CYCLE MUSIC", lx, &yl, colw, rowh,
            0, 3, 1, autocycle_index(), F("< %s >", AUTOCYCLE_LABELS[autocycle_index()]));
    yl += grpgap;

    add_header(L, "INTERFACE", lx, &yl, colw, headh);
    add_row(L, 3, RK_SLIDER, "UI SCALE", lx, &yl, colw, rowh,
            85, 145, 5, ui_pct(), F("%d%%", ui_pct()));
    add_row(L, 4, RK_CYCLE, "THEME", lx, &yl, colw, rowh,
            0, THEME_COUNT - 1, 1, (int)pal_theme(), F("< %s >", pal()->name));
    yl += grpgap;

    add_header(L, "DISPLAY", lx, &yl, colw, headh);
    add_row(L, 5, RK_TOGGLE, "FULLSCREEN", lx, &yl, colw, rowh,
            0, 1, 1, g.fullscreen, g.fullscreen ? "ON" : "OFF");
    add_row(L, 6, RK_CYCLE, "FRAME LIMIT", lx, &yl, colw, rowh,
            0, 3, 1, fps_index(), F("< %s >", FPS_LABELS[fps_index()]));

    add_header(L, "PERFORMANCE", rx, &yr, colw, headh);
#if defined(__EMSCRIPTEN__)
    /* web-only QUALITY row: AUTO / HIGH / MEDIUM / LOW / MINIMUM.  It keeps
       focus id 14 (the ids stay contiguous for the native build, and the
       row order drives UP/DOWN navigation - see settings_focus_step). */
    {
        char qv[48];
        int qs = menu_quality_setting();
        if (qs == 0)
            snprintf(qv, sizeof(qv), "< AUTO: %s >", menu_quality_active_name());
        else
            snprintf(qv, sizeof(qv), "< %s >", menu_quality_name(qs));
        add_row(L, 14, RK_CYCLE, "QUALITY", rx, &yr, colw, rowh,
                0, 4, 1, qs, qv);
    }
#endif
    /* editable numeric cap: the draw/input passes special-case focus 7 */
    add_row(L, 7, RK_CYCLE, "MAX PARTICLES", rx, &yr, colw, caprowh,
            MAT_CAP_MIN, MAT_MAXP, 1000, cap_ladder_index(cap_want()), "");
    add_row(L, 8, RK_CYCLE, "CAP PRESETS", rx, &yr, colw, rowh,
            0, MAT_CAP_LADDER_N - 1, 1, cap_ladder_index(cap_want()),
            F("< %s >", cap_is_preset(cap_want()) ? fmt_count(cap_want()) : "CUSTOM"));
    add_row(L, 9, RK_ACTION, "USE RECOMMENDED", rx, &yr, colw, rowh,
            0, 0, 0, 0, F("%s for this machine", fmt_count(matter_recommend_particles())));
    add_row(L, 10, RK_CYCLE, "SIM ACCURACY", rx, &yr, colw, rowh,
            0, 1, 1, matter_accuracy(),
            F("< %s >", matter_accuracy_name(matter_accuracy())));
    yr += grpgap;

    add_header(L, "SYSTEM", rx, &yr, colw, headh);
    add_row(L, 11, RK_ACTION, "RESET DEFAULTS", rx, &yr, colw, rowh,
            0, 0, 0, 0, "RESET");
    add_row(L, 12, RK_ACTION, "RESET LAYOUT", rx, &yr, colw, rowh,
            0, 0, 0, 0, "RESET");
    add_row(L, 13, RK_ACTION, "BACK", rx, &yr, colw, rowh,
            0, 0, 0, 0, "ESC");
    /* footnote + key-hint lines, above the bottom edge of the panel */
    L->note = (Rectangle){ x + pad, y + H - footerh + 4.0f * s, W - 2.0f * pad, 20.0f * s };
#endif
}

static float credits_s(void);

static void build_credits(MenuLayout *L) {
    memset(L, 0, sizeof(*L));
    float s = credits_s(), vw = menu_vw(), vh = menu_vh();
    float W = fminf(860.0f * s, vw - 48.0f * s);
    float H = fminf(620.0f * s, vh - 24.0f * s);
    float x = (vw - W) * 0.5f, y = (vh - H) * 0.5f;
    L->panel = (Rectangle){ x, y, W, H };
    float rw = 220.0f * s;
    float rx = x + W - 28.0f * s - rw;
    float yy = y + H - 74.0f * s;
    add_row(L, 0, RK_ACTION, "BACK", rx, &yy, rw, 32.0f * s,
            0, 0, 0, 0, "ESC");
}

/* forward declarations for guide measurement */
static float guide_column_left(float x, float y, float w, bool draw);
static float guide_column_right(float x, float y, float w, bool draw);

static void build_guide(MenuLayout *L) {
    memset(L, 0, sizeof(*L));
    float gs = guide_s(), vw = menu_vw(), vh = menu_vh();
    float m = fmaxf(18.0f, vw * 0.02f);
    L->panel = (Rectangle){ m, m, vw - 2.0f * m, vh - 2.0f * m };
    float pad = 28.0f * gs;
    float headerh = 106.0f * gs;
    float footerh = 48.0f * gs;
    L->guide_view = (Rectangle){ L->panel.x + pad, L->panel.y + headerh,
                                 L->panel.width - 2.0f * pad,
                                 L->panel.height - headerh - footerh };
    L->guide_gap = 40.0f * gs;
    L->guide_colw = (L->guide_view.width - L->guide_gap) * 0.5f;
    float h1 = guide_column_left(L->guide_view.x, 0.0f, L->guide_colw, false);
    float h2 = guide_column_right(L->guide_view.x + L->guide_colw + L->guide_gap,
                                  0.0f, L->guide_colw, false);
    L->guide_h = fmaxf(h1, h2);
    L->guide_max = fmaxf(0.0f, L->guide_h - L->guide_view.height + 8.0f * gs);
    L->back_btn = (Rectangle){ L->panel.x + L->panel.width - pad - 110.0f * gs,
                               L->panel.y + 24.0f * gs, 110.0f * gs, 32.0f * gs };
}

static void build_layout(MenuScreen s, MenuLayout *L) {
    switch (s) {
        case MENU_TITLE:    build_title(L); break;
        case MENU_PAUSE:    build_pause(L); break;
        case MENU_SETTINGS: build_settings(L); break;
        case MENU_MUSIC:    memset(L, 0, sizeof(*L)); break;
        case MENU_GUIDE:    build_guide(L); break;
        case MENU_CREDITS:  build_credits(L); break;
        default: memset(L, 0, sizeof(*L)); break;
    }
}

static Rectangle focus_rect(const MenuLayout *L) {
    for (int i = 0; i < L->n; i++)
        if (L->row[i].focus == g.focus && L->row[i].focus >= 0) return L->row[i].r;
    return (Rectangle){ 0, 0, 0, 0 };
}

static MenuRow *row_for_focus(MenuLayout *L, int focus) {
    for (int i = 0; i < L->n; i++)
        if (L->row[i].focus == focus) return &L->row[i];
    return NULL;
}

/* ------------------------------------------------------------------ */
/* guide content                                                      */
/* ------------------------------------------------------------------ */
static float guide_heading(const char *index, const char *title,
                           float x, float y, float w, bool draw) {
    float gs = guide_s();
    if (draw && clip_ok(y, 30.0f * gs)) {
        float tw = ui_w(index, UI_T_CAPTION * gs) + 12.0f * gs;
        /* turn-52: at UI SCALE 145 % on a 1024x576 / 800x480 window the
           two column widths are narrower than the full heading set in
           19 px type, so the right hand title ran out of its column and
           over the scrollbar / panel edge.  Shrink the heading to the
           column width instead of clipping it (it stays well above the
           caption floor: ~16-18 px at the tested sizes). */
        float hpx = 19.0f * gs;
        float avail = w - tw;
        float need = ui_w(title, hpx);
        if (need > avail && need > 0.001f) hpx = fmaxf(12.5f, hpx * avail / need);
        ui_text(index, x, y + 4.0f * gs, UI_T_CAPTION * gs, ca(pal()->accent2, 0.98f));
        ui_text(title, x + tw, y + (19.0f * gs - hpx) * 0.5f, hpx, pal()->accent);
        ui_hline(x, x + w, y + 27.0f * gs, ca(pal()->line, 0.95f));
    }
    return 40.0f * gs;
}

static float guide_para(const char *text, float x, float y, float w, bool draw, Color c) {
    float gs = guide_s();
    float px = 16.5f * gs;
    float h = wrap_text(text, x, y, w, px, c, draw);
    return h + 14.0f * gs;
}

static float guide_bullet(const char *text, float x, float y, float w, bool draw) {
    float gs = guide_s();
    float px = 16.0f * gs;
    if (draw) {
        if (clip_ok(y, px)) {
            DrawCircleV((Vector2){ x + 4.0f * gs, y + px * 0.55f }, 2.0f * gs,
                        ca(pal()->accent2, 0.95f));
        }
    }
    float h = wrap_text(text, x + 16.0f * gs, y, w - 16.0f * gs, px, pal()->text, draw);
    return h + 6.0f * gs;
}

static float guide_param_entry(int idx, float x, float y, float w, bool draw) {
    MatParamInfo pi;
    if (!matter_param_info(idx, &pi)) return 0.0f;
    float gs = guide_s();
    float label_px = 15.5f * gs;
    float range_px = 12.0f * gs;
    float desc_px = 14.0f * gs;
    float vpx = 15.0f * gs;

    if (draw) {
        if (clip_ok(y, label_px * 1.5f)) {
            ui_text(pi.label, x, y, label_px, pal()->text);
            float lw = ui_w(pi.label, label_px);
            ui_text(pi.range_text, x + lw + 9.0f * gs, y + 3.0f * gs, range_px,
                    pal()->dim);
            ui_text_r(pi.value_text, x + w, y, vpx, pal()->accent2);
        }
        float t = 0.0f;
        if (pi.vmax > pi.vmin)
            t = clampf((float)(pi.value - pi.vmin) / (float)(pi.vmax - pi.vmin), 0.0f, 1.0f);
        float ty = y + 23.0f * gs;
        if (clip_ok(ty, 4.0f * gs)) {
            DrawRectangle((int)x, (int)ty, (int)w, (int)fmaxf(3.0f, 3.0f * gs),
                          ca(pal()->line, 0.9f));
            DrawRectangle((int)x, (int)ty, (int)(w * t), (int)fmaxf(3.0f, 3.0f * gs),
                          ca(pal()->accent, 0.9f));
        }
    }
    float dh = wrap_text(pi.desc, x, y + 31.0f * gs, w, desc_px,
                         ca(pal()->dim, 1.0f), draw);
    return 31.0f * gs + dh + 15.0f * gs;
}

static float guide_phase_row(const char *label, const char *text, Color c,
                             float x, float y, float w, bool draw) {
    float gs = guide_s();
    float px = 15.0f * gs;
    if (draw && clip_ok(y, px * 1.4f)) {
        ui_text(label, x, y, px, c);
        DrawCircleV((Vector2){ x + 102.0f * gs, y + px * 0.5f }, 1.8f * gs, ca(c, 0.9f));
    }
    float h = wrap_text(text, x + 114.0f * gs, y, w - 114.0f * gs, px,
                        ca(pal()->text, 0.95f), draw);
    return h + 6.0f * gs;
}

static float guide_column_left(float x, float y, float w, bool draw) {
    float gs = guide_s();
    float y0 = y;
    Color body = pal()->text;

    y += guide_heading("01", "PARAMETERS - MASS TO RESTITUTION", x, y, w, draw);
    if (draw)
        ui_text("read from the PHYSICS panel's PARAMS table",
                x, y, UI_T_CAPTION * gs, pal()->dim);
    y += 24.0f * gs;
    for (int i = MATP_MASS; i < MATP_FRICTION; i++)
        y += guide_param_entry(i, x, y, w, draw);

    y += guide_heading("02", "THE LAB", x, y, w, draw);
    y += guide_para(
        "MATTER is a two-dimensional particle-physics laboratory: up to 64,000 "
        "particles (the MAX PARTICLES setting; default 20 000) with real mass, "
        "momentum-conserving contact, charge, spring "
        "bonds, pressure, cohesion and a temperature set point. Nothing is "
        "pre-baked - the world you are watching is the integrator's answer, one "
        "fixed 1/60 s step at a time.", x, y, w, draw, body);
    y += guide_para(
        "Measured on the development machine: 140 steps/s at 12,000 and 80 at 20,000 "
        "with the exact serial pass (the pair loop is 90-95% of a step). SETTINGS > "
        "SIM ACCURACY = FAST opts into the block-parallel pass: about 2.4-2.7x the "
        "12k/20k throughput with statistics within 0.1% (bond strain drifts ~10%), "
        "but the state hash differs. EXACT is the default. Above 16,000 particles FAST "
        "also swaps the ink trails/bloom for a direct batched particle layer.",
        x, y, w, draw, body);

    y += guide_heading("03", "SCULPTING & PAINT", x, y, w, draw);
    y += guide_para(
        "The bottom bar has three brush chips: POUR, WALL and ERASE. The lit one is "
        "the active default for a left drag (POUR adds matter with the current EMIT "
        "pattern and CHARGE mix, WALL paints an impassable surface and erases what "
        "it covers, ERASE removes particles). With ERASE lit, a second line appears "
        "under the chips: ERASE TARGET PARTICLES / WALLS / BOTH. WALLS clears the "
        "painted wall cells and leaves matter alone; BOTH clears matter and wall "
        "together; PARTICLES is the original erase. A particle trapped inside a wall "
        "cell is removed when that cell is opened, so nothing is ever left stuck in "
        "a wall. The old modifiers still work as a one-stroke override (CTRL + left "
        "drag paints wall, SHIFT + left drag erases with the current target, CTRL "
        "wins if both are held). Right or middle drag pans the camera, and a right "
        "click blasts at the pointer. V, X and E are the keyboard pour, blast and "
        "erase at the cursor; E uses the ERASE TARGET. P cycles charge MIX / (+) / "
        "(-); J cycles CLOUD / RADIAL / VORTEX / DRAG.", x, y, w, draw, body);

    y += guide_heading("04", "THE BRUSH", x, y, w, draw);
    y += guide_para(
        "One BRUSH value (1-64, default 8) is shared by every tool; [ and ] step "
        "it - linearly below 10, proportionally above. The ring under the pointer "
        "shows the real reach of the active tool: wall paint reaches 2 x brush "
        "(min 2 u), erase 2 x brush (min 4 u). A pour always scatters inside the "
        "same +-2.4 u box (ring 2.8 u) - the brush sets how much matter it emits: "
        "1 + brush^2/8 particles. The blast (right click / X) radius is "
        "60 + 2 x brush units. The PHYSICS panel's BRUSH SIZE slider is the same "
        "value.", x, y, w, draw, body);

    y += guide_heading("05", "GRAVITY & GLOBAL FORCES", x, y, w, draw);
    y += guide_bullet("G  gravity - a constant 480 u/s2 pulls everything down.", x, y, w, draw);
    y += guide_bullet("L  bonds - welds touching neighbours into spring networks.", x, y, w, draw);
    y += guide_bullet("F  freeze - zeroes velocities and stops the physics step.", x, y, w, draw);
    y += guide_bullet("B  bounce - inelastic wall bounce; off means matter sticks.", x, y, w, draw);
    y += guide_bullet("W  wrap - the world becomes a torus, edges included.", x, y, w, draw);
    return y - y0;
}

static float guide_column_right(float x, float y, float w, bool draw) {
    float gs = guide_s();
    float y0 = y;
    Color body = pal()->text;

    y += guide_heading("06", "PARAMETERS - FRICTION TO BRUSH", x, y, w, draw);
    if (draw)
        ui_text("continued - same table, same numbers",
                x, y, UI_T_CAPTION * gs, pal()->dim);
    y += 24.0f * gs;
    for (int i = MATP_FRICTION; i < MATP_COUNT; i++)
        y += guide_param_entry(i, x, y, w, draw);

    y += guide_heading("07", "BONDS & PHASE STATES", x, y, w, draw);
    y += guide_para(
        "With BONDS on, touching particles weld into spring networks of up to "
        "four bonds each. Cold, compressed neighbours nucleate; hot or "
        "overstretched bonds snap. That is a real phase change, and the DATA "
        "panel measures it live as PHASE, crystallinity and mean coordination.",
        x, y, w, draw, body);
    y += guide_phase_row("LOW HEAT", "a lattice nucleates and keeps its shape",
                         ca(pal()->accent2, 1.0f), x, y, w, draw);
    y += guide_phase_row("MEDIUM", "a gel: connected clusters flow and rearrange",
                         ca(pal()->accent, 1.0f), x, y, w, draw);
    y += guide_phase_row("HIGH HEAT", "a gas: everything unbound and ballistic",
                         ca(pal()->text, 1.0f), x, y, w, draw);
    y += 4.0f * gs;

    y += guide_heading("08", "WORLDS, SIZES, STYLES", x, y, w, draw);
    y += guide_bullet("F7  CLOT (droplet) -> RAIN (falling cloud) -> RING "
                      "(rotating annulus) -> EMPTY (clean canvas).", x, y, w, draw);
    y += guide_bullet("F8  SMALL 512x288, MEDIUM 1024x576, LARGE 1536x864; the "
                      "camera refits and centres on every change.", x, y, w, draw);
    y += guide_bullet("1-4  DOTS / SQUARES / RINGS / SOFT; F6 changes pixel size. "
                      "O refits and recentres at any time.", x, y, w, draw);
    y += 2.0f * gs;

    y += guide_heading("09", "PERFORMANCE & ACCURACY", x, y, w, draw);
    y += guide_bullet("SETTINGS > MAX PARTICLES is an editable number field "
                      "(click it or press ENTER; digits type, BACKSPACE deletes, "
                      "ENTER commits, ESC cancels). LEFT/RIGHT step 1 000 (SHIFT "
                      "100), and CAP PRESETS cycles the 3 k - 64 k ladder. The "
                      "value clamps to the world's density capacity: SMALL 7 000, "
                      "MEDIUM 28 000, LARGE 64 000. Above the boot-measured "
                      "recommendation the value turns amber (red when far above) "
                      "and the field says what to expect. It persists in matter.cfg.",
                      x, y, w, draw);
    y += guide_bullet("USE RECOMMENDED applies the boot measurement: physical "
                      "cores, installed RAM and a 260-step real-world calibration "
                      "scaled to a 60 fps physics budget. The detected values are "
                      "logged to verify/hw_calibration.txt.", x, y, w, draw);
    y += guide_bullet("SIM ACCURACY: EXACT is the default and bit-identical to the "
                      "original serial pair pass. FAST runs that pass block-parallel "
                      "(up to 8 worker threads, ~2.4-2.7x at 12k/20k). It is run-to-run "
                      "deterministic but not bit-identical: over 3 000 CLOT steps the "
                      "mean speed, crystallinity, coordination and bond count stay "
                      "within about 0.1%, while bond strain drifts by roughly 10%.",
                      x, y, w, draw);
    y += guide_para(
        "The frame is never dropped to catch up: one render always happens, and "
        "when a requested extra step would exceed the measured draw budget the "
        "scheduler skips the catch-up step and marks the top bar '(limited)'. TAB "
        "opens the live overlay with the physics, draw, UI and present split.",
        x, y, w, draw, body);

    y += guide_heading("10", "MUSIC & SESSION", x, y, w, draw);
    y += guide_para(
        "Six themes are synthesised at boot: GLASS ORBIT and CRYSTAL BED are "
        "wondrous, FIELD LINES and SLOW CURRENT relaxing, RISING PHASE and "
        "BRIGHT FIELD inspiring. The title and pause menus both open MUSIC, a "
        "jukebox that lists every generated track with its mood, BPM and "
        "length, the currently playing row highlighted, and a now-playing "
        "panel with position and loop state. Click a row (or select it and "
        "press ENTER) to play it, PREV/NEXT or N/P to move through the set, "
        "SPACE or the MUTE button to silence it, LEFT/RIGHT to set volume, "
        "and the OFF / 60 S / 120 S / TRACK END chips for auto-cycle. The "
        "description strip names each track's character and where it is "
        "heard: one shared rotation covers the menus and the lab, with no "
        "phase-specific tracks.", x, y, w, draw, body);
    y += guide_para(
        "M mutes from anywhere, BACKSPACE skips and the comma key goes back a "
        "track; the title footer names the current track. Music never stops "
        "for a menu. AUTO-CYCLE moves on by itself: OFF, every 60 s, every "
        "120 s (default) or after each track ends; a manual skip restarts that "
        "timer. MATTER has no one-shot SFX - the whole soundtrack is the "
        "generative score - so the settings page and the MUSIC screen expose "
        "volume, mute and the auto-cycle.", x, y, w, draw, body);
    y += guide_para(
        "SPACE pauses in play and . advances a single step. F5 / F9 save and "
        "load the world to verify/matter_world.prim. F12 writes a screenshot to "
        "shots/.", x, y, w, draw, body);

    y += guide_heading("11", "MENUS & NAVIGATION", x, y, w, draw);
    y += guide_para(
        "ESC backs out one level and ENTER activates the focused row; the mouse "
        "does the same by hover and click. In play, ESC (or MENU in the top bar) "
        "opens the pause menu. QUIT TO TITLE returns here and PLAY starts a "
        "fresh world. TITLE rows are PLAY / SETTINGS / MUSIC / GUIDE / CREDITS / "
        "QUIT; PAUSE adds MUSIC between SETTINGS and GUIDE. Settings persist in "
        "matter.cfg next to the executable; the menu never writes the "
        "simulation world.", x, y, w, draw, body);

    y += guide_heading("12", "WINDOW LAYOUT", x, y, w, draw);
    y += guide_bullet("Panels are movable: drag a panel by its title bar. The "
                      "[-] / [+] button still collapses and expands it.", x, y, w, draw);
    y += guide_bullet("A panel may sit under a HUD bar. The bar's own tabs, buttons "
                      "and RATE slider still win their click; pressing the rest of "
                      "the bar grabs the panel underneath and drags it back out.", x, y, w, draw);
    y += guide_bullet("If a panel's title is completely hidden under a bar, drag it "
                      "by its visible body (the title is the only part that needs to "
                      "be visible). SETTINGS > RESET LAYOUT is always the fallback.", x, y, w, draw);
    y += guide_bullet("Drag the bottom-right grip to scale that panel's content "
                      "(and the panel) from 85% to 150%. The in-game UI SCALE "
                      "multiplies the per-panel scale, so both compose.", x, y, w, draw);
    y += guide_bullet("While dragging or resizing, panels snap to the canvas edges, "
                      "the top and bottom HUD bars, and the other panels' edges and "
                      "midlines. A thin guide line shows the active snap.", x, y, w, draw);
    y += guide_bullet("Keyboard: CTRL+TAB picks a panel, CTRL+arrows move it, "
                      "CTRL+SHIFT+LEFT/RIGHT (or CTRL+PAGEUP/PAGEDOWN) resize it, "
                      "CTRL+ENTER collapses it. SETTINGS > RESET LAYOUT "
                      "restores the default columns. Position, scale and collapse "
                      "persist in matter.cfg and are restored at boot.", x, y, w, draw);
    return y - y0;
}

/* ------------------------------------------------------------------ */
/* settings actions                                                   */
/* ------------------------------------------------------------------ */
static MenuAction reset_defaults(void) {
    sm_set_volume(9);
    if (sm_muted()) sm_toggle_mute();
    sm_set_autocycle(120.0f);
    ui_scale_set_user(1.0f);
    ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
    pal_set(THEME_ABYSS);
    g.fullscreen = 0;
    g.fps = 60;
#if defined(__EMSCRIPTEN__)
    menu_quality_set(0);                 /* web: QUALITY back to AUTO */
#endif
    apply_cap(MAT_CAP_DEFAULT);          /* 20 000 */
    set_accuracy(MAT_ACC_EXACT);
    ui_panel_layout_reset();             /* panels back to the default grid */
    mark_dirty();
    return MENU_ACT_APPLY_DISPLAY;
}

static MenuAction adjust_setting(int focus, int dir) {
    switch (focus) {
        case 0:
            sm_set_volume(clampi(sm_volume() + dir, 0, 12));
            mark_dirty();
            break;
        case 1:
            sm_toggle_mute();
            mark_dirty();
            break;
        case 2: {
            int idx = wrapi(autocycle_index() + dir, 4);
            sm_set_autocycle(AUTOCYCLE_VALUES[idx]);
            mark_dirty();
            break;
        }
        case 3: {
            int old = ui_pct();
            int v = old + dir * 5;
            v = clampi(v, 85, 145);
#if defined(__ANDROID__)
            if (v != old)
                __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                    "android setting: UI SCALE %d -> %d", old, v);
#endif
            ui_scale_set_user((float)v / 100.0f);
            ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
            mark_dirty();
            break;
        }
        case 4:
            pal_set((Theme)wrapi((int)pal_theme() + dir, THEME_COUNT));
            mark_dirty();
            break;
        case 5:
            g.fullscreen = !g.fullscreen;
            mark_dirty();
            return MENU_ACT_APPLY_DISPLAY;
        case 6: {
            int idx = wrapi(fps_index() + dir, 4);
            g.fps = FPS_OPTS[idx];
            mark_dirty();
            return MENU_ACT_APPLY_DISPLAY;
        }
        case 7:
            cap_nudge(dir);                  /* 1 000, or 100 with SHIFT */
            break;
        case 8:
            cap_apply_preset(dir);           /* the ladder as quick presets */
            break;
        case 9:
            break;
        case 10:
            set_accuracy(matter_accuracy() == MAT_ACC_FAST ? MAT_ACC_EXACT : MAT_ACC_FAST);
            break;
        case 11:
            return reset_defaults();
        case 12:
            return MENU_ACT_RESET_LAYOUT;
        case 13:
            menu_back();
            break;
#if defined(__EMSCRIPTEN__)
        case 14: {
            /* QUALITY: AUTO <-> the four fixed rungs; a fixed value turns
               the AUTO controller off until AUTO is picked again */
            int v = wrapi(menu_quality_setting() + dir, 5);
            if (v != menu_quality_setting()) {
                menu_quality_set(v);
                mark_dirty();
            }
            break;
        }
#endif
        default:
            break;
    }
    return MENU_ACT_NONE;
}

static MenuAction activate_setting(int focus) {
    switch (focus) {
        case 0: case 3:
            return MENU_ACT_NONE;          /* sliders: drag / left-right  */
        case 1: case 2: case 4: case 5: case 6: case 10:
            return adjust_setting(focus, 1);
        case 7:
            cap_begin_edit();              /* ENTER opens the text field   */
            return MENU_ACT_NONE;
        case 8:
            return adjust_setting(8, 1);   /* CAP PRESETS cycles          */
        case 9: {
            /* USE RECOMMENDED: jump the cap to the calibrated answer */
            apply_cap(matter_recommend_particles());
            return MENU_ACT_NONE;
        }
        case 11:
            return reset_defaults();
        case 12:
            return MENU_ACT_RESET_LAYOUT;
        case 13:
            menu_back();
            return MENU_ACT_NONE;
#if defined(__EMSCRIPTEN__)
        case 14:
            return adjust_setting(14, 1);   /* QUALITY steps through the list */
#endif
        default:
            return MENU_ACT_NONE;
    }
}

/* ------------------------------------------------------------------ */
/* drawing: title                                                     */
/* ------------------------------------------------------------------ */
static void draw_row_highlight(const MenuLayout *L, float fade, Color accent) {
    if (g.sel_y < -500.0f) return;
    Rectangle r = focus_rect(L);
    if (r.width <= 0.0f) return;
    Rectangle hr = { r.x, g.sel_y - g.sel_h * 0.5f, r.width, g.sel_h };
    DrawRectangleRounded(hr, 0.22f, 5, ca(accent, 0.14f * fade));
    float bar_w = fmaxf(3.0f, 3.2f * msc());
    DrawRectangle((int)hr.x, (int)(hr.y + 3.0f), (int)bar_w, (int)(hr.height - 6.0f),
                  ca(accent, 0.96f * fade));
}

static void draw_title(const MenuLayout *L, float fade) {
    float vw = menu_vw(), vh = menu_vh();
    TitleGeo G;
    title_geom(&G, vh);
    float s = G.s;
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);

    /* turn-51: a calmer scrim so the attract world keeps its theme colour,
       a deep bottom-weighted ink gradient for depth, and a soft accent
       bloom behind the wordmark block */
    draw_scrim(118.0f, fade, true);
    DrawRectangleGradientV(0, 0, (int)vw, (int)vh,
                           (Color){ pal()->bg.r, pal()->bg.g, pal()->bg.b, 0 },
                           (Color){ pal()->bg.r, pal()->bg.g, pal()->bg.b, 150 });
    DrawRectangleGradientV(0, 0, (int)vw, (int)(vh * 0.22f),
                           (Color){ 0, 0, 0, (unsigned char)(90.0f * fade) },
                           (Color){ 0, 0, 0, 0 });
    {
        Color gi = ca(pal()->accent, 0.13f * fade);
        Color go = ca(pal()->accent, 0.0f);
        DrawCircleGradient((Vector2){ G.x + 150.0f * s, G.top + 100.0f * s },
                           fminf(vw * 0.42f, 520.0f * s), gi, go);
    }
    /* right-hand orbital field reticle; only drawn when it clears the menu
       column, so at very narrow widths the screen simply stays calm */
    {
        float R = fminf(vh * 0.325f, vw * 0.14f);
        float mcx = vw * 0.735f, mcy = vh * 0.475f;
        /* turn-56: the reticle's caption ("FIG. 01 - LIVE MATTER FIELD" plus
           its two rules) is wider than the ring.  At 900x1200 @ 145 % the
           ring cleared the menu column but the caption ran off the right
           edge.  Draw the motif only when ring AND caption fit on screen. */
        float cpx = UI_T_MICRO * s;
        float capw = tracked_w("FIG. 01   -   LIVE MATTER FIELD", cpx, 0.18f * cpx) + 92.0f * s;
        bool motif_ok = mcx - R * 1.16f > G.x + G.row_w + 20.0f * s &&
                        mcx - capw * 0.5f >= 14.0f * s &&
                        mcx + capw * 0.5f <= vw - 6.0f * s;
        if (motif_ok)
            title_motif(mcx, mcy, R, g.t, fade, s);
    }
    corner_marks(18.0f * s, 28.0f * s, ca(pal()->line, 0.95f * fade));

    float x = G.x, top = G.top, word_px = G.word_px;
    float mark_r = 27.0f * s;

    /* overline caption with a small accent diamond */
    {
        float bx = x + 4.0f * s, by = top + 6.6f * s, br = 3.0f * s;
        DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                     (Vector2){ bx + br, by }, accent2);
        DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                     (Vector2){ bx - br, by }, accent2);
    }
    tracked_text("PARTICLE PHYSICS LABORATORY", x + 14.0f * s, top, UI_T_CAPTION * s,
                 0.22f * UI_T_CAPTION * s, dim);
    orbit_mark(x + mark_r, top + 28.0f * s + word_px * 0.48f, mark_r, g.t, fade);

    float wx = x + 2.0f * mark_r + 16.0f * s;
    float wy = top + 28.0f * s;
    float tracking = word_px * 0.055f;
    /* wordmark: a soft ink shadow under a left-to-right text -> accent
       sheen, so the five letters feel lit rather than flat */
    {
        Color blk = { 0, 0, 0, (unsigned char)(255.0f * fade) };
        Color blk2 = { 0, 0, 0, (unsigned char)(130.0f * fade) };
        tracked_text_grad("MATTER", wx + 4.0f * s, wy + 5.0f * s, word_px, tracking,
                          blk, blk2);
        Color wb = { (unsigned char)((float)text.r + ((float)accent.r - (float)text.r) * 0.42f),
                     (unsigned char)((float)text.g + ((float)accent.g - (float)text.g) * 0.42f),
                     (unsigned char)((float)text.b + ((float)accent.b - (float)text.b) * 0.42f),
                     text.a };
        tracked_text_grad("MATTER", wx, wy, word_px, tracking, text, wb);
    }
    float ww = tracked_w("MATTER", word_px, tracking);
    float rule_y = G.rule_y;
    float rule_w = (wx + ww) - x;
    /* instrument rule: quiet line, twelve scale ticks, a gradient accent
       lead segment with a bright cap */
    ui_hline(x, x + rule_w, rule_y, ca(pal()->line, 0.95f * fade));
    for (int i = 1; i <= 11; i++) {
        float tx = x + rule_w * (float)i / 12.0f;
        bool major = (i % 3) == 0;
        DrawRectangle((int)tx, (int)rule_y - (major ? 3 : 2), 1, major ? 4 : 3,
                      ca(pal()->line, major ? 0.95f : 0.62f * fade));
    }
    {
        float lead = fmaxf(28.0f, 64.0f * s);
        float th = fmaxf(2.0f, 3.0f * s);
        DrawRectangleGradientH((int)x, (int)rule_y, (int)lead, (int)th, accent2, accent);
        DrawRectangle((int)x, (int)rule_y,
                      (int)fminf(lead, fmaxf(12.0f, 20.0f * s)), (int)th,
                      ca((Color){ 255, 255, 255, 255 }, 0.55f * fade));
    }

    float ty = G.tag_y;
    ui_text("Pour matter. Tune the forces.", x, ty, 20.0f * s, text);
    ui_text("Watch a world find its phase.", x, ty + 28.0f * s, 20.0f * s, accent);

    /* soft dark glass card behind the list so the drifting attract cloud
       never competes with the row text at small window sizes */
    if (L->n > 0) {
        const MenuRow *f0 = &L->row[0], *f1 = &L->row[L->n - 1];
        Rectangle card = { f0->r.x - 6.0f * s, f0->r.y - 4.0f * s,
                           f0->r.width + 12.0f * s,
                           (f1->r.y + f1->r.height + 4.0f * s) - (f0->r.y - 4.0f * s) };
        DrawRectangleRounded((Rectangle){ card.x + 3.0f, card.y + 5.0f, card.width, card.height },
                             0.035f, 5, (Color){ 0, 0, 0, (unsigned char)(80.0f * fade) });
        DrawRectangleRounded(card, 0.035f, 5,
                             (Color){ pal()->bg.r, pal()->bg.g, pal()->bg.b,
                                      (unsigned char)(176.0f * fade) });
        DrawRectangleGradientV((int)(card.x + 8.0f * s), (int)(card.y + 1.0f),
                               (int)fmaxf(1.0f, card.width - 16.0f * s),
                               (int)(card.height * 0.5f),
                               (Color){ accent.r, accent.g, accent.b,
                                        (unsigned char)(12.0f * fade) },
                               (Color){ accent.r, accent.g, accent.b, 0 });
        DrawRectangleRoundedLines(card, 0.035f, 5, ca(pal()->line, 0.80f * fade));
    }
    draw_row_highlight(L, fade, accent);

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        bool sel = r->focus == g.focus;
        float ly = r->r.y + (r->r.height - 25.0f * s) * 0.5f;
        /* quiet rule under every row gives the list a table rhythm */
        ui_hline(r->r.x + 14.0f * s, r->r.x + r->r.width - 14.0f * s,
                 r->r.y + r->r.height, ca(pal()->line, 0.75f * fade));
        ui_text(F("%02d", i + 1), r->r.x + 16.0f * s, ly + 7.0f * s, UI_T_CAPTION * s,
                sel ? accent2 : dim);
        ui_text(r->label, r->r.x + 54.0f * s, ly, 25.0f * s, sel ? text : dim);
        if (sel) {
            float ax = r->r.x + r->r.width - 22.0f * s;
            DrawLineEx((Vector2){ ax, ly + 5.0f * s },
                       (Vector2){ ax + 8.0f * s, ly + 13.0f * s }, 2.0f * s, accent2);
            DrawLineEx((Vector2){ ax + 8.0f * s, ly + 13.0f * s },
                (Vector2){ ax, ly + 21.0f * s }, 2.0f * s, accent2);
        }
    }

    float dy = G.desc_y;
    {
        float bx = x + 5.0f * s, by = dy + 8.0f * s, br = 2.6f * s;
        DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                     (Vector2){ bx + br, by }, accent2);
        DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                     (Vector2){ bx - br, by }, accent2);
    }
    ui_text(F("%02d", g.focus + 1), x + 16.0f * s, dy, UI_T_BODY * s, accent2);
    ui_text(TITLE_DESC[wrapi(g.focus, L->nfocus)], x + 54.0f * s, dy, UI_T_BODY * s,
            ca(pal()->text, 0.92f * fade));

    float fy = vh - 52.0f * s;
    DrawRectangleGradientH((int)x, (int)(fy - 14.0f * s), (int)(vw - 2.0f * x), 1,
                           ca(pal()->accent2, 0.78f * fade), ca(pal()->line, 0.80f * fade));
    float hint = G.hint_px;
    ui_text(F("v%s    music: %s", APP_VER, sm_track_name()),
            x, fy, hint, dim);
    ui_text_r("UP/DOWN select    ENTER open    mouse works",
              vw - x, fy, hint, dim);
}

/* ------------------------------------------------------------------ */
/* drawing: pause                                                     */
/* ------------------------------------------------------------------ */
static void draw_pause(const MenuLayout *L, float fade) {
    float s = msc();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;

    draw_scrim(168.0f, fade, false);
    screen_panel(p, fade, accent);

    float px = p.x + 24.0f * s;
    ui_text("SESSION", px + 2.0f * s, p.y + 20.0f * s, UI_T_CAPTION * s, accent2);
    ui_text("PAUSED", px, p.y + 36.0f * s, 36.0f * s, text);
    ui_text("the world is holding still", px + 2.0f * s, p.y + 82.0f * s,
            UI_T_BODY * s, dim);

    draw_row_highlight(L, fade, accent);

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        bool sel = r->focus == g.focus;
        float ly = r->r.y + (r->r.height - 23.0f * s) * 0.5f;
        ui_text(r->label, r->r.x + 16.0f * s, ly, 23.0f * s, sel ? text : dim);
        if (sel) {
            float ax = r->r.x + r->r.width - 22.0f * s;
            DrawLineEx((Vector2){ ax, ly + 5.0f * s },
                       (Vector2){ ax + 8.0f * s, ly + 12.0f * s }, 2.0f * s, accent2);
            DrawLineEx((Vector2){ ax + 8.0f * s, ly + 12.0f * s },
                       (Vector2){ ax, ly + 19.0f * s }, 2.0f * s, accent2);
        }
    }

    Matter *M = matter_state();
    static const char *PH[4] = { "GAS", "LIQUID", "GEL", "SOLID" };
    float sy = L->row[L->n - 1].r.y + L->row[L->n - 1].r.height + 22.0f * s;
    ui_hline(px, p.x + p.width - 24.0f * s, sy - 8.0f * s, ca(pal()->line, 0.9f * fade));
    ui_text(F("%d particles    %d bonds    %s", matter_count(), matter_bond_count(),
              PH[clampi(M->phase, 0, 3)]),
            px, sy, UI_T_SMALL * s, accent2);

    float hint = fmaxf(11.0f, 12.5f * s);
    ui_text("ESC resume   SPACE resume   . step", px, p.y + p.height - 28.0f * s,
            hint, dim);
    ui_text_r("UP/DOWN   ENTER", p.x + p.width - 24.0f * s,
              p.y + p.height - 28.0f * s, hint, dim);
}

/* ------------------------------------------------------------------ */
/* drawing: settings                                                  */
/* ------------------------------------------------------------------ */
static Rectangle slider_track(Rectangle r) {
    float s = settings_s();
    return (Rectangle){ r.x + 14.0f * s, r.y + r.height - 12.0f * s,
                        r.width - 28.0f * s, fmaxf(3.0f, 4.0f * s) };
}

/* Editable MAX PARTICLES row: label + boxed numeric field with a visible
   text caret while editing, chevrons for stepping, and up to two warning
   lines (world capacity / machine recommendation). */
static void draw_cap_row(const MenuRow *r, bool sel, float fade) {
    float s = settings_s();
    Rectangle f = cap_field_rect(r);
    g_cap_field_x = f.x;
    bool ed = ui_num_active(&g.num);
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);

    char wa[128], wb[128];
    bool limited = false;
    int lvl = cap_warning_text(wa, sizeof(wa), wb, sizeof(wb), &limited);
    Color c = cap_warn_colour(lvl, limited, fade);

    if (ed) {
        DrawRectangleRounded((Rectangle){ r->r.x - 4.0f * s, r->r.y + 1.0f * s,
                                          r->r.width + 8.0f * s, r->r.height - 2.0f * s },
                             0.14f, 4, ca(pal()->accent, 0.10f * fade));
    }
#if defined(__ANDROID__)
    ui_text(r->label, r->r.x + 16.0f * s, r->r.y + 9.0f * s, 17.0f * s,
            (sel || ed) ? text : dim);
#else
    ui_text(r->label, r->r.x + 14.0f * s, r->r.y + 7.0f * s,
            fit_px(r->label, 17.5f * s, f.x - (r->r.x + 14.0f * s) - 8.0f * s),
            (sel || ed) ? text : dim);
#endif

    /* field body */
    Color fill = ed ? (Color){ (unsigned char)(c.r / 7), (unsigned char)(c.g / 7),
                               (unsigned char)(c.b / 7), 245 }
                    : (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 130 };
    DrawRectangleRounded(f, 0.22f, 4, fill);
    DrawRectangleRoundedLines(f, 0.22f, 4, ed ? c : ca(pal()->line, 0.95f * fade));
    if (ed)
        DrawRectangleLinesEx((Rectangle){ f.x - 1, f.y - 1, f.width + 2, f.height + 2 },
                             1.5f, c);

    float px = 17.0f * s;
    {
        /* keep "< 64 000 >" inside the (possibly narrower) field */
        float need = ui_w("64 000", px) + 2.0f * px + 20.0f * s;
        if (need > f.width)
            px = fmaxf(9.0f * s, px * f.width / need);
    }
    float ty = f.y + (f.height - px) * 0.5f - px * 0.08f;

    if (ed) {
        /* digits left-aligned, blinking caret after the current position */
        ui_text(g.num.text, f.x + 9.0f * s, ty, px, c);
        bool caret_on = fmodf(g.t, 1.0f) < 0.62f;
        if (caret_on) {
            char pre[UI_NUM_MAXLEN + 1];
            int k = clampi(g.num.caret, 0, g.num.len);
            memcpy(pre, g.num.text, (size_t)k);
            pre[k] = '\0';
            float cx = f.x + 9.0f * s + ui_w(pre, px);
            DrawRectangle((int)cx, (int)(f.y + 6.0f * s), (int)fmaxf(1.5f, 2.0f * s),
                          (int)(f.height - 12.0f * s), c);
        }
        ui_text("EDIT", f.x + f.width - ui_w("EDIT", 11.5f * s) - 8.0f * s,
                f.y + 4.0f * s, 11.5f * s, ca(c, 0.95f));
    } else {
        Color ch = sel ? ca(pal()->text, 0.95f * fade) : ca(pal()->dim, fade);
        ui_text("<", f.x + 8.0f * s, ty, px, ch);
        ui_text(">", f.x + f.width - 16.0f * s, ty, px, ch);
        char vb[24];
        fmt_count_buf(cap_want(), vb, sizeof(vb));
        float nw = ui_w(vb, px);
        ui_text(vb, f.x + (f.width - nw) * 0.5f, ty, px, c);
    }

    /* warnings / hint below the field */
    if (wa[0] || wb[0]) {
#if defined(__ANDROID__)
        float wy = r->r.y + 60.0f * s;
#else
        float wy = r->r.y + 40.0f * s;
#endif
        if (wa[0]) {
            ui_text(wa, r->r.x + 14.0f * s, wy,
                    fit_px(wa, 11.5f * s, r->r.width - 28.0f * s), c);
            wy += 15.0f * s;
        }
        if (wb[0]) ui_text(wb, r->r.x + 14.0f * s, wy,
                           fit_px(wb, 11.5f * s, r->r.width - 28.0f * s),
                           lvl >= 2 ? c : ca((Color){ 255, 200, 120, 255 }, fade));
    } else {
#if defined(__ANDROID__)
        /* short enough for one line in the half-width card at 145 % UI SCALE */
        ui_text("tap the field to type  -  < > step 1 000",
                r->r.x + 16.0f * s, r->r.y + 60.0f * s, 13.0f * s,
                ca(pal()->dim, 0.85f * fade));
#else
        {
            const char *ch = "click or ENTER to type    LEFT/RIGHT step 1 000 (SHIFT 100)";
            ui_text(ch, r->r.x + 14.0f * s, r->r.y + 40.0f * s,
                    fit_px(ch, 11.5f * s, r->r.width - 28.0f * s), dim);
        }
#endif
    }
}

static void draw_settings(const MenuLayout *L, float fade) {
    float s = settings_s();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;
    float pad = 26.0f * s;

    draw_scrim(176.0f, fade, false);
    screen_panel(p, fade, accent);

    ui_text("SETTINGS", p.x + pad, p.y + 16.0f * s, 34.0f * s, text);
    if (g.cap_warn_banner) {
        char wv[24], rv[24], wb[220];
        fmt_count_buf(cap_want(), wv, sizeof(wv));
        fmt_count_buf(matter_recommend_particles(), rv, sizeof(rv));
        snprintf(wb, sizeof(wb),
                 "! MAX PARTICLES %s is above this machine's recommendation (%s) - expect < 60 fps",
                 wv, rv);
        ui_text(wb, p.x + pad + 2.0f * s, p.y + 62.0f * s,
                fit_px(wb, 13.0f * s, p.width - 2.0f * pad - 4.0f * s),
                ca((Color){ 255, 130, 120, 255 }, fade));
    } else {
        const char *sub = "audio  /  interface  /  display  /  performance";
        const char *saved = "saved next to Matter.exe";
        float spx = fit_px(sub, 13.5f * s,
                           p.width - 2.0f * pad - ui_w(saved, 12.5f * s) - 12.0f * s);
        ui_text(sub, p.x + pad + 2.0f * s, p.y + 62.0f * s, spx, dim);
        ui_text_r(saved, p.x + p.width - pad, p.y + 62.0f * s,
                  fit_px(saved, 12.5f * s, p.width - 2.0f * pad - 12.0f * s), dim);
    }
    ui_hline(p.x + pad, p.x + p.width - pad, p.y + 90.0f * s,
             ca(pal()->line, 0.95f * fade));

    draw_row_highlight(L, fade, accent);

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        if (r->kind == RK_HEADER) {
            /* turn-51: small accent diamond + gradient rule before each
               section heading */
            {
                float bx = r->r.x + 6.0f * s, by = r->r.y + 10.5f * s, br = 2.8f * s;
                DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                             (Vector2){ bx + br, by }, accent2);
                DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                             (Vector2){ bx - br, by }, accent2);
            }
            ui_text(r->label, r->r.x + 14.0f * s, r->r.y + 3.0f * s, 13.0f * s, accent2);
            float lw = ui_w(r->label, 13.0f * s);
            float lx0 = r->r.x + lw + 24.0f * s;
            DrawRectangleGradientH((int)lx0, (int)(r->r.y + 15.0f * s),
                                   (int)fmaxf(1.0f, r->r.x + r->r.width - lx0), 1,
                                   ca(accent2, 0.55f * fade), ca(pal()->line, 0.95f * fade));
            continue;
        }
        if (r->focus == 7) {
            draw_cap_row(r, r->focus == g.focus, fade);
            continue;
        }
        bool sel = r->focus == g.focus;
        float ly = r->r.y + 7.0f * s;
        float lpx = 17.5f * s, vpx = 16.0f * s;
        /* turn-56: keep the label and its right-aligned value / switch in
           their own column even when the page is squeezed to its width
           fit (narrow portrait window).  Same row box, so hit tests stay
           identical - only the two type sizes shrink together. */
        {
            float extra = (r->kind == RK_TOGGLE)
                        ? 12.0f * s + fmaxf(30.0f, 32.0f * s) : 0.0f;
            float room = r->r.width - 28.0f * s - 8.0f * s - extra;
            float lw0 = ui_w(r->label, lpx), vw0 = ui_w(r->value, vpx);
            if (r->value[0] && room > 0.1f && lw0 + vw0 > room) {
                float f = room / (lw0 + vw0);
                lpx *= f; vpx *= f;
            }
        }
        ui_text(r->label, r->r.x + 14.0f * s, ly, lpx, sel ? text : dim);

        if (r->kind == RK_SLIDER) {
            ui_text_r(r->value, r->r.x + r->r.width - 14.0f * s, ly + 1.0f * s, vpx,
                      sel ? accent2 : ca(pal()->text, 0.92f * fade));
            Rectangle tr = slider_track(r->r);
            DrawRectangleRounded(tr, 0.5f, 4, ca(pal()->line, 0.95f * fade));
            float t = 0.0f;
            if (r->vmax > r->vmin)
                t = clampf((float)(r->vi - r->vmin) / (float)(r->vmax - r->vmin), 0.0f, 1.0f);
            if (t > 0.0f) {
                Rectangle f = tr;
                f.width = tr.width * t;
                DrawRectangleRounded(f, 0.5f, 4, ca(accent, 0.95f * fade));
                if (f.width > 7.0f * s)
                    DrawRectangleRounded((Rectangle){ f.x + 2.0f * s, f.y + 0.6f * s,
                                                      f.width - 4.0f * s, 1.4f * s },
                                         0.5f, 3, ca((Color){ 255, 255, 255, 255 },
                                                     0.28f * fade));
            }
            float kx = tr.x + tr.width * t;
            float ky = tr.y + tr.height * 0.5f;
            if (sel) {
                DrawCircleV((Vector2){ kx, ky }, fmaxf(8.0f, 10.5f * s),
                            ca(accent2, 0.26f * fade));
            }
            DrawCircleV((Vector2){ kx, ky },
                        fmaxf(4.0f, 5.5f * s), sel ? text : ca(pal()->text, 0.9f * fade));
            if (sel)
                DrawCircleLinesV((Vector2){ kx, ky }, fmaxf(6.4f, 7.2f * s),
                                 ca(accent2, 0.85f * fade));
        } else if (r->kind == RK_TOGGLE) {
            float vx = r->r.x + r->r.width - 14.0f * s;
            bool on = r->vi != 0;
            /* MUSIC MUTE stores the mute flag in vi but reads ON / MUTED:
               ON is the lit state, MUTED the neutral one */
            if (strcmp(r->label, "MUSIC MUTE") == 0) on = !on;
            Color vc = on ? accent2 : dim;
            ui_text_r(r->value, vx, ly + 1.0f * s, vpx, vc);
            /* turn-51: a proper pill switch - track, lit outline when on,
               and a knob that slides to the right - replaces the flat dot */
            float tw = fmaxf(30.0f, 32.0f * s), th = fmaxf(14.0f, 15.0f * s);
            Rectangle sw = { vx - ui_w(r->value, vpx) - 12.0f * s - tw,
                             ly + 8.5f * s, tw, th };
            DrawRectangleRounded(sw, 0.5f, 6,
                                 on ? ca(accent2, 0.26f * fade)
                                    : ca(pal()->line, 0.78f * fade));
            DrawRectangleRoundedLines(sw, 0.5f, 6,
                                      on ? ca(accent2, 0.90f * fade)
                                         : ca(pal()->line, 0.95f * fade));
            float kr = th * 0.5f - 2.2f * s;
            float kx = on ? sw.x + sw.width - th * 0.5f : sw.x + th * 0.5f;
            DrawCircleV((Vector2){ kx, sw.y + th * 0.5f }, kr,
                        on ? accent2 : ca(pal()->dim, 0.95f * fade));
            if (on)
                DrawCircleV((Vector2){ kx - kr * 0.28f, sw.y + th * 0.5f - kr * 0.28f },
                            fmaxf(0.8f, kr * 0.32f),
                            ca((Color){ 255, 255, 255, 255 }, 0.55f * fade));
            if (sel)
                DrawCircleLinesV((Vector2){ kx, sw.y + th * 0.5f }, kr + 2.4f * s,
                                 ca(accent2, 0.55f * fade));
        } else if (r->kind == RK_CYCLE) {
            ui_text_r(r->value, r->r.x + r->r.width - 14.0f * s, ly + 1.0f * s, vpx,
                      sel ? accent2 : ca(pal()->text, 0.92f * fade));
        } else {
            ui_text_r(r->value, r->r.x + r->r.width - 14.0f * s, ly + 2.0f * s, vpx * 0.875f,
                      sel ? accent : dim);
        }
    }

#if defined(__EMSCRIPTEN__)
    if (menu_quality_setting() == 0) {
        ui_text("QUALITY AUTO: target 30 fps - steps down only past 45 ms for 3 s, floor MEDIUM - MAX PARTICLES stays as configured",
                L->note.x, L->note.y, 12.0f * s, dim);
    } else if (matter_web_cap_ceiling() > 0) {
        char av[24], cv[24], an[240];
        fmt_count_buf(matter_cap(), av, sizeof(av));
        fmt_count_buf(cap_want(), cv, sizeof(cv));
        snprintf(an, sizeof(an),
                 "QUALITY %s: %s particles active now (configured %s) - returns to the configured cap when frames recover",
                 menu_quality_name(menu_quality_setting()), av, cv);
        ui_text(an, L->note.x, L->note.y, 12.0f * s, accent2);
    } else {
        ui_text("QUALITY is a fixed level - AUTO is off until you select AUTO again   -   RESET LAYOUT restores the panel grid",
                L->note.x, L->note.y, 12.0f * s, dim);
    }
#else
    {
        const char *nt = "MAX PARTICLES: type or preset (recommendation measured at boot)   -   RESET LAYOUT restores the panel grid";
        ui_text(nt, L->note.x, L->note.y, fit_px(nt, 12.0f * s, L->note.width), dim);
    }
#endif

    {
        const char *hint = "UP/DOWN select    LEFT/RIGHT step    ENTER edit/activate    SHIFT fine    ESC back";
        ui_text(hint, p.x + pad, p.y + p.height - 26.0f * s,
                fit_px(hint, fmaxf(11.0f, 12.5f * s), p.width - 2.0f * pad), dim);
    }
}

/* ------------------------------------------------------------------ */
/* drawing: guide                                                     */
/* ------------------------------------------------------------------ */
static void draw_guide(const MenuLayout *L, float fade) {
    float gs = guide_s();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, 0.92f * fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;
    float pad = 28.0f * gs;

    draw_scrim(184.0f, fade, true);
    screen_panel(p, fade, accent);

    ui_text("FIELD GUIDE", p.x + pad, p.y + 20.0f * gs, 34.0f * gs, text);
    ui_text("every control, every slider - generated from the code that runs it",
            p.x + pad + 2.0f * gs, p.y + 60.0f * gs, 14.5f * gs, dim);

    Rectangle bb = L->back_btn;
    bool hover = CheckCollisionPointRec(ui_mouse(), bb);
    ui_button_draw(bb, "BACK", hover, hover ? accent2 : accent,
                   fmaxf(11.0f, 12.5f * gs));
    ui_text_r("ESC", bb.x - 10.0f * gs, bb.y + 8.0f * gs, 12.0f * gs, dim);

    ui_hline(p.x + pad, p.x + p.width - pad, L->guide_view.y - 8.0f * gs,
             ca(pal()->line, 0.95f * fade));

    Rectangle v = L->guide_view;
    g_clip_on = true;
    g_clip_y0 = v.y;
    g_clip_y1 = v.y + v.height;
    float top = v.y - g.scroll;
    guide_column_left(v.x, top, L->guide_colw, true);
    guide_column_right(v.x + L->guide_colw + L->guide_gap, top, L->guide_colw, true);
    g_clip_on = false;

    /* soft edges so a partially scrolled row never looks like overlap */
    float edge = 26.0f * gs;
    Color pc = ca(pal()->panel, fade);
    Color zero = pc;
    zero.a = 0;
    DrawRectangleGradientV((int)v.x, (int)(v.y + v.height - edge),
                           (int)v.width, (int)edge, zero, pc);
    if (g.scroll > 0.5f)
        DrawRectangleGradientV((int)v.x, (int)v.y, (int)v.width, (int)edge, pc, zero);

    if (L->guide_max > 0.5f) {
        float barx = p.x + p.width - 11.0f * gs;
        float bw = fmaxf(2.0f, 3.0f * gs);
        DrawRectangle((int)barx, (int)v.y, (int)bw, (int)v.height,
                      ca(pal()->line, 0.8f * fade));
        float frac = clampf(v.height / (v.height + L->guide_max), 0.08f, 1.0f);
        float th = v.height * frac;
        float ty = v.y + (v.height - th) * (L->guide_max > 0.0f ? g.scroll / L->guide_max : 0.0f);
        DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 3,
                             ca(accent, 0.85f * fade));
    }

    {
        /* turn-52: at UI SCALE 145 % on an 800x480 canvas the left legend and
           the right scroll hint were each wider than half the panel and ran
           into each other.  Measure both, shrink the footer type together
           until they fit with a gap (floor 11 px), and drop the legend only
           if even that is not enough. */
        const char *fl = "slider notes read live from the PHYSICS panel's PARAMS table";
        const char *fr = L->guide_max > 0.5f
                       ? "wheel / drag / UP-DOWN scroll    ESC back" : "ESC back";
        float hint = fmaxf(11.0f, 12.5f * gs);
        float avail = p.width - 2.0f * pad;
        float lw = ui_w(fl, hint), rw = ui_w(fr, hint);
        float gapw = 16.0f * gs;
        if (lw + rw + gapw > avail && lw + rw > 0.01f) {
            float f = (avail - gapw) / (lw + rw);
            hint = fmaxf(11.0f, hint * f);
            lw = ui_w(fl, hint);
            rw = ui_w(fr, hint);
        }
        if (lw + rw + gapw <= avail + 0.5f)
            ui_text(fl, p.x + pad, p.y + p.height - 30.0f * gs, hint, dim);
        if (L->guide_max > 0.5f)
            ui_text_r(fr, p.x + p.width - pad, p.y + p.height - 30.0f * gs, hint,
                      ca(accent2, 0.9f * fade));
        else
            ui_text_r(fr, p.x + p.width - pad, p.y + p.height - 30.0f * gs, hint, dim);
    }
}

/* ------------------------------------------------------------------ */
/* drawing: credits                                                   */
/* ------------------------------------------------------------------ */
/* turn-50/51/52: the DeepSeek V4.1 Flash builds that worked on MATTER are
   credited as co-designers and programmers next to the owner, with the
   dates each model was in use (second, smaller line under the name).
   turn-52: the un-suffixed first row is gone - the roll call is the two
   dated builds only: 1017 (17 Oct - 14 Dec 2026) and 1214 (14 Dec 2026 -
   present). */
#define CRED_DS_COUNT 2
static const char *CRED_NAMES[CRED_DS_COUNT + 1] = {
    "DeepSeek V4.1 Flash 1017",
    "DeepSeek V4.1 Flash 1214",
    "ArcNovaOfficial"
};
static const char *CRED_DATES[CRED_DS_COUNT] = {
    "17 Oct - 14 Dec 2026",
    "14 Dec 2026 - present"
};
static const char *CRED_TITLES[CRED_DS_COUNT + 1] = {
    "co-designer and programmer",
    "co-designer and programmer",
    "concept, direction, playtesting and design"
};
#define CRED_DS_NOTE "built with DeepSeek Harness - co-wrote the simulation, UI, music engine and tests with the owner"
#define CRED_ARC_NOTE "designed the labs, physics feel, visual direction and menus; ran every test build and drove every revision"

static const char *CRED_ROLE[6] = {
    "ENGINE", "INTERFACE", "MUSIC", "TOOLCHAIN", "WORDS", "THANKS"
};
static const char *CRED_TEXT[6] = {
    "mass-weighted soft-sphere contact, charge, spring bonds, pressure and a real thermostat",
    "anchored auto-sized panels, offscreen capture, and this menu",
    "six generative themes, rendered at boot by sim_music",
    "C11  -  raylib 6.2  -  w64devkit  -  -O2",
    "the README, the in-game guide, and these PARAMS-driven slider notes",
    "everyone who poured a droplet and watched it find a phase"
};

/* turn-56: CREDITS is a fixed-height page, but its wrapped text lives in a
   column of width W - 2*pad - 128*s: on a narrow portrait window with a
   raised UI SCALE (900x1200 @ 115-145 %) W stops growing while the type
   does, the paragraphs wrap onto more lines and the CRAFT list ran into
   the BACK row.  Measure the real content height (the same wrap_text calls
   draw_credits makes) and take the largest scale <= msc() that clears the
   back row, exactly like the F1 card's fit loop. */
static float credits_s(void) {
    float s = msc();
    float vw = menu_vw(), vh = menu_vh();
    Color dummy = { 0, 0, 0, 0 };
    for (int it = 0; it < 40; it++) {
        float W = fminf(860.0f * s, vw - 48.0f * s);
        float H = fminf(620.0f * s, vh - 24.0f * s);
        float pad = 28.0f * s, role_w = 128.0f * s;
        float ty = 100.0f * s + 24.0f * s + 2.0f * 46.0f * s;
        ty += wrap_text(CRED_DS_NOTE, 0, 0, W - 2.0f * pad, 13.5f * s, dummy, false) + 18.0f * s;
        ty += 28.0f * s;
        ty += wrap_text(CRED_ARC_NOTE, 0, 0, W - 2.0f * pad, 13.5f * s, dummy, false) + 10.0f * s;
        ty += 14.0f * s + 23.0f * s;
        for (int i = 0; i < 6; i++) {
            float rh = wrap_text(CRED_TEXT[i], 0, 0, W - 2.0f * pad - role_w, 13.5f * s, dummy, false);
            ty += fmaxf(29.0f * s, rh + 8.0f * s);
        }
        if (ty <= H - 74.0f * s - 4.0f * s || s <= 0.55f) break;
        s *= 0.96f;
        if (s < 0.55f) s = 0.55f;
    }
    return s;
}

static void draw_credits(const MenuLayout *L, float fade) {
    float s = credits_s();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;
    float pad = 28.0f * s;
    float right = p.x + p.width - pad;

    draw_scrim(178.0f, fade, false);
    screen_panel(p, fade, accent);

    ui_text("CREDITS", p.x + pad, p.y + 16.0f * s, 34.0f * s, text);
    ui_text("how this laboratory was made", p.x + pad + 2.0f * s,
            p.y + 60.0f * s, 14.5f * s, dim);
    ui_hline(p.x + pad, right, p.y + 88.0f * s,
             ca(pal()->line, 0.9f * fade));

    /* the people and model builds directly responsible for the project */
    float ty = p.y + 100.0f * s;
    {
        float bx = p.x + pad + 4.0f * s, by = ty + 7.0f * s, br = 3.2f * s;
        DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                     (Vector2){ bx + br, by }, accent2);
        DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                     (Vector2){ bx - br, by }, accent2);
    }
    ui_text("CO-DESIGN", p.x + pad + 12.0f * s, ty, 13.0f * s, accent2);
    ty += 24.0f * s;
    for (int i = 0; i < CRED_DS_COUNT; i++) {
        ui_text(CRED_NAMES[i], p.x + pad, ty, 18.0f * s, text);
        ui_text_r(CRED_TITLES[i], right, ty + 4.0f * s, 13.0f * s, accent2);
        /* usage dates as a smaller second line under the name */
        ui_text(CRED_DATES[i], p.x + pad, ty + 21.0f * s, 12.5f * s, dim);
        /* two dated rows left room in the card: a slightly more generous
           46 px pitch keeps the block balanced above the CRAFT list */
        ty += 46.0f * s;
    }
    {
        float nh = wrap_text(CRED_DS_NOTE, p.x + pad, ty + 2.0f * s,
                             p.width - 2.0f * pad, 13.5f * s, dim, true);
        ty += nh + 18.0f * s;
    }
    ui_text(CRED_NAMES[CRED_DS_COUNT], p.x + pad, ty, 19.0f * s, text);
    ui_text_r(CRED_TITLES[CRED_DS_COUNT], right, ty + 4.0f * s, 13.0f * s, accent2);
    ty += 28.0f * s;
    {
        float nh = wrap_text(CRED_ARC_NOTE, p.x + pad, ty,
                             p.width - 2.0f * pad, 13.5f * s, dim, true);
        ty += nh + 10.0f * s;
    }

    ui_hline(p.x + pad, right, ty,
             ca(pal()->line, 0.9f * fade));
    ty += 14.0f * s;
    {
        float bx = p.x + pad + 4.0f * s, by = ty + 7.0f * s, br = 3.2f * s;
        DrawTriangle((Vector2){ bx, by - br }, (Vector2){ bx - br, by },
                     (Vector2){ bx + br, by }, accent2);
        DrawTriangle((Vector2){ bx, by + br }, (Vector2){ bx + br, by },
                     (Vector2){ bx - br, by }, accent2);
    }
    ui_text("CRAFT", p.x + pad + 12.0f * s, ty, 13.0f * s, accent2);
    ty += 23.0f * s;
    float role_w = 128.0f * s;
    for (int i = 0; i < 6; i++) {
        ui_text(CRED_ROLE[i], p.x + pad, ty + 2.0f * s, 12.0f * s, accent2);
        float rh = wrap_text(CRED_TEXT[i], p.x + pad + role_w, ty,
                             p.width - 2.0f * pad - role_w, 13.5f * s,
                             ca(pal()->text, 0.95f * fade), true);
        ty += fmaxf(29.0f * s, rh + 8.0f * s);
    }

    draw_row_highlight(L, fade, accent);
    const MenuRow *r = &L->row[0];
    bool sel = r->focus == g.focus;
    ui_text("BACK", r->r.x + 16.0f * s, r->r.y + (r->r.height - 17.0f * s) * 0.5f, 17.0f * s,
            sel ? text : dim);
    ui_text_r("ESC", r->r.x + r->r.width - 16.0f * s, r->r.y + 9.0f * s,
              12.5f * s, sel ? accent2 : dim);

    float hint = fmaxf(11.0f, 12.0f * s);
    ui_text(F("MATTER %s  -  no external assets  -  one window", APP_VER),
            p.x + pad, p.y + p.height - 26.0f * s, hint, dim);
    ui_text_r("ENTER / ESC back", right,
              p.y + p.height - 26.0f * s, hint, dim);
}

/* ------------------------------------------------------------------ */
/* MUSIC: the jukebox                                                 */
/* ------------------------------------------------------------------ */
/* One shared rotation covers every screen: the same six pieces play on
   the title, in the pause menu and in the lab, with no phase-specific
   tracks.  The copy below is written in menu.c (not in the music
   module) because it is interface text; the track list itself is read
   from sim_music, so adding a track to MATTER_SONGS lists it here as
   long as one blurb/where line is added too.                          */
#define MUSIC_MAX_TRACKS 8
#define MUSIC_CHIPS      4

static const char *MUSIC_BLURB[MUSIC_MAX_TRACKS] = {
    "wondrous lydian - glass arpeggios over an open pad; clear, floating, unresolved",
    "relaxing dorian - stepwise lines over a patient pulse; warm, unhurried, low",
    "inspiring major - rising fourths and a steady lift; the most forward-driving piece",
    "wondrous mixolydian - bright chords laid flat like a bed of crystal, no hard edge",
    "relaxing major - the slowest current here; long tones, soft bass, plenty of air",
    "inspiring lydian - wide, sunlit intervals with a bell at the end of every phrase",
    "an original generative piece, rendered at boot",
    "an original generative piece, rendered at boot"
};
static const char *MUSIC_WHERE[MUSIC_MAX_TRACKS] = {
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)",
    "title + pause menus and the lab (shared rotation)"
};

typedef struct {
    Rectangle panel;
    Rectangle now;                    /* now-playing strip              */
    Rectangle list;                   /* list background                */
    Rectangle row[MUSIC_MAX_TRACKS];
    Rectangle desc;                   /* selected-track description     */
    Rectangle prev, next, mute, back;
    Rectangle volume;                 /* track of the volume slider     */
    Rectangle chip[MUSIC_CHIPS];
    int   nrow, nchip;
    float row_h;
} MusicLayout;

static MusicLayout g_ml;

static float music_s(void) {
    float s = msc();
    /* turn-50 layout is 648 design px tall: fit it to the window instead
       of shrinking every glyph below the readability floor */
    float fit = (menu_vh() - 16.0f) / 656.0f;
    if (fit < s) s = fit;
    /* turn-56: the transport row is 822*s wide plus the 26*s panel pad, and
       on a narrow window W = vw - 32*s, so the page only fits while
       s <= vw / 880.  On 900x1200 at 115-145 % the chips ran off the
       panel (and the blurb / hint were clipped). */
    float wfit = menu_vw() / 880.0f;
    if (wfit < s) s = wfit;
    if (s < 0.66f) s = 0.66f;
    return s;
}

static int music_visible_tracks(void) {
    int n = sm_track_count();
    if (n < 0) n = 0;
    if (n > MUSIC_MAX_TRACKS) n = MUSIC_MAX_TRACKS;
    return n;
}

static void music_time_text(char *buf, size_t nb, float seconds) {
    if (!buf || nb == 0) return;
    buf[0] = '\0';
    if (nb < 8) return;
    if (seconds < 0.0f) seconds = 0.0f;
    if (seconds > 5999.0f) seconds = 5999.0f;      /* 99:59 ceiling */
    int m = (int)(seconds / 60.0f);
    int ss = (int)(seconds - (float)m * 60.0f + 0.5f);
    if (ss >= 60) { ss -= 60; m++; }
    if (m < 0) m = 0;
    if (m > 99) m = 99;
    if (ss < 0) ss = 0;
    if (ss > 59) ss = 59;
    snprintf(buf, nb, "%d:%02d", m, ss);
}

static const char *music_auto_text(void) {
    float a = sm_autocycle();
    if (a > 0.5f) return F("auto-cycle  every %.0f s", (double)a);
    if (a < -0.5f) return "auto-cycle  at track end";
    return "auto-cycle  off";
}

static void music_build_layout(void) {
    float s = music_s(), vw = menu_vw(), vh = menu_vh();
    MusicLayout *L = &g_ml;
    memset(L, 0, sizeof(*L));
    float W = fminf(1000.0f * s, vw - 32.0f * s);
    float H = 648.0f * s;
    if (H > vh - 16.0f * s) H = vh - 16.0f * s;
    float x = (vw - W) * 0.5f, y = (vh - H) * 0.5f;
    float pad = 26.0f * s;
    L->panel = (Rectangle){ x, y, W, H };
    L->back = (Rectangle){ x + W - pad - 96.0f * s, y + 22.0f * s,
                           96.0f * s, 30.0f * s };

    float cursor = y + 92.0f * s;
    L->now = (Rectangle){ x + pad, cursor, W - 2.0f * pad, 92.0f * s };
    cursor += 92.0f * s + 26.0f * s;   /* room for the list column header */

    int n = music_visible_tracks();
    L->nrow = n;
    L->row_h = 38.0f * s;
    L->list = (Rectangle){ x + pad, cursor, W - 2.0f * pad,
                           (float)n * L->row_h + 8.0f * s };
    for (int i = 0; i < n; i++) {
        L->row[i] = (Rectangle){ L->list.x + 4.0f * s,
                                 L->list.y + 4.0f * s + (float)i * L->row_h,
                                 L->list.width - 8.0f * s, L->row_h - 4.0f * s };
    }
    cursor += L->list.height + 8.0f * s;

    L->desc = (Rectangle){ x + pad, cursor, W - 2.0f * pad, 74.0f * s };
    cursor += 74.0f * s + 14.0f * s;   /* room for the control labels */

    float cy = cursor + 20.0f * s;      /* captions sit on the cursor line */
    L->prev = (Rectangle){ x + pad, cy, 66.0f * s, 32.0f * s };
    L->next = (Rectangle){ L->prev.x + 70.0f * s, cy, 66.0f * s, 32.0f * s };
    L->mute = (Rectangle){ L->next.x + 70.0f * s, cy, 84.0f * s, 32.0f * s };
    float vx = L->mute.x + L->mute.width + 34.0f * s;
    L->volume = (Rectangle){ vx, cy + 13.0f * s, 160.0f * s, 6.0f * s };
    float chip_x = vx + 160.0f * s + 32.0f * s;
    for (int c = 0; c < MUSIC_CHIPS; c++) {
        L->chip[c] = (Rectangle){ chip_x + (float)c * 88.0f * s, cy,
                                  82.0f * s, 32.0f * s };
    }
    L->nchip = MUSIC_CHIPS;
}

static void music_volume_from_mouse(float mx) {
    Rectangle tr = g_ml.volume;
    if (tr.width < 1.0f) return;
    float t = clampf((mx - tr.x) / tr.width, 0.0f, 1.0f);
    int v = (int)lroundf(t * 12.0f);
    v = clampi(v, 0, 12);
    if (v != sm_volume()) { sm_set_volume(v); mark_dirty(); }
}

static void music_step_volume(int dir) {
    int v = clampi(sm_volume() + dir, 0, 12);
    if (v != sm_volume()) { sm_set_volume(v); mark_dirty(); }
}

static void music_set_cycle(int idx) {
    idx = wrapi(idx, 4);
    if (fabsf(sm_autocycle() - AUTOCYCLE_VALUES[idx]) > 0.25f) {
        sm_set_autocycle(AUTOCYCLE_VALUES[idx]);
        mark_dirty();
    }
}

static void music_select(int idx) {
    int n = music_visible_tracks();
    if (n <= 0) { g.music_sel = 0; return; }
    g.music_sel = wrapi(idx, n);
    if (g.focus < n) g.focus = g.music_sel;
}

static void music_transport(int dir) {
    if (dir > 0) sm_next(); else sm_prev();
    /* the description follows the transport only while a track row owns
       the focus; otherwise the user keeps the row they were reading */
    int n = music_visible_tracks();
    int cur = sm_track_index();
    if (n > 0 && cur >= 0 && g.focus < n) {
        g.music_sel = cur;
        g.focus = cur;
    }
}

static void music_draw(const MenuLayout *ML, float fade) {
    (void)ML;
    float s = music_s();
    MusicLayout *L = &g_ml;
    music_build_layout();
    Rectangle p = L->panel;
    int n = L->nrow;
    int cur = sm_track_index();
    int sel = clampi(g.music_sel, 0, n > 0 ? n - 1 : 0);
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    /* muted state: calm violet + the word MUTED / pause-bars icon (never a
       red-against-green signal) */
    Color muted_col = ca((Color){ 202, 184, 255, 255 }, fade);

    draw_scrim(176.0f, fade, false);
    screen_panel(p, fade, accent);

    float pad = 26.0f * s;
    ui_text("MUSIC", p.x + pad, p.y + 16.0f * s, 34.0f * s, text);
    {
        char sub[160];
        snprintf(sub, sizeof(sub),
                 "the complete soundtrack  -  %d generated pieces, no audio files", n);
        ui_text(sub, p.x + pad + 2.0f * s, p.y + 60.0f * s,
                fit_px(sub, 13.5f * s, L->back.x - 10.0f * s - (p.x + pad + 2.0f * s)), dim);
    }
    bool back_hover = CheckCollisionPointRec(ui_mouse(), L->back);
    bool back_focus = g.focus == n + 5;
    ui_button_draw(L->back, "BACK", back_hover || back_focus,
                   (back_hover || back_focus) ? accent2 : accent,
                   fmaxf(11.0f, 12.5f * s));
    ui_text_r("ESC", L->back.x - 10.0f * s, L->back.y + 8.0f * s, 12.0f * s, dim);
    ui_hline(p.x + pad, p.x + p.width - pad, p.y + 84.0f * s,
             ca(pal()->line, 0.95f * fade));

    /* ---- now playing ------------------------------------------------- */
    {
        Rectangle nr = L->now;
        DrawRectangleRounded(nr, 0.12f, 4,
                             (Color){ pal()->panel.r + 8, pal()->panel.g + 8,
                                      pal()->panel.b + 12, 240 });
        DrawRectangleRoundedLines(nr, 0.12f, 4, ca(pal()->accent, 0.60f * fade));

        bool muted = sm_muted();
        bool has = n > 0 && cur >= 0;
        Color state_col = !has ? dim : muted ? muted_col : accent2;
        float icon_x = nr.x + 20.0f * s, icon_y = nr.y + 32.0f * s;
        if (!has) {
            DrawRectangle((int)(icon_x - 4.0f * s), (int)(icon_y - 4.0f * s),
                          (int)(8.0f * s), (int)(8.0f * s), state_col);
        } else if (muted) {
            DrawRectangle((int)(icon_x - 6.0f * s), (int)(icon_y - 9.0f * s), (int)(4.0f * s),
                          (int)(18.0f * s), state_col);
            DrawRectangle((int)(icon_x + 2.0f * s), (int)(icon_y - 9.0f * s), (int)(4.0f * s),
                          (int)(18.0f * s), state_col);
        } else {
            DrawTriangle((Vector2){ icon_x - 5.0f * s, icon_y - 9.0f * s },
                         (Vector2){ icon_x - 5.0f * s, icon_y + 9.0f * s },
                         (Vector2){ icon_x + 9.0f * s, icon_y }, state_col);
        }

        ui_text("NOW PLAYING", nr.x + 42.0f * s, nr.y + 10.0f * s, UI_T_CAPTION * s, dim);
        ui_text(has ? sm_track_name_at(cur) : "no tracks rendered",
                nr.x + 42.0f * s, nr.y + 24.0f * s, 24.0f * s, text);

        float len = has ? sm_track_length_at(cur) : 0.0f;
        char lenbuf[16], posbuf[16];
        music_time_text(lenbuf, sizeof(lenbuf), len);
        double el = has ? sm_track_elapsed() : 0.0;
        float pos = (len > 0.01f) ? (float)fmod(el, (double)len) : 0.0f;
        music_time_text(posbuf, sizeof(posbuf), pos);
        if (has) {
            ui_text(F("%s  -  %d BPM  -  %s loop", sm_track_mood_at(cur),
                      sm_track_bpm_at(cur), lenbuf),
                    nr.x + 42.0f * s, nr.y + 55.0f * s, 13.0f * s, accent2);
        } else {
            ui_text("audio device unavailable - the menu still lists the score",
                    nr.x + 42.0f * s, nr.y + 55.0f * s, 13.0f * s, dim);
        }

        float barw = nr.width * 0.50f;
        float bart = (len > 0.01f) ? clampf(pos / len, 0.0f, 1.0f) : 0.0f;
        Rectangle br = { nr.x + 42.0f * s, nr.y + 78.0f * s, barw, 5.0f * s };
        DrawRectangleRounded(br, 0.5f, 4, ca(pal()->line, 0.95f * fade));
        if (bart > 0.0f) {
            Rectangle bf = { br.x, br.y, br.width * bart, br.height };
            DrawRectangleRounded(bf, 0.5f, 4, accent2);
            if (bf.width > 6.0f * s)
                DrawRectangleRounded((Rectangle){ bf.x + 2.0f * s, bf.y + 0.6f * s,
                                                  bf.width - 4.0f * s, 1.4f * s },
                                     0.5f, 3, ca((Color){ 255, 255, 255, 255 }, 0.35f * fade));
        }
        if (has)
            ui_text(F("%s / %s", posbuf, lenbuf), br.x + br.width + 10.0f * s,
                    nr.y + 72.0f * s, 12.0f * s, dim);

        ui_text_r(!has ? "IDLE" : muted ? "MUTED" : "PLAYING",
                  nr.x + nr.width - 18.0f * s, nr.y + 11.0f * s, 13.5f * s, state_col);
        ui_text_r("LOOP  seamless", nr.x + nr.width - 18.0f * s,
                  nr.y + 31.0f * s, UI_T_CAPTION * s, accent);
        ui_text_r(music_auto_text(), nr.x + nr.width - 18.0f * s,
                  nr.y + 49.0f * s, UI_T_CAPTION * s, dim);
        if (has)
            ui_text_r(F("track %d / %d", cur + 1, n),
                      nr.x + nr.width - 18.0f * s, nr.y + 68.0f * s, 12.0f * s, dim);
    }

    /* ---- track list -------------------------------------------------- */
    if (n > 0) {
        Rectangle lr = L->list;
        DrawRectangleRounded(lr, 0.03f, 4,
                             (Color){ pal()->panel.r, pal()->panel.g,
                                      pal()->panel.b, 215 });
        DrawRectangleRoundedLines(lr, 0.03f, 4, ca(pal()->line, 0.9f * fade));

        float hy = lr.y - 20.0f * s;
        ui_text("TRACK", lr.x + 14.0f * s, hy, UI_T_CAPTION * s, dim);
        ui_text("MOOD", lr.x + lr.width * 0.43f, hy, UI_T_CAPTION * s, dim);
        ui_text("BPM", lr.x + lr.width * 0.69f, hy, UI_T_CAPTION * s, dim);
        ui_text_r("LENGTH", lr.x + lr.width - 14.0f * s, hy, UI_T_CAPTION * s, dim);

        for (int i = 0; i < n; i++) {
            Rectangle r = L->row[i];
            bool is_cur = (i == cur);
            bool is_sel = (i == sel);
            bool hov = CheckCollisionPointRec(ui_mouse(), r);
            if (is_cur) {
                DrawRectangleRounded(r, 0.22f, 4, ca(accent, 0.16f * fade));
                DrawRectangle((int)r.x, (int)(r.y + 4.0f * s),
                              (int)fmaxf(3.0f, 3.0f * s),
                              (int)(r.height - 8.0f * s), accent2);
            }
            if (is_sel || (g.focus == i)) {
                DrawRectangleRoundedLines(r, 0.22f, 4,
                                          is_sel ? accent : ca(accent, 0.55f * fade));
            } else if (hov) {
                DrawRectangleRoundedLines(r, 0.22f, 4, ca(accent, 0.30f * fade));
            }
            float ty = r.y + (r.height - 17.0f * s) * 0.5f;
            ui_text(F("%02d", i + 1), r.x + 14.0f * s, ty + 3.5f * s, UI_T_CAPTION * s,
                    is_cur ? text : dim);
            /* transport indicator: triangle for the current track, a dot
               for the others (violet pause bars when muted) */
            float ix = r.x + 42.0f * s, iy = r.y + r.height * 0.5f;
            if (is_cur) {
                if (sm_muted()) {
                    DrawRectangle((int)(ix - 5.0f * s), (int)(iy - 6.0f * s),
                                  (int)(3.5f * s), (int)(12.0f * s), muted_col);
                    DrawRectangle((int)(ix + 2.0f * s), (int)(iy - 6.0f * s),
                                  (int)(3.5f * s), (int)(12.0f * s), muted_col);
                } else {
                    DrawTriangle((Vector2){ ix - 4.0f * s, iy - 6.0f * s },
                                 (Vector2){ ix - 4.0f * s, iy + 6.0f * s },
                                 (Vector2){ ix + 6.0f * s, iy }, accent2);
                }
            } else {
                DrawCircleV((Vector2){ ix, iy }, fmaxf(2.0f, 2.5f * s),
                            ca(pal()->line, 0.95f * fade));
            }
            ui_text(sm_track_name_at(i), r.x + 58.0f * s, ty, 17.0f * s,
                    is_cur ? text : (is_sel ? text : ca(pal()->text, 0.92f * fade)));
            ui_text(sm_track_mood_at(i), r.x + r.width * 0.43f, ty + 3.0f * s,
                    13.5f * s, ca(pal()->accent2, 0.95f * fade));
            ui_text(F("%d", sm_track_bpm_at(i)), r.x + r.width * 0.69f,
                    ty + 3.0f * s, 13.5f * s, dim);
            char lb[16];
            music_time_text(lb, sizeof(lb), sm_track_length_at(i));
            ui_text_r(lb, r.x + r.width - 14.0f * s, ty + 3.0f * s, 13.5f * s, dim);
        }
    } else {
        ui_text("no tracks available", p.x + pad, L->list.y + 10.0f * s,
                14.0f * s, dim);
    }

    /* ---- selected track: character + where it is heard --------------- */
    {
        Rectangle dr = L->desc;
        DrawRectangleRounded(dr, 0.10f, 4, ca(accent, 0.07f * fade));
        DrawRectangleRoundedLines(dr, 0.10f, 4, ca(accent, 0.50f * fade));
        if (n > 0) {
            ui_text(F("SELECTED  %02d / %02d   %s", sel + 1, n, sm_track_name_at(sel)),
                    dr.x + 14.0f * s, dr.y + 8.0f * s, UI_T_CAPTION * s, dim);
            ui_text(menu_music_blurb(sel), dr.x + 14.0f * s, dr.y + 26.0f * s,
                    fit_px(menu_music_blurb(sel), 14.5f * s, dr.width - 28.0f * s), text);
            {
                char hw[220];
                snprintf(hw, sizeof(hw), "HEARD IN  %s  -  slot %d of %d",
                         menu_music_where(sel), sel + 1, n);
                ui_text(hw, dr.x + 14.0f * s, dr.y + 51.0f * s,
                        fit_px(hw, UI_T_CAPTION * s, dr.width - 28.0f * s), accent2);
            }
        } else {
            ui_text("the jukebox needs at least one rendered track", dr.x + 14.0f * s,
                    dr.y + 26.0f * s, 14.0f * s, dim);
        }
    }

    /* ---- transport / volume / auto-cycle ----------------------------- */
    {
        bool focus_prev = g.focus == n + 2, focus_next = g.focus == n + 3;
        bool focus_mute = g.focus == n + 1;
        float bpx = fmaxf(11.0f, 12.5f * s);
        ui_button_draw(L->prev, "PREV",
                       focus_prev || CheckCollisionPointRec(ui_mouse(), L->prev),
                       accent, bpx);
        ui_button_draw(L->next, "NEXT",
                       focus_next || CheckCollisionPointRec(ui_mouse(), L->next),
                       accent, bpx);
        ui_button_draw(L->mute, sm_muted() ? "UNMUTE" : "MUTE",
                       focus_mute || sm_muted() ||
                       CheckCollisionPointRec(ui_mouse(), L->mute),
                       sm_muted() ? muted_col : accent, bpx);

        Rectangle tr = L->volume;
        bool vfocus = g.focus == n;
        float cap_y = L->prev.y - 20.0f * s;
        ui_text(F("VOLUME  %d%%", music_pct()), tr.x, cap_y, UI_T_CAPTION * s,
                vfocus ? accent2 : dim);
        DrawRectangleRounded(tr, 0.5f, 3, ca(pal()->line, 0.95f * fade));
        float t = (float)sm_volume() / 12.0f;
        if (t > 0.0f) {
            Rectangle vf = { tr.x, tr.y, tr.width * t, tr.height };
            DrawRectangleRounded(vf, 0.5f, 3, vfocus ? accent2 : accent);
        }
        /* turn-51: haloed knob with an accent ring while the volume slider
           has focus (matches the lab sliders' active handle) */
        {
            Vector2 kp = { tr.x + tr.width * t, tr.y + tr.height * 0.5f };
            DrawCircleV(kp, fmaxf(7.0f, 9.5f * s),
                        ca(vfocus ? accent2 : accent, (vfocus ? 0.30f : 0.14f) * fade));
            DrawCircleV(kp, fmaxf(4.0f, 5.5f * s),
                        vfocus ? text : ca(pal()->text, 0.9f * fade));
            DrawCircleLinesV(kp, fmaxf(6.4f, 7.3f * s),
                             ca(vfocus ? accent2 : accent, (vfocus ? 0.95f : 0.45f) * fade));
        }

        int ai = autocycle_index();
        ui_text("AUTO-CYCLE", L->chip[0].x, cap_y, UI_T_CAPTION * s,
                g.focus == n + 4 ? accent2 : dim);
        for (int c = 0; c < MUSIC_CHIPS; c++) {
            bool on = (c == ai);
            bool hov = CheckCollisionPointRec(ui_mouse(), L->chip[c]);
            Color ch = on ? accent2 : accent;
            ui_button_draw(L->chip[c], AUTOCYCLE_LABELS[c], on || hov,
                           ch, fmaxf(11.0f, 12.0f * s));
            if (g.focus == n + 4 && on)
                DrawRectangleRoundedLines(L->chip[c], 0.35f, 4, accent2);
        }
    }

    /* ---- footer ------------------------------------------------------ */
    {
        const char *f1 = "one shared rotation covers the title, pause and lab - no phase-specific tracks";
        const char *f2 = "UP/DOWN select    ENTER play/activate    N/P prev-next    SPACE mute    "
                         "LEFT/RIGHT volume    ESC back";
        ui_text(f1, p.x + pad, p.y + p.height - 44.0f * s,
                fit_px(f1, 12.0f * s, p.width - 2.0f * pad), dim);
        ui_text(f2, p.x + pad, p.y + p.height - 24.0f * s,
                fit_px(f2, fmaxf(11.0f, 12.5f * s), p.width - 2.0f * pad), dim);
    }
}

static MenuAction update_music(const MenuLayout *ML, Vector2 m, bool moved) {
    (void)ML;
    music_build_layout();
    MusicLayout *L = &g_ml;
    int n = L->nrow;
    int nf = n + 6;
    bool click = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    float wheel = GetMouseWheelMove();
    bool over_volume = CheckCollisionPointRec(m, (Rectangle){
        L->volume.x - 8.0f * music_s(), L->volume.y - 12.0f * music_s(),
        L->volume.width + 16.0f * music_s(), L->volume.height + 24.0f * music_s() });
    bool over_list = CheckCollisionPointRec(m, L->list);

    if (IsKeyPressed(KEY_ESCAPE)) { menu_back(); return MENU_ACT_NONE; }

    /* hover: focus follows the pointer, the selection follows the rows */
    for (int i = 0; i < n; i++) {
        if (CheckCollisionPointRec(m, L->row[i])) {
            g_ui_capture = true;
            if (moved) { g.focus = i; g.music_sel = i; }
        }
    }
    struct { Rectangle r; int f; } ctl[] = {
        { L->prev, n + 2 }, { L->next, n + 3 }, { L->mute, n + 1 },
        { L->back, n + 5 }, { L->volume, n }
    };
    for (int i = 0; i < 5; i++) {
        if (CheckCollisionPointRec(m, ctl[i].r)) {
            g_ui_capture = true;
            if (moved) g.focus = ctl[i].f;
        }
    }
    for (int c = 0; c < MUSIC_CHIPS; c++) {
        if (CheckCollisionPointRec(m, L->chip[c])) {
            g_ui_capture = true;
            if (moved) g.focus = n + 4;
        }
    }

    /* clicks */
    if (click) {
        for (int i = 0; i < n; i++) {
            if (CheckCollisionPointRec(m, L->row[i])) {
                g.focus = i;
                g.music_sel = i;
                sm_play_track(i);
                return MENU_ACT_NONE;
            }
        }
        if (CheckCollisionPointRec(m, L->prev)) { music_transport(-1); return MENU_ACT_NONE; }
        if (CheckCollisionPointRec(m, L->next)) { music_transport(+1); return MENU_ACT_NONE; }
        if (CheckCollisionPointRec(m, L->mute)) {
            sm_toggle_mute(); mark_dirty(); return MENU_ACT_NONE;
        }
        if (CheckCollisionPointRec(m, L->back)) { menu_back(); return MENU_ACT_NONE; }
        for (int c = 0; c < MUSIC_CHIPS; c++) {
            if (CheckCollisionPointRec(m, L->chip[c])) {
                g.focus = n + 4;
                music_set_cycle(c);
                return MENU_ACT_NONE;
            }
        }
        if (over_volume) {
            g.focus = n;
            g.music_drag = n;
            music_volume_from_mouse(m.x);
            return MENU_ACT_NONE;
        }
    }

    /* slider drag */
    if (g.music_drag >= 0) {
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) music_volume_from_mouse(m.x);
        else g.music_drag = -1;
    }

    /* wheel: volume over the slider, list navigation elsewhere */
    if (wheel != 0.0f) {
        if (over_volume) {
            music_step_volume(wheel > 0.0f ? 1 : -1);
        } else if (over_list && n > 0) {
            music_select(g.music_sel + (wheel > 0.0f ? -1 : 1));
        }
    }

    /* keyboard */
    if (n > 0 && IsKeyPressed(KEY_DOWN)) {
        g.focus = wrapi(g.focus + 1, nf);
        if (g.focus < n) g.music_sel = g.focus;
    }
    if (n > 0 && IsKeyPressed(KEY_UP)) {
        g.focus = wrapi(g.focus - 1, nf);
        if (g.focus < n) g.music_sel = g.focus;
    }
    if (IsKeyPressed(KEY_N)) music_transport(+1);
    if (IsKeyPressed(KEY_P)) music_transport(-1);
    if (IsKeyPressed(KEY_SPACE)) { sm_toggle_mute(); mark_dirty(); }
    if (IsKeyPressed(KEY_LEFT)) {
        if (g.focus == n + 4) music_set_cycle(autocycle_index() - 1);
        else music_step_volume(-1);
    }
    if (IsKeyPressed(KEY_RIGHT)) {
        if (g.focus == n + 4) music_set_cycle(autocycle_index() + 1);
        else music_step_volume(+1);
    }
    if (key_enter()) {
        if (g.focus >= 0 && g.focus < n) {
            g.music_sel = g.focus;
            sm_play_track(g.focus);
        } else if (g.focus == n + 1) {
            sm_toggle_mute(); mark_dirty();
        } else if (g.focus == n + 2) {
            music_transport(-1);
        } else if (g.focus == n + 3) {
            music_transport(+1);
        } else if (g.focus == n + 4) {
            music_set_cycle(autocycle_index() + 1);
        } else if (g.focus == n + 5) {
            menu_back();
        }
    }
    return MENU_ACT_NONE;
}

int menu_music_track_count(void) { return music_visible_tracks(); }
const char *menu_music_blurb(int track) {
    if (track < 0 || track >= MUSIC_MAX_TRACKS) return MUSIC_BLURB[MUSIC_MAX_TRACKS - 1];
    return MUSIC_BLURB[track];
}
const char *menu_music_where(int track) {
    if (track < 0 || track >= MUSIC_MAX_TRACKS) return MUSIC_WHERE[MUSIC_MAX_TRACKS - 1];
    return MUSIC_WHERE[track];
}

/* ------------------------------------------------------------------ */
/* input: shared helpers                                              */
/* ------------------------------------------------------------------ */
static bool mouse_moved(Vector2 m) {
    return fabsf(m.x - g.last_mouse.x) + fabsf(m.y - g.last_mouse.y) > 0.6f;
}

static bool hover_row(const MenuRow *r, Vector2 m, bool moved) {
    if (r->focus < 0) return false;
    bool over = CheckCollisionPointRec(m, r->r);
    if (over) {
        g_ui_capture = true;
        if (moved) g.focus = r->focus;
    }
    return over;
}

static void nav_focus(int n, bool wheel_too) {
    if (n <= 0) return;
    int step = 0;
    if (IsKeyPressed(KEY_DOWN)) step = 1;
    if (IsKeyPressed(KEY_UP)) step = -1;
    if (wheel_too) {
        float w = GetMouseWheelMove();
        if (w > 0.0f) step = -1;
        else if (w < 0.0f) step = 1;
    }
    if (step) g.focus = wrapi(g.focus + step, n);
}

/* SETTINGS: walk the rows in the order they are drawn, not by focus id.
   The web QUALITY row is inserted in the PERFORMANCE section but keeps id
   14 so the native build's ids stay contiguous and unchanged; the native
   ids are in draw order anyway, so this is the same walk there. */
static int settings_focus_step(const MenuLayout *L, int cur, int dir) {
    int ids[32], n = 0;
    for (int i = 0; i < L->n && n < (int)(sizeof(ids) / sizeof(ids[0])); i++)
        if (L->row[i].kind != RK_HEADER) ids[n++] = L->row[i].focus;
    if (n <= 0) return cur;
    int idx = 0;
    for (int i = 0; i < n; i++) if (ids[i] == cur) { idx = i; break; }
    idx = ((idx + dir) % n + n) % n;
    return ids[idx];
}

/* ------------------------------------------------------------------ */
/* input: title                                                       */
/* ------------------------------------------------------------------ */
static MenuAction update_title(const MenuLayout *L, Vector2 m, bool moved) {
    if (IsKeyPressed(KEY_ESCAPE)) return MENU_ACT_NONE;
    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        hover_row(r, m, moved);
        if (ui_tap_hit(r->r)) {
            g.focus = r->focus;
            switch (r->focus) {
                case 0: return MENU_ACT_PLAY;
                case 1: menu_open_settings(); return MENU_ACT_NONE;
                case 2: menu_open_music(); return MENU_ACT_NONE;
                case 3: menu_open_guide(); return MENU_ACT_NONE;
                case 4: menu_open_credits(); return MENU_ACT_NONE;
                case 5: return MENU_ACT_QUIT;
                default: break;
            }
        }
    }
    nav_focus(L->nfocus, true);
    if (key_enter()) {
        switch (g.focus) {
            case 0: return MENU_ACT_PLAY;
            case 1: menu_open_settings(); break;
            case 2: menu_open_music(); break;
            case 3: menu_open_guide(); break;
            case 4: menu_open_credits(); break;
            case 5: return MENU_ACT_QUIT;
            default: break;
        }
    }
    return MENU_ACT_NONE;
}

/* ------------------------------------------------------------------ */
/* input: pause                                                       */
/* ------------------------------------------------------------------ */
static MenuAction update_pause(const MenuLayout *L, Vector2 m, bool moved) {
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_SPACE)) return MENU_ACT_RESUME;
    if (IsKeyPressed(KEY_PERIOD)) matter_step();

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        hover_row(r, m, moved);
        if (ui_tap_hit(r->r)) {
            g.focus = r->focus;
            switch (r->focus) {
                case 0: return MENU_ACT_RESUME;
                case 1: menu_open_settings(); return MENU_ACT_NONE;
                case 2: menu_open_music(); return MENU_ACT_NONE;
                case 3: menu_open_guide(); return MENU_ACT_NONE;
                case 4: return MENU_ACT_RESTART;
                case 5: return MENU_ACT_QUIT_TO_TITLE;
                default: break;
            }
        }
    }
    nav_focus(L->nfocus, true);
    if (key_enter()) {
        switch (g.focus) {
            case 0: return MENU_ACT_RESUME;
            case 1: menu_open_settings(); break;
            case 2: menu_open_music(); break;
            case 3: menu_open_guide(); break;
            case 4: return MENU_ACT_RESTART;
            case 5: return MENU_ACT_QUIT_TO_TITLE;
            default: break;
        }
    }
    return MENU_ACT_NONE;
}

/* ------------------------------------------------------------------ */
/* input: settings                                                    */
/* ------------------------------------------------------------------ */
static void slider_set_from_mouse(MenuRow *r, float mx) {
    Rectangle tr = slider_track(r->r);
    if (tr.width < 1.0f) return;
    float t = clampf((mx - tr.x) / tr.width, 0.0f, 1.0f);
    int v = r->vmin + (int)lroundf(t * (float)(r->vmax - r->vmin));
    if (r->step > 1) {
        v = r->vmin + ((v - r->vmin + r->step / 2) / r->step) * r->step;
    }
    v = clampi(v, r->vmin, r->vmax);
    if (r->focus == 0) {
        if (v != sm_volume()) {
#if defined(__ANDROID__)
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                "android setting: MUSIC VOLUME %d -> %d", sm_volume(), v);
#endif
            sm_set_volume(v);
            mark_dirty();
        }
    } else if (r->focus == 3) {
        if (v != ui_pct()) {
#if defined(__ANDROID__)
            __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                "android setting: UI SCALE %d -> %d", ui_pct(), v);
#endif
            ui_scale_set_user((float)v / 100.0f);
            ui_set_view((float)GetScreenWidth(), (float)GetScreenHeight());
            mark_dirty();
        }
    }
}

static MenuAction update_settings(MenuLayout *L, Vector2 m, bool moved) {
#if defined(__ANDROID__)
    /* section tabs and the header CLOSE are outside the row list */
    Rectangle p = mobile_settings_panel();
    Rectangle back = mobile_settings_back(p);
    Rectangle tabs[MSEC_COUNT];
    mobile_settings_tabs(tabs);
    if (ui_tap_hit(back)) {
        ui_num_cancel(&g.num);
        g.ui_freeze = false;
        g.settings_drag = false;
        menu_back();
        return MENU_ACT_NONE;
    }
    for (int t = 0; t < MSEC_COUNT; t++) {
        if (ui_tap_hit(tabs[t])) {
            ui_num_cancel(&g.num);
            g.cap_warn_banner = false;
            g.mobile_settings_tab = t;
            g.focus = MSEC_IDS[t][0];
            g.drag_row = -1;
            g.ui_freeze = false;
            g.settings_drag = false;
            g.settings_scroll = 0.0f;
            return MENU_ACT_NONE;
        }
    }
    g_ui_capture = g_ui_capture || CheckCollisionPointRec(m, p);

    /* The rows area scrolls when UI SCALE makes the section taller than the
       page.  A vertical drag anywhere over it scrolls (and cancels a slider
       candidate); a horizontal drag still belongs to the slider. */
    {
        int tab = clampi(g.mobile_settings_tab, 0, MSEC_COUNT - 1);
        float maxs = settings_max_scroll(tab);
        Rectangle view = mobile_settings_view(tab);
        if (maxs > 0.5f) {
            bool down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
            if (ui_press_hit(view)) {
                g.settings_drag = true;
                g.settings_drag_y = m.y;
                g.settings_scroll_start = g.settings_scroll;
            }
            if (g.settings_drag) {
                if (!down) {
                    g.settings_drag = false;
                } else if (ui_gesture_axis() == UI_AXIS_VERTICAL) {
                    g.settings_scroll = clampf(g.settings_scroll_start -
                                               (m.y - g.settings_drag_y),
                                               0.0f, maxs);
                    g.drag_row = -1;
                    g.ui_freeze = false;
                    g_ui_capture = true;
                    return MENU_ACT_NONE;
                }
            }
        }
    }
#endif
    /* ---- MAX PARTICLES text field owns the keyboard while active ---- */
    if (ui_num_active(&g.num)) {
        g_ui_capture = true;
        if (IsKeyPressed(KEY_ESCAPE)) { ui_num_cancel(&g.num); return MENU_ACT_NONE; }
        if (key_enter()) { cap_commit_edit(); return MENU_ACT_NONE; }
        if (IsKeyPressed(KEY_BACKSPACE)) ui_num_backspace(&g.num);
        if (IsKeyPressed(KEY_DELETE)) ui_num_delete(&g.num);
        if (IsKeyPressed(KEY_LEFT)) ui_num_move(&g.num, -1);
        if (IsKeyPressed(KEY_RIGHT)) ui_num_move(&g.num, +1);
        if (IsKeyPressed(KEY_HOME)) ui_num_home(&g.num);
        if (IsKeyPressed(KEY_END)) ui_num_end(&g.num);
        int ch;
        while ((ch = GetCharPressed()) > 0) {
            if (ch >= '0' && ch <= '9') ui_num_insert(&g.num, (char)ch);
        }
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            MenuRow *cr = row_for_focus(L, 7);
            if (cr && CheckCollisionPointRec(m, cap_field_rect(cr))) {
                g_cap_field_x = cap_field_rect(cr).x;
                cap_set_caret_from_mouse(m.x);
            } else
                cap_commit_edit();      /* click outside commits */
        }
        return MENU_ACT_NONE;
    }

    if (IsKeyPressed(KEY_ESCAPE)) { menu_back(); return MENU_ACT_NONE; }

    /* typed digits outside edit mode must not leak into the field later */
    while (GetCharPressed() > 0) { }

    MenuAction act = MENU_ACT_NONE;
    float wheel = GetMouseWheelMove();
    bool over_slider = false;

    for (int i = 0; i < L->n; i++) {
        MenuRow *r = &L->row[i];
        if (r->kind == RK_HEADER) continue;
        bool over = hover_row(r, m, moved);
        if (!over) continue;

        if (r->focus == 7) {
            /* field click: chevrons step, middle starts the text cursor */
            g.focus = 7;
            if (wheel != 0.0f) cap_nudge(wheel > 0.0f ? 1 : -1);
            if (ui_tap_hit(r->r)) {
                float s = settings_s();
                Rectangle f = cap_field_rect(r);
                if (CheckCollisionPointRec(m, f) && m.x < f.x + 22.0f * s)
                    cap_nudge(-1);
                else if (CheckCollisionPointRec(m, f) && m.x > f.x + f.width - 22.0f * s)
                    cap_nudge(+1);
                else
                    cap_begin_edit();
            }
            continue;
        }

        if (r->kind == RK_SLIDER) {
            over_slider = true;
            if (wheel != 0.0f) {
                MenuAction a = adjust_setting(r->focus, wheel > 0.0f ? 1 : -1);
                if (a != MENU_ACT_NONE) act = a;
            }
#if defined(__ANDROID__)
            /* candidate only: the value moves after a horizontal axis lock
               (or on a clean tap, handled after the loop) */
            if (ui_press_hit(r->r) && g.drag_row < 0) {
                g.focus = r->focus;
                g.drag_row = r->focus;
                if (r->focus == 3) {
                    /* freeze the page scale for this gesture: UI SCALE
                       resizes the row that is measuring the drag */
                    g.ui_freeze_s = settings_s();
                    g.ui_freeze = true;
                }
            }
#else
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
                g.drag_row = r->focus;
                slider_set_from_mouse(r, m.x);
            }
#endif
        } else if (ui_tap_hit(r->r)) {
            g.focus = r->focus;
            MenuAction a = activate_setting(r->focus);
            if (a != MENU_ACT_NONE) act = a;
            if (g.screen != MENU_SETTINGS) return act;
        }
    }

    if (g.drag_row >= 0) {
        MenuRow *r = row_for_focus(L, g.drag_row);
#if defined(__ANDROID__)
        bool down_now = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
        int ga = ui_gesture_axis();
        if (r && down_now && ga == UI_AXIS_HORIZONTAL)
            slider_set_from_mouse(r, m.x);
        if (!down_now) {
            /* a clean tap on the row also sets the value once; a drag or a
               vertical scroll has already cancelled it */
            if (r && ui_tap_hit(r->r)) slider_set_from_mouse(r, m.x);
            g.drag_row = -1;
            g.ui_freeze = false;
        } else if (ga == UI_AXIS_VERTICAL) {
            g.drag_row = -1;
            g.ui_freeze = false;
        }
#else
        if (r && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) slider_set_from_mouse(r, m.x);
        else g.drag_row = -1;
#endif
    }

    if (!over_slider && wheel != 0.0f) {
        g.focus = settings_focus_step(L, g.focus, wheel > 0.0f ? -1 : 1);
    }

    if (IsKeyPressed(KEY_DOWN)) g.focus = settings_focus_step(L, g.focus, 1);
    if (IsKeyPressed(KEY_UP))   g.focus = settings_focus_step(L, g.focus, -1);
    if (IsKeyPressed(KEY_LEFT)) {
        if (g.focus == 7) cap_nudge(-1);
        else {
            MenuAction a = adjust_setting(g.focus, -1);
            if (a) act = a;
        }
    }
    if (IsKeyPressed(KEY_RIGHT)) {
        if (g.focus == 7) cap_nudge(+1);
        else {
            MenuAction a = adjust_setting(g.focus, +1);
            if (a) act = a;
        }
    }
    if (key_enter()) {
        MenuAction a = activate_setting(g.focus);
        if (a != MENU_ACT_NONE) act = a;
    }
    return act;
}

/* ------------------------------------------------------------------ */
/* input: guide                                                       */
/* ------------------------------------------------------------------ */
static void guide_scroll_by(float d) {
    g.scroll += d;
}

static MenuAction update_guide(const MenuLayout *L, Vector2 m, bool moved) {
    (void)moved;
    if (IsKeyPressed(KEY_ESCAPE)) { menu_back(); return MENU_ACT_NONE; }
    if (CheckCollisionPointRec(m, L->back_btn)) {
        g_ui_capture = true;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { menu_back(); return MENU_ACT_NONE; }
    }

    float gs = guide_s();
    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) guide_scroll_by(-wheel * 92.0f * gs);
    if (IsKeyPressed(KEY_DOWN)) guide_scroll_by(46.0f * gs);
    if (IsKeyPressed(KEY_UP)) guide_scroll_by(-46.0f * gs);
    if (IsKeyPressed(KEY_PAGE_DOWN)) guide_scroll_by(L->guide_view.height * 0.85f);
    if (IsKeyPressed(KEY_PAGE_UP)) guide_scroll_by(-L->guide_view.height * 0.85f);
    if (IsKeyPressed(KEY_HOME)) g.scroll = 0.0f;
    if (IsKeyPressed(KEY_END)) g.scroll = L->guide_max;

    /* drag the page like a sheet of paper */
    Rectangle v = L->guide_view;
    bool over_page = CheckCollisionPointRec(m, v);
    if (over_page) g_ui_capture = true;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && over_page &&
        !CheckCollisionPointRec(m, L->back_btn)) {
        g.guide_drag = true;
        g.guide_drag_y = m.y;
    }
    if (g.guide_drag) {
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            guide_scroll_by(-(m.y - g.guide_drag_y));
            g.guide_drag_y = m.y;
        } else {
            g.guide_drag = false;
        }
    }

    g.scroll = clampf(g.scroll, 0.0f, L->guide_max);
    return MENU_ACT_NONE;
}

/* ------------------------------------------------------------------ */
/* input: credits                                                     */
/* ------------------------------------------------------------------ */
static MenuAction update_credits(const MenuLayout *L, Vector2 m, bool moved) {
    if (IsKeyPressed(KEY_ESCAPE) || key_enter()) { menu_back(); return MENU_ACT_NONE; }
    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        bool over = hover_row(r, m, moved);
        if (over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
            menu_back();
            return MENU_ACT_NONE;
        }
    }
    return MENU_ACT_NONE;
}

/* =====================================================================
   Android menu presentation
   ---------------------------------------------------------------------
   The desktop menus are a 1600x900 composition.  The phone version keeps
   the same state machine and actions but lays every primary target out at
   >= 48 dp (mostly 52-60 dp), uses full-width cards and replaces key
   legends with tappable chrome.  All of this block is compiled only for
   __ANDROID__, so the desktop/web render path is untouched.
   ===================================================================== */
#if defined(__ANDROID__)

static Color mrow_fill(bool selected, Color accent, float fade, bool strong) {
    if (selected) return ca(accent, (strong ? 0.20f : 0.16f) * fade);
    return ca((Color){ pal()->panel.r + 7, pal()->panel.g + 7,
                       pal()->panel.b + 11, 255 }, 0.92f * fade);
}

static void mrow_card(Rectangle r, bool selected, Color accent, float fade, float radius) {
    DrawRectangleRounded(r, radius, 6, mrow_fill(selected, accent, fade, true));
    if (selected) DrawRectangleRoundedLines(r, radius, 6, ca(accent, 0.95f * fade));
}

static void mrow_chevron(Rectangle r, Color c) {
    float s = msc();
    float x = r.x + r.width - 26.0f * s;
    float y = r.y + r.height * 0.5f;
    DrawLineEx((Vector2){ x, y - 7.0f * s }, (Vector2){ x + 8.0f * s, y }, 2.0f * s, c);
    DrawLineEx((Vector2){ x + 8.0f * s, y }, (Vector2){ x, y + 7.0f * s }, 2.0f * s, c);
}

/* ---------------------------------------------------------------- title */
static void draw_title_android(const MenuLayout *L, float fade) {
    float s = title_s(), vw = menu_vw(), vh = menu_vh();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, 0.95f * fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);

    draw_scrim(154.0f, fade, true);
    corner_marks(14.0f * s, 24.0f * s, ca(pal()->line, 0.8f * fade));

    float x = 44.0f * s;
    float top = vh * 0.17f;
    float mark_r = 27.0f * s;
    orbit_mark(x + mark_r, top + 28.0f * s, mark_r, g.t, fade);
    tracked_text("MATTER", x + 68.0f * s, top, 54.0f * s, 2.0f * s, text);
    ui_text("PARTICLE PHYSICS LABORATORY", x, top - 22.0f * s, 14.0f * s,
            ca(pal()->accent2, 0.92f * fade));
    float ty = top + 74.0f * s;
    ui_text("Pour matter. Tune the forces.", x, ty, 19.0f * s, text);
    ui_text("Watch a world find its phase.", x, ty + 27.0f * s, 19.0f * s, accent);

    /* selected-row description pinned to the lower-left, clear of the
       version line and never underneath the card column */
    if (L->n > 0 && g.focus >= 0 && g.focus < L->n) {
        const MenuRow *sel = &L->row[clampi(g.focus, 0, L->n - 1)];
        float dy = vh - 156.0f * s;
        ui_hline(x, x + 340.0f * s, dy - 10.0f * s,
                 ca(pal()->line, 0.9f * fade));
        ui_text(sel->label, x, dy, 22.0f * s, accent);
        ui_text(TITLE_DESC[wrapi(sel->focus, L->nfocus)], x,
                dy + 30.0f * s, 16.0f * s, dim);
    }

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        bool sel = (r->focus == g.focus);
        mrow_card(r->r, sel, accent, fade, 0.20f);
        ui_text(F("%02d", i + 1), r->r.x + 18.0f * s,
                r->r.y + (r->r.height - 13.0f * s) * 0.5f, 14.0f * s,
                sel ? accent2 : dim);
        ui_text(r->label, r->r.x + 58.0f * s,
                r->r.y + (r->r.height - 21.0f * s) * 0.5f - 1.0f * s,
                21.0f * s, sel ? text : dim);
        if (sel) mrow_chevron(r->r, accent2);
    }

    /* the card column owns the right half; put the fitted notice in the
       left column, above the footer, so it cannot cover QUIT */
    mobile_fit_note(x, vh - 42.0f * s, s, msc(), msc_at_one(), false, fade);

    float fy = vh - 22.0f * s;
    ui_hline(x, vw - x, fy - 12.0f * s, ca(pal()->line, 0.75f * fade));
    ui_text(F("MATTER %s    music: %s", APP_VER, sm_track_name()), x, fy,
            13.5f * s, dim);
    ui_text_r("TAP A CARD TO BEGIN", vw - x, fy, 13.5f * s,
              ca(pal()->accent2, 0.9f * fade));
}

/* ---------------------------------------------------------------- pause */
static void draw_pause_android(const MenuLayout *L, float fade) {
    float s = pause_s();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, 0.95f * fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;

    draw_scrim(178.0f, fade, false);
    screen_panel(p, fade, accent);

    float px = p.x + 22.0f * s;
    ui_text("SESSION", px, p.y + 16.0f * s, 14.0f * s, ca(accent2, 0.9f * fade));
    ui_text_display("PAUSED", px, p.y + 32.0f * s, 36.0f * s, text);
    ui_text("the world is holding still", px + 2.0f * s,
            p.y + 76.0f * s, 16.0f * s, dim);
    mobile_fit_note(p.x + p.width - 22.0f * s, p.y + 16.0f * s, s, msc(),
                    msc_at_one(), true, fade);

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        bool sel = (r->focus == g.focus);
        mrow_card(r->r, sel, accent, fade, 0.20f);
        ui_text(F("%02d", i + 1), r->r.x + 14.0f * s,
                r->r.y + (r->r.height - 13.5f * s) * 0.5f, 12.0f * s,
                sel ? accent2 : dim);
        ui_text(r->label, r->r.x + 44.0f * s,
                r->r.y + (r->r.height - 20.0f * s) * 0.5f,
                20.0f * s, sel ? text : dim);
        if (sel) mrow_chevron(r->r, accent2);
    }

    Matter *M = matter_state();
    static const char *PH[4] = { "GAS", "LIQUID", "GEL", "SOLID" };
    float sy = p.y + p.height - 24.0f * s;
    ui_hline(px, p.x + p.width - 22.0f * s, sy - 8.0f * s,
             ca(pal()->line, 0.9f * fade));
    ui_text(F("%d particles    %d bonds    %s", matter_count(), matter_bond_count(),
              PH[clampi(M->phase, 0, 3)]), px, sy, 14.0f * s,
            ca(accent2, 0.9f * fade));
    ui_text_r("TAP RESUME TO CONTINUE", p.x + p.width - 22.0f * s, sy,
              13.5f * s, dim);
}

/* ------------------------------------------------------------- settings */
static void draw_settings_android(const MenuLayout *L, float fade) {
    float s = settings_s();
    SettingsMetrics mt = settings_metrics();
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, 0.95f * fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);
    Rectangle p = L->panel;
    Rectangle back = mobile_settings_back(p);
    Rectangle tabs[MSEC_COUNT];
    mobile_settings_tabs(tabs);

    draw_scrim(180.0f, fade, false);
    screen_panel(p, fade, accent);

    float pad = mt.pad;
    ui_text_display("SETTINGS", p.x + pad, mt.title_y, mt.title_px, text);
    ui_text("five sections  /  tap a row to change it  /  CLOSE returns",
            p.x + pad + 2.0f * s, mt.sub_y, mt.sub_px, dim);
    ui_button_draw(back, "CLOSE", false, accent2, 15.0f * s);

    int tab = clampi(g.mobile_settings_tab, 0, MSEC_COUNT - 1);
    for (int i = 0; i < MSEC_COUNT; i++) {
        bool on = (i == tab);
        DrawRectangleRounded(tabs[i], 0.18f, 5,
                             on ? ca(accent, 0.18f * fade) : ca(pal()->line, 0.32f * fade));
        DrawRectangleRoundedLines(tabs[i], 0.18f, 5,
                                  on ? ca(accent2, 0.95f * fade) : ca(pal()->line, 0.8f * fade));
        /* keep the longest label inside its tab at 145 %: shrink the tab
           type only as much as that one label needs, never below 9 design px */
        float tpx = 16.0f * s;
        float unit = ui_w(MSEC_NAMES[i], 1.0f);
        if (unit > 0.01f) tpx = fminf(tpx, (tabs[i].width - 16.0f * s) / unit);
        tpx = fmaxf(13.0f * s, tpx);
        float tw = ui_w(MSEC_NAMES[i], tpx);
        ui_text(MSEC_NAMES[i], tabs[i].x + (tabs[i].width - tw) * 0.5f,
                tabs[i].y + (tabs[i].height - tpx) * 0.5f,
                tpx, on ? text : dim);
    }

    Rectangle view = mobile_settings_view(tab);
    float maxs = settings_max_scroll(tab);

    /* DISPLAY and SYSTEM each lost a desktop-only row on Android.  A static
       info card in the other column keeps the two-column rhythm and says
       where the removed control went (it is deliberately not a hit target). */
    if (tab == 2 || tab == 4) {
        float gap = 12.0f * s;
        float colw = (p.width - 2.0f * pad - gap) * 0.5f;
        Rectangle cr = { p.x + pad + colw + gap, mt.rows_y - g.settings_scroll,
                         colw, 58.0f * s };
        if (cr.y >= view.y - 0.5f && cr.y + cr.height <= view.y + view.height + 0.5f) {
            const char *l1 = tab == 2 ? "ALWAYS FULLSCREEN" : "NO PANEL LAYOUT";
            const char *l2 = tab == 2 ? "system nav bar stays visible"
                                      : "sheets have fixed places on a phone";
            mrow_card(cr, false, accent, fade, 0.16f);
            ui_text(l1, cr.x + 16.0f * s, cr.y + 12.0f * s, 14.0f * s, dim);
            ui_text(l2, cr.x + 16.0f * s, cr.y + 34.0f * s, 13.0f * s, dim);
        }
    }

    for (int i = 0; i < L->n; i++) {
        const MenuRow *r = &L->row[i];
        Rectangle rr = r->r;
        /* no scissor in this render path: draw only whole rows inside the
           rows view, so a scrolled row never paints through the header */
        if (rr.y < view.y - 0.5f || rr.y + rr.height > view.y + view.height + 0.5f)
            continue;
        bool sel = (r->focus == g.focus);
        mrow_card(rr, sel, accent, fade, 0.16f);
        if (r->focus == 7) {
            draw_cap_row(r, sel, fade);
            continue;
        }
        ui_text(r->label, rr.x + 16.0f * s, rr.y + 12.0f * s,
                17.0f * s, sel ? text : dim);
        if (r->kind == RK_SLIDER) {
            ui_text_r(r->value, rr.x + rr.width - 16.0f * s, rr.y + 7.0f * s,
                      18.0f * s, sel ? accent2 : dim);
            Rectangle tr = { rr.x + 16.0f * s, rr.y + rr.height - 20.0f * s,
                             rr.width - 32.0f * s, 8.0f * s };
            DrawRectangleRounded(tr, 0.5f, 4, ca(pal()->line, 0.95f * fade));
            float t = 0.0f;
            if (r->vmax > r->vmin)
                t = clampf((float)(r->vi - r->vmin) / (float)(r->vmax - r->vmin), 0.0f, 1.0f);
            if (t > 0.0f) {
                Rectangle f = tr; f.width = tr.width * t;
                DrawRectangleRounded(f, 0.5f, 4, ca(accent, 0.92f * fade));
            }
            DrawCircleV((Vector2){ tr.x + tr.width * t, tr.y + tr.height * 0.5f },
                        8.5f * s, sel ? text : ca(pal()->text, 0.9f * fade));
        } else if (r->kind == RK_TOGGLE) {
            Color vc = (r->vi != 0) ? accent2 : dim;
            ui_text_r(r->value, rr.x + rr.width - 16.0f * s, rr.y + 7.0f * s,
                      18.0f * s, vc);
            float dot = 8.0f * s;
            DrawCircleV((Vector2){ rr.x + rr.width - 22.0f * s -
                                      ui_w(r->value, 18.0f * s),
                                   rr.y + 32.0f * s }, dot, vc);
        } else if (r->kind == RK_CYCLE) {
            ui_text_r(r->value, rr.x + rr.width - 16.0f * s, rr.y + 7.0f * s,
                      18.0f * s, sel ? accent2 : dim);
        } else {
            ui_text_r(r->value, rr.x + rr.width - 16.0f * s, rr.y + 10.0f * s,
                      16.0f * s, sel ? accent : dim);
        }
    }

    /* scroll indicator, only for the sections that need it at this scale */
    if (maxs > 0.5f) {
        float barx = p.x + p.width - 15.0f * s;
        float bw = 5.0f * s;
        DrawRectangleRounded((Rectangle){ barx, view.y, bw, view.height }, 0.5f, 4,
                             ca(pal()->line, 0.8f * fade));
        float frac = clampf(view.height / settings_content_h(tab), 0.10f, 1.0f);
        float th = view.height * frac;
        float ty = view.y + (view.height - th) *
                   (maxs > 0.0f ? clampf(g.settings_scroll / maxs, 0.0f, 1.0f) : 0.0f);
        DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 3,
                             ca(accent2, 0.9f * fade));
    }

    /* footer: what was removed, how to scroll, and what UI SCALE does */
    const char *left = (maxs > 0.5f) ? "DRAG TO SCROLL" : NULL;
    if (left)
        ui_text(left, p.x + pad, mt.footer_y, 13.0f * s, dim);
    if (ui_pct() > 100) {
        ui_text_r(F("UI %d%% - fitted menus are labelled", ui_pct()),
                  p.x + p.width - pad, mt.footer_y, 13.0f * s,
                  ca(pal()->accent2, 0.9f * fade));
    } else if (maxs > 0.5f) {
        ui_text_r("DRAG TO SCROLL", p.x + p.width - pad, mt.footer_y,
                  13.0f * s, dim);
    }
}

/* ---------------------------------------------------------------- music */
typedef struct {
    Rectangle panel, back, list_view, now;
    Rectangle prev, next, mute, volume;
    Rectangle chip[MUSIC_CHIPS];
    float row_h;
    int nrow;
} MobileMusicLayout;
static MobileMusicLayout g_mml;
static float g_music_scroll = 0.0f;
static bool  g_music_drag = false;
static bool  g_music_moved = false;
static Vector2 g_music_start = { 0, 0 };
static float g_music_scroll_start = 0.0f;
static int   g_music_pending_row = -1;
static bool  g_music_vol_drag = false;

static float music_mobile_s(void) {
    /* the jukebox panel is fixed-height (a header, transport, volume and a
       chip row around the scrollable list), so it takes the largest scale
       that fits; the note in the header says so when UI SCALE is clamped */
    float s = msc() * 0.93f;
    float fit = (menu_vh() - 28.0f) / 342.0f;
    if (fit < s) s = fit;
    if (s < 1.70f) s = 1.70f;
    return s;
}

static void music_mobile_build(void) {
    float s = music_mobile_s(), vw = menu_vw(), vh = menu_vh();
    MobileMusicLayout *L = &g_mml;
    memset(L, 0, sizeof(*L));
    float m = 14.0f * s;
    L->panel = (Rectangle){ m, m, vw - 2.0f * m, vh - 2.0f * m };
    Rectangle p = L->panel;
    float pad = 18.0f * s, headerh = 62.0f * s;
    L->back = (Rectangle){ p.x + p.width - pad - ui_w("CLOSE", 15.0f * s) - 44.0f * s,
                           p.y + (headerh - 56.0f * s) * 0.5f,
                           ui_w("CLOSE", 15.0f * s) + 44.0f * s, 56.0f * s };
    float cy = p.y + headerh;
    float leftw = (p.width - 3.0f * pad) * 0.55f;
    L->list_view = (Rectangle){ p.x + pad, cy + 26.0f * s,
                                leftw, p.y + p.height - pad - (cy + 26.0f * s) };
    float rx = p.x + pad + leftw + pad;
    float rw = p.x + p.width - pad - rx;
    L->now = (Rectangle){ rx, cy, rw, 72.0f * s };
    float yy = L->now.y + L->now.height + 6.0f * s;
    float bw = (rw - 2.0f * 10.0f * s) / 3.0f;
    L->prev = (Rectangle){ rx, yy, bw, 58.0f * s };
    L->next = (Rectangle){ rx + bw + 10.0f * s, yy, bw, 58.0f * s };
    L->mute = (Rectangle){ rx + (bw + 10.0f * s) * 2.0f, yy, bw, 58.0f * s };
    yy += 58.0f * s + 6.0f * s;
    L->volume = (Rectangle){ rx, yy, rw, 58.0f * s };
    yy += 58.0f * s + 6.0f * s + 18.0f * s;
    float gap = 8.0f * s;
    float cw = (rw - 3.0f * gap) / 4.0f;
    for (int c = 0; c < MUSIC_CHIPS; c++)
        L->chip[c] = (Rectangle){ rx + (float)c * (cw + gap), yy, cw, 56.0f * s };
    L->nrow = music_visible_tracks();
    L->row_h = 58.0f * s;
}

static float music_mobile_max_scroll(void) {
    float total = (float)g_mml.nrow * g_mml.row_h;
    float max = total - g_mml.list_view.height;
    return max > 0.0f ? max : 0.0f;
}

static int music_mobile_row_at(Vector2 m) {
    if (!CheckCollisionPointRec(m, g_mml.list_view)) return -1;
    float rel = m.y - g_mml.list_view.y + g_music_scroll;
    int i = (int)(rel / g_mml.row_h);
    return (i >= 0 && i < g_mml.nrow) ? i : -1;
}

static void music_mobile_draw(float fade) {
    float s = music_mobile_s();
    music_mobile_build();
    MobileMusicLayout *L = &g_mml;
    Rectangle p = L->panel;
    int n = L->nrow, cur = sm_track_index();
    int sel = clampi(g.music_sel, 0, n > 0 ? n - 1 : 0);
    Color text = ca(pal()->text, fade);
    Color dim = ca(pal()->dim, 0.95f * fade);
    Color accent = ca(pal()->accent, fade);
    Color accent2 = ca(pal()->accent2, fade);

    draw_scrim(178.0f, fade, false);
    screen_panel(p, fade, accent);
    mobile_fit_note(p.x + p.width, p.y - 9.0f * s, s, msc() * 0.93f,
                    msc_at_one() * 0.93f, true, fade);
    float pad = 18.0f * s;
    ui_text_display("MUSIC", p.x + pad, p.y + 8.0f * s, 34.0f * s, text);
    ui_text(F("the complete soundtrack  -  %d generated pieces  -  tap a track to play, drag to scroll", n),
            p.x + pad + 2.0f * s, p.y + 47.0f * s, 15.0f * s, dim);
    ui_button_draw(L->back, "CLOSE", false, accent2, 15.0f * s);
    ui_hline(p.x + pad, p.x + p.width - pad, p.y + 60.0f * s,
             ca(pal()->line, 0.95f * fade));

    ui_text("TRACKS", L->list_view.x, L->list_view.y - 22.0f * s,
            14.0f * s, accent2);
    DrawRectangleRounded((Rectangle){ L->list_view.x - 6.0f * s,
                                      L->list_view.y - 4.0f * s,
                                      L->list_view.width + 12.0f * s,
                                      L->list_view.height + 8.0f * s },
                         0.03f, 5, ca((Color){ pal()->panel.r + 5,
                                               pal()->panel.g + 5,
                                               pal()->panel.b + 8, 255 },
                                      0.75f * fade));
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            Rectangle r = { L->list_view.x, L->list_view.y + (float)i * L->row_h - g_music_scroll,
                            L->list_view.width, L->row_h - 4.0f * s };
            /* no scissor in this render path: only fully visible rows are
               drawn, so a drag can never bleed into the header/footer */
            if (r.y < L->list_view.y - 0.5f ||
                r.y + r.height > L->list_view.y + L->list_view.height + 0.5f) continue;
            bool is_cur = (i == cur), is_sel = (i == sel);
            DrawRectangleRounded(r, 0.22f, 5,
                                 is_cur ? ca(accent, 0.15f * fade)
                                        : ca(pal()->line, 0.20f * fade));
            if (is_sel) DrawRectangleRoundedLines(r, 0.22f, 5, accent);
            if (is_cur) DrawRectangle((int)r.x, (int)(r.y + 6.0f * s),
                                      (int)fmaxf(2.0f, 3.0f * s),
                                      (int)(r.height - 12.0f * s), accent2);
            float ty = r.y + 7.0f * s;
            ui_text(F("%02d", i + 1), r.x + 14.0f * s, ty + 3.0f * s,
                    13.5f * s, is_cur ? text : dim);
            ui_text(sm_track_name_at(i), r.x + 48.0f * s, ty, 17.0f * s,
                    is_cur ? text : (is_sel ? text : ca(pal()->text, 0.92f * fade)));
            char lb[16];
            music_time_text(lb, sizeof(lb), sm_track_length_at(i));
            ui_text(F("%s   %d BPM", sm_track_mood_at(i), sm_track_bpm_at(i)),
                    r.x + 48.0f * s, ty + 21.0f * s, 13.5f * s,
                    ca(pal()->accent2, 0.88f * fade));
            ui_text_r(lb, r.x + r.width - 12.0f * s, ty + 3.0f * s,
                      13.5f * s, dim);
        }
        float maxscroll = music_mobile_max_scroll();
        if (maxscroll > 0.5f) {
            float barx = L->list_view.x + L->list_view.width + 5.0f * s;
            float bw = 5.0f * s;
            DrawRectangle((int)barx, (int)L->list_view.y, (int)bw,
                          (int)L->list_view.height, ca(pal()->line, 0.8f * fade));
            float frac = clampf(L->list_view.height /
                                ((float)n * L->row_h), 0.10f, 1.0f);
            float th = L->list_view.height * frac;
            float ty = L->list_view.y +
                       (L->list_view.height - th) * (g_music_scroll / maxscroll);
            DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 3,
                                 ca(accent2, 0.9f * fade));
        }
    } else {
        ui_text("no tracks rendered", L->list_view.x, L->list_view.y,
                15.0f * s, dim);
    }

    /* now playing */
    Rectangle nr = L->now;
    DrawRectangleRounded(nr, 0.12f, 5,
                         ca((Color){ pal()->panel.r + 7, pal()->panel.g + 7,
                                     pal()->panel.b + 11, 255 }, 0.95f * fade));
    DrawRectangleRoundedLines(nr, 0.12f, 5, ca(accent, 0.5f * fade));
    bool muted = sm_muted(), has = n > 0 && cur >= 0;
    ui_text("NOW PLAYING", nr.x + 16.0f * s, nr.y + 6.0f * s,
            13.5f * s, ca(pal()->dim, 0.9f * fade));
    ui_text(has ? sm_track_name_at(cur) : "audio device unavailable",
            nr.x + 16.0f * s, nr.y + 20.0f * s, 21.0f * s, text);
    if (has) {
        ui_text(F("%s  -  %d BPM  -  %s", sm_track_mood_at(cur),
                  sm_track_bpm_at(cur), muted ? "MUTED" : "LOOPING"),
                nr.x + 16.0f * s, nr.y + 48.0f * s, 13.5f * s,
                muted ? ca((Color){ 255, 206, 110, 255 }, fade) : accent2);
    } else {
        ui_text("the menu still lists the generated score",
                nr.x + 16.0f * s, nr.y + 48.0f * s, 13.5f * s, dim);
    }
    ui_text_r(F("track %d / %d", has ? cur + 1 : 0, n),
              nr.x + nr.width - 16.0f * s, nr.y + 6.0f * s, 13.5f * s, dim);

    bool fp = (g.focus == n + 2), fn = (g.focus == n + 3), fm = (g.focus == n + 1);
    ui_button_draw(L->prev, "PREV", fp || CheckCollisionPointRec(ui_mouse(), L->prev),
                   accent, 15.0f * s);
    ui_button_draw(L->next, "NEXT", fn || CheckCollisionPointRec(ui_mouse(), L->next),
                   accent, 15.0f * s);
    ui_button_draw(L->mute, muted ? "UNMUTE" : "MUTE",
                   fm || muted || CheckCollisionPointRec(ui_mouse(), L->mute),
                   muted ? ca((Color){ 255, 206, 110, 255 }, fade) : accent,
                   15.0f * s);

    Rectangle vr = L->volume;
    ui_text(F("VOLUME  %d%%", music_pct()), vr.x, vr.y + 4.0f * s,
            15.0f * s, g.focus == n ? accent2 : dim);
    float ty = vr.y + 34.0f * s, th = 8.0f * s;
    DrawRectangleRounded((Rectangle){ vr.x, ty, vr.width, th }, 0.5f, 4,
                         ca(pal()->line, 0.95f * fade));
    float t = (float)sm_volume() / 12.0f;
    if (t > 0.0f)
        DrawRectangleRounded((Rectangle){ vr.x, ty, vr.width * t, th }, 0.5f, 4, accent);
    DrawCircleV((Vector2){ vr.x + vr.width * t, ty + th * 0.5f },
                8.0f * s, pal()->text);

    ui_text("AUTO-CYCLE", L->chip[0].x, L->chip[0].y - 19.0f * s,
            14.0f * s, g.focus == n + 4 ? accent2 : dim);
    int ai = autocycle_index();
    for (int c = 0; c < MUSIC_CHIPS; c++) {
        bool on = (c == ai);
        ui_button_draw(L->chip[c], AUTOCYCLE_LABELS[c], on,
                       on ? accent2 : accent, 15.5f * s);
    }
}

static MenuAction music_mobile_update(Vector2 m, bool moved) {
    (void)moved;
    music_mobile_build();
    MobileMusicLayout *L = &g_mml;
    int n = L->nrow;
    bool press = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    bool down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    bool release = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
    float wheel = GetMouseWheelMove();
    g_ui_capture = true;

    /* transport / back / chips: tap only, so a drag that starts on one
       scrolls the jukebox instead of skipping a track */
    if (ui_tap_hit(L->back)) { menu_back(); return MENU_ACT_NONE; }
    if (ui_tap_hit(L->prev)) { music_transport(-1); return MENU_ACT_NONE; }
    if (ui_tap_hit(L->next)) { music_transport(+1); return MENU_ACT_NONE; }
    if (ui_tap_hit(L->mute)) {
        sm_toggle_mute(); mark_dirty(); return MENU_ACT_NONE;
    }
    for (int c = 0; c < MUSIC_CHIPS; c++) {
        if (ui_tap_hit(L->chip[c])) {
            music_set_cycle(c);
            g.focus = n + 4;
            return MENU_ACT_NONE;
        }
    }
    /* volume: candidate on press, horizontal axis lock, tap jumps once */
    if (press && CheckCollisionPointRec(m, L->volume)) {
        g.music_drag = n;
        g_music_vol_drag = true;
        g.focus = n;
        return MENU_ACT_NONE;
    }
    if (g_music_vol_drag) {
        if (down) {
            int ga = ui_gesture_axis();
            if (ga == UI_AXIS_HORIZONTAL) music_volume_from_mouse(m.x);
            else if (ga == UI_AXIS_VERTICAL) g_music_vol_drag = false;
        } else {
            if (ui_tap_hit(L->volume)) music_volume_from_mouse(m.x);
            g_music_vol_drag = false;
        }
    }
    if (press) {
        int row = music_mobile_row_at(m);
        if (row >= 0) {
            g_music_drag = true;
            g_music_moved = false;
            g_music_start = m;
            g_music_scroll_start = g_music_scroll;
            g_music_pending_row = row;
            g.focus = row;
            g.music_sel = row;
        }
    }
    if (g_music_drag) {
        float dy = m.y - g_music_start.y;
        int ga = ui_gesture_axis();
        if (ui_gesture_dragged() && ga == UI_AXIS_VERTICAL) g_music_moved = true;
        if (g_music_moved) {
            float maxscroll = music_mobile_max_scroll();
            g_music_scroll = clampf(g_music_scroll_start - dy, 0.0f, maxscroll);
        }
        if (release) {
            if (ui_tap_released() && g_music_pending_row >= 0 &&
                g_music_pending_row < n) {
                g.music_sel = g_music_pending_row;
#if defined(__ANDROID__)
                __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                    "android music: tap track %d", g_music_pending_row);
#endif
                sm_play_track(g_music_pending_row);
            }
            if (g_music_moved && L->row_h > 1.0f) {
                float maxscroll = music_mobile_max_scroll();
                g_music_scroll = clampf(lroundf(g_music_scroll / L->row_h) * L->row_h,
                                        0.0f, maxscroll);
#if defined(__ANDROID__)
                __android_log_print(ANDROID_LOG_INFO, "MATTER",
                                    "android music: scroll -> %.0f (max %.0f)",
                                    (double)g_music_scroll, (double)maxscroll);
#endif
            }
            g_music_drag = false;
            g_music_pending_row = -1;
        } else if (!down) {
            g_music_drag = false;
        }
    }
    if (wheel != 0.0f) {
        if (CheckCollisionPointRec(m, L->volume)) {
            music_step_volume(wheel > 0.0f ? 1 : -1);
        } else if (CheckCollisionPointRec(m, L->list_view)) {
            float maxscroll = music_mobile_max_scroll();
            g_music_scroll = clampf(g_music_scroll - wheel * L->row_h, 0.0f, maxscroll);
        }
    }
    float maxscroll = music_mobile_max_scroll();
    g_music_scroll = clampf(g_music_scroll, 0.0f, maxscroll);
    return MENU_ACT_NONE;
}

/* ------------------------------------------------------- guide / credits */
static float mg_heading(const char *title, float x, float y, float w, float s, bool draw) {
    if (draw && clip_ok(y, 26.0f * s)) {
        ui_text(title, x, y, 20.0f * s, pal()->accent2);
        ui_hline(x, x + w, y + 27.0f * s,
                 (Color){ pal()->line.r, pal()->line.g, pal()->line.b, 160 });
    }
    return 40.0f * s;
}

static float mg_para(const char *text, float x, float y, float w, float s, bool draw) {
    float h = wrap_text(text, x, y, w, 16.0f * s, pal()->text, draw);
    return h + 12.0f * s;
}

static float mobile_guide_body(float x, float y, float w, float s, bool draw) {
    float y0 = y;
    y += mg_heading("SCULPT", x, y, w, s, draw);
    y += mg_para("Drag one finger across the world to pour matter. The brush ring shows "
                 "the current reach while your finger is down.", x, y, w, s, draw);
    y += mg_heading("TOOL", x, y, w, s, draw);
    y += mg_para("TOOL cycles POUR, WALL and ERASE; it is lit in the active mode's "
                 "colour. POUR adds matter, WALL paints an impassable surface, ERASE "
                 "removes particles. While ERASE is lit the RATE cell becomes an ERASE "
                 "TARGET button: tap it to choose PARTICLES, WALLS or BOTH. WALLS clears "
                 "the painted walls and frees anything they enclosed, BOTH clears both, "
                 "and matter is never left inside a wall. Matter never spawns inside a "
                 "wall either - a pour whose particle lands in a wall cell is skipped "
                 "and retried.", x, y, w, s, draw);
    y += mg_heading("CAMERA", x, y, w, s, draw);
    y += mg_para("Two-finger drag pans the world and a two-finger tap blasts at the "
                 "cloud. Pinch with two fingers to zoom. FIT in the top bar brings the "
                 "whole world back on screen.", x, y, w, s, draw);
    y += mg_heading("PANELS", x, y, w, s, draw);
    y += mg_para("DATA, PHYSICS and WORLD open the three sheets from the top bar. "
                 "Swipe a sheet up or down to scroll its contents; the large CLOSE "
                 "button returns to the laboratory. The world keeps running behind "
                 "the sheet.", x, y, w, s, draw);
    y += mg_heading("PHYSICS", x, y, w, s, draw);
    y += mg_para("The switches at the top of PHYSICS toggle gravity, bonds, freeze, "
                 "wrap and bounce. Every slider below has a full-row touch target: tap "
                 "anywhere on the row to jump, or drag horizontally for fine control. "
                 "RATE lives in the bottom bar.", x, y, w, s, draw);
    float colw = (w - 20.0f * s) * 0.5f;
    float py = y;
    for (int i = 0; i < matter_param_count(); i++) {
        MatParamInfo pi;
        if (!matter_param_info(i, &pi)) continue;
        int col = i % 2, row = i / 2;
        float ex = x + (float)col * (colw + 20.0f * s);
        float ey = py + (float)row * 31.0f * s;
        if (draw && clip_ok(ey, 30.0f * s)) {
            ui_text(pi.label, ex, ey, 15.5f * s, pal()->text);
            ui_text_r(pi.value_text, ex + colw, ey, 16.0f * s, pal()->accent2);
            ui_text(pi.range_text, ex, ey + 18.0f * s, 13.0f * s,
                    (Color){ pal()->dim.r, pal()->dim.g, pal()->dim.b, 200 });
        }
    }
    y += 6.0f * 31.0f * s + 14.0f * s;
    y += mg_heading("MUSIC, SETTINGS AND LEAVING", x, y, w, s, draw);
    y += mg_para("MENU opens the pause screen. SETTINGS has five sections: AUDIO, "
                 "INTERFACE, DISPLAY, PERFORMANCE and SYSTEM; each section is one tap "
                 "away and every row is a large touch target. MUSIC is a scrollable "
                 "jukebox: tap a track to play it.", x, y, w, s, draw);
    y += mg_para("Music pauses automatically when MATTER leaves the foreground and "
                 "resumes when you return. The system back gesture closes a sheet, "
                 "backs out of a menu, or pauses the live laboratory.", x, y, w, s, draw);
    return y - y0;
}

static void mobile_page_layout(Rectangle *panel, Rectangle *back, Rectangle *view) {
    float s = msc(), vw = menu_vw(), vh = menu_vh();
    float m = 12.0f * s;
    *panel = (Rectangle){ m, m, vw - 2.0f * m, vh - 2.0f * m };
    float headerh = 70.0f * s, pad = 26.0f * s, footerh = 26.0f * s;
    *back = (Rectangle){ panel->x + panel->width - pad - ui_w("BACK", 15.0f * s) - 48.0f * s,
                         panel->y + (headerh - 56.0f * s) * 0.5f,
                         ui_w("BACK", 15.0f * s) + 48.0f * s, 56.0f * s };
    *view = (Rectangle){ panel->x + pad, panel->y + headerh,
                         panel->width - 2.0f * pad,
                         panel->height - headerh - footerh };
}

static void mobile_page_header(Rectangle panel, Rectangle back, const char *title,
                               const char *sub, float fade) {
    float s = msc();
    float pad = 26.0f * s;
    Color accent = ca(pal()->accent, fade);
    ui_text_display(title, panel.x + pad, panel.y + 10.0f * s, 34.0f * s,
                    ca(pal()->text, fade));
    ui_text(sub, panel.x + pad + 2.0f * s, panel.y + 50.0f * s,
            14.0f * s, ca(pal()->dim, 0.92f * fade));
    ui_button_draw(back, "BACK", false, accent, 15.0f * s);
    ui_hline(panel.x + pad, panel.x + panel.width - pad, panel.y + 62.0f * s,
             ca(pal()->line, 0.9f * fade));
}

static void mobile_page_scroll_update(Rectangle view, float content_h, float wheel_unit) {
    float max = fmaxf(0.0f, content_h - view.height);
    Vector2 m = ui_mouse();
    g_ui_capture = true;
    if (ui_press_hit(view)) {
        g.guide_drag = true;
        g.guide_drag_y = m.y;
    }
    if (g.guide_drag) {
        if (IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            /* natural direction: drag down moves the content down with the
               finger (scroll offset decreases); horizontal drags never
               scroll a vertical page */
            if (ui_gesture_axis() == UI_AXIS_VERTICAL) {
                g.scroll += -(m.y - g.guide_drag_y);
                g.guide_drag_y = m.y;
            }
        } else {
            g.guide_drag = false;
        }
    }
    float wheel = GetMouseWheelMove();
    if (wheel != 0.0f) g.scroll -= wheel * wheel_unit;
    g.scroll = clampf(g.scroll, 0.0f, max);
}

static void draw_guide_android(float fade) {
    float s = msc();
    Rectangle p, back, view;
    mobile_page_layout(&p, &back, &view);
    draw_scrim(184.0f, fade, true);
    screen_panel(p, fade, ca(pal()->accent, fade));
    mobile_page_header(p, back, "FIELD GUIDE", "EVERY TOUCH CONTROL IN ONE SCROLL", fade);

    float body_h = mobile_guide_body(view.x, 0.0f, view.width, s, false);
    float max = fmaxf(0.0f, body_h - view.height);
    g.scroll = clampf(g.scroll, 0.0f, max);
    g_clip_on = true;
    g_clip_y0 = view.y;
    g_clip_y1 = view.y + view.height;
    mobile_guide_body(view.x, view.y - g.scroll, view.width, s, true);
    g_clip_on = false;

    float edge = 22.0f * s;
    Color pc = ca(pal()->panel, fade), zero = pc; zero.a = 0;
    DrawRectangleGradientV((int)view.x, (int)(view.y + view.height - edge),
                           (int)view.width, (int)edge, zero, pc);
    if (g.scroll > 0.5f)
        DrawRectangleGradientV((int)view.x, (int)view.y, (int)view.width,
                               (int)edge, pc, zero);
    if (max > 0.5f) {
        float barx = p.x + p.width - 12.0f * s;
        float bw = 5.0f * s;
        DrawRectangle((int)barx, (int)view.y, (int)bw, (int)view.height,
                      ca(pal()->line, 0.8f * fade));
        float frac = clampf(view.height / body_h, 0.08f, 1.0f);
        float th = view.height * frac;
        float ty = view.y + (view.height - th) * (g.scroll / max);
        DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 3,
                             ca(pal()->accent2, 0.9f * fade));
    }
    ui_text("DRAG TO SCROLL", p.x + 26.0f * s, p.y + p.height - 20.0f * s,
            13.5f * s, ca(pal()->dim, 0.9f * fade));
    ui_text_r(F("%d%%", (int)(max > 0.0f ? 100.0f * g.scroll / max : 100.0f)),
              p.x + p.width - 26.0f * s, p.y + p.height - 20.0f * s,
              13.5f * s, ca(pal()->accent2, 0.9f * fade));
}

static MenuAction update_guide_android(void) {
    float s = msc();
    Rectangle p, back, view;
    mobile_page_layout(&p, &back, &view);
    if (ui_tap_hit(back)) {
        menu_back();
        return MENU_ACT_NONE;
    }
    float body_h = mobile_guide_body(view.x, 0.0f, view.width, s, false);
    mobile_page_scroll_update(view, body_h, 72.0f * s);
    return MENU_ACT_NONE;
}

static float mobile_credits_body(float x, float y, float w, float s, bool draw) {
    float y0 = y;
    y += mg_heading("CO-DESIGN", x, y, w, s, draw);
    /* the two dated DeepSeek V4.1 Flash builds (turn-52: the un-suffixed
       first row was removed), each with the dates it was in use          */
    for (int i = 0; i < CRED_DS_COUNT; i++) {
        if (draw && clip_ok(y, 60.0f * s)) {
            ui_text(CRED_NAMES[i], x, y, 19.0f * s, pal()->text);
            ui_text(CRED_TITLES[i], x, y + 23.0f * s, 14.0f * s, pal()->accent2);
            ui_text(CRED_DATES[i], x, y + 41.0f * s, 13.5f * s, pal()->dim);
        }
        y += 72.0f * s;
    }
    {
        bool ok = clip_ok(y, 40.0f * s);
        float nh = wrap_text(CRED_DS_NOTE, x, y, w, 14.0f * s, pal()->dim, draw && ok);
        y += nh + 16.0f * s;
    }
    if (draw && clip_ok(y, 46.0f * s)) {
        ui_text(CRED_NAMES[CRED_DS_COUNT], x, y, 19.0f * s, pal()->text);
        ui_text(CRED_TITLES[CRED_DS_COUNT], x, y + 23.0f * s, 14.0f * s, pal()->accent2);
    }
    y += 48.0f * s;
    {
        bool ok = clip_ok(y, 40.0f * s);
        float nh = wrap_text(CRED_ARC_NOTE, x, y, w, 14.0f * s, pal()->dim, draw && ok);
        y += nh + 18.0f * s;
    }
    y += mg_heading("CRAFT", x, y, w, s, draw);
    float rw = (w - 24.0f * s) * 0.5f;
    for (int i = 0; i < 6; i++) {
        int col = i % 2, row = i / 2;
        float cx = x + (float)col * (rw + 24.0f * s);
        float cy = y + (float)row * 74.0f * s;
        if (draw && clip_ok(cy, 68.0f * s)) {
            ui_text(CRED_ROLE[i], cx, cy, 14.0f * s, pal()->accent2);
            wrap_text(CRED_TEXT[i], cx, cy + 18.0f * s, rw, 14.5f * s,
                      pal()->text, true);
        }
    }
    y += 3.0f * 74.0f * s + 16.0f * s;
    if (draw && clip_ok(y, 20.0f * s))
        ui_text(F("MATTER %s   -   no external assets   -   one window",
                  APP_VER), x, y, 13.5f * s, pal()->dim);
    return (y - y0) + 22.0f * s;
}

static void draw_credits_android(float fade) {
    float s = msc();
    Rectangle p, back, view;
    mobile_page_layout(&p, &back, &view);
    draw_scrim(184.0f, fade, false);
    screen_panel(p, fade, ca(pal()->accent, fade));
    mobile_page_header(p, back, "CREDITS", "HOW THIS LABORATORY WAS MADE", fade);
    float body_h = mobile_credits_body(view.x, 0.0f, view.width, s, false);
    float max = fmaxf(0.0f, body_h - view.height);
    g.scroll = clampf(g.scroll, 0.0f, max);
    g_clip_on = true;
    g_clip_y0 = view.y;
    g_clip_y1 = view.y + view.height;
    mobile_credits_body(view.x, view.y - g.scroll, view.width, s, true);
    g_clip_on = false;
    if (max > 0.5f) {
        float barx = p.x + p.width - 12.0f * s;
        float bw = 5.0f * s;
        DrawRectangle((int)barx, (int)view.y, (int)bw, (int)view.height,
                      ca(pal()->line, 0.8f * fade));
        float frac = clampf(view.height / body_h, 0.08f, 1.0f);
        float th = view.height * frac;
        float ty = view.y + (view.height - th) * (g.scroll / max);
        DrawRectangleRounded((Rectangle){ barx, ty, bw, th }, 0.5f, 3,
                             ca(pal()->accent2, 0.9f * fade));
    }
    ui_text("DRAG TO SCROLL   -   BACK RETURNS",
            p.x + 26.0f * s, p.y + p.height - 20.0f * s,
            13.5f * s, ca(pal()->dim, 0.9f * fade));
}

static MenuAction update_credits_android(void) {
    float s = msc();
    Rectangle p, back, view;
    mobile_page_layout(&p, &back, &view);
    if (ui_tap_hit(back)) {
        menu_back();
        return MENU_ACT_NONE;
    }
    float body_h = mobile_credits_body(view.x, 0.0f, view.width, s, false);
    mobile_page_scroll_update(view, body_h, 72.0f * s);
    return MENU_ACT_NONE;
}

/* ------------------------------------------------------- update / draw */
static MenuAction menu_update_android(float dt) {
    if (g.screen == MENU_NONE) return MENU_ACT_NONE;
    g_ui_capture = true;
    g.t += dt;
    if (g.fade < 1.0f) g.fade = fminf(1.0f, g.fade + dt * 5.0f);
    Vector2 m = ui_mouse();
    bool moved = mouse_moved(m);
    MenuAction act = MENU_ACT_NONE;
    MenuLayout L;

    if (!g.scripted) {
        switch (g.screen) {
            case MENU_TITLE:
                build_title(&L);
                act = update_title(&L, m, moved);
                break;
            case MENU_PAUSE:
                build_pause(&L);
                act = update_pause(&L, m, moved);
                break;
            case MENU_SETTINGS:
                build_settings(&L);
                act = update_settings(&L, m, moved);
                break;
            case MENU_MUSIC:
                act = music_mobile_update(m, moved);
                break;
            case MENU_GUIDE:
                act = update_guide_android();
                break;
            case MENU_CREDITS:
                act = update_credits_android();
                break;
            default:
                break;
        }
    }
    g.last_mouse = m;
    return act;
}

static void menu_draw_android(void) {
    if (g.screen == MENU_NONE) return;
    float fade = g.scripted ? 1.0f : smoothstepf(g.fade);
    MenuLayout L;
    switch (g.screen) {
        case MENU_TITLE:
            build_title(&L);
            draw_title_android(&L, fade);
            break;
        case MENU_PAUSE:
            build_pause(&L);
            draw_pause_android(&L, fade);
            break;
        case MENU_SETTINGS:
            build_settings(&L);
            draw_settings_android(&L, fade);
            break;
        case MENU_MUSIC:
            music_mobile_draw(fade);
            break;
        case MENU_GUIDE:
            draw_guide_android(fade);
            break;
        case MENU_CREDITS:
            draw_credits_android(fade);
            break;
        default:
            break;
    }
}
#endif /* __ANDROID__ */

/* ------------------------------------------------------------------ */
/* update / draw entry points                                         */
/* ------------------------------------------------------------------ */
MenuAction menu_update(float dt) {
#if defined(__ANDROID__)
    return menu_update_android(dt);
#else
    g_ui_capture = true;
    g.t += dt;
    if (g.fade < 1.0f) g.fade = fminf(1.0f, g.fade + dt * 5.0f);

    MenuScreen before = g.screen;
    MenuLayout L;
    build_layout(g.screen, &L);
    Vector2 m = ui_mouse();
    bool moved = mouse_moved(m);
    if (!g.mouse_valid) { g.mouse_valid = true; moved = false; }
    MenuAction act = MENU_ACT_NONE;

    if (!g.scripted) {
        switch (g.screen) {
            case MENU_TITLE:    act = update_title(&L, m, moved); break;
            case MENU_PAUSE:    act = update_pause(&L, m, moved); break;
            case MENU_SETTINGS: act = update_settings(&L, m, moved); break;
            case MENU_MUSIC:    act = update_music(&L, m, moved); break;
            case MENU_GUIDE:    act = update_guide(&L, m, moved); break;
            case MENU_CREDITS:  act = update_credits(&L, m, moved); break;
            default: break;
        }
    }

    if (g.screen != before) {
        build_layout(g.screen, &L);
        g.sel_y = -1000.0f;
    }
    if (g.screen != MENU_NONE && g.screen != MENU_GUIDE) {
        Rectangle r = focus_rect(&L);
        if (r.width > 0.0f) {
            float target = r.y + r.height * 0.5f;
            if (g.sel_y < -500.0f) g.sel_y = target;
            else {
                float k = clampf(dt * 16.0f, 0.0f, 1.0f);
                g.sel_y += (target - g.sel_y) * k;
                if (fabsf(target - g.sel_y) < 0.15f) g.sel_y = target;
            }
            g.sel_h = r.height;
        }
    }
    g.last_mouse = m;
    return act;
#endif /* !__ANDROID__ */
}

void menu_draw(void) {
#if defined(__ANDROID__)
    menu_draw_android();
    return;
#else
    if (g.screen == MENU_NONE) return;
    float fade = g.scripted ? 1.0f : smoothstepf(g.fade);
    MenuLayout L;
    build_layout(g.screen, &L);
    switch (g.screen) {
        case MENU_TITLE:    draw_title(&L, fade); break;
        case MENU_PAUSE:    draw_pause(&L, fade); break;
        case MENU_SETTINGS: draw_settings(&L, fade); break;
        case MENU_MUSIC:    music_draw(&L, fade); break;
        case MENU_GUIDE:    draw_guide(&L, fade); break;
        case MENU_CREDITS:  draw_credits(&L, fade); break;
        default: break;
    }
#endif
}
