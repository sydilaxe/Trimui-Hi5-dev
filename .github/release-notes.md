HI5, a 5-voice FM glitch beat generator for the TrimUI Brick, Brick Hammer and Brick Pro running
MustardOS.

**The manual:** `HI5-manual.pdf`, attached here, is this version's manual (every page and control, with screens, and the
MIDI chart).

**Install on MustardOS**

Copy `HI5-mustardos-brick.muxapp` (Brick, Brick Hammer) or `HI5-mustardos-brickpro.muxapp` (Brick Pro) into
the `ARCHIVE` folder of the first SD card, install it from **Applications → Archive Manager**, then open
**Applications → HI5**. Press MENU to quit.

Or, with the TrimUI's SSH server on, run this on a computer on the same network:

```sh
curl -fsSL https://raw.githubusercontent.com/sydilaxe/Trimui-Hi5-dev/HEAD/install.sh | bash
```

**New in 1.2**
- **Up to four USB interfaces at once**, each with outputs of its own. Put them on a powered USB hub in the top port and choose the
  others on the audio pop-up (hold MENU, **MORE**, **OUTPUT 2** to **4**). They are kept in time with each other, which makes the sound a
  little later (BrickIO 0.12.0).
- **Two new ROUTING presets**: **TWO OUTS** has SUB and KICK on the first interface and the rest on the second. **FOUR OUTS** has SUB and
  KICK, then SNARE, then PERC and HAT, then the reverb. Any drum can still go to any output.
- **Their inputs too**: **INPUT 2** to **4**, on the same **MORE** page, add the inputs of up to three more interfaces (3-4, 5-6 and 7-8).
  With a drum on an output of its own, SUB, KICK, SNARE and PERC can each take a different one as modulator. In MIX ONLY, **IN CH** picks one
  pair for all. Set the interfaces to the same sample rate (BrickIO 0.13.0).
- **The default song is new**: a heavy ambient dub in E Lydian over a sparse breakbeat, keeping the first one's opening and closing
  figures. **SONG > SONGS > NEW SONG** opens it; the song you are on is saved first.

**Fixed in 1.2**
- **No feedback when the input you chose isn't plugged in.** HI5 could then take its own output as its input. Now it uses a USB interface
  that is there, or no input (BrickIO 0.10.2).

**Not tried on a Brick yet**: everything new in 1.2 has been checked by the tests on a computer only, the four interfaces with simulated ones.

**New in 1.1**
- **A default song**: a sparse electro dub in four patterns, with drums going round in different lengths, the spring reverb and echoes,
  and no grains. HI5 opens on it when there is no song yet. If you already have one, HI5 still opens on yours: **SONG > SONGS > NEW
  SONG** brings the default one.
- **Three default kits**, plain FM percussion with no grains: **FM-SOFT** (deep and round), **FM-WOOD** (short, dry knocks) and
  **FM-METAL** (hard and ringing). A new song has them in kits 1 to 3, with a plain beat to start from in pattern E. What HI5 opened
  on before is kit 10 and pattern F.
- **Put a default kit back as it came**: hold **A** and press **X** on it, on SONG. On an empty kit it adds one the song hasn't got, so
  older songs can have them too. A kit of your own is never replaced, and R2 + L1 undoes it.
- **A MOTION switch for each voice**, at the top of SYNTH's MOTION view: X on, B off. Off, the voice sounds as with no motion at all,
  the morph neither, and its settings are kept.
- **The waveform has a row of its own, WAVE**, with the wave drawn in it, and what a modulator moves is the row MOVE.

**Fixed in 1.1**
- **Grains at OFF are off.** The hat could still be cut into loops with LOOP at OFF, by CHAOS or a MOTION. GRAINS (or LOOP) at OFF now
  also takes off a CLOUD kept from PLAY. A MORPH to a kit that has grains still brings them in, unless the voice's MOTION is off.
- Older songs open as they were. One thing sounds different in them: a hat with LOOP at OFF is no longer looped on its GLCH hits.

**Not tried on a Brick yet**: everything new in 1.1 has been checked by the tests on a computer only.

**New in 1.0**
- **PLAY is the first page**, and the one HI5 opens on.
- **PLAY's flower is drawn from a sketchbook**: its petals follow each drum's sound and beat, plain when the beat is plain and fuller when
  it is busy, and it dissolves when you stop. **FLOWER** on the audio pop-up (hold MENU) takes out its blue line, or brings the lotus back.
- **PLAY's buttons are where they are on the device**: left SUB, **B KICK**, Y SNARE, **X PERC**, A HAT.
- **Up, right and down are three pads, one button each**, and **SELECT** goes on to the next three: eighteen in six sets. New are the effects
  ECHO, CLOUD and BACK, and the turns APART, RUSH and ANSWER. They open level by level. **Hold SELECT** to go between your timbres and the
  plain drums.
- **F1 saves the pattern** to the next open slot, on PLAY as you hear it, and **F2 saves the sounds** to the next open kit.
- **Hold A and press Y on SYNTH** to roll every setting of a drum at once.
- **SIMPLE**, a plain beat, is in the song list.
- **A song saved by this version won't open in an older HI5.** Older songs open here as they were.

**New in 0.12**
- **A rate for each drum**, Euclidean or steps: 1/2, 1/4, 1/4T, 1/8, 1/8T, 1/16 (as it was), 1/16T, 1/32, 1/64. B + START on PATTERN,
  the RATE row. Each pattern slot keeps its own.
- **PLAY has eleven more ways to turn the beat**, from level 2 to level 12, each with its sound and its own form of the flower. Four
  strip the beat back. The three buttons together, one pressed twice and held, or with one or two drums held; a new level says which.
  DUST + HOLLOW, BEND + DUST, BEND + HOLLOW and all three no longer only add up on the whole beat: each has a rhythm of its own.
- **COMP**: a drum listens to another's HIT row, and leaves out what would land with it (AVOID) or moves it to the nearest free step
  (GAPS). The COMP row of the SEQUENCER pop-up; each pattern slot keeps its own.
- **REMIX**: the beat played another way to the end of the bar, or for as long as it is held. L3 on the Brick Pro (tap tempo is
  still R2 + X), L2 + START on the Brick, CC 68.
- **24 pattern slots and 24 kits** in place of 8 and 8, all on the SONG page at once, on one grid. MIDI program changes 9-32 load the
  kits and 33-48 the patterns I-X. CC 114 and CC 115 are the first eight of each, as before.
- **The chain has a pop-up**: R2 + B on SONG. Paste the pattern you were on with A, set how many times each plays (1 to 16) with X / Y.
  R2 + A on a pattern or kit adds it to the chain without opening it, and **PLAY CHAIN** on the page (or B) plays it.
- **Kits have a chain too**, a ring beside the patterns' in the pop-up: up to 16 kits in turn, looping by itself.
- **Songs with names**: SONGS on the SONG page keeps up to 200, each with its patterns, kits and chain. Opening one saves the one you
  were on first. They are files in `songs/`, to copy off the card; updates leave them alone.
- **Keep a drum's sound by name**: hold A and press START on SYNTH, 16 for each drum; R2 + A / B go round them.
- **A song saved by this version won't open in an older HI5.** Older songs open here as they were.
- **The audio input is a choice of FM.BY** on SYNTH: what comes in over USB drives a drum's FM as another drum would, FM.AMT how far.
- **The audio pop-up is one page**: what is set once and left is under **MORE**, and HI5's own rows say what they do.
- **USB audio** (BrickIO 0.9.11): with the buffer on AUTO, unplugging no longer makes it longer; an interface that stops
  answering no longer freezes the app; one whose clock drifts far has more held for it.

**New in 0.11**
- **MIDI program changes** 1-8 load the patterns A-H, and 9-16 the kits 1-8 (`HI5_MIDI_PROGRAM=0` in `launch.sh` ignores them).
- **PLAY's special sounds are symbols now, not names.** When you find one, rings in its shape go out through the flower.
- **Fewer dropouts on some USB interfaces**: one that asks for more sound than it sends (a 1010music bluebox, for one) no longer
  runs the output dry (BrickIO 0.9.7).

**New in 0.10**
- **FILL**: hold **R2**, then **L2**, on any page, and the beat fills in until you let go of L2. It is made of the song's own beat,
  and nothing in the song changes. CC 69 over MIDI.
- **A file for each drum**: set **RECORD** to MIX + EACH DRUM on the audio pop-up (hold MENU). **R2 + START** then writes SUB, KICK,
  SNARE, PERC, HAT and REVERB beside the mix, all as long, to line up in a DAW. About 45 MB a minute.
- **Kits have names**: **Y** on a kit, on the SONG page. **A song saved by this version won't open in an older HI5.**
- **MIDI notes start on their exact moment**, a fixed time after they are played, whatever the buffer.
- **BRICK AUDIO** on the audio pop-up: one Brick plays into another over USB. SEND plays this app into every Brick listening;
  LISTEN makes the other Brick this one's input. It needs a powered hub, and hasn't been tried on two Bricks yet.
- **IPAD USB** also has 4 and 8 channels each way (RECORD 4 CH / 8 CH, SAMPLE 4 CH / 8 CH).

**Fixed in 0.10**
- Undo put back a followed tempo that had moved while you turned a setting. It now takes back only what you changed.
- A card that failed during a recording could still say SAVED. It now says it couldn't write it all.
- The updater is now the one every sydilaxe app shares, and never writes into `rec/`.

**New: the PLAY page**
- A lotus on its water, its petals going between pools of colour and the drums' own waveforms. Each drum has the petals over its own button. Tap to play it, hold to roll it, and add BEND, DUST or HOLLOW to
  change what you hold, or the whole beat. Play in time and drums open into new timbres, twelve to find: in each the FM
  and its grains work on one another, and the button takes its shape. Hold two drums and
  they play into each other. Hold a drum and L1/R1 choose its timbre; twelve secret pairs lock into a third sound, and turn over if you keep
  them. R2 + A: call and answer, a phrase that grows as you play it back. MIDI pads and
  the Brick Pro's sticks play it too.

**New: a simpler SYNTH page**
- Seven big settings a voice: SOUND, PITCH, BRIGHT, LENGTH, GRAINS, KEYS, CHAOS. **R2 + Y** shows every setting.

**New: many more FM sounds**
- Each FM voice has twelve ready-made sounds: **R2 + A / R2 + B** on SYNTH step through them. SUB is deep digital
  sub bass (TANTALOW, VOLTMASS ...), KICK punches and skips (PRESSURN, SKIPMASS ...), SNARE is typewriter keys
  (TYPOLITE, KLAKTAL ...) and PERC melodic bells (GLASSEL, TANTALINE ...).
- **MICRO** breaks a hit into a string of tiny grains, and the voice's GLITCH pulls them off the grid and moves them
  to notes in tune. **CLICK** puts a typewriter's key on each.
- Also new on SYNTH: **ALGO** (ten ways to wire up to five operators, GLASS and RESO among them), **RATIO2**,
  **C.WAVE** and **M.WAVE** (eight waveforms each) and **M.DEC**. All off is the original's pure two-operator FM, and as they start, every song sounds exactly as before.

- **SNAP** adds a burst of brightness and pitch to a hit's first moment, **FM.BY** and **FM.AMT** bend a drum with another
  drum's sound (a muted one's too), and **SCAN** cuts MICRO's grains from the hit itself. Four of each voice's sounds use
  them and move by themselves (DUKTIDE, SNAPCORE, ROLLMETAL, SHIFTBELL ...).

**New: MOTION, movement without hands**
- SYNTH's third view (**R2 + Y** goes round them): two modulators for each voice, as waves, RANDOM, DRIFT, a PATTERN of
  eight, or **BY** a drum's loudness. SUB's LEVEL, BY KICK and turned round, ducks the bass under the kick.
- **MORPH TO** blends the sounds and the mix into a saved kit: by hand, by a modulator or by a keyboard's modulation
  wheel (CC 1).
- Older songs load with none of it, and sound as they did.

**New: undo, and recording to the card**
- **R2 + L1** takes back the last change to the song and **R2 + R1** makes it again, up to 32 changes, on any page.
- **R2 + START** records the mix to `rec/HI5_001.wav` and on, in HI5's folder. It starts on the next bar line, and R2 +
  START ends it. An update leaves your recordings alone.

**New: a step sequencer, a voice at a time (as in Columbia Street)**
- **B + START** on PATTERN switches a voice between EUCLID and STEPS, keeping its beat. Set steps one by one, tap
  them in with R1, erase with L1 held, rows of 1 to 32 steps.
- Each HIT step can have its own PITCH, LEVEL, CHANCE, ROLL and COND (SELECT picks which).

**New: the screen moves with the sound (as in RadioScan)**
- Each voice's rings wear its waveform, light on its stutters and burst on its glitches, with the mix's spectrum
  behind them; SYNTH, MIX and SONG show the sound too.

**Fixed in 0.9**
- **A power cut or a full SD card no longer costs the song**: the autosave leaves the old song or the new one, says when
  it fails, and tries again. The settings are kept the same way.
- Messages no longer cover MIX's mute and solo buttons or SONG's text, and small text is brighter.
- A picture that hasn't changed isn't sent to the screen again.
- **The updater only installs from a server it can check**: it no longer goes on without certificates or over plain
  HTTP.
- **iPad over USB**: the row says whether the iPad is there, and closing the app with it on lets go of the bottom port
  (brickio 0.7.7).
- The licences are in the package: the app's own code is MIT, and built with brickio the app as a whole is under the GPL.

**New: the same buttons as the other sydilaxe apps (brickio's shared controls)**
- On SYNTH and FX, **X / B** now change the selected setting up / down (B used to do nothing there and Y was
  down), held they keep going and speed up the longer you hold, at the same pace as the other apps.
- **Y** rolls the dice on the selected setting only (an FX TYPE: a random effect). The side switch / HOME still
  randomizes every sound at once.
- PATTERN, MIX and SONG keep their buttons. L2 stays the filter sweep.

**New: the routing page (brickio's, as in TrimFX and RadioScan)**
- The audio pop-up's MULTICHANNEL, OUTPUTS and SENT ONES IN MIX rows become one **ROUTING** row. Left / right step
  its presets (MIX ONLY, STEMS, STEMS ONLY), and A opens the routing page: SUB, KICK, SNARE, PERC, HAT and REVERB,
  each on the main mix only, a pair or one channel, in the mix too or out of it.
- With STEMS, the mix follows OUT CH (before, it was fixed on 1-2). Your MULTICHANNEL setting is kept: it becomes
  STEMS, or STEMS ONLY with SENT ONES IN MIX off.
- A change of routing dips the sound for 10 ms instead of clicking.

**New: multichannel out, and a modulator for each FM voice (brickio 0.7.2)**
- **MULTICHANNEL** on the audio pop-up (hold MENU, or R2 + SELECT), off by default and kept with your setup
  (`routing.txt`): on, out 1-2 carry the mix, 3-7 SUB, KICK, SNARE, PERC and HAT each alone in mono, and 8 the
  reverb's return, for a mixer or a recorder. In MONO + CLOCK mode the clock pulses go to out 8 and the mix stays
  stereo. **SENT ONES IN MIX** chooses whether they stay in the mix too; **OUTPUTS** shows where each one goes.
- The voices' outputs have a soft saturation of their own in place of the master drive: clean at normal levels,
  rounding the peaks.
- Each FM voice takes its own modulator (SUB IN ... PERC IN): an input's channel or pair, or **another voice**
  (the kick into the snare's carrier, the sub sweeping the perc's index), with its own target and depth (SUB MOD
  ...). Voice-to-voice FM works on the speaker too.
- Two new targets for the input: **RATIO** (the modulator's ratio opened towards the next harmonic step, more
  bell-like the louder) and **FEEDBACK** (the modulator's self-feedback opened, from a pure tone to grit).
- MULTICHANNEL off, or on the speaker or a stereo interface, the sound is exactly as before.
- brickio 0.7.2: the MCHStreamer's clock source (a CLOCK row, and "CLOCK ... NOT LOCKED" on screen), settings for
  the MCHStreamer ADAT, MixPre-6 II, bluebox and OP-Z out of the box, high-speed interfaces kept on the built-in
  driver, and a fixed newer USB audio driver (no more "open: Invalid argument" on high-speed interfaces).
  `HI5_USBCONFIG=more` moves the MixPre-6 II to its 8 in / 4 out mode.

**New: the audio input into the FM voices, through brickio**
- The sound now goes through brickio, the sydilaxe apps' shared USB audio: a USB interface straight through ALSA
  from a real-time thread, in float, at 64 frames by default (about 3 ms out).
- The interface's input is a signal into the FM engine: routed to every FM voice or one of them, it modulates the
  carrier, the modulator, the index or the pitch of each hit as it plays.
- **R2 + SELECT** opens the AUDIO pop-up on any page: the devices, channel pairs, buffer and a latency test, then
  ROUTE, TARGET, DEPTH and GAIN for the input, with its level. ROUTE and DEPTH also have MIDI CCs (116, 117).
- MIDI is brickio's too: its reader stamps each message on arrival from a real-time thread, and its musical clock
  sends and follows the clock (and the link between Bricks) from a real-time thread of its own, tighter than before.
  The CC map is as it was, and MIDI notes now play the voices by the General MIDI drum map (36 KICK, 38 SNARE,
  42 HAT ...; `docs/MIDI.md`).
- `HI5_AUDIO_PATH=sdl` in `launch.sh` goes back to the old path (SDL, 16 bits, no input); `HI5_DRIVER=builtin`
  keeps the kernel's own USB audio driver.

**Change: MustardOS only**
- HI5 is now built only for MustardOS, on the Brick (and Brick Hammer) and the Brick Pro. The TrimUI OS zips are
  no longer released; a copy installed from one won't find its update, so install the `.muxapp` instead.

**New: the Brick Pro's lights follow the music**
- Each stick's ring points where the stick is pushed: the left in the filter's blue, the right in the colour of
  the FX it plays. The top bar is a stereo level meter of the output, and the lights under L1, L2, R1 and R2
  flash on the beat.
- When HI5 closes the lights go back to how they were. In `launch.sh`, `HI5_LEDS=0` leaves them alone,
  `HI5_LED_BAR=0` keeps the top bar dark and `HI5_LED_BRIGHTNESS=1..60` sets their brightness.

**Fix: the black screen on MustardOS**
- The picture is now sent to the screen opaque. Its pixels went out with their alpha (transparency) at 0, which
  TrimUI OS ignores but MustardOS's display shows, so on MustardOS nothing the app drew was visible.
- After MustardOS's screen wake the app makes its renderer again, and it rebuilds the picture whenever SDL reports
  it lost or drawing fails. The log's `SCREEN` lines record each rebuild.

**New: the important settings by MIDI CC**
- The voice, mixer, pattern and play settings that matter most each have a MIDI CC, on any channel: CC 2 chooses
  the voice, 14-24 set its params, 25-30 its level, pan, drive, send, mute and solo, 85-90 the tempo and bus
  (BPM, MASTER, MASTER DRIVE, REVERB type, time and tone), 102-113 its HIT, STUT and GLITCH cells, 114-115 the
  pattern slot and the kit.
- `docs/MIDI.md` is the MIDI implementation chart.

**Fix: a loud click when the mix ran hot**
- With MASTER DRIVE up, the master's make-up gain could lift a sample past full scale, and it wrapped round to the
  other side: a loud click. The output is now held to full scale.

**New: deeper logs, to find clicks and tune the app**
- `log.txt` adds a **PROC** line every 10 s: the processor's time by thread (the audio thread marked), memory and
  its peak, page faults, free memory, and how often the audio thread was preempted.
- **JUMP** lines: HI5 watches its own output for clicks and logs each with its time (it found the one above). A
  click heard with no JUMP and no dropout comes from after the app, in the sound server.
- STAT counts late audio calls (dropout or not) and jumps; the log names SDL's audio driver and what the device took.
- `sysinfo.txt` records the sound path: PipeWire's devices, rate and quantum, the mixer, and every 10 s PipeWire's
  nodes with their xrun (ERR) counts.

**New: MustardOS, and logs for tuning**
- Packages for MustardOS on the Brick, Brick Hammer and Brick Pro, installed from the Archive Manager. The app
  reads MustardOS's controller, so every button (and the Brick Pro's sticks) works, and it
  updates itself from the MustardOS package.
- The screen no longer stays dark on a Brick Pro under MustardOS, and the loading screen stays up while the
  samples load.
- `log.txt` now has a performance line every 10 s (audio load, dropouts, the screen, the processor's clock and
  temperature) with hints on what to change, and `sysinfo.txt` a report of the system. `HI5_LOG=2` in
  `launch.sh` logs every second and every button press.

**New on TrimUI**
- Ported from the Miyoo Mini Plus (HI5 0.0.11): the same voices, sequencer, FX and sound, on SDL2, the pages
  scaled 1.6x to fill the 1024x768 screen. Songs saved on the Miyoo load as they are.
- **Tighter Wi-Fi sync**, from Columbia Street: followers line up what is heard to within a millisecond or
  so. Still syncs with older HI5 units, Columbia Street and Jaffedrone.
- Half the Miyoo's audio delay (512-frame buffers), memory locked, the screen below the sound.
- **USB MIDI clock:** clock, START and STOP out to a drum machine or synth while it plays; clock in leads the
  tempo and phase, START / CONTINUE / STOP / song position follow it.
- **iPad over USB:** plug the Brick's bottom USB-C port into an iPad, then set **IPAD USB** in the audio pop-up to RECORD (iPad apps such as AUM or GarageBand record the Brick's output) or SAMPLE (the iPad's audio comes in as the Brick's input). MIDI runs both ways in either setting. One audio direction at a time is the Brick's hardware limit. OFF gives the port back. Tested on the Brick Pro.
- **USB audio:** a USB sound card or DAC takes over the output while it is plugged in.
- **Brick Pro:** the left stick closes the L2 filter by hand; the right stick plays FX slots 1-4; L3 plays
  the remix, R3 cycles the L2 sweep rate.
- **Updates itself** from this repo's releases, each device fetching its own package.

If you hear crackles, set `HI5_BUFFER=1024` in `launch.sh` in the app folder
(`MUOS/application/HI5`). The logs are written to `log.txt` and `sysinfo.txt` in the same folder.
