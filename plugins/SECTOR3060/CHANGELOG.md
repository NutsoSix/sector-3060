# Changelog - SECTOR 3060

SECTOR 3060 is MPC 3060 (v1.6.0) and SECTOR-9 (v0.3.1, commit 81f2776) in one
plugin. The MPC 3060 history below is kept as it was.

## 2.0.0 - 2026-12-25: one sound per pad

- **One sound per pad.** The MPC pads and the S-9 pads are the same 16 pads (in every bank): one
  wave, one LOAD, one CLEAR and one UNDO. Every MPC and S-9 control works on that sound.
- **All 22 knobs in one row, grouped by what they do**: pitch, level, envelope, filter, drive, swing,
  out. Where both engines had the same knob, the two stand side by side: TUNE ALL turns every pad,
  PAD TUNE the selected one.
- **New: LOOP on the wave.** Drag across the wave to loop a pad, drag an edge to move it. Forward,
  alternate, or until release. Loops from sampler disks come along.
- **New: a pad can be a key.** KEY gives a pad a note; 16 PADS turns the bank into 16 keys. KEYS sets
  what the keys play: the disk program, or the selected pad's sound, pitched.
- **New for every pad: the S-9's filter, its MOD page and its vintage DACs.** PAD → DAC and PAD → NAM
  send a pad through them or past them. Stereo sounds stay stereo, or can be made mono.
- Projects that hold sounds on the S-9's own pads open as they were. **MERGE** moves those pads onto
  free pads of the program, with their loops, knobs, MOD and sequencer tracks.
- **Fixed: a sound loaded on a pad of the built-in kit took over that drum's tuning and pan.** The
  first sound on a pad now plays at its own pitch, centred.
- **Fixed: reopening a project or program lost a pad's own SUSTAIN and DECAY.**

## 1.12.1 - 2026-12-24: sounds load on the pad you clicked

- **Fixed: a sound loaded right after clicking a pad could land on the pad selected before it.**
  This happened when the computer was busy. The bank buttons had the same problem.

## 1.12.0 - 2026-12-24: MPC and S-9 on one page

- **The MPC / S-9 switch is gone: everything is on the main page at once.** Both waves, all 22
  knobs (smaller, with their values under them), the sample pool and the disk list, the S-9's DACs
  and pages, NAM, the NAM matrix and the pads.
- **New: S-9 → NAM on the main page.** The S-9 through the MPC's drive, DAC, NAM and filter. On in
  new instances; saved projects keep the setting they had.
- Pads play what PAD SOURCE says and show both sounds when a pad has two. Right-click clears the
  sound that plays, and asks when there are two.
- NAM MATRIX and GROOVE open over both waves, larger than before.

## 1.11.0 - 2026-12-24: MPC and S-9 on one main page

- **New: an MPC / S-9 switch on the main page.** The 16 pads stay; the wave screen, the knobs
  and both lower panels change to the S-9's:
  - the pad's wave with its loop: drag across it to loop, drag an edge to move it; UNDO;
  - TUNE, LEVEL, PAN, ATTACK, DECAY, SUSTAIN, RELEASE, CUTOFF and RESO of the S-9 pad, S-9 DRIVE and
    S-9 OUT. Right-click a knob for MIDI learn;
  - the disk list: MOUNT DISK, click to listen, double-click or drag onto a pad to load, FIND by name;
  - the vintage DACs, the pad's output and choke group, and the keys pad;
  - buttons that open CHOP, LAYERS, STRETCH, MOD and the other S-9 pages in this window.
- On the S-9 side a click plays the S-9 pad. MIDI still follows PAD SOURCE.
- One selected pad: the S-9 pages open on the pad chosen on the main page, and the other way round.
- The main page is kept as you left it while another page is open.

## 1.10.3 - 2026-12-24: black pages fixed, more Kurzweil programs

- **Fixed: the S-9 ENGINE and REF SYS pages could turn into a black box inside a DAW.** They are now
  drawn the way their own windows always were.
- **New: Kurzweil programs that play sounds from other banks on the disc.** They are
  matched through the disc's own load lists (.MAC files), as on a K2000 / K2500.
- Programs in a bank that no load list names are still left out, and so are the
  K2000's built-in (ROM) sounds.

## 1.10.2 - 2026-12-24: more Kurzweil discs open

- **Fixed: some Kurzweil CDs gave an error when mounted.** Two more layouts are read, as
  .iso and as raw .bin: hard-disk images, where the Kurzweil disk is inside a partition,
  and ordinary computer CDs with .KRZ / .K25 / .K26 banks as files.
- Programs that use sounds from another bank on the disc are still left out. Their samples
  can be loaded.

## 1.10.1 - 2026-12-24: disks named by their maker

- **Fixed: E-mu and Kurzweil disks, and Ableton kits, were called ROLAND** in the S-9
  ENGINE's disk browser and LIBRARY. They now say E-MU, KURZWEIL, and ABLETON. Only the
  name was wrong: the disks loaded and played as they should.
- The S-9 LIBRARY has a filter button and a group for each of the three. Long names are
  no longer cut off in its FAMILY column.

## 1.10.0 - 2026-12-23: Anvil's sound controls on the pads

- **New: the ANVIL page.** The sound controls of the Anvil drum synth, on every pad:
  PITCH (DROP, TIME), BLEND and NOISE, FILTER (LP, BP, HP, NOTCH) with Anvil's steel
  resonators, DRIVE with its wavefolder, TRANSIENT (ATTACK, SUSTAIN), and VELOCITY TO
  PITCH, DECAY, CUTOFF, DRIVE and SNAP. They work on samples and on the factory voices.
- **START FROM** sets a pad up as Anvil's own KICK, SNARE, CLAP, HAT, TOM and so on.
  COPY, PASTE and TO WHOLE BANK carry a pad's settings to others.
- With OVERSAMPLE off, the strip gives the same output as Anvil's. 2x and 4x take the
  harshness out of high drive.
- The settings are kept with the pad: in the session, in saved and copied programs, and
  in pads dragged out as WAV.
- **Off on every pad until you switch it on.** Pads without it, and existing sessions,
  sound as before.

## 1.9.0 - 2026-12-23: one window, modes in one click

- **Everything in the main window.** SEQUENCE, SWING, PROGRAM, LIBRARY, S-9 ENGINE,
  and REF SYS open in the plugin window, with tabs along the top to go between them
  and back to the PADS. The plugin window keeps its size.
- **OWN WINDOW** (top right), or a right-click on a button of the panel, still opens a page
  as a separate window, for example on a second screen. Closing that brings it back to
  the main window the next time you open it. Sessions with open windows reopen them.
- **Pick a mode instead of stepping round to it.** A click on the NAM MATRIX target,
  GRID, STEPS, EARLY, LAYOUT, or a pad's SWING or 96 PPQ shows every mode with the
  current one lit; one more click sets it. Esc or a click elsewhere leaves it as it was.
- **The mouse wheel steps through the modes** in both directions, on these and
  on the engine switch and PAD SOURCE. It stops at the last one. Shift-click steps back.
- **LAYOUT** changes the bank's pads, so it is only applied when you click its name.
- **Fixed:** a mode could jump back for a moment, or stay on the old one, after quick
  changes.
- The NAM chip goes back to the page you came from (TRIM, WARP or ENV), not always TRIM.
- **S-9 window:** LOOP and CHOKE open a menu of their modes too.
- On the S-9 page, THROUGH THE 3060 BUS is now called THRU 3060 BUS.
- **Fixed:** a stray character in the names of the Ableton libraries (LIBRARY).
- Switches with two positions still change with one click.

## 1.8.0 - 2026-12-23: finer velocity

- **Velocity finer than 127 steps.** When the DAW sends it (MIDI 2.0 keyboards,
  VST3 hosts with high-resolution velocity, or MIDI CC 88), the pads play it as
  it is, and the sequencer records and keeps it. Changing a note's velocity by
  hand sets a plain 1-127 value again. MIDI file export stays 1-127.
- Ordinary MIDI and existing sessions play as before.

## 1.7.0 - 2026-12-23: FORMANT and the pad controls work

- **Fixed:** on a captured pad (**M** badge: Alt-click, or any pad opened in PAD
  EDIT) the TUNE, DECAY, STRETCH, FORMANT and PUNCH knobs and the NAM matrix did
  nothing. A captured pad now keeps its own values and moves with the knobs from
  there. Knobs you do not touch leave it exactly as captured.
- **Fixed:** the DECAY knob now also reaches pads whose decay came from a disk or
  an Ableton preset.
- **New FORMANT:** a real formant shift. It moves the vocal character up or down
  and leaves the pitch, length and level alone. Before it was a mild tone bump
  around 900 Hz, hard to hear and almost gone behind a NAM model. A session that
  uses FORMANT will sound different; at 0 st nothing changes.
- **Fixed:** COMPANDING could not be heard. 55 % (the default) sounds as before;
  above it the quiet part of a hit comes up, below it drops. Sessions with
  another setting will sound different.
- **Fixed:** capturing a pad while the NAM matrix was on STRETCH, FORMANT or PUNCH
  applied the matrix twice, so the pad changed when it was captured.

## 1.6.1 - 2026-12-22: file windows open in front

- **Fixed:** file windows (samples, programs, NAM models, disk images, folders) now belong to the window they were
  opened from and come to the front. Before, one could open behind the DAW,
  and the plugin then looked frozen.
- A second click on the button shows the open file window again.
- **Publisher is now NutsoSix** (was Noizefield) in the plugin and the installer.
  Plugin IDs are unchanged, so sets and automation keep working, and an upgrade
  installs in place.
- The sound and saved sessions are unchanged.

## 1.6.0 - 2026-12-21: REF SYS

- **REFERENCE SYSTEM on the master.** The new **REF SYS ↗** chip opens a
  window that plays the whole mix (pads and S-9) on an ultra-high-end hi-fi rig
  in a listening room, just before the limiter: full-range towers near the
  front wall, linear monoblocks, low-loss cabling. The same house model as
  Aether NAM 0.15.0's Cab stage and the StemDrive Reference System.
- Controls **Room** (early reflections, 7 to 27 ms), **Stage** (width with a
  locked centre), **Wall Bass** (0 to +5 dB at 90 Hz) and **Mix**, plus the
  ON switch. Zero latency, no compression, no added distortion. Off by
  default, so old sessions sound as before.
- Five new host parameters, appended after the sequencer ones (`ref_on`,
  `ref_room`, `ref_stage`, `ref_wall`, `ref_mix`); every earlier parameter
  keeps its place.

## 1.5.0 - 2026-12-16: Live Envelopes

- **Ableton kits bring their envelopes onto the 3060 pads.** A Drum Rack,
  Simpler or Sampler dropped onto the pads (or loaded from a Live set or the
  LIBRARY) now starts every pad from its device's amp envelope, with the same
  rules as disk zones in 1.4.0:
  - Simpler (Classic, Slice) and Sampler: attack, decay, sustain, release.
    One-Shot Simplers play to the end, as in Live.
  - Drum Sampler in Trigger mode (stored as 0): attack, then hold + decay to
    silence. Mode 1 (taken as Gate) is not read.
- **Long decays play out.** A hold + decay longer than the pad's 4 s range
  now keeps full sustain, so the pad plays its whole sample. Before, it was cut
  at 4 s. This applies to disk zones too.
- Measured on Live 12's Core Library: 1,350 of 2,247 Drum Rack pads bring an
  envelope, and 475 of them now decay on their own.

## 1.4.0 - 2026-12-16: Disk Envelopes

- **Disk programs bring their envelopes onto the 3060 pads.** A program
  loaded from an E-mu Emulator III / E4 or Kurzweil disk now starts every pad
  from its zone's amp envelope: attack, sustain and release, with the zone's
  hold added to the decay. Values are clamped to the pad's ranges (attack up
  to 2 s, decay and release up to 4 s).
- **Pads can own their decay without a capture.** Below full sustain, a disk
  pad keeps the zone's decay as its own. The rest of the pad (stretch,
  formant, punch, matrix) still follows the knobs, and there is no M badge.
  Dragging the ENV D handle on such a pad edits that decay without capturing.
  The flag is saved with the project and in programs, and old projects load
  unchanged.
- Akai, Roland and Ensoniq programs load as before (no zone envelopes).
- Build: the UI is built from the plugin's own frozen copy of the APC UI kit
  (Design/apc-ui), so newer repo templates no longer change the shipped look.

## 1.3.0 - 2026-12-16: E-mu Envelopes

- **E-mu Emulator III zones play their own amp envelope again.** In the S-9
  ENGINE, an E-mu III / IIIx / ESI-32 program now plays each zone with its
  stored attack, hold, decay, sustain and release, as SECTOR-9 does. Before,
  all of them used the S-9 pad's ENV. The times come from emu3bm's table
  (0 to 163.69 s, GPLv3, credited in THIRD_PARTY_LICENSES.md). MPC 3060 left
  that table out while it was closed source, and SECTOR 3060 is AGPLv3 now.
  E4 and Kurzweil zone envelopes already worked.
- The disk reader is the same as SECTOR-9's (commit 81f2776) again, apart
  from the Ableton hook.
- The 3060 pads are unchanged: a disk program loaded onto them still uses
  the pad envelope.

## 1.2.0 - 2026-12-15: Pad Source

- **Open source.** SECTOR 3060 is now under the GNU AGPLv3 (LICENSE.txt,
  THIRD_PARTY_LICENSES.md), with source on
  https://github.com/NutsoSix/sector-3060. The installer shows the AGPLv3; the
  first 1.2.0 Setup showed the wrong product's EULA.

- **PAD SOURCE switch on the main panel** (right of the jog wheel). It sets
  what the 16 pads, and the MIDI that S-9 ROUTE gives the pads, play:
  MPC · S-9 PADS · S-9 KEYS (A01 = C1) · S-9 P+K (S-9 pads on 36-51, keys on
  all other notes) · MPC+S-9 (both layered) · SMART (the MPC pad, or the S-9
  pad where the MPC pad is empty) · MPC+KEYS (MPC on 36-99, S-9 keys on all
  other notes).
- **The switches set the S-9 mode.** Choosing a source sets the engine's
  PADS / KEYS mode. Changing that mode in the S-9 window, by a program load or
  by automation moves the source to match.
- **Smart switching when something loads.** A program loaded into S-9 while
  the source is MPC switches to MPC+KEYS. A sample put on an S-9 pad switches
  MPC to SMART, and S-9 KEYS with a program to S-9 P+K. No MPC pad is ever
  silenced by these switches.
- Pads that play S-9 show its pad names (or note names in KEYS) and light
  cyan. The source is saved with the project. New engine flag: the S-9
  PADS+KEYS split.

## 1.1.0 - 2026-12-14: Ableton multi-samples

- **Ableton instruments in S-9, every zone.** .adg / .adv / .als / .alc open
  in the S-9 engine like a disk: Simpler, Sampler and Drum Sampler keep their
  key splits, velocity layers, active sample selector, root keys, tuning,
  start / end, sustain loops, level, pan and volume envelope. Instrument Rack
  chain key / velocity zones count too.
  - A Drum Rack becomes a KIT program: each pad on its own note with all the
    zones of its instrument (layered pads stay layered). A pad holding a
    multi-sample instrument is also a program of its own, keymapped.
  - A Live Set: one program per MIDI track.
  - LIBRARY: **TO S-9 (MULTISAMPLE)** on any Ableton device file; the S-9
    window's MOUNT and drag and drop take them too.
- **Drum Rack pads onto the 3060 pads:** a pad holding a multi-sample Sampler
  now takes the zone its note plays at full velocity (it took the lowest
  zone), and the import says how many pads are multi-samples.
- Fixed: TO S-9 (KEYMAPPED) loaded the program but left the engine in PADS
  mode, so the keys played its pads. It now switches to KEYS, as the engine's
  own LOAD does.
- The S-9 ENGINE window draws with the software renderer (it could go black
  in a DAW) and fits the screen when it opens.

## 1.0.0 - 2026-12-14: SECTOR 3060

- **One plugin, both instruments.** Everything MPC 3060 1.6.0 had (pads and 4
  programs, CLASSIC SEQ, swing, NAM, Ableton import, LIBRARY) plus the whole
  SECTOR-9 engine with every page: ENGINE, DAC, PREAMP, CHOP, LAYERS, STRETCH,
  MOD, PRINT, LIBRARY, OUTPUTS, PREFS, keymapped disk programs (Akai, Ensoniq,
  Roland, E-mu, Kurzweil), MIDI learn.
- **S-9 ENGINE window** (chip under the pool, and a link in every pop-out
  window): the SECTOR-9 editor itself, under a strip with:
  - ROUTE: MIDI channel 2 plays the engine and the other channels the pads
    (default); or any channel, all MIDI to both, all to S-9 only, or off.
  - LEVEL (-60 to +12 dB) and THROUGH THE 3060 BUS (drive, DAC, NAM, tone,
    filter) or straight out with its own machines. Both go through the shared
    limiter.
- **CLASSIC SEQ tracks can play the engine:** PROGRAM = S-9 ENGINE. Pads 1-64
  are notes 36-99; recording on that track takes the notes from its MIDI.
- **LIBRARY -> S-9:** a disk program goes in keymapped (every zone, velocity
  layer and loop), a disk sample or audio file onto an S-9 pad, a folder onto
  its pads, a disk image mounts in the engine.
- **Automation:** all of the engine's ~220 parameters appear in the DAW as
  `S-9 ...` (IDs `s9_<id>`), after the 3060's own.
- Saved with the project: the engine's whole session (pads, program, zone
  edits, mounted disks, MIDI map), route, level and bus choice.
- Files: `Documents\SECTOR3060\...`. Your MPC 3060 samples and programs show
  in the LIBRARY as sources and are not moved.
- Fixed (also in MPC 3060 1.6.0): the LIBRARY chip opened the SEQUENCE window.
- Tests: 654 contract checks; processor smoke 41/41 (adds forwarding, routing,
  S-9 sequencer tracks, keymapped disk program, state restore); pluginval
  passed.


## 1.6.0 - 2026-12-14: Live Exchange

- **Every Ableton Live file type reads in:** Drum Racks and instrument racks
  (.adg), Simpler / Sampler / Drum Sampler presets (.adv), clips (.alc), whole
  sets (.als) and grooves (.agr).
  - Pads keep Live's settings: sample start / end, transpose + detune, volume,
    pan, reverse, choke groups. Drum Rack pads land by note (C1 = A01).
    Simpler slices become one pad each.
  - Clips and sets: the MIDI notes become sequences (the first in the current
    sequence, then the next empty ones), with bars, time signature, tempo,
    velocity and probability. In a set, drum tracks' clips come in; their
    Drum Rack becomes the kit.
  - Grooves set SWING and the grid (8ths / 16ths). Live's MPC grooves read at
    the 96 PPQ step they really sit on (57 % reads 56.25 %).
  - Live 12's new binary format (about half of Live's own .agr grooves, a
    handful of .adv) cannot be read yet: MPC 3060 says so.
- **Drop Live files anywhere:** the main pads, the PROGRAM window's pads (as a
  kit from that pad), the SEQUENCE window (notes + kit) and the SWING window
  (grooves).
- **LIBRARY window** (LIBRARY ↗ chip, or from any pop-out window):
  - Sources: Ableton's Core Library, User Library and Packs (found
    automatically), your own folders, and sampler disk images.
  - Search across every source, audition (AUTO PLAY), and load to a chosen
    program and pad: a sample to one pad, a rack or disk program as a kit, a
    clip or set as kit + notes, a groove as the swing, a .mid into a track.
  - MANAGED SAMPLES: what is in this project, what is not used here (move to
    the Recycle Bin), and pads missing their file (RELINK finds them by name).
  - HISTORY: every import this session, each with UNDO for the pads it
    replaced.
- **SECTOR-9 disk images merged in:** Akai S900 / S1000 / S3000 (floppy, HFE,
  CD / hard disk), Ensoniq EPS / ASR (.img .ede .efe .gkh), Roland S-50 / S-550
  / S-7xx (.out .s50 .s55 .s33 .w30, CD), E-mu III / E4 CDs, Kurzweil (.krz,
  CDs). Mount a disk, browse its programs and samples, load a program as a
  kit (drum programs by key, others by key range) or a sample to a pad.
  Disk samples are copied once into `Documents\MPC3060\Library\DiskCache`.
- **Joined program names:** a kit or disk program loaded into a program that
  still has other samples adds its name ("808 CORE KIT + S1000 DRUMS");
  into an empty program it becomes the name. Program names now hold 48
  characters.
- Tests: Live reader checks on synthetic and real Core Library files, 19 disk
  image formats (73 / 73 samples load with their rate, root and length), and
  a processor smoke test for disk → Live kit → disk program, the joined name,
  history, undo and search (654 + 30 checks).

## 1.5.0 - 2026-12-14: CLASSIC SEQ

- **Programs and sequences, split the old MPC way.** 4 programs × 64 pads;
  64 sequences × 16 tracks, 1–99 bars, any time signature, tempo, loop. Each
  track picks its program. P1 is the existing kit.
- **Three windows** that open beside the plugin: SEQUENCER (STEP pads, GRID,
  SONG, PERFORM), SWING (groove + per-track TIMING CORRECT) and PROGRAM.
- **Follows the DAW** (default) or runs on its own clock; SONG mode chains
  sequences; NEXT SEQUENCE switches at the end of the pass.
- **Recording:** REC (one pass, then OVERDUB), OVERDUB, ERASE hold, count-in,
  click, 64-step undo / redo.
- **TIMING CORRECT** per track, non-destructive: note value, swing 50–75 %,
  shift, strength, window, humanize, accent; APPLY bakes it in. Tracks can
  follow the GROOVE page instead.
- **Per-note** probability, nudge, roll, flam, accent; **NOTE REPEAT**
  following swing; **16 LEVELS** (velocity / tune / decay / filter).
- **MIDI:** drag a sequence or one track out as .mid (grid or swing); drop a
  .mid in to load it. MIDI notes 52–99 now play banks B–D.
- **8 separate stereo outputs** (Out 2–9), set per pad; mute groups 1–16.
- **17 new automatable parameters:** `seq_number`, `track_mute_1..16`. The
  15 existing IDs are unchanged.
- Tests: 104 new sequencer checks (522 total) and a processor smoke test
  (DAW-locked playback, own clock, overdub + undo, mutes, next sequence,
  state round trip, MIDI export).

## 1.4.0 addendum - 2026-12-14: MPC groove for DAW MIDI

- **SWING now works on notes from the DAW.** The odd step of each pair moves
  to SWING % of the pair, the MPC 60 / 3000 way. Checked against the "Swing MPC
  3000" grooves that ship with Live (16ths 54 %: 0.2709 beats; 71 %: 0.3542).
  Note-offs move with their notes.
- **GROOVE page** (right-click the SWING knob): SWING, GRID (8ths / 16ths /
  32nds), STEPS (free / whole % / classic 50-54-58-62-66-71-75), 96 PPQ timing
  grid, ACCENT on swung notes, EARLY (off / 25 ms lookahead / centred swing),
  LIVE (swing played pads while the DAW is stopped), LAYOUT (Classic / Hats
  only / Laid back for the bank) and TO LIVE (drag an .agr into Live's
  Groove Pool).
- **Per-pad groove in PAD EDIT:** SWING (follow / own % / off), NUDGE (±12
  ticks at 96 PPQ; early needs EARLY) and 96 PPQ (follow / on / off). The
  SWING knob in PAD EDIT sets the pad's own swing.
- EARLY reports 25 ms of extra latency to the host; off by default.

## 1.4.0 addendum - 2026-12-14: imported samples + Ableton

- **DECAY works on imported samples.** Imported pads hold at full sustain, so
  DECAY and the matrix ENV DECAY route did nothing on them. Now DECAY at or
  above its 380 ms default plays the whole slice; below it the sample fades
  out at that fraction of its own length. A pad whose sustain was lowered in
  ENV keeps the absolute decay in ms.
- **Knobs move a sample while it plays.** TUNING, FORMANT, PUNCH and STRETCH
  (and their NAM matrix routes) used to be read only when a pad was hit. Pads
  without captured memory now follow them live; captured pads keep their own.
- **Drag to Ableton.** Pull a pad out of the window to drop it, rendered as
  played (voice + MPC bus, without the NAM model), onto a Live track, the
  browser or a Drum Rack. Pull a bank chip (A-D) out to drop all 16 pads; a
  Drum Rack spreads them over its pads. Files go to
  Documents\MPC3060\Export\<date time>\, one new folder per drag.
- **Drop from Ableton.** Drop a Live Drum Rack (.adg), Simpler/Sampler (.adv)
  or clip (.alc) preset onto a pad: its samples load, keeping the Drum Rack
  note layout (C1 = pad 1). Several audio files dropped at once fill pads
  from the one they land on.

## 1.4.0 - 2026-12-10 "XL"

More accurate machine sound and the new XL console look.

- **Stock clock = original pitch.** The DAC clock was measured against
  44.1 kHz for both engines, so the MPC60 at its stock 40 kHz played every
  sample 1.7 semitones flat. The clock is now tape speed against the engine's
  own rate (MPC60 40 kHz, MPC3000 44.1 kHz). Lower the clock and the pitch
  still drops like before.
- **12-bit non-linear storage per sample.** The MPC60's 12-bit non-linear
  word (documented by Roger Linn as quieter than 12-bit linear) is now applied
  to each stored sample as it is read at the DAC clock, not to the mixed bus.
  Quantisation noise follows each pad's level and pitch the way it does on
  stored samples. The µ-law curve remains an approximation: the real curve is
  not published. The MPC3000 stores 16-bit linear. The bus stage is now the
  16-bit output DAC (MPC60: Burr-Brown PCM54HP).
- **Factory kit is sampled by the machine.** The built-in kick / snare / hat /
  perc voices are held at the DAC clock and stored in the machine word, so the
  default kit sounds like the machine too.
- **MPC3000 reads through an interpolating (oversampled-style) DAC** instead of
  the MPC60's stair-step hold.
- **Output stage matches the documented bandwidth.** MPC60: 4-pole
  reconstruction low-pass at 18 kHz (the documented response), following the
  clock down (0.45 x clock), plus light op-amp saturation; the old 9 kHz
  darkening blend is gone. MPC3000: open through 20 kHz, clean, slight low-end
  weight (voicing).
- **XL look (design map v3, plate 80 x 44).** Dark glass top deck with a
  neon signal-flow screen, LED level columns, a knob strip with coloured value
  rings, brushed-silver bottom deck, one centre pad block holding all four
  banks (A magenta, B cyan, C amber, D blue: the pad rims glow in the active
  bank colour, hits flash brighter for harder velocity), and the AMOUNT knob as
  a chrome jog wheel. Same controls and native functions as 1.3.
- Tests: 377 checks (pitch at stock clock, 18 kHz response, clock-following
  reconstruction, non-linear vs linear noise, sampled factory voices).

## 1.3.1 - 2026-12-08 "Long Play fix"

Bug-fix patch for the shipped 1.3.0 UI and DSP, plus a stronger MPC60/MPC3000
output signature.

- **ENV edits now save.** `commitEnvelope()` referenced a variable that only
  existed inside the waveform binder, so every ENV drag threw on pointer-up and
  never called `setPadState`. Decay, attack, sustain and release now commit.
- **WARP no longer stops after ENV.** The same exception skipped the drag-reset
  block, leaving `envDrag` latched forever. A later WARP drag then edited the
  envelope instead of a pin. The release path now clears drag state in a
  `finally` block, so an error can never poison the next gesture.
- **Per-pad ADSR decay reaches the voice.** `triggerVoice()` was multiplying the
  live DECAY knob by the legacy kit multiplier and ignored the captured
  `padDecayMs`, so the ENV D handle had no audible effect after capture. A
  captured pad now uses its absolute decay; uncaptured sampled pads follow the
  live knob and factory voices keep the kit multiplier. The ENV DECAY matrix
  route still scales captured pads.
- **WARP starts from real pad state.** Selecting WARP with no loaded pad detail
  now loads it instead of creating a blank pad that could overwrite the trim.
- **Engine mode re-seats the clock.** Switching to MPC3000 now sets the DAC
  clock to 44.1 kHz and back to 40 kHz for MPC60, matching the parameter spec.
- **Stronger MPC60 and MPC3000 sonics.** A new post-NAM `EngineTone` stage
  stamps the machine character back on the output: MPC60 is darker, denser and
  more saturated; MPC3000 has more low-end weight, an open top and a cleaner
  top end. The choice stays audible even with a NAM model loaded.
- Test harness extended to 366 checks with spectral checks that the two engine
  signatures stay distinct and bounded.

## 1.3.0 - 2026-12-06 "Long Play"

Feature release that gives every pad its own ADSR and fixes long samples being
cut off after the decay time.

- **Per-pad ADSR.** Each of the 64 slots stores attack (0–2000 ms), decay
  (20–4000 ms), sustain (0–100 %) and release (1–4000 ms). Sampled pads default
  to 100 % sustain so the whole trimmed file plays; factory synth voices keep
  0 % sustain and their one-shot drum shape.
- **Long samples play to the trim end.** The old envelope freed a voice when it
  crossed −80 dB, so anything longer than the 2 s decay (4 s through the matrix)
  went silent early. A voice now ends only at the trim end, the end of release,
  a choke, a steal or all-notes-off.
- **ENV editor.** A third chip beside TRIM and WARP opens an ADSR page on the
  waveform canvas. Drag the A, D, S and R handles; the info line shows the exact
  milliseconds and sustain percentage. `padDecayMs` is the stored decay.
- **MIDI note-off releases.** Pad clicks stay one-shot, but a note-off now starts
  the pad's release ramp instead of being ignored. All-notes-off still fades
  held voices. Release is applied after the voice envelope and before the bus.
- **Per-pad memory includes ADSR.** Alt-click captures attack, sustain, release
  and decay along with stretch, formant, punch, matrix and pitch. Shift-right-
  click clears the memory and the pad follows the live rig again.
- **State format v3.** Pads store `envAttackMs`, `envSustain` and
  `envReleaseMs`. v1.0–v1.2 projects load; a pad that already references a
  sample migrates to 100 % sustain, synth pads keep the one-shot default.
- No host parameters were added: the frozen 15-parameter, 15-ID contract is
  unchanged. `decay` keeps its range and now means ADSR decay toward sustain.
- Test harness extended to 361 checks with long-sample sustain, ADSR stage,
  note-off release, one-shot synth and raised-sustain cap coverage.

## 1.2.0 - 2026-11-29 "Neural Matrix"

Feature release that turns the NAM Matrix into the centre of the instrument and
retires the step sequencer.

- **Per-destination amount memory.** The seven matrix destinations each keep the
  amount the user last dialled. Switching destination restores that value, and
  the table saves with the project. The frozen `matrix_dest` / `matrix_amount`
  parameters still carry the live value, so host automation is unchanged.
- **Per-pad NAM and envelope editing.** Right-click the NAM chip to toggle PAD
  EDIT. The matrix page, DESTINATION flip and the TUNE / DECAY / STRETCH /
  FORMANT / PUNCH / AMOUNT knobs then edit the selected pad's own settings.
  Each pad stores its own destination and a separate amount for every
  destination, re-routed from its own base values so switching destination
  never compounds.
- **Factory voices are warpable.** Generated kick, snare, hat and perc voices
  now read through the same trim, warp-pin and stretch map as samples. The
  synth runs in warped virtual source time, so `timestretch`, formant, punch
  and the matrix all move the default kit.
- **NAM Matrix page replaces the sequencer.** The SEQ chip is now the NAM chip.
  Left-click opens a seven-slot bipolar matrix page on the waveform canvas;
  click a slot to select it, drag to set its amount. The internal sequencer,
  bank patterns, step grid, transport and `mpcPattern` state are removed.
  `swing` stays in the frozen parameter list but is dormant.
- **State format v2.** Projects store the matrix amount table and per-pad
  amount arrays. v1.0.x / v1.1.x projects load; old pattern data is ignored.
- Test harness updated to 334 checks with matrix memory, per-pad routing, warpable synth voices and
  non-compounding re-route coverage.
- **Documentation.** Added `Documentation/NAM-SONICS.txt`: the NAM signal
  flow, every control explained, all seven matrix destinations, per-pad
  memory behaviour, model architecture families, capture types on drums, gain
  staging, factory defaults and recipes.

## 1.1.0 - 2026-11-23 "Linn Hybrid"

Feature release merging the MPC60 and MPC3000 hardware character.

- **Blank icon fixed.** A reproducible icon generator
  (`Assets/make-icon.ps1`) now renders the charcoal MPC60 chassis, cream
  MPC3000 faceplate, green LCD strip and large `3060` numerals to
  `icon.ico` plus 1024/256/128/64/48/32/16 px PNGs. CMake wires the 256/32
  PNGs into the VST3/Standalone and the installer embeds `icon.ico`.
- **Hybrid chassis styling.** The plate is now MPC3000 cream with MPC60
  charcoal control panels, brass accents, grey rubber pads, and a recessed
  green NAM Matrix screen. The UI map geometry and DOM contract are
  unchanged.
- **Editable bank sequencer.** Each bank A-D keeps its own 16-step pattern.
  Right-click the SEQ chip to enter step-edit mode; the waveform canvas
  becomes a 16-step grid for the selected pad, click or drag to toggle
  steps, and the current step follows playback. Left-click SEQ still
  starts/stops. Pattern edits and all four banks persist with the project,
  including backward-compatible loading of v1.0.x single-pattern projects.
- **Per-pad elastic / NAM memory.** A pad can now remember its own
  timestretch ratio, formant, punch, matrix destination and amount, pitch
  and decay. Alt-click a pad to capture the current global rig into that
  pad; Shift-right-click to clear it. Pads with memory show an `M` badge
  and play with their stored values instead of the live knobs. This is in
  addition to the existing per-pad trim, warp pins, tuning, decay, gain,
  pan, choke, reverse and velocity curve, and it saves with the project.
  (DRIVE and CUTOFF remain bus-global because they process the converter /
  NAM bus, not a single voice.)
- **Punch actually punches.** Replaced the fixed 8 ms gain with a
  fast/slow transient shaper: the attack is lifted by up to ~3x while the
  sustain stays at the dry level, so the control is audible on drums and
  leaves sustained tones alone.
- **Long imports.** The import cap is now 15 minutes (was 120 s) and the
  dropped-file base64 limit is 384 MB, covering long 16/24-bit stereo WAVs.
- **More NAM / warp mods.** Per-pad matrix memory (above) joins the
  v1.0.1 full-range matrix routing, NAM input drive and post-model cutoff,
  and per-pin source-to-target warp mapping. Roadmap items that need new
  parameters or DOM controls (warp tension handles, per-pin curve types,
  16 Levels mode) are deferred to keep the frozen 15-parameter contract.
- Test harness expanded to 340 checks (bank sequencer independence,
  per-pad memory, punch transient behaviour).

## 1.0.1 — 2026-11-20

Bug-fix patch.

- **NAM Matrix amount no longer goes dead early.** Each destination now moves
  from its current value to that destination's own limit across the full
  −100…+100 % range. The old fixed-delta routing clamped at +13 % for cutoff
  (14 kHz → 20 kHz), +35 % for punch and +50 % for stretch, so the top of the
  knob did nothing.
- **Elastic stretch stays responsive to 300 %.** The matrix timestretch route
  now sweeps 25 %…300 % instead of multiplying and clamping at 3× (which made
  the STRETCH knob stop responding at 150 % with amount at +100 %).
- **ASIO support in the Standalone.** JUCE ASIO is enabled; the audio device
  selector now offers ASIO alongside WASAPI and DirectSound.
- **Warp pins now shape playback.** Each pin's source position is mapped to its
  dragged output target through a monotonic piecewise-linear map, so the
  granular engine reads the right part of the sample at the right time while
  keeping pitch. Pins compose with `timestretch` and work on trimmed pads.
- **Warp editor is clearer.** Drag a pin to move its target, Alt-click to
  delete, dashed line = source, solid line = target.
- **Real NAM inference.** `.nam` files now run through the vendored
  NeuralAmpModelerCore (WaveNet/A2, LSTM, ConvNet, Slimmable, Sequential),
  with band-limited sample-rate conversion, dual-mono chains, reported model
  latency, automatic level matching and project-path persistence. The badge
  reports LOADING / LOADED / LOAD FAILED truthfully.
- **Matrix reaches the model.** DRIVE now pushes the NAM input and CUTOFF
  shapes the post-model signal; the matrix tooltips say so.
- **Friendly NAM loading.** Drag a `.nam` file onto the NAM badge or the
  LOAD .NAM button. Dropped models are copied to `Documents\MPC3060\Models`
  and then loaded on the worker thread.
- **Warp pins stay ordered.** New pins are inserted in source order and their
  targets are clamped between neighbouring pins, so the dashed/solid lines and
  the drag limits stay consistent while editing.

## 1.0.0 — 2026-11-19

Initial Windows release.

- 16 pads × 4 banks (64 slots) with per-pad sample, trim, warp pins, tuning,
  decay multiplier, gain, pan, choke group, reverse and velocity curve
- Switchable converter: MPC 60 mode (12-bit µ-law, 40 kHz nominal) and
  MPC 3000 mode (16-bit linear, 44.1 kHz nominal, 2× oversampling)
- Variable DAC clock (8–48 kHz) with bounded clock jitter and zero-order hold
- Analog input drive, µ-law companding, 2-pole resonant lowpass and a
  lookahead limiter with a −0.3 dBFS ceiling
- Elastic warp editor: trim, up to 8 warp pins, two-grain triangular OLA
  stretch (bypassed at exactly 100 %)
- Formant body tilt (±12 st) and transient punch
- NAM Matrix with seven destinations; `.nam` model name is remembered, the
  stage runs the native saturator and the badge reports `APPROX` (no WaveNet
  inference in v1)
- 16-step sequencer with host sync or internal clock, swing, and a demo pattern
- Sample import: WAV, AIFF, FLAC, OGG (MP3 intentionally disabled)
- Copy-managed sample library under `Documents\MPC3060\Samples`
- MIDI notes 36–51 trigger pads 1–16 of the active bank
- Scalable WebView2 plate, fixed 64 × 44 cell contract, resizable with
  aspect lock
- Formats: VST3 + Standalone (Windows x64)

### Known limitations

- Time-domain OLA stretch is not a phase vocoder; large ratios show granular
  artefacts.
- Formant is a resonant body tilt, not spectral-envelope preservation.
- NAM models are labelled and routed but not inferred.
- The v1 plate exposes transport for the sequencer, not a step grid.
- The four proposed parameters (`aliased_pitch_drop`, `multi_band_pitch_lock`,
  `master_gain`, `nam_mix`) are fixed internal constants, not shipped
  parameters.
