/* Headless host harness: plays a scripted button sequence, writes a WAV of the
 * audio, PPM screenshots of each page, and times the DSP.
 *
 * usage: hi5_test OUTDIR [SAMPLE_DIR] */
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "aclock.h"
#include "engine.h"
#include "wavrec.h"
#include "undo.h"
#include "gfx.h"
#include "hi5midi.h"
#include "link.h" /* brickio's */
#include "mcroute.h"
#include "namepop.h"
#include "perflog.h"
#include "ringleds.h"
#include "sync.h"
#include "ui.h"
#include "ui_int.h"
#include "form.h"
#include "sketch.h"
#include "update.h"
#include "visual.h"

#define LED_PREFIX "HI5"

#define RATE 48000

typedef struct {
    int ms, btn, down;
    const char *shot;
} Ev;

#define PRESS(t, b) {t, b, 1, NULL}, {t + 60, b, 0, NULL}
#define SHOT(t, name) {t, -1, 0, name}

static const Ev script[] = {
    PRESS(0, BTN_START),
    SHOT(2900, "pattern"),
    /* punch-in FX */
    {4000, BTN_R2, 1, NULL},
    {4050, BTN_UP, 1, NULL},
    SHOT(5200, "fx_repeat"),
    {6000, BTN_UP, 0, NULL},
    {6100, BTN_RIGHT, 1, NULL},
    {7000, BTN_RIGHT, 0, NULL},
    {7100, BTN_LEFT, 1, NULL},
    {8500, BTN_LEFT, 0, NULL},
    {8600, BTN_DOWN, 1, NULL},
    {10000, BTN_DOWN, 0, NULL},
    {10100, BTN_R2, 0, NULL},
    /* L2 filter sweep */
    {11000, BTN_L2, 1, NULL},
    SHOT(12300, "filter"),
    {15000, BTN_L2, 0, NULL},
    /* pattern edits: move to PERC/STUT, permute, thin out */
    PRESS(15200, BTN_RIGHT), PRESS(15300, BTN_RIGHT), PRESS(15400, BTN_RIGHT),
    PRESS(15500, BTN_DOWN), PRESS(15600, BTN_Y), PRESS(15700, BTN_B), PRESS(15800, BTN_B),
    SHOT(15900, "pattern_edit"),
    /* rotate the cell twice, then tap tempo at 140 BPM with R2 held */
    PRESS(15910, BTN_X), PRESS(15980, BTN_X),
    {16050, BTN_R2, 1, NULL},
    PRESS(16100, BTN_X), PRESS(16529, BTN_X), PRESS(16957, BTN_X), PRESS(17386, BTN_X),
    {17460, BTN_R2, 0, NULL},
    /* mix page */
    PRESS(17500, BTN_R1), PRESS(17600, BTN_RIGHT), PRESS(17700, BTN_RIGHT), PRESS(17800, BTN_Y),
    PRESS(17900, BTN_RIGHT), PRESS(18000, BTN_X), PRESS(18100, BTN_DOWN), PRESS(18200, BTN_DOWN),
    /* A -> PAN, nudge right twice; A -> DRIVE, up three */
    PRESS(18270, BTN_A), PRESS(18340, BTN_UP), PRESS(18410, BTN_UP),
    PRESS(18480, BTN_A), PRESS(18550, BTN_UP), PRESS(18620, BTN_UP), PRESS(18690, BTN_UP),
    SHOT(18800, "mix"),
    PRESS(18850, BTN_X), PRESS(18900, BTN_LEFT), PRESS(18950, BTN_Y),
    /* synth page: KICK ratio up, hat loop tweaks */
    PRESS(19000, BTN_R1), PRESS(19100, BTN_RIGHT), PRESS(19200, BTN_DOWN), PRESS(19300, BTN_X),
    {19400, BTN_X, 1, NULL}, {20400, BTN_X, 0, NULL},
    SHOT(20500, "synth"),
    PRESS(21000, BTN_START),
    SHOT(21100, "paused"),
    /* FX page: slot DOWN -> GATE, play it, then switch output to mono + clock */
    PRESS(21500, BTN_START), PRESS(21600, BTN_R1), PRESS(21700, BTN_DOWN),
    PRESS(21800, BTN_X), PRESS(21900, BTN_X), PRESS(22000, BTN_X),
    {22300, BTN_R2, 1, NULL}, {22350, BTN_DOWN, 1, NULL}, {22400, BTN_RIGHT, 1, NULL},
    SHOT(23000, "fx_gate"),
    {23500, BTN_RIGHT, 0, NULL}, {23550, BTN_DOWN, 0, NULL}, {23600, BTN_R2, 0, NULL},
    PRESS(24000, BTN_DOWN), PRESS(24100, BTN_DOWN), PRESS(24200, BTN_DOWN), PRESS(24300, BTN_X),
    PRESS(24400, BTN_RIGHT), PRESS(24500, BTN_RIGHT),
    SHOT(25000, "fx_clock"),
    /* song page: save the pattern to A and B and the sounds to kit 1 (two rows down is still the slots, four along the
     * kits); in the chains' pop-up A x2, B, and B pasted; the song from step 1 */
    PRESS(25100, BTN_R1), PRESS(25200, BTN_X), PRESS(25300, BTN_RIGHT), PRESS(25400, BTN_X),
    PRESS(25500, BTN_RIGHT), PRESS(25570, BTN_RIGHT), PRESS(25640, BTN_RIGHT), PRESS(25710, BTN_RIGHT), PRESS(25780, BTN_RIGHT),
    PRESS(25990, BTN_X),
    {26270, BTN_R2, 1, NULL}, PRESS(26300, BTN_B), {26400, BTN_R2, 0, NULL}, PRESS(26430, BTN_L1),
    PRESS(26520, BTN_UP), PRESS(26690, BTN_X), PRESS(26760, BTN_RIGHT), PRESS(26830, BTN_UP),
    PRESS(26900, BTN_UP), PRESS(27040, BTN_RIGHT), PRESS(27110, BTN_A),
    PRESS(27160, BTN_RIGHT), {27320, BTN_R2, 1, NULL}, PRESS(27370, BTN_A),
    {27450, BTN_R2, 0, NULL},
    SHOT(28200, "chain"), PRESS(28210, BTN_B), SHOT(28400, "song"),
};

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

static void write_wav(const char *path, const int16_t *pcm, int frames)
{
    FILE *f = fopen(path, "wb");
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + frames * 4);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 2);
    put32(f, RATE);
    put32(f, RATE * 4);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, frames * 4);
    fwrite(pcm, 4, frames, f);
    fclose(f);
}

/* the song as an older version wrote it: so many pattern slots and kits, n FM extras a voice, up to `to` (a place in
 * today's Song) */
static void write_older_song(FILE *f, int n, size_t to, int slots, int kits)
{
    static const char none[4096];
    const struct { size_t at, now, was, each, keep; } p[] = {
#define KITS(m) {offsetof(Song, m), NKIT, (size_t)kits, sizeof song.m[0], sizeof song.m[0]}
#define SLOTS(m) {offsetof(Song, m), NSLOT, (size_t)slots, sizeof song.m[0], sizeof song.m[0]}
        SLOTS(slot_cell), SLOTS(slot_mute), SLOTS(slot_used),
        KITS(kit_param), KITS(kit_hat_x), KITS(kit_vol), KITS(kit_pan), KITS(kit_drive), KITS(kit_master_drive), KITS(kit_used),
        KITS(kit_send), {offsetof(Song, fm_x), NFM, NFM, NFMX * sizeof(int), (size_t)n * sizeof(int)},
        {offsetof(Song, kit_fm_x), NKIT * NFM, (size_t)kits * NFM, NFMX * sizeof(int), (size_t)n * sizeof(int)}, SLOTS(slot_st), KITS(kit_mv),
        KITS(kit_name), SLOTS(slot_rate), SLOTS(slot_comp), SLOTS(slot_comp_with)};
#undef KITS
#undef SLOTS
    const char *b = (const char *)&song;
    size_t at = 0;
    for (size_t i = 0; i < sizeof p / sizeof *p && at < to; i++) {
        fwrite(b + at, 1, (to < p[i].at ? to : p[i].at) - at, f);
        for (size_t k = 0; k < p[i].was && to > p[i].at; k++)
            fwrite(k < p[i].now ? b + p[i].at + k * p[i].each : none, 1, p[i].keep, f);
        at = p[i].at + p[i].now * p[i].each;
    }
    if (at < to)
        fwrite(b + at, 1, to - at, f);
}
static void write_old_song(FILE *f, int n, size_t to) { write_older_song(f, n, to, 8, 8); }

static void write_ppm(const char *path, const uint32_t *fb)
{
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint8_t rgb[3] = {fb[i] >> 16, fb[i] >> 8, fb[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static UpdateStatus fake_update; /* the update prompt, as if v9.9.9 were out */
static void fake_install(void)
{
    fake_update.state = UP_INSTALLING;
    fake_update.progress = 42;
}

/* render n frames to a mono float buffer (left channel) */
static void render_mono(float *dst, int n)
{
    static int16_t buf[2048 * 2];
    for (int done = 0; done < n;) {
        int k = n - done < 1024 ? n - done : 1024;
        engine_render(buf, k);
        for (int i = 0; i < k; i++)
            dst[done + i] = buf[2 * i] / 32768.f;
        done += k;
    }
}

/* Wi-Fi sync over a simulated network, as in Columbia Street's harness: a
 * leader 1.7 steps ahead whose packets arrive 3 ms late at best and up to 40
 * ms later at random (one in twenty held 100 ms, as for a power-saving unit),
 * read only every 33 ms, with the audio made in 512-frame buffers (the
 * TrimUI's). echo: the leader echoes our packets (a current unit), or not
 * (an older one). Returns how far the follower is heard from the leader over
 * the last 4 of 20 s, in ms. */
static unsigned sim_rand = 12345;
static double sim_jitter(void)
{
    sim_rand = sim_rand * 1103515245u + 12345u;
    double u = (sim_rand >> 8) / 16777216.0;
    return 3000.0 + (u < 0.05 ? 100000.0 : u * 40000.0);
}

typedef struct {
    uint8_t b[SYNC_PKT_LEN];
    uint64_t at;
    int live;
} SimPkt;

static void sim_sync(int echo, double *mean_ms, double *worst_ms, float *delay)
{
    const double bpm = 120.0, spu = bpm / 15e6; /* 16ths per us */
    const uint64_t off = 987654321ULL;           /* the leader's clock runs elsewhere */
    const int buf = 512;
    song_default();
    engine_init(RATE);
    song.bpm = 97.f;
    song.sync_mode = SYNC_FOLLOW;
    sync_core_init(&hi5_sync, 100);
    aclock_init(RATE, 0);
    static int16_t pcm[2 * 1024];
    SimPkt q[64];
    memset(q, 0, sizeof q);
    uint64_t heard_mine = 0, heard_mine_at = 0;
    double sum = 0, worst = 0;
    int n = 0;
    uint64_t next_cb = 0, next_poll = 0, next_lead = 7000, next_mine = 57000;
    for (uint64_t t = 0; t < 20000000ULL; t += 250) {
        double lead_pos = 1.7 + spu * (double)t, wire_pos = lead_pos + SYNC_WIRE_LEAD_US * spu;
        if (t >= next_cb) { /* the audio device asks for a buffer */
            aclock_request(t, buf);
            engine_render(pcm, buf);
            aclock_made(buf, engine_position(), engine_steps_per_frame());
            next_cb += (uint64_t)(buf * 1e6 / RATE);
        }
        if (t >= next_lead) { /* the leader sends */
            next_lead += 100000;
            for (int i = 0; i < 64; i++)
                if (!q[i].live) {
                    uint8_t *b = q[i].b;
                    uint64_t ts = t + off;
                    float fb = (float)bpm;
                    uint32_t id = 7;
                    memset(b, 0, sizeof q[i].b);
                    memcpy(b, "HI5S", 4);
                    b[4] = 1, b[5] = 1, b[6] = SYNC_LEAD;
                    memcpy(b + 8, &id, 4);
                    memcpy(b + 12, &fb, 4);
                    memcpy(b + 16, &wire_pos, 8);
                    memcpy(b + 24, &ts, 8);
                    if (echo && heard_mine_at && t - heard_mine_at < 1000000) {
                        uint32_t me = 100, hold = (uint32_t)(t - heard_mine_at);
                        b[7] = 1;
                        memcpy(b + 32, &me, 4);
                        memcpy(b + 36, &heard_mine, 8);
                        memcpy(b + 44, &hold, 4);
                    }
                    q[i].at = t + (uint64_t)sim_jitter();
                    q[i].live = 1;
                    break;
                }
        }
        if (t >= next_mine) { /* we send; the leader hears it a trip later */
            next_mine += 100000;
            uint8_t b[SYNC_PKT_LEN];
            sync_make_packet(b, t);
            memcpy(&heard_mine, b + 24, 8);
            heard_mine_at = t + (uint64_t)sim_jitter();
        }
        if (t >= next_poll) { /* the screen's frame reads what has come in */
            next_poll += 33000;
            for (int i = 0; i < 64; i++)
                if (q[i].live && q[i].at <= t) {
                    sync_handle_packet(q[i].b, SYNC_PKT_LEN, q[i].at);
                    q[i].live = 0;
                }
        }
        if (t >= 16000000ULL && t % 10000 == 0) {
            double mine;
            if (aclock_position(t, &mine)) {
                double e = fmod(lead_pos - mine, 16.0);
                if (e > 8)
                    e -= 16;
                if (e <= -8)
                    e += 16;
                e = fabs(e / spu / 1000.0);
                sum += e;
                worst = e > worst ? e : worst;
                n++;
            }
        }
    }
    *mean_ms = n ? sum / n : 1e9;
    *worst_ms = worst;
    *delay = sync_status()->delay_ms;
    engine_set_playing(0);
    engine_set_rate(1.0);
    aclock_init(RATE, 0); /* the rest of the harness runs without an audio clock */
    sync_core_init(&hi5_sync, 1);
    song.sync_mode = SYNC_OFF;
}

/* ---- the audio input into the FM voices (engine_render_io) and the AUDIO pop-up */
/* brickio's pop-up, as the platform hands it over: only whether R2 + SELECT reaches it */
static int fake_open, fake_toggles;
static void fake_toggle(void) { fake_open = !fake_open, fake_toggles++; }
static int fake_is_open(void) { return fake_open; }

static void press(int b)
{
    ui_button(b, 1);
    ui_button(b, 0);
}

/* a kick auditioned with the input as it is set, 0.4 s of it into o (the
 * voices made deterministic: no noise, no sends, the last tails let die) */
#define IN_FR (RATE * 2 / 5)
static void kick_with_input(const float *in, float *o)
{
    static float quiet[2 * RATE];
    engine_set_playing(0);
    for (int i = 0; i < 4; i++)
        engine_render_io(NULL, quiet, RATE);
    engine_audition(V_KICK);
    engine_render_io(in, o, IN_FR);
}

static double rms_diff(const float *a, const float *b, int n)
{
    double d = 0;
    for (int i = 0; i < 2 * n; i++)
        d += (double)(a[i] - b[i]) * (a[i] - b[i]);
    return sqrt(d / (2 * n));
}

/* ---- the routing (brickio's routing page and process_mc, mcroute.c) */
/* the harness has no audio pop-up: the ROUTING row's A opens the page alone */
static int uap_opened = -1;
void uap_open(int on) { uap_opened = on; }
/* one callback's worth through the plan, as bk_process does it, for the routing alone: the input taken
 * apart, a known mix and known lanes put on the output */
static int near(float a, float b) { return fabsf(a - b) < 1e-6f; }
static void plan_for(UarPlan *p, int preset, int in_ch, int out_ch, int in_pair, int out_pair)
{
    uar_page_apply(&mcr_page, preset);
    uar_resolve(p, &mcr_routing, MCR_NLANE, NULL, in_ch, out_ch, in_pair, out_pair);
}
static int test_routing(const char *outdir)
{
    enum { F = 16 };
    static float in[F * MCR_MAXCH], out[F * 32], mix[2 * F], lanes[MCR_NLANE * F], st[2 * F];
    static float vb[MCR_NV][MCR_MAXFR];
    float *const vin[MCR_NV] = {vb[0], vb[1], vb[2], vb[3], vb[4]};
    int on[MCR_NV];
    for (int i = 0; i < F; i++) {
        mix[2 * i] = 0.25f, mix[2 * i + 1] = -0.25f;
        for (int l = 0; l < MCR_NLANE; l++)
            lanes[i * MCR_NLANE + l] = 0.1f * (l + 1); /* SUB 0.1 ... HAT 0.5, the reverb 0.6 */
    }
    McRoute r;
    UarPlan p;
    int src[MCR_NV] = {0};
    int ok_off = 1, ok_lay = 1, ok_in = 1, ok_past = 1;
    mcr_page.changed = NULL, mcr_page.channels = NULL;

    /* MIX ONLY: the mix on the pop-up's pair, exactly as brickio's emit; nothing else */
    int pairs[][3] = {{2, 0, 0}, {4, 1, 2}, {8, 3, 6}, {4, 3, 0} /* a pair it hasn't: 1-2 */};
    for (int k = 0; k < 4; k++) {
        int ch = pairs[k][0];
        plan_for(&p, MCR_P_MIX, 2, ch, 0, pairs[k][1]);
        memset(out, 0, sizeof out);
        mcr_outputs(&p, mix, p.any_own ? lanes : NULL, out, ch, F);
        for (int i = 0; i < F; i++)
            for (int c = 0; c < ch; c++) {
                float want = c == pairs[k][2] ? 0.25f : c == pairs[k][2] + 1 ? -0.25f : 0.f;
                ok_off &= near(out[i * ch + c], want);
            }
        ok_off &= !p.any_own && !mcr_own(&p) && !mcr_leave(&p);
    }
    plan_for(&p, MCR_P_MIX, 2, 1, 0, 0); /* mono out: the two sides' mean */
    memset(out, 0, sizeof out);
    mcr_outputs(&p, mix, NULL, out, 1, F);
    ok_off &= near(out[0], 0.f) && near(out[F - 1], 0.f) && !mcr_per_voice(&mcr_routing);

    /* STEMS: the mix on the pair, 3-7 the voices, 8 the reverb, on 2, 4 and 8 channels: a lane past out_ch stays in
     * the mix, nothing written past out_ch (the guard band after it stays at its marker) */
    int chans[] = {2, 4, 8};
    for (int k = 0; k < 3; k++) {
        int ch = chans[k];
        plan_for(&p, MCR_P_STEMS, 2, ch, 0, 0);
        for (int i = 0; i < F * 32; i++)
            out[i] = i < F * ch ? 0.f : 9.f;
        mcr_outputs(&p, mix, p.any_own ? lanes : NULL, out, ch, F);
        for (int i = 0; i < F; i++)
            for (int c = 0; c < ch; c++) {
                float want = c == 0 ? 0.25f : c == 1 ? -0.25f : 0.1f * (c - 1);
                ok_lay &= near(out[i * ch + c], want);
            }
        for (int i = F * ch; i < F * 32; i++)
            ok_past &= out[i] == 9.f;
    }
    /* the lanes out of the mix: only those the interface has, only with STEMS ONLY */
    plan_for(&p, MCR_P_STEMS, 2, 8, 0, 0);
    int leave = !mcr_leave(&p) && mcr_own(&p) == 0x3fu && mcr_per_voice(&mcr_routing);
    plan_for(&p, MCR_P_STEMS, 2, 4, 0, 0);
    leave &= mcr_own(&p) == 3u;
    plan_for(&p, MCR_P_STEMS, 2, 2, 0, 0);
    leave &= !mcr_own(&p) && !p.any_own;
    int lv[] = {2, 0, 4, 3, 7, 0x1f, 8, 0x3f};
    for (int k = 0; k < 8; k += 2) {
        plan_for(&p, MCR_P_STEMS_ONLY, 2, lv[k], 0, 0);
        leave &= mcr_leave(&p) == (unsigned)lv[k + 1];
    }
    printf("routing out: MIX ONLY, the mix on the chosen pair %d; STEMS, the mix, 3-7 the voices and 8 the reverb "
           "on 2, 4, 8 channels %d, nothing past out_ch %d, STEMS ONLY out of the mix only where they have a channel %d\n",
           ok_off, ok_lay, ok_past, leave);

    /* TWO OUTS: SUB and KICK in the mix on 1-2, the rest together on 3-4 and out of it; on two channels, all in the mix */
    plan_for(&p, MCR_P_TWO_OUTS, 0, 4, 0, 0);
    memset(out, 0, sizeof out);
    mcr_outputs(&p, mix, lanes, out, 4, F);
    int two = mcr_own(&p) == 0x3cu && mcr_leave(&p) == 0x3cu && near(out[0], 0.25f) && near(out[1], -0.25f);
    for (int i = 0; i < F; i++) /* SNARE 0.3, PERC 0.4, HAT 0.5, the reverb 0.6 */
        two &= near(out[i * 4 + 2], 1.8f) && near(out[i * 4 + 3], 1.8f);
    plan_for(&p, MCR_P_TWO_OUTS, 0, 2, 0, 0);
    two &= !mcr_own(&p) && !mcr_leave(&p);
    printf("routing two outs: SUB and KICK on 1-2, the rest on 3-4, all in the mix with one stereo interface %d\n", two);

    /* FOUR OUTS: SNARE on 3-4, PERC and HAT on 5-6, the reverb on 7-8; with three interfaces the reverb is in the mix */
    plan_for(&p, MCR_P_FOUR_OUTS, 0, 8, 0, 0);
    memset(out, 0, sizeof out);
    mcr_outputs(&p, mix, lanes, out, 8, F);
    int four = mcr_own(&p) == 0x3cu && mcr_leave(&p) == 0x3cu && near(out[0], 0.25f) && near(out[1], -0.25f);
    for (int i = 0; i < F; i++)
        for (int c = 2; c < 8; c++)
            four &= near(out[i * 8 + c], c < 4 ? 0.3f : c < 6 ? 0.9f : 0.6f);
    plan_for(&p, MCR_P_FOUR_OUTS, 0, 6, 0, 0);
    four &= mcr_own(&p) == 0x1cu && mcr_leave(&p) == 0x1cu;
    printf("routing four outs: SUB and KICK on 1-2, SNARE on 3-4, PERC and HAT on 5-6, the reverb on 7-8, in the mix with three %d\n", four);

    /* the input: MIX ONLY, the chosen pair (mono into both, a pair it hasn't 1-2); per voice, each voice's own,
     * mono or pair, silent past in_ch, a pair with only its first channel that one alone; another voice is the
     * engine's (no input here) */
    for (int i = 0; i < F; i++)
        for (int c = 0; c < MCR_MAXCH; c++)
            in[i * MCR_MAXCH + c] = (float)(c + 1); /* channel n reads n */
    plan_for(&p, MCR_P_MIX, 8, 2, 2, 0);
    ok_in &= mcr_main_input(&p, in, 8, F, st) && st[0] == 5.f && st[1] == 6.f;
    plan_for(&p, MCR_P_MIX, 4, 2, 2, 0); /* (in 4 channels the layout reads as 4 a frame) */
    ok_in &= mcr_main_input(&p, in, 4, F, st) && st[0] == 1.f && st[1] == 2.f;
    plan_for(&p, MCR_P_MIX, 1, 2, 0, 0);
    ok_in &= mcr_main_input(&p, in, 1, F, st) && st[0] == 1.f && st[1] == 1.f;
    plan_for(&p, MCR_P_MIX, 0, 2, 0, 0);
    ok_in &= !mcr_main_input(&p, NULL, 0, F, st);
    int msrc[MCR_NV] = {MCR_SRC_MONO1 + 2, MCR_SRC_PAIR1 + 2, MCR_SRC_VOICE1 + 1, MCR_SRC_MONO1 + 7, MCR_SRC_PAIR1};
    mcr_build(&r, 1, msrc, 0, 0); /* SUB IN 3, KICK IN 5-6, SNARE from the KICK, PERC IN 8, the hat's ignored */
    mcr_inputs(&r, in, 8, F, vin, on);
    ok_in &= on[0] && vin[0][F - 1] == 3.f && on[1] && vin[1][0] == 5.5f && !on[2] && on[3] && vin[3][0] == 8.f && !on[4];
    mcr_inputs(&r, in, 4, F, vin, on); /* 4 channels: 5-6 and 8 aren't there */
    int past = on[0] && !on[1] && !on[3];
    mcr_inputs(&r, in, 5, F, vin, on); /* 5 channels: 5-6 reads 5 alone */
    past &= on[1] && vin[1][0] == 5.f;
    mcr_inputs(&r, NULL, 0, F, vin, on);
    past &= !on[0] && !on[1] && !on[3];
    int names = !strcmp(mcr_src_name(MCR_SRC_PAIR1 + 3), "IN 7-8") && !strcmp(mcr_src_name(MCR_SRC_MONO1), "IN 1") &&
                !strcmp(mcr_src_name(MCR_SRC_VOICE1 + 3), "PERC") && mcr_src_present(MCR_SRC_PAIR1 + 1, 4) &&
                !mcr_src_present(MCR_SRC_PAIR1 + 2, 4) && mcr_src_present(MCR_SRC_OFF, 0) &&
                mcr_src_present(MCR_SRC_VOICE1, 0) && MCR_NSRC == NINSRC && MCR_SRC_VOICE1 == INSRC_VOICE &&
                MCR_NLANE == NLANE && MCR_LANE_VERB == NV;
    printf("routing in: MIX ONLY the chosen pair %d; per voice, mono and pair inputs %d, past in_ch silent %d, names %d\n",
           ok_in, ok_in, past, names);

    /* the inputs handed over: the first at once, the next once the audio thread has taken the last */
    McRoute a, b;
    mcr_build(&a, 1, msrc, 0, 0);
    mcr_build(&b, 0, src, 1, 1);
    mcr_publish(&a);
    int handed = mcr_acquire()->per_voice == 1;
    handed &= mcr_publish(&b) && mcr_acquire()->per_voice == 0 && mcr_acquire()->in_pair == 1;
    handed &= mcr_publish(&a); /* taken: the other slot is free */
    int held = !mcr_publish(&b); /* not taken yet: wait */
    handed &= mcr_acquire()->per_voice == 1 && mcr_publish(&b) && mcr_acquire()->per_voice == 0;
    /* the routing handed over: a change dips the sound to silence and back */
    UarFollow fol = {0};
    float g0, g1;
    uar_page_apply(&mcr_page, MCR_P_MIX);
    mcr_routing_publish();
    uar_follow(&fol, &mcr_box, 256, RATE, &g0, &g1);
    uar_page_apply(&mcr_page, MCR_P_STEMS);
    mcr_routing_publish();
    float lo = 1.f;
    for (int k = 0; k < 8; k++) {
        uar_follow(&fol, &mcr_box, 256, RATE, &g0, &g1);
        lo = fminf(lo, fminf(g0, g1));
    }
    handed &= lo == 0.f && g1 == 1.f && fol.cur.l[0].out == mcr_routing.l[0].out;

    /* routing.txt: kept and read back; the first one (multichannel=, leave_mix=) read into a preset and written
     * as the page's; no file, MIX ONLY */
    char path[512];
    snprintf(path, sizeof path, "%s/routing.txt", outdir);
    FILE *f = fopen(path, "w");
    fprintf(f, "multichannel=1\nleave_mix=1\n");
    fclose(f);
    int file = mcr_load(path) && uar_page_which(&mcr_page) == MCR_P_STEMS_ONLY;
    mcr_default(&mcr_routing);
    file &= mcr_load(path) && uar_page_which(&mcr_page) == MCR_P_STEMS_ONLY; /* (now brickio's) */
    f = fopen(path, "w");
    fprintf(f, "multichannel=1\nleave_mix=0\n");
    fclose(f);
    file &= mcr_load(path) && uar_page_which(&mcr_page) == MCR_P_STEMS;
    uar_page_apply(&mcr_page, MCR_P_MIX);
    mcr_routing.l[1].out = UAR_OUT_PAIR + 2, mcr_routing.l[1].keep = 0; /* KICK alone on 5-6 */
    file &= mcr_save(path) && mcr_load(path) && mcr_routing.l[1].out == UAR_OUT_PAIR + 2 && !mcr_routing.l[1].keep &&
            uar_page_which(&mcr_page) < 0;
    snprintf(path, sizeof path, "%s/no-such-routing.txt", outdir);
    file &= !mcr_load(path) && uar_page_which(&mcr_page) == MCR_P_MIX;
    printf("routing hand-over: inputs handed over %d, held while in use %d; routing.txt %d\n", handed, held, file);
    return two && ok_off && ok_lay && ok_past && leave && ok_in && past && names && handed && held && file;
}

static void page_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void page_text(int x, int y, const char *t, unsigned rgb, void *ud) { (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL); }

/* the engine with MULTICHANNEL: each FM voice's own modulator, the voices alone on their lanes */
static void hits_mc(int v1, int v2, const float *const vin[NV], const int on[NV], float *o, float *lanes, unsigned leave)
{
    static float quiet[2 * RATE];
    engine_set_playing(0);
    for (int i = 0; i < 4; i++)
        engine_render_io(NULL, quiet, RATE);
    engine_audition(v1);
    if (v2 >= 0)
        engine_audition(v2);
    engine_render_mc(NULL, vin, on, o, lanes, leave, 0, IN_FR);
}
static double lane_energy(const float *lanes, int l)
{
    double e = 0;
    for (int i = 0; i < IN_FR; i++)
        e += (double)lanes[i * NLANE + l] * lanes[i * NLANE + l];
    return e;
}
static int test_multichannel(const char *out)
{
    char path[512];
    static float in[2 * IN_FR], mono[IN_FR], ref[2 * IN_FR], got[2 * IN_FR], lanes[NLANE * IN_FR], lref[NLANE * IN_FR];
    for (int i = 0; i < IN_FR; i++) {
        in[2 * i] = in[2 * i + 1] = 0.5f * sinf(6.2831853f * 330.f * i / RATE);
        mono[i] = 0.5f * (in[2 * i] + in[2 * i + 1]);
    }
    const float *vin[NV] = {mono, mono, mono, mono, mono};
    int none[NV] = {0}, kick[NV] = {0}, snare[NV] = {0};
    kick[V_KICK] = 1, snare[V_SNARE] = 1;
    song_default();
    for (int v = 0; v < NV; v++)
        song.param[v][P_NOISE] = 0, song.send[v] = 0;
    /* no input: the mix is engine_render_io's, sample for sample, lanes or not */
    kick_with_input(NULL, ref);
    hits_mc(V_KICK, -1, vin, none, got, NULL, 0);
    int same = !memcmp(ref, got, sizeof ref);
    hits_mc(V_KICK, -1, vin, none, got, lanes, 0);
    same &= !memcmp(ref, got, sizeof ref);
    /* the kick's lane carries the kick, the others nothing (only the kick sounds, no reverb send) */
    int lane_ok = lane_energy(lanes, V_KICK) > 1.0 && lane_energy(lanes, V_SUB) == 0 && lane_energy(lanes, V_SNARE) == 0 &&
                  lane_energy(lanes, V_PERC) == 0 && lane_energy(lanes, V_HAT) == 0 && lane_energy(lanes, NV) == 0;
    /* out of the mix: the kick only on its lane */
    memcpy(lref, lanes, sizeof lanes);
    hits_mc(V_KICK, -1, vin, none, got, lanes, 1u << V_KICK);
    double mixe = 0;
    for (int i = 0; i < 2 * IN_FR; i++)
        mixe += (double)got[i] * got[i];
    int left = mixe < 1e-6 && !memcmp(lref, lanes, sizeof lanes);
    /* the reverb's return on its own lane (the reverb isn't twice the same: its state carries on) */
    song.send[V_KICK] = 60;
    hits_mc(V_KICK, -1, vin, none, ref, NULL, 0);
    hits_mc(V_KICK, -1, vin, none, got, lanes, 0);
    int verb = lane_energy(lanes, NV) > 0.01;
    song.send[V_KICK] = 0;
    /* the kick's own input: as ROUTE KICK did with the same signal (its own target and depth as TARGET and
     * DEPTH), for every target, RATIO and FEEDBACK too; the snare's: the kick untouched */
    int as_route = 1;
    for (int t = 0; t < NINTARGET; t++) {
        song.in_target = song.in_vtarget[V_KICK] = t;
        song.in_depth = song.in_vdepth[V_KICK] = 60;
        song.in_route = IN_KICK;
        kick_with_input(in, ref);
        song.in_route = IN_OFF;
        hits_mc(V_KICK, -1, vin, kick, got, NULL, 0);
        as_route &= !memcmp(ref, got, sizeof ref);
    }
    song.in_target = song.in_vtarget[V_KICK] = INT_CARRIER;
    kick_with_input(NULL, ref);
    hits_mc(V_KICK, -1, vin, snare, got, NULL, 0);
    int other = !memcmp(ref, got, sizeof ref);
    /* voice-to-voice FM: the snare modulated by the kick changes the snare; with the kick silent, nothing */
    song.in_vtarget[V_SNARE] = INT_CARRIER, song.in_vdepth[V_SNARE] = 80;
    hits_mc(V_KICK, V_SNARE, vin, none, got, lref, 0);
    song.in_src[V_SNARE] = INSRC_VOICE + V_KICK;
    hits_mc(V_KICK, V_SNARE, vin, none, got, lanes, 0);
    double d = 0;
    for (int i = 0; i < IN_FR; i++)
        d += fabs(lanes[i * NLANE + V_SNARE] - lref[i * NLANE + V_SNARE]);
    int xfm = d > 1.0;
    for (int i = 0; i < IN_FR; i++) /* (the kick itself untouched) */
        xfm &= lanes[i * NLANE + V_KICK] == lref[i * NLANE + V_KICK];
    hits_mc(V_SNARE, -1, vin, none, got, lanes, 0);
    song.in_src[V_SNARE] = 0;
    hits_mc(V_SNARE, -1, vin, none, ref, lref, 0);
    int silent_mod = !memcmp(ref, got, sizeof ref);
    printf("multichannel engine: no input the same sound %d, the kick on its own lane %d, out of the mix %d, the reverb "
           "on its own %d, the kick's input as ROUTE KICK %d, the snare's leaves the kick %d, the kick into the snare %d, "
           "a silent one nothing %d\n",
           same, lane_ok, left, verb, as_route, other, xfm, silent_mod);

    /* MONO + CLOCK: with the clock on its own lane (out 8 there) the mix stays stereo; without, as before */
    song_default();
    song.out_mode = OUT_MONO_CLOCK, song.clk_side = 0;
    static float clk_lanes[NLANE * 4800], clk_mix[2 * 4800];
    engine_set_position(0.0);
    engine_set_playing(1);
    int pulses = 0, r_clockish = 1, r_free = 0;
    for (int b = 0; b < 20; b++) {
        engine_render_mc(NULL, vin, none, clk_mix, clk_lanes, 0, 1, 4800);
        for (int i = 0; i < 4800; i++) {
            pulses += clk_lanes[i * NLANE + NV] > 0.9f;
            r_free |= clk_mix[2 * i + 1] != 0.f && fabsf(clk_mix[2 * i + 1] - 0.95f * 32000.f / 32768.f) > 1e-4f;
        }
    }
    int pulses_old = 0;
    for (int b = 0; b < 20; b++) {
        engine_render_mc(NULL, vin, none, clk_mix, clk_lanes, 0, 0, 4800);
        for (int i = 0; i < 4800; i++) {
            float r = clk_mix[2 * i + 1];
            pulses_old += r > 0.9f;
            r_clockish &= r == 0.f || fabsf(r - 0.95f * 32000.f / 32768.f) < 1e-4f;
        }
    }
    engine_set_playing(0);
    int clock = pulses > 0 && r_free && pulses_old > 0 && r_clockish && engine_mono_clock();
    printf("multichannel clock: on out 8 %d pulses, the mix stereo %d; without out 8 on the mix's side as before %d (%d)\n",
           pulses > 0, r_free, pulses_old > 0 && r_clockish, clock);

    /* saved with the song; a v0.0.12 save (no per-voice modulators) loads with them off */
    song_default();
    song.in_src[V_SUB] = MCR_SRC_PAIR1 + 1, song.in_src[V_PERC] = INSRC_VOICE + V_KICK;
    song.in_vtarget[V_PERC] = INT_RATIO, song.in_vdepth[V_PERC] = 85;
    snprintf(path, sizeof path, "%s/multichannel.sav", out);
    song_save(path);
    song_default();
    int kept = song_load(path) && song.in_src[V_SUB] == MCR_SRC_PAIR1 + 1 && song.in_src[V_PERC] == INSRC_VOICE + V_KICK &&
               song.in_vtarget[V_PERC] == INT_RATIO && song.in_vdepth[V_PERC] == 85 && song.in_src[V_KICK] == 0;
    song_default();
    song.magic = 0x4849350bu;
    song.in_route = IN_SNARE;
    snprintf(path, sizeof path, "%s/v12.sav", out);
    FILE *sf = fopen(path, "wb");
    write_old_song(sf, NFMX, SONG_V11_SIZE);
    fclose(sf);
    song.in_src[V_KICK] = 3;
    int old = song_load(path) && song.in_route == IN_SNARE && !song.in_src[V_KICK] && song.in_vdepth[V_KICK] == 40 &&
              song.in_vtarget[V_KICK] == INT_CARRIER;

    /* the rows: a lane on an output of its own puts a row for each FM voice in INPUT TO's place */
    song_default();
    mcr_default(&mcr_routing);
    int nr;
    const UapRow *ir = ui_input_rows(&nr);
    char v[80];
    ir[4].value(v, sizeof v, ir[4].ud);
    int rows = nr == 7 && !strcmp(ir[4].label, "ROUTING") && !strncmp(v, "MIX ONLY", 8);
    ir[4].adjust(+1, ir[4].ud);
    ir = ui_input_rows(&nr);
    rows &= uar_page_which(&mcr_page) == MCR_P_STEMS && nr == 7 && !strcmp(ir[0].label, "SUB") && !strcmp(ir[3].label, "PERC") &&
            !strcmp(ir[4].label, "INPUT GAIN") && !strcmp(ir[5].label, "ROUTING") && !strcmp(ir[6].label, "RECORD");
    ir[1].press(ir[1].ud);      /* KICK: OFF -> IN 1-2 */
    ir[0].adjust(-1, ir[0].ud); /* SUB: OFF -> PERC (the last) */
    for (int i = 0; i < 5; i++)
        ir[2].adjust(-1, ir[2].ud); /* SNARE: OFF -> back past the voices to IN 7-8 */
    ir[1].value(v, sizeof v, ir[1].ud);
    rows &= !strcmp(v, "[IN 1-2] > CARRIER 40");
    ir[1].press(ir[1].ud), ir[1].adjust(+1, ir[1].ud); /* KICK: on to the target, CARRIER -> MODULATOR */
    ir[1].press(ir[1].ud), ir[1].adjust(+1, ir[1].ud); /* and the depth, 40 -> 45 */
    rows &= song.in_src[V_KICK] == MCR_SRC_PAIR1 && song.in_src[V_SUB] == INSRC_VOICE + 3 &&
            song.in_src[V_SNARE] == MCR_SRC_PAIR1 + 3 && song.in_vtarget[V_KICK] == INT_MODULATOR && song.in_vdepth[V_KICK] == 45;
    ui_set_channels(2, 2);
    ir[2].value(v, sizeof v, ir[2].ud);
    rows &= !strcmp(v, "IN 7-8: NOT HERE > CARRIER [40]");
    ir[0].value(v, sizeof v, ir[0].ud);
    rows &= !strcmp(v, "FM FROM PERC > CARRIER [40]");
    ir[1].value(v, sizeof v, ir[1].ud);
    rows &= !strcmp(v, "IN 1-2 > MODULATOR [45]");
    ir[3].adjust(+1, ir[3].ud); /* PERC, OFF: left / right change its source, wherever the brackets were */
    ir[3].value(v, sizeof v, ir[3].ud);
    rows &= !strcmp(v, "[IN 1] > CARRIER 40");
    ui_set_channels(8, 8);
    ir[2].value(v, sizeof v, ir[2].ud);
    rows &= !strcmp(v, "[IN 7-8] > CARRIER 40");
    uap_opened = -1;
    ir[5].press(ir[5].ud); /* A: the pop-up closes, the page opens */
    rows &= uap_opened == 0 && uar_page_is_open(&mcr_page);
    { /* the page as main_trimui.c's pop_draw draws it: STEMS, the reverb's output the clock in MONO + CLOCK */
        static uint32_t pfb[SCREEN_W * SCREEN_H];
        const UapDraw d = {page_fill, page_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL) + 4, 0,
                           0x161622, 0x8c64ff, 0x8c64ff, 0xe8e8f2, 0x8686a4, 0x393060, 0x3cdc78, 0xff3c50, NULL};
        gfx_target(pfb);
        ui_draw(pfb);
        gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
        uar_page_draw(&mcr_page, &d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
        char path[512];
        snprintf(path, sizeof path, "%s/routing.ppm", out);
        write_ppm(path, pfb);
    }
    uar_page_button(&mcr_page, UAP_B);
    rows &= !uar_page_is_open(&mcr_page);
    ir[5].adjust(-1, ir[5].ud);
    ir = ui_input_rows(&nr);
    rows &= uar_page_which(&mcr_page) == MCR_P_MIX && nr == 7 && !strcmp(ir[0].label, "INPUT TO");
    ui_set_channels(2, 2);
    song_default();
    printf("multichannel saved: kept %d, a v0.0.12 save loads with them off %d; routing rows %d\n", kept, old, rows);
    return test_routing(out) && same && lane_ok && left && verb && as_route && other && xfm && silent_mod && clock && kept &&
           old && rows;
}

static void test_audio_input(const char *out, uint32_t *fb)
{
    (void)fb;
    char path[512];
    static float in[2 * IN_FR], ref[2 * IN_FR], got[2 * IN_FR];
    for (int i = 0; i < IN_FR; i++) /* 330 Hz at half scale */
        in[2 * i] = in[2 * i + 1] = 0.5f * sinf(6.2831853f * 330.f * i / RATE);
    song_default();
    for (int v = 0; v < NV; v++)
        song.param[v][P_NOISE] = 0, song.send[v] = 0;
    kick_with_input(NULL, ref);
    kick_with_input(NULL, got);
    int twice = !memcmp(ref, got, sizeof ref); /* the test's own footing */
    /* the input open, but going nowhere: the same sound, sample for sample */
    song.in_route = IN_OFF;
    kick_with_input(in, got);
    int same_off = !memcmp(ref, got, sizeof ref);
    float meter = live.in_meter;
    /* routed elsewhere: the kick doesn't hear it */
    song.in_route = IN_SNARE;
    kick_with_input(in, got);
    int same_other = !memcmp(ref, got, sizeof ref);
    printf("audio input: a kick twice the same %d; input off -> the same sound %d, routed to the snare -> the kick the "
           "same %d; meter %.2f (want 0.5)\n",
           twice, same_off, same_other, meter);
    /* each target changes the kick; deeper changes it more */
    int all_ok = twice && same_off && same_other && meter > 0.45f && meter < 0.55f;
    for (int t = 0; t < NINTARGET; t++) {
        song.in_target = t;
        double d[2];
        for (int k = 0; k < 2; k++) {
            song.in_route = k ? IN_ALL : IN_KICK;
            song.in_depth = k ? 80 : 25;
            kick_with_input(in, got);
            d[k] = rms_diff(ref, got, IN_FR);
        }
        int ok = d[0] > 1e-3 && d[1] > d[0];
        all_ok &= ok;
        printf("audio input %s: kick changed by %.4f at depth 25, %.4f at 80 (%d)\n", in_target_name(t), d[0], d[1], ok);
    }
    /* the gain: -24 dB on the meter */
    song.in_gain = -24;
    song.in_route = IN_OFF;
    kick_with_input(in, got);
    float m24 = live.in_meter;
    int gain_ok = m24 > 0.5f * 0.06f && m24 < 0.5f * 0.066f;
    printf("audio input gain -24 dB: meter %.4f (want 0.0315: %d)\n", m24, gain_ok);
    all_ok &= gain_ok;
    song.in_gain = 0;

    /* a beat with a 110 Hz saw into every FM voice's carrier, to listen to */
    song_default();
    song.in_route = IN_ALL;
    song.in_target = INT_CARRIER;
    song.in_depth = 45;
    int n = RATE * 4;
    float *inb = malloc(sizeof(float) * 2 * (size_t)n), *ob = malloc(sizeof(float) * 2 * (size_t)n);
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (size_t)n);
    for (int i = 0; i < n; i++)
        inb[2 * i] = inb[2 * i + 1] = 0.4f * (2.f * fmodf(110.f * i / RATE, 1.f) - 1.f);
    engine_set_playing(1);
    for (int i = 0; i < n; i += 256)
        engine_render_io(inb + 2 * i, ob + 2 * i, n - i < 256 ? n - i : 256);
    engine_set_playing(0);
    for (int i = 0; i < 2 * n; i++)
        pcm[i] = (int16_t)(ob[i] * 32767.f);
    snprintf(path, sizeof path, "%s/input_fm.wav", out);
    write_wav(path, pcm, n);
    free(inb), free(ob), free(pcm);

    /* the settings are saved with the song; a v0.0.11 save gets them off */
    song_default();
    song.in_route = IN_PERC, song.in_target = INT_PITCH, song.in_depth = 77, song.in_gain = -6;
    snprintf(path, sizeof path, "%s/input.sav", out);
    song_save(path);
    song_default();
    int ok = song_load(path);
    int kept = ok && song.in_route == IN_PERC && song.in_target == INT_PITCH && song.in_depth == 77 && song.in_gain == -6;
    song_default();
    song.magic = 0x4849350au;
    song.in_route = IN_ALL; /* past the v0.0.11 layout: not written */
    snprintf(path, sizeof path, "%s/v11.sav", out);
    FILE *sf = fopen(path, "wb");
    write_old_song(sf, NFMX, SONG_V10_SIZE);
    fclose(sf);
    song.in_route = IN_KICK;
    ok = song_load(path);
    int old = ok && song.in_route == IN_OFF && song.in_depth == 40;
    printf("audio input saved: kept %d, a v0.0.11 save loads with it off %d\n", kept, old);
    all_ok &= kept && old;

    /* brickio's pop-up: R2 + SELECT opens and closes it on any page (without
     * brickio it only says so); the punch-in FX let go while it is up; the
     * input's rows (its app rows) change the input, A on INPUT TO off / every FM voice */
    song_default();
    ui_set_page(PAGE_FX);
    int sweep = song.sweep_rate;
    Cell c0 = song.cell[0][0];
    ui_button(BTN_R2, 1);
    press(BTN_SELECT); /* no pop-up set: nothing opens, nothing changes */
    int sdl_ok = !fake_toggles && song.sweep_rate == sweep;
    ui_set_audio_popup(fake_toggle, fake_is_open);
    press(BTN_SELECT);
    int opened = fake_open && fake_toggles == 1;
    ui_button(BTN_UP, 1); /* R2 + up would punch in FX slot 1: not while the pop-up is up */
    int let_go = !live.fx_held[0];
    ui_button(BTN_UP, 0);
    press(BTN_SELECT);
    ui_button(BTN_R2, 0);
    int closed = !fake_open && fake_toggles == 2 && song.sweep_rate == sweep && !memcmp(&c0, &song.cell[0][0], sizeof c0);
    int nr;
    const UapRow *ir = ui_input_rows(&nr); /* INPUT TO, MODULATES, DEPTH, INPUT GAIN, ROUTING, RECORD */
    ir[0].adjust(+1, ir[0].ud); /* INPUT TO: OFF -> ALL FM */
    ir[1].adjust(+1, ir[1].ud); /* MODULATES: CARRIER -> MODULATOR */
    ir[2].adjust(+1, ir[2].ud), ir[2].adjust(+1, ir[2].ud); /* DEPTH 40 -> 50 */
    int routed = nr == 7 && !strcmp(ir[4].label, "ROUTING") && song.in_route == IN_ALL &&
                 song.in_target == INT_MODULATOR && song.in_depth == 50;
    ir[0].press(ir[0].ud);
    int off = song.in_route == IN_OFF;
    ir[0].press(ir[0].ud);
    routed &= off && song.in_route == IN_ALL;
    live.in_meter = 0.5f;
    ui_tick(10);
    char v[64];
    ir[3].value(v, sizeof v, ir[3].ud);
    int level = !strcmp(v, "+0 DB   LEVEL -6 DB");
    ir[0].value(v, sizeof v, ir[0].ud);
    level &= !strcmp(v, in_route_name(IN_ALL));
    printf("audio page: brickio's pop-up, R2+SELECT opens it %d, closes it %d, punch-in let go %d, without brickio "
           "nothing %d, input rows %d, level shown %d\n",
           opened, closed, let_go, sdl_ok, routed, level);
    all_ok &= opened && closed && let_go && sdl_ok && routed && level;
    ui_set_audio_popup(NULL, NULL);
    live.in_meter = 0.f;
    song_default();
    all_ok &= test_multichannel(out);
    printf("audio input, all: %d\n", all_ok);
}

/* ---- PLAY's sketched flower: its file whole or not taken, both flowers on the page, the choice kept */
static void test_flower(const char *out, const char *samples)
{
    static uint32_t fb[2][SCREEN_W * SCREEN_H];
    char path[512], line[160], v[64];
    int nr, ok, same = 1, kept, off = !sketch_ready() && !sketch_load("/none");
    snprintf(path, sizeof path, "%s/../sketch.art", samples);
    if (!sketch_load(path)) {
        printf("sketch flower: no sketch.art here, the lotus stays %d (want 1: 1)\n", off);
        return;
    }
    const UapRow *row = ui_input_rows(&nr) + nr - 2;
    song_default(), ui_play_load("4"), ui_set_page(PAGE_PLAY), engine_set_playing(1);
    static int16_t a[2 * (RATE / 60)];
    for (int q = 0; q < 2; q++) {
        for (int i = 0; i < 300; i++)
            engine_render(a, RATE / 60), ui_tick(16), ui_draw(fb[q]);
        snprintf(path, sizeof path, "%s/play_%s.ppm", out, q ? "lotus" : "sketch"), write_ppm(path, fb[q]);
        if (!q)
            row->value(v, sizeof v, row->ud), ok = !strncmp(v, "SKETCH  ", 8), row->press(row->ud), row->press(row->ud);
    }
    for (int i = 60 * SCREEN_W; i < 340 * SCREEN_W && same; i++)
        same = fb[0][i] == fb[1][i];
    ui_play_save(line, sizeof line), ui_play_load("4"), row->value(v, sizeof v, row->ud), ok &= !strncmp(v, "SKETCH  ", 8);
    ui_play_load(line), row->value(v, sizeof v, row->ud), kept = !strcmp(v, "LOTUS") && !strcmp(row->label, "FLOWER");
    engine_set_playing(0), ui_play_load("4");
    printf("sketch flower: without its file the lotus %d, with it the sketch %d and the lotus still 1 row away %d, kept %d (want 1: %d)\n", off, ok,
           !same, kept, off && ok && !same && kept);
}

/* ---- the FM extras: ALGO, RATIO2, the waveforms, M.DEC, MICRO, CLICK; the ready-made sounds */
static void hit_of(int v, float *o, int n)
{
    static float quiet[2 * RATE];
    engine_set_playing(0);
    for (int i = 0; i < 6; i++)
        engine_render_io(NULL, quiet, RATE);
    engine_audition(v);
    engine_render_io(NULL, o, n);
}

static void test_fm(const char *out)
{
    enum { N = RATE / 2 };
    static float snd[NFM][NSOUND][2 * N], a[2 * N], b[2 * N];
    int heard = 1, differ = 1, first = 1, sane = 1, shapes = 1;
    song_default();
    Song d = song;
    for (int v = 0; v < NFM; v++) {
        song = d;
        fm_sound_load(v, 0);
        first &= !memcmp(song.param, d.param, sizeof d.param) && !memcmp(song.fm_x, d.fm_x, sizeof d.fm_x);
        for (int i = 0; i < NSOUND; i++) {
            song = d;
            song.pan[v] = 0;
            fm_sound_load(v, i);
            for (int p = 0; p < nparam(v); p++)
                sane &= *param_ptr(v, p) >= param_def(v, p)->min && *param_ptr(v, p) <= param_max(v, p);
            hit_of(v, snd[v][i], N);
            float pk = 0.f;
            for (int k = 0; k < 2 * N; k++)
                pk = fmaxf(pk, fabsf(snd[v][i][k]));
            if (!(pk > 0.1f && pk < 1.01f))
                printf("  %s %s: peak %.2f\n", voice_names[v], fm_sound_name(v, i), pk), heard = 0;
            for (int j = 0; j < i; j++)
                if (rms_diff(snd[v][i], snd[v][j], N) < 0.01)
                    printf("  %s %s is close to %s\n", voice_names[v], fm_sound_name(v, i), fm_sound_name(v, j)), differ = 0;
        }
    }
    /* every ALGO with every pair of waveforms at the ends of the settings: finite, in range, and it dies away */
    for (int g = 0; g < NALGO; g++)
        for (int w = 0; w < NWAVE * NWAVE; w++) {
            song = d;
            int *P = song.param[V_PERC], *X = song.fm_x[V_PERC];
            P[P_INDEX] = P[P_FEEDBK] = 100, P[P_RATIO] = 12, P[P_DECAY] = 20;
            X[FX_ALGO] = g, X[FX_CWAVE] = w % NWAVE, X[FX_MWAVE] = w / NWAVE, X[FX_RATIO2] = 21, X[FX_MDEC] = 50;
            hit_of(V_PERC, a, N);
            for (int k = 0; k < 2 * N; k++)
                sane &= fabsf(a[k]) < 1.01f; /* (false for a NaN) */
            sane &= fabsf(a[2 * N - 2]) < 1e-3f;
        }
    /* each ALGO, waveform, M.DEC, MICRO and CLICK changes the sound. With no GLITCH, MICRO x4 strikes four grains
     * a 16th, evenly (the level jumps up as each starts); with it, not evenly */
    song = d;
    hit_of(V_KICK, a, N);
    static const int set[][2] = {{FX_ALGO, 1}, {FX_ALGO, 2}, {FX_ALGO, 3}, {FX_ALGO, 4}, {FX_ALGO, 5}, {FX_ALGO, 6}, {FX_ALGO, 7}, {FX_ALGO, 8}, {FX_ALGO, 9},
                                 {FX_CWAVE, 1}, {FX_CWAVE, 7}, {FX_MWAVE, 6}, {FX_MDEC, -50}, {FX_MDEC, 50}, {FX_MICRO, 3}, {FX_CLICK, 60}, {FX_SNAP, 60}};
    for (size_t k = 0; k < sizeof set / sizeof *set; k++) {
        song = d;
        song.fm_x[V_KICK][FX_RATIO2] = 12;
        song.fm_x[V_KICK][set[k][0]] = set[k][1];
        hit_of(V_KICK, b, N);
        shapes &= rms_diff(a, b, N) > 0.003;
    }
    int micro = 1;
    for (int wild = 0; wild < 2; wild++) {
        song = d;
        song.param[V_PERC][P_DECAY] = 90, song.param[V_PERC][P_GLITCH] = wild ? 100 : 0;
        song.param[V_PERC][P_FEEDBK] = song.param[V_PERC][P_INDEX] = song.param[V_PERC][P_SWEEP] = 0;
        song.fm_x[V_PERC][FX_MICRO] = 3;
        hit_of(V_PERC, b, N);
        int step = (int)(RATE * 15.f / song.bpm / 4.f), even = 1; /* a grain's first 2 ms against the 2 ms before it */
        for (int g = 2; g < 12; g++) { /* (the hit itself, before the first, does not fade) */
            float before = 0.f, after = 0.f;
            for (int i = 0; i < 2 * 96; i++) {
                before = fmaxf(before, fabsf(b[2 * (g * step - 100) + i]));
                after = fmaxf(after, fabsf(b[2 * (g * step + 14) + i]));
            }
            even &= after > 2.f * before;
        }
        micro &= even == !wild;
    }
    /* the grains come out of the FM core: on the grid, each is a sound of its own, not the last one again */
    song = d;
    song.param[V_PERC][P_DECAY] = 95, song.param[V_PERC][P_GLITCH] = song.param[V_PERC][P_NOISE] = 0;
    song.param[V_PERC][P_INDEX] = 40, song.fm_x[V_PERC][FX_MICRO] = 3;
    hit_of(V_PERC, b, N);
    double like = 0.;
    int step = (int)(RATE * 15.f / song.bpm / 4.f);
    for (int g = 3; g < 11; g++) {
        double xy = 0., xx = 1e-12, yy = 1e-12;
        for (int i = 2; i < step - 200; i++) { /* (differences twice over: the texture, not the note they share) */
            const float *p = b + 2 * (g * step + 60 + i), *q = p + 2 * step;
            double x = p[0] - 2.f * p[-2] + p[-4], y = q[0] - 2.f * q[-2] + q[-4];
            xy += x * y, xx += x * x, yy += y * y;
        }
        like += fabs(xy) / sqrt(xx * yy) / 8.;
    }
    int alive = like < 0.6;
    printf("  grains: one is %.2f like the next (1 the same)\n", like);
    /* SUB stays whole under its grains: with nothing to brighten, MICRO changes nothing */
    song = d;
    song.param[V_SUB][P_INDEX] = song.param[V_SUB][P_FEEDBK] = 0;
    hit_of(V_SUB, a, N);
    song.fm_x[V_SUB][FX_MICRO] = 4;
    hit_of(V_SUB, b, N);
    int whole = rms_diff(a, b, N) < 0.001;
    /* the plain FM of the original is there: two sounds a voice with every extra off, whatever was loaded before */
    int pure = 1;
    for (int v = 0; v < NFM; v++) {
        int n = 0;
        for (int i = 0; i < NSOUND; i++) {
            fm_sound_load(v, NSOUND - 1 - (i + 1) % NSOUND);
            fm_sound_load(v, i);
            int any = 0;
            for (int k = 0; k < NFMX; k++)
                any |= song.fm_x[v][k];
            n += !any;
            pure &= i > 0 || !any;
        }
        pure &= n >= 2;
    }
    /* a kit keeps them */
    song = d;
    song.fm_x[V_SNARE][FX_ALGO] = ALG_METAL;
    kit_save(3);
    song.fm_x[V_SNARE][FX_ALGO] = 0;
    kit_load(3);
    int kit = song.fm_x[V_SNARE][FX_ALGO] == ALG_METAL;
    printf("fm sounds: %d a voice, the first HI5's own %d, all heard %d, all different %d; every ALGO and waveform stays "
           "sane %d, each changes the sound %d, MICRO on the grid and off it %d, SUB whole under it %d, each grain its own %d, plain FM there %d, kits keep them %d (want 1: %d)\n",
           NSOUND, first, heard, differ, sane, shapes, micro, whole, alive, pure, kit,
           first && heard && differ && sane && shapes && micro && whole && alive && pure && kit);

    /* to listen to: every sound, one after the other */
    int gap = N, n = NFM * NSOUND * gap;
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (size_t)n);
    for (int v = 0; v < NFM; v++)
        for (int i = 0; i < NSOUND; i++)
            for (int k = 0; k < 2 * gap; k++)
                pcm[2 * gap * (v * NSOUND + i) + k] = (int16_t)(32767.f * fmaxf(-1.f, fminf(1.f, snd[v][i][k])));
    char path[512];
    snprintf(path, sizeof path, "%s/fm_sounds.wav", out);
    write_wav(path, pcm, n);
    free(pcm);
    song_default();
}

/* ---- the step sequencer: a lane switched, edited in the pop-up, its locks, the slots and the saves */
/* n steps played from the top, voice v's hits (bits) in *m, its rows' counts in cnt */
static void play_steps(int v, int n, uint64_t *m, uint32_t *cnt)
{
    static float o[2 * RATE];
    int sp = (int)(RATE * 15.f / song.bpm); /* 120 BPM: 6000 */
    uint32_t was[NROW], c0[NROW];
    for (int r = 0; r < NROW; r++)
        was[r] = c0[r] = live.row_count[v][r];
    *m = 0;
    engine_set_playing(0);
    engine_set_playing(1);
    for (int i = 0; i < n; i++) {
        engine_render_io(NULL, o, i ? sp : sp - 100); /* (each step begins 100 frames into its block) */
        if (live.row_count[v][ROW_HIT] != was[ROW_HIT] && i < 64)
            *m |= 1ull << i;
        was[ROW_HIT] = live.row_count[v][ROW_HIT];
    }
    engine_set_playing(0);
    for (int r = 0; r < NROW && cnt; r++)
        cnt[r] = live.row_count[v][r] - c0[r];
}

static void steps_default(void)
{
    song_default();
    song.bpm = 120.f;
    for (int v = 0; v < NV; v++)
        song.param[v][P_GLITCH] = 0; /* (a glitch's own ratchets are by chance) */
    ui_set_page(PAGE_PATTERN);
}

static void test_steps(const char *out, uint32_t *fb)
{
    char path[512];
    uint64_t m, e;
    uint32_t ce[NROW], cs[NROW];
    /* every voice switched: the same hits, stutters and glitches; back, as many hits */
    int same = 1, back = 1;
    for (int v = 0; v < NV; v++) {
        steps_default();
        song.cell[v][ROW_HIT].rot = 3, song.cell[v][ROW_STUT].rot = 2;
        Cell was[NROW];
        memcpy(was, song.cell[v], sizeof was);
        play_steps(v, 64, &e, ce);
        lane_set_steps(v, 1);
        play_steps(v, 64, &m, cs);
        same &= m == e && !memcmp(ce, cs, sizeof ce) && m;
        lane_set_steps(v, 0);
        for (int r = 0; r < NROW; r++)
            back &= !was[r].on || (song.cell[v][r].on && song.cell[v][r].hits == was[r].hits);
    }
    /* the pop-up: B + START opens it, the hit B took given back; A switches; the steps set, the length, B closes */
    steps_default();
    Song was = song;
    ui_button(BTN_B, 1), press(BTN_START), ui_button(BTN_B, 0);
    int pop = !memcmp(&was, &song, sizeof song) && !live.playing;
    /* the lane is the PATTERN page's cursor's: whichever one it is, it's the one switched */
    press(BTN_A);
    int v = 0;
    while (v < NV - 1 && !song.st.seq[v])
        v++;
    pop &= song.st.seq[v];
    press(BTN_DOWN), press(BTN_DOWN), press(BTN_DOWN); /* past RATE and COMP, HIT */
    uint32_t m0 = song.st.mask[v][ROW_HIT];
    int len = song.cell[v][ROW_HIT].steps;
    press(BTN_RIGHT), press(BTN_A);
    int edit = song.st.mask[v][ROW_HIT] == (m0 ^ 2u);
    press(BTN_X);
    edit &= song.cell[v][ROW_HIT].steps == len + 1;
    press(BTN_Y);
    edit &= song.cell[v][ROW_HIT].steps == len;
    press(BTN_LEFT), press(BTN_A), press(BTN_A); /* step 1 off and on */
    edit &= song.st.mask[v][ROW_HIT] == (m0 ^ 2u);

    /* locks through the pop-up: PITCH +2 on step 1, copied onto step 3 */
    song.st.mask[v][ROW_HIT] |= 1u, cell_step_sync(v, ROW_HIT);
    press(BTN_SELECT), press(BTN_X), press(BTN_X);
    int locks = song.st.lock[v][0].pitch == LOCK_PITCH0 + 2;
    float bpm = song.bpm;
    ui_button(BTN_R2, 1);
    press(BTN_A), press(BTN_RIGHT), ui_button(BTN_R2, 0), press(BTN_RIGHT), press(BTN_RIGHT);
    ui_button(BTN_R2, 1), press(BTN_X), ui_button(BTN_R2, 0);
    locks &= song.st.lock[v][2].pitch == LOCK_PITCH0 + 2 && song.st.mask[v][ROW_HIT] & 4u && song.bpm == bpm;
    press(BTN_A); /* cleared: its locks too */
    locks &= !song.st.lock[v][2].pitch && !(song.st.mask[v][ROW_HIT] & 4u);

    /* tapped in and erased as it plays */
    static float o[2 * RATE];
    song.st.mask[v][ROW_HIT] = 0, song.cell[v][ROW_HIT].steps = 16, cell_step_sync(v, ROW_HIT);
    press(BTN_START);
    engine_render_io(NULL, o, 6000 * 5 + 600); /* just into step 6 */
    press(BTN_R1);
    int tap = live.playing && song.st.mask[v][ROW_HIT] == 1u << 5;
    song.st.mask[v][ROW_HIT] = 0xffff, cell_step_sync(v, ROW_HIT);
    ui_button(BTN_L1, 1);
    for (int i = 0; i < 40; i++)
        engine_render_io(NULL, o, 600), ui_tick(12); /* four steps' worth */
    ui_button(BTN_L1, 0);
    int gone = 0;
    for (int i = 0; i < 16; i++)
        gone += !(song.st.mask[v][ROW_HIT] >> i & 1u);
    tap &= gone >= 4 && gone <= 5;
    press(BTN_START), press(BTN_B); /* stopped, closed */
    Song shut = song;
    press(BTN_RIGHT), press(BTN_LEFT); /* the page has the buttons again: only its cursor moved */
    pop &= !memcmp(&shut, &song, sizeof song);

    /* what the locks do to what plays: a row of 4 steps, all set, no STUT */
    steps_default();
    v = V_KICK;
    lane_set_steps(v, 1);
    song.cell[v][ROW_HIT].steps = 4, song.st.mask[v][ROW_HIT] = 0xf, cell_step_sync(v, ROW_HIT);
    song.st.mask[v][ROW_STUT] = 0, cell_step_sync(v, ROW_STUT);
    StepLock *L = song.st.lock[v];
    L[0].cond = COND_2OF2, L[1].cond = COND_FIRST, L[2].cond = COND_NOTFIRST, L[3].cond = COND_3OF4;
    play_steps(v, 16, &m, NULL);
    /* passes 1-4: step 1 on 2 and 4, step 2 on 1, step 3 on 2 to 4, step 4 on 3 */
    int cond = m == ((1u << 4 | 1u << 12) | 1u << 1 | (1u << 6 | 1u << 10 | 1u << 14) | 1u << 11);
    memset(L, 0, sizeof *L * MAX_STEPS);
    L[0].roll = LOCK_OFF + 2; /* x3 */
    play_steps(v, 16, &m, cs);
    int roll = cs[ROW_STUT] == 12 && m == 0xffff;
    memset(L, 0, sizeof *L * MAX_STEPS);
    for (int i = 0; i < 4; i++)
        L[i].skip = 50;
    int got = 0;
    for (int i = 0; i < 8; i++) {
        play_steps(v, 64, &m, NULL);
        for (int k = 0; k < 64; k++)
            got += (int)(m >> k & 1u);
    }
    int chance = got > 180 && got < 332; /* about 256 of 512 */
    memset(L, 0, sizeof *L * MAX_STEPS);
    song.st.mask[v][ROW_HIT] = 1, song.cell[v][ROW_HIT].steps = 32, cell_step_sync(v, ROW_HIT);
    for (int u = 0; u < NV; u++)
        song.mute[u] = u != v;
    static float ref[2 * 12000], got2[2 * 12000], q[2 * RATE];
    double d[3], rms[2] = {0, 0};
    for (int k = 0; k < 3; k++) {
        song.st.lock[v][0].pitch = k == 1 ? LOCK_PITCH0 + 7 : 0;
        song.st.lock[v][0].drop = k == 2 ? 50 : 0;
        for (int i = 0; i < 6; i++)
            engine_render_io(NULL, q, RATE);
        song.param[v][P_NOISE] = 0;
        engine_set_playing(1);
        engine_render_io(NULL, k ? got2 : ref, 12000);
        engine_set_playing(0);
        d[k] = rms_diff(k ? got2 : ref, ref, 12000);
        if (k != 1)
            for (int i = 0; i < 2 * 12000; i++)
                rms[k / 2] += (double)(k ? got2 : ref)[i] * (k ? got2 : ref)[i];
    }
    int tone = d[1] > 0.01 && rms[1] < 0.5 * rms[0] && rms[1] > 0.05 * rms[0];

    /* a slot and a saved song keep the steps; a v0.0.13 save loads Euclidean, its FM extras off */
    steps_default();
    lane_set_steps(V_HAT, 1);
    song.cell[V_HAT][ROW_HIT].steps = 32, song.st.mask[V_HAT][ROW_HIT] = 0x80000001u, cell_step_sync(V_HAT, ROW_HIT);
    song.st.lock[V_HAT][31].skip = 25;
    song.fm_x[V_SUB][FX_ALGO] = ALG_RING, song.fm_x[V_SUB][FX_MDEC] = -20;
    slot_save(2);
    lane_set_steps(V_HAT, 0);
    slot_load(2);
    int kept = song.st.seq[V_HAT] && song.st.mask[V_HAT][ROW_HIT] == 0x80000001u;
    snprintf(path, sizeof path, "%s/steps.sav", out);
    song_save(path);
    song_default();
    kept &= song_load(path) && song.st.seq[V_HAT] && song.cell[V_HAT][ROW_HIT].steps == 32 && song.cell[V_HAT][ROW_HIT].hits == 2 &&
            song.st.lock[V_HAT][31].skip == 25 && song.slot_st[2].seq[V_HAT] && song.fm_x[V_SUB][FX_ALGO] == ALG_RING &&
            song.fm_x[V_SUB][FX_MDEC] == -20;
    { /* a full card (every write to a file fails): the save says so and leaves the old song, and no .tmp */
        char full[256], tmp[264];
        snprintf(full, sizeof full, "%s/full.sav", out), snprintf(tmp, sizeof tmp, "%s.tmp", full);
        static Song was;
        was = song;
        int before = song_save(full);
        struct rlimit lim, none;
        fflush(stdout);
        signal(SIGXFSZ, SIG_IGN);
        getrlimit(RLIMIT_FSIZE, &lim);
        none = lim, none.rlim_cur = 0;
        song.fm_x[V_SUB][FX_MDEC] = 33;
        setrlimit(RLIMIT_FSIZE, &none);
        int refused = !song_save(full);
        setrlimit(RLIMIT_FSIZE, &lim);
        int left = access(tmp, F_OK) == 0;
        song_default();
        int same = song_load(full) && song.fm_x[V_SUB][FX_MDEC] == -20;
        song.fm_x[V_SUB][FX_MDEC] = 33;
        int again = song_save(full) && song_load(full) && song.fm_x[V_SUB][FX_MDEC] == 33;
        printf("save on a full card: refused %d, the old song kept %d, nothing left behind %d, saved with room again %d (want 1: %d)\n",
               refused, same, !left, again, before && refused && same && !left && again);
        song = was;
    }
    song.magic = 0x4849350cu;
    snprintf(path, sizeof path, "%s/v13.sav", out);
    FILE *sf = fopen(path, "wb");
    write_old_song(sf, NFMX, SONG_V12_SIZE);
    fclose(sf);
    /* a test build's save: six FM extras a voice, not seven */
    song.magic = 0x4849350du;
    song.fm_x[V_PERC][FX_MWAVE] = 3, song.kit_fm_x[7][V_PERC][FX_MDEC] = 17;
    char path13[256];
    snprintf(path13, sizeof path13, "%s/test_build.sav", out);
    sf = fopen(path13, "wb");
    write_old_song(sf, 6, SONG_V14_SIZE);
    fclose(sf);
    song_default();
    kept &= song_load(path13) && song.st.lock[V_HAT][31].skip == 25 && song.fm_x[V_PERC][FX_MWAVE] == 3 &&
            song.kit_fm_x[7][V_PERC][FX_MDEC] == 17 && !song.fm_x[V_PERC][FX_CLICK];
    int old = song_load(path) && !song.st.seq[V_HAT] && !song.fm_x[V_SUB][FX_ALGO] && !song.kit_fm_x[0][0][FX_MDEC];
    printf("step lanes: the same beat switched %d, back as many hits %d; pop-up %d, edits %d, locks %d, tapped in and erased "
           "%d; COND %d, ROLL %d, CHANCE %d (%d of 512), PITCH and LEVEL %d; kept %d, a v0.0.13 save Euclidean %d (want 1: %d)\n",
           same, back, pop, edit, locks, tap, cond, roll, chance, got, tone, kept, old,
           same && back && pop && edit && locks && tap && cond && roll && chance && tone && kept && old);

    /* the screens, drawn 30 times a second as on the device: a step lane beside the Euclidean ones, then the pop-up */
    song_default();
    ui_set_page(PAGE_PATTERN);
    fm_sound_load(V_PERC, 2), fm_sound_load(V_SNARE, 1);
    lane_set_steps(V_SNARE, 1);
    engine_set_playing(0);
    for (int i = 0; i < 6; i++)
        engine_render_io(NULL, q, RATE);
    ui_draw(fb);
    int still = vis_level(V_KICK) == 0.f && vis_level(VIS_MIX) == 0.f, moves = 0;
    engine_set_playing(1);
    for (int i = 0; i < 90; i++) {
        engine_render_io(NULL, q, RATE / 30);
        ui_tick(33);
        ui_draw(fb);
        moves |= vis_level(V_KICK) > 0.5f;
        if (i == 72)
            snprintf(path, sizeof path, "%s/reactive.ppm", out), write_ppm(path, fb);
    }
    song.mute[V_KICK] = 1; /* its rings go still: what isn't heard isn't shown */
    engine_render_io(NULL, q, RATE / 10), engine_render_io(NULL, q, RATE / 10);
    ui_draw(fb);
    int mute = vis_level(V_KICK) == 0.f;
    printf("visuals: still in silence %d, moving with the sound %d, still when muted %d (want 1: %d)\n", still, moves, mute,
           still && moves && mute);
    song.mute[V_KICK] = 0;
    ui_button(BTN_B, 1), press(BTN_START), ui_button(BTN_B, 0);
    press(BTN_A), press(BTN_DOWN), press(BTN_DOWN), press(BTN_DOWN);
    for (int k = 0; k < NV; k++)
        if (song.st.seq[k] && k != V_SNARE) {
            song.cell[k][ROW_HIT].steps = 16, song.st.mask[k][ROW_HIT] = 0x9249, cell_step_sync(k, ROW_HIT);
            song.st.lock[k][0].pitch = LOCK_PITCH0 + 5, song.st.lock[k][3].pitch = LOCK_PITCH0 - 7;
        }
    engine_set_playing(1);
    for (int i = 0; i < 150; i++) {
        engine_render_io(NULL, q, RATE / 30), ui_tick(33), ui_draw(fb);
    }
    snprintf(path, sizeof path, "%s/steps.ppm", out);
    write_ppm(path, fb);
    press(BTN_B);
    engine_set_playing(0);
    ui_set_page(PAGE_PATTERN);
    song_default();
}

/* the PLAY page: what it does to the beat and the sounds, all given back to the sample once off; then the world played
 * by hand (test_play) for real. The SYNTH page's simple view beside it */
static void play_render(float *o, int bars_n)
{
    static float quiet[2 * RATE];
    engine_set_playing(0);
    for (int i = 0; i < 6; i++)
        engine_render_io(NULL, quiet, RATE);
    engine_set_playing(1);
    engine_render_io(NULL, o, bars_n);
}

/* the PLAY page played by hand, four bars over and over: a drum at a time in time, held, bent, two at once, the beat */
static int auto_plain; /* without the three that change them */
static void play_auto(void)
{
    static const struct { short at, len; signed char btn; } does[] = { /* in 32nds */
        {0, 3, BTN_B}, {8, 3, BTN_Y}, {12, 2, BTN_B}, {16, 3, BTN_X}, {20, 2, BTN_X}, {22, 2, BTN_X}, {24, 3, BTN_A}, {28, 3, BTN_Y},
        {32, 28, BTN_X}, {44, 14, BTN_UP}, {64, 3, BTN_LEFT}, {70, 3, BTN_LEFT}, {76, 3, BTN_B}, {80, 14, BTN_Y}, {80, 14, BTN_A},
        {96, 14, BTN_RIGHT}, {104, 6, BTN_DOWN}, {112, 14, BTN_LEFT}, {114, 12, BTN_DOWN}};
    int at = live.step * 2 % 128 + (live.step < 0 ? 128 : 0), want[BTN_COUNT] = {0};
    for (unsigned i = 0; i < sizeof does / sizeof does[0]; i++)
        want[does[i].btn] |= at >= does[i].at && at < does[i].at + does[i].len;
    for (int b = 0; b < BTN_COUNT; b++)
        if (want[b] != ui_held(b) && !(auto_plain && (b == BTN_UP || b == BTN_RIGHT || b == BTN_DOWN)) && b != BTN_L1 && b != BTN_R1 && b != BTN_START && b != BTN_MENU)
            ui_button(b, want[b]);
}

/* --play-demo: the PLAY page played by play_auto, two bars with each timbre on every drum, two of the plain drums first.
 * A frame 30 times a second to frames.raw (640x480 BGRX; it may be a pipe), the sound beside it */
static void play_demo(const char *out)
{
    static float a[RATE];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    song_default();
    auto_plain = 1;
    ui_play_load("4");
    ui_set_page(PAGE_PLAY);
    engine_set_playing(1);
    const int part = (int)(60.f * 480.f / song.bpm + 0.5f), total = part * (1 + NTIMB);
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (RATE / 60) * (size_t)total);
    snprintf(path, sizeof path, "%s/frames.raw", out);
    FILE *v = fopen(path, "wb");
    for (int f = 0, n = 0; f < total; f++) {
        int id = f / part;
        if (f % part == 0 && id) {
            form.rank[id - 1] = 2;
            for (int k = 0; k < NV; k++)
                form.on[k] = id, form.grow[k] = 0.f;
            printf("%5.1f s  timbre %d\n", f / 60., id);
        }
        if (f % 20 == 0)
            ui_notice(id ? "" : "THE PLAIN DRUMS");
        for (int k = 0; k < NV; k++)
            form.grow[k] = fminf(form.grow[k], 0.7f); /* (none opens here) */
        engine_render_io(NULL, a, RATE / 60);
        for (int k = 0; k < RATE / 60 * 2; k++)
            pcm[n++] = (int16_t)(32767.f * fmaxf(-1.f, fminf(1.f, a[k])));
        ui_tick(f % 3 ? 17 : 16), play_auto();
        if (f % 2)
            ui_draw(fb), fwrite(fb, sizeof fb, 1, v);
    }
    fclose(v);
    snprintf(path, sizeof path, "%s/play_demo.wav", out);
    write_wav(path, pcm, RATE / 60 * total);
    free(pcm);
}

/* --play-pairs: two bars each of pairs of drums held, half a bar the one, half a bar the other, then both */
static void play_pairs(const char *out)
{
    static const struct { signed char a, b, ta, tb; } does[] = {{V_SNARE, V_PERC, 1, 6}, {V_KICK, V_HAT, 5, 4}, {V_SUB, V_PERC, 3, 8},
        {V_SNARE, V_HAT, 12, 7}, {V_KICK, V_PERC, 2, 10}, {V_SUB, V_SNARE, 9, 11}};
    static const int btn[NV] = {BTN_LEFT, BTN_B, BTN_Y, BTN_X, BTN_A};
    enum { PAIRS = sizeof does / sizeof does[0] };
    static float a[RATE];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512], s[64];
    song_default();
    ui_play_load("4");
    ui_set_page(PAGE_PLAY);
    engine_set_playing(1);
    const int part = (int)(60.f * 480.f / song.bpm + 0.5f), total = part * PAIRS;
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (RATE / 60) * (size_t)total);
    snprintf(path, sizeof path, "%s/frames.raw", out);
    FILE *v = fopen(path, "wb");
    for (int f = 0, n = 0; f < total; f++) {
        int i = f / part, at = f % part * 32 / part, A = does[i].a, B = does[i].b; /* in 16ths */
        if (f % part == 0) {
            for (int k = 0; k < NTIMB; k++)
                form.rank[k] = 2;
            memset(form.on, 0, sizeof form.on);
            form.on[A] = does[i].ta, form.on[B] = does[i].tb;
            snprintf(s, sizeof s, "%s %d + %s %d", voice_names[A], does[i].ta, voice_names[B], does[i].tb);
            printf("%5.1f s  %s\n", f / 60., s);
        }
        if (f % 20 == 0)
            ui_notice(s);
        for (int k = 0; k < NV; k++)
            form.grow[k] = fminf(form.grow[k], 0.7f);
        ui_button(btn[A], at < 7 || (at >= 16 && at < 31)), ui_button(btn[B], (at >= 8 && at < 15) || (at >= 16 && at < 31));
        engine_render_io(NULL, a, RATE / 60);
        for (int k = 0; k < RATE / 60 * 2; k++)
            pcm[n++] = (int16_t)(32767.f * fmaxf(-1.f, fminf(1.f, a[k])));
        ui_tick(f % 3 ? 17 : 16);
        if (f % 2)
            ui_draw(fb), fwrite(fb, sizeof fb, 1, v);
    }
    fclose(v);
    snprintf(path, sizeof path, "%s/play_demo.wav", out);
    write_wav(path, pcm, RATE / 60 * total);
    free(pcm);
}

/* two drums linked: each changes the other, both ways, in range, no pair much louder or softer for it, and unlinked it is
 * as it was; two held on the page are linked, one is not */
static int links_ok(void)
{
    enum { N = RATE / 2 };
    static float t[4][2 * N], quiet[4 * RATE];
    int ok = 1;
    song_default();
    for (int v = 0; v < NV; v++) /* nothing random, so two takes are the same */
        song.param[v][P_GLITCH] = 0;
    song.param[V_KICK][P_NOISE] = song.param[V_SNARE][P_NOISE] = song.param[V_PERC][P_NOISE] = 0;
    song.param[V_HAT][H_DRIFT] = 0;
    engine_set_playing(0);
    printf("  linked, how much of a drum changes:");
    for (int a = 0; a < NV; a++)
        for (int b = 0; b < NV; b++) {
            if (a == b)
                continue;
            double e[4] = {0.};
            for (int k = 0; k < 4; k++) { /* apart, b into a alone, apart again; a by itself, to measure by */
                engine_render_io(NULL, quiet, 2 * RATE);
                live.link_d = 1.f, live.link[a] = k == 1 ? b + 1 : 0;
                for (int i = 0; i < 4; i++) { /* rolling, as they are while they are held */
                    engine_audition(a);
                    if (k < 3)
                        engine_audition(b);
                    engine_render_io(NULL, t[k] + 2 * (N / 4) * i, N / 4);
                }
                live.link[a] = 0;
                for (int n = 0; n < 2 * N; n++)
                    e[k] += t[k][n] * t[k][n], ok &= fabsf(t[k][n]) < 1.01f;
            }
            double db = 10. * log10(e[1] / e[0]);
            double own = sqrt(e[3] / (2 * N)), moved = rms_diff(t[0], t[1], N) / own, back = rms_diff(t[0], t[2], N) / own;
            int fine = moved > 0.15 && back < 0.05 && fabs(db) < 6.;
            printf(" %.0f%%", 100. * moved);
            if (!fine)
                ok = 0, printf(" (%s from %s: %.1f dB, back %.3f)", voice_names[a], voice_names[b], db, back);
        }
    printf("\n");
    ui_play_load("4");
    ui_set_page(PAGE_PLAY), ui_tick(16);
    ui_button(BTN_A, 1), ui_tick(16);
    ok &= !live.link[V_HAT];
    ui_button(BTN_B, 1), ui_tick(16);
    ok &= live.link[V_HAT] == V_KICK + 1 && live.link[V_KICK] == V_HAT + 1 && !live.link[V_SUB];
    ui_button(BTN_A, 0), ui_tick(16);
    ok &= !live.link[V_HAT] && !live.link[V_KICK];
    ui_button(BTN_B, 0), ui_tick(16);
    return ok;
}

/* --play-bonds: the later six secret pairs, five bars each: a drum held (the other stirs), R1 to the timbre that belongs with
 * it, both held till they lock and turn over, with BEND, DUST or HOLLOW on it at the end */
static void play_bonds(const char *out)
{
    static const signed char at[6][2] = {{V_SNARE, V_PERC}, {V_KICK, V_HAT}, {V_SUB, V_SNARE}, {V_SUB, V_KICK}, {V_PERC, V_HAT}, {V_KICK, V_PERC}};
    static const int btn[NV] = {BTN_LEFT, BTN_B, BTN_Y, BTN_X, BTN_A};
    static float a[RATE];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    song_default();
    ui_play_load("4");
    ui_set_page(PAGE_PLAY);
    engine_set_playing(1);
    const int part = (int)(60.f * 1200.f / song.bpm + 0.5f), total = part * 6;
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (RATE / 60) * (size_t)total);
    snprintf(path, sizeof path, "%s/frames.raw", out);
    FILE *v = fopen(path, "wb");
    for (int f = 0, n = 0; f < total; f++) {
        int d = f / part, i = d + 6, s = f % part * 80 / part, A = at[d][0], B = at[d][1]; /* in 16ths */
        if (f % part == 0) {
            printf("%5.1f s  secret pair %d\n", f / 60., i + 1);
            for (int k = 0; k < NTIMB; k++)
                form.rank[k] = 2;
            memset(form.on, 0, sizeof form.on);
            memset(form.set, 0, sizeof form.set);
            form.on[A] = bond_of[i][0] + 1, form.on[B] = bond_of[i][1];
        }
        for (int k = 0; k < NV; k++)
            form.grow[k] = fminf(form.grow[k], 0.7f);
        ui_button(btn[B], (s >= 0 && s < 7) || (s >= 12 && s < 76)), ui_button(BTN_R1, s == 4);
        ui_button(btn[A], (s >= 8 && s < 76));
        static const int pad[3] = {BTN_UP, BTN_RIGHT, BTN_DOWN};
        ui_button(pad[d % 3], s >= 62 && s < 74);
        engine_render_io(NULL, a, RATE / 60);
        for (int k = 0; k < RATE / 60 * 2; k++)
            pcm[n++] = (int16_t)(32767.f * fmaxf(-1.f, fminf(1.f, a[k])));
        ui_tick(f % 3 ? 17 : 16);
        if (f % 2)
            ui_draw(fb), fwrite(fb, sizeof fb, 1, v);
    }
    fclose(v);
    snprintf(path, sizeof path, "%s/play_demo.wav", out);
    write_wav(path, pcm, RATE / 60 * total);
    free(pcm);
}

/* the secret pairs: every timbre is in one; each is heard, none like another, in range, and gone once let go; on the page
 * they are found by choosing and holding, and kept */
static int bonds_ok(void)
{
    enum { N = RATE };
    static float t[2 + NBOND][2 * N], quiet[2 * RATE];
    int ok = 1, seen = 0;
    for (int i = 0; i < NBOND; i++) { /* each timbre in two, and no pair twice */
        seen |= 1 << bond_of[i][0] | 1 << bond_of[i][1];
        for (int k = 0; k < i; k++)
            ok &= bond_of[i][0] != bond_of[k][0] || bond_of[i][1] != bond_of[k][1];
    }
    for (int x = 0; x < NTIMB; x++) {
        int in = 0;
        for (int i = 0; i < NBOND; i++)
            in += (bond_of[i][0] == x) + (bond_of[i][1] == x);
        ok &= in == 2;
    }
    ok &= seen == (1 << NTIMB) - 1;
    printf("  the third sound, against its two drums:");
    for (int A = 0; A < NV; A++)
        for (int B = A + 1; B < NV; B++) {
            double apart = 0., lo = 0., hi = 0.;
            for (int i = 0; i < 2 + NBOND; i++) { /* apart, each pair, apart again: no timbres and no link, so the third sound is all that differs */
                double e = 0., left = 0.;
                song_default();
                for (int v = 0; v < NV; v++)
                    song.param[v][P_GLITCH] = 0;
                song.param[V_KICK][P_NOISE] = song.param[V_SNARE][P_NOISE] = song.param[V_PERC][P_NOISE] = song.param[V_HAT][H_DRIFT] = 0;
                engine_set_playing(0);
                live.bond = i > NBOND ? 0 : i, live.bond_a = A, live.bond_b = B;
                for (int k = 0; k < 12; k++) { /* rolled for a second and a half, the last one kept */
                    engine_audition(A), engine_audition(B);
                    engine_render_io(NULL, k < 4 ? quiet : t[i] + 2 * (N / 8) * (k - 4), N / 8);
                }
                live.bond = 0;
                int tail = (A == 0 && B == 1) || i >= NBOND; /* (another pair locked sends the last one off at once) */
                for (int k = 0; k < (tail ? 4 : 1); k++)
                    engine_render_io(NULL, quiet, RATE);
                for (int n = 0; n < 2 * N; n++)
                    e += t[i][n] * t[i][n], left = fmax(left, fabsf(quiet[n])), ok &= fabsf(t[i][n]) < 1.01f;
                e = sqrt(e / (2 * N));
                if (!i)
                    apart = e;
                double more = rms_diff(t[i], t[0], N) / apart, db = 20. * log10(e / apart);
                int fine = i > NBOND ? more < 0.05 : !i || (more > 0.2 && more < 3. && (!tail || left < 1e-3));
                for (int j = 1; j < i && i <= NBOND; j++)
                    fine &= rms_diff(t[i], t[j], N) > 0.15 * apart;
                if (i == 1)
                    lo = 1e9, hi = 0.;
                if (i && i <= NBOND)
                    lo = fmin(lo, more), hi = fmax(hi, more);
                if (i == NBOND)
                    printf("  %s+%s: %.0f-%.0f%%", voice_names[A], voice_names[B], 100. * lo, 100. * hi);
                if (!fine)
                    ok = 0, printf("\n  pair %d on %s and %s: %.0f%% of them, %.1f dB, %.4f left", i, voice_names[A], voice_names[B], 100. * more, db, left);
            }
        }
    printf("\n");

    /* turned over, and with each pad on it, the third sound is another */
    int turns = 1;
    for (int i = 1; i <= NBOND; i++) {
        double own = 0.;
        for (int how = 0; how < 5; how++) { /* as it is, turned over, BEND, DUST, HOLLOW */
            static const int tx[5] = {0, 0, TX_BEND, TX_DUST, TX_HOLLOW};
            song_default();
            for (int v = 0; v < NV; v++)
                song.param[v][P_GLITCH] = 0;
            song.vol[V_KICK] = song.vol[V_HAT] = song.vol[V_SUB] = 0;
            engine_set_playing(0);
            engine_render_io(NULL, quiet, RATE), engine_render_io(NULL, quiet, RATE);
            live.bond = i, live.bond_a = V_SNARE, live.bond_b = V_PERC, live.bond_turn = how == 1;
            live.perf = how > 1 ? 1 << (NPERF + tx[how]) : 0, live.tex_drums = 1 << V_SUB; /* on the third sound, not on the two */
            for (int k = 0; k < 16; k++) {
                engine_audition(V_SNARE), engine_audition(V_PERC);
                engine_render_io(NULL, k < 8 ? quiet : t[how] + 2 * (N / 8) * (k - 8), N / 8);
            }
            live.bond = live.bond_turn = live.perf = live.tex_drums = 0;
            for (int n = 0; n < 2 * N; n++)
                own += how ? 0. : t[0][n] * t[0][n], turns &= fabsf(t[how][n]) < 1.01f;
            double d = how ? rms_diff(t[how], t[0], N) / sqrt(own / (2 * N)) : 1.;
            if (d < 0.1)
                turns = 0, printf("  secret pair %d with %d on it: %.0f%% changed\n", i, how, 100. * d);
        }
    }
    ok &= turns;

    ui_play_load("4 1 0 0 0 0 0 1"); /* the first and the seventh found, nothing worn */
    ui_set_page(PAGE_PLAY), ui_tick(16);
    ui_button(BTN_Y, 1), press(BTN_R1), ui_tick(16);
    int chose = form.on[V_SNARE] == 1 && live.worn[V_SNARE] == (1 | 1 << 8);
    ui_button(BTN_X, 1), press(BTN_R1), press(BTN_R1), ui_tick(16);
    chose &= form.on[V_PERC] == 7 && form_mate(V_SNARE) == V_PERC && !live.bond;
    int l0 = form.level;
    for (int k = 0; k < 100; k++)
        ui_tick(16);
    chose &= live.bond == 1 && live.bond_a == V_SNARE && live.bond_b == V_PERC && form_pairs() == 1 && form.level > l0;
    chose &= form.on[V_SNARE] == 1 && form.on[V_PERC] == 7;
    chose &= !live.bond_turn;
    for (int k = 0; k < 260; k++) /* two bars, and it turns over */
        ui_tick(16);
    chose &= live.bond == 1 && live.bond_turn;
    ui_button(BTN_X, 0), ui_tick(16);
    chose &= !live.bond && !live.bond_turn;
    form.grow[V_SNARE] = 0.99f, ui_button(BTN_Y, 0), ui_tick(500), ui_button(BTN_Y, 1);
    chose &= form.on[V_SNARE] == 1 && form.grow[V_SNARE] < 0.5f; /* opened: what is found does not replace it */
    press(BTN_L1), press(BTN_L1), ui_tick(16);
    chose &= form.on[V_SNARE] != 1;
    ui_button(BTN_Y, 0), ui_tick(16);
    char line[160], again[160];
    ui_play_save(line, sizeof line), ui_play_load("2"), ui_play_load(line), ui_play_save(again, sizeof again);
    chose &= !strcmp(line, again) && form_pairs() == 1 && form.set[V_PERC] && !form.set[V_HAT];
    ui_play_load("5 1 1 2 1 0 0 0 0 0 0 0 0 0 1 0 2 3"); /* an older save */
    chose &= !form_pairs() && !form.set[0] && form.on[1] == 1 && form.on[4] == 3;
    if (!chose)
        printf("  choosing, finding or keeping a pair fails\n");
    return ok && chose;
}

/* a hand that answers the call, late or early by off steps; skip leaves its last hit out */
static void call_hand(double off, int skip)
{
    static const int btn[NV] = {BTN_LEFT, BTN_B, BTN_Y, BTN_X, BTN_A};
    double at = engine_position() - live.call_at - 16.0;
    int last = 0;
    for (int k = 0; k < 16; k++)
        if (live.call_mask[k])
            last = k;
    for (int v = 0; v < NV; v++) {
        int down = 0;
        for (int k = 0; k < 16; k++)
            down |= live.call_mask[k] >> v & 1 && at >= k + off && at < k + off + 0.7 && !(skip && k == last);
        if (live.call_on && down != ui_held(btn[v]))
            ui_button(btn[v], down);
    }
}
static int call_size(void)
{
    int n = 0;
    for (int k = 0; k < 16; k++)
        for (int v = 0; v < NV; v++)
            n += live.call_mask[k] >> v & 1;
    return n;
}

/* --play-call: call and answer, from two hits to the whole phrase, the third answer missing a hit */
static void play_call(const char *out)
{
    static float a[RATE];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    srand(5);
    song_default();
    ui_play_load("4 1 1 1 1 1 1 1 1 1 1 1 1 3 8 1 12 7 1 1 1 1 1");
    ui_set_page(PAGE_PLAY);
    engine_set_playing(1);
    const int total = (int)(60.f * (16 + 6 * 32 + 20) * 15.f / song.bpm);
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (RATE / 60) * (size_t)total);
    snprintf(path, sizeof path, "%s/frames.raw", out);
    FILE *v = fopen(path, "wb");
    for (int f = 0, n = 0; f < total; f++) {
        if (f == 30)
            ui_button(BTN_R2, 1), press(BTN_A), ui_button(BTN_R2, 0);
        call_hand(0.05, live.call_at == 16 + 64);
        engine_render_io(NULL, a, RATE / 60);
        for (int k = 0; k < RATE / 60 * 2; k++)
            pcm[n++] = (int16_t)(32767.f * fmaxf(-1.f, fminf(1.f, a[k])));
        ui_tick(f % 3 ? 17 : 16);
        if (f % 2)
            ui_draw(fb), fwrite(fb, sizeof fb, 1, v);
    }
    fclose(v);
    snprintf(path, sizeof path, "%s/play_demo.wav", out);
    write_wav(path, pcm, RATE / 60 * total);
    free(pcm);
}

/* call and answer: a phrase answered grows to the whole and starts anew; a hit left out, or every drum hammered, and it is
 * the same again; left alone it goes back to the beat; stopped, and off the page, it is well */
static int calls_ok(void)
{
    static float a[RATE];
    static const int btn[NV] = {BTN_LEFT, BTN_B, BTN_Y, BTN_X, BTN_A};
    int ok = 1, sizes[12] = {0}, n = 0, sane = 1;
    song_default();
    ui_play_load("4");
    ui_set_page(PAGE_PLAY), engine_set_playing(0), engine_set_playing(1), ui_tick(16);
    Song was = song;
    for (int f = 0; f < 20; f++) /* (the beat under way) */
        engine_render_io(NULL, a, RATE / 60), ui_tick(17);
    for (int how = 0; how < 5; how++) { /* on time; late; one left out; hammered; no hand */
        ui_button(BTN_R2, 1), press(BTN_A), ui_button(BTN_R2, 0);
        ok &= live.call_on && live.call_at % 16 == 0 && call_size() == 2;
        int rounds = how == 0 ? 6 : how == 4 ? 4 : 2, at0 = live.call_at, seen = at0;
        n = 0, sizes[n++] = 2;
        for (int f = 0; f < 60 * 40 && live.call_on && live.call_at < at0 + rounds * 32; f++) {
            if (how == 3) {
                for (int v = 0; v < NV; v++)
                    ui_button(btn[v], f / 4 % 2);
            }
            else if (how < 3)
                call_hand(how == 1 ? 0.5 : 0.0, how == 2);
            engine_render_io(NULL, a, RATE / 60), ui_tick(f % 3 ? 17 : 16);
            for (int k = 0; k < RATE / 60 * 2; k++)
                sane &= fabsf(a[k]) < 1.01f;
            if (live.call_at != seen && n < 12)
                seen = live.call_at, sizes[n++] = call_size();
        }
        for (int v = 0; v < NV; v++)
            ui_button(btn[v], 0);
        static const int want[5][7] = {{2, 3, 4, 5, 6, 2, 3}, {2, 3, 4}, {2, 2, 2}, {2, 2, 2}, {2, 2, 2}};
        for (int i = 0; i < (how ? 3 : 7); i++)
            if (sizes[i] != want[how][i])
                ok = 0, printf("  call %d, round %d: %d hits, not %d\n", how, i, sizes[i], want[how][i]);
        ok &= (how == 4) == !live.call_on; /* left alone it has ended by itself */
        if (live.call_on)
            ui_button(BTN_R2, 1), press(BTN_A), ui_button(BTN_R2, 0);
        ok &= !live.call_on;
    }
    /* stopped and started in the middle, then a page away */
    ui_button(BTN_R2, 1), press(BTN_A), ui_button(BTN_R2, 0);
    for (int f = 0; f < 200; f++)
        engine_render_io(NULL, a, RATE / 60), ui_tick(17);
    engine_set_playing(0), ui_tick(16), engine_set_playing(1);
    for (int f = 0; f < 20; f++)
        engine_render_io(NULL, a, RATE / 60), ui_tick(17);
    double left = live.call_at - engine_position();
    ok &= live.call_on && left > 0. && left <= 17.;
    press(BTN_R1), ui_tick(16);
    ok &= !live.call_on;
    press(BTN_L1), ui_tick(16);
    ok &= !memcmp(&was, &song, sizeof song) && sane;
    if (!ok)
        printf("  call and answer fails\n");
    return ok;
}

/* every timbre on every drum: heard, none like another or the plain drum, none much louder or softer than it */
static int timbres_ok(void)
{
    enum { N = RATE / 2 };
    static float t[1 + NTIMB][2 * N], quiet[4 * RATE];
    int ok = 1;
    song_default();
    engine_set_playing(0);
    for (int v = 0; v < NV; v++)
        for (int k = 1; k <= 3; k++) {
            double plain = 0., db[1 + NTIMB];
            for (int i = 0; i <= NTIMB; i++) {
                double e = 0.;
                live.worn[v] = i ? i | k << 8 : 0;
                engine_render_io(NULL, quiet, 2 * RATE);
                for (int h = 0; h < 4; h++) { /* four hits: some of them are partly chance */
                    engine_audition(v), engine_render_io(NULL, t[i], N);
                    double one = 0.;
                    for (int n = 0; n < 2 * N; n++)
                        one += t[i][n] * t[i][n], ok &= fabsf(t[i][n]) < 1.01f;
                    e += one;
                    if (plain > 0. && one < 0.25 * plain * 0.1) /* and none is swallowed */
                        ok = 0, printf("  a hit of timbre %d on %s is lost\n", i, voice_names[v]);
                }
                if (!i)
                    plain = e;
                db[i] = 10. * log10(e / plain + 1e-9);
                if (fabs(db[i]) > 7.)
                    ok = 0, printf("  timbre %d on %s, rank %d: %.1f dB from plain\n", i, voice_names[v], k, db[i]);
                for (int j = 0; j < i; j++)
                    if (rms_diff(t[i], t[j], N) < 0.004)
                        ok = 0, printf("  %d and %d alike on %s: %.4f\n", i, j, voice_names[v], rms_diff(t[i], t[j], N));
            }
            if (k == 2) {
                printf("  timbres on %s, dB from plain:", voice_names[v]);
                for (int i = 1; i <= NTIMB; i++)
                    printf(" %.1f", db[i]);
                printf("\n");
            }
        }
    memset(live.worn, 0, sizeof live.worn);
    return ok;
}

/* what is found has no name, only a symbol and what it does to the picture: the flower turns into its shape and back */
static int turned_px(const uint32_t *a, const uint32_t *b)
{
    int n = 0;
    for (int i = 90 * SCREEN_W; i < 330 * SCREEN_W; i++)
        n += abs((int)(a[i] >> 8 & 255) - (int)(b[i] >> 8 & 255)) > 24;
    return n;
}
static int signs_ok(const char *out, uint32_t *fb)
{
    static uint32_t mid[2][SCREEN_W * SCREEN_H], still[SCREEN_W * SCREEN_H];
    char path[512];
    int ok = 1, least = 1 << 30, back = 1, alike = 0;
    ui_play_load("9 1 2 3 1 1 2 1 0 1 1 0 1 1 3 7 9 12 1 1 1 1 1 1 0 0 1 0 0 0 1 0 0 0 0");
    engine_set_playing(0);
    for (int f = 0; f < 200; f++)
        ui_draw(fb); /* no time passes: it comes to rest */
    memcpy(still, fb, sizeof still);
    for (int k = 1; k <= NTIMB + NBOND; k++) {
        form_show(k);
        for (int f = 0; f < 26; f++)
            ui_draw(mid[k & 1]);
        if (k == 1 || k == 5 || k == NTIMB + 2) {
            snprintf(path, sizeof path, "%s/play_found%d.ppm", out, k), write_ppm(path, mid[k & 1]);
        }
        int far = turned_px(mid[k & 1], still);
        least = far < least ? far : least;
        alike += k > 1 && turned_px(mid[0], mid[1]) < 1500;
        for (int f = 0; f < 200; f++)
            ui_draw(fb);
        back &= !form.show && turned_px(fb, still) < 300;
    }
    ok = least > 4000 && !alike && back;
    printf("play signs: found, the flower turns into the shape, at least %d pixels, none like the one before %d, and back %d (want 1: %d)\n",
           least, !alike, back, ok);
    /* the buttons' own, held together */
    ui_button(BTN_UP, 1), ui_button(BTN_RIGHT, 1), ui_button(BTN_LEFT, 1);
    for (int f = 0; f < 60; f++)
        ui_tick(16), ui_draw(fb);
    snprintf(path, sizeof path, "%s/play_fused.ppm", out), write_ppm(path, fb);
    ui_button(BTN_UP, 0), ui_button(BTN_RIGHT, 0), ui_button(BTN_LEFT, 0), ui_tick(16);
    return ok;
}

static void test_play(const char *out)
{
    enum { N = 2 * RATE };
    static float a[2 * N], b[2 * N];
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    song_default();
    for (int v = 0; v < NV; v++) /* nothing random, so two takes are the same */
        song.cell[v][ROW_GLITCH].on = 0;
    song.param[V_KICK][P_NOISE] = song.param[V_SNARE][P_NOISE] = song.param[V_PERC][P_NOISE] = 0;
    song.param[V_HAT][H_DRIFT] = 0;
    Song was = song;
    int differ = 1, sane = 1, back = 1;
    play_render(a, N);
    /* each mutator, each texture and fusion with everything open, each place on the way in */
    enum { WORN = NPERF + 15 + 4, CASES = WORN + NTIMB };
    live.play_level = 99;
    for (int i = 0; i < CASES; i++) {
        live.tex_drums = i == PF_ALONE ? 1 << V_KICK | 1 << V_HAT : 0; /* (it is for the drums held) */
        live.perf = i < NPERF ? 1 << i : i < NPERF + 15 ? (i - NPERF + 1) << NPERF : 0;
        for (int v = 0; v < NV; v++)
            live.journey[v] = i >= NPERF + 15 && i < WORN ? i - NPERF - 14 : 0, live.worn[v] = i >= WORN ? (i - WORN + 1) | 1 << 8 : 0;
        if (i >= WORN) /* (a timbre is the drums' under the hands) */
            live.tex_drums = (1 << NV) - 1;
        play_render(b, N);
        live.perf = live.tex_drums = 0, memset(live.journey, 0, sizeof live.journey), memset(live.worn, 0, sizeof live.worn);
        for (int k = 0; k < 2 * N; k++)
            sane &= fabsf(b[k]) < 1.01f;
        if (rms_diff(a, b, N) < 0.01)
            printf("  play case %d changes little: %.4f\n", i, rms_diff(a, b, N)), differ = 0;
        play_render(b, N);
        back &= rms_diff(a, b, N) < 0.001;
    }
    uint32_t t0 = live.trig_count[V_SNARE];
    play_render(b, N);
    uint32_t t1 = live.trig_count[V_SNARE];
    live.perf = 1 << PF_SPILL;
    play_render(b, N);
    live.perf = 0;
    int spill = live.trig_count[V_SNARE] - t1 > 2 * (t1 - t0);

    /* played by hand for a minute: drums open, take timbres, and it is all kept */
    ui_play_load("1");
    ui_set_page(PAGE_PLAY);
    engine_set_playing(0), engine_set_playing(1);
    ui_tick(16);
    int rolls = 0;
    for (int f = 0; f < 60 * 60; f++) {
        uint32_t n0 = live.trig_count[V_PERC];
        engine_render_io(NULL, a, RATE / 60), ui_tick(f % 3 ? 17 : 16);
        play_auto();
        rolls += live.trig_count[V_PERC] != n0;
        for (int k = 0; k < RATE / 60 * 2; k++)
            sane &= fabsf(a[k]) < 1.01f;
    }
    for (int k = 0; k < BTN_COUNT; k++)
        ui_button(k, 0);
    ui_tick(16);
    char line[160], again[160];
    int found = form_found(), level = ui_play_level(0), wears = 0;
    for (int v = 0; v < NV; v++)
        wears += form.on[v] > 0;
    ui_play_save(line, sizeof line);
    ui_play_load("3"), ui_play_save(again, sizeof again);
    int kept = !form_found() && ui_play_level(0) == 3 && strcmp(line, again);
    ui_play_load(line), ui_play_save(again, sizeof again);
    kept &= !strcmp(line, again) && form_found() == found;
    ui_play_load("-5 9 9 -1 x"), kept &= ui_play_level(0) == 1 && form.rank[0] == 3 && form.rank[2] == 0;
    int won = level >= 5 && found >= 4 && wears >= 4;
    printf("  play: level %d after a minute, %d timbres, %d of the drums wear one\n", level, found, wears);

    /* a tap sounds that drum at once; a texture with a drum held is on that drum alone, by itself on the whole beat with its
     * mutator; held on, it goes to a memory's steps; SELECT is the plain drums; a page away the beat is as it was */
    ui_play_load("9 1 1 1 1 1 1 1 1 1 1 1 1 1 2 3 4 5");
    engine_set_playing(0);
    ui_tick(16);
    int tap = live.worn[V_HAT] == (5 | 1 << 8);
    ui_button(BTN_A, 1), ui_button(BTN_UP, 1);
    engine_render_io(NULL, a, 512);
    float peak = 0.f;
    for (int k = 0; k < 1024; k++)
        peak = fmaxf(peak, fabsf(a[k]));
    tap &= peak > 1e-3f;
    int tex = live.perf == 1 << (NPERF + TX_BEND) && live.tex_drums == 1 << V_HAT;
    for (int f = 0; f < 200; f++)
        engine_render_io(NULL, a, RATE / 60), ui_tick(17);
    int roll = live.journey[V_HAT] == 4 && !live.journey[V_KICK];
    ui_button(BTN_A, 0), ui_tick(16);
    roll &= !live.journey[V_HAT];
    tex &= live.perf == (1 << (NPERF + TX_BEND) | 1 << PF_MIRROR) && !live.tex_drums;
    ui_button(BTN_UP, 0), ui_tick(16);
    tex &= !live.perf;
    ui_midi_note(0, 36, 100), ui_midi_note(0, 42, 100), ui_tick(16);
    ui_sticks_play(-0.95f, -0.1f, 0.7f, -0.7f);
    tex &= live.tex_drums == (1 << V_KICK | 1 << V_HAT | 1 << V_SUB) && live.perf >> NPERF == (1 << TX_DUST | 1 << TX_BEND);
    ui_sticks_play(0.f, -1.f, 0.f, 0.f), ui_midi_note(0, 36, 0), ui_midi_note(0, 42, 0);
    tex &= live.tex_drums == 1 << V_SNARE && !live.perf;
    ui_sticks_play(0.f, 0.f, 0.f, 0.f);
    ui_button(BTN_SELECT, 1), ui_tick(16), ui_tick(700), ui_button(BTN_SELECT, 0), ui_tick(16);
    int keep = !live.worn[V_HAT];
    ui_button(BTN_SELECT, 1), ui_tick(16), ui_tick(700), ui_button(BTN_SELECT, 0), ui_tick(16);
    keep &= live.worn[V_HAT] != 0;
    press(BTN_R1), ui_tick(16);
    keep &= !live.perf && !live.worn[V_HAT] && !live.journey[V_HAT];
    press(BTN_L1);
    Song now_ = song;
    int timbres = timbres_ok(), links = links_ok(), bonds = bonds_ok(), calls = calls_ok();
    song = now_;
    ui_play_load("1");
    int song_kept = !memcmp(&was, &song, sizeof song);
    ui_play_level(1);

    /* the screens */
    song_default();
    ui_play_load("5 1 1 2 1 0 0 0 0 0 0 0 0 0 1 0 2 3");
    engine_set_playing(0), engine_set_playing(1);
    for (int f = 0; f < 60 * 5; f++) {
        engine_render_io(NULL, a, RATE / 60), ui_tick(f % 3 ? 17 : 16), play_auto();
        if (f % 2)
            ui_draw(fb);
    }
    snprintf(path, sizeof path, "%s/play.ppm", out);
    write_ppm(path, fb);
    int signs = signs_ok(out, fb);
    for (int k = 0; k < BTN_COUNT; k++)
        ui_button(k, 0);
    for (int v = 0; v < NFM; v++)
        fm_sound_load(v, 1);
    ui_set_page(PAGE_SYNTH);
    ui_synth_full(0);
    press(BTN_DOWN), press(BTN_DOWN);
    Song s0 = song;
    press(BTN_X);
    int simple = 0; /* BRIGHT is the voice's INDEX (the hat's TONE), one up; SOUND the next ready-made one */
    for (int v = 0; v < NV; v++)
        simple += song.param[v][v == V_HAT ? H_TONE : P_INDEX] == s0.param[v][v == V_HAT ? H_TONE : P_INDEX] + 1;
    s0 = song;
    press(BTN_UP), press(BTN_UP), press(BTN_X);
    simple = simple == 1 && memcmp(s0.param, song.param, sizeof s0.param);
    for (int f = 0; f < 60; f++)
        engine_render_io(NULL, a, RATE / 30), ui_tick(33), ui_draw(fb);
    snprintf(path, sizeof path, "%s/synth_simple.ppm", out);
    write_ppm(path, fb);
    ui_button(BTN_R2, 1), press(BTN_Y), ui_button(BTN_R2, 0);
    press(BTN_UP);
    engine_set_playing(0);
    int all = signs && differ && sane && back && spill && won && kept && rolls > 100 && tap && roll && tex && keep && song_kept && simple && timbres && links && bonds && calls;
    printf("play: every mutator, fusion, place and timbre changes the beat %d, in range %d, off it is back %d, SPILL fills %d; "
           "played, drums open and take timbres %d, kept in a line %d; a tap sounds %d, held it rolls %d, textures on the drum "
           "held or the beat, by note and stick %d, SELECT and a page away are plain %d, the song untouched %d; every timbre its own on every drum %d, two held play into each other %d, timbres are chosen and the secret pairs lock %d, a call is answered %d; simple SYNTH %d "
           "(want 1: %d)\n", differ, sane, back, spill, won, kept, tap, rolls > 100 && roll, tex, keep, song_kept, timbres, links, bonds, calls, simple, all);
    ui_set_page(PAGE_PATTERN);
    song_default();
}

/* ---- MOTION: the modulators and the kit morph (motion.h) */
/* n frames from the top of the song, the voices and the random numbers as at the start; lanes: each voice alone */
static const float *top_in; /* from_top's audio input, and whether it comes the multichannel way or the plain one */
static int top_plain;
static void from_top(float *o, float *lanes, int n)
{
    static float quiet[2 * RATE];
    static const int off[NV];
    static const float *const none[NV];
    for (int run = 0; run < 2; run++) { /* the first lets the faders and the last sound's remains settle: then it is exact */
        engine_set_playing(0);
        for (int i = 0; i < 5; i++)
            engine_render_io(NULL, quiet, RATE);
        engine_init(RATE);
        engine_set_playing(1);
        for (int i = 0; i < n; i += 441)
            if (top_plain)
                engine_render_io(top_in ? top_in + 2 * i : NULL, o + 2 * i, 441);
            else
                engine_render_mc(top_in ? top_in + 2 * i : NULL, none, off, o + 2 * i, lanes ? lanes + NLANE * i : NULL, 0, 0, 441);
    }
    engine_set_playing(0);
}
static void only(int v) /* a plain hit of v alone, each beat */
{
    song_default();
    for (int u = 0; u < NV; u++)
        for (int r = 0; r < NROW; r++)
            song.cell[u][r].on = u == v && r == ROW_HIT;
    song.cell[v][ROW_HIT] = (Cell){1, 4, 1, 0};
    song.bpm = 120.f;
}
static double lane_rms(const float *l, int v, int from, int n)
{
    double e = 0;
    for (int i = from; i < from + n; i++)
        e += (double)l[i * NLANE + v] * l[i * NLANE + v];
    return sqrt(e / n);
}
static void test_motion(const char *out)
{
    enum { BEAT = RATE / 2, FR = 200 * 441 }; /* a beat at 120 BPM; four of them */
    static float a[2 * FR], b[2 * FR], la[NLANE * FR], lb[NLANE * FR];
    char path[512], s[24];

    /* the shapes: in range, always the same, PATTERN round after eight; the names there */
    int shapes = 1;
    for (int k = 0; k < NSHAPE; k++) {
        Mover m = {.shape = (uint8_t)k, .seed = 3};
        for (int i = 0; i < 400; i++) {
            float x = move_shape(&m, i * 0.037);
            shapes &= x >= -1.f && x <= 1.f && x == move_shape(&m, i * 0.037);
        }
        for (int r = 0; r < NRATE; r++)
            m.rate = (uint8_t)r, move_rate_name(&m, s, sizeof s), shapes &= s[0] != 0;
    }
    Mover pat = {.shape = SH_PATTERN};
    for (int i = 0; i < 8; i++)
        shapes &= move_shape(&pat, i / 8.0) == move_shape(&pat, 5 + i / 8.0);

    /* taken at the hit: PERC's DECAY at random, each beat's length its own; the same from the top again; the song's own
     * settings untouched, and none of it once off */
    only(V_PERC);
    from_top(a, la, FR);
    song.mv[V_PERC][0] = (Mover){.shape = SH_RANDOM, .rate = 7, .target = TG_PARAM + P_DECAY, .depth = 80};
    from_top(b, lb, FR);
    double e[4], lo = 9, hi = 0;
    for (int i = 0; i < 4; i++) {
        e[i] = lane_rms(lb, V_PERC, i * BEAT, i < 3 ? BEAT : FR - 3 * BEAT);
        lo = fmin(lo, e[i]), hi = fmax(hi, e[i]);
    }
    static float c[2 * FR];
    from_top(c, NULL, FR);
    int hit = hi > 1.3 * lo && !memcmp(b, c, sizeof b) && song.param[V_PERC][P_DECAY] == 26;
    song.mv[V_PERC][0].target = TG_NONE;
    from_top(b, NULL, FR);
    int off = !memcmp(a, b, sizeof a);

    /* as it sounds: SUB's TUNE and INDEX in one long note, half a cycle apart: another pitch, another brightness */
    int live_ok = 1;
    for (int k = 0; k < 2; k++) {
        only(V_SUB);
        song.param[V_SUB][P_DECAY] = 100, song.param[V_SUB][P_SWEEP] = 0, song.param[V_SUB][P_INDEX] = 30;
        song.cell[V_SUB][ROW_HIT] = (Cell){1, 16, 1, 0};
        song.mv[V_SUB][0] = (Mover){.shape = SH_SQUARE, .rate = 4, .target = TG_PARAM + (k ? P_INDEX : P_TUNE), .depth = k ? 30 : 50};
        from_top(b, lb, FR);
        int up[2] = {0, 0}; /* the first half and the second of the 1/2 note: its crossings, its edge */
        double edge[2] = {0, 0}, lev[2];
        for (int h = 0; h < 2; h++) {
            for (int i = h * BEAT + 4000; i < (h + 1) * BEAT; i++) {
                float x = lb[(i - 1) * NLANE + V_SUB], y = lb[i * NLANE + V_SUB];
                up[h] += x < 0.f && y >= 0.f, edge[h] += fabsf(y - x);
            }
            lev[h] = lane_rms(lb, V_SUB, h * BEAT + 4000, BEAT - 4000);
        }
        live_ok &= k ? edge[0] / lev[0] > 1.3 * edge[1] / lev[1] : up[0] > 3 * up[1]; /* two octaves apart: four times */
    }

    /* LEVEL by the kick, turned round: SUB draws back under it, a muted one too */
    only(V_SUB);
    song.param[V_SUB][P_DECAY] = 100;
    song.cell[V_KICK][ROW_HIT] = (Cell){1, 4, 1, 2};
    song.mute[V_KICK] = 1;
    from_top(a, la, FR);
    song.mv[V_SUB][1] = (Mover){.shape = SH_FOLLOW + V_KICK, .rate = 4, .target = TG_LEVEL, .depth = -100};
    from_top(b, lb, FR);
    double under = lane_rms(lb, V_SUB, BEAT / 2 + 200, 2000) / lane_rms(la, V_SUB, BEAT / 2 + 200, 2000);
    double clear = lane_rms(lb, V_SUB, BEAT / 2 - 4000, 3000) / lane_rms(la, V_SUB, BEAT / 2 - 4000, 3000);
    int duck = under < 0.4 && clear > 0.98;

    /* the kit morph: at 0 the song, at 100 the kit, sample for sample, between them neither; an empty kit is none */
    song_default();
    for (int v = 0; v < NFM; v++)
        fm_sound_load(v, 3 + v);
    song.vol[V_KICK] = 50, song.pan[V_PERC] = -80, song.drive[V_SNARE] = 40, song.master_drive = 30, song.hat_x[HX_SHINE] = 50;
    kit_save(4);
    Song other = song;
    from_top(a, NULL, FR);
    song_default();
    from_top(b, NULL, FR);
    memcpy(song.kit_param, other.kit_param, sizeof song.kit_param), memcpy(song.kit_fm_x, other.kit_fm_x, sizeof song.kit_fm_x);
    memcpy(song.kit_hat_x, other.kit_hat_x, sizeof song.kit_hat_x), memcpy(song.kit_vol, other.kit_vol, sizeof song.kit_vol);
    memcpy(song.kit_pan, other.kit_pan, sizeof song.kit_pan), memcpy(song.kit_drive, other.kit_drive, sizeof song.kit_drive);
    memcpy(song.kit_master_drive, other.kit_master_drive, sizeof song.kit_master_drive), song.kit_used[4] = 1;
    song.morph_to = 5;
    from_top(c, NULL, FR);
    int morph = !memcmp(b, c, sizeof b);
    song.morph = 50;
    from_top(c, NULL, FR);
    morph &= rms_diff(b, c, FR) > 0.01 && rms_diff(a, c, FR) > 0.01;
    song.morph = 100;
    from_top(c, NULL, FR);
    double far = rms_diff(a, c, FR);
    morph &= far < 1e-3;
    song.morph_to = 6;
    from_top(c, NULL, FR);
    morph &= rms_diff(b, c, FR) < 1e-5; /* (the faders have been there and back: their last bit may differ) */

    /* everything at once, as far as it goes: no more than full scale, nothing that isn't a number */
    int sane = 1;
    song.morph_to = 5;
    srand(5);
    for (int i = 0; i < 120; i++) {
        for (int v = 0; v < NV; v++)
            for (int k = 0; k < NMOVE; k++)
                song.mv[v][k] = (Mover){.shape = (uint8_t)(rand() % NSHAPE), .rate = (uint8_t)(rand() % NRATE), .seed = (uint8_t)i,
                                        .target = (uint8_t)(rand() % move_targets(v)), .depth = (int8_t)(rand() & 1 ? 100 : -100)};
        engine_set_playing(1);
        engine_render_io(NULL, c, BEAT);
        for (int n = 0; n < 2 * BEAT; n++)
            sane &= c[n] >= -1.f && c[n] <= 1.f;
    }
    engine_set_playing(0);

    /* kept in a kit and in the song; a song from before has none */
    kit_save(1);
    Song was = song;
    memset(song.mv, 0, sizeof song.mv);
    kit_load(1);
    snprintf(path, sizeof path, "%s/motion.sav", out);
    int kept = !memcmp(song.mv, was.mv, sizeof was.mv) && song_save(path);
    song_default();
    kept &= song_load(path) && !memcmp(song.mv, was.mv, sizeof was.mv) && song.morph_to == 5 && song.morph == 100;
    song.magic = 0x4849350eu;
    FILE *f = fopen(path, "wb");
    write_old_song(f, 7, SONG_V14_SIZE);
    int sized = ftell(f) == 12108; /* (what that version wrote) */
    fclose(f);
    song_default();
    int old = sized && song_load(path) && song.kit_used[4] && !song.mv[0][0].target && !song.kit_mv[1][0][0].target && !song.morph_to;

    /* the page: R2 + Y twice from the simple view; X chooses, a target is heard at once; Y turns the depth round; the morph */
    song_default();
    kit_save(2);
    ui_set_page(PAGE_SYNTH), ui_synth_full(0);
    ui_button(BTN_R2, 1), press(BTN_Y), press(BTN_Y), ui_button(BTN_R2, 0);
    for (int v = 0; v < NV; v++) /* wherever the script left the cursor */
        press(BTN_LEFT);
    mo_r = MO_SWITCH, press(BTN_DOWN);
    press(BTN_X), press(BTN_X);
    int at = -1;
    for (int v = 0; v < NV; v++)
        if (song.mv[v][0].target == TG_PAN && song.mv[v][0].depth == 30)
            at = v;
    press(BTN_DOWN), press(BTN_X), press(BTN_DOWN), press(BTN_X), press(BTN_DOWN), press(BTN_Y);
    int page = at >= 0 && song.mv[at][0].shape == SH_TRIANGLE && song.mv[at][0].rate == 3 && song.mv[at][0].depth == -30;
    for (int i = 0; i < 5; i++) /* over the switch, round to the morph */
        press(BTN_UP);
    press(BTN_A), press(BTN_Y);
    page &= song.morph_to == 3 && song.morph == 100;
    press(BTN_A);
    page &= song.morph_to == 0;
    page &= ui_midi_cc(0, 1, 64) && song.morph == 50;

    /* a picture of it at work, the kick's switched off, the cursor on a wave */
    static uint32_t fb[SCREEN_W * SCREEN_H];
    song.morph_to = 3, song.morph = 35;
    memset(song.mv, 0, sizeof song.mv);
    song.mv[V_SUB][0] = (Mover){.shape = SH_FOLLOW + V_KICK, .rate = 7, .target = TG_LEVEL, .depth = -70};
    song.mv[V_SUB][1] = (Mover){.shape = SH_SINE, .rate = 9, .target = TG_PARAM + P_INDEX, .depth = 45};
    song.mv[V_KICK][0] = (Mover){.shape = SH_RISE, .rate = 1, .target = TG_PARAM + P_DECAY, .depth = 25};
    song.mv[V_SNARE][0] = (Mover){.shape = SH_RANDOM, .rate = 11, .seed = 2, .target = TG_PARAM + NPARAM + FX_RATIO2, .depth = 60};
    song.mv[V_SNARE][1] = (Mover){.shape = SH_DRIFT, .rate = 13, .seed = 1, .target = TG_SEND, .depth = 40};
    song.mv[V_PERC][0] = (Mover){.shape = SH_PATTERN, .rate = 2, .seed = 4, .target = TG_PARAM + P_TUNE, .depth = 50};
    song.mv[V_PERC][1] = (Mover){.shape = SH_TRIANGLE, .rate = 6, .target = TG_PAN, .depth = 80};
    song.mv[V_HAT][0] = (Mover){.shape = SH_RANDOM, .rate = 11, .target = TG_PARAM + H_SAMPLE, .depth = 100};
    song.mv[V_KICK][0].off = 1, syn_v = V_PERC, mo_r = MO_MOD0 + MO_SHAPE;
    engine_set_playing(1);
    ui_tick(2000);
    for (int i = 0; i < 45; i++)
        engine_render_io(NULL, a, RATE / 30), ui_tick(33), ui_draw(fb);
    engine_set_playing(0);
    snprintf(path, sizeof path, "%s/synth_motion.ppm", out);
    write_ppm(path, fb);

    printf("motion: shapes %d; at each hit, the same from the top %d, off the sound as it was %d; as it rings %d; the kick ducks "
           "the bass %d (%.2f, clear %.2f); morph %d (%.5f); all at once in range %d; kept %d, an older song has none %d; the page "
           "%d (want 1: %d)\n", shapes, hit, off, live_ok, duck, under, clear, morph, far, sane, kept, old, page,
           shapes && hit && off && live_ok && duck && morph && sane && kept && old && page);
    ui_synth_full(1);
    ui_set_page(PAGE_PATTERN);
    song_default();
    engine_init(RATE);
}

/* the switch of a voice's MOTION: off, the voice is sample for sample as with none of it, whatever is set, the morph too,
 * and switched off as it plays from the next hit on; all of it is kept, in the kit and the song as well */
static void test_motion_off(const char *out)
{
    enum { BEAT = RATE / 2, FR = 200 * 441 };
    static float a[2 * FR], b[2 * FR], c[2 * FR], la[NLANE * FR], lb[NLANE * FR];
    static const float *const none[NV];
    static const int offs[NV];
    char path[512];
    enum { N = 60 * 441 };
    int heard = 0, tried = 0, most = 0;
    double off_by = 0;
    song_default();
    for (int v = 0; v < NV; v++) {
        for (int r = 0; r < NROW; r++)
            song.cell[v][r].on = r == ROW_HIT;
        song.cell[v][ROW_HIT] = (Cell){1, 4, 1, 0};
        song.send[v] = 20, song.vol[v] = 60;
        most = move_targets(v) > most ? move_targets(v) : most;
    }
    song.bpm = 120.f;
    kit_save(0); /* the morph's: another sound */
    for (int v = 0; v < NV; v++) {
        for (int p = 0; p < P_STUT; p++)
            song.kit_param[0][v][p] = clampi(song.param[v][p] + 20, param_def(v, p)->min, param_max(v, p));
        song.kit_drive[0][v] = 50; /* (its faders as they are: one moved comes to rest a rounding away) */
    }
    from_top(a, la, N);
    for (int t = 1; t < most; t++) { /* each target, on every voice that has it */
        song.morph_to = 1, song.morph = t % 2 ? 70 : 0;
        for (int v = 0; v < NV; v++) {
            int n = move_targets(v) - 1;
            song.mv[v][0] = (Mover){.shape = SH_SQUARE, .rate = 7, .target = (uint8_t)(1 + (t - 1) % n), .depth = 90};
            song.mv[v][1] = (Mover){.shape = (uint8_t)(t % NSHAPE), .rate = 9, .target = (uint8_t)(1 + (t + 3) % n), .depth = -70};
        }
        from_top(b, lb, N);
        for (int v = 0; v < NV; v++) {
            int other = 0;
            for (int i = 0; i < N; i++)
                other |= la[i * NLANE + v] != lb[i * NLANE + v];
            heard += other, tried++;
        }
        for (int v = 0; v < NV; v++)
            song.mv[v][0].off = 1;
        from_top(b, lb, N);
        for (int i = 0; i < 2 * N; i++)
            off_by = fmax(off_by, fabs(a[i] - b[i]));
        for (int i = 0; i < NLANE * N; i++)
            off_by = fmax(off_by, fabs(la[i] - lb[i]));
        memset(song.mv, 0, sizeof song.mv);
    }
    int exact = off_by < 1e-12; /* (what an echo leaves of the run before) */
    double faders = 0; /* and with the morph's faders elsewhere */
    for (int v = 0; v < NV; v++)
        song.kit_vol[0][v] = 90;
    song.morph = 70;
    from_top(b, NULL, N);
    for (int v = 0; v < NV; v++)
        song.mv[v][0].off = 1;
    from_top(b, NULL, N);
    for (int i = 0; i < 2 * N; i++)
        faders = fmax(faders, fabs(a[i] - b[i]));
    exact &= faders < 1e-4;

    /* as it plays: PERC's TUNE, LEVEL and the morph switched off in the second beat, from the third on the plain sound, and
     * on again it moves; the kick beside it goes on moving */
    double gone = 0, back = 0;
    for (int run = 0; run < 2; run++) {
        only(V_PERC), song.param[V_PERC][P_DECAY] = 5;
        song.kit_used[0] = 0;
        if (run) {
            song.mv[V_PERC][0] = (Mover){.shape = SH_SQUARE, .rate = 0, .target = TG_PARAM + P_TUNE, .depth = 60};
            song.mv[V_PERC][1] = (Mover){.shape = SH_SQUARE, .rate = 0, .target = TG_LEVEL, .depth = -40};
        }
        from_top(c, NULL, 441); /* (settled) */
        engine_init(RATE), engine_set_playing(1);
        for (int i = 0; i < FR; i += 441) {
            song.mv[V_PERC][0].off = i >= BEAT * 3 / 2 && i < BEAT * 5 / 2;
            engine_render_mc(NULL, none, offs, c + 2 * i, (run ? lb : la) + NLANE * i, 0, 0, 441);
        }
        engine_set_playing(0);
    }
    for (int i = 0; i < BEAT / 2; i++) {
        gone = fmax(gone, fabs(la[(2 * BEAT + i) * NLANE + V_PERC] - lb[(2 * BEAT + i) * NLANE + V_PERC]));
        back = fmax(back, fabs(la[(3 * BEAT + i) * NLANE + V_PERC] - lb[(3 * BEAT + i) * NLANE + V_PERC]));
    }
    int live_ok = gone < 1e-4 && back > 0.02;

    /* kept in the kit, the song and a sound of one's own; a ready-made sound leaves the switch as it is, and brings its own */
    song_default();
    fm_sound_load(V_SUB, NSOUND_STILL), song.mv[V_SUB][0].off = 1;
    fm_sound_load(V_SUB, NSOUND_STILL + 1);
    int kept = song.mv[V_SUB][0].off && song.mv[V_SUB][0].shape == SH_DRIFT && !move_on(V_SUB);
    Song was = song;
    kit_save(1), memset(song.mv, 0, sizeof song.mv), kit_load(1);
    snprintf(path, sizeof path, "%s/motion_off.sav", out);
    kept &= !memcmp(song.mv, was.mv, sizeof was.mv) && song_save(path);
    song_default();
    kept &= song_load(path) && !memcmp(song.mv, was.mv, sizeof was.mv);

    /* the page: off by B, on by X, Y either way, all of it there still; with nothing set, on gives it something; undo */
    song_default(), undo_reset(), ui_set_page(PAGE_SYNTH);
    int view = syn_view;
    syn_view = SYN_MOTION, syn_v = V_SNARE, mo_r = MO_SWITCH;
    Mover set = {.shape = SH_DRIFT, .rate = 3, .target = TG_PAN, .depth = 20};
    song.mv[V_SNARE][1] = set;
    press(BTN_B);
    int page = !move_on(V_SNARE) && !memcmp(&song.mv[V_SNARE][1], &set, sizeof set);
    press(BTN_B), page &= !move_on(V_SNARE);
    press(BTN_X), page &= move_on(V_SNARE) && !song.mv[V_SNARE][0].target;
    press(BTN_A), press(BTN_R2), press(BTN_L2), page &= move_on(V_SNARE); /* no other button is the switch */
    press(BTN_Y), page &= !move_on(V_SNARE);
    ui_button(BTN_R2, 1), press(BTN_L1), ui_button(BTN_R2, 0), page &= move_on(V_SNARE);
    press(BTN_RIGHT), press(BTN_X), page &= syn_v == V_PERC && song.mv[V_PERC][0].target && song.mv[V_PERC][0].depth && move_on(V_PERC);
    press(BTN_DOWN), press(BTN_DOWN), press(BTN_X), page &= song.mv[V_PERC][0].shape == SH_TRIANGLE; /* WAVE: two down */
    memset(song.mv[V_PERC], 0, sizeof song.mv[V_PERC]), song.mv[V_PERC][0].off = 1; /* off with nothing set: a first choice is heard */
    press(BTN_UP), press(BTN_X), page &= move_on(V_PERC);
    syn_view = view, song_default(), undo_reset(), engine_init(RATE), ui_set_page(PAGE_PATTERN);

    printf("motion off: heard on %d of %d targets, off the sound as without it %d; as it plays gone at the next hit %d (%.6f, on again "
           "%.3f); kept %d; the page %d (want 1: %d)\n", heard, tried, exact, live_ok, gone, back, kept, page,
           heard > tried * 3 / 4 && exact && live_ok && kept && page);
}

/* ---- FM percussion: SNAP, FM.BY and SCAN */
static double edge_of(const float *l, int v, int from, int n) /* how bright, whatever the level */
{
    double d = 0, e = 1e-9;
    for (int i = from + 1; i < from + n; i++)
        d += fabs(l[i * NLANE + v] - l[(i - 1) * NLANE + v]), e += fabs(l[i * NLANE + v]);
    return d / e;
}
static void test_perc(const char *out)
{
    enum { BEAT = RATE / 2, FR = 200 * 441, MS = RATE / 1000 };
    static float a[2 * FR], b[2 * FR], la[NLANE * FR], lb[NLANE * FR];
    char path[512];

    /* SNAP: the first milliseconds brighter, on each FM drum; the body after them as it was */
    int snap = 1;
    for (int v = 0; v < NFM; v++) {
        only(v);
        song.param[v][P_NOISE] = 0;
        from_top(a, la, FR);
        song.fm_x[v][FX_SNAP] = 100;
        from_top(b, lb, FR);
        double at = edge_of(lb, v, 0, 5 * MS) / edge_of(la, v, 0, 5 * MS);
        double level = lane_rms(lb, v, 30 * MS, 100 * MS) / lane_rms(la, v, 30 * MS, 100 * MS);
        snap &= at > 1.3 && level > 0.9 && level < 1.1;
    }

    /* FM.BY: PERC bent by the kick where the two meet, a muted one too, and as it was where they don't */
    only(V_PERC);
    song.param[V_PERC][P_DECAY] = 45;
    song.cell[V_PERC][ROW_HIT] = (Cell){1, 4, 1, 0};
    song.cell[V_KICK][ROW_HIT] = (Cell){1, 8, 1, 0};
    song.param[V_KICK][P_DECAY] = 20;
    song.param[V_KICK][P_NOISE] = 0;
    song.mute[V_KICK] = 1;
    from_top(a, la, FR);
    song.fm_x[V_PERC][FX_BY] = V_KICK + 1;
    from_top(b, lb, FR);
    int by = !memcmp(a, b, sizeof a); /* (no FM.AMT yet: nothing) */
    song.fm_x[V_PERC][FX_AMT] = 80;
    from_top(b, lb, FR);
    double met = 0, apart = 0;
    for (int i = 0; i < BEAT / 2; i++) {
        met += fabs(la[i * NLANE + V_PERC] - lb[i * NLANE + V_PERC]);
        apart += fabs(la[(BEAT + i) * NLANE + V_PERC] - lb[(BEAT + i) * NLANE + V_PERC]);
    }
    by &= met > 50. && apart < 1e-3 * met;

    /* SCAN: needs MICRO; at 1 each grain is the attack again, so one is like the next; at 100 it has moved on */
    only(V_PERC);
    int *P = song.param[V_PERC], *X = song.fm_x[V_PERC];
    P[P_DECAY] = 95, P[P_GLITCH] = P[P_NOISE] = 0, P[P_INDEX] = 60, P[P_SWEEP] = 40;
    song.cell[V_PERC][ROW_HIT] = (Cell){1, 16, 1, 0};
    from_top(a, NULL, FR);
    X[FX_SCAN] = 50;
    from_top(b, NULL, FR);
    int scan = !memcmp(a, b, sizeof a);
    X[FX_MICRO] = 3;
    double like[2];
    int step = (int)(RATE * 15.f / song.bpm / 4.f);
    for (int k = 0; k < 2; k++) {
        X[FX_SCAN] = k ? 100 : 1;
        from_top(b, lb, FR);
        like[k] = 0;
        for (int g = 2; g < 10; g++) {
            double xy = 0, xx = 1e-12, yy = 1e-12;
            for (int i = 20; i < step - 20; i++) {
                double x = lb[(g * step + i) * NLANE + V_PERC], y = lb[((g + 1) * step + i) * NLANE + V_PERC];
                xy += x * y, xx += x * x, yy += y * y;
            }
            like[k] += xy / sqrt(xx * yy) / 8;
        }
    }
    scan &= like[0] > 0.95 && like[1] < 0.7;

    /* everything as far as it goes, drums bending each other round in a ring: in range, and it dies away */
    int sane = 1;
    srand(11);
    for (int i = 0; i < 150; i++) {
        song_default();
        for (int v = 0; v < NFM; v++) {
            for (int p = 0; p < nparam(v); p++)
                *param_ptr(v, p) = param_def(v, p)->min + rand() % (param_max(v, p) - param_def(v, p)->min + 1);
            song.fm_x[v][FX_SNAP] = song.fm_x[v][FX_AMT] = 100, song.fm_x[v][FX_BY] = i & 1 ? (v + 1) % NFM + 1 : 1 + rand() % NV;
            song.fm_x[v][FX_MICRO] = 1 + rand() % 12, song.param[v][P_DECAY] = rand() % 30;
        }
        engine_set_playing(1);
        engine_render_io(NULL, b, BEAT);
        for (int n = 0; n < 2 * BEAT; n++)
            sane &= fabsf(b[n]) <= 1.f;
        engine_set_playing(0);
    }
    engine_render_io(NULL, b, FR), engine_render_io(NULL, b, FR);
    sane &= fabsf(b[2 * FR - 2]) < 1e-3f;

    /* a ready-made sound brings its modulators and takes them away again; ones set by hand stay */
    song_default();
    fm_sound_load(V_SNARE, NSOUND_STILL);
    int brought = song.mv[V_SNARE][0].target != 0;
    fm_sound_load(V_SNARE, 1);
    brought &= !song.mv[V_SNARE][0].target;
    Mover mine = {.shape = SH_DRIFT, .rate = 3, .target = TG_PAN, .depth = 20};
    song.mv[V_SNARE][1] = mine;
    fm_sound_load(V_SNARE, NSOUND - 1);
    brought &= !song.mv[V_SNARE][0].target && !memcmp(&song.mv[V_SNARE][1], &mine, sizeof mine);
    for (int v = 0; v < NFM; v++)
        for (int i = NSOUND_STILL; i < NSOUND; i++) {
            song_default(), fm_sound_load(v, i);
            brought &= song.mv[v][0].target > 0 && song.mv[v][0].target < move_targets(v) && song.mv[v][1].target < move_targets(v);
        }

    /* a song from MOTION's version, with seven extras, keeps everything it had */
    song_default();
    song.mv[V_HAT][1] = mine, song.morph = 40, song.kit_fm_x[7][V_PERC][FX_CLICK] = 33, song.fm_x[V_KICK][FX_CLICK] = 44;
    song.magic = 0x4849350fu;
    snprintf(path, sizeof path, "%s/v15.sav", out);
    FILE *f = fopen(path, "wb");
    write_old_song(f, 7, SONG_V16_SIZE);
    int old = ftell(f) == 12836;
    fclose(f);
    song_default();
    old &= song_load(path) && !memcmp(&song.mv[V_HAT][1], &mine, sizeof mine) && song.morph == 40 && song.fm_x[V_KICK][FX_CLICK] == 44 &&
           song.kit_fm_x[7][V_PERC][FX_CLICK] == 33 && !song.kit_fm_x[7][V_PERC][FX_SNAP];

    printf("percussion: SNAP %d; FM.BY %d; SCAN %d (%.2f, %.2f like the next); all at once in range %d; sounds bring their "
           "modulators %d; an older song whole %d (want 1: %d)\n", snap, by, scan, like[0], like[1], sane, brought, old,
           snap && by && scan && sane && brought && old);

    /* a picture of the settings after the first nine */
    static uint32_t fb[SCREEN_W * SCREEN_H];
    song_default();
    for (int v = 0; v < NFM; v++)
        fm_sound_load(v, NSOUND - 2 + v % 2);
    ui_set_page(PAGE_SYNTH), ui_synth_full(1);
    for (int v = 0; v < NV; v++) /* from wherever the cursor was, to the hat's last and across to an FM voice */
        press(BTN_LEFT);
    for (int i = 0; i < NPARAM; i++)
        press(BTN_DOWN);
    ui_tick(2000), ui_draw(fb);
    snprintf(path, sizeof path, "%s/synth_more.ppm", out);
    write_ppm(path, fb);

    /* to listen to: each new sound for two bars, with the beat it is made for */
    static int16_t pcm[2 * NFM * 4 * 4 * RATE];
    int n = 0, len = 400 * 441;
    static float o[2 * 400 * 441];
    for (int v = 0; v < NFM; v++)
        for (int i = NSOUND_STILL; i < NSOUND; i++, n += len) {
            song_default(), song.bpm = 120.f;
            fm_sound_load(v, i);
            from_top(o, NULL, len);
            for (int k = 0; k < 2 * len; k++)
                pcm[2 * n + k] = (int16_t)(32767.f * o[k]);
        }
    snprintf(path, sizeof path, "%s/fm_motion.wav", out);
    write_wav(path, pcm, n);
    song_default();
    engine_init(RATE);
}

/* FM.BY on the INPUT: nothing with none plugged in, the input's sound with one, the same with the drums on outputs of
 * their own; random sounds never choose it, and a save keeps it */
static void test_by_input(const char *out)
{
    enum { FR = 200 * 441 };
    static float tone[2 * FR], r[4][2 * FR];
    char path[512], name[16];
    for (int i = 0; i < FR; i++)
        tone[2 * i] = tone[2 * i + 1] = 0.5f * sinf(6.2831853f * 330.f * i / RATE);
    for (int k = 0; k < 4; k++) { /* off; on with no input; with one; with one, the multichannel way */
        only(V_PERC);
        song.fm_x[V_PERC][FX_AMT] = 80, song.fm_x[V_PERC][FX_BY] = k ? BY_INPUT : 0;
        top_in = k > 1 ? tone : NULL, top_plain = k < 3;
        from_top(r[k], NULL, FR);
    }
    top_in = NULL, top_plain = 0;
    double d = 0;
    for (int i = 0; i < 2 * FR; i++)
        d += fabs(r[2][i] - r[1][i]);
    int none = !memcmp(r[0], r[1], sizeof r[0]), heard = d > 50., mc = !memcmp(r[2], r[3], sizeof r[2]);

    param_format(V_PERC, NPARAM + FX_BY, name, sizeof name);
    snprintf(path, sizeof path, "%s/by_input.sav", out);
    song_save(path), song_default();
    int kept = !strcmp(name, "INPUT") && song_load(path) && song.fm_x[V_PERC][FX_BY] == BY_INPUT;
    int dice = 1;
    for (int i = 0; i < 200; i++) {
        ui_randomize_sounds();
        for (int v = 0; v < NFM; v++)
            dice &= song.fm_x[v][FX_BY] <= NV;
    }
    song_default();
    printf("fm by the input: none plugged in nothing %d, heard %d, the same with outputs of their own %d, kept %d, never by "
           "chance %d (want 1: %d)\n", none, heard, mc, kept, dice, none && heard && mc && kept && dice);
}

/* ---- FILL */
/* bars of the song from its top: each drum's hits and stutters by the quarter of the bar */
static void fill_count(int bars, int hits[NV][4], int stuts[NV][4])
{
    static int16_t pcm[2 * 6000]; /* a step at 120 BPM */
    memset(hits, 0, NV * sizeof *hits), memset(stuts, 0, NV * sizeof *stuts);
    engine_set_playing(0), engine_set_playing(1);
    for (int s = 0; s < 16 * bars; s++) {
        uint32_t h[NV], t[NV];
        for (int v = 0; v < NV; v++)
            h[v] = live.row_count[v][ROW_HIT], t[v] = live.row_count[v][ROW_STUT];
        engine_render(pcm, s ? RATE / 8 : RATE / 16); /* (from the middle of a step to the next one's) */
        for (int v = 0; v < NV; v++)
            hits[v][s % 16 / 4] += (int)(live.row_count[v][ROW_HIT] - h[v]), stuts[v][s % 16 / 4] += (int)(live.row_count[v][ROW_STUT] - t[v]);
    }
    engine_set_playing(0);
}
static void test_fill(const char *out)
{
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    int h0[NV][4], s0[NV][4], h1[NV][4], s1[NV][4], h2[NV][4], s2[NV][4];
    song_default(), song.bpm = 120.f;
    for (int v = 0; v < NV; v++) { /* four on the floor, nothing else */
        song.param[v][P_GLITCH] = 0;
        for (int r = 0; r < NROW; r++)
            song.cell[v][r] = (Cell){r == ROW_HIT, 4, 1, 0};
    }
    Song was = song;
    fill_count(4, h0, s0);
    ui_button(BTN_R2, 1), ui_button(BTN_L2, 1);
    int hold = live.fill && !live.filter_held;
    fill_count(4, h1, s1);
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/fill.ppm", out), write_ppm(path, fb);
    ui_button(BTN_R2, 0), hold &= live.fill;
    ui_button(BTN_L2, 0), hold &= !live.fill && !live.filter_held;
    ui_button(BTN_L2, 1), ui_button(BTN_R2, 1), hold &= !live.fill && live.filter_held; /* L2 first: the sweep */
    ui_button(BTN_R2, 0), ui_button(BTN_L2, 0), hold &= !live.filter_held;
    ui_midi_cc(0, 69, 127), hold &= live.fill, ui_midi_cc(0, 69, 0), hold &= !live.fill;
    ui_midi_cc(0, 69, 127), ui_midi_gone(), hold &= !live.fill;
    fill_count(4, h2, s2);
    int plain = !memcmp(h0, h2, sizeof h0) && !memcmp(s0, s2, sizeof s0) && !memcmp(&was, &song, sizeof song);
    int more = 1;
    for (int v = 0; v < NV; v++) {
        int first = h1[v][0] + h1[v][1], last = h1[v][2] + h1[v][3];
        more &= first == h0[v][0] + h0[v][1]; /* the bar's first half keeps its hits */
        more &= v == V_SUB ? last == h0[v][2] + h0[v][3] && !s1[v][3] : last > h0[v][2] + h0[v][3] && s1[v][3] > s1[v][0];
    }

    /* a step that hardly ever plays, and one for the fourth time round: always, in a fill */
    lane_set_steps(V_KICK, 1);
    song.st.lock[V_KICK][cell_step_bit(V_KICK, ROW_HIT, 0)].skip = 95;
    lane_set_steps(V_SNARE, 1);
    song.st.lock[V_SNARE][cell_step_bit(V_SNARE, ROW_HIT, 0)].cond = NCOND - 2;
    fill_count(8, h0, s0);
    live.fill = 1, fill_count(8, h1, s1), live.fill = 0;
    int all = h0[V_KICK][0] <= 4 && h0[V_SNARE][0] < 8 && h1[V_KICK][0] == 8 && h1[V_SNARE][0] == 8;
    printf("fill: held on L2 with R2 or by CC 69, let go it is off %d; more hits and stutters to the bar's end, SUB as it was %d; every "
           "CHANCE and COND plays %d (kick %d then %d, snare %d then %d); off it is the beat as it was %d (want 1: %d)\n",
           hold, more, all, h0[V_KICK][0], h1[V_KICK][0], h0[V_SNARE][0], h1[V_SNARE][0], plain, hold && more && all && plain);
    song_default(), undo_reset();
    engine_init(RATE);
}

/* ---- UNDO and RECORD */
static void chord(int b) { ui_button(BTN_R2, 1), press(b), ui_button(BTN_R2, 0); }
/* whether SONG's cursor is on kit k: only there does X save it */
static int kit_at(int k)
{
    Song was = song;
    press(BTN_X);
    int at = song.kit_used[k] && !was.kit_used[k];
    song = was;
    return at;
}
/* the kits' names: Y on a kit, typed, shown, kept in the song, cleared with the kit, undone */
static void test_names(const char *out)
{
    static uint32_t fb[SCREEN_W * SCREEN_H];
    char path[512];
    song_default(), undo_reset(), engine_set_playing(0);
    ui_set_page(PAGE_SONG);
    sg_cur = 0;
    for (int i = 0; i < 40 && !kit_at(0); i++)
        press(BTN_RIGHT);
    press(BTN_Y);
    int name = !np_is_open(); /* an empty one has none */
    kit_save(0), kit_save(1);
    press(BTN_Y);
    name &= np_is_open();
    press(BTN_A);
    for (int i = 0; i < 5; i++) /* KIT-1 */
        press(BTN_B);
    press(BTN_A), press(BTN_RIGHT), press(BTN_A), press(BTN_START); /* AB */
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/kit_name.ppm", out), write_ppm(path, fb);
    int bars = live.playing;
    press(BTN_START);
    name &= !np_is_open() && !strcmp(song.kit_name[0], "AB") && live.playing == bars;
    press(BTN_Y), press(BTN_B), press(BTN_Y), press(BTN_MENU);
    name &= !np_is_open() && !strcmp(song.kit_name[0], "AB");
    press(BTN_X), name &= !strcmp(song.kit_name[0], "AB"); /* saved over: the name stays */
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/song_kits.ppm", out), write_ppm(path, fb);
    snprintf(path, sizeof path, "%s/names.sav", out);
    int kept = song_save(path);
    chord(BTN_Y);
    kept &= !song.kit_name[0][0] && !song.kit_used[0];
    chord(BTN_L1), kept &= !strcmp(song.kit_name[0], "AB") && song.kit_used[0];
    song_default(), kept &= song_load(path) && !strcmp(song.kit_name[0], "AB") && !song.kit_name[1][0];

    /* a name with no end, or not one at all, in the file; a song from before the names */
    memset(song.kit_name[0], 'X', KIT_NAME), memset(song.kit_name[1], 0xff, KIT_NAME);
    song_save(path), song_default();
    int file = song_load(path) && strlen(song.kit_name[0]) == KIT_NAME - 1 && !song.kit_name[1][0];
    song.magic = 0x48493510u, song.morph = 40;
    FILE *f = fopen(path, "wb");
    file &= f != NULL;
    write_old_song(f, NFMX, SONG_V16_SIZE), fclose(f);
    song_default();
    file &= song_load(path) && song.morph == 40 && song.kit_used[0] && !song.kit_name[0][0];
    printf("kit names: typed %d, kept and undone %d, a bad file and an older one %d (want 1: %d)\n", name, kept, file, name && kept && file);
    song_default(), undo_reset(), ui_set_page(PAGE_PATTERN);
}

/* the lanes' rates: how many steps go by, Euclidean and set by hand, evenly, in time with the 16ths; kept in the pattern slots
 * and the save; 1/16 is as it was; the pop-up's row */
static int lane_hits(int v, int steps, int *even)
{
    static float o[2 * 64];
    int n = 0, last = -1, frames = (int)(RATE * 15.f / song.bpm) * steps - 64, lo = 1 << 30, hi = 0;
    engine_set_playing(0), engine_set_playing(1);
    for (int f = 0; f < frames; f += 64) {
        uint32_t was = live.trig_count[v];
        engine_render_io(NULL, o, 64);
        if (live.trig_count[v] == was)
            continue;
        n += (int)(live.trig_count[v] - was);
        if (last >= 0)
            lo = f - last < lo ? f - last : lo, hi = f - last > hi ? f - last : hi;
        last = f;
    }
    engine_set_playing(0);
    *even = hi - lo <= 128;
    return n;
}
static void test_rate(const char *out, uint32_t *fb)
{
    static const int want[NLRATE] = {8, 16, 24, 32, 48, 64, 96, 128, 256}; /* in four bars */
    char path[512];
    int counts = 1, even;
    for (int how = 0; how < 2; how++)
        for (int k = 0; k < NLRATE; k++) {
            steps_default();
            for (int r = 0; r < NROW; r++)
                song.cell[V_KICK][r] = (Cell){r == ROW_HIT, 1, 1, 0};
            lane_set_steps(V_KICK, how);
            song.rate[V_KICK] = (int8_t)(k + RATE_SLOW);
            int n = lane_hits(V_KICK, 64, &even);
            if (n != want[k] || !even)
                counts = 0, printf("  %s %s: %d steps in four bars, not %d; even %d\n", how ? "STEPS" : "EUCLID", lane_rate_names[k], n, want[k], even);
        }
    /* pattern dependent: A at 1/8T, B at 1/16; the save has both; a bad file and one from before are at 1/16 */
    steps_default();
    song.rate[V_SNARE] = -1, slot_save(0);
    song.rate[V_SNARE] = 0, slot_save(1);
    slot_load(0);
    int slots = song.rate[V_SNARE] == -1;
    slot_load(1), slots &= !song.rate[V_SNARE];
    slot_load(0), song.rate[V_HAT] = 99;
    snprintf(path, sizeof path, "%s/rate.sav", out);
    slots &= song_save(path), song_default();
    slots &= song_load(path) && song.rate[V_SNARE] == -1 && song.rate[V_HAT] == RATE_FAST && song.slot_rate[0][V_SNARE] == -1 && !song.slot_rate[1][V_SNARE];
    song.magic = 0x48493511u;
    FILE *f = fopen(path, "wb");
    write_old_song(f, NFMX, SONG_V17_SIZE), fclose(f);
    song_default();
    slots &= song_load(path) && !song.rate[V_SNARE] && song.slot_used[1];
    /* the pop-up, in either sequencer */
    steps_default(), undo_reset();
    ui_button(BTN_B, 1), press(BTN_START), ui_button(BTN_B, 0);
    int v = 0;
    press(BTN_DOWN), press(BTN_RIGHT);
    while (v < NV - 1 && !song.rate[v])
        v++;
    int pop = song.rate[v] == 1;
    for (int i = 0; i < 12; i++)
        press(BTN_LEFT);
    pop &= song.rate[v] == RATE_SLOW;
    press(BTN_A), pop &= !song.rate[v];
    press(BTN_LEFT), press(BTN_LEFT), press(BTN_UP), press(BTN_A), press(BTN_DOWN); /* 1/8; STEPS, the rate stays */
    pop &= song.st.seq[v] && song.rate[v] == -2;
    engine_set_playing(1);
    static float o[2 * RATE];
    for (int i = 0; i < 60; i++)
        engine_render_io(NULL, o, RATE / 30), ui_tick(33), ui_draw(fb);
    snprintf(path, sizeof path, "%s/rate.ppm", out), write_ppm(path, fb);
    press(BTN_B);
    song.rate[V_HAT] = 1, song.rate[V_SUB] = -4;
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/rate_page.ppm", out), write_ppm(path, fb);
    engine_set_playing(0);
    printf("lane rates: nine of them, Euclidean and steps %d; in the pattern slots and the save %d; the pop-up %d (want 1: %d)\n", counts,
           slots, pop, counts && slots && pop);
    steps_default(), song_default();
}

/* COMP: the hits two drums play over `steps` 16ths, and how many fall together */
static void comp_play(int a, int b, int steps, int *na, int *nb, int *both)
{
    static float o[2 * 64];
    int frames = (int)(RATE * 15.f / song.bpm) * steps - 64;
    *na = *nb = *both = 0;
    engine_set_playing(0), engine_set_playing(1);
    for (int f = 0; f < frames; f += 64) {
        uint32_t ta = live.row_count[a][ROW_HIT], tb = live.row_count[b][ROW_HIT];
        engine_render_io(NULL, o, 64);
        int ha = live.row_count[a][ROW_HIT] != ta, hb = live.row_count[b][ROW_HIT] != tb;
        *na += ha, *nb += hb, *both += ha && hb;
    }
    engine_set_playing(0);
}
static void comp_cells(int k, int same) /* a KICK and a SNARE, another pair each k */
{
    static const unsigned char len[] = {16, 12, 13, 7, 15, 9};
    steps_default();
    song.bpm = 240.f;
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++)
            song.cell[v][r].on = 0;
    int n = same ? 16 : len[k % 6];
    song.cell[V_KICK][ROW_HIT] = (Cell){1, 16, (uint8_t)(3 + k % 6), (uint8_t)(k % 5)};
    song.cell[V_SNARE][ROW_HIT] = (Cell){1, (uint8_t)n, (uint8_t)(same ? 4 + k % 4 : n / 2), (uint8_t)(k % 3)};
    lane_set_steps(V_SNARE, k & 1), lane_set_steps(V_KICK, k >> 1 & 1);
}
static void test_comp(const char *out, uint32_t *fb)
{
    static int16_t a[2 * 4 * RATE], b[2 * 4 * RATE];
    char path[512];
    int na, nb, both, n0, m0, clash, avoid = 1, gaps = 1, met = 0;
    /* OFF: the rows are as they are, whatever WITH says */
    int off = 1;
    for (int k = 0; k < 12; k++) {
        comp_cells(k, 0);
        song.rate[V_SNARE] = (int8_t)(k % 3 - 1), song.rate[V_KICK] = (int8_t)(k % 4 == 3 ? -2 : 0);
        for (int v = 0; v < NV; v++)
            song.comp_with[v] = (uint8_t)((v + k) % (NV - 1));
        for (int v = 0; v < NV; v++) { /* the row as it is */
            signed char from[MAX_STEPS];
            off &= !comp_row(v, k, from);
            for (int i = 0, n = song.cell[v][ROW_HIT].steps; i < n; i++)
                off &= (from[i] == i) == (song.cell[v][ROW_HIT].on && cell_hit(v, ROW_HIT, k * n + i));
        }
        comp_play(V_SNARE, V_KICK, 96, &n0, &m0, &clash);
        met += clash;
        song.comp_with[V_SNARE] = (V_KICK - V_SNARE - 1 + NV) % NV;
        for (int c = COMP_AVOID; c <= COMP_GAPS; c++) {
            song.comp[V_SNARE] = (uint8_t)c;
            comp_play(V_SNARE, V_KICK, 96, &na, &nb, &both);
            int ok = !both && nb == m0 && (c == COMP_GAPS ? na >= n0 - clash : na == n0 - clash);
            if (!ok)
                avoid = 0, printf("  COMP %s, case %d: %d of %d hits, %d together of %d\n", comp_names[c], k, na, n0, both, clash);
        }
        /* where there is room, every hit is kept; and both ways round they never wait for each other */
        comp_cells(k, 1);
        comp_play(V_SNARE, V_KICK, 64, &n0, &m0, &clash);
        song.comp_with[V_SNARE] = (V_KICK - V_SNARE - 1 + NV) % NV, song.comp[V_SNARE] = COMP_GAPS;
        comp_play(V_SNARE, V_KICK, 64, &na, &nb, &both);
        if (both || na != n0 || nb != m0)
            gaps = 0, printf("  COMP GAPS, case %d: %d hits of %d, %d together\n", k, na, n0, both);
    }
    /* no room: left out, not on top; the pattern itself is never written to */
    comp_cells(0, 1);
    song.cell[V_KICK][ROW_HIT].hits = 16, song.comp[V_SNARE] = COMP_GAPS, song.comp_with[V_SNARE] = (V_KICK - V_SNARE - 1 + NV) % NV;
    Song was = song;
    comp_play(V_SNARE, V_KICK, 32, &na, &nb, &both);
    gaps &= !na && nb == 32 && !memcmp(was.cell, song.cell, sizeof was.cell) && !memcmp(&was.st, &song.st, sizeof was.st);
    /* it hears the row as set: the other's own COMP, a CHANCE and a COND are nothing to it; muted or off, it isn't heard */
    comp_cells(0, 1);
    song.cell[V_KICK][ROW_HIT] = song.cell[V_SNARE][ROW_HIT] = (Cell){1, 4, 1, 0};
    song.comp_with[V_SNARE] = (V_KICK - V_SNARE - 1 + NV) % NV, song.comp_with[V_KICK] = (V_SNARE - V_KICK - 1 + NV) % NV;
    song.comp[V_SNARE] = song.comp[V_KICK] = COMP_AVOID;
    comp_play(V_SNARE, V_KICK, 32, &na, &nb, &both);
    int hears = !na && !nb; /* both stand aside */
    song.comp[V_KICK] = COMP_OFF, lane_set_steps(V_KICK, 1);
    song.st.lock[V_KICK][cell_step_bit(V_KICK, ROW_HIT, 0)].cond = COND_4OF4;
    comp_play(V_SNARE, V_KICK, 32, &na, &nb, &both), hears &= !na && nb == 2;
    song.mute[V_KICK] = 1;
    comp_play(V_SNARE, V_KICK, 32, &na, &nb, &both), hears &= na == 8;
    song.mute[V_KICK] = 0, song.cell[V_KICK][ROW_HIT].on = 0;
    comp_play(V_SNARE, V_KICK, 32, &na, &nb, &both), hears &= na == 8;
    /* a moved step keeps its locks: soft where it was, soft where it lands */
    comp_cells(0, 1);
    song.cell[V_KICK][ROW_HIT] = song.cell[V_SNARE][ROW_HIT] = (Cell){1, 4, 1, 0};
    lane_set_steps(V_SNARE, 1), song.st.lock[V_SNARE][0].drop = 60;
    song.comp[V_SNARE] = COMP_GAPS, song.comp_with[V_SNARE] = (V_KICK - V_SNARE - 1 + NV) % NV;
    comp_play(V_SNARE, V_KICK, 16, &na, &nb, &both);
    hears &= na == 4 && fabsf(live.hit_vel[V_SNARE] - 0.4f) < 0.01f;

    /* the pattern slots, the save, a bad file, an older one; the pop-up's row, and undo */
    steps_default();
    song.comp[V_HAT] = COMP_GAPS, song.comp_with[V_HAT] = 2, slot_save(0);
    song.comp[V_HAT] = COMP_OFF, slot_save(1);
    slot_load(0);
    int slots = song.comp[V_HAT] == COMP_GAPS && song.comp_with[V_HAT] == 2;
    slot_load(1), slots &= !song.comp[V_HAT], slot_load(0);
    song.comp[V_SUB] = 77, song.comp_with[V_SUB] = 9;
    snprintf(path, sizeof path, "%s/comp.sav", out);
    slots &= song_save(path), song_default();
    slots &= song_load(path) && song.comp[V_HAT] == COMP_GAPS && song.slot_comp[0][V_HAT] == COMP_GAPS && !song.slot_comp[1][V_HAT] &&
             !song.comp[V_SUB] && !song.comp_with[V_SUB];
    song.magic = 0x48493511u;
    FILE *f = fopen(path, "wb");
    write_old_song(f, NFMX, SONG_V17_SIZE), fclose(f);
    slots &= song_load(path) && !song.comp[V_HAT] && !song.slot_comp[0][V_HAT];
    comp_cells(1, 1), undo_reset(), ui_set_page(PAGE_PATTERN);
    song.cell[V_SNARE][ROW_HIT] = (Cell){1, 16, 6, 0}, song.cell[V_KICK][ROW_HIT] = (Cell){1, 16, 4, 0}, lane_set_steps(V_SNARE, 0);
    song.cell[V_HAT][ROW_HIT] = (Cell){1, 16, 7, 0};
    song.comp[V_HAT] = COMP_AVOID, song.comp_with[V_HAT] = (V_KICK - V_HAT - 1 + NV) % NV;
    for (int i = 0; i < NV && !(sp_open && sp_v == V_SNARE); i++) { /* wherever the cursor was left */
        if (sp_open)
            press(BTN_B), press(BTN_RIGHT);
        ui_button(BTN_B, 1), press(BTN_START), ui_button(BTN_B, 0);
    }
    press(BTN_DOWN), press(BTN_DOWN);
    int pop = sp_open && sp_v == V_SNARE && sp_row == SP_COMP;
    press(BTN_RIGHT), pop &= song.comp[V_SNARE] == COMP_AVOID;
    press(BTN_RIGHT), press(BTN_RIGHT), pop &= song.comp[V_SNARE] == COMP_GAPS;
    for (int i = 0; i < 4 && comp_drum(V_SNARE, song.comp_with[V_SNARE]) != V_KICK; i++)
        press(BTN_X);
    pop &= comp_drum(V_SNARE, song.comp_with[V_SNARE]) == V_KICK;
    press(BTN_A), pop &= !song.comp[V_SNARE];
    chord(BTN_L1), pop &= song.comp[V_SNARE] == COMP_GAPS;
    engine_set_playing(1);
    static float o[2 * RATE];
    for (int i = 0; i < 60; i++)
        engine_render_io(NULL, o, RATE / 30), ui_tick(33), ui_draw(fb);
    snprintf(path, sizeof path, "%s/comp.ppm", out), write_ppm(path, fb);
    press(BTN_B), ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/comp_page.ppm", out), write_ppm(path, fb);
    engine_set_playing(0);

    /* OFF, to the bit: two engines started the same, one with every WITH set */
    pid_t kid[2];
    char wav[2][512];
    for (int k = 0; k < 2; k++) {
        snprintf(wav[k], sizeof wav[k], "%s/comp_off%d.raw", out, k);
        fflush(NULL);
        if (!(kid[k] = fork())) {
            song_default(), engine_init(RATE);
            for (int v = 0; k && v < NV; v++)
                song.comp_with[v] = (uint8_t)(1 + v % 3);
            engine_set_playing(1);
            engine_render(a, 4 * RATE);
            FILE *w = fopen(wav[k], "wb");
            _exit(!w || fwrite(a, sizeof a, 1, w) != 1 || fclose(w));
        }
    }
    for (int k = 0; k < 2; k++) {
        int st = 1;
        waitpid(kid[k], &st, 0);
        FILE *w = fopen(wav[k], "rb");
        off &= !st && w && fread(k ? b : a, sizeof a, 1, w) == 1;
        if (w)
            fclose(w);
        remove(wav[k]);
    }
    off &= !memcmp(a, b, sizeof a);
    printf("comp: OFF is as it was, to the bit %d; a hit is never with the other drum's (%d were) %d; GAPS keeps every hit where there is "
           "room %d; hears the row as set, not one muted or off %d; pattern slots and the save %d; the pop-up and undo %d (want 1: %d)\n",
           off, met, avoid && met > 0, gaps, hears, slots, pop, off && avoid && met > 0 && gaps && hears && slots && pop);
    steps_default(), song_default(), undo_reset(), engine_init(RATE);
}

/* the REMIX: from the next 16th to the bar line, held another each bar, called off; the song never written to; each its own beat */
static uint64_t remix_bar_hits(int style, int *n)
{
    static float o[2 * 512];
    uint64_t h = 1469598103934665603ull;
    int step = (int)(RATE * 15.f / song.bpm);
    engine_set_playing(0), engine_set_playing(1);
    if (style >= 0)
        engine_remix(1), live.remix_style = style;
    *n = 0;
    for (int s = 0; s < 32; s++) {
        uint32_t was[NV], st[NV];
        for (int v = 0; v < NV; v++)
            was[v] = live.row_count[v][ROW_HIT], st[v] = live.row_count[v][ROW_STUT];
        for (int f = 0, part; f < step; f += part)
            part = step - f < 512 ? step - f : 512, engine_render_io(NULL, o, part);
        for (int v = 0; v < NV && s < 16; v++) {
            int got = (int)(live.row_count[v][ROW_HIT] - was[v]);
            *n += got;
            h = (h ^ (uint64_t)(got * 8 + (live.row_count[v][ROW_STUT] != st[v]) + 1)) * 1099511628211ull;
        }
        if (style >= 0 && s == 8)
            engine_remix(0);
    }
    engine_set_playing(0);
    return h;
}
/* the kit chain: the kits and the patterns heard in each bar, as digits and letters */
static void ring_bars(int bars, char *kits, char *pats)
{
    static float o[2 * 64];
    engine_set_playing(0), engine_set_playing(1);
    int frames = (int)(RATE * 15.0 / song.bpm * 16);
    for (int b = 0, at = 0; b < bars; b++) {
        for (; at < b * frames + frames / 2; at += 64)
            engine_render_io(NULL, o, 64);
        kits[b] = (char)('0' + song.vol[V_KICK] / 10), pats[b] = (char)(song.cell[V_KICK][ROW_HIT].hits + 'A' - 1);
    }
    kits[bars] = pats[bars] = 0;
    engine_set_playing(0);
}
/* OFF is off: with MICRO at 0 no hit comes in grains, whatever ready-made sound's motion is on, on every page; on PLAY only the
 * drum in the hand has its timbre, the beat keeps the song's sounds; the kit morphed to does bring its grains in */
static int grains_run(int steps, int hits[NV])
{
    static float o[2 * 1024];
    int last[NV], seen = 0;
    for (int v = 0; v < NV; v++)
        last[v] = (int)live.trig_count[v], hits[v] = 0;
    for (int i = 0; i < steps * 12; i++) {
        engine_render_io(NULL, o, RATE / 100), ui_tick(10);
        for (int v = 0; v < NV; v++)
            if ((int)live.trig_count[v] != last[v])
                last[v] = (int)live.trig_count[v], hits[v]++, seen |= live.hit_grains[v] << v;
    }
    return seen;
}
static void hold(int b, int with) { ui_button(b, 1), press(with), ui_button(b, 0); }
static void test_keep(const char *out, uint32_t *fb)
{
    char line[160], p[600];
    int n[NV];
    ui_play_save(line, sizeof line);
    /* A + Y on SYNTH: every setting of the one drum, and no other's; undone at once */
    song_default(), undo_reset(), engine_set_playing(0), ui_set_page(PAGE_SYNTH);
    static Song was, now;
    int roll = 1, moved = 0;
    for (int v = 0; v < NV; v++, press(BTN_RIGHT)) {
        unsigned seen = 0;
        for (int i = 0; i < 40; i++) {
            was = song, hold(BTN_A, BTN_Y), now = song;
            for (int k = 0; k < nparam(syn_v); k++) {
                song = was;
                int a = *param_ptr(syn_v, k);
                song = now;
                seen |= (unsigned)(a != *param_ptr(syn_v, k)) << k;
            }
            for (int u = 0; u < NV; u++)
                roll &= u == syn_v || (!memcmp(was.param[u], song.param[u], sizeof was.param[u]) && (u == V_HAT || !memcmp(was.fm_x[u], song.fm_x[u], sizeof was.fm_x[u])));
            chord(BTN_L1), roll &= !memcmp(&was, &song, sizeof was), chord(BTN_R1);
        }
        roll &= seen == (1u << nparam(syn_v)) - 1, moved += seen != 0;
    }
    roll &= moved == NV;
    /* F2 with a drum held on PLAY: the next open kit has that drum as it sounds, the others and the song as they are */
    song_default(), undo_reset(), kit_save(0), song.param[V_KICK][P_TUNE] = 3;
    ui_play_load("9 3 3 3 3 3 3 3 3 3 3 3 3 1 2 3 4 5"), ui_set_page(PAGE_PLAY), engine_set_playing(1), ui_tick(16);
    ui_button(BTN_Y, 1), grains_run(48, n);
    int had = live.worn[V_SNARE]; /* (it may have found another as it was held) */
    was = song, ui_keep(1), ui_button(BTN_Y, 0), ui_tick(16);
    int keep = song.kit_used[1] && !memcmp(was.param, song.param, sizeof was.param) && !memcmp(was.fm_x, song.fm_x, sizeof was.fm_x) && !song.wear[V_SNARE]
               && had && song.kit_wear[1][V_SNARE] == ((had & 15) | had >> 8 << 4) && song.kit_deep[1][V_SNARE] == 4 && !song.kit_wear[1][V_KICK]
               && song.kit_param[1][V_KICK][P_TUNE] == 3 && song.kit_fm_x[1][V_SNARE][FX_MICRO];
    keep &= !grains_run(32, n);
    kit_load(1), keep &= live.cur_kit == 1 && wear_now(V_SNARE) == had, ui_set_page(PAGE_SYNTH);
    keep &= grains_run(32, n) == 1 << V_SNARE;
    ui_draw(fb), snprintf(p, sizeof p, "%s/synth_timbre.ppm", out), write_ppm(p, fb);
    /* F1: the pattern with its mutes to the next open slot; both full: nothing is written over, and it says so */
    slot_save(0), song.mute[V_HAT] = 1, song.cell[V_KICK][ROW_HIT].hits = 7, ui_keep(0);
    keep &= song.slot_used[1] && live.cur_slot == 1 && song.slot_mute[1][V_HAT] && !song.slot_mute[0][V_HAT];
    slot_load(0), keep &= !song.mute[V_HAT], slot_load(1), keep &= song.mute[V_HAT] && song.cell[V_KICK][ROW_HIT].hits == 7;
    static Song all;
    all = song;
    for (int i = 0; i < NKIT; i++)
        ui_keep(1), ui_keep(0);
    was = song, song.cell[V_KICK][ROW_HIT].hits = 5, song.param[V_KICK][P_TUNE] = 9;
    static Song odd;
    odd = song, ui_keep(1), ui_keep(0), keep &= !memcmp(&odd, &song, sizeof odd) && was.kit_used[NKIT - 1] && was.slot_used[NSLOT - 1];
    ui_draw(fb), snprintf(p, sizeof p, "%s/full.ppm", out), write_ppm(p, fb);
    song = all, undo_reset();
    /* in the save; taken off by GRAINS at OFF, by A + X, and by another sound */
    snprintf(p, sizeof p, "%s/keep.sav", out), was = song;
    int off = song_save(p);
    song_default(), off &= song_load(p) && !memcmp(was.kit_wear, song.kit_wear, sizeof was.kit_wear) && wear_now(V_SNARE);
    song.fm_x[V_SNARE][FX_MICRO] = 0, off &= !wear_now(V_SNARE) && !grains_run(32, n), kit_load(1);
    while (syn_v != V_SNARE)
        press(BTN_RIGHT);
    hold(BTN_A, BTN_X), off &= !song.wear[V_SNARE] && !song.deep[V_SNARE], chord(BTN_L1), off &= song.wear[V_SNARE] != 0;
    chord(BTN_A), off &= !song.wear[V_SNARE];
    /* v0.12.0's save, which has none of it */
    song_default(), slot_save(20), kit_save(22), song.magic = 0x48493514u;
    FILE *f = fopen(p, "wb");
    fwrite(&song, 1, SONG_V20_SIZE, f), fclose(f), memset(song.kit_wear, 0x11, sizeof song.kit_wear);
    int old = song_load(p) && song.slot_used[20] && song.kit_used[22] && !song.kit_wear[22][0] && !song.kit_wear[0][0];
    remove(p);
    /* on top, not instead: two kits under one timbre are still two sounds; nothing waits or rings once it is let go */
    static float a[2][2 * RATE / 2], quiet[2 * RATE];
    song_default(), engine_set_playing(0), ui_play_load("9 3 3 3 3 3 3 3 3 3 3 3 3 1 2 3 4 5");
    for (int k = 0; k < 2; k++) {
        fm_sound_load(V_SNARE, k ? 6 : 1), engine_render_io(NULL, quiet, RATE), engine_render_io(NULL, quiet, RATE);
        live.worn[V_SNARE] = 3 | 2 << 8, engine_trigger(V_SNARE, 1.f), engine_render_io(NULL, a[k], RATE / 2);
    }
    live.worn[V_SNARE] = 0;
    int top = rms_diff(a[0], a[1], RATE / 2) > 0.01;
    song_default(), engine_set_playing(1), ui_set_page(PAGE_PLAY), ui_play_load("12 3 3 3 3 3 3 3 3 3 3 3 3 1 7 3 4 5"), ui_tick(16);
    int clean = 1;
    for (int way = 0; way < 3; way++) {
        ui_set_page(PAGE_PLAY), engine_set_playing(1);
        ui_button(BTN_LEFT, 1), ui_button(BTN_B, 1), ui_button(BTN_RIGHT, 1), ui_midi_note(0, 38, 100), grains_run(48, n);
        clean &= live.bond != 0 && live.link[0] && live.perf;
        engine_set_playing(0);
        if (way == 0)
            ui_set_page(PAGE_SYNTH);
        ui_button(BTN_LEFT, 0), ui_button(BTN_B, 0), ui_button(BTN_RIGHT, 0);
        way == 1 ? (void)ui_midi_cc(0, 123, 0) : ui_midi_let_go();
        ui_tick(16);
        clean &= !live.bond && !live.perf && !live.tex_drums;
        for (int v = 0; v < NV; v++)
            clean &= !live.link[v] && !live.journey[v] && live.pin_vel[v] == 0.f;
        for (int i = 0; i < 6; i++)
            engine_render_io(NULL, quiet, RATE), ui_tick(16);
        for (int i = 0; i < 2 * RATE; i++)
            clean &= fabsf(quiet[i]) < 1e-3f;
    }
    ui_play_load(line), song_default(), undo_reset(), ui_set_page(PAGE_PATTERN);
    printf("keep: A + Y rolls the one drum whole %d; F1 the pattern, F2 the sounds, a held drum's too, to the next open one %d; saved, taken off again %d; "
           "v0.12.0's save %d; PLAY on top of the sound %d, nothing left hanging %d (want 1: %d)\n",
           roll, keep, off, old, top, clean, roll && keep && off && old && top && clean);
}
/* the default kits: plain FM, what the GLCH row can't touch, each one back as it came from the page, whatever was saved over it, and
 * a morph from one to another that glides and is easy to hear. Also as clips: default_kits.wav, each in turn, and
 * default_kits_morph.wav, from the first straight across to the second and back, to the third and back, then slowly all the way to it */
static void lone_hit_quiet(float o[2 * RATE]) /* what rang before has gone */
{
    engine_set_playing(0);
    for (int i = 0; i < 4; i++)
        engine_render_io(NULL, o, RATE);
    engine_init(RATE);
}
static double kit_bright(int v) /* a lone hit: how often it crosses zero, over how long it lasts, in one number a drum */
{
    static float o[2 * RATE];
    lone_hit_quiet(o), engine_trigger(v, 1.f), engine_render_io(NULL, o, RATE);
    double e = 0, d = 0;
    for (int i = 1; i < RATE; i++) {
        double a = o[2 * i] + o[2 * i + 1], b = o[2 * i - 2] + o[2 * i - 1];
        e += a * a, d += (a - b) * (a - b);
    }
    return RATE / 6.2831853 * sqrt(d / (e + 1e-12)); /* its middle frequency, about, in Hz */
}
static double kit_length(int v) /* until a hit has 99.9 % of its energy behind it, in s */
{
    static float o[2 * RATE];
    lone_hit_quiet(o), engine_trigger(v, 1.f), engine_render_io(NULL, o, RATE);
    double e = 0, s = 0;
    for (int i = 0; i < 2 * RATE; i++)
        e += o[i] * o[i];
    for (int i = 0; i < 2 * RATE; i++)
        if ((s += o[i] * o[i]) > 0.999 * e)
            return i / 2.0 / RATE;
    return 1;
}
static void clip_bars(int16_t *pcm, int *n, double bars, int cap)
{
    int m = (int)(bars * RATE * 240 / song.bpm);
    for (int k; m > 0 && *n + m <= cap; m -= k, *n += k) /* (in blocks as the app's: the levels glide over one) */
        k = m < 512 ? m : 512, engine_render(pcm + 2 * *n, k);
}
static void test_first_kits(const char *out, uint32_t *fb)
{
    static Song first, was;
    char path[512];
    int n[NV], plain = 1, glch = 1, back, morph = 1, old;
    song_first(), song.song_mode = 0, slot_load(4), kit_load(0), first = song; /* (the plain beat, off the song's chains) */
    /* nothing but the plain voice, and no grains heard; the first one is what plays */
    int one = !memcmp(song.param, song.kit_param[0], sizeof song.param) && !strcmp(song.kit_name[0], first_kit_name(0));
    static const int none[NFM][NFMX];
    static const Mover still[NV][NMOVE];
    for (int k = 0; k < NFIRST; k++) {
        song = first, undo_reset(), engine_init(RATE), kit_load(k), engine_set_playing(1);
        plain &= !memcmp(song.fm_x, none, sizeof none) && !memcmp(song.mv, still, sizeof still) && song.param[V_HAT][H_LOOP] == 100;
        for (int v = 0; v < NV; v++)
            plain &= !song.param[v][P_GLITCH] && !song.wear[v] && !song.deep[v];
        plain &= !grains_run(32, n) && n[V_KICK] && n[V_HAT];
        /* GLCH on every hit: the same sound, to the sample */
        static float a[2 * RATE * 4], b[2 * RATE * 4];
        for (int g = 0; g < 2; g++) {
            song = first, kit_load(k), lone_hit_quiet(g ? b : a);
            for (int v = 0; v < NV; v++)
                song.cell[v][ROW_GLITCH] = song.cell[v][ROW_HIT], song.cell[v][ROW_GLITCH].on = (uint8_t)g;
            engine_set_position(0), engine_set_playing(1), engine_render_io(NULL, g ? b : a, RATE * 4);
        }
        glch &= !memcmp(a, b, sizeof a);
    }
    /* saved over, then A held + X: as it came, and on; undo has the change again. In a song with kits of its own none is touched: it says so,
     * and an empty slot takes the first one missing; with all there, nothing */
    song = first, engine_set_playing(0), undo_reset(), ui_set_page(PAGE_SONG), sg_cur = SG_KIT0 + 1;
    press(BTN_A), song.param[V_KICK][P_TUNE] = -20, song.fm_x[V_SNARE][FX_MICRO] = 6, song.wear[V_PERC] = 0x11, press(BTN_X);
    back = song.kit_param[1][V_KICK][P_TUNE] == -20 && !strcmp(song.kit_name[1], first_kit_name(1));
    was = song, hold(BTN_A, BTN_X);
    back &= !memcmp(song.kit_param, first.kit_param, sizeof first.kit_param) && !memcmp(song.kit_fm_x, first.kit_fm_x, sizeof first.kit_fm_x)
            && !memcmp(song.kit_wear, first.kit_wear, sizeof first.kit_wear) && !memcmp(song.param, first.kit_param[1], sizeof song.param)
            && !song.fm_x[V_SNARE][FX_MICRO] && live.cur_kit == 1;
    chord(BTN_L1), back &= !memcmp(&song, &was, sizeof song), undo_reset();
    ui_tick(2000), ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/song_kits.ppm", out), write_ppm(path, fb);
    song_default(), undo_reset(), song.param[V_KICK][P_TUNE] = 9, kit_save(0), was = song;
    sg_cur = SG_KIT0, hold(BTN_A, BTN_X);
    int own = !memcmp(&song, &was, sizeof song);
    sg_cur = SG_KIT0 + 7, hold(BTN_A, BTN_X), own &= !strcmp(song.kit_name[7], first_kit_name(0)) && !memcmp(song.kit_param[7], first.kit_param[0], sizeof song.param);
    sg_cur = SG_KIT0 + 1, hold(BTN_A, BTN_X), own &= !strcmp(song.kit_name[1], first_kit_name(1));
    sg_cur = SG_KIT0 + 9, hold(BTN_A, BTN_X), own &= !strcmp(song.kit_name[9], first_kit_name(2));
    was = song, sg_cur = SG_KIT0 + 12, hold(BTN_A, BTN_X), own &= !memcmp(&song, &was, sizeof song) && song.kit_param[0][V_KICK][P_TUNE] == 9;
    /* each drum far from the same one in the other kits, in pitch and brightness or in length; and half way there it is in between */
    double least = 99;
    for (int v = 0; v < NV; v++) {
        double hz[NFIRST], len[NFIRST];
        for (int k = 0; k < NFIRST; k++)
            song = first, kit_load(k), hz[k] = kit_bright(v), len[k] = kit_length(v);
        printf("  %-5s", voice_names[v]);
        for (int k = 0; k < NFIRST; k++) {
            int o = (k + 1) % NFIRST;
            double d = fabs(log2(hz[k] / hz[o])) + fabs(log2(len[k] / len[o]));
            printf("  %s %5.0f Hz %3.0f ms", first_kit_name(k), hz[k], 1000 * len[k]), least = fmin(least, d);
        }
        puts("");
        song = first, song.morph_to = 3, song.morph = 100;
        double there = kit_bright(v), there_l = kit_length(v);
        song = first, kit_load(2); /* (the morph all the way is that kit) */
        morph &= fabs(log2(there / hz[2])) < 0.1 && fabs(log2(there_l / len[2])) < 0.1;
    }
    morph &= least > 1.0;
    /* a song loaded over it is what it was, not a trace of these */
    snprintf(path, sizeof path, "%s/kits.sav", out);
    song_default(), song.param[V_SUB][P_TUNE] = 3, kit_save(0), song_save(path);
    song_default(), old = song_load(path), was = song, song_first(), old &= song_load(path) && !memcmp(&song, &was, sizeof song);
    printf("default kits: the first one on %d; plain FM, no grains %d, GLCH on every hit changes nothing %d; saved over and back, undone %d; a song's own "
           "kits stay, an empty slot takes one %d; each far from the others (%.1f octaves), the morph gets there %d; a song loads as before %d "
           "(want 1: %d)\n", one, plain, glch, back, own, least, morph, old, one && plain && glch && back && own && morph && old);
    /* the clips */
    int cap = RATE * 60, m = 0;
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (size_t)cap);
    for (int k = 0; k < NFIRST; k++) {
        song = first, engine_init(RATE), kit_load(k), engine_set_playing(1);
        clip_bars(pcm, &m, 4, cap), engine_set_playing(0), clip_bars(pcm, &m, 0.5, cap);
    }
    snprintf(path, sizeof path, "%s/default_kits.wav", out), write_wav(path, pcm, m);
    m = 0, song = first, engine_init(RATE), engine_set_playing(1), clip_bars(pcm, &m, 2, cap);
    for (int k = 2; k <= NFIRST; k++)
        song.morph_to = k, song.morph = 100, clip_bars(pcm, &m, 2, cap), song.morph = 0, clip_bars(pcm, &m, 2, cap);
    for (int i = 0; i <= 100; i++)
        song.morph = i, clip_bars(pcm, &m, 0.08, cap);
    clip_bars(pcm, &m, 1.92, cap), engine_set_playing(0), clip_bars(pcm, &m, 0.5, cap);
    snprintf(path, sizeof path, "%s/default_kits_morph.wav", out), write_wav(path, pcm, m);
    free(pcm), song_default(), undo_reset(), engine_init(RATE), ui_set_page(PAGE_PATTERN);
}
/* the default song: what a new one opens on. Its four patterns and their kits go round together, no grains, never near the ceiling, and
 * the kits it is made from are as they came. As a clip: default_song.wav, twice round */
static void test_first_song(const char *out)
{
    static Song first, was;
    char path[512];
    int n[NV], order = 1, m = 0, cap = RATE * 90, peak = 0;
    song_first(), first = song;
    int kits = 1;
    for (int k = 0; k < NFIRST; k++)
        first_kit_put(k, k), kits &= !memcmp(song.kit_param[k], first.kit_param[k], sizeof song.param) && !song.kit_send[k][V_PERC];
    static const int none[NFM][NFMX];
    for (int k = 0; k < 9; k++)
        kits &= !memcmp(first.kit_fm_x[k], none, sizeof none);
    song = first, engine_init(RATE), song_mode_set(1), engine_set_playing(1);
    int plain = !grains_run(256, n) && n[V_SUB] && n[V_KICK] && n[V_SNARE] && n[V_PERC] && n[V_HAT];
    engine_set_playing(0), song = first, engine_init(RATE), chain_play_from(0), kchain_play_from(0), engine_set_position(0), engine_set_playing(1);
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * (size_t)cap);
    static const int kit_at[16] = {3, 3, 3, 4, 5, 5, 5, 6, 4, 4, 4, 4, 7, 7, 7, 8};
    for (int b = 0; b < 32; b++) {
        clip_bars(pcm, &m, 0.5, cap);
        order &= live.cur_slot == b / 4 % 4 && live.cur_kit == kit_at[b % 16];
        clip_bars(pcm, &m, 0.5, cap);
    }
    engine_set_playing(0), clip_bars(pcm, &m, 1, cap);
    for (int i = 0; i < 2 * m; i++)
        peak = abs(pcm[i]) > peak ? abs(pcm[i]) : peak;
    snprintf(path, sizeof path, "%s/default_song.wav", out), write_wav(path, pcm, m), free(pcm);
    /* saved and opened it is the same song, and one of the player's own is what it was */
    song = first, song_fit(&song), was = song, snprintf(path, sizeof path, "%s/first.sav", out);
    int same = song_save(path) && (song_default(), song_load(path)) && !memcmp(&song, &was, sizeof song);
    song_default(), song.param[V_KICK][P_TUNE] = 9, song_fit(&song), was = song, song_save(path), song_first();
    int own = song_load(path) && !memcmp(&song, &was, sizeof song);
    printf("default song: patterns and kits in turn %d; the default kits as they came, every FM extra off %d; no grains %d; peak %.2f; saved and opened "
           "the same %d, a song of one's own untouched %d (want 1: %d)\n", order, kits, plain, peak / 32768.0, same, own,
           order && kits && plain && peak < 31500 && same && own);
    song_default(), undo_reset(), engine_init(RATE);
}
static void test_grains(void)
{
    char line[160];
    int n[NV], off = 1, play, back, morph;
    ui_play_save(line, sizeof line);
    ui_set_page(PAGE_SYNTH);
    for (int i = 0; i < NSOUND; i++) {
        song_default();
        for (int v = 0; v < NFM; v++)
            fm_sound_load(v, i), song.fm_x[v][FX_MICRO] = 0;
        engine_set_playing(1);
        off &= !grains_run(64, n) && n[V_SNARE] > 4;
    }
    song.fm_x[V_SNARE][FX_MICRO] = 4;
    off &= grains_run(32, n) == 1 << V_SNARE;
    /* PLAY, every drum with a timbre: none in the beat; the one held, and its rolls; let go, none again; nor back on SYNTH */
    song_default(), ui_play_load("9 1 1 1 1 1 1 1 1 1 1 1 1 1 2 3 4 5"), ui_set_page(PAGE_PLAY), ui_tick(16);
    play = !grains_run(32, n) && n[V_KICK] && live.worn[V_KICK];
    ui_button(BTN_Y, 1);
    int held_ok = live.hit_grains[V_SNARE], got = grains_run(32, n);
    held_ok &= got == 1 << V_SNARE && n[V_SNARE] > 16;
    ui_button(BTN_Y, 0), play &= held_ok, play &= !grains_run(32, n);
    ui_midi_note(0, 36, 100);
    int midi_ok = live.hit_grains[V_KICK];
    play &= midi_ok, ui_midi_note(0, 36, 0), ui_tick(16);
    ui_set_page(PAGE_SYNTH), back = !grains_run(32, n);
    /* the morph */
    song_default(), song.fm_x[V_KICK][FX_MICRO] = 8, kit_save(2), song.fm_x[V_KICK][FX_MICRO] = 0;
    song.morph_to = 3, song.morph = 100, morph = grains_run(32, n) == 1 << V_KICK;
    song.morph = 0, morph &= !grains_run(32, n);
    /* GLITCH at 0: the row's hits sound as the others do */
    static float a[2 * RATE], b[2 * RATE];
    int plain = 1;
    for (int k = 0; k < 2; k++) {
        engine_set_playing(0), song_default(), undo_reset(), engine_init(RATE);
        static float gone[2 * RATE];
        for (int i = 0; i < 6; i++)
            engine_render_io(NULL, gone, RATE); /* (the reverb's tail) */
        for (int v = 0; v < NV; v++)
            for (int r = 0; r < NROW; r++)
                song.cell[v][r].on = 0;
        song.param[V_KICK][P_GLITCH] = 0, song.param[V_KICK][P_NOISE] = 0;
        song.cell[V_KICK][ROW_HIT] = (Cell){1, 16, 4, 0}, song.cell[V_KICK][ROW_GLITCH] = (Cell){k, 16, 4, 0};
        engine_set_playing(1), engine_render_io(NULL, k ? b : a, RATE);
    }
    plain &= !memcmp(a, b, sizeof a);
    engine_set_playing(0), ui_play_load(line), song_default(), undo_reset(), engine_init(RATE), ui_set_page(PAGE_PATTERN);
    printf("  held %d, by MIDI %d\n", held_ok, midi_ok);
    printf("grains: MICRO off, none on any ready-made sound %d; on PLAY only under the hand %d, none left after it %d; the morph's kit "
           "brings its own %d; GLITCH at 0 plain %d (want 1: %d)\n", off, play, back, morph, plain, off && play && back && morph && plain);
}
/* the hat's grains are its LOOP: with that at OFF no hit may loop, by CHAOS or by a motion; and a CLOUD kept from PLAY goes when GRAINS
 * is put at OFF. Heard, not read off the settings: on a sample of noise, a loop is the one thing that comes again the same */
static int hat_loops(int chaos, int motion, int loop)
{
    static float noise[2 * RATE], o[3 * RATE], a[3 * RATE / 2];
    Sample was = samples[0];
    int had = nsamples, beat = RATE * 3 / 2, looped = 0;
    uint32_t rnd = 1;
    for (int i = 0; i < 2 * RATE; i++)
        rnd = rnd * 1664525u + 1013904223u, noise[i] = (float)(rnd >> 16) / 65536.f - 0.5f;
    song_default(), engine_init(RATE), nsamples = 1, samples[0].data = noise, samples[0].len = 2 * RATE;
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++)
            song.cell[v][r].on = 0;
    song.bpm = 40, song.param[V_HAT][H_LOOP] = loop, song.param[V_HAT][P_GLITCH] = 50;
    song.cell[V_HAT][ROW_HIT] = (Cell){1, 16, 4, 0}, song.cell[V_HAT][ROW_GLITCH] = (Cell){chaos, 16, 4, 0};
    if (motion)
        song.mv[V_HAT][0] = (Mover){.shape = SH_PATTERN, .rate = 2, .target = TG_PARAM + H_LOOP, .seed = 3, .depth = 60};
    engine_set_playing(1);
    for (int k = 0; k < 32; k++) {
        engine_render_io(NULL, o, beat);
        for (int i = 0; i < beat; i++)
            a[i] = o[2 * i] + o[2 * i + 1];
        double best = 0;
        for (int lag = 30; lag < RATE * 3 / 32 - 1100; lag++) { /* (before a quarter step is over: CHAOS may strike it again there) */
            double x = 0, p = 1e-12, q = 1e-12;
            for (int i = 300; i < 1100; i++)
                x += a[i] * a[i + lag], p += a[i] * a[i], q += a[i + lag] * a[i + lag];
            best = fmax(best, x / sqrt(p * q));
        }
        looped += best > 0.6;
    }
    engine_set_playing(0), samples[0] = was, nsamples = had;
    return looped;
}
/* a short snare's lone hit from 0.2 s on: only the CLOUD is left there */
static double cloud_left(void)
{
    static float o[2 * RATE];
    double e = 0;
    engine_set_playing(0), engine_init(RATE), song.send[V_SNARE] = 0;
    engine_render_io(NULL, o, RATE / 10), engine_trigger(V_SNARE, 1.f), engine_render_io(NULL, o, RATE);
    for (int i = 2 * (RATE / 5); i < 2 * RATE; i++)
        e += o[i] * o[i];
    return sqrt(e / RATE);
}
static void test_off(void)
{
    int known = hat_loops(0, 0, 60), plain = hat_loops(0, 0, 100), chaos = hat_loops(1, 0, 100), motion = hat_loops(0, 1, 100);
    song_default(), undo_reset(), ui_set_page(PAGE_SYNTH);
    int full = syn_view;
    ui_synth_full(1);
    while (syn_v != V_SNARE)
        press(BTN_RIGHT);
    song.param[V_SNARE][P_DECAY] = 5;
    double dry = cloud_left();
    song.deep[V_SNARE] = TAIL_CLOUD << 4;
    double wet = cloud_left();
    syn_p = NPARAM + FX_MICRO, press(BTN_B); /* (at OFF already) */
    double off = cloud_left();
    chord(BTN_L1);
    int undone = tail_now(V_SNARE) == TAIL_CLOUD;
    song.deep[V_SNARE] = TAIL_ECHO << 4, press(BTN_B);
    int echo = tail_now(V_SNARE) == TAIL_ECHO;
    syn_view = full, song_default(), undo_reset(), engine_init(RATE), ui_set_page(PAGE_PATTERN);
    int cloud = wet > 4 * dry + 1e-4 && off < 1.5 * dry + 1e-5;
    printf("grains off: the hat's LOOP heard when on %d of 32, at OFF %d, with CHAOS %d, with a motion on it %d; a kept CLOUD goes with GRAINS %d "
           "(%.5f, with it %.5f, off %.5f), comes back by undo %d, ECHO stays %d (want 1: %d)\n",
           known, plain, chaos, motion, cloud, dry, wet, off, undone, echo, known > 24 && !plain && !chaos && !motion && cloud && undone && echo);
}
/* the songs kept by name: the pop-up's buttons, what is on the card after each, and a song's own settings and the device's */
static void songs_wait(void)
{
    for (int i = 0; i < 2000 && songs_busy(); i++)
        usleep(1000), ui_tick(1);
}
static void sp(int b) { press(b), songs_wait(); }
static void type_as(int key, int n) /* the name pop-up: what is there gone, a key n times, saved */
{
    press(BTN_A);
    for (int i = 0; i < 24 && np_is_open(); i++)
        press(BTN_Y);
    for (int i = 0; i < key; i++)
        press(BTN_RIGHT);
    for (int i = 0; i < n; i++)
        press(BTN_A);
    press(BTN_START), press(BTN_START), songs_wait();
}
static int on_card(const char *out, const char *name)
{
    char p[600];
    snprintf(p, sizeof p, "%s/songs/%s.sav", out, name);
    return access(p, F_OK) == 0;
}
static void songs_clear(const char *out)
{
    static const char *const f[] = {"AA", "BB", "BBB", "AAA", "SONG-1", "SONG-2", "BAD"};
    char p[600];
    for (size_t i = 0; i < sizeof f / sizeof *f; i++)
        snprintf(p, sizeof p, "%s/songs/%s.sav", out, f[i]), remove(p);
}
static void test_songs(const char *out, uint32_t *fb)
{
    char p[600];
    snprintf(p, sizeof p, "%s/songs", out), ui_set_songs(p), songs_clear(out);
    song_first(), undo_reset(), engine_set_playing(0);
    ui_set_page(PAGE_SONG), sg_cur = 0;
    /* one press up from A; a new song on one that is new already is nothing */
    press(BTN_UP);
    int page = sg_cur == SG_SONGS;
    sp(BTN_A), page &= so_open;
    sp(BTN_A), page &= so_open && !song.name[0];
    /* named, saved, a copy; the same name isn't taken twice */
    song.bpm = 101.f, slot_save(3), song.chain_slot[0] = 4, song.chain_bars[0] = 7, song.kchain_kit[0] = 2, kit_save(1), song.sync_mode = SYNC_LEAD;
    sp(BTN_X), page &= np_is_open(), type_as(0, 2);
    int save = !strcmp(song.name, "AA") && on_card(out, "AA");
    song.bpm = 102.f;
    press(BTN_SELECT), type_as(1, 2), save &= !strcmp(song.name, "BB") && on_card(out, "BB");
    press(BTN_SELECT), type_as(0, 2), save &= !strcmp(song.name, "BB");
    /* loading AA keeps BB first, with what has changed; the chain and the slots come, the sync stays the device's; undo starts again */
    song.bpm = 103.f, song.sync_mode = SYNC_OFF;
    press(BTN_UP), sp(BTN_A);
    int load = !so_open && !strcmp(song.name, "AA") && song.bpm == 101.f && song.chain_slot[0] == 4 && song.chain_bars[0] == 7
               && song.kchain_kit[0] == 2 && song.slot_used[3] && song.sync_mode == SYNC_OFF && undo_step(-1, &song) < 0;
    sp(BTN_A), press(BTN_DOWN), sp(BTN_A), load &= !strcmp(song.name, "BB") && song.bpm == 103.f;
    /* the save has the name, so the one there is and its name are never apart */
    char sv[600];
    snprintf(sv, sizeof sv, "%s/songs.sav", out);
    load &= song_save(sv), song_default(), load &= song_load(sv) && !strcmp(song.name, "BB");
    /* a new one: an untouched song leaves nothing on the card, one without a name gets one */
    sp(BTN_A), press(BTN_UP), press(BTN_UP), sp(BTN_A);
    int fresh = !song.name[0] && song.bpm == 116.f && chain_len() == 4 && song.chain_bars[0] == 4 && song.song_mode && !so_open;
    static float five[2 * RATE];
    engine_set_position(0), engine_set_playing(1); /* (its chain going on is no change either) */
    for (int i = 0; i < 11; i++)
        engine_render_io(NULL, five, RATE);
    engine_set_playing(0), fresh &= live.cur_slot == 1 && live.cur_kit == 5;
    sp(BTN_A), press(BTN_DOWN);
    sp(BTN_A), fresh &= !strcmp(song.name, "AA") && !on_card(out, "SONG-1");
    sp(BTN_A), press(BTN_UP), sp(BTN_A), song.bpm = 90.f, sp(BTN_A);
    sp(BTN_A), fresh &= on_card(out, "SONG-1") && song.bpm == 116.f && !song.name[0];
    /* renamed, the one there is with it; deleted at the second press only; a file that is no song leaves all as it is */
    sp(BTN_A), press(BTN_DOWN), press(BTN_DOWN), sp(BTN_A);
    int files = !strcmp(song.name, "BB");
    sp(BTN_A), press(BTN_Y), type_as(1, 3), files &= !strcmp(song.name, "BBB") && on_card(out, "BBB") && !on_card(out, "BB");
    press(BTN_DOWN), chord(BTN_Y), files &= on_card(out, "SONG-1"), press(BTN_UP), press(BTN_DOWN), chord(BTN_Y), files &= on_card(out, "SONG-1");
    ui_draw(fb), snprintf(p, sizeof p, "%s/songs_delete.ppm", out), write_ppm(p, fb);
    chord(BTN_Y), songs_wait(), files &= !on_card(out, "SONG-1") && !strcmp(song.name, "BBB");
    snprintf(p, sizeof p, "%s/songs/BAD.sav", out);
    FILE *f = fopen(p, "wb");
    fputs("not a song", f), fclose(f);
    press(BTN_B), sp(BTN_A);
    static Song was;
    press(BTN_UP), was = song, sp(BTN_A), files &= !memcmp(&was, &song, sizeof song) && so_open;
    /* a card that can't be written: nothing is loaded, nothing lost */
    ui_set_songs("/proc/hi5"), press(BTN_UP), was = song, sp(BTN_A);
    int full = !memcmp(&was, &song, sizeof song);
    snprintf(p, sizeof p, "%s/songs", out), ui_set_songs(p);
    press(BTN_B), sp(BTN_A);
    song.bpm = 88.f, ui_songs_end(), song_default();
    snprintf(p, sizeof p, "%s/songs/BBB.sav", out), full &= song_load(p) && song.bpm == 88.f;
    engine_set_playing(1);
    static float o[2 * RATE / 30];
    for (int i = 0; i < 30; i++)
        engine_render_io(NULL, o, RATE / 30), ui_tick(100), ui_draw(fb);
    snprintf(p, sizeof p, "%s/songs.ppm", out), write_ppm(p, fb);
    press(BTN_B), ui_draw(fb), snprintf(p, sizeof p, "%s/songs_page.ppm", out), write_ppm(p, fb);
    engine_set_playing(0);
    printf("songs: the page %d; saved by name, a copy, no name twice %d; loaded, the one before kept, the device's settings left %d; "
           "a new one %d; renamed, deleted, not a song %d; a card that fails, and the end %d (want 1: %d)\n",
           page, save, load, fresh, files, full, page && save && load && fresh && files && full);
    songs_clear(out), snprintf(p, sizeof p, "%s/songs", out), rmdir(p);
    ui_set_page(PAGE_PATTERN), song_default(), undo_reset();
}
static void test_kchain(const char *out, uint32_t *fb)
{
    char path[512], k[20], p[20];
    song_default(), engine_set_playing(0);
    song.bpm = 240.f;
    for (int i = 0; i < 4; i++) /* kit n has KICK's level at 10n; pattern A has a hit, B two */
        song.vol[V_KICK] = 10 * (i + 1), kit_save(i);
    song.cell[V_KICK][ROW_HIT] = (Cell){1, 16, 1, 0}, slot_save(0);
    song.cell[V_KICK][ROW_HIT].hits = 2, slot_save(1);
    song.chain_slot[0] = 1, song.chain_bars[0] = 1, song.chain_slot[1] = 2, song.chain_bars[1] = 2;
    song.kchain_kit[0] = 1, song.kchain_bars[0] = 1, song.kchain_kit[1] = 3, song.kchain_bars[1] = 2, song.kchain_kit[2] = 2, song.kchain_bars[2] = 1;
    /* off: nothing; on: round by itself, in loop mode and beside a chain of another length */
    song_mode_set(0), slot_load(0), kit_load(3);
    ring_bars(9, k, p);
    int off = !strcmp(k, "444444444") && !strcmp(p, "AAAAAAAAA");
    song.chain_slot[0] = 0; /* no patterns in the chain: the one there is goes on */
    kchain_play_from(0), ring_bars(9, k, p);
    int loop = !strcmp(k, "133213321") && !strcmp(p, "AAAAAAAAA");
    song.chain_slot[0] = 1, song.kchain_bars[1] = 1, chain_play_from(0), kchain_play_from(1), ring_bars(9, k, p);
    song.chain_bars[1] = 1;
    int both = !strcmp(k, "321321321") && !strcmp(p, "ABBABBABB");
    if (!off || !loop || !both)
        printf("  kits %s, patterns %s\n", k, p);
    song_mode_set(1);
    chain_play_from(0), kchain_play_from(0), ring_bars(9, k, p);
    both &= !strcmp(k, "132132132") && !strcmp(p, "ABABABABA");
    /* the same kit again plays on, with what was changed of it; another comes in as saved; an empty one is passed over */
    song.kchain_kit[1] = 1, song.kchain_kit[2] = 0;
    kchain_play_from(0), song.vol[V_KICK] = 70, live.cur_kit = -1, ring_bars(4, k, p);
    int edits = !strcmp(k, "7777");
    song.kchain_kit[1] = 9, song.kchain_kit[2] = 4, song.kchain_bars[2] = 1;
    kchain_play_from(0), ring_bars(4, k, p), edits &= !strcmp(k, "7741");
    /* kept in the save; a test build's from before it, and an older one, have none */
    snprintf(path, sizeof path, "%s/kchain.sav", out);
    song.kchain_kit[3] = 200;
    int kept = song_save(path);
    song_default();
    kept &= song_load(path) && song.song_mode && song.kchain_kit[2] == 4 && song.kchain_bars[1] == 1 && song.kchain_kit[3] == NKIT;
    for (int part = 0; part < 3; part++) { /* the test builds' saves, with 32 kits: 16 slots; 8; and before that no kit chain */
        slot_save(6), kit_save(20), song.kchain_kit[3] = 21, song.my[V_KICK][0].name[0] = 'K', song.slot_comp_with[6][1] = 2;
        song.magic = part ? 0x48493512u : 0x48493513u;
        FILE *f = fopen(path, "wb");
        write_older_song(f, NFMX, part == 2 ? SONG_V18A_SIZE : SONG_V19A_SIZE, part ? 8 : 16, 32), fclose(f);
        song_default();
        kept &= song_load(path) && song.kit_used[20] && song.slot_used[6] && !song.slot_used[8] && song.slot_cell[6][V_KICK][ROW_HIT].hits
                && song.slot_comp_with[6][1] == 2 && song.my[V_KICK][0].name[0] == 'K' && kchain_len() == (part == 2 ? 0 : 4) && song.kchain_bars[5] == 1;
    }
    song_default(), song_save(path);
    /* the page: R2 + A adds what the cursor is on; R2 + B opens the pop-up with it in hand */
    undo_reset();
    song.bpm = 120.f;
    kit_save(0), kit_save(4), kit_save(11), slot_save(0), slot_save(1), slot_save(12);
    ui_set_page(PAGE_SONG);
    sg_cur = 12, chord(BTN_A), chord(BTN_A);
    int page = chain_len() == 2 && song.chain_slot[1] == 13 && song.chain_bars[1] == 1;
    sg_cur = 5, chord(BTN_A), page &= chain_len() == 2; /* (an empty one isn't) */
    sg_cur = SG_KIT0 + 4, chord(BTN_A), page &= kchain_len() == 1 && song.kchain_kit[0] == 5;
    chord(BTN_L1), page &= !kchain_len(), chord(BTN_R1), page &= kchain_len() == 1;
    chord(BTN_B), page &= ch_open && ch_q == 1 && ch_hand[1] == 5 && ch_i[1] == 1;
    press(BTN_A), page &= song.kchain_kit[1] == 5 && ch_i[1] == 2;            /* pasted, and on to the next */
    press(BTN_UP), page &= song.kchain_kit[2] == 1;                           /* the first there is; then up and down them */
    press(BTN_UP), page &= song.kchain_kit[2] == 5, press(BTN_UP), page &= song.kchain_kit[2] == 12;
    press(BTN_UP), page &= song.kchain_kit[2] == 1, press(BTN_DOWN), page &= song.kchain_kit[2] == 12;
    press(BTN_X), press(BTN_X), page &= song.kchain_bars[2] == 3;             /* its repeats, 1 to 16 and round */
    press(BTN_Y), press(BTN_Y), press(BTN_Y), page &= song.kchain_bars[2] == CHAIN_REP;
    press(BTN_LEFT), chord(BTN_Y), page &= kchain_len() == 2 && song.kchain_kit[1] == 12 && song.kchain_bars[1] == CHAIN_REP; /* removed */
    chord(BTN_L1), page &= kchain_len() == 3;
    press(BTN_L1), page &= ch_q == 0, press(BTN_A), page &= chain_len() == 3 && song.chain_slot[2] == 13;
    press(BTN_LEFT), chord(BTN_A), page &= song.song_mode && live.chain_pos == 2 && live.cur_slot == 12;
    for (int i = 0; i < 20; i++)
        press(BTN_RIGHT), press(BTN_A);
    page &= chain_len() <= NCHAIN;
    press(BTN_B), page &= !ch_open, press(BTN_B), page &= !song.song_mode;
    sg_cur = SG_PLAY, press(BTN_A), page &= song.song_mode && live.cur_kit == 4;
    sg_cur = SG_CHAIN, press(BTN_A), page &= ch_open;
    for (int i = 0; i < 16; i++) {
        song.chain_slot[i] = (uint8_t)(i < 6 ? 1 + (i & 1) : 0), song.chain_bars[i] = (uint8_t)(1 << i % 4);
        song.kchain_kit[i] = (uint8_t)(i < 3 ? "\1\5\14"[i] : 0), song.kchain_bars[i] = (uint8_t)(1 + i);
    }
    chain_play_from(0), kchain_play_from(1);
    ch_q = 0, ch_i[0] = 2, ch_hand[0] = 2;
    engine_set_playing(1);
    static float o[2 * RATE / 30];
    for (int i = 0; i < 90; i++)
        engine_render_io(NULL, o, RATE / 30), ui_tick(33), ui_draw(fb);
    snprintf(path, sizeof path, "%s/kchain.ppm", out), write_ppm(path, fb);
    press(BTN_R1), ui_draw(fb), snprintf(path, sizeof path, "%s/kchain_kits.ppm", out), write_ppm(path, fb);
    press(BTN_B), sg_cur = 1, ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/song_chain.ppm", out), write_ppm(path, fb);
    sg_cur = SG_CHAIN, press(BTN_A);
    for (int i = 0; i < 16; i++) /* full */
        song.kchain_kit[i] = (uint8_t)(9 + i), song.kchain_bars[i] = song.chain_bars[i] = 16, song.chain_slot[i] = 1 + i, song.kit_used[8 + i] = song.slot_used[i] = 1;
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/kchain_full.ppm", out), write_ppm(path, fb);
    press(BTN_B);
    engine_set_playing(0);
    printf("kit chain: off nothing %d; round by itself over one pattern %d, beside the chain %d; changes kept, empty ones passed %d; "
           "saved, none in older ones %d; the page %d (want 1: %d)\n", off, loop, both, edits, kept, page,
           off && loop && both && edits && kept && page);
    song_default(), undo_reset();
}

static void test_remix(const char *out, uint32_t *fb)
{
    char path[512];
    static float o[2 * 512];
    int n[NREMIX + 1], each = 1;
    uint64_t h[NREMIX + 1];
    steps_default(), song_default(), song.bpm = 120.f;
    for (int v = 0; v < NV; v++)
        song.cell[v][ROW_GLITCH].on = 0;
    Song was = song;
    for (int k = 0; k <= NREMIX; k++) {
        h[k] = remix_bar_hits(k - 1, &n[k]);
        each &= n[k] > 0;
        for (int i = 0; i < k; i++)
            each &= h[i] != h[k];
    }
    int plain;
    int back = remix_bar_hits(-1, &plain) == h[0] && plain == n[0] && !memcmp(&was, &song, sizeof song);
    /* timed: from the next 16th, over at the bar line; held, on past it with another each bar; pressed again, off */
    live.step = 0, engine_set_playing(1);
    int held_ok = 1, seen = 0, last = -1;
    while (live.step < 5)
        engine_render_io(NULL, o, 256);
    engine_remix(1), engine_remix(0);
    int timed = live.remix_from == live.step + 1 && live.remix_to == 16;
    while (live.step < 16)
        engine_render_io(NULL, o, 256);
    timed &= !live.remix_to;
    while (live.step < 29)
        engine_render_io(NULL, o, 256);
    engine_remix(1), timed &= live.remix_to == 48; /* in the last beat: the next bar too */
    for (int bar = 2; bar < 6; bar++) {
        while (live.step < bar * 16 + 1)
            engine_render_io(NULL, o, 256);
        held_ok &= live.remix_to == bar * 16 + 16 && live.remix_style != last;
        last = live.remix_style, seen |= 1 << last;
    }
    held_ok &= (seen & (seen - 1)) != 0;
    engine_remix(0);
    while (live.step < 96)
        engine_render_io(NULL, o, 256);
    held_ok &= !live.remix_to;
    /* the buttons: L2 + START, L3, a pad; FILL ends it, so does stopping */
    ui_button(BTN_L2, 1), ui_button(BTN_START, 1);
    int btn = live.playing && live.remix_to > 0 && live.remix_held && !live.filter_held;
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/remix.ppm", out), write_ppm(path, fb);
    ui_button(BTN_START, 0), ui_button(BTN_L2, 0), btn &= live.remix_to > 0 && !live.remix_held;
    ui_remix(1), ui_remix(0), btn &= !live.remix_to;
    ui_midi_cc(0, 68, 127), btn &= live.remix_to > 0 && live.remix_held, ui_midi_gone(), btn &= !live.remix_held;
    live.fill = 1;
    engine_render_io(NULL, o, 512);
    for (int s = live.step; live.step == s;)
        engine_render_io(NULL, o, 256);
    btn &= !live.remix_to, live.fill = 0;
    ui_remix(1), engine_set_playing(0), btn &= !live.remix_to && !live.remix_held;
    ui_remix(1), btn &= !live.remix_to;
    ui_button(BTN_L2, 1), press(BTN_START), ui_button(BTN_L2, 0), btn &= live.playing && !live.remix_to; /* stopped: START plays */
    engine_set_playing(0);
    printf("remix: %d ways, each its own beat %d (hits in the bar %d:", NREMIX, each, n[0]);
    for (int k = 1; k <= NREMIX; k++)
        printf(" %d", n[k]);
    printf("); the bar after as it was, the song untouched %d; to the bar line %d, held another each bar %d; the buttons %d (want 1: %d)\n", back,
           timed, held_ok, btn, each && back && timed && held_ok && btn);
    song_default(), undo_reset(), engine_init(RATE);
}

/* one's own sounds: kept by name, gone round after the ready-made ones, saved over, deleted, undone, in the save; the kits past
 * the first eight */
static void test_own(const char *out, uint32_t *fb)
{
    char path[512];
    song_default(), undo_reset(), engine_set_playing(0), ui_set_page(PAGE_SYNTH), ui_synth_full(0);
    for (int i = 0; i < NV; i++)
        song.param[i][P_DECAY] = 33 + i;
    song.mv[V_KICK][0] = (Mover){.target = 1, .shape = 1, .rate = 2, .depth = 20};
    Song was = song;
    int v = -1;
    ui_button(BTN_A, 1), press(BTN_START), ui_button(BTN_A, 0); /* the name it is offered */
    int keep = np_is_open() && !live.playing;
    ui_draw(fb), snprintf(path, sizeof path, "%s/sound_name.ppm", out), write_ppm(path, fb);
    press(BTN_START);
    for (int i = 0; i < NV; i++)
        v = song.my[i][0].name[0] ? i : v;
    keep &= !np_is_open() && v >= 0;
    if (v < 0)
        v = 0;
    char plain[KIT_NAME];
    snprintf(plain, sizeof plain, "%s-1", voice_names[v]);
    keep &= !strcmp(song.my[v][0].name, plain) && sound_now(v) == sound_count(v) - 1 && !memcmp(was.param, song.param, sizeof was.param);
    ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "%s/sound_own.ppm", out), write_ppm(path, fb);
    int n = sound_count(v), all = 1;
    ui_button(BTN_R2, 1), press(BTN_A), all &= !my_is(v, 0) || n == 1;
    for (int i = 0; i < n - 1; i++) /* all the way round, back on it */
        press(BTN_A);
    ui_button(BTN_R2, 0);
    all &= my_is(v, 0) && sound_now(v) == n - 1;
    /* changed, saved over: the same one */
    song.param[v][P_DECAY] = 50;
    ui_button(BTN_A, 1), press(BTN_START), ui_button(BTN_A, 0), press(BTN_START);
    all &= my_count(v) == 1 && my_is(v, 0) && song.my[v][0].param[P_DECAY] == 50;
    ui_button(BTN_A, 1), press(BTN_SELECT), ui_button(BTN_A, 0);
    all &= !my_count(v);
    chord(BTN_L1), all &= my_count(v) == 1;
    /* the hat's too, and every place; the save */
    for (int i = 0; i < NMY + 1; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "H%d", i), song.param[V_HAT][H_PITCH] = i - 8, song.hat_x[0] = i;
        all &= my_save(V_HAT, nm) == (i < NMY ? i : -1);
    }
    my_load(V_HAT, 3), all &= song.param[V_HAT][H_PITCH] == -5 && song.hat_x[0] == 3;
    my_clear(V_HAT, 0), all &= my_count(V_HAT) == NMY - 1 && !strcmp(song.my[V_HAT][0].name, "H1");
    kit_save(20), snprintf(song.kit_name[20], KIT_NAME, "FAR"), kit_save(9), kit_save(NKIT - 1);
    was = song;
    snprintf(path, sizeof path, "%s/own.sav", out);
    int kept = song_save(path);
    song_default(), kept &= song_load(path) && !memcmp(was.my, song.my, sizeof was.my) && song.kit_used[20] && !strcmp(song.kit_name[20], "FAR");
    memset(song.my, 0xff, sizeof song.my), song_save(path), song_default(), kept &= song_load(path) && !my_count(V_SUB);
    song = was;
    /* the SONG page: the slots and the kits one grid, twelve across and four down */
    ui_set_page(PAGE_SONG);
    memset(song.kit_used, 0, sizeof song.kit_used);
    sg_cur = 0;
    for (int i = 0; i < SLOT_ROW; i++)
        press(BTN_RIGHT);
    int rows = kit_at(0);
    press(BTN_DOWN), rows &= kit_at(6), press(BTN_DOWN), press(BTN_DOWN), rows &= kit_at(18);
    press(BTN_LEFT), rows &= sg_cur == NSLOT - 1, press(BTN_DOWN), rows &= sg_cur == SG_CHAIN, press(BTN_UP), rows &= sg_cur == NSLOT - 1;
    press(BTN_RIGHT), press(BTN_UP), rows &= kit_at(12);
    song = was;
    ui_draw(fb), snprintf(path, sizeof path, "%s/song_more_kits.ppm", out), write_ppm(path, fb);
    press(BTN_UP), press(BTN_UP), press(BTN_UP), rows &= sg_cur == SG_CHAIN, press(BTN_DOWN), rows &= sg_cur == SG_KIT0;
    printf("own sounds: kept by name %d, gone round, over, deleted, undone %d, in the save %d; %d kits, on one grid with the slots %d (want 1: %d)\n",
           keep, all, kept, NKIT, rows, keep && all && kept && rows);
    song_default(), undo_reset(), ui_set_page(PAGE_PATTERN), ui_synth_full(1);
}

/* PLAY's turns of the beat, through its buttons: each changes what is played and is gone once let go, those that strip leave
 * fewer hits, none is there before its level; the rolls' three; each has its picture */
static void test_turns(const char *out, uint32_t *fb)
{
    static const struct { int a, b, c, twice, d1, d2, pf, level, fewer; const char *shot; } T[] = {
        {BTN_RIGHT, BTN_DOWN, -1, 0, -1, -1, PF_THIN, 2, 1, "play_thin"},   {BTN_UP, BTN_RIGHT, -1, 0, -1, -1, PF_FALL, 3, 0, "play_fall"},
        {BTN_RIGHT, -1, -1, 1, -1, -1, PF_PAIRS, 4, 1, "play_two"},      {BTN_UP, BTN_DOWN, -1, 0, -1, -1, PF_GAPS, 5, 0, "play_gaps"},
        {BTN_UP, -1, -1, 1, -1, -1, PF_HALF, 6, 1, "play_half"},         {BTN_UP, BTN_RIGHT, BTN_DOWN, 0, -1, -1, PF_GATHER, 7, 0, "play_gather"},
        {BTN_DOWN, -1, -1, 1, -1, -1, PF_TOLL, 9, 1, "play_toll"},          {BTN_DOWN, -1, -1, 0, BTN_B, BTN_X, PF_ALONE, 11, 1, "play_alone"},
        {BTN_UP, -1, -1, 0, BTN_Y, -1, -1, 8, 0, "play_roll_fall"},      {BTN_RIGHT, -1, -1, 0, BTN_Y, -1, -1, 10, 0, "play_roll_threes"},
        {BTN_DOWN, -1, -1, 0, BTN_Y, -1, -1, 12, 0, "play_roll_between"}};
    static float o[2 * RATE];
    char path[512], line[32];
    int does = 1, gone = 1, locked = 1, sane = 1;
    printf("  PLAY's turns, hits in four bars (as it is, turned):");
    for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
        uint64_t beat[2][NV] = {{0}};
        uint32_t hits[2] = {0, 0};
        const int btn[] = {T[i].d1, T[i].d2, T[i].a, T[i].b, T[i].c};
        for (int lev = 0; lev < 2; lev++) { /* a level too early, then there */
            engine_set_playing(0), song_default(), song.bpm = 120.f, undo_reset();
            snprintf(line, sizeof line, "%d", T[i].level - 1 + lev);
            ui_play_load(line), ui_set_page(PAGE_PLAY), ui_tick(2000);
            Song was = song;
            engine_set_playing(1);
            if (T[i].twice)
                press(btn[2]), ui_tick(100);
            for (int k = 0; k < 5; k++)
                if (btn[k] >= 0)
                    ui_button(btn[k], 1);
            ui_tick(1);
            uint32_t c0[NV];
            for (int v = 0; v < NV; v++)
                c0[v] = live.trig_count[v];
            for (int f = 0; f < 480; f++) { /* 32 steps a second and a half: four bars in eight seconds */
                uint32_t w[NV];
                for (int v = 0; v < NV; v++)
                    w[v] = live.trig_count[v], form.grow[v] = 0.f;
                engine_render_io(NULL, o, RATE / 60), ui_tick(f % 3 ? 17 : 16);
                for (int v = 0; v < NV; v++)
                    if (live.trig_count[v] != w[v])
                        beat[lev][v] = beat[lev][v] * 31 + (uint64_t)live.step + 1;
                for (int k = 0; k < RATE / 60 * 2; k++)
                    sane &= fabsf(o[k]) < 1.01f;
                if (lev && f % 2)
                    ui_draw(fb);
                if (lev && f == 300 + (T[i].pf == PF_GATHER) * 60)
                    snprintf(path, sizeof path, "%s/%s.ppm", out, T[i].shot), write_ppm(path, fb);
            }
            int on = T[i].pf >= 0 && live.perf >> T[i].pf & 1;
            locked &= T[i].pf < 0 || on == lev;
            for (int v = 0; v < NV; v++)
                hits[lev] += live.trig_count[v] - c0[v];
            for (int k = 4; k >= 0; k--)
                if (btn[k] >= 0)
                    ui_button(btn[k], 0);
            ui_tick(16);
            gone &= !live.perf && !memcmp(&was, &song, sizeof song);
        }
        uint32_t plain = 0; /* the beat untouched */
        if (T[i].fewer) {
            uint32_t c0 = 0;
            for (int v = 0; v < NV; v++)
                c0 += live.trig_count[v];
            engine_set_playing(0), engine_set_playing(1);
            for (int f = 0; f < 480; f++)
                engine_render_io(NULL, o, RATE / 60);
            for (int v = 0; v < NV; v++)
                plain += live.trig_count[v];
            plain -= c0;
        }
        printf(" %s %u", T[i].shot + 5, hits[1]);
        int other = memcmp(beat[0], beat[1], sizeof beat[0]) != 0;
        if (!other || !hits[1] || (T[i].fewer && hits[1] * 10 > plain * 8 && T[i].pf != PF_ALONE))
            does = 0, printf(" (changes the beat %d, of %u)", other, plain);
        else if (plain)
            printf("/%u", plain);
    }
    printf("\n");
    ui_set_page(PAGE_PATTERN), ui_play_load("1"), song_default();
    printf("play turns: each its own %d, not before its level %d, given back %d, in range %d (want 1: %d)\n", does, locked, gone, sane,
           does && locked && gone && sane);
}

/* PLAY's pads in sets (SELECT): each does its own thing with one button, from its level; let go, the song, its settings and
 * the sound are as they were; F1 keeps the beat as it was heard and F2 the effect, and only then is it there */
static void pad_hits(uint32_t on[NV], int bars, float *left, uint32_t *fb) /* the 32nds a bar's hits fall on, the last bar's */
{
    static float o[2 * 64];
    uint32_t was[NV];
    float top = 0.f;
    int from = (live.step & ~15) + 16, to = from + bars * 16;
    for (int v = 0; v < NV; v++)
        was[v] = live.trig_count[v];
    for (int f = 0; live.step < to; f++) {
        if (!(live.step & 15) && live.step >= from)
            for (int v = 0; v < NV && engine_position() - live.step < 0.02; v++)
                on[v] = 0;
        engine_render_io(NULL, o, 64);
        for (int k = 0; k < 128; k++)
            top = fmaxf(top, fabsf(o[k]));
        for (int v = 0; v < NV; v++) {
            if (live.trig_count[v] != was[v] && live.step >= from && live.step < to)
                on[v] |= 1u << ((int)floor(engine_position() * 2.0 + 0.4) & 31);
            was[v] = live.trig_count[v], form.grow[v] = 0.f;
        }
        if (f % 11 == 0)
            ui_tick(16);
        if (fb && f % 45 == 0)
            ui_draw(fb);
    }
    *left = top;
}
static void pad_song(int set, int level)
{
    char line[8];
    engine_set_playing(0), song_default(), song.bpm = 120.f, undo_reset(), snprintf(line, sizeof line, "%d", level);
    for (int v = 0; v < NV; v++) /* (a stutter is hits of its own) */
        song.cell[v][ROW_STUT].on = song.cell[v][ROW_GLITCH].on = 0;
    ui_play_load(line), ui_set_page(PAGE_PLAY), ui_tick(16);
    for (int i = 0; i < set; i++)
        press(BTN_SELECT), ui_tick(16);
}
static void test_pads(const char *out, uint32_t *fb)
{
    static const int btn[3] = {BTN_UP, BTN_RIGHT, BTN_DOWN};
    static const struct { signed char set, i, level, tail, pf; const char *shot; } T[] = {
        {1, 0, 1, TAIL_ECHO, -1, "pad_echo"}, {1, 1, 3, TAIL_CLOUD, -1, "pad_cloud"}, {1, 2, 6, TAIL_BACK, -1, "pad_back"},
        {2, 0, 4, 0, PF_APART, "pad_apart"}, {2, 1, 8, 0, PF_RUSH, "pad_rush"}, {2, 2, 10, 0, PF_ANSWER, "pad_answer"},
        {3, 0, 2, 0, PF_THIN, NULL}, {3, 1, 3, 0, PF_FALL, NULL}, {3, 2, 4, 0, PF_PAIRS, NULL}, {4, 0, 5, 0, PF_GAPS, NULL},
        {4, 1, 6, 0, PF_HALF, NULL}, {4, 2, 7, 0, PF_GATHER, NULL}, {5, 0, 9, 0, PF_TOLL, NULL}, {5, 2, 13, 0, PF_SPILL, NULL}};
    static Song was, all;
    static float a[2 * RATE], b[2 * RATE];
    char p[512];
    int one = 1, early = 1, back = 1, print = 1, kits = 1, loud = 1, quiet = 1;
    float left;
    for (unsigned n = 0; n < sizeof T / sizeof *T; n++) {
        uint32_t plain[NV], on[NV], kept[NV];
        /* sets with nothing open are passed over, so the one it is in is asked for by going round at the top level */
        if (T[n].level > 1) {
            pad_song(T[n].set, 20), live.play_level = form.level = T[n].level - 1;
            ui_button(btn[T[n].i], 1), ui_tick(16);
            early &= !live.tail && !live.perf, ui_button(btn[T[n].i], 0), ui_tick(16);
        }
        pad_song(T[n].set, 20), live.play_level = form.level = T[n].level, was = song;
        engine_set_playing(1), engine_set_position(0.5), pad_hits(plain, T[n].pf == PF_SPILL ? 2 : 1, &left, NULL), engine_set_position(0.5);
        ui_button(btn[T[n].i], 1), ui_tick(16);
        one &= live.tail == T[n].tail && live.perf == (T[n].pf < 0 ? 0 : 1 << T[n].pf);
        pad_hits(on, T[n].pf == PF_SPILL ? 2 : 1, &left, T[n].shot ? fb : NULL), loud &= left > 0.05f && left < 1.01f;
        if (T[n].shot)
            snprintf(p, sizeof p, "%s/%s.ppm", out, T[n].shot), write_ppm(p, fb);
        one &= T[n].tail ? !memcmp(plain, on, sizeof on) : memcmp(plain, on, sizeof on) != 0;
        back &= !memcmp(&was, &song, sizeof song);
        if (T[n].pf >= 0) { /* printed in the bar it is in, then loaded a page away: the same bar */
            pad_hits(on, 1, &left, NULL);
            engine_set_position(live.step - 1 + 0.5); /* (still in the bar just heard) */
            ui_keep(0);
            print &= song.slot_used[0] && !strncmp(toast, "THE BEAT AS", 11);
            all = song, memcpy(&all.slot_cell, &was.slot_cell, sizeof was.slot_cell), memcpy(all.slot_used, was.slot_used, sizeof was.slot_used);
            memcpy(all.slot_st, was.slot_st, sizeof was.slot_st), memcpy(all.slot_rate, was.slot_rate, sizeof was.slot_rate);
            print &= !memcmp(all.cell, was.cell, sizeof was.cell) && !memcmp(&all.st, &was.st, sizeof was.st) && !memcmp(all.rate, was.rate, sizeof was.rate);
            int bar = live.step & ~15;
            ui_button(btn[T[n].i], 0), ui_tick(16), ui_set_page(PAGE_PATTERN), ui_tick(16);
            slot_load(0), engine_set_position(bar - 32);
            pad_hits(kept, 2, &left, NULL); /* (the second of the two is the bar that was heard) */
            int same = 1;
            for (int v = 0; v < NV; v++) /* RUSH falls between the 32nds: the nearest */
                same &= kept[v] == on[v] || (T[n].pf == PF_RUSH && __builtin_popcount(kept[v]) == __builtin_popcount(on[v]));
            if (!same) {
                printf("  printed, pad %u:", n);
                for (int v = 0; v < NV; v++)
                    printf(" %08x/%08x", kept[v], on[v]);
                printf("\n");
            }
            print &= same;
        }
        else {
            ui_keep(1);
            kits &= song.kit_used[0] && song.kit_deep[0][V_KICK] == T[n].tail << 4 && !song.deep[V_KICK] && !memcmp(was.param, song.param, sizeof was.param);
            ui_button(btn[T[n].i], 0), ui_tick(16);
            back &= !live.tail && !live.perf;
            /* let go: two seconds on it is the sound of a drum that never had it */
            engine_set_playing(0), engine_render_io(NULL, b, RATE), engine_render_io(NULL, b, RATE), engine_render_io(NULL, b, RATE);
            for (int k = 0; k < 2 * RATE; k++)
                quiet &= fabsf(b[k]) < 1e-3f;
            engine_trigger(V_SNARE, 1.f), engine_render_io(NULL, a, RATE);
            /* the kit has it, on any page, SYNTH says so, and A + X takes it off */
            ui_set_page(PAGE_SYNTH), kit_load(0), engine_render_io(NULL, b, RATE), engine_trigger(V_SNARE, 1.f), engine_render_io(NULL, b, RATE);
            kits &= tail_now(V_SNARE) == T[n].tail && rms_diff(a, b, RATE) > 1e-3;
            snprintf(p, sizeof p, "%s/pads.sav", out);
            kits &= song_save(p), song.kit_deep[0][V_KICK] = 0, kits &= song_load(p) && song.kit_deep[0][V_KICK] == T[n].tail << 4, remove(p);
            ui_draw(fb);
            if (n == 0)
                ui_tick(4000), ui_draw(fb), snprintf(p, sizeof p, "%s/synth_echo.ppm", out), write_ppm(p, fb);
            while (syn_v != V_SNARE)
                press(BTN_RIGHT);
            hold(BTN_A, BTN_X), kits &= !tail_now(V_SNARE);
        }
    }
    /* on the drum held alone; that drum's roll goes into the pattern */
    pad_song(1, 6), engine_set_playing(1), ui_button(BTN_Y, 1), ui_button(BTN_UP, 1);
    uint32_t on[NV];
    pad_hits(on, 1, &left, NULL), ui_keep(1), ui_keep(0);
    kits &= song.kit_deep[0][V_SNARE] >> 4 == TAIL_ECHO && !(song.kit_deep[0][V_KICK] >> 4);
    print &= __builtin_popcount(song.slot_st[0].mask[V_SNARE][ROW_HIT]) >= 16 && __builtin_popcount(song.slot_st[0].mask[V_KICK][ROW_HIT]) < 16;
    ui_button(BTN_Y, 0), ui_button(BTN_UP, 0), ui_tick(16), engine_set_playing(0);
    ui_play_load("1"), song_default(), undo_reset(), ui_set_page(PAGE_PATTERN);
    printf("play pads: one button each %d, not before its level %d, heard and in range %d; nothing left in the song %d or ringing %d; "
           "F1 keeps the beat as heard %d, F2 the effect, taken off again %d (want 1: %d)\n",
           one, early, loud, back, quiet, print, kits, one && early && loud && back && quiet && print && kits);
}

/* RECORD on MIX + EACH DRUM: the sound is the one without the lanes, to the bit (made beside it in a process of its own),
 * and the six files are the lanes, each a mono file from the mix's first frame to its last; the row, and that it is kept */
static void test_tracks(const char *out)
{
    enum { B = 512, FR = 4 * RATE / B * B };
    static float lanes[NLANE * FR], in[2 * FR], mix[2 * FR];
    static int16_t pcm[2 * FR], got[2 * FR];
    int nr;
    char v[32], line[160], here[512], path[512], msg[600];
    const UapRow *row = ui_input_rows(&nr) + nr - 1;
    ui_play_load("4");
    row->value(v, sizeof v, row->ud);
    int kept = !strcmp(row->label, "RECORD") && !strcmp(v, "MIX") && !ui_rec_tracks();
    row->press(row->ud), row->value(v, sizeof v, row->ud);
    kept &= !strcmp(v, "MIX + EACH DRUM") && ui_rec_tracks();
    ui_play_save(line, sizeof line), row->adjust(1, row->ud), kept &= !ui_rec_tracks();
    ui_play_load(line), kept &= ui_rec_tracks();

    song_default(), song.bpm = 120.f, song.send[V_SNARE] = 50, song.master_drive = 40, song.in_route = IN_ALL;
    engine_set_playing(0), engine_init(RATE);
    for (int i = 0; i < 2 * FR; i++)
        in[i] = 0.4f * sinf(0.04f * (float)(i / 2));
    size_t room = sizeof pcm + sizeof mix;
    char *aside = mmap(NULL, room, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    int same = aside != MAP_FAILED;
    fflush(stdout);
    for (int fl = 0; fl < 2 && same; fl++) { /* in 16 bits, and in float with an input */
        pid_t p = fork();
        if (!p) {
            engine_set_playing(1);
            for (int n = 0; n < FR; n += B)
                if (fl)
                    engine_render_io(in + 2 * n, (float *)(aside + sizeof pcm) + 2 * n, B);
                else
                    engine_render((int16_t *)aside + 2 * n, B);
            _exit(0);
        }
        int st = 1;
        same &= p > 0 && waitpid(p, &st, 0) == p && !st;
        if (fl) {
            p = fork(); /* (so that the recording below starts from the same place) */
            if (!p) {
                engine_set_playing(1);
                for (int n = 0; n < FR; n += B)
                    engine_render_tracks(in + 2 * n, NULL, mix + 2 * n, lanes + NLANE * n, B);
                _exit(memcmp(mix, aside + sizeof pcm, sizeof mix) != 0);
            }
            same &= p > 0 && waitpid(p, &st, 0) == p && !st;
        }
    }
    int files = getcwd(here, sizeof here) != NULL && chdir(out) == 0;
    mkdir("tracks", 0755);
    files &= chdir("tracks") == 0;
    static const char *const name[] = {"", "_SUB", "_KICK", "_SNARE", "_PERC", "_HAT", "_REVERB"};
    for (int k = 0; k < 7; k++)
        snprintf(path, sizeof path, "rec/HI5_001%s.wav", name[k]), unlink(path);
    int none = !wr_track_count();
    chord(BTN_START);
    files &= wr_track_count() == NLANE && live.playing;
    for (int n = 0; n < FR; n += B) {
        if (n == FR / B / 2 * B)
            row->press(row->ud); /* (the one under way goes on as it began) */
        float *l = wr_track_count() ? lanes + NLANE * n : NULL;
        engine_render_tracks(NULL, pcm + 2 * n, NULL, l, B);
        wr_push_tracks(pcm + 2 * n, l, NLANE, B, RATE, engine_position(), engine_steps_per_frame());
        if (n % (32 * B) == 0)
            usleep(2000);
    }
    same &= !memcmp(pcm, aside, sizeof pcm);
    chord(BTN_START);
    for (int i = 0; i < 400 && !wr_poll(msg, sizeof msg); i++)
        usleep(5000);
    files &= !strncmp(msg, "SAVED rec/HI5_001.wav + 6 TRACKS", 32);
    int heard = 0;
    for (int k = 0; k < 7; k++) {
        snprintf(path, sizeof path, "rec/HI5_001%s.wav", name[k]);
        FILE *f = fopen(path, "rb");
        uint8_t h[44] = {0};
        int ch = k ? 1 : 2;
        files &= f && fread(h, 1, 44, f) == 44 && h[22] == ch && fread(got, 2 * (size_t)ch, FR, f) == FR && fgetc(f) == EOF;
        if (f)
            fclose(f);
        int loud = 0;
        for (int n = 0; k && n < FR; n++) {
            files &= abs(got[n] - (int)(lanes[n * NLANE + k - 1] * 32768.f)) <= 1;
            loud |= abs(got[n]) > 300;
        }
        heard += loud;
        files &= k || !memcmp(got, pcm, sizeof pcm);
    }
    files &= heard == 6;
    chord(BTN_START), none &= wr_state() != WR_OFF && !wr_track_count(), chord(BTN_START); /* back on MIX: no lanes made */
    for (int i = 0; i < 400 && !wr_poll(msg, sizeof msg); i++)
        usleep(5000);
    engine_set_playing(0);
    files &= chdir(here) == 0;
    if (aside != MAP_FAILED)
        munmap(aside, room);
    printf("tracks: the sound the same with them %d, six files the lanes from the mix's first frame %d (%d heard), none "
           "on MIX %d, the row kept %d (want 1: %d)\n", same, files, heard, none, kept, same && files && none && kept);
    song_default(), undo_reset(), ui_play_load("4");
    engine_init(RATE);
}

static void test_undo(const char *out)
{
    static uint32_t fb[SCREEN_W * SCREEN_H];
    static Song was[33];
    char path[512];
    engine_set_playing(0);

    /* whatever is pressed, on every page, every change comes back one by one, and goes forth again */
    int fuzz = 1, seen = 0;
    srand(7);
    static const int keys[] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, BTN_X, BTN_Y, BTN_SELECT, BTN_L1, BTN_R1};
    for (int run = 0; run < 60; run++) {
        song_default(), undo_reset();
        ui_set_page(PAGE_PATTERN + run % 5), ui_synth_full(run & 1);
        int n = 0;
        was[0] = song;
        for (int i = 0; i < 400 && n < 32; i++) {
            int b = keys[rand() % (int)(sizeof keys / sizeof *keys)];
            if (rand() % 5 == 0 && (b == BTN_Y || b == BTN_A || b == BTN_X || b == BTN_B))
                chord(b);
            else
                press(b);
            engine_set_playing(0);
            so_open = 0; /* (another song starts the undo again: test_songs) */
            ui_tick(1000); /* (so that no two presses are one change) */
            if (memcmp(&song, &was[n], sizeof song))
                was[++n] = song;
        }
        seen += n;
        np_close(); /* (a kit was being named: the pop-up has the buttons) */
        for (int i = n - 1; i >= 0; i--)
            chord(BTN_L1), fuzz &= !memcmp(&song, &was[i], sizeof song);
        chord(BTN_L1), fuzz &= !memcmp(&song, &was[0], sizeof song); /* nothing left */
        for (int i = 1; i <= n; i++)
            chord(BTN_R1), fuzz &= !memcmp(&song, &was[i], sizeof song);
    }

    /* a value turned is one change, each roll of the dice one; a new change after an undo is the end of what was undone;
     * what the song did by itself stays; the deck's oldest goes when it is full */
    song_default(), undo_reset();
    ui_set_page(PAGE_SYNTH), ui_synth_full(1);
    for (int v = 0; v < NV; v++)
        press(BTN_LEFT);
    static Song s0, s1, s2;
    s0 = song;
    for (int i = 0; i < 5; i++)
        press(BTN_X), ui_tick(100);
    s1 = song;
    int one = memcmp(&s0, &s1, sizeof s0) != 0;
    ui_tick(1000);
    chord(BTN_L1), one &= !memcmp(&song, &s0, sizeof s0);
    chord(BTN_R1), one &= !memcmp(&song, &s1, sizeof s1);
    ui_randomize_sounds(), s2 = song, ui_randomize_sounds();
    song.bpm = 99.f, song.cell[V_HAT][ROW_HIT].rot = 3; /* (as a leader and the chain do) */
    chord(BTN_L1);
    s2.bpm = 99.f, s2.cell[V_HAT][ROW_HIT].rot = 3;
    one &= !memcmp(&song, &s2, sizeof s2);
    ui_randomize_sounds(), s2 = song;
    chord(BTN_R1), one &= !memcmp(&song, &s2, sizeof s2);
    for (int i = 0; i < 40; i++)
        ui_randomize_sounds();
    int deep = 0;
    for (int i = 0; i < 40; i++)
        s2 = song, chord(BTN_L1), deep += memcmp(&song, &s2, sizeof s2) != 0;
    one &= deep == 32;
    ui_midi_cc(0, 20, 5), s2 = song, ui_midi_cc(0, 20, 90), ui_midi_cc(0, 20, 70); /* a knob's sweep: one */
    chord(BTN_L1), one &= song.param[V_SUB][P_DECAY] != s2.param[V_SUB][P_DECAY] || memcmp(&song, &s2, sizeof s2);

    song_default(), undo_reset(), ui_set_page(PAGE_SYNTH), ui_synth_full(1);
    s0 = song;
    /* a leader's tempo moving in the middle of a turn is no part of it */
    press(BTN_X), ui_tick(50), song.bpm = 101.f, press(BTN_X), ui_tick(1000);
    s0.bpm = 101.f;
    one &= memcmp(&song, &s0, sizeof s0) != 0, chord(BTN_L1), one &= !memcmp(&song, &s0, sizeof s0);

    /* RECORD: from stop, the first frame is the song's first; playing, from the next bar line; the file is the sound, frame
     * for frame; the tail after STOP is in it; no file is written over */
    enum { FR = 6 * RATE, B = 512 };
    static int16_t pcm[2 * (FR + B)], got[2 * (FR + B)];
    char here[512], dir[512], msg[600];
    int home = getcwd(here, sizeof here) != NULL;
    snprintf(dir, sizeof dir, "%s/recording", out);
    mkdir(dir, 0755);
    int rec = home && chdir(dir) == 0;
    DIR *d = opendir("rec");
    for (struct dirent *e; d && (e = readdir(d));) /* what this check left there last time */
        if (!strncmp(e->d_name, "HI5_", 4))
            snprintf(path, sizeof path, "rec/%.200s", e->d_name), unlink(path);
    if (d)
        closedir(d);
    int starts[2] = {-1, -1};
    for (int k = 0; k < 2; k++) {
        song_default(), song.bpm = 120.f;
        engine_set_playing(0), engine_init(RATE);
        if (k)
            engine_set_playing(1);
        int n = 0, frames = 0, end = 0;
        for (; n < FR; n += B) {
            if (n == (k ? 20 * B : 0))
                chord(BTN_START), rec &= wr_state() == WR_ARMED && live.playing;
            if (n >= 4 * RATE && live.playing)
                engine_set_playing(0);
            if (n >= 5 * RATE && !end)
                chord(BTN_START), end = n;
            engine_render(pcm + 2 * n, B);
            wr_push(pcm + 2 * n, B, RATE, engine_position(), engine_steps_per_frame());
            if (k && n == 3 * RATE / B * B)
                ui_tick(2000), ui_draw(fb), snprintf(path, sizeof path, "../recording.ppm"), write_ppm(path, fb);
            if (n % (32 * B) == 0)
                usleep(2000);
        }
        for (int i = 0; i < 400 && !wr_poll(msg, sizeof msg); i++)
            usleep(5000);
        rec &= !strncmp(msg, "SAVED rec/HI5_00", 16) && wr_state() == WR_OFF;
        snprintf(path, sizeof path, "rec/HI5_%03d.wav", k + 1);
        FILE *f = fopen(path, "rb");
        uint8_t h[44] = {0};
        if (f) {
            rec &= fread(h, 1, 44, f) == 44;
            frames = (int)fread(got, 4, FR, f);
            fclose(f);
        }
        uint32_t bytes = h[40] | h[41] << 8 | h[42] << 16 | (uint32_t)h[43] << 24, hz = h[24] | h[25] << 8 | h[26] << 16;
        starts[k] = end - frames;
        rec &= !memcmp(h, "RIFF", 4) && !memcmp(h + 36, "data", 4) && (int)bytes == 4 * frames && hz == RATE && frames > 0 &&
               starts[k] >= 0 && !memcmp(got, pcm + 2 * starts[k], (size_t)frames * 4);
    }
    rec &= starts[0] == 0 && abs(starts[1] - 2 * RATE) <= 1;

    /* called off before the bar line: no file; a full card: said, and what fitted is a whole file */
    engine_set_playing(1);
    engine_render(pcm, B);
    chord(BTN_START), chord(BTN_START);
    for (int i = 0; i < 400 && !wr_poll(msg, sizeof msg); i++)
        usleep(5000);
    int off = !strcmp(msg, "RECORDING CALLED OFF") && access("rec/HI5_003.wav", F_OK);
    struct rlimit lim, small;
    fflush(stdout);
    signal(SIGXFSZ, SIG_IGN);
    getrlimit(RLIMIT_FSIZE, &lim);
    small = lim, small.rlim_cur = 100000;
    engine_set_playing(0);
    setrlimit(RLIMIT_FSIZE, &small);
    chord(BTN_START);
    for (int n = 0; n < 2 * RATE; n += B)
        engine_render(pcm, B), wr_push(pcm, B, RATE, engine_position(), engine_steps_per_frame());
    msg[0] = 0;
    for (int i = 0; i < 400 && !wr_poll(msg, sizeof msg); i++)
        usleep(5000);
    setrlimit(RLIMIT_FSIZE, &lim);
    struct stat st;
    off &= strstr(msg, "KEPT") != NULL && !stat("rec/HI5_003.wav", &st) && st.st_size > 44 && st.st_size <= 100000;
    engine_set_playing(0);
    rec &= chdir(here) == 0;

    printf("undo: %d changes on every page back and forth %d; one turn one change, the song's own kept %d\n", seen, fuzz, one);
    printf("record: starts on the bar to the frame, the file the sound %d (%d, %d); called off, a full card %d; undo and record "
           "(want 1: %d)\n", rec, starts[0], starts[1] - 2 * RATE, off, fuzz && one && seen > 600 && rec && off);
    song_default(), undo_reset();
    ui_set_page(PAGE_PATTERN), ui_synth_full(1);
    engine_init(RATE);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--midi-chart")) { /* the CC table of docs/MIDI.md */
        song_default();
        ui_midi_chart(stdout);
        return 0;
    }
    const char *out = argc > 1 ? argv[1] : ".";
    srand(1);
    song_default();
    engine_init(RATE);
    if (argc > 2)
        samples_load_dir(argv[2]);
    ui_init();
    printf("first page: PLAY %d (want 1)\n", ui_page() == PAGE_PLAY);
    ui_set_page(PAGE_PATTERN); /* (where the session starts) */
    if (argc > 3 && !strcmp(argv[3], "--play-demo")) {
        play_demo(out);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--play-bonds")) {
        play_bonds(out);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--play-call")) {
        play_call(out);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--play-pairs")) {
        play_pairs(out);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--new")) { /* 0.12's: rates, one's own sounds, PLAY's turns, COMP, REMIX, the kit chain alone */
        static uint32_t scr[SCREEN_W * SCREEN_H];
        test_rate(out, scr), test_own(out, scr), test_turns(out, scr), test_comp(out, scr), test_remix(out, scr), test_kchain(out, scr), test_pads(out, scr), test_grains(), test_off(), test_keep(out, scr), test_songs(out, scr);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--kits")) { /* the default kits alone, and their clips */
        static uint32_t scr[SCREEN_W * SCREEN_H];
        test_first_kits(out, scr), test_first_song(out);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--load")) { /* a save read */
        printf("%s: %d, kits", argv[4], song_load(argv[4]));
        for (int i = 0; i < NKIT; i++)
            if (song.kit_used[i])
                printf(" %s", kit_label(i));
        printf("; bpm %.1f morph %d to %d, step lanes %d, slots %d%d%d\n", song.bpm, song.morph, song.morph_to, song.st.seq[V_HAT], song.slot_used[0], song.slot_used[1], song.slot_used[2]);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[3], "--motion")) { /* that check alone */
        test_fill(out);
        test_motion(out);
        test_perc(out);
        test_motion_off(out);
        test_by_input(out);
        test_undo(out);
        test_tracks(out);
        return 0;
    }
    ui_set_songs("build/test/songs"); /* (not the app's) */
    ui_synth_full(1); /* (the script and the checks below work through every setting) */

    const int total_ms = 28500, chunk_ms = 10, chunk = RATE * chunk_ms / 1000;
    int16_t *pcm = malloc(sizeof(int16_t) * 2 * RATE * total_ms / 1000);
    static uint32_t fb[SCREEN_W * SCREEN_H];
    size_t ev = 0;
    char path[512];
    for (int t = 0, f = 0; t < total_ms; t += chunk_ms, f += chunk) {
        for (; ev < sizeof script / sizeof *script && script[ev].ms <= t; ev++) {
            if (script[ev].shot) {
                ui_draw(fb);
                snprintf(path, sizeof path, "%s/%s.ppm", out, script[ev].shot);
                write_ppm(path, fb);
            }
            else
                ui_button(script[ev].btn, script[ev].down);
        }
        engine_render(pcm + 2 * f, chunk);
        ui_tick(chunk_ms);
    }
    snprintf(path, sizeof path, "%s/session.wav", out);
    write_wav(path, pcm, RATE * total_ms / 1000);
    printf("bpm after tap: %.1f, samples: %d, PERC/STUT rot after 2x X: %d\n", song.bpm, nsamples,
           song.cell[V_PERC][ROW_STUT].rot);
    printf("mix: PERC vol=%d pan=%d drive=%d\n", song.vol[V_PERC], song.pan[V_PERC], song.drive[V_PERC]);
    printf("song page: slots used %d%d, kit1 used %d, chain", song.slot_used[0], song.slot_used[1],
           song.kit_used[0]);
    for (int i = 0; i < chain_len(); i++)
        printf(" %c x%d", 'A' + song.chain_slot[i] - 1, song.chain_bars[i]);
    printf(", mode=%d pos=%d\n", song.song_mode, live.chain_pos);

    /* song chain: A for 1 bar, B (SUB off) for 2 bars, loop; watch the
     * pattern swap at the bar lines */
    engine_set_playing(0);
    song_default();
    song.out_mode = OUT_STEREO;
    slot_save(0);
    song.cell[V_SUB][ROW_HIT].on = 0;
    slot_save(1);
    song.chain_slot[0] = 1, song.chain_bars[0] = 1;
    song.chain_slot[1] = 2, song.chain_bars[1] = 2;
    chain_play_from(0);
    engine_set_playing(1);
    float sps16 = RATE * 15.f / song.bpm * 16.f;
    printf("chain:");
    for (int bar = 0; bar < 7; bar++) {
        engine_render(pcm, (int)sps16);
        printf(" bar%d=%c(sub %s)", bar + 1, 'A' + live.chain_pos, song.cell[V_SUB][ROW_HIT].on ? "on" : "off");
    }
    printf("\n");
    engine_set_playing(0);

    /* wifi sync: an older (32-byte) leader at 128 BPM, 5.3 steps ahead; we
     * start at 120 BPM and must lock tempo, transport and phase. Its packets
     * carry the position being made, which runs SYNC_WIRE_LEAD_US ahead of
     * the one heard: that's where we line up. */
    {
        song_default();
        song.sync_mode = SYNC_AUTO;
        sync_core_init(&hi5_sync, 0x80000000u); /* high id: the fake leader wins */
        uint8_t pkt[SYNC_PKT_LEN] = {0};
        uint64_t t = 0;
        double lpos = 5.3, lbpm = 128.0;
        int chunk_sync = RATE / 100; /* 10 ms */
        double last_err = 99;
        for (int i = 0; i < 400; i++) { /* 4 s */
            if (i % 10 == 0) {
                memcpy(pkt, "HI5S", 4);
                pkt[4] = 1, pkt[5] = 1, pkt[6] = SYNC_AUTO, pkt[7] = 0;
                uint32_t id = 7;
                memcpy(pkt + 8, &id, 4);
                float b = (float)lbpm;
                memcpy(pkt + 12, &b, 4);
                memcpy(pkt + 16, &lpos, 8);
                memcpy(pkt + 24, &t, 8);
                sync_handle_packet(pkt, SYNC_PKT_MIN, t); /* an older unit's packet */
            }
            engine_render(pcm, chunk_sync);
            lpos += lbpm / 60.0 * 4.0 * 0.01;
            t += 10000;
            if (i == 399) {
                double e = fmod(lpos - SYNC_WIRE_LEAD_US * lbpm / 15e6 - engine_position(), 16.0);
                if (e > 8)
                    e -= 16;
                if (e <= -8)
                    e += 16;
                last_err = e;
            }
        }
        const SyncStatus *ss = sync_status();
        printf("sync: bpm=%.1f playing=%d peers=%d leader=%d phase err after 4 s = %.3f steps (%.1f ms)\n", song.bpm,
               live.playing, ss->peers, ss->following, last_err, last_err * 15000.0 / song.bpm);
        engine_set_playing(0);
        engine_set_rate(1.0);
        song.sync_mode = SYNC_OFF;
    }

    /* kits: save, change, load restores synth params and mix balance */
    song_default();
    song.param[V_KICK][P_RATIO] = 5;
    song.hat_x[HX_SHINE] = 40;
    song.pan[V_PERC] = -60;
    kit_save(2);
    song.param[V_KICK][P_RATIO] = 1;
    song.hat_x[HX_SHINE] = 0;
    song.pan[V_PERC] = 0;
    kit_load(2);
    printf("kit: ratio=%d shine=%d perc pan=%d cur_kit=%d\n", song.param[V_KICK][P_RATIO], song.hat_x[HX_SHINE],
           song.pan[V_PERC], live.cur_kit);

    /* DELAY / GRAIN inserts: hold R2+UP through a kick, release, and the
     * tail keeps going (CRUSH for comparison dies at once) */
    {
        static const int types[3] = {FXT_CRUSH, FXT_DELAY, FXT_GRAIN};
        for (int k = 0; k < 3; k++) {
            song_default();
            song.out_mode = OUT_STEREO;
            fx_slot_set_type(&song.fx[0], types[k]);
            song.fx[0].mix = 100;
            engine_set_playing(0);
            for (int i = 0; i < 4; i++)
                engine_render(pcm, RATE);
            live.fx_held[0] = 1;
            engine_audition(V_KICK);
            engine_render(pcm, RATE);
            int pk = 0;
            for (int i = 0; i < RATE; i++)
                if (abs(pcm[2 * i]) > pk)
                    pk = abs(pcm[2 * i]);
            live.fx_held[0] = 0;
            engine_render(pcm, RATE / 10); /* let the dry kick finish */
            engine_render(pcm, RATE);
            double rms = 0;
            for (int i = 0; i < RATE; i++)
                rms += (double)pcm[2 * i] * pcm[2 * i];
            printf("fx %s held: peak %d; tail rms after release %.0f\n", fx_type_name(types[k]), pk,
                   sqrt(rms / RATE));
        }
    }

    /* reverb: full send on the kick, both types, tail after the kick */
    for (int type = 0; type < NVERB; type++) {
        song_default();
        song.out_mode = OUT_STEREO;
        song.verb_type = type;
        song.verb_time = 70;
        song.send[V_KICK] = 100;
        for (int i = 0; i < 4; i++)
            engine_render(pcm, RATE);
        engine_audition(V_KICK);
        engine_render(pcm, RATE / 4);
        int pk = 0;
        for (int i = 0; i < RATE / 4; i++)
            if (abs(pcm[2 * i]) > pk)
                pk = abs(pcm[2 * i]);
        double rms[3];
        for (int w = 0; w < 3; w++) { /* 0.25..0.75, 1.25..1.75, 2.25..2.75 s */
            engine_render(pcm, RATE / 2);
            rms[w] = 0;
            for (int i = 0; i < RATE / 2; i++)
                rms[w] += (double)pcm[2 * i] * pcm[2 * i];
            rms[w] = sqrt(rms[w] / (RATE / 2));
            engine_render(pcm, RATE / 2);
        }
        printf("reverb %s: peak %d, tail rms at 0.5 s %.0f, 1.5 s %.0f, 2.5 s %.0f\n", type ? "SPRING" : "DIGITAL",
               pk, rms[0], rms[1], rms[2]);
    }

    /* hat RESO / SHINE: must stay sane in level */
    for (int k = 0; k < 5; k++) {
        song_default();
        song.out_mode = OUT_STEREO;
        song.hat_x[HX_RESO] = k == 1 ? 50 : k == 2 || k == 3 ? 100 : 0;
        song.hat_x[HX_SHINE] = k >= 3 ? 100 : 0;
        for (int i = 0; i < 4; i++)
            engine_render(pcm, RATE);
        engine_audition(V_HAT);
        engine_render(pcm, RATE / 2);
        int pk = 0;
        double rms = 0;
        for (int i = 0; i < RATE / 2; i++) {
            if (abs(pcm[2 * i]) > pk)
                pk = abs(pcm[2 * i]);
            rms += (double)pcm[2 * i] * pcm[2 * i];
        }
        printf("hat reso=%d shine=%d: peak %d rms %.0f\n", song.hat_x[HX_RESO], song.hat_x[HX_SHINE], pk,
               sqrt(rms / (RATE / 2)));
    }

    /* pan hard left: the right channel goes quiet; drive raises the RMS;
     * in mono + clock mode pan is ignored (audio on L, clock on R) */
    for (int k = 0; k < 4; k++) {
        song_default();
        song.out_mode = k == 3 ? OUT_MONO_CLOCK : OUT_STEREO;
        song.pan[V_KICK] = k == 0 || k == 3 ? -100 : 0;
        song.drive[V_KICK] = k == 2 ? 100 : 0;
        engine_set_playing(0);
        for (int i = 0; i < 4; i++) /* let every earlier voice tail die */
            engine_render(pcm, RATE);
        engine_audition(V_KICK);
        engine_render(pcm, RATE / 2);
        int pl = 0, pr = 0;
        double rms = 0;
        for (int i = 0; i < RATE / 2; i++) {
            if (abs(pcm[2 * i]) > pl)
                pl = abs(pcm[2 * i]);
            if (abs(pcm[2 * i + 1]) > pr)
                pr = abs(pcm[2 * i + 1]);
            rms += (double)pcm[2 * i] * pcm[2 * i];
        }
        printf("kick pan=%d drive=%d%s: peak L %d R %d, rms L %.0f\n", song.pan[V_KICK], song.drive[V_KICK],
               song.out_mode == OUT_MONO_CLOCK ? " mono+clk" : "", pl, pr, sqrt(rms / (RATE / 2)));
    }

    /* SUB at max decay: time for an audition to fall 40 dB below its peak */
    song_default();
    song.out_mode = OUT_STEREO;
    song.param[V_SUB][P_DECAY] = 100;
    engine_set_playing(0);
    engine_render(pcm, RATE); /* let earlier voices die */
    engine_audition(V_SUB);
    engine_render(pcm, RATE * 8);
    float pk = 0.f;
    int last = 0;
    for (int i = 0; i < RATE * 8; i++)
        if (abs(pcm[2 * i]) > pk)
            pk = (float)abs(pcm[2 * i]);
    for (int i = 0; i < RATE * 8; i++)
        if (abs(pcm[2 * i]) > pk * 0.01f)
            last = i;
    printf("sub: decay 100 -> -40 dB after %.2f s\n", (float)last / RATE);
    snprintf(path, sizeof path, "%s/sub808.wav", out);
    write_wav(path, pcm, RATE * 8);

    /* mono + clock output: pulse spacing and width on the clock channel */
    int ppqn_idx[3] = {1, 5, 6};
    for (int k = 0; k < 3; k++) {
        song_default();
        song.bpm = 120.f;
        song.out_mode = OUT_MONO_CLOCK;
        song.clk_ppqn = ppqn_idx[k];
        engine_set_playing(0);
        engine_render(pcm, 4800);
        engine_set_playing(1);
        engine_render(pcm, RATE * 4);
        int edges = 0, first = -1, prev = 0, width = 0, inside = 0;
        double sum_gap = 0;
        float lmax = 0.f;
        for (int i = 0; i < RATE * 4; i++) {
            int hi = pcm[2 * i + 1] > 16000;
            if (hi && !prev) {
                if (first >= 0)
                    sum_gap += i - inside;
                if (first < 0)
                    first = i;
                inside = i;
                edges++;
            }
            if (hi && edges == 1)
                width++;
            prev = hi;
            if (abs(pcm[2 * i]) > lmax)
                lmax = (float)abs(pcm[2 * i]);
        }
        printf("clock: %d PPQN at 120 BPM -> %d pulses in 4 s, mean gap %.2f ms, width %.2f ms, "
               "audio peak on L %.2f\n",
               clk_ppqn_value(ppqn_idx[k]), edges, sum_gap / (edges - 1) * 1000.0 / RATE,
               width * 1000.0 / RATE, lmax / 32768.f);
    }
    engine_set_playing(0);

    /* a v0.0.1 save (shorter Song, old magic) still loads */
    song_default();
    song.bpm = 99.f;
    song.magic = 0x48493501u;
    snprintf(path, sizeof path, "%s/v1.sav", out);
    FILE *sf = fopen(path, "wb");
    fwrite(&song, SONG_V1_SIZE, 1, sf);
    fclose(sf);
    song_default();
    int ok = song_load(path);
    printf("v0.0.1 save: loaded=%d bpm=%.0f fx0=%s out_mode=%d\n", ok, song.bpm,
           fx_type_name(song.fx[0].type), song.out_mode);

    /* a v0.0.2 save at 24 PPQN (then index 3) still means 24 PPQN, and
     * saves without pan / drive get the default pans */
    song_default();
    song.magic = 0x48493502u;
    song.clk_ppqn = 3;
    song.pan[V_HAT] = 99;
    snprintf(path, sizeof path, "%s/v2.sav", out);
    sf = fopen(path, "wb");
    fwrite(&song, SONG_V3_SIZE, 1, sf);
    fclose(sf);
    song_default();
    song.pan[V_HAT] = 0;
    ok = song_load(path);
    printf("v0.0.2 save: loaded=%d ppqn=%d hat pan=%d\n", ok, clk_ppqn_value(song.clk_ppqn), song.pan[V_HAT]);

    /* a v0.0.5 save (no slots / chain) loads with an empty chain */
    song_default();
    song.magic = 0x48493504u;
    song.chain_slot[0] = 3;
    snprintf(path, sizeof path, "%s/v5.sav", out);
    sf = fopen(path, "wb");
    fwrite(&song, SONG_V4_SIZE, 1, sf);
    fclose(sf);
    ok = song_load(path);
    printf("v0.0.5 save: loaded=%d chain len=%d bars0=%d\n", ok, chain_len(), song.chain_bars[0]);

    /* a v0.0.7 save (no kits) loads with empty kits */
    song_default();
    song.magic = 0x48493506u;
    song.sync_mode = SYNC_LEAD;
    snprintf(path, sizeof path, "%s/v7.sav", out);
    sf = fopen(path, "wb");
    write_old_song(sf, NFMX, SONG_V6_SIZE);
    fclose(sf);
    ok = song_load(path);
    int kits = 0;
    for (int i = 0; i < NKIT; i++)
        kits += song.kit_used[i];
    printf("v0.0.7 save: loaded=%d sync=%d kits used=%d\n", ok, song.sync_mode, kits);

    /* ---- TrimUI: the newer sync (Columbia Street's): a leader's packet sets
     * our tempo, and over a slow, uneven network the follower is heard within
     * a millisecond of the leader */
    {
        song_default();
        uint8_t spkt[SYNC_PKT_LEN];
        song.bpm = 140.f;
        song.sync_mode = SYNC_LEAD;
        sync_core_init(&hi5_sync, 5);
        sync_make_packet(spkt, 1000);
        song_default();
        song.sync_mode = SYNC_AUTO;
        sync_core_init(&hi5_sync, 100);
        sync_handle_packet(spkt, sizeof spkt, 2000);
        printf("sync: new packet %d bytes, bpm=%.1f following=%d\n", (int)sizeof spkt, song.bpm,
               sync_status()->following);
        engine_set_rate(1.0);
        double mean, worst;
        float delay;
        sim_sync(1, &mean, &worst, &delay);
        printf("sync timing: packets 3-43 ms late, read every 33 ms -> off by %.2f ms on average, %.2f at worst, "
               "trip measured %.1f ms (want under 1 and 2: %d)\n",
               mean, worst, delay, mean < 1.0 && worst < 2.0);
        sim_sync(0, &mean, &worst, &delay);
        printf("sync timing, a leader without echo: off by %.2f ms on average (want under 6: %d)\n", mean, mean < 6.0);
    }

    /* ---- the update prompt: A starts the install; B closes it without
     * reaching the page underneath (B on PATTERN takes a hit away) */
    {
        song_default();
        engine_set_playing(0);
        ui_set_page(PAGE_PATTERN);
        ui_tick(10);
        ui_draw(fb);
        int before_px = (fb[120 * SCREEN_W + SCREEN_W / 2] & 0xffffff) == 0x8c64ff;
        snprintf(fake_update.latest, sizeof fake_update.latest, "9.9.9");
        fake_update.state = UP_AVAILABLE;
        ui_set_update(&fake_update, fake_install);
        ui_tick(10);
        ui_draw(fb);
        int shown = !before_px && (fb[120 * SCREEN_W + SCREEN_W / 2] & 0xffffff) == 0x8c64ff; /* the panel's border */
        snprintf(path, sizeof path, "%s/update.ppm", out);
        write_ppm(path, fb);
        ui_button(BTN_A, 1);
        ui_button(BTN_A, 0);
        ui_draw(fb);
        snprintf(path, sizeof path, "%s/update_install.ppm", out);
        write_ppm(path, fb);
        int started = fake_update.state == UP_INSTALLING;
        fake_update.state = UP_AVAILABLE;
        Song before = song;
        ui_button(BTN_B, 1);
        ui_button(BTN_B, 0);
        ui_tick(10);
        ui_draw(fb);
        int closed = (fb[120 * SCREEN_W + SCREEN_W / 2] & 0xffffff) != 0x8c64ff;
        int same = !memcmp(&before, &song, sizeof before);
        printf("update prompt: shown %d, A installs %d, B closes it %d, pattern untouched %d\n", shown, started, closed,
               same);
        ui_set_update(NULL, NULL);
    }

    test_audio_input(out, fb);

    /* ---- MIDI notes play the voices (General MIDI drums), through brickio's MIDI */
    {
        song_default();
        engine_set_playing(0);
        midi_reset();
        uint32_t k0 = live.trig_count[V_KICK], s0 = live.trig_count[V_SNARE], h0 = live.trig_count[V_HAT];
        const uint8_t m[] = {0x99, 36, 100, 38, 0, 0x89, 42, 0, 0x90, 60, 100, 0x99, 42, 90};
        midi_feed(m, sizeof m, 1000);
        int ch, note, vel, struck, ours = 0, all = 0;
        while (midi_take_note(&ch, &note, &vel, &struck))
            ours += ui_midi_note(ch, note, vel), all++;
        int kick = live.trig_count[V_KICK] == k0 + 1, snare_off = live.trig_count[V_SNARE] == s0,
            hat = live.trig_count[V_HAT] == h0 + 1;
        printf("midi notes: 36 plays the kick %d, a velocity 0 doesn't play %d, 42 the hat %d, 60 not ours %d (want 1: %d)\n",
               kick, snare_off, hat, all == 5 && ours == 4, kick && snare_off && hat && all == 5 && ours == 4);
        midi_reset();
    }

    /* ---- each note on the frame it came in on: a kick at each of several moments, in blocks of several sizes,
     * starts the same number of frames after it was played; and struck by the reader, the main thread only does
     * the rest */
    {
        static int16_t nb[2 * 1024];
        static const int sizes[] = {64, 256, 480, 1024};
        const double npf = 1e9 / RATE;
        const uint64_t base = 5000000000ull;
        const uint8_t on[] = {0x99, 36, 100}, off[] = {0x89, 36, 0};
        int lo = 1 << 30, hi = -1, once = 1;
        ui_set_page(PAGE_SONG);
        ui_tick(1);
        for (int z = 0; z < 4; z++)
            for (int k = 0; k < 7; k++) {
                song_default();
                engine_init(RATE);
                engine_set_playing(0);
                midi_reset();
                for (int i = 0; i < (z + k ? 1 : 12) * RATE; i += 1024) /* what rang before dies away */
                    engine_render(nb, 1024);
                int bs = sizes[z], at = 1500 + 211 * k, sent = 0, first = -1;
                uint32_t was = live.trig_count[V_KICK];
                for (int f = 0; f < 6000 && first < 0; f += bs) {
                    if (!sent && at < f + bs) /* it comes in while this stretch of time passes */
                        midi_notes_raw(0, on, 3, base + (uint64_t)(at * npf) + 10, NULL), sent = 1;
                    engine_hit_time(base + (uint64_t)(f * npf), npf);
                    engine_render(nb, bs);
                    for (int i = 0; i < bs && first < 0; i++)
                        if (abs(nb[2 * i]) > 300)
                            first = f + i;
                }
                midi_notes_raw(0, off, 3, base + 200000000ull, NULL);
                int ch, note, vel, struck, n = 0;
                while (midi_take_note(&ch, &note, &vel, &struck))
                    once &= note == 36 && struck == (vel > 0) && ui_midi_played(note, vel), n++;
                once &= n == 2 && live.trig_count[V_KICK] == was + 1;
                lo = first - at < lo ? first - at : lo, hi = first - at > hi ? first - at : hi;
            }
        /* on the PLAY page: any note plays, held until its end */
        song_default(), engine_init(RATE), engine_set_playing(0), midi_reset();
        ui_set_page(PAGE_PLAY);
        ui_tick(1);
        const uint8_t c5[] = {0x90, 100 + V_KICK, 100, 100 + V_KICK, 0}; /* 100: SUB by its place in fives */
        uint32_t was = live.trig_count[V_KICK];
        midi_notes_raw(0, c5, 3, 0, NULL);
        engine_render(nb, 64);
        int play = live.trig_count[V_KICK] == was + 1 && live.tex_drums >> V_KICK & 1, ch, note, vel, struck;
        while (midi_take_note(&ch, &note, &vel, &struck))
            ui_midi_played(note, vel);
        play &= live.tex_drums >> V_KICK & 1;
        midi_notes_raw(0, c5 + 3, 2, 0, NULL); /* running status: its end */
        while (midi_take_note(&ch, &note, &vel, &struck))
            ui_midi_played(note, vel);
        play &= live.tex_drums == 0 && live.trig_count[V_KICK] == was + 1;
        printf("midi notes on their frame: first heard %d to %d frames after, in blocks of 64 to 1024 (want within 1: %d), "
               "each struck once %d, on the PLAY page held till its end %d (want 1: %d)\n", lo, hi,
               lo >= 0 && hi - lo <= 1, once, play, once && play);
        ui_set_page(PAGE_SONG);
        ui_tick(1);
        midi_reset();
    }

    /* ---- USB MIDI (midi.c), bytes in as from a port: START plays from the
     * first step, the tempo and the phase follow the clock, STOP stops */
    {
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        uint64_t t = 1000000;
        uint32_t trig0 = 0;
        for (int v = 0; v < NV; v++)
            trig0 += live.trig_count[v];
        midi_feed(&start, 1, t);
        int started = live.playing;
        engine_render(pcm, 64);
        uint32_t trig1 = 0;
        for (int v = 0; v < NV; v++)
            trig1 += live.trig_count[v];
        int first = live.step == 0 && trig1 > trig0;
        double worst = 0.0;
        for (int i = 1; i <= 24 * 16; i++) { /* 16 beats at 120 BPM: a tick each 20.833 ms */
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000); /* the time between ticks */
            if (i > 24 * 12) {
                double err = fabs(engine_position() - i / 6.0);
                worst = err > worst ? err : worst;
            }
        }
        float bpm_in = song.bpm;
        int following = midi_following();
        midi_feed(&stop, 1, t);
        printf("midi clock in: START plays %d from the first step %d, 120 BPM -> %.1f (%d), "
               "phase within %.3f steps (want under 0.1: %d), STOP stops %d\n",
               started, first, bpm_in, fabsf(bpm_in - 120.f) < 0.5f && following, worst, worst < 0.1, !live.playing);

        { /* MIDI CC: the hat chosen, its first param, its HIT cell, the tempo, a mute */
            song_default();
            midi_reset();
            uint8_t m[3] = {0xb9, 2, 127}; /* channel 10: any channel is heard */
            int mch, mcc, mv, n = 0;
            midi_feed(m, 3, 1000);
            m[1] = 14, m[2] = 0;
            midi_feed(m, 3, 2000);
            m[1] = 103, m[2] = 127; /* HIT steps: 16 */
            midi_feed(m, 3, 3000);
            m[1] = 85, m[2] = 127;  /* BPM: 250 */
            midi_feed(m, 3, 4000);
            m[1] = 29, m[2] = 127;  /* muted */
            midi_feed(m, 3, 5000);
            m[1] = 7, m[2] = 100;   /* not one of ours */
            midi_feed(m, 3, 6000);
            while (midi_take_cc(&mch, &mcc, &mv))
                n += ui_midi_cc(mch, mcc, mv);
            int ok = n == 5 && song.param[V_HAT][0] == param_def(V_HAT, 0)->min &&
                     song.cell[V_HAT][ROW_HIT].steps == EUCLID_STEPS && song.bpm == 250.f && song.mute[V_HAT] &&
                     !song.mute[V_SUB];
            printf("midi cc: hat chosen, its first param at the bottom, HIT 16 steps, BPM 250, muted, CC7 not ours: %d\n", ok);
            song_default();
            midi_reset();
        }

        { /* program change: 1-8 the pattern slots, 9-40 the kits; empty ones and the rest change nothing */
            song_default();
            midi_reset();
            song.cell[V_HAT][ROW_HIT].hits = 7, slot_save(2);
            song.cell[V_HAT][ROW_HIT].hits = 2, slot_save(0);
            int home = song.param[V_KICK][0];
            song.param[V_KICK][0] = 9, kit_save(1);
            song.param[V_KICK][0] = home;
            int mch, mcc, mv;
#define PROGRAM(...) \
    do { \
        const uint8_t pm[] = {__VA_ARGS__}; \
        midi_feed(pm, sizeof pm, 1000); \
        while (midi_take_cc(&mch, &mcc, &mv)) \
            ui_midi_cc(mch, mcc, mv); \
    } while (0)
            PROGRAM(0xc5, 2); /* any channel */
            int slot = song.cell[V_HAT][ROW_HIT].hits == 7 && live.cur_slot == 2 && song.param[V_KICK][0] == home;
            PROGRAM(0xc0, 9);
            int kit = song.param[V_KICK][0] == 9 && live.cur_slot == 2;
            Song was = song;
            PROGRAM(0xc0, 4, 12, 41, 48, 127); /* running status: an empty slot, an empty kit, an empty slot past H, not ours */
            int none = !memcmp(&was, &song, sizeof song) && live.cur_slot == 2;
            PROGRAM(0xc0, 0, 0xb0, 2, 127, 103, 0, 0xc0, 2); /* A, a CC to A's pattern, then C: in that order */
            int order = song.cell[V_HAT][ROW_HIT].hits == 7 && song.cell[V_HAT][ROW_HIT].steps != 1;
            slot_save(8), slot_load(0);
            PROGRAM(0xc0, 32);
            slot &= live.cur_slot == 8; /* 33: I */
            slot_clear(8);
#undef PROGRAM
            printf("midi program: 3 loads slot C and 33 I %d, 10 kit 2 %d, empty or past 48 nothing %d, in order with the CCs %d: %d\n",
                   slot, kit, none, order, slot && kit && none && order);
            song_default();
            midi_reset();
        }

        song_default();
        song.bpm = 120.f;
        engine_init(RATE);
        engine_set_playing(1);
        midi_reset();
        midi_set_latency(0.f);
        uint8_t mout[64];
        int ticks_out = 0, starts = 0, stops = 0;
        t = 5000000;
        for (int i = 0; i < 400; i++) { /* 4 s in 10 ms steps */
            engine_render(pcm, RATE / 100);
            t += 10000;
            int n = midi_clock_step(t, mout, sizeof mout);
            for (int k = 0; k < n; k++)
                ticks_out += mout[k] == 0xf8, starts += mout[k] == 0xfa;
        }
        engine_set_playing(0);
        int n = midi_clock_step(t + 10000, mout, sizeof mout);
        for (int k = 0; k < n; k++)
            stops += mout[k] == 0xfc;
        printf("midi clock out: START %d, %d ticks in 4 s at 120 BPM (want 192: %d), STOP %d\n", starts, ticks_out,
               abs(ticks_out - 192) <= 1, stops);
        midi_reset();
    }
    /* ---- the SONG page's MIDI setting: AUTO follows a clock coming in and
     * sends one, SEND only sends (and ignores one coming in), FOLLOW only
     * follows, OFF neither; the setting cycles on the page with X */
    {
        static int16_t pcm[2048 * 2];
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        int got[NMIDIMODE][2], ok = 1;
        static const int want[NMIDIMODE][2] = {{1, 1}, {0, 1}, {1, 0}, {0, 0}}; /* follows, sends */
        for (int m = 0; m < NMIDIMODE; m++) {
            song_default();
            song.midi_mode = m;
            engine_init(RATE);
            engine_set_playing(0);
            midi_reset();
            midi_set_latency(0.f);
            uint64_t t = 1000000;
            midi_feed(&start, 1, t);
            for (int i = 0; i < 48; i++) {
                t += 20833;
                midi_feed(&tick, 1, t);
                engine_render(pcm, 1000);
            }
            got[m][0] = midi_following() && live.playing;
            midi_feed(&stop, 1, t);
            engine_set_playing(0);
            midi_reset();
            engine_set_playing(1);
            uint8_t out[64];
            int ticks = 0;
            for (int i = 0; i < 100; i++) {
                engine_render(pcm, RATE / 100);
                t += 10000;
                int n = midi_clock_step(t, out, sizeof out);
                for (int k = 0; k < n; k++)
                    ticks += out[k] == 0xf8;
            }
            engine_set_playing(0);
            midi_clock_step(t + 10000, out, sizeof out);
            got[m][1] = ticks > 0;
            ok &= got[m][0] == want[m][0] && got[m][1] == want[m][1];
        }
        midi_reset();
        /* on the page: down from the last kit is MIDI, where A steps it on */
        song_default();
        ui_set_page(PAGE_SONG);
        sg_cur = SG_KIT0 + NKIT - 1;
        ui_button(BTN_DOWN, 1), ui_button(BTN_DOWN, 0);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        int page = song.midi_mode == MIDI_SEND;
        ui_button(BTN_RIGHT, 1), ui_button(BTN_RIGHT, 0);
        ui_button(BTN_A, 1), ui_button(BTN_A, 0);
        page &= song.midi_clock_only == 1;
        ui_draw(fb);
        char mp[600];
        snprintf(mp, sizeof mp, "%s/song_midi.ppm", out);
        write_ppm(mp, fb);
        song.midi_mode = MIDI_AUTO;
        song.midi_clock_only = 0;
        ui_set_page(PAGE_PATTERN);
        printf("midi modes (follows, sends): AUTO %d %d, SEND %d %d, FOLLOW %d %d, OFF %d %d; MIDI and START set on the SONG page %d "
               "(want 1: %d)\n",
               got[0][0], got[0][1], got[1][0], got[1][1], got[2][0], got[2][1], got[3][0], got[3][1], page,
               ok && page);
    }
    /* ---- the Brick clock link and MIDI clock-only (midi.c, link.c) */
    {
        static int16_t pcm[2048 * 2];
        const uint8_t start = 0xfa, stop = 0xfc, tick = 0xf8;
        /* clock only: START and STOP pass by, the tempo still follows */
        song_default();
        song.midi_clock_only = 1;
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        uint64_t t = 1000000;
        midi_feed(&start, 1, t);
        int start_ignored = !live.playing;
        for (int i = 0; i < 48; i++) {
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000);
        }
        int tempo = midi_following() && fabsf(song.bpm - 120.f) < 0.2f;
        engine_set_playing(1); /* started by hand */
        midi_feed(&stop, 1, t);
        int stop_ignored = live.playing;
        engine_set_playing(0);

        /* the link: a leader at 137.37 BPM sends where its sound is every 20 ms;
         * this one, stopped, joins it mid-song and holds it */
        static const double tempos[] = {137.37, 200.0, 224.5, 250.0};
        double worst_ms_at[4], worst_ms = 0.0, bpm = 0.0, lat = 512.0 / RATE, lead0 = 37.25;
        int joined = 1, exact_tempo = 1;
        uint8_t msg[16];
        for (int k = 0; k < 4; k++) {
            bpm = tempos[k];
            song_default();
            song.midi_clock_only = 0;
            engine_init(RATE);
            engine_set_playing(0);
            midi_reset();
            midi_set_latency((float)lat);
            t = 5000000;
            double worst = 0.0;
            for (int i = 0; i < 400; i++) { /* 8 s */
                double lead = lead0 + (double)(t - 5000000) * 1e-6 * bpm / 15.0;
                /* after a few seconds, how far this one's sound is from the leader's, now */
                if (i > 150) {
                    double heard = engine_position() - lat * song.bpm / 15.0;
                    double e = fabs(lead - heard);
                    worst = e > worst ? e : worst;
                }
                int n = midi_link_pos(msg, sizeof msg, lead, bpm, 1);
                /* it arrives 0.15 to 0.45 ms after it was sent (USB through the hub and
                 * the thread waking), at random, while this one plays on */
                int late = (int)(0.00015 * RATE) + rand() % (int)(0.0003 * RATE + 1);
                engine_render(pcm, late);
                midi_feed(msg, n, t + (uint64_t)late * 1000000 / RATE);
                if (i == 0)
                    joined &= live.playing;
                engine_render(pcm, RATE / 50 - late);
                t += 20000;
            }
            worst_ms_at[k] = worst * 15000.0 / bpm;
            worst_ms = fmax(worst_ms, worst_ms_at[k]);
            exact_tempo &= fabs(song.bpm - bpm) < 0.001;
        }
        /* the leader stops: so does this one */
        int n = midi_link_pos(msg, sizeof msg, 0.0, bpm, 0);
        midi_feed(msg, n, t);
        int stops = !live.playing;

        /* clock only over the link: started by hand somewhere else, it lines up the bar */
        song.midi_clock_only = 1;
        midi_reset();
        engine_init(RATE);
        engine_set_playing(0);
        engine_set_playing(1);
        engine_set_position(5.3);
        double bar_err = 99.0;
        for (int i = 0; i < 150; i++) {
            double lead = lead0 + (double)(t - 5000000) * 1e-6 * bpm / 15.0;
            n = midi_link_pos(msg, sizeof msg, lead, bpm, 1);
            midi_feed(msg, n, t);
            engine_render(pcm, RATE / 50);
            t += 20000;
            if (i == 149) {
                double heard = engine_position() - lat * song.bpm / 15.0;
                double d = lead + (20000 * 1e-6 + 0.0003) * bpm / 15.0 - heard;
                bar_err = fabs(d - 16.0 * floor((d + 8.0) / 16.0));
            }
        }
        n = midi_link_pos(msg, sizeof msg, 0.0, bpm, 0);
        midi_feed(msg, n, t);
        int no_stop = live.playing; /* the clock only: the leader stopping doesn't stop it */
        engine_set_playing(0);
        song.midi_clock_only = 0;

        /* a Brick following another clock passes it on to the ones linked to it */
        midi_reset();
        midi_set_latency(0.f);
        engine_init(RATE);
        t = 9000000;
        midi_feed(&start, 1, t);
        for (int i = 0; i < 48; i++) {
            t += 20833;
            midi_feed(&tick, 1, t);
            engine_render(pcm, 1000);
        }
        n = midi_link_step(t + 1, msg, sizeof msg);
        int relays = midi_following() && n == 14 && msg[0] == 0xf0 && msg[1] == 0x7d && msg[13] == 0xf7;
        midi_feed(&stop, 1, t);
        midi_reset();

        /* the follower's USB descriptors, and the leader finding a linked Brick
         * in a stand-in sysfs: not the test memory stick with the same ids */
        uint8_t d[256];
        int dn = link_descriptors(d, sizeof d), sn = link_strings(d + 128, 128);
        /* the head (12 bytes) and the full- and high-speed counts (8), then the
         * interface (9) and its bulk OUT endpoint (7), for each speed */
        int desc = dn == 52 && d[0] == 3 && d[20 + 5] == 0xff && d[20 + 6] == LINK_SUBCLASS &&
                   d[20 + 7] == LINK_PROTOCOL && d[29 + 2] == 0x01 && d[29 + 3] == 2 && d[45 + 4] == 0 &&
                   d[45 + 5] == 2 && sn > 16;
        char fs[600], fp[800];
        snprintf(fs, sizeof fs, "%s.fakeusb", out);
        mkdir(fs, 0755);
        const char *const tree[][2] = {
            {"1-1.3/idVendor", "1d6b"},           {"1-1.3/idProduct", "0104"},
            {"1-1.3/busnum", "1"},                {"1-1.3/devnum", "5"},
            {"1-1.3/1-1.3:1.0/bInterfaceClass", "ff"}, {"1-1.3/1-1.3:1.0/bInterfaceSubClass", "42"},
            {"1-1.3/1-1.3:1.0/bInterfaceProtocol", "4c"}, {"1-1.3/1-1.3:1.0/ep_02/direction", "out"},
            {"1-1.3/1-1.3:1.0/ep_02/type", "Bulk"}, {"1-1.3/1-1.3:1.0/ep_02/bEndpointAddress", "02"},
            {"1-1.4/idVendor", "1d6b"},           {"1-1.4/idProduct", "0104"},
            {"1-1.4/busnum", "1"},                {"1-1.4/devnum", "6"},
            {"1-1.4/1-1.4:1.0/bInterfaceClass", "08"},
        };
        for (size_t k = 0; k < sizeof tree / sizeof tree[0]; k++) {
            snprintf(fp, sizeof fp, "%s/%s", fs, tree[k][0]);
            for (char *c = fp + strlen(fs) + 1; *c; c++)
                if (*c == '/') {
                    *c = 0;
                    mkdir(fp, 0755);
                    *c = '/';
                }
            FILE *f = fopen(fp, "w");
            if (f) {
                fprintf(f, "%s\n", tree[k][1]);
                fclose(f);
            }
        }
        LinkDev ld[4];
        int found = link_find(fs, ld, 4);
        int finds = found == 1 && ld[0].bus == 1 && ld[0].dev == 5 && ld[0].ep == 0x02;
        /* plain MIDI clock from outside gear at 250 BPM (a tick every 10 ms): how close the ticks alone hold it */
        song_default();
        engine_init(RATE);
        engine_set_playing(0);
        midi_reset();
        midi_set_latency(0.f);
        t = 20000000;
        midi_feed(&start, 1, t);
        engine_render(pcm, 64);
        /* each tick arrives 0 to 2 ms late at random (USB, the thread waking) while this one plays on;
         * how much its sound wobbles around its average offset (that average is the cable's own delay) */
        static double tk_err[24 * 8];
        int ne = 0;
        for (int i = 1; i <= 24 * 32; i++) {
            int late = rand() % (int)(0.002 * RATE + 1);
            engine_render(pcm, late);
            midi_feed(&tick, 1, t + 10000 + (uint64_t)late * 1000000 / RATE);
            engine_render(pcm, RATE / 100 - late);
            t += 10000;
            if (i > 24 * 24 && ne < 24 * 8)
                tk_err[ne++] = engine_position() - i / 6.0;
        }
        midi_feed(&stop, 1, t);
        midi_reset();
        double mean = 0.0, wob = 0.0;
        for (int k = 0; k < ne; k++)
            mean += tk_err[k] / ne;
        for (int k = 0; k < ne; k++)
            wob = fmax(wob, fabs(tk_err[k] - mean));
        double tick_ms = wob * 15000.0 / 250.0;
        printf("midi clock in at 250 BPM: the tempo %.1f, the sound within %.3f ms of steady, ticks up to 2 ms late "
               "(want under 0.5: %d)\n",
               song.bpm, tick_ms, tick_ms < 0.5);
        printf("clock only: START ignored %d, STOP ignored %d, the tempo followed %d (want 1: %d)\n", start_ignored,
               stop_ignored, tempo, start_ignored && stop_ignored && tempo);
        printf("link sync: joins mid-song %d, the exact tempo %d, the sound within %.3f / %.3f / %.3f / %.3f ms of the "
               "leader's at 137.37 / 200 / 224.5 / 250 BPM (want under 0.25: %d), stops with it %d; clock only: the bar within %.3f steps %d, keeps playing %d; "
               "a follower passes the clock on %d (want 1: %d)\n",
               joined, exact_tempo, worst_ms_at[0], worst_ms_at[1], worst_ms_at[2], worst_ms_at[3], worst_ms < 0.25,
               stops, bar_err, bar_err < 0.01, no_stop, relays,
               joined && exact_tempo && worst_ms < 0.25 && stops && bar_err < 0.01 && no_stop && relays);
        printf("link usb: descriptors %d (%d bytes), strings %d, a linked Brick found %d (bus %d device %d endpoint "
               "0x%02x), the memory stick passed over %d (want 1: %d)\n",
               desc, dn, sn > 16, finds, found ? ld[0].bus : 0, found ? ld[0].dev : 0, found ? ld[0].ep : 0,
               found == 1, desc && finds);
    }

    /* ---- the Brick Pro's sticks: the left pulled down closes the L2
     * low-pass by hand, pushed up opens a high-pass, and lets it go again;
     * the right plays the FX slots, R2's d-pad first */
    {
        song_default();
        engine_init(RATE);
        engine_set_playing(1);
        static float mono[RATE];
        double hf[4], lf[4];
        static const float hand[4] = {0.f, 1.f, 0.f, -1.f}; /* rest, down, rest, up */
        for (int k = 0; k < 4; k++) {
            live.sweep_hand = hand[k];
            render_mono(mono, RATE / 2); /* settle */
            render_mono(mono, RATE);
            double e = 0.0, l = 0.0;
            float lp = 0.f, a = 1.f - expf(-6.2831853f * 150.f / RATE); /* the lows: under about 150 Hz */
            for (int i = 1; i < RATE; i++) {
                e += (mono[i] - mono[i - 1]) * (double)(mono[i] - mono[i - 1]);
                lp += (mono[i] - lp) * a;
                l += lp * (double)lp;
            }
            hf[k] = e, lf[k] = l;
        }
        live.sweep_hand = 0.f;
        ui_stick_fx(BTN_LEFT); /* slot 3: REVERSE */
        int fx_stick = live.fx_src == BTN_LEFT && live.fx_held[BTN_LEFT];
        ui_button(BTN_R2, 1);
        ui_button(BTN_UP, 1); /* slot 1: REPEAT */
        int fx_r2 = live.fx_src == BTN_UP;
        ui_button(BTN_UP, 0);
        ui_button(BTN_R2, 0);
        int fx_back = live.fx_src == BTN_LEFT;
        ui_stick_fx(BTN_RIGHT); /* slot 4: CRUSH, an insert */
        int fx_insert = live.fx_src == -1 && live.fx_held[BTN_RIGHT] && !live.fx_held[BTN_LEFT];
        ui_stick_fx(-1);
        int fx_off = live.fx_src == -1;
        for (int sl = 0; sl < NFXSLOT; sl++)
            fx_off &= !live.fx_held[sl];
        engine_set_playing(0);
        printf("stick: down closes the low-pass, %.1f%% of the highs (darker: %d), let go %.0f%% (open again: %d), "
               "up opens the high-pass, %.1f%% of the lows (thinner: %d); fx: stick %d, R2 first %d, back %d, insert "
               "%d, off %d\n",
               100.0 * hf[1] / hf[0], hf[1] < 0.2 * hf[0], 100.0 * hf[2] / hf[0], hf[2] > 0.5 * hf[0],
               100.0 * lf[3] / lf[0], lf[3] < 0.2 * lf[0], fx_stick, fx_r2, fx_back, fx_insert, fx_off);
    }

    /* HOME (Brick Pro) / the side switch (Brick): every voice's sound at
     * random, each within its range; the mix and the patterns stay */
    {
        song_default();
        Song was = song;
        live.cur_kit = 0;
        ui_randomize_sounds();
        int changed = 0, in_range = 1;
        for (int v = 0; v < NV; v++)
            for (int p = 0; p < nparam(v); p++) {
                int x = *param_ptr(v, p);
                in_range &= x >= param_def(v, p)->min && x <= param_max(v, p);
            }
        changed = memcmp(song.param, was.param, sizeof song.param) != 0;
        int kept = !memcmp(song.vol, was.vol, sizeof song.vol) && !memcmp(song.pan, was.pan, sizeof song.pan) &&
                   !memcmp(song.cell, was.cell, sizeof song.cell) && !memcmp(song.fx, was.fx, sizeof song.fx);
        printf("random sounds: changed %d, in range %d, mix and patterns kept %d, kit let go %d\n", changed, in_range,
               kept, live.cur_kit == -1);
        song = was;
    }

    /* brickio's shared controls on the synth page: X one up, B one down, B held keeps going, Y the dice on the
     * selected setting only (in range) */
    {
        song_default();
        Song was = song;
        engine_set_playing(0);
        ui_set_page(PAGE_SYNTH);
        ui_button(BTN_DOWN, 1), ui_button(BTN_DOWN, 0); /* off RATIO (a short range) onto INDEX */
        int p0[sizeof song.param / sizeof(int)], n = (int)(sizeof song.param / sizeof(int));
        memcpy(p0, song.param, sizeof song.param);
        ui_button(BTN_X, 1), ui_button(BTN_X, 0), ui_tick(10);
        int *pp = (int *)song.param, at = -1, up = 0;
        for (int i = 0; i < n; i++)
            if (pp[i] != p0[i])
                at = i, up = pp[i] - p0[i];
        ui_button(BTN_B, 1), ui_button(BTN_B, 0), ui_tick(10);
        int down = at >= 0 && pp[at] == p0[at];
        int before = at >= 0 ? pp[at] : 0;
        ui_button(BTN_B, 1);
        for (int t = 0; t < 100; t++)
            ui_tick(10);
        ui_button(BTN_B, 0);
        int held_down = at >= 0 ? before - pp[at] : 0;
        int dice_ok = 0, others = 1;
        memcpy(p0, song.param, sizeof song.param);
        for (int k = 0; k < 20 && !dice_ok; k++) {
            ui_button(BTN_Y, 1), ui_button(BTN_Y, 0), ui_tick(10);
            dice_ok = pp[at] != p0[at];
        }
        for (int i = 0; i < n; i++)
            others &= i == at || pp[i] == p0[i];
        printf("shared controls: X up %d, B down %d, B held %d steps (want 5+: %d), Y dice %d, only that one %d (1: %d)\n",
               up, down, held_down, held_down >= 5, dice_ok, others,
               up == 1 && down && held_down >= 5 && dice_ok && others);
        song = was;
    }

    test_fm(out);
    test_steps(out, fb);
    test_play(out);
    test_names(out);
    test_fill(out);
    live.cur_kit = live.cur_slot = -1;

    /* DSP benchmark: 60 s of the default song with every glitch row on */
    song_default();
    for (int v = 0; v < NV; v++)
        for (int r = 0; r < NROW; r++)
            song.cell[v][r].on = 1;
    engine_set_playing(1);
    live.filter_held = 1;
    clock_t c0 = clock();
    for (int i = 0; i < 60 * RATE / 1024; i++)
        engine_render(pcm, 1024);
    double secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
    printf("dsp: 60 s of audio rendered in %.3f s (%.2f%% of one host core)\n", secs, secs / 60 * 100);

    for (int v = 0; v < NFM; v++) /* the heaviest ALGO on every FM voice */
        song.fm_x[v][FX_ALGO] = ALG_METAL, song.fm_x[v][FX_CWAVE] = WAVE_SAW;
    c0 = clock();
    for (int i = 0; i < 60 * RATE / 1024; i++)
        engine_render(pcm, 1024);
    secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
    printf("dsp, four METAL voices: %.2f%% of one host core\n", secs / 60 * 100);
    static float wbuf[2 * RATE];
    for (int v = 0; v < NV; v++)
        live.worn[v] = (v == V_HAT ? 3 : v == V_SUB ? 7 : v == V_KICK ? 1 : v == V_SNARE ? 9 : 12) | 3 << 8;
    clock_t w0 = clock();
    for (int i = 0; i < 20; i++)
        engine_render_io(NULL, wbuf, RATE);
    printf("dsp, a timbre on every drum: %.2f%% of one host core\n", (double)(clock() - w0) / CLOCKS_PER_SEC / 20. * 100.);
    memset(live.worn, 0, sizeof live.worn);

    c0 = clock();
    for (int i = 0; i < 300; i++)
        ui_draw(fb);
    secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
    printf("ui: %.2f ms per frame\n", secs / 300 * 1000);

    /* the performance log's dropout count: steady 10 ms callbacks, one that comes 60 ms late while
     * the device is starting (the first half second: not counted), then another (it ran dry), then steady again */
    {
        setenv("HI5_LOG", "0", 1); /* the counting, without the lines */
        perf_init("HI5", "brick");
        perf_audio_open(48000, 480, NULL);
        uint64_t t = perf_now_us();
        struct timespec ts;
        int steady = -1, stall = -1;
        for (int i = 0; i < 90; i++) {
            if (i == 20)
                t += 60000;
            if (i == 60) {
                steady = (int)perf_dropouts();
                t += 60000;
            }
            if (i == 61)
                stall = (int)perf_dropouts();
            for (uint64_t now; (now = perf_now_us()) < t;) {
                uint64_t w = t - now;
                ts.tv_sec = 0, ts.tv_nsec = (long)(w > 2000 ? w - 1000 : w) * 1000;
                nanosleep(&ts, NULL);
            }
            perf_audio_end(perf_audio_begin(480));
            t += 10000;
        }
        int after = (int)perf_dropouts();
        printf("perflog: dropouts steady, with a stall at the start, %d, after a 60 ms stall %d, steady again %d (want 0, 1, 1: %d)\n", steady,
               stall, after, steady == 0 && stall == 1 && after == 1);
    }
    { /* JUMP: a click in a clean tone is found; a tone, a square wave, a crushed tone and HI5's own beat are not */
        static int16_t b[48000 * 2];
        unsigned seg[5];
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < 48000; i++) {
                double ph = 2 * M_PI * 220.0 * i / 48000.0, x = k == 2 ? (sin(ph) > 0 ? 0.5 : -0.5) : 0.4 * sin(ph);
                if (k == 3)
                    x = floor(x * 8.0) / 8.0;
                if (k == 1 && i == 30000)
                    x += 0.5;
                b[i * 2] = b[i * 2 + 1] = (int16_t)(x * 32767);
            }
            if (k >= 2)
                perf_audio_output(b, 48000); /* a second of it first: the switch to it is a jump of its own */
            unsigned before = perf_jumps();
            perf_audio_output(b, 48000);
            seg[k] = perf_jumps() - before;
        }
        song_default();
        engine_init(RATE);
        engine_set_playing(1);
        for (int i = 0; i < 4; i++) /* settle */
            engine_render(b, 512), perf_audio_output(b, 512);
        unsigned before = perf_jumps();
        static int16_t beat[20 * RATE * 2];
        for (int i = 0; i < 20 * RATE / 512; i++) {
            engine_render(b, 512);
            perf_audio_output(b, 512);
            memcpy(beat + i * 1024, b, 1024 * sizeof b[0]);
        }
        snprintf(path, sizeof path, "%s/jumpbeat.wav", out);
        write_wav(path, beat, 20 * RATE / 512 * 512);
        seg[4] = perf_jumps() - before;
        engine_set_playing(0);
        printf("perflog jumps: tone %u, tone with a click %u, square %u, crushed %u, 20 s of the beat %u "
               "(want 0 1 0 0 0: %d)\n", seg[0], seg[1], seg[2], seg[3], seg[4],
               seg[0] == 0 && seg[1] == 1 && seg[2] == 0 && seg[3] == 0 && seg[4] == 0);
    }
    {
        /* the Brick Pro's LEDs (ringleds.h), against a stand-in for the driver's folder */
        char d[300], p[400], v[256];
        snprintf(d, sizeof d, "%s/led_anim", out);
        mkdir(d, 0755);
        static const char *const files[][2] = {
            {"frame_hex", "\n"}, {"effect_enable", "1\n"}, {"max_scale", "0\n"}, {"effect_lr", "4\n"},
            {"effect_rgb_hex_lr", "0000FF \n"}, {"effect_f1", "1\n"}, {"effect_rgb_hex_f1", "FF0000 \n"}};
        for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++) {
            snprintf(p, sizeof p, "%s/%s", d, files[i][0]);
            FILE *f = fopen(p, "w");
            if (f)
                fputs(files[i][1], f), fclose(f);
        }
        setenv(LED_PREFIX "_LED_DIR", d, 1);
        setenv(LED_PREFIX "_LED_FRAME", "1", 1);
        remove("ringleds_saved.txt");
#define LED_READ(name)                                                                                                 \
    do {                                                                                                               \
        snprintf(p, sizeof p, "%s/%s", d, name);                                                                       \
        FILE *f = fopen(p, "r");                                                                                       \
        v[0] = 0;                                                                                                      \
        if (f) {                                                                                                       \
            if (!fgets(v, sizeof v, f))                                                                                \
                v[0] = 0;                                                                                              \
            fclose(f);                                                                                                 \
        }                                                                                                              \
    } while (0)
        int opened = ringleds_open(LED_PREFIX, 0);
        LED_READ("effect_enable");
        int effects_off = atoi(v) == 0;
        LED_READ("max_scale");
        int bright = atoi(v) == 60;
        /* full scale on the left channel, silence on the right */
        static int16_t s[256 * 2];
        for (int i = 0; i < 256; i++)
            s[i * 2] = i & 1 ? 32000 : -32000, s[i * 2 + 1] = 0;
        ringleds_audio(s, 256);
        /* the left stick up, the right stick right, the bar's first beat */
        ringleds_update(0.f, 1.f, 0x46b4ff, 1.f, 0.f, 0xff2030, 1, 0, 120.f, 0, 0);
        LED_READ("frame_hex");
        unsigned c[23] = {0};
        int n = 0;
        for (char *q = v; n < 23 && *q;) {
            char *e;
            unsigned long x = strtoul(q, &e, 16);
            if (e == q)
                break;
            c[n++] = (unsigned)x, q = e;
        }
        /* the left ring's upper corners (11 and 14) lit, the lower dark; the right ring's right corners (17, 18) */
        int rings = n == 23 && c[10] && c[13] && !c[11] && !c[12] && !c[14] && !c[15] && c[16] && c[17] &&
                    (c[10] & 0xff) > (c[10] >> 16) && (c[16] >> 16) > (c[16] & 0xff);
        /* the bar: the left channel all the way out (LEDs 4 .. 1, red at the end), the right dark */
        int bar = c[0] == 0xff2010 && c[3] && !c[4] && !c[5] && !c[6] && !c[7];
        int beat = c[18] && c[19] && c[20] && c[21] && (c[18] >> 16) > (c[18] & 0xff), others = !c[8] && !c[9] && !c[22];
        ringleds_close();
        LED_READ("frame_hex");
        int dark = !strncmp(v, "000000 000000", 13);
        LED_READ("effect_enable");
        int back = atoi(v) == 1;
        LED_READ("effect_rgb_hex_lr");
        back &= !strncmp(v, "0000FF", 6);
        LED_READ("effect_lr");
        back &= atoi(v) == 4;
        LED_READ("max_scale");
        back &= atoi(v) == 0;
        back &= access("ringleds_saved.txt", F_OK) != 0;
        printf("leds: driven %d, effects off %d, bright %d; rings point with the sticks %d, level bar %d, beat on the "
               "shoulders %d, the rest dark %d; given back (dark frame, effects on): %d\n",
               opened, effects_off, bright, rings, bar, beat, others, dark && back);
        unsetenv(LED_PREFIX "_LED_FRAME");
    }
    test_motion(out);
    test_perc(out);
    test_motion_off(out);
    test_by_input(out);
    test_undo(out);
    test_tracks(out);
    free(pcm);
    test_rate(out, fb);
    test_own(out, fb);
    test_turns(out, fb);
    test_comp(out, fb);
    test_remix(out, fb);
    test_kchain(out, fb);
    test_pads(out, fb);
    test_grains();
    test_off();
    test_keep(out, fb);
    test_songs(out, fb);
    test_first_kits(out, fb);
    test_first_song(out);
    test_flower(out, argc > 2 ? argv[2] : ".");
    return 0;
}
