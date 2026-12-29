# AGENTS.md

HI5 is a 5-voice FM glitch beat generator for the TrimUI Brick, Brick Hammer and Brick Pro running
MustardOS (Allwinner A133P: four Cortex-A53 cores, 1 GB, a 1024x768 screen), ported from the Miyoo
Mini Plus version (mercurious/hi5) the way Columbia Street was (sydilaxe/Trimui-Columbiastreet-dev).
Four FM percussion voices and a micro-loop hat sampler, each sequenced by three Euclidean cells
(HIT, STUT, GLCH) or, a voice at a time, by steps.

`make` cross-compiles two builds with zig (aarch64, glibc 2.28) against the device's SDL2:
`build/brick/hi5` and `build/brickpro/hi5` (`-DHI5_BRICKPRO` adds the analog sticks and makes the
updater fetch the Brick Pro's packages). `make package` zips both as MustardOS
application archives, the only packages built (`HI5-mustardos-brick.muxapp` and `-brickpro.muxapp`:
the binaries in `HI5/`, plus
`dist/mustardos/mux_launch.sh`, `wake_screen.sh` (run through `HI5_SCREEN_WAKE` once the window is
up, as the screen can stay dark on MustardOS until a sleep and wake) and the list glyph). The
samples load on a thread while the loading screen keeps being presented. `make test` renders
screenshots and audio on the host into `build/test` and prints the checks. Without zig on the
path, `pip install ziglang==0.14.1`.

`mux_launch.sh` holds MustardOS's idle off while the app is open (its Idle Mute would stop the sound two
minutes after the last press): `idle_inhibit` re-set every 2 s and `caffeine`, given back on exit. The block
is the same in Jaffedrone, Columbia Street, HI5, RadioScan and Conduit; keep the copies the same.

Where the code comes from:

- The drawing and the font are brickio's (`lib/brickio/gfx.c`), the same in Columbia Street and Jaffedrone.
- `src/engine.c`, `src/ui.c`: the Miyoo version's (`src/ui.c` is split here: `src/ui_play.c`,
  `src/ui_draw.c`, `src/ui_midi.c`, and `src/ui_int.h`, what they share). Keep the engine the same sound as there: with the sticks at rest, `build/test/session.wav` matches the Miyoo harness's sample for
  sample. The TrimUI additions are small and marked (the audio clock hooks, the Brick Pro's
  `live.sweep_hand`, 64-bit ARM flush-to-zero, the update prompt).
- The FM extras (`Song.fm_x`: ALGO, RATIO2, the waveforms, M.DEC, MICRO, CLICK; `fm_ext` in `src/engine.c`, the
  ready-made sounds in `fm_sounds`) and the step sequencer (`Song.st`, after Columbia Street's; its pop-up is
  `steppop_*` in `src/ui.c`) are TrimUI additions: all 0 is off, and the engine is then the Miyoo's sample for
  sample. The ready-made sounds have coined names for what they sound like, never a genre's or a drum machine's
  terms. Keep 0 the off value of any setting added to them, so older saves load as they were.
- MOTION (`Song.mv`, `Song.morph*`; `src/motion.c` the shapes and rates, `move_*` in `src/engine.c`, `draw_motion` and
  `motion_button` in `src/ui.c`) is a TrimUI addition: with no target and no morph the engine is sample for sample what it
  was. It never writes to a voice's settings: `move_hit` works on a hit's own copy, `move_sound` on what goes on moving.
  A place on the beat comes from `clock_steps`, so it repeats and follows a sync leader. `build/hi5_test DIR SAMPLES
  --motion` runs its checks alone. A voice's switch is `mv[v][0].off`: the engine asks `mover()` and `move_on()`, never `song.mv` itself, so that
  off is the voice with no MOTION, the morph too. 0 is on, as in every older save.
- HI5's sound is FM percussion, with microsound (MICRO, SCAN) beside it: new sound features work on the FM voices and
  their grains, not other kinds of synthesis.
- FM.BY's last choice is the audio input (`BY_INPUT`, `in_now` in `src/engine.c`): dice, random sounds and modulators stop
  short of it (`param_dice_max`). `engine_render_mc` takes the main input for it alone.
- The lanes' rates (`Song.rate`, `slot_rate`): 0 is a 16th a step, and with all at 0 the engine is what it was. `fire_lanes` runs on the
  16ths and between them at `sub_at`, in twelfths of a 16th; a lane's own step comes from `lane_at` (engine) or `lane_now` / `lane_pos`
  (screen), never from `live.step`.
- COMP (`Song.comp`, `comp_with`, `slot_comp*`; `comp_row`, `lane_flags`): whatever asks what a lane plays goes through `lane_flags` / `lane_hit`,
  not `cell_hit`, which is the row as set (what the other drum hears). It is worked out each time and never written to the pattern.
- REMIX (`engine_remix`, `remix_time`, `remix_step`; L3, L2 + START, CC 68) is played as it goes, like FILL, and has numbers of its own
  (`remix_seed`), so off the sound is what it was. Its ways have plain names, no genre's.
- PLAY's pads (`pads`, `pad_held` in `src/ui_play.c`): Up, Right and Down in sets, SELECT the next one. One button held does one thing: a new
  effect or turn gets a pad, never a combination of buttons. The effects (`TAIL_*`, `tail_tick`) are each drum's own, cost nothing while off, use
  numbers of their own (`tail_rand`) and die away once let go. They are in the song only in the upper half of `Song.deep`, put there by `kit_keep`.
  F1 (`pattern_keep`) works a turned beat out with the same `lane_plays` that plays it and sets it out as steps: a new turn has to come out of
  it as it is heard (the harness's "play pads" line).
- PLAY's turns of the beat (`PF_THIN` to `PF_ANSWER`, `perf_step`, `perf_lane`, `perf_strip`; `turns` and `rolls` in `src/ui_play.c`)
  each open at a level (`perf_need`) and have a form of the flower (`pw` in `src/form.c`).
- Saves up to `SONG_MAGIC_V17` had eight kits and eight pattern slots, and those of test builds (V18, V19) other numbers: `widen` spreads them into today's
  layout before anything else, so `SONG_Vn_SIZE` are places in today's `Song`. Changing `NKIT`, `NSLOT` or a kit's or a slot's fields
  again needs a new magic and a place in that table.
- The default kits (`first_kits`, `song_first`, `first_kit_for`, `first_kit_put`): what a new song has in kits 1 to 3, plain two-operator FM with every extra at 0
  and only numbers between them, so a MORPH glides all the way. Keep them simple, far apart and about as loud as each other
  (`build/hi5_test DIR HI5/samples --kits`: the checks and two clips). They live in the app, and A held + X on SONG puts one back; a player's own kit
  is never written over by that. `song_default` is another thing: what older saves are filled up from and the harness starts from. Leave it as it is.
- The default song (`song_first`, `song_lane`, `song_kit` in `src/engine.c`): it lives in the app, so an update brings it (the updater leaves `songs/` alone), and it is
  only what there is with no `hi5.sav`, and NEW SONG. It is made of the default kits' drums, sparse, in E Lydian, without grains or FM extras. Keep it under the ceiling: `--kits`
  checks it too and writes `default_song.wav`.
- The chain is two rings, `Song.chain_*` and `Song.kchain_*`, each with a place of its own (`chain_pos`, `kc_pos`), both on with
  `song_mode`. The kit playing isn't put in again, so what a hand changed stays. They are edited only in the pop-up (`chain_button` in
  `src/ui.c`, `draw_chainpop`), and by R2 + A on SONG. The SONG page is for few presses: keep the slots and the kits one grid (`song_move`).
- The songs kept by name (`src/ui_songs.c`, `songs/NAME.sav`): `hi5.sav` is the one worked on and holds its own name (`Song.name`), so a name and
  its song are never apart on the card. The card is only touched on the job's thread, never under the lock; what is read is taken in by
  `song_take` in `ui_tick`. Opening another writes the one there is first, and if that fails nothing is opened. A setting that is the
  device's and not a song's goes into `keep_device`.
- A drum's own sounds (`Song.my`, `my_*`) are kept in the song, so UNDO and the save have them.
- An FM extra (`FX_*`) goes at the end of the enum. `NFMX` changes the save's layout: a new magic, and `widen`
  spreads the older rows.
- UNDO (brickio's `undo.c`): whatever changes the song by hand goes between `hand_begin` and `hand_end` (`by_hand` in `src/ui.c`
  does it for the buttons). `Song` alone is kept, so a setting outside it can't be undone.
- RECORD (brickio's `wavrec`): the audio thread only calls `wr_push_tracks`; the files are the writer thread's.
  The lanes (`engine_render_tracks`) are made only while `wr_track_count()` isn't 0; the mix is the same with them, to the bit.
- FILL (`live.fill`, `fill_step` in `src/engine.c`; R2 then L2, CC 69) is made of the song's own rhythm and never writes to
  `song`. Off, the engine is sample for sample what it was.
- The PLAY page is HI5's own, not Columbia Street's fill and remix. `src/form.c` is the picture and its small game: a
  lotus on its water, each drum the petals over its button, in the thumbs' order, going between pools of colour and the drums' waveforms. Keep it simple and calm: what is done to a drum shows on
  its petals, nothing flashes, nothing is there that is not a drum or a control. `src/ui_play.c` joins it to the
  buttons, the beat and the engine; `perf_step`, `perf_spill`, `perf_sound`, `tex_sound`, the timbres to collect
  (`live.worn`: `timb_sound` sets one up, `weave_grain`, `weave_ctl` and `weave_hat` are how its FM core and its grains drive
  each other, `weave_fx` the effect with it; none of them moves the note by steps), `linked_tick` (two drums held play
  into each other, `live.link`), `body_tick` (a secret pair's third sound: `bond_of`, `live.bond`; found by `form_bond`; `live.bond_turn`), the phrase of call and answer (`live.call_*`; `call_*` in `src/ui.c`) and `journey_tick` in `src/engine.c` are what is heard.
  The timbres, the secret pairs and the fusions have no names, on the screen or in the code: a symbol (`form_sign`, `form_fuse`),
  and the picture turning into its shape when one is found (`form_show`).
  A timbre is heard only on hits by hand (`TRIG_HAND`) and on the drums held (`live.tex_drums`): the beat by itself keeps the song's own sounds.
  PLAY lies on top of the song and never in its place: `timb_sound` fills in what the voice leaves off. Whatever PLAY sets in `live` is let go in
  `play_tick` when the page is left, and nothing of it may wait there (`pin_vel`) or ring on for long (`body_tick`, `let_go`).
  MICRO and FM.BY at 0 are off, and no modulator moves them from there (`move_hit`); the morph's kit does. The hat's grains are its LOOP (100 is off): no modulator, and no
  glitched hit (`hat_start`), loops it from there. A kept CLOUD goes when a hand puts them at off (`grains_off`).
  They work on each hit as it plays and never write to `song`. `build/hi5_test DIR HI5/samples --play-demo` (each timbre) `--play-pairs` (drums held two at a time) or `--play-bonds` (the later secret pairs) or `--play-call` (call and answer) writes
  the page being played as raw frames and a WAV. The SYNTH page starts with seven settings (`macros` in `src/ui.c`):
  the voices' own params under plainer names.
- PLAY's other picture is `src/sketch.c`, on when its file is there (`flower`, the device's, in `hi5.sav.play`): each petal is an outline filled with
  a drawing that bends with it (`filled`), and which ones follows the sound, the beat and the bar (`grow`, `listen`, `conduct`). What it
  draws with is `dist/HI5/sketch.art`, made outside this repo (`src/sketch_art.h` says what is in it); without the file PLAY has `form.c`'s
  lotus. One or two drums at a time carry a drawing (`drawn`), the others colour and a few strokes: busier is bolder, not fuller. What sets
  off the weave and the tearing is in `weaves` and `tears` alone. It has `log.txt` lines (PLAY) and its cost on the pop-up's FLOWER row.
  It hangs on `draw_sketch` in `src/ui_play.c`, the FLOWER row in `src/ui.c` and the loading in `src/main_trimui.c`, and nothing else needs it.
- F1 / F2 (`ui_keep`) save the pattern and the sounds to the next open slot and kit. In `kit_keep` PLAY's sound on a drum becomes settings of a kit (`perf_sound` run on the drum's own), with two bytes beside them,
  the timbre's wiring and depth (`Song.wear`, `deep`). `wear_of` has it heard only while MICRO is on, so what the SYNTH page shows can always take it
  off: nothing may be heard that the page can't stop. A new way for a sound to come in clears them (`wear_off`).
- `src/visual.c`: what the screen shows of the sound, after RadioScan's PLAY page. It reads the audio thread's
  `engine_tap_read` rings and nothing it does is heard.
- The Wi-Fi sync and the audio clock are brickio's (`lib/brickio/sync.c`, `aclock.c`), as in the sibling apps: a
  change goes into brickio and is synced. `hi5_sync` in `src/hi5midi.c` is what the sync sees of the engine.
- The pop-up is one page: HI5 has 7 rows at most there, and no more fit beside brickio's (`uapanel.h`). A row set once and
  left belongs under brickio's MORE.
- The audio settings are brickio's shared pop-up (`lib/brickio/uapanel.c`), as in Columbia Street:
  `main_trimui.c` passes it MENU and the buttons while it is up and draws it over the page; `ui.c`
  keeps only R2 + SELECT (through `ui_set_audio_popup`) and the ROUTING and input-into-FM rows it hands
  over as `UapRow`s (`ui_input_rows`, which change with `mcr_per_voice`: `main_trimui.c` hands them over again).
  Every channel comes through brickio's `process_mc`; `src/mcroute.c` routes it on brickio's routing page
  (`uaroute`: lanes SUB, KICK, SNARE, PERC, HAT and REVERB, the reverb's lane the clock in MONO + CLOCK; presets
  MIX ONLY, STEMS, STEMS ONLY, TWO OUTS, FOUR OUTS; `routing.txt`, the first one's MULTICHANNEL / SENT ONES IN MIX read once). The
  routing goes to the audio thread through `UarBox` (`uar_follow`, a 10 ms dip); the voices' inputs and the
  pop-up's pairs through two slots and an atomic index. With any lane on an output of its own, each FM voice takes
  its own modulator; the routing is the setup's, the voices' modulators (`Song.in_src`, `in_vtarget`,
  `in_vdepth`) are the song's. `engine_render_mc` and the RATIO / FEEDBACK targets are TrimUI additions: with
  them unused, the engine is the Miyoo's sample for sample. Don't grow an audio page of HI5's own again: a row every app wants
  goes into brickio.
- `src/main_trimui.c`, `src/midi.c`, `src/link.c`, `src/update.c`, `install.sh`, `tools/`,
  `dist/mustardos/`: Columbia Street's TrimUI platform layer, renamed for HI5. `src/link.c` is the
  clock link between Bricks (a follower's bottom port as a USB gadget through configfs and
  FunctionFS, found and driven by the leader through usbfs); keep it and the link's messages in
  `midi.c` the same as Columbia Street's, Jaffedrone's and RadioScan's, so the apps link to each other. It reads MustardOS's
  "muOS-Keys" controller (the Brick's or the Brick Pro's numbering, found at run time).
- The performance log (`log.txt`) is brickio's (`lib/brickio/perflog.c`). `dist/HI5/sysinfo.sh`, the system report
  (`sysinfo.txt`), is shared with RadioScan and Jaffedrone; keep the copies the same.
  The audio callback only calls `perf_audio_begin` / `perf_audio_end`. When you add a setting that
  changes performance, give the HINT lines a word on it.
- `src/ringleds.c`: the Brick Pro's lights one by one (shared with RadioScan; keep the copies the same).

When you change a control or a screen, update the README's Controls section (and the Brick Pro
table for the sticks) and the footer hints in `src/ui_draw.c`. When you change the engine, run `make
test` and keep its checks passing (CI greps for them in `.github/workflows/build.yml`).

The app updates itself from the latest GitHub release of this repo (brickio's `appupdate`, told by
`src/update.c` which release and which files are the player's; HTTPS through Mbed TLS): each build fetches its own `.muxapp` (`HI5-mustardos-brick.muxapp` or `-brickpro.muxapp`).
Only MustardOS is built for: no TrimUI OS or Knulli packages. Releases take
their version from the tag (CI builds with `make VERSION=<tag without v>`, compiled in as
`HI5_VERSION`); `HI5_VERSION` in `src/engine.h` is the default for plain builds. Set it, and the README's **Latest release** line, to the new version before tagging (CI checks both, and that neither is behind the newest tag). When you
change the updater or the package layout, run `make update-test`.

Each release attaches a PDF manual, `HI5-manual.pdf`: `tools/manual.py` prints README.md (up to Building) and
docs/MIDI.md with the screens `make test` renders, through headless Chrome, as the tag's version; CI makes it on every
run (`make manual` here). Keep the README right and the manual follows; a new page or a renamed screen goes into the
tool's `PAGES` and `SECTION_SHOTS`.

MIDI's notes land on their own frame: the reader's thread strikes each (`midi_notes_raw`, `ui_midi_strike`,
`engine_hit_at`, no lock), the audio callback says what stretch of time a block stands for (`engine_hit_time`), and the
main thread does the rest a moment later (`ui_midi_played`: the drum held on PLAY). The harness's "midi notes on their
frame" line checks it.

## Identity

This repo is in the `sydilaxe` lane: it is pushed from `sydilaxe`'s account. The Miyoo original lives under
another identity; keep that repo's owner email, and anyone's real name or other accounts, out of
code, docs, commit messages, issues and PRs here. Don't import its git history.
