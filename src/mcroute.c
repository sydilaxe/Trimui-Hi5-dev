/* HI5's channels in and out with brickio's process_mc: see mcroute.h (TrimUI addition) */
#include "mcroute.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

McSettings mcr_set;
int mcr_dirty;

int mcr_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[96];
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "multichannel=%d", &v) == 1)
            mcr_set.multichannel = !!v;
        else if (sscanf(line, "leave_mix=%d", &v) == 1)
            mcr_set.leave_mix = !!v;
    }
    fclose(f);
    return 1;
}

int mcr_save(const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return 0;
    fprintf(f, "# HI5's outputs on a multichannel interface (the audio pop-up's MULTICHANNEL rows)\n"
               "multichannel=%d\nleave_mix=%d\n",
            mcr_set.multichannel, mcr_set.leave_mix);
    int ok = fclose(f) == 0;
    return ok && rename(tmp, path) == 0;
}

static void src_channels(int src, int *a, int *b)
{
    if (src >= MCR_SRC_PAIR1 && src < MCR_SRC_VOICE1)
        *a = 2 * (src - MCR_SRC_PAIR1), *b = *a + 1;
    else if (src >= MCR_SRC_MONO1 && src < MCR_SRC_PAIR1)
        *a = *b = src - MCR_SRC_MONO1;
    else
        *a = *b = -1; /* off, or another voice (the engine's) */
}

void mcr_build(McRoute *r, const McSettings *s, const int in_src[MCR_NV], int in_pair, int out_pair)
{
    memset(r, 0, sizeof *r);
    r->multichannel = !!s->multichannel;
    r->leave_mix = r->multichannel && s->leave_mix;
    r->in_pair = in_pair > 0 ? in_pair : 0;
    r->out_pair = out_pair > 0 ? out_pair : 0;
    for (int v = 0; v < MCR_NV; v++)
        src_channels(v < MCR_NFM && in_src ? in_src[v] : MCR_SRC_OFF, &r->in_a[v], &r->in_b[v]);
}

/* two slots: the audio thread says which it took (ack); the main thread writes only the one it isn't on */
static McRoute slot[2];
static atomic_int pub, ack;
static int primed;

int mcr_publish(const McRoute *r)
{
    int p = atomic_load_explicit(&pub, memory_order_relaxed);
    if (!primed) { /* the first: nothing reads yet */
        slot[0] = slot[1] = *r;
        primed = 1;
        return 1;
    }
    if (atomic_load_explicit(&ack, memory_order_acquire) != p)
        return 0; /* the audio thread may still be on the other slot */
    slot[!p] = *r;
    atomic_store_explicit(&pub, !p, memory_order_release);
    return 1;
}

const McRoute *mcr_acquire(void)
{
    int p = atomic_load_explicit(&pub, memory_order_acquire);
    atomic_store_explicit(&ack, p, memory_order_release);
    return &slot[p];
}

static inline float clean(float x) { return x == x ? x : 0.f; }

void mcr_inputs(const McRoute *r, const float *in, int in_ch, int frames, float *stereo, float *const vin[MCR_NV],
                int vin_on[MCR_NV])
{
    if (!r->multichannel) {
        /* brickio's own choice for .process: a pair the interface hasn't, the first; mono, both sides */
        int a = r->in_pair * 2, b = a + 1;
        if (b >= in_ch)
            a = 0, b = in_ch > 1 ? 1 : 0;
        for (int i = 0; i < frames; i++) {
            stereo[2 * i] = in_ch > 0 ? clean(in[i * in_ch + a]) : 0.f;
            stereo[2 * i + 1] = in_ch > 0 ? clean(in[i * in_ch + b]) : 0.f;
        }
        return;
    }
    for (int v = 0; v < MCR_NV; v++) {
        int a = r->in_a[v], b = r->in_b[v];
        vin_on[v] = in != NULL && a >= 0 && a < in_ch;
        if (!vin_on[v])
            continue;
        if (b >= in_ch)
            b = a; /* a pair with only its first channel here: that one */
        float *d = vin[v];
        if (a == b)
            for (int i = 0; i < frames; i++)
                d[i] = clean(in[i * in_ch + a]);
        else
            for (int i = 0; i < frames; i++)
                d[i] = 0.5f * (clean(in[i * in_ch + a]) + clean(in[i * in_ch + b]));
    }
}

unsigned mcr_lanes_here(const McRoute *r, int out_ch)
{
    if (!r->multichannel)
        return 0;
    int nl = out_ch - 2 < MCR_NLANE ? out_ch - 2 : MCR_NLANE;
    return nl > 0 ? (1u << nl) - 1 : 0;
}

unsigned mcr_leave(const McRoute *r, int out_ch) { return r->leave_mix ? mcr_lanes_here(r, out_ch) : 0; }

void mcr_outputs(const McRoute *r, const float *mix, const float *lanes, float *out, int out_ch, int frames)
{
    if (out_ch <= 0)
        return;
    int p = r->multichannel ? 0 : r->out_pair * 2;
    if (p + 1 >= out_ch)
        p = 0;
    if (out_ch == 1)
        for (int i = 0; i < frames; i++)
            out[i] = 0.5f * (mix[2 * i] + mix[2 * i + 1]);
    else
        for (int i = 0; i < frames; i++)
            out[i * out_ch + p] = mix[2 * i], out[i * out_ch + p + 1] = mix[2 * i + 1];
    if (!r->multichannel || !lanes)
        return;
    /* 3-8: each voice and the reverb, mono, where the interface has the channel (past out_ch: dropped, and
     * the engine keeps it in the mix: mcr_leave) */
    int nl = out_ch - 2 < MCR_NLANE ? out_ch - 2 : MCR_NLANE;
    for (int l = 0; l < nl; l++)
        for (int i = 0; i < frames; i++)
            out[i * out_ch + 2 + l] = lanes[i * MCR_NLANE + l];
}

const char *mcr_src_name(int src)
{
    static const char *const n[MCR_NSRC] = {"OFF",    "IN 1",   "IN 2",   "IN 3",   "IN 4", "IN 5",
                                            "IN 6",   "IN 7",   "IN 8",   "IN 1-2", "IN 3-4", "IN 5-6",
                                            "IN 7-8", "SUB",    "KICK",   "SNARE",  "PERC"};
    return src >= 0 && src < MCR_NSRC ? n[src] : n[0];
}

int mcr_src_present(int src, int in_ch)
{
    int a, b;
    src_channels(src, &a, &b);
    return a < 0 || a < in_ch;
}
