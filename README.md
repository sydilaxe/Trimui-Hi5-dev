# HI5

A 5-voice FM glitch beat generator for the TrimUI Brick, Brick Hammer and Brick Pro running
[MustardOS](https://muos.dev), ported from the Miyoo Mini Plus version.

It has four FM percussion voices (SUB, KICK, SNARE, PERC) and a HAT voice, which is a
micro-loop sampler. Each voice is sequenced by three polymetric Euclidean cells: HIT, STUT
(ratchets) and GLCH (variations), or, a voice at a time, as a step sequencer. The rings and
the rest of the screen move with the sound. On top of that are punch-in performance FX, a tempo-synced
resonant filter sweep, a reverb bus, pattern and kit memory, a song chain, a mono + clock-pulse
output for syncing other gear, Wi-Fi tempo sync between units, and USB MIDI clock in and out.

The engine is the Miyoo version's with additions that start switched off (more FM algorithms and
waveforms, the step sequencer): a song from the Miyoo sounds the same, sample for sample, and its
`hi5.sav` loads as it is.

**Latest release:** [v1.1.1](../../releases/tag/v1.1.1) · [all releases](../../releases) · each release has this manual
as a PDF (`HI5-manual.pdf`)

## Install

HI5 is built only for MustardOS. Each release has a package for each device; the Brick Pro's adds
the analog sticks.

| Device | Package |
| --- | --- |
| **Brick**, **Brick Hammer** | `HI5-mustardos-brick.muxapp` |
| **Brick Pro** | `HI5-mustardos-brickpro.muxapp` |

### MustardOS

1. Download the `.muxapp` for your device from the latest [release](../../releases), or from the
   artifacts of the latest run on the Actions tab, or build it (see below).
2. Copy it into the `ARCHIVE` folder at the root of the first SD card (SD1).
3. On the device, open **Applications → Archive Manager** and install it. It lands in
   `MUOS/application/HI5` (on SD2 if you have one, else SD1).
4. Launch **HI5** from **Applications**. Press MENU to quit (hold it for the audio settings).

By hand instead: unzip the `.muxapp` (it is a zip) and copy its `HI5` folder into
`MUOS/application/` on the card. `make install SD=/path/to/card` (add
`DEVICE=brickpro` for the Brick Pro) does the same from a build.

The app reads MustardOS's own controller, so the buttons are as labelled whatever A/B layout
MustardOS is set to. `log.txt` in the app folder names the controller it found.

On the Brick Pro the screen can stay dark after an app opens under MustardOS (it plays, but
nothing shows until the power button sleeps and wakes the device). Once its window is up, HI5
runs `wake_screen.sh`, which does what MustardOS does on waking: the framebuffer blanked and
unblanked, and the saved brightness applied again. `HI5_SCREEN_WAKE=` (empty) in `mux_launch.sh`
turns it off.

The state autosaves to `hi5.sav` in the app folder; songs kept by name are in `songs/`, brought up to date when you save, open another or quit. A song saved on the Miyoo loads as it is: copy its `hi5.sav` into the folder.

### MustardOS's idle

Two minutes without a press, MustardOS dims the screen, drops the processor to its slowest and, with
**Idle Mute** on (its default), mutes the sound; later it can put the device to sleep. Music goes on with
the hands off, so the sound would stop a while after the last press and come back with the next. While
HI5 is open, `mux_launch.sh` asks MustardOS not to: it sets MustardOS's `idle_inhibit` (again every
2 s, as MustardOS's idle watcher clears it when the buttons go quiet) and its `caffeine` flag, and gives both
back when HI5 closes. An empty file named `no_keep_awake` in the app folder leaves MustardOS's idle as
it is.

### Over Wi-Fi

With the TrimUI's SSH server on (on MustardOS, Secure Shell under Web Services), run this on a
computer on the same network:

```sh
curl -fsSL https://raw.githubusercontent.com/sydilaxe/Trimui-Hi5-dev/HEAD/install.sh | bash
```

The script scans the local /24 for an SSH server (a handheld's dropbear first), checks the
installed version against the latest release, and if the release is newer copies it to
MustardOS's application folder. Your song (`hi5.sav`) and samples are
kept. It logs in as `root` (`HI5_USER` changes it). MustardOS says which device it is, so it
picks the Brick or Brick Pro build by itself (`HI5_DEVICE=brickpro` or `brick` overrides it). The address that worked is
saved in `~/.config/hi5-trimui/host`; `HI5_HOST=192.168.1.28` skips the scan. `HI5_FORCE=1`
reinstalls even when the version matches. Quit HI5 on the TrimUI before updating.

### Updating from the TrimUI

HI5 keeps itself up to date. Five seconds after it starts, it asks GitHub for the latest
release, retrying each minute (up to five times) while Wi-Fi comes up. When there's a newer one
it asks **A: update and restart / B: not now**. A downloads the release's package for this
device while the music keeps playing. It checks every file, swaps in the ones that changed and starts
the new version. Your songs and your own samples stay as they are. If anything goes wrong on the
way, nothing is changed. B asks again next time you open the app. `HI5_UPDATE=0` in `launch.sh`
turns the check off. An update replaces `launch.sh`, so set any of its switches again
afterwards.

### Your own hat samples

Put `.wav` files in the app folder's `samples/` (`MUOS/application/HI5/samples/`): 8/16/24/32-bit PCM or 32-bit float, mono or stereo,
any sample rate, up to 3 s each. They load in filename order after the built-in sounds
(CHAT, OHAT, PEDAL, SHAKR, RIDE). Pick them on the SYNTH page under HAT > SAMPLE.

## Controls

These work on every page:

| Button | Action |
| --- | --- |
| L1 / R1 | Previous / next page (on PLAY with a drum held: its timbre) |
| START | Play / stop |
| L2 (hold) | Tempo-synced resonant filter sweep |
| R2, then L2 (hold) | **FILL**: the beat fills in for as long as you hold L2 (see [Fill](#fill)) |
| L2 + START while it plays (L3 on the Brick Pro) | **REMIX**: the beat played another way to the end of the bar; hold it to go on (see [Remix](#remix)) |
| **F1** | **Saves the pattern** to the next open slot (A-X), its mutes with it |
| **F2** | **Saves the sounds** to the next open kit, as you hear them on PLAY too (see [Keeping a sound](#keeping-a-sound)) |
| SELECT | Cycle the L2 sweep rate (1/4, 1/2, 1 bar, 2 bars) |
| R2 + d-pad | Play the punch-in FX in slots 1-4 (up, down, left, right) |
| R2 + X | Tap tempo |
| R2 + L1 / R2 + R1 | **Undo / redo**: the last 32 changes to the song, whichever page they were made on (see [Undo](#undo)) |
| R2 + START | **Record** the sound to the card, and end it (see [Recording](#recording)) |
| MENU (hold), or R2 + SELECT | The audio pop-up, the one every sydilaxe app shares (brickio's): the audio devices, and HI5's own rows for the audio input into the FM voices (see [Audio input into the FM voices](#audio-input-into-the-fm-voices)) |
| Side switch (Brick), HOME (Brick Pro) | Random sounds: every voice's synth parameters (the hat's sample too) set at random. Flip the switch either way, or press HOME. The mix, the patterns and the FX stay; save a result you like to a kit on the SONG page |
| MENU (tap) | Quit |

When a new version is out, a prompt covers the page: A updates and restarts, B (or MENU) says
not now. The sequencer keeps playing, and the rest of the buttons wait until it closes.

The pages are PLAY, which HI5 opens on, PATTERN, MIX, SYNTH, FX and SONG; L1 / R1 go round them. The footer of each page shows its own keys.

- **PATTERN** shows a 5 × 3 grid of cells. Each voice has a HIT, STUT and GLCH cell.
  Use the d-pad to select a cell, A to toggle it, B for fewer hits, Y to re-permute the
  Euclidean rhythm and X to rotate it. The cells react to what you hear: HIT wears the voice's
  waveform, with a ripple from each hit; STUT's pulses are joined into a shape that lights on every
  ratchet; GLCH's petals burst open on a glitch; the mix's spectrum runs behind them. A muted voice
  is still.
  - **Step sequencer** (as in Columbia Street): each voice (lane) is either Euclidean (the default) or a
    step sequencer. **B + START** opens the lane's **SEQUENCER** pop-up: its top row picks EUCLID or STEPS
    (A or left / right). Switched to steps, the lane plays the same beat as before, now as steps to
    set one by one. Down to a row (HIT, STUT, GLCH), left / right pick a step, A sets or clears it, X / Y
    change the row's length (1-32 steps, still polymetric). **R1 taps steps in** while the beat
    plays: each tap sets the step nearest what you hear on the row picked (HIT from the top row).
    **Hold L1** while it plays to erase the steps as they pass (on the row picked, or every row from the
    top one). B or MENU closes it; START still plays and stops, and L2 and R2 + d-pad still play.
  - **Rate**: how fast each drum's lanes go, on the pop-up's RATE row, for EUCLID and STEPS alike: left / right pick **1/2, 1/4,
    1/4T, 1/8, 1/8T, 1/16, 1/16T, 1/32** or **1/64** (T: triplets), A goes back to 1/16, which is where every drum starts. It is
    the drum's HIT, STUT and GLCH together; a row of 16 at 1/8 takes two bars, at 1/32 half a bar. A drum not at 1/16 shows its rate
    inside its HIT ring. Each pattern slot keeps its five drums' rates, so loading another pattern, or the chain, changes them.
  - **COMP** (after Jaffedrone's): a drum listens to another drum's HIT row and keeps out of its way, EUCLID or STEPS. On the pop-up's
    COMP row, left / right pick OFF, AVOID or GAPS, X / Y the drum it listens to (**WITH**), and A is OFF.
    **AVOID** leaves out what would land with one of that drum's hits. **GAPS** moves such a hit to the nearest free step of its own row,
    with its locks, STUT and GLCH, so the drum keeps its number of hits; with no free step left, it is left out.
    It hears the other row as it is set, whatever that drum's own COMP, CHANCE or COND do, so two drums can listen to each
    other. A muted drum, or one with HIT off, isn't heard. The pattern itself never changes: on the page, hits left out are hollow and
    moved ones are drawn where they land. With rows of different lengths or rates that differs each time round.
    Each pattern slot keeps its own. FILL, the remix and PLAY's turns add hits of their own, which can land together again.
  - **Step locks**: SELECT in the pop-up picks what X / Y change on the HIT row: LENGTH, or the HIT step
    picked's own **PITCH** (-24 to +24 semitones), **LEVEL** (100% down to 5%), **CHANCE** (100% down to 5%),
    **ROLL** (as set, none, or a stutter of x2 to x8 whatever the STUT row does) or **COND**, when it
    plays: 1:2 and 2:2 (every other time round the row, the first or the second), 1:3 to 3:3, 1:4 to
    4:4, the **FIRST** time round since START or not. Locking a step sets it; clearing it clears its
    locks. The HIT row shows the values (a mark on a locked step with LENGTH picked). On the HIT row,
    **R2 + A** copies the step's locks, **R2 + X** pastes them on the step picked (tap tempo waits
    there) and **R2 + Y** on every HIT step set.
  - On a step lane's cell (square dots, marked STEP), A opens the pop-up on that row, B spreads one hit
    fewer evenly, Y rolls a new rhythm and X turns the steps round. Back to EUCLID, each cell keeps its
    number of hits, spread evenly again. The pattern slots keep each lane's sequencer, steps and locks.
- **MIX** has a column per voice plus a master column. Left / right picks the column,
  A picks the row and up / down edits it. A voice column has LEVEL, PAN, DRIVE and SEND
  (reverb). The master column has LEVEL, DRIVE, VERB (DIGITAL / SPRING), TIME and TONE.
  Y mutes the voice and X solos it.
- **SYNTH** starts with the eight settings that matter most for each voice: SOUND (twelve ready-made ones; the hat's
  sample), PITCH, BRIGHT, LENGTH, SNAP, GRAINS, KEYS and CHAOS (the hat has START, LOOP and SHINE for SNAP, GRAINS and KEYS). The d-pad
  selects, X / B are + / - (hold them to keep going, faster the longer you hold), Y rolls the dice on the selected
  setting and A plays the voice. **R2 + A / R2 + B** load the voice's next / previous ready-made sound wherever the
  cursor is.
  - **Hold A and press Y** to roll every setting of the drum at once, in any view, the ones on the second screen too. A + Y again
    is another one, R2 + L1 brings back the one before. The other drums and the drum's MOTION stay. Grains and FM.BY come out OFF two times in three.
  - **R2 + Y** goes round three views: these eight, every setting, and [MOTION](#motion). The FM voices have TUNE, RATIO, INDEX, DECAY, SWEEP, FEEDBK, NOISE
    (DRIVE on SUB), STUTTR and GLITCH, then, on a second screen as you go down, ALGO, RATIO2, C.WAVE, M.WAVE, M.DEC, MICRO, CLICK, SNAP, FM.BY, FM.AMT and SCAN (see
    [The FM voices](#the-fm-voices)). The hat has SAMPLE, START, LOOP, PITCH, TONE, DRIFT, RESO and SHINE. In the simple
    view BRIGHT is INDEX, LENGTH is DECAY, GRAINS is MICRO, KEYS is CLICK and CHAOS is GLITCH.
    GRAINS at OFF is no grains, also with a MOTION on it (only a MORPH to a kit that has them brings them in), and with CHAOS at 0 the GLCH row's hits are plain ones.
    The hat's grains are its LOOP: at OFF neither CHAOS nor a MOTION loops it. Putting GRAINS (or LOOP) at OFF, or pressing towards OFF once more, also takes off a CLOUD kept from PLAY.
- **FX** sets up the four R2 slots. Each slot has a type, two parameters and a mix. The
  types are REPEAT, TAPESTOP, REVERSE, CRUSH, GATE, DELAY and GRAIN. The OUT row switches
  between stereo and mono + clock, and sets the clock side, PPQN (1-32) and pulse width.
  X / B change the selected setting (held, they keep going) and Y rolls the dice on it.
- **SONG** has 24 pattern slots (A-X) and 24 kits (synth params + mix balance) side by side, PLAY CHAIN, SONGS and the chain under
  them, then the MIDI and START settings and the Wi-Fi sync panel.
  - The d-pad goes over the patterns and the kits as one grid, round at the sides. Down from the last row is what is under them.
  - On a pattern or a kit: **A** loads it, **X** saves what plays to it, **R2+Y** clears it and **R2+A adds it to the chain**, at
    the end. The pattern loaded wears the sound as its ring, and the drums' dots jump as they hit.
  - **Y on a kit names it**: A on NAME opens the keyboard, START is done, and START again saves. The name shows beside KITS and
    on MOTION's MORPH TO, and is kept with the song.
  - **The default song.** HI5 opens on it until you have a song of your own, and **NEW SONG** (in SONGS) brings it back as it came. It is a
    heavy ambient dub over a sparse breakbeat, in E Lydian, without grains: four patterns, A to D, four bars each on the chain, with kits 4 to 9: the default kits'
    drums rung longer and tuned, far into the spring, PERC in ECHO, and SNARE too every fourth bar. The drums go round in different lengths (PERC in 12, 7, 10
    triplets and 13 steps against 16).
    To start from less, press **B** (the chain off) and load **pattern E**, a plain beat, and **kit 1**.
  - **The three default kits.** A new song has them in kits 1 to 3: **FM-SOFT** (deep and round), **FM-WOOD** (short,
    dry knocks) and **FM-METAL** (hard and ringing). They are plain two-operator FM: GRAINS, LOOP, CHAOS, KEYS, FM.BY, SCAN and the
    modulators are off. Kit 10 (HI5) and pattern F are what HI5 opened on up to 1.0.
    - **Hold A and press X on one to have it back as it came**, whatever you have changed or saved over it (R2 + L1 undoes that).
    - In a song that hasn't got them, the same on an **empty** kit puts the next one there. A kit of your own is never replaced this way.
    - They are far apart, so they show what a [morph](#motion) does: on SYNTH's MOTION view go down to MORPH TO, set to kit 2 in
      a new song, and press **Y** to jump across, or hold **X** to glide.
  - **PLAY CHAIN** (A on it, or **B** anywhere among the patterns and kits) plays the chain, or goes back to repeating the pattern that is on.
  - **The chain** is two rings of up to 16 steps: patterns, and kits. Each goes round **by itself**, so three bars of kits over
    four bars of patterns meet differently each time. With no patterns in it the kits go round over the pattern that is on, and
    with no kits the sounds stay. The two small rings under the kits show both going round.
  - **R2+B opens the chain's pop-up** (or A on the small rings), with the pattern or kit the cursor was on ready to paste:

    | In the pop-up | |
    |---|---|
    | L1 / R1 | The patterns' ring or the kits' |
    | Left / right | The step; the **+** is the next free one |
    | A | Pastes what the line under the ring says, and goes on to the next step |
    | Up / down | Another of those saved at this step (and the one A pastes from then on) |
    | X / Y | How many times it plays, a bar each: 1 to 16. Held, they keep going |
    | R2+Y | Removes the step; those after it move up |
    | R2+A | Plays from this step |
    | START | Plays or stops, as everywhere |
    | B | Closes it |

  - **SONGS** opens the songs kept by name (one press up from A-C, then A). Each has its own patterns, kits, chain, mix and FX.
    What belongs to the device stays as it is: the Wi-Fi sync, MIDI, START and the output.

    | In the SONGS pop-up | |
    |---|---|
    | A | Opens the song, or starts a new one on NEW SONG. **The one you are on is saved first**; without a name it gets one (SONG-1 ...) |
    | X | Saves the one you are on; the first time, it asks for a name |
    | SELECT | Saves a copy under another name, and goes on with the copy |
    | Y | Renames the song under the cursor |
    | R2+Y, twice | Deletes it, for good |
    | L1 / R1 | Nine songs up or down |
    | B | Closes it |

    The sound goes on while a song is opened. They are files in `songs/` in the app folder (`songs/NAME.sav`), to copy off the card or
    to another Brick; an `hi5.sav` from a Miyoo or an older HI5, renamed and put there, opens too. Undo starts again with each song.
  - A pattern or kit comes in on the bar line. The same kit twice running plays on, with what you have changed since; another kit
    takes the place of changes you haven't saved to one.
  - On MIDI or START: up / down or A changes it (see [USB: MIDI clock and audio](#usb-midi-clock-and-audio)); left / right go on.
- **PLAY** is for your hands. A lotus lies on its water, four rings of petals round a core, and each drum has the petals
  of its own place, left to right. The buttons are **left** SUB, **B** KICK, **Y** SNARE, **X** PERC, **A** HAT.
  Struck, they open. They go between pools of colour running into each other and the drum's own waveforms, slowly by
  themselves; play or hold a drum and its waveform comes out, let it ring and the colour runs back.
  - **The flower has two pictures.** With `sketch.art` beside the app it is drawn the way a sketchbook is: what a drum's petals look like
    follows its sound and its beat, a plain beat has a few plain petals, a busy one brings drawings, paper and paint into some of them, and
    when you stop it dissolves. **FLOWER** on the audio pop-up (hold MENU) goes between that, the same without its blue line, and the lotus.
    Without the file there is only the lotus.
  - **Tap** a drum to play it. **Hold** it and it rolls in time, faster from the second beat, going from a valve's warmth
    to a 12 bit memory's steps the longer you hold.
  - **Hold two** and they play into each other: each one's sound bends the other's FM, each one's grains open and shut the
    other's and set off its own, deeper the longer you hold. A current runs between them, and they take on each other's
    shape and colour. With three or more, each plays into the next one round.
  - **Up, right and down are three pads. Hold one, and that is all it takes.** **SELECT** goes on to the next three; the names are on
    the screen, and a pad not open yet says at which level it will be. The dots under SELECT are the sets.

    | Pads | Up | Right | Down |
    |---|---|---|---|
    | Tone | **BEND** a tone that warps while the note stays put | **DUST** grains | **HOLLOW** a ring modulated shell |
    | Effects | **ECHO** again a dotted 8th apart, darker and more folded each time | **CLOUD** (level 3) grains of what was just played, scattered after it | **BACK** (6) each beat backwards in the next one, swelling into it |
    | Time | **APART** (4) every drum goes round in a length of its own: 16, 16, 12, 10 and 7 steps | **RUSH** (8) the bar starts slowly and hurries to its end | **ANSWER** (10) SUB and KICK have half the bar, the others answer with their rhythm |
    | Strip | **BARE** (2) bar by bar down to the beat's bones; what is left rings longer | **FALL** (3) one rhythm falls from drum to drum, another each bar | **PAIRS** (4) two drums at a time, dry, another two each bar |
    | Shape | **GAPS** (5) inside out: each drum plays where it was still | **HALF** (6) half as fast, long and open | **CLOSE** (7) the bar's opening over and over, shorter and tighter, then the whole bar again |
    | Space | **TOLL** (9) one hit a bar from each drum, left to ring | **ALONE** (11) only the drums you hold are left | **SPILL** (13) hits and stutters pour in, more each step |

    Tone and Effects are on the drums you hold, or on all of them with none held. The others turn the whole beat, its sound and the flower
    with it, and you can go on playing drums over them.
  - With no drum held BEND also plays each bar's half backwards, DUST loops the beat in uneven lengths, and HOLLOW has the drums trade
    rhythms. Held with a drum, they change its roll: from level 8 BEND closes it in like a dropped ball, from 10 DUST has it in threes, from
    12 HOLLOW puts it between the beats. (Two of the three together still fuse into a sound of their own, and open some of the pads above
    without SELECT, as before.)
  - **Level up**: a drum played in time fills with light, and full, it opens and takes on one of twelve timbres. In each
    the FM core and its grains work on one another, and an effect goes with them; its section and its button take the
    timbre's shape. As it is found, rings in that
    shape go out through the flower and all of it turns into the shape for a moment. Found again it goes deeper, three times at
    most: its symbol gets a heart, then a larger one. The timbres have no names, only their symbols: those you have are at
    the top right, in the colour of the drum that has one on, the secret pairs under them. **Hold SELECT** to go between your timbres and the plain drums.
    **A timbre sounds while you play or hold its drum.** What the beat plays by itself keeps the sounds you set on SYNTH.

    | Symbol | The core and the grains | With it |
    |---|---|---|
    | star | the modulator says when a glass bar is struck again | thin glass resonances |
    | plate | each grain feeds the core back into itself: a rasp that ends as a tone | folding |
    | three lobes | a grain for every cycle: they are the note, the core a vowel in them | slow phaser |
    | teeth | the modulator hurries the keys, each key knocks the modulator on | close double echo |
    | wedge | the growl opens as each grain dies away | a low-pass the grains push shut |
    | five points | grains get shorter and hotter until the carrier arcs over | loose contact |
    | dotted ring | the core weighs every speck of a fine dust | smear |
    | long round | every other grain runs backwards, core and all | unsteady tape |
    | six sides | three grains in turn, the modulator at another ratio in each | a comb that opens |
    | four pieces | the modulator cuts holes in the grains | ring modulation |
    | broken edge | noise and the core share out how long and how rough a grain is | fewer bits as it ends |
    | curtain | each grain draws a resonance open | a dark glow behind |

    On HAT the grain is the sample's loop, and an FM pair plays over it.
  - **Choose**: hold a drum and **L1 / R1** go through the timbres you have found, and none. With two held, L1 is the left
    one's and R1 the right one's. A drum you have set keeps your choice: what it finds then goes into the collection.
  - **Secret pairs**: every timbre belongs with two others, twelve pairs in all. Hold a drum, and if another wears what belongs with
    it, slow ripples stir there. Hold both a little over a second and they lock: one shape, one colour, and a third sound
    between them that neither has alone. The first time is a level up. Which they are is for you to find.
    Keep a pair locked for two bars and it **turns over**: the two change places inside the third sound. BEND, DUST and
    HOLLOW work on it too: driven round, in grains, or only its shell.
  - **Call and answer** (**R2 + A**): the beat draws back and the lotus plays a short phrase over a bar; the next bar is yours to
    play it back. Answered, it grows by a hit, up to six, and then a new one begins. If not, it is simply played again, and
    rings of light show where its hits fall. A hit that stutters is answered with one tap. There is no score and nothing to lose. R2 + A again, a
    page away, or three bars left alone, and it is the beat as it was.
  - **PLAY lies on top of the song.** Patterns, kits, chains and MORPH go on under it, and a timbre only fills in what the drum's own
    sound leaves off: its algorithm, waves, grains and keys stay where they are set, so a kit change is heard through it.
  - Let go and the beat is as it was: the song is never changed, and an effect is gone within about a second. The only way PLAY gets into
    your patterns and kits is **F1** and **F2** (see [Keeping a sound](#keeping-a-sound)). The level, the timbres and the pairs are kept in `hi5.sav.play`.
  - **MIDI**: notes and pads play the drums here as the buttons do, held ones roll (docs/MIDI.md).

### Keeping a sound

**F1** saves the pattern to the next open slot and **F2** the sounds to the next open kit, from any page, without touching what plays. The
screen says which one it was. On PLAY, F1 keeps the beat **as you hear it**: hold a pad that turns it, or a drum that rolls, and press F1. It is
set out as steps, a bar or two of it as it stands at that moment, for you to change like any others. When all 24 are full it says it can't save, and nothing is written over. R2 + L1 takes back one you didn't mean.

When PLAY takes a drum somewhere you like, press **F2** while you still hold it: the kit gets all the sounds there are, and that drum as you hear
it: its timbre, the pad you hold (BEND, ECHO...), and how deep the hold has gone. With no drum held it is all five. The beat itself stays
as it was: load the kit on SONG to hear it there.

- It is a kit like any other: name it on SONG (Y), put it in the chain, or MORPH to it. The third sound of a secret pair and the rolls aren't part of it.
- On SYNTH a kept timbre shows as its symbol over the drum, and its settings are the drum's own there: GRAINS, KEYS and the rest are yours to
  change. **GRAINS at OFF takes the timbre off** (LOOP at OFF for the hat), and so do another SOUND or **A held + X**.
- A kept ECHO, CLOUD or BACK shows as one, two or three rings at the left of the drum's name. SYNTH's bottom line says it is there, and
  **A held + X** takes it off. CLOUD is grains, so GRAINS at OFF takes it off too.

### Sounds of your own

On SYNTH, any view: **hold A and press START** to keep the drum's sound by name: A on NAME opens the keyboard, START is done, and
START again saves. It keeps all that the SYNTH page has for the drum, its modulators too, in 16 places for each drum, the hat as
well. **R2 + A / B** go round them after the ready-made ones. Save under the same name to save over it; **hold A and press SELECT**
deletes the one that is on (R2 + L1 brings it back). They are kept with the song, whatever pattern or kit is loaded.

### The FM voices

Each FM voice starts as two operators, a modulator into a carrier. Eleven more settings widen it, and with all of
them as they start the voice is exactly the original:

| Setting | Does |
| --- | --- |
| ALGO | How the operators are wired: **2-OP** (the original); **STACK** a second modulator into the first; **TWIN** two modulators side by side; **PAIR** one modulator into two carriers (hollow, beating); **RING** ring modulation; **LOOP** three operators feeding each other round (growls); **METAL** four carriers spread apart (dense, clangorous); **S+H** a random value, held, as a modulator (grit, air); **GLASS** partials spaced as a struck glass bar's, the higher ones gone first; **RESO** a digital resonance ringing over a deep fundamental, swept down by INDEX and M.DEC |
| RATIO2 | The second modulator's or carrier's ratio, 0.25 to 14.2 (how fast S+H changes). 2-OP doesn't use it |
| C.WAVE, M.WAVE | The carriers' and the modulators' waveform: SINE, HALF, RECT, PULSE, DOUBL, TRI, SAW, SQUAR |
| M.DEC | How long the brightness lasts against the voice: -50 a click, +50 bright to the end |
| MICRO | Breaks the hit into a string of grains, x2 to x64 to a 16th. The FM core makes each one: its operators, where they stand as a grain starts, set how bright it is and its ratios. The voice's GLITCH pulls them off the grid by simple ratios, leaves some out and moves others to notes in tune with it; at 0 they are even. SUB's low end carries on whole under them |
| CLICK | A typewriter's key on the hit and on every grain, with its softer fall back |
| SNAP | The attack: a burst of brightness and pitch over the hit's first 6 ms. The body after it stays as it was |
| FM.BY, FM.AMT | Another drum's sound, or the audio **INPUT**, as one more operator on this one, and how far. Two drums only change each other where they ring together. A muted drum still does it, so it can be there for that alone; a drum by itself is feedback. INPUT is the pop-up's IN CH pair after its GAIN (see [Audio input into the FM voices](#audio-input-into-the-fm-voices)), beside whatever INPUT TO does; with nothing plugged in it is silent, and dice and random sounds never choose it |
| SCAN | With MICRO on, cuts the grains from the voice's own hit instead of making each anew, and sets how fast they go through it: 1 holds the attack, 50 stretches the hit to twice its length, 100 keeps up with it. GLITCH turns some round and shifts their pitch. (On the PLAY page a drum wearing a timbre has the timbre's grains) |

The ready-made sounds:

| Voice | Sounds |
| --- | --- |
| SUB (sub bass, deep and whole) | HI5 SUB, TANTALOW, PULSTONE, VOLTMASS, UNDERTIK, BITDEEP, GRAVION, OHMDRIFT |
| KICK (punchy, then skipping) | HI5 KICK, KNOCKGLASS, PRESSURN, DENTIK, CORELET, SKIPMASS, PLINTHIC, FRACTHUD |
| SNARE (typewriter keys) | HI5 SNARE, TYPOLITE, KLAKTAL, PRISMASH, CRINKLITE, VITRASP, ERRATIK, ANODUST |
| PERC (melodic bells) | HI5 PERC, GLASSEL, TANTALINE, TIKKLASS, DROPLINK, CHIMERAL, ORBITINE, QUASIMET |

Four more in each use SNAP, FM.BY and SCAN, and bring [modulators](#motion) of their own. Modulators you have set yourself
stay, and the sound then comes without its own.

| Voice | Sounds that move |
| --- | --- |
| SUB | DUKTIDE (ducks under the kick), KNELLOW (bent by the kick), WARPLODE, SCANDEEP |
| KICK | SNAPCORE, CLASHMASS (bent by the snare), STEPFORGE, GRANITHUD |
| SNARE | ROLLMETAL, RIVETIX (bent by the kick), TINSTRIKE, SHARDEN |
| PERC | SHIFTBELL, CROSSTINE (bent by the snare), TILTGONG, FROZINE |

HI5 SUB, KICK, SNARE and PERC, and OHMDRIFT, PRESSURN, PRISMASH and GLASSEL, are the original engine's pure
two-operator FM, with everything above off. The kits keep these settings, and random sounds roll them too.

### MOTION

The SYNTH page's third view (**R2 + Y** twice): two **modulators** for each voice, and a **morph** into another kit.

| Row | Does |
| --- | --- |
| **MOTION** | The voice's switch, at the top: X on, B off, Y the other way. **OFF** and nothing on this page is heard on the voice, the morph neither: it sounds as with no motion at all, from its next hit on. Its settings stay, in grey, for when it is on again. On with nothing set yet, it starts by moving LEVEL |
| MOVE | What the modulator moves: LEVEL, PAN, SEND (reverb), MORPH, or any of the voice's settings. NONE leaves this one of the two out |
| WAVE | The waveform it moves in, drawn beside it; X / B change it: SINE, TRIANGLE, RISE, FALL, SQUARE; **RANDOM** (a new value each time round), **DRIFT** (a slow wander), **PATTERN** (eight values that loop); or **BY** a drum: how loud it is. Y rolls RANDOM, DRIFT and PATTERN new numbers |
| RATE | 4 bars to 1/32 on the beat, with 11/16, 7/16 and 5/16 to run across the bar, then 0.1 to 25 Hz. BY a drum it is FADE, how slowly it lets go |
| DEPTH | How far, -100 to +100 % of the setting's range (TUNE and PITCH: two octaves). Y turns it round |

**TUNE** (the hat's PITCH), **INDEX**, **LEVEL** and **SEND** go on moving while the sound rings. Everything else is taken
as a hit is struck, so choices such as ALGO, the waveforms and the hat's SAMPLE can change from hit to hit.
The beat's rates follow the song's place, so a pattern plays the same each time. The settings themselves are never
changed.

Some to try: SUB's LEVEL, BY KICK, at -70 (the bass ducks under the kick, a muted kick too); SUB's INDEX on a SINE at
1/8; PERC's TUNE on a PATTERN; SNARE's RATIO2 at RANDOM, 1/16; the hat's SAMPLE at RANDOM.

**MORPH TO**, at the bottom, blends the sounds and the mix into a saved kit: A chooses it, X / B go further in or back, Y
goes straight across. Numbers glide, choices change half way. A voice's modulator can move its own MORPH, and a
keyboard's modulation wheel (CC 1) moves everyone's. The modulators and the switches are kept in the kits, and all of it in the song.
Another ready-made sound leaves a voice's switch as it is, and says so when that keeps its motion off.

### Fill

Hold **R2**, then **L2**, on any page: the beat plays a fill made of itself until you let go of L2. Every step with a CHANCE or
a COND plays, hits stutter now and then and all of them in the bar's last beat, and from the middle of the bar each drum answers its own
rhythm three steps behind, softer. SUB keeps to its own hits. Nothing in the song changes. You can let go of R2 once it is on, and
R2 + d-pad plays the punch-in FX over it. (L2 first is the sweep, as before.) Over MIDI it is CC 69, a pad or a pedal.

### Remix

Press **L3** on the Brick Pro, or hold **L2** and press **START** while the beat plays: from the next step to the end of the bar the
pattern is played another way (pressed in the bar's last beat, through the next bar as well). Hold the button and it goes on, another
way each bar, until the bar you let go in ends. Press again while it plays to call it off. The part of the bar it plays is lit under the
header, and its name shows at the bottom right:

- **CUT UP**: the bar's 8ths in another order, a stutter here and there.
- **GHOSTS**: soft hits round the snare's own, and a roll into the bar line.
- **HALF**: the bar's first half over the whole of it; the hat goes on as it was.
- **ECHOES**: snare and perc come again after three steps and after six, softer; the hat plays only between the beats.
- **TRADE**: kick and snare swap rhythms, and so do perc and hat.
- **BACKWARDS**: the bar's steps from the last to the first.

It is never the same one twice running, and nothing in the song changes. FILL ends it. Over MIDI it is CC 68. (With L2 + START the sweep
opens again, so you hear the remix. L2 held with L3 gives you both.)

### Undo

**R2 + L1** takes back the last change to the song and **R2 + R1** makes it again, 32 deep: settings, dice, random sounds,
ready-made sounds, steps, the mix, the FX, and loading, saving or clearing a pattern slot or a kit. MIDI control changes count
too. A setting held or tapped along is one change; each roll of the dice is one of its own. The message names the page
the change was made on. What the song does by itself stays (the chain's next pattern, a sync leader's tempo). The list
starts empty each time HI5 is opened. The audio pop-up's settings are not in it.

### Recording

**R2 + START** records what you hear in the mix to `rec/HI5_001.wav` and on, in HI5's folder: 16-bit stereo, nothing
ever written over. Stopped, it starts the song and records from its first step. Playing, it waits for the next bar line (the red
light by the tempo blinks), so a recording drops onto a DAW's grid. **R2 + START** again ends it. STOP doesn't, so the
tails are kept. It can go on for hours, about 11 MB a minute. If the battery or the card gives out, what was written until
a few seconds before still plays. An update leaves the folder alone.

For **a file for each drum** as well, set **RECORD** to MIX + EACH DRUM on the audio pop-up (hold MENU), under HI5. Beside
the mix, `HI5_001.wav`, come `HI5_001_SUB.wav`, `_KICK`, `_SNARE`, `_PERC`, `_HAT` and `_REVERB`: mono, begun on the same frame and as
long, so they line up in a DAW. Each has its drum's level, drive and MUTE, and the reverb is apart. PAN, the L2 sweep, the
punch-in FX and the master's drive are in the mix only. All together it is about 45 MB a minute. (In MONO + CLOCK with
the clock on an output of its own, REVERB's file has the clock.) HI5 remembers the choice.

## Brick Pro: the sticks

The Brick Pro build adds the two analog sticks, for playing live. They spring back when let
go, and nothing they do is saved.

| Stick | Does |
| --- | --- |
| left, down / up | Plays the filter by hand: pulled down a low-pass (the further, the darker), pushed up a high-pass (the further, the thinner). Let go, it opens again. L2 held wins |
| right, up / down / left / right | Plays FX slot 1 / 2 / 3 / 4, as R2 + the d-pad |
| on PLAY: left | Up and to the sides: holds the drum it points at, SUB at the left to HAT at the right |
| on PLAY: right | The pads: up, right and (left) X's. In the first set also down, SPARK (keys and clicks), and between two of them both, fused |
| L3 (click) | The [remix](#remix); hold it to go on. Tap tempo is R2 + X |
| R3 (click) | The next L2 sweep rate, as SELECT |
| HOME (on the left, under the volume keys) | Random sounds, as the Brick's side switch |

R2 + the d-pad wins over the right stick while both are held.

### The Brick Pro's lights

While HI5 runs on the Brick Pro it drives the lights one by one:

| Lights | Show |
| --- | --- |
| left stick's ring | The filter's position: the top for the high-pass (amber), the bottom for the low-pass (blue), brighter the further it goes. L2's sweep shows there too |
| right stick's ring | Points where the right stick is pushed, in the colour of the FX it plays (REPEAT orange, TAPESTOP red, REVERSE violet, CRUSH amber, GATE green, DELAY blue, GRAIN pink) |
| top bar | A stereo level meter of the output, from the centre out: the left channel to the left, the right to the right, green rising to amber and red near full scale |
| under L1, L2, R1, R2 | The beat while playing: a flash each quarter note, orange on the bar's first |
| F1, F2 | Dark (the buttons save the pattern and the sounds) |

When HI5 closes, the lights go back to how they were (colours, effects, brightness). Settings
in `launch.sh`: `HI5_LEDS=0` leaves the lights alone, `HI5_LED_BAR=0` keeps the top bar dark,
`HI5_LED_BRIGHTNESS=1..60` (60 by default).

## Linking Bricks over USB

Several Bricks can play in time with one, by cable, with no MIDI interface between them: the
**leader** has a USB hub in its **top** port, and each **follower** plugs its **bottom** (charging)
port into the same hub, with a data cable. The wiring decides who leads, and any number of Bricks
can follow one (up to eight MIDI devices and Bricks on the leader together). Use a **powered hub**:
each follower charges from it. The link is the same in Columbia Street, HI5, Jaffedrone and
RadioScan, so a Brick running one can lead Bricks running the others.

Nothing to set up: when HI5 starts it offers its bottom port as a "TrimUI clock link" (TrimUI's
kernel has no USB MIDI gadget, so the link is the apps' own), and a leader finds the Bricks on its
hub within a second and sends them its clock with START and STOP, as to MIDI gear, plus where its
sound is about 50 times a second. Each follower moves its own sound onto that, measured by its
audio clock, so they sound together within a tenth of a millisecond, at any tempo up to 250 BPM. A
follower plugged in mid-song comes in at the leader's place. The leader can still use USB audio and
MIDI gear on the same hub, and its sound is what the followers line up with, through whichever
output it plays. A leader that itself follows a drum machine's MIDI clock passes it on, so the
whole chain follows the drum machine.

On the SONG page the MIDI setting's label reads LINK while Bricks are linked; its value is blue
while following and green while sending. Set START to IGNORE on a follower to start and stop it
yourself: it keeps the leader's tempo and lines up with its bar as soon as it plays.
`HI5_LINK=0` in `launch.sh` leaves the bottom port alone.

## USB: MIDI clock and audio

The Brick has two USB-C ports: the top one is the USB host port, the bottom one charges. Plug
class-compliant MIDI and audio devices into the **top** port, directly with a USB-C cable or
through a hub. They are found as they are plugged in, and a message names each one. The port
gives about 500 mA, so a device that draws more needs a powered hub.

MIDI and audio work at the same time, from one interface that does both or from separate devices
on a hub. Both go through brickio: its MIDI reader opens every port of every device (each cable of a
multi-port interface) and stamps each message as it arrives, from a real-time thread, and its musical
clock times the clock both ways and the link between Bricks.

- **MIDI on the SONG page:** picks which way the clock goes. **AUTO** (the default) sends it, and
  follows a clock that comes in instead; **SEND** always sends it and ignores one coming in;
  **FOLLOW** only follows; **OFF** neither (CCs still come in). Its value is blue while following a
  clock and green while sending one, dim with no MIDI plugged in.
- **START on the SONG page:** FOLLOW (the default) starts, stops and places the sequencer with the
  clock's START, STOP, CONTINUE and song position; **IGNORE** follows the clock's tempo only, so you
  start and stop it yourself (from a linked Brick it still lines up with the leader's bar).
- **MIDI clock out:** while the sequencer plays and no clock is coming in (AUTO), or always (SEND),
  HI5 sends clock (24 a quarter note), START and STOP to every MIDI port. The clock is timed to the
  sound as it is heard (the audio clock, through whichever output plays it), so a drum machine or
  synth lands on the beat.
- **MIDI clock in** (AUTO or FOLLOW): the tempo follows it (a straight line through the last four
  beats of ticks, so USB's jitter averages out: within a few tenths of a millisecond at 250 BPM),
  and its phase is held by trimming the playback speed, as Wi-Fi sync does. START plays from the
  first step, CONTINUE and song position pick up where they say, STOP stops.
- **Settings by MIDI CC:** the important voice, mixer, pattern and play settings each have a CC, on
  any channel: CC 1 morphs into MOTION's kit, CC 2 chooses the voice, 14-24 its params (31, 118, 119, 3, 9 and 80-83 the FM voices' others), 25-30 its level, pan, drive, send, mute and
  solo, 85-90 the tempo and bus, 102-113 its HIT, STUT and GLITCH cells, 114-115 the pattern slot and
  the kit, 116-117 the pop-up's INPUT TO and DEPTH. [docs/MIDI.md](docs/MIDI.md) is the full MIDI implementation chart.
- **Program change:** 1-8 load the pattern slots A-H, 9-32 the kits 1-24 and 33-48 the pattern slots I-X, on any channel, so a sequencer or a foot
  controller can switch them. (Some gear counts programs from 0: its 0 is 1 here.)
- **Notes play the voices**, on any channel, by the General MIDI drum map: 35 SUB, 36 KICK, 38 and 40
  SNARE, 37 and 39 PERC, 42, 44 and 46 HAT, at their velocity. A pad controller or a sequencer's drum
  track plays HI5 alongside its own patterns.
- **Audio:** a USB sound card or DAC takes the output while it is plugged in, and the speaker and
  headphones take it back when it is unplugged. An interface with an input feeds it into the FM
  voices (below).

Settings in `launch.sh` in the app folder, before `./hi5`: `HI5_MIDI=0` turns MIDI off (and the link),
`HI5_MIDI_CLOCK=0` never sends clock, `HI5_MIDI_FOLLOW=0` never follows it, whatever the SONG
page says; `HI5_MIDI_PROGRAM=0` ignores program changes; `HI5_LINK=0` leaves the bottom port alone. `HI5_AUDIO=internal`
keeps the speaker; `HI5_AUDIO=<name>` picks a device by name (`log.txt` lists what was opened).

## Audio input into the FM voices

The quick way, a drum at a time: on SYNTH, set **FM.BY** to INPUT and turn up **FM.AMT** (see
[The FM voices](#the-fm-voices)). The pop-up below picks the interface and its GAIN, and has more targets.

HI5's sound goes through [brickio](https://github.com/sydilaxe/Brickio-dev) (in `lib/brickio`), the
sydilaxe apps' shared USB audio: a USB interface is opened straight through ALSA, from a real-time
thread, in float, and its **input** is a signal into the FM engine. Plug in an interface with an
input (or one for the output and another for the input, on a hub), feed it a synth, a drum loop, a
voice, and it modulates the drums as they play.

**Hold MENU** (or press **R2 + SELECT**), on any page, to open the audio pop-up over it: brickio's,
the same in every sydilaxe app, with HI5's own rows in the middle, all on one page. The music
keeps playing, and START still starts and stops it. Up / down picks a row, left / right (or Y / X)
changes it, A presses it, and B, MENU or R2 + SELECT again closes it. The line under the rows says
how it runs: OK, or CHECK after a dropout, the delay and the rate. **MORE**, the last row (one press up from the top), opens
the settings made once and left, with the path, the hardware's format and the underruns; B goes back.

| Row | Does |
| --- | --- |
| OUTPUT, INPUT | The device each way: AUTO (a USB interface first, the speaker without one), or one by name. Kept in `audio.txt` across restarts and hot-plugs |
| OUT CH, IN CH | The channel pair of a multichannel interface (1-2, 3-4 ...): the mix goes out on OUT CH, and with every voice in the main mix the input comes from IN CH |
| CLOCK | For an interface with more than one clock source: see below |
| BUFFER | AUTO (from 64 frames, growing if the interface can't keep up, remembered for it) or 32-2048 frames, with the delay it makes |
| SUB, KICK, SNARE, PERC | With a voice or the reverb on an output of its own, in place of the three rows below: what modulates each FM voice, its own target and depth, as **[IN 1-2] > CARRIER 40**. Left / right change the part in brackets, and A goes to the next one. The source is OFF; an input's mono channel (IN 1 to IN 8) or pair (IN 1-2 to IN 7-8, its two sides mixed); or another voice (FM FROM SUB, KICK, SNARE or PERC: that voice's sound, before its fader, so a muted voice can still be a modulator). A on OFF starts with IN 1-2. An input the interface hasn't says NOT HERE and is silent (a pair with only its first channel there takes that one) |
| INPUT TO | With every voice in the main mix: where the input goes: OFF, ALL FM (SUB, KICK, SNARE and PERC) or one of them. A toggles OFF / ALL FM. The hat is a sampler, not FM, and never takes it |
| MODULATES | With every voice in the main mix: what it modulates in each voice it reaches (otherwise each voice's row has its own): **CARRIER** the carrier's phase, beside the voice's own modulator (the input's spectrum stamped on the hit); **MODULATOR** the modulator's phase, so it comes through the voice's INDEX; **INDEX** the FM index, opened by the input's level (louder input, brighter, more metallic hits); **PITCH** the carrier's frequency, swung with the input (deep enough, through zero); **RATIO** the modulator's ratio, opened by the input's level towards the next harmonic step (louder, more inharmonic and bell-like); **FEEDBACK** the modulator's self-feedback, opened by the input's level (from a pure tone to FM grit) |
| DEPTH | With every voice in the main mix: how much, 0-100, in steps of 5 |
| INPUT GAIN | The input's trim, -24 to +24 dB, with its level beside it (peak dB, CLIP past full scale) |
| ROUTING | brickio's routing page, the same page as in TrimFX and RadioScan. Left / right step its presets; A opens the page (see [Routing](#routing)). Kept in `routing.txt` (your setup, not the song) |
| FLOWER | PLAY's picture: SKETCH, SKETCH without its blue line, or LOTUS; beside it, what a frame of it takes to draw. Not shown while a drum has an output of its own |
| RECORD | What **R2 + START** records: MIX, or MIX + EACH DRUM (see [Recording](#recording)) |
| MORE | A opens the page with the rows below; B goes back |
| LATENCY | A: the true round trip, measured with a cable from the output to the input |
| AUDIO MODE, DRIVER, WI-FI | brickio's: the processor at full speed for the audio, the newer USB audio driver or the built-in one (both from the next start), Wi-Fi on or off. See [its README](https://github.com/sydilaxe/Brickio-dev) |
| OUTPUT 2 to 4, INPUT 2 to 4, USB MIDI, IPAD USB | Shown when they apply: see below |

<!-- brickio popup-rows: this text is brickio's (docs/popup-rows.md), the same in every app; change it there -->
**OUTPUT 2 to 4, INPUT 2 to 4, CLOCK, USB MIDI, IPAD USB and BRICK AUDIO** are rows of the audio pop-up that show only when
they apply, all but CLOCK on the page its **MORE** row opens (A; B goes back):

- **OUTPUT 2**, **OUTPUT 3** and **OUTPUT 4**, in the apps with a ROUTING page: up to three more USB interfaces joined to
  the first as one device, like an aggregate device on a Mac. Put them all on a powered USB hub in the top port and
  choose the second here; the row for the next one then shows. The first is outputs 1-2 (or as many as it has), and each
  of the others the ones after: its row says which, such as **OUT 3-4**. Four stereo ones are outputs 1 to 8. ROUTING
  then sends each part to any of them.
  - They are kept in time with each other, which makes the sound a little later (LATENCY on the same page counts it).
  - With one unplugged its parts go into the main mix until it's plugged in again. The others keep their outputs.
  - Several of the same interface work. If two or more are pulled out and put back they may change places: choose them
    again.
  - If the hub has no room for them all, the last ones play in 16 bits, and one that still doesn't fit says **not
    playing**.
  - Not yet tried on a Brick.

- **INPUT 2**, **INPUT 3** and **INPUT 4**, in the apps with a ROUTING page that take an input: the same for inputs. The
  first interface is inputs 1-2 (or as many as it has), and each of the others the ones after, such as **IN 3-4**.
  IN CH and the app's own input settings then have them all.
  - Set the interfaces to the same sample rate. One that can't run at the app's is converted.
  - One unplugged is silent until it's plugged in again. The others keep their inputs.
  - Inputs and outputs are chosen apart, so one interface can be both. Both ways on several at once may be more than one
    hub can carry.
  - Not yet tried on a Brick.

- **CLOCK**, for an interface with more than one clock source, such as the MCHStreamer: INTERNAL (its own) or ADAT
  (the clock on its ADAT input). **CLOCK ... NOT LOCKED** comes up when the chosen one has no signal: with ADAT, the
  device at the other end of the optical cable must be on and sending.
- **USB MIDI**, when the output is an interface with MIDI of its own: OFF leaves that interface's MIDI alone, notes and
  clock both ways. It is for one whose MIDI makes the sound stall, such as the bluebox. Other MIDI devices keep working.
- **IPAD USB** joins an iPad to the Brick's **bottom** USB-C port, with nothing to install on the iPad:
  - **RECORD**: the iPad records the app. Choose the Brick as the input in AUM, GarageBand or another audio app. The
    app plays on through its own output too.
  - **RECORD 4 CH** and **RECORD 8 CH**, in the apps with a ROUTING page: the iPad records outputs 1-4 or 1-8, each on
    its own, as ROUTING sends them, even with a stereo interface. That one plays outputs 1-2 only: a part sent to 3-4
    is heard there only if ROUTING keeps it in the mix.
  - **SAMPLE**: what the iPad plays is the app's input, in place of the interface's. Choose the Brick as the iPad's
    output.
  - **SAMPLE 4 CH** and **SAMPLE 8 CH**, in the apps with a ROUTING page: the iPad's channels are inputs 1-4 or 1-8,
    each one for ROUTING to pick, in place of the interface's inputs of those numbers. In AUM, send tracks to the
    Brick's outputs 1-2, 3-4 and so on.
  - MIDI goes both ways in either. Sound goes one way at a time, which is the port's limit.
  - The row says **plug in the iPad** until the iPad is there, then **iPad connected**. It is OFF each time the app
    starts. The clock link between Bricks uses the same port, so an app that has one stops following over it until
    this is OFF again.
  - Tried on a Brick Pro; not yet on a Brick or Brick Hammer.
- **BRICK AUDIO** plays one Brick into another, over the cable of the clock link: a powered USB hub in the **top** port
  of the Brick that sends, and the **bottom** port of the Brick that listens in that hub.
  - **SEND**: the app's output goes to every Brick listening. The app plays on through its own output too.
  - **LISTEN**: the other Brick's sound is the app's input, in place of the interface's.
  - The row says **link a Brick** until the other one is there, then the name of its app. Both need the same sample
    rate; the row says so when they differ, and nothing is played until they agree.
  - It is OFF each time the app starts. LISTEN and IPAD USB use the same port: turning one on turns the other off.
  - Not yet tried on two Bricks.

OUTPUT 2 to 4 and INPUT 2 to 4 are kept in `audio.txt` (`out2=<vendor:product>`, `in2=` and so on), and CLOCK and USB MIDI there for each interface:
`clock@<vendor:product>=internal` or `=adat`, and `midi@<vendor:product>=off`.
<!-- end brickio popup-rows -->

The input modulates the drums only while they sound: each hit takes on the input as it is at that
moment, and between hits nothing of it is heard. INPUT TO, MODULATES, DEPTH, INPUT GAIN and each voice's row are
saved with the song (`hi5.sav`); a song saved before has the input OFF and every voice's IN off. The routing is
your setup's, in `routing.txt`. INPUT TO and DEPTH also have MIDI CCs (116, 117); they do nothing while a voice is on
an output of its own. Voice-to-voice FM needs no interface: on the speaker, choose STEMS for the voices' own
rows (the sound out stays the mix).

### Routing

A on the pop-up's ROUTING row closes the pop-up and opens the routing page. Up / down choose a row, left / right
(or Y / X, A) change it, B closes it, and MENU opens the pop-up over it. Its lanes are SUB, KICK, SNARE, PERC, HAT
and REVERB (the reverb's return; in MONO + CLOCK mode, the clock pulses instead, and the mix then stays stereo).
Each lane has an **OUT**: the main mix only, a pair or one channel. On an output of its own, **IN MAIN MIX** chooses
whether it stays in the mix too (YES) or leaves it, for mixing outside. The presets:

| Preset | Out |
| --- | --- |
| MIX ONLY (the default) | The mix on the OUT CH pair and the input from the IN CH pair, as before |
| STEMS | The mix on OUT CH; 3-7 SUB, KICK, SNARE, PERC and HAT, each alone in mono; 8 the reverb (or the clock); each in the mix too |
| STEMS ONLY | As STEMS, but each one on its own output leaves the mix |
| TWO OUTS | For two stereo interfaces: SUB and KICK in the mix on 1-2; SNARE, PERC, HAT and the reverb together on 3-4 and out of the mix |
| FOUR OUTS | For four: SUB and KICK in the mix on 1-2; SNARE on 3-4, PERC and HAT on 5-6 and the reverb on 7-8, each out of the mix |

**Up to four interfaces at once**, for a dub mix with a player, an effect unit or a mixer channel on each: put them all on
a powered USB hub in the top port and choose the second on the pop-up (hold MENU, MORE, **OUTPUT 2**), then the third and
fourth on the rows that show below it. The first interface is outputs 1-2, the second 3-4, the third 5-6 and the fourth
7-8. Step ROUTING to TWO OUTS or FOUR OUTS, or send each lane where you want it on the page. With three interfaces, FOUR
OUTS plays the reverb in the mix. Not yet tried on a Brick.

**Up to four interfaces' inputs at once**: choose the others on **INPUT 2**, **INPUT 3** and **INPUT 4** (MORE again). The
first interface is inputs 1-2, the second 3-4 and so on. With a voice on an output of its own, as in TWO OUTS and FOUR OUTS,
each FM voice's row on the pop-up can take any of them, so every drum can have another device modulating it. In MIX ONLY, IN
CH picks the one pair for them all. Not yet tried on a Brick.

Changing a row makes the preset CUSTOM. The voices' outputs are post-fader, before the pan, through MASTER and a
soft saturation of their own (clean below about -12 dB, rounding the peaks) in place of the master drive. A lane
whose channels the interface hasn't got stays in the mix, so on the speaker or a stereo interface the sound is the
mix. A change of routing dips the sound for 10 ms instead of clicking. The first `routing.txt` (MULTICHANNEL and
SENT ONES IN MIX) is read into STEMS or STEMS ONLY once.

The voices' outputs carry each voice's own sound: its stutters and glitches, not the punch-in FX (R2 + d-pad)
or the L2 filter, which act on the mix.
Without an input open, the drums are as they were.

An interface with more channels in a second USB configuration (the MixPre-6 II: 8 in / 4 out in its USB 2
mode) is moved to it with `HI5_USBCONFIG=more` in `launch.sh`.

Settings in `launch.sh`: `HI5_INPUT=<name>` picks the input by name, `HI5_INPUT=off` opens none (a USB
output then plays from brickio's playback-only thread, the least delay); `HI5_AUDIO_PATH=sdl` goes back
to SDL's own device in 16 bits, as before brickio, with no input, no multichannel and no audio pop-up (holding
MENU says it needs brickio; the input rows' settings stay in the song). brickio's own settings, with the `HI5_` prefix (`HI5_DIRECT`, `HI5_DUPLEX`,
`HI5_TUNE`, `HI5_DRIVER` ...), are in [its README](https://github.com/sydilaxe/Brickio-dev#settings-in-launchsh-with-the-apps-prefix).
brickio loads a newer USB audio driver for the Brick's kernel (`snd-usb-audio-bk.ko`, in the app
folder) and moves the interfaces to it; `HI5_DRIVER=builtin` keeps the built-in one, and a run that
doesn't end cleanly turns it off by itself (`driver-off.txt`). The log's `AUDIO` lines say what
opened, how and at what latency; the Wi-Fi sync and the MIDI clock out are lined up with that
latency (`HI5_SYNC_LATENCY=<frames>` overrides it).

## Audio

Through brickio (the default) the buffer is AUTO: 64 frames at 48 kHz on a USB interface's direct
path (about 3 ms out), growing if the interface needs it. Through SDL (`HI5_AUDIO_PATH=sdl`) the
sound is made in 512-frame buffers (about 11 ms, half the Miyoo's delay). Memory is locked
so the sound never waits for a page to be read back in; the screen runs below it at 30
frames a second, and the buttons are read every few milliseconds. If you hear crackles, set
`HI5_BUFFER=1024` (or a bigger BUFFER on the audio pop-up). `HI5_RATE=44100` does a little less work. `HI5_ROTATE=180` turns the picture and
`HI5_JOYMAP=A=1,B=0,...` renumbers the buttons (also `L2`, `R2`, `L3`, `R3`, `HOME`, `F1`, `F2`), for a firmware that
differs. The Brick's side switch is read from GPIO 243; `HI5_SWITCH=0` leaves it alone.

## Logs and tuning

Two files in the app folder tell you how HI5 runs on your device, Brick or Brick Pro:

- **`log.txt`**, written by the app. At start: the firmware and board, the build, the processor's
  governor and clock range, the memory, the screen and how it is drawn, the controllers found
  (and which numbering is used), the sound device and buffer, and how long start-up took. Then
  a **STAT** line every 10 seconds:

  ```
     30.512 STAT  audio load avg 9% peak 21% | dropouts 0, late calls 0, jumps 0 | gap max 11.0 ms (buffer 10.7) | 94 calls/s | screen 30 fps, avg 6.2 ms max 9.8 ms | cpu 1800 MHz 51 C cores 0-3 load 0.62
     30.512 PROC  cpu 24% (audio:SDLAudioP2 11%, hi5 8%, midi 1%) | memory 22.4 MB, peak 23.0 | faults 0 major, 4 minor | free 540 MB | audio thread waited 940, preempted 1
  ```

  *audio load* is the time spent making sound against the time it lasts (over 60%, crackles
  are near); *dropouts* count the times the sound device ran dry (a crackle each); *late calls*
  the buffers asked for over one and a half buffers late (a dropout or not); *jumps* the times
  HI5's own output jumped far more sharply than the sound around it (a click made inside the
  app, each also logged as a **JUMP** line with its time; a click heard with no jump and no
  dropout comes from the sound server, see `sysinfo.txt`); *gap max* is the longest wait
  between two buffers. The **PROC** line shows where the processor's time goes (the app and its
  busiest threads, as % of one core; the audio thread is marked), the app's memory and its peak,
  page faults, the system's free memory and how often the audio thread was preempted. **HINT** lines say what to change, such as
  `HI5_BUFFER=1024` when the load is high or there were dropouts, or that the processor was
  slowed down or is hot. At quit an **END** line sums up the session's worst figures.
- **`sysinfo.txt`**, written by `sysinfo.sh` from `launch.sh`: the firmware, the processor,
  memory, sound (SDL's driver settings, PipeWire's devices, rate and quantum, the mixer), USB
  and input devices and the processes running at start, then every 10 seconds the system load,
  clock, temperature, the busiest processes and PipeWire's nodes with their **ERR** count: the
  times the sound server itself ran short.

`HI5_LOG=2` in `launch.sh` writes the STAT line every second and logs every button press, hat
and trigger as the controller sends it and as HI5 reads it, and on the Brick Pro the sticks'
moves: the way to check a firmware's button numbering. `HI5_LOG=0` turns the log off and
`HI5_SYSINFO=0` the system report. Both files are rewritten each time HI5 starts.

## Wi-Fi sync

HI5 units on the same network share tempo, bar phase and transport over UDP broadcast on
port 5150 (the HI5S protocol, also spoken by Columbia Street and Jaffedrone). Set the mode on the
SONG page's sync panel: OFF, AUTO, LEAD or FOLLOW. A unit set to LEAD wins. Otherwise the unit
with the lowest id leads. The TrimUI's Wi-Fi must be on.

This build has the newer sync from Columbia Street: followers line up what is heard, to within a
millisecond or so. Each packet carries the time it was sent, so Wi-Fi delays don't count, and
units echo each other's packets to time the trip. Older HI5S units (HI5 on the Miyoo, before this
sync) still sync with these, a few milliseconds less closely. If one unit sounds early or late
against another, `HI5_SYNC_LATENCY` in `launch.sh` sets the frames its sound driver holds (the
buffer size, 512, by default).

## Building

You need [zig](https://ziglang.org/) 0.14 for the cross-compile: `zig` on the path, `ZIG=...`, or
`pip install ziglang==0.14.1` (the Makefile then uses `python3 -m ziglang`). You also need `curl`,
`bzip2`, `zip` and `python3`, and for `make test` a host C compiler and ImageMagick.

```sh
make              # cross-compile build/brick/hi5 and build/brickpro/hi5
make package      # the MustardOS .muxapps, as CI does
make test         # host harness: screenshots, audio and checks into build/test
make update-test  # the self-update end to end, against lib/brickio/tools/fake_github.py
make install SD=/path/to/mounted/sdcard [DEVICE=brickpro]
make build/hi5_synctest   # host-side Wi-Fi sync interop check
```

Both builds are aarch64 for glibc 2.28, for the Cortex-A53. They link against a stand-in
`libSDL2-2.0.so.0` made by `lib/brickio/tools/mksdlstub.py`; the device's own SDL2 is used at run time.
`-DHI5_BRICKPRO` adds the sticks and makes the updater fetch the Brick Pro's packages.

At run time the app reads MustardOS's "muOS-Keys" controller (its numbering is MustardOS's own,
from its `device/tui-brick*` controller maps), and updates from its device's `.muxapp`.

### Releases

CI (`.github/workflows/build.yml`) builds both MustardOS packages with zig and runs the tests on
every push. To publish a release, set the new version in `HI5_VERSION` (`src/engine.h`) and in the
**Latest release** line at the top, merge that, then push a tag (`git tag v1.2.3 && git push origin v1.2.3`), or run
the workflow from the Actions tab with the tag in `release_tag`.
CI builds the release with `make package VERSION=1.2.3`, which the app compares with the latest
release's tag to tell whether it's out of date. A tag must be `v` and dotted numbers. Plain builds
use `HI5_VERSION` (`make version` prints the version a build gets). CI fails when the tag isn't that version, when the
**Latest release** line differs from it, or when it is behind the newest tag. Releases are full releases marked Latest, since the updater and `install.sh` read
GitHub's latest release, and that skips pre-releases. They have
`HI5-mustardos-brick.muxapp` and `HI5-mustardos-brickpro.muxapp` and
the manual, `HI5-manual.pdf`, attached, and `.github/release-notes.md` as their notes. The manual is this README (up to
Building) and `docs/MIDI.md` with the screens `make test` renders, printed by `tools/manual.py` with headless Chrome as
the tag's version (`make manual` makes it here, into `build/`); every CI run makes it, so a change to the README is in
the next release's manual with nothing else to do.

`build/hi5_update APP_DIR [--force]` (built by `make update-test`) checks for a newer release
and installs it into `APP_DIR`, the way the app does. Point `HI5_UPDATE_API` at
`lib/brickio/tools/fake_github.py` (`http://127.0.0.1:8766/latest.json`) to test an update without
publishing one.

The updater's HTTPS comes from [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 3.6.7, which
`make` downloads (pinned by its SHA-256) into `third_party/mbedtls/` (not committed) and links
in statically.

### Layout

| Path | Contents |
| --- | --- |
| `src/engine.c` | Voices, sequencer, FX, reverb, save / load (the Miyoo version's) |
| `src/ui.c` | The pages: their state and buttons, UNDO |
| `src/ui_play.c` | The PLAY page |
| `src/ui_draw.c` | The other pages' drawing |
| `src/ui_songs.c` | The songs kept by name: their files and their pop-up |
| `src/ui_midi.c` | MIDI control changes, notes and programs |
| `src/visual.c` | The sound on the screen: the waveforms, the petals and the spectrum |
| `lib/brickio/gfx.c`, `lib/brickio/gfx_font.h` | Framebuffer drawing and the font (brickio's) |
| `lib/brickio/sync.c` | Wi-Fi sync (brickio's, as in the sibling apps) |
| `lib/brickio/aclock.c` | Audio clock: where the music is at the speaker, for Wi-Fi sync (brickio's, as in the sibling apps) |
| `src/update.c` | Self-update: which release is HI5's and which files are yours; the rest is brickio's `appupdate` and `https` |
| `src/main_trimui.c` | Device entry point (SDL2: video scaled 1.6x, buttons, sticks, USB audio) |
| `src/midi.c` | USB MIDI clock in and out (ALSA raw MIDI) |
| `src/link.c` | The clock link between Bricks (the follower's bottom port as a USB gadget) |
| `lib/brickio/perflog.c` | The performance log in `log.txt` (brickio's, as in the sibling apps) |
| `src/ringleds.c` | The Brick Pro's lights, one by one (shared with RadioScan) |
| `src/main_test.c` | Host test harness |
| `src/main_synctest.c` | Host sync interop test |
| `src/main_update.c` | Host updater (`build/hi5_update`) for tests |
| `install.sh` | The one-line installer, over SSH |
| `lib/brickio/tools/fake_github.py`, `tools/update_test.sh` | A local GitHub stand-in and the update test |
| `tools/manual.py` | The PDF manual each release attaches (`make manual`) |
| `lib/brickio/tools/mbedtls.mk` | Builds Mbed TLS for each toolchain |
| `lib/brickio/tools/mksdlstub.py` | The stand-in SDL2 library to link against |
| `dist/HI5/` | The app folder as installed on the card (`sysinfo.sh`: the system report) |
| `dist/mustardos/` | What the MustardOS package adds: `mux_launch.sh`, `wake_screen.sh`, the list glyph |

## License

MIT. See [LICENSE](LICENSE). The SDL2 headers in `third_party/` are under the zlib licence; see
`third_party/SDL2-2.30.9-headers/LICENSE.txt`. The font is Noto Sans Mono (SIL OFL 1.1). Mbed TLS
is under Apache-2.0 (or GPL-2.0-or-later); the app folder carries its licence as
`LICENSE-mbedtls.txt`. `dist/HI5/cacert.pem` is curl's extract of Mozilla's CA certificates
(MPL 2.0).

**The app you download is under the GPL.** HI5's own code is MIT, but the program is built with
[brickio](https://github.com/sydilaxe/Brickio-dev) (`lib/brickio/`), which is under the GNU General Public License,
version 3 or later, so the built program as a whole is under
[that licence](dist/HI5/LICENSE-GPL-3.0.txt). The USB drivers beside it (`.ko`) are Linux kernel modules, under
[GPL version 2](dist/HI5/LICENSE-GPL-2.0.txt); their source is in brickio's `kmod/`. The app folder carries the
licences, and `LICENSES.txt` says what each one covers.
