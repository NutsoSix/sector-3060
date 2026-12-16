# MPC3060 — Style Guide v1

The look: a dark, engraved studio box — charcoal chassis, amber legends, one backlit green
LCD, chunky rubber pads. Neural/elastic features are the only cool-colour accents.

## Palette

| Token | Hex | Role |
| :--- | :--- | :--- |
| `--background` | `#08090B` | letterbox surround (outside the plate) |
| `--plate` | `#16181C` | chassis face |
| `--plate-2` | `#1F2228` | section panels, raised control bodies |
| `--surface` | `#121418` | header strip, recessed rows |
| `--inset` | `#07080A` | LCD wells, meter wells, fader grooves |
| `--rule` | `#34383F` | primary hairlines (control borders) |
| `--rule-2` | `#282C33` | panel hairlines |
| `--ink` | `#E9EBEE` | primary text |
| `--ink-2` | `#98A1AA` | labels, units, secondary text |
| `--accent` | `#F2A33A` | amber: knob pointers, active states, LCD glow, clip |
| `--accent-2` | `#E5453F` | red: trim-out, clip, destructive |
| `--lcd` | `#7E9A5C` | backlit LCD background |
| `--lcd-ink` | `#152010` | LCD text (dark ink on green, never light-on-green) |
| `--pink` | `#EC4899` | warp pins and stretch tension |
| `--cyan` | `#22D3EE` | elastic/neural secondary accent (formant, pins hover) |
| `--grip-ink` | `#4A4E55` | corner resize gripper hatch |

Colour rules:

- Amber is the only "active" colour. Never use amber for static decoration.
- Green is reserved for the LCD and for "sample loaded" pad LEDs. Do not tint panels green.
- Magenta/cyan appear only on the waveform editor and neural features; never on knobs.
- Red is destructive or clipping only (trim-out, clip jewel, clear-all, NAM error).

## Typography

| Role | Font | Size | Treatment |
| :--- | :--- | :--- | :--- |
| Brand | Roboto Mono | 1.6 rem (cap-height) | 700, tracking .04em, uppercase |
| Section tag | Roboto Mono | 0.4 rem | 600, tracking .12em, uppercase, 55 % opacity |
| Control label | Roboto Mono | 0.5 rem | 600, tracking .12em, uppercase, `--ink-2` |
| Readout (screen) | Roboto Mono | 0.6875 rem | 600, tracking .08em, tabular numbers, `--accent` |
| LCD text | Roboto Mono | 0.5625 rem | 700, `--lcd-ink` |
| Micro (chips) | Roboto Mono | 0.4375 rem | 600, tracking .1em |

Legibility floors (from `apc-core.css`): `.apc-micro` 9 px, `.apc-label` 10 px,
`.apc-readout` 11 px. Text may not shrink below those at 0.6× scale.

## Spacing and geometry

- 1 rem = 1 cell. All geometry comes from `ui-map.json`; never author offsets in CSS.
- Panel inset: 0.75 cell from plate edge; 0.5 cell between sibling panels.
- Control gutters: 0.25 cell minimum; 0.5 cell preferred between knob groups.
- Corner radii: 4 px controls, 6 px panels (from `--r-control` / `--r-panel`).
- Hairlines: 1 px only. Shadows come from `--sh-recess` / `--sh-raised`.

## Component styling

**Knob** — dark anodised dial, radial highlight at 35 % / 30 %, amber pointer 30 % of
radius, label below. Bipolar knobs add a 12 o'clock centre tick and a centre-detent zone
(±2 % dead band). Value tooltip on hover, formatted per parameter-spec units.

**Fader (DAC clock)** — recessed 0.375 rem groove, wide aluminium cap, amber position line,
numeric value below in `--accent`. Tick marks at 8 / 26.04 / 40 / 44.1 / 48 kHz.

**Flip (engine mode, matrix destination)** — raised cap with the current value, engraved
label beneath. Click cycles; the cap presses in 1 px on active. Engine flip shows
`MPC 60` and `MPC 3000`, not numbers.

**Screen (readouts)** — inset well, amber text, 1 px inner shadow, no glass gloss. Long
values truncate with an ellipsis, never wrap.

**LCD** — green backlit panel with dark ink, inset top shadow, two lines maximum per cell.
It is the only skeuomorphic surface on the plate.

**Chip (actions)** — 1 px `--rule-2` border, transparent body, micro caps label. Hover:
amber border + amber text. Active: filled `--plate-2` with amber text.

**Pads** — 2 px border, `--plate-2` body, number top-left, name bottom-centre, key in a
small inset cap top-right.
States: idle `--rule` border; selected amber border + 2 px amber outer ring; loaded emerald
LED dot; hit: body flashes `--accent` at 30 % for 120 ms with a 0.95 scale press; drop
target emerald border, 1.05 scale, emerald glow; missing sample amber name + `MISSING`.

**Section chrome** — 1 px `--rule-2` frame, 6 px radius, section tag top-left at 55 %
opacity, no drop shadows on panels (only controls cast shadows).

**Gripper** — 2.5-cell corner hatch in `--grip-ink`, no border, sits above panels.

## Waveform editor art direction

- Background `--inset`; 16th-note grid: major beats `rgba(56,189,248,.25)`, subdivisions
  `rgba(255,255,255,.04)`.
- Waveform: 1.5 px stroke; amber gradient normally, cyan→amber→magenta gradient when a NAM
  model is loaded and active (the "neural glow" from the prototype).
- Out-of-trim regions dimmed to 65 % black.
- Trim-in `#10B981` 2 px; trim-out `#E5453F` 2 px; 0.5 rem drag handles at the top edge.
- Warp pins: 5 px magenta dot with 1.5 px white ring, magenta top flag, 1 px guide line; the
  source→target tension is a 2 px dashed magenta line.
- Hit tolerance: pins ±0.03 of width (never shrink below 8 px at 0.6×).

## Motion

- Pad hit flash 120 ms, 0.95 → 1 scale, ease-out.
- LED/meter updates at 30 Hz, smoothed 80 ms; no bouncing needles.
- Stretch/import progress: 1 s pulse on the status text only. Nothing else animates.
- No parallax, no hover scaling on knobs (only pointer rotation).

## Voice and copy

- Uppercase mono everywhere; units are lowercase after the number (`+6 dB`, `40.0 kHz`,
  `54 %`, `380 ms`, `−24 st`).
- Hardware vocabulary: `CONVERTER`, `COMPAND`, `JITTER`, `CLOCK`, `BANK`, `PAD`, `TRIM`,
  `PIN`, `STRETCH`.
- Honest states: `APPROX` and `MISSING SAMPLE` are always shown rather than hidden.

## Do / Don't

| Do | Don't |
| :--- | :--- |
| Keep all geometry in the map | Add ad-hoc margins in CSS |
| One accent (amber) for active states | Rainbow-colour knobs |
| Flat, engraved, matte hardware | Glossy glass, gradients with specular bloom |
| Show real DSP state in readouts | Fake a "neural" badge on the fallback path |
| 1 px hairlines and recessed wells | Thick glossy bevels |
| Tabular numerals for values | Proportional figures that jitter while dragging |
