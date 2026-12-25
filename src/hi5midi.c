/* HI5's MIDI on brickio: see hi5midi.h. The clock's logic is brickio's
 * mclock (the apps' own, decoupled); this wires it to the engine and the
 * song, and keeps the CC and note queues for the main thread. */
#include "hi5midi.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "link.h"     /* brickio's */
#include "linkpos.h"  /* brickio's */
#include "ui.h"
#include "mclockio.h" /* brickio's: mclock wired to the ports and the link */
#include "midi.h"     /* brickio's reader */

/* ------------------------------------------------------------ the engine */

static float h_bpm(void) { return song.bpm; }
static void h_set_bpm(float b)
{
    if (b >= 40.f && b <= 250.f)
        song.bpm = b;
}
static double h_position(void) { return engine_position(); }
static void h_set_position(double s) { engine_set_position(s); }
static void h_set_rate(double r) { engine_set_rate(r); }
static int h_playing(void) { return live.playing; }
static void h_set_playing(int on) { engine_set_playing(on); }
static const ClockHost host = {h_bpm, h_set_bpm, h_position, h_set_position, h_set_rate, h_playing, h_set_playing};

/* the Wi-Fi sync drives the same engine. Stopped by its leader, HI5 stays stopped when the leader goes */
static int s_mode(void) { return song.sync_mode; }
static void s_lock(void) { ui_lock(); }
static void s_unlock(void) { ui_unlock(); }
const SyncClock hi5_sync = {.mode = s_mode, .bpm = h_bpm, .set_bpm = h_set_bpm, .position = h_position,
                            .set_position = h_set_position, .set_rate = h_set_rate, .playing = h_playing,
                            .set_playing = h_set_playing, .stay_stopped = 1, .lock = s_lock, .unlock = s_unlock};

/* ------------------------------------------------------------ settings */

static int clock_out = 1, follow = 1, program = 1; /* launch.sh's HI5_MIDI_CLOCK, HI5_MIDI_FOLLOW, HI5_MIDI_PROGRAM */

void midi_set_latency(float seconds) { mclock_set_latency(seconds); }

/* the SONG page's MIDI setting over launch.sh's, to the clock (atomics: any
 * thread, any time) */
static void apply_modes(void)
{
    int m = song.midi_mode;
    int f = follow && (m == MIDI_AUTO || m == MIDI_FOLLOW), s = clock_out && (m == MIDI_AUTO || m == MIDI_SEND);
    mclock_set_mode(f && s ? MCLOCK_AUTO : f ? MCLOCK_FOLLOW : s ? MCLOCK_SEND : MCLOCK_OFF);
    mclock_set_transport(!song.midi_clock_only);
}

/* ------------------------------------------------------------- notices */

static pthread_mutex_t nmx = PTHREAD_MUTEX_INITIALIZER;
static char notices[8][48];
static int n_head, n_tail;

void midi_notice(const char *fmt, const char *arg)
{
    pthread_mutex_lock(&nmx);
    if (n_head - n_tail < 8) {
        snprintf(notices[n_head % 8], sizeof notices[0], fmt, arg);
        n_head++;
    }
    pthread_mutex_unlock(&nmx);
}

int midi_take_notice(char *buf, int n)
{
    pthread_mutex_lock(&nmx);
    int got = n_tail < n_head;
    if (got) {
        snprintf(buf, (size_t)n, "%s", notices[n_tail % 8]);
        n_tail++;
    }
    pthread_mutex_unlock(&nmx);
    return got;
}

static void notice(const char *msg) { midi_notice("%.46s", msg); }

/* ------------------------------------------------- CCs and notes, queued */

typedef struct {
    uint8_t ch, num, val, struck;
} Msg;
static Msg ccq[64], noteq[64];
static int cc_h, cc_t; /* main thread only (midi_tick, midi_feed and the takers) */
static atomic_int note_h, note_t; /* one writer (the reader's thread, or midi_feed without it), one reader */

static void push(Msg *q, int *h, int t, int ch, int num, int val)
{
    if (*h - t < 64)
        q[(*h)++ % 64] = (Msg){(uint8_t)ch, (uint8_t)num, (uint8_t)val, 0};
}

static void push_program(int ch, int n)
{
    if (program)
        push(ccq, &cc_h, cc_t, ch, CC_PROGRAM, n);
}

int midi_take_cc(int *ch, int *cc, int *v)
{
    if (cc_t == cc_h)
        return 0;
    Msg m = ccq[cc_t++ % 64];
    *ch = m.ch, *cc = m.num, *v = m.val;
    return 1;
}

static void push_note(int ch, int note, int vel, int struck)
{
    int h = atomic_load_explicit(&note_h, memory_order_relaxed);
    if (h - atomic_load_explicit(&note_t, memory_order_acquire) >= 64)
        return;
    noteq[h % 64] = (Msg){(uint8_t)ch, (uint8_t)note, (uint8_t)vel, (uint8_t)struck};
    atomic_store_explicit(&note_h, h + 1, memory_order_release);
}

int midi_take_note(int *ch, int *note, int *vel, int *struck)
{
    int t = atomic_load_explicit(&note_t, memory_order_relaxed);
    if (t == atomic_load_explicit(&note_h, memory_order_acquire))
        return 0;
    Msg m = noteq[t % 64];
    atomic_store_explicit(&note_t, t + 1, memory_order_release);
    *ch = m.ch, *note = m.num, *vel = m.val, *struck = m.struck;
    return 1;
}

/* the notes, on the reader's thread as they come in: struck at once, each on its own frame of the sound, and
 * queued for the main thread, which does the rest. Each port has its own running status */
void midi_notes_raw(int dev, const uint8_t *b, int n, uint64_t t_ns, void *ud)
{
    (void)ud;
    static struct {
        uint8_t status, d0, n;
    } port[16];
    uint8_t *st = &port[dev & 15].status, *d0 = &port[dev & 15].d0, *got = &port[dev & 15].n;
    for (int i = 0; i < n; i++) {
        uint8_t x = b[i];
        if (x >= 0xf8)
            continue; /* real-time: never breaks running status */
        if (x & 0x80) {
            *st = (x & 0xe0) == 0x80 ? x : 0; /* note off and on only */
            *got = 0;
            continue;
        }
        if (!*st)
            continue;
        if (!*got) {
            *d0 = x, *got = 1;
            continue;
        }
        *got = 0;
        int vel = (*st & 0xf0) == 0x90 ? x : 0;
        push_note(*st & 15, *d0, vel, ui_midi_strike(*d0, vel, t_ns));
    }
}

/* the test harness's bytes: the clock's to mclock (as the reader hands them
 * on), the channel messages parsed here (running status) */
static uint8_t f_status, f_data[2];
static int f_n;

void midi_feed(const uint8_t *b, int n, uint64_t t)
{
    apply_modes();
    mcio_feed(b, n, t);
    for (int i = 0; i < n; i++) {
        uint8_t x = b[i];
        if (x >= 0xf8)
            continue; /* real-time: mclock's, and never breaks running status */
        if (x & 0x80) {
            f_status = x < 0xf0 ? x : 0;
            f_n = 0;
            continue;
        }
        if (!f_status)
            continue;
        f_data[f_n++] = x;
        int need = (f_status & 0xf0) == 0xc0 || (f_status & 0xf0) == 0xd0 ? 1 : 2;
        if (f_n < need)
            continue;
        f_n = 0;
        int ch = f_status & 15;
        switch (f_status & 0xf0) {
        case 0xb0: push(ccq, &cc_h, cc_t, ch, f_data[0], f_data[1]); break;
        case 0xc0: push_program(ch, f_data[0]); break;
        case 0x90: push_note(ch, f_data[0], f_data[1], 0); break;
        case 0x80: push_note(ch, f_data[0], 0, 0); break;
        }
    }
}

static int started;

void midi_reset(void)
{
    if (!started) {
        McioConfig mc = {.host = &host};
        mcio_init(&mc);
    }
    mclock_reset();
    mclock_set_relay(0);
    apply_modes();
    cc_h = cc_t = 0;
    note_t = note_h = 0;
    f_status = 0, f_n = 0;
}

int midi_following(void) { return mclock_following(); }
int midi_links(void) { return started ? mcio_links() : 0; }
int midi_ports(void) { return (started ? midi_count() : 0) + midi_links(); }

int midi_link_pos(uint8_t *out, int max, double heard, double bpm, int playing)
{
    return linkpos_encode(out, max, heard, bpm, playing);
}

int midi_link_step(uint64_t t, uint8_t *out, int max)
{
    apply_modes();
    return mclock_link_step(t, out, max);
}

int midi_clock_step(uint64_t t, uint8_t *out, int max)
{
    apply_modes();
    mclock_watch(t);
    return mclock_step(t, out, max);
}

/* ------------------------------------------------------------- devices */

#define MAXPORT 16
static char seen[MAXPORT][48];
static int nseen;

void midi_tick(void)
{
    if (!started)
        return;
    apply_modes();
    MidiEv ev[32];
    int n;
    while ((n = midi_poll(ev, 32)) > 0)
        for (int i = 0; i < n; i++) {
            if (ev[i].type == MIDI_CC) /* (the notes came by midi_notes_raw) */
                push(ccq, &cc_h, cc_t, ev[i].ch, ev[i].num, ev[i].val);
            else if (ev[i].type == MIDI_PROGRAM)
                push_program(ev[i].ch, ev[i].num);
        }
    /* ports coming and going, twice a second */
    static int every;
    if (every++ % 100)
        return;
    char now[MAXPORT][48];
    int nn = 0;
    for (int d = 0; d < MAXPORT && nn < MAXPORT; d++)
        if (midi_port_name(d, now[nn], sizeof now[nn]))
            nn++;
    for (int i = 0; i < nn; i++) {
        int was = 0;
        for (int j = 0; j < nseen; j++)
            was |= !strcmp(now[i], seen[j]);
        if (!was)
            midi_notice("MIDI: %.40s", now[i]);
    }
    for (int j = 0; j < nseen; j++) {
        int is = 0;
        for (int i = 0; i < nn; i++)
            is |= !strcmp(now[i], seen[j]);
        if (!is)
            midi_notice("MIDI: %.34s GONE", seen[j]), ui_midi_let_go();
    }
    memcpy(seen, now, sizeof now);
    nseen = nn;
}

void hi5_midi_start(void (*lock)(void), void (*unlock)(void))
{
    const char *v = getenv("HI5_MIDI_CLOCK");
    clock_out = !(v && *v == '0');
    v = getenv("HI5_MIDI_FOLLOW");
    follow = !(v && *v == '0');
    v = getenv("HI5_MIDI_PROGRAM");
    program = !(v && *v == '0');
    McioConfig mc = {.host = &host, .lock = lock, .unlock = unlock, .midi = 1, .links = 1, .notice = notice};
    mcio_init(&mc);
    started = 1;
    midi_reset();
    midi_set_raw(midi_notes_raw, NULL);
    midi_start(NULL, NULL); /* the reader at real-time priority: each byte stamped as it arrives */
    mcio_start();           /* the clock out, every millisecond, from a real-time thread */
    /* the bottom port as a clock link: a Brick with a hub can lead this one */
    link_follow_start("HI5", mcio_link_bytes, NULL, notice);
}

void hi5_midi_stop(void)
{
    if (!started)
        return;
    link_follow_stop(); /* the bottom port given back */
    mcio_stop();        /* STOP sent if the clock was going out */
    midi_stop();
    started = 0;
}
