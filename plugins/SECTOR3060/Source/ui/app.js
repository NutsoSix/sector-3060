/* =============================================================================
   SECTOR 3060 (MPC 3060 + SECTOR-9) — UI behaviour (classic script, no modules).

   Geometry is CSS. This file only moves state:
     - JUCE relays <-> knobs / faders / flips
     - native bridge polling for LCD, pads, meter, NAM badge, sequencer
     - waveform trim + warp pins
     - drag & drop sample import

   The UI never claims more than the engine does: with no NAM model loaded the
   badge reads "NO MODEL - NATIVE DSP"; a chosen .nam file reports APPROX until
   neural inference lands.
   ============================================================================= */
(function () {
  "use strict";

  var HAS_BACKEND = typeof window.__JUCE__ !== "undefined" &&
                    window.__JUCE__.initialisationData !== undefined;

  var NATIVE_FUNCTIONS = HAS_BACKEND
    ? (window.__JUCE__.initialisationData.__juce__functions || [])
    : [];

  var SLIDER_IDS = HAS_BACKEND
    ? (window.__JUCE__.initialisationData.__juce__sliders || [])
    : [];

  var COMBO_IDS = HAS_BACKEND
    ? (window.__JUCE__.initialisationData.__juce__comboBoxes || [])
    : [];

  /* ---------------------------------------------------------------- params -- */

  function fmtHz(v) {
    return v >= 1000 ? (v / 1000).toFixed(v < 10000 ? 2 : 1) + " kHz"
                     : Math.round(v) + " Hz";
  }

  function fmtSt(v) {
    return (v > 0 ? "+" : "") + v.toFixed(1) + " st";
  }

  var PARAMS = {
    master_clock:  { min: 8000, max: 48000, def: 40000, skew: 1,
                     fmt: function (v) { return (v / 1000).toFixed(1) + " kHz"; } },
    drive:         { min: 0, max: 20, def: 6, skew: 1,
                     fmt: function (v) { return v.toFixed(1) + " dB"; } },
    compand:       { min: 0, max: 100, def: 55, skew: 1,
                     fmt: function (v) { return Math.round(v) + " %"; } },
    dac_jitter:    { min: 0, max: 100, def: 12, skew: 1,
                     fmt: function (v) { return Math.round(v) + " %"; } },
    filter_cutoff: { min: 1000, max: 20000, def: 14000, skew: 0.25,
                     fmt: fmtHz },
    resonance:     { min: 0.5, max: 10, def: 2.5, skew: 1,
                     fmt: function (v) { return v.toFixed(2) + " Q"; } },
    swing:         { min: 50, max: 75, def: 54, skew: 1,
                     fmt: function (v) { return v.toFixed(1) + " %"; } },
    tuning:        { min: -24, max: 24, def: 0, skew: 1, fmt: fmtSt },
    decay:         { min: 50, max: 2000, def: 380, skew: 1,
                     fmt: function (v) {
                       return v >= 1000 ? (v / 1000).toFixed(2) + " s"
                                        : Math.round(v) + " ms";
                     } },
    timestretch:   { min: 25, max: 300, def: 100, skew: 1,
                     fmt: function (v) { return Math.round(v) + " %"; } },
    formant:       { min: -12, max: 12, def: 0, skew: 1, fmt: fmtSt },
    punch:         { min: 0, max: 100, def: 65, skew: 1,
                     fmt: function (v) { return Math.round(v) + " %"; } },
    matrix_amount: { min: -100, max: 100, def: 35, skew: 1,
                     fmt: function (v) {
                       return (v > 0 ? "+" : "") + Math.round(v) + " %";
                     } }
  };

  var ENGINE_CHOICES = ["MPC 60", "MPC 3000"];
  var DEST_CHOICES = ["TIMESTRETCH", "FORMANT", "PUNCH", "PITCH", "CUTOFF",
                      "DRIVE", "DECAY"];
  var DEST_HELP = [
    "Elastic stretch: amount pushes the pad toward 25 % or 300 %.",
    "Formant: amount moves the vocal character up or down, the pitch stays.",
    "Punch: amount controls the transient emphasis.",
    "Pitch: amount bends the pad up or down from its tuning.",
    "Cutoff: amount sweeps the post-NAM filter.",
    "Drive: amount pushes the signal into the NAM input.",
    "Decay: amount shortens or lengthens the amplitude decay."
  ];

  var DEST_ABBR = ["STR", "FRM", "PCH", "PIT", "CUT", "DRV", "DEC"];

  /* Knobs that can edit the selected pad while PAD EDIT is on. Each entry maps
     the frozen parameter onto a PadSnapshot field, plus the snapshot property
     used for optimistic painting. */
  var PAD_PARAM = {
    tuning: {
      field: "padTuning", local: "padTuning",
      get: function (p) { return p.padTuning || 0; },
      set: function (v) { return v; }
    },
    decay: {
      field: "padDecayMs", local: "padDecayMs",
      get: function (p) { return p.padDecayMs || 380; },
      set: function (v) { return v; }
    },
    timestretch: {
      field: "stretchRatio", local: "stretchRatio",
      get: function (p) { return (p.stretchRatio || 1) * 100; },
      set: function (v) { return v / 100; }
    },
    formant: {
      field: "formantSemis", local: "formantSemis",
      get: function (p) { return p.formantSemis || 0; },
      set: function (v) { return v; }
    },
    punch: {
      field: "padPunch", local: "padPunch",
      get: function (p) { return p.padPunch === undefined ? 65 : p.padPunch; },
      set: function (v) { return v; }
    },
    matrix_amount: {
      field: "padMatrixAmount", local: "padMatrixAmount",
      get: function (p) { return p.padMatrixAmount === undefined ? 35 : p.padMatrixAmount; },
      set: function (v) { return v; }
    },
    /* Per-pad swing (v1.4.1). Turning SWING in PAD EDIT gives the pad its
       own swing; it does not capture the pad's sound settings. */
    swing: {
      field: "padSwingPct", local: "padSwingPct", noMemory: true,
      extra: { swingMode: 2 },
      get: function (p) {
        if (p.swingMode === 2) return p.padSwingPct || 54;
        if (p.swingMode === 1) return 50;
        return scaledFor("swing");
      },
      set: function (v) { return v; }
    }
  };

  function padEditing() {
    return !!(state.padEdit && state.pad);
  }

  function ensurePadMemory() {
    if (!state.pad) {
      loadPadDetail();
      return;
    }

    if (state.pad.elasticMemory) {
      paintAllParams();
      return;
    }

    invoke("capturePadMemory", state.selectedPad).then(function (info) {
      if (info && info.ok) {
        state.pad = info;

        if (state.snapshot && state.snapshot.padMemory) {
          state.snapshot.padMemory[state.selectedPad] = true;
          updatePads(state.snapshot);
        }

        paintAllParams();
        refreshMatrix();
        if (state.matrixOpen) drawWave();
      }
    });
  }

  function clamp(v, lo, hi) { return v < lo ? lo : (v > hi ? hi : v); }
  function pad2(n) { return (n < 10 ? "0" : "") + n; }
  function normOf(id, value) {
    var p = PARAMS[id];
    if (!p) return 0;
    var t = clamp((value - p.min) / (p.max - p.min), 0, 1);
    return Math.pow(t, p.skew);
  }
  function valueOf(id, norm) {
    var p = PARAMS[id];
    if (!p) return 0;
    return p.min + Math.pow(clamp(norm, 0, 1), 1 / p.skew) * (p.max - p.min);
  }

  /* ----------------------------------------------------------- local state -- */

  var local = {};
  var sliders = {};
  var dragOpen = {};

  Object.keys(PARAMS).forEach(function (id) {
    local[id] = normOf(id, PARAMS[id].def);
    dragOpen[id] = false;
  });

  function sliderState(id) {
    if (!sliders.hasOwnProperty(id)) {
      sliders[id] = null;
      if (SLIDER_IDS.indexOf(id) !== -1 && typeof getSliderState === "function") {
        try { sliders[id] = getSliderState(id); } catch (e) { sliders[id] = null; }
      }
    }
    return sliders[id];
  }

  function comboState(id) {
    if (COMBO_IDS.indexOf(id) === -1 || typeof getComboBoxState !== "function")
      return null;
    try { return getComboBoxState(id); } catch (e) { return null; }
  }

  function normalisedFor(id) {
    var st = sliderState(id);
    if (st && st.properties && st.properties.end !== undefined) {
      var n;
      try { n = st.getNormalisedValue(); } catch (e) { n = NaN; }
      if (isFinite(n)) return clamp(n, 0, 1);
    }
    return local[id];
  }

  function scaledFor(id) {
    var st = sliderState(id);
    if (st && st.properties && st.properties.end !== undefined) {
      try {
        var v = st.getScaledValue();
        if (isFinite(v)) return v;
      } catch (e) { /* fall through */ }
    }
    return valueOf(id, local[id]);
  }

  function writeParam(id, norm, dragging) {
    norm = clamp(norm, 0, 1);
    local[id] = norm;

    var st = sliderState(id);
    if (st) {
      try {
        if (dragging && !dragOpen[id]) { st.sliderDragStarted(); dragOpen[id] = true; }
        st.setNormalisedValue(norm);
      } catch (e) { /* keep local value */ }
    }

    paintParam(id);
  }

  function endParamDrag(id) {
    if (!dragOpen[id]) return;

    dragOpen[id] = false;

    var st = sliderState(id);
    if (st) { try { st.sliderDragEnded(); } catch (e) {} }
  }

  /* ---------------------------------------------------------- native calls -- */

  function invoke(name) {
    if (NATIVE_FUNCTIONS.indexOf(name) === -1) return Promise.resolve(null);
    if (typeof getNativeFunction !== "function") return Promise.resolve(null);

    var args = Array.prototype.slice.call(arguments, 1);
    try {
      return Promise.resolve(getNativeFunction(name).apply(null, args));
    } catch (e) {
      return Promise.resolve(null);
    }
  }

  /* --------------------------------------------------------------- helpers -- */

  function el(id) { return document.getElementById(id); }

  var state = {
    snapshot: null,
    pad: null,
    peaks: null,
    lastActivity: [],
    mode: "trim",
    toastTimer: null,
    drag: null,
    bank: 0,
    selectedPad: 0,
    matrixOpen: false,
    padEdit: false,
    matrix: null,
    matrixDragging: false,
    matrixDragSlot: -1,
    matrixDragValue: 0
  };

  /* ------------------------------------------------------------ param paint -- */

  function activeNorm(id) {
    if (padEditing() && PAD_PARAM[id]) {
      var v = PAD_PARAM[id].get(state.pad);
      if (isFinite(v)) return normOf(id, v);
    }
    return normalisedFor(id);
  }

  function activeValue(id) {
    if (padEditing() && PAD_PARAM[id]) {
      var v = PAD_PARAM[id].get(state.pad);
      if (isFinite(v)) return v;
    }
    return scaledFor(id);
  }

  function writePadParam(id, norm) {
    var cfg = PAD_PARAM[id];
    if (!cfg || !state.pad) return;

    var value = valueOf(id, clamp(norm, 0, 1));
    var stored = cfg.set(value);
    var payload = cfg.noMemory ? {} : { elasticMemory: true };
    payload[cfg.field] = stored;

    if (cfg.extra) {
      Object.keys(cfg.extra).forEach(function (k) {
        payload[k] = cfg.extra[k];
        state.pad[k] = cfg.extra[k];
      });
    }

    if (id === "decay")
      payload.padDecay = 1.0;

    if (id === "matrix_amount")
      payload.padMatrixDest = matrixSelected();

    state.pad[cfg.local] = stored;
    if (!cfg.noMemory) state.pad.elasticMemory = true;

    if (id === "matrix_amount" && state.pad.padMatrixAmounts)
      state.pad.padMatrixAmounts[matrixSelected()] = stored;

    if (!cfg.noMemory && state.snapshot && state.snapshot.padMemory) {
      state.snapshot.padMemory[state.selectedPad] = true;
      updatePads(state.snapshot);
    }

    paintParam(id);
    if (state.matrixOpen) drawWave();

    invoke("setPadState", state.selectedPad, payload).then(function (info) {
      if (info && info.ok) {
        state.pad = info;
        paintParam(id);
        if (state.matrixOpen) drawWave();
      }
    });
  }

  function applyParam(id, norm, dragging) {
    if (padEditing() && PAD_PARAM[id]) {
      writePadParam(id, norm);
      return;
    }

    writeParam(id, norm, dragging);

    if (id === "matrix_amount")
      invoke("rememberMatrixAmount", valueOf(id, norm));
  }

  function paintParam(id) {
    var ctl = el("ctl-" + id);
    if (!ctl) return;

    var norm = activeNorm(id);
    var value = activeValue(id);
    var p = PARAMS[id] || { fmt: function (v) { return value; } };

    var knob = ctl.querySelector(".apc-knob-pointer");
    if (knob) {
      knob.style.transform = "translateX(-50%) rotate(" + (-135 + 270 * norm) + "deg)";
      // XL: the coloured value arc around the dial reads this.
      ctl.style.setProperty("--v", norm.toFixed(4));
    }

    var cap = ctl.querySelector(".apc-fader-cap");
    if (cap) {
      cap.style.top = (94 - 88 * norm).toFixed(2) + "%";
    }

    var read = ctl.querySelector(".apc-knob-value");
    if (read) read.textContent = p.fmt(value);

    if (id === "master_clock") {
      var clockNum = el("ctl-clock-num");
      if (clockNum) clockNum.textContent = (value / 1000).toFixed(1) + " kHz";
    }

    if (id === "filter_cutoff" || id === "resonance") {
      var hint = el("ctl-conv-hint");
      if (hint) {
        var cutoff = id === "filter_cutoff" ? value : scaledFor("filter_cutoff");
        var q = id === "resonance" ? value : scaledFor("resonance");

        if (isFinite(cutoff) && isFinite(q))
          { hint.textContent = "LPF " + fmtHz(cutoff); hint.title = "2-pole low-pass, Q " + q.toFixed(2); }
      }
    }
  }

  function paintAllParams() {
    Object.keys(PARAMS).forEach(paintParam);
  }

  function bindKnob(id) {
    var ctl = el("ctl-" + id);
    if (!ctl) return;

    var origin = null;

    ctl.addEventListener("pointerdown", function (e) {
      if (e.button !== 0) return;
      origin = { y: e.clientY, norm: activeNorm(id) };
      ctl.classList.add("is-active");
      try { ctl.setPointerCapture(e.pointerId); } catch (err) {}
      applyParam(id, origin.norm, true);
      e.preventDefault();
    });

    ctl.addEventListener("pointermove", function (e) {
      if (!origin) return;
      var travel = e.shiftKey ? 900 : 180;
      applyParam(id, origin.norm + (origin.y - e.clientY) / travel, false);
    });

    function finish() {
      if (!origin) return;
      origin = null;
      ctl.classList.remove("is-active");
      endParamDrag(id);
    }

    ctl.addEventListener("pointerup", finish);
    ctl.addEventListener("pointercancel", finish);

    ctl.addEventListener("wheel", function (e) {
      e.preventDefault();
      var step = (e.shiftKey ? 0.005 : 0.02) * (e.deltaY > 0 ? -1 : 1);
      applyParam(id, activeNorm(id) + step, false);
      endParamDrag(id);
    }, { passive: false });

    ctl.addEventListener("dblclick", function () {
      writeParam(id, normOf(id, PARAMS[id].def), false);
      endParamDrag(id);
    });

    var st = sliderState(id);
    if (st) {
      st.valueChangedEvent.addListener(function () { paintParam(id); });
      st.propertiesChangedEvent.addListener(function () { paintParam(id); });
    }

    paintParam(id);
  }

  /* ------------------------------------------------------------- flips ------ */

  function paintEngine(choice) {
    var ctl = el("ctl-engine_mode");
    if (!ctl) return;
    var label = ctl.querySelector(".apc-flip-value");
    if (label) label.textContent = ENGINE_CHOICES[choice] || ENGINE_CHOICES[0];
  }

  function paintDest(choice) {
    var ctl = el("ctl-matrix_dest");
    if (!ctl) return;

    var index = padEditing() ? matrixSelected() : choice;
    var label = ctl.querySelector(".apc-flip-value");
    if (label) label.textContent = DEST_CHOICES[index] || DEST_CHOICES[0];
    ctl.title = DEST_HELP[index] || DEST_HELP[0] ||
                "Matrix destination. DRIVE feeds the NAM input; CUTOFF shapes its output.";
  }

  /* ------------------------------------------------------------- mode menu --
     Controls with three or more modes: a click shows all of them, one more
     click sets one. The wheel (or shift-click) steps through them, both ways. */

  var modeMenu = null;

  function closeModeMenu() {
    if (!modeMenu) return;
    var m = modeMenu;
    modeMenu = null;
    document.removeEventListener("pointerdown", m.away, true);
    document.removeEventListener("keydown", m.key, true);
    window.removeEventListener("resize", closeModeMenu);
    if (m.node.parentNode) m.node.parentNode.removeChild(m.node);
  }

  /* rect: the control on screen. current: the lit entry (-1 = none). */
  function openModeMenu(owner, rect, title, names, current, choose) {
    var again = modeMenu && modeMenu.owner === owner;
    closeModeMenu();
    if (again) return;                       // a second click on the control closes it

    var node = document.createElement("div");
    node.className = "mode-menu";
    node.setAttribute("role", "listbox");
    var head = document.createElement("div");
    head.className = "mode-menu-title";
    head.textContent = title;
    node.appendChild(head);

    var focus = current;
    var items = names.map(function (name, i) {
      var b = document.createElement("button");
      b.type = "button";
      b.className = "mode-menu-item" + (i === current ? " is-on" : "");
      b.setAttribute("role", "option");
      b.setAttribute("aria-selected", i === current ? "true" : "false");
      b.textContent = name;
      b.addEventListener("click", function (e) {
        e.preventDefault();
        closeModeMenu();
        choose(i);
      });
      b.addEventListener("pointerenter", function () { mark(i); });
      node.appendChild(b);
      return b;
    });

    function mark(i) {
      focus = i;
      items.forEach(function (b, k) { b.classList.toggle("is-focus", k === i); });
    }

    document.body.appendChild(node);
    var size = node.getBoundingClientRect();
    var top = rect.bottom + 4;
    if (top + size.height > window.innerHeight - 4) top = Math.max(4, rect.top - size.height - 4);
    node.style.left = clamp(rect.left + rect.width / 2 - size.width / 2, 4,
                            Math.max(4, window.innerWidth - size.width - 4)) + "px";
    node.style.top = Math.min(top, Math.max(4, window.innerHeight - size.height - 4)) + "px";

    modeMenu = {
      owner: owner, node: node,
      away: function (e) {
        if (node.contains(e.target)) return;
        var inside = e.clientX >= rect.left && e.clientX <= rect.right &&
                     e.clientY >= rect.top && e.clientY <= rect.bottom;
        if (!inside) closeModeMenu();        // on the control itself its own click closes it
      },
      key: function (e) {
        var n = items.length;
        if (e.key === "Escape") closeModeMenu();
        else if (e.key === "ArrowDown") mark((focus + 1) % n);
        else if (e.key === "ArrowUp") mark(((focus < 0 ? 0 : focus) + n - 1) % n);
        else if (e.key === "Enter" && focus >= 0) { closeModeMenu(); choose(focus); }
        else return;
        e.preventDefault();
        e.stopPropagation();
      }
    };
    document.addEventListener("pointerdown", modeMenu.away, true);
    document.addEventListener("keydown", modeMenu.key, true);
    window.addEventListener("resize", closeModeMenu);
  }

  /* One step per wheel notch; a trackpad's many small events count as one. */
  var wheelStep = { sum: 0, at: 0 };

  function modeWheel(e, step) {
    e.preventDefault();
    var now = Date.now();
    if (now - wheelStep.at > 250) wheelStep.sum = 0;
    wheelStep.at = now;
    wheelStep.sum += e.deltaMode ? e.deltaY * 40 : e.deltaY;
    if (Math.abs(wheelStep.sum) < 60) return;
    var way = wheelStep.sum > 0 ? 1 : -1;
    wheelStep.sum = 0;
    closeModeMenu();
    step(way);
  }

  /* The page asks the engine for its state five times a second. An answer that
     was already on its way when a mode was set still shows the old one. */
  var HOLD_MS = 600;

  /* Several changes in a row: only the answer to the last one is painted. */
  var asked = {};
  function ask(what) { asked[what] = (asked[what] || 0) + 1; return asked[what]; }
  function newest(what, ticket) { return asked[what] === ticket; }

  function hold(what, value) {
    state.held = state.held || {};
    state.held[what] = { value: value, until: Date.now() + HOLD_MS };
  }

  function heldOr(what, fromEngine) {
    var h = state.held && state.held[what];
    if (!h) return fromEngine;
    if (h.value === fromEngine || Date.now() > h.until) { delete state.held[what]; return fromEngine; }
    return h.value;
  }

  var MENU_TITLES = { matrix_dest: "NAM MATRIX TARGET" };

  function bindFlip(id, choices, paint, onSelect) {
    var ctl = el("ctl-" + id);
    if (!ctl) return;

    var combo = comboState(id);
    var current = combo ? combo.getChoiceIndex() : 0;

    paint(current);

    function now() { return id === "matrix_dest" ? matrixSelected() : current; }

    function set(next) {
      current = next;
      hold(id, next);

      /* An onSelect handler may own the choice entirely. Returning false from
         it means "do not also write the global combo" - the NAM destination
         does this while a pad is being edited, so a pad edit cannot move the
         global destination. Engine mode returns undefined and still updates
         its combo, which is what commits the parameter. */
      var handled = onSelect ? onSelect(next) === false : false;
      if (combo && !handled) {
        try { combo.setChoiceIndex(next); } catch (err) {}
      }
      paint(next);
    }

    ctl.addEventListener("click", function (e) {
      e.preventDefault();
      var total = choices.length;
      if (e.shiftKey) { closeModeMenu(); set((now() + total - 1) % total); }
      else if (total < 3) set((now() + 1) % total);
      else openModeMenu(id, ctl.getBoundingClientRect(), MENU_TITLES[id] || "", choices, now(), set);
    });

    // The wheel stops at both ends: one notch too many cannot jump to the other side.
    ctl.addEventListener("wheel", function (e) {
      modeWheel(e, function (way) {
        var next = clamp(now() + way, 0, choices.length - 1);
        if (next !== now()) set(next);
      });
    }, { passive: false });

    if (combo) {
      combo.valueChangedEvent.addListener(function () {
        current = combo.getChoiceIndex();
        paint(current);
      });
      combo.propertiesChangedEvent.addListener(function () {
        current = combo.getChoiceIndex();
        paint(current);
      });
    }
  }

  /* ------------------------------------------------------------- snapshots -- */

  /* Messages keep their order, so a snapshot asked for after a click knows about it.
     One asked for before the click still has the old pad and bank: keep ours. */
  function pollSnapshot(then) {
    var picks = state.picks || 0;
    invoke("getSnapshot").then(function (snap) {
      if (!snap) return;
      if (picks !== (state.picks || 0)) { snap.bank = state.bank; snap.selectedPad = state.selectedPad; }
      applySnapshot(snap);
      if (then) then();
    });
  }

  function applySnapshot(snap) {
    state.snapshot = snap;
    if (typeof snap.padSource === "number") snap.padSource = heldOr("padSource", snap.padSource);
    paintOne(snap);

    state.bank = typeof snap.bank === "number" ? snap.bank : 0;
    var padBefore = state.selectedPad;
    state.selectedPad = typeof snap.selectedPad === "number" ? snap.selectedPad : 0;
    if (state.selectedPad !== padBefore) loadPadDetail();     // chosen on another page

    if (snap.matrixAmounts) {
      state.matrix = state.matrix || {};
      state.matrix.amounts = snap.matrixAmounts;
      if (typeof snap.matrixDest === "number") state.matrix.dest = snap.matrixDest;
      if (typeof snap.matrixAmount === "number") state.matrix.amount = snap.matrixAmount;
    }

    snap.engineMode = heldOr("engine_mode", typeof snap.engineMode === "number" ? snap.engineMode : 0);
    paintEngine(snap.engineMode);
    paintDest(currentDestIndex());

    var bits = snap.bits || 12;
    var clock = snap.clockHz || 40000;

    var machine = face.s && face.machines[face.s.machine];
    setText("ctl-lcd-engine", "MPC " + bits + "-BIT " + (clock / 1000).toFixed(1) + " kHz" +
                              (machine ? " · S-9 " + machine.name.toUpperCase() : ""));
    setText("ctl-conv-mode", (snap.engineMode || 0) === 0 ? "µ-LAW" : "LINEAR");

    var loaded = snap.loadedCount || 0;
    setText("ctl-lcd-bank", "P" + ((snap.program || 0) + 1) + " · BANK " + String.fromCharCode(65 + state.bank) +
                            " · " + loaded + " SAMPLES" +
                            (snap.seqRunning ? " · SEQ " + pad2(snap.seqNumber || 1) + (snap.recMode ? " REC" : "") : ""));

    paintPadSource(snap);
    updatePads(snap);
    updateLcdPad(snap);
    s9Refresh();
    updateBankChips();
    updateMatrixChip();
    updateNam(snap);
    updatePool(snap);
    drawMeter(snap);
  }

  function currentDestIndex() {
    var combo = comboState("matrix_dest");
    if (combo) { try { return combo.getChoiceIndex(); } catch (e) {} }
    return 0;
  }

  function setText(id, text) {
    var node = el(id);
    if (node && node.textContent !== text) node.textContent = text;
  }

  /* SECTOR 3060 PAD SOURCE: what each main pad plays, for its name and light. */
  var PAD_SOURCES = ["MPC", "S-9 PADS", "S-9 KEYS", "S-9 PADS+KEYS", "MPC + S-9", "SMART", "MPC + KEYS"];
  var PAD_SOURCE_HELP = [
    "PADS PLAY THE 3060",
    "PADS PLAY S-9 PADS 1–16",
    "PADS PLAY S-9 KEYS · A01 = C1",
    "S-9 PADS ON 36–51 · KEYS ON ALL OTHER NOTES",
    "MPC + S-9 PADS LAYERED",
    "MPC PAD · S-9 PAD WHERE THE MPC PAD IS EMPTY",
    "MPC PADS ON 36–99 · S-9 KEYS ON ALL OTHER NOTES"
  ];
  var NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

  function noteName(n) { return NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 2); }

  function padSourceOf(snap) {
    return snap && typeof snap.padSource === "number" ? snap.padSource : 0;
  }

  function padDisplay(snap) {
    var src = padSourceOf(snap);
    var mpcNames = snap.padNames || [], mpcLoaded = snap.padLoaded || [];
    var s9Names = snap.s9PadNames || [], s9Loaded = snap.s9PadLoaded || [];
    var out = { names: [], loaded: [], s9: [] };
    for (var pad = 0; pad < 16; pad++) {
      var name = mpcNames[pad], on = !!mpcLoaded[pad], s9 = false;
      var s9Name = s9Names[pad] ? "S9 " + s9Names[pad] : "S9 PAD " + pad2(pad + 1);
      if (src === 1 || src === 3) {
        name = s9Name; on = !!s9Loaded[pad]; s9 = true;
      } else if (src === 2) {
        var n = 36 + state.bank * 16 + pad;
        name = NOTE_NAMES[n % 12] + (Math.floor(n / 12) - 2) + (snap.s9Program ? " " + snap.s9Program : " S9 KEYS");
        on = !!snap.s9Program || s9Loaded.some(function (x) { return !!x; }); s9 = true;
      } else if (src === 4) {
        if (s9Loaded[pad]) { name = (on ? name + " + " : "") + s9Name; s9 = true; }
        on = on || !!s9Loaded[pad];
      } else if (src === 5 && !on && s9Loaded[pad]) {
        name = s9Name; on = true; s9 = true;
      }
      out.names.push(name); out.loaded.push(on); out.s9.push(s9);
    }
    return out;
  }

  function paintPadSource(snap) {
    var src = padSourceOf(snap);
    for (var i = 0; i < PAD_SOURCES.length; i++) {
      var chip = el("ctl-padsrc-" + i);
      if (chip) chip.classList.toggle("is-on", i === src);
    }
    var plate = document.querySelector(".apc-plate");
    if (plate) plate.setAttribute("data-padsrc", String(src));
    if (snap && snap.padSourceNote) toast(snap.padSourceNote);
  }

  function bindPadSource() {
    function set(index) {
      hold("padSource", index);
      if (state.snapshot) {
        state.snapshot.padSource = index;
        paintPadSource(state.snapshot);
        updatePads(state.snapshot);
        updateLcdPad(state.snapshot);
      }
      invoke("setPadSource", index);
      toast("PAD SOURCE · " + PAD_SOURCES[index] + " · " + PAD_SOURCE_HELP[index]);
    }
    PAD_SOURCES.forEach(function (label, index) {
      on("ctl-padsrc-" + index, function () { set(index); });
      var chip = el("ctl-padsrc-" + index);
      if (chip) chip.addEventListener("wheel", function (e) {
        modeWheel(e, function (way) {
          var now = padSourceOf(state.snapshot);
          var next = clamp(now + way, 0, PAD_SOURCES.length - 1);
          if (next !== now) set(next);
        });
      }, { passive: false });
    });
  }

  /* The sound the pad also holds in the other engine, for its second line. */
  function otherSound(snap, pad, showsS9) {
    if (snap.onePad) {
      var key = (snap.padKeys || [])[pad];
      return key >= 0 ? "KEY " + noteName(key) : (snap.padLoops || [])[pad] ? "LOOP" : "";
    }
    var src = padSourceOf(snap), mpc = (snap.padLoaded || [])[pad], s9 = (snap.s9PadLoaded || [])[pad];
    if (showsS9 && src !== 4) return mpc ? "MPC " + ((snap.padNames || [])[pad] || "") : "";
    return !showsS9 && s9 ? "S9 " + ((snap.s9PadNames || [])[pad] || "") : "";
  }

  function updatePads(snap) {
    var shown = padDisplay(snap);
    var names = shown.names;
    var loaded = shown.loaded;
    var missing = snap.padMissing || [], s9Missing = snap.s9PadMissing || [];
    var activity = snap.padActivity || [];
    var memory = snap.padMemory || [];
    s9FlashHits(snap);

    for (var pad = 0; pad < 16; pad++) {
      var node = el("ctl-pad-" + pad2(pad + 1));
      if (!node) continue;

      var nameNode = node.querySelector(".apc-pad-name");
      var raw = names[pad];
      if (nameNode && !nameNode.hasAttribute("data-default"))
        nameNode.setAttribute("data-default", nameNode.textContent);
      if (nameNode && !(typeof raw === "string" && raw.length > 0))
        raw = nameNode.getAttribute("data-default");   // back from an S-9 source: the panel's own label
      if (nameNode && typeof raw === "string" && raw.length > 0 &&
          nameNode.textContent !== raw) {
        nameNode.textContent = raw;
      }

      node.classList.toggle("is-loaded", !!loaded[pad]);
      node.classList.toggle("is-s9", !!shown.s9[pad]);
      node.classList.toggle("is-missing", !!(shown.s9[pad] ? s9Missing : missing)[pad]);
      var other = node.querySelector(".apc-pad-other"), also = otherSound(snap, pad, shown.s9[pad]);
      if (other && other.textContent !== also) other.textContent = also;
      node.classList.toggle("is-selected", pad === state.selectedPad);
      node.classList.toggle("has-memory", !!memory[pad]);

      var last = state.lastActivity[pad] || 0;
      var now = activity[pad] || 0;
      if (now !== last) {
        state.lastActivity[pad] = now;
        var vel = (snap.padVelocity || [])[pad];
        node.style.setProperty("--hit", (typeof vel === "number" ? clamp(vel, 0.25, 1) : 1).toFixed(3));
        flashPad(node);
      }
    }
  }

  function flashPad(node) {
    node.classList.add("is-hit");
    window.setTimeout(function () { node.classList.remove("is-hit"); }, 140);
  }

  function updateLcdPad(snap) {
    var names = padDisplay(snap).names;
    var name = names[state.selectedPad] || "PAD";
    setText("ctl-lcd-pad", "PAD " + pad2(state.selectedPad + 1) + " · " + name);
  }

  function updateBankChips() {
    ["a", "b", "c", "d"].forEach(function (letter, index) {
      var node = el("ctl-bank-" + letter);
      if (node) node.classList.toggle("is-on", index === state.bank);
    });

    // XL: the whole pad block lights in the active bank's colour.
    var plate = document.querySelector(".apc-plate");
    if (plate) plate.setAttribute("data-bank", "abcd".charAt(state.bank) || "a");
  }

  function updateMatrixChip() {
    var chip = el("ctl-seq-chip");
    if (!chip) return;

    chip.classList.toggle("is-on", state.matrixOpen);
    chip.classList.toggle("is-armed", state.padEdit);
    chip.textContent = state.matrixOpen ? "■ NAM MATRIX" : "▶ NAM MATRIX";
    chip.title = "NAM Matrix page. Click to open, right-click for per-pad edit.";
  }

  function updateNam(snap) {
    var node = el("ctl-nam-status");
    if (!node) return;

    var status = snap.namStatus || "none";
    var model = snap.namModel || "";

    node.classList.remove("is-loaded", "is-approx", "is-bypassed",
                          "is-loading", "is-error");

    var name = (model || "MODEL").toUpperCase();
    var text = "NAM: NO MODEL — NATIVE DSP";

    if (status === "loaded") {
      text = "NAM: " + name + " · LOADED";
      node.classList.add("is-loaded");
    } else if (status === "loading") {
      text = "NAM: " + name + " · LOADING";
      node.classList.add("is-loading");
    } else if (status === "error") {
      text = "NAM: " + name + " · LOAD FAILED";
      node.classList.add("is-error");
      if (snap.namError) node.title = snap.namError;
    } else if (status === "approx") {
      text = "NAM: " + name + " · APPROX";
      node.classList.add("is-approx");
    } else if (status === "bypassed") {
      text = "NAM: BYPASSED · NATIVE DSP";
      node.classList.add("is-bypassed");
    }

    if (!snap.namError) node.removeAttribute("title");
    el("ctl-nam-bypass").classList.toggle("is-on", status === "bypassed");
    if (snap.s9Nam !== undefined && !snap.onePad) el("s9-nam").classList.toggle("is-on", heldOr("s9Nam", snap.s9Nam ? 1 : 0) === 1);

    if (node.textContent !== text) node.textContent = text;
  }

  function updatePool(snap) {
    var loaded = snap.loadedCount || 0;
    var total = snap.totalLoaded || 0;

    if (!state.toastTimer) {
      setText("ctl-pool-status", loaded > 0
        ? loaded + " PAD" + (loaded === 1 ? "" : "S") + " IN BANK " +
          String.fromCharCode(65 + state.bank) + " · " + total + " SAMPLES IN LIBRARY"
        : "NO SAMPLES — DRAG FILES OR AN ABLETON DRUM RACK ONTO PADS");

      setText("ctl-pool-count",
              loaded + " / 16 PADS LOADED · .WAV .AIFF .FLAC .OGG .ADG · DRAG A PAD OUT TO ABLETON");
    }
  }

  function toast(message) {
    var node = el("ctl-pool-status");
    if (!node) return;

    node.textContent = message;
    if (state.toastTimer) window.clearTimeout(state.toastTimer);
    state.toastTimer = window.setTimeout(function () {
      state.toastTimer = null;
      if (state.snapshot) updatePool(state.snapshot);
    }, 3600);
  }

  /* ----------------------------------------------------------------- meter -- */

  var meterRefit = null;

  function drawMeter(snap) {
    var canvas = document.getElementById("meter-canvas");
    if (!canvas) return;

    var levels = [clamp(snap.meterL || 0, 0, 1.2), clamp(snap.meterR || 0, 0, 1.2)];

    var paint = function (ctx, w, h) {
      var style = getComputedStyle(document.documentElement);
      var inset = style.getPropertyValue("--inset").trim() || "#07080a";
      var accent = style.getPropertyValue("--accent").trim() || "#f2a33a";
      var ink2 = style.getPropertyValue("--ink-2").trim() || "#98a1aa";

      ctx.fillStyle = inset;
      ctx.fillRect(0, 0, w, h);

      function toDbV(v) { return v <= 0.0001 ? -60 : 20 * Math.log(v) / Math.LN10; }

      if (h > w * 1.2) {
        // XL: two vertical LED columns with a dB scale between them.
        var vSegs = 28;
        var head = Math.max(10, h * 0.09);
        var foot = Math.max(4, h * 0.03);
        var colW = w * 0.27;
        var gapV = Math.max(1, h * 0.004);
        var segH = (h - head - foot - gapV * (vSegs - 1)) / vSegs;
        var xs = [w * 0.08, w - w * 0.08 - colW];

        for (var col = 0; col < 2; col++) {
          var litV = Math.round(vSegs * clamp((toDbV(levels[col]) + 60) / 66, 0, 1));
          for (var k = 0; k < vSegs; k++) {
            var yv = h - foot - (k + 1) * segH - k * gapV;
            var tv = k / (vSegs - 1);
            var on = k < litV;
            var hue = tv > 0.9 ? "#ff4d5e" : (tv > 0.72 ? accent : (tv > 0.4 ? "#2be4ff" : "#3d7bff"));
            ctx.fillStyle = on ? hue : "rgba(255,255,255,.10)";
            if (on) { ctx.shadowColor = hue; ctx.shadowBlur = Math.max(2, colW * 0.35); }
            ctx.fillRect(xs[col], yv, colW, segH);
            ctx.shadowBlur = 0;
          }
        }

        ctx.fillStyle = ink2;
        ctx.font = "600 " + Math.max(7, Math.round(w * 0.11)) + "px monospace";
        ctx.textAlign = "center";
        ctx.textBaseline = "top";
        ctx.fillText(toDbV(Math.max(levels[0], levels[1])).toFixed(1), w / 2, h * 0.02);
        ctx.font = "600 " + Math.max(6, Math.round(w * 0.08)) + "px monospace";
        ctx.textBaseline = "middle";
        [0, -6, -12, -24, -48].forEach(function (d) {
          var f = (d + 60) / 66;
          var yy = h - foot - f * (h - head - foot);
          ctx.fillText(String(d), w / 2, yy);
        });
        return;
      }

      var pad = Math.max(2, w * 0.05);
      var top = h * 0.3;
      var gapY = Math.max(2, h * 0.08);
      var barH = (h - top - pad - gapY) / 2;
      var segs = 24;
      var gap = Math.max(1, w * 0.006);
      var sw = (w - pad * 2 - gap * (segs - 1)) / segs;

      function toDb(v) { return v <= 0.0001 ? -60 : 20 * Math.log(v) / Math.LN10; }

      for (var row = 0; row < 2; row++) {
        var db = toDb(levels[row]);
        var lit = Math.round(segs * clamp((db + 60) / 66, 0, 1));
        var y = top + row * (barH + gapY);

        for (var i = 0; i < segs; i++) {
          var x = pad + i * (sw + gap);
          if (i < lit) {
            var t = i / (segs - 1);
            ctx.fillStyle = t > 0.9 ? "#e5453f" : (t > 0.74 ? accent : "#7e9a5c");
          } else {
            ctx.fillStyle = "rgba(255,255,255,.08)";
          }
          ctx.fillRect(x, y, sw, barH);
        }
      }

      ctx.fillStyle = ink2;
      ctx.font = "600 " + Math.max(7, Math.round(h * 0.15)) + "px monospace";
      ctx.textAlign = "left";
      ctx.textBaseline = "top";
      ctx.fillText("MASTER", pad, h * 0.05);

      ctx.textAlign = "right";
      var peak = Math.max(levels[0], levels[1]);
      ctx.fillText(toDb(peak).toFixed(1), w - pad, h * 0.05);
    };

    if (!meterRefit && window.APC) {
      var fit = window.APC.fitCanvas(canvas, paint);
      meterRefit = { refit: fit.refit };
      return;
    }

    if (meterRefit) meterRefit.refit();
  }

  /* -------------------------------------------------------------- waveform -- */

  var waveRefit = null;

  /* Set by the ENV D-handle drag. Lives outside bindWaveform() because
     commitEnvelope() reads it, and a missing binding here used to throw on
     pointer-up, leaving the drag latched and breaking WARP afterwards. */
  var envDecayTouched = false;

  function waveGeometry(w, h) {
    return { w: w, h: h, mid: h / 2, pad: Math.max(2, w * 0.008) };
  }

  /* ---- per-pad ADSR editor (v1.3) ---------------------------------------- */

  function envGeometry(w, h) {
    var g = waveGeometry(w, h);
    var inner = Math.max(1, w - g.pad * 2);
    return {
      w: w,
      h: h,
      x0: g.pad,
      x1: w - g.pad,
      inner: inner,
      q1: g.pad + inner * 0.25,
      q2: g.pad + inner * 0.50,
      q3: g.pad + inner * 0.75,
      top: h * 0.16,
      bot: h * 0.88
    };
  }

  function envValues(pad) {
    pad = pad || {};
    return {
      attack: clamp(pad.envAttackMs === undefined ? 0.8 : pad.envAttackMs, 0, 4000),
      decay: clamp(pad.padDecayMs === undefined ? 380 : pad.padDecayMs, 20, 8000),
      sustain: clamp(pad.envSustain === undefined ? 0 : pad.envSustain, 0, 1),
      release: clamp(pad.envReleaseMs === undefined ? 5 : pad.envReleaseMs, 0, 8000)
    };
  }

  function envHandles(w, h, pad) {
    var g = envGeometry(w, h);
    var v = envValues(pad);
    var yS = g.bot - v.sustain * (g.bot - g.top);
    return {
      g: g,
      v: v,
      aX: g.x0 + Math.min(1, v.attack / 2000) * (g.q1 - g.x0),
      dX: g.q1 + Math.min(1, v.decay / 4000) * (g.q2 - g.q1),
      sX: (g.q2 + g.q3) * 0.5,
      rX: g.q3 + Math.min(1, v.release / 4000) * (g.x1 - g.q3),
      yS: yS
    };
  }

  function fmtMs(ms) {
    if (ms >= 1000) return (ms / 1000).toFixed(ms >= 10000 ? 0 : 1) + "s";
    return Math.round(ms) + "ms";
  }

  function paintEnvelopePage(ctx, w, h, style) {
    var c = envHandles(w, h, state.pad);
    var g = c.g;
    var ink2 = style.getPropertyValue("--ink-2").trim() || "#98a1aa";
    var accent = style.getPropertyValue("--accent").trim() || "#f2a33a";
    var lcd = style.getPropertyValue("--lcd").trim() || "#7e9a5c";
    var rule = style.getPropertyValue("--rule-2").trim() || "#282c33";
    var pink = style.getPropertyValue("--pink").trim() || "#ec4899";

    // quarter guides
    ctx.strokeStyle = rule;
    ctx.lineWidth = 1;
    [g.q1, g.q2, g.q3].forEach(function (x) {
      ctx.beginPath();
      ctx.moveTo(x, g.top - 6);
      ctx.lineTo(x, g.bot + 6);
      ctx.stroke();
    });

    // curve + fill
    var pts = [
      [g.x0, g.bot],
      [c.aX, g.top],
      [c.dX, c.yS],
      [g.q3, c.yS],
      [c.rX, g.bot]
    ];

    ctx.beginPath();
    ctx.moveTo(pts[0][0], pts[0][1]);
    for (var i = 1; i < pts.length; i++) ctx.lineTo(pts[i][0], pts[i][1]);

    ctx.lineWidth = 2;
    ctx.strokeStyle = accent;
    ctx.stroke();

    ctx.lineTo(c.rX, g.bot);
    ctx.lineTo(g.x0, g.bot);
    ctx.closePath();
    ctx.fillStyle = "rgba(242,163,58,.12)";
    ctx.fill();

    // sustain hold line (brighter)
    ctx.beginPath();
    ctx.moveTo(c.dX, c.yS);
    ctx.lineTo(g.q3, c.yS);
    ctx.lineWidth = 3;
    ctx.strokeStyle = lcd;
    ctx.stroke();

    // handles
    var handles = [
      [c.aX, g.top, "A", accent],
      [c.dX, c.yS, "D", accent],
      [c.sX, c.yS, "S", lcd],
      [c.rX, g.bot, "R", pink]
    ];

    ctx.font = "700 " + Math.max(7, Math.round(h * 0.09)) + "px monospace";
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";

    handles.forEach(function (hd) {
      ctx.beginPath();
      ctx.arc(hd[0], hd[1], 5, 0, Math.PI * 2);
      ctx.fillStyle = hd[3];
      ctx.fill();
      ctx.lineWidth = 1;
      ctx.strokeStyle = "#07080a";
      ctx.stroke();

      ctx.fillStyle = ink2;
      var labelY = hd[1] < g.top + 12 ? hd[1] + 14 : hd[1] - 12;
      ctx.fillText(hd[2], hd[0], labelY);
    });

    var info = el("ctl-wave-info");
    if (info) {
      info.textContent = "ADSR " + fmtMs(c.v.attack) + " / " + fmtMs(c.v.decay) +
                         " / " + Math.round(c.v.sustain * 100) + "% / " +
                         (c.v.release > 0 ? fmtMs(c.v.release) : "GLOBAL");
    }
  }

  function matrixSelected() {
    if (padEditing())
      return clamp(state.pad.padMatrixDest === undefined ? 0 : state.pad.padMatrixDest, 0, 6);

    var combo = comboState("matrix_dest");
    if (combo) { try { return clamp(combo.getChoiceIndex(), 0, 6); } catch (e) {} }
    if (state.matrix && typeof state.matrix.dest === "number")
      return clamp(state.matrix.dest, 0, 6);

    return 0;
  }

  function matrixAmounts() {
    if (padEditing()) {
      if (state.pad.padMatrixAmounts) return state.pad.padMatrixAmounts;
      var fallback = [];
      for (var i = 0; i < 7; i++) fallback.push(35);
      return fallback;
    }

    if (state.matrix && state.matrix.amounts) return state.matrix.amounts;

    var defaults = [];
    for (var j = 0; j < 7; j++) defaults.push(35);
    return defaults;
  }

  function matrixAmountFor(dest) {
    var amounts = matrixAmounts();
    var value = amounts[dest];
    return value === undefined ? 35 : value;
  }

  function selectDestination(dest) {
    dest = clamp(dest, 0, 6);

    if (padEditing()) {
      var amounts = matrixAmounts();
      var amount = matrixAmountFor(dest);

      state.pad.padMatrixDest = dest;
      state.pad.padMatrixAmount = amount;
      state.pad.elasticMemory = true;

      var padTicket = ask("pad");
      invoke("setPadState", state.selectedPad, {
        elasticMemory: true,
        padMatrixDest: dest,
        padMatrixAmount: amount,
        padMatrixAmounts: amounts
      }).then(function (info) {
        if (!newest("pad", padTicket)) return;
        if (info && info.ok) state.pad = info;
        paintDest(dest);
        paintParam("matrix_amount");
        if (state.matrixOpen) drawWave();
      });

      paintDest(dest);
      paintParam("matrix_amount");
      if (state.matrixOpen) drawWave();
      return false;
    }

    state.matrix = state.matrix || {};
    state.matrix.dest = dest;

    var ticket = ask("dest");
    invoke("selectMatrixDest", dest).then(function (m) {
      if (!newest("dest", ticket)) return;
      if (m) state.matrix = m;
      paintDest(dest);
      paintParam("matrix_amount");
      if (state.matrixOpen) drawWave();
    });

    paintDest(dest);
    if (state.matrixOpen) drawWave();
  }

  function setMatrixAmount(dest, amount) {
    dest = clamp(dest, 0, 6);
    amount = clamp(amount, -100, 100);

    if (padEditing()) {
      var amounts = matrixAmounts();
      amounts[dest] = amount;

      state.pad.padMatrixDest = dest;
      state.pad.padMatrixAmount = amount;
      state.pad.padMatrixAmounts = amounts;
      state.pad.elasticMemory = true;

      invoke("setPadState", state.selectedPad, {
        elasticMemory: true,
        padMatrixDest: dest,
        padMatrixAmount: amount,
        padMatrixAmounts: amounts
      }).then(function (info) {
        if (info && info.ok) state.pad = info;
        paintParam("matrix_amount");
        drawWave();
      });

      paintDest(dest);
      paintParam("matrix_amount");
      if (state.matrixOpen) drawWave();
      return;
    }

    state.matrix = state.matrix || {};
    state.matrix.amounts = state.matrix.amounts || matrixAmounts();
    state.matrix.amounts[dest] = amount;
    state.matrix.dest = dest;

    writeParam("matrix_amount", normOf("matrix_amount", amount), false);
    invoke("rememberMatrixAmount", amount);
    paintDest(dest);
    if (state.matrixOpen) drawWave();
  }

  /* In PAD EDIT the NAM matrix takes the left part of the screen and the
     pad's own groove (SWING / NUDGE / 96 PPQ) the right part. */
  var MATRIX_SPLIT = 0.6;

  function matrixWidth(w) {
    return padEditing() ? w * MATRIX_SPLIT : w;
  }

  function matrixSlotGeometry(w, h, index) {
    var mw = matrixWidth(w);
    var margin = Math.max(4, w * 0.018);
    var gap = Math.max(2, w * 0.008);
    var cellW = (mw - margin * 2 - gap * 6) / 7;
    return {
      x: margin + index * (cellW + gap),
      y: h * 0.23,
      w: cellW,
      h: h * 0.59,
      cellW: cellW
    };
  }

  function matrixSlotAt(e, canvas) {
    var rect = canvas.getBoundingClientRect();
    var frac = padEditing() ? MATRIX_SPLIT : 1;
    var x = clamp((e.clientX - rect.left) / Math.max(1, rect.width * frac), 0, 0.999999);
    var margin = 0.018 / frac;
    var gap = 0.008 / frac;
    var cellW = (1 - margin * 2 - gap * 6) / 7;
    return clamp(Math.floor((x - margin) / (cellW + gap)), 0, 6);
  }

  /* ------------------------------------------------------------- groove -- */

  var GRID_NAMES = ["8THS", "16THS", "32NDS"];
  var STEP_NAMES = ["FREE", "1 %", "CLASSIC"];
  var EARLY_NAMES = ["OFF", "25 MS", "CENTRE"];
  var LAYOUT_NAMES = ["CLASSIC", "HATS ONLY", "LAID BACK"];
  var PAD_SWING_MODES = ["FOLLOW", "OFF", "OWN"];
  var PPQ_MODES = ["FOLLOW", "ON", "OFF"];

  function grooveState() {
    return state.groove || { grid: 1, steps: 1, ppq96: false, accent: 0, early: 0,
                             live: false, swing: scaledFor("swing"),
                             swingPlayed: Math.round(scaledFor("swing")) };
  }

  function refreshGroove() {
    return invoke("getGrooveState").then(function (g) {
      if (g) state.groove = g;
      if (state.grooveOpen || state.matrixOpen) drawWave();
    });
  }

  function setGroove(patch, message) {
    var g = grooveState();
    Object.keys(patch).forEach(function (k) { g[k] = patch[k]; });
    state.groove = g;
    drawWave();

    var ticket = ask("groove");
    invoke("setGrooveState", patch).then(function (info) {
      if (info && newest("groove", ticket)) state.groove = info;
      if (message) toast(message);
      drawWave();
    });
  }

  function fmtSwing(v) {
    return (Math.abs(v - Math.round(v)) < 0.05 ? Math.round(v) : v.toFixed(1)) + "%";
  }

  /* Global GROOVE page cells, left to right. */
  var GROOVE_CELLS = [
    { id: "swing",  label: "SWING",
      value: function (g) { return fmtSwing(g.swingPlayed !== undefined ? g.swingPlayed : g.swing); },
      drag: true, help: "DRAG = SWING · 50 % STRAIGHT … 66 % TRIPLET" },
    { id: "grid",   label: "GRID",   value: function (g) { return GRID_NAMES[g.grid] || "16THS"; },
      help: "SWING ON 8THS / 16THS / 32NDS" },
    { id: "steps",  label: "STEPS",  value: function (g) { return STEP_NAMES[g.steps] || "1 %"; },
      help: "FREE · WHOLE % LIKE THE MACHINES · CLASSIC 50/54/58/62/66/71/75" },
    { id: "ppq96",  label: "96 PPQ", value: function (g) { return g.ppq96 ? "ON" : "OFF"; },
      help: "SNAP NOTES TO THE MPC 96 PPQ TIMING GRID" },
    { id: "accent", label: "ACCENT",
      value: function (g) { var a = Math.round(g.accent || 0); return (a > 0 ? "+" : "") + a + "%"; },
      drag: true, help: "DRAG = VELOCITY CHANGE ON SWUNG NOTES" },
    { id: "early",  label: "EARLY",  value: function (g) { return EARLY_NAMES[g.early] || "OFF"; },
      help: "25 MS LOOKAHEAD (LATENCY) · LETS NOTES MOVE EARLY · CENTRE SPLITS THE SWING" },
    { id: "live",   label: "LIVE",   value: function (g) { return g.live ? "ON" : "OFF"; },
      help: "SWING LIVE PLAYING / PAD CLICKS WHEN THE DAW IS STOPPED" },
    { id: "layout", label: "LAYOUT", value: function () { return LAYOUT_NAMES[state.grooveLayout || 0]; },
      help: "PICK A LAYOUT FOR THIS BANK'S PADS" },
    { id: "agr",    label: "TO LIVE", value: function () { return ".AGR"; },
      help: "DRAG INTO ABLETON'S GROOVE POOL" }
  ];

  /* PAD EDIT groove strip cells. */
  var PAD_GROOVE_CELLS = [
    { id: "pswing", label: "SWING", drag: true,
      value: function (p) {
        var mode = p.swingMode || 0;
        if (mode === 1) return "OFF";
        var played = p.swingPlayed !== undefined ? p.swingPlayed : 54;
        return (mode === 2 ? "OWN " : "") + fmtSwing(played);
      } },
    { id: "nudge", label: "NUDGE", drag: true,
      value: function (p) { var n = p.nudgeTicks || 0; return (n > 0 ? "+" : "") + n + " TK"; } },
    { id: "pppq", label: "96 PPQ",
      value: function (p) { return PPQ_MODES[p.ppqMode || 0]; } }
  ];

  function cellGeometry(x0, x1, h, count, index) {
    var gap = Math.max(2, (x1 - x0) * 0.012);
    var cellW = (x1 - x0 - gap * (count - 1)) / count;
    return { x: x0 + index * (cellW + gap), y: h * 0.23, w: cellW, h: h * 0.7 };
  }

  function groovePageRange(w) {
    var margin = Math.max(4, w * 0.018);
    return [margin, w - margin];
  }

  function padGrooveRange(w) {
    var margin = Math.max(4, w * 0.018);
    return [w * MATRIX_SPLIT + margin, w - margin];
  }

  function cellAt(e, canvas, range, count) {
    var rect = canvas.getBoundingClientRect();
    var x = e.clientX - rect.left;
    for (var i = 0; i < count; i++) {
      var g = cellGeometry(range[0], range[1], rect.height, count, i);
      if (x >= g.x && x <= g.x + g.w) return i;
    }
    return -1;
  }

  function paintCell(ctx, g, h, label, value, colours, highlight) {
    ctx.fillStyle = "rgba(152,161,170,.06)";
    ctx.fillRect(g.x, g.y, g.w, g.h);
    ctx.strokeStyle = highlight ? colours.accent : colours.rule;
    ctx.lineWidth = highlight ? 2 : 1;
    ctx.strokeRect(g.x + 0.5, g.y + 0.5, g.w - 1, g.h - 1);

    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    ctx.font = "700 " + Math.max(6, Math.round(h * 0.085)) + "px monospace";
    ctx.fillStyle = colours.ink2;
    ctx.fillText(label, g.x + g.w / 2, g.y + Math.max(2, h * 0.03));

    ctx.textBaseline = "middle";
    ctx.font = "700 " + Math.max(7, Math.round(h * 0.12)) + "px monospace";
    ctx.fillStyle = highlight ? colours.accent : colours.lcd;
    ctx.fillText(value, g.x + g.w / 2, g.y + g.h * 0.62, g.w - 4);
  }

  function grooveColours(style) {
    return {
      accent: style.getPropertyValue("--accent").trim() || "#f2a33a",
      lcd: style.getPropertyValue("--lcd").trim() || "#7e9a5c",
      rule: style.getPropertyValue("--rule").trim() || "#34383f",
      ink2: style.getPropertyValue("--ink-2").trim() || "#98a1aa",
      pink: style.getPropertyValue("--pink").trim() || "#ec4899"
    };
  }

  function paintGroovePage(ctx, w, h, style) {
    var c = grooveColours(style);
    var g = grooveState();
    var margin = Math.max(4, w * 0.018);

    ctx.textAlign = "left";
    ctx.textBaseline = "top";
    ctx.font = "700 " + Math.max(7, Math.round(h * 0.1)) + "px monospace";
    ctx.fillStyle = c.lcd;
    ctx.fillText("MPC GROOVE · " + (GRID_NAMES[g.grid] || "16THS") + " · " +
                 fmtSwing(g.swingPlayed !== undefined ? g.swingPlayed : g.swing) +
                 (g.early ? " · EARLY " + (g.early === 2 ? "CENTRED" : "25 MS") : ""),
                 margin, Math.max(3, h * 0.05));

    ctx.textAlign = "right";
    ctx.fillStyle = c.ink2;
    ctx.fillText("DAW MIDI", w - margin, Math.max(3, h * 0.05));

    var range = groovePageRange(w);
    for (var i = 0; i < GROOVE_CELLS.length; i++) {
      var cell = GROOVE_CELLS[i];
      var on = (cell.id === "ppq96" && g.ppq96) || (cell.id === "live" && g.live) ||
               (cell.id === "early" && g.early > 0) || state.grooveHover === i;
      paintCell(ctx, cellGeometry(range[0], range[1], h, GROOVE_CELLS.length, i), h,
                cell.label, cell.value(g), c, on);
    }

    var info = el("ctl-wave-info");
    if (info) {
      var hover = GROOVE_CELLS[state.grooveHover];
      info.textContent = hover ? hover.help : "GROOVE · RIGHT-CLICK SWING TO CLOSE";
    }
  }

  function paintPadGrooveStrip(ctx, w, h, style) {
    var c = grooveColours(style);
    var p = state.pad || {};
    var range = padGrooveRange(w);

    ctx.strokeStyle = c.rule;
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(w * MATRIX_SPLIT, h * 0.2);
    ctx.lineTo(w * MATRIX_SPLIT, h * 0.95);
    ctx.stroke();

    ctx.textAlign = "left";
    ctx.textBaseline = "top";
    ctx.font = "700 " + Math.max(6, Math.round(h * 0.085)) + "px monospace";
    ctx.fillStyle = c.pink;
    ctx.fillText("PAD GROOVE", range[0], h * 0.13);

    for (var i = 0; i < PAD_GROOVE_CELLS.length; i++) {
      var cell = PAD_GROOVE_CELLS[i];
      var on = (cell.id === "pswing" && (p.swingMode || 0) !== 0) ||
               (cell.id === "nudge" && (p.nudgeTicks || 0) !== 0) ||
               (cell.id === "pppq" && (p.ppqMode || 0) !== 0);
      var g = cellGeometry(range[0], range[1], h, PAD_GROOVE_CELLS.length, i);
      g.y = h * 0.25;
      g.h = h * 0.68;
      paintCell(ctx, g, h, cell.label, cell.value(p), c, on);
    }
  }

  function commitPadGroove(patch) {
    if (!state.pad) return;
    Object.keys(patch).forEach(function (k) { state.pad[k] = patch[k]; });
    drawWave();
    paintParam("swing");

    var ticket = ask("pad");
    invoke("setPadState", state.selectedPad, patch).then(function (info) {
      if (info && info.ok && newest("pad", ticket)) {
        state.pad = info;
        drawWave();
        paintParam("swing");
      }
    });
  }

  /* Press on a groove cell: a click shows its modes, vertical drags change values. */
  function grooveCellDown(kind, index, e) {
    state.grooveDrag = { kind: kind, index: index, y: e.clientY, moved: false,
                         start: grooveDragStart(kind, index), x: e.clientX };
  }

  function grooveDragStart(kind, index) {
    if (kind === "global") {
      var id = GROOVE_CELLS[index].id;
      var g = grooveState();
      if (id === "swing") return scaledFor("swing");
      if (id === "accent") return g.accent || 0;
      return 0;
    }
    var p = state.pad || {};
    var pid = PAD_GROOVE_CELLS[index].id;
    if (pid === "pswing") return p.swingPlayed !== undefined ? p.swingPlayed : 54;
    if (pid === "nudge") return p.nudgeTicks || 0;
    return 0;
  }

  function grooveCellMove(e) {
    var d = state.grooveDrag;
    if (!d) return;

    var dy = d.y - e.clientY;
    var dx = e.clientX - d.x;
    if (!d.moved && dx * dx + dy * dy < 16) return;
    d.moved = true;

    if (d.kind === "global") {
      var id = GROOVE_CELLS[d.index].id;

      if (id === "agr") {
        if (!d.dragged) {
          d.dragged = true;
          toast("GROOVE · DROP INTO ABLETON'S GROOVE POOL");
          invoke("dragToDaw", "groove", 0).then(function (info) {
            if (info && !info.ok) toast(((info.error) || "DRAG FAILED").toUpperCase());
          });
        }
        return;
      }

      if (id === "swing") {
        writeParam("swing", normOf("swing", clamp(d.start + dy / 8, 50, 75)), true);
        var g = grooveState();
        g.swing = valueOf("swing", local.swing);
        state.groove = g;
        if (state.grooveTimer) clearTimeout(state.grooveTimer);
        state.grooveTimer = setTimeout(refreshGroove, 60);
        drawWave();
      } else if (id === "accent") {
        var accent = Math.round(clamp(d.start + dy / 4, -30, 30));
        if (accent !== Math.round(grooveState().accent || 0)) setGroove({ accent: accent });
      }
      return;
    }

    var pid = PAD_GROOVE_CELLS[d.index].id;
    if (pid === "pswing") {
      var pct = Math.round(clamp(d.start + dy / 8, 50, 75) * 2) / 2;
      state.pad.swingPlayed = pct;
      commitPadGroove({ swingMode: 2, padSwingPct: pct });
    } else if (pid === "nudge") {
      var ticks = Math.round(clamp(d.start + dy / 10, -12, 12));
      if (ticks !== (state.pad.nudgeTicks || 0)) commitPadGroove({ nudgeTicks: ticks });
    }
  }

  /* The groove cells that have modes: names, the one in use, and how to set one.
     Shared by the click menu and the wheel. */
  function grooveModes(kind, index) {
    if (kind === "global") {
      var g = grooveState();
      switch (GROOVE_CELLS[index].id) {
        case "grid": return { names: GRID_NAMES, current: g.grid || 0, set: function (i) {
          setGroove({ grid: i }, "SWING GRID · " + GRID_NAMES[i]); } };
        case "steps": return { names: STEP_NAMES, current: g.steps || 0, set: function (i) {
          setGroove({ steps: i }, "SWING STEPS · " + STEP_NAMES[i]); } };
        case "early": return { names: EARLY_NAMES, current: g.early || 0, set: function (i) {
          setGroove({ early: i }, i === 0 ? "EARLY OFF · NO EXTRA LATENCY"
                                : (i === 1 ? "EARLY ON · 25 MS LATENCY · NOTES CAN MOVE EARLY"
                                           : "EARLY CENTRED · SWING SPLIT AROUND THE GRID")); } };
        case "ppq96": return { names: ["OFF", "ON"], current: g.ppq96 ? 1 : 0, set: function (i) {
          setGroove({ ppq96: i === 1 }, i ? "96 PPQ GRID ON · MPC TIMING" : "96 PPQ GRID OFF"); } };
        case "live": return { names: ["OFF", "ON"], current: g.live ? 1 : 0, set: function (i) {
          setGroove({ live: i === 1 }, i ? "LIVE SWING ON · PLAYING IS SWUNG WHEN STOPPED" : "LIVE SWING OFF"); } };
        /* A layout rewrites the bank's pads, so only a click on its name applies it. */
        case "layout": return { names: LAYOUT_NAMES, noWheel: true,
                                current: state.grooveLayout === undefined ? -1 : state.grooveLayout, set: function (i) {
          state.grooveLayout = i;
          invoke("applyGrooveLayout", i).then(function () {
            toast("BANK " + String.fromCharCode(65 + state.bank) + " · LAYOUT " + LAYOUT_NAMES[i]);
            loadPadDetail();
            drawWave();
          }); } };
      }
      return null;
    }

    if (!state.pad) return null;
    var p = state.pad;
    var pad = "PAD " + pad2(state.selectedPad + 1);
    switch (PAD_GROOVE_CELLS[index].id) {
      case "pswing": return { names: PAD_SWING_MODES, current: p.swingMode || 0, set: function (i) {
        commitPadGroove({ swingMode: i });
        toast(pad + " SWING · " + PAD_SWING_MODES[i]); } };
      case "pppq": return { names: PPQ_MODES, current: p.ppqMode || 0, set: function (i) {
        commitPadGroove({ ppqMode: i });
        toast(pad + " 96 PPQ · " + PPQ_MODES[i]); } };
    }
    return null;
  }

  function grooveCellRect(kind, index) {
    var canvas = document.getElementById("wave-canvas");
    var r = canvas.getBoundingClientRect();
    var pad = kind === "pad";
    var range = pad ? padGrooveRange(r.width) : groovePageRange(r.width);
    var g = cellGeometry(range[0], range[1], r.height, (pad ? PAD_GROOVE_CELLS : GROOVE_CELLS).length, index);
    return { left: r.left + g.x, right: r.left + g.x + g.w, width: g.w,
             top: r.top + r.height * 0.23, bottom: r.top + r.height * 0.93 };
  }

  /* The groove cell under the mouse, or null when another page is showing. */
  function grooveCellUnder(e, canvas) {
    var r = canvas.getBoundingClientRect();
    var kind = state.grooveOpen ? "global"
             : (state.matrixOpen && padEditing() && e.clientX - r.left > r.width * MATRIX_SPLIT) ? "pad" : null;
    if (!kind) return null;
    var index = cellAt(e, canvas, kind === "pad" ? padGrooveRange(r.width) : groovePageRange(r.width),
                       (kind === "pad" ? PAD_GROOVE_CELLS : GROOVE_CELLS).length);
    return index < 0 ? null : { kind: kind, index: index };
  }

  function grooveCellUp(e) {
    var d = state.grooveDrag;
    state.grooveDrag = null;
    if (!d) return;

    var id = (d.kind === "global" ? GROOVE_CELLS : PAD_GROOVE_CELLS)[d.index].id;
    if (id === "swing") { endParamDrag("swing"); refreshGroove(); return; }
    if (d.moved || (e && e.type === "pointercancel")) return;

    var modes = grooveModes(d.kind, d.index);
    if (modes) {
      var n = modes.names.length;
      if (e && e.shiftKey) { closeModeMenu(); modes.set((Math.max(0, modes.current) + n - 1) % n); }
      else if (n < 3) modes.set((modes.current + 1) % n);
      else openModeMenu(d.kind + d.index, grooveCellRect(d.kind, d.index),
                        (d.kind === "pad" ? "PAD " + pad2(state.selectedPad + 1) + " " : "") +
                        (d.kind === "pad" ? PAD_GROOVE_CELLS : GROOVE_CELLS)[d.index].label,
                        modes.names, modes.current, modes.set);
    } else if (id === "agr") toast("DRAG .AGR INTO ABLETON'S GROOVE POOL");
    else if (id === "accent") toast("DRAG UP / DOWN · ACCENT ON SWUNG NOTES");
    else if (id === "nudge") toast("DRAG UP = LATER · DOWN = EARLIER (NEEDS EARLY)");
  }

  function toggleGroovePage(open) {
    state.grooveOpen = open === undefined ? !state.grooveOpen : open;
    if (state.grooveOpen && state.mode === "matrix") state.mode = state.pageBefore || "trim";

    if (state.grooveOpen) {
      state.matrixOpen = false;
      state.padEdit = false;
      refreshGroove();
      paintAllParams();
      toast("MPC GROOVE · SWING FOR DAW MIDI");
    }

    setModeChips();
    updateMatrixChip();
    drawWave();
  }

  function paintMatrixPage(ctx, w, h, style) {
    var accent = style.getPropertyValue("--accent").trim() || "#f2a33a";
    var lcd = style.getPropertyValue("--lcd").trim() || "#7e9a5c";
    var rule = style.getPropertyValue("--rule").trim() || "#34383f";
    var ink2 = style.getPropertyValue("--ink-2").trim() || "#98a1aa";
    var pink = style.getPropertyValue("--pink").trim() || "#ec4899";

    var selected = matrixSelected();
    var amounts = matrixAmounts();
    var mode = padEditing() ? "PAD EDIT" : "GLOBAL";

    ctx.textAlign = "left";
    ctx.textBaseline = "top";
    ctx.font = "700 " + Math.max(7, Math.round(h * 0.1)) + "px monospace";
    ctx.fillStyle = lcd;
    ctx.fillText("NAM MATRIX · BANK " + String.fromCharCode(65 + state.bank) +
                 " · PAD " + pad2(state.selectedPad + 1), Math.max(4, w * 0.018),
                 Math.max(3, h * 0.05));

    ctx.textAlign = "right";
    ctx.fillStyle = padEditing() ? pink : ink2;
    ctx.fillText(mode, w - Math.max(4, w * 0.018), Math.max(3, h * 0.05));

    for (var i = 0; i < 7; i++) {
      var g = matrixSlotGeometry(w, h, i);
      var amount = amounts[i] === undefined ? 35 : amounts[i];
      var isSelected = i === selected;
      var labelH = Math.max(10, h * 0.12);
      var valueH = Math.max(10, h * 0.13);
      var barTop = g.y + labelH;
      var barBottom = g.y + g.h - valueH;
      var barH = Math.max(8, barBottom - barTop);
      var center = barTop + barH / 2;

      ctx.fillStyle = "rgba(152,161,170,.06)";
      ctx.fillRect(g.x, g.y, g.w, g.h);

      ctx.strokeStyle = isSelected ? accent : rule;
      ctx.lineWidth = isSelected ? 2 : 1;
      ctx.strokeRect(g.x + 0.5, g.y + 0.5, g.w - 1, g.h - 1);

      ctx.textAlign = "center";
      ctx.textBaseline = "top";
      ctx.font = "700 " + Math.max(6, Math.round(h * 0.085)) + "px monospace";
      ctx.fillStyle = isSelected ? accent : ink2;
      ctx.fillText(DEST_ABBR[i], g.x + g.w / 2, g.y + Math.max(2, h * 0.025));

      ctx.strokeStyle = "rgba(152,161,170,.35)";
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(g.x + 3, center);
      ctx.lineTo(g.x + g.w - 3, center);
      ctx.stroke();

      var fillH = barH / 2 * clamp(Math.abs(amount) / 100, 0, 1);
      if (fillH > 0.5) {
        ctx.fillStyle = amount >= 0 ? accent : pink;
        ctx.fillRect(g.x + 4,
                     amount >= 0 ? center - fillH : center,
                     Math.max(1, g.w - 8),
                     fillH);
      }

      ctx.fillStyle = amount === 0 ? ink2 : (amount > 0 ? accent : pink);
      ctx.font = "700 " + Math.max(6, Math.round(h * 0.08)) + "px monospace";
      ctx.textBaseline = "bottom";
      ctx.fillText((amount > 0 ? "+" : "") + Math.round(amount) + "%",
                   g.x + g.w / 2, g.y + g.h - Math.max(1, h * 0.02));
    }

    var info = el("ctl-wave-info");
    if (info) {
      info.textContent = "NAM · " + DEST_CHOICES[selected] + " · " +
                         (matrixAmountFor(selected) > 0 ? "+" : "") +
                         Math.round(matrixAmountFor(selected)) + "% · " + mode;
    }
  }

  function drawWave() {
    var canvas = document.getElementById("wave-canvas");
    if (!canvas) return;

    var paint = function (ctx, w, h) {
      var style = getComputedStyle(document.documentElement);
      var inset = style.getPropertyValue("--inset").trim() || "#07080a";
      var ink2 = style.getPropertyValue("--ink-2").trim() || "#98a1aa";
      var lcd = style.getPropertyValue("--lcd").trim() || "#7e9a5c";
      var accent2 = style.getPropertyValue("--accent-2").trim() || "#e5453f";
      var accent = style.getPropertyValue("--accent").trim() || "#f2a33a";
      var pink = style.getPropertyValue("--pink").trim() || "#ec4899";
      var rule = style.getPropertyValue("--rule-2").trim() || "#282c33";

      var g = waveGeometry(w, h);

      ctx.fillStyle = inset;
      ctx.fillRect(0, 0, w, h);

      if (state.grooveOpen) {
        paintGroovePage(ctx, w, h, style);
        return;
      }

      if (state.matrixOpen) {
        paintMatrixPage(ctx, w, h, style);
        if (padEditing()) paintPadGrooveStrip(ctx, w, h, style);
        return;
      }

      if (state.mode === "env") {
        paintEnvelopePage(ctx, w, h, style);
        return;
      }

      ctx.strokeStyle = rule;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(0, g.mid);
      ctx.lineTo(w, g.mid);
      ctx.stroke();

      var pad = state.pad || { trimStart: 0, trimEnd: 1, markers: [] };
      var startX = g.pad + (w - g.pad * 2) * clamp(pad.trimStart || 0, 0, 1);
      var endX = g.pad + (w - g.pad * 2) * clamp(pad.trimEnd === undefined ? 1 : pad.trimEnd, 0, 1);

      var peaks = state.peaks;

      if (peaks && peaks.max && peaks.max.length > 0) {
        var n = peaks.max.length;
        var amp = (h * 0.84) / 2;

        for (var i = 0; i < n; i++) {
          var x = g.pad + (w - g.pad * 2) * (i / Math.max(1, n - 1));
          var hi = clamp(peaks.max[i] || 0, -1, 1) * amp;
          var lo = clamp(peaks.min[i] || 0, -1, 1) * amp;

          var inside = x >= startX && x <= endX;
          ctx.strokeStyle = inside ? ink2 : "rgba(152,161,170,.22)";

          ctx.beginPath();
          ctx.moveTo(x, g.mid - hi);
          ctx.lineTo(x, g.mid - lo);
          ctx.stroke();
        }
      } else {
        ctx.fillStyle = "rgba(152,161,170,.35)";
        ctx.font = "600 " + Math.max(7, Math.round(h * 0.1)) + "px monospace";
        ctx.textAlign = "center";
        ctx.textBaseline = "middle";
        ctx.fillText(state.mode === "warp"
                         ? "SYNTH VOICE — WARPABLE · CLICK = ADD PIN"
                         : "NO SAMPLE — DROP A FILE OR USE LOAD", w / 2, g.mid);
      }

      // the loop (one sound per pad)
      if (isOne() && (face.loop || (pad.loopStart >= 0 && pad.frames > 0))) {
        var loop = face.loop || [pad.loopStart / pad.frames, (pad.loopEnd + 1) / pad.frames];
        var lx = g.pad + (w - g.pad * 2) * loop[0], ly = g.pad + (w - g.pad * 2) * loop[1];
        ctx.fillStyle = state.mode === "loop" ? "rgba(255,178,62,.22)" : "rgba(255,178,62,.10)";
        ctx.fillRect(lx, 0, ly - lx, h);
        ctx.fillStyle = "#FFB23E";
        ctx.fillRect(lx - 1, 0, 2, h); ctx.fillRect(ly - 1, 0, 2, h);
      }

      // trim region tint
      ctx.fillStyle = "rgba(126,154,92,.1)";
      ctx.fillRect(startX, 0, Math.max(0, endX - startX), h);

      // in / out lines (green in, red out)
      ctx.strokeStyle = lcd;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(startX, 0);
      ctx.lineTo(startX, h);
      ctx.stroke();

      ctx.strokeStyle = accent2;
      ctx.beginPath();
      ctx.moveTo(endX, 0);
      ctx.lineTo(endX, h);
      ctx.stroke();

      // warp pins: dashed line = source position, solid line = output target
      var markers = pad.markers || [];

      ctx.lineWidth = 1;

      for (var m = 0; m < markers.length; m++) {
        var srcX = g.pad + (w - g.pad * 2) * clamp(markers[m].position || 0, 0, 1);
        var tgtX = g.pad + (w - g.pad * 2) * clamp(
          markers[m].targetTime === undefined ? (markers[m].position || 0)
                                              : markers[m].targetTime, 0, 1);

        ctx.strokeStyle = pink;
        ctx.setLineDash([3, 3]);
        ctx.beginPath();
        ctx.moveTo(srcX, 0);
        ctx.lineTo(srcX, h);
        ctx.stroke();

        ctx.setLineDash([]);
        ctx.strokeStyle = accent;
        ctx.beginPath();
        ctx.moveTo(tgtX, 0);
        ctx.lineTo(tgtX, h);
        ctx.stroke();

        if (Math.abs(tgtX - srcX) > 0.5) {
          ctx.strokeStyle = "rgba(242,163,58,.65)";
          ctx.beginPath();
          ctx.moveTo(srcX, 6);
          ctx.lineTo(tgtX, 6);
          ctx.stroke();
        }

        ctx.fillStyle = accent;
        ctx.beginPath();
        ctx.arc(tgtX, 6, 2.5, 0, Math.PI * 2);
        ctx.fill();
      }

      ctx.fillStyle = pink;
      for (var k = 0; k < markers.length; k++) {
        var px = g.pad + (w - g.pad * 2) * clamp(markers[k].position || 0, 0, 1);
        ctx.beginPath();
        ctx.moveTo(px, 0);
        ctx.lineTo(px - 4, 7);
        ctx.lineTo(px + 4, 7);
        ctx.closePath();
        ctx.fill();
      }

      // readout
      var info = el("ctl-wave-info");
      if (info) {
        info.textContent = "TRIM " + Math.round((pad.trimStart || 0) * 100) + "–" +
                           Math.round((pad.trimEnd === undefined ? 1 : pad.trimEnd) * 100) +
                           "% · PINS " + markers.length + (isOne() && pad.loopStart >= 0 ? " · LOOP" : "") +
                           (pad.elasticMemory ? " · MEM" : "");
      }
    };

    if (!waveRefit && window.APC) {
      var fit = window.APC.fitCanvas(canvas, paint);
      waveRefit = { refit: fit.refit };
      return;
    }

    if (waveRefit) waveRefit.refit();
  }

  function loadPadDetail() {
    var pad = state.selectedPad;

    invoke("getPadState", pad).then(function (info) {
      if (info && info.ok) {
        state.pad = info;
        sortMarkers(state.pad.markers || []);
        drawWave();
      }
    });

    invoke("getPeaks", pad, 512).then(function (peaks) {
      if (peaks) {
        state.peaks = peaks;
        drawWave();
      }
    });

    refreshMatrix();

    if (padEditing()) {
      if (state.pad && !state.pad.elasticMemory) ensurePadMemory();
      else Object.keys(PAD_PARAM).forEach(function (id) { paintParam(id); });
    }
  }

  function commitPad() {
    if (!state.pad) return;

    var payload = {
      trimStart: state.pad.trimStart,
      trimEnd: state.pad.trimEnd,
      reverse: !!state.pad.reverse,
      markers: sortMarkers(state.pad.markers || [])
    };

    invoke("setPadState", state.selectedPad, payload).then(function (info) {
      if (info && info.ok) {
        state.pad = info;
        drawWave();
      }
    });
  }

  function commitEnvelope() {
    if (!state.pad) return;

    var v = envValues(state.pad);
    var needsCapture = envDecayTouched && !state.pad.elasticMemory && !state.pad.ownDecay;

    var send = function () {
      invoke("setPadState", state.selectedPad, {
        envAttackMs: v.attack,
        envSustain: v.sustain,
        envReleaseMs: v.release,
        padDecayMs: v.decay
      }).then(function (info) {
        if (info && info.ok) {
          state.pad = info;
          drawWave();
        }
      });
    };

    /* Decay is the one envelope value that follows the live DECAY knob until a
       pad has its own rig. Freezing the pad on the first D drag makes the edit
       stick and matches PAD EDIT's auto-capture, without capturing the whole
       rig when only A, S or R moves. */
    if (needsCapture) {
      invoke("capturePadMemory", state.selectedPad).then(function (info) {
        if (info && info.ok) {
          state.pad = info;

          if (state.snapshot && state.snapshot.padMemory) {
            state.snapshot.padMemory[state.selectedPad] = true;
            updatePads(state.snapshot);
          }
        }
        send();
      });
    } else {
      send();
    }
  }

  function refreshMatrix() {
    invoke("getMatrixState").then(function (m) {
      if (!m) return;
      state.matrix = m;
      if (state.matrixOpen && !padEditing()) {
        paintDest(m.dest);
        paintParam("matrix_amount");
      }
      if (state.matrixOpen) drawWave();
    });
  }

  function wavePosition(e, canvas) {
    var rect = canvas.getBoundingClientRect();
    return clamp((e.clientX - rect.left) / Math.max(1, rect.width), 0, 1);
  }

  function nearestTrimEdge(position) {
    var pad = state.pad || {};
    var start = pad.trimStart || 0;
    var end = pad.trimEnd === undefined ? 1 : pad.trimEnd;
    return Math.abs(position - start) <= Math.abs(position - end) ? "trimStart" : "trimEnd";
  }

  function markerTarget(marker) {
    return marker.targetTime === undefined
      ? (marker.position || 0)
      : marker.targetTime;
  }

  function sortMarkers(markers) {
    markers.sort(function (a, b) {
      return (a.position || 0) - (b.position || 0);
    });
    return markers;
  }

  function bindWaveform() {
    var canvas = document.getElementById("wave-canvas");
    if (!canvas) return;

    var dragEdge = null;
    var dragMarker = -1;
    var envDrag = null;

    canvas.addEventListener("pointerdown", function (e) {
      if (e.button !== 0) return;

      if (state.grooveOpen) {
        var gi = cellAt(e, canvas, groovePageRange(canvas.getBoundingClientRect().width),
                        GROOVE_CELLS.length);
        if (gi >= 0) {
          grooveCellDown("global", gi, e);
          try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
        }
        e.preventDefault();
        return;
      }

      if (state.matrixOpen && padEditing()) {
        var crect = canvas.getBoundingClientRect();
        if (e.clientX - crect.left > crect.width * MATRIX_SPLIT) {
          var pi = cellAt(e, canvas, padGrooveRange(crect.width), PAD_GROOVE_CELLS.length);
          if (pi >= 0) {
            grooveCellDown("pad", pi, e);
            try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
          }
          e.preventDefault();
          return;
        }
      }

      if (state.matrixOpen) {
        var slot = matrixSlotAt(e, canvas);
        selectDestination(slot);
        state.matrixDragging = true;
        state.matrixDragSlot = slot;
        state.matrixDragValue = matrixAmountFor(slot);
        try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
        e.preventDefault();
        return;
      }

      if (state.mode === "env") {
        if (!state.pad) { loadPadDetail(); return; }

        var erect = canvas.getBoundingClientRect();
        var ex = e.clientX - erect.left;
        var ey = e.clientY - erect.top;
        var eh = envHandles (erect.width, erect.height, state.pad);
        var choices = [
          ["a", eh.aX, eh.g.top],
          ["d", eh.dX, eh.yS],
          ["s", eh.sX, eh.yS],
          ["r", eh.rX, eh.g.bot]
        ];
        var bestHandle = null;
        var bestDistance = 16;

        choices.forEach(function (choice) {
          var dist = Math.hypot(ex - choice[1], ey - choice[2]);
          if (dist < bestDistance) { bestDistance = dist; bestHandle = choice[0]; }
        });

        if (bestHandle) {
          envDrag = bestHandle;
          try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
          e.preventDefault();
        }
        return;
      }

      var position = wavePosition(e, canvas);

      if (state.mode === "warp") {
        if (!state.pad) { loadPadDetail(); return; }

        var markers = (state.pad && state.pad.markers) || [];
        dragMarker = -1;

        var bestDistance = 1.0;

        for (var i = 0; i < markers.length; i++) {
          var marker = markers[i];
          var source = marker.position || 0;
          var target = marker.targetTime === undefined ? source : marker.targetTime;
          var distance = Math.min(Math.abs(source - position), Math.abs(target - position));

          if (distance < bestDistance) {
            bestDistance = distance;
            dragMarker = i;
          }
        }

        if (dragMarker >= 0 && bestDistance < 0.02 && e.altKey) {
          markers.splice(dragMarker, 1);
          dragMarker = -1;
          commitPad();
          drawWave();
          e.preventDefault();
          return;
        }

        if (dragMarker === -1 || bestDistance >= 0.02) {
          if (markers.length >= 8) { toast("WARP: MAX 8 PINS"); return; }

          if (!state.pad) state.pad = { trimStart: 0, trimEnd: 1, markers: [] };

          var added = { position: position, targetTime: position };
          var next = sortMarkers(markers.concat([added]));
          var index = next.indexOf(added);
          var lower = index > 0 ? markerTarget(next[index - 1]) + 0.0005 : 0.0005;
          var upper = index < next.length - 1
            ? markerTarget(next[index + 1]) - 0.0005 : 0.9995;

          if (lower > upper) {
            toast("WARP: NO ROOM BETWEEN PINS HERE");
            return;
          }

          added.targetTime = clamp(position, lower, upper);
          state.pad.markers = next;
          dragMarker = index;
          commitPad();
        }

        try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
        drawWave();
      } else if (state.pad) {
        dragEdge = nearestTrimEdge(position);
        state.pad[dragEdge] = position;
        if (state.pad.trimEnd < state.pad.trimStart + 0.002) {
          state.pad.trimEnd = Math.min(1, state.pad.trimStart + 0.002);
        }
        try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
        drawWave();
      }

      e.preventDefault();
    });

    canvas.addEventListener("pointermove", function (e) {
      if (state.grooveDrag) {
        grooveCellMove(e);
        return;
      }

      if (state.grooveOpen) {
        var hi = cellAt(e, canvas, groovePageRange(canvas.getBoundingClientRect().width),
                        GROOVE_CELLS.length);
        if (hi !== state.grooveHover) {
          state.grooveHover = hi;
          drawWave();
        }
        return;
      }

      if (state.matrixDragging) {
        var mrect = canvas.getBoundingClientRect();
        var mw = Math.max(1, mrect.width);
        var mh = Math.max(1, mrect.height);
        var slot = matrixSlotGeometry(mw, mh, state.matrixDragSlot);
        var y = clamp(e.clientY - mrect.top, 0, mh);
        var center = slot.y + slot.h / 2;
        var amount = clamp((center - y) / Math.max(1, slot.h / 2) * 100, -100, 100);
        state.matrixDragValue = amount;
        setMatrixAmount(state.matrixDragSlot, amount);
        return;
      }

      if (envDrag) {
        var erect = canvas.getBoundingClientRect();
        var ex = clamp(e.clientX - erect.left, 0, erect.width);
        var ey = clamp(e.clientY - erect.top, 0, erect.height);
        var eh = envHandles (erect.width, erect.height, state.pad || {});
        var g = eh.g;

        if (!state.pad) state.pad = {};

        if (envDrag === "a") {
          state.pad.envAttackMs = clamp((ex - g.x0) / Math.max(1, g.q1 - g.x0), 0, 1) * 2000;
        } else if (envDrag === "d") {
          state.pad.padDecayMs = clamp((ex - g.q1) / Math.max(1, g.q2 - g.q1), 0, 1) * 4000;
          envDecayTouched = true;
        } else if (envDrag === "r") {
          state.pad.envReleaseMs = clamp((ex - g.q3) / Math.max(1, g.x1 - g.q3), 0, 1) * 4000;
        } else if (envDrag === "s") {
          state.pad.envSustain = clamp((g.bot - ey) / Math.max(1, g.bot - g.top), 0, 1);
        }

        drawWave();
        return;
      }

      if (dragEdge === null && dragMarker < 0) return;

      var position = wavePosition(e, canvas);

      if (dragEdge !== null && state.pad) {
        state.pad[dragEdge] = position;
        if (state.pad.trimEnd < state.pad.trimStart + 0.002) {
          if (dragEdge === "trimStart") state.pad.trimStart = Math.max(0, state.pad.trimEnd - 0.002);
          else state.pad.trimEnd = Math.min(1, state.pad.trimStart + 0.002);
        }
        drawWave();
      } else if (dragMarker >= 0 && state.pad && state.pad.markers[dragMarker]) {
        var markers = state.pad.markers;
        var lower = dragMarker > 0
          ? markerTarget(markers[dragMarker - 1]) + 0.0005
          : 0.0005;
        var upper = dragMarker < markers.length - 1
          ? markerTarget(markers[dragMarker + 1]) - 0.0005
          : 0.9995;

        if (lower <= upper)
          markers[dragMarker].targetTime = clamp(position, lower, upper);

        drawWave();
      }
    });

    function finish(e) {
      if (state.grooveDrag) {
        grooveCellUp(e);
        return;
      }

      if (state.matrixDragging) {
        state.matrixDragging = false;
        state.matrixDragSlot = -1;
        refreshMatrix();
        drawWave();
        return;
      }

      /* Clear the drag latch unconditionally. A throw inside commitPad() or
         commitEnvelope() used to skip the resets below and leave envDrag set,
         which made the next WARP drag edit the envelope instead of a pin. */
      try {
        if (dragEdge !== null || dragMarker >= 0) commitPad();
        if (envDrag) commitEnvelope();
      } finally {
        dragEdge = null;
        dragMarker = -1;
        envDrag = null;
        envDecayTouched = false;
      }
    }

    canvas.addEventListener("wheel", function (e) {
      var cell = grooveCellUnder(e, canvas);
      var modes = cell && grooveModes(cell.kind, cell.index);
      if (!modes || modes.noWheel) return;
      modeWheel(e, function (way) {
        var next = clamp(modes.current + way, 0, modes.names.length - 1);
        if (next !== modes.current) modes.set(next);
      });
    }, { passive: false });

    canvas.addEventListener("pointerup", finish);
    canvas.addEventListener("pointercancel", finish);

    canvas.addEventListener("pointerleave", function () {
      if (state.grooveOpen && state.grooveHover !== -1 && !state.grooveDrag) {
        state.grooveHover = -1;
        drawWave();
      }
    });

    canvas.addEventListener("contextmenu", function (e) {
      if (state.matrixOpen || state.grooveOpen) e.preventDefault();
    });
  }

  /* ------------------------------------------------------------------ pads -- */

  var KEY_BY_PAD = [];

  function clearMpcPad(index) {
    invoke("clearPad", index).then(function () {
      toast("PAD " + pad2(index + 1) + " CLEARED" + (isOne() ? " · UNDO BRINGS IT BACK" : ""));
      if (isOne()) { face.seq++; s9Refresh(); }
      if (index === state.selectedPad) loadPadDetail();
    });
    if (index === state.selectedPad) {
      state.pad = null;
      state.peaks = null;
      drawWave();
    }
  }

  function clearS9Pad(index) {
    selectPad(index, false, 0);
    s9Do("Clear", { pad: index }, "S-9 PAD " + pad2(index + 1) + " CLEARED · UNDO BRINGS IT BACK");
  }

  function bindPads() {
    for (var pad = 0; pad < 16; pad++) {
      (function (index) {
        var node = el("ctl-pad-" + pad2(index + 1));
        if (!node) return;

        var key = (node.getAttribute("data-key") || "").toUpperCase();
        if (key) KEY_BY_PAD.push({ key: key, pad: index });

        node.addEventListener("pointerdown", function (e) {
          if (e.button === 2) return;

          if (e.altKey) {
            invoke("capturePadMemory", index).then(function (info) {
              toast("PAD " + pad2(index + 1) + " · ELASTIC MEMORY CAPTURED");
              if (index === state.selectedPad && info) {
                state.pad = info;
                if (state.padEdit) paintAllParams();
                refreshMatrix();
                drawWave();
              }
              if (state.snapshot && state.snapshot.padMemory) {
                state.snapshot.padMemory[index] = true;
                updatePads(state.snapshot);
              }
            });
            selectPad(index, false, 0);
            e.preventDefault();
            return;
          }

          var rect = node.getBoundingClientRect();
          var rel = clamp((e.clientY - rect.top) / Math.max(1, rect.height), 0, 1);
          var velocity = 0.35 + 0.65 * rel;

          selectPad(index, true, velocity);
          e.preventDefault();
        });

        node.addEventListener("contextmenu", function (e) {
          e.preventDefault();

          if (!e.shiftKey) {
            // The sound the pad plays goes; with two in play, a menu asks which.
            var snap = state.snapshot || {}, src = padSourceOf(snap);
            var has = !!(snap.padLoaded || [])[index];
            var hasS9 = !!(snap.s9PadLoaded || [])[index] || !!(snap.s9PadMissing || [])[index];
            if (src === 1 || src === 3 || ((src === 4 || src === 5) && hasS9 && !has)) { clearS9Pad(index); return; }
            if (hasS9 && (src === 2 || (src === 4 && has))) {
              selectPad(index, false, 0);
              openModeMenu(node, node.getBoundingClientRect(), "CLEAR PAD " + pad2(index + 1), has ? ["S-9 SOUND", "MPC SOUND"] : ["S-9 SOUND"], -1,
                function (i) { if (i === 0) clearS9Pad(index); else clearMpcPad(index); });
              return;
            }
          }

          if (e.shiftKey) {
            invoke("clearPadMemory", index).then(function (info) {
              toast("PAD " + pad2(index + 1) + " · MEMORY CLEARED");
              if (index === state.selectedPad && info) {
                state.pad = info;
                if (state.padEdit) {
                  state.padEdit = false;
                  paintAllParams();
                  setModeChips();
                  updateMatrixChip();
                }
                refreshMatrix();
                drawWave();
              }
              if (state.snapshot && state.snapshot.padMemory) {
                state.snapshot.padMemory[index] = false;
                updatePads(state.snapshot);
              }
            });
            return;
          }

          clearMpcPad(index);
        });

        node.addEventListener("dragover", function (e) {
          e.preventDefault();
          node.classList.add("is-drop");
        });

        node.addEventListener("dragleave", function () {
          node.classList.remove("is-drop");
        });

        node.addEventListener("drop", function (e) {
          e.preventDefault();
          node.classList.remove("is-drop");
          // From the disk list: the S-9 pad. A file: the engine the pad plays.
          var src = padSourceOf(state.snapshot);
          if (face.dragRow || src === 1 || src === 3) {
            selectPad(index, false, 0);
            if (face.dragRow) s9Load(face.dragRow, index);
            else s9DropFiles(index, e.dataTransfer && e.dataTransfer.files);
            return;
          }
          importDropped(index, e.dataTransfer && e.dataTransfer.files);
        });

        bindDawDrag(node, "pad", index);
      })(pad);
    }

    document.addEventListener("keydown", function (e) {
      if (e.metaKey || e.ctrlKey || e.altKey) return;
      if (e.target && /^(INPUT|TEXTAREA|SELECT)$/.test(e.target.tagName)) return;

      var key = (e.key || "").toUpperCase();

      for (var i = 0; i < KEY_BY_PAD.length; i++) {
        if (KEY_BY_PAD[i].key === key) {
          if (!(e.repeat && isOne())) selectPad(KEY_BY_PAD[i].pad, true, 0.9);
          e.preventDefault();
          return;
        }
      }
    });
    document.addEventListener("keyup", onePadUp);
  }

  function selectPad(index, trigger, velocity) {
    var changed = index !== state.selectedPad;
    state.selectedPad = index;

    document.querySelectorAll(".apc-pad").forEach(function (node) {
      node.classList.toggle("is-selected", node.id === "ctl-pad-" + pad2(index + 1));
    });

    if (state.snapshot) updateLcdPad(state.snapshot);

    state.picks = (state.picks || 0) + 1;
    invoke("setSelectedPad", index);

    if (trigger) {
      invoke("triggerPad", index, velocity);
      face.padDown = true;
      // S-9 hits do not light the 3060's activity: flash here.
      var src = padSourceOf(state.snapshot);
      if (src !== 0 && src !== 6) {
        var hit = el("ctl-pad-" + pad2(index + 1));
        if (hit) flashPad(hit);
      }
    }

    if (changed) loadPadDetail();
    if (changed) { face.seq++; s9Refresh(); s9PaintRows(); }

    refreshMatrix();
    if (state.matrixOpen) drawWave();
  }

  /* ------------------------------------------------ Ableton / DAW exchange -- */

  var ABLETON_EXT = ["adg", "adv", "alc", "als", "agr"];
  var AUDIO_EXT = ["wav", "aif", "aiff", "flac", "ogg"];

  function extensionOf(name) {
    return ((name || "").split(".").pop() || "").toLowerCase();
  }

  /* Drop in: a Live Drum Rack / Simpler preset fills the bank; several audio
     files fill consecutive pads from the one they were dropped on. */
  function importDropped(pad, files) {
    if (!files || !files.length) return;

    var list = Array.prototype.slice.call(files);
    var preset = list.filter(function (f) { return ABLETON_EXT.indexOf(extensionOf(f.name)) !== -1; })[0];

    if (preset) {
      importAbletonPreset(pad, preset);
      return;
    }

    if (list.length === 1) {
      importFile(pad, list[0]);
      return;
    }

    var audio = list.filter(function (f) { return AUDIO_EXT.indexOf(extensionOf(f.name)) !== -1; });
    var target = pad;
    audio.forEach(function (file) {
      if (target < 16) importFile(target++, file);
    });

    if (audio.length > 16 - pad) toast((audio.length - (16 - pad)) + " FILES DID NOT FIT · PADS FULL");
  }

  function importAbletonPreset(pad, file) {
    var name = file.name || "preset.adg";
    toast("READING ABLETON " + name.toUpperCase() + " …");

    var reader = new FileReader();
    reader.onload = function () {
      var result = String(reader.result || "");
      var comma = result.indexOf(",");
      var base64 = comma >= 0 ? result.slice(comma + 1) : result;

      invoke("importAbletonPreset", pad, name, base64).then(function (info) {
        if (!info) return;
        if (info.ok && info.kind === "groove") {
          toast("SWING " + info.swing + " % · " + (info.grid ? "16THS" : "8THS") + " FROM " + name.toUpperCase());
        } else if (info.ok) {
          var msg = (info.drumRack ? "DRUM RACK" : "ABLETON") + " · " + info.loaded + " PAD" +
                    (info.loaded === 1 ? "" : "S") + " LOADED";
          if (info.missing > 0) msg += " · " + info.missing + " MISSING";
          if (info.multi > 0) msg += " · " + info.multi + " MULTI-SAMPLE PAD" + (info.multi === 1 ? "" : "S") +
                                     ": ALL ZONES VIA LIBRARY › TO S-9";
          toast(msg);
          loadPadDetail();
        } else {
          toast(((info.error) || "ABLETON IMPORT FAILED").toUpperCase());
        }
      });
    };
    reader.onerror = function () { toast("COULD NOT READ " + name.toUpperCase()); };
    reader.readAsDataURL(file);
  }

  /* Drag out: press a pad (or a bank chip) and pull it out of the window. The
     engine renders the pad as played and hands Windows a file drag, so it
     drops onto an Ableton track, the browser or a Drum Rack (a bank of 16
     files spreads across the rack's pads). */
  function bindDawDrag(node, kind, index) {
    var start = null;

    node.addEventListener("pointerdown", function (e) {
      start = (e.button === 0 && !e.altKey) ? { x: e.clientX, y: e.clientY } : null;
    });

    node.addEventListener("pointermove", function (e) {
      if (!start || !(e.buttons & 1)) return;
      var dx = e.clientX - start.x, dy = e.clientY - start.y;
      if (dx * dx + dy * dy < 144) return;

      start = null;
      var bankIndex = typeof index === "function" ? index() : index;
      toast(kind === "bank" ? "RENDERING BANK " + "ABCD"[bankIndex] + " · DROP INTO ABLETON"
                            : "RENDERING PAD " + pad2(bankIndex + 1) + " · DROP INTO ABLETON");

      invoke("dragToDaw", kind, bankIndex).then(function (info) {
        if (info && !info.ok) toast(((info.error) || "DRAG FAILED").toUpperCase());
      });
    });

    function stop() { start = null; }
    node.addEventListener("pointerup", stop);
    node.addEventListener("pointercancel", stop);
  }

  function importFile(pad, file) {
    var name = file.name || "sample";
    var extension = (name.split(".").pop() || "").toLowerCase();

    if (["wav", "aif", "aiff", "flac", "ogg"].indexOf(extension) === -1) {
      toast("MP3 IS NOT SUPPORTED — USE WAV / AIFF / FLAC / OGG");
      return;
    }

    toast("LOADING " + name.toUpperCase() + " …");

    var reader = new FileReader();

    reader.onload = function () {
      var result = String(reader.result || "");
      var comma = result.indexOf(",");
      var base64 = comma >= 0 ? result.slice(comma + 1) : result;

      invoke("importSampleData", pad, name, base64).then(function (payload) {
        if (payload && payload.ok) {
          toast("PAD " + pad2(pad + 1) + " ← " + name.toUpperCase());
          if (pad === state.selectedPad) loadPadDetail();
        } else {
          toast(((payload && payload.error) || "IMPORT FAILED").toUpperCase());
        }
      });
    };

    reader.onerror = function () { toast("COULD NOT READ " + name.toUpperCase()); };
    reader.readAsDataURL(file);
  }

  function loadNamFile(file) {
    var name = file.name || "model.nam";
    var extension = (name.split(".").pop() || "").toLowerCase();

    if (extension !== "nam") {
      toast("DROP A .NAM MODEL FILE");
      return;
    }

    toast("LOADING NAM " + name.toUpperCase() + " …");

    var reader = new FileReader();

    reader.onload = function () {
      var result = String(reader.result || "");
      var comma = result.indexOf(",");
      var base64 = comma >= 0 ? result.slice(comma + 1) : result;

      invoke("loadNamModelData", name, base64).then(function (info) {
        if (info) {
          updateNam({ namStatus: info.status, namModel: info.model,
                      namError: info.error });
        }
      });
    };

    reader.onerror = function () { toast("COULD NOT READ " + name.toUpperCase()); };
    reader.readAsDataURL(file);
  }

  function bindNamDrop() {
    ["ctl-nam-status", "ctl-nam-load"].forEach(function (id) {
      var node = el(id);
      if (!node) return;

      node.addEventListener("dragover", function (e) {
        e.preventDefault();
        if (e.dataTransfer) e.dataTransfer.dropEffect = "copy";
        node.classList.add("is-drop");
      });

      node.addEventListener("dragleave", function () {
        node.classList.remove("is-drop");
      });

      node.addEventListener("drop", function (e) {
        e.preventDefault();
        node.classList.remove("is-drop");
        var file = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0];
        if (file) loadNamFile(file);
      });
    });
  }

  /* ------------------------------------------------------------- actions ---- */

  function bindActions() {
    on("ctl-seq-chip", function () {
      state.grooveOpen = false;
      state.matrixOpen = !state.matrixOpen;

      if (state.matrixOpen) {
        if (state.mode !== "matrix") state.pageBefore = state.mode;
        state.mode = "matrix";
        if (!state.matrix) refreshMatrix();
        if (!state.pad) loadPadDetail();
      } else {
        state.padEdit = false;
        state.mode = state.pageBefore || "trim";
        paintAllParams();
      }

      setModeChips();
      updateMatrixChip();
      drawWave();
    });

    var seqChip = el("ctl-seq-chip");
    if (seqChip) {
      seqChip.addEventListener("contextmenu", function (e) {
        e.preventDefault();

        state.grooveOpen = false;
        state.matrixOpen = true;
        if (state.mode !== "matrix") state.pageBefore = state.mode;
        state.mode = "matrix";
        state.padEdit = !state.padEdit;

        if (state.padEdit) {
          loadPadDetail();   // a captured pad moves with the main knobs: show it as it plays now
          ensurePadMemory();
          toast("PAD EDIT · KNOBS EDIT PAD " + pad2(state.selectedPad + 1));
        } else {
          paintAllParams();
          refreshMatrix();
          toast("PAD EDIT OFF · GLOBAL NAM MATRIX");
        }

        setModeChips();
        updateMatrixChip();
        drawWave();
      });
    }

    ["a", "b", "c", "d"].forEach(function (letter, index) {
      on("ctl-bank-" + letter, function () {
        state.bank = index;
        state.picks = (state.picks || 0) + 1;
        invoke("setBank", index);
        updateBankChips();
        loadPadDetail();
        if (state.matrixOpen) drawWave();
      });

      var chip = el("ctl-bank-" + letter);
      if (chip) bindDawDrag(chip, "bank", index);
    });

    on("ctl-nam-load", function () { invoke("loadNamModel"); });
    bindNamDrop();

    // v1.5.0 CLASSIC SEQ: pages in this window (right-click: their own windows).
    bindPage("ctl-seqwin-chip", "seq");
    bindPage("ctl-swingwin-chip", "swing");
    bindPage("ctl-progwin-chip", "program");
    bindPage("ctl-libwin-chip", "library");
    bindPage("ctl-anvil-chip", "anvil");
    bindPage("ctl-s9win-chip", "s9");
    bindPage("ctl-refsys-chip", "refsys");
    bindPadSource();

    on("ctl-nam-bypass", function () {
      invoke("clearNamModel").then(function (info) {
        if (info) updateNam({ namStatus: info.status, namModel: info.model });
      });
    });

    on("ctl-trim-chip", function () {
      state.grooveOpen = false;
      state.matrixOpen = false;
      state.padEdit = false;
      state.mode = "trim";
      paintAllParams();
      setModeChips();
      updateMatrixChip();
      drawWave();
    });

    on("ctl-warp-chip", function () {
      state.grooveOpen = false;
      state.matrixOpen = false;
      state.padEdit = false;
      state.mode = "warp";
      paintAllParams();
      setModeChips();
      updateMatrixChip();
      if (!state.pad) loadPadDetail();
      drawWave();
    });

    on("ctl-env-chip", function () {
      state.grooveOpen = false;
      state.matrixOpen = false;
      state.padEdit = false;
      state.mode = "env";
      paintAllParams();
      setModeChips();
      updateMatrixChip();
      if (!state.pad) loadPadDetail();
      drawWave();
    });

    on("ctl-del-pin", function () {
      if (!state.pad || !state.pad.markers || state.pad.markers.length === 0) {
        toast("NO WARP PINS TO DELETE");
        return;
      }
      state.pad.markers.pop();
      commitPad();
    });

    on("ctl-load-wave", function () { invoke("chooseSampleFile", state.selectedPad); });
    on("ctl-pool-load", function () { invoke("chooseSampleFile", state.selectedPad); });

    on("ctl-pool-clear", function () {
      invoke("clearAllPads").then(function () {
        state.pad = null;
        state.peaks = null;
        drawWave();
        toast("ALL PADS CLEARED");
      });
    });

    var pool = el("ctl-pool-status");
    if (pool) {
      pool.addEventListener("dragover", function (e) { e.preventDefault(); });
      pool.addEventListener("drop", function (e) {
        e.preventDefault();
        importDropped(state.selectedPad, e.dataTransfer && e.dataTransfer.files);
      });
    }

    setModeChips();
  }

  function setModeChips() {
    var trim = el("ctl-trim-chip");
    var warp = el("ctl-warp-chip");
    var env = el("ctl-env-chip");
    var seq = el("ctl-seq-chip");
    var page = !state.matrixOpen && !state.grooveOpen;
    if (trim) trim.classList.toggle("is-on", page && state.mode === "trim");
    if (warp) warp.classList.toggle("is-on", page && state.mode === "warp");
    if (env) env.classList.toggle("is-on", page && state.mode === "env");
    if (el("one-loop-chip")) el("one-loop-chip").classList.toggle("is-on", page && state.mode === "loop");
    if (seq) {
      seq.classList.toggle("is-on", state.matrixOpen);
      seq.classList.toggle("is-armed", state.padEdit);
    }

    var swingKnob = el("ctl-swing");
    if (swingKnob) swingKnob.classList.toggle("is-armed", !!state.grooveOpen);

    // NAM MATRIX and GROOVE take the whole screen; TRIM, WARP and ENV share it with the S-9 wave.
    var plate = document.querySelector(".apc-plate");
    if (plate) plate.classList.toggle("wave-tall", !!(state.matrixOpen || state.grooveOpen));

    if (state.grooveOpen) {
      setText("ctl-wave-hint", "GROOVE · CLICK = PICK MODE · WHEEL = STEP · DRAG = AMOUNT · RIGHT-CLICK SWING = CLOSE");
    } else if (state.matrixOpen) {
      setText("ctl-wave-hint", state.padEdit
        ? "PAD EDIT · KNOBS + DRAG EDIT PAD · GROOVE: CLICK / WHEEL = MODE · DRAG = AMOUNT"
        : "NAM MATRIX · CLICK SLOT · DRAG = AMOUNT · RIGHT-CLICK NAM MATRIX = PAD EDIT");
    } else {
      setText("ctl-wave-hint", state.mode === "trim"
        ? "DRAG TRIM EDGES · ALT-CLICK PAD = MEMORY · SHIFT-RIGHT = CLEAR MEM"
        : state.mode === "warp"
          ? "CLICK = ADD PIN · DRAG = MOVE TARGET · ALT-CLICK = DELETE"
          : state.mode === "loop" ? "DRAG ACROSS THE WAVE = LOOP · DRAG AN EDGE = MOVE IT · TYPE: LOOP BELOW"
          : "DRAG A / D / S / R HANDLES · ALT-CLICK PAD = MEMORY");
    }
  }

  /* A page chip: click = in this window, right-click = its own window. */
  function bindPage(id, page) {
    on(id, function () { invoke("openWindow", page); });
    var chip = el(id);
    if (!chip) return;
    chip.title = "Click: open here. Right-click: open as its own window.";
    chip.addEventListener("contextmenu", function (e) {
      e.preventDefault();
      invoke("openWindow", page, true);
    });
  }

  function on(id, handler) {
    var node = el(id);
    if (node) node.addEventListener("click", function (e) { e.preventDefault(); handler(e); });
  }

  /* ------------------------------------------------- S-9 ON THE MAIN PAGE --
     The MPC's and the S-9's controls share one page (2.9): both waves, one knob
     row, the disk list next to the sample pool, and the NAM both can play
     through. Everything S-9 goes through "s9..." commands
     (PluginProcessorS9Face.cpp), which work on the same engine as S-9 ENGINE. */

  var S9_KNOBS = [
    ["pad:tune", "TUNE", "--accent"], ["pad:level", "LEVEL", "--cyan"], ["pad:pan", "PAN", "--cyan"],
    ["pad:attack", "ATTACK", "--violet"], ["pad:decay", "DECAY", "--violet"], ["pad:sustain", "SUSTAIN", "--violet"], ["pad:release", "RELEASE", "--violet"],
    ["pad:cutoff", "CUTOFF", "--accent"], ["pad:reso", "RESO", "--accent"],
    ["drive", "DRIVE", "--pink"], ["output", "S-9 OUT", "--pink"]
  ];
  var S9_PAGES = [["CHOP", 2], ["LAYERS", 6], ["STRETCH", 9], ["MOD", 10], ["PRINT", 3],
                  ["DAC", 8], ["PREAMP", 7], ["DISKS", 1], ["OUTPUTS", 4], ["PREFS", 5]];
  var face = { edit: "pad", padDown: false, s: null, peaks: null, rev: "", seq: 0, drag: null, loop: null, refit: null,
               disk: "", filter: "", rows: [], sel: "", count: -1, machines: [], hits: [], noteTimer: null, asking: false };

  function s9(cmd, args) { return invoke("seq", "s9" + cmd, args || {}); }

  /* ---- one sound per pad: the MPC and S-9 pads are the same pads (3.0).
     The knobs stand by what they do, the MPC's and the S-9's side by side. ---- */

  var ONE_GROUPS = [
    ["PITCH", ["ctl-tuning", "s9-knob-pad-tune", "ctl-timestretch", "ctl-formant"]],
    ["LEVEL", ["s9-knob-pad-level", "s9-knob-pad-pan", "ctl-punch"]],
    ["ENVELOPE", ["s9-knob-pad-attack", "ctl-decay", "s9-knob-pad-decay", "s9-knob-pad-sustain", "s9-knob-pad-release"]],
    ["FILTER", ["ctl-filter_cutoff", "ctl-resonance", "s9-knob-pad-cutoff", "s9-knob-pad-reso"]],
    ["DRIVE", ["s9-knob-drive", "ctl-drive", "ctl-compand", "ctl-dac_jitter"]],
    ["SWING", ["ctl-swing"]], ["OUT", ["s9-knob-output"]]
  ];
  var ONE_NAMES = { "ctl-tuning": "TUNE ALL", "ctl-decay": "DECAY ALL", "ctl-filter_cutoff": "CUTOFF ALL", "ctl-resonance": "RESO ALL",
                    "ctl-drive": "MPC DRIVE", "s9-knob-pad-tune": "PAD TUNE", "s9-knob-pad-decay": "PAD DECAY", "s9-knob-pad-cutoff": "PAD CUTOFF",
                    "s9-knob-pad-reso": "PAD RESO", "s9-knob-drive": "S-9 DRIVE", "s9-knob-output": "S-9 OUT" };
  var ONE_AT = {        // where things stand when the pads are one: left, top, width, height
    "cv-waveform": [22, 3.75, 40.25, 7.875], "s9-title": [22, 11.875, 21.5, 1], "s9-status": [43.75, 11.875, 18.5, 1],
    "ctl-trim-chip": [38.75, 1.75, 3.75, 1.25], "ctl-warp-chip": [42.7, 1.75, 3.75, 1.25], "ctl-env-chip": [46.65, 1.75, 3.75, 1.25],
    "ctl-del-pin": [54.55, 1.75, 3.75, 1.25], "ctl-load-wave": [58.5, 1.75, 3.75, 1.25]
  };
  var ONE_TEXT = {
    "ctl-load-wave": "LOAD", "ctl-pool-load": "LOAD", "s9-play": "▶ PAD", "s9-clear": "CLEAR", "s9-nam": "PAD → NAM", "ctl-padsrc-title": "KEYS"
  };
  var ONE_TAGS = { "sec-wave": "WAVE · TRIM · WARP · ENVELOPE · LOOP · NAM MATRIX", "sec-elastic": "", "sec-pool": "SAMPLE POOL · DISKS · PAGES" };

  function isOne() { return !!(state.snapshot && state.snapshot.onePad); }

  function onePadUp() {
    if (!face.padDown) return;
    face.padDown = false;
    if (isOne()) invoke("seq", "onePadUp");
  }

  function setPad(values, message) {
    var pad = state.selectedPad;
    return invoke("setPadState", pad, values).then(function (info) {
      if (info && info.ok && pad === state.selectedPad) { state.pad = info; drawWave(); }
      if (message) s9Say(message);
      face.seq++;
      s9Refresh();
    });
  }

  /* Moves the page between its two looks. An older project that used the S-9's own
     pads keeps the old one until MERGE. */
  function paintOne(snap) {
    var plate = document.querySelector(".apc-plate"), one = !!snap.onePad;
    if (!plate || !el("s9-title")) return;
    if (face.one !== one) {
      face.one = one;
      plate.classList.toggle("is-one", one);
      face.home = face.home || {};
      var place = function (id, at) {
        var n = el(id);
        if (!n) return;
        if (!face.home[id]) face.home[id] = [n.style.left, n.style.top, n.style.width, n.style.height];
        var to = one ? at.map(function (v) { return v + "rem"; }) : face.home[id];
        n.style.left = to[0]; n.style.top = to[1]; n.style.width = to[2]; n.style.height = to[3];
      };
      Object.keys(ONE_AT).forEach(function (id) { place(id, ONE_AT[id]); });
      var x = 1.25;
      ONE_GROUPS.forEach(function (g) {
        g[1].forEach(function (id) {
          place(id, [x, 16.5, 3.375, 4.875]);
          var label = el(id).querySelector(".apc-ctl-label");
          if (!el(id).hasAttribute("data-own")) el(id).setAttribute("data-own", label.textContent);
          var name = one && ONE_NAMES[id] || el(id).getAttribute("data-own");
          if (el(id).hasAttribute("data-name")) el(id).setAttribute("data-name", name);
          label.textContent = name;
          x += 3.5;
        });
      });
      var swap = function (node, text, key) {
        if (!node) return;
        if (!node.hasAttribute(key)) node.setAttribute(key, node.textContent);
        node.textContent = one ? text : node.getAttribute(key);
      };
      Object.keys(ONE_TEXT).forEach(function (id) { swap(el(id), ONE_TEXT[id], "data-own"); });
      Object.keys(ONE_TAGS).forEach(function (id) { swap(document.querySelector("#" + id + " .apc-sec-tag"), ONE_TAGS[id], "data-own"); });
      if (one && face.s) s9Paint();
      drawWave();
      s9Draw();
    }
    setText("one-merge", "MERGE " + (snap.s9PadsToMerge ? snap.s9PadsToMerge + " S-9 PADS" : "MPC + S-9"));
    if (!one) return;
    var from = snap.keysFrom;
    el("one-keys-program").classList.toggle("is-on", from === -1);
    el("one-keys-off").classList.toggle("is-on", from === -2);
    el("one-keys-pad").classList.toggle("is-on", from >= 0);
    setText("one-keys-program", snap.s9Program ? "DISK PROGRAM" : "NO PROGRAM");
    setText("one-keys-pad", from >= 0 ? "PAD " + "ABCD".charAt(from >> 4) + pad2(from % 16 + 1) : "THIS PAD");
    var keys = (snap.padKeys || []).filter(function (k) { return k >= 0; }).length;
    setText("one-sixteen", keys === 16 ? "16 PADS: KEYS" : keys ? "16 PADS: " + keys + " KEYS" : "16 PADS: PADS");
    el("one-sixteen").classList.toggle("is-on", keys > 0);
    if (from !== -1 || !snap.s9Program) face.edit = "pad";
    el("one-edit").disabled = from !== -1 || !snap.s9Program;
    setText("one-edit", face.edit === "keys" ? "KNOBS: PROGRAM" : "KNOBS: PAD");
    el("one-edit").classList.toggle("is-on", face.edit === "keys");
    document.querySelector(".apc-plate").classList.toggle("edit-keys", face.edit === "keys");
  }

  function keyMenu(n) {
    var s = face.s;
    if (!s) return;
    var names = ["PAD (NOT A KEY)", "KEY " + noteName(s.keyNote), "NOTE UP", "NOTE DOWN", "OCTAVE UP", "OCTAVE DOWN"];
    openModeMenu(n, n.getBoundingClientRect(), "PAD " + pad2(s.pad + 1) + " AS A KEY", names, s.keyOn ? 1 : 0, function (i) {
      var note = clamp(s.keyNote + [0, 0, 1, -1, 12, -12][i], 0, 127);
      setPad({ keyOn: i > 0, keyNote: note }, i ? "THE PAD PLAYS " + noteName(note) + (state.snapshot.keysName ? " OF " + state.snapshot.keysName : "") : "THE PAD PLAYS ITS OWN SOUND");
    });
  }

  function buildOne() {
    var x = 1.25;
    ONE_GROUPS.forEach(function (g) {
      s9Node("div", "one-group-" + g[0].toLowerCase(), "one-only one-group", [x - .1, 15.375, 3.5 * g[1].length - .05, .875], g[0]);
      x += 3.5 * g[1].length;
    });
    s9Chip("one-loop-chip", "LOOP", [50.6, 1.75, 3.75, 1.25], "Set the loop on the wave", function () { state.mode = "loop"; state.matrixOpen = state.grooveOpen = false; setModeChips(); drawWave(); });
    s9Chip("one-key", "KEY: OFF", [35.5, 13.125, 6.5, 1.25], "Make this pad a key: it then plays one note of KEYS", keyMenu);
    s9Chip("one-dac", "PAD → DAC", [74, 32.875, 4.5, 1.5], "On: this pad goes through the S-9's preamp, DAC and output level. Off: past them.", function () {
      if (face.s) setPad({ throughDac: !face.s.throughDac }, face.s.throughDac ? "PAD PAST THE S-9 DAC" : "PAD THROUGH THE S-9 DAC");
    });
    function keys(from, message) {
      return function () {
        invoke("seq", "oneKeys", { from: from, pad: state.selectedPad }).then(function (r) { s9Say(r && r.ok ? message() : r && r.error, !(r && r.ok)); face.seq++; s9Refresh(); });
      };
    }
    s9Chip("one-keys-program", "PROGRAM", [68.225, 34.75, 3.325, 1.75], "The keys play the disk program", keys("program", function () { return "KEYS PLAY THE DISK PROGRAM"; }));
    s9Chip("one-keys-pad", "THIS PAD", [71.7, 34.75, 3.325, 1.75], "The keys play this pad's sound, pitched", keys("pad", function () { return "KEYS PLAY PAD " + pad2(state.selectedPad + 1); }));
    s9Chip("one-keys-off", "OFF", [75.175, 34.75, 3.325, 1.75], "The keys play nothing", keys("off", function () { return "KEYS OFF"; }));
    s9Chip("one-sixteen", "16 PADS: PADS", [64.75, 36.6875, 6.75, 1.75], "Turn this bank's 16 pads into 16 keys, or back into pads", function (n) {
      openModeMenu(n, n.getBoundingClientRect(), "16 PADS", ["PADS", "KEYS FROM C1", "KEYS FROM C2", "KEYS FROM C3", "KEYS FROM C4", "KEYS FROM C5"], -1, function (i) {
        invoke("seq", "oneKeyPads", { on: i > 0, root: 24 + 12 * i }).then(function () { s9Say(i ? "16 PADS = 16 KEYS FROM C" + i : "16 PADS PLAY THEIR OWN SOUNDS"); face.seq++; s9Refresh(); });
      });
    });
    s9Chip("one-edit", "KNOBS: PAD", [71.75, 36.6875, 6.75, 1.75], "What the pad knobs change: this pad, or the disk program on the keys", function () {
      face.edit = face.edit === "keys" ? "pad" : "keys";
      face.seq++;
      if (state.snapshot) paintOne(state.snapshot);
      s9Refresh();
    });
    ["one-loop-chip", "one-key", "one-dac", "one-keys-program", "one-keys-pad", "one-keys-off", "one-sixteen", "one-edit"].forEach(function (id) { el(id).classList.add("one-only"); });
    s9Chip("one-merge", "MERGE MPC + S-9", [11.5, 4, 8.5, 1.25], "Make the MPC and S-9 pads one: the S-9 pads move onto free pads of this program, with their settings", function (n) {
      openModeMenu(n, n.getBoundingClientRect(), "ONE SOUND PER PAD", ["MERGE: MOVE THE S-9 PADS OVER", "KEEP THEM APART"], -1, function (i) {
        if (i === 0) invoke("seq", "oneMerge").then(function (r) { toast(r && r.ok ? r.note || "MERGED" : r && r.error || "IT DID NOT WORK"); pollSnapshot(); loadPadDetail(); });
      });
    });
    bindLoopDrag(document.getElementById("wave-canvas"));
  }

  /* LOOP on the one wave: before TRIM / WARP / ENV see the pointer. */
  function bindLoopDrag(canvas) {
    var drag = null;
    function mine() { return isOne() && state.mode === "loop" && !state.matrixOpen && !state.grooveOpen; }
    function at(e) { var r = canvas.getBoundingClientRect(), m = Math.max(2, r.width * .008); return clamp((e.clientX - r.left - m) / Math.max(1, r.width - 2 * m), 0, 1); }
    canvas.addEventListener("pointerdown", function (e) {
      if (!mine()) return;
      e.stopImmediatePropagation(); e.preventDefault();
      var p = state.pad;
      if (e.button !== 0 || !p || !p.loaded || !p.frames) { if (e.button === 0) s9Say("THE PAD IS EMPTY"); return; }
      var f = at(e), near = 8 / Math.max(1, canvas.getBoundingClientRect().width);
      var now = p.loopStart >= 0 ? [p.loopStart / p.frames, (p.loopEnd + 1) / p.frames] : null;
      drag = { from: f, near: near, now: now, pad: state.selectedPad, edge: now && Math.abs(f - now[0]) < near ? 0 : now && Math.abs(f - now[1]) < near ? 1 : 2 };
      try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
    }, true);
    canvas.addEventListener("pointermove", function (e) {
      if (!drag) return;
      e.stopImmediatePropagation();
      var f = at(e);
      if (drag.edge === 0) face.loop = [Math.max(0, Math.min(f, drag.now[1] - drag.near)), drag.now[1]];
      else if (drag.edge === 1) face.loop = [drag.now[0], Math.max(f, drag.now[0] + drag.near)];
      else if (Math.abs(f - drag.from) > drag.near) face.loop = [Math.min(f, drag.from), Math.max(f, drag.from)];
      drawWave();
    }, true);
    function finish(e) {
      if (!drag) return;
      e.stopImmediatePropagation();
      var d = drag, loop = face.loop;
      drag = null;
      if (loop && e.type === "pointerup" && d.pad === state.selectedPad)
        s9Do("Loop", { from: loop[0], to: loop[1] }).then(function () { face.loop = null; loadPadDetail(); });
      else { face.loop = null; drawWave(); }
    }
    canvas.addEventListener("pointerup", finish, true);
    canvas.addEventListener("pointercancel", finish, true);
  }

  function s9Say(message, bad) {
    var node = el("s9-status");
    if (!node || !message) return;
    node.textContent = String(message).toUpperCase();
    node.classList.toggle("is-error", !!bad);
    if (face.noteTimer) window.clearTimeout(face.noteTimer);
    face.noteTimer = window.setTimeout(function () { face.noteTimer = null; node.classList.remove("is-error"); s9PaintStatus(); }, 3600);
  }

  /* Runs a command that changes the engine, then shows the result. */
  function s9Do(cmd, args, message) {
    args = args || {};
    if (args.pad === undefined) args.pad = state.selectedPad;
    return s9(cmd, args).then(function (r) {
      if (r && r.ok) s9Say(message || r.note); else s9Say((r && r.error) || "IT DID NOT WORK", true);
      if (r && r.ok && typeof r.padSource === "number" && state.snapshot && state.snapshot.padSource !== r.padSource) {
        state.snapshot.padSource = r.padSource;
        paintPadSource(state.snapshot);
        s9Say((message || r.name || "LOADED") + " · MIDI AND PADS: " + PAD_SOURCES[r.padSource]);
      }
      face.seq++;
      s9Refresh();
      return r;
    });
  }

  function s9Node(tag, id, cls, at, text) {
    var n = document.createElement(tag);
    if (tag === "button") n.type = "button";
    n.id = id;
    n.className = "apc-cell s9-only " + cls;
    n.style.left = at[0] + "rem"; n.style.top = at[1] + "rem"; n.style.width = at[2] + "rem"; n.style.height = at[3] + "rem";
    if (text) n.textContent = text;
    document.querySelector(".apc-plate").appendChild(n);
    return n;
  }

  function s9Chip(id, text, at, title, handler) {
    var n = s9Node("button", id, "apc-chip", at, text);
    if (title) n.title = title;
    n.addEventListener("click", function (e) { e.preventDefault(); handler(n, e); });
    return n;
  }

  function buildFace() {
    var plate = document.querySelector(".apc-plate");
    if (!plate) return;

    document.querySelectorAll(".apc-pad-name").forEach(function (n) {
      var other = document.createElement("span");
      other.className = "apc-pad-other";
      n.parentNode.insertBefore(other, n.nextSibling);
    });

    // Wave: under the MPC's
    s9Node("div", "s9-title", "apc-screen", [22, 8.25, 21.5, 1]);
    s9Node("div", "s9-status", "apc-screen", [43.75, 8.25, 18.5, 1]);
    var well = s9Node("div", "s9-waveform", "apc-well", [22, 9.375, 40.25, 3.5]);
    var cv = document.createElement("canvas"); cv.id = "s9-canvas"; well.appendChild(cv);
    well.addEventListener("dragover", function (e) { e.preventDefault(); });
    well.addEventListener("drop", function (e) {
      e.preventDefault();
      if (face.dragRow) s9Load(face.dragRow, state.selectedPad);
      else s9DropFiles(state.selectedPad, e.dataTransfer && e.dataTransfer.files);
    });
    s9Chip("s9-play", "▶ S-9 PAD", [22, 13.125, 6.5, 1.25], "Play the S-9 pad", function () {
      if (isOne()) { invoke("triggerPad", state.selectedPad, 0.9); window.setTimeout(function () { invoke("seq", "onePadUp"); }, 1500); return; }
      s9Hit(36 + state.selectedPad, 0.9); window.setTimeout(s9Release, 1500);
    });
    s9Chip("s9-loop", "LOOP: OFF", [28.75, 13.125, 6.5, 1.25], "Loop type. Drag across the wave to set the loop, or drag its edges.", function (n) {
      if (!face.s || face.s.empty) { s9Say("THE PAD IS EMPTY"); return; }
      openModeMenu(n, n.getBoundingClientRect(), "LOOP", ["OFF", "FORWARD", "ALTERNATE", "UNTIL RELEASE"],
        face.s.loopStart < 0 ? 0 : face.s.loopType + 1, function (i) { s9Do("Loop", { type: i - 1 }); });
    });
    s9Chip("s9-load", "LOAD S-9", [35.5, 13.125, 6.5, 1.25], "Load a sound file onto the S-9 pad", function () { invoke("s9Choose", "wav"); });
    s9Chip("s9-chop", "CHOP", [42.25, 13.125, 6.5, 1.25], "Slice the pad's sound onto pads (S-9 CHOP page)", function () { invoke("openWindow", "s9", false, 2); });
    s9Chip("s9-clear", "CLEAR S-9", [49, 13.125, 6.5, 1.25], "Empty the S-9 pad", function () { s9Do("Clear", {}, (isOne() ? "PAD " : "S-9 PAD ") + pad2(state.selectedPad + 1) + " CLEARED").then(function () { if (isOne()) loadPadDetail(); }); });
    s9Chip("s9-undo", "UNDO", [55.75, 13.125, 6.5, 1.25], "Undo the last change of a pad", function () { s9Do("Undo").then(function () { if (isOne()) loadPadDetail(); }); });

    // Knobs: the right half of the row
    var half = s9Node("div", "s9-knob-half", "apc-section", [40, 15.25, 39.25, 6.5]);
    half.innerHTML = '<span class="apc-sec-tag">S-9 PAD · TUNE · ENVELOPE · FILTER · ENGINE</span>';
    S9_KNOBS.forEach(function (k, i) {
      var n = s9Node("div", "s9-knob-" + k[0].replace(":", "-"), "apc-knob s9-knob", [40.5 + 3.5 * i, 16.5, 3.375, 4.875]);
      n.style.setProperty("--ring", "var(" + k[2] + ")");
      n.innerHTML = '<div class="apc-knob-dial"><div class="apc-knob-pointer"></div></div><span class="apc-knob-value"></span><div class="apc-ctl-label"></div>';
      bindS9Knob(n, k[0], k[1]);
    });

    // Disk browser
    s9Chip("s9-mount", "MOUNT DISK", [12.25, 24.875, 5.5, 1.5], "Mount sampler disk images and CDs", function () { invoke("s9Choose", "disk"); });
    s9Chip("s9-folder", "FOLDER", [18, 24.875, 4.5, 1.5], "A folder of sounds onto the 16 S-9 pads. With a disk sample chosen: its folder on the disk.", function () {
      var row = s9Row();
      if (row && row.kind === "sample") s9Do("LoadFolder", { disk: face.disk, sample: row.id });
      else invoke("s9Choose", "folder");
    });
    s9Chip("s9-topad", "→ PAD", [22.75, 24.875, 5.5, 1.5], "Load the chosen sound onto the selected S-9 pad, or the chosen program onto the keys", s9LoadRow);
    s9Chip("s9-back", "◀ DISKS", [1.5, 26.625, 5.25, 1.375], "Back to the mounted disks", function () { s9Open(""); });
    var find = s9Node("input", "s9-find", "s9-find", [7, 26.625, 21.25, 1.375]);
    find.type = "text"; find.placeholder = "FIND A SOUND"; find.spellcheck = false;
    find.addEventListener("input", function () { face.filter = find.value; s9Browse(); });
    find.addEventListener("keydown", function (e) {
      if (e.key === "Escape") { find.value = face.filter = ""; s9Browse(); find.blur(); }
      if (e.key === "Enter") find.blur();
      e.stopPropagation();
    });
    var list = s9Node("div", "s9-list", "s9-list", [1.5, 28.25, 26.75, 7.75]);
    list.tabIndex = 0;
    list.addEventListener("keydown", function (e) {
      var at = face.rows.findIndex(function (r) { return r.id === face.sel; });
      if (e.key === "ArrowDown" || e.key === "ArrowUp") {
        var next = face.rows[clamp(at + (e.key === "ArrowDown" ? 1 : -1), 0, face.rows.length - 1)];
        if (next) s9Pick(next, true);
      } else if (e.key === "Enter") { var row = s9Row(); if (row && row.kind === "disk") s9Open(row.id); else s9LoadRow(); }
      else if (e.key === "Backspace") s9Open("");
      else return;
      e.preventDefault(); e.stopPropagation();
    });
    s9Node("div", "s9-pages-title", "apc-ctl-label", [1.5, 36.25, 3, 2.75], "S-9 PAGES");
    S9_PAGES.forEach(function (p, i) {
      s9Chip("s9-page-" + p[0].toLowerCase(), p[0], [4.75 + (i % 5) * 4.725, 36.25 + Math.floor(i / 5) * 1.4375, 4.6, 1.3125],
        "Opens the S-9 " + p[0] + " page here", function () { invoke("openWindow", "s9", false, p[1]); });
    });
    s9Node("div", "s9-hint", "apc-ctl-label", [1.5, 42.375, 26.75, .75], "DISK LIST: CLICK = LISTEN · DOUBLE-CLICK OR DRAG TO A PAD = LOAD");

    // Machines, pad output
    var machines = s9Node("div", "s9-machines", "s9-machines", [64.75, 24.875, 13.75, 7.75]);
    s9("Machines").then(function (all) {
      face.machines = Array.isArray(all) ? all : [];
      face.machines.forEach(function (m, i) {
        var b = document.createElement("button");
        b.type = "button"; b.className = "apc-chip s9-machine"; b.title = "S-9 DAC. " + m.about;
        var name = document.createElement("b"), spec = document.createElement("span");
        name.textContent = m.name.toUpperCase(); spec.textContent = m.spec;
        b.appendChild(name); b.appendChild(spec);
        b.addEventListener("click", function () { s9Do("Param", { id: "machine", index: i }, "S-9 DAC · " + m.name); });
        machines.appendChild(b);
      });
      s9Paint();
    });
    function menu(id, title, at, names, of, param, first) {
      s9Chip(id, title, at, "S-9 " + title.toLowerCase(), function (n) {
        openModeMenu(n, n.getBoundingClientRect(), title, names, face.s ? face.s[of] - first : -1, function (i) { s9Do("Param", { id: param, index: i + first }); });
      });
    }
    var sixteen = []; for (var i = 1; i <= 16; i++) sixteen.push(String(i));
    s9Chip("one-out", "MAIN OUT", [64.75, 32.875, 4.5, 1.5], "This pad's output, and stereo or mono", function (n) {
      var outs = ["MAIN"]; for (var i = 2; i <= 9; i++) outs.push("OUT " + i);
      if (face.s && face.s.hasStereo) outs.push(face.s.stereo ? "MAKE IT MONO" : "MAKE IT STEREO");
      openModeMenu(n, n.getBoundingClientRect(), "PAD OUTPUT", outs, face.s ? face.s.output : -1, function (i) { if (i === 9) { setPad({ stereo: !face.s.stereo }, outs[9] === "MAKE IT MONO" ? "PAD IS MONO" : "PAD IS STEREO"); return; } setPad({ output: i }, "PAD → " + outs[i]); });
    });
    s9Chip("one-choke", "NO CHOKE", [69.375, 32.875, 4.5, 1.5], "This pad's choke group", function (n) {
      var groups = ["NONE"]; for (var i = 1; i <= 16; i++) groups.push("CHOKE " + i);
      openModeMenu(n, n.getBoundingClientRect(), "CHOKE GROUP", groups, face.s ? face.s.chokeGroup : -1, function (i) { setPad({ chokeGroup: i }); });
    });
    el("one-out").classList.add("one-only"); el("one-choke").classList.add("one-only");
    menu("s9-out", "PAD OUTPUT", [64.75, 32.875, 4.4, 1.5], ["AUTO"].concat(sixteen.map(function (n) { return "OUT " + n; })), "out", "pad:out", 0);
    menu("s9-choke", "CHOKE GROUP", [69.4, 32.875, 4.4, 1.5], ["NONE"].concat(["1", "2", "3", "4", "5", "6", "7", "8"].map(function (n) { return "CHOKE " + n; })), "choke", "pad:choke", 0);
    menu("s9-keyspad", "KEYS PAD", [74.05, 32.875, 4.45, 1.5], sixteen.map(function (n) { return "PAD " + n; }), "keyspad", "keyspad", 1);

    buildNam();
    bindS9Wave(cv);
    buildOne();
    document.addEventListener("pointerup", onePadUp);
    document.addEventListener("pointercancel", onePadUp);
    window.addEventListener("blur", onePadUp);
    document.addEventListener("pointerup", s9Release);
    document.addEventListener("pointercancel", s9Release);
    window.addEventListener("blur", s9Release);
    document.addEventListener("keydown", function (e) {
      if (!(e.ctrlKey || e.metaKey) || (e.key || "").toLowerCase() !== "z") return;
      if (e.target && e.target.tagName === "INPUT") return;
      e.preventDefault();
      s9Do("Undo");
    });
    s9Browse();
  }

  /* The S-9 through the MPC's drive, DAC, NAM and filter, or past them. */
  function buildNam() {
    s9Chip("s9-nam", "S-9 → NAM", [51.75, 26.625, 6.125, 1.5], "On: through the MPC's drive, DAC, NAM and filter. Off: past them, clean.", function () {
      if (isOne()) {
        if (face.s) setPad({ throughBus: !face.s.throughBus }, face.s.throughBus ? "PAD PAST THE NAM: CLEAN" : "PAD THROUGH THE MPC'S DAC, DRIVE AND NAM");
        return;
      }
      var next = !(state.snapshot && state.snapshot.s9Nam);
      if (state.snapshot) state.snapshot.s9Nam = next;
      hold("s9Nam", next ? 1 : 0);
      el("s9-nam").classList.toggle("is-on", next);
      invoke("seq", "s9Nam", { on: next });
      s9Say(next ? "S-9 THROUGH THE MPC'S DAC, DRIVE AND NAM" : "S-9 PAST THE NAM: CLEAN");
    });
  }

  /* Asked with every snapshot. An answer that was on its
     way when something changed is thrown away: the next one is right. */
  function s9Refresh() {
    var seq = face.seq, pad = state.selectedPad;
    s9("State", { pad: pad, program: face.edit === "keys" }).then(function (s) {
      if (!s || !s.ok || seq !== face.seq || pad !== state.selectedPad) return;
      face.s = s;
      s9Paint();
      if (s.rev !== face.rev) {
        face.rev = s.rev;
        face.loop = null;
        if (isOne()) loadPadDetail();
        else s9("Peaks", { pad: pad, points: 900 }).then(function (p) { if (p && face.rev === s.rev) { face.peaks = p; s9Draw(); } });
      }
      if (s.disks !== face.count) { face.count = s.disks; s9Browse(); }
      if (s.mounting) s9Say("READING THE DISK …");
    });
  }

  function s9Paint() {
    var s = face.s;
    if (!s) return;
    S9_KNOBS.forEach(function (k) { if (face.drag !== k[0]) s9PaintKnob(k[0], s.knobs[k[0]]); });
    if (isOne()) {
      setText("one-key", s.keyOn ? "KEY: " + noteName(s.keyNote) : "KEY: OFF");
      el("one-key").classList.toggle("is-on", !!s.keyOn);
      el("one-dac").classList.toggle("is-on", !!s.throughDac);
      el("s9-nam").classList.toggle("is-on", !!s.throughBus);
      setText("one-out", s.output ? "OUT " + (s.output + 1) : "MAIN OUT");
      setText("one-choke", s.chokeGroup ? "CHOKE " + s.chokeGroup : "NO CHOKE");
    }
    setText("s9-title", (isOne() ? "PAD " : "S-9 PAD ") + pad2(s.pad + 1) + " · " + (s.missing ? "MISSING: " + s.missing.toUpperCase() : s.empty ? "EMPTY"
      : s.name.toUpperCase() + " · " + (s.rate / 1000).toFixed(1) + " kHz " + (s.stereo ? "STEREO" : "MONO") + " · ROOT " + s.root));
    el("s9-title").classList.toggle("is-error", !!s.missing);
    setText("s9-loop", "LOOP: " + (s.loopStart < 0 ? "OFF" : ["FWD", "ALT", "+REL", "TIMED"][clamp(s.loopType, 0, 3)]));
    setText("s9-out", s.out ? "OUT " + s.out : "OUT AUTO");
    setText("s9-choke", s.choke ? "CHOKE " + s.choke : "NO CHOKE");
    setText("s9-keyspad", "KEYS: " + pad2(s.keyspad));
    el("s9-undo").disabled = !s.undo;
    el("s9-undo").title = s.undo ? "Undo: " + s.undo : "Nothing to undo";
    document.querySelectorAll(".s9-machine").forEach(function (b, i) { b.classList.toggle("is-on", i === s.machine); });
    s9PaintStatus();
    s9Draw();
  }

  function s9PaintStatus() {
    var s = face.s;
    if (!s || face.noteTimer) return;
    setText("s9-status", s.program ? "ON THE KEYS: " + s.program.toUpperCase() + " · " + s.zones + " ZONES"
      : s.lost ? s.lost + " SOUNDS NOT FOUND · OPEN S-9 ENGINE AND CHOOSE LOCATE FOLDER"
      : s.empty ? "DRAG A SOUND FROM THE DISK LIST, OR A FILE, ONTO A PAD"
      : (s.frames / s.rate).toFixed(2) + " S · " + (s.loopStart < 0 ? "ONE-SHOT · " + (isOne() ? "LOOP CHIP: DRAG ACROSS THE WAVE" : "DRAG ACROSS THE WAVE TO LOOP") : "LOOP " + s.loopStart + "–" + s.loopEnd));
  }

  function s9PaintKnob(id, k) {
    var n = el("s9-knob-" + id.replace(":", "-"));
    if (!n || !k) return;
    n.querySelector(".apc-knob-pointer").style.transform = "translateX(-50%) rotate(" + (-135 + 270 * k.v) + "deg)";
    n.style.setProperty("--v", Number(k.v).toFixed(4));
    n.querySelector(".apc-knob-value").textContent = k.t;
    if (k.cc !== undefined) {
      n.classList.toggle("is-learning", k.cc === "LEARN");
      n.querySelector(".apc-ctl-label").textContent = k.cc === "LEARN" ? "MOVE A CC" : n.getAttribute("data-name") + (k.cc ? " " + k.cc.split(" CH")[0].replace(" ", "") : "");
    }
  }

  function bindS9Knob(node, id, name) {
    var origin = null;
    node.setAttribute("data-name", name);
    node.querySelector(".apc-ctl-label").textContent = name;
    node.title = "Drag or wheel; Shift = fine; double-click = default; right-click = MIDI learn";
    function value() { return face.s && face.s.knobs[id] ? face.s.knobs[id].v : 0; }
    function send(v, phase, def) {
      face.seq++;
      if (face.s && face.s.knobs[id] && !def) { face.s.knobs[id].v = v; s9PaintKnob(id, { v: v, t: face.s.knobs[id].t }); }
      var ticket = ask(id), args = { id: id, pad: node.pad, phase: phase, program: face.edit === "keys" };
      if (def) args.def = true; else args.v = v;
      s9("Param", args).then(function (r) {
        if (!r || !r.ok || !newest(id, ticket) || !face.s || !face.s.knobs[id] || face.s.pad !== args.pad) return;
        face.s.knobs[id].v = r.v; face.s.knobs[id].t = r.t;
        s9PaintKnob(id, { v: r.v, t: r.t });
      });
    }
    node.addEventListener("pointerdown", function (e) {
      if (e.button !== 0 || !face.s) return;
      node.pad = state.selectedPad;
      origin = { y: e.clientY, v: value() };
      face.drag = id;
      node.classList.add("is-active");
      try { node.setPointerCapture(e.pointerId); } catch (err) {}
      send(origin.v, "begin");
      e.preventDefault();
    });
    node.addEventListener("pointermove", function (e) {
      if (origin) send(clamp(origin.v + (origin.y - e.clientY) / (e.shiftKey ? 900 : 180), 0, 1), "move");
    });
    function finish() {
      if (!origin) return;
      origin = null; face.drag = null;
      node.classList.remove("is-active");
      send(value(), "end");
    }
    node.addEventListener("pointerup", finish);
    node.addEventListener("pointercancel", finish);
    node.addEventListener("wheel", function (e) {
      e.preventDefault();
      if (!face.s) return;
      node.pad = state.selectedPad;
      send(clamp(value() + (e.shiftKey ? 0.005 : 0.02) * (e.deltaY > 0 ? -1 : 1), 0, 1), "tap");
    }, { passive: false });
    node.addEventListener("dblclick", function () { node.pad = state.selectedPad; send(0, "tap", true); });
    node.addEventListener("contextmenu", function (e) {
      e.preventDefault();
      var cc = face.s && face.s.knobs[id] ? face.s.knobs[id].cc : "";
      var names = cc === "LEARN" ? ["CANCEL"] : cc ? ["MIDI LEARN", "FORGET " + cc] : ["MIDI LEARN"];
      openModeMenu(node, node.getBoundingClientRect(), name, names, -1, function (i) {
        s9Do("Learn", { id: id, cancel: cc === "LEARN", forget: i === 1 }, cc === "LEARN" ? "MIDI LEARN CANCELLED" : i === 1 ? "FORGOTTEN" : "MOVE A MIDI CONTROL FOR " + name);
      });
    });
  }

  /* ---- wave ---- */

  function s9Draw() {
    var canvas = el("s9-canvas");
    if (!canvas || !window.APC) return;
    if (face.refit) { face.refit(); return; }
    face.refit = window.APC.fitCanvas(canvas, function (ctx, w, h) {
      ctx.fillStyle = "#05070A"; ctx.fillRect(0, 0, w, h);
      var s = face.s, p = face.peaks;
      if (!s || s.empty) {
        ctx.fillStyle = "rgba(152,161,170,.6)"; ctx.textAlign = "center"; ctx.textBaseline = "middle";
        ctx.font = "600 " + Math.max(8, Math.round(h * 0.12)) + "px monospace";
        ctx.fillText(s && s.missing ? "SOUND NOT FOUND" : "EMPTY S-9 PAD", w / 2, h / 2);
        return;
      }
      var loop = face.loop || (s.loopStart >= 0 ? [s.loopStart / s.frames, (s.loopEnd + 1) / s.frames] : null);
      if (loop) { ctx.fillStyle = "rgba(255,178,62,.16)"; ctx.fillRect(loop[0] * w, 0, (loop[1] - loop[0]) * w, h); }
      ctx.strokeStyle = "#3A3F46"; ctx.beginPath(); ctx.moveTo(0, h / 2); ctx.lineTo(w, h / 2); ctx.stroke();
      if (p && p.max && p.max.length) {
        ctx.strokeStyle = "#5FD8FF"; ctx.lineWidth = Math.max(1, w / p.max.length); ctx.beginPath();
        for (var i = 0; i < p.max.length; i++) {
          var x = (i + 0.5) / p.max.length * w;
          ctx.moveTo(x, h / 2 - clamp(p.max[i], -1, 1) * h * 0.46 - 0.5);
          ctx.lineTo(x, h / 2 - clamp(p.min[i], -1, 1) * h * 0.46 + 0.5);
        }
        ctx.stroke();
      }
      if (loop) {
        ctx.fillStyle = "#FFB23E";
        ctx.fillRect(loop[0] * w - 1, 0, 2, h); ctx.fillRect(loop[1] * w - 1, 0, 2, h);
      }
    }).refit;
  }

  function bindS9Wave(canvas) {
    var drag = null;
    function at(e) { var r = canvas.getBoundingClientRect(); return clamp((e.clientX - r.left) / Math.max(1, r.width), 0, 1); }
    canvas.addEventListener("pointerdown", function (e) {
      if (e.button !== 0 || !face.s || face.s.empty) return;
      var s = face.s, f = at(e), near = 8 / Math.max(1, canvas.getBoundingClientRect().width);
      var now = s.loopStart >= 0 ? [s.loopStart / s.frames, (s.loopEnd + 1) / s.frames] : null;
      drag = { from: f, near: near, now: now, pad: s.pad, edge: now && Math.abs(f - now[0]) < near ? 0 : now && Math.abs(f - now[1]) < near ? 1 : 2 };
      try { canvas.setPointerCapture(e.pointerId); } catch (err) {}
      e.preventDefault();
    });
    canvas.addEventListener("pointermove", function (e) {
      if (!drag) return;
      var f = at(e);
      if (drag.edge === 0) face.loop = [Math.min(f, drag.now[1] - drag.near), drag.now[1]];
      else if (drag.edge === 1) face.loop = [drag.now[0], Math.max(f, drag.now[0] + drag.near)];
      else if (Math.abs(f - drag.from) > drag.near) face.loop = [Math.min(f, drag.from), Math.max(f, drag.from)];
      if (face.loop) face.loop[0] = Math.max(0, face.loop[0]);
      s9Draw();
    });
    function finish(e) {
      if (!drag) return;
      var d = drag, loop = face.loop;
      drag = null;
      if (loop && e.type === "pointerup" && d.pad === state.selectedPad)
        s9Do("Loop", { from: loop[0], to: loop[1] }).then(function () { face.loop = null; });
      else { face.loop = null; s9Draw(); }
    }
    canvas.addEventListener("pointerup", finish);
    canvas.addEventListener("pointercancel", finish);
  }

  /* ---- disks ---- */

  function s9Row() { return face.rows.filter(function (r) { return r.id === face.sel; })[0]; }

  function s9Open(disk) {
    face.disk = disk; face.sel = ""; face.filter = "";
    el("s9-find").value = "";
    s9Browse();
  }

  function s9Browse(stay) {
    var ticket = ask("s9browse");
    s9("Browse", { disk: face.disk, filter: face.filter }).then(function (r) {
      if (!r || !r.ok || !newest("s9browse", ticket)) return;
      if (!r.disk) face.disk = "";
      face.rows = r.rows || [];
      var list = el("s9-list"), box = document.createDocumentFragment(), group = null;
      face.rows.forEach(function (row) {
        if (row.folder !== undefined && row.kind + row.folder !== group) {
          group = row.kind + row.folder;
          var head = document.createElement("div");
          head.className = "s9-group";
          head.textContent = (row.kind === "program" ? "PROGRAMS" : "SAMPLES") + (row.folder ? " · " + row.folder.toUpperCase() : "");
          box.appendChild(head);
        }
        var n = document.createElement("div"), name = document.createElement("span"), info = document.createElement("span");
        n.className = "s9-row is-" + row.kind; n.s9 = row; n.title = row.name;
        name.className = "s9-name"; name.textContent = row.name; info.className = "s9-info"; info.textContent = row.info;
        n.appendChild(name); n.appendChild(info);
        n.addEventListener("click", function () { if (row.kind === "disk") s9Open(row.id); else s9Pick(row, true); });
        n.addEventListener("dblclick", function () { if (row.kind !== "disk") s9LoadRow(); });
        if (row.kind !== "disk") {
          n.draggable = true;
          n.addEventListener("dragstart", function (e) {
            s9Pick(row, false);
            face.dragRow = { kind: row.kind, id: row.id, name: row.name, disk: face.disk };
            e.dataTransfer.setData("text/plain", row.name);
            e.dataTransfer.effectAllowed = "copy";
          });
          n.addEventListener("dragend", function () { face.dragRow = null; });
        }
        box.appendChild(n);
      });
      if (!face.rows.length || r.total > face.rows.length) {
        var note = document.createElement("div");
        note.className = "s9-note";
        note.textContent = face.rows.length ? (r.total - face.rows.length) + " MORE · TYPE ABOVE TO FIND THEM"
          : face.filter ? "NOTHING CALLED “" + face.filter.toUpperCase() + "”"
          : face.disk ? "NO SOUNDS ON THIS DISK" : "NO DISKS YET · MOUNT DISK OPENS .ISO .BIN .IMG .HFE AND ABLETON FILES";
        box.appendChild(note);
      }
      var at = list.scrollTop;
      list.textContent = "";
      list.appendChild(box);
      list.scrollTop = stay === true ? at : 0;
      el("s9-back").disabled = !face.disk;
      el("s9-find").placeholder = face.disk ? "FIND ON " + String(r.name).toUpperCase() : "FIND A DISK";
      s9PaintRows();
    });
  }

  function s9PaintRows() {
    document.querySelectorAll(".s9-row").forEach(function (n) { n.classList.toggle("is-on", n.s9.id === face.sel); });
    var row = s9Row();
    setText("s9-topad", row && row.kind === "program" ? "→ KEYS" : "→ PAD " + pad2(state.selectedPad + 1));
    el("s9-topad").disabled = !row || row.kind === "disk";
  }

  function s9Pick(row, listen) {
    face.sel = row.id;
    s9PaintRows();
    var node = document.querySelector(".s9-row.is-on");
    if (node && node.scrollIntoView) node.scrollIntoView({ block: "nearest" });
    if (listen && row.kind === "sample") s9("Audition", { disk: face.disk, sample: row.id }).then(function (r) { if (r && !r.ok) s9Say(r.error, true); });
  }

  function s9LoadRow() { var row = s9Row(); if (row) s9Load({ kind: row.kind, id: row.id, name: row.name, disk: face.disk }, state.selectedPad); }

  function s9Load(row, pad) {
    if (row.kind === "disk") return;
    var args = { disk: row.disk, pad: pad };
    args[row.kind] = row.id;
    s9Say("LOADING " + row.name + " …");
    s9Do("Load", args, row.name + (row.kind === "program" ? " → KEYS" : " → PAD " + pad2(pad + 1)));
  }

  function s9DropFiles(pad, files) {
    var file = files && files[0];
    if (!file) return;
    s9Say("LOADING " + file.name + " …");
    var reader = new FileReader();
    reader.onload = function () { s9Do("Drop", { pad: pad, name: file.name, base64: String(reader.result).split(",").pop() }, file.name + " → PAD " + pad2(pad + 1)); };
    reader.onerror = function () { s9Say("COULD NOT READ " + file.name, true); };
    reader.readAsDataURL(file);
  }

  /* ---- pads ---- */

  function s9FlashHits(snap) {
    var hits = snap.s9PadHits || [];
    hits.forEach(function (n, pad) {
      var node = el("ctl-pad-" + pad2(pad + 1));
      if (face.hits[pad] !== undefined && n !== face.hits[pad] && node) flashPad(node);
    });
    face.hits = hits.slice();
  }

  function s9Hit(note, velocity) { face.held = true; s9("Hit", { note: note, velocity: velocity }); }
  function s9Release() { if (face.held) { face.held = false; s9("Release"); } }

  /* ----------------------------------------------------------------- boot ---- */

  function boot() {
    if (window.APC) window.APC.mountKit(document);
    buildFace();

    Object.keys(PARAMS).forEach(bindKnob);

    bindFlip("engine_mode", ENGINE_CHOICES, paintEngine, function (choice) {
      /* Parameter spec: the UI action re-seats the clock to the machine's
         nominal rate (never on state restore). MPC60 = 40 kHz, MPC3000 =
         44.1 kHz, so the two modes differ by more than bit depth alone. */
      var nominal = choice === 1 ? 44100 : 40000;
      writeParam("master_clock", normOf("master_clock", nominal));
    });
    bindFlip("matrix_dest", DEST_CHOICES, paintDest, function (next) {
      selectDestination(next);
    });

    var amount = el("ctl-matrix_amount");
    if (amount) {
      amount.title = "Bipolar depth into the selected destination. " +
                     "Each destination remembers its own amount. " +
                     "With a NAM model loaded, DRIVE pushes its input and " +
                     "CUTOFF shapes its output.";
    }

    var swingKnob = el("ctl-swing");
    if (swingKnob) {
      swingKnob.title = "MPC swing for DAW MIDI. Right-click = GROOVE page. " +
                        "In PAD EDIT this knob sets the selected pad's own swing.";
      swingKnob.addEventListener("contextmenu", function (e) {
        e.preventDefault();
        toggleGroovePage();
      });

      var swingState = sliderState("swing");
      if (swingState) {
        swingState.valueChangedEvent.addListener(function () {
          if (state.grooveOpen || padEditing()) {
            if (state.grooveTimer) clearTimeout(state.grooveTimer);
            state.grooveTimer = setTimeout(function () {
              refreshGroove();
              if (padEditing()) loadPadDetail();
            }, 120);
          }
        });
      }
    }

    bindPads();
    bindActions();
    bindWaveform();
    refreshGroove();

    paintAllParams();
    drawMeter({});
    drawWave();

    pollSnapshot(loadPadDetail);

    refreshMatrix();

    function poll() {
      if (document.hidden) return;           // another page is up: nothing to draw
      pollSnapshot();
    }
    window.setInterval(poll, 180);
    document.addEventListener("visibilitychange", function () {
      if (document.hidden) return;
      poll();                                // what the other page changed
      loadPadDetail();
      s9Refresh();
      s9Browse(true);
    });
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot);
  } else {
    boot();
  }
})();
