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

#define NP 32 /* points round a petal */
#define CX 320.f
#define CY 209.f
#define RX 288.f
#define RY 127.f
#define EACH (PI / 5.f) /* a drum's share of the round */
#define TOP 80.f
#define LOW 338.f
static const uint32_t water = 0x0d0d14;
/* the dusky colours a section goes to while something is done to its drum */
static const uint32_t dusky[NV] = {0x9a5cff, 0xe86c9a, 0x5cc8b8, 0x6c8cff, 0xc89aff};
static float bold[NV], stand[NV], soft[NV], tear[NV], echo[NV], turn[NV], bloom[NV], fx[NV][NTEX], step_[NV], pool[NV];
#define NSHAPE (1 + NTIMB + NBOND)
static float kind[NV][NSHAPE]; /* how much of each shape: the plain one, then the timbres' own; adding up to 1 */
static float spin_;
static float footx[NV], footy[NV];

void form_foot(int v, float *x, float *y) { *x = footx[v], *y = footy[v]; }
void form_foot_at(int v, float x, float y) { footx[v] = x, footy[v] = y; }

/* the turns of the beat, on the flower: how much each is on (pw[PF_* - PF_THIN]), and what comes of them */
#define NTURNS (NPERF - PF_THIN)
#define PW(k) pw[(k) - PF_THIN]
static float pw[NTURNS], thin, tight = 1.f, rest[NV], rolling[4], bell[NV];
static int hands; /* the drums held */
static float tl[NV][NTAIL], bar_; /* PLAY's effects on each; how far the bar is, 0..1 */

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
    case 1: s = fabsf(cosf(3.f * a)); return 0.80f + 0.40f * s * s * s;           /* a thin star */
    case 2: return 1.22f * gon(4, a);                                              /* a plate on its corner */
    case 3: return 0.96f + 0.16f * cosf(3.f * a);                                  /* three soft lobes */
    case 4: return cosf(8.f * a) > 0.f ? 1.12f : 0.88f;                            /* teeth */
    case 5: return 1.42f * gon(3, a);                                              /* a wedge */
    case 6: s = acosf(cosf(5.f * a)) / PI; return 1.26f - 0.50f * s;               /* five points */
    case 7: return 1.02f + 0.05f * cosf(12.f * a);                                 /* round, all grains */
    case 8: return 0.94f + 0.24f * cosf(2.f * a);                                  /* there and back */
    case 9: return 1.14f * gon(6, a);                                              /* six sides */
    case 10: s = fabsf(cosf(2.f * a)); return s > 0.35f ? 1.12f : 0.84f;           /* four pieces */
    case 11: return 1.f + 0.17f * hash((int)floorf(fabsf(a) * 3.5f + 0.5f), 5);    /* broken edges */
    case 12: return 0.98f + 0.12f * cosf(5.f * a) + 0.07f * cosf(3.f * a + spin_); /* a slow curtain */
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
/* at r (0 the core, 1 the rim) and an angle from straight down: the flower lies on its water, seen from a little above */
static void at_(float r, float a, float *x, float *y)
{
    *x = fmaxf(6.f, fminf(SCREEN_W - 6.f, CX + sinf(a) * r * RX));
    *y = fmaxf(TOP, fminf(LOW, CY + cosf(a) * r * RY));
}
static float facing(int v, int above) { return above ? PI - (v - 2) * EACH : (v - 2) * EACH; }

static void lit(float x0, float y0, float x1, float y1, uint32_t c, float light, int halo)
{
    light = light > 1.f ? 1.f : light < 0.f ? 0.f : light;
    if (halo) /* a filament: the glow, then the wire */
        gfx_stroke(x0, y0, x1, y1, 5.f, gfx_mix(water, c, 0.22f * light));
    gfx_stroke(x0, y0, x1, y1, halo ? 1.8f : 1.f, gfx_mix(water, c, light));
}

static void fill(const float *x, const float *y, int n, uint32_t c, int alpha)
{
    static short l[SCREEN_H], r[SCREEN_H]; /* each row's ends, found by going down the edges once */
    int top = SCREEN_H, end = -1;
    for (int i = 0; i < n; i++) {
        int a = (int)ceilf(y[i]), b = (int)floorf(y[i]);
        top = a < top ? a : top, end = b > end ? b : end;
    }
    top = top < 0 ? 0 : top, end = end > SCREEN_H - 1 ? SCREEN_H - 1 : end;
    for (int j = top; j <= end; j++)
        l[j] = SCREEN_W, r[j] = -1;
    for (int i = 0; i < n; i++) {
        int m = i + 1 < n ? i + 1 : 0, a = y[i] < y[m] ? i : m, b = a == i ? m : i;
        int j0 = (int)ceilf(y[a]), j1 = (int)floorf(y[b]);
        if (j0 > j1)
            continue;
        j0 = j0 < top ? top : j0;
        float k = (x[b] - x[a]) / fmaxf(y[b] - y[a], 1e-3f), e = x[a] + k * (j0 - y[a]);
        for (int j = j0; j <= j1 && j <= end; j++, e += k) {
            int z = (int)e;
            l[j] = z < l[j] ? z : l[j], r[j] = z > r[j] ? z : r[j];
        }
    }
    for (int j = top; j <= end; j++)
        if (r[j] >= l[j])
            gfx_fill_a(l[j], j, r[j] - l[j] + 1, 1, c, alpha);
}

/* a line of light over colour: never darker than what is under it */
static void glow_line(float x0, float y0, float x1, float y1, uint32_t c, float light)
{
    if (light > 0.12f)
        gfx_stroke(x0, y0, x1, y1, 1.f + 0.8f * fminf(1.f, light), gfx_mix(gfx_mix(water, c, 0.55f), c, fminf(1.f, light)));
}

/* over: on top of the petals */
static void current(float x0, float y0, float x1, float y1, int v, uint32_t c, float light, int over)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy) + 0.01f, lx = x0, ly = y0;
    int n = 6 + (int)(len / 12.f);
    for (int i = 1; i <= n; i++) {
        float z = (float)i / n, w = 9.f * sinf(PI * z) * soft[v] * vis_at(v, z * 0.6f);
        float x = x0 + dx * z - dy / len * w, y = y0 + dy * z + dx / len * w;
        if (over)
            glow_line(lx, ly, x, y, c, light);
        else
            lit(lx, ly, x, y, c, light, 1);
        lx = x, ly = y;
    }
}
void form_wire(float x0, float y0, float x1, float y1, int v, uint32_t c, float light) { current(x0, y0, x1, y1, v, c, light, 0); }

/* The rings of petals, from the rim in: a drum has one or two in each, over its button and in the mirror */
#define NRING 4
static const struct { float off, root, tip, wide; } ring_[NRING] = {
    {0.f, 0.22f, 1.00f, 0.66f}, {EACH / 4.f, 0.16f, 0.79f, 0.40f}, {0.f, 0.10f, 0.58f, 0.58f}, {EACH / 4.f, 0.05f, 0.38f, 0.40f}};
static float shape_[NV][NP], qalong[NP], qside[NP]; /* the drums' shapes this frame; a petal's own outline, from its tip round */

/* a ring's part when the beat is stripped: THIN takes them from the core out, TOLL leaves the rim alone */
static float ring_there(int ring)
{
    float gone = fmaxf(thin * (NRING - 1) - (NRING - 1 - ring), 0.f);
    return ring ? (1.f - fminf(1.f, gone)) * (1.f - PW(PF_TOLL)) : 1.f;
}

/* one petal: x, y its outline, the tip first. open 0 a bud to 1 in flower */
static void petal(int v, int ring, int side, int above, float open, float t, float *x, float *y)
{
    float root = ring_[ring].root, len = (ring_[ring].tip - root) * (0.74f + 0.26f * open), w = ring_[ring].wide * (0.70f + 0.30f * open);
    float bare = ring_there(ring);
    w *= (1.f + 0.55f * PW(PF_HALF) + 0.45f * PW(PF_ALONE) * (1.f - rest[v])) * (1.f - 0.55f * rest[v]) * (0.35f + 0.65f * bare);
    len *= 1.f - 0.40f * rest[v];
    float a = side * ring_[ring].off, sway = fx[v][TX_BEND] * 0.16f * sinf(t * PI / 8.f + ring), turnd = above ? -1.f : 1.f;
    a += 0.45f * PW(PF_APART) * sinf(2.f * PI * t / apart_len[v] + ring * 1.3f); /* each turning in a time of its own */
    a += tear[v] * 0.10f * hash(ring * 2 + side, (int)(t * 2.f));
    for (int i = 0; i < NP; i++) {
        float r = 1.f + ((ring ? 0.45f : 0.65f) + 0.55f * bold[v]) * (shape_[v][i] - 1.f), q = 0.55f + (qalong[i] - 0.55f) * r, h = qside[i] * r;
        h += (i < NP / 2 ? 1.f : -1.f) * 0.16f * (0.3f + 0.7f * (1.f - pool[v])) * soft[v] * vis_at(v, i / (float)NP * 0.5f + 0.1f * ring) * qalong[i];
        if (fx[v][TX_SPARK] > 0.05f)
            q += 0.06f * fx[v][TX_SPARK] * hash(i, (int)(t * 2.f) + ring);
        if (step_[v] > 0.05f) { /* held on: from a valve's curve to a memory's steps */
            float n = 5.f + 14.f * (1.f - step_[v]);
            q += (roundf(q * n) / n - q) * step_[v], h += (roundf(h * n) / n - h) * step_[v];
        }
        if (hands >> v & 1 && rolling[2] > 0.05f) /* in threes: three beads along it */
            h *= 1.f - 0.62f * rolling[2] * (0.5f + 0.5f * cosf(6.f * PI * qalong[i])) * (qalong[i] < 0.97f);
        float at = root + len * q;
        at += (1.10f - at - at) * PW(PF_GAPS);                 /* inside out: the tips at the core */
        at += (sqrtf(fmaxf(0.f, at)) - at) * 0.75f * PW(PF_HALF); /* opened out into a wide bowl */
        at *= tight;
        /* falling from drum to drum: all of it one whirl */
        float wind = 1.25f * PW(PF_FALL) * at * at + 1.9f * PW(PF_RUSH) * bar_ * bar_ * at; /* RUSH: wound up as the bar runs out */
        wind -= 1.1f * tl[v][TAIL_BACK] * (1.f - at) * at; /* BACK: curled in, against the others */
        at_(fmaxf(0.02f, at), facing(v, above) + turnd * (a + w * h + sway * q) + wind, &x[i], &y[i]);
    }
}

static void in_by(const float *x, const float *y, float k, float *qx, float *qy) /* towards the heart, a little inside its root */
{
    float mx = 0.f, my = 0.f;
    for (int i = 0; i < NP; i++)
        mx += x[i] / NP, my += y[i] / NP;
    for (int i = 0; i < NP; i++)
        qx[i] = x[i] + (mx - x[i]) * k, qy[i] = y[i] + (my - y[i]) * k;
}

/* the drum's waveform across a petal at k along it (0 the root, 1 the tip), between its sides */
static void wave_in(const float *x, const float *y, int v, float k, float amp, float shift, uint32_t c, float light)
{
    int i = (int)((1.f - k) * (NP / 2 - 2)) + 1, m = NP - i;
    float dx = x[m] - x[i], dy = y[m] - y[i], lx = x[i], ly = y[i];
    float ox = x[0] - x[NP / 2], oy = y[0] - y[NP / 2], ol = sqrtf(ox * ox + oy * oy) + 0.01f;
    for (int j = 1; j <= 7; j++) {
        float z = j / 7.f, e = sinf(PI * z), h = e * (6.f + amp * vis_at(v, z * 0.3f + shift));
        float px = x[i] + dx * z + ox / ol * h, py = y[i] + dy * z + oy / ol * h;
        py = fmaxf(TOP, fminf(LOW, py));
        glow_line(lx, ly, px, py, c, light * (0.35f + 0.65f * e));
        lx = px, ly = py;
    }
}

/* light on its way through a drum's petals, at r */
static void arc(int v, int above, float r, uint32_t c, float light)
{
    float lx = 0.f, ly = 0.f;
    for (int i = 0; i <= 12; i++) {
        float z = i / 6.f - 1.f, x, y;
        at_(r * (1.f - 0.10f * z * z), facing(v, above) + z * 0.27f, &x, &y);
        if (i)
            glow_line(lx, ly, x, y, c, light * (1.f - z * z));
        lx = x, ly = y;
    }
}

/* a shape's edge: dotted where it is all grains, cut where it is in pieces */
static void edge(const float *x, const float *y, int n, float grains, float gaps, float w, uint32_t c)
{
    for (int i = 0; i < n; i++) {
        int m = (i + 1) % n;
        if ((grains > 0.5f && i % 4 > 1) || (gaps > 0.5f && fabsf(cosf(4.f * PI * i / n)) < 0.35f))
            continue;
        gfx_stroke(x[i], y[i], x[m], y[m], w, c);
    }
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
    edge(x, y, N, kind[v][7], kind[v][10], 2.f, c);
}

void form_sign(int k, float cx, float cy, float size, int deep, uint32_t c)
{
    enum { N = 48 };
    float x[N], y[N];
    for (int z = 0; z < 2; z++) { /* its edge, and how deep it goes: a heart in it, then a larger one */
        if (z && deep < 2)
            break;
        float in = z ? (deep > 2 ? 0.62f : 0.34f) : 1.f;
        for (int i = 0; i < N; i++) {
            float a = (i <= N / 2 ? i : i - N) * 2.f * PI / N, r = size * in * radius(k, a);
            x[i] = cx + sinf(a) * r, y[i] = cy - cosf(a) * r;
        }
        if (z)
            fill(x, y, N, c, 255);
        else
            edge(x, y, N, k == 7, k == 10, 1.4f, c);
    }
}

static const int tex_shape[NTEX] = {[TX_DUST] = 7, [TX_SPARK] = 6, [TX_BEND] = 8, [TX_HOLLOW] = 10};
void form_fuse(int tex, float cx, float cy, float size, uint32_t c) /* the buttons' shapes, one in another */
{
    for (int i = 0; i < NTEX; i++)
        if (tex >> i & 1)
            form_sign(tex_shape[i], cx, cy, size, 1, c), size *= 0.62f;
}

void form_show(int k) { form.show = k, form.show_t = 0.f; }

void form_draw(double now, const float flash[NV], const float rows[NV][NROW], const uint32_t col[NV], const int tex[NV], int held,
               const float open[NV])
{
    static int was[NV], tears[NV], with[NV];
    static float mixed[NV], lock[NV], stir[NV], well[NV], hush[NV];
    static int tied[NV];
    static float turned; /* how far the whole flower has turned into what was found */
    int shapes[NV];
    uint32_t glow[NV];
    float t = (float)fmod(now, 6400.0);
    uint32_t hue[NV];
    float wove[NV];
    spin_ = t * PI / 32.f, bar_ = fmodf(t, 16.f) / 16.f;
    if (form.show && (form.show_t += 1.f / 60.f) >= 1.f)
        form.show = 0;
    int show = form.show;
    turned += ((show ? 1.f : 0.f) - turned) * 0.08f;
    hands = held;
    /* the turns, each coming and going slowly */
    static double turn_at;
    static int turn_was;
    if (form.turn != turn_was)
        turn_was = form.turn, turn_at = now;
    float since = (float)fmax(0., now - turn_at);
    for (int k = 0; k < NTURNS; k++)
        pw[k] += ((form.turn == PF_THIN + k) - pw[k]) * 0.07f;
    thin += ((form.turn == PF_THIN ? fminf(1.f, 0.25f + since / 48.f) : 0.f) - thin) * 0.05f;
    tight += ((form.turn == PF_GATHER ? 0.22f + 0.18f * log2f((float)gather_len((int)since)) : 1.f) - tight) * 0.10f;
    int still = form.turn ? perf_rests(form.turn, (int)fmax(0., now)) : 0;
    for (int k = 1; k < 4; k++)
        rolling[k] += ((form.roll == k) - rolling[k]) * 0.10f;
    for (int v = 0; v < NV; v++) {
        rest[v] += ((float)(still >> v & 1) - rest[v]) * 0.09f;
        bell[v] = flash[v] > 0.9f && form.turn == PF_TOLL ? 0.f : fminf(1.f, bell[v] + 1.f / 110.f); /* a strike goes out as one wide ring */
        wove[v] = (form_worn(v) >> 8) / 3.f; /* how deep its timbre goes */
        int down = held >> v & 1, any = 0, id = (form_worn(v) & 255) - 1;
        soft[v] += (fmaxf(flash[v], 0.6f * vis_level(v)) - soft[v]) * 0.25f;
        if (rows[v][ROW_GLITCH] > tear[v] + 0.3f)
            tears[v]++;
        tear[v] = rows[v][ROW_GLITCH], echo[v] = rows[v][ROW_STUT];
        for (int i = 0; i < NTEX; i++)
            fx[v][i] += ((tex[v] >> i & 1) - fx[v][i]) * 0.14f, any |= tex[v] >> i & 1;
        for (int i = 1; i < NTAIL; i++) {
            int is = form.tail == i && (!held || down);
            tl[v][i] += ((float)is - tl[v][i]) * 0.08f, any |= is;
        }
        turn[v] += ((float)any - turn[v]) * 0.07f;
        if (was[v] != form.on[v]) /* a timbre taken on */
            was[v] = form.on[v], bloom[v] = form.on[v] ? 1.f : 0.f;
        bloom[v] *= 0.975f;
        bold[v] += (fmaxf(turned, bloom[v]) - bold[v]) * 0.15f;
        well[v] += ((float)form.well[v] - well[v]) * 0.12f; /* (it comes slowly, as everything here) */
        if (well[v] > 0.9f)
            form.well[v] = 0;
        hush[v] += ((float)(form.hush && form.rip[v] < 0.f) - hush[v]) * 0.08f;
        /* its shape: the timbre's, and what the hands do draws it on into another */
        shapes[v] = id < 0 ? 0 : id + 1;
        for (int i = 0, n = 0; i < NTEX; i++) { /* (two buttons or three: there and back between their shapes) */
            static const int order[NTEX] = {TX_HOLLOW, TX_BEND, TX_DUST, TX_SPARK};
            if (tex[v] >> order[i] & 1 && (int)(t / 4.f) % ++n == 0)
                shapes[v] = tex_shape[order[i]];
        }
        if (form.show) /* something found: for a while the whole flower is its shape */
            shapes[v] = form.show;
        float to = 0.16f + 0.26f * form.grow[v] + 0.22f * soft[v] + 0.42f * down + 0.10f * open[v] + 0.25f * bloom[v] + 0.35f * well[v];
        to = to * (1.f - rest[v]) * (1.f - 0.5f * thin);
        if (down && rolling[1] > 0.05f) /* a ball let fall: it closes, and each hit throws it open */
            to += (0.15f + 0.85f * soft[v] - to) * rolling[1];
        stand[v] += ((to > 1.f ? 1.f : to) - stand[v]) * (to > stand[v] ? 0.22f : 0.07f); /* up at once, down slowly */
        /* between pools of colour and its waveform: there and back in eight bars, each drum behind the last. Struck and
         * held, the waveform comes out of it; as it rings away the colour runs back */
        float lean = 0.56f + 0.36f * sinf(t * PI / 64.f - v * 1.1f) - 0.35f * soft[v] - 0.30f * down + 0.35f * bloom[v];
        lean -= 0.5f * (tex[v] >> TX_HOLLOW & 1);
        lean += 0.8f * PW(PF_HALF) - 0.5f * thin;
        pool[v] += (fmaxf(0.06f, fminf(1.f, lean)) - pool[v]) * (lean < pool[v] ? 0.09f : 0.03f);
        step_[v] += (fmaxf(open[v] > 0.4f ? (open[v] - 0.4f) / 0.6f : 0.f, 0.5f * tear[v]) - step_[v]) * 0.3f;
        hue[v] = gfx_mix(col[v], dusky[v], 0.8f * turn[v]);
    }
    static const uint32_t tint[NBOND] = {0x9fe8ff, 0xff7a4a, 0xd79bff, 0xc8ff8a, 0x5a7cff, 0xff8ad8,
                                         0xf4f0b0, 0xe8b060, 0x8a6ad8, 0xff5a6a, 0x70f0d8, 0x9ab0ff};
    int A = -1, B = -1, bond = form_bond(held, open, &A, &B);
    static float over; /* a pair kept locked turns over: its colour goes through to another */
    over += ((bond && live.bond_turn ? 0.75f : 0.f) - over) * 0.03f;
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
        glow[v] = gfx_mix(glow[v], gfx_mix(tint[tied[v]], dusky[(tied[v] + 2) % NV], over), 0.75f * lock[v]);
        for (int i = 0; i < NSHAPE && in; i++)
            kind[v][i] += ((i == NTIMB + bond) - kind[v][i]) * 0.08f;
        int mate = form_mate(v); /* the other one held: this one stirs */
        stir[v] += ((float)(mate >= 0 && held >> mate & 1 && !in) - stir[v]) * 0.04f;
    }
    memcpy(hue, glow, sizeof hue);
    for (int i = 0; i < NP; i++) {
        float a = i * 2.f * PI / NP, q = 0.5f + 0.5f * cosf(a);
        qalong[i] = q, qside[i] = (i < NP / 2 ? 1.f : -1.f) * 2.05f * powf(q, 0.62f) * powf(1.f - q, 0.72f);
        for (int v = 0; v < NV; v++)
            shape_[v][i] = drum_radius(v, a > PI ? a - 2.f * PI : a);
    }

    /* the tide, under it: rings on the water, moved by the drum they pass */
    for (int k = 0; k < 6; k++) {
        float r0 = 0.42f + 0.115f * k + 0.05f * sinf(t * PI / 32.f + k), lx = 0.f, ly = 0.f;
        for (int i = 0; i <= 80; i++) {
            float a = (i - 8) * PI / 40.f, z = a / EACH + 2.5f, x, y; /* (from SUB's side, all the way round) */
            int sec = (int)floorf(z), v = ((sec % 10) + 10) % 10, up = v > 4;
            v = up ? 9 - v : v;
            float f = z - floorf(z), w = vis_at(v, 0.06f * k + 0.3f * f) * soft[v] * sinf(PI * f);
            at_(r0 + 0.10f * (1.f - 0.5f * pool[v]) * w, a, &x, &y);
            if (i)
                lit(lx, ly, x, y, gfx_mix(hue[v], dusky[(v + k) % NV], 0.5f), 0.13f + 0.20f * (1.f - pool[v]) * (0.4f + soft[v]), 0);
            lx = x, ly = y;
        }
    }

    static const uint32_t rose = 0xff9ac8, gold = 0xffd890, pale = 0xfff4e4;
    float tipx[NV], tipy[NV];
    for (int ring = 0; ring < NRING; ring++)
        for (int n = 0; n < NV * 2; n++) { /* the mirror first, then ours; those held over the others */
            int above = n < NV, v = n % NV, down = held >> v & 1;
            if (!above) {
                int ups = 0, m = n - NV; /* the ones not held, then the ones held */
                for (int pass = 0; pass < 2; pass++)
                    for (int u = 0; u < NV; u++)
                        if ((held >> u & 1) == pass && ups++ == m)
                            v = u;
                down = held >> v & 1;
            }
            float s = fminf(1.f, soft[v]), dim = (above ? 0.74f : 1.f) * (1.f - 0.45f * hush[v]) * (1.f - 0.72f * rest[v]), there = ring_there(ring);
            if (there < 0.03f)
                continue;
            dim *= 0.25f + 0.75f * there;
            float open = stand[v] * (1.f - 0.10f * ring) + 0.10f * sinf(t * PI / 32.f + ring * 0.8f + v * 0.5f);
            open = fmaxf(0.f, fminf(1.1f, open));
            /* the colour: deep at the rim and running into its neighbours', warm towards the core, and always on the move */
            float run = 0.5f + 0.5f * sinf(t * PI / 32.f - ring * 0.9f + v * 1.3f);
            uint32_t c = gfx_mix(hue[v], hue[(v + (run > 0.5f ? 1 : NV - 1)) % NV], ring == 1 ? 0.8f * fabsf(run - 0.5f) : 0.f);
            c = gfx_mix(c, dusky[(v + ring) % NV], (1.f - 0.6f * lock[v]) * (ring == 0 ? 0.12f + 0.38f * run : ring == 1 ? 0.45f - 0.30f * run : 0.12f));
            c = gfx_mix(c, ring > 2 ? gold : rose, ring > 2 ? 0.40f : ring == 2 ? 0.16f : 0.f);
            uint32_t heart = gfx_mix(gfx_mix(c, hue[v], 0.4f), pale, ring > 1 ? 0.50f : 0.34f), deep = gfx_mix(c, dusky[(v + ring + 3) % NV], 0.30f);
            float full = fmaxf(0.f, fminf(1.f, form.grow[v] * NRING - (NRING - 1 - ring))); /* lit from the core out as it grows */
            float near_ = 0.f, mid = 0.5f * (ring_[ring].root + ring_[ring].tip) + 0.15f;
            if (form.rip[v] >= 0.f)
                near_ = expf(-(mid - form.rip[v]) * (mid - form.rip[v]) * 14.f);
            float light = (0.42f + 0.45f * s + 0.30f * full + 0.25f * down + 0.5f * bloom[v] + 0.5f * near_ + 0.35f * well[v]) * dim;
            for (int side = ring & 1 ? -1 : 0; side < 2; side += 2) {
                float x[NP], y[NP], ix[NP], iy[NP];
                int k0;
                petal(v, ring, side, above, open, t, x, y);
                if (!ring && !side)
                    k0 = PW(PF_GAPS) > 0.5f ? NP / 2 : 0, (above ? tipx : footx)[v] = x[k0], (above ? tipy : footy)[v] = y[k0];
                /* pools: the same petal again and again, smaller and brighter, one wash on another */
                float a = (26.f + 40.f * light) * (0.45f + 0.75f * pool[v]) * (1.f - 0.92f * fx[v][TX_HOLLOW]) * there * (1.f - 0.8f * rest[v]);
                int washes = ring < 2 && !above ? 4 : 3;
                for (int k = 0; k < washes && a > 2.f; k++) {
                    float z = (float)k / (washes - 1);
                    in_by(x, y, 0.63f * z, ix, iy);
                    fill(ix, iy, NP, k ? gfx_mix(c, heart, z) : deep, (int)(a * (k == washes - 1 ? 1.25f : 1.f)));
                }
                /* waveforms: its sound across it, going out from the core as time does */
                float lines = (1.f - pool[v]) * (0.22f + 0.55f * light);
                int waves = above ? 2 : ring ? 3 : 5;
                for (int k = 0; k < waves && ring < 3 && lines > 0.05f; k++) {
                    float z = fmodf((k + fmodf(t * 0.25f, 1.f)) / waves, 1.f);
                    wave_in(x, y, v, 0.15f + 0.75f * z, (ring < 2 ? 15.f : 9.f) * (above ? -1.f : 1.f), 0.17f * k, heart, lines * sinf(PI * z));
                }
                if (wove[v] > 0.f && !ring && !above && fx[v][TX_HOLLOW] < 0.5f) { /* its core and its grains: a second skin, crossing it */
                    in_by(x, y, 0.30f + 0.10f * sinf(t * PI / 8.f + v) + 0.15f * s, ix, iy);
                    for (int i = 0; i < NP; i++)
                        if (i % (2 + (form_worn(v) & 3)))
                            glow_line(ix[i], iy[i], ix[(i + 1) % NP], iy[(i + 1) % NP], gfx_mix(c, heart, 0.6f), 0.6f * wove[v] * light);
                }
                for (int i = 0; i < NP; i++) {
                    int m = (i + 1) % NP;
                    if (ring && i > NP / 3 && i < NP - NP / 3 - 1) /* its root is under the next ring */
                        continue;
                    if (fmaxf(fx[v][TX_DUST], tl[v][TAIL_CLOUD]) > 0.3f && ((i + (int)(t * 2.f)) & 3) < 2) /* DUST: in grains, moving along */
                        continue;
                    glow_line(x[i], y[i], x[m], y[m], gfx_mix(c, heart, 0.20f + 0.5f * s), 0.16f + 0.48f * light);
                }
                for (int e = 0; !ring && e < 3 && tl[v][TAIL_ECHO] > 0.05f; e++) { /* ECHO: the petal again and again, going out from it */
                    float z = fmodf(t / 12.f + e / 3.f, 1.f);
                    in_by(x, y, 0.55f - 0.95f * z, ix, iy);
                    for (int i = 0; i < NP; i++) {
                        int m = (i + 1) % NP;
                        if (iy[i] > TOP && iy[m] > TOP && iy[i] < LOW && iy[m] < LOW)
                            glow_line(ix[i], iy[i], ix[m], iy[m], gfx_mix(c, heart, 0.5f), 0.75f * tl[v][TAIL_ECHO] * dim * sinf(PI * z));
                    }
                }
                for (int e = 0; !ring && e < 26 && tl[v][TAIL_CLOUD] > 0.05f; e++) { /* CLOUD: specks of it drift off over the water */
                    float z = fmodf(t / 20.f + 0.5f + 0.5f * hash(e, v), 1.f), sx, sy;
                    at_(0.25f + 0.85f * z, facing(v, above) + 0.42f * hash(e + 40, v) * (0.6f + z), &sx, &sy);
                    if (sy > TOP + 3.f && sy < LOW - 3.f)
                        gfx_disc((int)sx, (int)sy, (1.2f + 1.4f * s) * sinf(PI * z) * tl[v][TAIL_CLOUD] + 0.4f, gfx_mix(c, heart, 0.7f));
                }
                for (int e = 1; !ring && e <= 2 && down && rolling[3] > 0.1f; e++) { /* between the beats: the same petal, beside itself */
                    float off = (e & 1 ? 1.f : -1.f) * 26.f * rolling[3] * (0.5f + 0.5f * s);
                    for (int i = 0; i < NP; i++) {
                        int m = (i + 1) % NP;
                        glow_line(x[i] + off, y[i], x[m] + off, y[m], gfx_mix(c, heart, 0.5f), 0.55f * rolling[3] * dim);
                    }
                }
                for (int e = 1; !ring && e <= 2 && echo[v] > 0.12f; e++) { /* a stutter: its edge again, further out */
                    in_by(x, y, -0.09f * e * echo[v], ix, iy);
                    for (int i = 0; i < NP; i++) {
                        int m = (i + 1) % NP;
                        if (iy[i] > TOP && iy[m] > TOP && iy[i] < LOW && iy[m] < LOW)
                            lit(ix[i], iy[i], ix[m], iy[m], c, 0.45f * dim * echo[v] / e, 0);
                    }
                }
            }
        }

    /* what was found goes out through the flower: rings in its shape, from the core to the rim */
    for (int k = 0; k < 3 && show; k++) {
        float z = form.show_t * 1.5f - 0.25f * k, lx = 0.f, ly = 0.f;
        if (z <= 0.f || z >= 1.f)
            continue;
        for (int i = 0; i <= 96; i++) {
            float a = (i <= 48 ? i : i - 96) * PI / 48.f, q = (0.08f + 0.92f * z) * radius(show, a) * 0.92f, x, y;
            at_(q, PI - a, &x, &y);
            int cut = (show == 7 && i % 4 > 1) || (show == 10 && fabsf(cosf(2.f * a)) < 0.35f);
            if (i && !cut && y > TOP && y < LOW && ly > TOP && ly < LOW)
                glow_line(lx, ly, x, y, pale, sinf(PI * z) * (0.95f - 0.25f * k));
            lx = x, ly = y;
        }
    }

    for (int v = 0; v < NV; v++) { /* a drum rung once: its ring, all the way round, out over the water */
        float px = 0.f, py = 0.f, z = bell[v];
        for (int i = 0; i <= 72 && z < 1.f && PW(PF_TOLL) > 0.05f; i++) {
            float x, y;
            at_(0.12f + 0.95f * z + 0.015f * vis_at(v, i / 72.f), i * PI / 36.f, &x, &y);
            if (i && y > TOP && y < LOW && py > TOP && py < LOW)
                glow_line(px, py, x, y, gfx_mix(hue[v], pale, 0.3f), 0.95f * (1.f - z) * PW(PF_TOLL));
            px = x, py = y;
        }
    }

    /* light going through: a call's rings, and the slow ones where a timbre stirs at another */
    for (int v = 0; v < NV; v++)
        for (int above = 0; above < 2; above++) {
            if (form.rip[v] >= 0.f && form.rip[v] < 1.1f)
                arc(v, above, 0.12f + 0.88f * fminf(1.f, form.rip[v]), gfx_mix(hue[v], pale, 0.6f), above ? 0.6f : 0.95f);
            for (int k = 0; k < 3 && stir[v] > 0.05f; k++) {
                float z = fmodf(t / 8.f + k / 3.f, 1.f);
                arc(v, above, 0.15f + 0.85f * z, gfx_mix(hue[v], pale, 0.5f), 0.75f * stir[v] * sinf(PI * z));
            }
        }

    /* the core: all the drums' light, and each one's waveform a part of its rim */
    float all = 0.f;
    uint32_t mid = gold;
    for (int v = 0; v < NV; v++)
        all = fmaxf(all, soft[v]), mid = gfx_mix(mid, hue[v], 0.35f * fminf(1.f, soft[v]));
    all = fminf(1.f, all);
    for (int k = 5; k > 0; k--) {
        float x[24], y[24];
        for (int i = 0; i < 24; i++)
            at_((0.022f + 0.014f * all) * k, i * PI / 12.f, &x[i], &y[i]);
        fill(x, y, 24, gfx_mix(gfx_mix(gold, rose, 0.2f * k), k < 3 ? pale : mid, k < 3 ? 0.6f : 0.2f), 50 + (int)(50.f * all));
    }
    float lx = 0.f, ly = 0.f;
    for (int i = 0; i <= 60; i++) {
        float a = (i - 15) * PI / 30.f, z = a / EACH + 2.5f, x, y;
        int v = (((int)floorf(z) % 10) + 10) % 10;
        v = v > 4 ? 9 - v : v;
        at_(0.125f + 0.03f * all + 0.06f * soft[v] * vis_at(v, 0.5f * (z - floorf(z))) * sinf(PI * (z - floorf(z))), a, &x, &y);
        if (i)
            glow_line(lx, ly, x, y, gfx_mix(hue[v], pale, 0.45f), 0.55f + 0.45f * soft[v]);
        lx = x, ly = y;
    }
    for (int v = 0; v < NV; v++)
        if (held >> v & 1) { /* held, the current from the button goes on through it to the core and out above */
            current(footx[v], footy[v], CX + sinf(facing(v, 0)) * 0.14f * RX, CY + cosf(facing(v, 0)) * 0.14f * RY, v, gfx_mix(hue[v], pale, 0.6f), 0.35f + 0.65f * soft[v], 1);
            current(CX + sinf(facing(v, 1)) * 0.14f * RX, CY + cosf(facing(v, 1)) * 0.14f * RY, tipx[v], tipy[v], v, gfx_mix(hue[v], pale, 0.4f), 0.2f + 0.45f * soft[v], 1);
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
                glow_line(px0, py0, px, py, gfx_mix(gfx_mix(hue[last], hue[a], z), 0xffffff, 0.35f), 0.5f + 0.5f * fabsf(w));
                px0 = px, py0 = py;
            }
        }
        last = a;
    }
}
