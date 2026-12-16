# MPC3060 — UI Specification v1

Source of truth: `Design/v1-ui-map.json` (validated with `apc validate ui`).
This document is the human-readable render of that map; if they disagree, the map wins.

## Layout

| Property | Value |
| :--- | :--- |
| Plate | **64 × 44** cells (square; 1 rem = 1 cell) |
| Window at 1× | 1024 × 704 px (16 px cells) |
| Mode | `scalable`, aspect locked |
| Scale range | 0.6× … 1.75× (presets 0.75 / 1.0 / 1.5) |
| Edge policy | letterbox, fill `--background` |
| Resize handle | in-page `.apc-grip` (corner-gripper) |
| Grid snap | 0.25 cell |

Two columns, 31.5 cells each, with a 0.75-cell gutter:

```
┌──────────────────────── header (64 × 4.75) ──────────────────────────┐
│ brand · engine flip · SEQ chip · master meter                        │
├───────────────────────────────┬───────────────────────────────────────┤
│ LCD (31.5 × 6.75)             │ WARP EDITOR (31.5 × 13.5)             │
├───────────────────────────────┤  waveform canvas 30 × 8               │
│ CONVERTER & DAC (31.5 × 15.25)│  trim/warp mode, pin count, load      │
│  clock fader + 5 knobs        ├───────────────────────────────────────┤
├───────────────────────────────┤ 16 VELOCITY PADS (31.5 × 18.75)       │
│ ELASTIC / PITCH (31.5 × 8.25) │  bank chips + 4 × 4 pad grid          │
│  tune · decay · stretch ·     ├───────────────────────────────────────┤
│  formant · punch · swing      │ SAMPLE POOL (31.5 × 5.5)              │
├───────────────────────────────┤  count · load · clear                 │
│ NAM MATRIX (31.5 × 7)         │                                       │
└───────────────────────────────┴───────────────────────────────────────┘
```

## Sections

| ID | Cell (x, y, w, h) | Title |
| :--- | :--- | :--- |
| `header` | 0, 0, 64, 4.75 | MPC 3060 // HYBRID DRUM SAMPLER |
| `lcd` | 0.75, 5, 31.5, 6.75 | VINTAGE LCD |
| `converter` | 0.75, 12.25, 31.5, 15.25 | AD7548 CONVERTER & DAC |
| `elastic` | 0.75, 28, 31.5, 8.25 | ELASTIC / PITCH / ENVELOPE |
| `matrix` | 0.75, 36.75, 31.5, 7 | NAM MATRIX |
| `wave` | 32.5, 5, 31.5, 13.5 | ELASTIC WARP EDITOR |
| `pads` | 32.5, 19, 31.5, 18.75 | 16 VELOCITY PADS · BANK A |
| `pool` | 32.5, 38.25, 31.5, 5.5 | SAMPLE POOL |

## Parameter controls (all 15 spec parameters)

| Control ID | Param | Component | Cell (x, y, w, h) | Label |
| :--- | :--- | :--- | :--- | :--- |
| `engine_mode` | `engine_mode` | flip | 43, 1, 9.5, 3.25 | ENGINE |
| `master_clock` | `master_clock` | fader (vertical) | 1.5, 13.75, 3.25, 9.25 | DAC CLOCK |
| `drive` | `drive` | knob | 5.75, 14, 6.25, 6.25 | DRIVE |
| `compand` | `compand` | knob | 12.5, 14, 6.25, 6.25 | COMPAND |
| `dac_jitter` | `dac_jitter` | knob | 19.25, 14, 6.25, 6.25 | JITTER |
| `filter_cutoff` | `filter_cutoff` | knob | 5.75, 21, 6.25, 6.25 | CUTOFF |
| `resonance` | `resonance` | knob | 12.5, 21, 6.25, 6.25 | RESO |
| `tuning` | `tuning` | knob | 1.5, 29.25, 4.5, 6.25 | TUNE |
| `decay` | `decay` | knob | 6.5, 29.25, 4.5, 6.25 | DECAY |
| `timestretch` | `timestretch` | knob | 11.5, 29.25, 4.5, 6.25 | STRETCH |
| `formant` | `formant` | knob | 16.5, 29.25, 4.5, 6.25 | FORMANT |
| `punch` | `punch` | knob | 21.5, 29.25, 4.5, 6.25 | PUNCH |
| `swing` | `swing` | knob | 26.5, 29.25, 4.5, 6.25 | SWING |
| `matrix_dest` | `matrix_dest` | flip | 1.5, 38.25, 9.5, 3.75 | DESTINATION |
| `matrix_amount` | `matrix_amount` | knob | 11.75, 38, 5.75, 5.5 | AMOUNT |

Knob interaction: vertical drag, `sliderDragStarted()` / `sliderDragEnded()` on the value
relay, double-click resets to default. Bipolar knobs (`tuning`, `formant`,
`matrix_amount`) show a centre tick and a 12 o'clock default pointer.

## Readouts (screen controls, driven by pad/engine state)

| ID | Cell | Preview text | Production source |
| :--- | :--- | :--- | :--- |
| `lcd-pad` | 1.5, 5.75, 18.5, 5.25 | PAD 01 · KICK 1 | active pad name / source (USER SAMPLE vs SYNTH MODEL) |
| `lcd-engine` | 20.5, 5.75, 11.25, 2.25 | 12-BIT · 40.0 kHz | engine mode + clock, derived from parameters |
| `lcd-bank` | 20.5, 8.25, 11.25, 2.75 | BANK A · 0 SAMPLES | active bank + loaded count |
| `conv-mode` | 26.25, 14.5, 5.5, 2.5 | µ-LAW | converter flavour (µ-LAW / LINEAR) |
| `conv-hint` | 19.25, 21.5, 12.5, 3.5 | 2-POLE LPF · Q 0.5–10 | static topology note |
| `wave-info` | 33.25, 16, 19, 1.75 | TRIM 0–100% · PINS 0 | trim range + warp pin count |
| `nam-status` | 18.5, 38.5, 12.5, 1.25 | NAM: NO MODEL — NATIVE DSP | `nam.status` (none / loaded / approx / bypassed) |
| `pool-status` | 33.25, 39.5, 19.5, 1.75 | NO SAMPLES — DRAG FILES | import progress / last import result |

## Canvases

| ID | Kind | Cell | Production content |
| :--- | :--- | :--- | :--- |
| `waveform` | `waveform` | 33.25, 6.25, 30, 8 | peak min/max waveform, beat grid, green trim-in, red trim-out, magenta warp pins + tension dashes, dimmed out-of-trim regions |
| `meter-master` | `level-meter` | 59.25, 1, 4, 2.75 | post-limiter peak L/R, clip jewel |

Preview note: the composer has no painter for `kind: waveform`, so the preview shows an
empty recessed well there. Geometry and the surrounding controls are final.

## Pads (16 non-parameter footprint controls)

Akai orientation, top row first:

| Row (y) | Pads (x = 33.25 / 41 / 48.75 / 56.5, w 7.25, h 3.5) |
| :--- | :--- |
| 22.25 | 13 LOW TOM (`1`) · 14 MID TOM (`2`) · 15 HI TOM (`3`) · 16 CRASH (`4`) |
| 26.25 | 09 CLOSED HH (`Q`) · 10 OPEN HH (`W`) · 11 PEDAL HAT (`E`) · 12 SHAKER (`R`) |
| 30.25 | 05 FAT SNARE (`A`) · 06 RIMSHOT (`S`) · 07 CLAP 60 (`D`) · 08 CRACK (`F`) |
| 34.25 | 01 KICK 1 (`Z`) · 02 KICK 2 (`X`) · 03 SUB BASS (`C`) · 04 808 LOW (`V`) |

Pad states: idle, selected (amber ring), loaded sample (emerald LED), hit (inverted flash),
drop target (emerald border + "DROP HERE"), remove badge (top-right), missing sample
(amber warning text).

## Native-action controls (no host parameter)

| ID | Cell | Action |
| :--- | :--- | :--- |
| `seq-chip` | 53.5, 1.25, 5, 1.75 | start/stop demo pattern (host-synced sequencer) |
| `trim-chip` / `warp-chip` | 51 / 56.5, 14.25 | editor mode: trim handles vs warp pins |
| `del-pin` | 53, 16, 4.75, 1.75 | delete selected warp pin |
| `load-wave` | 58.25, 16, 5, 1.75 | load sample for the active pad |
| `bank-a…bank-d` | 54.25 … 61, 20.25 | switch pad bank (A–D) |
| `nam-load` / `nam-bypass` | 18.5 / 26, 40 | load `.nam` file / toggle NAM stage |
| `pool-load` / `pool-clear` | 53.25 / 58.25, 39.5 | load samples / clear active pad |

## Status and feedback rules

- Import toast: 3.5 s success (emerald), 5 s error (rose), persistent while decoding (amber).
- Stretch worker: `wave-info` shows `WORKING` until the cached buffer is ready; the pad
  plays unstretched in the meantime.
- NAM: amber `LOADED`, grey `BYPASS`, rose `APPROX` when the model is unsupported or the CPU
  guard tripped.
- Missing sample: pad name replaced by `MISSING SAMPLE`, LCD shows the file name that failed.

## Accessibility and interaction

- Every control exposes its parameter name and formatted value (host-driven tooltip).
- Keyboard: pad keys (`Z…4`) fire only when no text input has focus; arrow keys nudge the
  focused control by one step; `Tab` order follows the map order above.
- Minimum hit target 1.5 cells; pad grid targets 7.25 × 3.5 cells.
- Canvas drag: 60 Hz visual updates, commit on pointer-up; no per-move host state writes.

## Implementation contract notes

- DOM ids: `ctl-<control id>` for every control in the map, `sec-<section>`, `cv-<canvas>`;
  no invented elements (lint gate).
- All CSS/JS inline in `Source/ui/public/index.html`; `apc-ui/` vendored under
  `Source/ui/public/apc-ui/`.
- No `px` in authored layout, no `zoom`, no `transform: scale()` wrappers.
