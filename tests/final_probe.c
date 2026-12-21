/* =====================================================================
   final_probe.c : MATTER final mechanics audit (white-box, console)
   ---------------------------------------------------------------------
   The probe compiles the shipped engine sources into one translation unit
   (common.c, matter.c, sim_music.c, menu.c, main.c) so it can inspect the
   real state arrays, the real grid, the real bond pool, the real menu
   layout and the real scheduler.  Nothing here is a reimplementation: the
   assertions call the same functions the game calls.

   build (project flags, console subsystem so exit codes work):
     gcc tests\final_probe.c -o tests\final_probe.exe -std=c11 -O2
         -Wall -Wextra -Wno-unused-parameter -DMAT_ENABLE_THREADS=1
         -I src -I C:\Dev\lib\raylib\include
         -L C:\Dev\lib\raylib\lib -lraylib -lopengl32 -lgdi32 -lwinmm
         -lole32 -static

   run from the MATTER root:
     tests\final_probe.exe                 all sections + short soak
     tests\final_probe.exe --soak 50000    20k-particle soak only
     tests\final_probe.exe --hash          determinism digest only
   ===================================================================== */
#define main matter_app_main
#include "../src/common.c"
#include "../src/matter.c"
#include "../src/sim_music.c"
#include "../src/menu.c"
#include "../src/main.c"
#undef main

#include <stdarg.h>

/* ------------------------------------------------------------------ */
/* logging                                                            */
/* ------------------------------------------------------------------ */
static FILE *g_out = NULL;
static int g_no = 0, g_fail = 0, g_notes = 0, g_sec = 0;

static void plog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_out) {
        va_start(ap, fmt);
        vfprintf(g_out, fmt, ap);
        va_end(ap);
        fflush(g_out);
    }
}

static void section(const char *title) {
    g_sec++;
    plog("\n[%d] %s\n", g_sec, title);
}

static void pcheck_impl(int ok, const char *name, const char *fmt, va_list ap) {
    g_no++;
    char detail[512];
    detail[0] = '\0';
    if (fmt && *fmt) vsnprintf(detail, sizeof(detail), fmt, ap);
    if (ok) plog("  [%03d] ok    %-52s %s\n", g_no, name, detail);
    else { g_fail++; plog("  [%03d] FAIL  %-52s %s\n", g_no, name, detail); }
}

static void pcheck(int ok, const char *name, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pcheck_impl(ok, name, fmt, ap);
    va_end(ap);
}

static void pnote(const char *name, const char *fmt, ...) {
    g_notes++;
    char detail[512];
    detail[0] = '\0';
    va_list ap;
    va_start(ap, fmt);
    if (fmt && *fmt) vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    plog("  [---] NOTE  %-52s %s\n", name, detail);
}

static void pmeasure(const char *name, const char *fmt, ...) {
    char detail[512];
    detail[0] = '\0';
    va_list ap;
    va_start(ap, fmt);
    if (fmt && *fmt) vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    plog("        meas  %-52s %s\n", name, detail);
}

/* ------------------------------------------------------------------ */
/* hashes and invariant checks                                        */
/* ------------------------------------------------------------------ */
static uint64_t p_fnv(uint64_t h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)p[i]; h *= 0x100000001b3ULL; }
    return h;
}

/* simulation state: enough to prove determinism and save/load equality.
   The RNG is included only when `with_rng` is true (a load re-seeds it). */
static uint64_t hash_sim(int with_rng) {
    uint64_t h = 0xcbf29ce484222325ULL;
    h = p_fnv(h, &M.count, sizeof(M.count));
    h = p_fnv(h, &M.nbond, sizeof(M.nbond));
    h = p_fnv(h, &M.seed, sizeof(M.seed));
    if (with_rng) h = p_fnv(h, &M.rng.s, sizeof(M.rng.s));
    for (int i = 0; i < M.count; i++) {
        const MatP *p = &M.p[i];
        h = p_fnv(h, &p->x, sizeof(p->x)); h = p_fnv(h, &p->y, sizeof(p->y));
        h = p_fnv(h, &p->vx, sizeof(p->vx)); h = p_fnv(h, &p->vy, sizeof(p->vy));
        h = p_fnv(h, &p->mass, sizeof(p->mass));
        h = p_fnv(h, &p->inv_mass, sizeof(p->inv_mass));
        h = p_fnv(h, &p->rad, sizeof(p->rad));
        h = p_fnv(h, &p->charge, sizeof(p->charge));
    }
    for (int id = 0; id < M.nbond; id++) {
        h = p_fnv(h, &M.bond[id].a, sizeof(int));
        h = p_fnv(h, &M.bond[id].b, sizeof(int));
        h = p_fnv(h, &M.bond[id].rest, sizeof(float));
    }
    return h;
}

/* full live state, including the world/settings fields a load restores and
   the wall layer; used to prove a failed load is a no-op. */
static uint64_t hash_full(int with_wall) {
    uint64_t h = hash_sim(0);
    h = p_fnv(h, &M.cap, sizeof(M.cap));
    h = p_fnv(h, &M.w, sizeof(M.w));
    h = p_fnv(h, &M.h, sizeof(M.h));
    h = p_fnv(h, &M.size_preset, sizeof(M.size_preset));
    h = p_fnv(h, &M.world_preset, sizeof(M.world_preset));
    h = p_fnv(h, &M.style, sizeof(M.style));
    h = p_fnv(h, &M.psize, sizeof(M.psize));
    h = p_fnv(h, &M.brush_charge, sizeof(M.brush_charge));
    h = p_fnv(h, &M.emit_mode, sizeof(M.emit_mode));
    h = p_fnv(h, &M.mass_scale, sizeof(M.mass_scale));
    h = p_fnv(h, &M.charge_str, sizeof(M.charge_str));
    h = p_fnv(h, &M.bond_stiff, sizeof(M.bond_stiff));
    h = p_fnv(h, &M.pressure, sizeof(M.pressure));
    h = p_fnv(h, &M.cohesion, sizeof(M.cohesion));
    h = p_fnv(h, &M.restitution, sizeof(M.restitution));
    h = p_fnv(h, &M.friction, sizeof(M.friction));
    h = p_fnv(h, &M.heat, sizeof(M.heat));
    h = p_fnv(h, &M.emit_speed, sizeof(M.emit_speed));
    h = p_fnv(h, &M.pglow, sizeof(M.pglow));
    h = p_fnv(h, &M.timescale, sizeof(M.timescale));
    uint8_t flags[5] = { M.gravity, M.bonds, M.freeze, M.wrap, M.bounce };
    h = p_fnv(h, flags, sizeof(flags));
    if (with_wall) h = p_fnv(h, M.wall, (size_t)WC);
    return h;
}

/* 0 == every particle is finite, has a consistent positive mass and a
   charge/radius in range, and stays inside the world.  `strict_radii`
   additionally requires the post-step [rad, w-rad] envelope (set for the
   non-wrap path; wrap keeps [0,w)). */
static int particle_errors(int strict_radii, float slack) {
    int bad = 0;
    for (int i = 0; i < M.count; i++) {
        const MatP *p = &M.p[i];
        if (!isfinite(p->x) || !isfinite(p->y) || !isfinite(p->vx) ||
            !isfinite(p->vy) || !isfinite(p->mass) || !isfinite(p->inv_mass) ||
            !isfinite(p->rad) || !isfinite(p->charge)) { bad++; continue; }
        if (p->mass <= 0.0f || fabsf(p->mass * p->inv_mass - 1.0f) > 2e-3f) bad++;
        if (p->rad < 0.30f || p->rad > 0.60f) bad++;
        if (p->charge < -1.001f || p->charge > 1.001f) bad++;
        float sp2 = p->vx * p->vx + p->vy * p->vy;
        if (sp2 > VMAX * VMAX + 1.0f) bad++;
        if (p->x < -slack || p->x > (float)M.w + slack ||
            p->y < -slack || p->y > (float)M.h + slack) bad++;
        if (strict_radii &&
            (p->x < p->rad - slack || p->x > (float)M.w - p->rad + slack ||
             p->y < p->rad - slack || p->y > (float)M.h - p->rad + slack)) bad++;
    }
    return bad;
}

/* bond pool / degree-list invariants: every stored index valid, degrees are
   exactly the number of list entries, each bond appears in exactly two
   lists, and every slot index agrees with its bond record. */
static int bond_errors(char *why, size_t n) {
    if (why && n) why[0] = '\0';
    if (M.nbond < 0 || M.nbond > M.bond_cap || M.nbond > MAT_MAXBOND) {
        if (why) snprintf(why, n, "nbond %d outside pool %d", M.nbond, M.bond_cap);
        return 1;
    }
    int err = 0;
    long degsum = 0;
    for (int i = 0; i < M.count; i++) {
        if (M.bdeg[i] > MAT_MAXDEG) {
            if (why && !*why) snprintf(why, n, "degree %d at %d", M.bdeg[i], i);
            err++;
        }
        degsum += M.bdeg[i];
    }
    if (degsum != 2L * (long)M.nbond) {
        if (why && !*why) snprintf(why, n, "degree sum %ld != 2*nbond %d", degsum, M.nbond);
        err++;
    }
    int *occ = (int *)calloc((size_t)(M.nbond > 0 ? M.nbond : 1), sizeof(int));
    for (int id = 0; id < M.nbond; id++) {
        int a = M.bond[id].a, b = M.bond[id].b;
        if (a < 0 || b < 0 || a >= M.count || b >= M.count || a == b) {
            if (why && !*why) snprintf(why, n, "bond %d endpoints %d,%d count %d",
                                       id, a, b, M.count);
            err++;
            continue;
        }
        if (!isfinite(M.bond[id].rest) || M.bond[id].rest <= 0.0f) {
            if (why && !*why) snprintf(why, n, "bond %d rest %.4f", id,
                                       (double)M.bond[id].rest);
            err++;
        }
        if (M.bond[id].pa >= M.bdeg[a] || M.bond[id].pb >= M.bdeg[b]) {
            if (why && !*why) snprintf(why, n, "bond %d slot %d/%d deg %d/%d", id,
                                       M.bond[id].pa, M.bond[id].pb,
                                       M.bdeg[a], M.bdeg[b]);
            err++;
        }
    }
    for (int i = 0; i < M.count; i++) {
        for (int k = 0; k < M.bdeg[i]; k++) {
            int id = M.blist[i * MAT_MAXDEG + k];
            if (id < 0 || id >= M.nbond) {
                if (why && !*why) snprintf(why, n, "blist[%d][%d]=%d", i, k, id);
                err++;
                continue;
            }
            occ[id]++;
            if (M.bond[id].a == i) {
                if (M.bond[id].pa != (uint8_t)k) {
                    if (why && !*why) snprintf(why, n, "slot mismatch bond %d a %d", id, i);
                    err++;
                }
            } else if (M.bond[id].b == i) {
                if (M.bond[id].pb != (uint8_t)k) {
                    if (why && !*why) snprintf(why, n, "slot mismatch bond %d b %d", id, i);
                    err++;
                }
            } else {
                if (why && !*why) snprintf(why, n, "bond %d not on %d", id, i);
                err++;
            }
        }
    }
    for (int id = 0; id < M.nbond; id++) {
        if (occ[id] != 2) {
            if (why && !*why) snprintf(why, n, "bond %d listed %d times", id, occ[id]);
            err++;
        }
    }
    free(occ);
    return err;
}

/* grid: counting-sort offsets monotone, every particle in exactly one cell,
   and every item really belongs to the cell it is stored in. */
static int grid_errors(char *why, size_t n) {
    if (why && n) why[0] = '\0';
    int err = 0;
    if (M.g_off[0] != 0 || M.g_off[NCELLS] != M.count) {
        if (why) snprintf(why, n, "offsets %d..%d count %d", M.g_off[0],
                          M.g_off[NCELLS], M.count);
        return 1;
    }
    for (int c = 0; c < NCELLS; c++) {
        if (M.g_off[c + 1] < M.g_off[c]) { err++; break; }
    }
    unsigned char *seen = (unsigned char *)calloc((size_t)(M.count > 0 ? M.count : 1), 1);
    for (int c = 0; c < NCELLS; c++) {
        for (int k = M.g_off[c]; k < M.g_off[c + 1]; k++) {
            int idx = M.g_items[k];
            if (idx < 0 || idx >= M.count || seen[idx]) {
                if (why && !*why) snprintf(why, n, "bad/duplicate item %d", idx);
                err++;
                continue;
            }
            seen[idx] = 1;
            if (cell_of(M.p[idx].x, M.p[idx].y) != c) {
                if (why && !*why) snprintf(why, n, "item %d in cell %d (belongs %d)",
                                           idx, c, cell_of(M.p[idx].x, M.p[idx].y));
                err++;
            }
        }
    }
    for (int i = 0; i < M.count; i++) if (!seen[i]) err++;
    free(seen);
    return err;
}

/* neighbour sets: engine 3x3 bucket scan (j > i) vs brute force over all
   j > i (no wrap), or all j != i with minimum-image distance (wrap). */
static int grid_neighbour_count(int i, int min_image) {
    const MatP *a = &M.p[i];
    int ci = cell_of(a->x, a->y);
    int cx = ci % GW, cy = ci / GW;
    int x0 = cx >= GRID_SPAN ? cx - GRID_SPAN : 0;
    int x1 = cx + GRID_SPAN < GW ? cx + GRID_SPAN : GW - 1;
    int y0 = cy >= GRID_SPAN ? cy - GRID_SPAN : 0;
    int y1 = cy + GRID_SPAN < GH ? cy + GRID_SPAN : GH - 1;
    int found = 0;
    for (int yy = y0; yy <= y1; yy++)
        for (int xx = x0; xx <= x1; xx++) {
            int cell = yy * GW + xx;
            for (int k = M.g_off[cell]; k < M.g_off[cell + 1]; k++) {
                int j = M.g_items[k];
                if (j == i) continue;
                float dx = M.p[j].x - a->x, dy = M.p[j].y - a->y;
                if (min_image) {
                    dx -= (float)M.w * roundf(dx / (float)M.w);
                    dy -= (float)M.h * roundf(dy / (float)M.h);
                }
                if (dx * dx + dy * dy <= SWEEP_RC2) found++;
            }
        }
    return found;
}

static int brute_neighbour_count(int i, int min_image) {
    const MatP *a = &M.p[i];
    int found = 0;
    for (int j = 0; j < M.count; j++) {
        if (j == i) continue;
        float dx = M.p[j].x - a->x, dy = M.p[j].y - a->y;
        if (min_image) {
            dx -= (float)M.w * roundf(dx / (float)M.w);
            dy -= (float)M.h * roundf(dy / (float)M.h);
        }
        if (dx * dx + dy * dy <= SWEEP_RC2) found++;
    }
    return found;
}

/* ------------------------------------------------------------------ */
/* world helpers                                                      */
/* ------------------------------------------------------------------ */
static void world_setup(int cap, int size, int preset) {
    matter_set_max_particles(cap);
    M.world_preset = preset;
    matter_set_size(size);
}

/* evenly spaced particles at 4-unit pitch: no contacts, no pressure bomb,
   deterministic positions independent of the RNG. */
static void spawn_grid_to(int target) {
    int cols = (M.w - 4) / 4;
    int rows = (M.h - 4) / 4;
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    while (M.count < target) {
        int i = M.count;
        int before = M.count;
        float x = 2.0f + (float)(i % cols) * 4.0f;
        float y = 2.0f + (float)((i / cols) % rows) * 4.0f;
        matter_test_add_particle(x, y, 0.0f, 0.0f, 0.0f);
        if (M.count == before) break;
    }
}

/* two unit-mass test particles at y=300 with the requested x/velocity */
static void two(float x0, float x1, float vx0, float vx1, float vy0, float vy1, float q) {
    matter_test_add_particle(x0, 300.0f, vx0, vy0, q);
    matter_test_add_particle(x1, 300.0f, vx1, vy1, q);
}

static float pair_dx(int a, int b) { return M.p[b].x - M.p[a].x; }

/* ===================================================================== */
/* 1. particle physics                                                   */
/* ===================================================================== */
static void sec_bounds(void) {
    section("particle arrays across every count rung (bounds, mass, grid)");
    static const int sizes[3] = { MAT_SIZE_SMALL, MAT_SIZE_MEDIUM, MAT_SIZE_LARGE };
    static const int wcaps[3] = { 7000, 28000, 64000 };
    int samples = 0;
    float max_speed = 0.0f;
    for (int k = 0; k < 3; k++) {
        matter_set_max_particles(MAT_MAXP);
        M.world_preset = MAT_WORLD_EMPTY;
        matter_set_size(sizes[k]);
        int cap = matter_cap();
        int step = cap <= 8000 ? 250 : (cap <= 30000 ? 2000 : 4000);
        M.heat = 0; M.pressure = 0; M.cohesion = 0; M.charge_str = 0;
        M.gravity = false; M.bonds = false; M.wrap = false; M.freeze = false;
        pcheck(cap == wcaps[k] && matter_configured_particles() == MAT_MAXP,
               "world capacity clamps the live cap",
               F("size %d: cap %d (%d) configured %d", k, cap, wcaps[k],
                 matter_configured_particles()));
        int last = -1;
        for (int target = 0; target <= cap; target += step) {
            int t = target > cap - 1 ? cap : target;
            /* a fresh world per rung: the count sweep checks array state,
               not a long integration with particles spawned into old ones */
            M.world_preset = MAT_WORLD_EMPTY;
            matter_reset(M.seed);
            spawn_grid_to(t);
            if (M.count != t) {
                pcheck(0, "count reached", F("target %d got %d", t, M.count));
                break;
            }
            build_grid();
            int before = particle_errors(0, 1.0f);
            int ge = grid_errors(NULL, 0);
            char why[128] = { 0 };
            int be = bond_errors(why, sizeof(why));
            if (before || ge || be || M.count > M.cap || M.cap > MAT_MAXP) {
                pcheck(0, "state at count", F("count %d badP %d grid %d bonds %d %s",
                                              M.count, before, ge, be, why));
            } else {
                pcheck(1, "state at count", F("count %d cap %d grid ok bonds ok",
                                              M.count, M.cap));
            }
            matter_step();
            build_grid();
            int after = particle_errors(!M.wrap, 1e-3f);
            ge = grid_errors(NULL, 0);
            pcheck(after == 0 && ge == 0 && M.count == t,
                   "step keeps state in bounds", F("count %d bad %d grid %d",
                                                    M.count, after, ge));
            for (int i = 0; i < M.count; i++) {
                float sp = sqrtf(M.p[i].vx * M.p[i].vx + M.p[i].vy * M.p[i].vy);
                if (sp > max_speed) max_speed = sp;
            }
            samples++;
            last = t;
        }
        /* exact cap-1 / cap boundaries (the loop may have stopped short) */
        for (int t = cap - 1; t <= cap; t += 1) {
            if (t <= last) continue;
            M.world_preset = MAT_WORLD_EMPTY;
            matter_reset(M.seed);
            spawn_grid_to(t);
            matter_step();
            build_grid();
            int after = particle_errors(!M.wrap, 1e-3f);
            pcheck(M.count == t && after == 0, "boundary count",
                   F("count %d/%d bad %d cap %d", M.count, t, after, M.cap));
            samples++;
        }
        pcheck(M.count <= MAT_MAXP && M.cap <= MAT_MAXP,
               "arrays sized for the hard ceiling", F("count %d cap %d max %d",
                                                      M.count, M.cap, MAT_MAXP));
        matter_clear_particles();
    }
    pmeasure("count samples", "%d samples, max |v| %.3f (VMAX %.0f)", samples,
             (double)max_speed, (double)VMAX);
    pcheck(max_speed <= VMAX + 1e-3f, "speed never exceeds VMAX",
           F("max %.3f / %.0f", (double)max_speed, (double)VMAX));
}

static void sec_forces(void) {
    section("pair force laws: pressure, cohesion, charge, friction, restitution, mass");

    /* pressure at d=1.5: outside contact, inside the 2-unit pressure range */
    {
        int ok = 1;
        for (int P = 0; P <= 200; P += 50) {
            st_empty_world(MAT_SIZE_SMALL);
            M.pressure = P;
            two(400.0f, 401.5f, 0, 0, 0, 0, 0.0f);
            matter_step();
            float rsum = 0.84f, d = 1.5f, dsub = d - rsum;
            float t = 1.0f - dsub / PRESSURE_RANGE;
            float expect = -1.8f * (float)P * t * 1.0f * DT;
            if (fabsf(M.p[0].vx - expect) > 2e-4f || fabsf(M.p[1].vx + expect) > 2e-4f)
                ok = 0;
            if (P == 100)
                pmeasure("pressure P=100", "vx %.5f (analytic %.5f)",
                         (double)M.p[0].vx, (double)expect);
        }
        pcheck(ok, "pressure repels exactly as its slider says",
               "d=1.5, P=0..200 linear, momentum cancels");
    }
    /* cohesion at d=1.5 */
    {
        int ok = 1;
        for (int C = 0; C <= 200; C += 50) {
            st_empty_world(MAT_SIZE_SMALL);
            M.cohesion = C;
            two(400.0f, 401.5f, 0, 0, 0, 0, 0.0f);
            matter_step();
            float d = 1.5f, dsub = d - 0.84f;
            float ramp = dsub / 1.5f;
            float t = ramp * (1.0f - dsub / COH_RANGE);
            float expect = 2.6f * (float)C * t * 1.0f * DT;
            if (fabsf(M.p[0].vx - expect) > 2e-4f || fabsf(M.p[1].vx + expect) > 2e-4f)
                ok = 0;
            if (C == 100)
                pmeasure("cohesion C=100", "vx %.5f (analytic %.5f)",
                         (double)M.p[0].vx, (double)expect);
        }
        pcheck(ok, "cohesion attracts exactly as its slider says",
               "d=1.5, C=0..200 linear, symmetric");
    }
    /* charge: like repels / opposite attracts, 1/(d^2+0.8) with cutoff */
    {
        int ok = 1;
        for (int Q = 0; Q <= 200; Q += 50) {
            st_empty_world(MAT_SIZE_SMALL);
            M.charge_str = Q;
            matter_test_add_particle(400.0f, 300.0f, 0, 0, 1.0f);
            matter_test_add_particle(401.0f, 300.0f, 0, 0, 1.0f);
            matter_step();
            float d = 1.0f, dsub = d - 0.84f;
            float wnd = 1.0f - d / CHARGE_RC;
            float ramp = dsub * 2.0f; if (ramp > 1.0f) ramp = 1.0f;
            float expect = -1.3f * (float)Q * ramp / (d * d + 0.80f) * wnd * wnd * DT;
            if (fabsf(M.p[0].vx - expect) > 5e-5f) ok = 0;
            float like = M.p[0].vx;
            st_empty_world(MAT_SIZE_SMALL);
            M.charge_str = Q;
            matter_test_add_particle(400.0f, 300.0f, 0, 0, 1.0f);
            matter_test_add_particle(401.0f, 300.0f, 0, 0, -1.0f);
            matter_step();
            if (Q > 0 && !(like < 0.0f && M.p[0].vx > 0.0f &&
                           fabsf(M.p[0].vx + like) < 5e-5f))
                ok = 0;
        }
        pcheck(ok, "charge: like repels, opposite attracts, d^-2 law",
               "Q=0..200 at d=1.0 matches the analytic impulse");
        /* distance scaling at the same Q */
        st_empty_world(MAT_SIZE_SMALL);
        M.charge_str = 100;
        matter_test_add_particle(400.0f, 300.0f, 0, 0, 1.0f);
        matter_test_add_particle(401.8f, 300.0f, 0, 0, 1.0f);
        matter_step();
        float d = 1.8f, dsub = d - 0.84f, wnd = 1.0f - d / CHARGE_RC;
        float ramp = dsub * 2.0f; if (ramp > 1.0f) ramp = 1.0f;
        float expect = -1.3f * 100.0f * ramp / (d * d + 0.80f) * wnd * wnd * DT;
        pcheck(fabsf(M.p[0].vx - expect) < 5e-5f, "charge falls off with distance",
               F("d=1.8 vx %.6f analytic %.6f", (double)M.p[0].vx, (double)expect));
    }
    /* friction: one contact step with pure tangential slip */
    {
        float rel[4];
        int mu[4] = { 0, 25, 50, 100 };
        for (int k = 0; k < 4; k++) {
            st_empty_world(MAT_SIZE_SMALL);
            M.restitution = 0;
            M.friction = mu[k];
            matter_test_add_particle(300.0f, 300.0f, 40.0f, 20.0f, 0);
            matter_test_add_particle(300.6f, 300.0f, -40.0f, -20.0f, 0);
            matter_step();
            rel[k] = M.p[1].vy - M.p[0].vy;
        }
        pcheck(fabsf(rel[0] + 40.0f) < 1e-3f, "friction 0 leaves tangential slip alone",
               F("vy rel %.4f", (double)rel[0]));
        pcheck(rel[3] > -1e-3f && rel[3] < 1e-3f, "friction 100 stops tangential slip",
               F("vy rel %.4f (was -40)", (double)rel[3]));
        pcheck(rel[0] < rel[1] && rel[1] < rel[2] && rel[2] < rel[3],
               "friction strength is monotonic and opposes slip",
               F("%.2f -> %.2f -> %.2f -> %.2f", (double)rel[0], (double)rel[1],
                 (double)rel[2], (double)rel[3]));
    }
    /* restitution: effective coefficient vs impact speed (soft contact) */
    {
        struct { int e; float v; } cases[9] = {
            { 0, 20 }, { 50, 20 }, { 100, 20 },
            { 0, 40 }, { 50, 40 }, { 100, 40 },
            { 0, 60 }, { 50, 60 }, { 100, 60 }
        };
        float cov[3][3];
        int mono = 1, okrange = 1;
        for (int k = 0; k < 9; k++) {
            int ei = cases[k].e / 50, vi = (int)(cases[k].v / 20.0f) - 1;
            st_empty_world(MAT_SIZE_SMALL);
            M.restitution = cases[k].e;
            matter_test_add_particle(300.0f, 300.0f, cases[k].v, 0, 0);
            matter_test_add_particle(320.0f, 300.0f, -cases[k].v, 0, 0);
            float denom = 2.0f * cases[k].v, out = 0.0f;
            float p0 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
            float mind = 1e9f;
            for (int i = 0; i < 400; i++) {
                matter_step();
                float d = M.p[1].x - M.p[0].x;
                if (d < mind) mind = d;
                float r = M.p[1].vx - M.p[0].vx;
                if (r > 0.0f && i > 1) { out = r; break; }
            }
            if (out <= 0.0f)
                pmeasure("COV miss", "k %d e %d v %.0f count %d mind %.3f "
                         "pos %.1f/%.1f vx %.2f/%.2f", k, cases[k].e, (double)cases[k].v,
                         M.count, (double)mind, (double)M.p[0].x, (double)M.p[1].x,
                         (double)M.p[0].vx, (double)M.p[1].vx);
            cov[ei][vi] = denom > 1e-6f ? out / denom : 0.0f;
            float p1 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
            if (fabsf(p1 - p0) > 2e-4f * fmaxf(1.0f, fabsf(p0))) okrange = 0;
        }
        for (int v = 0; v < 3; v++)
            if (!(cov[0][v] < cov[1][v] && cov[1][v] < cov[2][v])) mono = 0;
        pmeasure("effective restitution (COV)",
                 "impact 40: %.3f/%.3f/%.3f  impact 80: %.3f/%.3f/%.3f  impact 120: %.3f/%.3f/%.3f",
                 (double)cov[0][0], (double)cov[1][0], (double)cov[2][0],
                 (double)cov[0][1], (double)cov[1][1], (double)cov[2][1],
                 (double)cov[0][2], (double)cov[1][2], (double)cov[2][2]);
        pcheck(mono, "restitution order e=0 < e=50 < e=100 at every impact",
               "measured above");
        pcheck(okrange, "collision momentum conserved at every restitution", "");
        pcheck(cov[2][0] > 0.55f && cov[2][2] > 0.55f && cov[0][2] < 0.25f,
               "restitution span is sane (0 low, 100 high)", "");
        pnote("restitution is a soft-contact coefficient",
              "nominal 100%% returns %.0f%% at a 120 u/s impact (penalty spring absorbs the rest)",
              100.0 * (double)cov[2][2]);
    }
    /* mass scaling */
    {
        st_empty_world(MAT_SIZE_SMALL);
        matter_test_add_particle(400.0f, 300.0f, 0, 0, 0);
        matter_test_add_particle(410.0f, 300.0f, 0, 0, 0);
        float m0 = M.p[0].mass;
        M.mass_scale = 200;
        matter_step();
        pcheck(fabsf(M.p[0].mass - m0 * 2.0f) < 1e-5f &&
               fabsf(M.p[0].inv_mass - 0.5f / m0) < 1e-5f,
               "MASS SCALE doubles live mass and inverse",
               F("%.3f -> %.3f inv %.3f", (double)m0, (double)M.p[0].mass,
                 (double)M.p[0].inv_mass));
        M.mass_scale = 50;
        matter_step();
        pcheck(fabsf(M.p[0].mass - m0 * 0.5f) < 1e-5f,
               "MASS SCALE is a live ratio, not a respawn",
               F("m %.3f (from %.3f at scale 100)", (double)M.p[0].mass, (double)m0));
        /* unequal masses: momentum + elastic relative speed (within VMAX) */
        st_empty_world(MAT_SIZE_SMALL);
        M.mass_scale = 100; M.mass_scale_cur = 100;
        M.restitution = 100;
        two(300.0f, 400.0f, 40, -40, 0, 0, 0);
        M.p[0].mass = 1.0f; M.p[0].inv_mass = 1.0f;
        M.p[1].mass = 3.0f; M.p[1].inv_mass = 1.0f / 3.0f;
        float p0 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
        float r0 = M.p[1].vx - M.p[0].vx;
        for (int i = 0; i < 80; i++) matter_step();
        float p1 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
        float r1 = M.p[1].vx - M.p[0].vx;
        pcheck(fabsf(p1 - p0) < 1e-3f * fmaxf(1.0f, fabsf(p0)),
               "unequal masses conserve momentum", F("p %.3f -> %.3f", (double)p0,
                                                    (double)p1));
        pcheck(r1 > 0.45f * -r0 && r1 < -r0,
               "elastic unequal-mass collision separates (soft-contact COV)",
               F("rel %.1f -> %.1f (mass 1 vs 3)", (double)r0, (double)r1));
    }
    /* speed clamp and stability envelope */
    {
        st_empty_world(MAT_SIZE_SMALL);
        matter_test_add_particle(200.0f, 300.0f, 500.0f, 0, 0);
        matter_step();
        float sp = sqrtf(M.p[0].vx * M.p[0].vx + M.p[0].vy * M.p[0].vy);
        pcheck(sp <= VMAX + 1e-3f && sp > 0.99f * VMAX,
               "integrator clamps a 500 u/s spawn to VMAX",
               F("speed %.2f / %.0f", (double)sp, (double)VMAX));
        /* 120 u/s particle vs a painted 2-unit wall strip */
        st_empty_world(MAT_SIZE_SMALL);
        for (int y = 40; y <= 248; y += 2) matter_paint_wall(256.0f, (float)y, 2.0f);
        matter_test_add_particle(200.0f, 150.0f, 120.0f, 0, 0);
        for (int i = 0; i < 30; i++) matter_step();
        pcheck(M.p[0].x < 256.0f && M.p[0].vx < 0.0f,
               "fast particle cannot tunnel through wall paint",
               F("x %.2f vx %.2f", (double)M.p[0].x, (double)M.p[0].vx));
        /* control: no wall, same particle crosses */
        st_empty_world(MAT_SIZE_SMALL);
        matter_test_add_particle(200.0f, 150.0f, 120.0f, 0, 0);
        for (int i = 0; i < 35; i++) matter_step();
        pcheck(M.p[0].x > 256.0f, "control particle crosses where there is no wall",
               F("x %.2f", (double)M.p[0].x));
        /* the thermostat must not exceed the integrator's VMAX envelope */
        st_empty_world(MAT_SIZE_SMALL);
        M.heat = 200;
        for (int i = 0; i < 100; i++)
            matter_test_add_particle(150.0f + (float)(i % 10) * 8.0f,
                                     100.0f + (float)(i / 10) * 8.0f, 1.0f, 0, 0);
        matter_test_add_particle(420.0f, 150.0f, VMAX, 0, 0);
        int fast = M.count - 1;
        matter_step();
        float fsp = sqrtf(M.p[fast].vx * M.p[fast].vx + M.p[fast].vy * M.p[fast].vy);
        pcheck(fsp <= VMAX + 1e-3f,
               "thermal rescale cannot push a VMAX particle past VMAX",
               F("speed %.2f / %.0f", (double)fsp, (double)VMAX));
    }
    /* colour table and brush reach: UI invariants that live in matter.c */
    {
        int bad = 0;
        for (int i = 0; i < MATP_COUNT; i++) {
            Color c = PARAM_COLORS[i];
            if (c.a != 255 || (c.r + c.g + c.b) == 0) bad++;
        }
        pcheck(bad == 0 && matter_param_count() == MATP_COUNT,
               "all 12 PHYSICS rows have an opaque, visible colour",
               F("%d rows, %d bad colours", matter_param_count(), bad));
        M.brush = 1;
        pcheck(brush_reach_world(true, false) == 2.0f &&
               brush_reach_world(false, true) == 4.0f,
               "brush ring reach matches the input radii at brush 1",
               F("wall %.1f erase %.1f", (double)brush_reach_world(true, false),
                 (double)brush_reach_world(false, true)));
        M.brush = 8;
        pcheck(brush_reach_world(true, false) == 16.0f &&
               brush_reach_world(false, true) == 16.0f,
               "brush ring reach matches the input radii at brush 8", "");
        M.brush = 64;
        pcheck(brush_reach_world(true, false) == 128.0f &&
               brush_reach_world(false, true) == 128.0f,
               "brush ring reach matches the input radii at brush 64", "");
        M.brush = 8;
    }
    /* long, hot CLOT run: no NaN, no escape, count/cap stable */
    {
        world_setup(12000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT);
        M.heat = 120; M.charge_str = 120; M.pressure = 90; M.cohesion = 90;
        M.friction = 40; M.restitution = 70;
        matter_reset(M.seed);
        int n0 = M.count;
        int bad = 0;
        float maxsp = 0.0f;
        for (int i = 0; i < 600; i++) {
            matter_step();
            if ((i % 50) == 0) {
                build_grid();
                bad += particle_errors(!M.wrap, 1e-3f);
                bad += grid_errors(NULL, 0);
            }
            for (int j = 0; j < M.count; j += 37) {
                float sp = sqrtf(M.p[j].vx * M.p[j].vx + M.p[j].vy * M.p[j].vy);
                if (sp > maxsp) maxsp = sp;
            }
        }
        matter_stats_tick(0.25f);
        pcheck(bad == 0 && M.count == n0 && M.cap == 12000,
               "12k hot CLOT 600 steps: finite, bounded, stable",
               F("bad %d count %d/%d max|v| %.1f phase %d", bad, M.count, n0,
                 (double)maxsp, M.phase));
        pcheck(maxsp <= VMAX + 1e-3f, "long run stays inside the VMAX envelope",
               F("max %.2f", (double)maxsp));
    }
}

/* ===================================================================== */
/* 2. spatial grid                                                       */
/* ===================================================================== */
static void sec_grid(void) {
    section("spatial grid: one cell per particle, neighbours equal brute force, wrap");
    static const int sizes[3] = { MAT_SIZE_SMALL, MAT_SIZE_MEDIUM, MAT_SIZE_LARGE };
    for (int k = 0; k < 3; k++) {
        world_setup(12000, sizes[k], MAT_WORLD_EMPTY);
        int n = k == 0 ? 700 : (k == 1 ? 2500 : 6000);
        for (int i = 0; i < n; i++) {
            float x = 3.0f + (float)((i * 37) % (M.w - 6));
            float y = 3.0f + (float)((i * 71) % (M.h - 6));
            matter_test_add_particle(x, y, 0, 0, 0);
        }
        build_grid();
        char why[160] = { 0 };
        int ge = grid_errors(why, sizeof(why));
        pcheck(ge == 0, "grid: counting-sort offsets and cell membership",
               F("size %d count %d %s", k, M.count, why));
        int mismatch = 0;
        for (int i = 0; i < M.count; i++) {
            int g = grid_neighbour_count(i, 0);
            int b = brute_neighbour_count(i, 0);
            if (g != b) mismatch++;
        }
        pcheck(mismatch == 0, "3x3 neighbour query equals brute force",
               F("size %d count %d mismatches %d", k, M.count, mismatch));
        /* sample at a large count */
        if (k == 2) {
            int bad = 0;
            for (int i = 0; i < M.count; i += 61)
                if (grid_neighbour_count(i, 0) != brute_neighbour_count(i, 0)) bad++;
            pcheck(bad == 0, "large-world neighbour sample matches brute force",
                   F("6000 particles, every 61st, mismatches %d", bad));
        }
    }
    /* wrap: positions wrap, forces do not cross the seam (documented) */
    st_empty_world(MAT_SIZE_SMALL);
    M.wrap = true;
    matter_test_add_particle(1.0f, 144.0f, 0, 0, 0);
    matter_test_add_particle(511.0f, 144.0f, 0, 0, 0);
    build_grid();
    int seam_grid = grid_neighbour_count(0, 0);
    int seam_brute = brute_neighbour_count(0, 1);
    pmeasure("wrap seam neighbours", "grid 3x3 %d, torus brute force %d (distance 2)",
             seam_grid, seam_brute);
    pcheck(seam_grid == 0 && seam_brute == 1,
           "WRAP is positional only: seam neighbours are not found", "");
    pnote("WRAP force periodicity",
          "pair/bond forces do not cross the seam (grid scan is clamped, not periodic); "
          "fixing it rewrites the hot neighbour pass and bond/stats paths, so it is "
          "documented rather than changed in this pass");
    /* positions stay wrapped */
    st_empty_world(MAT_SIZE_SMALL);
    M.wrap = true;
    matter_test_add_particle(2.0f, 144.0f, -120.0f, 0, 0);
    int outside = 0;
    for (int i = 0; i < 120; i++) {
        matter_step();
        if (M.p[0].x < 0.0f || M.p[0].x >= (float)M.w) outside++;
    }
    pcheck(outside == 0, "wrap keeps positions inside [0,w)",
           F("violations %d final x %.2f", outside, (double)M.p[0].x));
}

/* ===================================================================== */
/* 3. bonds / springs                                                    */
/* ===================================================================== */
static void sec_bonds(void) {
    section("bonds: creation rules, degree/pool bounds, breakage, tail drop, invariants");
    world_setup(20000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT);
    M.bonds = true;
    matter_weld_bonds();
    int nb = M.nbond;
    pcheck(nb > 0 && nb <= MAT_MAXBOND, "weld fills the bond pool",
           F("%d bonds, pool %d (4x %d)", nb, MAT_MAXBOND, MAT_MAXP));
    int maxdeg = 0, badrest = 0, baddist = 0, dup = 0;
    for (int id = 0; id < M.nbond; id++) {
        int a = M.bond[id].a, b = M.bond[id].b;
        float dx = M.p[b].x - M.p[a].x, dy = M.p[b].y - M.p[a].y;
        float d = sqrtf(dx * dx + dy * dy);
        if (!(M.bond[id].rest >= 0.28f && M.bond[id].rest <= BOND_RC + 1e-3f)) badrest++;
        if (d > BOND_RC + 1e-2f) baddist++;
        for (int k = 0; k < M.bdeg[a]; k++) {
            int id2 = M.blist[a * MAT_MAXDEG + k];
            if (id2 != id && (M.bond[id2].a == b || M.bond[id2].b == b)) dup++;
        }
    }
    for (int i = 0; i < M.count; i++) if (M.bdeg[i] > maxdeg) maxdeg = M.bdeg[i];
    pcheck(maxdeg <= MAT_MAXDEG, "no particle exceeds 4 bonds", F("max degree %d", maxdeg));
    pcheck(badrest == 0, "welded rest lengths stay in [contact+0.28, BOND_RC]",
           F("%d bad", badrest));
    pcheck(baddist == 0, "weld only bonds neighbours within BOND_RC",
           F("%d bad, BOND_RC %.2f", baddist, (double)BOND_RC));
    pcheck(dup == 0, "weld never duplicates a pair", F("%d duplicates", dup));
    char why[192] = { 0 };
    pcheck(bond_errors(why, sizeof(why)) == 0, "bond pool/degree/list invariants after weld",
           why);

    /* degree cap: a fifth bond on one particle is refused */
    {
        st_empty_world(MAT_SIZE_SMALL);
        for (int i = 0; i < 6; i++) matter_test_add_particle(200.0f + (float)i * 3.0f,
                                                             200.0f, 0, 0, 0);
        M.bonds = true;
        int made = 0;
        for (int i = 1; i <= 4; i++) {
            int b4 = M.nbond;
            matter_test_bond_pair(0, i, 1.0f);
            if (M.nbond > b4) made++;
        }
        int before = M.nbond;
        matter_test_bond_pair(0, 5, 1.0f);
        pcheck(M.nbond == before && made == 4,
               "bond_add refuses a fifth bond on one particle",
               F("4 made, fifth nbond %d (before %d)", M.nbond, before));
    }
    /* breakage: overstretch and overcompression */
    {
        st_empty_world(MAT_SIZE_SMALL);
        M.bonds = true;
        matter_test_add_particle(300.0f, 300.0f, 0, 0, 0);
        matter_test_add_particle(304.0f, 300.0f, 0, 0, 0);
        matter_test_bond_pair(0, 1, 1.5f);
        for (int i = 0; i < 3; i++) matter_step();
        float rest = M.bond[0].rest;
        M.p[0].x = 250.0f; M.p[1].x = 250.0f + rest * 4.0f + 5.0f;
        M.p[0].vx = M.p[1].vx = 0;
        matter_step();
        pcheck(M.nbond == 0, "overstretched bond snaps exactly once",
               F("d %.2f rest %.2f -> nbond %d",
                 (double)(M.p[1].x - M.p[0].x), (double)rest, M.nbond));
        st_empty_world(MAT_SIZE_SMALL);
        M.bonds = true;
        matter_test_add_particle(300.0f, 300.0f, 0, 0, 0);
        matter_test_add_particle(300.1f, 300.0f, 0, 0, 0);
        matter_test_bond_pair(0, 1, 2.0f);   /* d = 0.1 << 0.18 * rest */
        for (int i = 0; i < 4; i++) matter_step();
        pcheck(M.nbond == 0, "overcompressed bond snaps", F("nbond %d", M.nbond));
    }
    /* tail drop when the live cap shrinks (bonds + degree table) */
    {
        world_setup(MAT_MAXP, MAT_SIZE_LARGE, MAT_WORLD_CLOT);
        M.bonds = true;
        matter_weld_bonds();
        int high = M.nbond, highcount = M.count;
        matter_set_max_particles(MAT_CAP_LADDER[0]);   /* 3000 */
        char why2[192] = { 0 };
        int be = bond_errors(why2, sizeof(why2));
        int dangling = 0;
        for (int id = 0; id < M.nbond; id++)
            if (M.bond[id].a >= M.count || M.bond[id].b >= M.count) dangling++;
        pcheck(M.count == MAT_CAP_LADDER[0] && M.cap == MAT_CAP_LADDER[0],
               "lowering the cap clamps the live count",
               F("%d -> %d (cap %d)", highcount, M.count, M.cap));
        pcheck(dangling == 0 && be == 0,
               "cap shrink drops tail bonds, no dangling index",
               F("%d -> %d bonds, errors %d %s", high, M.nbond, be, why2));
        /* erase part of the remaining particles: every bond stays valid */
        int before_erase = M.count;
        matter_erase_at(768.0f, 432.0f, 50.0f);
        be = bond_errors(why2, sizeof(why2));
        pcheck(be == 0 && M.count > 0 && M.count < before_erase,
               "erase removes particles and their bonds cleanly",
               F("count %d -> %d bonds %d %s", before_erase, M.count, M.nbond, why2));
        /* world change re-clamps safely */
        matter_set_max_particles(20000);
        matter_set_size(MAT_SIZE_SMALL);
        be = bond_errors(why2, sizeof(why2));
        pcheck(be == 0 && M.count <= matter_cap(),
               "world change re-clamps the bonded world safely",
               F("count %d cap %d bonds %d %s", M.count, M.cap, M.nbond, why2));
        M.bonds = false;
    }
    /* spring pulls to rest length and keeps momentum */
    {
        st_empty_world(MAT_SIZE_SMALL);
        M.bonds = true;
        matter_test_add_particle(500.0f, 300.0f, 0, 0, 0);
        matter_test_add_particle(504.0f, 300.0f, 0, 0, 0);
        matter_test_bond_pair(0, 1, 1.5f);
        float px0 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
        for (int i = 0; i < 8; i++) matter_step();
        float px1 = M.p[0].mass * M.p[0].vx + M.p[1].mass * M.p[1].vx;
        float d = fabsf(pair_dx(0, 1));
        pcheck(d < 3.6f && fabsf(px1 - px0) < 1e-3f,
               "spring pulls toward rest length and conserves momentum",
               F("d 4.0 -> %.2f, dp %.5f", (double)d, (double)(px1 - px0)));
        for (int i = 0; i < 400; i++) matter_step();
        pcheck(M.nbond == 1, "bond survives 400 steps of normal spring motion",
               F("d %.2f", (double)fabsf(pair_dx(0, 1))));
        M.bonds = false;
    }
}

/* ===================================================================== */
/* 4. thermal / phase                                                    */
/* ===================================================================== */
static void make_particles(int n) {
    for (int i = 0; i < n; i++)
        matter_test_add_particle(20.0f + (float)(i % 20) * 20.0f,
                                 20.0f + (float)(i / 20) * 20.0f, 0, 0, 0);
}

/* a 3-regular graph on n (even) vertices: ring + opposite matching */
static int bond_regular3(int n) {
    int made = 0;
    for (int i = 0; i < n; i++) {
        int b4 = M.nbond;
        matter_test_bond_pair(i, (i + 1) % n, 2.0f);
        if (M.nbond > b4) made++;
    }
    for (int i = 0; i < n / 2; i++) {
        int b4 = M.nbond;
        matter_test_bond_pair(i, i + n / 2, 2.0f);
        if (M.nbond > b4) made++;
    }
    return made;
}

static int phase_expected(float cryst, float coord) {
    if (cryst > 0.55f) return 3;
    if (cryst > 0.22f) return 2;
    if (coord > 0.35f) return 1;
    return 0;
}

static void force_stats_tick(void) {
    for (int i = 0; i < 3; i++) matter_stats_tick(0.25f);
}

static void sec_phase(void) {
    section("thermal/phase: order parameters, thresholds, no hysteresis, EXACT vs FAST");
    /* definitions: crystallinity = fraction deg>=3, coordination = mean deg */
    {
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        bond_regular3(24);                 /* 24 x degree 3 */
        force_stats_tick();
        float exp_c = 0.24f, exp_k = 0.72f;
        pcheck(fabsf(M.crystallinity - exp_c) < 1e-6f &&
               fabsf(M.mean_coord - exp_k) < 1e-6f,
               "crystallinity/coordination definitions",
               F("cryst %.3f (exp %.2f) coord %.3f (exp %.2f)",
                 (double)M.crystallinity, (double)exp_c,
                 (double)M.mean_coord, (double)exp_k));
    }
    /* thresholds: 22% liquid, 24% gel, 54% gel, 56% solid, no bonds gas */
    struct { int n3; int phase; } tc[4] = { { 22, 1 }, { 24, 2 }, { 54, 2 }, { 56, 3 } };
    for (int k = 0; k < 4; k++) {
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        bond_regular3(tc[k].n3);
        force_stats_tick();
        int exp = phase_expected((float)tc[k].n3 / 100.0f,
                                 (float)(tc[k].n3 * 3) / 100.0f);
        pcheck(M.phase == exp && M.phase == tc[k].phase,
               "phase threshold",
               F("%d%% deg3: cryst %.2f coord %.2f -> phase %d (exp %d)",
                 tc[k].n3, (double)M.crystallinity, (double)M.mean_coord,
                 M.phase, tc[k].phase));
    }
    {
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        for (int i = 0; i < 100; i += 2) matter_test_bond_pair(i, i + 1, 2.0f);
        force_stats_tick();
        pcheck(M.phase == 1 && fabsf(M.crystallinity) < 1e-6f &&
               fabsf(M.mean_coord - 1.0f) < 1e-6f,
               "no deg-3 bonds but coord 1.0 -> LIQUID",
               F("cryst %.2f coord %.2f phase %d", (double)M.crystallinity,
                 (double)M.mean_coord, M.phase));
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        force_stats_tick();
        pcheck(M.phase == 0 && M.crystallinity == 0.0f && M.mean_coord == 0.0f,
               "unbonded world -> GAS", F("phase %d", M.phase));
    }
    /* no hysteresis: remove one edge -> immediate GEL, restore -> SOLID */
    {
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        bond_regular3(56);
        force_stats_tick();
        int solid = M.phase;
        int ea = M.bond[0].a, eb = M.bond[0].b;
        float erest = M.bond[0].rest;
        bond_remove(0);                    /* two endpoints drop to deg 2 */
        force_stats_tick();
        int gel = M.phase;
        matter_test_bond_pair(ea, eb, erest);
        force_stats_tick();
        pcheck(solid == 3 && gel == 2 && M.phase == 3,
               "phase switches on the threshold with no hysteresis band",
               F("solid %d -> remove edge -> %d -> restore -> %d", solid, gel, M.phase));
    }
    /* temperature from kinetic energy: mean speed set point 0.2 * heat */
    {
        for (int h = 0; h <= 200; h += 100) {
            st_empty_world(MAT_SIZE_SMALL);
            M.heat = h;
            for (int i = 0; i < 300; i++)
                matter_test_add_particle(200.0f + (float)(i % 20) * 5.0f,
                                         150.0f + (float)(i / 20) * 5.0f, 0, 0, 0);
            for (int i = 0; i < 1500; i++) matter_step();
            double sv = 0.0, sv2 = 0.0;
            for (int i = 0; i < M.count; i++) {
                double v2 = (double)M.p[i].vx * M.p[i].vx + (double)M.p[i].vy * M.p[i].vy;
                sv += sqrt(v2); sv2 += v2;
            }
            float mean = (float)(sv / M.count), rms = (float)sqrt(sv2 / M.count);
            float target = 0.2f * (float)h;
            pcheck(fabsf(mean - target) <= fmaxf(1.5f, target * 0.10f),
                   "thermal set point tracks heat",
                   F("heat %d mean %.2f rms %.2f (target %.1f)", h, (double)mean,
                     (double)rms, (double)target));
            pmeasure(F("thermal %d", h), "mean %.2f rms %.2f kinetic-T %.2f",
                     (double)mean, (double)rms, (double)(0.5f * rms * rms));
        }
    }
    /* reset must drop the previous sample's order parameters */
    {
        st_empty_world(MAT_SIZE_MEDIUM);
        make_particles(100);
        M.bonds = true;
        bond_regular3(56);
        force_stats_tick();
        float old_c = M.crystallinity;
        int old_phase = M.phase;
        M.world_preset = MAT_WORLD_EMPTY;
        matter_reset(4242u);
        pcheck(old_c > 0.5f && old_phase == 3 && M.crystallinity == 0.0f &&
               M.mean_coord == 0.0f && M.phase == 0 && M.avg_bond_strain == 0.0f &&
               M.avg_speed == 0.0f,
               "reset/clear drops the previous phase statistics",
               F("%.2f/SOLID -> %.2f/phase %d", (double)old_c, (double)M.crystallinity,
                 M.phase));
    }
    /* EXACT vs FAST: determinism, drift bounds from the earlier report */
    {
        /* the accuracy protocol must start from the default knobs, like the
           shipped --accuracytest (earlier sections change heat/friction) */
        params_defaults();
        matter_set_max_particles(20000);
        matter_set_size(MAT_SIZE_MEDIUM);
        M.bonds = false;
        AccStat ex1, ex2, fa1, fa2;
        acc_case(MAT_ACC_EXACT, 1, 1000, &ex1);
        acc_case(MAT_ACC_EXACT, 1, 1000, &ex2);
        acc_case(MAT_ACC_FAST, 1, 1000, &fa1);
        acc_case(MAT_ACC_FAST, 1, 1000, &fa2);
        pcheck(ex1.hash == ex2.hash && ex1.mean_speed == ex2.mean_speed,
               "EXACT is bit-identical run to run", F("hash %016llx",
               (unsigned long long)ex1.hash));
        pcheck(fa1.hash == fa2.hash && fa1.mean_speed == fa2.mean_speed,
               "FAST is deterministic run to run (same binary)",
               F("hash %016llx", (unsigned long long)fa1.hash));
        pcheck(ex1.hash != fa1.hash, "FAST hash is expected to differ from EXACT", "");
        double ds = 100.0 * ((double)fa1.mean_speed - (double)ex1.mean_speed) /
                    (double)ex1.mean_speed;
        double dc = 100.0 * ((double)fa1.cryst - (double)ex1.cryst) /
                    ((double)ex1.cryst > 1e-9 ? (double)ex1.cryst : 1.0);
        double dk = 100.0 * ((double)fa1.coord - (double)ex1.coord) /
                    ((double)ex1.coord > 1e-9 ? (double)ex1.coord : 1.0);
        double db = 100.0 * (double)(fa1.bonds - ex1.bonds) /
                    (double)(ex1.bonds ? ex1.bonds : 1);
        double dst = 100.0 * ((double)fa1.strain - (double)ex1.strain) /
                     ((double)ex1.strain > 1e-9 ? (double)ex1.strain : 1.0);
        pmeasure("EXACT/FAST drift 1000 steps",
                 "speed %+.3f%% cryst %+.3f%% coord %+.3f%% bonds %+.3f%% strain %+.3f%%",
                 ds, dc, dk, db, dst);
        pcheck(fabs(ds) <= 2.0 && fabs(dc) <= 1.0 && fabs(dk) <= 1.0 &&
               fabs(db) <= 1.0 && fabs(dst) <= 15.0 && ex1.phase == fa1.phase,
               "FAST drift stays inside the earlier report's bounds", "");
        matter_set_accuracy(MAT_ACC_EXACT);
    }
}

/* ===================================================================== */
/* 5. world presets, sizes, capacity ladder                              */
/* ===================================================================== */
static int preset_expected(int size, int preset, int cap) {
    int target = (int)(12000.0f * ((float)M.w * (float)M.h) / (1024.0f * 576.0f) + 0.5f);
    if (size == MAT_SIZE_LARGE && cap > target) target = cap;
    int lo = 1200;
    if (lo > cap) lo = cap;
    if (target < lo) target = lo;
    if (target > cap) target = cap;
    if (preset == MAT_WORLD_RAIN) return target * 3 / 4;
    if (preset == MAT_WORLD_RING) return target * 2 / 3;
    if (preset == MAT_WORLD_EMPTY) return 0;
    return target;
}

static void sec_worlds(void) {
    section("worlds/sizes: capacities at every rung, preset fills, safe re-clamps, save bound");
    pcheck(matter_world_capacity_for_size(0) == 7000 &&
           matter_world_capacity_for_size(1) == 28000 &&
           matter_world_capacity_for_size(2) == 64000,
           "documented density capacities 7k / 28k / 64k", "");
    pcheck(matter_world_capacity(0, 0) == MAT_CAP_MIN, "degenerate capacity clamps to 3k",
           F("%d", matter_world_capacity(0, 0)));

    /* every ladder rung in every world */
    int all_ok = 1;
    for (int s = 0; s < 3; s++) {
        for (int r = 0; r < MAT_CAP_LADDER_N; r++) {
            int rung = MAT_CAP_LADDER[r];
            world_setup(rung, s, MAT_WORLD_EMPTY);
            int exp = rung < matter_world_capacity_for_size(s) ? rung
                                                              : matter_world_capacity_for_size(s);
            if (matter_cap() != exp || matter_configured_particles() != rung) all_ok = 0;
        }
    }
    pcheck(all_ok, "all 10 cap rungs apply in SMALL/MEDIUM/LARGE", "configured kept, live clamped");

    /* presets at the default 20k cap */
    int fills_ok = 1, counts_bad = 0;
    for (int s = 0; s < 3; s++) {
        for (int p = 0; p < MAT_WORLD_COUNT; p++) {
            world_setup(20000, s, p);
            int exp = preset_expected(s, p, 20000);
            if (M.count != exp) { fills_ok = 0; counts_bad++; }
        }
    }
    pcheck(fills_ok, "every size x preset produces its documented fill",
           F("12 combinations, %d mismatches", counts_bad));

    /* the same in LARGE at a 40k cap (fill-to-cap) */
    world_setup(40000, MAT_SIZE_LARGE, MAT_WORLD_CLOT);
    pcheck(M.count == 40000 && M.cap == 40000, "LARGE fills 40 000 at a 40k cap",
           F("%d particles", M.count));
    world_setup(40000, MAT_SIZE_LARGE, MAT_WORLD_RAIN);
    pcheck(M.count == 30000, "LARGE RAIN fills 3/4 of the cap", F("%d", M.count));
    world_setup(40000, MAT_SIZE_LARGE, MAT_WORLD_RING);
    pcheck(M.count == 26666, "LARGE RING fills 2/3 of the cap", F("%d", M.count));

    /* 64k ceiling: fill, stay finite, saved count <= capacity */
    world_setup(64000, MAT_SIZE_LARGE, MAT_WORLD_CLOT);
    int n64 = M.count;
    int bad64 = particle_errors(0, 1.0f);
    for (int i = 0; i < 2; i++) matter_step();
    bad64 += particle_errors(!M.wrap, 1e-3f);
    pcheck(n64 == 64000 && M.cap == 64000 && bad64 == 0,
           "64 000-particle LARGE world fills and steps finite",
           F("%d particles, cap %d, bad %d", n64, M.cap, bad64));
    {
        bool saved = matter_save("tests/probe_64k.prim");
        SaveHdr h;
        FILE *f = fopen("tests/probe_64k.prim", "rb");
        bool hdr = f && fread(&h, sizeof(h), 1, f) == 1;
        if (f) fclose(f);
        pcheck(saved && hdr && h.magic == 0x4D415432u && h.count == 64000 &&
               h.count <= (uint32_t)matter_world_capacity(h.w, h.h),
               "64k save header count never exceeds the file's world capacity",
               F("count %u wcap %d", hdr ? h.count : 0,
                 hdr ? matter_world_capacity(h.w, h.h) : 0));
        remove("tests/probe_64k.prim");
    }

    /* every preset x size round trip stays in bounds and saves within capacity */
    {
        int bad = 0, overcap = 0;
        for (int s = 0; s < 3; s++) {
            for (int p = 0; p < MAT_WORLD_COUNT; p++) {
                world_setup(20000, s, p);
                matter_step();
                build_grid();
                bad += particle_errors(!M.wrap, 1e-3f);
                bad += grid_errors(NULL, 0);
                const char *path = "tests/probe_fill.prim";
                if (matter_save(path)) {
                    SaveHdr h;
                    FILE *f = fopen(path, "rb");
                    if (f && fread(&h, sizeof(h), 1, f) == 1) {
                        if (h.count > (uint32_t)matter_world_capacity(h.w, h.h) ||
                            h.count != (uint32_t)M.count) overcap++;
                    } else overcap++;
                    if (f) fclose(f);
                    remove(path);
                } else overcap++;
            }
        }
        pcheck(bad == 0 && overcap == 0, "all 12 world combos stay in bounds and save honestly",
               F("bad %d, save violations %d", bad, overcap));
    }

    /* live cap clamps counts and bonds when it shrinks, re-clamps on world change */
    {
        world_setup(20000, MAT_SIZE_LARGE, MAT_WORLD_CLOT);
        M.bonds = true;
        matter_weld_bonds();
        matter_set_max_particles(3000);
        char why[192] = { 0 };
        int be = bond_errors(why, sizeof(why));
        pcheck(M.count == 3000 && M.cap == 3000 && be == 0,
               "20k bonded LARGE -> 3k cap: count/bonds clamp safely",
               F("count %d bonds %d %s", M.count, M.nbond, why));
        matter_set_max_particles(45000);
        matter_set_size(MAT_SIZE_SMALL);
        pcheck(matter_configured_particles() == 45000 && matter_cap() == 7000,
               "configured cap survives a smaller world", F("cfg %d live %d",
               matter_configured_particles(), matter_cap()));
        matter_set_size(MAT_SIZE_LARGE);
        pcheck(matter_cap() == 45000, "LARGE restores the configured cap",
               F("live %d", matter_cap()));
        matter_set_size(MAT_SIZE_MEDIUM);
        pcheck(matter_cap() == 28000, "MEDIUM limits the configured cap",
               F("live %d", matter_cap()));
        M.bonds = false;
    }

    /* warning levels at the exact 1.25x / 1.5x boundaries */
    {
        int rec = matter_recommend_particles();
        int w125 = (5 * rec) / 4;       /* level 0 at or below 1.25x */
        int w150 = (3 * rec) / 2;       /* level 1 at or below 1.5x */
        matter_set_max_particles(w125);
        int l125 = matter_cap_warning_level();
        matter_set_max_particles(w125 + 1);
        int l125b = matter_cap_warning_level();
        matter_set_max_particles(w150);
        int l150 = matter_cap_warning_level();
        matter_set_max_particles(w150 + 1);
        int l150b = matter_cap_warning_level();
        pcheck(l125 == 0 && l125b >= 1 && l150 == 1 && l150b == 2,
               "cap warning levels switch just above 1.25x / 1.5x",
               F("rec %d: %d@%d, %d@%d, %d@%d, %d@%d", rec, l125, w125, l125b,
                 w125 + 1, l150, w150, l150b, w150 + 1));
        matter_set_max_particles(20000);
        matter_set_size(MAT_SIZE_MEDIUM);
    }
}

/* ===================================================================== */
/* 6. save / load                                                        */
/* ===================================================================== */
static int save_roundtrip_case(int cap, int size, const char *path, int paint_wall) {
    world_setup(cap, size, MAT_WORLD_CLOT);
    M.heat = 37; M.charge_str = 51; M.pressure = 33; M.cohesion = 44;
    M.restitution = 61; M.friction = 17; M.emit_speed = 77; M.pglow = 12;
    M.timescale = 143; M.gravity = true; M.bounce = true; M.wrap = false;
    M.style = MAT_STYLE_SQUARES; M.psize = 3; M.brush_charge = 2; M.emit_mode = MAT_EMIT_VORTEX;
    M.bonds = true;
    matter_reset(M.seed ^ 0x5bd1e995u);
    matter_weld_bonds();
    if (paint_wall) {
        matter_paint_wall((float)M.w * 0.25f, (float)M.h * 0.5f, 6.0f);
        matter_paint_wall((float)M.w * 0.75f, (float)M.h * 0.5f, 6.0f);
    }
    int n0 = M.count, nb0 = M.nbond;
    uint64_t h0 = hash_full(1);
    bool saved = matter_save(path);
    long fsz = 0;
    FILE *f = fopen(path, "rb");
    if (f) { fseek(f, 0, SEEK_END); fsz = ftell(f); fclose(f); }
    /* replace the live world with something completely different, without
       changing the configured cap the load is checked against */
    M.world_preset = MAT_WORLD_EMPTY;
    matter_reset(999u);
    M.heat = 3; M.pressure = 1; M.bonds = false;
    bool loaded = matter_load(path);
    uint64_t h1 = hash_full(1);
    int n_load = M.count, nb_load = M.nbond;   /* before any post-load stepping */
    int knobs_ok = (M.heat == 37 && M.charge_str == 51 && M.pressure == 33 &&
                    M.cohesion == 44 && M.restitution == 61 && M.friction == 17 &&
                    M.emit_speed == 77 && M.pglow == 12 && M.timescale == 143 &&
                    M.gravity && M.bounce && !M.wrap && M.style == MAT_STYLE_SQUARES &&
                    M.psize == 3 && M.brush_charge == 2 && M.emit_mode == MAT_EMIT_VORTEX &&
                    M.bonds);
    int bad = particle_errors(0, 1.0f);
    for (int i = 0; i < 5; i++) matter_step();
    bad += particle_errors(!M.wrap, 1e-3f);
    char why[192] = { 0 };
    int be = bond_errors(why, sizeof(why));
    pcheck(saved && loaded, "save + load succeed", F("%d particles, %d bonds, %ld bytes",
           n0, nb0, fsz));
    pcheck(n_load == n0 && nb_load == nb0 && M.cap == cap && M.w ==
           (size == MAT_SIZE_SMALL ? 512 : size == MAT_SIZE_MEDIUM ? 1024 : 1536),
           "count, bonds, cap and world restored",
           F("%d/%d particles %d/%d bonds cap %d world %dx%d", n_load, n0,
             nb_load, nb0, M.cap, M.w, M.h));
    pcheck(h1 == h0, "full state (particles, bonds, wall, knobs) is bit-identical",
           F("%016llx vs %016llx", (unsigned long long)h1, (unsigned long long)h0));
    pcheck(knobs_ok, "all saved knobs restored", "");
    pcheck(bad == 0 && be == 0, "loaded world steps finite with valid bonds",
           F("bad %d bond errors %d %s", bad, be, why));
    remove(path);
    return (saved && loaded && h1 == h0 && bad == 0 && be == 0 && knobs_ok &&
            n_load == n0 && nb_load == nb0) ? 0 : 1;
}

/* copy the first `cut` bytes of a file */
static void copy_prefix(const char *src, const char *dst, long cut) {
    FILE *in = fopen(src, "rb");
    FILE *out = fopen(dst, "wb");
    if (!in || !out) { if (in) fclose(in); if (out) fclose(out); return; }
    char buf[65536];
    long left = cut;
    while (left > 0) {
        int chunk = left > (long)sizeof(buf) ? (int)sizeof(buf) : (int)left;
        int got = (int)fread(buf, 1, (size_t)chunk, in);
        if (got <= 0) break;
        fwrite(buf, 1, (size_t)got, out);
        left -= got;
    }
    fclose(in); fclose(out);
}

/* make a header-patched copy of a save (payload copied verbatim) */
static void patch_header(const char *src, const char *dst, SaveHdr *patch, long cut) {
    FILE *in = fopen(src, "rb");
    SaveHdr h;
    memset(&h, 0, sizeof(h));
    if (in) { if (fread(&h, sizeof(h), 1, in) != 1) memset(&h, 0, sizeof(h)); fclose(in); }
    if (patch) h = *patch;
    FILE *out = fopen(dst, "wb");
    if (!out) return;
    fwrite(&h, sizeof(h), 1, out);
    if (cut > 0) {
        FILE *pay = fopen(src, "rb");
        if (pay) {
            fseek(pay, (long)sizeof(h), SEEK_SET);
            char buf[65536];
            long left = cut - (long)sizeof(h);
            while (left > 0) {
                int chunk = left > (long)sizeof(buf) ? (int)sizeof(buf) : (int)left;
                int got = (int)fread(buf, 1, (size_t)chunk, pay);
                if (got <= 0) break;
                fwrite(buf, 1, (size_t)got, out);
                left -= got;
            }
            fclose(pay);
        }
    }
    fclose(out);
}

static void sec_saveload(void) {
    section("save/load: 3k/12k/20k/40k round trips, corrupt/truncated rejection, versions");
    int fails = 0;
    fails += save_roundtrip_case(3000, MAT_SIZE_SMALL, "tests/probe_3k.prim", 0);
    fails += save_roundtrip_case(12000, MAT_SIZE_MEDIUM, "tests/probe_12k.prim", 1);
    fails += save_roundtrip_case(20000, MAT_SIZE_LARGE, "tests/probe_20k.prim", 0);
    fails += save_roundtrip_case(40000, MAT_SIZE_LARGE, "tests/probe_40k.prim", 1);
    pcheck(fails == 0, "round trips at 3k / 12k / 20k / 40k pass", F("%d failures", fails));

    /* build a valid 3k save to mutate */
    const char *valid = "tests/probe_valid.prim";
    world_setup(3000, MAT_SIZE_SMALL, MAT_WORLD_CLOT);
    M.bonds = true;
    matter_reset(777u);
    matter_weld_bonds();
    matter_paint_wall(128.0f, 144.0f, 5.0f);
    bool saved = matter_save(valid);
    long fsz = 0;
    FILE *f = fopen(valid, "rb");
    if (f) { fseek(f, 0, SEEK_END); fsz = ftell(f); fclose(f); }
    SaveHdr vh;
    f = fopen(valid, "rb");
    bool hdr_ok = f && fread(&vh, sizeof(vh), 1, f) == 1;
    if (f) fclose(f);
    pcheck(saved && hdr_ok && fsz == (long)sizeof(SaveHdr) + (long)vh.count * 32 +
           (long)vh.nbond * 12 + MAT_WALL_W * MAT_WALL_H,
           "valid save has the exact header+particles+bonds+wall size",
           F("%ld bytes, %u particles, %u bonds", fsz, vh.count, vh.nbond));

    /* each mutation must be rejected AND leave the live world untouched */
    struct { const char *name; const char *path; } cases[] = {
        { "missing file", "tests/probe_missing.prim" },
        { "empty file", "tests/probe_empty.prim" },
        { "header only", "tests/probe_hdr.prim" },
        { "truncated particles", "tests/probe_tp.prim" },
        { "truncated bonds", "tests/probe_tb.prim" },
        { "truncated wall", "tests/probe_tw.prim" },
        { "bad magic", "tests/probe_magic.prim" },
        { "version 3", "tests/probe_v3.prim" },
        { "count 64001", "tests/probe_c64k.prim" },
        { "nbond over pool", "tests/probe_nb.prim" },
        { "invalid world width", "tests/probe_w.prim" },
        { "count over file capacity", "tests/probe_cap.prim" }
    };
    int ncase = (int)(sizeof(cases) / sizeof(cases[0]));
    /* create the files */
    {
        FILE *e = fopen(cases[1].path, "wb"); if (e) fclose(e);
        copy_prefix(valid, cases[2].path, (long)sizeof(SaveHdr));
        copy_prefix(valid, cases[3].path, (long)sizeof(SaveHdr) + 100L * 32L + 7L);
        copy_prefix(valid, cases[4].path, (long)sizeof(SaveHdr) +
                    (long)vh.count * 32L + 100L * 12L);
        copy_prefix(valid, cases[5].path, (long)sizeof(SaveHdr) +
                    (long)vh.count * 32L + (long)vh.nbond * 12L + 1000L);
        SaveHdr h;
        h = vh; h.magic = 0xDEADBEEFu; patch_header(valid, cases[6].path, &h, fsz);
        h = vh; h.version = 3u;        patch_header(valid, cases[7].path, &h, fsz);
        h = vh; h.count = MAT_MAXP + 1; patch_header(valid, cases[8].path, &h, 0);
        h = vh; h.nbond = (uint32_t)MAT_MAXBOND + 1u; patch_header(valid, cases[9].path, &h, 0);
        h = vh; h.w = 1000;            patch_header(valid, cases[10].path, &h, 0);
        h = vh; h.w = 512; h.h = 288; h.count = 7001; h.nbond = 0;
        matter_set_max_particles(MAT_MAXP);   /* configured cap 64k; world cap is 7k */
        patch_header(valid, cases[11].path, &h, 0);
    }
    int missed = 0;
    for (int k = 0; k < ncase; k++) {
        /* a known live world; its hash must not move */
        world_setup(12000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT);
        M.bonds = true;
        matter_reset(4242u);
        matter_weld_bonds();
        M.heat = 88; M.gravity = true; M.style = MAT_STYLE_RINGS;
        uint64_t before = hash_full(1);
        bool ok = matter_load(cases[k].path);
        uint64_t after = hash_full(1);
        if (ok || before != after) missed++;
    }
    pcheck(missed == 0, "every truncated/corrupt/version case is rejected without touching state",
           F("%d cases, %d accepted or mutated", ncase, missed));
    /* the valid file still loads after all the failures */
    {
        world_setup(12000, MAT_SIZE_MEDIUM, MAT_WORLD_EMPTY);
        bool ok = matter_load(valid);
        pcheck(ok && M.count == 3000 && M.nbond == (int)vh.nbond,
               "a valid save still loads after the invalid ones",
               F("%d particles %d bonds", M.count, M.nbond));
    }
    /* zero-particle save round trip */
    {
        world_setup(3000, MAT_SIZE_SMALL, MAT_WORLD_EMPTY);
        bool s0 = matter_save("tests/probe_zero.prim");
        world_setup(12000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT);
        bool l0 = matter_load("tests/probe_zero.prim");
        pcheck(s0 && l0 && M.count == 0 && M.nbond == 0,
               "zero-particle save loads cleanly", F("count %d", M.count));
        remove("tests/probe_zero.prim");
    }
    /* configured cap bounds a larger save */
    {
        world_setup(20000, MAT_SIZE_LARGE, MAT_WORLD_CLOT);
        matter_save("tests/probe_capbound.prim");
        matter_set_max_particles(3000);
        world_setup(3000, MAT_SIZE_SMALL, MAT_WORLD_EMPTY);
        uint64_t before = hash_full(0);
        bool ok = matter_load("tests/probe_capbound.prim");
        uint64_t after = hash_full(0);
        pcheck(!ok && before == after, "save larger than the configured cap is rejected",
               F("20k file under a 3k cap: load %d", (int)ok));
        matter_set_max_particles(20000);
        remove("tests/probe_capbound.prim");
    }
    for (int k = 0; k < ncase; k++) remove(cases[k].path);
    remove(valid);
}

/* ===================================================================== */
/* 7. cap / frame-budget scheduler                                       */
/* ===================================================================== */
typedef struct {
    int frames, steps, min_steps, max_steps, limited;
    long long draws, fprof_frames;
    double phys_ms, frame_ms, step_ms;
    double steps_per_sec_seen;
} SchedStat;

static void sched_run(int cap, int size, int preset, int particles, int frames, int rate,
                      float draw_ema, float ui_ema, SchedStat *st) {
    world_setup(cap, size, preset);
    if (particles >= 0) {
        M.world_preset = MAT_WORLD_EMPTY;
        matter_reset(M.seed);
        spawn_grid_to(particles);
        build_grid();
    }
    pmeasure("sched world", "count %d cap %d world %dx%d accuracy %d", M.count,
             M.cap, M.w, M.h, matter_accuracy());
    g_paused = false;
    g_show_help = false;
    g_show_perf = false;
    M.timescale = rate;
    g_draw_ema_ms = draw_ema;
    g_ui_ema_ms = ui_ema;
    g_present_ema_ms = 0.1f;
    memset(st, 0, sizeof(*st));
    st->min_steps = 1000000;
    /* settle the scheduler's private accumulator and the EMAs */
    for (int i = 0; i < 40; i++) {
        g_dt = 1.0f / 60.0f;
        advance_sim(g_dt);
        matter_stats_tick(g_dt);
        render_frame();
    }
    {
        double s0 = perf_now_ms();
        matter_step();
        st->step_ms = perf_now_ms() - s0;
    }
    matter_draw_prof_reset();
    matter_draw_prof_enable(true);
    g_fprof_on = true;
    memset(&g_fprof, 0, sizeof(g_fprof));
    for (int i = 0; i < frames; i++) {
        g_dt = 1.0f / 60.0f;
        double p0 = perf_now_ms();
        advance_sim(g_dt);
        double p1 = perf_now_ms();
        st->phys_ms += p1 - p0;
        int ste = g_steps_last_frame;
        st->steps += ste;
        if (ste < st->min_steps) st->min_steps = ste;
        if (ste > st->max_steps) st->max_steps = ste;
        if (g_sim_limited) st->limited++;
        matter_stats_tick(g_dt);
        double f0 = perf_now_ms();
        render_frame();
        st->frame_ms += perf_now_ms() - f0;
    }
    st->frames = frames;
    MatDrawProf dp;
    matter_draw_prof_get(&dp);
    st->draws = dp.frames;
    st->fprof_frames = g_fprof.frames;
    st->steps_per_sec_seen = (double)M.steps_per_sec;
    matter_draw_prof_enable(false);
    g_fprof_on = false;
}

static void sec_scheduler(void) {
    section("cap/frame budget: render once, budget gate, (limited), achieved rate");
    pcheck(clampi(800, 1, 400) == 400 && clampi(0, 1, 400) == 1,
           "RATE control clamps to the shipped 1-400% range", "800 -> 400, 0 -> 1");
    pnote("RATE range is 1x-4x, not 1x-8x",
          "TIME SCALE is 1-400%% by design; 8x is clamped to 4x, so 1x-4x was measured");

    /* A: fast world, generous budget -> 4 steps at 400% */
    SchedStat a;
    sched_run(3000, MAT_SIZE_SMALL, MAT_WORLD_EMPTY, 300, 120, 400, 0.5f, 0.2f, &a);
    double spf_a = (double)a.steps / (double)a.frames;
    pcheck(a.draws == 120 && a.fprof_frames == 120 && a.steps == 480,
           "400%: one render per frame and four steps per frame",
           F("draws %lld/%lld steps %d spf %.2f", a.draws, a.fprof_frames,
             a.steps, spf_a));
    pcheck(fabs(spf_a - 4.0) <= 0.10 && a.max_steps <= 4 && a.limited == 0,
           "budget admits four steps and never reports limited",
           F("spf %.2f max %d limited %d", spf_a, a.max_steps, a.limited));
    double budget_a = 14.0 - 0.5 - 0.2;
    pcheck(a.phys_ms / a.frames <= budget_a + 1.0,
           "multi-step frames stay inside the 14 ms CPU budget",
           F("physics/frame %.2f <= %.2f", a.phys_ms / a.frames, budget_a));
    {
        double want_sps = spf_a * 60.0;
        pcheck(fabs(a.steps_per_sec_seen - want_sps) <= want_sps * 0.15 + 1.0,
               "reported steps/s matches the achieved rate",
               F("reported %.0f, achieved %.0f", a.steps_per_sec_seen, want_sps));
    }

    /* B: budget floor 2.5 ms -> one step, limited, rest rendered */
    SchedStat b;
    sched_run(12000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT, -1, 60, 400, 20.0f, 5.0f, &b);
    pcheck(b.steps == 60 && b.max_steps == 1 && b.limited == 60 && b.draws == 60,
           "2.5 ms budget floor limits 400% to one step per frame",
           F("steps %d max %d limited %d draws %lld", b.steps, b.max_steps,
             b.limited, b.draws));
    pcheck(b.phys_ms / b.frames <= 2.5 + b.step_ms + 3.0,
           "floor-limited frame: one allowed step, no second step",
           F("physics/frame %.2f, one step %.2f, floor 2.5", b.phys_ms / b.frames,
             b.step_ms));

    /* C: 12k at 400% with a 13.3 ms budget -> one step, limited */
    SchedStat c;
    sched_run(12000, MAT_SIZE_MEDIUM, MAT_WORLD_CLOT, -1, 60, 400, 0.5f, 0.2f, &c);
    pcheck(c.steps == 60 && c.max_steps == 1 && c.limited == 60 && c.draws == 60,
           "12k 400%: budget gate drops catch-up steps, still renders once",
           F("steps %d max %d limited %d draws %lld", c.steps, c.max_steps,
             c.limited, c.draws));
    pcheck(c.phys_ms / c.frames <= 13.3 + c.step_ms * 0.1 + 1.0,
           "12k limited frame stays inside the 14 ms budget",
           F("physics/frame %.2f (one step %.2f)", c.phys_ms / c.frames, c.step_ms));

    /* D: 20k - one step exceeds the budget; it is still allowed (documented) */
    SchedStat d;
    sched_run(20000, MAT_SIZE_LARGE, MAT_WORLD_CLOT, -1, 24, 400, 0.5f, 0.2f, &d);
    pmeasure("20k 400% limited frame", "step/frame %.2f ms, frame %.2f ms, "
             "limited %d/%d", d.phys_ms / d.frames, d.frame_ms / d.frames,
             d.limited, d.frames);
    pcheck(d.steps == 24 && d.max_steps == 1 && d.limited == 24 && d.draws == 24,
           "20k: one step is allowed even when it exceeds the budget",
           F("steps %d max %d limited %d draws %lld", d.steps, d.max_steps,
             d.limited, d.draws));
    if (d.phys_ms / d.frames > 14.0)
        pnote("one-step exception at 20k",
              "a 20k step costs %.1f ms > 14 ms; the scheduler still renders once "
              "and reports (limited) instead of dropping frames",
              d.phys_ms / d.frames);

    /* RATE table 1x-4x on a fast world */
    static const int rates[4] = { 100, 200, 300, 400 };
    for (int k = 0; k < 4; k++) {
        SchedStat s;
        sched_run(3000, MAT_SIZE_SMALL, MAT_WORLD_EMPTY, 300, 60, rates[k], 0.5f, 0.2f, &s);
        double spf = (double)s.steps / (double)s.frames;
        double want = (double)rates[k] / 100.0;
        pcheck(fabs(spf - want) <= 0.15 && s.draws == 60 && s.limited == 0,
               "RATE control achieved steps per frame",
               F("%d%% -> %.2f (want %.2f), draws %lld, limited %d", rates[k], spf,
                 want, s.draws, s.limited));
    }
    /* 1% rate: sparse steps but a render every frame */
    {
        SchedStat s;
        sched_run(3000, MAT_SIZE_SMALL, MAT_WORLD_EMPTY, 300, 300, 1, 0.5f, 0.2f, &s);
        pcheck(s.steps >= 1 && s.steps <= 8 && s.draws == 300 && s.limited == 0,
               "1% rate advances rarely and renders every frame",
               F("steps %d/300, draws %lld, limited %d", s.steps, s.draws, s.limited));
    }
    /* paused: no steps, no limited flag */
    {
        g_paused = true;
        g_steps_last_frame = -1;
        g_sim_limited = true;
        advance_sim(1.0f / 60.0f);
        pcheck(g_steps_last_frame == 0 && !g_sim_limited,
               "paused frame runs no steps and clears the limited flag", "");
        g_paused = false;
    }
    /* the flag the top bar turns into "(limited)" is the measured one */
    pcheck(b.limited > 0 && c.limited > 0 && d.limited > 0,
           "(limited) is reported exactly on the budget-limited frames", "");
}

/* ===================================================================== */
/* 8. settings, config parsing, numeric field                            */
/* ===================================================================== */
static bool file_write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(text, 1, strlen(text), f) == strlen(text);
    fclose(f);
    return ok;
}

static bool file_contains(const char *path, const char *needle) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    return strstr(buf, needle) != NULL;
}

static void sec_settings(void) {
    section("settings: every row's clamp, config round trip, reset, numeric field");
    char cfg[512];
    config_path(cfg, (int)sizeof(cfg));
    pcheck(strstr(cfg, "matter.cfg") != NULL && strstr(cfg, "tests") != NULL,
           "config path is next to the probe exe, not the owner's build", cfg);

    /* --- row metadata: the ranges the shipped page declares ------------- */
    {
        ui_scale_set_user(1.0f);
        ui_set_view(1600.0f, 900.0f);
        MenuLayout L;
        build_settings(&L);
        int seen[24] = { 0 };
        int bad = 0;
        for (int i = 0; i < L.n; i++) {
            if (L.row[i].focus >= 0 && L.row[i].focus < 24) seen[L.row[i].focus]++;
            if (L.row[i].focus == 0 && (L.row[i].vmin != 0 || L.row[i].vmax != 12)) bad++;
            if (L.row[i].focus == 1 && (L.row[i].vmin != 0 || L.row[i].vmax != 1)) bad++;
            if (L.row[i].focus == 2 && (L.row[i].vmin != 0 || L.row[i].vmax != 3)) bad++;
            if (L.row[i].focus == 3 && (L.row[i].vmin != 85 || L.row[i].vmax != 145)) bad++;
            if (L.row[i].focus == 4 && (L.row[i].vmin != 0 || L.row[i].vmax != THEME_COUNT - 1)) bad++;
            if (L.row[i].focus == 6 && (L.row[i].vmin != 0 || L.row[i].vmax != 3)) bad++;
            if (L.row[i].focus == 7 && (L.row[i].vmin != MAT_CAP_MIN ||
                                        L.row[i].vmax != MAT_MAXP)) bad++;
            if (L.row[i].focus == 8 && (L.row[i].vmin != 0 ||
                                        L.row[i].vmax != MAT_CAP_LADDER_N - 1)) bad++;
            if (L.row[i].focus == 10 && (L.row[i].vmin != 0 || L.row[i].vmax != 1)) bad++;
        }
        int all_seen = 1;
        for (int i = 0; i < 14; i++) if (seen[i] != 1) all_seen = 0;
        pcheck(all_seen && L.nfocus == 14 && bad == 0,
               "14 settings rows exist once with their documented ranges",
               F("rows %d nfocus %d bad %d", L.n, L.nfocus, bad));
    }

    /* --- clamps driven through the shipped row actions ----------------- */
    matter_set_max_particles(20000);
    matter_set_size(MAT_SIZE_LARGE);
    reset_defaults();
    pcheck(sm_volume() == 9 && !sm_muted() && fabsf(sm_autocycle() - 120.0f) < 0.01f &&
           fabsf(ui_scale_user() - 1.0f) < 0.001f && pal_theme() == THEME_ABYSS &&
           !menu_fullscreen_pref() && menu_fps_pref() == 60 &&
           matter_configured_particles() == 20000 &&
           matter_accuracy() == MAT_ACC_EXACT,
           "RESET DEFAULTS restores the documented defaults", "");

    sm_set_volume(9);
    adjust_setting(0, +1);
    int v1 = sm_volume();
    for (int i = 0; i < 20; i++) adjust_setting(0, +1);
    int vhi = sm_volume();
    for (int i = 0; i < 20; i++) adjust_setting(0, -1);
    int vlo = sm_volume();
    pcheck(v1 == 10 && vhi == 12 && vlo == 0,
           "MUSIC VOLUME clamps at 0 and 12", F("%d -> %d -> %d -> %d", 9, v1, vhi, vlo));
    sm_set_volume(9);

    bool m0 = sm_muted();
    adjust_setting(1, 1);
    bool m1 = sm_muted();
    adjust_setting(1, 1);
    pcheck(m1 != m0 && sm_muted() == m0, "MUSIC MUTE toggles both ways", "");

    sm_set_autocycle(120.0f);
    adjust_setting(2, +1);
    float a1 = sm_autocycle();
    adjust_setting(2, +1);
    float a2 = sm_autocycle();
    adjust_setting(2, +1);
    float a3 = sm_autocycle();
    adjust_setting(2, +1);
    float a4 = sm_autocycle();
    pcheck(a1 < -0.5f && a2 == 0.0f && fabsf(a3 - 60.0f) < 0.01f &&
           fabsf(a4 - 120.0f) < 0.01f,
           "AUTO-CYCLE cycles OFF / 60 / 120 / TRACK END",
           F("%.0f -> %.0f -> %.0f -> %.0f", (double)a1, (double)a2,
             (double)a3, (double)a4));

    ui_scale_set_user(1.0f);
    adjust_setting(3, +1);
    int u1 = ui_pct();
    for (int i = 0; i < 20; i++) adjust_setting(3, +1);
    int uhi = ui_pct();
    for (int i = 0; i < 20; i++) adjust_setting(3, -1);
    int ulo = ui_pct();
    pcheck(u1 == 105 && uhi == 145 && ulo == 85,
           "UI SCALE clamps at 85% and 145%", F("%d -> %d -> %d -> %d", 100, u1, uhi, ulo));
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);

    pal_set(THEME_ABYSS);
    int theme_ok = 1;
    for (int i = 0; i < 5; i++) {
        adjust_setting(4, +1);
        int t = (int)pal_theme();
        if (t < 0 || t >= THEME_COUNT) theme_ok = 0;
    }
    pcheck(theme_ok && pal_theme() == THEME_ABYSS,
           "THEME cycles through all palettes and wraps", "");
    pal_set(THEME_ABYSS);

    g.fullscreen = 0;
    MenuAction fa = adjust_setting(5, 1);
    int f1 = g.fullscreen;
    adjust_setting(5, 1);
    pcheck(fa == MENU_ACT_APPLY_DISPLAY && f1 == 1 && g.fullscreen == 0,
           "FULLSCREEN toggles and asks the app to apply display prefs", "");
    g.fps = 60;
    int fok = 1;
    int seq[4];
    for (int i = 0; i < 4; i++) { adjust_setting(6, +1); seq[i] = g.fps; }
    if (!(seq[0] == 120 && seq[1] == 144 && seq[2] == 0 && seq[3] == 60)) fok = 0;
    pcheck(fok, "FRAME LIMIT cycles 60/120/144/VSYNC", F("%d %d %d %d",
           seq[0], seq[1], seq[2], seq[3]));
    g.fps = 60;

    matter_set_max_particles(20000);
    adjust_setting(7, +1);
    int c1 = matter_configured_particles();
    for (int i = 0; i < 100; i++) adjust_setting(7, +1);
    int chi = matter_configured_particles();
    for (int i = 0; i < 100; i++) adjust_setting(7, -1);
    int clo = matter_configured_particles();
    pcheck(c1 == 21000 && chi == MAT_MAXP && clo == MAT_CAP_MIN,
           "MAX PARTICLES LEFT/RIGHT clamps at 3k and 64k",
           F("%d -> %d -> %d", c1, chi, clo));
    matter_set_max_particles(20000);
    adjust_setting(8, +1);
    int p1 = matter_configured_particles();
    adjust_setting(8, -1);
    int p0 = matter_configured_particles();
    matter_set_max_particles(21000);
    adjust_setting(8, +1);
    int pc = matter_configured_particles();
    pcheck(p1 == 24000 && p0 == 20000 && pc == 20000,
           "CAP PRESETS steps the ladder and snaps a custom value",
           F("%d / %d / custom->%d", p1, p0, pc));
    matter_set_accuracy(MAT_ACC_EXACT);
    adjust_setting(10, 1);
    int acc1 = matter_accuracy();
    adjust_setting(10, 1);
    pcheck(acc1 == MAT_ACC_FAST && matter_accuracy() == MAT_ACC_EXACT,
           "SIM ACCURACY toggles EXACT/FAST", "");
    matter_set_max_particles(20000);
    matter_set_size(MAT_SIZE_LARGE);
    activate_setting(9);
    pcheck(matter_configured_particles() == matter_recommend_particles(),
           "USE RECOMMENDED applies the recommendation",
           F("%d (recommended %d)", matter_configured_particles(),
             matter_recommend_particles()));

    /* --- numeric field extremes ---------------------------------------- */
    {
        UiNumField f;
        int out = -1;
        ui_num_begin(&f, 0, UI_NUM_MAXLEN);
        numfield_type(&f, "3000", &(bool){ true });
        bool ok0 = ui_num_commit(&f, &out, MAT_CAP_MIN, MAT_MAXP) && out == 3000;
        out = -1;
        ui_num_begin(&f, 1, UI_NUM_MAXLEN);
        bool ok1 = ui_num_commit(&f, &out, MAT_CAP_MIN, MAT_MAXP) && out == 3000;
        out = -1;
        ui_num_begin(&f, 20000, UI_NUM_MAXLEN);
        numfield_type(&f, "999999", &(bool){ true });
        bool ok2 = ui_num_commit(&f, &out, MAT_CAP_MIN, MAT_MAXP) && out == 64000;
        out = -1;
        ui_num_begin(&f, 20000, UI_NUM_MAXLEN);
        for (int i = 0; i < 5; i++) ui_num_backspace(&f);
        bool ok3 = !ui_num_commit(&f, &out, MAT_CAP_MIN, MAT_MAXP) && out == -1;
        ui_num_begin(&f, 20000, UI_NUM_MAXLEN);
        bool reject = !ui_num_insert(&f, 'a') && !ui_num_insert(&f, '-') &&
                      !ui_num_insert(&f, ' ');
        bool overwrite = ui_num_insert(&f, '6') && !strcmp(f.text, "6");
        ui_num_cancel(&f);
        ui_num_begin(&f, 20000, UI_NUM_MAXLEN);
        numfield_type(&f, "123456789", &(bool){ true });
        bool maxlen = f.len == UI_NUM_MAXLEN && !strcmp(f.text, "123456");
        ui_num_cancel(&f);
        ui_num_begin(&f, 45000, UI_NUM_MAXLEN);
        ui_num_home(&f);
        ui_num_insert(&f, '1');
        bool careted = !strcmp(f.text, "145000") && f.caret == 1;
        ui_num_cancel(&f);
        out = -1;
        ui_num_begin(&f, -5, UI_NUM_MAXLEN);
        bool neg = ui_num_commit(&f, &out, MAT_CAP_MIN, MAT_MAXP) && out == 3000;
        pcheck(ok0 && ok1 && ok2 && ok3 && reject && overwrite && maxlen &&
               careted && neg,
               "numeric field handles 0/1/999999/empty/reject/maxlen/caret/negative",
               F("%d%d%d%d %d%d%d%d%d", ok0, ok1, ok2, ok3, reject, overwrite,
                 maxlen, careted, neg));
    }

    /* --- backward-compatible config parsing ---------------------------- */
    {
        ui_panel_layout_reset();
        const char *oldcfg =
            "# MATTER settings - old format, no panel lines\n"
            "music_volume=7\nmusic_muted=1\nmusic_autocycle=-1\n"
            "ui_scale=115\ntheme=2\nfullscreen=0\nfps_limit=144\n"
            "max_particles=24000\nsim_accuracy=1\nbogus_key=42\n";
        bool w = file_write_text(cfg, oldcfg);
        matter_set_size(MAT_SIZE_LARGE);
        menu_load_config();
        pcheck(w && sm_volume() == 7 && sm_muted() &&
               fabsf(sm_autocycle() + 1.0f) < 0.01f &&
               fabsf(ui_scale_user() - 1.15f) < 0.001f && pal_theme() == 2 &&
               !menu_fullscreen_pref() && menu_fps_pref() == 144 &&
               matter_configured_particles() == 24000 &&
               matter_accuracy() == MAT_ACC_FAST &&
               !g_pan_data.placed && fabsf(g_pan_data.scale - 1.0f) < 0.001f,
               "old scalar-only config loads; unknown keys ignored; panels default",
               F("vol %d ui %.2f fps %d cap %d", sm_volume(),
                 (double)ui_scale_user(), menu_fps_pref(),
                 matter_configured_particles()));
        /* save rewrites the new format, including the panel records */
        menu_save_config();
        pcheck(file_contains(cfg, "music_volume=7") &&
               file_contains(cfg, "max_particles=24000") &&
               file_contains(cfg, "sim_accuracy=1") &&
               file_contains(cfg, "panel_data=") &&
               file_contains(cfg, "panel_phys=") &&
               file_contains(cfg, "panel_world="),
               "save writes every scalar plus the three panel layout lines", "");
    }

    /* --- out-of-range config values clamp ------------------------------ */
    {
        const char *badcfg =
            "music_volume=99\nmusic_muted=5\nmusic_autocycle=55\n"
            "ui_scale=1\ntheme=99\nfullscreen=9\nfps_limit=75\n"
            "max_particles=1\nsim_accuracy=7\n"
            "panel_data=9999,9999,9,5,0\n"
            "panel_phys=10,20,0.1,1\n"
            "panel_world=30,40,1.1,0,1\n";
        matter_set_size(MAT_SIZE_LARGE);
        ui_panel_layout_reset();
        bool w = file_write_text(cfg, badcfg);
        menu_load_config();
        layout_ui(1600.0f, 900.0f);
        bool inside = g_pan_data.box.x >= 0.0f &&
                      g_pan_data.box.x + g_pan_data.box.width <= 1600.0f &&
                      g_pan_data.box.y >= 0.0f &&
                      g_pan_data.box.y + g_pan_data.box.height <= 900.0f;
        pcheck(w && sm_volume() == 12 && sm_muted() &&
               fabsf(sm_autocycle() - 120.0f) < 0.01f &&
               fabsf(ui_scale_user() - 0.85f) < 0.001f &&
               pal_theme() == THEME_COUNT - 1 && menu_fullscreen_pref() &&
               menu_fps_pref() == 60 && matter_configured_particles() == MAT_CAP_MIN &&
               matter_accuracy() == MAT_ACC_EXACT &&
               fabsf(g_pan_data.scale - UI_PANEL_SCALE_MAX) < 0.001f &&
               g_pan_data.collapsed && !g_pan_data.placed && inside &&
               g_pan_phys.placed && fabsf(g_pan_phys.scale - UI_PANEL_SCALE_MIN) < 0.001f,
               "out-of-range config values clamp, old 4-field panel line accepted",
               F("vol %d ui %.2f theme %d cap %d panel %.2fx collapsed %d placed %d",
                 sm_volume(), (double)ui_scale_user(), (int)pal_theme(),
                 matter_configured_particles(), (double)g_pan_data.scale,
                 (int)g_pan_data.collapsed, (int)g_pan_data.placed));
    }

    /* --- full round trip including panel geometry ---------------------- */
    {
        reset_defaults();
        matter_set_size(MAT_SIZE_LARGE);
        matter_set_max_particles(32000);
        sm_set_volume(5);
        if (!sm_muted()) sm_toggle_mute();
        sm_set_autocycle(60.0f);
        ui_scale_set_user(1.3f);
        ui_set_view(1600.0f, 900.0f);
        pal_set(THEME_NEON);
        g.fullscreen = 1;
        g.fps = 0;
        set_accuracy(MAT_ACC_FAST);
        g_pan_data.x = 123.5f; g_pan_data.y = 77.25f; g_pan_data.scale = 1.25f;
        /* turn-55: turn-53 made ui_panel_layout_save persist home_x/home_y
           for placed panels; this fixture (missed in turn 53, which only
           updated the selftest copy) must set the homes it expects back. */
        g_pan_data.home_x = 123.5f; g_pan_data.home_y = 77.25f;
        g_pan_data.collapsed = true; g_pan_data.placed = true;
        ui_panel_place(&g_pan_data, g_pan_data.x, g_pan_data.y);
        g_pan_phys.x = 40.0f; g_pan_phys.y = 300.0f; g_pan_phys.scale = 0.9f;
        g_pan_phys.home_x = 40.0f; g_pan_phys.home_y = 300.0f;
        g_pan_phys.collapsed = false; g_pan_phys.placed = true;
        ui_panel_place(&g_pan_phys, g_pan_phys.x, g_pan_phys.y);
        menu_save_config();
        pmeasure("config write", "enabled %d path %s", (int)g.cfg_enabled, cfg);
        {
            FILE *df = fopen(cfg, "rb");
            char head[400] = { 0 };
            if (df) { size_t hn = fread(head, 1, sizeof(head) - 1, df); head[hn] = '\0'; fclose(df); }
            pmeasure("config head", "%s", head);
        }
        pmeasure("config lines", "vol %d muted %d auto %.0f ui %d theme %d full %d fps %d cap %d acc %d",
                 sm_volume(), (int)sm_muted(), (double)sm_autocycle(), ui_pct(),
                 (int)pal_theme(), g.fullscreen, g.fps,
                 matter_configured_particles(), (int)matter_accuracy());
        bool c1 = file_contains(cfg, "music_volume=5");
        bool c2 = file_contains(cfg, "music_muted=1");
        bool c3 = file_contains(cfg, "music_autocycle=60");
        bool c4 = file_contains(cfg, "ui_scale=130");
        bool c5 = file_contains(cfg, "theme=3");
        bool c6 = file_contains(cfg, "fullscreen=1");
        bool c7 = file_contains(cfg, "fps_limit=0");
        bool c8 = file_contains(cfg, "max_particles=32000");
        bool c9 = file_contains(cfg, "sim_accuracy=1");
        bool c10 = file_contains(cfg, "panel_data=123.50,77.25,1.2500,1,1");
        bool c11 = file_contains(cfg, "panel_phys=40.00,300.00,0.9000,0,1");
        pmeasure("config cond", "%d%d%d%d%d%d%d%d%d%d%d", c1, c2, c3, c4, c5, c6,
                 c7, c8, c9, c10, c11);
        bool lines = c1 && c2 && c3 && c4 && c5 && c6 && c7 && c8 && c9 && c10 && c11;
        reset_defaults();
        menu_load_config();
        bool restored = sm_volume() == 5 && sm_muted() &&
                        fabsf(sm_autocycle() - 60.0f) < 0.01f &&
                        fabsf(ui_scale_user() - 1.3f) < 0.001f &&
                        pal_theme() == THEME_NEON && menu_fullscreen_pref() &&
                        menu_fps_pref() == 0 &&
                        matter_configured_particles() == 32000 &&
                        matter_accuracy() == MAT_ACC_FAST &&
                        fabsf(g_pan_data.x - 123.5f) < 0.01f &&
                        fabsf(g_pan_data.y - 77.25f) < 0.01f &&
                        fabsf(g_pan_data.scale - 1.25f) < 0.001f &&
                        g_pan_data.collapsed && g_pan_data.placed &&
                        fabsf(g_pan_phys.scale - 0.9f) < 0.001f && g_pan_phys.placed;
        pcheck(lines && restored,
               "settings and panel geometry survive save -> reset -> load",
               F("lines %d restored %d cap %d", (int)lines, (int)restored,
                 matter_configured_particles()));
    }

    /* --- reset defaults and reset layout over a modified state --------- */
    {
        reset_defaults();
        bool def = sm_volume() == 9 && !sm_muted() &&
                   fabsf(sm_autocycle() - 120.0f) < 0.01f &&
                   fabsf(ui_scale_user() - 1.0f) < 0.001f &&
                   pal_theme() == THEME_ABYSS && !menu_fullscreen_pref() &&
                   menu_fps_pref() == 60 && matter_configured_particles() == 20000 &&
                   matter_accuracy() == MAT_ACC_EXACT &&
                   !g_pan_data.placed && fabsf(g_pan_data.scale - 1.0f) < 0.001f &&
                   g_pan_data.visible;
        pcheck(def, "RESET DEFAULTS also restores the panel grid", "");
        g_pan_data.x = 900.0f; g_pan_data.placed = true; g_pan_data.scale = 1.4f;
        g_pan_data.collapsed = true;
        ui_panel_layout_reset();
        pcheck(!g_pan_data.placed && !g_pan_data.collapsed &&
               fabsf(g_pan_data.scale - 1.0f) < 0.001f && g_pan_data.visible,
               "RESET LAYOUT restores position, scale and collapse", "");
    }
    remove(cfg);
    menu_load_config();
    reset_defaults();
}



/* ===================================================================== */
/* 9. menus / panels: geometry, hit tests, ownership, persistence        */
/* ===================================================================== */
static bool rect_inside(Rectangle r, float w, float h) {
    return r.width > 0.0f && r.height > 0.0f && r.x >= -0.51f && r.y >= -0.51f &&
           r.x + r.width <= w + 0.51f && r.y + r.height <= h + 0.51f;
}

static float rect_overlap(Rectangle a, Rectangle b) {
    float x0 = fmaxf(a.x, b.x), x1 = fminf(a.x + a.width, b.x + b.width);
    float y0 = fmaxf(a.y, b.y), y1 = fminf(a.y + a.height, b.y + b.height);
    return (x1 > x0 + 0.01f && y1 > y0 + 0.01f) ? (x1 - x0) * (y1 - y0) : 0.0f;
}

static int rect_hits(const Rectangle *rs, int n, Vector2 p) {
    int hits = 0;
    for (int i = 0; i < n; i++)
        if (p.x >= rs[i].x && p.x <= rs[i].x + rs[i].width &&
            p.y >= rs[i].y && p.y <= rs[i].y + rs[i].height) hits++;
    return hits;
}

static void check_rows(const char *name, MenuLayout *L, float vw, float vh,
                       int expect_n, int expect_focus, bool panel_inside) {
    Rectangle rr[32];
    int n = L->n < 32 ? L->n : 32;
    int inside = 1, overlap = 0, hits_bad = 0, focus_bad = 0;
    int seen[32] = { 0 };
    for (int i = 0; i < n; i++) {
        rr[i] = L->row[i].r;
        if (L->row[i].focus >= 0) {
            if (!rect_inside(rr[i], vw, vh)) inside = 0;
            Vector2 c = { rr[i].x + rr[i].width * 0.5f, rr[i].y + rr[i].height * 0.5f };
            if (rect_hits(rr, n, c) != 1) hits_bad++;
            if (L->row[i].focus < 32) seen[L->row[i].focus]++;
        }
        for (int j = 0; j < i; j++)
            if (rect_overlap(rr[i], rr[j]) > 0.01f) overlap++;
    }
    for (int i = 0; i < expect_focus; i++) if (seen[i] != 1) focus_bad++;
    bool panel_ok = !panel_inside || rect_inside(L->panel, vw, vh);
    pcheck(L->n == expect_n && inside && overlap == 0 && hits_bad == 0 &&
           focus_bad == 0 && panel_ok,
           name,
           F("rows %d inside %d overlap %d hits %d focus %d panel %d", L->n, inside,
             overlap, hits_bad, focus_bad, (int)panel_ok));
}

static void check_music_layout(float vw, float vh) {
    if (sm_track_count() <= 0) {
        pnote("MUSIC layout skipped", "audio device / track render unavailable");
        return;
    }
    music_build_layout();
    MusicLayout *L = &g_ml;
    Rectangle all[24];
    int n = 0;
    for (int i = 0; i < L->nrow && n < 24; i++) all[n++] = L->row[i];
    Rectangle ctl[5] = { L->prev, L->next, L->mute, L->volume, L->back };
    for (int i = 0; i < 5; i++) if (n < 24) all[n++] = ctl[i];
    for (int c = 0; c < L->nchip && n < 24; c++) all[n++] = L->chip[c];
    int inside = 1, overlap = 0, hits_bad = 0;
    for (int i = 0; i < n; i++) {
        if (!rect_inside(all[i], vw, vh)) inside = 0;
        Vector2 c = { all[i].x + all[i].width * 0.5f, all[i].y + all[i].height * 0.5f };
        if (rect_hits(all, n, c) != 1) hits_bad++;
        for (int j = 0; j < i; j++) if (rect_overlap(all[i], all[j]) > 0.01f) overlap++;
    }
    pcheck(rect_inside(L->panel, vw, vh) && rect_inside(L->now, vw, vh) &&
           rect_inside(L->list, vw, vh) && rect_inside(L->desc, vw, vh) &&
           inside && overlap == 0 && hits_bad == 0 && L->nrow == sm_track_count(),
           "MUSIC layout: rows/transport/chips inside and non-overlapping",
           F("%dx%d: %d rows %d controls, inside %d overlap %d hits %d", (int)vw,
             (int)vh, L->nrow, n - L->nrow, inside, overlap, hits_bad));
}

static Rectangle g_probe_chrome = { 10.0f, 10.0f, 100.0f, 20.0f };
static bool probe_chrome_hit(Vector2 m) {
    return m.x >= g_probe_chrome.x && m.x <= g_probe_chrome.x + g_probe_chrome.width &&
           m.y >= g_probe_chrome.y && m.y <= g_probe_chrome.y + g_probe_chrome.height;
}

static void check_panels_at(float vw, float vh) {
    ui_scale_set_user(1.0f);
    ui_set_view(vw, vh);
    ui_panel_layout_reset();
    layout_ui(vw, vh);
    matter_bar_layout(g_bot_bar);
    topbar_layout();
    UiPanel *ps[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
    int inside = 1, overlap = 0, bar_overlap = 0, content_bad = 0;
    for (int i = 0; i < 3; i++) {
        if (!rect_inside(ps[i]->box, vw, vh)) inside = 0;
        Rectangle c = ui_panel_content(ps[i]);
        if (!rect_inside(c, vw, vh)) content_bad++;
        if (rect_overlap(ps[i]->box, g_top_bar) > 0.01f ||
            rect_overlap(ps[i]->box, g_bot_bar) > 0.01f) bar_overlap++;
        for (int j = 0; j < i; j++)
            if (rect_overlap(ps[i]->box, ps[j]->box) > 0.01f) overlap++;
    }
    pcheck(inside && overlap == 0 && bar_overlap == 0 && content_bad == 0,
           "three default panels fit the viewport without overlap or bar overlap",
           F("%.0fx%.0f inside %d overlap %d bar %d content %d", (double)vw,
             (double)vh, inside, overlap, bar_overlap, content_bad));

    /* bottom bar controls */
    Rectangle bars[9];
    int nb = 0;
    for (int i = 0; i < 5; i++) bars[nb++] = g_bl.chip[i];
    bars[nb++] = g_bl.emit;
    bars[nb++] = g_bl.charge;
    bars[nb++] = g_bl.reset;
    bars[nb++] = g_bl.rate;
    int binside = 1, bover = 0;
    for (int i = 0; i < nb; i++) {
        if (!rect_inside(bars[i], vw, vh)) binside = 0;
        for (int j = 0; j < i; j++) if (rect_overlap(bars[i], bars[j]) > 0.01f) bover++;
    }
    /* top bar buttons */
    Rectangle tb[6] = { g_tl.btn[0], g_tl.btn[1], g_tl.btn[2], g_tl.theme,
                        g_tl.help, g_tl.menu };
    int tinside = 1, tover = 0;
    for (int i = 0; i < 6; i++) {
        if (!rect_inside(tb[i], vw, vh)) tinside = 0;
        for (int j = 0; j < i; j++) if (rect_overlap(tb[i], tb[j]) > 0.01f) tover++;
    }
    pcheck(binside && bover == 0 && tinside && tover == 0,
           "bar buttons/chips are inside and non-overlapping",
           F("%.0fx%.0f bar %d/%d top %d/%d", (double)vw, (double)vh, binside,
             bover, tinside, tover));

    /* chrome hit test routing */
    Vector2 p_tab = { g_tl.btn[0].x + g_tl.btn[0].width * 0.5f,
                      g_tl.btn[0].y + g_tl.btn[0].height * 0.5f };
    Vector2 p_empty_top = { vw * 0.5f, g_top_h * 0.5f };
    Vector2 p_chip = { g_bl.chip[0].x + g_bl.chip[0].width * 0.5f,
                       g_bl.chip[0].y + g_bl.chip[0].height * 0.5f };
    Vector2 p_empty_bot = { vw * 0.5f, vh - g_bot_h * 0.5f };
    Vector2 p_panel = { g_pan_data.box.x + 10.0f, g_pan_data.box.y + 10.0f };
    int hits = (chrome_wants_mouse(p_tab) ? 1 : 0) +
               (chrome_wants_mouse(p_empty_top) ? 2 : 0) +
               (chrome_wants_mouse(p_chip) ? 4 : 0) +
               (chrome_wants_mouse(p_empty_bot) ? 8 : 0) +
               (chrome_wants_mouse(p_panel) ? 16 : 0);
    pcheck(hits == 5, "bar controls capture, empty bar areas fall through",
           F("mask 0x%x (want 0x5)", hits));
}

static void check_pointer_ownership(void) {
    ui_layout_set_bounds(64.0f, 58.0f);
    UiPanel a, b;
    ui_panel_reset(&a, true);
    ui_panel_reset(&b, true);
    ui_panel_set_content(&a, 240.0f, 160.0f);
    ui_panel_set_content(&b, 240.0f, 160.0f);
    ui_panel_set_pos(&a, 200.0f, 200.0f);
    ui_panel_set_pos(&b, 280.0f, 208.0f);
    ui_pointer_order_reset();
    ui_pointer_register(&a);
    ui_pointer_register(&b);
    ui_pointer_set_chrome_hit(probe_chrome_hit);
    ui_pointer_test_begin();
    ui_pointer_test_press((Vector2){ 320.0f, 212.0f });
    ui_pointer_begin_frame();
    Rectangle ca = ui_panel_input(&a);
    Rectangle cb = ui_panel_input(&b);
    bool one = ui_pointer_owner() == &b && b.dragging && !a.dragging &&
               ca.width == 0.0f && cb.width > 0.0f;
    float ax0 = a.box.x, ay0 = a.box.y, bx0 = b.box.x, by0 = b.box.y;
    ui_pointer_test_drag((Vector2){ 373.0f, 259.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&a);
    ui_panel_input(&b);
    bool moved = fabsf(a.box.x - ax0) < 0.01f && fabsf(a.box.y - ay0) < 0.01f &&
                 (fabsf(b.box.x - bx0) > 20.0f || fabsf(b.box.y - by0) > 20.0f);
    ui_pointer_test_release((Vector2){ 373.0f, 259.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&a);
    ui_panel_input(&b);
    bool released = !b.dragging && ui_pointer_owner() == NULL;
    ui_pointer_test_press((Vector2){ 20.0f, 15.0f });
    ui_pointer_begin_frame();
    ui_panel_input(&a);
    ui_panel_input(&b);
    bool chrome = ui_pointer_owner() == NULL && !a.dragging && !b.dragging;
    ui_pointer_test_release((Vector2){ 20.0f, 15.0f });
    ui_pointer_test_end();
    ui_pointer_set_chrome_hit(chrome_wants_mouse);
    layout_ui(1600.0f, 900.0f);
    pcheck(one && moved && released && chrome,
           "one press owns one panel; chrome controls win; release clears",
           F("one %d moved %d released %d chrome %d", (int)one, (int)moved,
             (int)released, (int)chrome));
}

static void sec_menus(void) {
    section("menus/panels: every screen's rows hit-test at 1600x900 and 1280x720");
    const float vw[2] = { 1600.0f, 1280.0f };
    const float vh[2] = { 900.0f, 720.0f };
    for (int k = 0; k < 2; k++) {
        ui_scale_set_user(1.0f);
        ui_set_view(vw[k], vh[k]);
        MenuLayout L;
        build_title(&L);
        check_rows("TITLE: six rows, inside, no overlap, unique hit",
                   &L, vw[k], vh[k], 6, 6, false);
        build_pause(&L);
        check_rows("PAUSE: six rows, inside the panel", &L, vw[k], vh[k], 6, 6, true);
        build_settings(&L);
        check_rows("SETTINGS: 14 focus rows + headers, inside the panel",
                   &L, vw[k], vh[k], 19, 14, true);
        {
            int row7 = -1;
            for (int i = 0; i < L.n; i++) if (L.row[i].focus == 7) row7 = i;
            Rectangle f = row7 >= 0 ? cap_field_rect(&L.row[row7])
                                    : (Rectangle){ 0, 0, 0, 0 };
            bool inch = row7 >= 0 &&
                        f.x >= L.row[row7].r.x && f.x + f.width <=
                        L.row[row7].r.x + L.row[row7].r.width &&
                        f.y >= L.row[row7].r.y && f.y + f.height <=
                        L.row[row7].r.y + L.row[row7].r.height;
            Vector2 fc = { f.x + f.width * 0.5f, f.y + f.height * 0.5f };
            Rectangle rr[24];
            for (int i = 0; i < L.n && i < 24; i++) rr[i] = L.row[i].r;
            bool onehit = rect_hits(rr, L.n < 24 ? L.n : 24, fc) == 1;
            pcheck(inch && onehit, "MAX PARTICLES field lies inside row 7 and hit-tests once",
                   F("field %.1fx%.1f inside %d hit %d", (double)f.width,
                     (double)f.height, (int)inch, (int)onehit));
        }
        build_credits(&L);
        check_rows("CREDITS: one BACK row, inside the panel", &L, vw[k], vh[k], 1, 1, true);
        build_guide(&L);
        bool guide_ok = rect_inside(L.panel, vw[k], vh[k]) &&
                        rect_inside(L.back_btn, vw[k], vh[k]) &&
                        rect_inside(L.guide_view, vw[k], vh[k]) &&
                        L.guide_view.x >= L.panel.x && L.guide_view.y >= L.panel.y &&
                        L.guide_view.x + L.guide_view.width <=
                        L.panel.x + L.panel.width &&
                        L.guide_view.y + L.guide_view.height <=
                        L.panel.y + L.panel.height;
        pcheck(guide_ok, "GUIDE panel/back button/viewport fit the screen",
               F("%.0fx%.0f", (double)vw[k], (double)vh[k]));
        check_music_layout(vw[k], vh[k]);
        check_panels_at(vw[k], vh[k]);
    }

    /* panel persistence and reset */
    {
        ui_panel_layout_reset();
        g_pan_data.x = 123.5f; g_pan_data.y = 77.25f; g_pan_data.scale = 1.25f;
        g_pan_data.collapsed = true; g_pan_data.placed = true;
        ui_panel_place(&g_pan_data, g_pan_data.x, g_pan_data.y);
        FILE *f = fopen("tests/probe_panel.cfg", "w");
        bool saved = false;
        if (f) { ui_panel_layout_save(f); fclose(f); saved = true; }
        ui_panel_layout_reset();
        FILE *in = fopen("tests/probe_panel.cfg", "r");
        int loaded = 0;
        if (in) {
            char line[256];
            while (fgets(line, sizeof(line), in)) {
                char *eq = strchr(line, '=');
                if (!eq) continue;
                *eq = '\0';
                char *val = eq + 1;
                size_t vl = strlen(val);
                while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r'))
                    val[--vl] = '\0';
                if (ui_panel_layout_load(line, val)) loaded++;
            }
            fclose(in);
        }
        pcheck(saved && loaded == 3 &&
               fabsf(g_pan_data.x - 123.5f) < 0.01f &&
               fabsf(g_pan_data.y - 77.25f) < 0.01f &&
               fabsf(g_pan_data.scale - 1.25f) < 0.001f &&
               g_pan_data.collapsed && g_pan_data.placed,
               "panel position/scale/collapse round-trip through the cfg writer",
               F("%d records", loaded));
        remove("tests/probe_panel.cfg");
        ui_panel_layout_reset();
        pcheck(!g_pan_data.placed && !g_pan_data.collapsed &&
               fabsf(g_pan_data.scale - 1.0f) < 0.001f && g_pan_data.visible,
               "RESET LAYOUT returns the default grid", "");
    }

    check_pointer_ownership();

    /* at 145% UI scale the three panels cannot all fit on 720p: record it */
    {
        int overlapped = 0;
        for (int k = 0; k < 2; k++) {
            ui_scale_set_user(1.45f);
            ui_set_view(vw[k], vh[k]);
            ui_panel_layout_reset();
            layout_ui(vw[k], vh[k]);
            UiPanel *ps[3] = { &g_pan_data, &g_pan_phys, &g_pan_world };
            float area = 0.0f;
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < i; j++)
                    area += rect_overlap(ps[i]->box, ps[j]->box);
            if (area > 0.5f) overlapped++;
            ui_panel_layout_reset();
        }
        ui_scale_set_user(1.0f);
        if (overlapped)
            pnote("UI SCALE 145% panel overlap",
                  "at 145%% on %s the three default panels overlap (auto layout cannot fit); "
                  "panels remain draggable/collapsible", "1600x900 and 1280x720");
    }
    ui_scale_set_user(1.0f);
    ui_set_view(1600.0f, 900.0f);
    ui_panel_layout_reset();
    layout_ui(1600.0f, 900.0f);
}

/* ===================================================================== */
/* 10. music                                                             */
/* ===================================================================== */
static void sec_music(void) {
    section("music: six rendered tracks, loop seam, levels, transport, auto-cycle");
    int n = sm_track_count();
    pcheck(n == 6 && menu_music_track_count() == n,
           "six tracks are rendered and listed by the MUSIC screen",
           F("engine %d, menu %d", n, menu_music_track_count()));
    if (n <= 0) {
        pnote("music checks skipped", "no audio device / renderer");
        return;
    }
    int levels_ok = 1, dur_ok = 1, copy_ok = 1;
    for (int i = 0; i < n; i++) {
        float peak = 0.0f, rms = 0.0f, seam = 0.0f;
        sm_track_stats(i, &peak, &rms, &seam);
        float pdb = 20.0f * log10f(fmaxf(peak, 1e-9f));
        float rdb = 20.0f * log10f(fmaxf(rms, 1e-9f));
        const Song *sg = g_tr[i].song;
        float spb = 60.0f / (float)sg->bpm;
        float expect = (float)(sg->bars < 12 ? 12 : sg->bars) * 4.0f * spb;
        if (expect > SM_MAX_SEC) expect = SM_MAX_SEC;
        float got = sm_track_length_at(i);
        float target_db = sg->rms_db;
        if (pdb > -2.90f || pdb < -6.0f || rdb < -15.70f || rdb > -13.90f) levels_ok = 0;
        if (fabsf(rdb - target_db) > 0.5f) levels_ok = 0;
        if (seam > 0.05f) levels_ok = 0;
        if (fabsf(got - expect) > 0.02f) dur_ok = 0;
        if (!menu_music_blurb(i) || strlen(menu_music_blurb(i)) < 20 ||
            !menu_music_where(i) || !strstr(menu_music_where(i), "rotation")) copy_ok = 0;
        if (i == 0)
            pmeasure("track table", "%s / %d BPM / %.2f s / peak %.2f dBFS / rms %.2f dBFS / seam %.4f",
                     sm_track_name_at(i), sm_track_bpm_at(i), (double)got,
                     (double)pdb, (double)rdb, (double)seam);
    }
    pcheck(levels_ok, "tracks stay inside the normalisation windows and loop seam", "");
    pcheck(dur_ok, "rendered length matches bars x tempo for every track", "");
    pcheck(copy_ok, "every track has a unique character and 'heard in' line", "");

    sm_play_track(3);
    bool play_ok = sm_track_index() == 3 &&
                   !strcmp(sm_track_name(), sm_track_name_at(3));
    sm_next();
    int nx = sm_track_index();
    sm_prev();
    int pv = sm_track_index();
    sm_play_track(0);
    sm_prev();
    int wrap = sm_track_index();
    pcheck(play_ok && nx == 4 && pv == 3 && wrap == n - 1,
           "jukebox transport: play, next, prev, wrap",
           F("play %d next %d prev %d wrap %d", (int)play_ok, nx, pv, wrap));

    sm_set_volume(99);
    int vhi = sm_volume();
    sm_set_volume(-3);
    int vlo = sm_volume();
    sm_set_volume(9);
    bool m0 = sm_muted();
    sm_toggle_mute();
    bool m1 = sm_muted();
    sm_toggle_mute();
    pcheck(vhi == 12 && vlo == 0 && m1 != m0 && sm_muted() == m0,
           "volume clamps 0..12 and mute toggles", F("%d/%d", vhi, vlo));

    /* auto-cycle: 60 s, track end, off; forced by moving the start clock */
    sm_play_track(0);
    sm_set_autocycle(60.0f);
    g_track_start = GetTime() - 61.0;
    int b1 = sm_track_index();
    sm_update();
    int a1 = sm_track_index();
    bool auto1 = sm_last_change_auto();
    sm_set_autocycle(-1.0f);
    g_track_start = GetTime() - ((double)g_tr[sm_track_index()].dur + 0.5);
    int b2 = sm_track_index();
    sm_update();
    int a2 = sm_track_index();
    sm_set_autocycle(0.0f);
    g_track_start = GetTime() - 1000.0;
    int b3 = sm_track_index();
    sm_update();
    int a3 = sm_track_index();
    sm_set_autocycle(120.0f);
    sm_next();
    bool manual = !sm_last_change_auto();
    pcheck(a1 == (b1 + 1) % n && auto1 &&
           a2 == (b2 + 1) % n && a3 == b3 && manual,
           "auto-cycle 60 s / track end / off and manual skip",
           F("%d->%d auto %d, %d->%d, off %d->%d, manual %d", b1, a1, (int)auto1,
             b2, a2, b3, a3, (int)manual));

    /* the restart path used when a loop ends (sample seam is already proven) */
    {
        if (sm_muted()) sm_toggle_mute();
        int cur = sm_track_index();
        StopSound(g_tr[cur].snd);
        sm_update();
        pcheck(IsSoundPlaying(g_tr[cur].snd),
               "the transport restarts the current track after it ends", "");
    }
}

/* ===================================================================== */
/* 11. determinism / soak                                                */
/* ===================================================================== */
static uint64_t det_protocol(int mode) {
    matter_init(4242u);
    matter_set_max_particles(20000);
    M.world_preset = MAT_WORLD_CLOT;
    matter_set_size(MAT_SIZE_MEDIUM);
    matter_set_accuracy(mode);
    M.bonds = true;
    matter_weld_bonds();
    for (int i = 0; i < 600; i++) matter_step();
    return hash_sim(1);
}

typedef struct {
    DWORD cb, PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage, PeakPagefileUsage, PrivateUsage;
} ProbeMem;

typedef BOOL (WINAPI *PGetMemInfo)(HANDLE, void *, DWORD);

static size_t probe_rss(void) {
    static PGetMemInfo fn = NULL;
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE h = LoadLibraryA("psapi.dll");
        if (h) {
            FARPROC p = GetProcAddress(h, "GetProcessMemoryInfo");
            if (p) memcpy(&fn, &p, sizeof(fn));
        }
    }
    if (!fn) return 0;
    ProbeMem pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = (DWORD)sizeof(pmc);
    if (!fn(GetCurrentProcess(), &pmc, (DWORD)sizeof(pmc))) return 0;
    return (size_t)pmc.WorkingSetSize;
}

static void soak_body(int steps, FILE *out, const char *tag, int fast) {
    matter_init(777u);
    /* start from the shipped defaults: an earlier section may have left
       bonds/heat/accuracy on, and a bonded 20k world is not the fluid soak */
    params_defaults();
    matter_set_accuracy(fast ? MAT_ACC_FAST : MAT_ACC_EXACT);
    matter_set_max_particles(20000);
    M.world_preset = MAT_WORLD_CLOT;
    matter_set_size(MAT_SIZE_LARGE);
    int n0 = M.count, cap0 = M.cap;
    size_t rss0 = probe_rss();
    double acc0 = M.step_acc;
    int bad = 0;
    float maxsp = 0.0f;
    double t0 = perf_now_ms();
    for (int i = 0; i < steps; i++) {
        matter_step();
        if ((i + 1) % 5000 == 0 || i + 1 == steps) {
            build_grid();
            bad += particle_errors(!M.wrap, 1e-3f);
            bad += grid_errors(NULL, 0);
            if (M.count != n0 || M.cap != cap0) bad++;
            for (int j = 0; j < M.count; j += 97) {
                float sp = sqrtf(M.p[j].vx * M.p[j].vx + M.p[j].vy * M.p[j].vy);
                if (sp > maxsp) maxsp = sp;
            }
            if (out)
                fprintf(out, "%s  step %6d  count %d cap %d bad %d rss %llu KB\n",
                        tag, i + 1, M.count, M.cap, bad,
                        (unsigned long long)(probe_rss() / 1024));
        }
    }
    double el = (perf_now_ms() - t0) * 0.001;
    size_t rss1 = probe_rss();
    matter_stats_tick(0.25f);
    bool stats = isfinite(M.avg_speed) && isfinite(M.crystallinity) &&
                 isfinite(M.mean_coord) && isfinite(M.avg_bond_strain) &&
                 M.phase >= 0 && M.phase <= 3;
    long long delta = (long long)(M.step_acc - acc0 - (double)steps);
    if (out) {
        fprintf(out, "%s  RESULT steps=%d count=%d/%d cap=%d/%d bad=%d maxspeed=%.2f "
                     "elapsed=%.1f s (%.0f steps/s) rss0=%llu KB rss1=%llu KB "
                     "stats=%d stepacc=%lld\n",
                tag, steps, M.count, n0, M.cap, cap0, bad, (double)maxsp, el,
                steps / (el > 1e-9 ? el : 1e-9),
                (unsigned long long)(rss0 / 1024), (unsigned long long)(rss1 / 1024),
                (int)stats, delta);
        fflush(out);
    }
    pmeasure(tag, "steps %d, %.1f s, %.0f steps/s, rss %.1f -> %.1f MB, bad %d, max|v| %.1f",
             steps, el, steps / (el > 1e-9 ? el : 1e-9), (double)(rss0 / 1048576.0),
             (double)(rss1 / 1048576.0), bad, (double)maxsp);
    pcheck(bad == 0 && M.count == n0 && M.cap == cap0 && maxsp <= VMAX + 1e-3f &&
           stats && delta == 0 && (rss0 == 0 || rss1 <= rss0 + 8 * 1024 * 1024),
           "soak: finite, capacity stable, no leak",
           F("%d particles, %d steps, bad %d, max|v| %.1f, rss +%.1f MB", n0, steps,
             bad, (double)maxsp,
             (double)((double)rss1 - (double)rss0) / 1048576.0));
}

static void sec_determinism(void) {
    section("determinism: EXACT repeatability, FAST repeatability, long soak");
    uint64_t e1 = det_protocol(MAT_ACC_EXACT);
    uint64_t e2 = det_protocol(MAT_ACC_EXACT);
    uint64_t f1 = det_protocol(MAT_ACC_FAST);
    uint64_t f2 = det_protocol(MAT_ACC_FAST);
    uint64_t e3 = det_protocol(MAT_ACC_EXACT);
    matter_set_accuracy(MAT_ACC_EXACT);
    pmeasure("state hashes", "EXACT %016llx / %016llx, FAST %016llx / %016llx, EXACT again %016llx",
             (unsigned long long)e1, (unsigned long long)e2,
             (unsigned long long)f1, (unsigned long long)f2,
             (unsigned long long)e3);
    pcheck(e1 == e2 && e3 == e1, "EXACT state hash is repeatable in-process", "");
    pcheck(f1 == f2, "FAST state hash is repeatable in-process (same binary)", "");
    pcheck(e1 != f1, "FAST hash differs from EXACT (expected for the throughput mode)", "");
    /* the FAST worker pool must not leak its per-thread body copies when the
       user toggles SIM ACCURACY back and forth */
    {
        matter_set_accuracy(MAT_ACC_EXACT);
        size_t r0 = probe_rss();
        for (int i = 0; i < 20; i++) {
            matter_set_accuracy(MAT_ACC_FAST);
            matter_set_accuracy(MAT_ACC_EXACT);
        }
        size_t r1 = probe_rss();
        pcheck(r0 == 0 || r1 <= r0 + 8 * 1024 * 1024,
               "20 FAST/EXACT toggles do not leak pool memory",
               F("rss %.1f -> %.1f MB", (double)(r0 / 1048576.0),
                 (double)(r1 / 1048576.0)));
        matter_set_accuracy(MAT_ACC_EXACT);
    }
    soak_body(3000, g_out, "short soak 20k", 0);
}


static void probe_panels_init(void) {
    ui_panel_reset(&g_pan_data, true);
    ui_panel_reset(&g_pan_phys, true);
    ui_panel_reset(&g_pan_world, true);
    ui_panel_attach(&g_pan_data, "panel_data", 14.0f, 74.0f);
    ui_panel_attach(&g_pan_phys, "panel_phys", 0.0f, 74.0f);
    ui_panel_attach(&g_pan_world, "panel_world", 0.0f, 74.0f);
}

static uint64_t file_hash(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint64_t h = 0xcbf29ce484222325ULL;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) h = p_fnv(h, buf, n);
    fclose(f);
    return h;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";
    bool only_sched = !strcmp(mode, "--sched");
    bool only_settings = !strcmp(mode, "--settings");
    bool hash_mode = !strcmp(mode, "--hash");
    bool soak_mode = !strcmp(mode, "--soak");
    bool debug_mode = only_sched || only_settings;
    SetTraceLogLevel(LOG_NONE);
    _mkdir("docs");
    _mkdir("docs/verify_final");

    if (hash_mode) {
        matter_init(4242u);
        uint64_t e = det_protocol(MAT_ACC_EXACT);
        uint64_t f = det_protocol(MAT_ACC_FAST);
        printf("MATTER determinism digests (seed 4242, 12k MEDIUM CLOT, 600 steps + bonds)\n");
        printf("EXACT %016llx\nFAST  %016llx\n",
               (unsigned long long)e, (unsigned long long)f);
        matter_shutdown();
        return 0;
    }
    if (soak_mode) {
        int steps = argc > 2 ? atoi(argv[2]) : 50000;
        if (steps < 100) steps = 100;
        char path[160];
        snprintf(path, sizeof(path), "docs/verify_final/soak_%d.txt", steps);
        FILE *f = fopen(path, "w");
        if (!f) f = stdout;
        g_out = f;
        plog("MATTER 20k-particle soak (LARGE CLOT, seed 777)\n");
        bool fast = argc > 3 && !strcmp(argv[3], "fast");
        soak_body(steps, f, "soak 20k", fast ? 1 : 0);
        plog("result: %s\n", g_fail ? "FAIL" : "PASS");
        if (f != stdout) fclose(f);
        matter_shutdown();
        return g_fail ? 1 : 0;
    }

    g_out = fopen(debug_mode ? "docs/verify_final/probe_debug.txt"
                             : "docs/verify_final/final_mechanics.txt", "w");
    plog("MATTER final mechanics audit - in-process probe\n");
    plog("build: %s %s   sources compiled into the probe\n\n", __DATE__, __TIME__);
    uint64_t owner_cfg = file_hash("build/matter.cfg");
    matter_init(4242u);
    if (!debug_mode) {
        sec_bounds();
        sec_forces();
        sec_grid();
        sec_bonds();
        sec_phase();
        sec_worlds();
        sec_saveload();
    }
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(1600, 900, "MATTER final probe");
    bool sm_inited = false;
    if (IsWindowReady()) {
        SetTargetFPS(0);
        ui_init();
        ui_scale_set_user(1.0f);
        ui_set_view(1600.0f, 900.0f);
        g_cam.vw = 1600.0f; g_cam.vh = 900.0f; g_cam.zoom = 1.0f;
        g_top_h = 64.0f; g_bot_h = matter_bar_height();
        probe_panels_init();
        layout_ui(1600.0f, 900.0f);
        camera_fit();
        if (only_sched) sec_scheduler();
        else if (only_settings) sec_settings();
        else {
            sec_scheduler();
            sm_init(SM_STYLE_MATTER, 4242u);
            sm_inited = true;
            sec_menus();
            sec_music();
        }
    } else {
        pnote("UI sections skipped", "no window/GL context available in this session");
    }
    if (!debug_mode) sec_determinism();
    if (owner_cfg)
        pcheck(file_hash("build/matter.cfg") == owner_cfg,
               "the owner's build/matter.cfg was not touched", "");
    else
        pnote("owner config hash skipped", "build/matter.cfg not found from this cwd");
    plog("\nchecks: %d   failures: %d   notes/limitations: %d\n", g_no, g_fail, g_notes);
    plog("result: %s\n", g_fail ? "FAIL" : "PASS");
    if (sm_inited) sm_shutdown();
    matter_shutdown();
    if (IsWindowReady()) { ui_shutdown(); CloseWindow(); }
    if (g_out) fclose(g_out);
    return g_fail ? 1 : 0;
}




