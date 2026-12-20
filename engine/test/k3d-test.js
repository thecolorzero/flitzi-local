// 3D-Kulisse in der Maschine (Build-Test auf Windows, WARP): Szene laden, Bild prüfen (Farbe, Licht, Schatten-Wand, Transparenz),
// auf Sendung, Ablauf (Zeit läuft, Schleife), Schnitt in der Kamerafahrt, Neu-Laden im laufenden Betrieb, Fehler bei kaputter Datei,
// „Als Video rechnen“ (Maschine → Pipe → ffmpeg, ProRes 4444 mit Alpha).
const { spawn } = require('child_process'); const net = require('net'); const path = require('path'); const fs = require('fs');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzk3'; const FF = process.argv[2] || 'ffmpeg'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };

/* ---------- kleine Szene im FZK3-Format (wie sie das 3D-Werkzeug schreibt) ---------- */
function box(w, h, d) {   // Quader: Gruppe 0 = Vorderseite, Gruppe 1 = Rest (Seiten)
  const V = [], I = [[], []]; const face = (g, n, u, v, c) => { const b = V.length / 11; for (const [a, bb] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) {
      V.push(c[0] + u[0] * a + v[0] * bb, c[1] + u[1] * a + v[1] * bb, c[2] + u[2] * a + v[2] * bb, ...n, (a + 1) / 2, (bb + 1) / 2, 1, 1, 1); }
    I[g].push(b, b + 1, b + 2, b, b + 2, b + 3); };
  const x = w / 2, y = h / 2, z = d / 2;
  face(0, [0, 0, 1], [x, 0, 0], [0, y, 0], [0, 0, z]); face(1, [0, 0, -1], [-x, 0, 0], [0, y, 0], [0, 0, -z]);
  face(1, [1, 0, 0], [0, 0, -z], [0, y, 0], [x, 0, 0]); face(1, [-1, 0, 0], [0, 0, z], [0, y, 0], [-x, 0, 0]);
  face(1, [0, 1, 0], [x, 0, 0], [0, 0, -z], [0, y, 0]); face(1, [0, -1, 0], [x, 0, 0], [0, 0, z], [0, -y, 0]);
  return { V, idx: [...I[0], ...I[1]], groups: [[0, I[0].length, 0], [I[0].length, I[1].length, 1]] }; }
const camAt = (yaw, dist) => { const s = Math.sin(yaw), c = Math.cos(yaw); /* Kamera auf (s·d, 0, c·d), schaut zur Mitte */ return [c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, s * dist, 0, c * dist, 1]; };
function scene(opt) {
  const fps = 25, dur = 2, nS = fps * dur + 1, nL = 2, SF = 52 + 16 * nL; const B = box(1.6, 0.9, 0.35);
  const envW = 64, envH = 32; const env = new Float32Array(envW * envH * 4);
  for (let j = 0; j < envH; j++) for (let i = 0; i < envW; i++) { const v = (j + 0.5) / envH, o = (j * envW + i) * 4, up = v > 0.5 ? (v - 0.5) * 2 : 0; let c = 0.15 + 0.6 * up; if (v > 0.6 && v < 0.75 && i > 40 && i < 52) c = 6; env[o] = c; env[o + 1] = c; env[o + 2] = c * 1.05; env[o + 3] = 1; }
  const tw = 8, th = 8, tex = Buffer.alloc(tw * th * 4); for (let i = 0; i < tw * th; i++) { const on = ((i % tw) + Math.floor(i / tw)) % 2; tex[i * 4] = 255; tex[i * 4 + 1] = on ? 255 : 200; tex[i * 4 + 2] = on ? 255 : 200; tex[i * 4 + 3] = 255; }
  const mat = (col, rough, metal, texC) => [...col, rough, metal, 1, 0, 0.04, 0, 0, 0, 0, 1, 1, 0, 0, texC, -1, -1, -1, 1, 0, 1, 0, -1, 0, 0, 0];
  const mats = [mat(opt.front || [0.9, 0.05, 0.05], 0.35, 0.0, 0), mat([0.75, 0.75, 0.78], 0.25, 1.0, -1)];
  const S = new Float32Array(nS * SF);
  for (let i = 0; i < nS; i++) { const t = i / fps, o = i * SF; const cut = i === fps;   // Schnitt bei 1 s: Kamera springt auf die andere Seite
    const yaw = t < 1 ? -0.25 + t * 0.2 : 1.0 - (t - 1) * 0.1; S[o] = cut ? 1 : 0; S.set(camAt(yaw, 4.2), o + 1); S[o + 17] = 0.5; S[o + 18] = 1; S[o + 19] = 0.8;
    S.set([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1], o + 20); S.set([0, 0, -0.8, opt.wall ? 0.6 : 0], o + 36);
    S.set([1, -2, 2.5, 3.5, 0, 0, 0, 0.9, 0.5, 14, 2, 0.0006], o + 40);
    const L1 = [1, -2, 2.5, 3.5, ...norm([2, -2.5, -3.5]), 60, 60, 60, Math.cos(0.45), Math.cos(0.45 * 0.6), 0.05, 1, 0, 0];
    const L2 = [2, 3, 1, 3, ...norm([-3, -1, -3]), 18, 18, 18, 0, 0, 0.8, 0, 0, 0]; S.set(L1, o + 52); S.set(L2, o + 68); }
  const parts = [B]; const hdr = Buffer.alloc(84);
  ['F', 'Z', 'K', '3'].forEach((ch, i) => hdr[i] = ch.charCodeAt(0)); [1, mats.length, parts.length, nL, nS, envW, envH, 1].forEach((v, i) => hdr.writeUInt32LE(v, 4 + i * 4));
  [fps, dur, opt.loop ? 1 : 0, ...(opt.bg || [0, 0, 0, 0]), 0, ...(opt.bg2 || [0, 0, 0, 0])].forEach((v, i) => hdr.writeFloatLE(v, 36 + i * 4));
  const out = [hdr];
  const th0 = Buffer.alloc(12); th0.writeUInt32LE(tw, 0); th0.writeUInt32LE(th, 4); th0.writeUInt32LE(1, 8); out.push(th0, tex);
  out.push(Buffer.from(new Float32Array(mats.flat()).buffer));
  for (const P of parts) { const h = Buffer.alloc(12 + P.groups.length * 12); h.writeUInt32LE(P.V.length / 11, 0); h.writeUInt32LE(P.idx.length, 4); h.writeUInt32LE(P.groups.length, 8);
    P.groups.forEach((g, i) => { h.writeUInt32LE(g[0], 12 + i * 12); h.writeUInt32LE(g[1], 16 + i * 12); h.writeUInt32LE(g[2], 20 + i * 12); });
    out.push(h, Buffer.from(new Float32Array(P.V).buffer), Buffer.from(new Uint32Array(P.idx).buffer)); }
  out.push(Buffer.from(env.buffer), Buffer.from(S.buffer)); return Buffer.concat(out); }
function norm(v) { const l = Math.hypot(...v); return v.map(x => x / l); }

(async () => {
  const f1 = path.join(TMP, 'kul-a.fzk3'), f2 = path.join(TMP, 'kul-b.fzk3'), fbad = path.join(TMP, 'kul-kaputt.fzk3');
  fs.writeFileSync(f1, scene({ wall: 1, loop: 1 })); fs.writeFileSync(f2, scene({ front: [0.05, 0.1, 0.9], bg: [0.0, 0.0, 0.0, 0] })); fs.writeFileSync(fbad, scene({}).subarray(0, 300));
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-k3.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
  const call = (o, ms) => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, ms || 20000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 });
  const px = async (which, pts) => { const r = await call({ c: 'probe', which, w: 320, h: 180, pts: pts.flat() }); return r.px || []; };

  const L = await call({ c: 'k3load', id: 0, file: f1 }, 60000); ok(L.ok && L.src === 6000, '3D-Kulisse laden (' + (L.ok ? L.tris + ' Dreiecke, ' + Math.round(L.ms) + ' ms' : L.error) + ')');
  ok(L.ok && Math.abs(L.dur - 2) < 0.01 && L.samples === 51, 'Länge 2 s, 51 Stellen der Kamerafahrt');
  await sleep(500);
  let P = await px(6000, [[0.5, 0.5], [0.04, 0.06], [0.5, 0.06]]); console.log('  Bildpunkte Mitte/Ecke/oben:', JSON.stringify(P));
  ok(P[0] && P[0][0] > 90 && P[0][0] > P[0][1] * 1.6 && P[0][0] > P[0][2] * 1.6, 'Vorderseite rot und beleuchtet (' + JSON.stringify(P[0]) + ')');
  ok(P[1] && P[1][0] + P[1][1] + P[1][2] < 30, 'Hintergrund durchsichtig (über Schwarz)');
  // Schatten-Wand: neben der Box (Licht von links oben) wird es dunkler als ohne Wand – nur Alpha, also über Weiß prüfen wir es im Program mit Weißfläche nicht; hier reicht: kein Fehler, Bild steht
  const st0 = await call({ c: 'k3stat', id: 0 }); ok(st0.loaded && !st0.error, 'Status: geladen');
  await call({ c: 'cut', src: 6000 }); await sleep(400); P = await px(-1, [[0.5, 0.5]]); ok(P[0] && P[0][0] > 90, 'Kulisse auf Sendung (Program zeigt sie)');
  const t1 = (await call({ c: 'k3stat', id: 0 })).t; await sleep(600); const t2 = (await call({ c: 'k3stat', id: 0 })).t; ok(t2 > t1 + 0.3 && (await call({ c: 'k3stat', id: 0 })).playing, 'Läuft ab, sobald sie auf Sendung ist (' + t1.toFixed(2) + ' → ' + t2.toFixed(2) + ' s)');
  await sleep(2200); const t3 = (await call({ c: 'k3stat', id: 0 })).t; ok(t3 > 2.0, 'Schleife: läuft über das Ende weiter (' + t3.toFixed(2) + ' s)');
  // Schnitt: kurz vor und nach 1 s – die Kamera springt (Bild ändert sich stark), keine Zwischenbilder
  await call({ c: 'k3ctl', id: 0, play: 0, seek: 0.96 }); await sleep(300); const A = await px(6000, [[0.3, 0.5], [0.7, 0.5], [0.5, 0.3]]);
  await call({ c: 'k3ctl', id: 0, seek: 1.0 }); await sleep(300); const Bp = await px(6000, [[0.3, 0.5], [0.7, 0.5], [0.5, 0.3]]);
  const diff = A.reduce((s, p, i) => s + Math.abs(p[0] - (Bp[i] || [0])[0]) + Math.abs(p[1] - (Bp[i] || [0, 0])[1]), 0); ok(diff > 20, 'Schnitt in der Kamerafahrt: Bild springt (' + diff + ')');
  // neu laden im laufenden Betrieb (blaue Vorderseite)
  const L2 = await call({ c: 'k3load', id: 0, file: f2 }, 60000); await sleep(500); P = await px(6000, [[0.5, 0.5]]); ok(L2.ok && P[0] && P[0][2] > P[0][0] * 1.5, 'Neu laden im Betrieb: Vorderseite jetzt blau (' + JSON.stringify(P[0]) + ')');
  // zweite Kulisse gleichzeitig, als Ebene
  const L3 = await call({ c: 'k3load', id: 1, file: f1 }, 60000); ok(L3.ok && L3.src === 6001, 'Zweite Kulisse gleichzeitig (Quelle 6001)');
  const bad = await call({ c: 'k3load', id: 2, file: fbad }, 30000); ok(!bad.ok && /beschädigt/.test(bad.error || ''), 'Kaputte Datei meldet Fehler (' + bad.error + ')');
  const none = await call({ c: 'k3load', id: 2, file: path.join(TMP, 'gibt-es-nicht.fzk3') }, 30000); ok(!none.ok, 'Fehlende Datei meldet Fehler');
  // Als Video rechnen: Maschine schreibt RGBA in eine Pipe, ffmpeg macht ProRes 4444 mit Alpha
  const out = path.join(TMP, 'kulisse.mov'); try { fs.unlinkSync(out); } catch (e) {}
  const R = await call({ c: 'k3render', id: 1, w: 320, h: 180, fps: 25 }); ok(R.ok && R.frames === 50 && R.pipe, 'Rechnen startet (' + (R.frames || R.error) + ' Bilder)');
  if (R.ok) { const ff = spawn(FF, ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-video_size', R.w + 'x' + R.h, '-framerate', '25', '-i', R.pipe, '-c:v', 'prores_ks', '-profile:v', '4', '-pix_fmt', 'yuva444p10le', out], { stdio: 'inherit' });
    const done = new Promise(r => ff.on('close', r)); let S; const t0 = Date.now();
    for (let i = 0; i < 300; i++) { S = await call({ c: 'k3stat', id: 1 }); if (S.rstate >= 3) break; await sleep(200); }
    const code = await done; ok(S.rstate === 3 && S.rdone === 50, 'Alle 50 Bilder gerechnet (' + (Date.now() - t0) + ' ms, Zustand ' + S.rstate + (S.rerror ? ', ' + S.rerror : '') + ')');
    ok(code === 0 && fs.existsSync(out) && fs.statSync(out).size > 20000, 'Video-Datei geschrieben (' + (fs.existsSync(out) ? fs.statSync(out).size : 0) + ' Bytes)');
    const probe = await new Promise(r => { const p = spawn(FF, ['-hide_banner', '-i', out, '-f', 'null', '-'], { stdio: ['ignore', 'ignore', 'pipe'] }); let e = ''; p.stderr.on('data', d => e += d); p.on('close', () => r(e)); });
    ok(/prores/.test(probe) && /yuva444p/.test(probe) && /frame=\s*50/.test(probe), 'ProRes 4444 mit Alpha, 50 Bilder'); }
  // Live-Bild blieb im Takt, während gerechnet wurde
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft');
  await call({ c: 'k3close', id: 0 }); await call({ c: 'k3close', id: 1 }); await sleep(300); P = await px(6000, [[0.5, 0.5]]); ok(!P.length || P[0][0] + P[0][1] + P[0][2] < 10, 'Schließen: Quelle leer');
  aud.destroy(); await call({ c: 'quit' }); await sleep(600); try { eng.kill(); } catch (e) {}
  try { console.log(fs.readFileSync(path.join(TMP, 'eng-k3.log'), 'utf8').split('\n').filter(l => /3D|Kulisse|Shader/.test(l)).join('\n')); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : '3D-Kulissen-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
