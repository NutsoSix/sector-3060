// The main page, MPC and S-9 together, on the real editor. Needs Node 22+.
//   node ui_face_test.mjs <UiHost.exe> <disk image> [port] [folder for screenshots]
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os'; import { join } from 'node:path';
const [exe, disk, port = '9385', shots] = process.argv.slice(2);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const own = mkdtempSync(join(tmpdir(), 'uiface-'));
process.on('exit', () => { try { rmSync(own, { recursive: true, force: true }); } catch {} });
const host = spawn(exe, ['110'], { env: { ...process.env, TEMP: own, TMP: own, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` } });
const out = []; host.stdout.on('data', d => { for (const l of String(d).split(/\r?\n/)) if (l) out.push(l); });
const began = Date.now(), exited = new Promise(r => host.on('exit', (code, sig) => { console.log(`  (plugin window ended after ${((Date.now() - began) / 1000).toFixed(0)} s, code ${code ?? sig}, last: ${out.at(-1)})`); r(); }));
let fails = 0; const check = (ok, what, got) => { console.log((ok ? '  PASS  ' : '  FAIL  ') + what + (ok ? '' : '   <- ' + JSON.stringify(got))); if (!ok) fails++; };
const until = async (f, ms = 6000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return false; };
const say = l => host.stdin.write(l + '\n');
let ws, id = 0; const waiting = new Map(), errors = [];
const send = (method, params) => new Promise(r => { waiting.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const js = async e => { const r = await send('Runtime.evaluate', { expression: e, returnByValue: true, awaitPromise: true }); if (r.exceptionDetails) console.log('  (page: ' + (r.exceptionDetails.exception?.description ?? r.exceptionDetails.text).split('\n')[0] + ')'); return r.result?.value; };
await until(async () => { try { const t = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(x => x.type === 'page'); if (!t) return false;
  ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise((r, x) => { ws.onopen = r; ws.onerror = x; }); return true; } catch { return false; } }, 15000);
if (!ws) { console.log('no page'); host.kill(); process.exit(1); }
ws.onmessage = m => { const d = JSON.parse(m.data); if (d.error) console.log('  (protocol: ' + JSON.stringify(d.error) + ')'); if (d.method === 'Runtime.exceptionThrown') errors.push(d.params.exceptionDetails.exception?.description ?? d.params.exceptionDetails.text); waiting.get(d.id)?.(d.result ?? {}); waiting.delete(d.id); };
await send('Runtime.enable', {});
await until(() => js(`!!document.getElementById('s9-list')`)); await sleep(1500);
const box = i => js(`(() => { const r = (${i.startsWith('.') || i.startsWith('#') ? `document.querySelector('${i}')` : i}).getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height }; })()`);
const mouse = (type, x, y, button = 'left', clickCount = 1) => send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' && !button ? 'none' : button, buttons: type === 'mouseReleased' ? 0 : button === 'left' ? 1 : button === 'right' ? 2 : 0, clickCount });
const click = async (sel, button = 'left', count = 1) => { const b = await box(sel), x = b.x + b.w / 2, y = b.y + b.h / 2; for (let n = 1; n <= count; n++) { await mouse('mousePressed', x, y, button, n); await mouse('mouseReleased', x, y, button, n); } await sleep(150); };
const drag = async (sel, fx, fy, tx, ty) => { const b = await box(sel), X = f => b.x + b.w * f, Y = f => b.y + b.h * f; await mouse('mousePressed', X(fx), Y(fy)); for (let k = 1; k <= 5; k++) await mouse('mouseMoved', X(fx + (tx - fx) * k / 5), Y(fy + (ty - fy) * k / 5)); await mouse('mouseReleased', X(tx), Y(ty)); await sleep(350); };
const engine = (cmd, args = {}) => js(`new Promise(r => { const f = window.__JUCE__.getNativeFunction ? window.__JUCE__.getNativeFunction('seq') : (c, a) => window.__juce__.invoke('seq', c, a); f('${cmd}', ${JSON.stringify(args)}).then(v => r(JSON.stringify(v))); })`).then(t => t && JSON.parse(t));
const st = pad => engine('s9State', { pad });
const text = s => js(`document.getElementById('${s}').textContent`);
const seen = s => js(`getComputedStyle(document.getElementById('${s}')).visibility === 'visible'`);
const shot = async n => { if (!shots) return; const f = join(shots, n + '.png'); say('shot ' + f); await until(() => existsSync(f), 3000); await sleep(200); };

check(await engine('s9State', { pad: 0 }).then(s => s?.ok), 'the page reaches the engine');
const all = ['ctl-tuning', 'ctl-resonance', 's9-knob-pad-tune', 's9-knob-output', 'cv-waveform', 'one-loop-chip', 'one-key', 'one-dac', 'one-keys-program', 'one-keys-pad', 'one-keys-off', 'one-sixteen', 's9-list', 'ctl-pool-load', 'ctl-nam-load', 'ctl-refsys-chip', 's9-nam', 's9-machines', 'ctl-matrix_amount', 'ctl-engine_mode', 'one-out', 'one-choke', 'ctl-pad-01'];
check((await Promise.all(all.map(seen))).every(Boolean) && !await js(`!!document.getElementById('ctl-face-s9')`), 'MPC, S-9 and NAM controls are all on the page at once');
const knobs = ['ctl-tuning', 's9-knob-pad-tune', 'ctl-timestretch', 'ctl-formant', 's9-knob-pad-level', 's9-knob-pad-pan', 'ctl-punch', 's9-knob-pad-attack', 'ctl-decay', 's9-knob-pad-decay', 's9-knob-pad-sustain', 's9-knob-pad-release', 'ctl-filter_cutoff', 'ctl-resonance', 's9-knob-pad-cutoff', 's9-knob-pad-reso', 's9-knob-drive', 'ctl-drive', 'ctl-compand', 'ctl-dac_jitter', 'ctl-swing', 's9-knob-output'];
const row = await js(`${JSON.stringify(knobs)}.map(i => { const r = document.getElementById(i).getBoundingClientRect(); return [Math.round(r.left), Math.round(r.top)]; })`);
check(knobs.length === 22 && (await Promise.all(knobs.map(seen))).every(Boolean) && row.every((p, i) => !i || (p[0] > row[i - 1][0] && p[1] === row[0][1])), 'all 22 knobs in one row, by job', row);
check(!(await Promise.all(['s9-waveform', 's9-load', 'ctl-padsrc-0', 'one-merge'].map(i => js(`getComputedStyle(document.getElementById('${i}')).display !== 'none'`)))).some(Boolean), 'one wave, one LOAD, no PAD SOURCE');
const lcd = await text('ctl-lcd-pad');
check(await until(async () => (await text('s9-title')).includes('PAD 01 · EMPTY')), 'pad 1 is empty', await text('s9-title'));
await shot('face-empty');
const outside = await js(`(() => { const plate = document.querySelector('.apc-plate').getBoundingClientRect(), all = [...document.querySelectorAll('.apc-cell')].filter(n => getComputedStyle(n).visibility === 'visible' && !n.classList.contains('apc-section') && !(n.classList.contains('apc-ctl-label') && !n.textContent.trim() && !n.children.length));
  const r = all.map(n => [n.id, n.getBoundingClientRect()]), bad = [];
  r.forEach(([a, p], i) => { if (p.right > plate.right + 1 || p.bottom > plate.bottom + 1) bad.push(a + ' outside'); r.slice(i + 1).forEach(([b, q]) => { const w = Math.min(p.right, q.right) - Math.max(p.left, q.left), h = Math.min(p.bottom, q.bottom) - Math.max(p.top, q.top); if (w > 1.5 && h > 1.5) bad.push(a + ' over ' + b); }); });
  document.querySelectorAll('.s9-only.apc-chip, .s9-machine, .s9-knob .apc-ctl-label').forEach(n => { if (n.scrollWidth > n.clientWidth + 1) bad.push((n.id || n.textContent) + ' text cut'); }); return bad; })()`);
check(outside && outside.length === 0, 'nothing overlaps, sticks out or is cut off', outside);

const snap = () => js(`(window.__JUCE__.getNativeFunction || ((n) => () => window.__juce__.invoke(n)))('getSnapshot')().then(s => JSON.stringify(s))`).then(JSON.parse);
const lit = i => js(`document.getElementById('${i}').classList.contains('is-on')`);
const bus = (await st(0)).throughBus; await click('#s9-nam'); check(await until(async () => (await st(0)).throughBus === !bus && await lit('s9-nam') === !bus), 'PAD → NAM is the pad\'s own'); check((await st(1)).throughBus === bus, '  and no other pad\'s'); await click('#s9-nam'); await until(async () => (await st(0)).throughBus === bus);
const dac = (await st(0)).throughDac; await click('#one-dac'); check(await until(async () => (await st(0)).throughDac === !dac && await lit('one-dac') === !dac), 'PAD → DAC'); await click('#one-dac');
await click('#ctl-seq-chip'); check(!await seen('one-key') && (await box('#cv-waveform')).h > 150, 'NAM MATRIX takes the whole screen'); await click('#ctl-seq-chip'); check(await seen('one-key'), '  and gives it back');

await engine('s9Load', { disk });
check(await until(() => js(`document.querySelectorAll('.s9-row.is-disk').length === 1`)), 'a mounted disk appears in the list by itself');
await click('.s9-row.is-disk');
check(await until(() => js(`document.querySelectorAll('.s9-row.is-sample').length > 1`)), 'click: what is on it');
await click('.s9-row.is-sample');
check(await js(`document.querySelectorAll('.s9-row.is-on').length === 1`) && (await text('s9-topad')) === '→ PAD 01', 'click a sample: chosen');
check((await st(0)).empty, '  and not loaded yet');
await click('.s9-row.is-sample', 'left', 2);
check(await until(async () => !(await st(0)).empty), 'double-click loads it onto pad 1');
const name = (await st(0)).name;
check(await until(async () => (await text('s9-title')).includes(name.toUpperCase()) && (await js(`document.querySelector('#ctl-pad-01 .apc-pad-name').textContent`)) === name), 'the pad and the title show its name', await text('s9-title'));
await sleep(400);
check(await js(`(() => { const c = document.getElementById('wave-canvas'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let n = 0; for (let i = 0; i < d.length; i += 4) if (d[i + 1] > 150) n++; return n; })()`) > 200, 'the wave is drawn');
await shot('face-loaded');

await click('#ctl-pad-03'); check(await until(async () => (await text('s9-title')).includes('PAD 03')), 'clicking a pad selects it for the whole page', await text('s9-title'));
await click('#s9-topad'); check(await until(async () => !(await st(2)).empty), '→ PAD loads onto it');
await engine('s9Loop', { pad: 2, type: -1 }); await sleep(400);
await click('#one-loop-chip'); check(await lit('one-loop-chip'), 'LOOP opens on the wave');
await drag('#wave-canvas', .25, .5, .75, .5);
let s = await st(2); check(Math.abs(s.loopStart / s.frames - .25) < .02 && Math.abs(s.loopEnd / s.frames - .75) < .02, 'dragging across the wave sets the loop', [s.loopStart, s.loopEnd, s.frames]);
await drag('#wave-canvas', .75, .5, .9, .5);
s = await st(2); check(Math.abs(s.loopStart / s.frames - .25) < .02 && Math.abs(s.loopEnd / s.frames - .9) < .02, 'dragging its edge moves it', [s.loopStart, s.loopEnd, s.frames]);
await click('#s9-loop'); await js(`[...document.querySelectorAll('.mode-menu-item')].find(b => b.textContent === 'ALTERNATE').click()`); await sleep(300);
check((await st(2)).loopType === 1 && await until(async () => (await text('s9-loop')) === 'LOOP: ALT'), 'the LOOP menu');
await click('#s9-undo'); await sleep(200); check((await st(2)).loopType === 0, 'UNDO'); await shot('face-loop');

await drag('#s9-knob-pad-tune', .5, .5, .5, -.5); s = await st(2);
check(s.knobs['pad:tune'].v > .55 && (await st(0)).knobs['pad:tune'].v === .5, 'TUNE moves pad 3 only', s.knobs['pad:tune']);
check(await until(async () => (await js(`document.querySelector('#s9-knob-pad-tune .apc-knob-value').textContent`)) === s.knobs['pad:tune'].t), '  and shows its value');
await click('#s9-knob-pad-tune', 'left', 2); await sleep(300); check((await st(2)).knobs['pad:tune'].v === .5, '  double-click: back to 0');
await click('#s9-knob-pad-cutoff', 'right'); await js(`[...document.querySelectorAll('.mode-menu-item')].find(b => b.textContent === 'MIDI LEARN').click()`);
check(await until(async () => (await js(`document.querySelector('#s9-knob-pad-cutoff .apc-ctl-label').textContent`)) === 'MOVE A CC'), 'right-click: MIDI learn');
await engine('s9Learn', { id: 'pad:cutoff', cancel: true });
await js(`document.querySelectorAll('.s9-machine')[1].click()`); check(await until(async () => (await st(2)).machine === 1 && await js(`document.querySelectorAll('.s9-machine')[1].classList.contains('is-on')`)), 'a vintage DAC');
await click('#one-choke'); await js(`[...document.querySelectorAll('.mode-menu-item')].find(b => b.textContent === 'CHOKE 2').click()`); await sleep(300); check((await st(2)).chokeGroup === 2, 'the CHOKE menu');

// a pad as a key, 16 keys, and KEYS from a pad
const menu = async (chip, item) => { await click(chip); await js(`[...document.querySelectorAll('.mode-menu-item')].find(b => b.textContent.startsWith('${item}')).click()`); await sleep(300); };
await menu('#one-key', 'KEY '); check(await until(async () => (await st(2)).keyOn && /^KEY: [A-G]/.test(await text('one-key'))), 'KEY makes the pad a key', await text('one-key'));
const key = (await st(2)).keyNote; await menu('#one-key', 'OCTAVE UP'); check((await st(2)).keyNote === key + 12, '  an octave up');
await menu('#one-key', 'PAD'); check(!(await st(2)).keyOn && await until(async () => (await text('one-key')) === 'KEY: OFF'), '  and a pad again');
await click('#one-keys-pad'); check(await until(async () => (await snap()).keysFrom === 2 && await lit('one-keys-pad')), 'KEYS play this pad'); await shot('face-keys');
await menu('#one-sixteen', 'KEYS FROM C2'); check((await snap()).padKeys.join() === [...Array(16)].map((_, i) => 48 + i).join(), '16 pads = 16 keys', (await snap()).padKeys);
await click('#s9-undo'); check(await until(async () => (await snap()).padKeys.every(k => k === -1)), '  UNDO');
await click('#one-keys-off'); check(await until(async () => (await snap()).keysFrom === -2 && await lit('one-keys-off')), 'KEYS off'); await click('#one-keys-program');

await click('#ctl-pad-03', 'right'); check(await until(async () => (await st(2)).empty), 'right-click clears the pad');
await click('#s9-undo'); check(await until(async () => !(await st(2)).empty), '  UNDO brings it back');
await js(`(() => { const f = document.getElementById('s9-find'); f.focus(); f.value = 'zzzz'; f.dispatchEvent(new Event('input')); })()`);
check(await until(() => js(`document.querySelectorAll('.s9-row').length === 0 && !!document.querySelector('.s9-note')`)), 'FIND: nothing by that name');
await js(`document.getElementById('s9-find').dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape' }))`);
check(await until(() => js(`document.querySelectorAll('.s9-row').length > 1`)), '  Escape shows everything again');
await js(`(() => { const row = document.querySelectorAll('.s9-row.is-sample')[1], pad = document.getElementById('ctl-pad-05'), dt = new DataTransfer();
  row.dispatchEvent(new DragEvent('dragstart', { bubbles: true, dataTransfer: dt })); pad.dispatchEvent(new DragEvent('dragover', { bubbles: true, cancelable: true, dataTransfer: dt })); pad.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: dt })); row.dispatchEvent(new DragEvent('dragend', { bubbles: true })); })()`);
check(await until(async () => !(await st(4)).empty), 'a sample dragged onto pad 5 loads there');
if (await js(`!!document.querySelector('.s9-row.is-program')`)) {
  await click('.s9-row.is-program', 'left', 2); check(await until(async () => (await st(0)).program !== ''), 'a program goes on the keys'); await sleep(500);
  check(await until(async () => await lit('one-keys-program') && (await text('one-keys-program')) === 'DISK PROGRAM'), '  and KEYS play it');
  const own = (await st(0)).knobs['pad:level'].v; await click('#one-edit'); check(await until(async () => (await text('one-edit')) === 'KNOBS: PROGRAM'), 'KNOBS: PROGRAM');
  await drag('#s9-knob-pad-level', .5, .5, .5, 1.2); const prog = await engine('s9State', { pad: 0, program: true });
  check((await st(0)).knobs['pad:level'].v === own && prog.knobs['pad:level'].v < own, '  LEVEL turns the program, not the pad', [own, prog.knobs['pad:level']]); await click('#one-edit'); await shot('face-program');
}
await click('#ctl-pad-07'); await click('#s9-page-chop'); check(await until(() => js(`document.visibilityState === 'hidden'`)), 'CHOP opens the S-9 page in this window'); await sleep(900); await shot('face-chop');
say('click PADS'); check(await until(() => js(`document.visibilityState === 'visible'`)), 'PADS comes back');
check(await until(async () => (await text('s9-title')).includes('PAD 07')), '  with the same pad selected', await text('s9-title'));
check(await js(`document.querySelectorAll('.s9-row.is-sample').length > 1`), '  and the disk still open');
await click('#ctl-pad-01'); check((await text('ctl-lcd-pad')).slice(0, 6) === lcd.slice(0, 6), 'back on pad 1');
await shot('face-back');
// Slow replies: snapshots arrive 120 ms late, as in a busy DAW.
await js(`document.querySelector('.s9-row.is-sample').click()`);
await js(`(() => { const b = window.__JUCE__.backend, snaps = new Set(), emit = b.emitEvent.bind(b), back = b.emitByBackend.bind(b); window.lateN = 0; window.loads = [];
  b.emitEvent = (e, o) => { if (e === '__juce__invoke' && o.name === 'getSnapshot') snaps.add(o.resultId); if (e === '__juce__invoke' && o.name === 'seq' && o.params[0] === 's9Load') window.loads.push(o.params[1].pad); return emit(e, o); };
  b.emitByBackend = (e, s) => { let o = s; try { o = typeof s === 'string' ? JSON.parse(s) : s; } catch {} if (e === '__juce__complete' && o && snaps.delete(o.promiseId)) { window.lateN++; setTimeout(() => back(e, s), 120); } else back(e, s); }; })()`); await sleep(600);
const slow = await js(`(async () => { const sl = ms => new Promise(r => setTimeout(r, ms)), wrong = []; let n = 0;
  for (let k = 0; k < 48; k++) { const p = k % 2 ? 1 : 3, pad = document.getElementById('ctl-pad-0' + p), b = pad.getBoundingClientRect();
    const o = { bubbles: true, cancelable: true, button: 0, buttons: 1, clientX: b.x + 20, clientY: b.y + 50, pointerId: 1 };
    pad.dispatchEvent(new PointerEvent('pointerdown', o)); pad.dispatchEvent(new MouseEvent('mousedown', o)); window.dispatchEvent(new PointerEvent('pointerup', o)); window.dispatchEvent(new MouseEvent('mouseup', o)); pad.dispatchEvent(new MouseEvent('click', o));
    await sl(k * 7 % 90); window.loads.length = 0; document.getElementById('s9-topad').click();
    n++; if (window.loads.length !== 1 || window.loads[0] !== p - 1) wrong.push([p, window.loads.map(x => x + 1), k * 7 % 90]); await sl(60); } return JSON.stringify([n, wrong]); })()`);
check(JSON.parse(slow)[0] === 48 && JSON.parse(slow)[1].length === 0 && await js('window.lateN') > 10, 'busy computer: pad, then → PAD, always the pad just clicked', slow);
check(errors.length === 0, 'no script errors', errors);
say('quit'); await Promise.race([exited, sleep(9000)]);
check(out.at(-1) === 'closed cleanly', 'closes cleanly', out.at(-1));
console.log(fails ? `${fails} FAILED` : 'ALL PASSED'); host.kill(); process.exit(fails ? 1 : 0);
