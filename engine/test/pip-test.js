// Bild-im-Bild (PiP-Layouts) auf dem Build-Rechner (WARP): Fenster aus dem Medien-Player, runde Ecken, Rahmen innen, Ausschnitt ohne Verzerren,
// Morph (Fenster fährt in neue Lage), Reinfliegen, Reihenfolge, 8 Plätze. Prüft Pixel im Program.
const { spawn, execFileSync } = require('child_process'); const net = require('net'); const fs = require('fs'); const path = require('path');
const FF = process.argv[2]; const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzpip';
const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
const f = n => path.join(TMP, n);
(async () => {
  const ff = a => execFileSync(FF, ['-hide_banner', '-loglevel', 'error', '-y', ...a], { stdio: 'inherit' });
  ff(['-f', 'lavfi', '-i', 'color=c=red:size=640x360', '-frames:v', '1', f('pip-rot.png')]);
  ff(['-f', 'lavfi', '-i', 'color=c=blue:size=640x360', '-frames:v', '1', f('pip-blau.png')]);
  // links grün, rechts gelb – zeigt, welcher Ausschnitt genommen wird
  ff(['-f', 'lavfi', '-i', 'color=c=0x00ff00:size=320x360', '-f', 'lavfi', '-i', 'color=c=yellow:size=320x360', '-filter_complex', 'hstack', '-frames:v', '1', f('pip-gg.png')]);
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-pip.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'timeout' }); } }, 20000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  const px = async (x, y) => { const r = await call({ c: 'probe', pts: [x, y] }); return r.px ? r.px[0] : null; };
  const near = (p, q, t = 40) => p && Math.abs(p[0] - q[0]) < t && Math.abs(p[1] - q[1]) < t && Math.abs(p[2] - q[2]) < t;
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'cut', src: -1 });
  for (const [p, n] of [[0, 'pip-rot.png'], [1, 'pip-blau.png'], [2, 'pip-gg.png']]) { const L = await call({ c: 'plload', p, file: f(n), end: 'hold' }); ok(L.ok, 'Bild ' + n + ' geladen'); }
  await sleep(1200);
  // 1) Fenster mit runden Ecken und grünem Rahmen
  let R = await call({ c: 'pip', slot: 0, src: 2000, x: 0.25, y: 0.25, w: 0.5, h: 0.5, r: 0.08, bw: 0.02, bc: '#00ff00', cut: 1 }); console.log('pip', JSON.stringify(R));
  ok(R.ok && R.slots === 8, '8 Plätze für Fenster'); ok(R.round === true, 'Shader für runde Ecken übersetzt');
  await sleep(600);
  const mid = await px(0.5, 0.5), corner = await px(0.252, 0.255), edge = await px(0.253, 0.5), out = await px(0.1, 0.1);
  console.log('Mitte', JSON.stringify(mid), 'Ecke', JSON.stringify(corner), 'Rand', JSON.stringify(edge), 'außen', JSON.stringify(out));
  ok(near(mid, [255, 0, 0]), 'Mitte zeigt die Quelle (rot)'); ok(near(corner, [0, 0, 0]), 'Ecke ist rund (schwarz durch)'); ok(near(edge, [0, 255, 0], 60), 'Rahmen innen grün'); ok(near(out, [0, 0, 0]), 'außerhalb schwarz');
  // 2) Ausschnitt: schmales Fenster aus grün|gelb – Mitte links (cx 0.2) zeigt grün, cx 0.8 gelb, nie verzerrt
  await call({ c: 'pip', slot: 0, src: 2002, x: 0.4, y: 0.1, w: 0.2, h: 0.8, cx: 0.2, cut: 1 }); await sleep(500);
  ok(near(await px(0.5, 0.5), [0, 255, 0]), 'Ausschnitt links: grün');
  await call({ c: 'pip', slot: 0, src: 2002, x: 0.4, y: 0.1, w: 0.2, h: 0.8, cx: 0.8, cut: 1 }); await sleep(500);
  ok(near(await px(0.5, 0.5), [255, 255, 0]), 'Ausschnitt rechts: gelb');
  // 3) Morph: Fenster fährt in 1 s auf Vollbild
  await call({ c: 'pip', slot: 0, src: 2000, x: 0.6, y: 0.6, w: 0.3, h: 0.3, cut: 1 }); await sleep(500);
  ok(near(await px(0.1, 0.1), [0, 0, 0]), 'vor dem Morph: oben links schwarz');
  await call({ c: 'pip', slot: 0, src: 2000, x: 0, y: 0, w: 1, h: 1, md: 1 }); await sleep(350); const mm = await px(0.1, 0.1); await sleep(1300); const me = await px(0.1, 0.1);
  console.log('Morph unterwegs', JSON.stringify(mm), 'Ende', JSON.stringify(me)); ok(near(mm, [0, 0, 0]), 'Morph läuft (noch nicht da)'); ok(near(me, [255, 0, 0]), 'Morph angekommen: Vollbild');
  // 4) Reihenfolge: blau (z 5) liegt über rot (z 1)
  await call({ c: 'pip', slot: 1, src: 2001, x: 0.4, y: 0.4, w: 0.2, h: 0.2, z: 5, cut: 1 }); await call({ c: 'pip', slot: 0, src: 2000, x: 0, y: 0, w: 1, h: 1, z: 1, cut: 1 }); await sleep(500);
  ok(near(await px(0.5, 0.5), [0, 0, 255]), 'Fenster mit höherem z liegt oben');
  // 5) Reinfliegen: neues Fenster startet links außerhalb und fährt rein
  await call({ c: 'pip', slot: 7, off: 1 }); await sleep(400);
  await call({ c: 'pip', slot: 7, src: 2001, x: 0.05, y: 0.05, w: 0.2, h: 0.2, z: 9, md: 0.8, fx: -0.3, fy: 0.05, fw: 0.2, fh: 0.2 }); await sleep(150); const fl = await px(0.15, 0.15); await sleep(1100); const fe = await px(0.15, 0.15);
  console.log('Reinfliegen', JSON.stringify(fl), JSON.stringify(fe)); ok(!near(fl, [0, 0, 255]), 'Fenster ist anfangs noch nicht an seinem Platz'); ok(near(fe, [0, 0, 255]), 'Fenster ist reingeflogen (Platz 8)');
  const bad = await call({ c: 'pip', slot: 8, src: 2000 }); ok(!bad.ok, 'Platz 9 gibt es nicht');
  for (let k = 0; k < 8; k++) await call({ c: 'pip', slot: k, off: 1 }); await sleep(600); ok(near(await px(0.5, 0.5), [0, 0, 0]), 'alle Fenster aus: Program wieder schwarz');
  const h = await call({ c: 'hello' }); ok(h.ok, 'Maschine läuft weiter');
  eng.kill(); console.log(fails ? fails + ' Fehler' : 'Alles OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
