/* HI5's MIDI, on brickio (lib/brickio): class-compliant drum machines,
 * sequencers and interfaces on the TrimUI's USB host port (the Brick's top
 * USB-C), read through brickio's reader (midi.h: every port of every device,
 * found as they are plugged in, each message stamped on arrival by a
 * real-time thread), the timing by brickio's musical clock (mclock.h,
 * mclockio.h), Bricks following one another by brickio's clock link (link.h).
 *
 * In (any channel):
 *   clock          the tempo follows it, and its phase is held by trimming
 *                  the playback speed, as Wi-Fi sync does
 *   START          from the top;  CONTINUE  from where it stopped;  STOP
 *   song position  places the sequencer (in 16ths)
 *   CC             the important settings (ui_midi_cc; see docs/MIDI.md)
 *   notes          play the voices (ui_midi_strike as each comes in, on its own
 *                  frame of the sound, then ui_midi_played; see docs/MIDI.md)
 * Out, to every port and every Brick following on the link: clock (24 a
 * quarter note), START and STOP, while the sequencer plays and no clock is
 * coming in. The clock goes out as the sound is heard (the audio clock).
 *
 * Which way the clock goes is the SONG page's MIDI setting (song.midi_mode:
 * AUTO as above, SEND always, FOLLOW only, OFF neither), and START set to
 * IGNORE follows the clock's tempo but not its START, STOP, CONTINUE or song
 * position. In launch.sh: HI5_MIDI=0 turns MIDI off, HI5_MIDI_CLOCK=0 never
 * sends clock, HI5_MIDI_FOLLOW=0 never follows it, whatever the setting;
 * HI5_MIDI_PROGRAM=0 ignores program changes;
 * HI5_LINK=0 leaves the bottom port alone. */
#pragma once
#include <stdint.h>

#include "sync.h" /* brickio's */

extern const SyncClock hi5_sync; /* the engine, for the Wi-Fi sync: sync_init(&hi5_sync) */

/* brickio's reader, its clock thread and the follower's side of the link; lock
 * and unlock: the engine's (the audio thread's) lock, held around every change
 * the clock makes to the sequencer */
void hi5_midi_start(void (*lock)(void), void (*unlock)(void));
void hi5_midi_stop(void);
/* main thread, often: the SONG page's MIDI settings to the clock, the
 * messages that came in to the queues below, ports coming and going */
void midi_tick(void);
void midi_set_latency(float seconds); /* from the engine's position to the sound heard */
/* messages for the screen ("MIDI: <device>"), main thread */
int midi_take_notice(char *buf, int n);
int midi_following(void);    /* an outside clock (or a leading Brick) leads */
int midi_ports(void);        /* the MIDI ports open, links included (for the screen) */
int midi_links(void);        /* Bricks following this one over the USB clock link */
/* a message for the screen, any thread (fmt with one %s) */
void midi_notice(const char *fmt, const char *arg);
#define CC_PROGRAM 128 /* a program change, in the CCs' queue (val: the program, 0-127), so both keep their order */
/* the next CC (for ui_midi_cc) and note (vel 0: off; struck: already sounding, so
 * for ui_midi_played, else for ui_midi_note), main thread; 0 when there's none */
int midi_take_cc(int *ch, int *cc, int *v);
int midi_take_note(int *ch, int *note, int *vel, int *struck);
/* a port's bytes as the reader's thread hands them on, at a time in ns (public for the
 * test harness): the notes only */
void midi_notes_raw(int dev, const uint8_t *b, int n, uint64_t t_ns, void *ud);

/* without the threads or devices, for the test harness: bytes in, as if
 * from a port, at a time in microseconds */
void midi_feed(const uint8_t *b, int n, uint64_t now_us);
void midi_reset(void);
/* the link's position message (F0 7D 'T' 'L' ... F7, brickio's linkpos.h), and
 * the leader's, when it is due (every 20 ms while the clock goes out; 0 when not) */
int midi_link_pos(uint8_t *out, int max, double heard, double bpm, int playing);
int midi_link_step(uint64_t now_us, uint8_t *out, int max);
/* the clock out, stepped by hand: returns the bytes it would send now */
int midi_clock_step(uint64_t now_us, uint8_t *out, int max);
