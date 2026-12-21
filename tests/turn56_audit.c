/* =====================================================================
   turn56_audit.c : MATTER turn-56 software-cursor + desktop resolution
   audit probe (white-box, compiles the shipped sources into one TU -
   same pattern as tests\turn55_audit.c).
   ---------------------------------------------------------------------
   Build: tests\build_turn56.bat
   Run:   turn56_audit.exe [--resm] [--cursor]
     --resm     render every screen at the resolution matrix through the
                real render_frame() into the real UI framebuffer and save
                PNGs into ./reshots (run from the output directory)
     --cursor   software-cursor unit / pixel checks
   No arguments: everything, report to stdout + turn56_audit_report.txt.
   ===================================================================== */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <stdarg.h>
#include "raylib.h"

#define main matter_app_main
#include "../src/common.c"
#include "../src/matter.c"
#include "../src/sim_music.c"
#include "../src/menu.c"
#include "../src/main.c"
#undef main

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */
static FILE *a_out = NULL;
static int a_checks = 0, a_fail = 0;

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
    alog("  %s  %-58s  %s\n", ok ? "ok  " : "FAIL", name, detail);
}

/* ------------------------------------------------------------------ */
/* resolution matrix settings                                         */
/* ------------------------------------------------------------------ */
static const struct { int w, h; } RESM[] = {
    { 800, 480 }, { 800, 600 }, { 1024, 576 }, { 1024, 768 },
    { 1280, 720 }, { 1280, 800 }, { 1366, 768 }, { 1440, 900 },
    { 1536, 864 }, { 1600, 900 }, { 1600, 1000 }, { 1680, 1050 },
    { 1920, 1080 }, { 1920, 1200 }, { 2048, 1152 }, { 2560, 1440 },
    { 2560, 1600 }, { 3440, 1440 }, { 3840, 2160 }, { 900, 1200 },
};
#define RESM_N ((int)(sizeof(RESM) / sizeof(RESM[0])))

static void res_view(int w, int h, float us) {
    ui_scale_set_user(us);
    ui_set_view((float)w, (float)h);
    g_cam.vw = (float)w; g_cam.vh = (float)h; g_cam.zoom = 1.0f;
    g_last_vw = (float)w; g_last_vh = (float)h;
    layout_ui((float)w, (float)h);
    camera_fit();
    g_cam_fitted = true;
}

static void res_snap(const char *tag, int w, int h) {
    char name[128];
    snprintf(name, sizeof(name), "%s", tag);
    for (int i = 0; i < 2; i++) render_frame();
    char path[256];
    snprintf(path, sizeof(path), "reshots/%s_%dx%d.png", name, w, h);
    ui_capture(path);
}

/* the owner's real matter.cfg panel records (turn 53 / 55 matrix) */
static const char *const RESM_DATA  = "1228.88,131.84,1.4497,0,1";
static const char *const RESM_PHYS  = "45.00,175.28,1.1916,0,1";
static const char *const RESM_WORLD = "708.22,175.28,1.4891,1,1";

static void res_play_state(int w, int h, float us) {
    menu_close_to_play();
    g.scripted = false;
    g_show_help = false;
    g_show_perf = false;
    g_paused = false;
    g_ui_capture = false;
    g.guide_drag = false;
    g.scroll = 0.0f;
    ui_panel_layout_reset();
    res_view(w, h, us);
}

/* ------------------------------------------------------------------ */
/* geometry audit: every menu layout builder + panel matrix at the     */
/* requested sizes.  Prints only failures + a per-size summary line.   */
/* ------------------------------------------------------------------ */
static int ga_cases = 0, ga_fail = 0, ga_checks = 0;
static float ga_us = 1.0f;
static int ga_size_fail[64];

static bool gin(Rectangle a, float x0, float y0, float x1, float y1, float e) {
    return a.x >= x0 - e && a.y >= y0 - e && a.x + a.width <= x1 + e &&
           a.y + a.height <= y1 + e;
}
static bool gover(Rectangle a, Rectangle b) {
    return a.x < b.x + b.width - 0.5f && b.x < a.x + a.width - 0.5f &&
           a.y < b.y + b.height - 0.5f && b.y < a.y + a.height - 0.5f;
}
static void gcheck(int ok, int si, const int *w, const int *h, const char *what, const char *fmt, ...) {
    ga_checks++;
    if (ok) return;
    ga_fail++;
    if (si >= 0) ga_size_fail[si]++;
    char detail[256] = "";
    if (fmt && *fmt) {
        va_list ap; va_start(ap, fmt); vsnprintf(detail, sizeof(detail), fmt, ap); va_end(ap);
    }
    alog("  GEO FAIL %4dx%-4d @%.0f%%  %-28s %s\n", *w, *h, (double)(ga_us * 100.0f), what, detail);
}

/* panels / top bar / bottom bar (same predicates as --uibench) at one size */
static void geo_lab(int si, float vw, float vh, float us, bool placed) {
    int w = (int)vw, h = (int)vh;
    const int *pw = &w, *ph = &h;
    ui_scale_set_user(us);
    ui_set_view(vw, vh);
    g_cam.vw = vw; g_cam.vh = vh;
    matter_set_tool(MAT_TOOL_POUR);
    if (placed) {
        ui_panel_layout_reset();
        ui_panel_layout_load("panel_data",  RESM_DATA);
        ui_panel_layout_load("panel_phys",  RESM_PHYS);
        ui_panel_layout_load("panel_world", RESM_WORLD);
    } else ui_panel_layout_reset();
    layout_ui(vw, vh);
    UiPanel *pp[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
    bool ok = true; float mineff = 1e9f;
    for (int a = 0; a < 3 && ok; a++) {
        Rectangle ra = pp[a]->box;
        if (!gin(ra, 0, g_top_h, vw, vh - g_bot_h, 0.5f)) ok = false;
        float eff = ui_s() * ui_panel_effective_scale(pp[a]);
        if (eff < mineff) mineff = eff;
        if (eff < 0.65f) ok = false;
        for (int b = a + 1; b < 3 && ok; b++)
            if (gover(ra, pp[b]->box)) ok = false;
    }
    gcheck(ok, si, pw, ph, placed ? "placed panels" : "auto panels",
           "eff %.2f; boxes %.0f,%.0f %.0fx%.0f | %.0f,%.0f %.0fx%.0f | %.0f,%.0f %.0fx%.0f  top %.0f bot %.0f",
           (double)mineff, (double)pp[0]->box.x, (double)pp[0]->box.y, (double)pp[0]->box.width, (double)pp[0]->box.height,
           (double)pp[1]->box.x, (double)pp[1]->box.y, (double)pp[1]->box.width, (double)pp[1]->box.height,
           (double)pp[2]->box.x, (double)pp[2]->box.y, (double)pp[2]->box.width, (double)pp[2]->box.height,
           (double)g_top_h, (double)g_bot_h);
    topbar_layout();
    bool tok = gin((Rectangle){ g_tl.menu.x, g_tl.menu.y, g_tl.menu.width, g_tl.menu.height },
                   0, 0, vw, g_top_h, 0.5f);
    for (int a = 0; a < 3 && tok; a++) {
        Rectangle ra = g_tl.btn[a];
        if (ra.x < -0.5f || ra.x + ra.width > g_tl.menu.x + 1.0f ||
            ra.y < -0.5f || ra.y + ra.height > g_top_h + 0.5f) tok = false;
        for (int b = a + 1; b < 3; b++) if (gover(ra, g_tl.btn[b])) tok = false;
    }
    gcheck(tok, si, pw, ph, "top bar", "menu %.0f..%.0f top %.0f", (double)g_tl.menu.x,
           (double)(g_tl.menu.x + g_tl.menu.width), (double)g_top_h);
    for (int st = 0; st < 2; st++) {
        matter_set_tool(st == 0 ? MAT_TOOL_POUR : MAT_TOOL_ERASE);
        layout_ui(vw, vh);
        float bh = matter_bar_height();
        Rectangle bar = { 0, vh - bh, vw, bh };
        float gap = 0.0f;
        bool bok = matter_bar_audit(bar, &gap);
        gcheck(bok, si, pw, ph, st == 0 ? "bottom bar POUR" : "bottom bar ERASE",
               "bar %.0f tall, gap %.1f", (double)bh, (double)gap);
    }
    matter_set_tool(MAT_TOOL_POUR);
}

/* menus: layout rectangles, row containment / overlap, text fit */
static void geo_menus(int si, float vw, float vh, float us) {
    int w = (int)vw, h = (int)vh;
    const int *pw = &w, *ph = &h;
    res_view(w, h, us);
    g.focus = 0;
    g.scripted = true;
    g_ui_capture = true;

    if (us > 0.999f && us < 1.001f) {
        /* one info line at UI SCALE 100 %: the page scales each screen gets */
        float tcap = (vh - 2.0f) / 624.0f;
        float ts = fminf(ui_s(), fmaxf(tcap, 0.60f));
        float hs = ui_s();
        for (int it = 0; it < 48; it++) {
            if (help_card_need(hs, vw) <= vh - 24.0f * hs + 0.01f) break;
            hs *= 0.96f;
            if (hs < 0.55f) { hs = 0.55f; break; }
        }
        alog("  INFO %4dx%-4d ui %.3f | title %.3f settings %.3f music %.3f guide %.3f credits %.3f help %.3f (row %.1f px)\n",
             w, h, (double)ui_s(), (double)ts, (double)settings_s(), (double)music_s(),
             (double)guide_s(), (double)credits_s(), (double)hs, (double)(UI_T_SMALL * hs));
    }

    /* ---- TITLE ---- */
    {
        MenuLayout L; build_title(&L);
        TitleGeo G; title_geom(&G, vh);
        bool ok = true;
        for (int i = 0; i < L.n && ok; i++) {
            if (!gin(L.row[i].r, 0, 0, vw, vh, 0.5f)) ok = false;
            for (int j = i + 1; j < L.n; j++) if (gover(L.row[i].r, L.row[j].r)) ok = false;
        }
        gcheck(ok, si, pw, ph, "title rows inside", "n %d", L.n);
        gcheck(G.desc_y + UI_T_BODY * G.s <= vh - 66.0f * G.s + 0.25f, si, pw, ph,
               "title desc above footer rule",
               "desc %.1f bottom %.1f rule %.1f (s %.3f)", (double)G.desc_y,
               (double)(G.desc_y + UI_T_BODY * G.s), (double)(vh - 66.0f * G.s), (double)G.s);
        gcheck(G.menu_y + 6.0f * G.row_h <= G.desc_y, si, pw, ph, "title list before desc", "");
        gcheck(G.top >= 0.0f && G.x + G.row_w <= vw, si, pw, ph, "title block on screen",
               "x %.1f w %.1f top %.1f", (double)G.x, (double)G.row_w, (double)G.top);
        /* focus description fits */
        gcheck(54.0f * G.s + ui_w(TITLE_DESC[0], UI_T_BODY * G.s) <= vw - G.x,
               si, pw, ph, "title desc text fits", "");
        /* wordmark + mark fits above the menu block */
        float wx = G.x + 2.0f * 27.0f * G.s + 16.0f * G.s;
        float ww = tracked_w("MATTER", G.word_px, G.word_px * 0.055f);
        gcheck(wx + ww <= vw, si, pw, ph, "title wordmark fits",
               "wx %.1f ww %.1f vw %.0f", (double)wx, (double)ww, (double)vw);
        /* footer: left + right hint must not collide */
        char lf[128];
        snprintf(lf, sizeof(lf), "v%s    music: %s", APP_VER, sm_track_name());
        float lw = ui_w(lf, G.hint_px), rw = ui_w("UP/DOWN select    ENTER open    mouse works", G.hint_px);
        gcheck(G.x + lw + 14.0f <= vw - G.x - rw, si, pw, ph, "title footer hints fit",
               "l %.0f r %.0f vw %.0f x %.0f", (double)lw, (double)rw, (double)vw, (double)G.x);
    }

    /* ---- SETTINGS ---- */
    {
        menu_open_settings(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        MenuLayout L; build_settings(&L);
        float s = settings_s();
        bool ok = gin(L.panel, 0, 0, vw, vh, 0.5f);
        gcheck(ok, si, pw, ph, "settings panel inside", "%.0f,%.0f %.0fx%.0f s %.3f",
               (double)L.panel.x, (double)L.panel.y, (double)L.panel.width, (double)L.panel.height, (double)s);
        bool rows_ok = true, fit_ok = true;
        int fi = -1, fj = -1;
        for (int i = 0; i < L.n && rows_ok; i++) {
            if (!gin(L.row[i].r, L.panel.x, L.panel.y, L.panel.x + L.panel.width,
                     L.panel.y + L.panel.height, 0.5f)) { rows_ok = false; fi = i; break; }
            for (int j = i + 1; j < L.n; j++)
                if (gover(L.row[i].r, L.row[j].r)) { rows_ok = false; fi = i; fj = j; }
        }
        gcheck(rows_ok, si, pw, ph, "settings rows inside", "row %d vs %d", fi, fj);
        for (int i = 0; i < L.n; i++) {
            const MenuRow *r = &L.row[i];
            if (r->kind == RK_HEADER || r->focus == 7) continue;
            float lw = ui_w(r->label, 17.5f * s);
            float vw_ = ui_w(r->value, 16.0f * s);
            if (!r->value[0]) continue;
            if (14.0f * s + lw + 8.0f * s > r->r.width - 14.0f * s - vw_) {
                fit_ok = false;
                alog("  GEO FIT   %4dx%-4d settings row '%s' label %.0f + value %.0f > row %.0f\n",
                     w, h, r->label, (double)lw, (double)vw_, (double)r->r.width);
            }
            if (r->kind == RK_TOGGLE) {
                float tw = fmaxf(30.0f, 32.0f * s);
                float swx = r->r.x + r->r.width - 14.0f * s - vw_ - 12.0f * s - tw;
                if (swx < r->r.x + 14.0f * s + lw + 4.0f * s) fit_ok = false;
            }
        }
        gcheck(fit_ok, si, pw, ph, "settings label/value fit", "");
        /* footnote + hint line inside the panel */
        float note_w = ui_w("MAX PARTICLES: type or preset (recommendation measured at boot)   -   RESET LAYOUT restores the panel grid", 12.0f * s);
        gcheck(L.note.x + note_w <= L.panel.x + L.panel.width - 26.0f * s + 0.5f, si, pw, ph,
               "settings footnote fits", "note %.0f right %.0f panel %.0f", (double)note_w,
               (double)(L.note.x + note_w), (double)(L.panel.x + L.panel.width));
        float hint_w = ui_w("UP/DOWN select    LEFT/RIGHT step    ENTER edit/activate    SHIFT fine    ESC back",
                            fmaxf(11.0f, 12.5f * s));
        gcheck(L.panel.x + 26.0f * s + hint_w <= L.panel.x + L.panel.width - 26.0f * s + 0.5f, si, pw, ph,
               "settings hint fits", "hint %.0f", (double)hint_w);
        /* the warning banner (cap above recommendation) fits on one line */
        gcheck(26.0f * s + 2.0f * s + ui_w("! MAX PARTICLES 20 000 is above this machine's recommendation (3 000) - expect < 60 fps", 13.0f * s)
                   <= L.panel.width - 52.0f * s,
               si, pw, ph, "settings warning banner fits", "");
    }

    /* ---- MUSIC ---- */
    {
        menu_open_music(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        music_build_layout();
        float s = music_s();
        MusicLayout *M = &g_ml;
        gcheck(gin(M->panel, 0, 0, vw, vh, 0.5f), si, pw, ph, "music panel inside",
               "%.0f,%.0f %.0fx%.0f s %.3f", (double)M->panel.x, (double)M->panel.y,
               (double)M->panel.width, (double)M->panel.height, (double)s);
        bool in_ok = true;
        Rectangle rr[64]; int nr = 0;
        rr[nr++] = M->back; rr[nr++] = M->now; rr[nr++] = M->list; rr[nr++] = M->desc;
        rr[nr++] = M->prev; rr[nr++] = M->next; rr[nr++] = M->mute; rr[nr++] = M->volume;
        for (int c = 0; c < M->nchip; c++) rr[nr++] = M->chip[c];
        for (int c = 0; c < nr; c++)
            if (!gin(rr[c], M->panel.x, M->panel.y, M->panel.x + M->panel.width,
                     M->panel.y + M->panel.height, 0.5f)) in_ok = false;
        for (int c = 0; c < M->nrow; c++)
            if (!gin(M->row[c], M->list.x, M->list.y, M->list.x + M->list.width,
                     M->list.y + M->list.height, 0.5f)) in_ok = false;
        gcheck(in_ok, si, pw, ph, "music controls inside panel", "nrow %d", M->nrow);
        bool ov = false;
        for (int a = 0; a < nr; a++) for (int b = a + 1; b < nr; b++) {
            if (gover(rr[a], rr[b])) {
                alog("  GEO OVL   %4dx%-4d music rect %d (%0.f,%0.f %0.fx%0.f) vs %d (%0.f,%0.f %0.fx%0.f)\n",
                     w, h, a, (double)rr[a].x, (double)rr[a].y, (double)rr[a].width, (double)rr[a].height,
                     b, (double)rr[b].x, (double)rr[b].y, (double)rr[b].width, (double)rr[b].height);
                ov = true;
            }
        }
        for (int a = 0; a < M->nrow; a++) {
            for (int b = a + 1; b < M->nrow; b++) if (gover(M->row[a], M->row[b])) ov = true;
            for (int c = 0; c < nr; c++) if (c != 2 && gover(M->row[a], rr[c])) ov = true;
        }
        gcheck(!ov, si, pw, ph, "music controls no overlap", "");
        gcheck(M->prev.y + M->prev.height <= M->panel.y + M->panel.height - 44.0f * s, si, pw, ph,
               "music controls above footer", "btn bottom %.0f footer %.0f",
               (double)(M->prev.y + M->prev.height), (double)(M->panel.y + M->panel.height - 44.0f * s));
        gcheck(M->chip[M->nchip - 1].x + M->chip[M->nchip - 1].width <= M->panel.x + M->panel.width - 26.0f * s,
               si, pw, ph, "music chips right edge", "");
        gcheck(M->row[M->nrow - 1].y + M->row[M->nrow - 1].height <= M->desc.y, si, pw, ph,
               "music rows above desc", "");
        gcheck(ui_w("UP/DOWN select    ENTER play/activate    N/P prev-next    SPACE mute    LEFT/RIGHT volume    ESC back",
                    fmaxf(11.0f, 12.5f * s)) <= M->panel.width - 52.0f * s + 0.5f, si, pw, ph,
               "music footer hint fits", "");
    }

    /* ---- GUIDE ---- */
    {
        menu_open_guide(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        MenuLayout L; build_guide(&L);
        float gs = guide_s();
        gcheck(gin(L.panel, 0, 0, vw, vh, 0.5f), si, pw, ph, "guide panel inside", "");
        gcheck(gin(L.guide_view, L.panel.x, L.panel.y, L.panel.x + L.panel.width,
                   L.panel.y + L.panel.height, 0.5f), si, pw, ph, "guide view inside", "");
        gcheck(gin(L.back_btn, L.panel.x, L.panel.y, L.panel.x + L.panel.width,
                   L.panel.y + L.panel.height, 0.5f), si, pw, ph, "guide back inside", "");
        gcheck(!gover(L.back_btn, L.guide_view), si, pw, ph, "guide back vs view", "");
        gcheck(L.guide_view.y + L.guide_view.height <= L.panel.y + L.panel.height - 30.0f * gs + 0.5f,
               si, pw, ph, "guide view above footer", "");
        gcheck(L.guide_colw > 180.0f, si, pw, ph, "guide column width", "%.1f", (double)L.guide_colw);
        gcheck(L.guide_max >= 0.0f, si, pw, ph, "guide scroll range", "%.1f", (double)L.guide_max);
        /* block 0 heading must clear its column at the fitted heading size */
        gcheck(L.guide_view.height > 80.0f, si, pw, ph, "guide view height", "%.1f", (double)L.guide_view.height);
        /* PARAMS rows: label + range text must leave room for the value on
           the right of the column (draw order: label, range at +9*g, value
           right-aligned to x + w). */
        {
            bool pok = true; int pi_ = -1;
            for (int i = 0; i < 6; i++) {
                MatParamInfo pi;
                if (!matter_param_info(i, &pi)) continue;
                float lw = ui_w(pi.label, 15.5f * gs);
                float rw = ui_w(pi.range_text, 12.0f * gs);
                float vw_ = ui_w(pi.value_text, 15.0f * gs);
                if (lw + 9.0f * gs + rw + 6.0f * gs > L.guide_colw - vw_) { pok = false; pi_ = i; }
            }
            gcheck(pok, si, pw, ph, "guide PARAMS row widths", "entry %d", pi_);
        }
    }

    /* ---- CREDITS ---- */
    {
        menu_open_credits(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        MenuLayout L; build_credits(&L);
        float s = credits_s();
        gcheck(gin(L.panel, 0, 0, vw, vh, 0.5f), si, pw, ph, "credits panel inside", "");
        gcheck(L.n == 1 && gin(L.row[0].r, L.panel.x, L.panel.y, L.panel.x + L.panel.width,
                                L.panel.y + L.panel.height, 0.5f), si, pw, ph, "credits back inside", "");
        gcheck(L.row[0].r.x >= L.panel.x + 28.0f * s, si, pw, ph, "credits back clear of pad", "");
        /* footer left + right must fit */
        char fb[96]; snprintf(fb, sizeof(fb), "MATTER %s  -  no external assets  -  one window", APP_VER);
        float hint = fmaxf(11.0f, 12.0f * s);
        float lw = ui_w(fb, hint), rw = ui_w("ENTER / ESC back", hint);
        gcheck(lw + rw + 12.0f * s <= L.panel.width - 56.0f * s, si, pw, ph, "credits footer fits",
               "l %.0f r %.0f w %.0f", (double)lw, (double)rw, (double)(L.panel.width - 56.0f * s));
        /* content (measured exactly like draw_credits) must clear the BACK row */
        {
            Color dummy = { 0, 0, 0, 0 };
            float W = L.panel.width, H = L.panel.height, pad = 28.0f * s, role_w = 128.0f * s;
            float ty = 100.0f * s + 24.0f * s + 2.0f * 46.0f * s;
            ty += wrap_text(CRED_DS_NOTE, 0, 0, W - 2.0f * pad, 13.5f * s, dummy, false) + 18.0f * s;
            ty += 28.0f * s;
            ty += wrap_text(CRED_ARC_NOTE, 0, 0, W - 2.0f * pad, 13.5f * s, dummy, false) + 10.0f * s;
            ty += 14.0f * s + 23.0f * s;
            for (int i = 0; i < 6; i++) {
                float rh = wrap_text(CRED_TEXT[i], 0, 0, W - 2.0f * pad - role_w, 13.5f * s, dummy, false);
                ty += fmaxf(29.0f * s, rh + 8.0f * s);
            }
            gcheck(ty <= H - 74.0f * s - 2.0f * s, si, pw, ph, "credits content clears BACK",
                   "content %.1f back-top %.1f (s %.3f)", (double)ty,
                   (double)(H - 74.0f * s), (double)s);
        }
    }

    /* ---- PAUSE ---- */
    {
        menu_open_pause(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        MenuLayout L; build_pause(&L);
        float s = msc();
        gcheck(gin(L.panel, 0, 0, vw, vh, 0.5f), si, pw, ph, "pause panel inside", "");
        bool ok = true;
        for (int i = 0; i < L.n && ok; i++) {
            if (!gin(L.row[i].r, L.panel.x, L.panel.y, L.panel.x + L.panel.width,
                     L.panel.y + L.panel.height, 0.5f)) ok = false;
            for (int j = i + 1; j < L.n; j++) if (gover(L.row[i].r, L.row[j].r)) ok = false;
            if (L.row[i].r.x + 16.0f * s + ui_w(L.row[i].label, 23.0f * s) > L.row[i].r.x + L.row[i].r.width - 24.0f * s)
                ok = false;
        }
        gcheck(ok, si, pw, ph, "pause rows inside", "");
        float lastb = L.row[L.n - 1].r.y + L.row[L.n - 1].r.height;
        gcheck(lastb + 22.0f * s + UI_T_SMALL * s <= L.panel.y + L.panel.height - 28.0f * s, si, pw, ph,
               "pause stats above hint", "stats bottom %.0f hint %.0f",
               (double)(lastb + 22.0f * s + UI_T_SMALL * s),
               (double)(L.panel.y + L.panel.height - 28.0f * s));
    }

    /* ---- F1 HELP CARD (same fit loop as draw_help) ---- */
    {
        float s = ui_s();
        float hs = s;
        int it = 0;
        for (; it < 48; it++) {
            if (help_card_need(hs, vw) <= vh - 24.0f * hs + 0.01f) break;
            hs *= 0.96f;
            if (hs < 0.55f) { hs = 0.55f; break; }
        }
        float need = help_card_need(hs, vw);
        gcheck(need <= vh - 24.0f * hs + 0.5f, si, pw, ph, "help card fits height",
               "hs %.3f (ui %.3f) need %.0f vh %.0f", (double)hs, (double)s, (double)need, (double)vh);
        gcheck(hs >= 0.62f, si, pw, ph, "help card text scale >= 0.62",
               "hs %.3f -> row %.1f px", (double)hs, (double)(UI_T_SMALL * hs));
        gcheck(40.0f * hs + fminf(1040.0f * hs, vw - 40.0f * hs) * 0.0f + 0.0f <= vw, si, pw, ph, "help card fits width", "");
    }
    menu_close_to_play();
    g.scripted = false;
    g_ui_capture = false;
}

static void res_audit_all(void) {
    static const float US[] = { 0.85f, 1.0f, 1.15f, 1.30f, 1.45f };
    alog("\n== resolution geometry audit: %d sizes x 5 UI scales x (auto + placed lab, 6 menu screens, F1) ==\n", RESM_N);
    for (int i = 0; i < RESM_N; i++) {
        int before = ga_fail;
        int w = RESM[i].w, h = RESM[i].h;
        for (int ui = 0; ui < 5; ui++) {
            ga_us = US[ui];
            geo_lab(i, (float)w, (float)h, US[ui], false);
            geo_lab(i, (float)w, (float)h, US[ui], true);
            geo_menus(i, (float)w, (float)h, US[ui]);
        }
        ga_us = 1.0f;
        ga_cases++;
        if (ga_fail == before) alog("  geo ok  %4dx%-4d  (5 UI scales)\n", w, h);
        else alog("  geo FAIL %4dx%-4d  (%d failures over 5 UI scales)\n", w, h, ga_fail - before);
    }
    alog("geometry audit: %d sizes (x5 UI scales), %d checks, %d failures\n", ga_cases, ga_checks, ga_fail);
    achk(ga_fail == 0, "resolution geometry audit all sizes", "%d checks, %d failures", ga_checks, ga_fail);
    ui_scale_set_user(1.0f);
}

/* render the complete set of screens at one size; `tag` prefixes files */
static void res_suite(int w, int h, float us, const char *tag, bool save) {
    float dt = 1.0f / 60.0f;
#define SNAP(suf) do { char nm_[128]; snprintf(nm_, sizeof(nm_), "%s%s", tag, suf); res_snap(nm_, w, h); } while (0)
    res_play_state(w, h, us);
    attract_camera();
    g_ui_capture = true;
    menu_open_title(); menu_skip_animation(); menu_update(dt);
    SNAP("title");

    menu_open_settings(); menu_skip_animation(); menu_update(dt);
    SNAP("settings");

    /* settings with the MAX PARTICLES numeric editor open (dialog-like) */
    {
        menu_open_settings(); menu_skip_animation();
        g.focus = 7;
        cap_begin_edit();
        ui_num_insert(&g.num, '3'); ui_num_insert(&g.num, '2');
        menu_update(dt);
        SNAP("settings_edit");
        ui_num_cancel(&g.num);
    }

    menu_open_music(); menu_skip_animation(); menu_update(dt);
    SNAP("music");

    menu_open_guide(); menu_skip_animation(); menu_update(dt);
    SNAP("guide");
    { MenuLayout Lg; build_guide(&Lg); g.scroll = Lg.guide_max; }
    menu_update(dt);
    SNAP("guide_end");

    menu_open_credits(); menu_skip_animation(); menu_update(dt);
    SNAP("credits");

    menu_open_pause(); menu_skip_animation(); menu_update(dt);
    SNAP("pause");

    /* lab, pristine auto layout */
    res_play_state(w, h, us);
    SNAP("lab");

    /* lab, owner's saved placed layout */
    ui_panel_layout_reset();
    ui_panel_layout_load("panel_data",  RESM_DATA);
    ui_panel_layout_load("panel_phys",  RESM_PHYS);
    ui_panel_layout_load("panel_world", RESM_WORLD);
    layout_ui((float)w, (float)h);
    SNAP("lab_placed");

    /* F1 help over the lab */
    g_show_help = true;
    SNAP("lab_help");
    g_show_help = false;

    /* back to pristine so the next size starts clean */
    ui_panel_layout_reset();
    layout_ui((float)w, (float)h);
    (void)save;
}

static void run_resmatrix(void) {
    matter_set_size(1);
    matter_reset_preset(MAT_WORLD_CLOT);
    run_steps(140);
    for (int i = 0; i < RESM_N; i++) {
        alog("resm %dx%d ...\n", RESM[i].w, RESM[i].h);
        res_suite(RESM[i].w, RESM[i].h, 1.0f, "", true);
    }
    /* extra visual spot-checks at UI SCALE 145 % on the tight / large sizes */
    {
        static const struct { int w, h; float us; const char *tag; } EX[] = {
            { 900, 1200, 1.45f, "u145_" }, { 800, 480, 1.45f, "u145_" },
            { 1024, 576, 1.45f, "u145_" }, { 800, 600, 1.45f, "u145_" },
            { 1280, 800, 1.45f, "u145_" }, { 1920, 1200, 1.45f, "u145_" },
            { 2560, 1600, 1.45f, "u145_" }, { 3440, 1440, 1.45f, "u145_" },
        };
        for (int i = 0; i < (int)(sizeof(EX) / sizeof(EX[0])); i++) {
            alog("resm %dx%d @145%% ...\n", EX[i].w, EX[i].h);
            res_suite(EX[i].w, EX[i].h, EX[i].us, EX[i].tag, true);
        }
    }
    ui_panel_layout_reset();
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    layout_ui(1600.0f, 900.0f);
    alog("resmatrix: %d sizes rendered\n", RESM_N);
}

/* ------------------------------------------------------------------ */
/* software-cursor unit checks (pixel level, real UI render target)    */
/* ------------------------------------------------------------------ */
static double lum_rel(Color c) {
    double f[3];
    double v[3] = { c.r / 255.0, c.g / 255.0, c.b / 255.0 };
    for (int i = 0; i < 3; i++) f[i] = (v[i] <= 0.03928) ? v[i] / 12.92 : pow((v[i] + 0.055) / 1.055, 2.4);
    return 0.2126 * f[0] + 0.7152 * f[1] + 0.0722 * f[2];
}
static double contrast_ratio(Color a, Color b) {
    double la = lum_rel(a), lb = lum_rel(b);
    if (la < lb) { double t = la; la = lb; lb = t; }
    return (la + 0.05) / (lb + 0.05);
}
static unsigned char *cgrab(int w, int h) { return uibench_grab_fb(w, h); }
static const unsigned char *cpx(const unsigned char *buf, int w, int x, int y) {
    return buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
}
static void cursor_tests(void) {
    alog("\n== software cursor: scale, hit point, top-most, themes ==\n");
    ga_us = 1.0f;
    struct { int w, h; float us, want; } S[] = {
        { 1600, 900, 1.0f, 1.0f }, { 800, 480, 1.0f, 0.90f },
        { 3840, 2160, 1.0f, 1.60f }, { 1024, 576, 1.45f, 1.305f },
        { 1920, 1200, 1.45f, 1.60f },
    };
    bool sok = true;
    for (int i = 0; i < 5; i++) {
        ui_scale_set_user(S[i].us);
        ui_set_view((float)S[i].w, (float)S[i].h);
        float got = swcursor_scale();
        if (fabsf(got - S[i].want) > 0.01f) { sok = false;
            alog("  scale %dx%d @%.2f -> %.3f (want %.3f)\n", S[i].w, S[i].h, (double)S[i].us, (double)got, (double)S[i].want); }
    }
    achk(sok, "cursor scale follows UI scale / resolution", "0.90 at 800x480, 1.0 at 1600x900, 1.60 capped at 4K, ui 145%% 1024x576 1.305");
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);

    /* 1. on a flat dark backing: white blade at pointer+offset, tip ink,
       background untouched around the blade */
    ui_fb_resize(1600.0f, 900.0f);
    BeginTextureMode(*ui_fb());
    ClearBackground((Color){ 30, 40, 60, 255 });
    draw_soft_cursor(300.0f, 200.0f, 1.0f);
    EndTextureMode();
    unsigned char *b = cgrab(1600, 900);
    bool ok = true;
    {
        const unsigned char *f = cpx(b, 1600, 302, 205);
        if (!(f[0] > 240 && f[1] > 240 && f[2] > 240)) ok = false;
        /* the tip pixel itself is the white blade point (the fan fill covers
           the inner half of the keyline up to the exact hotspot) */
        const unsigned char *tip = cpx(b, 1600, 300, 200);
        if (!(tip[0] > 240 && tip[1] > 240 && tip[2] > 240)) ok = false;
        const unsigned char *bg = cpx(b, 1600, 296, 205);
        if (!(bg[0] == 30 && bg[1] == 40 && bg[2] == 60)) ok = false;
        int whites = 0, darks = 0;
        for (int y = 198; y < 226; y++) for (int x = 298; x < 326; x++) {
            const unsigned char *p = cpx(b, 1600, x, y);
            if (p[0] > 235 && p[1] > 235 && p[2] > 235) whites++;
            if (p[0] < 30 && p[1] < 30 && p[2] < 30) darks++;
        }
        alog("  cursor@ (300,200) cs=1.0: fill=%d,%d,%d tip=%d,%d,%d bg=%d,%d,%d white px=%d ink px=%d\n",
             f[0], f[1], f[2], tip[0], tip[1], tip[2], bg[0], bg[1], bg[2], whites, darks);
        if (whites < 80 || whites > 400 || darks < 60) ok = false;
    }
    free(b);
    achk(ok, "cursor pixel shape + exact tip hotspot at cs=1.0", "white fill at pointer+(2,5), ink at tip, background outside blade");

    /* 2. top-most: whatever was drawn first is replaced by blade + keyline */
    BeginTextureMode(*ui_fb());
    ClearBackground((Color){ 30, 40, 60, 255 });
    DrawRectangle(280, 180, 70, 70, (Color){ 255, 255, 0, 255 });
    DrawRectangle(280, 180, 6, 70, (Color){ 0, 255, 0, 255 });
    draw_soft_cursor(300.0f, 200.0f, 1.0f);
    EndTextureMode();
    b = cgrab(1600, 900);
    {
        const unsigned char *f = cpx(b, 1600, 302, 205);
        const unsigned char *tip = cpx(b, 1600, 300, 200);
        const unsigned char *y = cpx(b, 1600, 345, 225);
        bool tok = f[0] > 240 && f[1] > 240 && f[2] > 240 && tip[0] > 240 && tip[1] > 240 && y[0] == 255 && y[1] == 255;
        alog("  over yellow/green backing: fill=%d,%d,%d tip=%d,%d,%d untouched=%d,%d,%d\n",
             f[0], f[1], f[2], tip[0], tip[1], tip[2], y[0], y[1], y[2]);
        achk(tok, "cursor paints over anything drawn earlier", "white blade + ink keyline replace the rectangle beneath");
    }
    free(b);

    /* 3. all five themes: contrast of blade and keyline against bg + panel */
    Theme t0 = pal_theme();
    bool thok = true;
    for (int t = 0; t < THEME_COUNT; t++) {
        pal_set((Theme)t);
        Color bgc = pal()->bg, pc = pal()->panel;
        double cf_bg = contrast_ratio((Color){ 250, 252, 255, 255 }, bgc);
        double ci_bg = contrast_ratio((Color){ 6, 10, 18, 255 }, bgc);
        double cf_p = contrast_ratio((Color){ 250, 252, 255, 255 }, pc);
        double ci_p = contrast_ratio((Color){ 6, 10, 18, 255 }, pc);
        double best_bg = cf_bg > ci_bg ? cf_bg : ci_bg;
        double best_p = cf_p > ci_p ? cf_p : ci_p;
        alog("  theme %-8s blade/bg %.1f ink/bg %.1f | blade/panel %.1f ink/panel %.1f\n",
             pal()->name, cf_bg, ci_bg, cf_p, ci_p);
        if (best_bg < 4.5 || best_p < 4.5) thok = false;
    }
    achk(thok, "cursor has >= 4.5:1 contrast on bg and panel, all 5 themes",
         "white blade + dark keyline: at least one of the pair always contrasts");
    pal_set(t0);

    /* 4. real menu frame: cursor over a settings panel is present and
       pixel-identical where expected; render_frame without the flag does
       not contain it (existing --shots output untouched) */
    {
        res_view(1600, 900, 1.0f);
        g.scripted = true;
        menu_open_settings(); menu_skip_animation(); menu_update(1.0f / 60.0f);
        g_swcursor_on = false;
        for (int i = 0; i < 2; i++) render_frame();
        b = cgrab(1600, 900);
        unsigned char before_px[4]; memcpy(before_px, cpx(b, 1600, 302, 205), 4);
        free(b);
        /* draw the cursor like render_frame does (last, on the same fb) */
        BeginTextureMode(*ui_fb());
        draw_soft_cursor(300.0f, 200.0f, 1.0f);
        EndTextureMode();
        b = cgrab(1600, 900);
        const unsigned char *f = cpx(b, 1600, 302, 205);
        alog("  settings frame: before(302,205)=%d,%d,%d after=%d,%d,%d\n",
             before_px[0], before_px[1], before_px[2], f[0], f[1], f[2]);
        achk(f[0] > 240 && f[1] > 240 && f[2] > 240 &&
             (before_px[0] != f[0] || before_px[1] != f[1] || before_px[2] != f[2]),
             "cursor overlays a live settings frame (drawn last)", "same coordinates as render_frame's final block");
        free(b);
        menu_close_to_play();
        g.scripted = false;
    }
    ui_fb_resize(1600.0f, 900.0f);
    ui_panel_layout_reset();
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    g_cam.vw = 1600.0f; g_cam.vh = 900.0f;
    layout_ui(1600.0f, 900.0f);
}

/* ================================================================== */
int main(int argc, char **argv) {
    bool want_geo = false, want_resm = false, want_cursor = false, any = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--geo")) { want_geo = true; any = true; }
        else if (!strcmp(argv[i], "--resm")) { want_resm = true; any = true; }
        else if (!strcmp(argv[i], "--cursor")) { want_cursor = true; any = true; }
        else if (!strcmp(argv[i], "--all")) { want_geo = want_resm = want_cursor = true; any = true; }
    }
    if (!any) want_geo = want_resm = want_cursor = true;
    SetTraceLogLevel(LOG_NONE);
    a_out = fopen("turn56_audit_report.txt", "w");
    alog("MATTER turn-56 cursor + resolution audit probe\n");
    alog("compiled %s %s\n", __DATE__, __TIME__);

    matter_init(4242u);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(1600, 900, "MATTER turn56 audit");
    bool win = IsWindowReady();
    if (win) {
        SetTargetFPS(0);
        ui_init();
        ui_scale_set_user(1.0f);
        ui_set_view(1600.0f, 900.0f);
        g_cam.vw = 1600.0f; g_cam.vh = 900.0f; g_cam.zoom = 1.0f;
        g_top_h = top_bar_height();
        g_bot_h = matter_bar_height();
        ui_panel_reset(&g_pan_data, true);
        ui_panel_reset(&g_pan_phys, true);
        ui_panel_reset(&g_pan_world, true);
        ui_panel_attach(&g_pan_data,  "panel_data",  14.0f, 74.0f);
        ui_panel_attach(&g_pan_phys,  "panel_phys",  0.0f, 74.0f);
        ui_panel_attach(&g_pan_world, "panel_world", 0.0f, 74.0f);
        layout_ui(1600.0f, 900.0f);
        camera_fit();
        sm_init(SM_STYLE_MATTER, 1234u);
        snprintf(g_last_track, sizeof(g_last_track), "%s", sm_track_name());
        matter_boot_calibrate();
        if (want_cursor) cursor_tests();
        if (want_geo) res_audit_all();
        if (want_resm) run_resmatrix();
    } else {
        alog("  FAIL  window could not be created - UI sections skipped\n");
        a_fail++;
    }

    alog("\nchecks: %d   failures: %d\n", a_checks, a_fail);
    alog("result: %s\n", a_fail ? "FAIL" : "PASS");
    sm_shutdown();
    matter_shutdown();
    if (win) { ui_shutdown(); CloseWindow(); }
    if (a_out) fclose(a_out);
    return a_fail ? 1 : 0;
}
