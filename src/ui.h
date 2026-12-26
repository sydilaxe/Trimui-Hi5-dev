/* Pages, controls and drawing. Platform code feeds button edges and time. */
#pragma once
#include "uapanel.h" /* UapRow: the input rows, in brickio's pop-up */
#include <stdint.h>
#include <stdio.h>

enum {
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT,
    BTN_A, BTN_B, BTN_X, BTN_Y,
    BTN_L1, BTN_R1, BTN_L2, BTN_R2,
    BTN_SELECT, BTN_START, BTN_MENU,
    BTN_COUNT
};

enum { PAGE_PLAY, PAGE_PATTERN, PAGE_MIX, PAGE_SYNTH, PAGE_FX, PAGE_SONG, PAGE_COUNT }; /* the first is the one it opens on */
int ui_play_level(int set); /* the PLAY page's level, for the platform to keep; set (over 0) puts it back */
/* the level and the timbres found, a line of numbers for the platform to keep; a line with the level alone loads too */
void ui_play_save(char *line, int size);
void ui_play_load(const char *line);
void ui_synth_full(int on); /* the SYNTH page: every setting, or the seven that matter most (as it starts) */

/* Set by the platform to serialise UI edits against the audio callback. */
extern void (*ui_lock)(void);
extern void (*ui_unlock)(void);

/* The self-update prompt (src/update.h): the platform passes the updater's status
 * and a function that starts the install. Without it the prompt never shows. */
struct UpdateStatus;
void ui_set_update(const struct UpdateStatus *status, void (*install)(void));

void ui_init(void);
/* the songs kept by name (ui_songs.c): their folder, "songs" unless it is set; and at the end, when hi5.sav is saved, the
 * one there is into its file too */
void ui_set_songs(const char *dir);
void ui_songs_end(void);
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
void ui_midi_gone(void); /* no MIDI port is left: what a pedal held is let go */
/* a MIDI note (any channel) plays a voice, by the General MIDI drum map
 * (docs/MIDI.md), at its velocity; 1 if it was one. vel 0: a note off (ignored) */
int ui_midi_note(int ch, int note, int vel);
/* the same in two halves, so the hit lands on its own frame: ui_midi_strike, any thread, no lock, plays it on the
 * frame t_ns falls on (1 if it did); ui_midi_played, main thread, a moment later, is the rest of it (the drum held
 * on the PLAY page and what follows from that) for a note already struck */
int ui_midi_strike(int note, int vel, uint64_t t_ns);
int ui_midi_played(int note, int vel);
void ui_keep(int kit); /* F1 (0): the pattern to the next open slot; F2 (1): the sounds to the next open kit */
void ui_midi_let_go(void); /* no note is held any more (PLAY's rolls end) */
void ui_midi_chart(FILE *f);
/* the Brick Pro's sticks: the FX slot (0-3, as R2 + up / down / left / right)
 * the right stick plays, or -1; and a tap of the tempo (L3) */
void ui_stick_fx(int slot);
/* the sticks on the PLAY page, -1..1, y down: the left one, pushed up and to the sides, holds the drum it points at; the
 * right one is textures (up BEND, right DUST, left HOLLOW, down SPARK; between two, both) */
void ui_sticks_play(float lx, float ly, float rx, float ry);
void ui_tap_tempo(void);
void ui_remix(int down); /* the REMIX (engine_remix): the Brick Pro's L3, down and let go */
/* every voice's sound parameters (the synth page, the hat's sample and
 * extras included) set at random; the mix, the patterns and the FX stay.
 * The Brick Pro's HOME key, the Brick's side switch. */
void ui_randomize_sounds(void);
/* R2 + START records each drum and the reverb as well as the mix (the RECORD row; kept with ui_play_save's line) */
int ui_rec_tracks(void);
void ui_set_page(int p); /* for the test harness */

/* The audio settings are brickio's shared pop-up (uapanel.h: hold MENU, or
 * R2 + SELECT here), drawn and driven by the platform. The UI keeps only:
 *   - the combo: R2 + SELECT calls toggle; is_open says whether it is up (the
 *     punch-in FX let go while it is). NULL (the default): R2 + SELECT says
 *     the pop-up needs brickio.
 *   - its own rows, under "HI5": where the audio input
 *     goes in the FM engine (Song.in_*), as uapanel rows (UapRow), each taking
 *     ui_lock itself. Main thread only. */
void ui_set_audio_popup(void (*toggle)(void), int (*is_open)(void));
/* the rows: with every voice in the main mix INPUT TO, MODULATES and DEPTH, or with any on an output of its own one for
 * each FM voice; then INPUT GAIN, ROUTING (brickio's routing page, mcroute.h) and RECORD. Which rows they are
 * follows mcr_per_voice (mcroute.h): hand them over again when it changes */
const UapRow *ui_input_rows(int *n);
int ui_flower_cost(float *ms, float *most); /* the sketched flower's, drawn by this thread; 0: it is not up */
/* the interface's channels each way (0: no input), for the rows' "NOT ON THIS INTERFACE" */
void ui_set_channels(int in_ch, int out_ch);
int ui_held(int b); /* a button is down, as the UI has it */
