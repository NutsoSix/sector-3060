// The pages inside the main window, on the real editor: chips and tabs open them
// there, OWN WINDOW moves one out, closing brings it back. Needs Node 22+.
//   node ui_pages_test.mjs <UiHost.exe> [port] [folder for screenshots]
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, existsSync } from 'node:fs';
import { tmpdir } from 'node:os'; import { join } from 'node:path';
const [exe, port = '9345', shots] = process.argv.slice(2);
const sleep = ms => new Promise(r => setTimeout(r, ms));
const own = mkdtempSync(join(tmpdir(), 'uipages-'));
process.on('exit', () => { try { rmSync(own, { recursive: true, force: true }); } catch {} });
const host = spawn(exe, ['55'], { env: { ...process.env, TEMP: own, TMP: own, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` } });
let last = ''; const out = [];
host.stdout.on('data', d => { for (const l of String(d).split(/\r?\n/)) if (l) { out.push(l); if (l.startsWith('modal=')) last = l; } });
const exited = new Promise(r => host.on('exit', r));
let fails = 0; const check = (ok, what, got) => { console.log((ok ? '  PASS  ' : '  FAIL  ') + what + (ok ? '' : '   <- ' + JSON.stringify(got ?? last))); if (!ok) fails++; };
const until = async (f, ms = 8000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return false; };
const say = l => host.stdin.write(l + '\n');
const windows = () => (last.match(/\[dialog/g) || []).length;
const targets = async () => { try { return (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).filter(x => x.type === 'page'); } catch { return []; } };
const sockets = new Map();
const js = async (t, e, press) => {
  let c = sockets.get(t.id);
  if (!c) { const ws = new WebSocket(t.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r); c = { ws, id: 0, w: new Map() };
    ws.onmessage = m => { const d = JSON.parse(m.data); c.w.get(d.id)?.(d.result); c.w.delete(d.id); }; ws.onclose = () => { for (const f of c.w.values()) f({}); }; sockets.set(t.id, c); }
  return (await new Promise(r => { c.w.set(++c.id, r); c.ws.send(JSON.stringify({ id: c.id, method: 'Runtime.evaluate', params: { expression: e, returnByValue: true } })); })).result?.value;
};
let main; await until(async () => (main = (await targets()).find(t => !t.url.includes('pop.html'))) && await js(main, `!!window.__JUCE__ && !!document.getElementById('ctl-seqwin-chip')`), 15000);
if (!main) { console.log('no page'); host.kill(); process.exit(1); }
await sleep(2500);
const chip = (id, type = 'click') => js(main, `document.getElementById('ctl-${id}').dispatchEvent(new MouseEvent('${type}',{bubbles:true,cancelable:true}))`);
const pop = async p => (await targets()).find(t => t.url.endsWith('pop.html#' + p));
const ready = async p => { const t = await pop(p); return !!t && (await js(t, `document.querySelectorAll('.app button').length`)) > 5 && await js(t, 'document.visibilityState') === 'visible'; };
const shot = async n => { if (!shots) return; const f = join(shots, n + '.png'); say('shot ' + f); await until(() => existsSync(f), 3000); await sleep(200); };
const chips = JSON.parse(await js(main, `JSON.stringify([...document.querySelectorAll('[id$="-chip"]')].map(n=>n.id.slice(4)))`));

await chip('seqwin-chip'); check(await until(() => ready('seq')), 'SEQ opens the sequencer page'); await sleep(400);
check(windows() === 0, 'in the main window, no new one');
check(await until(() => last.includes('draw=SoftwareRenderer'), 3000), 'drawn without Direct2D, which can turn black in a DAW');
await shot('seq');
say('click PROGRAM'); check(await until(() => ready('program')) && windows() === 0, 'the PROGRAM tab');
say('click ANVIL'); check(await until(() => ready('anvil')) && windows() === 0, 'the ANVIL tab');
{
  const t = await pop('anvil');
  const E = e => js(t, e);
  const state = `(window.__a = null, window.__juce__.invoke('seq', 'anvil', { pad: 0 }).then(r => window.__a = JSON.stringify(r)))`;
  const engine = async () => { await E(state + ', 0'); await until(() => E('window.__a'), 3000); return JSON.parse(await E('window.__a')); };
  check(await until(() => E(`document.querySelectorAll('.knob').length === 15 && document.querySelectorAll('.anvswitch').length === 2`)), '  15 knobs and 2 switches');
  check((await engine()).on === false, '  a pad starts with ANVIL off');
  const drag = (id, dy) => E(`(() => { const s = document.querySelector('.knob[data-id="${id}"] svg'), r = s.getBoundingClientRect(), x = r.left + 32, y = r.top + 32;
    s.setPointerCapture = () => {}; const f = (n, yy) => s.dispatchEvent(new PointerEvent(n, { bubbles: true, cancelable: true, button: 0, pointerId: 1, clientX: x, clientY: yy }));
    f('pointerdown', y); f('pointermove', y - ${dy} / 2); f('pointermove', y - ${dy}); f('pointerup', y - ${dy}); })()`);
  await drag('drive', 90); await sleep(400);
  let a = await engine();
  check(a.on === true && Math.abs(a.values.drive - 18) < 0.1, '  a dragged knob reaches the pad and switches ANVIL on', a.values);
  await E(`[...document.querySelectorAll('.anvswitch[data-id=mode] button')].find(b => b.textContent === 'HP').click()`); await sleep(300);
  a = await engine(); check(a.values.mode === 2 && Math.abs(a.values.drive - 18) < 0.1, '  the filter switch', a.values);
  await E(`document.querySelector('.knob[data-id=drive] svg').dispatchEvent(new MouseEvent('dblclick', { bubbles: true }))`); await sleep(300);
  check((await engine()).values.drive === 0, '  double-click: the default');
  await E(`document.querySelector('.knob[data-id=cutoff] .kval').click()`);
  await E(`(() => { const f = document.querySelector('.kedit'); f.value = '2.5k'; f.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' })); })()`); await sleep(300);
  check(Math.abs((await engine()).values.cutoff - 2500) < 1, '  a typed value');
  await E(`[...document.querySelectorAll('.btn')].find(b => b.textContent.startsWith('START FROM')).click()`); await sleep(200);
  await E(`[...document.querySelectorAll('.menu .item')].find(b => b.textContent === 'KICK').click()`); await sleep(500);
  a = await engine(); check(a.values.drop === 36 && a.values.dropMs === 35 && a.values.attack === 25, '  START FROM KICK', a.values);
  check(await until(() => E(`document.querySelector('.knob[data-id=drop] .kval').textContent === '+36 st' && document.querySelectorAll('.pad.anvon').length === 1`)), '  and the page shows it');
  check(await E(`document.documentElement.scrollWidth <= innerWidth && (() => { const v = document.querySelector('.center .view'); return v.scrollHeight <= v.clientHeight + 1 && v.scrollWidth <= v.clientWidth + 1; })()`), '  everything fits without scrolling',
    await E(`innerWidth + 'x' + innerHeight + ' content ' + document.querySelector('.center .view').scrollHeight + ' of ' + document.querySelector('.center .view').clientHeight`));
  await sleep(2700); await shot('anvil');
}
say('click LIBRARY'); check(await until(() => ready('library')) && windows() === 0, 'the LIBRARY tab'); await sleep(500); await shot('library');
say('click SWING'); check(await until(() => ready('swing')) && windows() === 0, 'the SWING tab');
const before = (await targets()).length;
say('click SEQUENCE'); await sleep(700); check((await targets()).length === before && await ready('seq'), 'back to SEQUENCE: the same page, not a new one');
const inside = async p => { const t = await pop(p); return js(t, 'innerWidth+"x"+innerHeight'); };
check(/^\d{3,4}x\d{3}$/.test(await inside('seq')), 'the page fills the window', await inside('seq'));
for (const [id, tab] of [['s9win-chip', 'S-9 ENGINE'], ['refsys-chip', 'REF SYS'], ['morph-chip', 'NAM MORPH'], ['stems-chip', 'AETHER NAM']])
  if (chips.includes(id)) { say('click ' + tab); await sleep(tab === 'AETHER NAM' ? 5000 : 1500); check(windows() === 0 && !out.some(l => l === 'no button ' + tab), `the ${tab} tab`); await shot(tab.replace(/\W/g, '')); }
say('click PADS'); await sleep(800); check(await js(main, 'document.visibilityState') === 'visible' && windows() === 0, 'PADS goes back'); await shot('pads');

await chip('swingwin-chip'); await until(() => ready('swing')); await sleep(400);
say('click OWN WINDOW'); check(await until(() => windows() === 1), 'OWN WINDOW opens it as its own window');
check(await until(() => ready('swing')), '  with the page in it');
await sleep(400); check(await js(main, 'document.visibilityState') === 'visible', '  and the main window shows the pads again');
await chip('swingwin-chip'); await sleep(900); check(windows() === 1 && await js(main, 'document.visibilityState') === 'visible', 'its button now brings that window up');
say('closewin'); check(await until(() => windows() === 0), 'closed');
await chip('swingwin-chip'); check(await until(() => ready('swing')) && windows() === 0, 'and then it opens in the main window again');
say('click PADS'); await sleep(500);
await chip('progwin-chip', 'contextmenu'); check(await until(() => windows() === 1), 'right-click on a button: its own window'); say('closewin'); await until(() => windows() === 0);
await chip('seqwin-chip'); await sleep(700);
say('quit'); await Promise.race([exited, sleep(9000)]);
check(out.at(-1) === 'closed cleanly', 'the plugin closes cleanly with a page open', out.at(-1));
console.log(fails ? `${fails} FAILED` : 'ALL PASSED'); host.kill(); process.exit(fails ? 1 : 0);
