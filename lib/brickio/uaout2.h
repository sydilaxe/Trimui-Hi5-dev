/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A second USB output beside the app's own, as one device (part of brickio, 0.11.0): two stereo interfaces on a hub
 * are outputs 1-2 and 3-4 of one four-channel one, the way macOS's aggregate device joins them. For an app with
 * process_mc; its ROUTING page then sends each lane to either.
 *
 *   - The app's output stays what it was (usbaudio.c: DUPLEX, PLAYBACK, DIRECT ...) and is the clock. The second
 *     interface's channels come after its own, from the next pair on
 *   - The second runs on its own clock, by a thread of its own, through an ARing (aring.h) that follows the drift: the
 *     two never slip apart and neither clicks. If it stops or is pulled out, the first never notices
 *   - The two sound together: the ring and the second's own queue make it later than the first, so the first is held
 *     back by the difference (O2Line; or the second, if the first is the later one). The difference is measured, and
 *     a change of it is crossfaded
 *   - Opened through ALSA's plughw at the app's rate, with a small queue (6 ms) that doubles if it keeps running dry
 *
 * Header only (static), like uaipad.h: an app adds no file to its build. uad_root (uadev.h) moves /proc for the tests. */
#pragma once
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "aring.h"
#include "uadev.h"

#define O2_FN __attribute__((unused))
#define O2_CHUNK 48 /* frames it writes at a time: a USB packet at 48 kHz */
#define O2_MAXCARDS 8

/* ---------------------------------------------------------------- the interfaces */
typedef struct {
    int card;
    char key[24];  /* uadev.h's: "vvvv:pppp" */
    char name[64]; /* as /proc/asound/cards has it */
} O2Card;

/* the USB interfaces with an output, but card number skip, in card order; how many */
static O2_FN int o2_cards(O2Card *c, int max, int skip)
{
    char p[256], l[256];
    snprintf(p, sizeof p, "%s/proc/asound/cards", uad_root_dir);
    FILE *f = fopen(p, "r");
    int n = 0;
    while (f && n < max && fgets(l, sizeof l, f)) {
        int k;
        char *usb = strstr(l, "USB-Audio"), *dash = strstr(l, " - ");
        if (!usb || sscanf(l, " %d [", &k) != 1 || k == skip) continue;
        static UadDir d; /* (the main thread's) */
        if (!uad_read(k, 0, &d) || uad_channels(&d, 0, NULL) < 1) continue; /* (an input alone, or MIDI) */
        c[n].card = k;
        if (!uad_key(k, c[n].key, sizeof c[n].key)) continue;
        snprintf(c[n].name, sizeof c[n].name, "%s", dash ? dash + 3 : "USB");
        c[n].name[strcspn(c[n].name, "\r\n")] = 0;
        n++;
    }
    if (f) fclose(f);
    return n;
}

/* the one chosen (its key) beside the app's own output (card number main_card, -1 none): two of the same are told
 * apart by not being that one. The one chosen is the app's own now: any other, so the two have changed places. 1 found */
static O2_FN int o2_find(const char *want, int main_card, O2Card *out)
{
    O2Card c[O2_MAXCARDS];
    int n = o2_cards(c, O2_MAXCARDS, main_card);
    char mk[24] = "";
    for (int i = 0; i < n; i++)
        if (!strcmp(c[i].key, want)) { *out = c[i]; return 1; }
    if (n && main_card >= 0 && uad_key(main_card, mk, sizeof mk) && !strcmp(mk, want)) { *out = c[0]; return 1; }
    return 0;
}

/* ---------------------------------------------------------------- holding one back */
#define O2_LINE 8192 /* frames: the most held back and the largest block (4096) */
#define O2_HOLD_MAX 4000
#define O2_XF 480    /* a new hold is crossfaded over this */
typedef struct {
    float *buf; /* O2_LINE * maxch */
    int ch;     /* channels a frame now: another count starts it over */
    unsigned w; /* frames written */
    int hold, from, xf; /* frames held back; what it was, and how far the crossfade is (O2_XF: done) */
    unsigned have;      /* frames in it (to O2_LINE): one never written reads as silence */
} O2Line;

/* the audio thread: io, ch interleaved, comes out want frames later. At 0, and having been at 0, it's left as it is */
static O2_FN void o2_line(O2Line *l, float *io, int ch, int frames, int want)
{
    if (l->ch != ch) l->ch = ch, l->w = 0, l->have = 0, l->hold = l->from = 0, l->xf = O2_XF;
    if (want > O2_HOLD_MAX) want = O2_HOLD_MAX;
    if (want < 0) want = 0;
    if (want != l->hold && l->xf >= O2_XF) l->from = l->hold, l->hold = want, l->xf = 0;
    for (int i = 0; i < frames; i++) {
        const unsigned at = l->w + (unsigned)i;
        memcpy(l->buf + (size_t)(at % O2_LINE) * (size_t)ch, io + (size_t)i * (size_t)ch, sizeof(float) * (size_t)ch);
        if (l->have < O2_LINE) l->have++;
        if (!l->hold && l->xf >= O2_XF) continue;
        const float x = l->xf >= O2_XF ? 1.f : (float)++l->xf / O2_XF;
        const float *a = (unsigned)l->hold < l->have ? l->buf + (size_t)((at - (unsigned)l->hold) % O2_LINE) * (size_t)ch : NULL;
        const float *b = x < 1.f && (unsigned)l->from < l->have ? l->buf + (size_t)((at - (unsigned)l->from) % O2_LINE) * (size_t)ch : NULL;
        for (int c = 0; c < ch; c++) io[(size_t)i * (size_t)ch + (size_t)c] = (a ? a[c] * x : 0.f) + (b ? b[c] * (1.f - x) : 0.f);
    }
    l->w += (unsigned)frames;
}

/* ---------------------------------------------------------------- the second's thread */
typedef struct snd_pcm o2_pcm;
static struct {
    void *lib;
    int (*open)(o2_pcm **, const char *, int, int);
    int (*set_params)(o2_pcm *, int, int, unsigned, unsigned, int, unsigned);
    long (*writei)(o2_pcm *, const void *, unsigned long);
    int (*recover)(o2_pcm *, int, int);
    int (*wait)(o2_pcm *, int);
    int (*delay)(o2_pcm *, long *);
    int (*close)(o2_pcm *);
} O2A;

static ARing o2_ring;
static atomic_int o2_ch;     /* the channels it takes from the app now (0: not playing, and the app doesn't make them) */
static atomic_int o2_run, o2_block, o2_late = -1; /* o2_late: from a block being asked of the app to its first frame
                                                   * being heard here, in frames, averaged (-1 not known) */
static atomic_uint o2_seq;   /* odd while a block goes in, so its place and its time are read together */
static atomic_int o2_ms = 6; /* the queue asked for */
static atomic_int o2_err;    /* why it isn't open (a negative errno; 0 it is, or hasn't been tried) */
static atomic_uint o2_drops; /* times it ran dry */
static int o2_card_n = -1, o2_pcm_dev, o2_rate, o2_want_ch, o2_prio, o2_core = -1, o2_thr_on;
static pthread_t o2_thr;

static O2_FN uint64_t o2_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static O2_FN int o2_alsa(void)
{
    if (O2A.lib) return 1;
    void *l = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!l) return 0;
#define O2_SYM(f, nm) if (!(*(void **)&O2A.f = dlsym(l, nm))) { dlclose(l); return 0; }
    O2_SYM(open, "snd_pcm_open") O2_SYM(set_params, "snd_pcm_set_params") O2_SYM(writei, "snd_pcm_writei")
    O2_SYM(recover, "snd_pcm_recover") O2_SYM(wait, "snd_pcm_wait") O2_SYM(delay, "snd_pcm_delay") O2_SYM(close, "snd_pcm_close")
#undef O2_SYM
    O2A.lib = l;
    return 1;
}

/* a wait that ends when it's told to stop */
static O2_FN void o2_nap(int ms)
{
    for (int i = 0; i < ms / 10 && atomic_load(&o2_run); i++) usleep(10000);
}

static O2_FN void *o2_loop(void *arg)
{
    (void)arg;
    struct sched_param sp = {.sched_priority = o2_prio};
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp); /* (best effort) */
    if (o2_core >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(o2_core, &set);
        pthread_setaffinity_np(pthread_self(), sizeof set, &set);
    }
    const int ch = o2_want_ch;
    float buf[O2_CHUNK * AR_MAXCH];
    o2_pcm *pcm = NULL;
    unsigned dry = 0;
    uint64_t dry_at = 0;
    int n = 0;
    float late = -1.f;
    while (atomic_load(&o2_run)) {
        if (!pcm) {
            char dev[32];
            snprintf(dev, sizeof dev, "plughw:%d,%d", o2_card_n, o2_pcm_dev);
            /* 0 playback, 1 SND_PCM_NONBLOCK; 14 FLOAT_LE, 3 RW_INTERLEAVED */
            int e = O2A.open(&pcm, dev, 0, 1);
            if (e >= 0 && (e = O2A.set_params(pcm, 14, 3, (unsigned)ch, (unsigned)o2_rate, 1, 1000u * (unsigned)atomic_load(&o2_ms))) < 0) O2A.close(pcm);
            if (e < 0) { pcm = NULL; atomic_store(&o2_err, e); o2_nap(500); continue; }
            atomic_store(&o2_err, 0);
            late = -1.f, n = 0, dry = 0, atomic_store(&o2_late, -1);
            ar_restart(&o2_ring);
            atomic_store_explicit(&o2_ch, ch, memory_order_release); /* (the app makes its channels from here on) */
        }
        ar_pull(&o2_ring, buf, O2_CHUNK, atomic_load_explicit(&o2_block, memory_order_relaxed), o2_now());
        int stalled = 0, lost = 0;
        for (int done = 0; done < O2_CHUNK && atomic_load(&o2_run);) {
            long r = O2A.writei(pcm, buf + ch * done, (unsigned long)(O2_CHUNK - done));
            if (r > 0) { done += (int)r, stalled = 0; continue; }
            if (r == -EAGAIN || r == 0) { /* full: until there's room (an interface that takes nothing for 2 s is opened again) */
                int w = O2A.wait(pcm, 20);
                if (w > 0) { usleep(200); continue; } /* (room for a period, or an error the next write names) */
                if (w == 0 && ++stalled < 100) continue;
                if (w == 0) { lost = 1, atomic_store(&o2_err, -EIO); break; }
                r = w;
            }
            if (r != -EPIPE && r != -ESTRPIPE) { lost = 1, atomic_store(&o2_err, (int)r); break; } /* gone (unplugged) */
            atomic_fetch_add(&o2_drops, 1);
            const uint64_t t = o2_now();
            if (!dry || t - dry_at > 20000000000ull) dry = 0, dry_at = t;
            if (++dry >= 3 && atomic_load(&o2_ms) < 48) { /* three in 20 s: twice the queue */
                atomic_store(&o2_ms, 2 * atomic_load(&o2_ms));
                lost = 2;
                break;
            }
            if (O2A.recover(pcm, (int)r, 1) < 0) { lost = 1, atomic_store(&o2_err, (int)r); break; }
            usleep(1000); /* (one that never runs doesn't take the core) */
        }
        if (lost) {
            if (lost == 1) atomic_store_explicit(&o2_ch, 0, memory_order_release); /* (its lanes back in the app's own output) */
            atomic_store(&o2_late, -1);
            O2A.close(pcm), pcm = NULL;
            if (lost == 1) o2_nap(300);
            continue;
        }
        long d;
        if ((n++ & 15) == 0 && O2A.delay(pcm, &d) == 0 && d >= 0) {
            /* the next frame it reads (pos) is heard d from now; the last block's first is that much before or after it */
            const uint64_t t = o2_now();
            const unsigned q = atomic_load_explicit(&o2_seq, memory_order_acquire), w = atomic_load(&o2_ring.w);
            const uint64_t tw = atomic_load(&o2_ring.w_time);
            const int b = atomic_load(&o2_block);
            if ((q & 1) || atomic_load(&o2_seq) != q) continue;
            const double l = (double)(int64_t)(t - tw) * 1e-9 * o2_rate + (double)d + (double)w - b - o2_ring.pos;
            if (l < 0 || l > 48000) continue; /* (the app's output stopped a while: nothing to go by) */
            late = late < 0.f ? (float)l : late + ((float)l - late) / 16.f;
            if (n > 512) atomic_store(&o2_late, (int)(late + 0.5f)); /* (settled) */
        }
    }
    if (pcm) O2A.close(pcm);
    return NULL;
}

static O2_FN void o2_stop(void)
{
    atomic_store(&o2_run, 0);
    if (o2_thr_on) pthread_join(o2_thr, NULL), o2_thr_on = 0;
    atomic_store(&o2_ch, 0), atomic_store(&o2_late, -1), atomic_store(&o2_err, 0);
    o2_card_n = -1;
}

/* card's output opened by the thread, ch channels at rate; 0 when there's no libasound or no thread */
static O2_FN int o2_start(int card, int dev, int ch, int rate, int prio, int core)
{
    o2_stop();
    if (!o2_alsa()) return 0;
    usleep(20000); /* (an audio callback that saw it on is done with the ring: longer than any takes to push) */
    ar_init(&o2_ring);
    o2_ring.rate = rate;
    atomic_store(&o2_ring.ch, ch);
    atomic_store(&o2_block, 256);
    o2_card_n = card, o2_pcm_dev = dev, o2_want_ch = ch, o2_rate = rate, o2_prio = prio, o2_core = core;
    atomic_store(&o2_run, 1);
    if (pthread_create(&o2_thr, NULL, o2_loop, NULL) != 0) { o2_card_n = -1; return 0; }
    return o2_thr_on = 1;
}

/* the audio thread: a block of the app's (n channels), asked for at t */
static inline void o2_push(const float *st, int n, int frames, uint64_t t)
{
    atomic_fetch_add(&o2_seq, 1);
    atomic_store_explicit(&o2_block, frames, memory_order_relaxed);
    ar_push(&o2_ring, st, frames, n, AR_ALL, t);
    atomic_fetch_add(&o2_seq, 1);
}

/* the frames from the start of the app's block to its first frame being heard on the second; -1 not known yet */
static O2_FN int o2_latency(void) { return atomic_load(&o2_ch) ? atomic_load(&o2_late) : -1; }
