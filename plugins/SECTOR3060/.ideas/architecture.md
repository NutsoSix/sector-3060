# MPC3060 — DSP Architecture Specification

Scope: Windows VST3 + Standalone instrument (MIDI in, stereo out), JUCE 9, WebView2 UI,
no CLAP. Derived from `.ideas/creative-brief.md` and `.ideas/parameter-spec.md`.

---

## 1. Core Components

| # | Component | Responsibility |
| :-- | :--- | :--- |
| C1 | `SampleStore` | Owns decoded `AudioBuffer`s + peak/transient analysis; copy-managed sample library; lock-free hand-off to voices |
| C2 | `PadModel` | Per-pad state (trim, markers, tuning, decay, gain, pan, choke, curve) as an immutable snapshot |
| C3 | `VoicePool` | 32 one-shot voices, retrigger/choke/steal policy, sample-accurate start offsets |
| C4 | `ClockResampler` | Variable-rate read pointer, master-clock tape-speed, ZOH stair-step, jitter, anti-alias policy |
| C5 | `Envelope` | Per-pad ADSR: attack 0–2000 ms, decay 20–4000 ms, sustain 0–100 %, release 1–4000 ms. One-shot by default; MIDI note-off starts release. Per-pad decay multiplier still applies. |
| C6 | `ElasticEngine` | Trim slicing, warp-marker time map, WSOLA stretch, formant shift, transient punch, LRU cache, worker thread |
| C7 | `DriveStage` | Input gain (dB) + oversampled soft saturation |
| C8 | `ConverterStage` | MPC60 12-bit µ-law companding / MPC3000 16-bit linear + dither + clock jitter artifacts |
| C9 | `NamStage` | `.nam` parsing, WaveNet inference or documented approximate saturator fallback |
| C10 | `OutputFilter` | TPT state-variable 2-pole lowpass, log cutoff, Q 0.5–10 |
| C11 | `MasterBus` | Gain, 1 ms lookahead peak limiter, metering, PDC latency reporting |
| C12 | `NamMatrix` | Per-destination amount memory (7 floats, atomic), CSV persistence, per-pad base/effective routing |
| C13 | `MidiMapper` | Note 36–51 → pads, velocity curve, optional bank follow, choke handling |
| C14 | `WebBridge` | 15 parameter relays + native functions (samples, peaks, pad state, NAM, matrix, meters) |

---

## 2. Processing Chain

Per spec, with the converter on the bus (see §9.4 for the rationale and the A/B test):

```
Pad trigger ──► [C6 ElasticEngine: trim + warp + stretch]  (pre-rendered, worker)
                        │
                        ▼
             [C4 ClockResampler: pitch + master clock + ZOH + jitter]
                        │
                        ▼
             [C5 Envelope: velocity × ADSR]
                        │
                        ▼
        ── voice sum (32 voices, per-pad gain/pan) ──
                        │
                        ▼
             [C7 DriveStage: +0…20 dB → saturation]
                        │
                        ▼
     [C8 ConverterStage: 12-bit µ-law compand / 16-bit linear]
                        │
                        ▼
             [C9 NamStage: neural or approximate]
                        │
                        ▼
             [C10 OutputFilter: 2-pole LPF 1–20 kHz, Q 0.5–10]
                        │
                        ▼
        [C11 MasterBus: gain → 1 ms limiter → out]
```

`processBlock` outline:

1. Drain MIDI → velocity-scaled pad triggers with sample offsets. There is no internal
   sequencer in v1.2.0; the host playhead is not required.
3. Snapshot parameters once into a POD `Params` struct (no `AudioProcessorValueTreeState`
   access per voice).
4. Render voices in `RenderContext` blocks (sub-blocks at event boundaries).
5. Run bus stages in order.
6. Update meters/atomics; clear unused channels for mono hosts.

---

## 3. Voice Architecture

- **Pool:** 32 preallocated voices. A pad is monophonic by default (retrigger fades the
  previous voice over 2 ms), matching hardware pad behavior; a "poly pad" flag is not in
  v1 scope.
- **Voice steal:** prefer released voices, then the quietest, then the oldest. Never
  allocate or free during steal.
- **Choke groups:** 1 = closed/open/pedal hat (pads 8/9/10), 2 = user-assignable. Choking
  applies a 5 ms release to the victim.
- **Sample access:** voices hold `std::shared_ptr<const SampleBuffer>`; replacement swaps
  on the message thread and the old buffer is destroyed there, never on the audio thread.
- **Start offset:** MIDI offsets are honored per sub-block, not quantized to the
  block boundary.
- **Trim:** `startSample = floor(trimStart × len)`, `endSample = floor(trimEnd × len)` with
  a 2 ms fade-in/out to avoid clicks when trim points sit on non-zero crossings.

### 3.1 Amplitude envelope (v1.3)

- **Stages:** linear attack → exponential decay toward sustain → sustain hold → exponential
  release. The envelope is applied per voice before the bus, so the NAM stage sees the
  shaped signal and the DRIVE destination responds to it.
- **Voice lifetime:** the envelope no longer frees a voice at −80 dB. A voice ends at the
  trim end, at the end of release, on choke, steal or all-notes-off. This is the fix for
  long samples that used to disappear after the decay time.
- **One-shot by default:** a pad click plays through to the trim end even if the mouse is
  released. MIDI note-off starts the release ramp; a per-pad gate flag is not in v1.3
  scope.
- **Defaults:** sampled pads sustain 100 % (play through), factory synth voices sustain 0 %
  (current one-shot drum decay). Attack 0.8 ms, release 5 ms, decay follows the frozen
  `decay` parameter until the pad is captured into elastic memory.
- **Storage:** `PadSnapshot::envAttackMs`, `envSustain`, `envReleaseMs`; `decayMs` is the
  captured ADSR decay. All four round-trip through the pad ValueTree and the JSON bridge.

---

## 4. Clock, Pitch and Converter Math

### 4.1 AD7548 µ-law companding (MPC60)

The spec's curve is correct as a pair; the prototype's `pow(|y|, 0.88) → ×1.05` is a
different curve and is **not** shipped as AD7548.

```
μ        = 512 × compand/100                     (compand in 0…100)
compress: c = sgn(x) · ln(1 + μ|x|) / ln(1 + μ)
quantize: c_q = round(c · N) / N                 N = 2^(bits_eff − 1)   (2048 at 12-bit)
expand:   x' = sgn(c_q) · ((1 + μ)^|c_q| − 1) / μ
blend:    y = (1 − w)·x_lin + w·x'               w = compand/100
```

- `compand = 0` must be bit-exact bypass to linear quantization (no residual coloration).
- Compress and expand are implemented as 4096-entry LUTs built in `prepareToPlay`
  (μ changes only when `compand` changes → rebuild off the audio thread, swap atomically).
- Quantization happens **in the companded domain**, then expansion — this is what produces
  the characteristic low-level resolution loss instead of plain distortion.
- `bits_eff` when `aliased_pitch_drop` is on and total pitch shift is negative:
  `bits_eff = clamp(round(bits × (1 + min(0, pitchSt)/24 × 0.5)), 4, bits)` (12 → 6 at
  −24 st), mirroring the prototype's `clockDownscaling`.

### 4.2 MPC3000 linear mode

- 16-bit quantization, TPDF dither at −96 dBFS (inaudible but avoids idle tones), 2x
  oversampling around the quantization stage, and a gentle 0.45·fs lowpass after it.

### 4.3 Playback rate

```
step = (sourceRate / hostRate) · 2^(pitchSemitones / 12) · (masterClockHz / 44100)
pitchSemitones = tuning + padTuning + matrixPitchMod
```

The `masterClockHz / 44100` term is deliberately a *tape-speed* term: it changes pitch and
duration together, like re-clocking a real DAC, rather than time-stretching. `sourceRate /
hostRate` keeps imported 48 kHz files in tune.

- **Interpolation:** 4-point Hermite when `rate ≤ 1.0`; zero-order hold (stair-step) when
  `aliased_pitch_drop` is on and `rate < 1.0` — no anti-alias filter, because the aliasing
  *is* the sound. MPC3000 mode always interpolates.
- **DAC stair-step:** an explicit fractional hold accumulator at `masterClockHz`
  (`holdSamples = hostRate / clockHz`, 1.3–6 samples typical) so clock-down artifacts
  persist even at unity pitch.

### 4.4 Clock jitter

- One jitter source per plugin instance, not per voice: sum of two slow LFOs
  (0.13 Hz, 0.7 Hz) and lowpass-filtered noise (one-pole, ~200 Hz) in ±1.
- Depth `depth = (dac_jitter/100) × 0.01` (≤ 1 % rate deviation) modulates the ZOH hold
  interval only — not the envelope, not the bus — so it reads as clock noise, not detune.
- Jitter depth is smoothed over 20 ms; enabling jitter at 100 % must never produce
  dropouts. Bit-exact bypass at 0 %.

---

## 5. Elastic Engine (trim, warp, stretch, formant, punch)

### 5.1 Offline, not real-time

Stretching runs on a worker thread and is cached; the audio thread only ever reads a
finished buffer. This is the same model as the prototype (`processAlienNeuralTimeStretch`
runs once per trigger) but correct about allocation and threading.

- Cache key: `sampleId | ratio(3dp) | formant | punch | warpHash | engineMode`.
- LRU of 32 stretched buffers, freed on the message thread.
- `stretch.status` drives a small "WORKING" badge; if a buffer is not ready the voice plays
  the unstretched slice (never block, never silence a pad).
- Stretch jobs are debounced 250 ms after the last parameter/marker change so dragging a
  warp pin does not queue 60 jobs.

### 5.2 Algorithm: transient-aware WSOLA

- Hann window 2048, synthesis hop 512, analysis hop `512 / ratio`, OLA normalized by the
  summed window.
- Grain search ±256 samples using normalized cross-correlation against the previous grain
  tail (WSOLA alignment) — this is what the prototype's naive overlap-add lacks, and it is
  the difference between "phasey mush" and usable drum stretching.
- **Transient protect:** energy-flux onset detector (64-sample frames, 2× previous frame +
  floor). On an onset frame, skip correlation search, use a short 128-sample crossfade, and
  apply the punch gain — preserving attack sharpness is the whole point for drums.
- **Ratio limits:** 0.25×–3.0× internally (spec UI range 25–300 %). Beyond 2× on tonal
  material the result is intentionally gritty.

### 5.3 Warp markers

- Markers `{position, targetTime}` build a monotonic piecewise-linear map
  `targetTime → sourcePosition`; clamp on drag so `position` stays sorted and monotonic.
- The engine reads source positions through this map, so pins stretch locally while the
  global ratio still applies.
- Dragging a pin updates UI state at 60 Hz and commits to the engine on mouse-up (plus the
  250 ms debounce).

### 5.4 Formant shift

- Target implementation: STFT (2048 / 512, Hann) with cepstral envelope separation
  (40-coefficient lifter), envelope warped by `2^(formant/12)`, fine structure preserved,
  phase carried by overlap-add with identity phase locking.
- Fallback if the STFT path slips: resample by the formant ratio then WSOLA back to
  length (documented as approximate, and the UI must not claim formant accuracy).
- `multi_band_pitch_lock` (if approved) switches the envelope separation between full-band
  and 3-band (low/mid/high) warping.

---

## 6. NAM Stage

### 6.1 Real inference, honest fallback

The prototype's "NAM" is `tanh(x·(1.2 + warmth·0.8))` blended with the drive curve. That is
a *parametric* saturator, and shipping it labeled as neural inference would be dishonest.
The architecture therefore has two clearly separated paths:

- **Neural path** (`nam.status = loaded`): parse the `.nam` JSON, build a WaveNet graph, run
  per-sample dilated convolutions with preallocated ring buffers.
  - Supported: `architecture: "WaveNet"` (dilated conv / conv1x1 stacks, `tanh` or
    `LeakyReLU` activations, `conv1d` or `conv1x1` head, `head_scale`), and `"Linear"`.
  - `"LSTM"` is parsed and reported but runs the fallback in v1 → `nam.status = approx`.
  - Model sample rate must equal the host rate; otherwise resample in/out and show a
    warning. 48 kHz models are the supported default.
  - Apply metadata `input_level` / `output_level` (dB) when present; otherwise a fixed
    −12 dB input trim and `nam_mix` for taste.
  - CPU guard: measure per-block time in the first second; if the model exceeds 40 % of the
    block budget, auto-bypass with `nam.status = approx` and a UI notice rather than
    glitching.
- **Fallback path** (`nam.status = approx|none`): 2x-oversampled tanh + 3rd-order polynomial
  blend with `warmth` / `bite` coefficients, followed by a DC blocker. This is what plays
  when no model is loaded — and it must sound good on its own.

### 6.2 Placement and levels

- NAM sits after the converter and before the LPF, exactly as specified. That means the
  model sees already-quantized material; models trained on clean input will sound more
  aggressive than in a guitar-amp context, which is intended here.
- `nam_mix` (if approved) crossfades stage input/output; 0 % = bypass with zero CPU cost.
- `.nam` files are referenced by absolute path in state and copied into the plugin sample
  library on import (models are small; embedding in state is allowed under 8 MB).

---

## 7. Filter, Drive, Limiter, NAM Matrix, MIDI

- **Filter:** TPT SVF lowpass (juce `StateVariableTPTFilter` or hand-rolled), cutoff mapped
  log 1–20 kHz, Q 0.5–10, smoothed 20 ms, matrix-modulated with `matrix_amount` into cutoff
  (clamped 100 Hz–20 kHz).
- **Drive:** gain `10^(drive/20)`, then a 2x-oversampled asymmetric tanh with DC blocker.
  Drive is pre-converter so the compander reacts to it (authentic order).
- **Limiter:** 1 ms lookahead, 0.5 ms attack, 80 ms release, −0.3 dBFS ceiling, 4x
  oversampled peak detection. Latency = lookahead + OS group delay, reported via
  `setLatencySamples` and compensated. When the limiter is bypassed latency drops to 0 and
  the host is re-notified (avoid mid-stream changes; expose it as a construction-time
  decision instead).
- **NAM Matrix memory:** the seven destinations each keep the amount last dialled in
  `NamMatrix` (atomic floats, message-thread writes). `matrix_dest` and `matrix_amount`
  remain the only automatable carriers of the live routing; switching destination restores
  the remembered amount through `setValueNotifyingHost`. Per-pad routing copies the table
  into `PadSnapshot::matrixAmounts` and recomputes the effective value from the pad's base
  values, so a destination change never compounds. `swing` is retained in the frozen
  parameter list but is dormant because the sequencer was removed in v1.2.0.
- **MIDI:** notes 36–51 → active bank pads 0–15; optional bank-follow maps 36–99 across
  banks A–D (default off, because most controllers only send 36–51). Velocity →
  `(vel/127)^curve` per pad. Note-off starts the pad's release ramp; a pad click stays
  one-shot. All-notes-off and host `reset()` stop voices with a 5 ms fade. CC sustain is
  ignored.

---

## 8. Sample Store and State

- **Import:** file picker, native drag-drop, and multi-file drop spread `(startPad + i) % 16`.
  Decoding uses `juce::AudioFormatManager` on a background thread; the pad shows a loading
  state, then swaps in the buffer.
- **Library:** on import the original file is copied to
  `%USERPROFILE%\Documents\MPC3060\Samples\<sha1-8>.wav` (converted to WAV/float only if
  the source codec is not stable to re-read) and `sampleRef` stores the relative name.
  This makes presets portable across projects without embedding megabytes in state.
- **Missing samples:** pad renders as `MISSING SAMPLE` and falls back to its synth voice;
  no crash, no silent drop.
- **State tree:**
  `ROOT { PARAMS (APVTS XML), PADS { PAD×16 { attrs, MARKERS } }, MATRIX (CSV amounts), NAM { path, enabled, mix }, LIBRARY { version } }`
- **Restore:** parameters apply immediately; sample decode is queued and voices stay silent
  for that pad until ready. Restore never allocates on the audio thread.
- **State version 3 (v1.3):** each `PAD` carries `envAttackMs`, `envSustain` and
  `envReleaseMs` in addition to `padDecayMs`. v1.0–v1.2 projects load with defaults; a
  pad that already references a sample but has no stored sustain migrates to 100 %.
- **Banks:** 64 slots exist in the model (4 × 16). v1 UI edits bank A fully and allows the
  other banks to hold independent pad state; `activeBank` is UI/session state.

---

## 9. WebView UI Architecture

### 9.1 Constraints

- One `Source/ui/public/index.html` with **all CSS and JS inline** (APC webview-008/011).
  The React/Tailwind prototype is *re-authored*, not embedded: no React runtime, no CDN,
  no external modules, no Tailwind.
- Layout follows `.agents/rules/ui-layout-system.md`: rem/cell plate, absolute positioning,
  `apc-ui` catalog components vendored into `Source/ui/public/apc-ui/`, no `px` in authored
  markup, `ui-map.json` is the design contract and is consumed read-only at impl time.
- Canvas re-fit through `apc-fit.js` `fitCanvas()` with DPR transforms.

### 9.2 Native bridge

- **Relays (automatable):** the 15 parameters as `WebSliderRelay` / `WebToggleButtonRelay` /
  `WebComboBoxRelay`, created before `WebBrowserComponent`, attachments after (template
  order rule).
- **Native functions (non-automatable state):**
  `getPadState(i)`, `setPadState(i, json)`, `loadSamplesForPad(i)`, `clearPad(i)`,
  `clearAllPads()`, `auditionPad(i, velocity)`, `getPeaks(i, buckets)` (returns peak
  min/max arrays for the waveform canvas), `loadNamModel()`, `clearNamModel()`,
  `getNamInfo()`, `getMeter()`, `getMatrixState()`, `selectMatrixDest(dest)`,
  `rememberMatrixAmount(amount)`, `setBank(bank)`.
- **Peaks:** computed once per sample and cached as a 3-level mipmap; the UI never receives
  raw audio.
- **Drag & drop:** the editor implements `juce::FileDragAndDropTarget` for OS-level drops on
  the window, plus HTML5 drag events on pads for in-page file drops where WebView2 provides
  `File` objects; the "LOAD FILE" button is the always-reliable path.
- **Focus hygiene:** keyboard pad mapping only fires when the webview does not have a text
  input focused (the prototype's global listener would break typing).

### 9.3 Visual modules (design phase will lock exact cells)

Masthead + engine toggle · LCD readout · converter/engine panel · NAM matrix panel · sample
pool · cloud tab removed · 4×4 pad grid with remove badge · waveform/warp editor · NAM Matrix
page (seven bipolar slots, per-pad edit) · VU meter.

### 9.4 Converter topology decision

The spec diagram places drive/converter/NAM/filter *after* the per-pad envelope and before
the master bus, i.e. one bus converter. That is what v1 implements: it is cheap, it makes
the converter behave like the hardware's output stage, and it keeps CPU independent of polyphony.

The alternative (per-voice 12-bit burn-in before summing) produces a different, arguably
more authentic "each sample was stored as 12-bit" artifact. It is recorded as a test-phase
A/B experiment, not a v1 requirement. If the A/B wins, the quantizer moves into the voice
render path and `compand` becomes per-voice cost — a scoped follow-up, not silent scope creep.

---

## 10. Real-Time and Performance Budget

| Rule | Enforcement |
| :--- | :--- |
| No allocation, locks, file I/O, logging, `String`/`var` in `processBlock` | Code review + debug build allocator counters |
| No sample/model destruction on audio thread | Message-thread ownership, shared_ptr swap |
| No parameter tree reads per voice | One `Params` snapshot per block |
| Stretch never blocks | Worker + cache + fallback to unstretched |
| CPU target | ≤ 25 % of one modern core at 32 voices, NAM loaded, 48 kHz, 128-sample buffer |
| Latency | ≤ 2 ms (limiter lookahead + oversampling), reported and compensated |
| Denormals | `ScopedNoDenormals` in `processBlock` |
| Sample-rate range | 44.1 / 48 / 88.2 / 96 kHz; clock model re-derived per rate |

---

## 11. Parameter Mapping

| Parameter | Components | Mapping |
| :--- | :--- | :--- |
| `engine_mode` | C8, C4 | Selects 12-bit µ-law (no OS) vs 16-bit linear (2x OS); sets interpolation policy; UI nominal clock preset |
| `master_clock` | C4, C8 | Tape-speed term in `step`; ZOH hold interval; effective bit reduction when pitched down |
| `drive` | C7 | `10^(dB/20)` pre-gain into saturation; also feeds `matrix_dest = drive` |
| `compand` | C8 | µ = 512·w; LUT rebuild; dry/wet blend w |
| `dac_jitter` | C4 | Depth on the ZOH hold interval, 20 ms smoothed |
| `filter_cutoff` | C10 | TPT cutoff, log-mapped, 20 ms smoothing; matrix destination 4 |
| `resonance` | C10 | TPT Q |
| `swing` | — | Retained for the frozen parameter list; dormant since the sequencer was removed in v1.2.0 |
| `tuning` | C4, C2 | Global semitone offset added to per-pad tuning; matrix destination 3 |
| `decay` | C5 | ADSR decay time × per-pad multiplier; matrix destination 6; per-pad sustain/attack/release override the pad only |
| `timestretch` | C6 | WSOLA ratio; multiplies with matrix stretch depth; cache key |
| `formant` | C6 | Envelope warp ratio; matrix destination 1 |
| `punch` | C6 | Transient window gain; matrix destination 2 |
| `matrix_dest` | C6/C7/C10/C4/C5 | Routes `matrix_amount` to one destination only (spec enum order) |
| `matrix_amount` | C6/C7/C10/C4/C5 | Bipolar depth, scaled per destination (see per-destination clamps above) |

---

## 12. Deviations from the Prototype / Spec — Explicit

| # | Prototype behavior | Shipped behavior | Why |
| :-- | :--- | :--- | :--- |
| D1 | `pow(|y|, 0.88) × 1.05` labeled AD7548 | Exact µ-law compress → quantize → expand (§4.1) | The prototype curve is a tone shaper, not companding |
| D2 | Overlap-add with no analysis alignment or phase handling | WSOLA with correlation alignment + transient protect | Naive OLA smears drums and can cancel |
| D3 | `tanh` labeled "neural" | Real WaveNet inference, honest `approx` fallback | Naming must match behavior |
| D4 | Stretch + slice + channel copy on every trigger, on the main thread | Worker-rendered, cached, ref-counted buffers | Real-time safety |
| D5 | Jitter as per-sample random offsets | Smoothed clock-domain jitter on the ZOH | Random offsets are noise, not clock jitter |
| D6 | Sequencer via `setInterval`, swing by random skip | v1.1 shipped a host-PPQ scheduler; v1.2.0 removed the sequencer and replaced it with the NAM Matrix page | Audio-rate timing first, then product focus moved to NAM routing |
| D7 | Cloud sample browser fetching over CORS | Removed from v1 (not in spec) | Network in a plugin is a liability; revisit as a v1.1 opt-in |
| D8 | Tailwind/React component tree | Inline vanilla JS on the APC rem plate with `ui-map.json` | WebView constraints + design contract |
| D9 | Global `keydown` ignores text fields | Focus-aware keyboard mapping | Usability |
| D10 | Fixed 40/44.1 kHz defaults only | Variable clock is a creative extension, documented in the UI as such | Real MPC60 is fixed-rate 12-bit |

---

## 13. Complexity Assessment

**Score: 5 (Research)**

Rationale:

- Real-time neural inference (WaveNet graph execution, allocation-free, CPU-guarded).
- Elastic audio with warp-marker time mapping, transient-aware WSOLA and formant shifting —
  the hardest quality problem in the plugin.
- A converter model where the aliasing and companding artifacts are the product, so they
  must be measured and tuned, not just implemented.
- 64-slot sampler with dynamic sample management, portable state, and strict real-time
  constraints.
- Host-synced sequencing with swing, plus a WebView UI that must be re-authored from React
  to the APC plate system.

Nothing here is individually impossible, but the combination is a phased build, not a
single pass.
