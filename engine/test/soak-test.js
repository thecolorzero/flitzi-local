// Dauertest der Videomaschine (Windows-Build, WARP): alles gleichzeitig und immer wieder –
// Clips laden/schließen, Übergänge, Overlays, Encoder an/aus mit ffmpeg, 8/10 Bit umschalten, Vorschaubilder.
// Gemessen werden Arbeitsspeicher, Handles und Grafikspeicher der Maschine. Wächst etwas stetig, ist das ein Leck → Test schlägt fehl.
// Aufruf: node soak-test.js <ffmpeg.exe> [Minuten]
const { spawn, execFileSync } = require('child_process'); const net = require('net'); const fs = require('fs'); const path = require('path');
const FF = process.argv[2]; const MIN = +(process.argv[3] || 12); const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzsoak';
const sleep = ms => new Promise(r => setTimeout(r, ms)); const f = n => path.join(TMP, n);
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  const ff = a => { try { execFileSync(FF, ['-hide_banner', '-loglevel', 'error', '-y', ...a], { stdio: 'inherit' }); } catch (e) { console.log('Testdatei fehlgeschlagen', a.slice(-1)[0]); } };
  ff(['-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=25:duration=4', '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000:duration=4', '-c:v', 'mpeg4', '-q:v', '5', '-c:a', 'aac', '-shortest', f('s1.mp4')]);
  ff(['-f', 'lavfi', '-i', 'testsrc=size=640x360:rate=25:duration=3', '-c:v', 'prores_ks', '-profile:v', '3', '-pix_fmt', 'yuv422p10le', f('s2.mov')]);
  ff(['-f', 'lavfi', '-i', 'color=c=0x00FF00@0.6:size=640x360:rate=25:duration=2,format=yuva444p10le', '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le', f('s3.mov')]);
  ff(['-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=25:duration=3,format=rgba', '-c:v', 'hap', '-format', 'hap_q', '-chunks', '4', f('s4.mov')]);
  const files = ['s1.mp4', 's2.mov', 's3.mov', 's4.mov'].map(f).filter(x => fs.existsSync(x)); console.log('Dateien', files.length);

  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', f('eng-soak.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8');
  ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  let tmo = 0, tmoRow = 0; const TO = [];
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; const t0 = Date.now(); ctl.write(JSON.stringify(b) + '\n');
    setTimeout(() => { if (W.has(i)) { W.delete(i); tmo++; tmoRow++; TO.push(((Date.now() - T0g) / 1000).toFixed(1) + ' s: ' + JSON.stringify(o).slice(0, 120)); r({ ok: false, error: 'Zeit' }); } }, 8000);
    const w = W.get(i); W.set(i, x => { tmoRow = 0; const ms = Date.now() - t0; if (ms > 1500) console.log('langsam (' + ms + ' ms):', JSON.stringify(o).slice(0, 100)); w(x); }); });
  const T0g = Date.now();
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {});
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 });
  for (let k = 0; k < files.length; k++) await call({ c: 'plload', p: k, file: files[k], end: k % 2 ? 'loop' : 'next', next: 2000 + ((k + 1) % files.length) });
  await call({ c: 'win', mon: 0, which: 0 }).catch(() => {});

  const T0 = Date.now(), END = T0 + MIN * 60000, WARM = Math.min(3, MIN * 0.25) * 60000; const S = []; let cyc = 0, errs = 0, bits = 8, encs = 0;
  const sample = async () => { const s = await call({ c: 'stats' }); if (s && s.ok) S.push({ t: (Date.now() - T0) / 60000, ram: s.ramProc, h: s.handles, vram: s.vramProc, fps: s.fps, drop: (s.dropped || 0) + (s.late || 0) }); };
  let nextSample = 0;
  while (Date.now() < END) { cyc++; if (tmoRow >= 4) { console.log('Maschine antwortet nicht mehr – Abbruch nach Runde ' + cyc); break; }
    try {
      const k = cyc % Math.max(1, files.length);
      await call({ c: 'pvw', src: 2000 + k }); await call({ c: 'take', tr: cyc % 3 ? 1 : 2, sec: 0.4 }); await call({ c: 'plplay', p: k });
      await call({ c: 'ovl', layer: cyc % 2, src: cyc % 4 < 2 ? 2000 + ((k + 2) % files.length) : -1, top: cyc % 2, sec: 0.2 });
      await call({ c: 'probe', pts: [0.5, 0.5] });
      if (cyc % 5 === 0) { const p = cyc % files.length; await call({ c: 'plclose', p }); await call({ c: 'plload', p, file: files[p], end: 'loop' }); }   // Laden/Schließen immer wieder
      if (cyc % 9 === 0) { const e = await call({ c: 'enc', src: 0, bits: bits === 10 ? 10 : 8 }); if (e.ok) { encs++; const fp = spawn(FF, ['-hide_banner', '-loglevel', 'error', ...(e.v210 ? ['-f', 'v210'] : ['-f', 'rawvideo', '-pix_fmt', 'uyvy422']), '-video_size', '640x360', '-framerate', '25', '-i', e.pipe, '-t', '2', '-f', 'null', '-'], { stdio: 'ignore' });
          await new Promise(r => { const t = setTimeout(() => { try { fp.kill(); } catch (x) {} r(); }, 8000); fp.on('exit', () => { clearTimeout(t); r(); }); }); await call({ c: 'encclose', out: e.win }); } }
      if (cyc % 25 === 0) { bits = bits === 8 ? 10 : 8; await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1, bits }); }   // Umschalten der Tiefe baut alles neu
      if (cyc % 7 === 0) await call({ c: 'asio', driver: 'Gibt Es Nicht' });
    } catch (e) { errs++; }
    if (Date.now() >= nextSample) { await sample(); nextSample = Date.now() + 15000; }
    await sleep(400); }
  await sample(); const h = await call({ c: 'hello' }); ok(h && h.ok, 'Maschine lebt nach ' + MIN + ' Minuten Dauerlast (' + cyc + ' Runden, ' + encs + ' Encoder-Durchläufe)');
  ok(errs === 0, 'keine Ausnahmen in der Testschleife (' + errs + ')'); ok(tmo === 0, 'keine Zeitüberschreitungen (' + tmo + ')'); if (TO.length) console.log('Zeitüberschreitungen:\n' + TO.slice(0, 20).join('\n'));
  console.log('Minute;RAM MB;Handles;VRAM MB;fps;Dropped'); for (const s of S) console.log([s.t.toFixed(1), s.ram, s.h, s.vram, (s.fps || 0).toFixed(1), s.drop].join(';'));
  // Trend nach der Aufwärmzeit: Steigung (lineare Regression) und Zuwachs zwischen erstem und letztem Drittel
  const P = S.filter(s => s.t * 60000 >= WARM); if (P.length < 6) { ok(false, 'zu wenige Messpunkte'); }
  else { const slope = k => { const n = P.length, mx = P.reduce((a, s) => a + s.t, 0) / n, my = P.reduce((a, s) => a + s[k], 0) / n; let nu = 0, de = 0; for (const s of P) { nu += (s.t - mx) * (s[k] - my); de += (s.t - mx) ** 2; } return de ? nu / de * 60 : 0; };   // je Stunde
    const third = Math.max(2, Math.floor(P.length / 3)), med = a => { const b = a.slice().sort((x, y) => x - y); return b[b.length >> 1]; };
    const grow = k => med(P.slice(-third).map(s => s[k])) - med(P.slice(0, third).map(s => s[k]));
    const rs = slope('ram'), hs = slope('h'), vs = slope('vram'), rg = grow('ram'), hg = grow('h'), vg = grow('vram');
    console.log(`Trend je Stunde: RAM ${rs.toFixed(1)} MB, Handles ${hs.toFixed(1)}, VRAM ${vs.toFixed(1)} MB | Zuwachs letztes vs. erstes Drittel: RAM ${rg} MB, Handles ${hg}, VRAM ${vg} MB`);
    ok(rg < 48 && rs < 120, 'Arbeitsspeicher wächst nicht stetig (Leck-Prüfung)');
    ok(hg < 60 && hs < 200, 'Handles wachsen nicht stetig');
    ok(vg < 64 && vs < 160, 'Grafikspeicher wächst nicht stetig'); }
  aud.destroy(); await call({ c: 'quit' }); await sleep(800); try { eng.kill(); } catch (e) {}
  try { const L = fs.readFileSync(f('eng-soak.log'), 'utf8').split('\n'); console.log('Protokoll: ' + L.length + ' Zeilen'); const D = L.filter(l => /Takt langsam|Dekoder beendet|Dekoder nach/.test(l)); console.log('Diagnose-Zeilen: ' + D.length); console.log(D.slice(0, 40).join('\n')); console.log(L.slice(0, 40).join('\n')); console.log('…'); console.log(L.slice(-60).join('\n')); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : 'Dauertest OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
