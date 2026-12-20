// Fehlersuche 3D-Kulisse: je Durchgang eine frische Maschine, einzelne Schritte abgeschaltet – welcher Schritt lässt die Grafikkarte aufgeben?
const { spawn } = require('child_process'); const net = require('net'); const path = require('path'); const fs = require('fs'); const zlib = require('zlib');
const TMP = process.env.RUNNER_TEMP || '.'; const sleep = ms => new Promise(r => setTimeout(r, ms));
const f = path.join(TMP, 'kul-probe.fzk3'); fs.writeFileSync(f, zlib.gunzipSync(fs.readFileSync(path.join(__dirname, 'assets', 'kulisse-gold.fzk3.gz'))));
const MODES = [[8 | 4 | 1 | 32, 'Tonwert rot, alle Plätze leer'], [8 | 4 | 1 | 64, 'Tonwert rot, Texturen leer'], [8 | 4 | 1 | 128, 'Tonwert rot, Umgebung leer'], [8 | 4 | 1 | 256, 'Tonwert rot, Schatten leer'], [8 | 4 | 1 | 512, 'Tonwert rot, HDR leer'], [4 | 2 | 32, 'Form grün, alles leer'], [8 | 4 | 1, 'Tonwert rot']];
(async () => {
  for (const [m, name] of MODES) {
    const PIPE = 'fzk3p' + m, LOG = path.join(TMP, 'eng-k3p-' + m + '.log');
    const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', LOG], { stdio: 'ignore' }); let dead = false; eng.on('exit', () => { dead = true; });
    let ctl; for (let i = 0; i < 30; i++) { try { ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); }); break; } catch (e) { ctl = null; await sleep(500); } }
    let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
    const call = (o, ms) => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, ms || 15000); });
    const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
    await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'k3ctl', k: 0, dbg: m });
    const L = await call({ c: 'k3load', k: 0, file: f }, 60000); await sleep(1500);
    const P = await call({ c: 'probe', which: 6000, w: 320, h: 180, pts: [0.5, 0.5, 0.3, 0.5, 0.7, 0.5] });
    await sleep(500); const log = fs.existsSync(LOG) ? fs.readFileSync(LOG, 'utf8') : ''; const removed = /entfernt|ABSTURZ/.test(log) || dead;
    console.log((removed ? 'ENTFERNT ' : 'gut     ') + 'Modus ' + m + ' (' + name + '): geladen ' + !!L.ok + ', Bildpunkte ' + JSON.stringify(P.px || P.error));
    if (removed) console.log(log.split('\n').filter(l => /D3D12|DRED|entfernt|Befehl|→|ABSTURZ/.test(l)).slice(0, 25).join('\n'));
    try { aud.destroy(); await call({ c: 'quit' }, 3000); } catch (e) {} await sleep(500); try { eng.kill(); } catch (e) {} }
  process.exit(0);
})().catch(e => { console.error(e); process.exit(1); });
