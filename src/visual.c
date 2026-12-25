#include "visual.h"

#include <math.h>

#include "engine.h"
#include "gfx.h"

_Static_assert(VIS_MIX == NV, "the mix is the tap after the voices");

#define TWO_PI 6.28318531f
#define SPAN 1024 /* samples a waveform shows: 21 ms at 48 kHz, about a cycle of the SUB */
#define PTS 96
#define BANDS 64

static float wave[NV + 1][PTS], env[NV + 1], level[NV + 1], raw[NV + 1];
static float band[BANDS];
static float sn[PTS], cs[PTS];

/* in-place radix-2, n = SPAN */
static void fft(float *re, float *im)
{
    static float tw_r[SPAN / 2], tw_i[SPAN / 2];
    if (tw_r[0] == 0.f)
        for (int i = 0; i < SPAN / 2; i++)
            tw_r[i] = cosf(TWO_PI * i / SPAN), tw_i[i] = -sinf(TWO_PI * i / SPAN);
    for (int i = 1, j = 0; i < SPAN; i++) {
        int bit = SPAN >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j], re[j] = t;
            t = im[i];
            im[i] = im[j], im[j] = t;
        }
    }
    for (int len = 2; len <= SPAN; len <<= 1)
        for (int i = 0; i < SPAN; i += len)
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = a + len / 2, t = k * (SPAN / len);
                float vr = re[b] * tw_r[t] - im[b] * tw_i[t], vi = re[b] * tw_i[t] + im[b] * tw_r[t];
                re[b] = re[a] - vr, im[b] = im[a] - vi;
                re[a] += vr, im[a] += vi;
            }
}

static void spectrum_update(const float *x)
{
    static float win[SPAN], re[SPAN], im[SPAN];
    static int edge[BANDS + 1];
    if (!edge[BANDS]) {
        for (int i = 0; i < SPAN; i++)
            win[i] = 0.5f - 0.5f * cosf(TWO_PI * i / (SPAN - 1));
        for (int b = 0; b <= BANDS; b++) { /* 45 Hz to 16 kHz, evenly by ear */
            int k = (int)(powf(340.f, (float)b / BANDS) * 1.f);
            edge[b] = b && k <= edge[b - 1] ? edge[b - 1] + 1 : k;
        }
    }
    for (int i = 0; i < SPAN; i++)
        re[i] = x[i] * win[i], im[i] = 0.f;
    fft(re, im);
    for (int b = 0; b < BANDS; b++) {
        float pw = 0.f;
        for (int k = edge[b]; k < edge[b + 1]; k++)
            pw += re[k] * re[k] + im[k] * im[k];
        float h = (10.f * log10f(pw / (edge[b + 1] - edge[b]) + 1e-12f) + 35.f) / 75.f;
        h = h < 0.f ? 0.f : h > 1.f ? 1.f : h;
        band[b] = h > band[b] ? h : band[b] * 0.88f; /* up at once, down gently */
    }
}

void vis_update(void)
{
    static float buf[TAP_N];
    if (cs[0] == 0.f)
        for (int k = 0; k < PTS; k++)
            sn[k] = sinf(TWO_PI * k / PTS), cs[k] = cosf(TWO_PI * k / PTS);
    for (int t = 0; t <= NV; t++) {
        engine_tap_read(t, buf, TAP_N);
        int start = TAP_N - SPAN;
        for (int i = TAP_N - SPAN; i > 1; i--) /* from a rising zero crossing, so a steady tone holds still */
            if (buf[i - 1] < 0.f && buf[i] >= 0.f) {
                start = i;
                break;
            }
        float pk = 0.f;
        for (int i = start; i < TAP_N; i++)
            pk = fmaxf(pk, fabsf(buf[i]));
        /* against its own recent peak, which falls slowly: a quiet voice still moves, and a hit is seen dying away */
        env[t] = pk > env[t] ? pk : env[t] * 0.98f;
        float g = pk < 5e-4f ? 0.f : 1.f / fmaxf(env[t], 0.02f);
        raw[t] = pk * g;
        level[t] += (raw[t] - level[t]) * (raw[t] > level[t] ? 0.8f : 0.3f);
        for (int k = 0; k < PTS; k++) { /* each slice's mean and peak: smooth, but lively */
            int a = start + k * SPAN / PTS, b = start + (k + 1) * SPAN / PTS;
            float sum = 0.f, mx = 0.f;
            for (int i = a; i < b; i++) {
                sum += buf[i];
                if (fabsf(buf[i]) > fabsf(mx))
                    mx = buf[i];
            }
            wave[t][k] = g * (0.5f * sum / (b - a) + 0.5f * mx);
        }
        if (t == VIS_MIX)
            spectrum_update(buf + TAP_N - SPAN);
    }
}

float vis_at(int tap, float u) { return wave[tap][(int)((u - floorf(u)) * PTS) % PTS]; }
float vis_level(int tap) { return raw[tap] <= 0.f ? 0.f : level[tap]; }

void vis_ring(int tap, float cx, float cy, float base, float swing, uint32_t col, float t)
{
    const float *w = wave[tap];
    float x0 = 0.f, y0 = 0.f;
    for (int k = 0; k <= PTS; k++) {
        int i = k % PTS;
        float v = w[i];
        if (i >= PTS * 7 / 8) { /* the ends meet */
            float f = (float)(i - PTS * 7 / 8) / (PTS / 8);
            v = v * (1.f - f) + w[0] * f;
        }
        float r = base + swing * v, x = cx + sn[i] * r, y = cy - cs[i] * r;
        if (k)
            gfx_stroke(x0, y0, x, y, t, col);
        x0 = x, y0 = y;
    }
}

void vis_scope(int tap, int x, int y, int w, int h, uint32_t col)
{
    float cy = y + h / 2.f, a = h / 2.f - 1.f, y0 = 0.f;
    for (int k = 0; k < PTS; k++) {
        float yy = cy - a * wave[tap][k];
        if (k)
            gfx_stroke(x + (float)w * (k - 1) / (PTS - 1), y0, x + (float)w * k / (PTS - 1), yy, 1.f, col);
        y0 = yy;
    }
}

void vis_petals(float cx, float cy, float r0, float r1, int petals, float amount, float spin, uint32_t col)
{
    float x0 = 0.f, y0 = 0.f;
    for (int k = 0; k <= PTS; k++) {
        int i = k % PTS;
        float u = 0.5f + 0.5f * sinf(petals * TWO_PI * i / PTS + spin);
        float r = r0 + (r1 - r0) * amount * u * u, x = cx + sn[i] * r, y = cy - cs[i] * r;
        if (k)
            gfx_stroke(x0, y0, x, y, 1.f, col);
        x0 = x, y0 = y;
    }
}

void vis_spectrum(int y0, int y1, uint32_t bg)
{
    int mid = (y0 + y1) / 2, half = (y1 - y0) / 2, w = SCREEN_W / BANDS;
    for (int b = 0; b < BANDS; b++) {
        int h = (int)(band[b] * half);
        if (h < 1)
            continue;
        /* violet lows, rose mids, sky-blue highs: apart from the voices' colours, so it reads as the mix */
        float t = (float)b / (BANDS - 1);
        uint32_t c = t < 0.5f ? gfx_mix(0x765cd6, 0xce66a8, t * 2.f) : gfx_mix(0xce66a8, 0x76c0e8, t * 2.f - 1.f);
        gfx_fill(b * w + 1, mid - h, w - 2, 2 * h, gfx_mix(bg, c, 0.22f + 0.35f * band[b]));
    }
}
