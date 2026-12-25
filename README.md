# SECTOR 3060

[![CI](https://github.com/NutsoSix/sector-3060/actions/workflows/ci.yml/badge.svg)](https://github.com/NutsoSix/sector-3060/actions/workflows/ci.yml)

<img src="docs/icon.png" width="96" align="right" alt="">

A drum sampler and sequencer for Windows (VST3 and a standalone app with ASIO),
with a second sampler inside it. **SECTOR 3060** is the MPC 3060 drum sampler
(12-bit / 16-bit converter, CLASSIC SEQ, NAM, Ableton import) and the complete
[SECTOR-9](https://github.com/NutsoSix/sector9) legacy disk sampler engine in
one plugin. You can play an old Akai, Roland, Ensoniq, E-mu or Kurzweil
program under a drum kit, from the same pads, sequencer and bus.

![SECTOR 3060](docs/main.png)

## Download

Get **SECTOR3060-2.0.0-Windows-Setup.exe** from the
[latest release](https://github.com/NutsoSix/sector-3060/releases/latest).
It installs the VST3 instrument, the standalone app and the manuals. The full
source is on the same page.

Requirements: Windows 10/11 x64 and the Microsoft Edge WebView2 Runtime, which
comes with current Windows.

## New in 2.0.0: one sound per pad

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

## New in 1.12.1: sounds load on the pad you clicked

- **Fixed: a sound loaded right after clicking a pad could land on the pad selected before it.**
  This happened when the computer was busy. The bank buttons had the same problem.

## New in 1.12.0: MPC and S-9 on one page

- **The MPC / S-9 switch is gone: everything is on the main page at once.** Both waves, all 22
  knobs (smaller, with their values under them), the sample pool and the disk list, the S-9's DACs
  and pages, NAM, the NAM matrix and the pads.
- **New: S-9 → NAM on the main page.** The S-9 through the MPC's drive, DAC, NAM and filter. On in
  new instances; saved projects keep the setting they had.
- Pads play what PAD SOURCE says and show both sounds when a pad has two. Right-click clears the
  sound that plays, and asks when there are two.
- NAM MATRIX and GROOVE open over both waves, larger than before.

## New in 1.11.0: MPC and S-9 on one main page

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

## New in 1.10.3: black pages fixed, more Kurzweil programs

- **Fixed: the S-9 ENGINE and REF SYS pages could turn into a black box inside a DAW.** They are now
  drawn the way their own windows always were.
- **New: Kurzweil programs that play sounds from other banks on the disc.** They are
  matched through the disc's own load lists (.MAC files), as on a K2000 / K2500.
- Programs in a bank that no load list names are still left out, and so are the
  K2000's built-in (ROM) sounds.

## New in 1.10.2: more Kurzweil discs open

- **Fixed: some Kurzweil CDs gave an error when mounted.** Two more layouts are read, as
  .iso and as raw .bin: hard-disk images, where the Kurzweil disk is inside a partition,
  and ordinary computer CDs with .KRZ / .K25 / .K26 banks as files.
- Programs that use sounds from another bank on the disc are still left out. Their samples
  can be loaded.

## New in 1.10.1: disks named by their maker

- **Fixed: E-mu and Kurzweil disks, and Ableton kits, were called ROLAND** in the S-9
  ENGINE's disk browser and LIBRARY. They now say E-MU, KURZWEIL, and ABLETON. Only the
  name was wrong: the disks loaded and played as they should.
- The S-9 LIBRARY has a filter button and a group for each of the three. Long names are
  no longer cut off in its FAMILY column.

## New in 1.10.0: Anvil's sound controls on the pads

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

## New in 1.9.0: one window, modes in one click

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

## New in 1.8.0: finer velocity

- **Velocity finer than 127 steps.** When the DAW sends it (MIDI 2.0 keyboards,
  VST3 hosts with high-resolution velocity, or MIDI CC 88), the pads play it as
  it is, and the sequencer records and keeps it. Changing a note's velocity by
  hand sets a plain 1-127 value again. MIDI file export stays 1-127.
- Ordinary MIDI and existing sessions play as before.

## New in 1.7.0: FORMANT and the pad controls work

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

## New in 1.6.1: file windows open in front

- **Fixed:** file windows (samples, programs, NAM models, disk images, folders) now belong to the window they were
  opened from and come to the front. Before, one could open behind the DAW,
  and the plugin then looked frozen.
- A second click on the button shows the open file window again.
- The sound and saved sessions are unchanged.

## New in 1.6.0: REF SYS

The new **REF SYS ↗** chip (under S-9 ENGINE ↗) opens a window that plays the
whole mix, the pads and the S-9 engine, on an **ultra-high-end hi-fi rig in a
listening room**, just before the limiter: full-range towers near the front
wall, linear monoblocks, low-loss cabling. It is the same house model as Aether
NAM 0.15.0's Cab stage and the StemDrive Reference System; no product is
measured or named.

- **Room**: early reflections from the side and back walls (7 to 27 ms).
- **Stage**: width with a locked centre, so the speakers "disappear".
- **Wall Bass**: boundary bass from the front wall, 0 to +5 dB at 90 Hz.
- **Mix**, plus the ON switch. Off by default, so old sessions sound as before.

Zero latency, no compression, no added distortion. Five new host parameters
(`ref_on`, `ref_room`, `ref_stage`, `ref_wall`, `ref_mix`) come after all the
existing ones.

## New in 1.5.0: Live Envelopes

Ableton Drum Racks, Simplers and Samplers loaded onto the 3060 pads bring each
device's amp envelope, so a kit decays the way it does in Live. A decay longer
than the pad's 4 s range now plays the whole sample instead of being cut.

## 1.4.0: Disk Envelopes

A program loaded from an E-mu or Kurzweil disk onto the 3060 pads gives every
pad its zone's amp envelope (attack, decay, sustain, release). A pad below
full sustain keeps the zone's decay without freezing its other settings.

## 1.3.0: E-mu Envelopes

E-mu Emulator III programs in the S-9 ENGINE play every zone with its own
stored amp envelope (attack, hold, decay, sustain, release), as in SECTOR-9.
Before, all zones used the S-9 pad's envelope.

## One set of pads

The MPC and the S-9 share the 16 pads of every bank: one
wave with trim, warp, envelope and loop, and both engines' controls on the same
sound. Any pad can be a key, and the keys play a disk program or a pad's sound.
Projects from before 2.0.0 that use the S-9's own pads open as they were, with a
**MERGE** button.

## What it does

**The 3060 drum sampler**
- 4 programs of 64 pads (4 banks of 16). Every pad has trim, an elastic warp
  editor, ADSR, punch, formant, stretch and mute groups.
- **MPC 60 / MPC 3000 engines**: 12-bit non-linear or 16-bit linear storage,
  a variable DAC clock (8-48 kHz), stair-step or smoothed reading, and the
  analog output stage of each.
- **Bus**: drive, converter, jitter, a **NAM** model (`.nam`) or native
  saturator, a resonant lowpass and a limiter. The NAM Matrix lets the model's
  level move stretch, formant, punch, pitch, cutoff, drive or decay.
- **Groove**: MPC-style swing on DAW MIDI and per pad, 96 PPQ, nudge, accent,
  and `.agr` export to Ableton's Groove Pool.
- **CLASSIC SEQ**: a built-in sequencer in the old MPC split of programs and
  sequences. It has 16 tracks per sequence, step, grid, perform and song views,
  timing correct, note repeat, 16 levels and `.mid` drag in and out. It
  follows the DAW or runs free, in its own windows.
- **8 stereo aux outputs** for separate pads.
- **Ableton Live files**: drop `.adg`, `.adv`, `.alc`, `.als` and `.agr` files
  in. Drum Racks load as kits, sets load as sequences.
- **LIBRARY**: one browser for Ableton's libraries, your sample folders and
  sampler disk images, with history and undo.

**The S-9 ENGINE (SECTOR-9)**

![S-9 ENGINE](docs/s9-engine.png)

- Reads Akai S900 / S1000 / S3000, Roland S-50 / S-550 / S-7xx, Ensoniq
  EPS / ASR, E-mu III / IV and Kurzweil K2000 disks and CD images, and plays
  their programs keymapped with every layer.
- Its full set of pages: pads and keys, LAYERS, CHOP, STRETCH, DAC / PREAMP
  machines, MOD, PRINT and its own LIBRARY, with about 220 host parameters.
- MIDI channel 2 plays S-9, and a sequencer track can play it. **THROUGH THE
  3060 BUS** sends it through the 3060 drive, converter and NAM as well.

The full manual is in [docs/USER_MANUAL.md](docs/USER_MANUAL.md). A guide to
the sound and a first-beat walkthrough are in
[docs/SOUND-AND-USE.txt](docs/SOUND-AND-USE.txt). Both are also installed with
the plugin.

## Build from source

The full source is in this repository; see [BUILD.md](BUILD.md). You need
Visual Studio 2022, CMake and JUCE 9.0.1. Every release also carries the same
source as `SECTOR3060-x.y.z-source.zip`. GitHub Actions builds it and runs the
tests on every push.

## License

GNU AGPLv3, see [LICENSE](LICENSE). JUCE is used under its AGPLv3 option.
The source of every release is attached to it. Third-party components are
listed in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

MPC, Akai, Roland, Ensoniq, E-mu, Kurzweil and Ableton are trademarks of their
owners. SECTOR 3060 is not affiliated with, endorsed by or licensed from them.
