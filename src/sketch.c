/* PLAY's flower as it is drawn in a sketchbook: every petal is an outline of 64 points filled with a cut-out of a drawing, and
 * what is cut and how it is put together follows the sound, the beat and the bar. The pieces are in sketch.art, beside the app;
 * without that file PLAY keeps form.c's lotus. It only reads the song and `live`, and writes to neither */
#include "sketch.h"
#include "form.h"
#include "gfx.h"
#include "sketch_art.h"
#include "visual.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define PI 3.14159265f
#define N 64
#define EACH (PI / 5.f)
#define CX 320.f
#define CY 212.f
#define RX 284.f
#define RY 112.f
#define TOP 54
#define LOW 342
static short sh[NSH][N][2];
static uint8_t cut[NTX][120][100], det[NDET][56][56], soak[NWASH][120][100], grain[2][128][128];
static const struct {
    float root, tip, lean;
} rg[4] = {{.27f, 1.f, .05f}, {.16f, .70f, .16f}, {.05f, .42f, .05f}, {.56f, .98f, .27f}};
static uint32_t paint[NPAINT][60][50]; /* paint, in its own colours */
static int8_t hatch[NHATCH][24][10];   /* ways of hatching: each stroke's gap, lean, bend, length and six widths */
static uint8_t mid_[NCTR][160][160], graf[NGRAF][120][100], hand[12][120][100]; /* what the middle turns into; lettering cut up */
static float foc[NV] = {.25f, .25f, .25f, .25f, .25f}; /* how much each drum's own sound asks to be drawn */
static uint8_t fell[NV];
static float leans[NV];      /* where torn pieces came down, for the next flower */
static uint32_t cast_ = 17u; /* every chance in the flower is thrown from this one number */
static int loaded;
static uint32_t *FB;
enum { E_LASH, E_BARB, E_BEAD, E_DRIP, E_LOOP, E_TOOTH, E_HATCH };
/* What a drum's petals are made of for one bar. Nothing is stored: a plant is worked out from the drum's sound, the beat and
 * the number of the bar, so another sound, beat or bar is another plant, and there is no end to them. k: 0 the drum's own
 * outer petal, 1 the middle one, which the beat gives to all five, 2 the inner, 3 the ones behind */
typedef struct {
    int id;
    float o[4][N][2];
    uint16_t c1[4], c2[4];
    uint8_t bold, graf, gt[4], edge, det, fold, paper, stock[4], ws[4], pt[4], win, ha[4], way[4], veil[4];
    float seam[4];
} Plant;
static Plant from[NV], to[NV];
/* the sound as the flower sees it, each easing to where the settings are now, so that turning one is seen at once */
static float tune[NV], rat[NV], indx[NV], decay[NV], fbk[NV], grit[NV], bend[NV], busy[NV], there[NV], all;
static float tx_[NV][NTEX], tl_[NV][NTAIL], worn[NV]; /* the effects on it, and its timbre's mark, each fading in and out */
static int timb[NV], rank_[NV];
static float pw[NV][4];   /* how far each petal has turned from light into paper */
static uint32_t beat[NV]; /* its hits in the bar, a bit a step */
static double at0[NV];
static float en[NV], he[NV];
static float tip[NV][2];
static inline void ink_(uint32_t *p, uint32_t c, int a)
{
    uint32_t d = *p, rb = ((c & 0xff00ff) * a + (d & 0xff00ff) * (256 - a)) >> 8,
             g = ((c & 0xff00) * a + (d & 0xff00) * (256 - a)) >> 8;
    *p = (rb & 0xff00ff) | (g & 0xff00);
}
static void pen(float x0, float y0, float x1, float y1, float w, uint32_t c)
{
    float dx = x1 - x0, dy = y1 - y0;
    int steep = fabsf(dy) > fabsf(dx);
    if (steep) {
        float s = x0;
        x0 = y0, y0 = s, s = x1, x1 = y1, y1 = s, s = dx, dx = dy, dy = s;
    }
    if (dx < 0.f) {
        float s = x0;
        x0 = x1, x1 = s, s = y0, y0 = y1, y1 = s, dx = -dx, dy = -dy;
    }
    float k = dx > .001f ? dy / dx : 0.f;
    w = w * .5f * (1.f + .414f * k * k);
    int a0 = (int)floorf(x0), a1 = (int)floorf(x1), la = steep ? SCREEN_H : SCREEN_W, lb = steep ? SCREEN_W : SCREEN_H,
        sa = steep ? SCREEN_W : 1, sb = steep ? 1 : SCREEN_W;
    a0 = a0 < 0 ? 0 : a0, a1 = a1 >= la ? la - 1 : a1;
    int lo = (int)((y0 + (a0 + .5f - x0) * k - w) * 65536.f), kk = (int)(k * 65536.f), wd = (int)(2.f * w * 65536.f);
    for (int a = a0; a <= a1; a++, lo += kk) {
        int hi = lo + wd, b0 = lo >> 16, b1 = hi >> 16;
        if (b0 < 0 || b1 >= lb)
            continue;
        uint32_t *p = FB + a * sa + b0 * sb;
        if (b0 == b1) {
            ink_(p, c, wd >> 8);
            continue;
        }
        ink_(p, c, 256 - ((lo & 65535) >> 8));
        for (int b = b0 + 1; b < b1; b++)
            p += sb, *p = c;
        ink_(p + sb, c, (hi & 65535) >> 8);
    }
}
static float cl(float x) { return x < 0.f ? 0.f : x > 1.f ? 1.f : x; }
static float ease(float m)
{
    m = cl(m);
    return m * m * (3.f - 2.f * m) + 0.5f * sinf(PI * m) * m * (1.f - m);
}

static int i0_(int v, int k) { return v * 5 + k * 3; }
static float up(float a, float b, float x)
{
    x = cl((x - a) / (b - a));
    return x * x * (3.f - 2.f * x);
}
static uint32_t mix32(uint32_t h, uint32_t x)
{
    h ^= x + 0x9e3779b9u + (h << 6) + (h >> 2);
    h *= 0x85ebca6bu;
    return h ^ h >> 15;
}
static float rnd(uint32_t *h)
{
    *h = mix32(*h, 7u);
    return (*h >> 8) / 16777216.f;
}
static float par(int v, int p)
{
    int hi = param_max(v, p), lo = (v == V_HAT ? p == H_PITCH : p == P_TUNE) ? -24 : 0;
    return hi > lo ? cl((float)(*param_ptr(v, p) - lo) / (hi - lo)) : 0.f;
}

/* how busy each drum is: how often it plays (its stutters and glitches too) and how much goes on in its sound. It decides how
 * much is drawn: a plain beat is a few clean petals, a dense one has the whole collage */
static void listen(int held, int snap)
{
    float sum = 0.f;
    for (int v = 0; v < NV; v++) {
        int n = 0, ex = 0, hat = v == V_HAT, h = held >> v & 1;
        uint32_t b = 0;
        for (int i = 0; i < 16; i++) {
            int on = song.cell[v][ROW_HIT].on && cell_hit(v, ROW_HIT, i);
            n += on, b |= (uint32_t)on << i;
            for (int q = ROW_STUT; q <= ROW_GLITCH; q++)
                ex += song.cell[v][q].on && cell_hit(v, q, i);
        }
        if (song.mute[v])
            n = ex = 0, b = 0;
        beat[v] = b;
        float want[8] = {par(v, hat ? H_PITCH : P_TUNE),
                         hat ? par(v, H_START) : par(v, P_RATIO),
                         hat ? par(v, H_LOOP) : par(v, P_INDEX),
                         par(v, P_DECAY),
                         hat ? par(v, H_DRIFT) : par(v, P_FEEDBK),
                         hat ? par(v, H_TONE) * .4f : par(v, P_NOISE),
                         hat ? .3f : par(v, P_SWEEP),
                         0.f};
        float snd = .34f * want[2] + .26f * want[4] + .22f * want[5] + .10f * want[1];
        if (!hat)
            snd += .12f * (*param_ptr(v, NPARAM + FX_ALGO) > 0) + .10f * (*param_ptr(v, NPARAM + FX_CWAVE) > 0) +
                   .10f * (*param_ptr(v, NPARAM + FX_MICRO) > 0);
        want[7] = n || h ? cl(.50f * cl((n - 1) / 9.f) + .22f * cl(ex / 5.f) + .62f * snd + .30f * h) : 0.f;
        float *f[8] = {tune, rat, indx, decay, fbk, grit, bend, busy};
        for (int q = 0; q < 8; q++)
            f[q][v] += (want[q] - f[q][v]) * (snap ? 1.f : .05f);
        for (int q = 0; q < NTEX; q++)
            tx_[v][q] += (((live.perf >> (NPERF + q) & 1) && (!live.tex_drums || live.tex_drums >> v & 1)) - tx_[v][q]) * .16f;
        for (int q = 1; q < NTAIL; q++)
            tl_[v][q] += ((live.tail == q && (!live.tex_drums || live.tex_drums >> v & 1)) - tl_[v][q]) * .16f;
        int w = live.worn[v];
        w = w ? w : form_worn(v);
        if (w && (w & 255) != timb[v] && worn[v] < .05f)
            timb[v] = w & 255, rank_[v] = w >> 8;
        worn[v] += ((w && (w & 255) == timb[v]) - worn[v]) * .12f;
        if (!w && worn[v] < .02f)
            timb[v] = 0;
        there[v] += ((n || h ? 1.f : 0.f) - there[v]) * (snap ? 1.f : .06f);
        sum += want[7];
    }
    all += (cl(sum / NV * 1.35f) - all) * (snap ? 1.f : .05f);
}
static int from_(uint32_t *h, int n, int recent)
{
    int late = rnd(h) < .35f;
    return late ? n - recent + (int)(rnd(h) * (recent - .01f)) : (int)(rnd(h) * (n - .01f));
}
/* a plant: two drawings grown into each other for every ring, in a proportion of its own, its paper a collage of both */
static void grow(Plant *p, int v, int id, int bar)
{
    int hat = v == V_HAT, fam = hat ? *param_ptr(v, H_SAMPLE) * 3 + 6 : *param_ptr(v, NPARAM + FX_ALGO),
        wave = hat ? 5 : *param_ptr(v, NPARAM + FX_CWAVE);
    uint32_t hs = mix32(cast_ + v, (uint32_t)id), hb = mix32(cast_ + 82u, (uint32_t)bar);
    for (int q = 0; q < nparam(v); q++)
        hs = mix32(hs, (uint32_t)*param_ptr(v, q));
    hs = mix32(hs, beat[v]), hs = mix32(hs, (uint32_t)live.worn[v]);
    for (int q = 0; q < NV; q++)
        hb = mix32(hb, beat[q]);
    static const uint8_t edges[NWAVE] = {E_LASH, E_BEAD, E_TOOTH, E_DRIP, E_LOOP, E_BARB, E_TOOTH, E_DRIP};
    uint32_t pg = mix32(cast_ + 1217u + 77u * (uint32_t)v, (uint32_t)id);
    for (int q = 0; q < NV; q++)
        pg = mix32(pg, beat[q]);
    int leaf = (int)(rnd(&pg) * (NPAINT - .01f));
    int pstock = (int)(rnd(&pg) * 6.99f), pedge = (int)(rnd(&pg) * 6.99f), ptex = from_(&pg, NTX, NEWTX);
    ptex = ptex > NTX - 9 ? NTX - 9 : ptex;
    p->id = id, p->edge = edges[wave % NWAVE];
    if (rnd(&hs) < .6f)
        p->edge = (uint8_t)pedge;
    if (timb[v])
        p->edge = (uint8_t)((timb[v] - 1) % 6);
    p->det = (rnd(&hs), (uint8_t)(rnd(&hs) * (NDET - .01f))), p->fold = (uint8_t)(rnd(&hs) * 15.9f), p->win = rnd(&hs) < .5f;
    /* light or paper: whole bars of either, and bars where they are mixed; a noisy sound turns to paper sooner */
    uint32_t hp = mix32(cast_ - 12u, (uint32_t)bar / 2u);
    float all_ = rnd(&hp);
    p->bold = all > .48f;
    p->paper = 0, p->graf = 0;
    {
        uint32_t hg = mix32(hs, 21u);
        for (int k = 0; k < 4; k++) {
            float q = rnd(&hg), z = up(.40f, .75f, foc[v]);
            p->gt[k] = (uint8_t)(rnd(&hg) * (NGRAF - .01f));
            if (q < .62f * z)
                p->graf |= (uint8_t)((q < .24f * z ? 17 : 1) << k);
        }
    } /* low bits: on the way; high: it stays a while */
    for (int k = 0; k < 4; k++) {
        float odds = all_ < .30f ? .04f : all_ > .72f ? .96f : .45f;
        p->paper |= (uint8_t)((rnd(k == 1 || k == 2 ? &hb : &hs) < odds + .35f * (grit[v] - .2f)) << k);
        p->ws[k] = (uint8_t)(rnd(&hs) * (NWASH - .01f)),
        p->stock[k] = (uint8_t)(rnd(&hs) < .4f ? pstock : (int)(rnd(&hs) * 6.99f));
        p->pt[k] = (uint8_t)(rnd(&hs) < .4f ? leaf : (int)(rnd(&hs) * (NPAINT - .01f))),
        p->ha[k] = (uint8_t)(rnd(&hs) * (NHATCH - .01f)), p->way[k] = (uint8_t)(rnd(&hs) * 3.99f),
        p->veil[k] = (uint8_t)(rnd(&hs) * 4.99f);
    }
    for (int k = 0; k < 4; k++) {
        uint32_t *h = k == 1 || k == 2 ? &hb : &hs; /* the inner rings are the beat's: the same for all five */
        /* the drum's own: from its algorithm's shelf of the library (its timbre's, when it wears one); the rest from anywhere */
        int shelf = NSH / 12,
            a = k == 0 ? ((timb[v] ? timb[v] - 1 + 5 : fam + v * 3) % 12) * shelf + (int)(rnd(h) * (shelf - .01f))
                       : (int)(rnd(h) * (NSH - .01f)),
            b = from_(h, NSH, NEWSH);
        float w = .15f + .55f * rnd(h), sk = .30f * (rnd(h) - .5f);
        if (foc[v] < .55f && k == 0 && !timb[v])
            a = b = NSH - 1 - (int)(rnd(h) * (NHAND - .01f)); /* direct */
        p->c1[k] = (uint16_t)(rnd(h) < .35f ? ptex + (int)(rnd(h) * 8.99f) : from_(h, NTX, NEWTX)),
        p->c2[k] = (uint16_t)(rnd(h) < .35f ? ptex + (int)(rnd(h) * 8.99f) : from_(h, NTX, NEWTX)),
        p->seam[k] = .25f + .5f * rnd(h);
        for (int i = 0; i < N; i++) {
            float z = cl(w + sk * sinf(2.f * PI * i / N));
            for (int c = 0; c < 2; c++)
                p->o[k][i][c] = (sh[a][i][c] * (1.f - z) + sh[b][i][c] * z) / 16384.f;
        }
    }
}
enum { A_STEM, A_STEPS, A_WOOD, A_LOOPS, A_WIRES, NACT }; /* (next to each other here: those that go together) */
static float act[NACT];
static int act_on[NACT];
static int lead;
static void conduct(int bar)
{
    uint32_t h = cast_ - 12u;
    for (int v = 0; v < NV; v++)
        h = mix32(h, beat[v]);
    static int since = -1;
    float best = -1.f;
    int top = lead;
    for (int v = 0; v < NV; v++) {
        float fx = 0.f;
        for (int q = 0; q < NTEX; q++)
            fx = fmaxf(fx, tx_[v][q]);
        for (int q = 1; q < NTAIL; q++)
            fx = fmaxf(fx, tl_[v][q]);
        float texture = cl(.45f * grit[v] + .30f * fbk[v] + .25f * worn[v] + .35f * fx),
              sound = cl(.55f * indx[v] + .25f * rat[v] + .20f * decay[v]);
        float to_ = there[v] * (.22f + .78f * up(.10f, .62f, .40f * busy[v] + .32f * texture + .28f * sound));
        foc[v] += fmaxf(-.03f, fminf(.03f, to_ - foc[v]));
        if (there[v] > .5f && to_ > best)
            best = to_, top = v;
    }
    if (since != bar / 2)
        since = bar / 2, lead = top;
    int a = (int)((h >> 3) + (uint32_t)bar * 3u) % NACT;
    if (a < 0)
        a += NACT;
    for (int q = 0; q < NACT; q++)
        act_on[q] = q == a || (all > .30f && q == (a + 1) % NACT) || (all > .62f && a != A_WOOD && q == (a + 3) % NACT);
    for (int q = 0; q < NACT; q++)
        act[q] += fmaxf(-.05f, fminf(.05f, (float)act_on[q] - act[q]));
}
/* one petal's outline before it is put in its place: how far out, how far round. Between two plants it goes through corners
 * (geometric) and a fold: shut like a leaf and opened as the other, or its tip turned back over it. The drum's sound bends it:
 * TUNE its width, DECAY its length, RATIO how many lobes and INDEX how deep, FEEDBACK a shaking pen, SWEEP its curl, and its
 * own waveform runs along the edge as it sounds */
/* how high a petal stands at x of its length: they rise from the water like a cup, the inner ones steeper; a drum's sound
 * lifts them, a hand on it lifts them more */
static float height(int k, float x, float e, float h, float v, float t)
{
    static const float up_[4] = {.20f, .30f, .36f, .10f};
    return x * x * (up_[k] + .10f * e + .34f * h + .035f * sinf(t * 1.7f + v * 1.3f + k));
}
static void outline(const Plant *a, const Plant *b, int v, int k, float m, float e, float h, float t, float thin, float *rr,
                    float *gg, float *hh, float *wid, float *len)
{
    float z = ease(m), fr = a != b ? sinf(PI * cl(m)) : 0.f, wd = 1.f, c[N][2], own = k == 0 || k == 3 ? 1.f : .45f,
          cx = k == 0 || k == 3 ? busy[v] : all;
    float L = (rg[k].tip - rg[k].root) * (0.80f + .18f * decay[v] * own + 0.10f * e + 0.16f * h) * (.45f + .55f * there[v]),
          wild = up(.10f, .42f, cx) * (.30f + .70f * up(.35f, .7f, foc[v]));
    int fold = a != b && ((b->fold + k) & 1);
    if (fold)
        wd = fabsf(cosf(PI * cl(m))), z = m < 0.5f ? 0.f : 1.f;
    for (int i = 0; i < N; i++) {
        float u = i / (float)N, x = .5f - .5f * cosf(2.f * PI * u),
              y = sinf(2.f * PI * u) * (.12f + .11f * sinf(PI * powf(x, 1.3f))); /* the plain petal all of them come from */
        static float sy = 0.f;
        if (!i)
            sy = sh[0][N / 4][1] > 0 ? 1.f : -1.f;
        float X = a->o[k][i][0] * (1.f - z) + b->o[k][i][0] * z, Y = a->o[k][i][1] * (1.f - z) + b->o[k][i][1] * z;
        c[i][0] = x + (X - x) * wild, c[i][1] = sy * y + (Y - sy * y) * wild;
    }
    if (fr > 0.02f) { /* its corners: every 8th or 9th point stays, the others move onto the lines between them */
        static const int kn[8] = {0, 8, 17, 25, 32, 40, 48, 57};
        float g = fminf(1.f, 1.4f * fr);
        for (int s = 0; s < 8; s++) {
            int i0 = kn[s], i1 = s < 7 ? kn[s + 1] : N;
            for (int i = i0 + 1; i < i1; i++)
                for (int q = 0; q < 2; q++) {
                    float f = (float)(i - i0) / (i1 - i0), l = c[i0][q] * (1.f - f) + c[i1 % N][q] * f;
                    c[i][q] += (l - c[i][q]) * g;
                }
        }
    }
    float uf = 1.f - 0.45f * fr * !fold, lobes = 1.f + floorf(rat[v] * 4.9f), deep = .36f * indx[v] * own,
          shake = .045f * fbk[v] * own;
    *wid = (b->bold && k == 0 ? 1.5f : 1.f) * wd * (1.f + 0.22f * h) * (1.f + own * (.35f - .7f * tune[v])) *
           (.35f + .65f * there[v]) * thin,
    *len = L;
    for (int i = 0; i < N; i++) {
        float x = c[i][0], y = c[i][1] * *wid *
                               (1.f - deep * (.5f + .5f * cosf(2.f * PI * lobes * (x + .07f * sinf(x * 9.f + v)) + t * .7f)) *
                                          sinf(PI * cl(x)));
        if (x > uf)
            y += 0.25f * (x - uf), x = 2.f * uf - x;        /* the tip turned back */
        float xb = x + (1.f - 2.f * x) * tl_[v][TAIL_BACK]; /* BACK: the petal the other way round, its tip at the heart */
        float u = rg[k].root + xb * L, w = y * L + 0.012f;
        w += tx_[v][TX_BEND] * .085f * sinf(x * 11.f - t * 9.f) * x; /* BEND: a wave runs along it */
        if (tx_[v][TX_SPARK] > .05f && i % 3 == 0)
            w += (y > 0.f ? 1.f : -1.f) * tx_[v][TX_SPARK] * .10f * ((i * 7 + (int)(t * 20.f)) % 5) / 4.f; /* SPARK: spikes */
        w += (shake * .75f * (sinf(i * 1.1f + v + floorf(t * 5.f)) + .7f * sinf(i * 2.37f + v * 2.f - floorf(t * 5.f) * 1.7f)) +
              (0.030f * e + 0.012f * h) * vis_at(v, (float)i / N)) *
             sinf(PI * cl(x));
        float r = sqrtf(u * u + w * w);
        rr[i] = r, gg[i] = atan2f(w, u) + rg[k].lean * (k == 3 ? 1.f : 1.f) + fr * 0.5f * (r - 0.2f) +
                           own * (bend[v] - .35f) * .45f * x * x + tx_[v][TX_BEND] * .22f * sinf(t * 5.f + v) * x;
        hh[i] = height(k, xb, e, h, (float)v, t) - 1.1f * w * w / (L + .1f); /* (and hollow across, like a spoon) */
    }
}
static int in_(float y) { return y > TOP && y < LOW; }
static uint8_t lum[30][25];
static const uint8_t (*hand_)[100];
static int h_mk, line_,
    reach_; /* the timbre's texture, how strong; a petal that is only line, and how far the texture reaches in it */
/* a petal as paper: its colours by shade, by how much wash has soaked in and by ink; the wash; how far it has turned, 0..130 */
typedef struct {
    uint32_t c[8][4][16];
    const uint8_t (*wash)[100], (*gr)[128];
    int to, wet;
    const uint32_t (*paint)[50];
    uint32_t tint;
} Sheet;
static uint8_t cloud[120][100]; /* a slow unevenness, 0..255: how a wash creeps. Whatever changes in a petal comes and goes by it,
                                   never along a cut */
static uint8_t veil[30][25];    /* where in the petal it is drawn on, and where it is left bare */
static void clouds(void)
{
    for (int b = 0; b < 120; b++)
        for (int a = 0; a < 100; a++) {
            float x = a * .063f, y = b * .055f, u = x + .8f * sinf(y * 1.7f + 1.f) + .3f * sinf(x * 3.1f),
                  w = y + .7f * sinf(x * 1.3f) + .3f * sinf(y * 2.9f + 2.f),
                  q = .5f + .27f * sinf(u * 1.9f + w * .6f) + .20f * sinf(w * 2.6f - u * .8f + 1.3f) +
                      .10f * sinf(u * 5.3f + w * 4.1f);
            cloud[b][a] = (uint8_t)(cl(q) * 215.f + grain[0][b][a] * 40 / 255);
        }
}
/* the drawing dies away from one place in the petal: its root, one side, its tip, its middle, the other side; how: 0 bare .. 1 */
static void veils(int kind, float how)
{
    for (int j = 0; j < 30; j++)
        for (int i = 0; i < 25; i++) {
            float x = i / 24.f, y = j / 29.f,
                  d = kind == 0   ? x
                      : kind == 1 ? .15f + .8f * y
                      : kind == 2 ? 1.f - x
                      : kind == 3 ? .1f + 1.7f * fabsf(y - .5f)
                                  : .95f - .8f * y;
            veil[j][i] = (uint8_t)(cl((how * 1.25f - d + .45f * (cloud[j * 4][i * 4] / 255.f - .5f)) * 2.6f) * 255.f);
        }
}
static const uint8_t (*gt_)[100];
static int g_to;
static uint32_t g_c[3][8]; /* the lettering in it: how far it has come, its ground, its strokes, their shadow */
static int wv_a[100], wv_back[100], wv_dim[100], wv_on; /* a petal woven of strips: weave_set */
/* filled with its drawing. Each place on the screen is looked up by how far along the petal it is and how far across, between its
 * own two edges there, so that the drawing narrows and bends with it */
static int from_b = 60; /* which part of the drawing is over its middle line */
static void filled(const float *xy, const uint8_t (*ta)[100], const uint8_t (*tb)[100], float wipe, const uint32_t (*pal)[32],
                   const float *mt, int dust, const Sheet *pp)
{
    static short l[SCREEN_H][8];
    static uint8_t nl[SCREEN_H];
    float lo = 1e9f, hi = -1e9f, e0[100], e1[100], most = 1.f;
    int mid[100], per[100];
    const int same = (int)(hypotf(mt[0], mt[1]) / fmaxf(.05f, hypotf(mt[3], mt[4])) * 1.12f * 1024.f);
    for (int i = 0; i < 100; i++)
        e0[i] = 1e9f, e1[i] = -1e9f;
    for (int i = 0; i < N; i++)
        lo = fminf(lo, xy[2 * i + 1]), hi = fmaxf(hi, xy[2 * i + 1]);
    int top = lo < TOP ? TOP : (int)ceilf(lo), end = hi > LOW ? LOW : (int)floorf(hi);
    for (int j = top; j <= end; j++)
        nl[j] = 0;
    for (int i = 0, m = N - 1; i < N; m = i++) {
        float x0 = xy[2 * m], y0 = xy[2 * m + 1], x1 = xy[2 * i], y1 = xy[2 * i + 1];
        float a0 = mt[0] * x0 + mt[1] * y0 + mt[2], b0 = mt[3] * x0 + mt[4] * y0 + mt[5], a1 = mt[0] * x1 + mt[1] * y1 + mt[2],
              b1 = mt[3] * x1 + mt[4] * y1 + mt[5];
        int n = 1 + (int)fminf(99.f, fabsf(a1 - a0));
        for (int q = 0; q <= n; q++) {
            float z = q / (float)n, b = b0 + (b1 - b0) * z;
            int a = (int)(a0 + (a1 - a0) * z);
            a = a < 0 ? 0 : a > 99 ? 99 : a;
            e0[a] = fminf(e0[a], b), e1[a] = fmaxf(e1[a], b);
        }
        if (y0 > y1) {
            float s = x0;
            x0 = x1, x1 = s, s = y0, y0 = y1, y1 = s;
        }
        int j0 = (int)ceilf(y0), j1 = (int)ceilf(y1);
        if (j0 >= j1)
            continue;
        float kx = (x1 - x0) / (y1 - y0);
        j0 = j0 < top ? top : j0;
        for (int j = j0; j < j1 && j <= end; j++)
            if (nl[j] < 8)
                l[j][nl[j]++] = (short)(x0 + kx * (j - y0) + 0.5f);
    }
    for (int a = 0; a < 100; a++)
        most = e1[a] > e0[a] ? fmaxf(most, e1[a] - e0[a]) : most;
    float m0 = 60.f, w0 = most;
    for (int a = 0; a < 100; a++) {
        if (e1[a] > e0[a])
            m0 = (e0[a] + e1[a]) * .5f, w0 = e1[a] - e0[a];
        mid[a] = (int)(m0 * 65536.f), per[a] = (int)(116.f / (.55f * w0 + .45f * most) * 1024.f);
    }
    int wp = (int)(wipe * 300.f), gto = g_to * 3;
    for (int j = top; j <= end; j++) {
        short *q = l[j];
        int n = nl[j];
        for (int i = 1; i < n; i++) {
            short s = q[i];
            int b = i;
            for (; b && q[b - 1] > s; b--)
                q[b] = q[b - 1];
            q[b] = s;
        }
        for (int i = 0; i + 1 < n; i += 2) {
            int x0 = q[i] < 0 ? 0 : q[i], x1 = q[i + 1] > SCREEN_W ? SCREEN_W : q[i + 1];
            uint32_t *d = FB + j * SCREEN_W;
            if (line_ && !dust && !g_to) {
                for (int x = x0; x < x1; x++)
                    d[x] = pal[1][0];
                continue;
            }
            int u = (int)((mt[0] * x0 + mt[1] * j + mt[2]) * 65536.f), w = (int)((mt[3] * x0 + mt[4] * j + mt[5]) * 65536.f),
                du = (int)(mt[0] * 65536.f), dw = (int)(mt[3] * 65536.f);
            for (int x = x0; x < x1; x++, u += du, w += dw) {
                int a = u >> 16;
                a = a < 0 ? 0 : a > 99 ? 99 : a;
                int64_t off_ = w - mid[a];
                int bn = 60 + (int)(off_ * per[a] >> 26), b = from_b + (int)(off_ * same >> 26);
                bn = bn < 0 ? 0 : bn > 119 ? 119 : bn, b = b < 0 ? 0 : b > 119 ? 119 : b;
                if (dust && (int)(((unsigned)(x >> 1) * 73u ^ (unsigned)(j >> 1) * 151u ^ (unsigned)((x >> 1) * (j >> 1)) * 29u) &
                                  255u) < dust + a)
                    continue; /* DUST: it comes apart in grains, from the tip */
                if (line_ && !g_to) {
                    d[x] = pal[1][0];
                    continue;
                }
                int cd = cloud[bn][a], at = (cd * 3 + a * 5) >> 3, v = veil[bn >> 2][a >> 2], ink, li = lum[bn >> 2][a >> 2];
                if (wv_on)
                    li -= wv_dim[a], li = li < 0 ? 0 : li, ink = (wv_back[a] ? ta : tb)[b][wv_a[a]];
                else {
                    int t = (wp - at) * 5;
                    t = t < 0 ? 0 : t > 256 ? 256 : t;
                    ink = !t ? ta[b][a] : t == 256 ? tb[b][a] : (ta[b][a] * (256 - t) + tb[b][a] * t) >> 8;
                }
                ink = ink * v >> 8;
                if (hand_ && v > 70) {
                    li += hand_[b][a] > 130 ? h_mk : -(h_mk >> 1);
                    li = li < 0 ? 0 : li > 7 ? 7 : li;
                }
                if (g_to && at < gto) { /* strokes in two tones with a hard shadow, on the drum's dark */
                    int in2 = gt_[b][a] > 110, sd = !in2 && gt_[b > 5 ? b - 5 : 0][a > 4 ? a - 4 : 0] > 110;
                    uint32_t c = in2 ? g_c[1][a >> 4] : sd ? 0x050409 : g_c[0][li];
                    int t = (gto - at) * 9;
                    d[x] = t < 256 ? pal[li][ink >> 3] : c;
                    if (t < 256)
                        ink_(&d[x], c, t);
                    continue;
                }
                d[x] = pal[li][ink >> 3];
                if (pp) {
                    int g = pp->gr[(b + b) & 127][(a + a + j) & 127],
                        t = (pp->to * 3 - 60 - at - (g >> 3)) *
                            7; /* paper comes up through it as a wash dries, not along an edge */
                    t = t > 256 ? 256 : t;
                    if (wv_on && wv_back[a])
                        t = t * 5 >> 3; /* (a strip turned over is a shade darker) */
                    if (t <= 0)
                        continue;
                    int w2 = pp->wash[bn][a] + pp->wet, l2 = li + (g > 205) - (g < 40);
                    w2 = w2 > 255 ? 255 : w2 < 0 ? 0 : w2, l2 = l2 < 0 ? 0 : l2 > 7 ? 7 : l2;
                    uint32_t c = pp->c[l2][w2 >> 6][ink >> 4];
                    if (pp->paint) { /* paint on it, thin where the cloud is thin; some of the drum's colour in it; the ink over
                                        it */
                        static const uint8_t dim[8] = {130, 168, 200, 222, 238, 248, 253, 255};
                        int k = (255 - cd + (a >> 1) - 70) * 3;
                        k = k < 0 ? 0 : k > 225 ? 225 : k;
                        k = k * (256 - ink) >> 8;
                        uint32_t q2 = ((pp->paint[b >> 1][a >> 1] >> 3 & 0x1f1f1f) * 6u) + pp->tint * 2u, m = dim[l2];
                        ink_(&c, (((q2 & 0xff00ff) * m >> 8) & 0xff00ff) | (((q2 & 0xff00) * m >> 8) & 0xff00), k);
                    }
                    if (t >= 256)
                        d[x] = c;
                    else
                        ink_(&d[x], c, t);
                }
            }
        }
    }
}
/* a petal drawn on with a pen: n strokes of a way of hatching (between two ways, while it changes), laid by the petal's own
 * edges. way: 0 veins from its middle, 1 across it, 2 along it, 3 across one side only */
static void at_(const float *xy, float x, float y, float *X, float *Y)
{
    float i = acosf(1.f - 2.f * cl(x)) / (2.f * PI) * N;
    int k = (int)i;
    float f = i - k;
    int k1 = k + 1 > N / 2 ? N / 2 : k + 1, l0 = (N - k) % N, l1 = N - k1;
    float ux = xy[2 * k] + (xy[2 * k1] - xy[2 * k]) * f, uy = xy[2 * k + 1] + (xy[2 * k1 + 1] - xy[2 * k + 1]) * f,
          lx = xy[2 * l0] + (xy[2 * l1] - xy[2 * l0]) * f, ly = xy[2 * l0 + 1] + (xy[2 * l1 + 1] - xy[2 * l0 + 1]) * f;
    y = (y + 1.f) * .5f, *X = lx + (ux - lx) * y, *Y = ly + (uy - ly) * y;
}
static void strokes(const float *xy, int h0, int h1, float z, int way, float n, uint32_t c, float wide, int seed)
{
    float s = 0.f, all_ = 0.f;
    int cnt = (int)ceilf(n), first = seed % 11;
    if (cnt < 1)
        return;
    cnt = cnt > 13 ? 13 : cnt;
#define H_(q) ((hatch[h0][first + i][q] * (1.f - z) + hatch[h1][first + i][q] * z))
    for (int i = 0; i < cnt; i++)
        all_ += H_(0) / 32.f + .25f;
    for (int i = 0; i < cnt; i++) {
        float g = H_(0) / 32.f + .25f, p = (s + g * .5f) / all_, lean = H_(1) / 100.f, bow = H_(2) / 200.f,
              len = .45f + .55f * H_(3) / 127.f, on = cl(n - i);
        s += g;
        for (int side = 1; side >= (way == 0 ? -1 : 1); side -= 2) {
            float x0, y0, x1, y1, lx = 0.f, ly = 0.f;
            if (way == 0)
                x0 = .06f + .74f * p, y0 = .05f * side, x1 = x0 + .16f + .30f * lean, y1 = side * (.25f + .68f * len);
            else if (way == 1)
                x0 = .10f + .80f * p - .10f, y0 = -.86f * len, x1 = x0 + .20f + .45f * lean, y1 = .90f * len;
            else if (way == 2)
                x0 = .10f + .20f * (1.f - len), y0 = (-.80f + 1.6f * p), x1 = x0 + .80f * len, y1 = y0 * (.75f + lean);
            else
                x0 = .08f + .78f * p, y0 = seed & 1 ? .95f : -.95f, x1 = x0 + .10f + .30f * lean, y1 = y0 * (1.f - 1.15f * len);
            for (int j = 0; j <= 7 * on; j++) {
                float f = j / 7.f, b = bow * sinf(PI * f) * .8f, x, y, sw = H_(4 + (j < 6 ? j : 5)) / 40.f;
                at_(xy, x0 + (x1 - x0) * f + (way == 2 ? 0.f : b), y0 + (y1 - y0) * f + (way == 2 ? b * 1.5f : 0.f), &x, &y);
                if (j && in_(y - 3.f) && in_(ly - 3.f) && in_(y + 3.f) && in_(ly + 3.f))
                    pen(lx, ly, x, y, fminf(5.f, .7f + wide * sw), c);
                lx = x, ly = y;
            }
        }
    }
#undef H_
}
static void loop(const float *xy, float w, uint32_t c, int step)
{
    for (int i = 0; i < N; i += step) {
        int m = (i + step) % N;
        if (xy[2 * i + 1] > TOP && xy[2 * m + 1] > TOP && xy[2 * i + 1] < LOW && xy[2 * m + 1] < LOW)
            pen(xy[2 * i], xy[2 * i + 1], xy[2 * m], xy[2 * m + 1], w, c);
    }
}
/* a petal's edge, in the manner of the drawings: lashes, feather barbs, a beaded cord, drips and splatter, a run of loops, teeth
 */
static void edge(const float *xy, int kind, float amt, float t, uint32_t c, int seed)
{
    float ar = 0.f;
    for (int i = 0, m = N - 1; i < N; m = i++)
        ar += xy[2 * m] * xy[2 * i + 1] - xy[2 * i] * xy[2 * m + 1];
    float o = ar > 0.f ? 1.f : -1.f, lx = 0.f, ly = 0.f;
    if (amt < 0.1f)
        return;
    for (int i = 0; i < N; i += kind == E_LOOP ? 1 : 2) {
        int m = (i + 2) % N;
        float x = xy[2 * i], y = xy[2 * i + 1], dx = xy[2 * m] - x, dy = xy[2 * m + 1] - y, d = sqrtf(dx * dx + dy * dy) + .01f;
        dx /= d, dy /= d;
        uint32_t he_ = mix32((uint32_t)(i + 1), (uint32_t)seed);
        float nx = dy * o, ny = -dx * o, z = i / (float)N, gate_ = sinf(z * 9.f + seed * 1.7f) + .8f * sinf(z * 23.f + seed),
              one = rnd(&he_), two = rnd(&he_), sw = one * one * 1.9f - .15f;
        dx += (two - .5f) * .9f * dy, dy -= (two - .5f) * .9f * dx;
        if (gate_ < .1f || rnd(&he_) < .22f) {
            lx = 0.f;
            continue;
        }
        if (kind == E_LOOP) { /* the pen goes round and round along it */
            float a = i * 1.75f + 1.6f * one, X = x + (nx * (1.f - cosf(a)) * 3.6f + dx * sinf(a) * 3.8f) * amt,
                  Y = y + (ny * (1.f - cosf(a)) * 3.6f + dy * sinf(a) * 3.8f) * amt;
            if (i && lx > 0.f && in_(Y) && in_(ly))
                pen(lx, ly, X, Y, .8f + 1.2f * one, c);
            lx = X, ly = Y;
            continue;
        }
        if (d < 2.f || !in_(y))
            continue;
        if (kind == E_LASH && z > .08f && z < .92f) {
            float l = (5.f + 7.f * sw) * amt, b = 0.5f * l, X = x + nx * l + dx * b, Y = y + ny * l + dy * b;
            if (in_(Y))
                pen(x, y, x + nx * l * .55f + dx * b * .2f, y + ny * l * .55f + dy * b * .2f, 2.2f, c),
                    pen(x + nx * l * .55f + dx * b * .2f, y + ny * l * .55f + dy * b * .2f, X, Y, 1.f, c);
        }
        else if (kind == E_BARB) {
            float l = (4.f + 5.f * sw) * amt, q = z < .5f ? 1.f : -1.f, X = x + nx * l * .6f + q * dx * l * 1.2f,
                  Y = y + ny * l * .6f + q * dy * l * 1.2f;
            if (in_(Y))
                pen(x, y, X, Y, 1.4f, c), pen(X, Y, x + q * dx * d * .5f, y + q * dy * d * .5f, 1.f, c);
        }
        else if (kind == E_BEAD) {
            if (two < .5f)
                gfx_ring(x + nx * 2.f, y + ny * 2.f, (1.6f + 2.2f * sw) * amt, 1.1f, c);
        }
        else if (kind == E_TOOTH) {
            float l = (3.f + 9.f * one * one) * amt, X = x + dx * d * .5f + nx * l, Y = y + dy * d * .5f + ny * l;
            if (in_(Y))
                pen(x, y, X, Y, 1.2f, c), pen(X, Y, x + dx * d, y + dy * d, 1.2f, c);
        }
        else if (kind == E_HATCH) { /* shaded with strokes that all lean the same way, crossed where it is deepest */
            float l = (5.f + 6.f * sw) * amt;
            if (in_(y - l) && in_(y + l)) {
                pen(x - l * .7f, y + l * .7f, x + l * .7f, y - l * .7f, 1.f, c);
                if (sw > .6f)
                    pen(x - l * .6f, y - l * .6f, x + l * .6f, y + l * .6f, 1.f, c);
            }
        }
        else if (kind == E_DRIP) {
            int h = (i * 37 + seed * 11) % 16;
            if (h < 5) {
                float l = (5.f + 3.f * h) * amt * (0.75f + 0.25f * sinf(t * 3.f + h)), Y = fminf(LOW - 2.f, y + l);
                pen(x, y, x, Y, 1.4f, c), gfx_disc(x, Y, 1.7f, c);
            }
            else if (h < 9) {
                float l = (5.f + 2.5f * (h - 4)) * amt;
                if (in_(y + ny * l))
                    gfx_disc(x + nx * l, y + ny * l, 0.8f + 0.35f * (h - 5), c);
            }
        }
    }
}
/* seen from a little above, the near side larger; the whole flower rocks slowly on the water */
static float rock, tilt = 1.f;
static void see(float r, float a, float z, float *x, float *y)
{
    a += rock;
    float X = sinf(a) * r, Y = cosf(a) * r, near_ = 1.f / (1.f + .13f * Y - .10f * z);
    *x = CX + X * near_ * RX, *y = CY - (Y * RY * tilt + z * 92.f) * near_;
}
static void place(const float *r, const float *g, const float *hh, float ang, float sg, float zoom, float *xy)
{
    for (int i = 0; i < N; i++)
        see(r[i] * zoom, ang + sg * g[i], hh[i], &xy[2 * i], &xy[2 * i + 1]);
}
/* light and shade over a petal, by its place in the cut-out: a crease down the middle, dark at the root, a bright tip; and the
 * pattern of the timbre it wears, one for each of the twelve, clearer with its rank */
static void shade(int v, int k, float deep)
{
    float mk = (k == 0 || k == 3 ? 1.f : 0.f) * worn[v] * (.30f + .12f * rank_[v]);
    for (int j = 0; j < 30; j++)
        for (int i = 0; i < 25; i++) {
            (void)k;
            float x = i / 24.f, y = (j - 14.5f) / 14.5f, l = .50f + .42f * x + (y > 0.f ? .16f : -.16f) - .55f * y * y;
            l = .72f + (l - .72f) * deep;
            lum[j][i] = (uint8_t)(cl(l) * 7.f + .5f);
        }
    hand_ = timb[v] ? hand[(timb[v] - 1) % 12] : NULL, h_mk = mk > .15f ? 2 : mk > .04f;
}
static int grid_v, grid_at, now_bar;
static float
    drawn[NV]; /* how much of its petals is drawn on: one or two drums at a time, the others stay colour and a few strokes */
static void detail(int s, float cx, float cy, float rad, uint32_t hue, float light)
{
    uint32_t in = gfx_mix(hue, 0xffffff, 0.35f);
    gfx_disc(cx, cy, rad, gfx_mix(0x0d0d14, hue, 0.12f));
    uint32_t hd = mix32(cast_ + (uint32_t)s, (uint32_t)now_bar);
    float fu = 24.f * rnd(&hd), fv = 24.f * rnd(&hd);
    if (s >= NDET) {
        for (int i = 0; i < 16; i++) {
            float q = rad * .33f, x = cx + (i % 4 - 1.5f) * q, y = cy + (i / 4 - 1.5f) * q, k = q * .36f, w = .5f * sinf(i * 5.f);
            int on = beat[grid_v] >> i & 1, now_ = i == grid_at;
            uint32_t c = gfx_mix(0x0d0d14, now_ ? 0xffffff : in, on || now_ ? 1.f : .5f);
            if (y - k < TOP + 1 || y + k > LOW - 1)
                continue;
            pen(x - k, y - k + w, x + k, y - k, 1.f, c), pen(x + k, y - k, x + k + w, y + k, 1.f, c),
                pen(x + k + w, y + k, x - k, y + k - w, 1.f, c), pen(x - k, y + k - w, x - k, y - k + w, 1.f, c);
            if (on)
                pen(x - k, y, x + k, y, k * 1.7f, c);
        }
    }
    else
        for (int j = (int)-rad; j <= rad; j++) {
            int y = (int)cy + j;
            float e = sqrtf(fmaxf(0.f, rad * rad - j * j)) - 1.f;
            if (y < TOP || y > LOW)
                continue;
            for (int i = (int)-e; i <= e; i++) {
                int x = (int)cx + i, v = det[s][(int)(fv + (j / rad + 1.f) * 15.9f)][(int)(fu + (i / rad + 1.f) * 15.9f)];
                if (v > 40 && x >= 0 && x < SCREEN_W)
                    FB[y * SCREEN_W + x] = gfx_mix(FB[y * SCREEN_W + x], in, v / 255.f * light);
            }
        }
    gfx_ring(cx, cy, rad, 1.2f, gfx_mix(0x0d0d14, in, light));
}
/* one branch, from u out along the petal and w to the side of it, and those that fork from it */
static void twig(float a0, float u, float w, float dir, float l, int deep, float g, float t, uint32_t *h, uint32_t c)
{
    float l1 = l * cl(g), u1 = u + l1 * cosf(dir), w1 = w + l1 * sinf(dir), x, y, X, Y;
    see(u, a0 + w / u, 0.f, &x, &y), see(u1, a0 + w1 / u1, 0.f, &X, &Y);
    if (in_(y - 3.f) && in_(Y - 3.f) && in_(y + 3.f) && in_(Y + 3.f))
        pen(x, y, X, Y, 2.4f + .9f * deep, 0x0d0d14), pen(x, y, X, Y, 1.f + .9f * deep, c);
    if (deep <= 0 || g < .8f)
        return;
    int n = rnd(h) < .3f ? 3 : 2;
    for (int i = 0; i < n; i++)
        twig(a0, u1, w1, dir * .75f + (i - (n - 1) * .5f) * (.75f + .5f * rnd(h)) + .10f * sinf(t * 3.f + u1 * 9.f),
             l * (.62f + .25f * rnd(h)), deep - 1, (g - .8f) * 1.35f, t, h, c);
}
static int loud_ = 1;     /* whether the oversaturated colour may come at all */
static int blue_line = 1; /* the blue line that runs along the petals at the beat */
static void stroke_(float x0, float y0, float x1, float y1, float w, uint32_t c)
{
    if (in_(y0 - w) && in_(y1 - w) && in_(y0 + w) && in_(y1 + w))
        pen(x0, y0, x1, y1, w, c);
}
/* plain shapes, one kind to a drum, each hit's in its place round the clock (page 054957) */
static void plain(double inbar, float amt, const uint32_t *col)
{
    for (int v = 0; v < NV; v++)
        for (int i = 0; i < 16; i++) {
            if (!(beat[v] >> i & 1))
                continue;
            uint32_t h = mix32((uint32_t)(i * 5 + v), 11u);
            float d = (float)inbar - i, on = d >= 0.f && d < 4.f ? 1.f - d / 4.f : 0.f, x, y;
            see(.80f + .12f * rnd(&h), i * PI / 8.f - PI * .5f + .2f * (rnd(&h) - .5f), 0.f, &x, &y);
            float z = 15.f + 5.f * on, a = .35f * (rnd(&h) - .5f), ca = cosf(a), sa = sinf(a);
            y = fmaxf(TOP + z + 4.f, fminf(LOW - z - 4.f, y));
            uint32_t c = gfx_mix(0x0d0d14, gfx_mix(col[v], 0xf0e8d4, .45f + .4f * on), amt * (.7f + .3f * on));
#define Q(u, w) x + z *((u) * ca - (w) * sa), y + z *((u) * sa + (w) * ca)
            if (v % 4 == 1) { /* a block, hatched nearly black */
                stroke_(Q(-.5f, -.6f), Q(.55f, -.55f), 1.6f, c), stroke_(Q(.55f, -.55f), Q(.5f, .6f), 1.6f, c),
                    stroke_(Q(.5f, .6f), Q(-.6f, .5f), 1.6f, c), stroke_(Q(-.6f, .5f), Q(-.5f, -.6f), 1.6f, c);
                for (int q = 0; q < 7; q++)
                    stroke_(Q(-.42f + q * .14f, -.5f), Q(-.5f + q * .14f, .46f), 1.3f, c);
            }
            else if (v % 4 == 2)
                stroke_(Q(-.12f, -.9f), Q(-.35f, .8f), 1.6f, c), stroke_(Q(-.35f, .8f), Q(.35f, .85f), 1.6f, c),
                    stroke_(Q(.35f, .85f), Q(.08f, .1f), 1.6f, c), stroke_(Q(.08f, .1f), Q(-.12f, -.9f), 1.6f, c); /* a sliver */
            else {
                float w = v % 4 == 0 ? (v ? .30f : 1.f) : .62f, px = 0.f, py = 0.f; /* a round, or a thin oval */
                for (int q = 0; q <= 18; q++) {
                    float b = q * PI / 9.f, u = w * cosf(b), o = sinf(b), X = x + z * (u * ca - o * sa),
                          Y = y + z * (u * sa + o * ca);
                    if (q)
                        stroke_(px, py, X, Y, 1.6f, c);
                    px = X, py = Y;
                }
            }
#undef Q
        }
}
/* a long straight line for each drum, from edge to edge; where one is hit it breaks into steps (page 060318) */
static void straight(double inbar, float amt, const uint32_t *col)
{
    for (int v = 0; v < NV; v++) {
        if (there[v] < .3f)
            continue;
        uint32_t h = mix32(beat[v], (uint32_t)v + 3u);
        float x0 = 70.f + 125.f * v + 30.f * rnd(&h), x1 = x0 + 150.f * (rnd(&h) - .5f), px = 0.f, py = 0.f;
        for (int i = 0; i <= 64; i++) {
            float z = i / 64.f, k = 0.f;
            int st = i / 4 & 15;
            float d = (float)inbar - st;
            if (beat[v] >> st & 1)
                k = (8.f + 22.f * (d >= 0.f && d < 4.f ? 1.f - d / 4.f : 0.f)) * (float[]){0.f, .55f, 1.f, .35f}[i & 3];
            float x = x0 + (x1 - x0) * z + k * (v & 1 ? -1.f : 1.f), y = TOP + 4.f + (LOW - TOP - 8.f) * z;
            if (i && !(y < 98.f && (x < 112.f || x > 424.f)))
                stroke_(px, py, x, y, 1.5f, gfx_mix(0x0d0d14, gfx_mix(col[v], 0xe9e2d0, .5f), amt * (.55f + .4f * en[v])));
            px = x, py = y;
        }
    }
}
/* one level line, and a falling curve of small rounds that dwindle to dots: a round for each step, larger where the beat is hit
 * (page 061303) */
static void falling(double inbar, float amt)
{
    float px = 0.f, py = 0.f;
    uint32_t any = beat[0] | beat[1] | beat[2] | beat[3] | beat[4], c = gfx_mix(0x0d0d14, 0xe9e2d0, amt * .75f);
    for (int i = 0; i <= 30; i++) {
        float x = 24.f + i * 19.7f, y = 268.f + 1.6f * sinf(i * 1.3f) + 1.2f * sinf(i * .47f);
        if (i)
            stroke_(px, py, x, y, 1.4f, gfx_mix(0x0d0d14, 0xe9e2d0, amt * .5f));
        px = x, py = y;
    }
    for (int i = 0; i < 16; i++) {
        float z = i / 15.f, x = 598.f - 480.f * powf(z, .62f), y = 326.f - 214.f * z * z, d = (float)inbar - i,
              on = d >= 0.f && d < 3.f ? 1.f - d / 3.f : 0.f, q = (6.5f - 5.4f * z) * (any >> i & 1 ? 1.5f : .8f) + 3.f * on;
        if (q > 2.f)
            gfx_ring(x, y, q, 1.4f + on, gfx_mix(c, 0xffffff, on * amt));
        else
            gfx_disc(x, y, fmaxf(1.1f, q * .8f), gfx_mix(c, 0xffffff, on * amt));
    }
}
/* what makes each of the two happen: change only these */
static int weave_on = 1;
static int weaves(uint32_t *h)
{
    float q = rnd(h);
    return !weave_on ? 0 : q < .35f ? 2 : q < .75f ? 1 : 0;
}                                                                 /* how many drums have a woven petal, these two bars */
static int tears(int stut, int glitch) { return stut || glitch; } /* it is ripped and falls */
/* the front and the back of one page cut into strips, some of them turned over, so that two drawings run through each other: only
 * inside a petal or two, over two bars, each strip turning slowly at a time of its own and back again before the petal changes */
static int woven[NV];
static void weave_pick(int bar)
{
    static int since = -1;
    if (since == bar / 2)
        return;
    since = bar / 2;
    memset(woven, 0, sizeof woven);
    uint32_t h = mix32(cast_ + 9u, (uint32_t)since);
    int first = (int)(rnd(&h) * 4.99f), left = weaves(&h);
    for (int i = 0; i < NV && left; i++) {
        int v = (first + i * 2) % NV;
        if (there[v] > .6f && foc[v] > .42f)
            woven[v] = 1 + (rnd(&h) < .5f), left--;
    } /* 1 the petals above, 2 the ones below */
}
static void weave_set(int v, float at)
{
    uint32_t h = mix32(cast_ + 31u, (uint32_t)(to[v].id * 5 + v));
    wv_on = 1;
    for (int a0 = 0, i = 0; a0 < 100; i++) {
        int w = 9 + (int)(rnd(&h) * 8.f);
        float s0 = 8.5f + 6.f * rnd(&h), s1 = 21.f + 4.f * rnd(&h);
        w = a0 + w > 92 ? 100 - a0 : w;
        float p = i & 1 ? up(s0, s0 + 5.f, at) * (1.f - up(s1, s1 + 5.f, at)) : 0.f, c = cosf(PI * p), sq = fmaxf(.12f, fabsf(c)),
              m = a0 + w * .5f;
        for (int a = a0; a < a0 + w; a++) {
            float q = (a + .5f - m) / sq;
            int off = fabsf(q) > w * .5f;
            q = m + fmaxf(-w * .5f, fminf(w * .5f - 1.f, q));
            wv_a[a] = q < 0.f ? 0 : q > 99.f ? 99 : (int)q, wv_back[a] = c < 0.f, wv_dim[a] = off ? 2 : fabsf(c) < .8f;
        }
        a0 += w;
    }
}
/* a drawing ripped up and let fall: two rough pieces of it tear loose, drop, turn, and lie where they land. The
 * landing is chance, and the next flower is thrown from it: the drums they lie nearest to are filled, and lean the way they lie
 */
enum { PW = 112, PH = 84, NTORN = 2 };
static struct {
    uint32_t px[PH][PW];
    uint8_t m[PH][PW];
    float x, y, lx, ly, a;
} bit_[NTORN];
static double torn_at = -99.;
static int landed = 1;
static void tear(double now)
{
    uint32_t h = mix32(cast_ + 77u, (uint32_t)(int)(now * 4.));
    torn_at = now, landed = 0;
    for (int i = 0; i < NTORN; i++) {
        int v_ = i ? (lead + 1 + (int)(rnd(&h) * 3.99f)) % NV : lead;
        float x0 = fmaxf(4.f, fminf(SCREEN_W - PW - 4.f, .55f * tip[v_][0] + .45f * CX - PW / 2 + 30.f * (rnd(&h) - .5f))),
              y0 = fmaxf(TOP + 2.f, fminf(LOW - PH - 2.f, (i ? 2.f * CY - tip[v_][1] : tip[v_][1]) * .55f + .45f * CY - PH / 2)),
              rim_[48];
        int X = (int)x0, Y = (int)y0;
        float f1 = 6.f * rnd(&h), f2 = 6.f * rnd(&h);
        for (int q = 0; q < 48; q++)
            rim_[q] = .84f + .10f * sinf(q * .41f + f1) + .05f * sinf(q * 1.13f + f2) + .07f * (rnd(&h) - .5f);
        bit_[i].x = x0 + PW / 2, bit_[i].y = y0 + PH / 2,
        bit_[i].lx = fmaxf(90.f, fminf(550.f, bit_[i].x + 260.f * (rnd(&h) - .5f))), bit_[i].ly = LOW - 58.f - 30.f * rnd(&h),
        bit_[i].a = 2.4f * (rnd(&h) - .5f);
        for (int y = 0; y < PH; y++)
            for (int x = 0; x < PW; x++) {
                float u = (x - PW * .5f) / (PW * .5f), w = (y - PH * .5f) / (PH * .5f), a = (atan2f(w, u) + PI) * 24.f / PI;
                int q = (int)a;
                float k = rim_[q % 48] + (rim_[(q + 1) % 48] - rim_[q % 48]) * (a - q) - hypotf(u, w) + .012f * (rnd(&h) - .5f);
                uint32_t c = FB[(Y + y) * SCREEN_W + X + x];
                int lit_ = 0;
                for (int q2 = -6; q2 <= 6; q2 += 4)
                    for (int q3 = -6; q3 <= 6; q3 += 4) {
                        int yy = Y + y + q2;
                        uint32_t o = FB[(yy < TOP       ? TOP
                                         : yy > LOW - 1 ? LOW - 1
                                                        : yy) *
                                            SCREEN_W +
                                        (X + x + q3 < 0              ? 0
                                         : X + x + q3 > SCREEN_W - 1 ? SCREEN_W - 1
                                                                     : X + x + q3)];
                        lit_ += (o >> 16 & 255) + (o >> 8 & 255) + (o & 255) > 75;
                    }
                int dark = lit_ < 7;
                bit_[i].m[y][x] = dark ? 0 : (uint8_t)(cl(k * 1.2f) * 255.f),
                bit_[i].px[y][x] = k < .03f ? gfx_mix(c, 0xe9dfc9, .6f) : c;
            }
    }
}
static void falling_bits(double now, double inbar)
{
    float g = (float)(now - torn_at);
    if (g < 0.f || g > 17.f)
        return;
    for (int i = 0; i < NTORN; i++) { /* the hole each left, closing */
        int close = (int)(255.f * cl((g - 1.f) / 5.f) * .8f), X = (int)bit_[i].x - PW / 2, Y = (int)bit_[i].y - PH / 2;
        if (close > 200)
            continue;
        for (int y = 0; y < PH; y++)
            for (int x = 0; x < PW; x++) {
                int m = bit_[i].m[y][x];
                if (m > close)
                    FB[(Y + y) * SCREEN_W + X + x] = 0x0d0d14;
            }
    }
    float away = cl((g - 13.f) / 3.f);
    for (int i = 0; i < NTORN; i++) {
        float t = cl((g - .4f * i) / 4.6f), f = t * t, sway = 34.f * sinf(t * 7.f + i * 2.f) * (1.f - t),
              a = bit_[i].a * f + .5f * sinf(t * 6.f + i) * (1.f - t) * t, x0 = bit_[i].x + (bit_[i].lx - bit_[i].x) * t + sway,
              y0 = bit_[i].y + (bit_[i].ly - bit_[i].y) * f, ca = cosf(a), sa = sinf(a), flat = 1.f - .30f * f * t;
        int cut_ = (int)(away * 235.f);
        for (int pass = 0; pass < 2; pass++)
            for (int y = -58; y < 58; y++) {
                int Y = (int)(y0 + y) + (pass ? 0 : 3 + (int)(9.f * (1.f - f)));
                if (Y <= TOP || Y >= LOW)
                    continue;
                float w = y / flat;
                int u = (int)((-62.f * ca + w * sa + PW * .5f) * 1024.f), v = (int)((62.f * sa + w * ca + PH * .5f) * 1024.f),
                    du = (int)(ca * 1024.f), dv = (int)(-sa * 1024.f);
                uint32_t *d = FB + Y * SCREEN_W;
                for (int x = (int)x0 - 62 + (pass ? 0 : 3); x < (int)x0 + 62; x++, u += du, v += dv) {
                    int p = u >> 10, q = v >> 10;
                    if (p < 0 || q < 0 || p >= PW || q >= PH || x < 0 || x >= SCREEN_W || bit_[i].m[q][p] <= cut_)
                        continue;
                    d[x] = pass ? bit_[i].px[q][p] : 0x050408;
                }
            }
    }
    if (!landed && g > 5.6f) {
        landed = 1;
        memset(fell, 0, sizeof fell);
        for (int i = 0; i < NTORN; i++) {
            int v = (int)(bit_[i].lx / SCREEN_W * NV);
            v = v < 0 ? 0 : v > 4 ? 4 : v;
            fell[v] = 2, leans[v] = .30f * bit_[i].a;
            cast_ = mix32(cast_, (uint32_t)(bit_[i].lx * 7.f) + (uint32_t)(bit_[i].a * 99.f + 500.f));
        }
    }
    (void)inbar;
}
static float gone;
static float left_[2 * N];
static void dissolve(const uint32_t *col, const float *flash, int held)
{
    static int was;
    float touch = held ? 1.f : 0.f;
    for (int v = 0; v < NV; v++)
        touch = fmaxf(touch, flash[v]);
    if (live.playing && !was && gone > .6f)
        for (int v = 0; v < NV; v++)
            there[v] = 0.f;
    was = live.playing;
    float to_ = live.playing ? 0.f : touch > .25f ? .35f : 1.f;
    gone += fmaxf(-.03f, fminf(.0072f, to_ - gone)); /* some five seconds away, one back */
    if (gone < .01f)
        return;
    int g = (int)(gone * 330.f);
    for (int y = TOP + 1; y < LOW; y++) {
        uint32_t *d = FB + y * SCREEN_W;
        int b = (y - TOP) * 118 / (LOW - TOP);
        for (int x = 0; x < SCREEN_W; x++) {
            int a = x * 98 / SCREEN_W,
                th = (soak[0][b][a] * 5 + soak[4 % NWASH][119 - b][99 - a] * 3) / 8 * 3 / 4 + (grain[0][y & 127][x & 127] >> 2) +
                     8,
                k = (th + 40 - g) * 7; /* paper drinks some of it sooner */
            if (k < 256)
                d[x] = k <= 0 ? 0x0d0d14 : gfx_mix(0x0d0d14, d[x], k / 256.f);
        }
    }
    float al = up(.55f, 1.f, gone) * .55f;
    if (al > .02f)
        for (int i = 6; i < N / 2 + 3; i++)
            if ((i * 5 + 3) % 17 > 2 && in_(left_[2 * i + 1] - 2.f) && in_(left_[2 * i + 3] - 2.f))
                pen(left_[2 * i], left_[2 * i + 1], left_[2 * i + 2], left_[2 * i + 3], 1.f + .9f * sinf(i * .19f),
                    gfx_mix(0x0d0d14, gfx_mix(col[lead], 0xeae2cc, .5f), al));
}
/* 16 shades, two to a byte */
static int shades(FILE *f, uint8_t *to_, size_t n)
{
    uint8_t b[4096];
    for (size_t at = 0; at < n;) {
        size_t m = (n - at) / 2 < sizeof b ? (n - at) / 2 : sizeof b;
        if (!m || fread(b, 1, m, f) != m)
            return 0;
        for (size_t i = 0; i < m; i++)
            to_[at++] = (uint8_t)((b[i] & 15) * 17), to_[at++] = (uint8_t)((b[i] >> 4) * 17);
    }
    return 1;
}
int sketch_load(const char *path)
{
    char id[8];
    uint8_t c[100];
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
#define GET(a) shades(f, (uint8_t *)(a), sizeof(a))
    int ok = fread(id, 1, 8, f) == 8 && !memcmp(id, "HI5ART3\n", 8) && fread(sh, 1, sizeof sh, f) == sizeof sh &&
             fread(hatch, 1, sizeof hatch, f) == sizeof hatch && GET(cut) && GET(det) && GET(soak) && GET(grain) && GET(mid_) &&
             GET(graf) && GET(hand);
#undef GET
    for (int i = 0; i < NPAINT * 60 && ok; i++) {
        ok = fread(c, 1, sizeof c, f) == sizeof c;
        for (int x = 0; x < 50 && ok; x++) {
            uint32_t q = c[2 * x] | (uint32_t)c[2 * x + 1] << 8;
            paint[i / 60][i % 60][x] = (q >> 11) << 19 | (q >> 5 & 63) << 10 | (q & 31) << 3;
        }
    }
    ok = ok && fgetc(f) == EOF;
    fclose(f);
    return loaded = ok;
}
int sketch_ready(void) { return loaded; }
void sketch_tip(int v, float *x, float *y) { *x = tip[v][0], *y = tip[v][1]; }
void sketch_draw(uint32_t *fb, double now, const float flash[NV], const uint32_t col[NV], int held, int blue)
{
    static int ready;
    FB = fb, blue_line = blue;
    float t = (float)fmod(now * 0.121, 4096.);
    int bar = (int)floor(now / 16.);
    listen(held, !ready);
    if (!ready) {
        ready = 1, clouds();
        for (int v = 0; v < NV; v++)
            at0[v] = -99., grow(&to[v], v, bar, bar), from[v] = to[v];
    }
    double inbar = now - bar * 16.;
    weave_pick(bar);
    for (int v = 0; v < NV; v++) {
        en[v] += (flash[v] - en[v]) * (flash[v] > en[v] ? 0.6f : 0.25f);
        int hold = held >> v & 1, step = (int)floor(now / 4.),
            want = hold         ? (1 << 24) + step
                   : all < .17f ? bar & ~3
                   : woven[v]   ? bar & ~1
                                : bar; /* held: another every beat */
        he[v] += ((float)hold - he[v]) * 0.22f;
        double start = hold ? step * 4. : bar * 16. + abs(v - 2) * 0.8;
        if (to[v].id != want && fell[v])
            fell[v]--;
        if (to[v].id != want && now >= start && now - at0[v] >= (hold ? 3. : 8.))
            from[v] = to[v], grow(&to[v], v, want, bar), at0[v] = now;
    }
    conduct(bar), now_bar = bar;
    {
        uint32_t h = mix32(cast_ + 41u, (uint32_t)bar / 2u);
        int other = (lead + 1 + (int)(rnd(&h) * 3.99f)) % NV, third = (other + 2) % NV;
        for (int v = 0; v < NV; v++)
            drawn[v] += fmaxf(-.03f, fminf(.03f, (v == lead ? 1.f : v == other ? .85f : v == third ? .5f : .12f) - drawn[v]));
    }
    /* earth and pastel colours, one to a drum: oxblood, ochre board, butter, sage, dusty blue; and vivid ones: magenta crayon,
     * orange paint, yellow crayon, leaf green, marker blue. The harder it plays, the louder they get */
    static const uint32_t earth[NV] = {0xa8605a, 0xb67f40, 0xe8dc98, 0x95ae88, 0xafcbd7},
                          loud[NV] = {0xce6db0, 0xf1a718, 0xf7e355, 0x459b53, 0x3979be};
    static float heat;
    static uint32_t mc[NV];
    float most = 0.f;
    for (int v = 0; v < NV; v++)
        most += en[v] / NV;
    {
        float to_ = loud_ ? up(.55f, .80f, all) * up(.10f, .38f, most) : 0.f;
        heat += (to_ - heat) * (to_ > heat ? .30f : .035f);
    } /* (a burst: at once, then slowly back to earth) */
    for (int v = 0; v < NV; v++)
        mc[v] = gfx_mix(earth[v], loud[v], fminf(1.f, heat + .30f * (loud_ ? en[v] * all : 0.f)));
    col = mc;
    float much = up(.16f, .5f, all);
    if (much <
        .9f) { /* a plain beat has no writing round it: one thin blue line, like a gate signal, up at each step that plays */
        uint32_t any = beat[0] | beat[1] | beat[2] | beat[3] | beat[4], c = gfx_mix(0x0d0d14, 0xb9a183, .60f * (1.f - much));
        float px = 0.f, py = 0.f;
        for (int i = 0; i <= 192; i++) {
            int st = i / 12 % 16, on = any >> st & 1 && i % 12 < 7;
            float x, y;
            see(1.03f + .06f * on, i * 2.f * PI / 192.f, 0.f, &x, &y);
            float sw = fmaxf(0.f, sinf(i * 2.f * PI / 192.f - 1.9f)), wd = 1.2f + 6.f * sw * sw * sw * sw;
            if (i && in_(y - wd) && in_(py - wd) && in_(y + wd) && in_(py + wd))
                pen(px, py, x, y, wd, st == ((int)inbar & 15) && on ? gfx_mix(c, 0xffffff, .6f * (1.f - much)) : c);
            px = x, py = y;
        }
    }
    rock = .05f * sinf(t * .8f), tilt = 1.f + .07f * sinf(t * .53f);
    /* each hit leaves a stained ring on the water, broken, thicker on one side, spreading and drying; ECHO sets off more */
    for (int v = 0; v < NV; v++) {
        static float was[NV];
        static double hit[NV][3];
        static int nh[NV];
        if (flash[v] > was[v] + .25f)
            hit[v][nh[v]++ % 3] = now;
        was[v] = flash[v];
        for (int q = 0; q < 3; q++)
            for (int e = 0; e < (tl_[v][TAIL_ECHO] > .3f ? 3 : 1); e++) {
                float g = (float)(now - hit[v][q]) - e * 1.5f,
                      al = g > 0.f && g < 6.f && now > 6. ? (1.f - g / 6.f) * (.30f + .35f * there[v]) : 0.f,
                      rr = 14.f + 13.f * g;
                if (al < .03f || tl_[v][TAIL_ECHO] <= .3f)
                    continue; /* (ECHO only) */
                uint32_t c = gfx_mix(0x0d0d14, gfx_mix(0xc98f7c, col[v], .45f), al);
                for (int above = 0; above < 2; above++) {
                    float cx, cy, px = 0.f, py = 0.f;
                    see(.80f, above ? (v - 2) * EACH : PI - (v - 2) * EACH, 0.f, &cx, &cy);
                    for (int i = 0; i <= 28; i++) {
                        float a = i * PI / 14.f, r2 = rr * (1.f + .11f * sinf(3.f * a + v * 1.7f) + .07f * sinf(5.f * a + v)),
                              x = cx + r2 * cosf(a), y = cy + r2 * .42f * sinf(a),
                              th = 1.f + 2.4f * fmaxf(0.f, sinf(a + q * 2.f + v));
                        if (i && (i * 7 + q * 3 + v) % 9 > 1 && in_(y - 2.f) && in_(py - 2.f) && in_(y + 2.f) && in_(py + 2.f))
                            pen(px, py, x, y, th, c);
                        px = x, py = y;
                    }
                }
            }
    }
    /* large loose loops, one for each drum that plays, and only where two of them cross is it filled, with marker: lit by the
     * hits of either */
    float loose = up(.10f, .22f, all) * act[A_LOOPS];
    if (loose > .04f)
        for (int above = 0; above < 2; above++) {
            enum { L = 40 };
            static float q[NV][L][2];
            float am[NV];
            for (int v = 0; v < NV; v++) {
                am[v] = loose * there[v];
                float a0 = above ? (v - 2) * EACH : PI - (v - 2) * EACH;
                for (int i = 0; i < L; i++) {
                    float a = i * 2.f * PI / L, w = 1.f + .10f * sinf(2.f * a + v * 2.f + t * 1.3f);
                    see(.68f + (.40f + .03f * en[v]) * cosf(a) * w, a0 + EACH * .86f * sinf(a) * w, 0.f, &q[v][i][0],
                        &q[v][i][1]);
                }
            }
            for (int v = 0; v < NV - 1; v++) {
                float al = fminf(am[v], am[v + 1]), e = fmaxf(en[v], en[v + 1]);
                if (al < .05f)
                    continue;
                static const uint32_t marker[4] = {0x965a40, 0x8c8941, 0x6b6188, 0x3d578a};
                if (v != lead && v + 1 != lead)
                    continue;
                uint32_t c = gfx_mix(0x0d0d14, marker[((bar + 1) / 4 * 5 + (int)(beat[lead] & 7)) & 3], al * (.45f + .55f * e));
                for (int y = TOP + 1; y < LOW; y++) { /* both are nearly round, so each line crosses each of them once */
                    float lo[2] = {9999.f, 9999.f}, hi[2] = {-9999.f, -9999.f};
                    for (int z = 0; z < 2; z++)
                        for (int i = 0; i < L; i++) {
                            const float *a = q[v + z][i], *b = q[v + z][(i + 1) % L];
                            if ((a[1] <= y) == (b[1] <= y))
                                continue;
                            float x = a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]);
                            lo[z] = fminf(lo[z], x), hi[z] = fmaxf(hi[z], x);
                        }
                    int x0 = (int)fmaxf(0.f, fmaxf(lo[0], lo[1])), x1 = (int)fminf(SCREEN_W - 1.f, fminf(hi[0], hi[1]));
                    for (int x = x0; x <= x1; x++) {
                        int st = (cloud[(y * 4 + (x * 5 ^ y * 3) % 6) / 6 % 120][(x * 2 + (x * 3 ^ y * 5) % 5) / 5 % 100] - 70) *
                                 2,
                            rim_ = 26 - 4 * (x - x0 < x1 - x ? x - x0 : x1 - x);
                        st = (st < 0 ? 0 : st > 150 ? 150 : st) + (rim_ > 0 ? rim_ * 4 : 0);
                        if (st)
                            ink_(&FB[y * SCREEN_W + x], c, st);
                    }
                }
            }
            for (int v = 0; v < NV; v++)
                for (int i = 0; i < L && am[v] > .05f; i++) {
                    const float *a = q[v][i], *b = q[v][(i + 1) % L];
                    if (in_(a[1]) && in_(b[1]))
                        pen(a[0], a[1], b[0], b[1], 1.f + .8f * fabsf(sinf(i * PI / L)),
                            gfx_mix(0x0d0d14, gfx_mix(col[v], 0xffffff, .3f), am[v] * (.45f + .4f * en[v])));
                }
        }
    /* repetition: each time round, the same beat adds two ovals, as many as the beat is busy; another beat lets them go */
    static float nest;
    static uint32_t was_b;
    static int was_n, was_since;
    static float want_;
    uint32_t hb_ = 1u, hn = 77u;
    for (int v = 0; v < NV; v++)
        hb_ = mix32(hb_, beat[v]);
    if (hb_ != was_b)
        was_b = hb_, want_ = 0.f, was_n = was_since = bar;
    else if (bar != was_n)
        was_n = bar, want_ = fminf(want_ + 2.f, 1.f + 9.f * up(.12f, .7f, all));
    nest += fmaxf(-.12f, fminf(.05f, want_ - nest));
    for (int o = 0; o < 10; o++) {
        float al = cl(nest - o);
        if (al < .04f) {
            rnd(&hn), rnd(&hn), rnd(&hn), rnd(&hn), rnd(&hn);
            continue;
        }
        float r0 = .92f + .14f * rnd(&hn), a0 = rnd(&hn) * 6.28f + t * (o & 1 ? .5f : -.4f), sk = .05f * (rnd(&hn) - .5f),
              ph = rnd(&hn) * 6.28f, px = 0.f, py = 0.f, len = 3.4f + 2.6f * rnd(&hn);
        uint32_t c = gfx_mix(0x0d0d14, gfx_mix(col[o % NV], 0xffffff, .25f), .10f + al * (.22f + .4f * en[o % NV]));
        for (int i = 0; i <= 36 * al; i++) { /* (drawn on, like a pen going round) */
            float z = i / 36.f, a = a0 + len * z, x, y;
            see(r0 + sk * 2.f * cosf(2.f * a + ph) + .03f * z, a, .10f * sinf(a + ph), &x, &y);
            if (i && in_(y - 1.f) && in_(py - 1.f) && in_(y + 1.f) && in_(py + 1.f))
                pen(px, py, x, y, .5f + 1.6f * sinf(PI * z), c);
            px = x, py = y;
        }
    }
    if (all > .06f)
        for (int q = 0; q < 1 + (all > .17f); q++) {
            uint32_t h = mix32((uint32_t)(bar / 2 * 7 + q), beat[lead]);
            float gr = cl((float)((bar & 1) * 16 + inbar - 1. - q * 2.) / 7.f) * cl((float)(31.5 - (bar & 1) * 16 - inbar) / 3.f),
                  x0, y0, px = 0.f, py = 0.f;
            float a0 = q & 1 ? PI - (lead - 2) * EACH : (lead - 2) * EACH, bx = (rnd(&h) - .5f) * 260.f,
                  by = 60.f + 120.f * rnd(&h),
                  sd = lead == 2  ? (q & 1 ? 1.f : -1.f)
                       : lead < 2 ? -1.f
                                  : 1.f,
                  x1 = sd * (q == 2 ? -1.f : 1.f) > 0.f ? 650.f : -10.f, y1 = TOP + 20.f + (LOW - TOP - 40.f) * rnd(&h);
            see(.55f, a0, .05f, &x0, &y0);
            for (int i = 0; i <= 30 * gr; i++) {
                float z = i / 30.f, x = x0 + (x1 - x0) * z + bx * sinf(PI * z),
                      y = y0 + (y1 - y0) * z + (q & 1 ? by : -by) * sinf(PI * z) * .7f,
                      w = 1.1f + 3.6f * fmaxf(0.f, 1.f - fabsf(z - .30f) * 6.f);
                if (i && !(y < 98.f && (x < 112.f || x > 424.f)) && in_(y - 4.f) && in_(py - 4.f) && in_(y + 4.f) &&
                    in_(py + 4.f))
                    pen(px, py, x, y, w, gfx_mix(0x0d0d14, gfx_mix(0xe9e2d0, col[lead], .35f), .55f + .3f * en[lead]));
                px = x, py = y;
            }
        }
    /* a quiet beat: one of four plain drawings, each for two bars */
    float quiet = (1.f - up(.10f, .34f, all)) * cl((float)(now - 1.) * .4f), turn_ = (float)((bar & 1) * 16 + inbar);
    int kind = (bar >> 1 & 3);
    float quiet_ = quiet * cl(turn_ / 1.5f) * cl((31.8f - turn_) / 1.5f);
    if (quiet_ > .04f && kind == 1)
        straight(inbar, quiet_, col);
    if (quiet_ > .04f && kind == 2)
        falling(inbar, quiet_);
    float R[N], G[N], HH[N], xy[2 * N];
    for (int kk = 0; kk < 4; kk++)
        for (int pass = 0, ro_ = 1; pass < 2; pass++)
            for (int o = 0; o < NV; o++) { /* from the sides in, so that left and right overlap alike */
                static const int side_in[NV] = {0, 4, 1, 3, 2};
                int v = side_in[o], k = kk ? kk - 1 : 3;
                if ((held >> v & 1) != pass)
                    continue;
                float hold = held >> v & 1, age = (float)(now - at0[v]), m = cl(age / (hold ? 3.f : 8.f) * 1.4f - kk * 0.15f),
                      wid, len, e = en[v], h = he[v], cx = k == 0 || k == 3 ? busy[v] : all;
                /* how much of this ring there is: a plain drum has its own petal and no more */
                float part = k == 0   ? 1.f
                             : k == 3 ? up(.74f, .92f, foc[v]) * (1.f - up(.40f, .55f, all))
                             : k == 1 ? up(.04f, .12f, all) * there[v] * (1.f - up(.42f, .62f, all))
                                      : 0.f; /* (the inner ring goes as the beat fills) */
                if (part < (k == 1 ? .25f : .04f))
                    continue;
                const Plant *a = &from[v], *b = &to[v];
                int mid = m > 0.f && m < 1.f;
                float tr = drawn[v];
                if (!mid)
                    a = b = m <= 0.f ? a : b;
                /* behind: one, two or three of them, by how many hits there are in the bar */
                int hits = __builtin_popcount(beat[v]), nf = k == 3 ? (hits > 7 ? 2 : 1) : 1;
                outline(a, b, v, k, m, e, h, t, part / (nf > 1 ? nf * .62f : 1.f), R, G, HH, &wid, &len);
                shade(v, k, .35f + .65f * there[v]);
                float solid = fmaxf(fmaxf(h, fell[v] && landed ? 1.f : 0.f),
                                    up(.36f, .52f, foc[v] + (b->fold / 15.f - .5f) * .34f - (k == 3 ? .1f : 0.f)));
                line_ = solid < .5f, reach_ = (int)(96.f * worn[v]);
                float hol = tx_[v][TX_HOLLOW], dst = tx_[v][TX_DUST], ech = tl_[v][TAIL_ECHO];
                float lit = fminf(1.f, 0.74f + 0.36f * e + 0.30f * h) * (.4f + .6f * there[v]),
                      ink = fmaxf(.75f * tr, up(.10f, .40f, cx) * (.25f + .75f * foc[v])),
                      rough = up(.24f, .55f, cx) * up(.55f, .95f, foc[v]) *
                              (line_     ? 0.f
                               : b->bold ? .45f
                                         : 1.f);
                uint32_t pal[8][32], bg = 0x0d0d14, wire = gfx_mix(col[v], 0xffffff, k == 1 ? 0.55f : 0.35f);
                for (int l = 0; l < 8; l++) {
                    float li = l / 7.f, hi = l > 5 ? (l - 5) * .13f : 0.f;
                    uint32_t body =
                        k == 1 ? gfx_mix(gfx_mix(bg, col[v], fminf(1.f, lit * (.16f + (.52f + .42f * ink) * li))), 0xffffff, hi)
                               : gfx_mix(bg, col[v], (0.05f + 0.05f * e) + (.30f - .06f * ink) * li);
                    uint32_t mark = k == 1 ? 0x120a22
                                           : gfx_mix(bg, gfx_mix(col[v], 0xffffff, k ? .3f : .1f),
                                                     fminf(1.f, lit * (.30f + .75f * li) + .30f * tr));
                    for (int i = 0; i < 32; i++)
                        pal[l][i] = gfx_mix(body, mark, i / 31.f * fminf(1.f, ink * (1.f + .6f * tr)));
                }
                if (line_)
                    pal[1][0] = gfx_mix(bg, col[v], .20f + .14f * e), pal[6][0] = gfx_mix(bg, col[v], .46f + .3f * e);
                wire = gfx_mix(bg, wire, fminf(1.f, lit + 0.12f) * (k ? part : 1.f));
                /* paper: kraft, cream, grey, newsprint or a page of the drum's own colour, the wash in its colour gone dark, ink
                 * over it */
                static const uint32_t stocks[6] = {0xc9a391, 0x8a7638, 0xc08d55, 0xf0e8d4, 0xe2d6bc, 0xdcc9a0};
                float *pq = &pw[v][k];
                if (ro_)
                    *pq += fmaxf(-.022f, fminf(.022f, (float)((to[v].paper >> k) & 1) - *pq));
                Sheet sh_, *sheet = NULL;
                float pa = line_ ? 0.f : *pq;
                if (pa > .01f && ink > .02f) {
                    uint32_t st = b->stock[k] < 6 ? stocks[b->stock[k]] : gfx_mix(0xece4cf, col[v], .55f);
                    uint32_t dye = b->ws[k] % 4 == 3
                                       ? 0x5d7886
                                       : gfx_mix(col[v], 0x15101c, .30f); /* (some of them the grey-blue of the framed drawing) */
                    sheet = &sh_, sh_.wash = soak[b->ws[k]], sh_.gr = grain[k & 1], sh_.to = (int)(pa * 130.f),
                    sh_.wet = (int)(70.f * e + 90.f * h) - 40, sh_.paint = (b->pt[k] * 7 + k) % 5 < 2 ? paint[b->pt[k]] : NULL,
                    sh_.tint = col[v] >> 3 & 0x1f1f1f;
                    for (int l = 0; l < 8; l++)
                        for (int w = 0; w < 4; w++) {
                            uint32_t c = gfx_mix(gfx_mix(0x17131c, st, .30f + .70f * powf(l / 7.f, .8f) * (.75f + .25f * lit)),
                                                 gfx_mix(0x100c16, dye, .35f + .65f * l / 7.f), w * .29f);
                            for (int i = 0; i < 16; i++)
                                sh_.c[l][w][i] = gfx_mix(c, 0x120d18, i / 15.f * fminf(1.f, ink * (1.1f + .8f * tr)));
                        }
                    wire = gfx_mix(wire, gfx_mix(st, 0xffffff, .3f), .50f * cl(pa * 2.f - 1.f)); /* the cut edge of the sheet */
                }
                /* the seam between its two papers: shut while it changes, and by the end of the bar */
                float open = hold > 0.f ? 0.f : cl((age - 9.f) / 3.f) * cl((15.8f - (float)inbar) / 2.f),
                      seam = 1.3f + (b->seam[k] - 1.3f) * open;
                for (int above = 1; above >= 0; above--)
                    for (int side = 1; side >= -1; side -= 2)
                        for (int f = nf - 1; f >= 0; f--) {
                            if (b->bold && k == 0 && (side < 0) == (above != (v & 1)))
                                continue; /* one of the pair, turn about */
                            float ang = above ? (v - 2) * EACH : PI - (v - 2) * EACH, sg = (above ? side : -side);
                            if (nf > 1)
                                ang += sg * (f - (nf - 1) * .5f) * .24f;
                            if (fell[v] && landed)
                                ang += leans[v];
                            if (h > 0.1f && k == 0) /* held: its edge again, further and further out */
                                for (int q = 2; q; q--)
                                    place(R, G, HH, ang, sg, 1.f + 0.13f * q * h, xy),
                                        loop(xy, 1.f, gfx_mix(bg, col[v], (q == 2 ? .25f : .45f) * h), 2);
                            if (ech > .05f && k == 0) /* ECHO: its last places, further and further off */
                                for (int q = 4; q; q--)
                                    place(R, G, HH, ang + sg * .055f * q, sg, 1.f + (.075f + .02f * sinf(t * 6.f)) * q * ech, xy),
                                        loop(xy, 1.6f, gfx_mix(bg, col[v], (.70f - .14f * q) * ech), 2);
                            place(R, G, HH, ang, sg, k == 1 && part < .75f ? .25f + part : 1.f, xy);
                            if (v == lead && k == 0 && above && gone < .5f)
                                memcpy(left_, xy, sizeof left_);
                            if (k && k < 3 && part > .4f && !line_ && hol < .5f && dst < .3f) {
                                float sd[2 * N];
                                for (int i = 0; i < N; i++)
                                    sd[2 * i] = xy[2 * i] + 2.f, sd[2 * i + 1] = xy[2 * i + 1] + 5.f;
                                loop(sd, 1.f + 5.f * part * part, 0x07060b, 2);
                            } /* its shadow on the ones under it */
                            if (k == 0 && !line_)
                                loop(xy, 5.f, gfx_mix(bg, col[v], (0.22f + 0.16f * e) * there[v] * (1.f - .8f * pa)),
                                     2); /* the glow */
                            if (wid > 0.12f) {
                                /* screen to cut-out: turned back by the petal's own angle */
                                float al = ang + sg * rg[k].lean, p0[2], p1[2], p2[2], p3[2], r1 = rg[k].root + len,
                                      ro = rg[k].root, rm = ro + .55f * len, dw = .3f * wid * len;
                                see(ro, al, 0.f, &p0[0], &p0[1]), see(r1, al, height(k, 1.f, e, h, (float)v, t), &p1[0], &p1[1]);
                                see(rm, al - sg * dw / rm, height(k, .55f, e, h, (float)v, t), &p2[0], &p2[1]),
                                    see(rm, al + sg * dw / rm, height(k, .55f, e, h, (float)v, t), &p3[0], &p3[1]);
                                float ax = (p1[0] - p0[0]) / 100.f, ay = (p1[1] - p0[1]) / 100.f, bx = (p3[0] - p2[0]) / 60.f,
                                      by = (p3[1] - p2[1]) / 60.f, D = ax * by - ay * bx;
                                if (fabsf(D) < .02f)
                                    D = D < 0.f ? -.02f : .02f;
                                float mt[6] = {by / D, -bx / D, 0, -ay / D, ax / D, 0};
                                mt[2] = -(mt[0] * p0[0] + mt[1] * p0[1]), mt[5] = -(mt[3] * p0[0] + mt[4] * p0[1]) + 60.f;
                                float broad = 0.f;
                                for (int i = 0, q = N - 1; i < N; q = i++)
                                    broad += xy[2 * q] * xy[2 * i + 1] - xy[2 * i] * xy[2 * q + 1];
                                broad = fabsf(broad) * .5f /
                                        (hypotf(p1[0] - p0[0], p1[1] - p0[1]) + 1.f); /* how wide it is on the screen */
                                int dg = (int)(dst * 150.f);
                                float ga = 0.f;
                                g_to = 0;
                                if (b->graf >> k & 1 && m > 0.f) {
                                    int stay = b->graf >> (k + 4) & 1;
                                    ga = tr < .5f || broad < 24.f ? 0.f
                                         : mid                    ? up(0.f, .42f, m) * (stay ? 1.f : 1.f - up(.62f, 1.f, m))
                                         : stay && !hold          ? 1.f - up(11.f, 14.f, (float)inbar)
                                                                  : 0.f;
                                }
                                if (ga > .02f) {
                                    gt_ = graf[b->gt[k]], g_to = (int)(ga * 108.f);
                                    uint32_t other = col[(v + 1 + b->fold % 3) % NV];
                                    for (int q = 0; q < 8; q++)
                                        g_c[0][q] = gfx_mix(bg, col[v], .10f + .045f * q),
                                        g_c[1][q] = gfx_mix(gfx_mix(col[v], b->fold & 1 ? other : 0xf4eedd, q / 7.f), 0xffffff,
                                                            .15f + .35f * e);
                                }
                                from_b = 34 + (int)((uint32_t)(b->fold * 37 + b->c1[k] * 13) % 52u);
                                veils(b->veil[k], (.52f + .55f * foc[v]) * tr * (hold > 0.f ? 1.2f : 1.f));
                                if (hol > .6f)
                                    ;
                                else if (mid)
                                    filled(xy, cut[a->c1[k]], cut[b->c1[k]], m * 1.3f, (const uint32_t (*)[32])pal, mt, dg,
                                           sheet);
                                else {
                                    wv_on = k == 0 && !line_ && woven[v] == 2 - above && broad > 20.f && h < .05f &&
                                            !(b->id & 1 << 24) && age > 8.f;
                                    if (wv_on)
                                        weave_set(v, (float)((bar & 1) * 16 + inbar));
                                    filled(xy, cut[b->c2[k]], cut[b->c1[k]], a == &from[v] || wv_on ? 1.3f : seam,
                                           (const uint32_t (*)[32])pal, mt, dg, sheet),
                                        wv_on = 0;
                                }
                                if (hol < .3f && dst < .3f && ga < .1f && k != 1 && (line_ || tr < .45f))
                                    strokes(xy, a->ha[k], b->ha[k], mid ? m : 1.f, b->way[k],
                                            (line_ ? 3.f + 9.f * foc[v] : 3.f + 5.f * foc[v]) * (k ? .7f : 1.f),
                                            pa > .5f ? gfx_mix(0x120d18, col[v], .25f)
                                                     : gfx_mix(bg, gfx_mix(col[v], 0xffffff, .12f), .50f + .40f * e),
                                            line_ ? 1.2f : 1.7f, b->fold * 3 + k);
                            }
                            if (k == 1 && ink > .3f && !line_)
                                loop(xy, 1.f + 3.5f * part * part, 0x08070d,
                                     2);    /* (cut out and stuck on: a dark edge round the bright one) */
                            if (hol > .05f) /* HOLLOW: nothing in it but its own outline, again and again inwards */
                                for (int q = 1; q < 4; q++) {
                                    float in[2 * N], mx = 0.f, my = 0.f, z = 1.f - .22f * q * hol;
                                    for (int i = 0; i < N; i++)
                                        mx += xy[2 * i] / N, my += xy[2 * i + 1] / N;
                                    for (int i = 0; i < N; i++)
                                        in[2 * i] = mx + (xy[2 * i] - mx) * z, in[2 * i + 1] = my + (xy[2 * i + 1] - my) * z;
                                    loop(in, 1.2f, gfx_mix(bg, wire, hol * (.8f - .18f * q)), 2);
                                }
                            if (dst > .3f && k == 0) /* DUST: grains blowing off its edge */
                                for (int i = 0; i < N; i++) {
                                    float go = (float)fmod(t * 1.3f + i * .371f, 1.),
                                          x = xy[2 * i] + (xy[2 * i] - CX) * .20f * go + 5.f * sinf(i * 9.f),
                                          y = xy[2 * i + 1] + (xy[2 * i + 1] - CY) * .20f * go + 5.f * cosf(i * 7.f);
                                    if (in_(y))
                                        gfx_disc(x, y, 1.6f * (1.f - go) + .4f, gfx_mix(bg, wire, dst * (1.f - .7f * go)));
                                }
                            if (dst < .5f)
                                loop(xy, line_ ? 1.9f : 1.5f, wire, 1);
                            if (k < 2 && f == 0 && dst < .5f && cx > .08f) {
                                int s0 = (b->id * 13 + b->fold * 5 + v * 11 + k * 23) % N, n = 9 + b->fold % 5;
                                if (s0 < 0)
                                    s0 += N;
                                uint32_t c = k ? gfx_mix(wire, 0x0d0a12, pa * .9f) : wire;
                                for (int q = 0; q < n; q++) {
                                    int i = (s0 + q) % N, j = (i + 1) % N;
                                    float w = fminf(6.5f, (4.4f + 3.6f * e) *
                                                                  (k         ? .75f
                                                                   : b->bold ? 1.3f
                                                                             : 1.f) *
                                                                  (1.f - q / (float)n) +
                                                              1.f);
                                    if (in_(xy[2 * i + 1] - w) && in_(xy[2 * j + 1] - w) && in_(xy[2 * i + 1] + w) &&
                                        in_(xy[2 * j + 1] + w))
                                        pen(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], w, c),
                                            w > 2.6f ? gfx_disc(xy[2 * j], xy[2 * j + 1], w * .5f, c) : (void)0;
                                }
                            }
                            if (blue_line && k == 0 && f == 0 && there[v] > .3f && dst < .5f) {
                                float at = (float)(inbar / 16.) * N;
                                int i0 = (int)at;
                                float fall = .25f + .75f * e;
                                for (int q = 0; q < 9; q++) {
                                    int i = (i0 - q + N) % N, m2 = (i + N - 1) % N;
                                    float zz = 1.f - q / 9.f;
                                    if (in_(xy[2 * i + 1] - 3.f) && in_(xy[2 * m2 + 1] - 3.f) && in_(xy[2 * i + 1] + 3.f) &&
                                        in_(xy[2 * m2 + 1] + 3.f))
                                        pen(xy[2 * i], xy[2 * i + 1], xy[2 * m2], xy[2 * m2 + 1], 1.2f + 3.4f * zz * fall,
                                            gfx_mix(bg, 0x2f9df2, fall * (.35f + .65f * zz)));
                                }
                            }
                            if (k < 2 && rough > .05f)
                                edge(xy, (m < .5f ? a : b)->edge,
                                     rough * (k ? .7f : .8f + .5f * grit[v]) * (1.f - 0.9f * sinf(PI * m)) *
                                         (1.f + .35f * e + .5f * h),
                                     t,
                                     gfx_mix(k ? gfx_mix(bg, wire, .75f) : wire, gfx_mix(col[v], 0x15101c, .25f),
                                             .8f * cl(pa * 1.5f - .5f)),
                                     i0_(v, k));
                            if (k == 0 && side == 1 && !above)
                                see(.90f, ang, height(0, .9f, e, h, (float)v, t), &tip[v][0], &tip[v][1]);
                        }
            }
    uint32_t hm = mix32(cast_ + 5u, (uint32_t)bar);
    for (int v = 0; v < NV; v++)
        hm = mix32(hm, beat[v]);
    float open_ = rnd(&hm);
    int kind_ = (int)(rnd(&hm) * (NCTR + .99f)), folds = (int[]){1, 1, 2, 3, 5}[(int)(rnd(&hm) * 4.99f)], on_paper = 0;
    int opens = all > .16f && (act_on[A_WOOD] || open_ < .45f);
    static float wood, core;
    wood += fmaxf(-.06f, fminf(.04f, (opens && kind_ == NCTR ? 1.f : 0.f) * (inbar > 1.5 && inbar < 14.5) - wood));
    core += fmaxf(-.07f, fminf(.05f, (opens && kind_ < NCTR ? 1.f : 0.f) * (inbar > 1. && inbar < 14.5) - core));
    if (core > .02f) {
        enum { BX = 270, BY = 124 };
        static uint8_t rr_[BY][BX];
        static uint16_t aa_[BY][BX];
        static float cs[1024];
        int y0 = (int)CY - 58;
        if (cs[0] < .5f) {
            for (int i = 0; i < 1024; i++)
                cs[i] = cosf(i * PI / 512.f);
            for (int y = 0; y < BY; y++)
                for (int x = 0; x < BX; x++) {
                    float w = (CY - (y + y0)) / RY, Y = w / (1.f - .13f * w), X = (x - BX / 2) / RX * (1.f + .13f * Y),
                          q = sqrtf(X * X + Y * Y) * 520.f;
                    rr_[y][x] = (uint8_t)(q > 255.f ? 255.f : q), aa_[y][x] = (uint16_t)((int)(atan2f(X, Y) / PI * 512.f) & 1023);
                }
        }
        float big = (.30f + .05f * all) * ease(core), sum = 0.f;
        for (int v = 0; v < NV; v++)
            sum += en[v] / NV;
        static float spin;
        spin += 1.2f + 14.f * sum * sum;
        int sp = (int)spin;
        static int shown;
        shown = kind_ < NCTR ? kind_ : shown;
        const uint8_t (*im)[160] = mid_[shown]; /* (one still going as the next kind comes) */
        int lim[128], sect[1024 / 8];
        float wob = kind_ * 1.7f;
        for (int i = 0; i < 128; i++) {
            float a = i * PI / 64.f;
            lim[i] = (int)(520.f * big * (1.f + .05f * sinf(5.f * a + wob) + .035f * sinf(9.f * a + 2.f * wob)));
            int v = (int)roundf(asinf(sinf(a)) / EACH) + 2;
            sect[i] = v < 0 ? 0 : v > 4 ? 4 : v;
        }
        uint32_t pc[NV][16];
        for (int v = 0; v < NV; v++)
            for (int i = 0; i < 16; i++)
                pc[v][i] = on_paper ? gfx_mix(gfx_mix(0xe2d6bc, col[v], .10f + .25f * en[v]), 0x120d18, i / 15.f)
                                    : gfx_mix(0x0b0a12, gfx_mix(col[v], 0xffffff, .30f + .5f * en[v]), i / 15.f);
        int seg = 1024 / folds, half = seg / 2;
        float zoom = 79.f / (520.f * fmaxf(big, .02f)) * (1.f - .10f * sum);
        for (int y = 0; y < BY; y++)
            for (int x = 0; x < BX; x++) {
                int q = rr_[y][x], a = aa_[y][x], l = lim[a >> 3], X = (int)CX - BX / 2 + x;
                int al = (l - q) * (on_paper ? 40 : 9);
                uint32_t *p = &FB[(y + y0) * SCREEN_W + X];
                if (al <= 0)
                    continue;
                al = al > 256 ? 256 : al;
                int b = (a + (folds > 1 ? sp >> 1 : sp)) & 1023;
                if (folds > 1) {
                    b %= seg;
                    if (b > half)
                        b = seg - b;
                    b = (b + sp) & 1023;
                }
                int u = 80 + (int)(q * zoom * cs[(b + 768) & 1023]), w = 80 - (int)(q * zoom * cs[b]);
                int k = im[w < 0 ? 0 : w > 159 ? 159 : w][u < 0 ? 0 : u > 159 ? 159 : u] >> 4;
                if (on_paper)
                    ink_(p, pc[sect[a >> 3]][k], al);
                else
                    ink_(p, 0x0b0a12, al * 7 >> 3), ink_(p, pc[sect[a >> 3]][15], al * k / 18);
            }
    }
    if (wood > .02f) {
        float ro = .235f, X[41], Y[41];
        uint32_t bark = 0x2a2620;
        for (int i = 0; i <= 40; i++)
            see(ro, i * PI / 20.f, 0.f, &X[i], &Y[i]);
        for (int y = (int)CY - 40; y < (int)CY + 60; y++) { /* the open middle */
            float lo = 9999.f, hi = -9999.f;
            for (int i = 0; i < 40; i++)
                if ((Y[i] <= y) != (Y[i + 1] <= y)) {
                    float x = X[i] + (X[i + 1] - X[i]) * (y - Y[i]) / (Y[i + 1] - Y[i]);
                    lo = fminf(lo, x), hi = fmaxf(hi, x);
                }
            for (int x = (int)lo; x <= hi && in_(y); x++)
                FB[y * SCREEN_W + x] = gfx_mix(FB[y * SCREEN_W + x], 0x0d0d14, cl(wood * 2.f));
        }
        for (int v = 0; v < NV; v++)
            for (int above = 0; above < 2; above++)
                for (int q = 0, n = 1 + (int)(3.6f * fminf(.8f, busy[v]) * foc[v]); q < n && there[v] > .3f; q++) {
                    float a0 = (above ? (v - 2) * EACH : PI - (v - 2) * EACH) + ((q + .5f) / n - .5f) * EACH * .95f;
                    uint32_t h = mix32(beat[v] + q, (uint32_t)(v * 2 + above)),
                             c = gfx_mix(gfx_mix(0x0d0d14, gfx_mix(col[v], 0xd8c79c, .45f), .95f), 0xffffff, .55f * en[v]);
                    twig(a0, ro, 0.f, .3f * (rnd(&h) - .5f), .20f + .06f * en[v],
                         (foc[v] > .5f) + (busy[v] > .30f && foc[v] > .8f), wood * 3.6f, t, &h, c);
                }
        for (int i = 0; i < 40; i++)
            pen(X[i], Y[i], X[i + 1], Y[i + 1], 6.f * wood, bark),
                pen(X[i], Y[i], X[i + 1], Y[i + 1], 1.4f, gfx_mix(bark, 0xd8c79c, .8f * wood));
    }
    /* the ringed dots: a quiet beat as a map. Every hit is a dot of ink at its step round the clock; each time the beat comes
     * round it gets another ring, up to three, not quite closed; hairlines join them in the order they play, faint in their
     * middle */
    if (quiet_ > .04f && kind == 3)
        plain(inbar, quiet_, col);
    float map = kind ? 0.f : quiet_;
    if (map > .04f) {
        float px = 0.f, py = 0.f, fx = 0.f, fy = 0.f;
        int n = 0, last = 0;
        for (int i = 0; i <= 16; i++)
            for (int v = 0; v < NV; v++) {
                if (i == 16 && (v || n < 2))
                    continue;
                if (i < 16 && !(beat[v] >> i & 1))
                    continue;
                float x, y, on = 0.f;
                uint32_t h = mix32((uint32_t)(i * 5 + v), 3u);
                if (i == 16)
                    x = fx, y = fy;
                else {
                    float a = i * PI / 8.f - PI * .5f + .25f * (rnd(&h) - .5f), d = (float)inbar - i;
                    see(.46f + .10f * v + .12f * rnd(&h), a, 0.f, &x, &y), on = d >= 0.f && d < 4.f ? 1.f - d / 4.f : 0.f;
                    y = fmaxf(TOP + 12.f, fminf(LOW - 12.f, y));
                }
                if (n)
                    for (int q = 0; q < 10; q++) { /* the line to it from the last, there as soon as this one has played */
                        float z = q / 10.f, w = z + .1f, k = .20f + .50f * fabsf(z + .05f - .5f) * 2.f,
                              lit = i < 16 && inbar > last && inbar < i
                                        ? cl(1.f - fabsf(z - ((float)inbar - last) / (i - last + .01f)) * 5.f)
                                        : 0.f;
                        float L2 = hypotf(x - px, y - py) + 1.f, nx = -(y - py) / L2, ny = (x - px) / L2,
                              j0 = 9.f * on * sinf(z * 22.f) * z * z * (1.f - z) * 4.f,
                              j1 = 9.f * on * sinf(w * 22.f) * w * w * (1.f - w) * 4.f;
                        if (in_(py + (y - py) * z + ny * j0) && in_(py + (y - py) * w + ny * j1))
                            pen(px + (x - px) * z + nx * j0, py + (y - py) * z + ny * j0, px + (x - px) * w + nx * j1,
                                py + (y - py) * w + ny * j1, 1.f + lit,
                                gfx_mix(0x0d0d14, 0xd9d2c0, map * fminf(1.f, k * .8f + lit)));
                    }
                px = x, py = y, last = i;
                if (!n++)
                    fx = x, fy = y;
                if (i == 16)
                    continue;
                uint32_t c = gfx_mix(0x0d0d14, gfx_mix(col[v], 0xffffff, .35f + .5f * on), map);
                gfx_disc(x, y, 2.6f + 2.2f * on, c);
                int rings = bar - was_since > 2 ? 3 : bar - was_since + 1;
                for (int q = 0; q < rings; q++) {
                    float rr = 6.f + 3.4f * q + 2.f * on, lx = 0.f, ly = 0.f, a0 = rnd(&h) * 6.28f;
                    for (int k = 0; k <= 13; k++) {
                        float a = a0 + k * .44f, rq = rr * (1.f + .07f * sinf(a * 2.f + q)), X = x + rq * cosf(a),
                              Y = y + rq * .8f * sinf(a);
                        if (k && in_(Y) && in_(ly))
                            pen(lx, ly, X, Y, 1.f, gfx_mix(0x0d0d14, c, .85f - .2f * q));
                        lx = X, ly = Y;
                    }
                }
            }
    }
    /* things that grow out of the flower and fold back in, in every other bar: a stem uncurls from the heart between two petals,
     * with a pair of leaves and something odd at its end, and curls up again before the bar is over */
    for (int v = 0; v < NV; v++)
        for (int above = 0; above < 2; above++) {
            float hold = he[v], p = (float)(inbar - 2. - abs(v - 2) * 0.9 - above * 0.5) / 11.f;
            float gr = act_on[A_STEM] && v == lead && above == (bar & 1) && all > .20f ? sinf(PI * cl(p)) : 0.f;
            gr = fmaxf(fminf(1.f, gr * 1.5f), hold * up(.2f, .4f, busy[v]));
            if (gr < 0.04f)
                continue;
            float g0 = ease(gr), ang = (above ? (v - 2) * EACH : PI - (v - 2) * EACH),
                  sg = (above ? 1.f : -1.f) * (v < 2 ? -1.f : 1.f);
            float reach = (0.98f + 0.06f * en[v]) * (v == 2 ? 0.93f : 1.f), lx = 0.f, ly = 0.f, la = 0.f;
            uint32_t c = gfx_mix(col[v], 0xffffff, 0.45f);
            float hx = 0.f, hy = 0.f;
            for (int i = 0; i <= 22; i++) {
                float z = i / 22.f, r = 0.06f + (reach - 0.06f) * g0 * z,
                      turn = (1.f - g0) * 2.6f * z * z + 0.05f * sinf(z * 7.f + t * 6.f) * z;
                float x, y;
                see(r * .97f, ang + sg * turn, .42f * z * z * g0, &x, &y);
                if (i)
                    pen(lx, ly, x, y, 4.5f, gfx_mix(0x0d0d14, col[v], 0.12f)),
                        pen(lx, ly, x, y, 1.4f + 2.6f * sinf(PI * z) * sinf(PI * z), c);
                if (i == 14 && g0 > 0.5f) /* its leaves */
                    for (int q = -1; q < 2; q += 2) {
                        float f = (g0 - 0.5f) * 2.f, bx = x, by = y, a = atan2f(y - ly, x - lx) + q * (0.35f + 0.5f * f);
                        for (int n = 0; n <= 16; n++) {
                            int n4 = n * 4 % N;
                            float U = sh[0][n4][0] / 16384.f * 30.f * f, Q = sh[0][n4][1] / 16384.f * 26.f * f * q,
                                  X = x + U * cosf(a) - Q * sinf(a), Y = y + U * sinf(a) + Q * cosf(a);
                            if (n && Y > TOP && by > TOP && Y < LOW && by < LOW)
                                pen(bx, by, X, Y, 1.2f, c);
                            bx = X, by = Y;
                        }
                    }
                if ((i == 9 || i == 18) && g0 > .55f && to[v].fold & 4) {
                    float f = (g0 - .55f) * 2.2f, a = atan2f(y - ly, x - lx);
                    for (int q = -1; q < 2; q += 2) {
                        float a1 = a + q * (.75f - .2f * (i > 9)), l = (i == 9 ? 26.f : 18.f) * f, x1 = x + l * cosf(a1),
                              y1 = y + l * sinf(a1), a2 = a1 - q * .5f, x2 = x1 + l * .7f * cosf(a2),
                              y2 = y1 + l * .7f * sinf(a2), x3 = x1 + l * .5f * cosf(a1 + q * .5f),
                              y3 = y1 + l * .5f * sinf(a1 + q * .5f);
                        if (in_(y1) && in_(y2) && in_(y3))
                            pen(x, y, x1, y1, 2.2f, c), pen(x1, y1, x2, y2, 1.5f, c), pen(x1, y1, x3, y3, 1.2f, c);
                    }
                }
                la = atan2f(y - ly, x - lx), lx = x, ly = y, hx = x, hy = y;
            }
            (void)la;
            float rad = g0 * (15.f + 4.f * en[v] + 4.f * hold);
            if (rad > 3.f)
                grid_v = v, grid_at = (int)inbar & 15,
                detail(to[v].det, hx, fmaxf(TOP + rad, fminf(LOW - rad, hy)), rad, col[v], 0.95f);
        }
    /* a small face or figure tucked into a pair of petals, in the other bars */
    if (!act_on[A_STEM] && all > .36f)
        for (int q = 0; q < 1; q++) {
            int v = lead;
            float p = cl((float)(inbar - 7. - q) / 2.f) * cl((float)(15.5 - inbar) / 1.5f);
            for (int above = 0; above < 2 && p > .3f && foc[lead] > .6f; above++) {
                if (above != (bar & 1))
                    continue;
                float ang = above ? (v - 2) * EACH : PI - (v - 2) * EACH;
                float fx, fy;
                see(.56f, ang, height(1, .74f, en[v], he[v], (float)v, t), &fx, &fy);
                grid_v = v, grid_at = (int)inbar & 15, detail(to[v].det, fx, fy, p * (12.f + 3.f * en[v]), col[v], .95f);
            }
        }
    /* CLOUD: scraps of the drum's own petal, thrown about it */
    for (int v = 0; v < NV; v++)
        for (int q = 0; q < 14 && tl_[v][TAIL_CLOUD] > .05f; q++) {
            float go = (float)fmod(t * .5f + q * .173f, 1.), am = tl_[v][TAIL_CLOUD] * sinf(PI * go),
                  ang = (q & 1 ? (v - 2) * EACH : PI - (v - 2) * EACH) + .55f * sinf(q * 4.1f), mx, my,
                  sz = am * (15.f + 11.f * (q % 3)), a = q * 1.9f + t * 2.f, xy2[2 * N];
            see(.45f + .55f * (float)fmod(q * .618f, 1.), ang, .15f + .45f * go, &mx, &my);
            my = fmaxf(TOP + 14.f, my);
            for (int i = 0; i < N; i++) {
                float X = (to[v].o[q % 4][i][0] - .5f) * sz, Y = to[v].o[q % 4][i][1] * sz;
                xy2[2 * i] = mx + X * cosf(a) - Y * sinf(a), xy2[2 * i + 1] = my + X * sinf(a) + Y * cosf(a);
            }
            loop(xy2, 1.4f, gfx_mix(0x0d0d14, gfx_mix(col[v], 0xffffff, .45f), cl(am * 1.3f)), 2);
        }
    static uint32_t had[NV][2];
    static double cut_at;
    int rip = 0;
    float g_all = all;
    for (int v = 0; v < NV; v++)
        for (int q = 0; q < 2; q++) {
            uint32_t n = live.row_count[v][q ? ROW_GLITCH : ROW_STUT];
            if (n == had[v][q])
                continue;
            had[v][q] = n;
            if (now >= cut_at && tears(!q, q) && g_all > .12f)
                cut_at = now + 48., rip = 1;
        }
    if (rip && now > 4.)
        tear(now);
    falling_bits(now, inbar);
    dissolve(col, flash, held);
}
