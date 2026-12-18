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
  const p = spawn(FF, args, { stdio: ['pipe', 'pipe', 'pipe'] }); let err = ''; p.stderr.on('data', d => { err += d; }); p.stdout.on('data', () => {});
  await sleep(4000); try { p.stdin.write('q'); } catch (x) {} await new Promise(r => { p.on('exit', r); setTimeout(r, 5000); });
  console.log('ffmpeg stderr:', err.slice(-1500)); const sz = fs.existsSync(file) ? fs.statSync(file).size : 0; ok(sz > 20000, 'Aufnahme-Datei ' + sz + ' Byte');
  // 3) Ton-Pipe wie abEng
  await call({ c: 'audio', tone: true }); const ap = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); let got = 0; ap.on('data', d => { got += d.length; }); ap.on('error', x => console.log('Ton-Pipe Fehler:', x.message));
  await sleep(1500); ap.destroy(); ok(got > 48000, 'Ton-Pipe über net.connect: ' + got + ' Byte');
  await call({ c: 'quit' }); srv.close(); setTimeout(() => { try { eng.kill(); } catch (x) {} console.log(fails ? 'App-Wege FEHLER: ' + fails : 'App-Wege OK'); process.exit(fails ? 1 : 0); }, 800);
})().catch(e => { console.log('Abbruch:', e && e.stack || e); process.exit(1); });
