/* TrimUI Brick, Brick Hammer and Brick Pro front-end: SDL2 as shipped with
 * MustardOS (Allwinner A133P: four Cortex-A53 cores, 1 GB, a 1024x768
 * screen), reading the buttons of MustardOS's controller. The 640x480 pages are drawn as
 * on the Miyoo and scaled 1.6x to fill the screen. As in Columbia Street's
 * and Jaffedrone's TrimUI ports: the
 * TrimUI's joystick buttons, USB audio output with hot-plug, USB MIDI clock,
 * memory locked.
 *
 * Built twice: HI5_BRICKPRO adds the Brick Pro's two analog sticks (and makes
 * the self-updater fetch the Brick Pro's package).
 *
 * The sound goes through brickio (lib/brickio, usbaudio.h) by default: a USB
 * interface straight through ALSA from a real-time thread, in float, and its
 * input into the FM voices (engine_render_io, rows of brickio's audio pop-up). Every channel
 * comes and goes through process_mc (brickio 0.7.2), routed by mcroute.c: MULTICHANNEL off,
 * the pop-up's pairs as before; on, out 3-7 the voices, 8 the reverb, and a modulator for each FM voice. The old path,
 * SDL's own device in 16 bits with no input, is HI5_AUDIO_PATH=sdl. */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "aclock.h"
#include "blocktime.h"
#include "engine.h"
#include "gfx.h"
#include "mcroute.h"
#include "hi5midi.h"
#include "https.h"
#include "perflog.h"
#include "sketch.h"
#include "ringleds.h"
#include "safefile.h"
#include "shown.h"
#include "sync.h"
#include "ui.h"
#include "uapanel.h"
#include "update.h"
#include "usbaudio.h"
#include "wavrec.h"

#ifdef HI5_BRICKPRO
#define DEVICE_NAME "TrimUI Brick Pro"
#else
#define DEVICE_NAME "TrimUI Brick"
#endif

#ifndef BRICKIO_VERSION_TEXT /* the Makefile passes lib/brickio's */
#define BRICKIO_VERSION_TEXT "?"
#endif

#define SAVE_PATH "hi5.sav"
#define LEVEL_PATH "hi5.sav.play" /* the PLAY page's level and timbres (an update leaves hi5.sav* alone) */
#define ROUTING_PATH "routing.txt" /* the routing page: the setup's, not the song's (mcroute.h) */
#define SAMPLE_DIR "samples"
#define CA_BUNDLE "cacert.pem"

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
}

static volatile sig_atomic_t got_signal;
static void on_signal(int s) { got_signal = s; }

static int env_int(const char *name, int def)
{
    const char *v = getenv(name);
    return v && *v ? atoi(v) : def;
}

/* ------------------------------------------------------------- audio */

static SDL_AudioDeviceID dev;
static char dev_name[128]; /* "" is the system's own output */
static int rate, bufsz;
/* the UI's and MIDI's edits against the audio callback; dev_mx keeps the
 * device from being swapped (USB audio plugged in) while one is held */
static pthread_mutex_t dev_mx = PTHREAD_MUTEX_INITIALIZER;
/* brickio's path: its audio thread holds eng_mx while the engine renders, as
 * SDL's holds the device's lock on the old path (priority inheritance: the
 * real-time thread never waits behind the screen for long) */
static int use_bk;
static pthread_mutex_t eng_mx;
static void lock(void)
{
    if (use_bk) {
        pthread_mutex_lock(&eng_mx);
        return;
    }
    pthread_mutex_lock(&dev_mx);
    if (dev)
        SDL_LockAudioDevice(dev);
}
static void unlock(void)
{
    if (use_bk) {
        pthread_mutex_unlock(&eng_mx);
        return;
    }
    if (dev)
        SDL_UnlockAudioDevice(dev);
    pthread_mutex_unlock(&dev_mx);
}

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    uint64_t t0 = perf_audio_begin(len / 4); /* the log's load and dropout counters */
    aclock_request(t0, len / 4);
    static BlockTime bt; /* the MIDI notes on their own frames */
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    bt_update(&bt, (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec, len / 4, rate);
    engine_hit_time(bt.t0, bt.npf);
    static float trk[NLANE * MCR_MAXFR];
    float *tracks = wr_track_count() && len / 4 <= MCR_MAXFR ? trk : NULL; /* a recording with the drums apart */
    engine_render_tracks(NULL, (int16_t *)stream, NULL, tracks, len / 4);
    aclock_made(len / 4, engine_position(), engine_steps_per_frame());
    wr_push_tracks((const int16_t *)stream, tracks, NLANE, len / 4, rate, engine_position(), engine_steps_per_frame());
    perf_audio_output((const int16_t *)stream, len / 4); /* JUMP: a click made here */
    ringleds_audio((const int16_t *)stream, len / 4);   /* the Brick Pro's top bar meter */
    perf_audio_end(t0);
}

/* ---- brickio's path */

/* its audio thread, each period: the input (stereo float, silence while there
 * is none) into the FM voices, the sound out in float */
/* the input feeds the FM voices: one chosen on the pop-up, or with AUTO one that
 * brickio found (a USB interface). AUTO with none falls back to the system's
 * default capture, which on MustardOS can be the output's own monitor: that
 * one is left out, so the drums never modulate themselves */
static volatile int bk_in_use;
static int bk_input_usable(const UaStatus *st)
{
    const char *want = getenv("HI5_INPUT"); /* named in launch.sh: what it opened, whatever it is */
    int named = want && *want && strcasecmp(want, "auto");
    return st->have_input && (!st->in_auto || named || (*st->in_name && strcmp(st->in_name, "DEFAULT")));
}

/* every channel (process_mc): the routing page's plan for the interface of the moment (mcroute.h) takes the
 * input apart and puts the mix, and the lanes on outputs of their own, on the output's channels. Static buffers
 * only */
static float mc_stereo_in[2 * MCR_MAXFR], mc_mix[2 * MCR_MAXFR], mc_lanes[MCR_NLANE * MCR_MAXFR];
static float mc_vin_buf[MCR_NV][MCR_MAXFR];
static float *const mc_vin[MCR_NV] = {mc_vin_buf[0], mc_vin_buf[1], mc_vin_buf[2], mc_vin_buf[3], mc_vin_buf[4]};
static void bk_process(const float *in, int in_ch, float *dev_out, int out_ch, int frames, int have_input, void *ud)
{
    (void)ud;
    have_input &= bk_in_use;
    if (frames > MCR_MAXFR)
        frames = MCR_MAXFR;
    const McRoute *rt = mcr_acquire();
    static UarFollow fol;
    static UarPlan pl;
    float g0, g1;
    uar_follow(&fol, &mcr_box, frames, rate, &g0, &g1);
    if (!(have_input && in_ch > 0))
        have_input = 0, in_ch = 0;
    uar_resolve(&pl, &fol.cur, MCR_NLANE, NULL, in_ch, out_ch, rt->in_pair, rt->out_pair);
    int vin_on[MCR_NV] = {0};
    if (rt->per_voice && have_input)
        mcr_inputs(rt, in, in_ch, frames, mc_vin, vin_on);
    if (have_input) /* the IN CH pair: INPUT TO's, and FM.BY's INPUT */
        have_input = mcr_main_input(&pl, in, in_ch, frames, mc_stereo_in);
    float *out = mc_mix;
    static int16_t s16[2 * 512]; /* for the log's click check and the Brick Pro's level bar */
    pthread_mutex_lock(&eng_mx);
    /* the lanes: on outputs of their own, or recorded (asked under the lock, so a recording that starts the song has its
     * first frame) */
    float *lanes = pl.any_own || wr_track_count() ? mc_lanes : NULL;
    uint64_t t0 = perf_audio_begin(frames);
    aclock_request(t0, frames);
    uint64_t bt0; /* the time this block stands for: the MIDI notes on their own frames */
    double npf;
    ua_block_time(&bt0, &npf);
    engine_hit_time(bt0, npf);
    if (rt->per_voice || pl.any_own) /* REVERB's output the clock in MONO + CLOCK, where it has one */
        engine_render_mc(have_input ? mc_stereo_in : NULL, (const float *const *)mc_vin, vin_on, out, lanes, lanes ? mcr_leave(&pl) : 0,
                         pl.l[MCR_LANE_VERB].own_n > 0, frames);
    else
        engine_render_tracks(have_input ? mc_stereo_in : NULL, NULL, out, lanes, frames);
    aclock_made(frames, engine_position(), engine_steps_per_frame());
    perf_audio_gain(g0, g1, frames); /* (a routing change's dip, made below, is no click) */
    for (int i = 0; i < frames; i += 512) {
        int k = frames - i < 512 ? frames - i : 512;
        for (int j = 0; j < 2 * k; j++) {
            float x = out[2 * i + j] * 32768.f;
            s16[j] = (int16_t)(x > 32767.f ? 32767.f : x < -32768.f ? -32768.f : x);
        }
        perf_audio_output(s16, k);
        wr_push_tracks(s16, lanes ? lanes + i * NLANE : NULL, NLANE, k, rate,
                       engine_position() - (frames - i - k) * engine_steps_per_frame(), engine_steps_per_frame());
        ringleds_audio(s16, k);
    }
    perf_audio_end(t0);
    pthread_mutex_unlock(&eng_mx);
    mcr_outputs(&pl, out, lanes, dev_out, out_ch, frames);
    if (g0 < 1.f || g1 < 1.f) /* a change of routing: out over 10 ms, changed while silent, back in over 10 ms */
        for (int i = 0; i < frames; i++) {
            float g = g0 + (g1 - g0) * (float)i / (float)frames;
            for (int c = 0; c < out_ch; c++)
                dev_out[i * out_ch + c] *= g;
        }
}

/* the routing page's hooks: the interface now, and a change (published, kept in routing.txt, logged) */
static void rt_channels(UarChannels *c, void *ud)
{
    (void)ud;
    UaStatus st;
    ua_status(&st);
    c->in_ch = st.have_input ? st.in_ch : 0, c->out_ch = st.out_ch, c->in_pair = st.in_pair, c->out_pair = st.out_pair;
}
static void rt_changed(void *ud)
{
    (void)ud;
    mcr_routing_publish();
    if (!mcr_save(ROUTING_PATH))
        perf_log("AUDIO", "could not save %s", ROUTING_PATH);
    char b[160];
    int k = snprintf(b, sizeof b, "routing %s:", uar_page_preset_name(&mcr_page));
    for (int l = 0; l < MCR_NLANE && k < (int)sizeof b; l++)
        k += snprintf(b + k, sizeof b - (size_t)k, " %s %s%s", mcr_lane_info[l].name, uar_out_name(mcr_routing.l[l].out),
                      mcr_routing.l[l].out >= UAR_OUT_PAIR && !mcr_routing.l[l].keep ? " (out of the mix)" : "");
    perf_log("AUDIO", "%s", b);
}

/* the voices' inputs and the pop-up's pairs handed to the audio thread when they change (main thread, each
 * frame); and the pop-up's rows, which follow whether the voices take their own inputs */
static void bk_route_tick(void)
{
    static McRoute want, sent;
    static int have_sent, rows_pv = -1;
    UaStatus st;
    ua_status(&st);
    ui_set_channels(st.have_input ? st.in_ch : 0, st.out_ch);
    int pv = mcr_per_voice(&mcr_routing);
    mcr_build(&want, pv, song.in_src, st.in_pair, st.out_pair);
    if ((!have_sent || memcmp(&want, &sent, sizeof want)) && mcr_publish(&want))
        sent = want, have_sent = 1;
    if (rows_pv != pv) {
        int nrows;
        const UapRow *rows = ui_input_rows(&nrows);
        uap_set_rows("HI5", rows, nrows);
        rows_pv = pv;
    }
}

static void bk_log(const char *tag, const char *fmt, ...)
{
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    perf_log(tag, "%s", line);
}

/* a device (re)opened, from ua_start, ua_tick, ua_event or a row of the
 * pop-up (all on the main thread): the audio clock starts afresh with it */
static int bk_reopened;
static void bk_opened(int frames, const char *device)
{
    perf_audio_open(rate, frames, device);
    bk_reopened = 1;
}

/* the clock out and Wi-Fi sync lined up with the sound as heard: the output's
 * real queue, from brickio (HI5_SYNC_LATENCY, in frames, overrides it) */
static int bk_latency_frames = -1;
static void bk_latency(int force)
{
    UaStatus st;
    ua_status(&st);
    bk_in_use = bk_input_usable(&st);
    /* the output's part: brickio's figure is the round trip while an input is
     * open (with two streams, the input's cushion; full duplex, a period in) */
    float ms = st.latency_ms;
    if (st.have_input)
        ms -= (float)(st.duplex ? st.buffer : (int)st.cushion) * 1000.f / rate;
    int lat = env_int("HI5_SYNC_LATENCY", (int)(ms * rate / 1000.f + 0.5f));
    if (lat < 0)
        lat = 0;
    if (!force && abs(lat - bk_latency_frames) < 2 * rate / 1000) /* within 2 ms: leave the clock be */
        return;
    bk_latency_frames = lat;
    /* a device (re)opened: the audio clock starts afresh with it. Otherwise (the queue measured once the
     * direct path runs, or the figure moving) the new latency is taken gradually (aclock_set_latency,
     * brickio 0.6.1), so the clock out and Wi-Fi sync never jump */
    if (force) {
        lock();
        aclock_init(rate, lat);
        unlock();
    }
    else
        aclock_set_latency(lat);
    midi_set_latency((float)lat / rate);
    perf_log("AUDIO", "sync latency %d frames (%.1f ms)", lat, lat * 1000.f / rate);
}

/* brickio's audio pop-up (uapanel.h): hold MENU, or R2 + SELECT; its own rows
 * the input into the FM voices (ui.c). A MENU tap still quits, on release. */
static void pop_ui_button(int b, int down)
{
    static const int map[BTN_COUNT] = {[BTN_UP] = UAP_UP + 1, [BTN_DOWN] = UAP_DOWN + 1, [BTN_LEFT] = UAP_LEFT + 1,
                                       [BTN_RIGHT] = UAP_RIGHT + 1, [BTN_A] = UAP_A + 1, [BTN_B] = UAP_B + 1,
                                       [BTN_X] = UAP_X + 1, [BTN_Y] = UAP_Y + 1, [BTN_L1] = UAP_L1 + 1,
                                       [BTN_R1] = UAP_R1 + 1};
    if (b < 0 || b >= BTN_COUNT)
        return;
    if (b == BTN_MENU) {
        if (down)
            uap_menu_press(SDL_GetTicks());
        else if (uap_menu_release(SDL_GetTicks()) == UAP_MENU_QUIT)
            ui_button(BTN_MENU, 1), ui_button(BTN_MENU, 0);
        return;
    }
    if (down && uap_menu_held())
        uap_menu_combo();
    /* the routing page (A on the pop-up's ROUTING row): its buttons while it's up and the pop-up isn't; START,
     * the L2 filter and R2 stay the UI's, and every release goes to the UI */
    if (down && uar_page_is_open(&mcr_page) && !uap_is_open()) {
        if (map[b]) {
            uar_page_button(&mcr_page, map[b] - 1);
            return;
        }
        if (b != BTN_START && b != BTN_L2 && b != BTN_R2)
            return;
    }
    /* while it's up its buttons are its own; START, the L2 filter and R2 (+ SELECT closes it) stay the
     * UI's, and every release goes to the UI, so nothing held is left down there */
    if (down && uap_is_open()) {
        if (map[b]) {
            uap_button(map[b] - 1);
            return;
        }
        if (b == BTN_SELECT ? !ui_held(BTN_R2) : b != BTN_START && b != BTN_L2 && b != BTN_R2)
            return;
    }
    ui_button(b, down);
}
static void pop_fill(int x, int y, int w, int h, unsigned rgb, void *ud) { (void)ud, gfx_fill(x, y, w, h, rgb); }
static void pop_text(int x, int y, const char *t, unsigned rgb, void *ud)
{
    (void)ud, gfx_text(x, y, t, rgb, FONT_SMALL);
}
static void pop_draw(uint32_t *fb)
{
    /* HI5's colours: panel, violet frame and title, the row picked violet-tinted */
    const UapDraw d = {pop_fill, pop_text, gfx_text_w("M", FONT_SMALL), gfx_font_h(FONT_SMALL) + 4, 0,
                       0x161622, 0x8c64ff, 0x8c64ff, 0xe8e8f2, 0x8686a4, 0x393060, 0x3cdc78, 0xff3c50, NULL};
    gfx_target(fb);
    gfx_fill_a(0, 0, SCREEN_W, SCREEN_H, 0x000000, 150);
    if (uar_page_is_open(&mcr_page)) /* the routing page, the pop-up over it */
        uar_page_draw(&mcr_page, &d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
    if (uap_is_open())
        uap_draw(&d, 8, 8, SCREEN_W - 16, SCREEN_H - 16);
}

static int is_usb_name(const char *n)
{
    return n && (strcasestr(n, "usb") || strcasestr(n, "uac") || strcasestr(n, "dac"));
}

/* HI5_AUDIO picks the output: "auto" (a USB device when one is plugged in,
 * else the speaker and headphones), "internal", or part of a device's name */
static const char *pick_output(void)
{
    const char *want = getenv("HI5_AUDIO");
    if (want && !strcasecmp(want, "internal"))
        return NULL;
    int n = SDL_GetNumAudioDevices(0);
    for (int i = 0; i < n; i++) {
        const char *name = SDL_GetAudioDeviceName(i, 0);
        if (!name)
            continue;
        if (want && *want && strcasecmp(want, "auto") ? strcasestr(name, want) != NULL : is_usb_name(name))
            return name;
    }
    return NULL;
}

/* the device opens paused; start: let it run at once (a device that comes
 * later, while the sequencer is already playing) */
static int open_output_locked(const char *name, int start);
static int open_output(const char *name, int start)
{
    pthread_mutex_lock(&dev_mx);
    int ok = open_output_locked(name, start);
    pthread_mutex_unlock(&dev_mx);
    return ok;
}

static int open_output_locked(const char *name, int start)
{
    if (dev) {
        SDL_CloseAudioDevice(dev);
        dev = 0;
    }
    /* the driver holds about a buffer before it's heard; HI5_SYNC_LATENCY
     * (frames) lines this unit up with other apps by ear if needed. Each
     * device starts the audio clock afresh. */
    aclock_init(rate, env_int("HI5_SYNC_LATENCY", bufsz));
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof want);
    want.freq = rate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = (Uint16)bufsz;
    want.callback = audio_cb;
    /* the engine always makes 16-bit stereo at its own rate: SDL converts
     * for a device that wants something else */
    dev = SDL_OpenAudioDevice(name, 0, &want, &have, 0);
    if (!dev && name) {
        fprintf(stderr, "audio: could not open %s (%s), using the speaker\n", name, SDL_GetError());
        name = NULL;
        dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    }
    if (!dev) {
        fprintf(stderr, "audio: %s\n", SDL_GetError());
        return 0;
    }
    snprintf(dev_name, sizeof dev_name, "%s", name ? name : "");
    perf_audio_open(rate, have.samples, name);
    /* which way the sound goes (on MustardOS: PipeWire, or ALSA through PipeWire's plugin), and what the device took */
    perf_log("AUDIO", "SDL %s driver: %d Hz, %d channels, format 0x%x, %d frames a buffer", SDL_GetCurrentAudioDriver(),
             have.freq, (int)have.channels, (unsigned)have.format, (int)have.samples);
    if (start)
        SDL_PauseAudioDevice(dev, 0);
    return 1;
}

/* a USB device came or went: follow it (unless HI5_AUDIO names one) */
static void audio_hotplug(void)
{
    const char *want = getenv("HI5_AUDIO");
    if (want && *want && strcasecmp(want, "auto"))
        return;
    const char *name = pick_output();
    if (!strcmp(name ? name : "", dev_name))
        return;
    open_output(name, 1);
    char msg[48];
    snprintf(msg, sizeof msg, "AUDIO: %.38s", name ? name : "SPEAKER");
    ui_notice(msg);
}

/* ------------------------------------------------------------- input */

/* The buttons, as SDL sees them: MustardOS's "muOS-Keys" controller,
 * numbered as in MustardOS's own controller maps (device/tui-brick*), which
 * differ between the Brick and the Brick Pro. The d-pad is hat 0, L2 and R2
 * are buttons, the Brick Pro's sticks are axes 0, 1 and 2, 3. The Brick
 * Pro's HOME key (on the left, under the volume keys) is button 4, as in
 * Columbia Street (MustardOS's input/devices/tui-brick-pro). Any other
 * controller (the TrimUI's own one underneath it) is not read, so a press
 * can't arrive twice. */
enum { PAD_MUOS_BRICK, PAD_MUOS_BRICKPRO, PAD_KINDS };
static const char *const pad_names[PAD_KINDS] = {"MustardOS (Brick)", "MustardOS (Brick Pro)"};

/* each pad's button numbers, in the order of the BTN_ enum, then L3 and R3,
 * then HOME: every voice's sound at random (HI5_JOYMAP=HOME=n elsewhere) */
#define JB_L3 BTN_COUNT
#define JB_R3 (BTN_COUNT + 1)
#define JB_HOME (BTN_COUNT + 2)
#define JB_F1 (BTN_COUNT + 3) /* the function buttons on the front (as Columbia Street reads them: the Brick's are what
                               * MustardOS calls L3 and R3, the Brick Pro's its first two) */
#define JB_F2 (BTN_COUNT + 4)
#define JB_COUNT (BTN_COUNT + 5)
static const signed char pad_buttons[PAD_KINDS][JB_COUNT] = {
    /*                     UP  DN  LT  RT  A  B  X  Y  L1  R1  L2  R2  SEL STA MENU L3  R3  HOME F1  F2 */
    [PAD_MUOS_BRICK]    = {-1, -1, -1, -1, 5, 4, 6, 7, 8,  9,  10, 11, 12, 13, 14,  -1, -1, -1,  15, 16},
    [PAD_MUOS_BRICKPRO] = {-1, -1, -1, -1, 6, 5, 7, 8, 9,  10, 11, 12, 13, 14, 15,  16, 17, 4,   0,  1},
};

#ifdef HI5_BRICKPRO
/* what each pad's axes do: the Brick Pro's sticks */
enum { AX_NONE, AX_LX, AX_LY, AX_RX, AX_RY };
#define PAD_AXES 4
static const unsigned char pad_axes[PAD_KINDS][PAD_AXES] = {
    [PAD_MUOS_BRICK] = {AX_NONE},
    [PAD_MUOS_BRICKPRO] = {AX_LX, AX_LY, AX_RX, AX_RY},
};
#endif

static const char *const jb_names[JB_COUNT] = {"UP", "DOWN", "LEFT",  "RIGHT", "A",    "B",  "X", "Y", "L1",
                                               "R1", "L2",   "R2",    "SELECT", "START", "MENU", "L3", "R3",
                                               "HOME", "F1", "F2"};

/* joy_map[pad][SDL button]: a BTN_, JB_L3 / JB_R3 / JB_HOME, or -1 */
static int joy_map[PAD_KINDS][32];

static void joy_map_default(void)
{
    for (int p = 0; p < PAD_KINDS; p++) {
        for (int i = 0; i < 32; i++)
            joy_map[p][i] = -1;
        for (int b = 0; b < JB_COUNT; b++)
            if (pad_buttons[p][b] >= 0)
                joy_map[p][(int)pad_buttons[p][b]] = b;
    }
    /* HI5_JOYMAP=A=1,B=0,...: another firmware's numbering (for every pad) */
    const char *m = getenv("HI5_JOYMAP");
    const char *const *names = jb_names;
    while (m && *m) {
        char key[16];
        int num;
        if (sscanf(m, "%15[^=]=%d", key, &num) == 2 && num >= 0 && num < 32)
            for (int b = 0; b < JB_COUNT; b++)
                if (!strcasecmp(key, names[b]))
                    for (int p = 0; p < PAD_KINDS; p++) {
                        for (int i = 0; i < 32; i++)
                            if (joy_map[p][i] == b)
                                joy_map[p][i] = -1;
                        joy_map[p][num] = b;
                    }
        m = strchr(m, ',');
        if (m)
            m++;
    }
}

/* the open controllers, by SDL instance id, and which kind each is */
#define MAX_PADS 8
static struct {
    SDL_JoystickID id;
    int kind;
} pads[MAX_PADS];
static int npads;

/* vendor and product from the GUID (Linux: bytes 4-5 and 8-9, little-endian),
 * which every SDL2 has, unlike SDL_JoystickGetVendor */
static int pad_vendor(SDL_Joystick *j)
{
    SDL_JoystickGUID g = SDL_JoystickGetGUID(j);
    return g.data[4] | g.data[5] << 8;
}
static int pad_product(SDL_Joystick *j)
{
    SDL_JoystickGUID g = SDL_JoystickGetGUID(j);
    return g.data[8] | g.data[9] << 8;
}

/* MustardOS's controller: named muOS-Keys, vendor 0x756d ("mu"); product 2 on
 * the Brick and Brick Hammer, 3 on the Brick Pro. -1 for any other. */
static int pad_kind(SDL_Joystick *j)
{
    const char *name = SDL_JoystickName(j);
    if (!(name && strcasestr(name, "muos")) && pad_vendor(j) != 0x756d)
        return -1;
    switch (pad_product(j)) {
    case 2: return PAD_MUOS_BRICK;
    case 3: return PAD_MUOS_BRICKPRO;
    }
#ifdef HI5_BRICKPRO
    return PAD_MUOS_BRICKPRO;
#else
    return PAD_MUOS_BRICK;
#endif
}

/* which map an event uses, or -1 to ignore it (not MustardOS's controller) */
static int event_pad(SDL_JoystickID id)
{
    for (int i = 0; i < npads; i++)
        if (pads[i].id == id)
            return pads[i].kind;
    return -1;
}

static int map_key(SDL_Keycode k)
{
    switch (k) { /* a keyboard, for trying it on a computer */
    case SDLK_UP: return BTN_UP;
    case SDLK_DOWN: return BTN_DOWN;
    case SDLK_LEFT: return BTN_LEFT;
    case SDLK_RIGHT: return BTN_RIGHT;
    case SDLK_SPACE: return BTN_A;
    case SDLK_LCTRL: return BTN_B;
    case SDLK_LSHIFT: return BTN_X;
    case SDLK_LALT: return BTN_Y;
    case SDLK_e: return BTN_L1;
    case SDLK_t: return BTN_R1;
    case SDLK_TAB: return BTN_L2;
    case SDLK_BACKSPACE: return BTN_R2;
    case SDLK_RCTRL: return BTN_SELECT;
    case SDLK_RETURN: return BTN_START;
    case SDLK_ESCAPE: return BTN_MENU;
    default: return -1;
    }
}

static int hat_was;
static void on_hat(int v)
{
    static const int bits[4] = {SDL_HAT_UP, SDL_HAT_DOWN, SDL_HAT_LEFT, SDL_HAT_RIGHT};
    static const int btn[4] = {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT};
    for (int i = 0; i < 4; i++)
        if ((v ^ hat_was) & bits[i])
            pop_ui_button(btn[i], (v & bits[i]) != 0);
    hat_was = v;
}

#ifdef HI5_BRICKPRO
/* The Brick Pro's sticks: live performance, springing back when let go;
 * nothing they do is saved.
 *   left stick   down: the L2 low-pass, closed by hand, darker the further it
 *                goes; up: a high-pass, thinner the further it goes; let go,
 *                it opens again
 *   right stick  the punch-in FX slots, as R2 + the d-pad: up plays slot 1,
 *                down slot 2, left slot 3, right slot 4
 *   L3           the REMIX, held it goes on;  R3  the next L2 sweep rate (as SELECT)
 * Axes: pad_axes above. */
static float stick[AX_RY + 1]; /* by AX_LX .. AX_RY: -1 .. 1, centre dead zone removed */
static int stick_slot_now = -1;

static float deadzone(int v)
{
    float x = v / 32767.f, dz = 0.12f;
    if (x > -dz && x < dz)
        return 0.f;
    x = x > 0.f ? (x - dz) / (1.f - dz) : (x + dz) / (1.f - dz);
    return x > 1.f ? 1.f : x < -1.f ? -1.f : x;
}

static void sticks_apply(void)
{
    static int played;
    if (ui_page() == PAGE_PLAY) { /* the PLAY page has its own use for them */
        if (!played) {
            ui_lock();
            live.sweep_hand = 0.f;
            ui_unlock();
            ui_stick_fx(stick_slot_now = -1);
        }
        played = 1;
        ui_sticks_play(stick[AX_LX], stick[AX_LY], stick[AX_RX], stick[AX_RY]);
        return;
    }
    if (played)
        ui_sticks_play(0.f, 0.f, 0.f, 0.f), played = 0;
    float ly = stick[AX_LY]; /* down is +: the low-pass; up the high-pass */
    ui_lock();
    live.sweep_hand = ly > 1.f ? 1.f : ly < -1.f ? -1.f : ly;
    ui_unlock();
    static int step_was;
    int step = (int)lroundf(live.sweep_hand * 4.f); /* quarters, so the log isn't flooded */
    if (step != step_was && perf_level() == PERF_DETAIL)
        perf_log("INPUT", "left stick: %s by hand %d%%", step < 0 ? "the high-pass" : "the low-pass closed",
                 abs(step) * 25);
    step_was = step;
    /* the right stick: the way it is pushed furthest, engaged past 60%,
     * let go below 40% */
    float rx = stick[AX_RX], ry = stick[AX_RY];
    float ax = fabsf(rx), ay = fabsf(ry), m = ax > ay ? ax : ay;
    int slot = stick_slot_now; /* slots are numbered as the d-pad: up, down, left, right */
    if (m < 0.4f)
        slot = -1;
    else if (m > 0.6f)
        slot = ay >= ax ? (ry < 0.f ? BTN_UP : BTN_DOWN) : (rx < 0.f ? BTN_LEFT : BTN_RIGHT);
    if (slot != stick_slot_now) {
        stick_slot_now = slot;
        if (perf_level() == PERF_DETAIL)
            perf_log("INPUT", "right stick: FX slot %s (x %.2f y %.2f)", slot < 0 ? "off" : jb_names[slot], rx, ry);
        ui_stick_fx(slot);
    }
}
#endif

#ifndef HI5_BRICKPRO
/* The Brick's side switch, above the power button (TrimUI's FN switch):
 * flipped either way, every voice's sound is set at random. It is GPIO 243,
 * read as Columbia Street and NextUI read it (MustardOS's input daemon reads
 * the same pin, and nothing in MustardOS acts on it); if no one has exported
 * it, it is exported here and given back at quit. HI5_SWITCH=0 leaves it
 * alone, HI5_SWITCH=/path reads another file holding 0 or 1. */
#define SWITCH_GPIO "243"
#define SWITCH_PATH "/sys/class/gpio/gpio" SWITCH_GPIO "/value"
static int sw_fd = -1, sw_exported, sw_state = -1;

static int write_sys(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    int ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    close(fd);
    return ok;
}

static void switch_open(void)
{
    const char *want = getenv("HI5_SWITCH");
    if (want && !strcmp(want, "0")) {
        fprintf(stderr, "switch: not read (HI5_SWITCH=0)\n");
        return;
    }
    const char *path = want && *want ? want : SWITCH_PATH;
    sw_fd = open(path, O_RDONLY | O_CLOEXEC);
    if (sw_fd < 0 && !(want && *want) && write_sys("/sys/class/gpio/export", SWITCH_GPIO)) {
        sw_exported = 1;
        write_sys("/sys/class/gpio/gpio" SWITCH_GPIO "/direction", "in");
        sw_fd = open(path, O_RDONLY | O_CLOEXEC);
    }
    if (sw_fd < 0)
        fprintf(stderr, "switch: %s not found, no random sounds from it (HI5_SWITCH=/path names another)\n", path);
    else
        fprintf(stderr, "switch: %s%s\n", path, sw_exported ? " (exported here)" : "");
}

static void switch_close(void)
{
    if (sw_fd >= 0)
        close(sw_fd);
    sw_fd = -1;
    if (sw_exported)
        write_sys("/sys/class/gpio/unexport", SWITCH_GPIO);
}

/* a few times a second, from the main loop: a flip (not where it starts) */
static void switch_poll(void)
{
    char c[4];
    if (sw_fd < 0 || pread(sw_fd, c, sizeof c, 0) < 1 || (c[0] != '0' && c[0] != '1'))
        return;
    int s = c[0] == '0'; /* 0 is up */
    if (s == sw_state)
        return;
    int first = sw_state < 0;
    sw_state = s;
    fprintf(stderr, "switch: %s%s\n", s ? "up" : "down", first ? "" : " (sounds at random)");
    if (perf_level() == PERF_DETAIL)
        perf_log("INPUT", "side switch %s", s ? "up" : "down");
    if (!first)
        ui_randomize_sounds();
}
#endif

/* the Brick Pro's LEDs (ringleds.h): the left ring shows the filter, its top
 * the high-pass (amber), its bottom the low-pass (blue), brighter the further
 * it goes, L2's sweep included; the right ring points with the right stick, in the
 * colour of the FX it plays; the top bar the output's level; the shoulders
 * the beat */
static void leds_update(void)
{
    float lx = 0, ly = 0, rx = 0, ry = 0;
    uint32_t lcol = 0x46b4ff, rcol = 0xb4b4b4;
#ifdef HI5_BRICKPRO
    /* by FX type: REPEAT, TAPESTOP, REVERSE, CRUSH, GATE, DELAY, GRAIN */
    static const uint32_t fx_col[NFXT] = {0xff6414, 0xff2030, 0xb478ff, 0xffb428, 0x30e0a0, 0x3080ff, 0xff60c0};
    rx = stick[AX_RX], ry = -stick[AX_RY]; /* the rings' y is up */
    /* the filter's position: up the high-pass, down the low-pass */
    if (live.filter_held)
        ly = -(1.f - live.cutoff_norm);
    else
        ly = -live.sweep_hand;
    if (ly > 0.f)
        lcol = 0xffb446;
    float ax = fabsf(rx), ay = fabsf(ry);
    if (ax > 0.f || ay > 0.f) {
        int slot = ay >= ax ? (ry > 0.f ? BTN_UP : BTN_DOWN) : (rx < 0.f ? BTN_LEFT : BTN_RIGHT);
        int t = song.fx[slot].type;
        rcol = t >= 0 && t < NFXT ? fx_col[t] : rcol;
    }
#endif
    ringleds_update(lx, ly, lcol, rx, ry, rcol, live.playing, live.step, song.bpm, 0, 0);
}

static void open_joysticks(void)
{
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        SDL_Joystick *j = SDL_JoystickOpen(i);
        if (!j)
            continue;
        SDL_JoystickID id = SDL_JoystickInstanceID(j);
        int known = 0;
        for (int k = 0; k < npads; k++)
            known |= pads[k].id == id;
        if (known) {
            SDL_JoystickClose(j); /* already open: drop the extra reference */
            continue;
        }
        int kind = pad_kind(j);
        if (npads < MAX_PADS)
            pads[npads].id = id, pads[npads].kind = kind, npads++;
        fprintf(stderr, "controller %d: %s (%04x:%04x), %d buttons, %d axes, %d hats: %s\n", i,
                SDL_JoystickName(j), pad_vendor(j), pad_product(j), SDL_JoystickNumButtons(j),
                SDL_JoystickNumAxes(j), SDL_JoystickNumHats(j), kind >= 0 ? pad_names[kind] : "not read");
    }
}

static int screen_reset; /* set by SDL's reset events: 1 the picture, 2 the renderer and picture */

static void on_event(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP:
        if (!e->key.repeat)
            pop_ui_button(map_key(e->key.keysym.sym), e->type == SDL_KEYDOWN);
        break;
    case SDL_JOYBUTTONDOWN:
    case SDL_JOYBUTTONUP: {
        int pad = event_pad(e->jbutton.which);
        int b = e->jbutton.button, down = e->type == SDL_JOYBUTTONDOWN;
        int m = pad >= 0 && b < 32 ? joy_map[pad][b] : -1;
        /* every press, raw and as read: for checking a firmware's numbering */
        if (perf_level() == PERF_DETAIL)
            perf_log("INPUT", "controller %d button %d %s: %s", (int)e->jbutton.which, b, down ? "down" : "up",
                     pad < 0 ? "ignored (not MustardOS's controller)" : m >= 0 ? jb_names[m] : "not used");
        if (pad < 0)
            break;
        if (m >= 0 && m < BTN_COUNT)
            pop_ui_button(m, down);
        else if (m == JB_F1 || m == JB_F2) {
            if (down)
                ui_keep(m == JB_F2);
        }
        else if (m == JB_HOME) {
            if (down)
                ui_randomize_sounds();
        }
#ifdef HI5_BRICKPRO
        else if (m == JB_L3) {
            ui_remix(down);
        }
        else if (m == JB_R3) {
            if (down)
                pop_ui_button(BTN_SELECT, 1), pop_ui_button(BTN_SELECT, 0);
        }
#endif
        else if (down && perf_level() != PERF_DETAIL) /* worth knowing on a new firmware */
            perf_log("INPUT", "button %d (not used)", b);
        break;
    }
    case SDL_JOYHATMOTION:
        if (perf_level() == PERF_DETAIL)
            perf_log("INPUT", "controller %d hat %d: %d", (int)e->jhat.which, e->jhat.hat, e->jhat.value);
        if (e->jhat.hat == 0 && event_pad(e->jhat.which) >= 0)
            on_hat(e->jhat.value);
        break;
#ifdef HI5_BRICKPRO
    case SDL_JOYAXISMOTION: {
        int pad = event_pad(e->jaxis.which);
        int role = pad >= 0 && e->jaxis.axis < PAD_AXES ? pad_axes[pad][e->jaxis.axis] : AX_NONE;
        if (role != AX_NONE) {
            stick[role] = deadzone(e->jaxis.value);
            sticks_apply();
        }
        break;
    }
#endif
    case SDL_JOYDEVICEADDED:
        open_joysticks();
        break;
    case SDL_JOYDEVICEREMOVED:
        for (int i = 0; i < npads; i++)
            if (pads[i].id == e->jdevice.which) {
                pads[i] = pads[--npads];
                break;
            }
        break;
    case SDL_AUDIODEVICEADDED:
    case SDL_AUDIODEVICEREMOVED:
        if (use_bk)
            ua_event(e);
        else if (!e->adevice.iscapture)
            audio_hotplug();
        break;
    case SDL_RENDER_TARGETS_RESET:
    case SDL_RENDER_DEVICE_RESET:
        perf_log("SCREEN", "SDL says the %s was reset", e->type == SDL_RENDER_DEVICE_RESET ? "renderer" : "picture");
        screen_reset = e->type == SDL_RENDER_DEVICE_RESET ? 2 : (screen_reset ? screen_reset : 1);
        break;
    case SDL_QUIT:
        got_signal = 1;
        break;
    }
}

/* ------------------------------------------------------------- screen */

/* A display that is switched off and on (wake_screen.sh does that, as waking
 * from sleep does) can take the renderer's picture with it: SDL then reports
 * a reset, or drawing fails, and the screen stays black while the app runs
 * on. So the texture (or the renderer and texture) is made again when SDL
 * says so, when drawing fails, and once after the screen wake has had time to
 * finish (HI5_SCREEN_REBUILD=0: not). Each is logged. As in Jaffedrone.
 * The picture is sent opaque (alpha 255): on MustardOS the display shows the
 * screen's alpha, and the page's colours have none of their own. */
static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_Rect dst;
static int rot;
static uint32_t fb[SCREEN_W * SCREEN_H];
static int draw_fails;
static Uint32 last_rebuild;

static void make_renderer(void)
{
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren)
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
}

static void make_texture(void)
{
    tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H)
              : NULL;
    if (tex) /* copied as it is, alpha and all (the pixels are opaque) */
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
}

static int tex_whole = 1; /* the texture is new, or its last upload failed: all of the picture goes up */
static void screen_rebuild(int renderer, const char *why)
{
    if (tex)
        SDL_DestroyTexture(tex);
    tex = NULL;
    if (renderer) {
        if (ren)
            SDL_DestroyRenderer(ren);
        ren = NULL;
        make_renderer();
    }
    make_texture();
    tex_whole = 1;
    last_rebuild = SDL_GetTicks();
    perf_log("SCREEN", "%s made again (%s)%s%s", renderer ? "renderer and picture" : "picture", why,
             tex ? "" : ": failed, ", tex ? "" : SDL_GetError());
}

/* HI5_SCREEN_WAKE: a command to run once the window is on show. MustardOS's
 * mux_launch.sh points it at wake_screen.sh: the screen can stay dark when an
 * app opens its window there, until waking from sleep sets the display up
 * again, so the script does what waking does. Run in the background (a double
 * fork, so nothing is left to reap), never waited for. */
#define SCREEN_WAKE_FRAME 10 /* about a third of a second of frames */
#define SCREEN_REBUILD_AFTER 75 /* frames after the wake: 2.5 s, past its second pass */
static void screen_wake(void)
{
    const char *cmd = getenv("HI5_SCREEN_WAKE");
    if (!cmd || !*cmd)
        return;
    perf_log("SCREEN", "waking the screen: %s", cmd);
    pid_t p = fork();
    if (p == 0) {
        if (fork() == 0) {
            /* a script's own path is run as a file, so a space in the
             * app's folder can't split it */
            if (access(cmd, R_OK) == 0)
                execl("/bin/sh", "sh", cmd, (char *)NULL);
            execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0)
        waitpid(p, NULL, 0);
}

static void present(void)
{
    static int frames;
    /* opaque: the page is drawn with the alpha byte left at 0, and SDL copies
     * it to the screen as it is. MustardOS's display shows the screen's
     * alpha, so a picture with alpha 0 is black there (other firmwares ignore it). */
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
        fb[i] |= 0xff000000u;
    if (screen_reset) {
        screen_rebuild(screen_reset == 2, "SDL reset it");
        screen_reset = 0;
    }
    /* sent only if it changed, except through the screen wake and its rebuild, and every 2 s in case the display lost it */
    static uint32_t shown[SCREEN_W * SCREEN_H];
    static Uint32 shown_at;
    Uint32 now = SDL_GetTicks();
    int y0, y1, whole = tex_whole || frames < SCREEN_WAKE_FRAME + SCREEN_REBUILD_AFTER + 10 || now - shown_at > 2000;
    if (shown_rows(shown, fb, SCREEN_W, SCREEN_H, whole, &y0, &y1)) {
        shown_at = now;
        SDL_Rect rows = {0, y0, SCREEN_W, y1 - y0 + 1};
        int bad = !tex || SDL_UpdateTexture(tex, &rows, fb + y0 * SCREEN_W, SCREEN_W * 4) < 0;
        if (ren) {
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            bad |= !tex || SDL_RenderCopyEx(ren, tex, NULL, &dst, rot, NULL, SDL_FLIP_NONE) < 0;
            SDL_RenderPresent(ren);
        }
        else
            bad = 1;
        if (bad) {
            if (draw_fails++ < 5)
                perf_log("SCREEN", "drawing failed: %s", SDL_GetError());
            /* at most once a second: the texture first, then everything */
            if (SDL_GetTicks() - last_rebuild > 1000)
                screen_rebuild(draw_fails > 2 || !ren, "drawing failed");
        }
        tex_whole = bad;
    }
    if (++frames == SCREEN_WAKE_FRAME)
        screen_wake();
    /* the wake has finished (it runs twice, a second apart): the renderer is
     * made again in case the display took its picture with it */
    const char *wake = getenv("HI5_SCREEN_WAKE");
    if (frames == SCREEN_WAKE_FRAME + SCREEN_REBUILD_AFTER && wake && *wake && env_int("HI5_SCREEN_REBUILD", 1))
        screen_rebuild(1, "after the screen wake");
}

/* The samples load on their own thread while the main one keeps the loading
 * screen on show: a frame drawn once can be lost on its way to the screen
 * (the first after a window opens often is), and building the kit and
 * reading the samples folder takes a moment on the A53s. Nothing else runs
 * yet, so the loader has the engine to itself. */
typedef struct {
    volatile int done;
    int extra; /* samples from the samples folder */
} Loader;

static void *load_samples(void *arg)
{
    Loader *ld = arg;
    engine_init(rate);
    ld->extra = samples_load_dir(SAMPLE_DIR);
    if (!sketch_load("sketch.art"))
        fprintf(stderr, "no sketch.art: PLAY keeps its lotus\n");
    __sync_synchronize();
    ld->done = 1;
    return NULL;
}

/* ------------------------------------------------------------- update */

static void install_update(void) { update_install_start("."); }

/* Ask GitHub for the latest release 5 s after starting (so Wi-Fi is up), then
 * every minute until it answers, five tries in all. */
static void update_watch(Uint32 now, Uint32 *next_check, int *tries)
{
    static int logged;
    UpdateStatus *u = update_status();
    if ((u->state == UP_CURRENT || u->state == UP_AVAILABLE) && !logged) {
        logged = 1;
        fprintf(stderr, "update: the latest release is v%s, this is v%s\n", u->latest, HI5_VERSION);
    }
    if ((u->state == UP_IDLE || u->state == UP_CHECK_FAILED) && *tries < 5 && (Sint32)(now - *next_check) >= 0) {
        if (u->state == UP_CHECK_FAILED)
            fprintf(stderr, "%s\n", u->err);
        ++*tries;
        *next_check = now + 60000;
        update_check_start();
    }
}

/* what PLAY's sketched flower takes to draw, every ten seconds it is up (beside STAT, which has the whole frame) */
static void ui_flower_log(void)
{
    static uint64_t next;
    float ms, most;
    if (now_us() < next)
        return;
    next = now_us() + 10000000;
    if (ui_flower_cost(&ms, &most))
        perf_log("PLAY", "flower %.1f ms a frame, the most so far %.1f", ms, most);
}

static void level_save(void)
{
    static char saved[128];
    char line[160];
    ui_play_save(line, sizeof line);
    if (!strcmp(line, saved))
        return;
    SafeFile sf;
    FILE *f = safe_open(&sf, LEVEL_PATH);
    if (f)
        fprintf(f, "%s\n", line);
    if (safe_close(&sf, 0))
        snprintf(saved, sizeof saved, "%s", line);
}

/* The autosave: a copy of the song written by a short-lived thread, as waiting for a slow card would hold up the screen
 * and the buttons. One that fails is said once and tried again the next time round, changed or not. */
static struct {
    Song copy;
    pthread_t th;
    int on, done, err; /* done: atomic, the thread's last word */
    int retry, said;
} asave;

static void *asave_run(void *ud)
{
    (void)ud;
    asave.err = song_write(&asave.copy, SAVE_PATH) ? 0 : errno ? errno : EIO;
    __atomic_store_n(&asave.done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* the last one's result, waited for or not; 1: none is running now */
static int asave_end(int wait)
{
    if (!asave.on)
        return 1;
    if (!wait && !__atomic_load_n(&asave.done, __ATOMIC_ACQUIRE))
        return 0;
    pthread_join(asave.th, NULL);
    asave.on = 0, asave.retry = asave.err != 0;
    if (asave.err && !asave.said) {
        perf_log("SAVE", "could not save %s (%s): the one from before is kept", SAVE_PATH, strerror(asave.err));
        ui_notice("COULD NOT SAVE THE SONG");
    }
    asave.said = asave.err != 0;
    return 1;
}

static void asave_tick(void)
{
    if (!asave_end(0))
        return;
    int changed = ui_take_changed();
    if (!changed && !asave.retry)
        return;
    asave.copy = song, asave.done = 0;
    if (pthread_create(&asave.th, NULL, asave_run, NULL) == 0)
        asave.on = 1;
    else
        asave.retry = 1;
    level_save();
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    srand((unsigned)time(NULL));
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    uint64_t t_start = now_us();
    /* HI5_AUDIO_PATH=sdl: SDL's own device in 16 bits, as before brickio (no input) */
    const char *path = getenv("HI5_AUDIO_PATH");
    use_bk = !(path && !strcasecmp(path, "sdl"));
    if (use_bk) {
        uap_set_title("HI5");
        ua_settings("audio.txt"); /* where ua_pin reads the audio mode */
        ua_pin("HI5"); /* first: before any thread starts, so the audio threads have cores of their own */
        pthread_mutexattr_t ma;
        pthread_mutexattr_init(&ma);
        pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
        pthread_mutex_init(&eng_mx, &ma);
        pthread_mutexattr_destroy(&ma);
    }
    fprintf(stderr, "hi5 v%s for %s\n", HI5_VERSION, DEVICE_NAME);
    perf_init("HI5", HI5_DEVICE); /* the performance log, in log.txt (HI5_LOG) */
    perf_log("START", "sound through %s", use_bk ? "brickio " BRICKIO_VERSION_TEXT : "SDL (HI5_AUDIO_PATH=sdl)");

    rate = env_int("HI5_RATE", 48000);
    bufsz = env_int("HI5_BUFFER", 512); /* the A53s have the time: half the Miyoo's delay */

    /* 1 GB: the whole program and its samples stay in memory, so the sound
     * never waits for a page to be read back in */
    if (!use_bk && env_int("HI5_MLOCK", 1) && mlockall(MCL_CURRENT | MCL_FUTURE) != 0) /* brickio locks it (HI5_MLOCK) */
        fprintf(stderr, "could not lock memory\n");

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, getenv("HI5_SCALE") ? getenv("HI5_SCALE") : "linear");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_JOYSTICK) < 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_ShowCursor(SDL_DISABLE);
    SDL_DisplayMode dm;
    int sw = 1024, sh = 768;
    if (SDL_GetCurrentDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0)
        sw = dm.w, sh = dm.h;
    win = SDL_CreateWindow("HI5", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, sw, sh,
                           SDL_WINDOW_SHOWN | (env_int("HI5_WINDOWED", 0) ? 0 : SDL_WINDOW_FULLSCREEN));
    if (win)
        make_renderer();
    make_texture();
    if (!tex) {
        fprintf(stderr, "video: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    {
        SDL_RendererInfo ri;
        SDL_GetRendererInfo(ren, &ri);
        SDL_GetRendererOutputSize(ren, &sw, &sh);
        fprintf(stderr, "%s: screen %dx%d, drawn by %s, %d cores\n", DEVICE_NAME, sw, sh, ri.name,
                (int)sysconf(_SC_NPROCESSORS_ONLN));
    }
    /* HI5_ROTATE=90/180/270, for a firmware whose screen is turned */
    rot = env_int("HI5_ROTATE", 0);
    int side = rot == 90 || rot == 270;
    float scale = side ? fminf((float)sw / SCREEN_H, (float)sh / SCREEN_W) : fminf((float)sw / SCREEN_W, (float)sh / SCREEN_H);
    dst.w = (int)(SCREEN_W * scale + 0.5f), dst.h = (int)(SCREEN_H * scale + 0.5f);
    dst.x = (sw - dst.w) / 2, dst.y = (sh - dst.h) / 2;

    uint64_t t_window = now_us();
    song_first(); /* what HI5 opens on when there is no song yet */
    FILE *lf = fopen(LEVEL_PATH, "r");
    char pl[160];
    if (lf && fgets(pl, sizeof pl, lf))
        ui_play_load(pl);
    if (lf)
        fclose(lf);
    int restored = song_load(SAVE_PATH);
    if (restored)
        fprintf(stderr, "restored %s\n", SAVE_PATH);
    Loader ld = {0};
    pthread_t loader;
    if (pthread_create(&loader, NULL, load_samples, &ld) == 0) {
        while (!ld.done) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) /* controllers are opened after: only a quit counts now */
                if (e.type == SDL_QUIT)
                    got_signal = 1;
            ui_draw_loading(fb, "LOADING SAMPLES...");
            present();
            SDL_Delay(30);
        }
        pthread_join(loader, NULL);
    }
    else {
        ui_draw_loading(fb, "LOADING SAMPLES...");
        present();
        load_samples(&ld);
    }
    if (!restored)
        song_mode_set(1); /* the default song's chains from their first steps (engine_init, on the loader's thread, has no slot or kit on) */
    fprintf(stderr, "%d samples (%d from %s/)\n", nsamples, ld.extra, SAMPLE_DIR);
    perf_log("START", "window after %.2f s, samples loaded in %.2f s", (t_window - t_start) / 1e6,
             (now_us() - t_window) / 1e6);

    joy_map_default();
    open_joysticks();
#ifdef HI5_BRICKPRO
    int brickpro = 1;
#else
    int brickpro = 0;
#endif
    if (ringleds_open("HI5", brickpro))
        perf_log("START", "LEDs: the Brick Pro's rings, top bar and shoulders");
#ifndef HI5_BRICKPRO
    switch_open();
#endif

    if (use_bk) {
        /* the engine's sound, and the interface's input into the FM voices;
         * the choices in SETUP kept in audio.txt */
        const char *inp = getenv("HI5_INPUT");
        int no_input = inp && (!strcasecmp(inp, "off") || !strcasecmp(inp, "none"));
        mcr_page.channels = rt_channels, mcr_page.changed = rt_changed;
        if (!mcr_load(ROUTING_PATH))
            perf_log("AUDIO", "routing: MIX ONLY (no %s)", ROUTING_PATH);
        mcr_routing_publish();
        bk_route_tick(); /* the routing in place before the first callback */
        UaConfig ac = {.app = "HI5", .brick_name = "HI5", .process_mc = bk_process, .log = bk_log, .settings = "audio.txt",
                       .opened = bk_opened, .rate = rate,
                       /* HI5_INPUT=off: playback only, a USB output on its own direct thread (no input) */
                       .no_input = no_input};
        aclock_init(rate, env_int("HI5_SYNC_LATENCY", bufsz)); /* until brickio says what its queue is */
        ua_start(&ac);
        ui_lock = lock;
        ui_unlock = unlock;
        ui_set_audio_popup(uap_toggle, uap_is_open);
        bk_latency(1);
        bk_reopened = 0;
    }
    else {
        int have_audio = open_output(pick_output(), 0);
        if (have_audio) {
            ui_lock = lock;
            ui_unlock = unlock;
            SDL_PauseAudioDevice(dev, 0);
        }
        else
            fprintf(stderr, "no audio: %s\n", SDL_GetError());
    }
    /* the screen below the sound */
    if (setpriority(PRIO_PROCESS, 0, 10) != 0)
        fprintf(stderr, "could not lower the screen's priority\n");

    ui_init();
    sync_init(&hi5_sync);
    /* the clock out leaves as the sound is heard, the device's buffer behind the engine */
    if (!use_bk)
        midi_set_latency((float)bufsz / rate);
    /* MIDI through brickio: its reader, its musical clock both ways, and the
     * bottom port as a clock link (a Brick with a hub can lead this one) */
    if (env_int("HI5_MIDI", 1))
        hi5_midi_start(lock, unlock);
    int update_auto = env_int("HI5_UPDATE", 1) != 0, update_tries = 0;
    if (update_auto) {
        update_setup(&hi5_release);
        https_init("HI5/" HI5_VERSION " (TrimUI Brick)", CA_BUNDLE);
        ui_set_update(update_status(), install_update);
        fprintf(stderr, "updates from %s\n", update_asset());
    }
    fprintf(stderr, "update check %s\n", update_auto ? "on" : "off");
    perf_log("START", "running after %.2f s", (now_us() - t_start) / 1e6);
    Uint32 last = SDL_GetTicks(), last_save = last, update_next = last + 5000, relaunch_at = 0, next_draw = last;
    while (!ui_quit_requested() && !got_signal) {
        SDL_Event e;
        while (SDL_PollEvent(&e))
            on_event(&e);
        char note[48];
        while (midi_take_notice(note, sizeof note))
            ui_notice(note);
        midi_tick(); /* the SONG page's MIDI settings to the clock; what came in to the queues */
        int mch, mcc, mv;
        while (midi_take_cc(&mch, &mcc, &mv))
            ui_midi_cc(mch, mcc, mv);
        if (!midi_ports())
            ui_midi_gone();
        int struck;
        while (midi_take_note(&mch, &mcc, &mv, &struck)) {
            if (struck)
                ui_midi_played(mcc, mv);
            else
                ui_midi_note(mch, mcc, mv);
        }
        Uint32 now = SDL_GetTicks();
        if (uap_menu_tick(now) == UAP_MENU_OPEN && !use_bk) {
            uap_open(0);
            ui_notice("THE AUDIO POP-UP NEEDS BRICKIO");
        }
        if (use_bk) {
            /* brickio's watchdog, buffer and log; its notes on screen */
            int notes = ua_tick();
            char nb[96];
            for (int bit = 1; bit <= UA_NOTE_LAST; bit <<= 1) /* every note, CLOCK ... NOT LOCKED and later ones too */
                if (notes & bit && ua_note_text(bit, nb, sizeof nb)[0])
                    ui_notice(nb);
            bk_route_tick();
            static Uint32 lat_check;
            /* a device opened again, or once a second (the direct path measures its queue once running) */
            if (bk_reopened || (Sint32)(now - lat_check) >= 0) {
                bk_latency(bk_reopened);
                bk_reopened = 0;
                lat_check = now + 1000;
            }
        }
        ui_tick((int)(now - last));
        last = now;
        /* the buttons are read every few milliseconds, the screen drawn 30 times a second */
        if ((Sint32)(now - next_draw) < 0) {
            SDL_Delay(2);
            continue;
        }
        sync_poll(now_us());
        if (update_auto)
            update_watch(now, &update_next, &update_tries);
        if (update_status()->state == UP_INSTALLED && !relaunch_at) {
            fprintf(stderr, "update: v%s installed, relaunching\n", update_status()->latest);
            relaunch_at = now + 1200; /* long enough to read "restarting" */
        }
        if (relaunch_at && (Sint32)(now - relaunch_at) >= 0)
            break;
        uint64_t f0 = now_us();
        ui_draw(fb);
        if (uap_is_open() || uar_page_is_open(&mcr_page))
            pop_draw(fb);
        present();
        perf_frame(now_us() - f0);
        perf_tick();
        ui_flower_log();
        leds_update();
#ifndef HI5_BRICKPRO
        static int sw_frame;
        if (sw_frame++ % 3 == 0) /* the side switch, 10 times a second */
            switch_poll();
#endif

#ifdef HI5_BRICKPRO
        static int stick_page = -1;
        if (ui_page() != stick_page) /* a stick held as the page turns changes what it does */
            stick_page = ui_page(), sticks_apply();
#endif
        if (now - last_save > 15000) {
            last_save = now;
            asave_tick();
        }
        Uint32 spent = SDL_GetTicks() - now;
        next_draw = now + (spent + 2 < 33 ? 33 : spent + 2);
        SDL_Delay(2);
    }

    wr_close(); /* one under way ends here, whole */
    asave_end(1); /* (the same .tmp) */
    if (!song_save(SAVE_PATH))
        perf_log("SAVE", "could not save %s (%s): the one from before is kept", SAVE_PATH, strerror(errno));
    ui_songs_end(); /* and in its own file, when it has a name */
    level_save();
    ringleds_close();
#ifndef HI5_BRICKPRO
    switch_close();
#endif
    perf_close();
    hi5_midi_stop(); /* the bottom port given back, STOP sent if the clock was going out */
    sync_close();
    if (use_bk)
        ua_stop(); /* the devices closed, the system put back, the run's SUMMARY in the log */
    if (dev)
        SDL_CloseAudioDevice(dev);
    SDL_Quit();
    return update_status()->state == UP_INSTALLED ? RELAUNCH_STATUS : 0; /* launch.sh starts the new version */
}
