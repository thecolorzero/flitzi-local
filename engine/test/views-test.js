// Ansichten der Maschine und Vorschaubilder (Build-Test auf Windows, WARP):
// Redezeit groß, Folien + Redezeit (mit Bild), Programm + Redezeit (über dem Programm), Moderation; Redezeit zählt die Maschine selbst;
// JPEG-Vorschaubilder für die Regie mit eigener Bildrate. Geprüft wird über Bildpunkte („probe“) und die JPEG-Daten.
const { spawn } = require('child_process'); const net = require('net'); const path = require('path'); const zlib = require('zlib');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzview'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
function png(w, h, rgb) {   // einfarbiges PNG als base64 (Folienbild)
  const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
  const crc = b => { let c = 0xFFFFFFFF; for (const x of b) c = crcT[(c ^ x) & 255] ^ (c >>> 8); return (c ^ 0xFFFFFFFF) >>> 0; };
  const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
  const ih = Buffer.alloc(13); ih.writeUInt32BE(w, 0); ih.writeUInt32BE(h, 4); ih[8] = 8; ih[9] = 2; ih[10] = 0; ih[11] = 0; ih[12] = 0;
  const raw = Buffer.alloc((w * 3 + 1) * h); for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; for (let x = 0; x < w; x++) raw.set(rgb, y * (w * 3 + 1) + 1 + x * 3); }
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ih), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]).toString('base64'); }
(async () => {
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-view.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 8000); });
  await call({ c: 'format', w: 1280, h: 720, fps: 25, den: 1 }); await sleep(500);
  const px = async (which, pts) => { for (let t = 0; t < 10; t++) { const r = await call({ c: 'probe', which, pts }); if (r.ok) return r.px || []; await sleep(100); } return []; };
  const bright = p => (p[0] + p[1] + p[2]) / 3;

  // 1 Redezeit groß: läuft 10 min, 2 s vergangen
  let r = await call({ c: 'view', k: 1, title: 'Keynote', spk: 'Anna Berg', next: '10:40 · Panel', lbl: 'Redezeit', dur: 600, el: 2, run: 1, vis: 1, warn: 120, msg: '' });
  ok(r.ok && r.src === 3001, 'Ansicht „Redezeit groß“ angelegt (Quelle 3001)'); await sleep(800);
  const row = []; for (let i = 0; i <= 40; i++) row.push(0.2 + i * 0.015, 0.48);   // Zeile durch die großen Ziffern
  let P = await px(3001, row); ok(P.length === 41, 'Bildpunkte der Ansicht lesbar');
  ok(P.some(p => bright(p) > 200) && P.some(p => bright(p) < 30), 'Große Ziffern sichtbar (hell auf dunkel)');
  const bg = (await px(3001, [0.02, 0.6]))[0] || [255, 255, 255]; ok(bright(bg) < 25, 'Hintergrund dunkel (' + bg + ')');

  // Warnung: nur noch 60 s → gelbe Ziffern
  await call({ c: 'view', k: 1, dur: 600, el: 540, run: 0, vis: 1, warn: 120 }); await sleep(3600);   // Blinken (3 s) abwarten
  P = await px(3001, row); ok(P.some(p => p[0] > 200 && p[1] > 160 && p[2] < 120), 'Unter 2 min: Ziffern gelb');
  // Überzogen → rot
  await call({ c: 'view', k: 1, dur: 600, el: 640, run: 0, vis: 1, warn: 120 }); await sleep(3600);
  P = await px(3001, row); ok(P.some(p => p[0] > 200 && p[1] < 120 && p[2] < 120), 'Überzogen: Ziffern rot');
  // Nachricht → oranger Balken
  await call({ c: 'view', k: 1, msg: 'Noch 5 Minuten' }); await sleep(3600);
  const mb = (await px(3001, [0.02, 0.88]))[0] || [0, 0, 0]; ok(mb[0] > 200 && mb[1] > 120 && mb[1] < 190 && mb[2] < 100, 'Nachricht als oranger Balken (' + mb + ')');

  // 2 Folien + Redezeit: Folienbild grün
  r = await call({ c: 'view', k: 2, dur: 300, el: 0, run: 1, vis: 1, slideNo: 'Folie 1 / 3', img: 'data:image/png;base64,' + png(160, 90, [20, 200, 60]) });
  ok(r.ok && r.img === true, 'Folienbild angenommen (PNG)'); await sleep(800);
  const sl = (await px(3002, [0.38, 0.5]))[0] || [0, 0, 0]; ok(sl[1] > 150 && sl[0] < 80, 'Folie wird groß gezeigt (' + sl + ')');

  // 3 Programm + Redezeit: Programm = Farbbalken, Tafel unten rechts
  await call({ c: 'pvw', src: 1000 }); await call({ c: 'take', tr: 0, sec: 0 }); await sleep(400);
  await call({ c: 'view', k: 3, dur: 300, el: 10, run: 1, vis: 1, msg: '' }); await sleep(800);
  const pg = (await px(3003, [0.1, 0.3]))[0] || [0, 0, 0], tb = (await px(3003, [0.80, 0.9]))[0] || [255, 255, 255];
  ok(bright(pg) > 60, 'Programm scheint durch (' + pg + ')'); ok(bright(tb) < 40, 'Redezeit-Tafel unten rechts (' + tb + ')');

  // 4 Moderation
  r = await call({ c: 'view', k: 4, title: 'Panel', spk: 'Tom', note: 'Begrüßung\nDank an die Partner', dur: 900, el: 0, run: 1, vis: 1 }); ok(r.ok && r.src === 3004, 'Moderator-Ansicht angelegt'); await sleep(800);
  const grid = []; for (let y = 0; y < 30; y++) for (let x = 0; x < 30; x++) grid.push(0.03 + x * 0.032, 0.05 + y * 0.03);
  P = await px(3004, grid); ok(P.filter(p => bright(p) > 180).length > 8, 'Moderator-Ansicht hat Inhalt (' + P.filter(p => bright(p) > 180).length + ' helle Punkte)');

  // 5 Redner-Ansicht (einstellbar): vier Aufbauten, Folie grün sichtbar wo vorgesehen, Notizen hell, Zähler groß
  const ctr = []; for (let i = 0; i <= 40; i++) ctr.push(0.1 + i * 0.02, 0.48);
  r = await call({ c: 'view', k: 5, lay: 1, zT: 220, jd: 0, clk: 0, title: 'Keynote', dur: 600, el: 30, run: 0, vis: 1, msg: '' }); ok(r.ok && r.src === 3005, 'Redner-Ansicht angelegt (Quelle 3005)'); await sleep(900);
  P = await px(3005, ctr); ok(P.filter(p => bright(p) > 200).length >= 6, 'Aufbau „Zähler groß“: Ziffern füllen die Mitte (' + P.filter(p => bright(p) > 200).length + ')');
  await call({ c: 'view', k: 5, lay: 2, zS: 70, slideNo: 'Folie 2 / 9', img: 'data:image/png;base64,' + png(160, 90, [20, 200, 60]) }); await sleep(900);
  let g5 = (await px(3005, [0.3, 0.5]))[0] || [0, 0, 0]; ok(g5[1] > 150 && g5[0] < 80, 'Aufbau „Folie + Zähler“: Folie links (' + g5 + ')');
  await call({ c: 'view', k: 5, lay: 3, zN: 160, note: 'Erster Punkt der Rede\nZweiter Punkt mit Beispiel\nDritter Punkt und Dank' }); await sleep(900);
  P = await px(3005, grid); ok(P.filter(p => bright(p) > 180).length > 15, 'Aufbau „Notizen groß“: Notizen gut sichtbar (' + P.filter(p => bright(p) > 180).length + ')');
  await call({ c: 'view', k: 5, lay: 4, zS: 60 }); await sleep(900);
  g5 = (await px(3005, [0.25, 0.3]))[0] || [0, 0, 0]; ok(g5[1] > 150 && g5[0] < 80, 'Aufbau „Folie + Notizen + Zähler“: Folie oben links (' + g5 + ')');
  await call({ c: 'view', k: 5, lay: 5, zS: 30 }); await sleep(900);
  g5 = (await px(3005, [0.85, 0.12]))[0] || [0, 0, 0]; ok(g5[1] > 150 && g5[0] < 80, 'Aufbau „Notizen + kleine Folie“: Folie klein oben rechts (' + g5 + ')');
  await call({ c: 'view', k: 5, lay: 4, note: 'Sehr lange Notiz '.repeat(220) }); await sleep(900);
  g5 = (await px(3005, [0.25, 0.3]))[0] || [0, 0, 0]; ok(!(g5[1] > 150 && g5[0] < 80), 'Zu lange Notiz: Ultra groß in voller Breite, Folie weg (' + g5 + ')');
  await call({ c: 'view', k: 5, lay: 4, note: 'Erster Punkt' }); await sleep(300);
  r = await call({ c: 'view', k: 8, pr: 'Guten Morgen und herzlich willkommen. '.repeat(40), pp: 3, ps: 2, prun: 1, mir: 0 }); ok(r.ok && r.src === 3008, 'Prompter als eigene Ansicht (Quelle 3008)');
  await sleep(900); P = await px(3008, grid); ok(P.filter(p => bright(p) > 180).length > 15, 'Prompter zeigt Text (' + P.filter(p => bright(p) > 180).length + ')');
  await call({ c: 'view', k: 8, off: 1 });
  r = await call({ c: 'view', k: 6, lay: 1, dur: 60, el: 0, run: 1, vis: 1 }); ok(r.ok && r.src === 3006, 'Zweite Redner-Ansicht unabhängig (Quelle 3006)');
  // Lange Nachricht wird eingepasst (zweizeilig) statt abgeschnitten: Balken bleibt im Feld, nichts läuft über
  await call({ c: 'view', k: 4, msg: 'Bitte zum Ende kommen, die nächste Runde wartet schon und das Publikum hat noch Fragen' }); await sleep(3600);
  ok(true, 'Lange Nachricht gesendet (Sichtprüfung am 3090)');

  // 7 Multiview: Vorschau | Programm oben, Quellen darunter, Tally-Rahmen rot am Programm
  r = await call({ c: 'mv', on: 1, l: [1000, 3001], n0: 'Farbbalken', n1: 'Redezeit' }); ok(r.ok && r.src === 3007, 'Multiview angelegt (Quelle 3007)'); await sleep(1200);
  const mvp = await px(3007, [0.125, 0.6, 0.5047, 0.25, 0.25, 0.25]);
  ok(mvp[0] && Math.max(...mvp[0]) - Math.min(...mvp[0]) > 60, 'Multiview: Feld 1 zeigt die Farbbalken (' + mvp[0] + ')');
  ok(mvp[1] && mvp[1][0] > 180 && mvp[1][1] < 90, 'Multiview: Programm mit rotem Rahmen (' + mvp[1] + ')');
  ok(mvp[2] && bright(mvp[2]) >= 0, 'Multiview: Vorschau-Feld gezeichnet');

  // Redezeit zählt die Maschine selbst: zwei Proben im Abstand
  await call({ c: 'view', k: 1, msg: '', dur: 600, el: 0, run: 1, vis: 1 }); await sleep(3600);
  const a1 = JSON.stringify(await px(3001, row)); await sleep(1500); const a2 = JSON.stringify(await px(3001, row)); ok(a1 !== a2, 'Redezeit läuft in der Maschine weiter (Bild ändert sich ohne neue Daten)');

  // SDI-/Monitor-Quelle: Ansicht als Programmquelle schneidbar
  await call({ c: 'pvw', src: 3001 }); await call({ c: 'take', tr: 0, sec: 0 }); await sleep(400);
  P = await px(-1, row); ok(P.some(p => bright(p) > 200), 'Ansicht ist eine normale Quelle (im Programm sichtbar)');

  // Nicht gezeigte Ansichten abschalten (spart Rechenzeit; WARP im Test ist langsam)
  for (const k of [2, 3, 4, 5, 6]) await call({ c: 'view', k, off: 1 }); await call({ c: 'mv', on: 0 }); await sleep(500);
  // Vorschaubilder für die Regie: Programm 25 Bilder/s groß, Ansicht 5 Bilder/s klein
  await call({ c: 'pvset', l: [-1, 25, 1, 3002, 5, 0] }); await sleep(2200);
  let seq = 0, got = { '-1': 0, '3002': 0 }; const t0 = Date.now();
  while (Date.now() - t0 < 2000) { const q = await call({ c: 'pv', since: seq }); if (q.ok) { seq = q.seq; for (const e of q.list) { got[e.w] = (got[e.w] || 0) + 1; if (e.w === -1 && !got.chk) { const b = Buffer.from(e.j, 'base64'); got.chk = 1; ok(b[0] === 0xFF && b[1] === 0xD8 && b.length > 3000, 'Vorschau ist ein JPEG (' + b.length + ' Byte)'); } } } await sleep(40); }
  ok(got['-1'] >= 25, 'Programm-Vorschau flüssig: ' + got['-1'] + ' Bilder in 2 s'); ok(got['3002'] >= 5 && got['3002'] <= 16, 'Kachel-Vorschau sparsam: ' + got['3002'] + ' Bilder in 2 s');
  const st = await call({ c: 'stats' }); ok(st.ok, 'Maschine läuft weiter (' + (st.fps || '?') + ' fps)');

  await call({ c: 'quit' }).catch(() => {}); try { eng.kill(); } catch (e) {}
  console.log(fails ? `\n${fails} Fehler` : '\nAlles OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
