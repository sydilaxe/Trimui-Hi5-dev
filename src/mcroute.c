/* HI5's channels in and out with brickio's process_mc and routing page: see mcroute.h (TrimUI addition) */
#include "mcroute.h"
#include "engine.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* no input on the page: the FM voices' inputs are the song's (the pop-up's INPUT rows) */
const UarLaneInfo mcr_lane_info[MCR_NLANE] = {{"SUB", 0},  {"KICK", 0}, {"SNARE", 0},
                                              {"PERC", 0}, {"HAT", 0},  {"REVERB", 0}};

static void p_mix(UarRouting *r, int n)
{
    for (int l = 0; l < n && l < MCR_NLANE; l++)
        r->l[l].in = UAR_IN_OFF, r->l[l].out = UAR_OUT_MAIN, r->l[l].keep = 1, r->l[l].mono = 0;
}
static void p_stems(UarRouting *r, int n)
{
    p_mix(r, n);
    uar_fill_stems(r, n); /* 3-8, mono, in the mix too */
    for (int l = 0; l < n && l < MCR_NLANE; l++)
        r->l[l].in = UAR_IN_OFF, r->l[l].keep = 1;
}
static void p_stems_only(UarRouting *r, int n)
{
    p_stems(r, n);
    for (int l = 0; l < n && l < MCR_NLANE; l++)
        r->l[l].keep = 0;
}
/* two stereo outs, a second interface's (brickio's OUTPUT 2) or a four-channel one's: SUB and KICK in the mix, the rest on 3-4 alone */
static void p_two_outs(UarRouting *r, int n)
{
    p_mix(r, n);
    for (int l = 2; l < n && l < MCR_NLANE; l++)
        r->l[l].out = UAR_OUT_PAIR + 1, r->l[l].keep = 0;
}
/* four, as four stereo interfaces are: SUB and KICK in the mix, SNARE on 3-4, PERC and HAT on 5-6, the reverb on 7-8, each alone */
static void p_four_outs(UarRouting *r, int n)
{
    static const int pair[MCR_NLANE] = {0, 0, 1, 2, 2, 3};
    p_mix(r, n);
    for (int l = 2; l < n && l < MCR_NLANE; l++)
        r->l[l].out = UAR_OUT_PAIR + pair[l], r->l[l].keep = 0;
}
const UarPreset mcr_preset[MCR_PRESETS] = {{"MIX ONLY", p_mix}, {"STEMS", p_stems}, {"STEMS ONLY", p_stems_only}, {"TWO OUTS", p_two_outs},
                                           {"FOUR OUTS", p_four_outs}};

/* after REVERB's name in MONO + CLOCK: its output carries the clock */
static void lane_note(int lane, char *buf, int n, void *ud)
{
    (void)ud;
    if (lane == MCR_LANE_VERB && song.out_mode == OUT_MONO_CLOCK)
        snprintf(buf, (size_t)n, "(THE CLOCK: MONO + CLOCK)");
    else if (n > 0)
        buf[0] = 0;
}

UarRouting mcr_routing;
UarBox mcr_box;
UarPage mcr_page = {"ROUTING", "HI5", mcr_lane_info, MCR_NLANE, &mcr_routing, mcr_preset, MCR_PRESETS, NULL, NULL,
                    NULL, lane_note, "With own outputs, each FM voice has its own input.", NULL,
                    0, 0};

void mcr_default(UarRouting *r)
{
    memset(r, 0, sizeof *r);
    p_mix(r, MCR_NLANE);
}

int mcr_load(const char *path)
{
    mcr_default(&mcr_routing);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    /* the first routing.txt (MULTICHANNEL, SENT ONES IN MIX): to a preset, then saved as the page's */
    char line[96];
    int mc = -1, leave = 0, v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "multichannel=%d", &v) == 1)
            mc = !!v;
        else if (sscanf(line, "leave_mix=%d", &v) == 1)
            leave = !!v;
    }
    fclose(f);
    if (mc < 0)
        return uar_load(&mcr_page, path) ? 1 : 0;
    uar_page_apply(&mcr_page, !mc ? MCR_P_MIX : leave ? MCR_P_STEMS_ONLY : MCR_P_STEMS);
    mcr_save(path);
    return 1;
}

int mcr_save(const char *path) { return uar_save(&mcr_page, path); }

void mcr_routing_publish(void) { uar_box_publish(&mcr_box, &mcr_routing); }

int mcr_per_voice(const UarRouting *r)
{
    for (int l = 0; l < MCR_NLANE; l++)
        if (r->l[l].out >= UAR_OUT_PAIR) /* an output of its own */
            return 1;
    return 0;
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

void mcr_build(McRoute *r, int per_voice, const int in_src[MCR_NV], int in_pair, int out_pair)
{
    memset(r, 0, sizeof *r);
    r->per_voice = !!per_voice;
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

void mcr_inputs(const McRoute *r, const float *in, int in_ch, int frames, float *const vin[MCR_NV], int vin_on[MCR_NV])
{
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

int mcr_main_input(const UarPlan *p, const float *in, int in_ch, int frames, float *stereo)
{
    if (!uar_take_main(p, in, in_ch, stereo, frames))
        return 0;
    for (int i = 0; i < 2 * frames; i++)
        stereo[i] = clean(stereo[i]);
    return 1;
}

unsigned mcr_own(const UarPlan *p)
{
    unsigned m = 0;
    for (int l = 0; l < MCR_NLANE; l++)
        if (p->l[l].own_n)
            m |= 1u << l;
    return m;
}

unsigned mcr_leave(const UarPlan *p)
{
    unsigned m = 0;
    for (int l = 0; l < MCR_NLANE; l++)
        if (p->l[l].own_n && !p->l[l].to_mix)
            m |= 1u << l;
    return m;
}

void mcr_outputs(const UarPlan *p, const float *mix, const float *lanes, float *out, int out_ch, int frames)
{
    if (out_ch <= 0)
        return;
    uar_put_main(p, out, out_ch, mix, frames);
    if (!lanes)
        return;
    static float st[2 * MCR_MAXFR]; /* (the audio thread's) */
    if (frames > MCR_MAXFR)
        frames = MCR_MAXFR;
    for (int l = 0; l < MCR_NLANE; l++) {
        if (!p->l[l].own_n)
            continue;
        for (int i = 0; i < frames; i++)
            st[2 * i] = st[2 * i + 1] = lanes[i * MCR_NLANE + l];
        uar_put_lane(p, l, out, out_ch, st, frames);
    }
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
