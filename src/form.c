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
        form.last[v] = -99.0;
}

int form_found(void)
{
    int n = 0;
    for (int i = 0; i < NTIMB; i++)
        n += form.rank[i] > 0;
    return n;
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
    int best = -1, other = form.on[v] - 1;
    for (int i = 0; i < NTIMB; i++) { /* the least known one, from where this drum's own five begin: not what it has on */
        int id = (i + v * 5 + form.level) % NTIMB;
        if (id != other && (best < 0 || form.rank[id] < form.rank[best]))
            best = id;
    }
    if (form.rank[best] < 3)
        form.rank[best]++;
    form.on[v] = best + 1;
    form.plain = 0;
    return 1;
}

/* ---- the picture */

#define NP 49 /* points round a section */
#define NC 6  /* its lines, one in another */
#define TOP 82.f
static const uint32_t water = 0x0d0d14;
/* the dusky colours a section goes to while something is done to its drum */
static const uint32_t dusky[NV] = {0x9a5cff, 0xe86c9a, 0x5cc8b8, 0x6c8cff, 0xc89aff};
static float stand[NV], soft[NV], tear[NV], echo[NV], turn[NV], bloom[NV], fx[NV][NTEX], step_[NV];
static float kind[NV][6]; /* how much of each shape, adding up to 1 */

static float hash(int a, int b)
{
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xffff) / 32768.f - 1.f;
}

/* half the width at a height z, 0..1: a petal, a valve, a prism, a vessel, a waist, a spire */
static float wide(int v, float z)
{
    float in = sinf(PI * z);
    float w[6] = {
        0.95f * sinf(PI * powf(z, 0.8f)),                                /* petal: round, a point above */
        0.78f * powf(fmaxf(in, 0.f), 0.22f),                             /* valve: a straight glass */
        1.12f * (z < 0.5f ? 2.f * z : 2.f - 2.f * z),                    /* prism */
        z < 0.94f ? 0.12f + 1.05f * powf(z, 1.6f) : (1.f - z) * 17.8f,   /* vessel: open above */
        (0.16f + 0.86f * powf(fabsf(cosf(PI * z)), 1.4f)) * powf(fmaxf(in, 0.f), 0.18f), /* waist */
        z < 0.06f ? z * 17.f : 1.02f * powf(1.f - (z - 0.06f) / 0.94f, 1.5f), /* spire */
    };
    float sum = 0.f;
    for (int i = 0; i < 6; i++)
        sum += w[i] * kind[v][i];
    return sum;
}

/* the point i of line c (0..1, 1 the outside) of a section, as an offset from its foot, y up */
static void point(int v, int i, float c, float t, float *x, float *y)
{
    float u = (float)i / (NP - 1), b = stand[v], z = 1.f - fabsf(2.f * u - 1.f), side = u < 0.5f ? -1.f : 1.f;
    float high = 20.f + 236.f * b, live_ = vis_at(v, 0.05f + 0.4f * z) * soft[v] * c, s = sinf(PI * u);
    float wx = (u - 0.5f) * 128.f * (0.4f + 0.6f * c), wy = high * 0.8f * c * s * s + 20.f * live_ * s; /* the wave */
    float px = side * wide(v, z) * 50.f * c + 11.f * live_ * side, py = 9.f + (high - 9.f) * (0.45f + (z - 0.45f) * c); /* the shape, one ring in another */
    float a = b < 0.12f ? 0.f : b > 0.5f ? 1.f : (b - 0.12f) / 0.38f; /* from the one to the other, never quite either */
    a = 0.08f + 0.84f * a * a * (3.f - 2.f * a);
    *x = wx + (px - wx) * a, *y = wy + (py - wy) * a;
    *x += fx[v][TX_BEND] * 26.f * sinf(*y * 0.022f - t * PI / 8.f) * (*y / high); /* BEND: it leans and sways */
    float q = 1.f + 11.f * step_[v]; /* held on, or glitching: from a valve's curve to a memory's steps */
    if (q > 1.6f)
        *x = roundf(*x / q) * q, *y = roundf(*y / q) * q;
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

void form_draw(double now, const float flash[NV], const float rows[NV][NROW], const uint32_t col[NV], const int tex[NV], int held,
               const float open[NV])
{
    static int was[NV];
    static float tipx[NV], tipy[NV];
    float t = (float)fmod(now, 6400.0);
    uint32_t hue[NV];
    for (int v = 0; v < NV; v++) {
        int down = held >> v & 1, any = 0, id = (form_worn(v) & 255) - 1;
        soft[v] += (fmaxf(flash[v], 0.6f * vis_level(v)) - soft[v]) * 0.25f;
        tear[v] = rows[v][ROW_GLITCH], echo[v] = rows[v][ROW_STUT];
        for (int i = 0; i < NTEX; i++)
            fx[v][i] += ((tex[v] >> i & 1) - fx[v][i]) * 0.14f, any |= tex[v] >> i & 1;
        turn[v] += ((float)any - turn[v]) * 0.07f;
        if (was[v] != form.on[v]) /* a timbre taken on */
            was[v] = form.on[v], bloom[v] = form.on[v] ? 1.f : 0.f;
        bloom[v] *= 0.975f;
        /* its shape: the timbre's, and what the hands do draws it on into another */
        int shape = id < 0 ? 0 : (id + 1) % 6;
        if (tex[v])
            shape = tex[v] >> TX_HOLLOW & 1 ? 3 : tex[v] >> TX_BEND & 1 ? 5 : tex[v] >> TX_DUST & 1 ? 2 : 1;
        else if (open[v] > 0.25f)
            shape = 4;
        for (int i = 0; i < 6; i++)
            kind[v][i] += ((i == shape) - kind[v][i]) * 0.08f;
        float to = 0.14f + 0.30f * form.grow[v] + 0.16f * soft[v] + 0.34f * down + 0.10f * open[v] + 0.25f * bloom[v];
        stand[v] += ((to > 0.86f ? 0.86f : to) - stand[v]) * (to > stand[v] ? 0.22f : 0.07f); /* up at once, down slowly */
        step_[v] += (fmaxf(open[v] > 0.4f ? (open[v] - 0.4f) / 0.6f : 0.f, 0.5f * tear[v]) - step_[v]) * 0.3f;
        hue[v] = gfx_mix(col[v], dusky[v], 0.8f * turn[v]);
    }

    /* the water they stand in: four long lines, the drums' waves passing through each other, in their colours */
    for (int j = 0; j < 4; j++) {
        float ly = 0.f, y0 = FORM_Y + 7.f + j * (9.f + j * 2.f);
        for (int x = 0; x <= SCREEN_W; x += 8) {
            float h = 0.f, at = (x - FORM_X(0)) / 120.f;
            for (int v = 0; v < NV; v++) {
                float d = at - v, g = expf(-d * d * 1.6f);
                h += g * soft[v] * vis_at(v, 0.1f + 0.08f * fabsf(d) + j * 0.12f) * (9.f - j);
            }
            int a = at < 0.f ? 0 : at > NV - 1.001f ? NV - 2 : (int)at;
            uint32_t c = gfx_mix(hue[a], hue[a + 1], at < a ? 0.f : at > a + 1 ? 1.f : at - a);
            if (x)
                lit(x - 8, ly, x, y0 - h, c, 0.42f - 0.09f * j, 0);
            ly = y0 - h;
        }
    }

    for (int v = 0; v < NV; v++) {
        float x[NP], y[NP], cx = FORM_X(v), s = soft[v];
        int down = held >> v & 1;
        uint32_t c = hue[v];
        for (int j = 0; j < NC; j++) {
            float cc = (j + 1.f) / NC;
            int out = j == NC - 1;
            float full = form.grow[v] * NC - j; /* the lines light from the inside as it grows */
            float light = out ? 0.62f + 0.38f * s + 0.2f * down : 0.13f + 0.42f * (full < 0.f ? 0.f : full > 1.f ? 1.f : full) + 0.2f * s + 0.5f * bloom[v];
            if (down) { /* held: the light climbs out of it, in time */
                float p = fmodf(t * 0.5f, 1.f) - cc;
                light += 0.35f * expf(-p * p * 40.f);
            }
            if (fx[v][TX_HOLLOW] > 0.05f && !out) /* HOLLOW: only its shell, twice */
                light *= 1.f - 0.9f * fx[v][TX_HOLLOW] * (j != NC - 2);
            for (int i = 0; i < NP; i++)
                point(v, i, cc, t, &x[i], &y[i]), x[i] += cx, y[i] = fmaxf(TOP, FORM_Y - y[i]);
            if (out) {
                fill(x, y, NP, c, (int)((14.f + 52.f * s + 34.f * down + 60.f * bloom[v]) * (1.f - fx[v][TX_HOLLOW])));
                tipx[v] = x[NP / 2], tipy[v] = y[NP / 2];
            }
            for (int i = 1; i < NP; i++) {
                if (fx[v][TX_DUST] > 0.3f && ((i + (int)(t * 2.f) + j * 2) & 3) < 2) /* DUST: in grains, moving along */
                    continue;
                float jx = fx[v][TX_SPARK] > 0.05f ? 9.f * fx[v][TX_SPARK] * hash(i, (int)(t * 2.f) + j) : 0.f; /* SPARK */
                lit(x[i - 1], y[i - 1], x[i] + jx, y[i], c, light, out);
                if (out) /* in the water */
                    lit(x[i - 1] + 3.f * sinf(y[i] * 0.1f + t), 2 * FORM_Y - y[i - 1] * 1.f > 0 ? FORM_Y + (FORM_Y - y[i - 1]) * 0.17f : 0.f,
                        x[i] + 3.f * sinf(y[i] * 0.1f + t), FORM_Y + (FORM_Y - y[i]) * 0.17f, c, 0.22f, 0);
            }
            for (int e = 1; out && e <= 2 && echo[v] > 0.12f; e++) /* a stutter: its outline again, further up */
                for (int i = 1; i < NP; i++)
                    if (y[i] - e * 9.f * echo[v] > TOP)
                        lit(x[i - 1], y[i - 1] - e * 9.f * echo[v], x[i], y[i] - e * 9.f * echo[v], c, 0.5f * echo[v] / e, 0);
        }
        /* held, the current from the button goes on up through it */
        float lx = 0.f, ly = 0.f, high = FORM_Y - tipy[v];
        for (int i = 0; i <= 28 && down; i++) {
            float z = i / 28.f, py = FORM_Y - high * 0.92f * z, px = cx + (tipx[v] - cx) * z * z + 15.f * s * vis_at(v, 0.6f * z) * sinf(PI * z);
            if (i)
                lit(lx, ly, px, py, gfx_mix(c, 0xffffff, 0.65f), 0.3f + 0.7f * s, 1);
            lx = px, ly = py;
        }
    }

    /* two held: a current between them, made of both their sounds */
    for (int a = 0, last = -1; a < NV; a++) {
        if (!(held >> a & 1))
            continue;
        if (last >= 0) {
            float lx = tipx[last], ly = tipy[last];
            for (int i = 1; i <= 36; i++) {
                float z = i / 36.f, e = sinf(PI * z);
                float w = vis_at(last, z * 0.7f) * soft[last] * (1.f - z) + vis_at(a, z * 0.7f) * soft[a] * z;
                float px = tipx[last] + (tipx[a] - tipx[last]) * z, py = tipy[last] + (tipy[a] - tipy[last]) * z + 60.f * e * w + 14.f * e;
                py = py < TOP - 8.f ? TOP - 8.f : py;
                lit(lx, ly, px, py, gfx_mix(gfx_mix(hue[last], hue[a], z), 0xffffff, 0.35f), 0.45f + 0.5f * fabsf(w), 1);
                lx = px, ly = py;
            }
        }
        last = a;
    }
}
