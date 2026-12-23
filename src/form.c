/* The PLAY page's picture and game: see form.h. */
#include "form.h"

#include <math.h>
#include <string.h>

#include "gfx.h"
#include "visual.h"

#define PI 3.14159265f
Form form;

void form_new(int level)
{
    memset(&form, 0, sizeof form);
    form.level = level < 1 ? 1 : level;
    for (int v = 0; v < NV; v++)
        form.last[v] = -99.0, form.rip[v] = -1.f;
}

int form_found(void)
{
    int n = 0;
    for (int i = 0; i < NTIMB; i++)
        n += form.rank[i] > 0;
    return n;
}

int form_pairs(void)
{
    int n = 0;
    for (int i = 0; i < NBOND; i++)
        n += form.pair[i];
    return n;
}

void form_choose(int v, int dir)
{
    form.set[v] = 1, form.plain = 0;
    for (int i = 0; i <= NTIMB; i++) {
        form.on[v] = (form.on[v] + dir + NTIMB + 1) % (NTIMB + 1);
        if (!form.on[v] || form.rank[form.on[v] - 1])
            return;
    }
}

static int bond_at(int v, int u) /* the pair two drums' timbres make, or -1 */
{
    int x = (form_worn(v) & 255) - 1, y = (form_worn(u) & 255) - 1;
    for (int i = 0; i < NBOND && v != u; i++)
        if ((bond_of[i][0] == x && bond_of[i][1] == y) || (bond_of[i][0] == y && bond_of[i][1] == x))
            return i;
    return -1;
}
int form_mate(int v)
{
    for (int u = 0; u < NV; u++)
        if (bond_at(v, u) >= 0)
            return u;
    return -1;
}
int form_bond(int held, const float open[NV], int *a, int *b)
{
    for (int v = 0; v < NV; v++)
        for (int u = v + 1; u < NV; u++)
            if (held >> v & held >> u & 1 && open[v] > 0.4f && open[u] > 0.4f && bond_at(v, u) >= 0) {
                *a = v, *b = u;
                return bond_at(v, u) + 1;
            }
    return 0;
}

int form_next(int held, int v)
{
    for (int i = 1; i < NV && held >> v & 1; i++)
        if (held >> (v + i) % NV & 1)
            return (v + i) % NV;
    return -1;
}

int form_worn(int v)
{
    int id = form.on[v];
    return form.plain || id < 1 || id > NTIMB || !form.rank[id - 1] ? 0 : id | form.rank[id - 1] << 8;
}

int form_play(int v, double now, float much)
{
    double off = fabs(now - floor(now + 0.5));
    if (now >= form.last[v] && now - form.last[v] < 0.45) /* hammering does not count twice */
        return 0;
    form.last[v] = now;
    form.grow[v] += much * (off < 0.27 ? 1.f : 0.35f) / 8.f;
    if (form.grow[v] < 0.999f)
        return 0;
    form.grow[v] = 0.f;
    form.level++;
    int best = -1, other = form.set[v] || form.linked ? -1 : form.on[v] - 1;
    for (int i = 0; i < NTIMB; i++) { /* the least known one, from where this drum's own five begin: not what it has on */
        int id = (i + v * 5 + form.level) % NTIMB;
        if (id != other && (best < 0 || form.rank[id] < form.rank[best]))
            best = id;
    }
    if (form.rank[best] < 3)
        form.rank[best]++;
    form.got = best + 1;
    if (!form.set[v] && !form.linked)
        form.on[v] = best + 1, form.plain = 0;
    return 1;
}

/* ---- the picture */

#define PER 14             /* points across a section */
#define NP (NV * PER + 1)  /* and across the sheet */
#define NL 15              /* its lines, from the near edge (0) back to the horizon */
#define CX 320.f
#define CY 206.f
#define TOP 80.f
#define LOW 338.f
static const uint32_t water = 0x0d0d14;
/* the dusky colours a section goes to while something is done to its drum */
static const uint32_t dusky[NV] = {0x9a5cff, 0xe86c9a, 0x5cc8b8, 0x6c8cff, 0xc89aff};
static float stand[NV], soft[NV], tear[NV], echo[NV], turn[NV], bloom[NV], fx[NV][NTEX], step_[NV], curl[NV];
#define NSHAPE (1 + NTIMB + NBOND)
static float kind[NV][NSHAPE]; /* how much of each shape: the plain one, then the timbres' own; adding up to 1 */
static float spin_;
static float footx[NV], footy[NV];

void form_foot(int v, float *x, float *y) { *x = footx[v], *y = footy[v]; }

static float hash(int a, int b)
{
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xffff) / 32768.f - 1.f;
}

static float gon(int n, float a) /* a polygon, a corner at a = 0 */
{
    float w = 2.f * PI / n, r = a - floorf(a / w) * w - 0.5f * w;
    return cosf(0.5f * w) / cosf(r);
}
/* the shapes, as a radius at an angle from pointing straight out: the plain round, then a timbre each. The button has all of
 * it, the section the half that points away */
static float radius(int k, float a)
{
    float s;
    if (k > NTIMB) /* a secret pair's: both its timbres' at once, whichever is further out */
        return fmaxf(radius(1 + bond_of[k - NTIMB - 1][0], a), radius(1 + bond_of[k - NTIMB - 1][1], a + PI * 0.125f)) * 1.04f;
    switch (k) {
    case 1: s = fabsf(cosf(3.f * a)); return 0.80f + 0.40f * s * s * s;           /* GLIMM: a thin star */
    case 2: return 1.22f * gon(4, a);                                              /* FERRIL: a plate on its corner */
    case 3: return 0.96f + 0.16f * cosf(3.f * a);                                  /* NACREON: three soft lobes */
    case 4: return cosf(8.f * a) > 0.f ? 1.12f : 0.88f;                            /* TIKKERN: teeth */
    case 5: return 1.42f * gon(3, a);                                              /* THRUMA: a wedge */
    case 6: s = acosf(cosf(5.f * a)) / PI; return 1.26f - 0.50f * s;               /* VOLTIC: five points */
    case 7: return 1.02f + 0.05f * cosf(12.f * a);                                 /* SILTANE: round, all grains */
    case 8: return 0.94f + 0.24f * cosf(2.f * a);                                  /* OXBOW: there and back */
    case 9: return 1.14f * gon(6, a);                                              /* PRISMATE: six sides */
    case 10: s = fabsf(cosf(2.f * a)); return s > 0.35f ? 1.12f : 0.84f;           /* LACUNE: four pieces */
    case 11: return 1.f + 0.17f * hash((int)floorf(fabsf(a) * 3.5f + 0.5f), 5);    /* STATICLE: broken edges */
    case 12: return 0.98f + 0.12f * cosf(5.f * a) + 0.07f * cosf(3.f * a + spin_); /* AURORAL: a slow curtain */
    default: return 1.f;
    }
}
static float drum_radius(int v, float a)
{
    float r = 0.f;
    for (int i = 0; i < NSHAPE; i++)
        if (kind[v][i] > 0.004f)
            r += kind[v][i] * radius(i, a);
    return r;
}
/* how far a section swells out at f across it (0..1) */
static float swell(int v, float f)
{
    float in = fmaxf(0.f, sinf(PI * f)), r = drum_radius(v, (f - 0.5f) * PI), r3 = r * r * r;
    return powf(in, 0.7f) * (0.15f + 0.80f * fminf(r3, 1.6f));
}

/* c across the sheet, -1..1; out from the horizon in pixels; how curled there, 0..1; the near half or its mirror */
static void at_(float c, float out, float b, int above, float *x, float *y)
{
    float a = c * PI * 0.5f, near_ = powf(fmaxf(out, 1.f) / 100.f, 0.6f);
    float fx_ = c * 300.f * (0.50f + 0.50f * near_), rx = sinf(a) * out * 2.15f, ry = cosf(a) * out;
    *x = fmaxf(6.f, fminf(SCREEN_W - 6.f, CX + fx_ + (rx - fx_) * b));
    float dy = out + (ry - out) * b;
    *y = above ? fmaxf(TOP, CY - dy) : fminf(LOW, CY + dy);
}

static void lit(float x0, float y0, float x1, float y1, uint32_t c, float light, int halo)
{
    light = light > 1.f ? 1.f : light < 0.f ? 0.f : light;
    if (halo) /* a filament: the glow, then the wire */
        gfx_line(x0, y0, x1, y1, 5.f, gfx_mix(water, c, 0.22f * light));
    gfx_line(x0, y0, x1, y1, halo ? 1.8f : 1.f, gfx_mix(water, c, light));
}

static void fill(const float *x, const float *y, int n, uint32_t c, int alpha)
{
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < n; i++)
        lo = fminf(lo, y[i]), hi = fmaxf(hi, y[i]);
    for (int j = (int)ceilf(lo); j <= (int)hi; j++) {
        float l = 1e9f, r = -1e9f;
        for (int i = 0; i < n; i++) {
            int m = (i + 1) % n;
            if ((y[i] <= j) == (y[m] <= j))
                continue;
            float e = x[i] + (x[m] - x[i]) * (j - y[i]) / (y[m] - y[i]);
            l = fminf(l, e), r = fmaxf(r, e);
        }
        if (r >= l)
            gfx_fill_a((int)l, j, (int)r - (int)l + 1, 1, c, alpha);
    }
}

void form_wire(float x0, float y0, float x1, float y1, int v, uint32_t c, float light)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy) + 0.01f, lx = x0, ly = y0;
    int n = 6 + (int)(len / 12.f);
    for (int i = 1; i <= n; i++) {
        float z = (float)i / n, w = 9.f * sinf(PI * z) * soft[v] * vis_at(v, z * 0.6f);
        float x = x0 + dx * z - dy / len * w, y = y0 + dy * z + dx / len * w;
        lit(lx, ly, x, y, c, light, 1);
        lx = x, ly = y;
    }
}

/* the value of a thing each drum has at point i, run together where two sections meet */
static float across(const float *of, int i)
{
    float at = (float)i / PER - 0.5f;
    int a = at < 0.f ? 0 : at >= NV - 1 ? NV - 2 : (int)at;
    float f = at - a;
    f = f < 0.f ? 0.f : f > 1.f ? 1.f : f;
    f = f < 0.25f ? 0.f : f > 0.75f ? 1.f : (f - 0.25f) * 2.f;
    return of[a] + (of[a + 1] - of[a]) * f * f * (3.f - 2.f * f);
}

void form_key(int v, float cx, float cy, uint32_t c, int down)
{
    enum { N = 72 };
    float x[N], y[N], size = 15.f * (1.f + 0.10f * soft[v]);
    for (int i = 0; i < N; i++) { /* pointing up, to the sheet */
        float a = (i <= N / 2 ? i : i - N) * 2.f * PI / N, r = size * drum_radius(v, a);
        x[i] = cx + sinf(a) * r, y[i] = cy - cosf(a) * r;
    }
    if (down)
        fill(x, y, N, c, 255);
    float grains = kind[v][7], gaps = kind[v][10];
    for (int i = 0; i < N; i++) {
        int m = (i + 1) % N;
        if ((grains > 0.5f && i % 4 > 1) || (gaps > 0.5f && fabsf(cosf(4.f * PI * i / N)) < 0.35f))
            continue;
        gfx_line(x[i], y[i], x[m], y[m], 2.f, c);
    }
}

void form_draw(double now, const float flash[NV], const float rows[NV][NROW], const uint32_t col[NV], const int tex[NV], int held,
               const float open[NV])
{
    static int was[NV], tears[NV], with[NV];
    static float mixed[NV], lock[NV], stir[NV], well[NV], hush[NV];
    static int tied[NV];
    int shapes[NV];
    uint32_t glow[NV];
    static float X[2][NL][NP], Y[2][NL][NP];
    float t = (float)fmod(now, 6400.0);
    uint32_t hue[NV];
    float wove[NV];
    spin_ = t * PI / 32.f;
    for (int v = 0; v < NV; v++) {
        wove[v] = (form_worn(v) >> 8) / 3.f; /* how deep its timbre goes */
        int down = held >> v & 1, any = 0, id = (form_worn(v) & 255) - 1;
        soft[v] += (fmaxf(flash[v], 0.6f * vis_level(v)) - soft[v]) * 0.25f;
        if (rows[v][ROW_GLITCH] > tear[v] + 0.3f)
            tears[v]++;
        tear[v] = rows[v][ROW_GLITCH], echo[v] = rows[v][ROW_STUT];
        for (int i = 0; i < NTEX; i++)
            fx[v][i] += ((tex[v] >> i & 1) - fx[v][i]) * 0.14f, any |= tex[v] >> i & 1;
        turn[v] += ((float)any - turn[v]) * 0.07f;
        if (was[v] != form.on[v]) /* a timbre taken on */
            was[v] = form.on[v], bloom[v] = form.on[v] ? 1.f : 0.f;
        bloom[v] *= 0.975f;
        well[v] += ((float)form.well[v] - well[v]) * 0.12f; /* (it comes slowly, as everything here) */
        if (well[v] > 0.9f)
            form.well[v] = 0;
        hush[v] += ((float)(form.hush && form.rip[v] < 0.f) - hush[v]) * 0.08f;
        /* its shape: the timbre's, and what the hands do draws it on into another */
        int shape = id < 0 ? 0 : id + 1;
        if (tex[v])
            shape = tex[v] >> TX_HOLLOW & 1 ? 10 : tex[v] >> TX_BEND & 1 ? 8 : tex[v] >> TX_DUST & 1 ? 7 : 6;
        shapes[v] = shape;
        float to = 0.16f + 0.26f * form.grow[v] + 0.22f * soft[v] + 0.42f * down + 0.10f * open[v] + 0.25f * bloom[v] + 0.35f * well[v];
        stand[v] += ((to > 1.f ? 1.f : to) - stand[v]) * (to > stand[v] ? 0.22f : 0.07f); /* up at once, down slowly */
        /* the sheet there and back in eight bars, each section behind the last; one that is held closes */
        float lean = 0.44f + 0.26f * sinf(t * PI / 64.f - v * 0.35f) + 0.16f * down + 0.12f * bloom[v];
        curl[v] += (fmaxf(0.16f, fminf(0.84f, lean)) - curl[v]) * 0.05f;
        step_[v] += (fmaxf(open[v] > 0.4f ? (open[v] - 0.4f) / 0.6f : 0.f, 0.5f * tear[v]) - step_[v]) * 0.3f;
        hue[v] = gfx_mix(col[v], dusky[v], 0.8f * turn[v]);
    }
    static const uint32_t tint[NBOND] = {0x9fe8ff, 0xff7a4a, 0xd79bff, 0xc8ff8a, 0x5a7cff, 0xff8ad8};
    int A = -1, B = -1, bond = form_bond(held, open, &A, &B);
    for (int v = 0; v < NV; v++) { /* two held take on each other's shape and colour, further the longer they are */
        int u = form_next(held, v);
        float d = u < 0 ? 0.f : 0.25f + 0.25f * fminf(open[v], open[u]);
        for (int i = 0; i < NSHAPE; i++)
            kind[v][i] += ((i == shapes[v]) * (1.f - d) + (u >= 0 && i == shapes[u]) * d - kind[v][i]) * 0.08f;
        mixed[v] += (d - mixed[v]) * 0.06f;
        if (u >= 0)
            with[v] = u;
        glow[v] = gfx_mix(hue[v], hue[with[v]], mixed[v]);
        int in = bond && (v == A || v == B); /* a secret pair, locked: one shape, one colour */
        if (in)
            tied[v] = bond - 1;
        lock[v] += ((float)in - lock[v]) * 0.05f;
        glow[v] = gfx_mix(glow[v], tint[tied[v]], 0.75f * lock[v]);
        for (int i = 0; i < NSHAPE && in; i++)
            kind[v][i] += ((i == NTIMB + bond) - kind[v][i]) * 0.08f;
        int mate = form_mate(v); /* the other one held: this one stirs */
        stir[v] += ((float)(mate >= 0 && held >> mate & 1 && !in) - stir[v]) * 0.04f;
    }
    memcpy(hue, glow, sizeof hue);

    for (int l = 0; l < NL; l++) {
        float deep = (float)l / NL, near_ = 1.f - deep, base = 5.f + 84.f * powf(near_, 1.3f);
        for (int i = 0; i < NP; i++) {
            int v = i / PER < NV ? i / PER : NV - 1;
            float f = (float)(i - v * PER) / PER, c = 2.f * i / (NP - 1) - 1.f, s = soft[v], edge = sinf(PI * f);
            float w = vis_at(v, 0.04f + 0.35f * f + 0.55f * deep) * s * edge; /* its sound, going back in depth as in time */
            float h = (46.f * stand[v] * swell(v, f) + 9.f * w) * powf(near_, 0.7f) + 3.f * w;
            if (wove[v] > 0.f) { /* its core and its grains: two waves crossing, as many as the timbre says, moved by the drum */
                int id = form_worn(v) & 255;
                h += (1.2f + 5.f * s) * wove[v] * edge * near_ * sinf(f * 2.f * PI * (2 + id % 4) + l * 0.9f) * sinf(l * (0.7f + 0.25f * (id % 5)) - t * PI / 16.f);
            }
            float q = 1.f + 9.f * step_[v]; /* held on, or glitching: from a valve's curve to a memory's steps */
            if (q > 1.6f)
                h = roundf(h / q) * q;
            h += tear[v] * 7.f * near_ * edge * hash(i / 4, tears[v] + l / 4);
            c += fx[v][TX_BEND] * 0.075f * edge * sinf(near_ * 3.f - t * PI / 8.f); /* BEND: it sways */
            if (fx[v][TX_SPARK] > 0.05f)
                h += 7.f * fx[v][TX_SPARK] * edge * hash(i, (int)(t * 2.f) + l);
            for (int above = 0; above < 2; above++)
                at_(c, base + h, across(curl, i), above, &X[above][l][i], &Y[above][l][i]);
        }
    }

    for (int above = 1; above >= 0; above--) {
        float dim = above ? 0.72f : 1.f;
        for (int v = 0; v < NV; v++) { /* the light in a section */
            float x[2 * PER + 2], y[2 * PER + 2];
            int n = 0, far_ = NL * 2 / 3;
            for (int i = 0; i <= PER; i++, n++)
                x[n] = X[above][0][v * PER + i], y[n] = Y[above][0][v * PER + i];
            for (int i = PER; i >= 0; i--, n++)
                x[n] = X[above][far_][v * PER + i], y[n] = Y[above][far_][v * PER + i];
            float a = (20.f + 66.f * soft[v] + 34.f * (held >> v & 1) + 70.f * bloom[v]) * (1.f - fx[v][TX_HOLLOW]) * dim;
            fill(x, y, n, hue[v], (int)a);
        }
        for (int l = NL - 1; l >= 0; l--) {
            float deep = (float)l / NL;
            for (int i = 1; i < NP; i++) {
                int v = (i - 1) / PER, down = held >> v & 1;
                float s = soft[v], full = form.grow[v] * NL - (NL - 1 - l); /* lit from the horizon out as it grows */
                float light = l == 0 ? 0.8f + 0.2f * s : 0.27f + 0.33f * (full < 0.f ? 0.f : full > 1.f ? 1.f : full) + 0.35f * s + 0.5f * bloom[v];
                if (down) { /* held: light goes out from the core through it, in time */
                    float p = fmodf(t * 0.5f, 1.f) - (1.f - deep);
                    light += 0.4f * expf(-p * p * 40.f);
                }
                if (stir[v] > 0.02f) /* slow ripples, going out */
                    light += 0.55f * stir[v] * fmaxf(0.f, sinf(l * 0.8f + t * PI / 4.f));
                light *= 1.f - 0.45f * hush[v];
                light += 0.4f * well[v];
                if (form.rip[v] >= 0.f) {
                    float p = 1.f - deep - form.rip[v];
                    light += 0.75f * expf(-p * p * 50.f);
                }
                if (l > 1 && fx[v][TX_HOLLOW] > 0.05f) /* HOLLOW: only its shell */
                    light *= 1.f - 0.88f * fx[v][TX_HOLLOW];
                if (fx[v][TX_DUST] > 0.3f && ((i + (int)(t * 2.f) + l * 2) & 3) < 2) /* DUST: in grains, moving along */
                    continue;
                /* the colours run into each other where sections meet, and travel back into the depth, further as it is played */
                float at = (float)i / PER - 0.5f;
                int a = at < 0.f ? 0 : at >= NV - 1 ? NV - 2 : (int)at;
                float k = at - a;
                k = k < 0.3f ? 0.f : k > 0.7f ? 1.f : (k - 0.3f) * 2.5f;
                uint32_t c = gfx_mix(hue[a], hue[a + 1], k);
                float run = 0.5f + 0.5f * sinf(deep * 5.f - t * PI / 16.f + 0.5f * v);
                c = gfx_mix(c, dusky[(v + 1 + l / 5) % NV], (1.f - 0.6f * lock[v]) * run * deep * (0.45f + 0.35f * (s > 1.f ? 1.f : s) + 0.2f * turn[v]));
                const float *x = X[above][l], *y = Y[above][l];
                lit(x[i - 1], y[i - 1], x[i], y[i], c, light * dim, l == 0 && !above);
                for (int e = 1; l == 0 && e <= 2 && echo[v] > 0.12f; e++) { /* a stutter: its edge again, further out */
                    float o = (above ? -1.f : 1.f) * e * 7.f * echo[v];
                    if (y[i] + o < LOW && y[i] + o > TOP && y[i - 1] + o < LOW && y[i - 1] + o > TOP)
                        lit(x[i - 1], y[i - 1] + o, x[i], y[i] + o, c, 0.5f * dim * echo[v] / e, 0);
                }
            }
        }
    }

    /* the horizon, the core: all of them, in one line */
    float lx = 0.f, ly = 0.f;
    for (int i = 0; i < NP; i++) {
        int v = i / PER < NV ? i / PER : NV - 1;
        float x, y, f = (float)(i - v * PER) / PER;
        at_(2.f * i / (NP - 1) - 1.f, 0.f, across(curl, i), 0, &x, &y);
        y = CY + 6.f * soft[v] * sinf(PI * f) * vis_at(v, 0.5f * f);
        if (i)
            lit(lx, ly, x, y, gfx_mix(hue[v], 0xffffff, 0.55f), 0.45f + 0.55f * soft[v], 1);
        lx = x, ly = y;
    }

    float tipx[NV], tipy[NV];
    for (int v = 0; v < NV; v++) {
        int i = v * PER + PER / 2;
        footx[v] = X[0][0][i], footy[v] = Y[0][0][i];
        tipx[v] = X[1][0][i], tipy[v] = Y[1][0][i];
        if (held >> v & 1) { /* held, the current from the button goes on through it to the core and out above */
            float hx = X[0][NL - 1][i], hy = CY;
            form_wire(footx[v], footy[v], hx, hy, v, gfx_mix(hue[v], 0xffffff, 0.6f), 0.35f + 0.65f * soft[v]);
            form_wire(hx, hy, tipx[v], tipy[v], v, gfx_mix(hue[v], 0xffffff, 0.4f), 0.2f + 0.45f * soft[v]);
        }
    }
    /* two held: a current between them, made of both their sounds */
    for (int a = 0, last = -1; a < NV; a++) {
        if (!(held >> a & 1))
            continue;
        if (last >= 0) {
            float px0 = tipx[last], py0 = tipy[last];
            for (int i = 1; i <= 36; i++) {
                float z = i / 36.f, e = sinf(PI * z);
                float w = vis_at(last, z * 0.7f) * soft[last] * (1.f - z) + vis_at(a, z * 0.7f) * soft[a] * z;
                float px = tipx[last] + (tipx[a] - tipx[last]) * z, py = tipy[last] + (tipy[a] - tipy[last]) * z + 50.f * e * w;
                py = py < TOP ? TOP : py;
                lit(px0, py0, px, py, gfx_mix(gfx_mix(hue[last], hue[a], z), 0xffffff, 0.35f), 0.5f + 0.5f * fabsf(w), 1);
                px0 = px, py0 = py;
            }
        }
        last = a;
    }
}
