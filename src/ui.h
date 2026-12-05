/* Pages, controls and drawing. Platform code feeds button edges and time. */
#pragma once
#include <stdint.h>
#include <stdio.h>

enum {
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT,
    BTN_A, BTN_B, BTN_X, BTN_Y,
    BTN_L1, BTN_R1, BTN_L2, BTN_R2,
    BTN_SELECT, BTN_START, BTN_MENU,
    BTN_COUNT
};

enum { PAGE_PATTERN, PAGE_MIX, PAGE_SYNTH, PAGE_FX, PAGE_SONG, PAGE_COUNT };

/* Set by the platform to serialise UI edits against the audio callback. */
extern void (*ui_lock)(void);
extern void (*ui_unlock)(void);

/* The self-update prompt (src/update.h): the platform passes the updater's status
 * and a function that starts the install. Without it the prompt never shows. */
struct UpdateStatus;
void ui_set_update(const struct UpdateStatus *status, void (*install)(void));

void ui_init(void);
void ui_button(int btn, int down);
void ui_tick(int ms);
void ui_draw(uint32_t *fb);
int ui_quit_requested(void);
int ui_take_changed(void);
void ui_draw_loading(uint32_t *fb, const char *msg);
int ui_page(void);
void ui_notice(const char *msg); /* a message on screen (main thread only): USB devices coming and going */
/* MIDI CC: the important settings, by CC number (any channel); 1 if it was
 * one. Main thread. ui_midi_chart writes the CC table of the MIDI chart. */
int ui_midi_cc(int ch, int cc, int v);
/* a MIDI note (any channel) plays a voice, by the General MIDI drum map
 * (docs/MIDI.md), at its velocity; 1 if it was one. vel 0: a note off (ignored) */
int ui_midi_note(int ch, int note, int vel);
void ui_midi_chart(FILE *f);
/* the Brick Pro's sticks: the FX slot (0-3, as R2 + up / down / left / right)
 * the right stick plays, or -1; and a tap of the tempo (L3) */
void ui_stick_fx(int slot);
void ui_tap_tempo(void);
/* every voice's sound parameters (the synth page, the hat's sample and
 * extras included) set at random; the mix, the patterns and the FX stay.
 * The Brick Pro's HOME key, the Brick's side switch. */
void ui_randomize_sounds(void);
void ui_set_page(int p); /* for the test harness */

/* The AUDIO page: a pop-up over any page (R2 + SELECT), with the audio devices
 * (when the platform runs its sound through brickio) and where the audio
 * input goes in the FM engine (Song.in_*). The platform fills in what the
 * devices are doing and does what the rows ask, on the main thread and never
 * under ui_lock (a device being reopened waits for the audio thread). */
typedef struct {
    char out[128], in[128];        /* the devices open ("" none) */
    int out_auto, in_auto;         /* chosen automatically (USB first) */
    int out_pairs, out_pair, in_pairs, in_pair; /* channel pairs: how many, which (from 0) */
    int buffer, buffer_auto;       /* frames */
    float latency_ms;              /* what the sound takes, roughly */
    int test;                      /* the latency test: 0 not run, 1 running, 2 done (test_ms), -1 nothing came back */
    float test_ms;
    int have_input;                /* an input is open: the FM rows have a signal */
    char path[48];                 /* how it runs: "DIRECT, FULL DUPLEX", "SDL" ... */
    char hw[64];                   /* the output hardware's own format */
} UiAudioStatus;
typedef struct {
    void (*status)(UiAudioStatus *s);
    void (*cycle_device)(int capture, int dir);
    void (*cycle_pair)(int capture, int dir);
    void (*cycle_buffer)(int dir);
    void (*latency_test)(void);
} UiAudio;
/* NULL (the default): the device rows say the audio isn't brickio's, and the
 * input rows are kept but have no signal */
void ui_set_audio(const UiAudio *a);
void ui_audio_open(int open); /* the pop-up, for the test harness */
int ui_audio_is_open(void);
