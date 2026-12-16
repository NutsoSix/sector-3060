# MPC3060 — Creative Brief

## Hook

**"The drum machine that never shipped."** MPC3060 is a hybrid vintage drum sampler:
the 12-bit companding grit of the MPC60, the 16-bit linear clarity of the MPC3000, and an
AD7548 multiplying-DAC emulation with a variable master clock — wrapped around a modern
elastic-audio warp editor and an optional NAM (Neural Amp Modeler) saturation stage.

## Description

MPC3060 is a 16-pad / 4-bank drum sampler and character processor for Windows VST3.
Every pad either plays an imported user sample or a synthesized vintage drum voice, then
runs through a fixed hardware-modeled signal path: trim/warp → clock-resampled playback →
velocity/decay envelope → analog drive → converter (12-bit companded or 16-bit linear) →
NAM stage → 2-pole analog lowpass → master bus + peak limiter.

**Sonic goal:** the punchy lower-mids, stair-stepped highs and clock-jitter haze of a
Roger Linn-era sampler, with the clean headroom of a 16-bit machine available on the same
panel — plus tempo-locked elastic stretching that the original hardware could never do.

**Behavior:**

- **Engine mode** switches the whole converter topology between MPC60 (12-bit µ-law
  companding, 40 kHz clock, no oversampling) and MPC3000 (16-bit linear, 44.1 kHz, 2x
  oversampling).
- **Master DAC clock** is continuously variable 8 kHz – 48 kHz. Lowering it slows and
  aliases playback the way a real sample-clock change does (tape-speed + stair-step hold),
  not the way a clean resampler does.
- **AD7548 companding** and **DAC clock jitter** are continuously variable from clean to
  destroyed.
- **Elastic warp editor**: draggable trim in/out points plus warp pins that map source
  position to output time, with transient-preserving stretching, formant shift and
  transient punch.
- **NAM matrix**: a bipolar modulation amount routed to one of seven destinations
  (timestretch, formant, punch, pitch, cutoff, drive, decay), optionally colored by a
  loaded `.nam` neural model.
- **16-step sequencer** with 960 PPQ Roger Linn swing, host-transport sync, and per-step
  velocity.
- **16 velocity pads × 4 banks** (A–D), General-MIDI drum mapping (notes 36–51), Web MIDI
  input, and drag-and-drop sample import.

**Character references:** Akai MPC60 (Roger Linn / AD7548), Akai MPC3000, E-mu SP-1200
(clock-down grit), modern elastic-audio tools (Ableton warp modes).

## Visual Aesthetic

Dark studio hardware, not a soft-synth panel:

- Charcoal chassis, amber/green backlit monochrome LCD, engraved-style mono labels.
- 4×4 chunky pads in classic Akai orientation (13–16 top row, 1–4 bottom row), pad 1 at
  bottom-left, with velocity LED per pad.
- Canvas waveform editor with green trim line, red out line, magenta warp pins and elastic
  tension lines.
- Amber primary, cyan/fuchsia accents reserved for neural/elastic features.
- Everything on the APC rem/cell plate grid (see `.agents/rules/ui-layout-system.md`).

## Platform and UI

- Windows 10/11, VST3 + Standalone (no CLAP — user decision).
- UI framework: **WebView2** (user decision; the supplied React prototype is the visual
  reference and is re-authored as a single inline-file WebView UI).
- Instrument: MIDI in, stereo out, no audio input in v1 (sampling is file-based).

## Provenance

Inputs supplied by the user:

1. A working single-file React prototype (`AkaiMPC3060Web`) covering pads, wave editor,
   matrix, converter controls, sequencer and cloud-sample browser.
2. A complete engineering specification: DSP signal flow, parameter table, µ-law
   companding math, clock/pitch formula, pad/MIDI map.

This brief is a direct transcription of those two artifacts plus the user's framework and
format decisions. Where the prototype and the specification disagree, the specification
wins and the difference is recorded in `architecture.md`.

## Scope boundaries

- **In v1:** all 15 spec parameters, 16 pads × 4 banks, trim + warp + elastic stretch,
  converter/DAC models, NAM stage with graceful fallback, sequencer, MIDI, WebView UI,
  state persistence.
- **Deferred:** real-time audio input sampling/recording, cloud sample browser / network
  fetch, MPC3000 "sound stack" multi-sample layering, per-pad FX sends, macOS/AAX builds.
