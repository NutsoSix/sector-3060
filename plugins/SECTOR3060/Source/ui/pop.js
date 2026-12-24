/* =============================================================================
   MPC 3060 — CLASSIC SEQ pop-out windows (v1.5.0).

   One page, five windows: #seq (SEQUENCE / MIDI), #swing (SWING / TIMING
   CORRECT), #program (PROGRAM), #library (LIBRARY), #anvil (ANVIL). Everything goes through the native "seq"
   command (PluginProcessorSeq.cpp). Events travel as arrays:
     [tick, pad, vel, dur, prob, nudge, roll, flam, accent, varType, varValue]
   ============================================================================= */
'use strict';

(function () {
  const PAGE = (location.hash || '#seq').slice(1) || 'seq';
  const PPQ = 96;
  const BANKS = 'ABCD';
  const NV = [
    { v: 1, name: '1/8', t: 48 }, { v: 2, name: '1/8T', t: 32 }, { v: 3, name: '1/16', t: 24 },
    { v: 4, name: '1/16T', t: 16 }, { v: 5, name: '1/32', t: 12 }, { v: 6, name: '1/32T', t: 8 },
  ];
  const NV_ALL = [{ v: 0, name: 'OFF', t: 1 }].concat(NV);
  const nvTicks = v => (NV_ALL.find(n => n.v === v) || NV[2]).t;
  const LEVELS = ['VELOCITY', 'TUNE', 'DECAY', 'FILTER'];
  const CLASSIC = [50, 54, 58, 62, 66, 71, 75];
  const E = { tick: 0, pad: 1, vel: 2, dur: 3, prob: 4, nudge: 5, roll: 6, flam: 7, accent: 8, vt: 9, vv: 10 };

  // ---- bridge ---------------------------------------------------------------
  const invoke = (name, ...args) =>
    (window.__juce__ && window.__juce__.invoke ? window.__juce__.invoke(name, ...args) : Promise.resolve(null))
      .then(r => r, () => null);
  const seq = (cmd, args) => invoke('seq', cmd, args || {}).then(r => r || {});

  // ---- tiny DOM helpers --------------------------------------------------------
  function el(tag, props, ...kids) {
    const n = document.createElement(tag);
    if (props) {
      for (const k in props) {
        const v = props[k];
        if (v == null) continue;
        if (k === 'class') n.className = v;
        else if (k === 'text') n.textContent = v;
        else if (k === 'html') n.innerHTML = v;
        else if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
        else if (k === 'style') n.style.cssText = v;
        else n.setAttribute(k, v);
      }
    }
    for (const kid of kids.flat()) if (kid != null) n.append(kid.nodeType ? kid : document.createTextNode(String(kid)));
    return n;
  }
  const btn = (text, onclick, cls, title) => el('button', { class: 'btn ' + (cls || ''), onclick, title, type: 'button' }, text);
  const pad2 = (n, w) => String(n).padStart(w || 2, '0');
  const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
  const padLabel = p => BANKS[Math.floor(p / 16)] + pad2(p % 16 + 1);
  const editing = n => document.activeElement === n;

  let toastTimer = 0;
  function toast(msg, err) {
    let t = document.querySelector('.toast');
    if (!t) { t = el('div', { class: 'toast' }); document.body.append(t); }
    t.textContent = msg;
    t.classList.toggle('err', !!err);
    t.classList.add('show');
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => t.classList.remove('show'), 2600);
  }

  function segmented(items, get, set, cls) {
    const wrap = el('div', { class: 'seg' });
    const buttons = items.map(it => {
      const b = btn(it.name, () => set(it.v), 'small ' + (cls || ''), it.title);
      b.dataset.v = it.v;
      wrap.append(b);
      return b;
    });
    wrap.refresh = () => { const cur = get(); buttons.forEach(b => b.classList.toggle('on', String(cur) === b.dataset.v)); };
    return wrap;
  }

  function numberField(get, set, min, max, step, cls) {
    const f = el('input', { class: 'field num ' + (cls || ''), type: 'number', min, max, step: step || 1 });
    f.addEventListener('change', () => { const v = clamp(Number(f.value), min, max); if (!isNaN(v)) set(v); });
    f.addEventListener('keydown', e => { if (e.key === 'Enter') f.blur(); e.stopPropagation(); });
    f.refresh = () => { if (!editing(f)) f.value = get(); };
    return f;
  }

  function textField(get, set, cls) {
    const f = el('input', { class: 'field ' + (cls || 'name'), type: 'text', maxlength: 24 });
    f.addEventListener('change', () => set(f.value.toUpperCase()));
    f.addEventListener('keydown', e => { if (e.key === 'Enter') f.blur(); e.stopPropagation(); });
    f.refresh = () => { if (!editing(f)) f.value = get(); };
    return f;
  }

  function slider(min, max, step, get, set, onInput, cls) {
    const s = el('input', { class: 'slider ' + (cls || ''), type: 'range', min, max, step });
    let dragging = false;
    s.addEventListener('pointerdown', () => { dragging = true; });
    s.addEventListener('pointerup', () => { dragging = false; });
    s.addEventListener('input', () => { if (onInput) onInput(Number(s.value)); });
    s.addEventListener('change', () => { dragging = false; set(Number(s.value)); });
    s.refresh = () => { if (!dragging) s.value = get(); };
    return s;
  }

  function popMenu(anchor, items, onPick) {
    closeMenus();
    const r = anchor.getBoundingClientRect();
    const m = el('div', { class: 'pop menu' });
    items.forEach(it => m.append(el('div', { class: 'item ' + (it.cls || ''), onclick: () => { closeMenus(); onPick(it.v); } }, it.name)));
    m.style.left = Math.min(r.left, window.innerWidth - 240) + 'px';
    m.style.top = (r.bottom + 2) + 'px';
    document.body.append(m);
    setTimeout(() => document.addEventListener('mousedown', outside), 0);
    function outside(e) { if (!m.contains(e.target)) { closeMenus(); } }
    m._cleanup = () => document.removeEventListener('mousedown', outside);
  }
  function closeMenus() { document.querySelectorAll('.pop').forEach(p => { if (p._cleanup) p._cleanup(); p.remove(); }); }

  /* Start an OS drag (MIDI / WAV / groove) once the mouse has travelled. */
  function dragSource(node, start) {
    node.addEventListener('mousedown', e => {
      if (e.button !== 0) return;
      const x0 = e.clientX, y0 = e.clientY;
      let done = false;
      const move = ev => {
        if (done || Math.hypot(ev.clientX - x0, ev.clientY - y0) < 10) return;
        done = true;
        cleanup();
        start().then(r => { if (r && r.ok === false) toast(r.error || 'Nothing to drag', true); });
      };
      const cleanup = () => { window.removeEventListener('mousemove', move); window.removeEventListener('mouseup', cleanup); };
      window.addEventListener('mousemove', move);
      window.addEventListener('mouseup', cleanup);
    });
  }

  function readBase64(file) {
    return new Promise((resolve, reject) => {
      const fr = new FileReader();
      fr.onload = () => resolve(String(fr.result).split(',')[1] || '');
      fr.onerror = reject;
      fr.readAsDataURL(file);
    });
  }

  function dropTarget(node, accept, onFile) {
    node.addEventListener('dragover', e => { e.preventDefault(); node.classList.add('drop'); });
    node.addEventListener('dragleave', () => node.classList.remove('drop'));
    node.addEventListener('drop', async e => {
      e.preventDefault();
      e.stopPropagation();
      node.classList.remove('drop');
      const files = Array.from(e.dataTransfer.files || []).filter(f => accept.test(f.name));
      if (!files.length) { toast('Unsupported file', true); return; }
      for (const f of files) await onFile(f, files.indexOf(f));
    });
  }
  // Ableton Live files (v1.6.0). Defaults: a rack/preset loads as a kit, a clip
  // or set loads kit + notes, a groove sets the SWING.
  const LIVE_RE = /\.(adg|adv|alc|als|agr)$/i;
  async function importLiveFile(f, opts) {
    const target = opts.target || (/\.(alc|als)$/i.test(f.name) ? 'both' : 'kit');
    toast('READING ' + f.name.toUpperCase() + ' …');
    const r = await seq('importLive', Object.assign({ name: f.name, base64: await readBase64(f), target }, opts));
    if (!r || r.ok === false) { toast((r && r.error) || 'Could not read ' + f.name, true); return r; }
    if (r.kind === 'groove') { toast('SWING ' + r.swing + ' % · ' + (r.grid ? '16THS' : '8THS') + ' FROM ' + f.name); return r; }
    const bits = [];
    if (r.loaded != null) bits.push(r.loaded + ' PADS → P' + ((r.program || 0) + 1));
    if (r.missing) bits.push(r.missing + ' MISSING');
    if (r.sequences && r.sequences.length) bits.push(r.notes + ' NOTES → SEQ ' + r.sequences.map(x => x + 1).join(', '));
    toast(bits.join(' · ') || 'Loaded ' + f.name);
    setTimeout(() => poll(true), 500);
    return r;
  }

  // Never let a stray drop navigate the web view away.
  window.addEventListener('dragover', e => e.preventDefault());
  window.addEventListener('drop', e => e.preventDefault());

  // ---- shared state ------------------------------------------------------------
  const S = {
    st: null, cur: null, curIndex: -1, version: -1,
    sound: 0,            // selected program pad (0 … 63)
    soundBank: 0,
    stepRes: 3, page: 0, stepVel: 100,
    view: new URLSearchParams(location.search).get('view') || 'step',
    gridRows: 'bank', gridZoom: 1, gridScroll: 0, lane: 'vel', ghost: true,
    sel: null,           // { track, index }
    prog: null, progView: -1, progSel: 0,
    groove: null,
  };
  const T = () => (S.st && S.st.transport) || {};
  const curTrackIndex = () => T().recTrack || 0;
  const curTrack = () => (S.cur ? S.cur.tracks[curTrackIndex()] : null);
  const seqLen = () => (S.cur ? S.cur.length : 768);
  const barTicks = () => (S.cur ? S.cur.barTicks : 384);

  const refreshers = [];
  const onRefresh = fn => refreshers.push(fn);

  let polling = false;
  async function poll(forceFull) {
    if (polling) return;
    polling = true;
    try {
      const st = await seq('state');
      if (!st || !st.transport) return;
      S.st = st;
      const t = st.transport;
      if (forceFull || t.version !== S.version || t.requested !== S.curIndex) {
        const full = await seq('state', { full: true, seq: t.requested });
        if (full && full.current) {
          S.st = full;
          S.cur = full.current;
          S.curIndex = full.currentIndex;
          S.version = full.transport.version;
          S.dirty = true;
        }
      }
      if (PAGE === 'program' || PAGE === 'anvil' || S.view === 'perform' || PAGE === 'seq') {
        const p = await seq('program', { program: S.progView >= 0 ? S.progView : T().program });
        if (p && p.pads) S.prog = p;
      }
      document.body.dataset.bank = String(PAGE === 'program' ? 0 : S.soundBank);
      refreshers.forEach(fn => { try { fn(); } catch (e) { console.error(e); } });
      S.dirty = false;
    } finally {
      polling = false;
    }
  }

  const edit = (cmd, args) => seq(cmd, Object.assign({ seq: S.curIndex }, args || {}))
    .then(r => { if (r && r.ok === false && r.error) toast(r.error, true); return poll(true).then(() => r); });

  /* Local event edits: change S.cur, redraw, then send the whole track once. */
  function commitTrack(track) {
    const tr = S.cur.tracks[track];
    tr.events.sort((a, b) => a[0] - b[0]);
    S.dirty = true;
    refreshers.forEach(fn => { try { fn(); } catch (e) { console.error(e); } });
    return edit('setEvents', { track, events: tr.events });
  }

  const newEvent = (tick, pad, vel) => [tick, pad, vel, 0, 100, 0, 0, 0, 0, -1, 0];

  /* Played position (ticks) for the grid's swing ghosts: the TIMING CORRECT
     maths of dsp/Seq.h, with the global groove for FOLLOW tracks. */
  function playedTick(ev, tr) {
    let t = ev[E.tick];
    const tc = tr.tc || {};
    if (tc.follow) {
      const grid = [48, 24, 12][T().grooveGrid != null ? T().grooveGrid : 1];
      const swing = T().swing || 50;
      const idx = Math.round(t / grid);
      if (Math.abs(t - idx * grid) <= grid * 0.25 && ((idx % 2) + 2) % 2 === 1)
        t += (swing - 50) / 100 * 2 * grid;
    } else if (tc.noteValue) {
      const step = nvTicks(tc.noteValue);
      const idx = Math.round(t / step);
      const grid = idx * step;
      if (Math.abs(grid - t) <= step * 0.5 * tc.window / 100 + 1e-9) {
        let target = grid;
        if (((idx % 2) + 2) % 2 === 1 && (tc.noteValue === 1 || tc.noteValue === 3) && tc.swing > 50)
          target += (tc.swing - 50) / 100 * 2 * step;
        t += (target - t) * tc.strength / 100;
      }
      t += tc.shift || 0;
    }
    return t + (ev[E.nudge] || 0);
  }

  // ---- keyboard ------------------------------------------------------------------
  document.addEventListener('keydown', e => {
    if (e.target && e.target.tagName === 'INPUT') return;
    const k = e.key.toLowerCase();
    if ((e.ctrlKey || e.metaKey) && k === 'z') { e.preventDefault(); edit(e.shiftKey ? 'redo' : 'undo'); }
    else if ((e.ctrlKey || e.metaKey) && k === 'y') { e.preventDefault(); edit('redo'); }
    else if (k === ' ') { e.preventDefault(); transport(T().running ? 'stop' : 'play'); }
    else if (k === 'r') transport('rec');
    else if (k === 'o') transport('overdub');
  });

  function transport(action) { return seq('transport', { action }).then(() => poll()); }
  function setting(obj) { return seq('settings', obj).then(() => poll()); }

  /* Velocity from where a pad was hit: top edge 127, bottom 20. */
  function velocityFromEvent(e, node) {
    const r = node.getBoundingClientRect();
    const y = clamp((e.clientY - r.top) / Math.max(1, r.height), 0, 1);
    return Math.round(127 - y * 107);
  }

  // ---- held pads (note repeat / erase) ------------------------------------------
  const held = new Map();   // program pad -> velocity
  let eraseHeld = false;
  let repeatOn = false;

  function sendHeld() {
    const pads = Array.from(held.keys());
    if (eraseHeld) seq('erase', { pads, all: pads.length === 0 });
    if (repeatOn) {
      const vels = Array.from(held.values());
      const vel = vels.length ? vels[vels.length - 1] / 127 : 0.8;
      seq('repeat', { pads, vel });
    }
  }

  function playPad(node, programPad, e, opts) {
    const vel = velocityFromEvent(e, node);
    node.classList.add('held');
    held.set(programPad, vel);
    if (repeatOn || eraseHeld) sendHeld();
    if (!repeatOn && !eraseHeld) seq('padHit', { pad: programPad, vel: vel / 127 });
    if (opts && opts.select) opts.select(programPad);
    const up = () => {
      window.removeEventListener('mouseup', up);
      node.classList.remove('held');
      held.delete(programPad);
      if (repeatOn || eraseHeld) sendHeld();
    };
    window.addEventListener('mouseup', up);
  }

  // ===========================================================================
  //  SEQUENCE / MIDI window
  // ===========================================================================
  function buildSeqPage(root) {
    // ---- top bar ----------------------------------------------------------------
    const lcd = el('div', { class: 'lcd' });
    const seqBtn = btn('SEQ ▾', () => popMenu(seqBtn, S.st.seqs.map((s, i) => ({
      v: i, name: pad2(i + 1) + '  ' + s.name + (s.count ? '  · ' + s.count : ''), cls: s.count ? 'used' : 'empty',
    })), v => edit('selectSeq', { seq: v })), '', 'Pick a sequence (when the sequence plays, it switches at the end of the pass)');
    const prevBtn = btn('◀', () => edit('selectSeq', { seq: Math.max(0, S.curIndex - 1) }), 'small');
    const nextBtn = btn('▶', () => edit('selectSeq', { seq: Math.min(63, S.curIndex + 1) }), 'small');
    const nameF = textField(() => S.cur.name, v => edit('seqProps', { name: v }));
    const barsF = numberField(() => S.cur.bars, v => edit('seqProps', { bars: v }), 1, 99);
    const numF = numberField(() => S.cur.num, v => edit('seqProps', { num: v }), 1, 16);
    const denF = el('select', { class: 'field' }, [2, 4, 8, 16].map(d => el('option', { value: d }, d)));
    denF.addEventListener('change', () => edit('seqProps', { den: Number(denF.value) }));
    const tempoF = numberField(() => S.cur.tempo.toFixed(1), v => edit('seqProps', { tempo: v }), 30, 300, 0.1, 'wide');
    const loopB = btn('LOOP', () => edit('seqProps', { loop: !S.cur.loop }), 'small');

    const playB = btn('▶ PLAY', () => transport('play'), 'big play', 'Own clock while the DAW is stopped (Space)');
    const stopB = btn('■ STOP', () => transport('stop'), 'big');
    const recB = btn('● REC', () => transport('rec'), 'big rec', 'Replace notes on the record track; turns into OVERDUB after one pass (R)');
    const odB = btn('OVERDUB', () => transport('overdub'), 'big rec', 'Add notes on the record track (O)');
    const eraseB = btn('ERASE', null, '', 'Hold while playing: erases the record track as it passes (hold pads too to erase only those)');
    eraseB.addEventListener('mousedown', () => { eraseHeld = true; eraseB.classList.add('on'); sendHeld(); });
    window.addEventListener('mouseup', () => {
      if (!eraseHeld) return;
      eraseHeld = false; eraseB.classList.remove('on');
      seq('erase', { pads: [], all: false });
    });
    const countB = btn('COUNT IN', () => setting({ countIn: !T().countInOn }), 'small', 'One bar of clicks before REC with the own clock (the DAW does its own count-in)');
    const metroSeg = segmented([{ v: 0, name: 'OFF' }, { v: 1, name: 'REC' }, { v: 2, name: 'ON' }], () => T().metro, v => setting({ metro: v }), 'cyan');
    const syncSeg = segmented([{ v: 0, name: 'FOLLOW DAW', title: 'Runs with the DAW transport; PLAY runs the own clock while the DAW is stopped' },
      { v: 1, name: 'FREE', title: 'Ignores the DAW transport: only PLAY runs it, at the sequence tempo' }],
      () => T().sync, v => setting({ sync: v }), 'cyan');
    const enableB = btn('SEQ ON', () => setting({ enabled: !T().enabled }), 'small play', 'Off: the internal sequencer stays silent (DAW MIDI still plays the pads)');
    const undoB = btn('UNDO', () => edit('undo'), 'small', 'Ctrl+Z');
    const redoB = btn('REDO', () => edit('redo'), 'small', 'Ctrl+Y');

    const top = el('div', { class: 'bar' },
      el('div', { class: 'group' }, lcd),
      el('div', { class: 'group' }, prevBtn, seqBtn, nextBtn, nameF,
        el('span', { class: 'tag' }, 'BARS'), barsF,
        el('span', { class: 'tag' }, 'TIME'), numF, el('span', { class: 'tag' }, '/'), denF,
        el('span', { class: 'tag' }, 'BPM'), tempoF, loopB),
      el('div', { class: 'group' }, playB, stopB, recB, odB, eraseB),
      el('div', { class: 'group' }, countB, el('span', { class: 'tag' }, 'CLICK'), metroSeg),
      el('div', { class: 'group' }, syncSeg, enableB),
      el('div', { class: 'group' }, undoB, redoB),
      el('div', { class: 'spacer' }),
      el('div', { class: 'group' },
        btn('SWING', () => invoke('openWindow', 'swing'), 'small cyan'),
        btn('PROGRAM', () => invoke('openWindow', 'program'), 'small cyan'),
        btn('LIBRARY', () => invoke('openWindow', 'library'), 'small cyan'),
        btn('S-9 ENGINE', () => invoke('openWindow', 's9'), 'small cyan')));

    onRefresh(() => {
      const t = T();
      const len = seqLen(), bt = barTicks();
      const tick = t.running && t.seq === S.curIndex ? t.tick : 0;
      const bar = Math.floor(tick / bt) + 1;
      const beatT = PPQ * 4 / S.cur.den;
      const beat = Math.floor((tick % bt) / beatT) + 1;
      const sub = Math.floor(tick % beatT);
      let extra = '';
      if (t.countIn > 0) extra = `<span class="countin">COUNT ${t.countIn}</span>`;
      else if (t.running && t.seq !== t.requested && !t.song) extra = `<span class="next">NEXT ${pad2(t.requested + 1)}</span>`;
      else if (t.song) extra = `<span class="next">SONG ${t.songStep >= 0 ? t.songStep + 1 : '-'}</span>`;
      const showing = t.running ? t.seq : S.curIndex;
      lcd.innerHTML = `<small>SEQ</small>${pad2(showing + 1)} <small>BAR</small>${pad2(bar, 3)}.${beat}.${pad2(sub)} ${extra}`;
      nameF.refresh(); barsF.refresh(); numF.refresh(); tempoF.refresh();
      if (!editing(denF)) denF.value = S.cur.den;
      loopB.classList.toggle('on', S.cur.loop);
      playB.classList.toggle('on', t.running);
      recB.classList.toggle('on', t.recMode === 1);
      odB.classList.toggle('on', t.recMode === 2);
      countB.classList.toggle('on', t.countInOn);
      enableB.classList.toggle('on', t.enabled);
      metroSeg.refresh(); syncSeg.refresh();
      undoB.disabled = !t.canUndo; redoB.disabled = !t.canRedo;
      void len;
    });

    // ---- sub bar: views + MIDI ------------------------------------------------------
    const views = {};
    const tabs = segmented([{ v: 'step', name: 'STEP' }, { v: 'grid', name: 'GRID' }, { v: 'song', name: 'SONG' }, { v: 'perform', name: 'PERFORM' }],
      () => S.view, v => { S.view = v; showView(); poll(); });
    const dragSeqGrid = btn('⇩ SEQ .MID (GRID)', null, 'small drag', 'Drag into the DAW: the notes as stored');
    const dragSeqSwing = btn('⇩ SEQ .MID (SWING)', null, 'small drag', 'Drag into the DAW: with TIMING CORRECT / swing written in');
    dragSource(dragSeqGrid, () => invoke('dragMidi', S.curIndex, -1, false));
    dragSource(dragSeqSwing, () => invoke('dragMidi', S.curIndex, -1, true));
    const dropHint = el('span', { class: 'hint' }, 'Drop a .mid anywhere here to load it into this sequence');
    const sub = el('div', { class: 'bar sub' }, tabs, el('div', { class: 'spacer' }), dropHint, dragSeqGrid, dragSeqSwing);
    onRefresh(() => tabs.refresh());

    // ---- tracks (left) -----------------------------------------------------------------
    const trackList = el('div', { class: 'tracks' });
    const trackRows = [];
    for (let i = 0; i < 16; i++) {
      const m = btn('M', ev => { ev.stopPropagation(); seq('mute', { track: i, on: !((T().muteMask >> i) & 1) }).then(() => poll()); }, 'small mute', 'Mute (automatable: Track n Mute)');
      const s = btn('S', ev => { ev.stopPropagation(); seq('solo', { track: i, on: !((T().soloMask >> i) & 1) }).then(() => poll()); }, 'small solo');
      const drag = btn('⇩', null, 'small drag', 'Drag this track out as .mid (with swing)');
      drag.addEventListener('click', ev => ev.stopPropagation());
      dragSource(drag, () => invoke('dragMidi', S.curIndex, i, true));
      const row = el('div', { class: 'trk', onclick: () => edit('selectTrack', { track: i }) },
        el('span', { class: 'n' }, pad2(i + 1)), el('span', { class: 'nm' }), el('span', { class: 'prog' }), m, s, drag);
      trackRows.push(row);
      trackList.append(row);
    }
    onRefresh(() => {
      const t = T();
      trackRows.forEach((row, i) => {
        const tr = S.cur.tracks[i];
        row.classList.toggle('sel', i === t.recTrack);
        const nm = row.querySelector('.nm');
        nm.textContent = tr.name + (tr.count ? ' · ' + tr.count : '');
        nm.className = 'nm ' + (tr.count ? 'has' : 'empty');
        row.querySelector('.prog').textContent = tr.program === 4 ? 'S-9' : 'P' + (tr.program + 1);
        row.querySelector('.mute').classList.toggle('on', !!((t.muteMask >> i) & 1));
        row.querySelector('.solo').classList.toggle('on', !!((t.soloMask >> i) & 1));
      });
    });
    const left = el('div', { class: 'side' },
      el('div', { class: 'bar sub' }, el('span', { class: 'tag' }, 'TRACKS · CLICK = RECORD TRACK · PADS PLAY ITS PROGRAM')),
      trackList);

    // ---- right panel: track, bars, note --------------------------------------------------
    const right = el('div', { class: 'side right' });
    buildTrackPanel(right);
    buildBarsPanel(right);
    buildNotePanel(right);

    // ---- views -------------------------------------------------------------------------
    const center = el('div', { class: 'center' }, sub);
    views.step = buildStepView();
    views.grid = buildGridView();
    views.song = buildSongView();
    views.perform = buildPerformView();
    Object.values(views).forEach(v => center.append(v));
    function showView() { for (const k in views) views[k].classList.toggle('show', k === S.view); }
    showView();

    root.append(top, el('div', { class: 'main' }, left, center, right));

    dropTarget(document.body, /\.(midi?|adg|adv|alc|als|agr)$/i, async f => {
      if (LIVE_RE.test(f.name)) {
        // Clips land in this sequence (and the next empty ones); the kit goes
        // to the record track's program.
        await importLiveFile(f, { seq: S.curIndex, track: curTrackIndex(), program: curTrack() ? curTrack().program : (T().program || 0), pad: 0 });
        return;
      }
      const r = await edit('importMidi', { name: f.name, base64: await readBase64(f), track: curTrackIndex() });
      if (r && r.ok) toast(`${f.name}: ${r.notes} notes into SEQ ${pad2(S.curIndex + 1)}`);
    });
  }

  function buildTrackPanel(root) {
    const tr = () => curTrack();
    const t = () => curTrackIndex();
    const nameF = textField(() => tr().name, v => edit('trackProps', { track: t(), name: v }));
    const progSel = el('select', { class: 'field' });
    progSel.addEventListener('change', () => edit('trackProps', { track: t(), program: Number(progSel.value) }));
    const level = slider(0, 200, 1, () => tr().level, v => edit('trackProps', { track: t(), level: v }), v => (levelV.textContent = v + '%'));
    const levelV = el('span', { class: 'val' });
    const follow = segmented([{ v: 1, name: 'FOLLOW GROOVE' }, { v: 0, name: 'OWN' }],
      () => (tr().tc.follow ? 1 : 0), v => edit('trackProps', { track: t(), tc: Object.assign({}, tr().tc, { follow: v === 1 }) }));
    const nv = el('select', { class: 'field' }, NV_ALL.map(n => el('option', { value: n.v }, n.name)));
    nv.addEventListener('change', () => edit('trackProps', { track: t(), tc: Object.assign({}, tr().tc, { noteValue: Number(nv.value), follow: false }) }));
    const swingV = el('span', { class: 'val' });
    const swing = slider(50, 75, 1, () => tr().tc.swing, v => edit('trackProps', { track: t(), tc: Object.assign({}, tr().tc, { swing: v, follow: false }) }), v => (swingV.textContent = v + '%'));
    const hT = slider(0, 24, 1, () => tr().humanTime, v => edit('trackProps', { track: t(), humanTime: v }), v => (hTv.textContent = '±' + v));
    const hTv = el('span', { class: 'val' });
    const hV = slider(0, 50, 1, () => tr().humanVel, v => edit('trackProps', { track: t(), humanVel: v }), v => (hVv.textContent = '±' + v + '%'));
    const hVv = el('span', { class: 'val' });
    const acc = slider(0, 100, 1, () => tr().accentAmt, v => edit('trackProps', { track: t(), accentAmt: v }), v => (accV.textContent = '+' + v + '%'));
    const accV = el('span', { class: 'val' });
    const copyTo = el('select', { class: 'field' }, el('option', { value: '' }, 'COPY TO…'));
    for (let i = 0; i < 16; i++) copyTo.append(el('option', { value: i }, 'TRACK ' + pad2(i + 1)));
    copyTo.addEventListener('change', () => { if (copyTo.value !== '') edit('copyTrack', { from: t(), to: Number(copyTo.value) }); copyTo.value = ''; });

    root.append(el('div', { class: 'panel' },
      el('h3', {}, 'RECORD TRACK'),
      el('div', { class: 'row' }, nameF),
      el('div', { class: 'row' }, el('label', {}, 'PROGRAM'), progSel),
      el('div', { class: 'row' }, el('label', {}, 'LEVEL'), level, levelV),
      el('div', { class: 'row' }, el('label', {}, 'TIMING'), follow),
      el('div', { class: 'row' }, el('label', {}, 'NOTE VALUE'), nv, btn('SWING', () => invoke('openWindow', 'swing'), 'small cyan')),
      el('div', { class: 'row' }, el('label', {}, 'OWN SWING'), swing, swingV),
      el('div', { class: 'row' }, el('label', {}, 'HUMAN TIME'), hT, hTv),
      el('div', { class: 'row' }, el('label', {}, 'HUMAN VEL'), hV, hVv),
      el('div', { class: 'row' }, el('label', {}, 'ACCENT'), acc, accV),
      el('div', { class: 'row' }, btn('CLEAR TRACK', () => edit('clearTrack', { track: t() }), 'small'), copyTo,
        btn('APPLY TIMING', () => edit('applyTiming', { track: t() }), 'small', 'Write TIMING CORRECT / swing into the notes (undoable)'))));

    onRefresh(() => {
      const x = tr();
      nameF.refresh();
      const names = S.st.programNames || [];
      if (!editing(progSel)) {
        progSel.innerHTML = '';
        names.forEach((n, i) => progSel.append(el('option', { value: i }, 'P' + (i + 1) + ' ' + n)));
        progSel.append(el('option', { value: 4 }, 'S-9 ENGINE (SECTOR-9)'));
        progSel.value = x.program;
      }
      level.refresh(); levelV.textContent = x.level + '%';
      follow.refresh();
      if (!editing(nv)) nv.value = x.tc.follow ? 0 : x.tc.noteValue;
      nv.disabled = x.tc.follow;
      swing.refresh(); swingV.textContent = x.tc.follow ? 'GROOVE' : x.tc.swing + '%';
      swing.disabled = x.tc.follow;
      hT.refresh(); hTv.textContent = '±' + x.humanTime;
      hV.refresh(); hVv.textContent = '±' + x.humanVel + '%';
      acc.refresh(); accV.textContent = '+' + x.accentAmt + '%';
    });
  }

  function buildBarsPanel(root) {
    const from = numberField(() => from._v || 1, v => (from._v = v), 1, 99);
    const count = numberField(() => count._v || 1, v => (count._v = v), 1, 99);
    const to = numberField(() => to._v || 1, v => (to._v = v), 1, 100);
    const copies = numberField(() => copies._v || 1, v => (copies._v = v), 1, 64);
    const args = () => ({ from: (from._v || 1) - 1, count: count._v || 1, to: (to._v || (S.cur.bars + 1)) - 1, copies: copies._v || 1 });
    const seqCopy = el('select', { class: 'field' }, el('option', { value: '' }, 'COPY SEQ TO…'));
    for (let i = 0; i < 64; i++) seqCopy.append(el('option', { value: i }, 'SEQ ' + pad2(i + 1)));
    seqCopy.addEventListener('change', () => { if (seqCopy.value !== '') edit('copySeq', { from: S.curIndex, to: Number(seqCopy.value) }); seqCopy.value = ''; });

    root.append(el('div', { class: 'panel' },
      el('h3', {}, 'BARS · SEQUENCE'),
      el('div', { class: 'row tight' }, el('label', {}, 'FROM BAR'), from, el('label', {}, 'COUNT'), count),
      el('div', { class: 'row tight' }, el('label', {}, 'TO BAR'), to, el('label', {}, 'COPIES'), copies),
      el('div', { class: 'row' },
        btn('COPY', () => edit('bars', Object.assign({ op: 'copy' }, args())), 'small', 'Copy bars over bars at TO'),
        btn('INSERT', () => edit('bars', Object.assign({ op: 'insert' }, args())), 'small', 'Insert copied bars at TO'),
        btn('BLANK', () => edit('bars', Object.assign({ op: 'blank' }, args())), 'small', 'Insert COUNT empty bars at TO'),
        btn('DELETE', () => edit('bars', Object.assign({ op: 'delete' }, args())), 'small')),
      el('div', { class: 'row' },
        btn('DOUBLE', () => edit('bars', { op: 'double' }), 'small', 'Twice as long, notes repeated'),
        btn('HALVE', () => edit('bars', { op: 'halve' }), 'small', 'Keep the first half'),
        btn('CLEAR SEQ', () => edit('clearSeq'), 'small')),
      el('div', { class: 'row' }, seqCopy)));

    onRefresh(() => { from.refresh(); count.refresh(); copies.refresh(); if (!editing(to)) to.value = to._v || S.cur.bars + 1; });
  }

  function buildNotePanel(root) {
    const info = el('div', { class: 'hint' }, 'Right-click a note (STEP or GRID) to edit it here.');
    const fields = {};
    const mk = (key, label, min, max) => {
      const f = numberField(() => (S.sel ? selEvent()[E[key]] : 0), v => setSel(key, v), min, max);
      fields[key] = f;
      return el('div', { class: 'row' }, el('label', {}, label), f);
    };
    const accB = btn('ACCENT', () => setSel('accent', selEvent()[E.accent] ? 0 : 1), 'small');
    const delB = btn('DELETE NOTE', () => {
      const tr = S.cur.tracks[S.sel.track];
      tr.events.splice(S.sel.index, 1);
      const track = S.sel.track;
      S.sel = null;
      commitTrack(track);
    }, 'small');
    const box = el('div', {}, mk('vel', 'VELOCITY', 1, 127), mk('prob', 'PROBABILITY %', 0, 100), mk('nudge', 'NUDGE ticks', -48, 48),
      mk('dur', 'LENGTH ticks', 0, 9999), mk('roll', 'ROLL hits', 0, 8), mk('flam', 'FLAM ticks', 0, 24),
      el('div', { class: 'row' }, accB, delB));

    function selEvent() {
      if (!S.sel || !S.cur) return null;
      const tr = S.cur.tracks[S.sel.track];
      return tr && tr.events[S.sel.index] ? tr.events[S.sel.index] : null;
    }
    function setSel(key, v) {
      const ev = selEvent();
      if (!ev) return;
      ev[E[key]] = v;
      commitTrack(S.sel.track);
    }
    root.append(el('div', { class: 'panel' }, el('h3', {}, 'NOTE'), info, box));
    onRefresh(() => {
      const ev = selEvent();
      box.style.display = ev ? '' : 'none';
      if (ev) {
        info.textContent = `${padLabel(ev[E.pad])} · BAR ${Math.floor(ev[0] / barTicks()) + 1} · TICK ${ev[0] % barTicks()}` +
          (ev[E.vt] >= 0 ? ` · 16 LEVELS ${LEVELS[ev[E.vt] + 1]} ${Number(ev[E.vv]).toFixed(1)}` : '');
        Object.values(fields).forEach(f => f.refresh());
        accB.classList.toggle('on', !!ev[E.accent]);
      } else {
        info.textContent = 'Right-click a note (STEP or GRID) to edit velocity, probability, nudge, roll, flam and accent.';
      }
    });
    S.selectEvent = (track, index) => { S.sel = { track, index }; refreshers.forEach(fn => fn()); };
  }

  // ---- STEP view: pads as steps ------------------------------------------------------
  function buildStepView() {
    const view = el('div', { class: 'view' });

    const bankSeg = segmented(BANKS.split('').map((b, i) => ({ v: i, name: 'BANK ' + b })), () => S.soundBank,
      v => { S.soundBank = v; seq('setBank', { bank: v }); poll(); });
    const resSeg = segmented(NV.map(n => ({ v: n.v, name: n.name })), () => S.stepRes, v => { S.stepRes = v; S.page = 0; poll(); });
    const pageInfo = el('span', { class: 'val', style: 'min-width:150px' });
    const velV = el('span', { class: 'val' });
    const vel = slider(1, 127, 1, () => S.stepVel, v => (S.stepVel = v), v => { S.stepVel = v; velV.textContent = v; });

    const soundPads = el('div', { class: 'pads' });
    const soundNodes = [];
    for (let i = 0; i < 16; i++) {
      const row = 3 - Math.floor(i / 4), col = i % 4;   // MPC layout: pad 1 bottom left
      const p = el('div', { class: 'pad', style: `grid-row:${row + 1};grid-column:${col + 1}` },
        el('span', { class: 'pn' }), el('span', { class: 'pnm' }));
      p.addEventListener('mousedown', e => {
        if (e.button !== 0) return;
        const pp = S.soundBank * 16 + i;
        playPad(p, pp, e, { select: x => { S.sound = x; refreshers.forEach(fn => fn()); } });
      });
      soundNodes.push(p);
      soundPads.append(p);
    }

    const steps = el('div', { class: 'pads steps' });
    const stepNodes = [];
    for (let i = 0; i < 16; i++) {
      const s = el('div', { class: 'step' }, el('div', { class: 'fill' }), el('span', { class: 'lbl' }), el('span', { class: 'mark' }));
      s.addEventListener('mousedown', e => { if (e.button === 0) toggleStep(i, velocityFromEvent(e, s)); });
      s.addEventListener('contextmenu', e => {
        e.preventDefault();
        const hit = stepEvent(i);
        if (hit >= 0) S.selectEvent(curTrackIndex(), hit);
      });
      s.addEventListener('wheel', e => {
        e.preventDefault();
        const hit = stepEvent(i);
        if (hit < 0) return;
        const ev = curTrack().events[hit];
        if (e.ctrlKey) ev[E.nudge] = clamp(ev[E.nudge] + (e.deltaY < 0 ? 1 : -1), -48, 48);
        else ev[E.vel] = clamp(ev[E.vel] + (e.deltaY < 0 ? 4 : -4), 1, 127);
        clearTimeout(s._t);
        refreshers.forEach(fn => fn());
        s._t = setTimeout(() => commitTrack(curTrackIndex()), 250);
      }, { passive: false });
      stepNodes.push(s);
      steps.append(s);
    }

    const stepTick = i => (S.page * 16 + i) * nvTicks(S.stepRes);
    function stepEvent(i) {
      const tr = curTrack();
      if (!tr) return -1;
      const t0 = stepTick(i), t1 = t0 + nvTicks(S.stepRes);
      return tr.events.findIndex(e => e[E.pad] === S.sound && e[0] >= t0 && e[0] < t1);
    }
    function toggleStep(i, velFromClick) {
      const tr = curTrack();
      const t0 = stepTick(i);
      if (t0 >= seqLen()) return;
      const hit = stepEvent(i);
      if (hit >= 0) tr.events.splice(hit, 1);
      else {
        // The fader sets the ceiling; where you click on the step scales it.
        const v = Math.round(S.stepVel * velFromClick / 127);
        tr.events.push(newEvent(t0, S.sound, clamp(v, 1, 127)));
      }
      commitTrack(curTrackIndex());
    }

    view.append(
      el('div', { class: 'row' }, bankSeg, el('span', { class: 'tag' }, 'STEP'), resSeg,
        btn('◀', () => { S.page = Math.max(0, S.page - 1); poll(); }, 'small'), pageInfo,
        btn('▶', () => { S.page = Math.min(pages() - 1, S.page + 1); poll(); }, 'small'),
        el('span', { class: 'tag' }, 'VELOCITY'), vel, velV),
      el('div', { class: 'panel' }, el('h3', {}, 'SOUND · CLICK A PAD TO PICK IT (HEIGHT = VELOCITY)'), soundPads),
      el('div', { class: 'panel' }, el('h3', {}, 'STEPS · CLICK = NOTE ON/OFF · WHEEL = VELOCITY · CTRL+WHEEL = NUDGE · RIGHT-CLICK = EDIT'), steps),
      el('div', { class: 'hint' }, 'Old-school step entry: pick the sound on the top pads, then the 16 pads below are the steps. Notes go to the record track (left). Recording live: REC / OVERDUB and play the sound pads or your MIDI keys.'));

    const pages = () => Math.max(1, Math.ceil(seqLen() / nvTicks(S.stepRes) / 16));

    onRefresh(() => {
      if (!view.classList.contains('show')) return;
      bankSeg.refresh(); resSeg.refresh(); vel.refresh(); velV.textContent = S.stepVel;
      S.page = Math.min(S.page, pages() - 1);
      const st = nvTicks(S.stepRes);
      const first = S.page * 16 * st;
      pageInfo.textContent = `PAGE ${S.page + 1}/${pages()} · BAR ${Math.floor(first / barTicks()) + 1}`;
      const pads = S.prog ? S.prog.pads : [];
      soundNodes.forEach((n, i) => {
        const pp = S.soundBank * 16 + i;
        const pd = pads[pp] || {};
        n.querySelector('.pn').textContent = padLabel(pp);
        n.querySelector('.pnm').textContent = pd.name || '';
        n.classList.toggle('loaded', !!pd.loaded);
        n.classList.toggle('sel', pp === S.sound);
      });
      const t = T();
      const playing = t.running && t.seq === S.curIndex;
      const tr = curTrack();
      stepNodes.forEach((n, i) => {
        const t0 = stepTick(i);
        const out = t0 >= seqLen();
        n.classList.toggle('out', out);
        const hit = out ? -1 : stepEvent(i);
        const ev = hit >= 0 ? tr.events[hit] : null;
        n.classList.toggle('on', !!ev);
        n.querySelector('.fill').style.height = ev ? (ev[E.vel] / 127 * 100) + '%' : '0';
        const beatT = PPQ * 4 / S.cur.den;
        n.classList.toggle('beat', t0 % beatT === 0);
        const inBeat = Math.round((t0 % beatT) / st);
        n.querySelector('.lbl').textContent = inBeat === 0
          ? (Math.floor(t0 / barTicks()) + 1) + '.' + (Math.floor((t0 % barTicks()) / beatT) + 1)
          : '·' + (inBeat + 1);
        const marks = ev ? [(ev[E.prob] < 100 ? ev[E.prob] + '%' : ''), (ev[E.roll] ? 'R' + ev[E.roll] : ''), (ev[E.flam] ? 'F' : ''), (ev[E.accent] ? '>' : '')].join(' ').trim() : '';
        n.querySelector('.mark').textContent = marks;
        n.classList.toggle('play', playing && t.tick >= t0 && t.tick < t0 + st);
      });
    });
    return view;
  }

  // ---- GRID view --------------------------------------------------------------------
  function buildGridView() {
    const view = el('div', { class: 'view' });
    const rowsSeg = segmented([{ v: 'bank', name: 'BANK' }, { v: 'used', name: 'USED' }, { v: 'all', name: 'ALL 64' }], () => S.gridRows, v => { S.gridRows = v; draw(); });
    const resSeg = segmented(NV.map(n => ({ v: n.v, name: n.name })), () => S.stepRes, v => { S.stepRes = v; draw(); });
    const laneSeg = segmented([{ v: 'vel', name: 'VELOCITY' }, { v: 'prob', name: 'PROBABILITY' }, { v: 'nudge', name: 'NUDGE' }], () => S.lane, v => { S.lane = v; draw(); });
    const ghostB = btn('SWING GHOSTS', () => { S.ghost = !S.ghost; draw(); }, 'small cyan', 'Outline where each note really plays after swing / TIMING CORRECT');
    const zoomOut = btn('−', () => { S.gridZoom = Math.max(0.25, S.gridZoom / 1.5); draw(); }, 'small');
    const zoomIn = btn('+', () => { S.gridZoom = Math.min(8, S.gridZoom * 1.5); draw(); }, 'small');
    const wrap = el('div', { class: 'gridwrap' });
    const cv = el('canvas');
    wrap.append(cv);
    const laneWrap = el('div', { class: 'lanewrap' });
    const lcv = el('canvas');
    laneWrap.append(lcv);

    view.append(
      el('div', { class: 'row' }, el('span', { class: 'tag' }, 'ROWS'), rowsSeg, el('span', { class: 'tag' }, 'SNAP'), resSeg,
        el('span', { class: 'tag' }, 'ZOOM'), zoomOut, zoomIn, ghostB, el('span', { class: 'tag' }, 'LANE'), laneSeg),
      wrap, laneWrap,
      el('div', { class: 'hint' }, 'Click = add · click a note = remove · drag = paint · Alt-click = delete · Shift-drag a note = velocity · wheel = velocity · Ctrl+wheel = nudge · right-click = edit · lane: drag to draw values (selected pad row, or all rows)'));

    const GUT = 110, RULER = 18;
    let rows = [];
    let geo = null;

    function rowList() {
      if (S.gridRows === 'all') return Array.from({ length: 64 }, (_, i) => i);
      if (S.gridRows === 'used') {
        const used = new Set();
        S.cur.tracks[curTrackIndex()].events.forEach(e => used.add(e[E.pad]));
        used.add(S.sound);
        return Array.from(used).sort((a, b) => a - b);
      }
      return Array.from({ length: 16 }, (_, i) => S.soundBank * 16 + i);
    }

    function layout() {
      const w = wrap.clientWidth, h = wrap.clientHeight;
      const dpr = window.devicePixelRatio || 1;
      for (const c of [cv, lcv]) {
        const cw = c === cv ? w : laneWrap.clientWidth, ch = c === cv ? h : laneWrap.clientHeight;
        if (c.width !== Math.round(cw * dpr) || c.height !== Math.round(ch * dpr)) { c.width = Math.round(cw * dpr); c.height = Math.round(ch * dpr); }
      }
      rows = rowList();
      const len = seqLen();
      const fit = (w - GUT - 4) / len;
      const tickW = fit * S.gridZoom;
      const rowH = clamp((h - RULER) / Math.max(1, rows.length), 12, 34);
      const maxScroll = Math.max(0, len * tickW - (w - GUT - 4));
      S.gridScroll = clamp(S.gridScroll, 0, maxScroll);
      geo = { w, h, dpr, tickW, rowH, len, scroll: S.gridScroll };
    }
    const xOf = tick => GUT + tick * geo.tickW - geo.scroll;
    const tickAt = x => (x - GUT + geo.scroll) / geo.tickW;

    function draw() {
      if (!view.classList.contains('show') || !S.cur) return;
      rowsSeg.refresh(); resSeg.refresh(); laneSeg.refresh(); ghostB.classList.toggle('on', S.ghost);
      layout();
      const g = cv.getContext('2d');
      g.setTransform(geo.dpr, 0, 0, geo.dpr, 0, 0);
      g.fillStyle = '#05070A'; g.fillRect(0, 0, geo.w, geo.h);
      const bt = barTicks(), beatT = PPQ * 4 / S.cur.den, snap = nvTicks(S.stepRes);
      const tr = S.cur.tracks[curTrackIndex()];
      const pads = S.prog ? S.prog.pads : [];

      // rows
      rows.forEach((p, r) => {
        const y = RULER + r * geo.rowH;
        g.fillStyle = r % 2 ? '#0A0C10' : '#0C0F14';
        if (p === S.sound) g.fillStyle = '#1A1508';
        g.fillRect(GUT, y, geo.w - GUT, geo.rowH);
      });
      // grid lines
      for (let t = 0; t <= geo.len; t += snap) {
        const x = xOf(t);
        if (x < GUT - 1 || x > geo.w) continue;
        g.fillStyle = t % bt === 0 ? '#3A414B' : t % beatT === 0 ? '#20252D' : '#12161B';
        g.fillRect(Math.round(x), RULER, 1, geo.h - RULER);
      }
      // notes
      const rowOf = new Map(rows.map((p, i) => [p, i]));
      tr.events.forEach((e, i) => {
        const r = rowOf.get(e[E.pad]);
        if (r == null) return;
        const y = RULER + r * geo.rowH;
        const x = xOf(e[0]);
        const w = Math.max(4, Math.min(snap * geo.tickW - 2, (e[E.dur] || snap) * geo.tickW - 1));
        if (x + w < GUT || x > geo.w) return;
        const a = 0.35 + 0.65 * e[E.vel] / 127;
        const sel = S.sel && S.sel.track === curTrackIndex() && S.sel.index === i;
        g.fillStyle = sel ? `rgba(255,178,62,${a})` : `rgba(255,61,184,${a})`;
        g.fillRect(x + 1, y + 2, w, geo.rowH - 4);
        if (e[E.accent]) { g.fillStyle = '#fff'; g.fillRect(x + 1, y + 2, w, 2); }
        if (e[E.prob] < 100) { g.fillStyle = '#05070A'; g.fillText && g.fillRect(x + w - 4, y + 3, 3, 3); }
        if (S.ghost) {
          const pt = playedTick(e, tr);
          if (Math.abs(pt - e[0]) > 0.5) {
            g.strokeStyle = 'rgba(43,228,255,.9)';
            g.strokeRect(xOf(pt) + 1.5, y + 2.5, w - 1, geo.rowH - 5);
          }
        }
      });
      // gutter + ruler
      g.fillStyle = '#0E1014'; g.fillRect(0, 0, GUT, geo.h);
      g.fillStyle = '#0E1014'; g.fillRect(GUT, 0, geo.w - GUT, RULER);
      g.font = '10px Roboto Mono, Consolas, monospace';
      g.textBaseline = 'middle';
      rows.forEach((p, r) => {
        const y = RULER + r * geo.rowH + geo.rowH / 2;
        g.fillStyle = p === S.sound ? '#FFB23E' : (pads[p] && pads[p].loaded ? '#DDE3EA' : '#8B939C');
        g.fillText(padLabel(p) + ' ' + ((pads[p] && pads[p].name) || '').slice(0, 10), 6, y);
      });
      for (let b = 0; b * bt < geo.len; b++) {
        const x = xOf(b * bt);
        if (x < GUT - 1 || x > geo.w) continue;
        g.fillStyle = '#8B939C';
        g.fillText(String(b + 1), x + 3, RULER / 2);
      }
      // playhead
      const t = T();
      if (t.running && t.seq === S.curIndex) {
        const x = xOf(t.tick);
        g.fillStyle = '#45E08A'; g.fillRect(Math.round(x), 0, 2, geo.h);
      }
      drawLane();
    }

    function laneValue(e) { return S.lane === 'vel' ? e[E.vel] / 127 : S.lane === 'prob' ? e[E.prob] / 100 : (e[E.nudge] + 48) / 96; }
    function setLaneValue(e, v) {
      if (S.lane === 'vel') e[E.vel] = clamp(Math.round(v * 127), 1, 127);
      else if (S.lane === 'prob') e[E.prob] = clamp(Math.round(v * 100), 0, 100);
      else e[E.nudge] = clamp(Math.round(v * 96 - 48), -48, 48);
    }
    const laneRows = () => (S.gridRows === 'all' || S.gridRows === 'used' ? null : new Set(rows));
    function laneEvents() {
      const tr = S.cur.tracks[curTrackIndex()];
      const only = S.laneAll ? laneRows() : new Set([S.sound]);
      return tr.events.filter(e => !only || only.has(e[E.pad]));
    }
    function drawLane() {
      const w = laneWrap.clientWidth, h = laneWrap.clientHeight;
      const g = lcv.getContext('2d');
      g.setTransform(geo.dpr, 0, 0, geo.dpr, 0, 0);
      g.fillStyle = '#05070A'; g.fillRect(0, 0, w, h);
      g.fillStyle = '#0E1014'; g.fillRect(0, 0, GUT, h);
      g.fillStyle = '#8B939C'; g.font = '10px Roboto Mono, Consolas, monospace';
      g.fillText(S.lane.toUpperCase(), 6, 14);
      g.fillText(S.laneAll ? 'ALL ROWS' : padLabel(S.sound), 6, 30);
      if (S.lane === 'nudge') { g.fillStyle = '#20252D'; g.fillRect(GUT, h / 2, w - GUT, 1); }
      laneEvents().forEach(e => {
        const x = xOf(e[0]);
        if (x < GUT - 2 || x > w) return;
        const v = laneValue(e);
        g.fillStyle = S.lane === 'vel' ? '#FF3DB8' : S.lane === 'prob' ? '#FFB23E' : '#2BE4FF';
        if (S.lane === 'nudge') { const y = h - v * (h - 6) - 3; g.fillRect(x, Math.min(y, h / 2), 4, Math.abs(y - h / 2) + 1); }
        else g.fillRect(x, h - v * (h - 6) - 3, 4, v * (h - 6));
      });
    }

    // ---- mouse on the grid ---------------------------------------------------------
    function hitTest(ev) {
      const r = cv.getBoundingClientRect();
      const x = ev.clientX - r.left, y = ev.clientY - r.top;
      if (x < GUT || y < RULER) return null;
      const row = Math.floor((y - RULER) / geo.rowH);
      if (row < 0 || row >= rows.length) return null;
      const pad = rows[row];
      const tick = tickAt(x);
      const tr = S.cur.tracks[curTrackIndex()];
      const snap = nvTicks(S.stepRes);
      const idx = tr.events.findIndex(e => e[E.pad] === pad && tick >= e[0] - 1 && tick < e[0] + Math.max(snap, 4 / geo.tickW));
      return { pad, tick, idx, snapped: Math.floor(tick / snap) * snap, y };
    }

    let drag = null;
    cv.addEventListener('mousedown', ev => {
      if (ev.button !== 0) return;
      const h = hitTest(ev);
      if (!h) return;
      const tr = S.cur.tracks[curTrackIndex()];
      S.sound = h.pad;
      if (h.idx >= 0 && ev.shiftKey) {
        drag = { mode: 'vel', ev: tr.events[h.idx], y0: ev.clientY, v0: tr.events[h.idx][E.vel] };
      } else if (h.idx >= 0) {
        tr.events.splice(h.idx, 1);
        drag = { mode: 'erase' };
      } else if (!ev.altKey && h.snapped < seqLen()) {
        tr.events.push(newEvent(h.snapped, h.pad, S.stepVel));
        drag = { mode: 'paint', pad: h.pad, done: new Set([h.pad + ':' + h.snapped]) };
      }
      draw();
    });
    cv.addEventListener('contextmenu', ev => {
      ev.preventDefault();
      const h = hitTest(ev);
      if (h && h.idx >= 0) S.selectEvent(curTrackIndex(), h.idx);
    });
    window.addEventListener('mousemove', ev => {
      if (!drag) return;
      const tr = S.cur.tracks[curTrackIndex()];
      if (drag.mode === 'vel') {
        drag.ev[E.vel] = clamp(Math.round(drag.v0 + (drag.y0 - ev.clientY) * 0.8), 1, 127);
      } else {
        const h = hitTest(ev);
        if (!h) return;
        if (drag.mode === 'erase' && h.idx >= 0) tr.events.splice(h.idx, 1);
        if (drag.mode === 'paint' && h.idx < 0 && h.snapped < seqLen()) {
          const key = h.pad + ':' + h.snapped;
          if (!drag.done.has(key)) { drag.done.add(key); tr.events.push(newEvent(h.snapped, h.pad, S.stepVel)); }
        }
      }
      draw();
    });
    window.addEventListener('mouseup', () => {
      if (!drag) return;
      drag = null;
      commitTrack(curTrackIndex());
    });
    cv.addEventListener('wheel', ev => {
      ev.preventDefault();
      const h = hitTest(ev);
      if (h && h.idx >= 0) {
        const e = S.cur.tracks[curTrackIndex()].events[h.idx];
        if (ev.ctrlKey) e[E.nudge] = clamp(e[E.nudge] + (ev.deltaY < 0 ? 1 : -1), -48, 48);
        else e[E.vel] = clamp(e[E.vel] + (ev.deltaY < 0 ? 4 : -4), 1, 127);
        draw();
        clearTimeout(cv._t);
        cv._t = setTimeout(() => commitTrack(curTrackIndex()), 300);
      } else {
        S.gridScroll += ev.deltaY + ev.deltaX;
        draw();
      }
    }, { passive: false });

    // ---- lane drawing -----------------------------------------------------------
    let laneDrag = false;
    function laneAt(ev) {
      const r = lcv.getBoundingClientRect();
      const x = ev.clientX - r.left, y = ev.clientY - r.top;
      const v = clamp(1 - (y - 3) / (r.height - 6), 0, 1);
      const near = laneEvents().filter(e => Math.abs(xOf(e[0]) - x) < 5);
      near.forEach(e => setLaneValue(e, v));
      draw();
    }
    lcv.addEventListener('mousedown', ev => {
      const r = lcv.getBoundingClientRect();
      if (ev.clientX - r.left < GUT) { S.laneAll = !S.laneAll; draw(); return; }
      laneDrag = true; laneAt(ev);
    });
    window.addEventListener('mousemove', ev => { if (laneDrag) laneAt(ev); });
    window.addEventListener('mouseup', () => { if (laneDrag) { laneDrag = false; commitTrack(curTrackIndex()); } });

    new ResizeObserver(() => draw()).observe(wrap);
    onRefresh(draw);
    return view;
  }

  // ---- SONG view ------------------------------------------------------------------------
  function buildSongView() {
    const view = el('div', { class: 'view' });
    const songB = btn('SONG MODE', () => setting({ song: !T().song }), 'big play', 'Play the chain instead of one sequence');
    const loopB = btn('LOOP SONG', () => edit('song', { loop: !S.st.songLoop }), 'small');
    const list = el('div', { class: 'songlist' });
    const total = el('span', { class: 'val', style: 'min-width:160px' });
    const steps = () => (S.st.songSteps || []).map(s => [s[0], s[1]]);
    const save = st => edit('song', { steps: st });

    view.append(
      el('div', { class: 'row' }, songB, loopB, btn('+ ADD CURRENT SEQ', () => save(steps().concat([[S.curIndex, 1]])), 'small'),
        btn('CLEAR SONG', () => save([]), 'small'), total),
      el('div', { class: 'panel' }, el('h3', {}, 'SONG · SEQUENCES IN ORDER · REPEATS'), list),
      el('div', { class: 'hint' }, 'In SONG MODE the chain follows the DAW from bar 1 (or the own clock). Each step plays its sequence REPEATS times.'));

    let lastKey = '';
    onRefresh(() => {
      if (!view.classList.contains('show')) return;
      const t = T();
      songB.classList.toggle('on', t.song);
      loopB.classList.toggle('on', S.st.songLoop);
      const st = steps();
      let bars = 0;
      st.forEach(s => { bars += (S.st.seqs[s[0]] ? S.st.seqs[s[0]].bars : 0) * s[1]; });
      total.textContent = `${st.length} STEPS · ${bars} BARS`;
      const key = JSON.stringify(st) + '|' + S.st.seqs.map(s => s.name).join();
      if (key !== lastKey) {
        lastKey = key;
        list.innerHTML = '';
        st.forEach((s, i) => {
          const sel = el('select', { class: 'field' }, S.st.seqs.map((q, j) => el('option', { value: j }, pad2(j + 1) + ' ' + q.name)));
          sel.value = s[0];
          sel.addEventListener('change', () => { const n = steps(); n[i][0] = Number(sel.value); save(n); });
          const reps = numberField(() => s[1], v => { const n = steps(); n[i][1] = v; save(n); }, 1, 99);
          reps.refresh();
          list.append(el('div', { class: 'songstep', 'data-i': i },
            el('span', { class: 'tag' }, pad2(i + 1)), sel, reps,
            btn('↑', () => { const n = steps(); if (i > 0) { [n[i - 1], n[i]] = [n[i], n[i - 1]]; save(n); } }, 'small'),
            btn('↓', () => { const n = steps(); if (i < n.length - 1) { [n[i + 1], n[i]] = [n[i], n[i + 1]]; save(n); } }, 'small'),
            btn('✕', () => { const n = steps(); n.splice(i, 1); save(n); }, 'small')));
        });
      }
      list.querySelectorAll('.songstep').forEach(n => n.classList.toggle('now', t.song && t.running && Number(n.dataset.i) === t.songStep));
    });
    return view;
  }

  // ---- PERFORM view: next sequence, track mutes, note repeat, 16 levels ----------------
  function buildPerformView() {
    const view = el('div', { class: 'view' });

    const seqGrid = el('div', { class: 'seqgrid' });
    const seqNodes = [];
    for (let i = 0; i < 64; i++) {
      const b = el('div', { class: 'seqbtn', onclick: () => edit('selectSeq', { seq: i }) }, el('div', { class: 'sn' }, pad2(i + 1)), el('div', { class: 'nm' }));
      seqNodes.push(b);
      seqGrid.append(b);
    }

    const muteGrid = el('div', { class: 'mutegrid' });
    const muteNodes = [];
    for (let i = 0; i < 16; i++) {
      const b = el('button', { class: 'mutebtn', type: 'button' });
      b.addEventListener('mousedown', e => {
        if (e.button === 2 || e.shiftKey) seq('solo', { track: i, on: !((T().soloMask >> i) & 1) }).then(() => poll());
        else seq('mute', { track: i, on: !((T().muteMask >> i) & 1) }).then(() => poll());
      });
      b.addEventListener('contextmenu', e => e.preventDefault());
      muteNodes.push(b);
      muteGrid.append(b);
    }

    const repeatB = btn('NOTE REPEAT', () => { repeatOn = !repeatOn; if (!repeatOn) seq('repeat', { pads: [] }); poll(); }, 'big cyan', 'Hold pads: they repeat on the grid, with the record track\'s swing');
    const repeatSeg = segmented(NV.map(n => ({ v: n.v, name: n.name })), () => T().repeatValue, v => setting({ repeatValue: v }), 'cyan');
    const levelsB = btn('16 LEVELS', () => setting({ levelsOn: !T().levelsOn, levelsSource: S.sound }), 'big', 'The 16 pads play the selected sound at 16 levels');
    const levelsSeg = segmented(LEVELS.map((n, i) => ({ v: i, name: n })), () => T().levelsType, v => setting({ levelsType: v }));
    const srcInfo = el('span', { class: 'val', style: 'min-width:170px' });
    const bankSeg = segmented(BANKS.split('').map((b, i) => ({ v: i, name: 'BANK ' + b })), () => S.soundBank,
      v => { S.soundBank = v; seq('setBank', { bank: v }); poll(); });

    const pads = el('div', { class: 'pads' });
    const padNodes = [];
    for (let i = 0; i < 16; i++) {
      const row = 3 - Math.floor(i / 4), col = i % 4;
      const p = el('div', { class: 'pad', style: `grid-row:${row + 1};grid-column:${col + 1};min-height:62px` },
        el('span', { class: 'pn' }), el('span', { class: 'pnm' }));
      p.addEventListener('mousedown', e => {
        if (e.button !== 0) return;
        playPad(p, S.soundBank * 16 + i, e, T().levelsOn ? null : { select: x => { S.sound = x; } });
      });
      padNodes.push(p);
      pads.append(p);
    }

    view.append(el('div', { class: 'perf' },
      el('div', { class: 'perfcol' },
        el('div', { class: 'panel' }, el('h3', {}, 'NEXT SEQUENCE · CLICK WHILE PLAYING: SWITCHES AT THE END OF THE PASS'), seqGrid),
        el('div', { class: 'panel' }, el('h3', {}, 'TRACK MUTE · RIGHT-CLICK / SHIFT = SOLO'), muteGrid)),
      el('div', { class: 'perfcol' },
        el('div', { class: 'panel' }, el('h3', {}, 'PADS · HEIGHT = VELOCITY'),
          el('div', { class: 'row' }, bankSeg),
          el('div', { class: 'row' }, repeatB, repeatSeg),
          el('div', { class: 'row' }, levelsB, levelsSeg),
          el('div', { class: 'row' }, srcInfo),
          pads))));

    onRefresh(() => {
      if (!view.classList.contains('show')) return;
      const t = T();
      seqNodes.forEach((b, i) => {
        const s = S.st.seqs[i];
        b.querySelector('.nm').textContent = s.count ? s.name : '';
        b.className = 'seqbtn ' + (s.count ? 'used' : 'empty') + (t.seq === i && t.running ? ' cur' : '')
          + (t.requested === i && (t.seq !== i || !t.running) ? (t.running ? ' next' : ' cur') : '');
      });
      muteNodes.forEach((b, i) => {
        const tr = S.cur.tracks[i];
        b.textContent = pad2(i + 1) + ' ' + tr.name;
        b.classList.toggle('muted', !!((t.muteMask >> i) & 1));
        b.classList.toggle('soloed', !!((t.soloMask >> i) & 1));
        b.classList.toggle('empty', !tr.count);
      });
      repeatB.classList.toggle('on', repeatOn);
      repeatSeg.refresh(); levelsSeg.refresh(); bankSeg.refresh();
      levelsB.classList.toggle('on', t.levelsOn);
      const pp = S.prog ? S.prog.pads : [];
      srcInfo.textContent = t.levelsOn ? 'SOURCE ' + padLabel(t.levelsSource) + ' ' + ((pp[t.levelsSource] || {}).name || '') : 'SOURCE = SELECTED SOUND';
      padNodes.forEach((n, i) => {
        const p = S.soundBank * 16 + i;
        n.querySelector('.pn').textContent = t.levelsOn ? 'LEVEL ' + (i + 1) : padLabel(p);
        n.querySelector('.pnm').textContent = t.levelsOn ? levelText(t.levelsType, i) : ((pp[p] || {}).name || '');
        n.classList.toggle('loaded', !!(pp[p] || {}).loaded);
        n.classList.toggle('sel', !t.levelsOn && p === S.sound);
      });
    });
    return view;
  }

  function levelText(type, i) {
    if (type === 0) return 'VEL ' + Math.round((i + 1) * 127 / 16);
    if (type === 1) return ((i - 8) * 1.5 >= 0 ? '+' : '') + ((i - 8) * 1.5).toFixed(1) + ' ST';
    if (type === 2) return 'DECAY ×' + (0.1 * Math.pow(25, i / 15)).toFixed(2);
    return Math.round(250 * Math.pow(72, i / 15)) + ' HZ';
  }

  // ===========================================================================
  //  SWING / TIMING CORRECT window
  // ===========================================================================
  function buildSwingPage(root) {
    const g = () => S.groove || {};
    const setG = obj => invoke('setGrooveState', obj).then(r => { if (r) S.groove = r; poll(); });

    const big = el('div', { class: 'lcd', style: 'font-size:26px;height:46px;min-width:200px' });
    const swing = slider(50, 75, 0.5, () => T().swing, v => setting({ swing: v }), v => (big.innerHTML = `<small>SWING</small>${v.toFixed(1)}%`));
    swing.style.width = '260px';
    const classic = el('div', { class: 'seg' }, CLASSIC.map(c => btn(String(c), () => setting({ swing: c }), 'small')));
    const gridSeg = segmented([{ v: 0, name: '8THS' }, { v: 1, name: '16THS' }, { v: 2, name: '32NDS' }], () => g().grid, v => setG({ grid: v }), 'cyan');
    const stepsSeg = segmented([{ v: 0, name: 'FREE' }, { v: 1, name: 'WHOLE %' }, { v: 2, name: 'CLASSIC' }], () => g().steps, v => setG({ steps: v }));
    const ppqB = btn('96 PPQ', () => setG({ ppq96: !g().ppq96 }), 'small', 'Snap note times to the machines\' 96 ticks per beat');
    const liveB = btn('LIVE', () => setG({ live: !g().live }), 'small', 'Swing what you play while the DAW is stopped');
    const earlySeg = segmented([{ v: 0, name: 'OFF' }, { v: 1, name: 'ON' }, { v: 2, name: 'CENTRED' }], () => g().early, v => setG({ early: v }));
    const accV = el('span', { class: 'val' });
    const acc = slider(-30, 30, 1, () => g().accent, v => setG({ accent: v }), v => (accV.textContent = v + '%'));
    const agr = btn('⇩ .AGR GROOVE', null, 'small drag', 'Drag onto Live\'s Groove Pool');
    dragSource(agr, () => invoke('dragToDaw', 'groove', 0));

    const trackSel = el('select', { class: 'field' });
    trackSel.addEventListener('change', () => edit('selectTrack', { track: Number(trackSel.value) }));
    const tr = () => curTrack();
    const tc = () => tr().tc;
    const setTc = obj => edit('trackProps', { track: curTrackIndex(), tc: Object.assign({}, tc(), obj) });
    const modeSeg = segmented([{ v: 1, name: 'FOLLOW GROOVE' }, { v: 0, name: 'OWN TIMING CORRECT' }], () => (tc().follow ? 1 : 0), v => setTc({ follow: v === 1 }));
    const nvSeg = segmented(NV_ALL.map(n => ({ v: n.v, name: n.name })), () => tc().noteValue, v => setTc({ noteValue: v, follow: false }));
    const mk = (min, max, step, key, fmt) => {
      const v = el('span', { class: 'val' });
      const s = slider(min, max, step, () => tc()[key], x => setTc({ [key]: x, follow: false }), x => (v.textContent = fmt(x)));
      s.refreshVal = () => (v.textContent = fmt(tc()[key]));
      return [s, v];
    };
    const [tSwing, tSwingV] = mk(50, 75, 1, 'swing', x => x + '%');
    const [shift, shiftV] = mk(-24, 24, 1, 'shift', x => (x < 0 ? x + ' EARLY' : x > 0 ? '+' + x + ' LATE' : '0'));
    const [strength, strengthV] = mk(0, 100, 1, 'strength', x => x + '%');
    const [win, winV] = mk(0, 100, 1, 'window', x => x + '%');
    const hTv = el('span', { class: 'val' });
    const hT = slider(0, 24, 1, () => tr().humanTime, v => edit('trackProps', { track: curTrackIndex(), humanTime: v }), v => (hTv.textContent = '±' + v));
    const hVv = el('span', { class: 'val' });
    const hV = slider(0, 50, 1, () => tr().humanVel, v => edit('trackProps', { track: curTrackIndex(), humanVel: v }), v => (hVv.textContent = '±' + v + '%'));

    const viz = el('div', { class: 'swingviz' });
    const vcv = el('canvas');
    viz.append(vcv);

    root.append(el('div', { class: 'app' },
      el('div', { class: 'bar' }, big, swing, classic,
        el('div', { class: 'spacer' }),
        btn('SEQUENCE', () => invoke('openWindow', 'seq'), 'small cyan'),
        btn('PROGRAM', () => invoke('openWindow', 'program'), 'small cyan')),
      el('div', { class: 'view show', style: 'overflow:auto' },
        el('div', { class: 'panel' },
          el('h3', {}, 'GROOVE · DAW MIDI AND EVERY TRACK ON FOLLOW GROOVE'),
          el('div', { class: 'row' }, el('label', {}, 'GRID'), gridSeg, el('label', {}, 'STEPS'), stepsSeg, ppqB, liveB),
          el('div', { class: 'row' }, el('label', {}, 'EARLY'), earlySeg, el('label', {}, 'ACCENT'), acc, accV),
          el('div', { class: 'row' }, el('label', {}, 'PAD LAYOUT'),
            btn('CLASSIC', () => invoke('applyGrooveLayout', 0).then(() => toast('Classic: every pad swings')), 'small'),
            btn('HATS ONLY', () => invoke('applyGrooveLayout', 1).then(() => toast('Hats only swing')), 'small'),
            btn('LAID BACK', () => invoke('applyGrooveLayout', 2).then(() => toast('Hats swing, snares lay back')), 'small'),
            el('span', { class: 'hint' }, 'applies to the active bank · per-pad swing / nudge: PAD EDIT on the main panel'), agr)),
        el('div', { class: 'panel' },
          el('h3', {}, 'TIMING CORRECT · PER TRACK OF THE CURRENT SEQUENCE'),
          el('div', { class: 'row' }, el('label', {}, 'TRACK'), trackSel, modeSeg),
          el('div', { class: 'row' }, el('label', {}, 'NOTE VALUE'), nvSeg),
          el('div', { class: 'row' }, el('label', {}, 'SWING'), tSwing, tSwingV, el('label', {}, 'SHIFT TIMING'), shift, shiftV),
          el('div', { class: 'row' }, el('label', {}, 'STRENGTH'), strength, strengthV, el('label', {}, 'WINDOW'), win, winV),
          el('div', { class: 'row' }, el('label', {}, 'HUMAN TIME'), hT, hTv, el('label', {}, 'HUMAN VEL'), hV, hVv),
          el('div', { class: 'row' },
            btn('APPLY TO TRACK', () => edit('applyTiming', { track: curTrackIndex() }), 'small', 'Write the timing into the notes (undoable)'),
            btn('APPLY TO ALL TRACKS', () => edit('applyTiming', { allTracks: true }), 'small'),
            btn('COPY TO ALL TRACKS', copyAll, 'small', 'Same TIMING CORRECT on all 16 tracks'),
            btn('UNDO', () => edit('undo'), 'small')),
          el('div', { class: 'hint' }, 'Notes stay where they were played; TIMING CORRECT moves them as they play, so any change can be taken back. Swing only applies to 1/8 and 1/16, as on the MPC60 / MPC3000. WINDOW: how far from the grid a note may be and still get corrected. SHIFT TIMING moves the whole track early or late.')),
        el('div', { class: 'panel' }, el('h3', {}, 'WHERE THE NOTES PLAY · GRID (GREY) · SWUNG (CYAN) · THIS TRACK, BAR 1 (PINK)'), viz))));

    async function copyAll() {
      for (let i = 0; i < 16; i++)
        if (i !== curTrackIndex()) await seq('trackProps', { seq: S.curIndex, track: i, tc: Object.assign({}, tc()) });
      poll(true);
      toast('TIMING CORRECT copied to all tracks');
    }

    function drawViz() {
      const w = viz.clientWidth, h = viz.clientHeight, dpr = window.devicePixelRatio || 1;
      if (vcv.width !== Math.round(w * dpr)) { vcv.width = Math.round(w * dpr); vcv.height = Math.round(h * dpr); }
      const c = vcv.getContext('2d');
      c.setTransform(dpr, 0, 0, dpr, 0, 0);
      c.fillStyle = '#05070A'; c.fillRect(0, 0, w, h);
      const span = barTicks();
      const x = t => 10 + t / span * (w - 20);
      const t = tr(), q = tc();
      const step = q.follow ? [48, 24, 12][g().grid != null ? g().grid : 1] : nvTicks(q.noteValue || 3);
      for (let k = 0; k * step <= span; k++) {
        c.fillStyle = k % (PPQ / step * 4 / S.cur.den * 1) === 0 ? '#3A414B' : '#1A1F26';
        c.fillRect(x(k * step), 10, 1, h - 20);
        const fake = [k * step, 0, 100, 0, 100, 0, 0, 0, 0, -1, 0];
        const pt = playedTick(fake, t);
        c.fillStyle = '#2BE4FF';
        c.fillRect(x(pt) - 2, 18, 4, 26);
      }
      t.events.filter(e => e[0] < span).forEach(e => {
        const pt = playedTick(e, t);
        c.fillStyle = 'rgba(255,61,184,.85)';
        c.fillRect(x(pt) - 2, 56 + (e[E.pad] % 16) * ((h - 70) / 16), 4, Math.max(3, (h - 70) / 16 - 1));
        c.fillStyle = '#5A616B';
        c.fillRect(x(e[0]), 56 + (e[E.pad] % 16) * ((h - 70) / 16), 1, Math.max(3, (h - 70) / 16 - 1));
      });
      c.fillStyle = '#8B939C'; c.font = '10px Roboto Mono, Consolas, monospace';
      c.fillText('GRID ' + (q.follow ? ['1/8', '1/16', '1/32'][g().grid != null ? g().grid : 1] + ' · GROOVE ' + (T().swing || 50).toFixed(1) + '%' : NV_ALL.find(n => n.v === q.noteValue).name + ' · ' + q.swing + '%'), 12, 12);
    }

    onRefresh(() => {
      const t = T();
      if (!editing(swing)) big.innerHTML = `<small>SWING</small>${(t.swing || 50).toFixed(1)}%`;
      swing.refresh();
      Array.from(classic.children).forEach(b => b.classList.toggle('on', Math.abs(Number(b.textContent) - t.swing) < 0.25));
      gridSeg.refresh(); stepsSeg.refresh(); earlySeg.refresh();
      ppqB.classList.toggle('on', !!g().ppq96); liveB.classList.toggle('on', !!g().live);
      acc.refresh(); accV.textContent = (g().accent || 0) + '%';
      if (!editing(trackSel)) {
        trackSel.innerHTML = '';
        S.cur.tracks.forEach((x, i) => trackSel.append(el('option', { value: i }, pad2(i + 1) + ' ' + x.name + (x.count ? ' · ' + x.count : ''))));
        trackSel.value = curTrackIndex();
      }
      modeSeg.refresh(); nvSeg.refresh();
      [tSwing, shift, strength, win].forEach(s => { s.refresh(); s.refreshVal(); });
      hT.refresh(); hTv.textContent = '±' + tr().humanTime;
      hV.refresh(); hVv.textContent = '±' + tr().humanVel + '%';
      drawViz();
    });
    invoke('getGrooveState').then(r => { if (r) S.groove = r; });
    setInterval(() => invoke('getGrooveState').then(r => { if (r) S.groove = r; }), 1000);
    new ResizeObserver(drawViz).observe(viz);

    // An Ableton groove (.agr) sets SWING + grid; with a track picked its own
    // TIMING CORRECT follows too.
    dropTarget(document.body, /\.agr$/i, async f => {
      await importLiveFile(f, { track: curTrackIndex() });
      invoke('getGrooveState').then(r => { if (r) S.groove = r; });
    });
  }

  // ===========================================================================
  //  PROGRAM window
  // ===========================================================================
  function buildProgramPage(root) {
    const view = () => (S.progView >= 0 ? S.progView : T().program);
    const tabs = el('div', { class: 'seg' });
    const tabNodes = [0, 1, 2, 3].map(p => {
      const b = btn('P' + (p + 1), () => { S.progView = p; poll(); }, 'small');
      tabs.append(b);
      return b;
    });
    const nameF = textField(() => (S.prog ? S.prog.name : ''), v => seq('programName', { program: view(), name: v }).then(() => poll(true)));
    nameF.maxLength = 48;
    const activeB = btn('MAKE ACTIVE', () => seq('setProgram', { program: view() }).then(() => poll()), 'small play', 'The pads and DAW MIDI play the active program');
    const assignB = btn('USE ON RECORD TRACK', () => seq('setProgram', { program: view(), assignTrack: true, seq: S.curIndex }).then(() => poll(true)), 'small', 'The record track plays this program; its notes stay');
    const copyTo = el('select', { class: 'field' }, el('option', { value: '' }, 'COPY TO…'), [0, 1, 2, 3].map(p => el('option', { value: p }, 'P' + (p + 1))));
    copyTo.addEventListener('change', () => { if (copyTo.value !== '') seq('copyProgram', { from: view(), to: Number(copyTo.value) }).then(() => poll(true)); copyTo.value = ''; });

    const banks = el('div', { class: 'proggrid' });
    const padNodes = [];
    for (let b = 0; b < 4; b++) {
      const box = el('div', { class: 'bankbox' }, el('h4', {}, 'BANK ' + BANKS[b]));
      const grid = el('div', { class: 'pads' });
      for (let i = 0; i < 16; i++) {
        const pp = b * 16 + i;
        const row = 3 - Math.floor(i / 4), col = i % 4;
        const p = el('div', { class: 'pad', style: `grid-row:${row + 1};grid-column:${col + 1}` },
          el('span', { class: 'pn' }, padLabel(pp)), el('span', { class: 'pnm' }));
        p.addEventListener('mousedown', e => {
          if (e.button !== 0) return;
          S.progSel = pp;
          if (view() === T().program) playPad(p, pp, e);
          poll();
        });
        dropTarget(p, /\.(wav|aiff?|flac|ogg|adg|adv|alc|als)$/i, async (f, k) => {
          if (LIVE_RE.test(f.name)) {
            await importLiveFile(f, { program: view(), pad: pp, target: 'kit' });
            return;
          }
          const target = clamp(pp + k, 0, 63);
          const r = await seq('dropSample', { program: view(), pad: target, name: f.name, base64: await readBase64(f) });
          if (r && r.ok === false) toast(r.error || 'Could not import', true);
          else toast(f.name + ' → ' + padLabel(target));
          setTimeout(() => poll(), 400);
        });
        padNodes.push(p);
        grid.append(p);
      }
      box.append(grid);
      banks.append(box);
    }

    // ---- selected pad -------------------------------------------------------------
    const sel = () => (S.prog && S.prog.pads[S.progSel]) || {};
    const padTitle = el('div', { class: 'lcd', style: 'width:100%' });
    const padName = textField(() => sel().name || '', v => padProp({ name: v }));
    const choke = el('select', { class: 'field' }, el('option', { value: 0 }, 'OFF'),
      Array.from({ length: 16 }, (_, i) => el('option', { value: i + 1 }, 'GROUP ' + (i + 1))));
    choke.addEventListener('change', () => padProp({ choke: Number(choke.value) }));
    const out = el('select', { class: 'field' });
    out.addEventListener('change', () => padProp({ output: Number(out.value) }));
    const tuneV = el('span', { class: 'val' });
    const tune = slider(-24, 24, 0.5, () => sel().tune || 0, v => padProp({ tune: v }), v => (tuneV.textContent = v + ' st'));
    const gainV = el('span', { class: 'val' });
    const gain = slider(-24, 6, 0.5, () => sel().gain || 0, v => padProp({ gain: v }), v => (gainV.textContent = v + ' dB'));
    const wav = btn('⇩ PAD .WAV', null, 'small drag', 'Drag the pad into the DAW as a WAV (active program)');
    dragSource(wav, () => (view() === T().program ? invoke('dragToDaw', 'programPad', S.progSel) : Promise.resolve({ ok: false, error: 'Make this program active first' })));
    function padProp(obj) { return seq('padProps', Object.assign({ program: view(), pad: S.progSel }, obj)).then(() => poll()); }

    const levelsB = btn('16 LEVELS', () => setting({ levelsOn: !T().levelsOn, levelsSource: S.progSel }), 'small');
    const levelsSeg = segmented(LEVELS.map((n, i) => ({ v: i, name: n })), () => T().levelsType, v => setting({ levelsType: v }));

    const side = el('div', { class: 'side right', style: 'width:300px' },
      el('div', { class: 'panel' }, el('h3', {}, 'PAD'), padTitle,
        el('div', { class: 'row' }, padName),
        el('div', { class: 'row' }, btn('LOAD SAMPLE…', () => invoke('chooseSample', view(), S.progSel), 'small'), wav),
        el('div', { class: 'row' }, el('label', {}, 'MUTE GROUP'), choke),
        el('div', { class: 'row' }, el('label', {}, 'OUTPUT'), out),
        el('div', { class: 'row' }, el('label', {}, 'TUNE'), tune, tuneV),
        el('div', { class: 'row' }, el('label', {}, 'LEVEL'), gain, gainV),
        el('div', { class: 'hint' }, 'MUTE GROUP: pads in one group cut each other off (open / closed hat). OUTPUT: OUT 2–9 play once the DAW uses them (Ableton: on an audio track set Audio From to the MPC 3060 track, then pick Out 2 … 9). A separate output carries the pad itself, without the master drive / DAC / NAM / limiter.')),
      el('div', { class: 'panel' }, el('h3', {}, '16 LEVELS'),
        el('div', { class: 'row' }, levelsB, btn('SOURCE = THIS PAD', () => setting({ levelsSource: S.progSel }), 'small')),
        el('div', { class: 'row' }, levelsSeg),
        el('div', { class: 'hint' }, 'With 16 LEVELS on, the 16 pads (and MIDI 36–51) play the source pad at 16 velocities, tunings, decays or filter settings. Recorded notes keep their level.')));

    root.append(el('div', { class: 'app' },
      el('div', { class: 'bar' }, el('span', { class: 'tag' }, 'PROGRAM'), tabs, nameF, activeB, assignB, copyTo,
        btn('CLEAR', () => { if (confirm('Clear every pad of this program?')) seq('clearProgram', { program: view() }).then(() => poll(true)); }, 'small'),
        btn('SAVE', () => seq('saveProgram', { program: view() }).then(r => toast(r.ok ? 'Saved ' + r.path : r.error, !r.ok)), 'small'),
        btn('LOAD…', () => invoke('loadProgram', view()), 'small'),
        btn('FOLDER', () => seq('revealFolder', { folder: 'Programs' }), 'small'),
        el('div', { class: 'spacer' }),
        btn('SEQUENCE', () => invoke('openWindow', 'seq'), 'small cyan'),
        btn('SWING', () => invoke('openWindow', 'swing'), 'small cyan'),
        btn('LIBRARY', () => invoke('openWindow', 'library'), 'small cyan'),
        btn('S-9 ENGINE', () => invoke('openWindow', 's9'), 'small cyan')),
      el('div', { class: 'main' },
        el('div', { class: 'center' }, el('div', { class: 'view show' },
          el('div', { class: 'hint' }, 'A program is a kit of 64 pads. Sequence tracks pick a program, so the same notes can play another kit. Click a pad to select (and play it, on the active program); drop audio files on a pad to load them.'),
          banks)),
        side)));

    let flash = [];
    onRefresh(() => {
      const t = T();
      const p = view();
      tabNodes.forEach((b, i) => { b.classList.toggle('on', i === p); b.textContent = 'P' + (i + 1) + (i === t.program ? ' ●' : ''); });
      nameF.refresh();
      activeB.classList.toggle('on', p === t.program);
      if (!S.prog) return;
      S.prog.pads.forEach((pd, i) => {
        const n = padNodes[i];
        n.querySelector('.pnm').textContent = pd.name;
        n.classList.toggle('loaded', pd.loaded);
        n.classList.toggle('missing', pd.missing);
        n.classList.toggle('sel', i === S.progSel);
        if (flash[i] != null && pd.hits !== flash[i]) { n.classList.add('flash'); setTimeout(() => n.classList.remove('flash'), 120); }
        flash[i] = pd.hits;
      });
      const pd = sel();
      padTitle.innerHTML = `${padLabel(S.progSel)} <small>${pd.loaded ? 'SAMPLE' : pd.missing ? 'MISSING' : 'FACTORY VOICE'}</small>`;
      padName.refresh();
      if (!editing(choke)) choke.value = pd.choke || 0;
      if (!editing(out)) {
        out.innerHTML = '';
        out.append(el('option', { value: 0 }, 'MAIN'));
        (S.prog.outsEnabled || []).forEach((on, i) => out.append(el('option', { value: i + 1 }, 'OUT ' + (i + 2) + (on ? '' : ' (off in DAW)'))));
        out.value = pd.output || 0;
      }
      tune.refresh(); tuneV.textContent = (pd.tune || 0) + ' st';
      gain.refresh(); gainV.textContent = (pd.gain || 0) + ' dB';
      levelsB.classList.toggle('on', t.levelsOn); levelsSeg.refresh();
    });
  }

  // ===========================================================================
  //  ANVIL page: Anvil's sound controls on the pads (dsp/AnvilStrip.h)
  // ===========================================================================
  const ANVIL_GROUPS = [
    { name: 'PITCH', color: 'var(--pink)', keys: [['drop', 'DROP', 'Where the hit starts, in semitones from the pad\'s pitch. Up for a kick or tom that falls into place'], ['dropMs', 'TIME', 'How long the pitch takes to land']] },
    { name: 'BODY + NOISE', color: 'var(--violet)', keys: [['blend', 'BLEND', 'From the pad\'s own sound to noise'], ['noise', 'NOISE', 'How much noise BLEND brings in. It needs BLEND above 0']] },
    { name: 'FILTER + STEEL', color: 'var(--cyan)', keys: [['cutoff', 'CUTOFF', 'The filter, and the pitch the steel rings at'], ['reso', 'RESO', 'Resonance, and how much the steel rings'], ['mode', 'FILTER']] },
    { name: 'DRIVE + FOLD', color: 'var(--amber)', keys: [['drive', 'DRIVE', 'Saturation. It also brings in the wavefolder'], ['driveMix', 'MIX', 'Clean to driven'], ['oversample', 'OVERSAMPLE', 'OFF is Anvil\'s own sound. 2x and 4x take the harshness out of high drive and use more CPU']] },
    { name: 'TRANSIENT', color: 'var(--green)', keys: [['attack', 'ATTACK', 'More or less snap'], ['sustain', 'SUSTAIN', 'More or less body']] },
    { name: 'VELOCITY TO…', color: 'var(--blue)', keys: [['velPitch', 'PITCH', 'Harder hits start and land higher (or lower)'], ['velDecay', 'DECAY', 'Harder hits ring longer (or shorter)'], ['velCutoff', 'CUTOFF', 'Harder hits are brighter (or darker)'], ['velDrive', 'DRIVE', 'Harder hits drive more (or less)'], ['velSnap', 'SNAP', 'Harder hits snap more (or less)']] },
  ];

  function anvilText(spec, v) {
    if (spec.unit === 'Hz') return v >= 1000 ? (v / 1000).toFixed(v >= 10000 ? 1 : 2) + ' kHz' : Math.round(v) + ' Hz';
    const digits = spec.unit === '%' ? 0 : v !== 0 && Math.abs(v) < 10 ? 1 : 0;
    const s = Number(v).toFixed(digits);
    return (spec.min < 0 && Number(s) > 0 ? '+' : '') + (Number(s) === 0 ? '0' : s) + ' ' + spec.unit;
  }

  /* A knob: drag up / down (Shift: finer), wheel, double-click for the default,
     click the number to type one. */
  function knob(spec, label, color, title, get, set) {
    const NS = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(NS, 'svg');
    svg.setAttribute('viewBox', '0 0 64 64');
    const path = (cls, d) => { const p = document.createElementNS(NS, 'path'); p.setAttribute('class', cls); if (d) p.setAttribute('d', d); svg.append(p); return p; };
    const pt = (p, r) => { const a = (-135 + 270 * p) * Math.PI / 180; return (32 + r * Math.sin(a)).toFixed(2) + ' ' + (32 - r * Math.cos(a)).toFixed(2); };
    const arc = (a, b) => 'M' + pt(a, 27) + ' A27 27 0 ' + (Math.abs(b - a) > 2 / 3 ? 1 : 0) + ' 1 ' + pt(b, 27);
    path('ktrack', arc(0, 1));
    const ring = path('kring');
    const cap = document.createElementNS(NS, 'circle');
    cap.setAttribute('class', 'kcap'); cap.setAttribute('cx', 32); cap.setAttribute('cy', 32); cap.setAttribute('r', 20);
    svg.append(cap);
    const line = path('kline');
    const val = el('div', { class: 'kval', title: 'Click to type a value' });
    const node = el('div', { class: 'knob', title: title || '', style: '--k:' + color, 'data-id': spec.id }, svg, val, el('div', { class: 'kname' }, label));

    const range = spec.max - spec.min;
    const toP = v => Math.pow(clamp((v - spec.min) / range, 0, 1), spec.skew);
    const toV = p => spec.min + range * Math.pow(clamp(p, 0, 1), 1 / spec.skew);
    const zero = spec.min < 0 ? toP(0) : 0;
    let shown = null;
    const paint = v => {
      if (v === shown) return;
      shown = v;
      const p = toP(v);
      const a = Math.min(p, zero), b = Math.max(p, zero);
      ring.setAttribute('d', b - a > 0.002 ? arc(a, b) : '');
      line.setAttribute('d', 'M' + pt(p, 8) + ' L' + pt(p, 18));
      val.textContent = anvilText(spec, v);
    };
    const put = v => { v = clamp(v, spec.min, spec.max); if (Math.abs(v) < range * 1e-4 && spec.min < 0) v = 0; paint(v); set(v); };

    node.dragging = false;
    svg.addEventListener('pointerdown', e => {
      if (e.button !== 0) return;
      e.preventDefault();
      svg.setPointerCapture(e.pointerId);
      node.dragging = true;
      let y = e.clientY, p = toP(get());
      const move = ev => { p = clamp(p + (y - ev.clientY) / (ev.shiftKey ? 900 : 180), 0, 1); y = ev.clientY; put(toV(p)); };
      const up = () => { node.dragging = false; svg.removeEventListener('pointermove', move); svg.removeEventListener('pointerup', up); svg.removeEventListener('pointercancel', up); };
      svg.addEventListener('pointermove', move);
      svg.addEventListener('pointerup', up);
      svg.addEventListener('pointercancel', up);
    });
    svg.addEventListener('dblclick', () => put(spec.def));
    svg.addEventListener('wheel', e => { e.preventDefault(); put(toV(toP(get()) + (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 0.004 : 0.02))); }, { passive: false });
    val.addEventListener('click', () => {
      const f = el('input', { class: 'field kedit', type: 'text' });
      f.value = String(Math.round(get() * 100) / 100);
      let done = false;
      const close = keep => {
        if (done) return;
        done = true;
        const typed = f.value.trim().toLowerCase().replace(',', '.');
        const v = parseFloat(typed) * (spec.unit === 'Hz' && /\d\s*k/.test(typed) ? 1000 : 1);
        f.replaceWith(val);
        if (keep && !isNaN(v)) put(v);
      };
      f.addEventListener('keydown', e => { e.stopPropagation(); if (e.key === 'Enter') close(true); if (e.key === 'Escape') close(false); });
      f.addEventListener('blur', () => close(true));
      val.replaceWith(f);
      f.focus();
      f.select();
    });
    node.refresh = () => { if (!node.dragging) paint(get()); };
    return node;
  }

  function buildAnvilPage(root) {
    const A = { pad: 0, bank: 0, st: null, clip: null, controls: [] };
    const program = () => T().program || 0;
    const bankPads = () => Array.from({ length: 16 }, (_, i) => A.bank * 16 + i);

    // Changes go out one request at a time, the newest values of each knob together.
    let waiting = null, sending = false, edits = 0;
    async function flush() {
      if (sending) return;
      sending = true;
      while (waiting) {
        const w = waiting;
        waiting = null;
        await seq('anvilSet', w);
      }
      sending = false;
    }
    function send(values) {
      edits++;
      const same = waiting && waiting.pad === A.pad && waiting.program === program();
      waiting = Object.assign(same ? waiting : { program: program(), pad: A.pad }, values);
      return flush();
    }
    function change(id, v) {
      if (!A.st) return;
      A.st.values[id] = v;
      const first = !A.st.on;      // turning a knob on a pad that is off switches it on
      A.st.on = true;
      send(first ? { on: true, [id]: v } : { [id]: v });
      paint();
    }
    async function command(args) {
      while (waiting || sending) await new Promise(r => setTimeout(r, 10));
      edits++;
      const st = await seq('anvilSet', Object.assign({ program: program(), pad: A.pad }, args));
      if (st && st.values) { A.st = st; paint(); }
      return poll();
    }
    let loading = false;
    async function load() {
      if (loading || waiting || sending) return;
      loading = true;
      const at = edits;
      const pad = A.pad;
      const st = await seq('anvil', { program: program(), pad });
      loading = false;
      // An answer from before a change (or for another pad) is thrown away.
      if (st && st.values && at === edits && pad === A.pad) { A.st = st; paint(); }
    }
    function select(pp) {
      if (pp === A.pad) return;
      A.pad = pp;
      edits++;
      load();
      poll();
    }

    // ---- pads -------------------------------------------------------------------
    const banks = segmented([0, 1, 2, 3].map(b => ({ v: b, name: 'BANK ' + BANKS[b] })), () => A.bank,
      b => { A.bank = b; document.body.dataset.bank = String(b); select(b * 16 + A.pad % 16); poll(); });
    const grid = el('div', { class: 'pads' });
    const padNodes = Array.from({ length: 16 }, (_, i) => {
      const p = el('div', { class: 'pad', style: `grid-row:${4 - Math.floor(i / 4)};grid-column:${i % 4 + 1}` },
        el('span', { class: 'pn' }), el('span', { class: 'pnm' }), el('span', { class: 'anv' }, 'ANVIL'));
      p.addEventListener('mousedown', e => {
        if (e.button !== 0) return;
        const pp = A.bank * 16 + i;
        select(pp);
        playPad(p, pp, e);
      });
      grid.append(p);
      return p;
    });

    // ---- top bar ------------------------------------------------------------------
    const title = el('div', { class: 'lcd', style: 'min-width:260px' });
    const onB = btn('ANVIL ON', () => command({ on: !(A.st && A.st.on) }), 'big', 'These controls on this pad. Off: the pad plays as it always did, and the settings are kept');
    const startB = btn('START FROM ▾', () => { if (A.st) popMenu(startB, A.st.starts.map((n, i) => ({ v: i, name: n })), i => command({ start: i }).then(() => toast(A.st.starts[i] + ' ON ' + padLabel(A.pad)))); },
      'big', 'Anvil\'s own settings for each kind of drum, as a place to start');
    const copyB = btn('COPY', () => { if (A.st) { A.clip = Object.assign({ on: A.st.on }, A.st.values); toast('COPIED ' + padLabel(A.pad)); paint(); } }, 'small', 'Copy this pad\'s ANVIL settings');
    const pasteB = btn('PASTE', () => { if (A.clip) command(A.clip).then(() => toast('PASTED ON ' + padLabel(A.pad))); }, 'small', 'Paste them on this pad');
    const bankB = btn('TO WHOLE BANK', () => {
      if (!A.st || !confirm('Give all 16 pads of bank ' + BANKS[A.bank] + ' the ANVIL settings of ' + padLabel(A.pad) + '?')) return;
      command(Object.assign({ pads: bankPads(), on: A.st.on }, A.st.values)).then(() => toast('BANK ' + BANKS[A.bank] + ' = ' + padLabel(A.pad)));
    }, 'small', 'This pad\'s settings on every pad of the bank');

    // ---- the controls ---------------------------------------------------------------
    const groups = el('div', { class: 'anvgroups' });
    function buildControls() {
      const spec = id => A.st.specs.find(s => s.id === id);
      ANVIL_GROUPS.forEach(g => {
        const row = el('div', { class: 'anvrow' });
        g.keys.forEach(([id, label, tip]) => {
          const s = spec(id);
          if (!s) return;
          const get = () => A.st.values[id];
          let c;
          if (s.choices) {
            const names = s.choices.split('|');
            const seg = segmented(names.map((n, i) => ({ v: i, name: n })), get, v => change(id, v), 'cyan');
            c = el('div', { class: 'anvswitch', title: tip || '', 'data-id': id }, seg, el('div', { class: 'kname' }, label));
            c.refresh = seg.refresh;
          } else {
            c = knob(s, label, g.color, tip, get, v => change(id, v));
          }
          A.controls.push(c);
          row.append(c);
        });
        groups.append(el('div', { class: 'panel anvgroup' }, el('h3', {}, g.name), row));
      });
    }

    function paint() {
      if (!A.st) return;
      if (!A.controls.length) buildControls();
      A.controls.forEach(c => c.refresh());
      const pd = (S.prog && S.prog.pads[A.pad]) || {};
      title.innerHTML = '';
      title.append(padLabel(A.pad) + ' ', el('small', {}, (pd.name || '') + (pd.loaded ? '' : pd.missing ? ' · MISSING' : ' · FACTORY VOICE')));
      onB.classList.toggle('on', A.st.on);
      onB.textContent = A.st.on ? 'ANVIL ON' : 'ANVIL OFF';
      groups.classList.toggle('off', !A.st.on);
      pasteB.disabled = !A.clip;
    }

    root.append(
      el('div', { class: 'bar' }, el('span', { class: 'tag' }, 'ANVIL'), title, onB, startB,
        el('div', { class: 'spacer' }), copyB, pasteB, bankB),
      el('div', { class: 'main' },
        el('div', { class: 'side anvpads' },
          el('div', { class: 'row' }, banks), grid,
          el('div', { class: 'hint' }, 'Click a pad to play and shape it: high on the pad is loud, low is soft. TUNE, LEVEL, MUTE GROUP and OUTPUT are on the PROGRAM page, DECAY is the pad\'s own (ENV).')),
        el('div', { class: 'center' }, el('div', { class: 'view show' }, groups,
          el('div', { class: 'hint' }, 'Drag a knob up or down (Shift: finer), scroll on it, double-click for its default, click the number to type. Turning a knob switches ANVIL on for the pad.')))));

    /* The pad picked on the main panel, on opening and every time the page is shown. */
    async function follow() {
      const snap = await invoke('getSnapshot');
      if (!snap || snap.selectedPad == null) return load();
      A.bank = clamp(snap.bank || 0, 0, 3);
      document.body.dataset.bank = String(A.bank);
      A.pad = A.bank * 16 + clamp(snap.selectedPad, 0, 15);
      edits++;
      return load();
    }
    document.addEventListener('visibilitychange', () => { if (!document.hidden) follow(); });
    follow();

    const flash = [];
    let tick = 0;
    onRefresh(() => {
      document.body.dataset.bank = String(A.bank);
      banks.refresh();
      if (S.prog) padNodes.forEach((n, i) => {
        const pp = A.bank * 16 + i, pd = S.prog.pads[pp];
        n.querySelector('.pn').textContent = padLabel(pp);
        n.querySelector('.pnm').textContent = pd.name;
        n.classList.toggle('loaded', pd.loaded);
        n.classList.toggle('missing', pd.missing);
        n.classList.toggle('sel', pp === A.pad);
        n.classList.toggle('anvon', !!pd.anvil);
        if (flash[pp] != null && pd.hits !== flash[pp]) { n.classList.add('flash'); setTimeout(() => n.classList.remove('flash'), 120); }
        flash[pp] = pd.hits;
      });
      paint();
      if (tick++ % 5 === 0) load();     // a program change or an undo elsewhere
    });
  }

  // ---- boot ---------------------------------------------------------------------------
  // ==================================================================================
  // LIBRARY (v1.6.0): sources, search, disks (SECTOR-9), samples, history
  // ==================================================================================
  function buildLibraryPage(root) {
    const lib = (cmd, args) => seq(cmd, args || {});
    const L = {
      state: null, view: 'browse',          // browse | search | samples | history
      source: null, path: '', diskTab: 'programs',
      sel: null, info: null, q: '', kind: '', auto: true,
      program: T().program || 0, pad: (T().bank || 0) * 16, samplesFilter: 'all', checked: new Set(),
    };
    const KIND_TAG = { dir: 'DIR', audio: 'WAV', live: 'LIVE', groove: 'GRV', disk: 'DISK', program: 'PRG', midi: 'MID', diskprogram: 'PRG', disksample: 'SMP' };
    const fmtSize = b => (b > 1048576 ? (b / 1048576).toFixed(1) + ' MB' : Math.max(1, Math.round(b / 1024)) + ' KB');
    const fmtTime = ms => { const d = new Date(ms); return d.toLocaleDateString() + ' ' + d.toLocaleTimeString().slice(0, 5); };
    const result = r => { if (r && r.ok === false) toast(r.error || 'Failed', true); return r || {}; };
    const shortPath = p => { const s = String(p || ''); return s.length > 70 ? '…' + s.slice(-68) : s; };
    const srcName = id => { const s = ((L.state && L.state.sources) || []).find(x => x.id === id); return s ? s.name : ''; };

    // ---- left: sources --------------------------------------------------------------
    const srcList = el('div', { class: 'libsrc' });
    const status = el('div', { class: 'hint' });
    const side = el('div', { class: 'side', style: 'width:270px' },
      el('div', { class: 'panel' }, el('h3', {}, 'SOURCES'),
        el('div', { class: 'row' },
          btn('+ FOLDER', addFolder, 'small', 'Add a sample folder to browse and search'),
          btn('+ DISK', addDisk, 'small', 'Mount a sampler disk image or CD (Akai, Ensoniq, Roland, E-mu, Kurzweil)'),
          btn('REINDEX', () => lib('libReindex').then(refreshState), 'small')),
        status),
      el('div', { class: 'panel grow' }, srcList));

    // ---- top bar ------------------------------------------------------------------------
    const search = el('input', { class: 'field', type: 'search', placeholder: 'SEARCH EVERY SOURCE…', style: 'width:240px' });
    let searchTimer = 0;
    search.addEventListener('input', () => {
      clearTimeout(searchTimer);
      searchTimer = setTimeout(() => {
        L.q = search.value.trim();
        if (L.view !== 'samples') L.view = L.q ? 'search' : 'browse';
        load();
      }, 220);
    });
    search.addEventListener('keydown', e => e.stopPropagation());
    const kindSeg = segmented([{ v: '', name: 'ALL' }, { v: 'audio', name: 'AUDIO' }, { v: 'live', name: 'ABLETON' }, { v: 'groove', name: 'GROOVE' },
                               { v: 'disk', name: 'DISKS' }, { v: 'diskprogram', name: 'DISK PRG' }, { v: 'disksample', name: 'DISK SMP' }],
                              () => L.kind, v => { L.kind = v; kindSeg.refresh(); if (L.q) load(); });
    const autoB = btn('AUTO PLAY', () => { L.auto = !L.auto; autoB.classList.toggle('on', L.auto); }, 'small on', 'Play a sample when it is selected');
    const stopB = btn('■', () => lib('libPreview', { stop: true }), 'small', 'Stop the audition');

    // ---- target: program + pad --------------------------------------------------------
    const progSeg = segmented([0, 1, 2, 3].map(p => ({ v: p, name: 'P' + (p + 1) })), () => L.program, v => { L.program = v; target.refresh(); renderDetail(); });
    const bankSeg = segmented([0, 1, 2, 3].map(b => ({ v: b, name: BANKS[b] })), () => Math.floor(L.pad / 16), v => { L.pad = v * 16 + (L.pad % 16); target.refresh(); renderDetail(); });
    const mini = el('div', { class: 'minipads' });
    const miniNodes = [];
    for (let i = 0; i < 16; i++) {
      const row = 3 - Math.floor(i / 4), col = i % 4;
      const n = el('div', { class: 'mp', style: `grid-row:${row + 1};grid-column:${col + 1}` }, String(i + 1));
      n.addEventListener('click', () => { L.pad = Math.floor(L.pad / 16) * 16 + i; target.refresh(); renderDetail(); });
      miniNodes.push(n);
      mini.append(n);
    }
    const tlabel = el('div', { class: 'hint' });
    const target = el('div', { class: 'panel' }, el('h3', {}, 'LOAD TO'),
      el('div', { class: 'row' }, progSeg), el('div', { class: 'row' }, bankSeg), mini, tlabel);
    target.refresh = () => {
      progSeg.refresh();
      bankSeg.refresh();
      miniNodes.forEach((n, i) => n.classList.toggle('on', Math.floor(L.pad / 16) * 16 + i === L.pad));
      tlabel.textContent = 'TARGET P' + (L.program + 1) + ' · ' + padLabel(L.pad) + '. A single sample moves the target on one pad; a kit fills the program (Drum Racks and drum programs by note, A01 = 36).';
    };

    // ---- right: details -------------------------------------------------------------------
    const detail = el('div', { class: 'panel' });
    const right = el('div', { class: 'side right', style: 'width:320px' }, target, detail);

    // ---- center -----------------------------------------------------------------------------
    const crumbs = el('div', { class: 'row crumbs' });
    const list = el('div', { class: 'liblist' });
    const center = el('div', { class: 'center' }, el('div', { class: 'view show', style: 'padding:6px' }, crumbs, list));

    const tabs = segmented([{ v: 'browse', name: 'BROWSE' }, { v: 'samples', name: 'MANAGED SAMPLES' }, { v: 'history', name: 'HISTORY' }],
                           () => (L.view === 'search' ? 'browse' : L.view), v => { L.view = v === 'browse' && L.q ? 'search' : v; L.sel = null; renderDetail(); load(); });

    root.append(el('div', { class: 'app' },
      el('div', { class: 'bar' }, el('span', { class: 'tag' }, 'LIBRARY'), tabs, search, kindSeg, autoB, stopB,
        el('div', { class: 'spacer' }),
        btn('SEQUENCE', () => invoke('openWindow', 'seq'), 'small cyan'),
        btn('PROGRAM', () => invoke('openWindow', 'program'), 'small cyan'),
        btn('S-9 ENGINE', () => invoke('openWindow', 's9'), 'small cyan')),
      el('div', { class: 'main' }, side, center, right)));

    // Files dropped on the list load straight to the target.
    dropTarget(list, /\.(wav|aiff?|flac|ogg|adg|adv|alc|als|agr)$/i, async f => {
      const b64 = await readBase64(f);
      if (/\.(wav|aiff?|flac|ogg)$/i.test(f.name)) {
        const r = result(await seq('dropSample', { program: L.program, pad: L.pad, name: f.name, base64: b64 }));
        if (r.ok !== false) { toast(f.name + ' → P' + (L.program + 1) + ' ' + padLabel(L.pad)); L.pad = Math.min(63, L.pad + 1); }
      } else {
        const r = result(await seq('importLive', { name: f.name, base64: b64, target: /\.(alc|als)$/i.test(f.name) ? 'both' : 'kit',
                                                   program: L.program, pad: L.pad, seq: S.curIndex, track: curTrackIndex() }));
        if (r.ok) toast(liveSummary(r, f.name));
      }
      target.refresh();
    });

    // ---- actions -------------------------------------------------------------------------------
    async function addFolder() {
      const path = await invoke('choosePath', 'folder');
      if (!path) return;
      const r = result(await lib('libAddFolder', { path }));
      if (r.ok) { L.source = r.id; L.path = ''; L.view = 'browse'; await refreshState(); load(); }
    }
    async function addDisk() {
      const path = await invoke('choosePath', 'disk');
      if (!path) return;
      const r = result(await lib('libAddDisk', { path }));
      if (r.ok) { L.source = r.id; L.view = 'browse'; await refreshState(); load(); }
    }
    function liveSummary(r, name) {
      if (r.kind === 'groove') return 'SWING ' + r.swing + ' % · ' + (r.grid ? '16THS' : '8THS') + ' (' + (r.grooveName || name) + ')';
      const bits = [];
      if (r.loaded != null) bits.push(r.loaded + ' PADS' + (r.drumRack ? ' (DRUM RACK)' : '') + ' → P' + ((r.program || 0) + 1));
      if (r.missing) bits.push(r.missing + ' MISSING');
      if (r.outside) bits.push(r.outside + ' OUTSIDE THE 64 PADS');
      if (r.sequences && r.sequences.length) bits.push(r.notes + ' NOTES → SEQ ' + r.sequences.map(s => s + 1).join(', '));
      return bits.join(' · ') || 'Loaded';
    }
    async function loadItem(as) {
      const it = L.sel;
      if (!it) return;
      const base = { program: L.program, pad: L.pad, seq: S.curIndex, track: curTrackIndex(), as };
      let r;
      if (it.kind === 'disksample') r = result(await lib('libLoad', Object.assign(base, { source: it.source, sample: it.id })));
      else if (it.kind === 'diskprogram') r = result(await lib('libLoad', Object.assign(base, { source: it.source, diskProgram: it.id })));
      else r = result(await lib('libLoad', Object.assign(base, { path: it.path })));
      if (!r.ok) return;
      if (it.kind === 'audio' || it.kind === 'disksample') {
        toast(it.name + ' → P' + (L.program + 1) + ' ' + padLabel(L.pad));
        L.pad = Math.min(63, L.pad + 1);
        target.refresh();
        renderDetail();
      } else if (it.kind === 'live' || it.kind === 'groove') toast(liveSummary(r, it.name));
      else if (it.kind === 'diskprogram') toast((r.loaded || 0) + ' PADS → P' + (L.program + 1) + ' (reading the disk…)');
      else if (it.kind === 'disk') { await refreshState(); L.source = r.id; L.view = 'browse'; L.sel = null; load(); }
      else if (it.kind === 'midi') toast((r.notes || 0) + ' NOTES → SEQ ' + (S.curIndex + 1));
      else toast('Loaded ' + it.name);
      setTimeout(refreshState, 600);
    }
    function preview(it) {
      if (it.kind === 'audio') lib('libPreview', { path: it.path }).then(result);
      else if (it.kind === 'disksample') lib('libPreview', { source: it.source, sample: it.id }).then(result);
    }
    function defaultAction(it) {
      if (it.kind === 'dir') { L.path = it.path; L.sel = null; renderDetail(); load(); return; }
      if (it.kind === 'live') { loadItem(/\.(alc|als)$/i.test(it.name) ? 'both' : 'kit'); return; }
      loadItem(it.kind === 'diskprogram' ? 'kit' : 'pad');
    }

    async function select(it, row) {
      L.sel = it;
      list.querySelectorAll('.lrow.sel').forEach(n => n.classList.remove('sel'));
      if (row) row.classList.add('sel');
      if (L.auto) preview(it);
      L.info = null;
      renderDetail();
      let info = null;
      if (['audio', 'live', 'groove'].includes(it.kind)) info = await lib('libInfo', { path: it.path });
      else if (it.kind === 'diskprogram') info = await lib('libInfo', { source: it.source, program: it.id });
      if (L.sel === it) { L.info = info; renderDetail(); }
    }

    // ---- detail panel ----------------------------------------------------------------------------
    function renderDetail() {
      detail.textContent = '';
      const it = L.sel;
      if (!it) {
        detail.append(el('h3', {}, 'SELECTED'), el('div', { class: 'hint' },
          'Click to select (and hear it, with AUTO PLAY). Double-click loads it the usual way: a sample onto the target pad, an Ableton rack or a disk program as a kit, a clip or set as kit + notes, a groove as the SWING, a disk image mounts.'));
        return;
      }
      const info = L.info || {};
      detail.append(el('h3', {}, (KIND_TAG[it.kind] || '') + ' · ' + it.name));
      const rows = [];
      const act = [];
      if (it.kind === 'audio' || it.kind === 'disksample') {
        if (info.seconds != null) rows.push(info.seconds.toFixed(2) + ' s · ' + Math.round(info.rate) + ' Hz · ' + (info.channels === 2 ? 'STEREO' : 'MONO') + (info.bits ? ' · ' + info.bits + ' BIT' : ''));
        if (it.seconds != null) rows.push(it.seconds.toFixed(2) + ' s · ' + Math.round(it.rate) + ' Hz' + (it.stereo ? ' · STEREO' : ''));
        act.push(btn('▶ PLAY', () => preview(it), 'small'), btn('TO P' + (L.program + 1) + ' ' + padLabel(L.pad), () => loadItem('pad'), 'small play'));
      } else if (it.kind === 'live') {
        if (info.ok === false) rows.push(info.error);
        (info.kits || []).forEach((k, i) => rows.push((i === 0 ? 'KIT: ' : 'KIT ' + (i + 1) + ': ') + (k.name || '—') + ' · ' + k.pads + ' PADS' + (k.drumRack ? ' · DRUM RACK' : '')));
        (info.clips || []).slice(0, 12).forEach(c => rows.push('CLIP: ' + (c.name || '—') + ' · ' + c.notes + ' NOTES · ' + (c.beats / 4).toFixed(1) + ' BARS'));
        if ((info.clips || []).length > 12) rows.push('… ' + (info.clips.length - 12) + ' MORE CLIPS');
        if (info.tempo) rows.push('TEMPO ' + Math.round(info.tempo * 10) / 10 + ' BPM');
        const k0 = (info.kits || [])[0];
        if (k0 && k0.padNames) rows.push(k0.padNames.slice(0, 16).join(' · '));
        if ((info.kits || []).length) act.push(btn('KIT → P' + (L.program + 1), () => loadItem('kit'), 'small play'));
        if ((info.clips || []).length) {
          act.push(btn('NOTES → SEQ ' + (S.curIndex + 1), () => loadItem('notes'), 'small'));
          act.push(btn('KIT + NOTES', () => loadItem('both'), 'small'));
        }
      } else if (it.kind === 'groove') {
        if (info.ok === false) rows.push(info.error);
        else if (info.swing) rows.push('SWING ' + info.swing + ' % ON ' + (info.grid ? '16THS' : '8THS'));
        act.push(btn('USE AS SWING', () => loadItem('kit'), 'small play'));
      } else if (it.kind === 'diskprogram') {
        rows.push((info.zones || it.zones || 0) + ' ZONES' + (info.note ? ' · ' + info.note : ''));
        (info.pads || []).forEach(p => rows.push(padLabel(p.pad) + '  ' + p.name + (p.tune ? '  ' + (p.tune > 0 ? '+' : '') + p.tune.toFixed(1) + ' st' : '')));
        act.push(btn('KIT → P' + (L.program + 1), () => loadItem('kit'), 'small play'));
      } else if (it.kind === 'disk') {
        rows.push('Sampler disk image. Mount it to browse its programs and samples.');
        act.push(btn('MOUNT', () => loadItem('pad'), 'small play'));
      } else if (it.kind === 'program') {
        act.push(btn('LOAD → P' + (L.program + 1), () => loadItem('pad'), 'small play'));
      } else if (it.kind === 'midi') {
        act.push(btn('NOTES → SEQ ' + (S.curIndex + 1) + ' T' + (curTrackIndex() + 1), () => loadItem('notes'), 'small play'));
      }
      const s9b = s9Action(it);
      if (s9b) act.push(s9b);
      if (it.path) act.push(btn('SHOW', () => lib('libReveal', { path: it.path }), 'small'));
      rows.forEach(r => detail.append(el('div', { class: 'drow' }, r)));
      detail.append(el('div', { class: 'row' }, act));
    }

    // ---- SECTOR 3060: into the S-9 engine (keymapped programs, its 16 pads) ---------------------
    const srcPath = id => { const s = ((L.state && L.state.sources) || []).find(x => x.id === id); return s ? s.path : ''; };
    function s9Action(it) {
      const pad16 = L.pad % 16;
      let args = null, label = '';
      if (it.kind === 'diskprogram') { args = { disk: srcPath(it.source), program: it.id }; label = 'TO S-9 (KEYMAPPED)'; }
      else if (it.kind === 'disksample') { args = { disk: srcPath(it.source), sample: it.id, pad: pad16 }; label = 'TO S-9 PAD ' + (pad16 + 1); }
      else if (it.kind === 'disk') { args = { disk: it.path }; label = 'MOUNT IN S-9'; }
      else if (it.kind === 'audio') { args = { path: it.path, pad: pad16 }; label = 'TO S-9 PAD ' + (pad16 + 1); }
      else if (it.kind === 'dir') { args = { path: it.path }; label = 'FOLDER TO S-9 PADS'; }
      else if (it.kind === 'live' && /\.(adg|adv|als|alc)$/i.test(it.path || '')) { args = { disk: it.path, first: true }; label = 'TO S-9 (MULTISAMPLE)'; }
      if (!args) return null;
      return btn(label, async () => {
        const r = result(await seq('s9Load', args));
        if (r.ok) {
          toast(it.kind === 'diskprogram' || args.first ? 'S-9: ' + (r.name || it.name) + ' · ' + (r.zones || 0) + ' ZONES'
                + (r.programs > 1 ? ' · ' + r.programs + ' PROGRAMS IN ITS LIBRARY' : '') : 'S-9: ' + it.name);
          invoke('openWindow', 's9');
        }
      }, 'small', 'Load into the SECTOR-9 engine: a disk program keeps every key zone, velocity layer and loop');
    }

    // ---- lists ----------------------------------------------------------------------------------
    function rowFor(it, extra) {
      const r = el('div', { class: 'lrow k-' + it.kind },
        el('span', { class: 'ktag' }, KIND_TAG[it.kind] || ''),
        el('span', { class: 'lname' }, it.name),
        el('span', { class: 'lextra' }, extra || ''));
      r.addEventListener('click', () => select(it, r));
      r.addEventListener('dblclick', () => defaultAction(it));
      return r;
    }

    let loadSerial = 0;
    async function load() {
      const serial = ++loadSerial;
      tabs.refresh();
      const fresh = el('div', { class: 'liblist-inner' });
      const freshCrumbs = [];
      const done = () => { if (serial !== loadSerial) return; list.textContent = ''; list.append(fresh); crumbs.textContent = ''; freshCrumbs.forEach(c => crumbs.append(c)); };
      if (L.view === 'samples') { await loadSamples(fresh, freshCrumbs); return done(); }
      if (L.view === 'history') { await loadHistory(fresh); return done(); }
      if (L.view === 'search') {
        freshCrumbs.push(el('span', { class: 'hint' }, 'SEARCH "' + L.q + '"'));
        const r = await lib('libSearch', { q: L.q, kind: L.kind });
        const items = r.items || [];
        if (!items.length) fresh.append(el('div', { class: 'hint' }, r.indexing ? 'Still indexing… try again in a moment.' : 'Nothing found.'));
        items.forEach(it => fresh.append(rowFor(it, it.kind === 'diskprogram' || it.kind === 'disksample' ? srcName(it.source) : shortPath(it.path))));
        return done();
      }
      if (!L.source) { fresh.append(el('div', { class: 'hint' }, 'Pick a source on the left, or search.')); return done(); }
      const r = await lib('libList', { source: L.source, path: L.path });
      if (r.ok === false) { fresh.append(el('div', { class: 'hint' }, r.error)); return done(); }
      if (r.programs || r.mounting) { renderDisk(r, fresh, freshCrumbs); return done(); }
      freshCrumbs.push(btn('⌂', () => { L.path = ''; load(); }, 'small', 'Top of the source'));
      if (r.parent) freshCrumbs.push(btn('↑ UP', () => { L.path = r.parent; load(); }, 'small'));
      freshCrumbs.push(el('span', { class: 'hint' }, shortPath(r.path)));
      (r.items || []).forEach(it => fresh.append(rowFor(it, it.kind === 'dir' ? '' : fmtSize(it.size || 0))));
      if (!(r.items || []).length) fresh.append(el('div', { class: 'hint' }, 'No samples, Ableton files, disk images, programs or MIDI here.'));
      done();
    }

    function renderDisk(r, out, cr) {
      const d = r.disk || {};
      if (r.mounting || d.busy) { out.append(el('div', { class: 'hint' }, 'Mounting the disk…')); setTimeout(load, 600); return; }
      if (d.error) { out.append(el('div', { class: 'hint err' }, d.error)); return; }
      const sub = segmented([{ v: 'programs', name: 'PROGRAMS' }, { v: 'samples', name: 'SAMPLES' }], () => L.diskTab, v => { L.diskTab = v; load(); });
      sub.refresh();
      cr.push(sub, el('span', { class: 'hint' }, (d.format || '') + (d.label ? ' · ' + d.label : '') + ' · ' + (d.programs || 0) + ' PROGRAMS · ' + (d.samples || 0) + ' SAMPLES'));
      const rows = L.diskTab === 'programs' ? (r.programs || []) : (r.samples || []);
      let lastFolder = null;
      rows.forEach(x => {
        if (x.folder !== lastFolder) { lastFolder = x.folder; if (x.folder) out.append(el('div', { class: 'lfolder' }, x.folder)); }
        const it = Object.assign({ kind: L.diskTab === 'programs' ? 'diskprogram' : 'disksample', source: L.source }, x);
        out.append(rowFor(it, L.diskTab === 'programs' ? x.zones + ' ZONES' : (x.seconds || 0).toFixed(2) + ' s' + (x.stereo ? ' · ST' : '')));
      });
      if (!rows.length) out.append(el('div', { class: 'hint' }, 'None on this disk.'));
      (r.notes || []).forEach(n => out.append(el('div', { class: 'hint' }, n)));
    }

    async function loadSamples(out, cr) {
      const filterSeg = segmented([{ v: 'all', name: 'ALL' }, { v: 'used', name: 'IN THIS PROJECT' }, { v: 'unused', name: 'NOT USED HERE' }, { v: 'missing', name: 'MISSING PADS' }],
                                  () => L.samplesFilter, v => { L.samplesFilter = v; L.checked.clear(); load(); });
      filterSeg.refresh();
      cr.push(filterSeg);
      const r = await lib('libSamples', { filter: L.samplesFilter, q: L.q });
      const items = r.items || [];
      if (L.samplesFilter === 'missing') {
        cr.push(btn('RELINK…', async () => {
          const res = result(await lib('libRelink', {}));
          if (res.ok && res.notFound && confirm(res.fixed + ' relinked, ' + res.notFound + ' not found in the library. Pick a folder to look in?')) {
            const folder = await invoke('choosePath', 'folder');
            if (folder) { const r2 = result(await lib('libRelink', { folder })); if (r2.ok) toast('RELINKED ' + r2.fixed + ' MORE' + (r2.notFound ? ' · ' + r2.notFound + ' STILL MISSING' : '')); }
          } else if (res.ok) toast('RELINKED ' + res.fixed + ' PADS');
          setTimeout(load, 800);
        }, 'small play', 'Find the missing files by name in the library sources (then in a folder you pick) and load them back with each pad\'s settings'));
        if (!items.length) out.append(el('div', { class: 'hint' }, 'No pad is missing its sample.'));
        items.forEach(m => out.append(el('div', { class: 'lrow' }, el('span', { class: 'ktag' }, m.pad), el('span', { class: 'lname' }, m.name), el('span', { class: 'lextra' }, m.file || m.ref))));
        return;
      }
      cr.push(el('span', { class: 'hint' }, items.length + ' FILES · ' + fmtSize(r.bytes || 0)));
      if (L.samplesFilter === 'unused') {
        cr.push(btn('TICK ALL', () => { items.forEach(m => L.checked.add(m.ref)); load(); }, 'small'));
        cr.push(btn('TO RECYCLE BIN', async () => {
          if (!L.checked.size) { toast('Tick the files first', true); return; }
          if (!confirm('Move ' + L.checked.size + ' files to the Recycle Bin? Other projects may still use them; the Recycle Bin can put them back.')) return;
          const res = result(await lib('libTrash', { refs: Array.from(L.checked) }));
          if (res.ok) toast(res.moved + ' FILES TO THE RECYCLE BIN' + (res.kept ? ' · ' + res.kept + ' KEPT (IN USE)' : ''));
          L.checked.clear();
          load();
        }, 'small rec'));
      }
      cr.push(btn('FOLDER', () => lib('libReveal', { path: r.folder }), 'small'));
      items.forEach(m => {
        const it = { kind: 'audio', name: m.name, path: m.path };
        const box = el('input', { type: 'checkbox' });
        box.checked = L.checked.has(m.ref);
        box.addEventListener('click', e => { e.stopPropagation(); if (box.checked) L.checked.add(m.ref); else L.checked.delete(m.ref); });
        const row = rowFor(it, (m.usedBy ? m.usedBy + ' · ' : '') + fmtSize(m.size));
        row.prepend(box);
        row.title = (m.file ? m.file + '\n' : '') + (m.source ? 'FROM ' + m.source + '\n' : '') + (m.added ? 'ADDED ' + fmtTime(m.added) : '');
        out.append(row);
      });
    }

    async function loadHistory(out) {
      const r = await lib('libHistory');
      const items = r.items || [];
      if (!items.length) out.append(el('div', { class: 'hint' }, 'Nothing imported yet in this session.'));
      items.forEach(h => {
        const undo = btn(h.undone ? 'UNDONE' : 'UNDO', async () => {
          const res = result(await lib('libUndo', { id: h.id }));
          if (res.ok) toast('RESTORED ' + res.pads + ' PADS' + (res.notes ? ' · the notes: SEQUENCE window UNDO' : ''));
          load();
        }, 'small', h.notes ? 'The notes: use the SEQUENCE window\'s UNDO' : 'Put back the pads this import replaced');
        if (h.undone || !h.pads) undo.disabled = true;
        out.append(el('div', { class: 'lrow' + (h.undone ? ' dim' : '') },
          el('span', { class: 'ktag' }, fmtTime(h.when).split(' ')[1] || ''),
          el('span', { class: 'lname' }, h.what + (h.source ? '  ·  ' + shortPath(h.source) : '')),
          el('span', { class: 'lextra' }, h.pads ? h.pads + ' PADS ' + h.slots.split(' ').slice(0, 6).join(' ') + (h.pads > 6 ? ' …' : '') : 'NOTES'),
          undo));
      });
    }

    // ---- sources list --------------------------------------------------------------------------
    function renderSources() {
      srcList.textContent = '';
      const st = L.state || {};
      const groups = [['ABLETON', s => s.kind === 'ableton'], ['FOLDERS', s => s.kind === 'folder'], ['DISKS', s => s.kind === 'disk']];
      for (const [title, f] of groups) {
        const items = (st.sources || []).filter(f);
        srcList.append(el('h4', {}, title));
        if (!items.length) srcList.append(el('div', { class: 'hint' }, title === 'DISKS' ? 'No disk yet: + DISK, or double-click an image in a folder.' : title === 'FOLDERS' ? 'No folder yet: + FOLDER.' : 'Live not found on this computer.'));
        items.forEach(s => {
          const d = s.disk || {};
          const sub = s.kind === 'disk' ? (d.mounted ? d.format + ' · ' + d.programs + ' PRG' : d.busy ? 'MOUNTING…' : d.error ? 'ERROR' : 'NOT MOUNTED') : '';
          const n = el('div', { class: 'srow' + (L.source === s.id && L.view === 'browse' ? ' on' : '') + (s.exists ? '' : ' gone'), title: s.path },
            el('span', { class: 'sname' }, s.name), el('span', { class: 'ssub' }, sub));
          n.addEventListener('click', () => { L.source = s.id; L.path = ''; L.view = 'browse'; L.sel = null; search.value = ''; L.q = ''; renderSources(); renderDetail(); load(); });
          if (!s.builtin)
            n.append(btn('✕', async e => {
              e.stopPropagation();
              if (!confirm('Remove ' + s.name + ' from the library? The files stay where they are.')) return;
              await lib('libRemoveSource', { id: s.id });
              if (L.source === s.id) L.source = null;
              await refreshState();
              load();
            }, 'small x'));
          srcList.append(n);
        });
      }
      const missing = st.missingPads || 0;
      status.textContent = (st.indexing ? 'INDEXING… ' + st.indexed + ' FILES' : (st.indexed || 0) + ' FILES INDEXED')
        + (st.pending ? ' · LOADING ' + st.pending : '') + (missing ? ' · ' + missing + ' PADS MISSING SAMPLES' : '');
    }

    let lastSig = '';
    async function refreshState() {
      const st = await lib('libState');
      if (!st || !st.sources) return;
      L.state = st;
      const sig = JSON.stringify(st);
      if (sig !== lastSig) { lastSig = sig; renderSources(); }
    }

    target.refresh();
    kindSeg.refresh();
    renderDetail();
    refreshState().then(() => {
      const first = ((L.state && L.state.sources) || [])[0];
      if (first && !L.source) { L.source = first.id; renderSources(); }
      load();
    });
    setInterval(refreshState, 800);
  }

  async function boot() {
    document.title = { seq: 'SEQUENCE / MIDI', swing: 'SWING / TIMING CORRECT', program: 'PROGRAM', library: 'LIBRARY', anvil: 'ANVIL' }[PAGE] || 'SECTOR 3060';
    // Wait for the native bridge, then for the first full state.
    for (let i = 0; i < 100 && !(S.cur); i++) {
      await poll(true);
      if (!S.cur) await new Promise(r => setTimeout(r, 100));
    }
    if (!S.cur) { document.body.textContent = 'SECTOR 3060: no connection to the plugin.'; return; }
    S.sound = (T().bank || 0) * 16;
    S.soundBank = T().bank || 0;
    const root = el('div', { class: 'app' });
    document.body.append(root);
    if (PAGE === 'swing') buildSwingPage(root);
    else if (PAGE === 'program') buildProgramPage(root);
    else if (PAGE === 'library') buildLibraryPage(root);
    else if (PAGE === 'anvil') buildAnvilPage(root);
    else buildSeqPage(root);
    await poll(true);
    setInterval(() => poll(), 70);
  }

  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot);
  else boot();
})();
