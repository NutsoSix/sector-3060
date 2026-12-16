# MPC3060 — Implementation Plan

## Complexity Score: 5 / 5

Research-grade because of neural inference, elastic audio quality, artifact-as-feature
converter modeling, and dynamic sample management under real-time constraints. This is a
**phased** implementation, not a single pass.

## Implementation Strategy: phased

---

## Phase 2.1.1 — Core engine (the part that must sound right first)

Goal: a playable drum sampler with the complete hardware signal path, before any stretching
or neural work.

- [ ] Plugin skeleton from `templates/webview` (JUCE 9, VST3 + Standalone, no CLAP);
      instrument (`isSynth = true`), 0 audio in / 2 out, MIDI in.
- [ ] APVTS with the 15 spec parameters (IDs, ranges, skews, enum metadata from
      `parameter-spec.md`); `Params` POD snapshot read once per block.
- [ ] `SampleStore` + `PadModel` + import/decoding on a background thread; copy-managed
      sample library; peak mipmap generation.
- [ ] `VoicePool` (32 voices), retrigger/choke/steal, trim slicing with 2 ms declick.
- [ ] `Envelope` (0.8 ms attack, exponential decay to −60 dB, 5 ms release).
- [ ] `ClockResampler`: step formula, Hermite vs ZOH policy, fractional hold at
      `master_clock`, smoothed jitter, `aliased_pitch_drop` bit reduction.
- [ ] Synthesized fallback voices (kick / snare / hat / perc) matching the prototype's
      character, clock-scaled.
- [ ] `DriveStage`, `ConverterStage` (12-bit µ-law LUT path + 16-bit linear + dither),
      `OutputFilter` (TPT SVF), `MasterBus` limiter + latency reporting.
- [ ] MIDI mapping (36–51, velocity curve, choke), UI-triggered pad audition events through
      a lock-free queue.
- [ ] State save/restore (APVTS + pads + markers + sample refs), missing-sample fallback.

**Exit criteria:** all 16 pads play samples and synth voices, converter modes audibly
different, trim and pitch work, state round-trips, pluginval validation level 5 passes.

---

## Phase 2.1.2 — Elastic engine

- [ ] Trim + warp time map with monotonic clamping; marker add/move/delete.
- [ ] WSOLA core: Hann 2048 / hop 512, ±256 correlation search, normalized OLA.
- [ ] Transient detector + transient-protect path + `punch` gain.
- [ ] Worker thread + LRU cache + debounce 250 ms + `stretch.status` reporting.
- [ ] Ratios 0.25×–3.0×, per-pad and matrix-driven; fallback to unstretched when not ready.
- [ ] Formant path (STFT envelope shift, target) or documented approximate fallback.
- [ ] `multi_band_pitch_lock` if approved.

**Exit criteria:** stretching a 1-bar break 2× keeps the kick/snare attacks (A/B against a
reference tool), no clicks on retrigger, zero allocations during stretch playback, cache
bounded.

---

## Phase 2.1.3 — NAM stage

- [ ] `.nam` JSON parser with validation and clear error reporting (`WaveNet`, `Linear`;
      `LSTM` → `approx`).
- [ ] WaveNet graph builder + preallocated ring buffers + SIMD-ish channel unroll.
- [ ] Model-level normalization (`input_level`/`output_level`), `nam_mix`.
- [ ] Sample-rate mismatch policy (resample + UI warning; 48 kHz preferred).
- [ ] CPU guard + auto-bypass with honest status badge.
- [ ] Approximate saturator fallback (2x OS, tanh + polynomial, DC blocker) as the default
      when no model is loaded.

**Exit criteria:** a real 48 kHz WaveNet `.nam` loads and audibly changes the tone; CPU stays
inside budget at 32 voices; unsupported models never crash and are labeled `APPROX`.

---

## Phase 2.1.4 — Sequencer and timing

- [ ] Host-PPQ scheduler with sample-accurate step offsets; swing per spec math.
- [ ] Internal clock fallback when no playhead; transport start/stop resets cleanly.
- [ ] Per-pad, per-step pattern (16 × 16) with velocity, stored in state.
- [ ] Bank-aware playback; UI editing through native functions.
- [ ] Host `reset()` / all-notes-off behavior.

**Exit criteria:** pattern stays locked to host tempo over 5 minutes, swing matches a
reference groove, no double triggers at block boundaries.

---

## Phase 2.1.5 — WebView UI

- [ ] `Design/ui-map.json` consumption; rem/cell plate, no px, no external assets, all
      CSS/JS inline, `apc-ui` vendored.
- [ ] Re-author the prototype's modules: LCD, engine/DAC panel, NAM matrix, sample pool,
      pad grid, wave/warp editor, sequencer, transport, VU meter.
- [ ] 15 parameter relays + attachments in the mandated order; native functions per
      architecture §9.2.
- [ ] Waveform canvas from peak mipmaps; 60 Hz drag, commit on release.
- [ ] Native file drag-drop + file pickers; remove cloud tab.
- [ ] Focus-aware keyboard mapping; pad remove badges; status toasts.
- [ ] Resize/aspect policy per `ui-map.json` (`scalable`, corner gripper).

**Exit criteria:** `apc validate ui --plugin MPC3060` clean; parity between `ui-map.json` and
DOM; UI at 0.75×/1×/2× matches design; no layout shift or clipped labels.

---

## Phase 2.1.6 — Test and hardening

- [ ] pluginval level 10 (VST3) on Windows, state fuzz, parameter automation stress.
- [ ] Denormal/NaN sweep; CPU profile at 32 voices + NAM; buffer sizes 32–1024.
- [ ] Latency verification and PDC behavior in REAPER + Bitwig.
- [ ] Golden screenshots at scale endpoints; regression on sample import codecs.
- [ ] Converter A/B: bus vs per-voice quantization (architecture §9.4) — decide, document.
- [ ] Manual listening pass at 8/26.04/40/44.1/48 kHz clocks, 0/55/100 % companding,
      0/12/100 % jitter.

---

## Dependencies

**Required JUCE modules** (from the APC webview template): `juce_audio_basics`,
`juce_audio_devices`, `juce_audio_formats`, `juce_audio_plugin_client`,
`juce_audio_processors`, `juce_audio_utils`, `juce_core`, `juce_data_structures`,
`juce_dsp`, `juce_events`, `juce_graphics`, `juce_gui_basics`, `juce_gui_extra`.

**Repo requirements:** `NEEDS_WEBVIEW2 TRUE`, `juce_add_binary_data` for `index.html`,
`JUCE_WEB_BROWSER=1`, `JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1`, `JUCE_USE_CURL=0`.

**No new third-party dependency is planned.** If WSOLA quality proves insufficient on tonal
loops, the fallback is to vendor `signalsmith-stretch` (MIT) for the stretch core — that is
an explicit approval step, not a silent addition.

**Codec note:** WAV/AIFF/FLAC/OGG are solid via `juce_audio_formats`. MP3 needs
`JUCE_USE_MP3AUDIOFORMAT`; AAC/M4A depends on Windows Media Foundation and must be verified
in test, or the UI's accept list must be narrowed to what actually decodes.

---

## Risk Assessment

**High risk**

| Risk | Impact | Mitigation |
| :--- | :--- | :--- |
| Elastic quality (WSOLA smearing on tonal loops) | Product-defining | Transient protect + correlation search in 2.1.2; A/B early; signalsmith fallback decision point |
| Real NAM inference CPU/RT safety | Dropouts, lost trust | Preallocated graph, CPU guard, honest `approx` badge, models optional |
| Converter sound is "bug or feature" | Tuning rabbit hole | Define reference A/B clips before 2.1.1; bus-vs-per-voice experiment in 2.1.6 |
| WebView re-authoring from React | Schedule + design-contract defects | Lock `ui-map.json` in design phase; no bespoke layout during impl |

**Medium risk**

| Risk | Mitigation |
| :--- | :--- |
| 64-slot state size / sample portability | Copy-managed library + relative refs; embed only small files |
| Jitter sounding like noise instead of clock drift | Clock-domain-only modulation, depth ≤ 1 %, listening tests |
| Host PDC changes when limiter toggles | Limiter always on; latency fixed at construction |
| Stretch cache memory | 32-entry LRU + size cap + release on message thread |
| Warp pin dragging generating work | 60 Hz UI updates, commit on release, 250 ms debounce |

**Low risk**

- APVTS parameter wiring, pad grid, MIDI mapping, meters, state XML.

---

## Decisions needed before implementation

1. Approve or reject the 4 proposed parameters (`aliased_pitch_drop`,
   `multi_band_pitch_lock`, `master_gain`, `nam_mix`) — parameter-spec.md §Proposed.
2. Sample library location (`Documents/MPC3060/Samples`) and whether state may embed small
   samples for portability.
3. Confirm the sequencer ships in v1 (it is in the spec's swing parameter, but not in the
   pad matrix section).
4. Naming/trademark: directory `MPC3060`, product name "MPC 3060", no Akai branding or logo
   on the panel. Confirm this is acceptable.

## Out of scope for v1

Audio-input sampling/recording, cloud sample browser, MPC3000 multi-sample layering, per-pad
FX sends, MIDI learn/CC mapping, macOS/AAX/Linux builds, CLAP.
