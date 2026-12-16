# MPC3060 — Parameter Spec

Definitive control list derived from the user's engineering spec. Parameter IDs are the
stable APVTS/VST3 API — do not rename once shipped. Range/units below are the *host* ranges;
normalization notes give the APVTS skew.

## Global automatable parameters

| ID | Name | Type | Range | Default | Unit | Normalization | Notes |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `engine_mode` | Engine Mode | Enum | 0 = MPC60, 1 = MPC3000 | 0 | — | stepped, 2 values | 0: 12-bit µ-law companded, 40 kHz nominal, no oversampling. 1: 16-bit linear, 44.1 kHz nominal, 2x oversampling. Switching also re-seats `master_clock` to the engine nominal (40000 / 44100) *only* on the UI automation action, never on state restore. |
| `master_clock` | DAC Sample Rate Clock | Float | 8000 … 48000 | 40000 | Hz | linear, step 250 | Clock rate of the emulated DAC. Changing it changes both playback rate (tape-speed) and the zero-order-hold stair-step rate. |
| `drive` | Analog Input Drive | Float | 0.0 … 20.0 | 6.0 | dB | linear, step 0.1 | Pre-gain into the saturation stage. Audibly nonlinear above ~8 dB. |
| `compand` | AD7548 Companding | Float | 0.0 … 100.0 | 55.0 | % | linear, step 0.1 | Depth of µ-law compression *before* quantization; 0 % = linear quantization. See `architecture.md` §4.1. |
| `dac_jitter` | DAC Clock Jitter | Float | 0.0 … 100.0 | 12.0 | % | linear, step 0.1 | Phase-noise + power-rail ripple on the sample clock. 100 % must remain musical (no dropouts), not just noisy. |
| `filter_cutoff` | Lowpass Cutoff | Float | 1000 … 20000 | 14000 | Hz | **logarithmic** (`NormalisableRange` skew ≈ 0.25) | 2-pole resonant LPF. |
| `resonance` | Filter Resonance | Float | 0.5 … 10.0 | 2.5 | Q | linear, step 0.01 | TPT SVF Q. Self-oscillation is *not* required at 10. |
| `swing` | 960 PPQ Swing | Float | 50 … 75 | 54 | % | linear, step 0.1 | Retained for the frozen parameter list. Dormant since the sequencer was removed in v1.2.0. |
| `tuning` | Pad Pitch Tuning | Float | −24 … +24 | 0 | semitones | linear, step 1 | Global pad pitch. Per-pad offsets exist in pad state (below). |
| `decay` | Envelope Decay | Float | 50 … 2000 | 380 | ms | linear, step 1 | ADSR decay time toward the sustain level. Per-pad attack, sustain, release and decay offsets exist in pad state. |
| `timestretch` | Elastic Stretch Ratio | Float | 25 … 300 | 100 | % | linear, step 1 | Offline/worker time-stretch factor applied before playback. 100 % = no stretch path. |
| `formant` | Formant Shift | Float | −12 … +12 | 0 | semitones | linear, step 1 | Spectral-envelope shift, independent of pitch. |
| `punch` | Transient Punch | Float | 0 … 100 | 65 | % | linear, step 1 | Transient-aware gain applied to detected attack windows. |
| `matrix_dest` | NAM Matrix Target | Enum | 0 … 6 | 0 | — | stepped, 7 values | 0 Timestretch, 1 Formant, 2 Punch, 3 Pitch, 4 Cutoff, 5 Drive, 6 Decay. **Spec order; the prototype's enum order differs and must not be reused.** |
| `matrix_amount` | NAM Matrix Amount | Float | −100.0 … +100.0 | 35.0 | % | linear, step 0.1 | Bipolar depth into `matrix_dest`. |

Total: 15 automatable parameters. VST3 parameter IDs are the strings above, byte-for-byte.

### Enum metadata

| Parameter | Value | Display |
| :--- | :--- | :--- |
| `engine_mode` | 0 / 1 | "MPC 60 (12b/40k)" / "MPC 3000 (16b/44k)" |
| `matrix_dest` | 0 | "NEURAL TIMESTRETCH RATIO" |
| `matrix_dest` | 1 | "FORMANT SHIFT" |
| `matrix_dest` | 2 | "TRANSIENT PUNCH" |
| `matrix_dest` | 3 | "PITCH TUNING" |
| `matrix_dest` | 4 | "FILTER CUTOFF" |
| `matrix_dest` | 5 | "DRIVE SATURATION" |
| `matrix_dest` | 6 | "ENV DECAY TIME" |

## Per-pad state (non-automatable, stored in plugin state)

16 pads × 4 banks = 64 slots. Each slot carries:

| Field | Type | Range / notes |
| :--- | :--- | :--- |
| `name` | String | ≤ 16 chars, uppercased on import |
| `synthType` | Enum | kick / snare / hat / perc — used only when no sample is loaded |
| `key` | Char | UI keyboard mapping (Z…4 map from the prototype) |
| `midiNote` | Int | 36 … 51 for bank A; bank offset applied by note range (see §MIDI) |
| `fileName` | String | Original file name for display |
| `sampleRef` | String | Copy-managed relative path in the sample library (see architecture §8) |
| `trimStart`, `trimEnd` | Float 0…1 | Normalized source positions; `trimStart < trimEnd − 0.001` |
| `warpMarkers` | Array | `{ id, position(0…1), targetTime(0…1) }`, sorted by `position`, positions strictly increasing |
| `warpBpm` | Float | Source tempo hint for pin placement (optional) |
| `padTuning` | Float | ±24 st, additive to global `tuning` |
| `padDecay` | Float | 0.25× … 4× multiplier on global `decay` |
| `envAttackMs` | Float | ADSR attack, 0 … 2000 ms, default 0.8 |
| `envDecayMs` | Float | ADSR decay (stored as `padDecayMs`), 20 … 4000 ms; follows global `decay` until captured |
| `envSustain` | Float | ADSR sustain, 0 … 1 (UI 0 … 100 %); sampled pads default 1, synth voices 0 |
| `envReleaseMs` | Float | ADSR release, 1 … 4000 ms, default 5 |
| `padGain` | Float | −24 … +6 dB, default 0 |
| `padPan` | Float | −1 … +1, default 0 |
| `chokeGroup` | Int | 0 = none, 1 = hats (pads 9–11), 2 = user |
| `reverse` | Bool | Reads the trimmed slice backwards |
| `velocityCurve` | Float | 0…1, 0 = linear, 1 = strongly exponential |

Per-pad fields are edited from the UI through native functions, not parameter relays, so
they are not host-automatable (VST3 has no clean story for 64 × 14 automatable pads).

## NAM Matrix state (non-automatable)

| Field | Type | Notes |
| :--- | :--- | :--- |
| `matrix.amounts[7]` | Float array | Per-destination amount memory, −100…+100, default 35; CSV in state |
| `pad.matrixDest` | Int | 0…6; each pad stores its own destination |
| `pad.matrixAmounts[7]` | Float array | Each pad stores one amount per destination |
| `pad.matrixAmount` | Float | Effective amount for the pad's current destination |

The live routing still travels through the frozen `matrix_dest` / `matrix_amount`
parameters; the table above is restored when the user switches destination and
is saved with the project.

## Sequencer state (removed in v1.2.0)

v1.1.x stored `pattern.steps[16][16]`, `pattern.length`, `pattern.bank`,
`transport.sync` and `transport.internalBpm`. v1.2.0 removed the sequencer and
the NAM Matrix page replaced it. Old projects still load; their pattern data is
ignored. `swing` remains in the frozen parameter list but is dormant.

## Read-only metering (UI only, not parameters)

| ID | Source | Notes |
| :--- | :--- | :--- |
| `meter.out_peak_l/r` | post-limiter peak, dBFS | 30 Hz UI refresh, smoothed |
| `meter.gain_reduction` | limiter GR, dB | drives the "peak" jewel |
| `pad.activity` | per-pad retrigger pulse | 120 ms decay, UI-side |
| `nam.status` | `none` / `loaded` / `approx` / `bypassed` | shown in matrix tab |
| `stretch.status` | `idle` / `working` / `ready` | worker progress for long stretches |

## Proposed additions — requires approval before implementation

These appear in the prototype or fall naturally out of the spec but are **not** in the
user's parameter table. They are listed here so the decision is explicit, not silent.

| ID | Name | Range | Default | Rationale |
| :--- | :--- | :--- | :--- | :--- |
| `aliased_pitch_drop` | Aliased Clock Pitch-Down | Bool | true | Prototype checkbox; reduces effective bit depth as pitch goes negative. Without it the MPC60 mode sounds too clean at −24 st. |
| `multi_band_pitch_lock` | Multi-Band Pitch Lock | Bool | true | Prototype checkbox; protects formants on stretched tonal material. |
| `master_gain` | Master Output | −24 … +12 dB | 0 | The spec includes a master output bus but no trim; a plugin with a limiter needs one. |
| `nam_mix` | NAM Blend | 0 … 100 % | 100 | Lets the neural stage be dialed in; also the safe fallback when a model is too CPU-heavy. |

If any of these are rejected, they become fixed internal constants and the UI drops the
control. Decision recorded in `status.json` at impl time.

## Compatibility rules

1. IDs are lowercase snake_case and frozen at first ship; new parameters are appended.
2. v1.3 adds no host parameters. The ADSR is per-pad state, so the 15-parameter frozen
   contract and every ID are unchanged.
2. `engine_mode` / `matrix_dest` use `AudioParameterChoice`, not floats.
3. All DSP reads go through one cached `Params` snapshot per block (see architecture §2.4).
4. No parameter may change buffer allocation, thread count, or sample loading behavior on
   the audio thread.
