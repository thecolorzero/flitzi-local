// App-Wege wie in main.js nachstellen (Node wie Electron-Hauptprozess):
// 1) Grafik-Ebene: net.connect auf die Grafik-Pipe, Bild schicken, an der Maschine prüfen
// 2) Aufnahme: strArgs() aus app/main.js mit Ton-Bus (TCP) → ffmpeg liest Encoder-Pipe → Datei
// 3) Ton-Pipe: net.connect liest Programm-Ton
const { spawn } = require('child_process'); const net = require('net'); const fs = require('fs'); const path = require('path');
const FF = process.argv[2]; const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzapp';
const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-app.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); if (b.id != null) b.out = b.id; b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'timeout' }); } }, 15000); });
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'cut', src: -1 });
  // 1) Grafik-Pipe wie main.js gfxOpen/gfxSend
  const g = await call({ c: 'gfx', on: true, clear: 1 }); ok(g.ok && g.pipe, 'gfx liefert Pipe ' + g.pipe);
  const s = net.connect(g.pipe); let closed = false; await new Promise((r, x) => { s.once('connect', r); s.once('error', x); }).catch(e => ok(false, 'Grafik-Pipe connect: ' + e.message)); s.on('close', () => { closed = true; }); s.on('error', e => console.log('Grafik-Pipe Fehler:', e.message));
  const Wd = 640, Hd = 360, px = Buffer.alloc(Wd * Hd * 4, 0); for (let i = 0; i < Wd * Hd; i++) { px[i * 4] = 0; px[i * 4 + 1] = 0; px[i * 4 + 2] = 200; px[i * 4 + 3] = 255; }   // BGRA: rot deckend
  const hd = Buffer.alloc(32); hd.write('FZG1', 0, 'ascii'); [0, 0, Wd, Hd, Wd, Hd, 0].forEach((v, i) => hd.writeInt32LE(v, 4 + i * 4));
  for (let k = 0; k < 5; k++) { s.write(hd); s.write(px); await sleep(100); }
  await sleep(500); ok(!closed, 'Grafik-Pipe bleibt verbunden');
  const st = await call({ c: 'gfx' }); console.log('gfx-Status', JSON.stringify(st));
  const pr = await call({ c: 'probe', pts: [0.5, 0.5] }); console.log('Probe', JSON.stringify(pr)); ok(pr.px && pr.px[0][0] > 150 && pr.px[0][2] < 60, 'Grafik liegt auf Program (rot)');
  s.destroy();
  // 2) Aufnahme wie strRun
  const src = fs.readFileSync(path.join(__dirname, '..', '..', 'app', 'main.js'), 'utf8'); const a = src.indexOf('function strArgs('), b = src.indexOf('/* ---------- Ton-Bus', a);
  const AB = { port: 0 }; const srv = net.createServer(sock => { const t = setInterval(() => { if (sock.destroyed) return clearInterval(t); sock.write(Buffer.alloc(48 * 20 * 8)); }, 20); sock.on('error', () => {}); });
  await new Promise(r => srv.listen(0, '127.0.0.1', () => { AB.port = srv.address().port; r(); }));
  const strArgs = new Function('AB', src.slice(a, b) + '; return strArgs;')(AB);
  await call({ c: 'cut', src: 1000 });
  const e = await call({ c: 'enc', src: 0 }); ok(e.ok && e.pipe, 'enc liefert Pipe ' + e.pipe);
  const file = path.join(TMP, 'app-rec.mkv'); const S = { cfg: { kind: 'file', vb: 3000, src: 0 }, file };
  const args = strArgs(S, e, 'mf'); const ci = args.indexOf('-c:v'); args.splice(ci, args.indexOf('-c:a') - ci, '-c:v', 'mpeg4', '-q:v', '5');   // Runner hat kein NVENC/MF – nur der Video-Encoder wird getauscht
  console.log('ffmpeg', args.join(' '));
  const T0 = () => (Date.now() / 1000).toFixed(3); const fix = A => A.map(x => String(x).split('%FZ_T0%').join(T0()));   // %FZ_T0% setzt sonst die Maschine (svc) beim Start ein
  const p = spawn(FF, fix(args), { stdio: ['pipe', 'pipe', 'pipe'] }); let err = ''; p.stderr.on('data', d => { err += d; }); p.stdout.on('data', () => {});
  await sleep(4000); try { p.stdin.write('q'); } catch (x) {} await new Promise(r => { p.on('exit', r); setTimeout(r, 5000); });
  console.log('ffmpeg stderr:', err.slice(-1500)); const sz = fs.existsSync(file) ? fs.statSync(file).size : 0; ok(sz > 20000, 'Aufnahme-Datei ' + sz + ' Byte');
  // 2b) Runde 7: Aufnahme mit Ton aus dem Kern (Encoder-Ton-Pipe, wie im echten Betrieb) – Ton muss in der Datei sein, Stopp mit „q“ muss die Datei sauber abschließen
  await call({ c: 'audio', tone: true }); await call({ c: 'cut', src: 1000 }); await sleep(300);
  const e2 = await call({ c: 'enc', src: 0, aud: 1 }); ok(e2.ok && e2.apipe, 'enc mit Kern-Ton liefert Ton-Pipe ' + e2.apipe);
  const file2 = path.join(TMP, 'app-rec-kern.mkv'); const S2 = { cfg: { kind: 'file', vb: 3000, src: 0 }, file: file2 };
  const args2 = strArgs(S2, e2, 'mf'); const ci2 = args2.indexOf('-c:v'); args2.splice(ci2, args2.indexOf('-c:a') - ci2, '-c:v', 'mpeg4', '-q:v', '5');
  ok(args2.includes(e2.apipe), 'ffmpeg liest den Ton aus der Kern-Pipe');
  const p2 = spawn(FF, fix(args2), { stdio: ['pipe', 'pipe', 'pipe'] }); let err2 = ''; p2.stderr.on('data', d => { err2 += d; }); p2.stdout.on('data', () => {});
  await sleep(5000); const ea = await call({ c: 'encaud', id: e2.win }); console.log('encaud', JSON.stringify(ea)); ok(ea.ok && ea.sent > 48000 && ea.peakDb > -60, 'Kern hat Ton an den Encoder geschickt (' + (ea.sent || 0) + ' Samples, Spitze ' + ea.peakDb + ' dB)');
  const tq = Date.now(); try { p2.stdin.write('q'); } catch (x) {} const code2 = await new Promise(r => { p2.on('exit', c => r(c)); setTimeout(() => r('timeout'), 15000); });
  console.log('ffmpeg (Kern-Ton) Ende', code2, 'nach', Date.now() - tq, 'ms; stderr:', err2.slice(-800));
  ok(code2 === 0, 'ffmpeg beendet sich nach „q“ von selbst (' + code2 + ', ' + (Date.now() - tq) + ' ms)'); if (code2 === 'timeout') try { p2.kill(); } catch (x) {}
  await call({ c: 'encclose', id: e2.win });
  const probe = await new Promise(r => { const q = spawn(FF, ['-hide_banner', '-i', file2, '-map', '0:a:0', '-af', 'volumedetect', '-f', 'null', '-'], { stdio: ['ignore', 'ignore', 'pipe'] }); let t = ''; q.stderr.on('data', d => { t += d; }); q.on('exit', () => r(t)); setTimeout(() => r(t), 20000); });
  const dur = /Duration: (\d+):(\d+):([\d.]+)/.exec(probe), mv = /mean_volume: (-?[\d.]+) dB/.exec(probe); console.log('Datei-Prüfung', dur && dur[0], mv && mv[0]);
  { const L = dur ? +dur[1] * 3600 + +dur[2] * 60 + +dur[3] : 0; ok(L > 3 && L < 60, 'Datei hat die richtige Länge (sauber abgeschlossen, Ton nicht auf absoluter Uhrzeit): ' + (dur ? dur[0] : 'keine')); }
  ok(mv && +mv[1] > -45, 'Ton in der Datei (Testton, mittlerer Pegel ' + (mv ? mv[1] : '?') + ' dB)');
  await call({ c: 'audio', tone: false });
  // 3) Ton-Pipe wie abEng
  await call({ c: 'audio', tone: true }); const ap = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); let got = 0; ap.on('data', d => { got += d.length; }); ap.on('error', x => console.log('Ton-Pipe Fehler:', x.message));
  await sleep(1500); ap.destroy(); ok(got > 48000, 'Ton-Pipe über net.connect: ' + got + ' Byte');
  await call({ c: 'quit' }); srv.close(); setTimeout(() => { try { eng.kill(); } catch (x) {} console.log(fails ? 'App-Wege FEHLER: ' + fails : 'App-Wege OK'); process.exit(fails ? 1 : 0); }, 800);
})().catch(e => { console.log('Abbruch:', e && e.stack || e); process.exit(1); });
