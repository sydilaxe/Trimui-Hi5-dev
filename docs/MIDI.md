# HI5 MIDI implementation chart

HI5 reads and sends MIDI over USB: plug a class-compliant drum machine, sequencer, controller or interface into the
TrimUI's USB host port (the Brick's top USB-C, through an OTG adapter or hub). Ports are found as they are plugged in. Everything below works from any page.

It is all brickio's MIDI (`lib/brickio`): its reader opens every port of every device (each cable of a multi-port
interface), reads them from a real-time thread and stamps each message as it arrives; its musical clock (`mclock`,
`mclockio`) follows a clock coming in and sends one from a real-time thread of its own every millisecond, timed to the
sound as it is heard; its clock link carries both to and from other Bricks.

## Summary

| Function | Transmitted | Recognized | Remarks |
|---|---|---|---|
| Basic channel | none | 1-16 (any) | Every message is heard on any channel. |
| Mode | none | Omni on | |
| Note number | none | yes | Plays the voices by the General MIDI drum map (below). |
| Velocity | none | yes | Note on: the hit's level. Note off and velocity 0: ignored (the voices decay on their own). |
| Aftertouch | none | no | |
| Pitch bend | none | no | |
| Control change | none | yes | The settings in the CC table below. |
| Program change | none | yes | 1-8 load the pattern slots A-H, 9-32 the kits 1-24 and 33-48 the pattern slots I-X, on any channel, as A on the SONG page does: at once. An empty slot or kit changes nothing; 49-128 are ignored. `HI5_MIDI_PROGRAM=0` in `launch.sh` ignores them all. |
| System exclusive | yes | yes | Only the Brick link's position (`F0 7D 'T' 'L' ... F7`, 14 bytes, about 50 a second, to linked Bricks only); others pass by. |
| Song position | none | yes | Places the sequencer, in 16ths (not with START set to IGNORE). |
| Song select | none | no | |
| Clock | yes | yes | Out: 24 a quarter note while it plays and no clock comes in, timed to the sound as it is heard. In: the tempo follows it, and its phase is held by trimming the playback speed. The SONG page's MIDI setting picks the way (AUTO, SEND, FOLLOW, OFF). `HI5_MIDI_CLOCK=0` sends none; `HI5_MIDI_FOLLOW=0` ignores it. |
| Start, Continue, Stop | yes | yes | Out with the sequencer. In: START from the top, CONTINUE from where it stopped, STOP; ignored with the SONG page's START set to IGNORE. |
| Active sensing | none | no | |
| All notes off, all sound off | none | yes | On the PLAY page, the drums held by notes are let go; so are they when the controller is unplugged |
| Reset | none | no | |

`HI5_MIDI=0` in `launch.sh` turns MIDI off.

## Notes

On the PLAY page every note plays a drum as its button does, and rolls while it is held: by the map below, any other note
by its place in fives (C is note 0: SUB, KICK, SNARE, PERC, HAT, and round again). Elsewhere:

Each note starts on the exact moment it came in, a fixed time later (the sound buffer and the output's own delay), so playing
keeps its feel at any buffer size.

On any channel, by the General MIDI drum map:

| Note | Voice |
|---|---|
| 35 (B0, acoustic bass drum) | SUB |
| 36 (C1, bass drum) | KICK |
| 37 (C#1, side stick), 39 (D#1, hand clap) | PERC |
| 38 (D1, snare), 40 (E1, electric snare) | SNARE |
| 42 (F#1, closed hat), 44 (G#1, pedal hat), 46 (A#1, open hat) | HAT |

## Settings by CC

The important voice, mixer, pattern and play settings, all on one channel (any channel is heard). A CC's 0-127 spans
the setting's whole range; an on / off setting is on from 64. The modulation wheel (CC 1) is the kit morph. The voice settings act on the voice CC 2 chooses: CC
14-24 (then 31, 118, 119, 3, 9 and 80-83 on an FM voice) are its params in the order of its page, so their meaning depends on the voice. The CC numbers are ones MIDI
leaves free, in blocks: 14-31 the voice, 85-90 the tempo and bus, 102-113 the voice's cells, 114-115 the pattern
slot and kit (each saved slot or kit a knob passes is loaded), 116-117 where the audio input goes in the FM voices
and how deep (the audio pop-up's INPUT TO and DEPTH). CC 69 is a pedal or pad held for a fill.

<!-- cc table -->
| CC | Setting | Range |
|---|---|---|
| 1 | MORPH: how far into MOTION's kit | 0 to 100 |
| 2 | VOICE: the one the voice CCs act on | 0-25 SUB, 26-50 KICK, 51-76 SNARE, 77-101 PERC, 102-127 HAT |
| 14 | Voice param 1 | SUB: TUNE -24 to 24; KICK: TUNE -24 to 24; SNARE: TUNE -24 to 24; PERC: TUNE -24 to 24; HAT: SAMPLE (what is loaded) |
| 15 | Voice param 2 | SUB: RATIO 0 to 12; KICK: RATIO 0 to 12; SNARE: RATIO 0 to 12; PERC: RATIO 0 to 12; HAT: START 0 to 100 |
| 16 | Voice param 3 | SUB: INDEX 0 to 100; KICK: INDEX 0 to 100; SNARE: INDEX 0 to 100; PERC: INDEX 0 to 100; HAT: LOOP 0 to 100 |
| 17 | Voice param 4 | SUB: DECAY 0 to 100; KICK: DECAY 0 to 100; SNARE: DECAY 0 to 100; PERC: DECAY 0 to 100; HAT: DECAY 0 to 100 |
| 18 | Voice param 5 | SUB: SWEEP 0 to 100; KICK: SWEEP 0 to 100; SNARE: SWEEP 0 to 100; PERC: SWEEP 0 to 100; HAT: PITCH -24 to 24 |
| 19 | Voice param 6 | SUB: FEEDBK 0 to 100; KICK: FEEDBK 0 to 100; SNARE: FEEDBK 0 to 100; PERC: FEEDBK 0 to 100; HAT: TONE 0 to 100 |
| 20 | Voice param 7 | SUB: DRIVE 0 to 100; KICK: NOISE 0 to 100; SNARE: NOISE 0 to 100; PERC: NOISE 0 to 100; HAT: DRIFT 0 to 100 |
| 21 | Voice param 8 | SUB: STUTTR 2 to 8; KICK: STUTTR 2 to 8; SNARE: STUTTR 2 to 8; PERC: STUTTR 2 to 8; HAT: STUTTR 2 to 8 |
| 22 | Voice param 9 | SUB: GLITCH 0 to 100; KICK: GLITCH 0 to 100; SNARE: GLITCH 0 to 100; PERC: GLITCH 0 to 100; HAT: GLITCH 0 to 100 |
| 23 | Voice param 10 | SUB: ALGO 0 to 9; KICK: ALGO 0 to 9; SNARE: ALGO 0 to 9; PERC: ALGO 0 to 9; HAT: RESO 0 to 100 |
| 24 | Voice param 11 | SUB: RATIO2 0 to 21; KICK: RATIO2 0 to 21; SNARE: RATIO2 0 to 21; PERC: RATIO2 0 to 21; HAT: SHINE 0 to 100 |
| 31 | Voice param 12 | SUB: C.WAVE 0 to 7; KICK: C.WAVE 0 to 7; SNARE: C.WAVE 0 to 7; PERC: C.WAVE 0 to 7 |
| 118 | Voice param 13 | SUB: M.WAVE 0 to 7; KICK: M.WAVE 0 to 7; SNARE: M.WAVE 0 to 7; PERC: M.WAVE 0 to 7 |
| 119 | Voice param 14 | SUB: M.DEC -50 to 50; KICK: M.DEC -50 to 50; SNARE: M.DEC -50 to 50; PERC: M.DEC -50 to 50 |
| 3 | Voice param 15 | SUB: MICRO 0 to 12; KICK: MICRO 0 to 12; SNARE: MICRO 0 to 12; PERC: MICRO 0 to 12 |
| 9 | Voice param 16 | SUB: CLICK 0 to 100; KICK: CLICK 0 to 100; SNARE: CLICK 0 to 100; PERC: CLICK 0 to 100 |
| 80 | Voice param 17 | SUB: SNAP 0 to 100; KICK: SNAP 0 to 100; SNARE: SNAP 0 to 100; PERC: SNAP 0 to 100 |
| 81 | Voice param 18 | SUB: FM.BY 0 to 6; KICK: FM.BY 0 to 6; SNARE: FM.BY 0 to 6; PERC: FM.BY 0 to 6 |
| 82 | Voice param 19 | SUB: FM.AMT 0 to 100; KICK: FM.AMT 0 to 100; SNARE: FM.AMT 0 to 100; PERC: FM.AMT 0 to 100 |
| 83 | Voice param 20 | SUB: SCAN 0 to 100; KICK: SCAN 0 to 100; SNARE: SCAN 0 to 100; PERC: SCAN 0 to 100 |
| 25 | Voice LEVEL | 0 to 100 |
| 26 | Voice PAN | -100 to 100 |
| 27 | Voice DRIVE | 0 to 100 |
| 28 | Voice SEND (reverb) | 0 to 100 |
| 29 | Voice MUTE | 0-63 off, 64-127 on |
| 30 | Voice SOLO | 0-63 off, 64-127 on |
| 85 | BPM | 40 to 250 |
| 86 | MASTER | 0 to 100 |
| 87 | MASTER DRIVE | 0 to 100 |
| 88 | REVERB type | 0-63 DIGITAL, 64-127 SPRING |
| 89 | REVERB TIME | 0 to 100 |
| 90 | REVERB TONE | 0 to 100 |
| 102 | Voice HIT cell ON | 0-63 off, 64-127 on |
| 103 | Voice HIT cell STEPS | 1 to 16 |
| 104 | Voice HIT cell HITS | 0 to its steps |
| 105 | Voice HIT cell ROTATE | 0 to its steps - 1 |
| 106 | Voice STUT cell ON | 0-63 off, 64-127 on |
| 107 | Voice STUT cell STEPS | 1 to 16 |
| 108 | Voice STUT cell HITS | 0 to its steps |
| 109 | Voice STUT cell ROTATE | 0 to its steps - 1 |
| 110 | Voice GLITCH cell ON | 0-63 off, 64-127 on |
| 111 | Voice GLITCH cell STEPS | 1 to 16 |
| 112 | Voice GLITCH cell HITS | 0 to its steps |
| 113 | Voice GLITCH cell ROTATE | 0 to its steps - 1 |
| 114 | Pattern SLOT | 0-15 A, 16-31 B ... 112-127 H (saved slots; I-X by program change) |
| 115 | KIT | 0-15 1, 16-31 2 ... 112-127 8 (saved kits) |
| 116 | Audio INPUT TO | 0-21 OFF, 22-42 ALL FM, 43-63 SUB, 64-85 KICK, 86-106 SNARE, 107-127 PERC |
| 117 | Audio input DEPTH | 0 to 100 |
| 69 | FILL, while it is on | 0-63 off, 64-127 on |
| 68 | REMIX, as the button: on is the press, off lets go | 0-63 off, 64-127 on |
<!-- end cc table -->
