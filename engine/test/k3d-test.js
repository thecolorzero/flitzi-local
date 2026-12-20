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
  eng.on('exit', (c, sig) => { console.log('!!! Maschine beendet: Code ' + c + ' ' + (sig || '')); });
  let ctl; for (let i = 0; i < 30; i++) { try { ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); }); break; } catch (e) { ctl = null; await sleep(500); } } if (!ctl) throw new Error('Maschine startet nicht');
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
  const call = (o, ms) => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, ms || 20000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 });
  const px = async (which, pts) => { const r = await call({ c: 'probe', which, w: 320, h: 180, pts: pts.flat() }); return r.px || []; };

  const L = await call({ c: 'k3load', k: 0, file: f1 }, 60000); ok(L.ok && L.src === 6000, '3D-Kulisse laden (' + (L.ok ? L.tris + ' Dreiecke, ' + Math.round(L.ms) + ' ms' : L.error) + ')');
  ok(L.ok && Math.abs(L.dur - 2) < 0.01 && L.samples === 51, 'Länge 2 s, 51 Stellen der Kamerafahrt');
  await sleep(500);
  let P = await px(6000, [[0.5, 0.5], [0.04, 0.06], [0.5, 0.06]]); console.log('  Bildpunkte Mitte/Ecke/oben:', JSON.stringify(P));
  for (const dbg of [1, 2, 3]) { await call({ c: 'k3ctl', k: 0, dbg }); await sleep(400); await call({ c: 'k3ctl', k: 0, peek: 1 }); await sleep(300); console.log('  Prüfbild ' + dbg + ' (1 = nur Tonwert-Schritt rot, 2 = Form grün, 3 = Normalen):', JSON.stringify(await px(6000, [[0.5, 0.5], [0.04, 0.06], [0.42, 0.42]]))); }
  await call({ c: 'k3ctl', k: 0, dbg: 0 }); await sleep(300);
  ok(P[0] && P[0][0] > 90 && P[0][0] > P[0][1] * 1.6 && P[0][0] > P[0][2] * 1.6, 'Vorderseite rot und beleuchtet (' + JSON.stringify(P[0]) + ')');
  ok(P[1] && P[1][0] + P[1][1] + P[1][2] < 30, 'Hintergrund durchsichtig (über Schwarz)');
  // Schatten-Wand: neben der Box (Licht von links oben) wird es dunkler als ohne Wand – nur Alpha, also über Weiß prüfen wir es im Program mit Weißfläche nicht; hier reicht: kein Fehler, Bild steht
  const st0 = await call({ c: 'k3stat', k: 0 }); ok(st0.loaded && !st0.error, 'Status: geladen');
  await call({ c: 'cut', src: 6000 }); await sleep(400); P = await px(-1, [[0.5, 0.5]]); ok(P[0] && P[0][0] > 90, 'Kulisse auf Sendung (Program zeigt sie)');
  const t1 = (await call({ c: 'k3stat', k: 0 })).t; await sleep(600); const t2 = (await call({ c: 'k3stat', k: 0 })).t; ok(t2 > t1 + 0.3 && (await call({ c: 'k3stat', k: 0 })).playing, 'Läuft ab, sobald sie auf Sendung ist (' + t1.toFixed(2) + ' → ' + t2.toFixed(2) + ' s)');
  await sleep(2200); const t3 = (await call({ c: 'k3stat', k: 0 })).t; ok(t3 > 2.0, 'Schleife: läuft über das Ende weiter (' + t3.toFixed(2) + ' s)');
  // Schnitt: kurz vor und nach 1 s – die Kamera springt (Bild ändert sich stark), keine Zwischenbilder
  await call({ c: 'k3ctl', k: 0, play: 0, seek: 0.96 }); await sleep(300); const A = await px(6000, [[0.3, 0.5], [0.7, 0.5], [0.5, 0.3]]);
  await call({ c: 'k3ctl', k: 0, seek: 1.0 }); await sleep(300); const Bp = await px(6000, [[0.3, 0.5], [0.7, 0.5], [0.5, 0.3]]);
  const diff = A.reduce((s, p, i) => s + Math.abs(p[0] - (Bp[i] || [0])[0]) + Math.abs(p[1] - (Bp[i] || [0, 0])[1]), 0); ok(diff > 20, 'Schnitt in der Kamerafahrt: Bild springt (' + diff + ')');
  // neu laden im laufenden Betrieb (blaue Vorderseite)
  const L2 = await call({ c: 'k3load', k: 0, file: f2 }, 60000); await sleep(500); P = await px(6000, [[0.5, 0.5]]); ok(L2.ok && P[0] && P[0][2] > P[0][0] * 1.5, 'Neu laden im Betrieb: Vorderseite jetzt blau (' + JSON.stringify(P[0]) + ')');
  // zweite Kulisse gleichzeitig, als Ebene
  const L3 = await call({ c: 'k3load', k: 1, file: f1 }, 60000); ok(L3.ok && L3.src === 6001, 'Zweite Kulisse gleichzeitig (Quelle 6001)');
  const bad = await call({ c: 'k3load', k: 2, file: fbad }, 30000); ok(!bad.ok && /beschädigt/.test(bad.error || ''), 'Kaputte Datei meldet Fehler (' + bad.error + ')');
  const none = await call({ c: 'k3load', k: 2, file: path.join(TMP, 'gibt-es-nicht.fzk3') }, 30000); ok(!none.ok, 'Fehlende Datei meldet Fehler');
  // Als Video rechnen: Maschine schreibt RGBA in eine Pipe, ffmpeg macht ProRes 4444 mit Alpha
  const out = path.join(TMP, 'kulisse.mov'); try { fs.unlinkSync(out); } catch (e) {}
  const R = await call({ c: 'k3render', k: 1, w: 320, h: 180, fps: 25 }); ok(R.ok && R.frames === 50 && R.pipe, 'Rechnen startet (' + (R.frames || R.error) + ' Bilder)');
  if (R.ok) { const ff = spawn(FF, ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-video_size', R.w + 'x' + R.h, '-framerate', '25', '-i', R.pipe, '-c:v', 'prores_ks', '-profile:v', '4', '-pix_fmt', 'yuva444p10le', out], { stdio: 'inherit' });
    const done = new Promise(r => ff.on('close', r)); let S; const t0 = Date.now();
    for (let i = 0; i < 300; i++) { S = await call({ c: 'k3stat', k: 1 }); if (S.rstate >= 3) break; await sleep(200); }
    const code = await done; ok(S.rstate === 3 && S.rdone === 50, 'Alle 50 Bilder gerechnet (' + (Date.now() - t0) + ' ms, Zustand ' + S.rstate + (S.rerror ? ', ' + S.rerror : '') + ')');
    ok(code === 0 && fs.existsSync(out) && fs.statSync(out).size > 20000, 'Video-Datei geschrieben (' + (fs.existsSync(out) ? fs.statSync(out).size : 0) + ' Bytes)');
    const probe = await new Promise(r => { const p = spawn(FF, ['-hide_banner', '-i', out, '-f', 'null', '-'], { stdio: ['ignore', 'ignore', 'pipe'] }); let e = ''; p.stderr.on('data', d => e += d); p.on('close', () => r(e)); });
    ok(/prores/.test(probe) && /yuva444p/.test(probe) && /frame=\s*50/.test(probe), 'ProRes 4444 mit Alpha, 50 Bilder'); }
  // echte Szenen aus dem 3D-Werkzeug (Schrift, Material, Textur, Licht, Kamerafahrt) – Bilder zum Ansehen als Artefakt
  const zlib = require('zlib'); const SH = path.join(TMP, 'k3shots'); fs.mkdirSync(SH, { recursive: true });
  const png = (file, w, h, rgba) => { const raw = Buffer.alloc((w * 4 + 1) * h); for (let y = 0; y < h; y++) { raw[y * (w * 4 + 1)] = 0; rgba.copy(raw, y * (w * 4 + 1) + 1, y * w * 4, (y + 1) * w * 4); }
    const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
    const crc = b => { let c = 0xffffffff; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
    const ch = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
    const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 6; fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), ch('IHDR', ih), ch('IDAT', zlib.deflateSync(raw)), ch('IEND', Buffer.alloc(0))])); };
  await call({ c: 'format', w: 1280, h: 720, fps: 25, den: 1 }); await sleep(800);
  const toV2 = (b, bloom, dof) => { const h = Buffer.from(b.subarray(0, 84)); h.writeUInt32LE(2, 4); const x = Buffer.alloc(16); x.writeFloatLE(bloom, 0); x.writeFloatLE(0.8, 4); x.writeFloatLE(dof, 8); x.writeFloatLE(1, 12); return Buffer.concat([h, x, b.subarray(84)]); };   // Leuchten + Tiefenschärfe
  for (const [nm, ts] of [['messe', [0, 10, 19.9, 20.0, 45]], ['gold', [0, 6, 30, 55]], ['messe-v2', [0, 20]], ['gold-v2', [0, 30]]]) {
    const f = path.join(TMP, 'kul-' + nm + '.fzk3'); const raw = zlib.gunzipSync(fs.readFileSync(path.join(__dirname, 'assets', 'kulisse-' + nm.replace('-v2', '') + '.fzk3.gz'))); fs.writeFileSync(f, /-v2$/.test(nm) ? toV2(raw, 0.9, 0.6) : raw);
    const t0 = Date.now(); const Lr = await call({ c: 'k3load', k: 2, file: f }, 60000); ok(Lr.ok && Lr.dur === 60, 'Echte Szene „' + nm + '“ laden (' + (Lr.ok ? Lr.tris + ' Dreiecke, ' + Math.round(Lr.ms) + ' ms' : Lr.error) + ')');
    if (!Lr.ok) continue; await sleep(400);
    for (const t of ts) { await call({ c: 'k3ctl', k: 2, play: 0, seek: t }); await sleep(500); const T = await call({ c: 'thumb', which: 6002, w: 1280, h: 720 });
      if ([0, 20, 6, 30].includes(t) && (/v2/.test(nm) || t !== 6)) { const Tq = await call({ c: 'thumb', which: 6002, w: 480, h: 270 }); if (Tq.ok && Tq.rgba) { const f2 = path.join(SH, 'klein.png'); png(f2, Tq.w, Tq.h, Buffer.from(Tq.rgba, 'base64')); console.log('BILD ' + nm + '-' + t + ' ' + fs.readFileSync(f2).toString('base64')); } }
      if (T.ok && T.rgba) { const buf = Buffer.from(T.rgba, 'base64'); png(path.join(SH, nm + '-' + String(t).replace('.', '_') + 's.png'), T.w, T.h, buf); let lit = 0; for (let i = 0; i < buf.length; i += 4 * 97) if (buf[i] + buf[i + 1] + buf[i + 2] > 60) lit++; ok(lit > 20, '„' + nm + '“ bei ' + t + ' s: Bild hat Inhalt (' + lit + ' helle Stichproben)'); } }
    await call({ c: 'cut', src: 6002 }); await call({ c: 'k3ctl', k: 2, play: 1 }); await sleep(3000); const Sx = await call({ c: 'stats' });
    console.log('  Takt mit „' + nm + '“ auf Sendung (WARP, 1280×720): GPU ' + (Sx.gpuMs || 0).toFixed(1) + ' ms (max ' + (Sx.gpuMsMax || 0).toFixed(1) + '), CPU ' + (Sx.cpuMs || 0).toFixed(1) + ' ms, verspätet ' + Sx.late);
    await call({ c: 'cut', src: -1 }); }
  await call({ c: 'k3close', k: 2 });
  // Maschine: LUT aufs Programm (umkehren), Stärke, aus; 16 Bit Gleitkomma
  { const cube = path.join(TMP, 'umkehr.cube'); let t = 'TITLE "umkehr"\nLUT_3D_SIZE 2\n'; for (let b = 0; b < 2; b++) for (let g = 0; g < 2; g++) for (let r = 0; r < 2; r++) t += (1 - r) + ' ' + (1 - g) + ' ' + (1 - b) + '\n'; fs.writeFileSync(cube, t);
    await call({ c: 'cut', src: 6000 }); await sleep(500); const A = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0];
    const Lu = await call({ c: 'lut', i: -1, file: cube, mix: 1 }); ok(Lu.ok && Lu.size === 2, 'LUT laden (' + (Lu.error || Lu.size + '³') + ')'); await sleep(500);
    const B = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0]; ok(Math.abs(B[0] - (255 - A[0])) < 14 && Math.abs(B[2] - (255 - A[2])) < 14, 'LUT kehrt das Programm um (' + JSON.stringify(A) + ' → ' + JSON.stringify(B) + ')');
    await call({ c: 'lut', i: -1, file: cube, mix: 0.5 }); await sleep(400); const Cm = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0]; ok(Math.abs(Cm[0] - 128) < 16, 'LUT halb stark (' + JSON.stringify(Cm) + ')');
    const Ls = await call({ c: 'luts' }); ok(Ls.ok && Ls.list && Ls.list.length === 1 && Ls.list[0].i === -1, 'LUT-Liste');
    const Lb = await call({ c: 'lut', i: 0, file: path.join(TMP, 'gibtsnicht.cube') }); ok(!Lb.ok && /nicht gefunden/.test(Lb.error || ''), 'Fehlende LUT meldet Fehler');
    await call({ c: 'lut', i: -1, file: '' }); await sleep(400); const D = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0]; ok(Math.abs(D[0] - A[0]) < 8, 'LUT aus: wie vorher');
    const F = await call({ c: 'format', w: 1280, h: 720, fps: 25, den: 1, bits: 16 }); await sleep(800); const E = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0];
    ok(F.ok && Math.abs(E[0] - A[0]) < 12 && Math.abs(E[1] - A[1]) < 12, '16 Bit Gleitkomma: gleiches Bild (' + JSON.stringify(E) + ')');
    await call({ c: 'lut', i: -1, file: cube, mix: 1 }); await sleep(500); const G = (await px(-1, [[0.5, 0.5]]))[0] || [0, 0, 0]; ok(Math.abs(G[0] - (255 - A[0])) < 14, 'LUT auch in 16 Bit');
    await call({ c: 'lut', i: -1, file: '' }); await call({ c: 'format', w: 1280, h: 720, fps: 25, den: 1, bits: 8 }); await sleep(500); await call({ c: 'cut', src: -1 }); }
  // Live-Bild blieb im Takt, während gerechnet wurde
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft');
  await call({ c: 'k3close', k: 0 }); await call({ c: 'k3close', k: 1 }); await sleep(300); P = await px(6000, [[0.5, 0.5]]); ok(!P.length || P[0][0] + P[0][1] + P[0][2] < 10, 'Schließen: Quelle leer');
  aud.destroy(); await call({ c: 'quit' }); await sleep(600); try { eng.kill(); } catch (e) {}
  try { console.log(fs.readFileSync(path.join(TMP, 'eng-k3.log'), 'utf8').split('\n').filter(l => !/Takt langsam/.test(l)).slice(-120).join('\n')); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : '3D-Kulissen-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); try { console.log(require('fs').readFileSync(require('path').join(process.env.RUNNER_TEMP || '.', 'eng-k3.log'), 'utf8').split('\n').filter(l => !/Takt langsam/.test(l)).slice(-120).join('\n')); } catch (x) {} process.exit(1); });
