// Medien-Player der Maschine (Build-Test auf Windows, WARP):
// Testdateien mit ffmpeg erzeugen → laden → abspielen im Takt → Ton in der Summe → HOLD / LOOP / NEXT → Overlay mit Alpha.
const { spawn, execFileSync } = require('child_process'); const net = require('net'); const fs = require('fs'); const path = require('path');
const FF = process.argv[2]; const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzpl';
const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
const f = n => path.join(TMP, n);
(async () => {
  // Testdateien (LGPL-ffmpeg: mpeg4 + aac, ProRes 4444 mit Alpha, PNG)
  const ff = a => execFileSync(FF, ['-hide_banner', '-loglevel', 'error', '-y', ...a], { stdio: 'inherit' });
  ff(['-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=50:duration=3', '-f', 'lavfi', '-i', 'sine=frequency=1000:sample_rate=48000:duration=3', '-c:v', 'mpeg4', '-q:v', '4', '-c:a', 'aac', '-shortest', f('clip.mp4')]);
  ff(['-f', 'lavfi', '-i', 'color=c=red:size=640x360', '-frames:v', '1', f('rot.png')]);
  ff(['-f', 'lavfi', '-i', 'color=c=0x00FF00@0.5:size=640x360:rate=25:duration=2,format=yuva444p10le', '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le', f('alpha.mov')]);
  for (const n of ['clip.mp4', 'rot.png', 'alpha.mov']) ok(fs.existsSync(f(n)), 'Testdatei ' + n);

  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-pl.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'timeout' }); } }, 20000); });
  const pl = async p => ((await call({ c: 'pllist' })).list || []).find(x => x.p === p) || {};
  const px = async (x, y) => { const r = await call({ c: 'probe', pts: [x, y] }); return r.px ? r.px[0] : null; };
  const hello = await call({ c: 'hello' }); console.log('Maschine', JSON.stringify(hello)); ok(hello.player === true, 'FFmpeg-Bausteine geladen');
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 });

  // 1) Clip laden, aufs Program → läuft los, Bild ändert sich, Ton kommt
  const L = await call({ c: 'plload', p: 0, file: f('clip.mp4'), end: 'hold' }); console.log('plload', JSON.stringify(L));
  ok(L.ok && Math.abs(L.dur - 3) < 0.2 && L.audio, 'Clip geladen (3 s, mit Ton)');
  ok((await pl(0)).state === 'bereit', 'Clip gecued');
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); let aBytes = 0, aPeak = 0; aud.on('data', d => { aBytes += d.length; for (let i = 0; i + 4 <= d.length; i += 4) aPeak = Math.max(aPeak, Math.abs(d.readFloatLE(i))); }); aud.on('error', () => {});
  await call({ c: 'cut', src: 2000 }); await sleep(1000);
  const s1 = await pl(0); console.log('nach 1 s', JSON.stringify(s1)); ok(s1.state === 'läuft' && s1.pos > 0.6 && s1.pos < 1.6, 'läuft auf Sendung (Position ' + s1.pos + ')');
  const a1 = await px(0.5, 0.15); await sleep(400); const a2 = await px(0.5, 0.15); console.log('Bild', JSON.stringify(a1), JSON.stringify(a2));
  const t1 = await call({ c: 'thumb', w: 64, h: 36 }); await sleep(300); const t2 = await call({ c: 'thumb', w: 64, h: 36 }); ok(t1.rgba && t2.rgba && t1.rgba !== t2.rgba, 'Bild bewegt sich');
  ok(aPeak > 0.05, 'Clip-Ton in der Maschinen-Summe (Spitze ' + aPeak.toFixed(3) + ')');
  await sleep(2600); const s2 = await pl(0); console.log('am Ende', JSON.stringify(s2)); ok(s2.state === 'ende', 'HOLD am Clip-Ende');
  ok(s2.under < 15, 'kaum Nachlade-Lücken (' + s2.under + ')');
  // 2.8.6 (Fable R11-8): Ein am Ende stehender Clip startet nur bei einem echten neuen Einsatz von vorn – nicht nach FTB und nicht nach einem kurzen Umschalten
  { await call({ c: 'cut', src: -1 }); await sleep(900); await call({ c: 'cut', src: 2000 }); await sleep(500); const a = await pl(0); ok(a.state === 'ende', 'Schwarz und zurück (FTB): Clip bleibt am Ende stehen (' + a.state + ')');
    await call({ c: 'cut', src: 1000 }); await sleep(150); await call({ c: 'cut', src: 2000 }); await sleep(500); const b = await pl(0); ok(b.state === 'ende', 'nur einen Augenblick vom Programm: bleibt stehen (' + b.state + ')');
    await call({ c: 'cut', src: 1000 }); await sleep(1200); await call({ c: 'cut', src: 2000, keep: 1 }); await sleep(500); const c = await pl(0); ok(c.state !== 'läuft', 'cut mit keep: Clip startet nicht von selbst (' + c.state + ')');
    await call({ c: 'cut', src: 1000 }); await sleep(1500); await call({ c: 'cut', src: 2000 }); await sleep(700); const d = await pl(0); ok(d.state === 'läuft' && d.pos < 1.6, 'echter neuer Einsatz nach anderem Programm: startet von vorn (' + d.state + ', ' + d.pos + ')');
    await sleep(3000); ok((await pl(0)).state === 'ende', 'läuft wieder bis zum Ende'); }
  // 0.15.2 (Runde 13): nach Schwarz lag eine andere Quelle auf Sendung → echter neuer Einsatz, Clip startet von vorn
  { await call({ c: 'cut', src: -1 }); await sleep(1000); await call({ c: 'cut', src: 1000 }); await sleep(1000); await call({ c: 'cut', src: 2000 }); await sleep(600); const e = await pl(0);
    ok(e.state === 'läuft' && e.pos < 1.5, 'Schwarz → andere Quelle → Clip: startet von vorn (' + e.state + ', ' + e.pos + ')'); await sleep(3000); }

  // 1b) Runde 7: beendeten Clip neu starten – „Von vorn“ (seek 0 + play) und erneut cue + play (wie CUT auf gelaufenen Clip)
  await call({ c: 'plseek', p: 0, t: 0 }); await call({ c: 'plplay', p: 0 }); await sleep(1200); const r1 = await pl(0); console.log('Von vorn', JSON.stringify(r1));
  ok(r1.state === 'läuft' && r1.pos > 0.7 && r1.pos < 1.8, 'Von vorn: beendeter Clip läuft wieder (Position ' + r1.pos + ')');
  { const u1 = await call({ c: 'thumb', w: 64, h: 36 }); await sleep(300); const u2 = await call({ c: 'thumb', w: 64, h: 36 }); ok(u1.rgba && u2.rgba && u1.rgba !== u2.rgba, 'Von vorn: Bild bewegt sich'); }
  await sleep(2400); ok((await pl(0)).state === 'ende', 'nach Von vorn wieder Ende (HOLD)');
  await call({ c: 'plcue', p: 0 }); await call({ c: 'plplay', p: 0 }); await sleep(1200); const r2 = await pl(0); console.log('Cue+Play', JSON.stringify(r2));
  ok(r2.state === 'läuft' && r2.pos > 0.7 && r2.pos < 1.8, 'Cue + Play nach Ende: läuft von vorn (Position ' + r2.pos + ')');
  // 0.15.2 (Runde 13): Sprung mitten im Clip (LAST 10 s) – das Bild muss sofort an der neuen Stelle stehen, nicht erst am Ende
  { await call({ c: 'plcue', p: 0 }); await call({ c: 'plplay', p: 0 }); await sleep(500); await call({ c: 'plseek', p: 0, t: 1.5 }); await sleep(400); const q = await pl(0); console.log('nach Sprung', JSON.stringify(q));
    ok(q.state === 'läuft' && q.pos > 1.6 && q.pos < 2.3, 'Sprung: Position läuft ab 1,5 s (' + q.pos + ')');
    ok(q.shown >= 1.4 && Math.abs(q.shown - q.pos) < 0.4, 'Sprung: gezeigtes Bild passt zur Position (Bild ' + q.shown + ', Position ' + q.pos + ')');
    const v1 = await call({ c: 'thumb', w: 64, h: 36 }); await sleep(300); const v2 = await call({ c: 'thumb', w: 64, h: 36 }); ok(v1.rgba && v2.rgba && v1.rgba !== v2.rgba, 'Sprung: Bild bewegt sich weiter'); await sleep(1600); }
  await sleep(2400);

  // 2) LOOP: läuft über das Ende hinaus weiter
  await call({ c: 'plset', p: 0, end: 'loop' }); await call({ c: 'plplay', p: 0 }); await sleep(4000); const s3 = await pl(0); console.log('Loop', JSON.stringify(s3));
  ok(s3.state === 'läuft' && s3.pos < 3, 'LOOP läuft nahtlos weiter (Position ' + s3.pos + ')');
  { const w1 = await call({ c: 'thumb', w: 64, h: 36 }); await sleep(300); const w2 = await call({ c: 'thumb', w: 64, h: 36 }); ok(w1.rgba && w2.rgba && w1.rgba !== w2.rgba, 'LOOP: Bild bewegt sich nach dem Sprung (kein Standbild)'); }

  // 3) NEXT: nach dem Clip-Ende nimmt die Maschine selbst das Standbild (rot)
  const R = await call({ c: 'plload', p: 1, file: f('rot.png') }); ok(R.ok && R.still, 'Standbild geladen');
  await call({ c: 'plset', p: 0, end: 'next', next: 2001, tr: 0 }); await call({ c: 'plcue', p: 0 }); await call({ c: 'cut', src: -1 }); await sleep(300); await call({ c: 'cut', src: 2000 });
  await sleep(3800); const st = await call({ c: 'state' }); const pr = await px(0.5, 0.5); console.log('NEXT', JSON.stringify(st), JSON.stringify(pr));
  ok(st.program === 2001 && pr && pr[0] > 180 && pr[1] < 60, 'NEXT: Maschine hat selbst auf das Standbild geschaltet');
  ok((await pl(0)).state === 'bereit', 'abgelaufener Clip ist wieder gecued');

  // 4) Overlay mit Alpha (ProRes 4444) über Farbbalken
  const A = await call({ c: 'plload', p: 2, file: f('alpha.mov'), end: 'loop' }); ok(A.ok && A.alpha, 'ProRes 4444 mit Alpha geladen');
  await call({ c: 'cut', src: 1000 }); const b0 = await px(0.03, 0.3);
  await call({ c: 'ovl', layer: 0, src: 2002, sec: 0 }); await sleep(800); const b1 = await px(0.03, 0.3); console.log('Overlay', JSON.stringify(b0), JSON.stringify(b1));
  ok(b0 && b1 && b1[1] > b0[1] - 5 && b1[0] < b0[0] - 30 && b1[0] > 40, 'Overlay halbtransparent über Program');
  await call({ c: 'ovl', layer: 0, src: -1 });
  { const T = await call({ c: 'ovl', layer: 1, src: 2002, top: 1, sec: 0 }); ok(T.ok && T.list && T.list[1].top === true, 'Overlay 2 über der Grafik (top)'); await sleep(400);
    const b2 = await px(0.03, 0.3); ok(b2 && b2[0] < b0[0] - 30, 'Overlay über der Grafik ist im Bild'); await call({ c: 'ovl', layer: 1, src: -1, top: 0 }); }

  // 5) Ton-Geräte (WASAPI): Liste geht, falsches Gerät meldet Fehler statt abzustürzen
  const ad = await call({ c: 'adevs' }); console.log('Ton-Geräte', JSON.stringify(ad)); ok(ad.ok && Array.isArray(ad.cap) && Array.isArray(ad.ren), 'Ton-Geräte auflistbar');
  const ai = await call({ c: 'ain', k: 0, dev: '{nicht-da}', name: 'Test' }); await sleep(400); const ai2 = await call({ c: 'ain' }); console.log('ain', JSON.stringify(ai2));
  ok(ai2.ok && ai2.list && ai2.list[0] && ai2.list[0].state === 'fehler', 'unbekanntes Ton-Gerät → Fehlermeldung, Maschine läuft weiter');
  await call({ c: 'ain', k: 0, dev: '' });
  { const al = await call({ c: 'asiolist' }); console.log('ASIO-Treiber', JSON.stringify(al)); if (!al.avail) { ok(!al.ok && /nicht enthalten/.test(al.error || ''), 'Build ohne ASIO: klare Meldung, Maschine läuft weiter'); } else { ok(al.ok && Array.isArray(al.list), 'ASIO eingebaut, Treiberliste lesbar');
    const ao = await call({ c: 'asio', driver: 'Gibt Es Nicht ASIO' }); console.log('ASIO falsch', JSON.stringify(ao).slice(0, 200)); ok(ao.ok && ao.state === 'fehler' && ao.error, 'unbekannter ASIO-Treiber → Fehlermeldung, Maschine läuft weiter');
    const ac = await call({ c: 'ain', k: 9, asio: 1, ch: [0, 1], name: 'Pult 1/2' }); ok(ac.ok && ac.list.some(x => x.k === 9 && x.asio && x.state === 'fehler'), 'ASIO-Eingang ohne offenes Gerät → klarer Fehler');
    await call({ c: 'ain', k: 9, asio: 0 }); await call({ c: 'asio', driver: '' }); }
    const st = await call({ c: 'stats' }); console.log('stats', JSON.stringify(st).slice(0, 400)); ok(st.ok && st.vramTotal >= 0 && st.ramProc > 0 && st.handles > 0, 'Messwerte (VRAM, RAM, Handles) da');
    const adp = await call({ c: 'adapters' }); console.log('Grafikkarten', JSON.stringify(adp)); ok(adp.ok && Array.isArray(adp.list), 'Grafikkarten-Liste'); }
  if (ad.ren && ad.ren.length) { const am = await call({ c: 'amon', dev: '' }); console.log('Abhören', JSON.stringify(am)); await call({ c: 'amon', off: true }); }
  // 6) Grafik-Ebene über die GPU: ungültiger Handle → Rückfall-Hinweis, kein Absturz
  await call({ c: 'gfx', on: true }); const gt = await call({ c: 'gfxtex', hd: 12345, cw: 640, ch: 360 }); console.log('gfxtex', JSON.stringify(gt));
  ok(gt.ok === false && gt.fallback === true, 'GPU-Grafikweg: ungültiger Handle → Rückfall auf CPU-Weg');
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft nach den Fehlerfällen weiter');

  // 6b) HAP: direkt als GPU-Textur (kein Umwandeln), Farbe muss stimmen
  { for (const [v, c] of [['hap', 'FF8000'], ['hap_alpha', '00C0FF'], ['hap_q', '30A050']]) try { ff(['-f', 'lavfi', '-i', `color=c=0x${c}:size=640x360:rate=25:duration=2,format=rgba`, '-c:v', 'hap', '-format', v, '-chunks', '4', f(v + '.mov')]); } catch (e) { console.log('HAP-Testdatei', v, 'nicht baubar (ffmpeg ohne HAP-Encoder?)'); }
    for (const [v, c, p] of [['hap', 'FF8000', 6], ['hap_alpha', '00C0FF', 7], ['hap_q', '30A050', 8]]) { if (!fs.existsSync(f(v + '.mov'))) { console.log('HAP-Test übersprungen:', v); continue; }
      const L = await call({ c: 'plload', p, file: f(v + '.mov'), end: 'loop' }); ok(L.ok, v + ' geladen'); await call({ c: 'cut', src: 2000 + p }); await call({ c: 'plplay', p }); await sleep(700);
      const q = await px(0.5, 0.5), e = [parseInt(c.slice(0, 2), 16), parseInt(c.slice(2, 4), 16), parseInt(c.slice(4), 16)]; console.log(v, JSON.stringify(q), e);
      ok(q && Math.abs(q[0] - e[0]) < 14 && Math.abs(q[1] - e[1]) < 14 && Math.abs(q[2] - e[2]) < 14, v + ': Farbe stimmt (direkt auf der GPU)'); await call({ c: 'plclose', p }); }
    try { const lg = fs.readFileSync(path.join(TMP, 'eng-pl.log'), 'utf8'); ok(/HAP \(DXT1 direkt/.test(lg) && /HAP Q \(YCoCg/.test(lg), 'HAP lief über den GPU-Weg (laut Protokoll)'); } catch (e) {} }

  // 7) 10-Bit-Verarbeitung: Program in R10G10B10A2, 10-Bit-ProRes bleibt 10 Bit, Encoder liefert v210 an ffmpeg
  { ff(['-f', 'lavfi', '-i', 'color=c=0x3366CC:size=640x360:rate=25:duration=2', '-c:v', 'prores_ks', '-profile:v', '3', '-pix_fmt', 'yuv422p10le', f('p10.mov')]);
    await call({ c: 'ovl', layer: 0, src: -1 }); await call({ c: 'ovl', layer: 1, src: -1 });
    await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1, bits: 10 }); await sleep(600);
    const st = await call({ c: 'stats' }); ok(st.bits === 10, '10-Bit-Verarbeitung eingeschaltet');
    await call({ c: 'cut', src: 1000 }); await sleep(300); const bw = await px(0.03, 0.3); console.log('Balken 10 Bit', JSON.stringify(bw)); ok(bw && Math.abs(bw[0] - 191) < 6 && Math.abs(bw[1] - 191) < 6, 'Farbbalken in 10 Bit richtig');
    const L = await call({ c: 'plload', p: 5, file: f('p10.mov'), end: 'loop' }); ok(L.ok, '10-Bit-ProRes geladen'); await call({ c: 'cut', src: 2005 }); await call({ c: 'plplay', p: 5 }); await sleep(800);
    const cp = await px(0.5, 0.5); console.log('ProRes 10 Bit Pixel', JSON.stringify(cp)); ok(cp && Math.abs(cp[0] - 0x33) < 8 && Math.abs(cp[1] - 0x66) < 8 && Math.abs(cp[2] - 0xCC) < 8, '10-Bit-Clip: Farbe stimmt');
    const E = await call({ c: 'enc', src: 0, bits: 10 }); console.log('enc 10 Bit', JSON.stringify(E)); ok(E.ok && E.v210 === true, 'Encoder liefert v210');
    if (E.ok && E.v210) { const out = await new Promise(res => { const p = spawn(FF, ['-hide_banner', '-loglevel', 'error', '-f', 'v210', '-video_size', '640x360', '-framerate', '25', '-i', E.pipe, '-vf', 'crop=2:2:320:180,scale=in_color_matrix=bt709:out_color_matrix=bt709', '-frames:v', '1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', 'pipe:1']); const ch = []; p.stdout.on('data', d => ch.push(d)); const t = setTimeout(() => { try { p.kill(); } catch (e) {} }, 15000); p.on('exit', () => { clearTimeout(t); res(Buffer.concat(ch)); }); });
      console.log('v210 → ffmpeg', [...out.slice(0, 3)]); ok(out.length >= 3 && Math.abs(out[0] - 0x33) < 10 && Math.abs(out[1] - 0x66) < 10 && Math.abs(out[2] - 0xCC) < 10, 'v210 über die Pipe: ffmpeg liest die richtige Farbe'); }
    if (E.ok) await call({ c: 'encclose', out: E.win });
    await call({ c: 'plclose', p: 5 }); await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1, bits: 8 }); await sleep(400); ok((await call({ c: 'stats' })).bits === 8, 'zurück auf 8 Bit');
    try { const lg = fs.readFileSync(path.join(TMP, 'eng-pl.log'), 'utf8'); ok(/10 Bit RGB|16 Bit RGBA/.test(lg), 'Player hat den 10-Bit-Weg genommen'); } catch (e) {} }

  // 8) Hardware-Codec (VP9, sonst H.264 über Media Foundation): auf echter Grafikkarte D3D12-Videodekoder ohne Kopie, sonst Rückfall – Farbe muss stimmen
  { let made = ''; for (const [cv, ext] of [['libvpx-vp9', 'webm'], ['h264_mf', 'mp4']]) { try { ff(['-f', 'lavfi', '-i', 'color=c=0x3366CC:size=640x360:rate=25:duration=2', '-c:v', cv, '-pix_fmt', 'yuv420p', '-colorspace', 'bt709', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-color_range', 'tv', f('hw.' + ext)]); if (fs.existsSync(f('hw.' + ext)) && fs.statSync(f('hw.' + ext)).size > 0) { made = f('hw.' + ext); console.log('Hardware-Codec-Testclip:', cv); break; } } catch (e) {} }
    if (made) { const L = await call({ c: 'plload', p: 6, file: made, end: 'loop' }); console.log('plload hw', JSON.stringify(L)); ok(L.ok, 'VP9/H.264-Clip geladen (' + (L.zeroCopy ? 'D3D12-Videodekoder ohne Kopie' : L.hw ? 'Hardware mit Kopie' : 'Software-Rückfall – auf dem Build-Rechner ohne Grafikkarte normal') + ')');
      await call({ c: 'cut', src: 2006 }); await call({ c: 'plplay', p: 6 }); await sleep(900); const cp = await px(0.5, 0.5); console.log('VP9/H.264 Pixel', JSON.stringify(cp));
      ok(cp && Math.abs(cp[0] - 0x33) < 10 && Math.abs(cp[1] - 0x66) < 10 && Math.abs(cp[2] - 0xCC) < 10, 'VP9/H.264: Farbe stimmt');
      for (let r = 0; r < 6; r++) { await call({ c: 'plclose', p: 6 }); const L2 = await call({ c: 'plload', p: 6, file: made, end: 'loop' }); await call({ c: 'plplay', p: 6 }); await sleep(250); if (!L2.ok) { ok(false, 'Neu laden ' + r); break; } }
      ok((await call({ c: 'hello' })).ok, 'Schließen/Laden im Wechsel (Videobilder werden sauber freigegeben)'); await call({ c: 'plclose', p: 6 }); }
    else console.log('Kein VP9/H.264-Encoder im Build-ffmpeg – Test übersprungen'); }

  const list = await call({ c: 'pllist' }); console.log('Player', JSON.stringify(list));
  // 2.8.5 (Fable, R10 4d.4): Logo-Clips mit Alpha in anderen Macharten (QuickTime Animation, PNG in MOV, ProRes 4444 mit ganz durchsichtigem Rand) als Overlay –
  // am durchsichtigen Rand muss das Programm (Farbbalken) zu sehen sein, nicht Schwarz. Einmal mit 8 Bit, einmal mit 10 Bit Verarbeitung.
  { const src = 'color=c=black@0.0:size=640x360:rate=25:duration=2,format=rgba,drawbox=x=220:y=120:w=200:h=120:color=white@1.0:t=fill:replace=1';
    const kinds = [['logo-qtrle.mov', ['-c:v', 'qtrle', '-pix_fmt', 'argb']], ['logo-png.mov', ['-c:v', 'png', '-pix_fmt', 'rgba']], ['logo-4444.mov', ['-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le']], ['logo-12bit.mkv', ['-c:v', 'ffv1', '-pix_fmt', 'yuva444p12le']]];   // Runde 13: testlogo kommt als yuva444p12le aus dem Dekoder
    for (const [n, a] of kinds) try { ff(['-f', 'lavfi', '-i', src].concat(a, [f(n)])); } catch (e) { console.log('Testdatei', n, 'nicht baubar'); }
    for (const bits of [8, 10]) { await call({ c: 'ovl', layer: 0, src: -1 }); await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1, bits }); await sleep(900); await call({ c: 'cut', src: 1000 }); await sleep(300); const b0 = await px(0.03, 0.3), m0 = await px(0.5, 0.5);
      for (const [n] of kinds) { if (!fs.existsSync(f(n))) continue; const L = await call({ c: 'plload', p: 2, file: f(n), end: 'loop' }); if (!L.ok) { ok(false, n + ' lädt nicht: ' + (L.error || '')); continue; }
        await call({ c: 'plplay', p: 2 }); await call({ c: 'ovl', layer: 0, src: 2002, sec: 0 }); await sleep(900); const b1 = await px(0.03, 0.3), m1 = await px(0.5, 0.5); await call({ c: 'ovl', layer: 0, src: -1 }); await sleep(150);
        console.log(bits + ' Bit', n, 'Alpha gemeldet', L.alpha, '· Rand vorher/nachher', JSON.stringify(b0), JSON.stringify(b1), '· Mitte', JSON.stringify(m0), JSON.stringify(m1));
        ok(L.alpha === true, bits + ' Bit ' + n + ': Alpha erkannt');
        ok(b0 && b1 && Math.abs(b1[0] - b0[0]) < 12 && Math.abs(b1[1] - b0[1]) < 12 && Math.abs(b1[2] - b0[2]) < 12, bits + ' Bit ' + n + ': am durchsichtigen Rand bleibt das Programm sichtbar (kein Schwarz)');
        ok(m1 && m1[0] > 215 && m1[1] > 215 && m1[2] > 215, bits + ' Bit ' + n + ': das Logo selbst liegt deckend darüber'); } }
    await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1, bits: 8 }); await sleep(600); }
  aud.destroy(); await call({ c: 'quit' }); await sleep(800); try { eng.kill(); } catch (e) {}
  try { console.log(fs.readFileSync(path.join(TMP, 'eng-pl.log'), 'utf8').split('\n').filter(l => /Player|FFmpeg/.test(l)).slice(-20).join('\n')); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : 'Player-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
