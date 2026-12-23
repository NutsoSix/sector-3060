// Opens file windows from the real editor's page and checks that they belong
// to the DAW window and never block the plugin. Needs Node 22+.
//   node ui_files_test.mjs <SECTOR3060UiHost.exe> [port]
import { spawn } from 'node:child_process';
const [exe, port = '9335'] = process.argv.slice(2);
const sleep = ms => new Promise(r => setTimeout(r, ms));
// Its own temp folder: the plugin keeps its WebView2 profile there, and a DAW with the
// plugin open holds the usual one.
const { mkdtempSync, rmSync } = await import('node:fs'); const { tmpdir } = await import('node:os'); const { join } = await import('node:path');
const own = mkdtempSync(join(tmpdir(), 'uitest-'));
process.on('exit', () => { try { rmSync(own, { recursive: true, force: true }); } catch {} });
const host = spawn(exe, ['45'], { env: { ...process.env, TEMP: own, TMP: own, WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS: `--remote-debugging-port=${port}` } });
let last = ''; const out = [];
host.stdout.on('data', d => { for (const l of String(d).split(/\r?\n/)) if (l) { last = l; out.push(l); } });
const exited = new Promise(r => host.on('exit', r));
let fails = 0;
const check = (ok, what) => { console.log((ok ? '  PASS  ' : '  FAIL  ') + what + (ok ? '' : '   <- ' + last)); if (!ok) fails++; };
// The plugin embeds the generated pages: they must hold the current scripts.
{
  const { readFileSync } = await import('node:fs');
  const ui = f => readFileSync(new URL('../Source/ui/' + f, import.meta.url), 'utf8').replace(/\r\n/g, '\n').trim();
  check(ui('public/index.html').includes(ui('app.js')), 'index.html holds the current app.js');
  check(ui('public/pop.html').includes(ui('pop.js')), 'pop.html holds the current pop.js');
}
const until = async (f, ms = 6000) => { for (let t = 0; t < ms; t += 100) { if (await f()) return true; await sleep(100); } return false; };

let page;
await until(async () => { try { page = (await (await fetch(`http://127.0.0.1:${port}/json`)).json()).find(x => x.type === 'page'); } catch {} return !!page; }, 12000);
if (!page) { console.log('no page'); host.kill(); process.exit(1); }
const ws = new WebSocket(page.webSocketDebuggerUrl); await new Promise(r => ws.onopen = r);
ws.onclose = () => { for (const f of waiting.values()) f({}); waiting.clear(); };
let id = 0; const waiting = new Map();
ws.onmessage = e => { const m = JSON.parse(e.data); waiting.get(m.id)?.(m.result); waiting.delete(m.id); };
const cmd = (method, params) => new Promise(r => { waiting.set(++id, r); ws.send(JSON.stringify({ id, method, params })); });
const js = async e => (await cmd('Runtime.evaluate', { expression: e, returnByValue: true })).result?.value;
// what the page's own buttons call
const native = (name, params) => js(`window.__JUCE__.backend.emitEvent('__juce__invoke', { name: '${name}', params: ${JSON.stringify(params)}, resultId: 900000 })`);
const count = () => (last.match(/\[dialog/g) || []).length;

await until(() => js(`!!window.__JUCE__ && document.readyState === 'complete'`)); await sleep(1500);
for (const [name, params] of [['loadNamModel', []], ['chooseSampleFile', [0]]]) {
  await native(name, params);
  check(await until(() => /\[dialog [^\]]*owner=host\]/.test(last)), `${name}: the file window belongs to the DAW window`);
  check(/ front owner=host/.test(last) && await js('1+1') === 2, `${name}: in front, and the page still answers`);
  const n = count(); await native(name, params); await sleep(700);
  check(n === 1 && count() === 1, `${name}: a second click does not open a second window`);
  host.stdin.write('close\n');
  check(await until(() => last.startsWith('modal=0 hostEnabled=1') && count() === 0), `${name}: cancelled, nothing left open, DAW window usable`);
}
await native('loadNamModel', []); check(await until(() => count() === 1), 'opens again after a cancel');
host.stdin.write('quit\n');   // editor closed while a file window is open
await Promise.race([exited, sleep(8000)]);
check(out.at(-1) === 'closed cleanly', 'editor closes cleanly with a file window open');
console.log(fails ? `${fails} FAILED` : 'ALL PASSED'); host.kill(); process.exit(fails ? 1 : 0);
