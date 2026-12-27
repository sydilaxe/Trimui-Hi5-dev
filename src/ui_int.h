/* What the UI's files share (src/ui*.c), not for the rest of the program: ui.h is.
 *
 *   ui.c       the state every page shares, the buttons and what they do on each page, the tick, UNDO
 *   ui_play.c  the PLAY page: its drums, rolls and timbres, call and answer, its drawing
 *   ui_draw.c  what is on the screen: the header, the footer, the pages and their pop-ups
 *   ui_midi.c  the MIDI control changes, notes and programs, and their chart */
#pragma once
#include <stdatomic.h>
#include <stdint.h>

#include "engine.h"
#include "ui.h"
#include "update.h"

#define C_BG 0x0d0d14
#define C_PANEL 0x161622
#define C_PANEL2 0x222234
#define C_LINE 0x34344a
#define C_TEXT 0xe8e8f2
#define C_DIM 0x8686a4
#define C_ACCENT 0x8c64ff
#define C_PLAY 0x3cdc78
#define C_MUTE 0xff3c50
#define C_SOLO 0xffd23c

#define HEADER_H 44
#define BODY_Y 56
#define FOOTER_Y 456

/* ui.c */
extern const uint32_t vcol[NV]; /* each voice's colour */
extern const char *const row_names[NROW], *const page_names[PAGE_COUNT];
extern const char *const sync_mode_names[NSYNCMODE], *const midi_mode_names[NMIDIMODE];

extern int page, held[BTN_COUNT];
extern int changed; /* the song is not as it was saved */
extern uint32_t now_ms;
extern char toast[64];
extern int toast_ms;
void say(const char *fmt, ...); /* a message on the screen for a moment */
void hand_begin(void);          /* UNDO: round whatever a hand may change, under the lock */
void hand_end(int key, int at, uint32_t ms);
void update_fx(void);
int wrap(int x, int n);
int clampi(int x, int lo, int hi);
double heard(void); /* the song's place as it is heard, in steps */

/* where each page's cursor is */
extern int pat_v, pat_r, mix_v, mix_p, syn_v, syn_p, fx_r, fx_c, sg_cur;
/* sg_cur: the pattern slots (four rows of SLOT_ROW), the kits (four of KIT_ROW beside them), then what is under them */
#define SG_KIT0 NSLOT
#define SG_PLAY (NSLOT + NKIT) /* PLAY CHAIN */
#define SG_SONGS (SG_PLAY + 1) /* the songs kept by name (ui_songs.c), under PLAY CHAIN */
#define SG_CHAIN (SG_PLAY + 2) /* the chains' pop-up */
#define SG_MIDI (SG_PLAY + 3)  /* the MIDI clock over USB: which way it goes */
#define SG_START (SG_PLAY + 4) /* follow its START / STOP, or the clock only */
#define SG_SYNC (SG_PLAY + 5)
/* the chains' pop-up: ch_q the ring the cursor is in (0 the patterns', 1 the kits'), ch_i its step in each, ch_hand what
 * A pastes there (from 1; 0 none) */
extern int ch_open, ch_q, ch_i[2], ch_hand[2];
int ch_len(int q);
/* the songs' pop-up (ui_songs.c), up while so_open */
extern int so_open;
void songs_open(void);
void songs_button(int b);
void songs_named(const char *nm); /* the name pop-up's answer */
void name_song_open(const char *title, const char *from);
void songs_tick(void);
int songs_busy(void);
void draw_songs(void);
int sg_on_kit(void);
const char *kit_label(int i);

/* mix page rows: the fader, then three rows under it. Voices: PAN, DRIVE,
 * SEND. Master: DRIVE, VERB (type), TIME (decay). */
enum { MIX_LEVEL, MIX_PAN, MIX_DRIVE, MIX_SEND, NMIXROW };
enum { MXM_DRIVE = 1, MXM_VERB, MXM_TIME, MXM_TONE, NMIXROW_MASTER };
extern const char *const mix_row_names[2][NMIXROW_MASTER], *const verb_names[NVERB];

/* the SEQUENCER pop-up */
enum { LY_LEN, LY_PITCH, LY_LEVEL, LY_CHANCE, LY_ROLL, LY_COND, NLAYER };
extern const char *const layer_names[NLAYER];
extern int sp_open, sp_v, sp_row, sp_k, sp_layer; /* sp_row: 0 EUCLID / STEPS, SP_RATE, SP_COMP, or 1 + a row */
#define SP_RATE (NROW + 1)
#define SP_COMP (NROW + 2)
#define SP_ON_ROW (sp_row && sp_row < SP_RATE)
void lock_text(const StepLock *L, int layer, char *s, int n, int full);
int step_locked(const StepLock *L);

/* the SYNTH page */
enum { SYN_SIMPLE, SYN_ALL, SYN_MOTION, NSYN }; /* the SYNTH page's views, R2 + Y goes round them */
extern int syn_view, syn_m;
int sound_count(int v);
const char *sound_name(int v, int i);
int sound_now(int v);
#define NMACRO 8
typedef struct {
    const char *name;
    int fm, hat;
} Macro;
extern const Macro macros[NMACRO];
/* MOTION: the voice's switch, four settings for each of its modulators, then the kit morph across the bottom */
enum { MO_MOVES, MO_SHAPE, MO_RATE, MO_DEPTH, NMOROW };
#define MO_SWITCH 0
#define MO_MOD0 1
#define MO_MORPH (MO_MOD0 + NMOVE * NMOROW)
extern int mo_r;
int morph_kit(void);

/* the meters and the flashes, as shown */
extern float meter_disp[NV + 1], in_disp, flash[NV], rflash[NV][NROW], ripple[NV], spin[NV];

extern const UpdateStatus *upd;
extern int upd_open;
int aud_up(void); /* the audio pop-up is */
extern uint32_t *page_fb;     /* where the page is being drawn */
enum { FLOWER_SKETCH, FLOWER_PLAIN, FLOWER_LOTUS, NFLOWER }; /* PLAY's picture: sketch.c's with its blue line, without, form.c's lotus */
extern int flower;
extern float flower_ms, flower_worst;
extern int rec_tracks;        /* a recording: 0 the mix, 1 each lane beside it */
void remix_press(int down); /* the REMIX pressed, or let go; under the lock */
extern int remix_cc;
extern int fill_l2, fill_cc;  /* what holds FILL: L2 with R2, a pedal over MIDI */
extern atomic_int notes_play; /* what a MIDI note plays now: 0 the map's drums, 1 the PLAY page's, 2 none */

/* ui_play.c */
int play_on(void);
int play_held(void);  /* a bit for each drum held */
int play_hands(void); /* those the hands hold */
int textures(void);
void play_roll_bits(uint32_t bits[NV]);
void perf_set(void);
void play_choose(int b);
void play_button(int b, int repeats);
void play_strike_by(int v, float vel, int struck);
void play_tick(int ms);
void draw_play(void);
extern int play_note[NV]; /* the MIDI note holding each drum, + 1 */

/* ui_draw.c */
void text_c(int cx, int y, const char *s, uint32_t c, int font);
