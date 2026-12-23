// Clicks and scrolls through the modes on the page the plugin embeds, with the
// engine replaced by a stub that can answer late. Needs Node 22+ and Edge.
//   node ui_modes_test.mjs [port] [screenshot.png]
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os'; import { join } from 'node:path';
const [port = '9371', shot] = process.argv.slice(2);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const own = mkdtempSync(join(tmpdir(), 'uimodes-'));
const app = readFileSync(new URL('../Source/ui/app.js', import.meta.url), 'utf8').replace(/\r\n/g, '\n').trim();
const html = readFileSync(new URL('../Source/ui/public/index.html', import.meta.url), 'utf8').replace(/\r\n/g, '\n');
let fails = 0;
const check = (ok, what, got) => { console.log((ok ? '  PASS  ' : '  FAIL  ') + what + (ok ? '' : '   <- ' + JSON.stringify(got))); if (!ok) fails++; };
check(html.includes(app), 'index.html holds the current app.js', 0);

// The stub: remembers what was set, answers after window.__lag ms, and answers
// with the state from BEFORE the wait, as an engine reply already on its way does.
const stub = `
  window.__lag = 0; window.__calls = [];
  window.__JUCE__ = { initialisationData: { __juce__functions: ['getSnapshot','getGrooveState','setGrooveState','getPadState','setPadState','setPadSource','selectMatrixDest','applyGrooveLayout','setBank','rememberMatrixAmount'],
    __juce__comboBoxes: ['engine_mode','matrix_dest'], __juce__sliders: [], __juce__toggles: [] }, backend: { addEventListener: function () {}, emitEvent: function () {} } };
  var E = { groove: { grid: 1, steps: 1, ppq96: false, accent: 0, early: 0, live: false, swing: 54, swingPlayed: 54 },
            pad: { ok: true, swingMode: 0, ppqMode: 0, nudgeTicks: 0, swingPlayed: 54, padMatrixDest: 0, markers: [], trimStart: 0, trimEnd: 1 },
            combo: { engine_mode: 0, matrix_dest: 0 }, padSource: 0 };
  window.__E = E;
  var listeners = {};
  function getComboBoxState(id) {
    listeners[id] = listeners[id] || [];
    var ev = { addListener: function (f) { listeners[id].push(f); } };
    return { getChoiceIndex: function () { return E.combo[id]; }, setChoiceIndex: function (i) { E.combo[id] = i; }, valueChangedEvent: ev, propertiesChangedEvent: { addListener: function () {} } };
  }
  function getNativeFunction(name) { return function (a, b) {
    window.__calls.push([name, a, b]);
    var out = null, copy = function (x) { return JSON.parse(JSON.stringify(x)); };
    if (name === 'getSnapshot') out = { bank: 0, selectedPad: 0, engineMode: E.combo.engine_mode, padSource: E.padSource, matrixAmounts: [35,35,35,35,35,35,35,35,35,35], matrixDest: E.combo.matrix_dest };
    if (name === 'getGrooveState') out = copy(E.groove);
    if (name === 'getPadState') out = copy(E.pad);
    if (name === 'setGrooveState') { Object.assign(E.groove, a); out = copy(E.groove); }
    if (name === 'setPadState') { Object.assign(E.pad, b); out = copy(E.pad); }
    if (name === 'setPadSource') E.padSource = a;
    if (name === 'selectMatrixDest') out = { dest: a, amounts: [35,35,35,35,35,35,35,35,35,35] };
    return new Promise(function (r) { setTimeout(function () { r(out); }, window.__lag); });
  }; }
`;
// The page's own bridge is replaced; everything after it is the shipped script.
const at = html.indexOf(app); const open = html.lastIndexOf('<script', at), start = html.indexOf('>', open) + 1;
const inline = html.slice(start, at);
const page = inline.includes('getComboBoxState') ? html.slice(0, start) + stub + html.slice(at)
                                                 : html.slice(0, open) + '<script>' + stub + '</script>' + html.slice(open);
const file = join(own, 'page.html'); writeFileSync(file, page);
const edge = spawn('C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', ['--headless=new', '--disable-gpu', '--no-first-run', `--user-data-dir=${join(own, 'p')}`,
  `--remote-debugging-port=${port}`, '--window-size=1280,760', 'file:///' + file.replace(/\\/g, '/')]);
const finish = async code => { try { await cmd('Browser.close', {}); } catch {} edge.kill(); await sleep(500); try { rmSync(own, { recursive: true, force: true }); } catch {} process.exit(code); };
setTimeout(() => { console.log('  FAIL  timed out'); edge.kill(); process.exit(2); }, 60000).unref();
let t; for (let i = 0; i < 60 && !t; i++) { await sleep(250); try { t = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(x => x.type === 'page' && x.url.startsWith('file')); } catch {} }
const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
let id = 0; const waiting = new Map(); const errors = [];
ws.onmessage = e => { const m = JSON.parse(e.data); if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description ?? m.params.exceptionDetails.text); waiting.get(m.id)?.(m.result); waiting.delete(m.id); };
const cmd = (method, params) => new Promise(r => { waiting.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const js = async e => { const r = await cmd('Runtime.evaluate', { expression: e, returnByValue: true }); if (r.exceptionDetails) errors.push(e + ': ' + r.exceptionDetails.exception?.description); return r.result?.value; };
await cmd('Runtime.enable', {}); await sleep(1200);

const mouse = (type, x, y, more = {}) => cmd('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1, ...more });
const click = async (p, more) => { await mouse('mouseMoved', p.x, p.y, { button: 'none' }); await mouse('mousePressed', p.x, p.y, more); await mouse('mouseReleased', p.x, p.y, more); await sleep(80); };
const wheel = async (p, deltaY) => { await cmd('Input.dispatchMouseEvent', { type: 'mouseWheel', x: p.x, y: p.y, deltaX: 0, deltaY }); await sleep(80); };
const mid = async sel => JSON.parse(await js(`(()=>{const r=document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect();return JSON.stringify({x:r.x+r.width/2,y:r.y+r.height/2})})()`));
const cell = async (i, n, from = 0) => JSON.parse(await js(`(()=>{const r=document.getElementById('wave-canvas').getBoundingClientRect();return JSON.stringify({x:r.x+r.width*(${from}+(1-${from})*(${i}+.5)/${n}),y:r.y+r.height*.6})})()`));
const menu = async () => JSON.parse(await js(`JSON.stringify([...document.querySelectorAll('.mode-menu-item')].map(b=>b.textContent+(b.classList.contains('is-on')?'*':'')))`));
const pick = async name => click(await (async () => JSON.parse(await js(`(()=>{const r=[...document.querySelectorAll('.mode-menu-item')].find(b=>b.textContent===${JSON.stringify(name)}).getBoundingClientRect();return JSON.stringify({x:r.x+r.width/2,y:r.y+r.height/2})})()`)))());
const E = path => js(`window.__E.${path}`);
const label = i => js(`document.querySelector('#ctl-${i} .apc-flip-value').textContent`);

// matrix target
const dest = await mid('#ctl-matrix_dest');
await click(dest); let m = await menu();
check(m.length >= 7 && m[0] === 'TIMESTRETCH*', 'the matrix target shows every mode, the current one lit', m);
const inside = await js(`(()=>{const r=document.querySelector('.mode-menu').getBoundingClientRect();return r.left>=0&&r.top>=0&&r.right<=innerWidth&&r.bottom<=innerHeight&&r.height>80})()`);
check(inside, 'the menu is whole on the page', 0);
if (shot) writeFileSync(shot, Buffer.from((await cmd('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
await pick('CUTOFF'); check(await E('combo.matrix_dest') === 4 && await label('matrix_dest') === 'CUTOFF', 'one click sets CUTOFF', await E('combo.matrix_dest'));
check((await menu()).length === 0, 'and closes the menu', 0);
await click(dest); await click(dest); check((await menu()).length === 0 && await E('combo.matrix_dest') === 4, 'a second click on the control closes it, nothing changed', await menu());
await click(dest); await cmd('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }); await sleep(60);
check((await menu()).length === 0 && await E('combo.matrix_dest') === 4, 'Esc closes it, nothing changed', await menu());
await wheel(dest, -120); check(await E('combo.matrix_dest') === 3, 'wheel up: one back', await E('combo.matrix_dest'));
await wheel(dest, 120); check(await E('combo.matrix_dest') === 4, 'wheel down: one forward', await E('combo.matrix_dest'));
for (let i = 0; i < 14; i++) await wheel(dest, 120);
check(await E('combo.matrix_dest') === m.length - 1, 'the wheel stops at the last one', await E('combo.matrix_dest'));
await click(dest, { modifiers: 8 }); check(await E('combo.matrix_dest') === m.length - 2, 'shift-click: one back', await E('combo.matrix_dest'));

// engine switch, with slow answers: the label must not go back
const eng = await mid('#ctl-engine_mode'); await js('window.__lag = 150'); await sleep(250);
const was = await label('engine_mode'); await click(eng); const now = await label('engine_mode');
let back = 0; for (let i = 0; i < 20; i++) { if (await label('engine_mode') !== now) back++; await sleep(25); }
check(now !== was && back === 0, 'the engine switch changes at once and does not jump back', [was, now, back]);

// pad source chips
if (await js(`!!document.getElementById('ctl-padsrc-2')`)) {
  const lit = () => js(`[0,1,2,3,4,5,6].filter(i=>document.getElementById('ctl-padsrc-'+i).classList.contains('is-on')).join()`);
  await click(await mid('#ctl-padsrc-2')); back = 0; for (let i = 0; i < 20; i++) { if (await lit() !== '2') back++; await sleep(25); }
  check(back === 0 && await E('padSource') === 2, 'PAD SOURCE changes at once and does not jump back', [await lit(), back]);
  await wheel(await mid('#ctl-padsrc-2'), 120); check(await E('padSource') === 3 && await lit() === '3', 'the wheel steps PAD SOURCE', await E('padSource'));
}

// groove page: quick changes with slow, late answers
await js(`document.getElementById('ctl-swing').dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true}))`); await sleep(300);
await click(await cell(1, 9)); m = await menu(); check(m.join() === '8THS,16THS*,32NDS', 'GRID shows its modes', m);
await pick('8THS'); check(await E('groove.grid') === 0, 'one click back to 8THS', await E('groove.grid'));
await click(await cell(2, 9)); await pick('CLASSIC'); await click(await cell(5, 9)); await pick('CENTRE'); await sleep(400);
check(await E('groove.steps') === 2 && await E('groove.early') === 2 && await E('groove.grid') === 0, 'STEPS and EARLY set, GRID kept', await js('JSON.stringify(window.__E.groove)'));
await wheel(await cell(1, 9), 120); await wheel(await cell(1, 9), 120); await wheel(await cell(1, 9), -120); await sleep(400);
check(await E('groove.grid') === 1, 'the wheel steps GRID both ways', await E('groove.grid'));
await click(await cell(3, 9)); check(await E('groove.ppq96') === true && (await menu()).length === 0, '96 PPQ (two positions) still switches with one click', await E('groove.ppq96'));
const applied = () => js(`window.__calls.filter(c=>c[0]==='applyGrooveLayout').map(c=>c[1]).join()`);
await wheel(await cell(7, 9), 120); await click(await cell(7, 9)); m = await menu();
check(await applied() === '' && m.length === 3 && !m.join().includes('*'), 'LAYOUT: looking does not touch the pads', [await applied(), m]);
await pick('LAID BACK'); check(await applied() === '2', 'LAYOUT is applied by its name', await applied());

// pages: NAM returns to where it was opened
const on = async i => js(`document.getElementById('ctl-${i}').classList.contains('is-on')`);
await click(await mid('#ctl-env-chip')); await click(await mid('#ctl-seq-chip')); await click(await mid('#ctl-seq-chip'));
check(await on('env-chip'), 'the NAM chip goes back to ENV', 0);

// pad edit
await js(`document.getElementById('ctl-seq-chip').dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true}))`); await sleep(500);
await click(await cell(0, 3, .6)); m = await menu(); check(m.join() === 'FOLLOW*,OFF,OWN', "the pad's SWING shows its modes", m);
await pick('OFF'); await sleep(250); check(await E('pad.swingMode') === 1, 'one click sets OFF', await E('pad.swingMode'));
await wheel(await cell(2, 3, .6), 120); await wheel(await cell(2, 3, .6), 120); await sleep(400);
check(await E('pad.ppqMode') === 2 && await E('pad.swingMode') === 1, "the wheel steps the pad's 96 PPQ", await E('pad.ppqMode'));
check(errors.length === 0, 'no script errors', errors);
console.log(fails ? `${fails} FAILED` : 'ALL PASSED'); await finish(fails ? 1 : 0);
