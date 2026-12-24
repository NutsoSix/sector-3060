# SECTOR 3060

Vintage drum sampler: 16 pads × 4 banks, a 12-bit µ-law / 16-bit linear
converter running at a variable DAC clock, a per-pad elastic warp and ADSR
editor and a NAM Matrix page with per-destination memory. Windows VST3 +
Standalone, WebView2 UI, JUCE 9.

## Build

```
node bin/apc.js build SECTOR3060      # from the repo root
```

Installs to the user VST3 folder and `%LOCALAPPDATA%\Programs\SECTOR 3060`.
The UI is embedded as `BinaryData::index_html`, so there is no external file to
ship.

## Sound path

```
pad hit → voice: read at the DAC clock (MPC60 stair-step hold / MPC3000
          interpolated) → stored word (12-bit non-linear / 16-bit)
        → pitch / trim / reverse / punch / ADSR
        → ANVIL strip, on the pads that have it on: noise / click → filter → steel
          → folder + drive → transient (dsp/AnvilStrip.h, off by default)
        → bus: drive → 16-bit DAC → NAM (or native) → engine output stage
        → 2-pole LPF → (+ S-9 engine) → REF SYS reference system (v1.6.0, off
          by default) → limiter
```

* **Storage (v1.4).** MPC60 mode holds every stored sample value in a 12-bit
  non-linear word (µ-law approximation; the real curve is unpublished), so
  quantisation noise follows each voice. MPC3000 stores 16-bit linear. Bit
  depth still drops below 0 st pitch in MPC60 mode (spec option, not hardware
  behaviour). Factory voices are sampled at the DAC clock too.
* **DAC clock.** Tape speed against the engine's own rate: 40 kHz (MPC60) and
  44.1 kHz (MPC3000) play at the original pitch. Jitter modulates only the
  hold interval (≤ 1 %, 20 ms smoothing), so average pitch never drifts.
* **Output stage.** MPC60: 4-pole reconstruction low-pass at
  min(18 kHz, 0.45 × clock), matching the documented 18 kHz response, plus
  light op-amp saturation. MPC3000: open through 20 kHz, clean, a little
  low-end weight.
* **Limiter.** 1 ms lookahead at −0.3 dBFS with fixed latency reported through
  `setLatencySamples`.

Hardware sources: Roger Linn Design museum page and MPC 3.10 FAQ (MPC60
40 kHz, 12-bit non-linear), Music Technology Apr 1988 (18 kHz response), Sound
On Sound MPC3000 review (16-bit, 44.1 kHz).

## Elastic warp

`timestretch` engages a two-grain triangular overlap-add stretcher
(`Source/dsp/Voice.h`). Grains read at the pitch-matching rate while the grain
starts advance at `hop * inc / stretch`, so duration scales by the stretch
factor and pitch stays put. At exactly 100 % with no warp pins the OLA path is
bypassed and the original zero-order-hold playback is used, so the stock sound
is untouched.

Warp pins are real: each pin maps a **source position** in the sample to an
**output target time**. The engine builds a monotonic piecewise-linear map in
trim-relative coordinates and starts each grain from the mapped source position,
so moving a pin changes when that part of the sample plays without changing its
pitch. Pins compose with the global `timestretch` control. The editor draws the
source as a dashed pink line and the target as a solid amber line.

Factory synth voices (kick, snare, hat, perc) are warpable too. They run in
warped virtual source time derived from their decay, so trim, pins,
`timestretch`, formant, punch and the matrix all move the default kit even
before a sample is loaded.

This is time-domain OLA, not a phase vocoder — fast ratios and extreme pin
moves on tonal material will show the usual granular artefacts. That is
intentional for a 12-bit sampler, but it is an approximation, not transparent
stretching.

## Formant (approximation)

A time-domain sampler cannot move a spectral envelope, so `formant` drives a
resonant body tilt around 900 Hz (±12 st, clamp 180 Hz – 5.2 kHz) rather than
true formant preservation. It is audible, repeatable and bounded, but it should
not be described as formant shifting.

## NAM matrix

Real NAM inference is implemented using the vendored
`_tools/NeuralAmpModelerCore` (the same core as Aether NAM). The selected
`.nam` file is parsed on a worker thread, converted to the host rate with a
windowed-sinc converter when needed, and run as two independent mono chains so
the stereo bus keeps its image. Model latency is included in
`setLatencySamples`.

| status | badge |
| --- | --- |
| no model | `NAM: NO MODEL — NATIVE DSP` |
| loading | `NAM: <MODEL> · LOADING` |
| loaded | `NAM: <MODEL> · LOADED` |
| failed | `NAM: <MODEL> · LOAD FAILED` (hover for the reason) |
| cleared | `NAM: BYPASSED · NATIVE DSP` |

WaveNet/A2, LSTM, ConvNet, Slimmable and Sequential files are supported. A
model can be chosen with **LOAD .NAM** or by dragging a `.nam` file onto the
status badge / load button; dropped files are copied to
`Documents\SECTOR3060\Models` before loading. Files without loudness metadata are
level-matched with a short probe so a hot model does not swamp the limiter. The model name and absolute path are stored with
the project, so a reopened session reloads the same file; a missing file leaves
the native saturator in place and reports the failure.

The matrix destinations now have somewhere real to go: **DRIVE** pushes the
signal into the NAM input, while **CUTOFF** is the post-model filter. PITCH,
DECAY, PUNCH, FORMANT and TIMESTRETCH remain per-voice controls. With no model
loaded the bus falls back to the native asymmetric saturator, and the badge
never claims otherwise.

Each of the seven destinations remembers its own amount. Switching destination
restores that destination's amount instead of carrying one value across all
seven; the table is saved with the project. The frozen `matrix_dest` and
`matrix_amount` parameters still carry the live value, so host automation keeps
working.

## NAM Matrix page

The former SEQ chip is now the **NAM** chip. Left-click opens a seven-slot
bipolar page on the waveform canvas:

```
STR  FRM  PCH  PIT  CUT  DRV  DEC
```

* Click a slot to select it; drag to set its amount from −100 % to +100 %.
* Right-click the NAM chip to toggle **PAD EDIT**. The page, DESTINATION flip
  and the TUNE / DECAY / STRETCH / FORMANT / PUNCH / AMOUNT knobs then edit the
  selected pad's own stored values. Each pad keeps its own destination and a
  separate amount for every destination.
* Alt-click a pad to capture the global rig; Shift-right-click to clear it.
  DRIVE and CUTOFF remain bus-global because they process the converter / NAM
  bus, not one voice.
* The internal sequencer, bank patterns, step grid and transport are gone.
  `swing` remains in the frozen 15-parameter list but no longer drives
  playback. Projects from v1.0.x / v1.1.x load; their pattern data is ignored.

## Samples

* Accepted on import: WAV, AIFF, FLAC, OGG. **MP3 is deliberately disabled** in
  v1 (see `PluginProcessor::importSampleFile`).
* Imports up to **15 minutes** per pad; dropped files up to 384 MB (covers long
  16/24-bit stereo WAVs).
* Files are copied into `Documents\SECTOR3060\Samples\<md5-8>.<ext>` and referenced
  by name; a missing file marks the pad and falls back to the synth voice.
* Drag a file onto a pad, or use LOAD. Right-click a pad to clear it.
* **Alt-click a pad** to capture the current timestretch / formant / punch /
  matrix / pitch / decay and ADSR settings into that pad (an `M` badge appears).
  **Shift-right-click** clears the memory and returns the pad to the live
  global knobs. Per-pad memory saves with the project.

## Envelope (Long Play)

Every pad has its own ADSR: attack 0–2000 ms, decay 20–4000 ms, sustain 0–100 %
and release 1–4000 ms. The ENV chip opens a curve editor on the waveform canvas
with draggable A / D / S / R handles.

* Sampled pads default to **100 % sustain**, so the whole trimmed file plays.
  Factory synth voices default to **0 % sustain** and keep their one-shot drum
  decay. All sampled pads loaded before v1.3 migrate to 100 % sustain.
* A voice ends at the trim end, the end of release, a choke, a steal or
  all-notes-off — not when the envelope crosses a level. Long samples are no
  longer cut off after the decay time.
* A pad click is one-shot. MIDI note-off starts the release ramp.
* Until a pad is captured, its decay follows the live DECAY knob. Dragging the
  D handle on an uncaptured pad captures it (an `M` badge appears), so the
  per-pad decay edit sticks.
* The envelope runs before the bus, so the converter and NAM model hear the
  shaped attack and release.

## MIDI

Notes 36–51 map to pads 1–16 of the active bank. Velocity is scaled by the pad
velocity curve; pad choke groups are honoured. Note-off starts the pad release;
all-notes-off releases every voice.

## UI contract

`Design/v3-ui-map.json` ("XL", 80 × 44 plate) is the layout source of truth for
v1.4. v2 remains the frozen contract for v1.3, v1 for v1.0–v1.2.
`Source/ui/public/index.html` is **generated** by `Source/ui/build-index.js`
from the newest versioned map plus `theme.css` and `app.js`, with all CSS/JS
inlined. Edit the sources, then:

```
node plugins/SECTOR3060/Source/ui/build-index.js
node scripts/ui-lint.js SECTOR3060 --map v3-ui-map.json
```

Do not hand-edit `index.html`.

## Tests

Headless contract tests live in `Tests/SECTOR3060Tests.cpp` and cover what
pluginval cannot see: the 15-parameter contract, converter quantisation, the
matrix routing table, per-destination amount memory, per-pad re-routing, the
limiter ceiling, jitter bounds, granular stretch, elastic warp pins, per-pad
elastic memory, per-pad ADSR, long-sample sustain, note-off release, the punch
transient shaper and the lock-free pad/sample stores.

```
cmake --build build --config Release --target SECTOR3060Tests
build/plugins/SECTOR3060/SECTOR3060Tests_artefacts/Release/SECTOR3060Tests.exe
```

377 checks, exit code 0. `node bin/apc.js build SECTOR3060` still runs pluginval
but does not build the console target, so run the command above after a DSP
change.

`Tests/SECTOR3060NamSmoke.cpp` loads a real model through the same loader the
plugin uses and runs both chains:

```
cmake --build build --config Release --target SECTOR3060NamSmoke
build/plugins/SECTOR3060/SECTOR3060NamSmoke_artefacts/Release/SECTOR3060NamSmoke.exe ^
  _tools/NeuralAmpModelerCore/example_models/wavenet.nam
```

## Open decisions

Not yet approved by the user, currently fixed as internal constants (they are
**not** shipped parameters):

| proposed | current value |
| --- | --- |
| `aliased_pitch_drop` | always on |
| `multi_band_pitch_lock` | always on |
| `master_gain` | 0 dB |
| `nam_mix` | 1.0 |

Also unresolved: the sample library policy (copy-managed today) and the
product name — the plugin ships as "SECTOR 3060" with no Akai branding. The
sequencer was removed in v1.2.0; the NAM Matrix page replaces it.
