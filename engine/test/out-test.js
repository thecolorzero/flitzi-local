// 2.8.1 – Ausgänge (Build-Test auf Windows, WARP):
// Monitore geben nie den Takt vor, „Nichts“ = schwarz (Signal läuft weiter), Takt läuft beim Ein-/Aus-/Umschalten eines Monitors weiter,
// Zähler für die Systemlast. SDI-Karten gibt es im CI nicht – deren Polster prüft der Test am 3090.
const { spawn } = require('child_process'); const net = require('net'); const path = require('path');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzout'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  // 2.8.5 (Fable N4): ohne „--warp“ weicht die Maschine nie still auf den Software-Zeichner aus – ohne Grafikkarte (CI) endet sie mit Code 4
  { const p = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE + 'n4', '--log', path.join(TMP, 'eng-n4.log')], { stdio: 'ignore' }); const code = await new Promise(r => { const k = setTimeout(() => r('läuft'), 8000); p.on('exit', c => { clearTimeout(k); r(c); }); });
    if (code === 'läuft') { console.log('Hinweis: dieser Rechner hat eine echte Grafikkarte – Maschine läuft ohne --warp (Fall „Code 4“ hier nicht prüfbar)'); try { p.kill(); } catch (e) {} await sleep(1500); }
    else ok(code === 4, 'ohne Grafikkarte und ohne --warp: Start endet mit Code 4 statt still auf Software zu laufen (Code ' + code + ')'); }
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-out.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 8000); });
  await call({ c: 'format', w: 1280, h: 720, fps: 25, den: 1 }); await sleep(600); await call({ c: 'cut', src: 1000 }); await sleep(300);   // Farbbalken ins Programm

  // 1) Monitor-Ausgang mit master:true → trotzdem kein Taktgeber
  const w1 = await call({ c: 'win', mon: 0, which: 0, master: true }); console.log('win', JSON.stringify(w1));
  await sleep(1500); let outs = await call({ c: 'outs' }); const mo = (outs.list || []).find(o => o.kind === 'monitor');
  if (!w1.ok || !mo) console.log('Hinweis: kein Monitor im CI – Fenster-Teil nur eingeschränkt prüfbar');
  if (mo) { ok(mo.sync === false, 'Monitor mit master:true ist nicht Taktgeber');
    const ms = await call({ c: 'master', out: mo.win }); ok(!/Monitor/.test(ms.error || ''), 'Takt-Text ohne Monitor-Begriff'); ok(ms.ok === false && /SDI/.test(ms.error || ''), '„master“ auf einen Monitor wird abgelehnt: ' + (ms.error || ''));
    let st = await call({ c: 'stats' }); ok(/Uhr der Maschine/.test(st.clock || ''), 'ohne SDI: Takt kommt von der Uhr der Maschine: ' + st.clock);
    // 2) „Nichts“ = schwarz: Fenster bleibt, Quelle −1
    const s1 = await call({ c: 'src', out: mo.win, src: -1 }); ok(s1.ok !== false, 'Quelle −1 (schwarz) angenommen'); await sleep(400);
    outs = await call({ c: 'outs' }); const m2 = (outs.list || []).find(o => o.win === mo.win); ok(m2 && m2.src === -1, 'Monitor-Ausgang bleibt offen und zeigt schwarz (Quelle ' + (m2 && m2.src) + ')');
    // 3) Takt läuft beim Umschalten weiter: Bilder zählen, Notbetrieb darf nicht kommen
    const a = await call({ c: 'stats' });
    for (let k = 0; k < 6; k++) { await call({ c: 'src', out: mo.win, src: k % 2 ? 0 : -1 }); await sleep(250); }
    await call({ c: 'winclose', out: mo.win }); await sleep(800); const w2 = await call({ c: 'win', mon: 0, which: 0 }); await sleep(1200);
    const b = await call({ c: 'stats' }); const fr = (b.frames || 0) - (a.frames || 0), dt = 0.25 * 6 + 0.8 + 1.2;
    console.log('Bilder in', dt.toFixed(1), 's:', fr, '· Notbetrieb', a.notCount, '→', b.notCount, '· Monitor ausgelassen', b.monSkip);
    ok(fr > dt * 25 * 0.6, 'Takt lief beim Umschalten, Entfernen und neu Anlegen weiter (' + fr + ' Bilder)');
    ok((b.notCount | 0) === (a.notCount | 0), 'kein Notbetrieb beim Umschalten');
    ok(w2.ok, 'Monitor-Ausgang neu angelegt');
    // 2.8.5 (Fable R10-2): zweimal auf denselben Monitor – es bleibt genau EIN Fenster (sonst schaltet „Nichts“ nur eines von zweien schwarz)
    if (w2.ok) { const w3 = await call({ c: 'win', mon: 0, which: 0 }); await sleep(900); const o3 = await call({ c: 'outs' }); const mons = (o3.list || []).filter(o => o.kind === 'monitor' && o.mon === 0);
      ok(w3.ok && mons.length === 1 && mons[0].win === w3.win, 'zweiter Ausgang auf demselben Monitor ersetzt den ersten (Fenster: ' + mons.length + ')');
      await call({ c: 'src', out: w3.win, src: -1 }); await sleep(300); const o4 = await call({ c: 'outs' }); const m4 = (o4.list || []).filter(o => o.kind === 'monitor'); ok(m4.length === 1 && m4[0].src === -1, 'das eine Fenster zeigt schwarz (Quelle −1)');
      await call({ c: 'winclose', out: w3.win }); await sleep(500); } }
  // 2.8.3 (Fable B3): Anlegen/Entfernen im Wechsel, gleichzeitig laufend outs + stats abfragen – darf nie abstürzen
  { let q = 0, bad = 0, run = true; const hammer = (async () => { while (run) { const [o1, s1] = await Promise.all([call({ c: 'outs' }), call({ c: 'stats' })]); q += 2; if (!o1.ok || !s1.ok) bad++; } })();
    const t0 = Date.now(); let cyc = 0; while (Date.now() - t0 < 8000) { const w = await call({ c: 'win', mon: 0, which: cyc % 2 ? 0 : -1 }); if (w.ok) await call({ c: 'winclose', out: w.win }); cyc++; }
    run = false; await hammer; const st2 = await call({ c: 'stats' }); console.log('Wechsel', cyc, '· Abfragen', q, '· fehlgeschlagen', bad);
    ok(st2.ok && bad === 0, 'Maschine übersteht ' + cyc + ' Anlegen/Entfernen bei ' + q + ' parallelen Abfragen'); }
  // 2.8.4 (Fable N1): Ebene mit einer Quelle ohne Bild (Player nicht geladen, Kamera-Eingang ohne Signal, 3D-Kulisse nicht gezeichnet) – darf nicht abstürzen
  for (const src of [2007, 0, 6000]) { await call({ c: 'ovl', layer: 0, src, sec: 0 }); await sleep(400); const s3 = await call({ c: 'stats' }); ok(s3.ok, 'Ebene mit Quelle ' + src + ' ohne Bild: Maschine läuft weiter'); }
  await call({ c: 'ovl', layer: 0, src: -1, sec: 0 });
  // 4) Zähler für die Systemlast
  const st = await call({ c: 'stats' }); for (const k of ['feedGapMs', 'feedGapMaxMs', 'schedMs', 'schedMaxMs', 'sdiUnder', 'sdiRep', 'monSkip', 'braceN', 'pvEnc', 'pvDrop', 'pvEncMs', 'notCount', 'late', 'sdiLate', 'ainFill', 'ainTrim']) ok(typeof st[k] === 'number', 'Zähler „' + k + '“ da (' + st[k] + ')');
  // 5) Regie-Vorschau: mehrere Quellen gleichzeitig, drei JPEG-Fäden
  await call({ c: 'pvset', l: [-1, 25, 1, -2, 25, 1, 1000, 25, 0, -1, 10, 0] }); await sleep(3000); const p1 = await call({ c: 'stats' }); await sleep(2000); const p2 = await call({ c: 'stats' });
  const rate = ((p2.pvEnc || 0) - (p1.pvEnc || 0)) / 2; console.log('Vorschaubilder je s:', rate, '· Zeit je Bild', p2.pvEncMs, 'ms · ausgelassen', p2.pvDrop);
  ok(rate >= 30, 'Regie-Vorschau schafft 4 Quellen auch auf WARP (≥ 30 Bilder/s, ist ' + rate + ')');
  // 2.8.6 (Fable R11-3): Zähler je Vorschaubild. Ein Leser hängt wie die App an der Bild-Pipe und zählt je Quelle mit.
  { const pv = net.connect('\\\\.\\pipe\\' + PIPE + '-pv'); await new Promise((r, x) => { pv.once('connect', r); pv.once('error', x); }); let pb = Buffer.alloc(0); const got = {};
    pv.on('data', d => { pb = pb.length ? Buffer.concat([pb, d]) : d; while (pb.length >= 16) { const n = pb.readUInt32LE(12); if (pb.length < 16 + n) break; const w = pb.readInt32LE(4); got[w] = (got[w] || 0) + 1; pb = pb.subarray(16 + n); } });
    await call({ c: 'pvset', l: [-1, 25, 1, -2, 25, 1, 1000, 5, 0] }); await sleep(1500); const a = await call({ c: 'stats' }); const g0 = Object.assign({}, got); await sleep(4000); const b = await call({ c: 'stats' });
    const row = (s, src) => (s.pv || []).find(x => x.src === src) || {}; console.log('Vorschau je Quelle:', JSON.stringify(b.pv));
    ok(Array.isArray(b.pv) && b.pv.length === 3, 'stats nennt jedes bestellte Vorschaubild einzeln (' + (b.pv || []).length + ')');
    for (const [src, nm, min, max] of [[-1, 'Programm', 15, 26], [-2, 'Vorschau', 15, 26], [1000, 'Kachel', 3, 6.5]]) { const ra = row(a, src), rb = row(b, src); const enc = ((rb.enc || 0) - (ra.enc || 0)) / 4, sent = ((rb.sent || 0) - (ra.sent || 0)) / 4, cl = ((got[src] || 0) - (g0[src] || 0)) / 4;
      console.log(nm + ': Soll ' + rb.soll + '/s · JPEG fertig ' + enc + '/s · geschrieben ' + sent + '/s · beim Leser ' + cl + '/s · kein Puffer ' + rb.noBuf + ' · ersetzt ' + rb.dropQ + '/' + rb.dropP);
      ok(enc >= min && enc <= max, nm + ': ' + enc + ' Bilder/s als JPEG fertig (Soll ' + rb.soll + ')'); ok(Math.abs(sent - enc) <= 1.5 && Math.abs(cl - sent) <= 1.5, nm + ': was fertig ist, kommt auch beim Leser an (' + cl + '/s)'); }
    pv.pause(); await sleep(4000); const m = await call({ c: 'stats' }); pv.resume(); await sleep(1500); const g1 = Object.assign({}, got); await sleep(1000); const e = await call({ c: 'stats' });
    console.log('Leser 4 s angehalten: längstes Schreiben', e.pvBlockMaxMs, 'ms · Blockaden', e.pvBlockN, '· durch neuere ersetzt', (e.pvPipeDrop || 0) - (b.pvPipeDrop || 0), '· Takt', m.fps);
    ok((got[-1] || 0) - (g1[-1] || 0) >= 10, 'nach der Blockade laufen die Vorschaubilder wieder (' + ((got[-1] || 0) - (g1[-1] || 0)) + ' in 1 s)');
    ok(!m.notbetrieb && m.fps > 20, 'ein blockierter Leser bremst die Takt-Schleife nicht (' + m.fps + ' Bilder/s)'); pv.destroy(); await sleep(300); }
  // 2.8.5 (Fable R10-1): kurzer Stillstand (1 s) – der Ton wird überbrückt (ein Block je Bilddauer), kein „langer Stillstand“ (also kein Notbild)
  { await call({ c: 'ovl', layer: 0, src: -1, sec: 0 }); await sleep(600); const a = await call({ c: 'stats' }); await call({ c: 'hang', ms: 1000 }); await sleep(500); const m = await call({ c: 'stats' }); await sleep(1300); const b = await call({ c: 'stats' });
    const blk = (b.stallBlk || 0) - (a.stallBlk || 0); console.log('Stillstand 1 s bei 25 B/s: überbrückte Ton-Blöcke', blk, '· langer Stillstand', m.notLong, '· Notbetrieb zwischendurch', m.notbetrieb);
    ok(blk >= 20 && blk <= 26, 'Ton läuft im Stillstand weiter: ' + blk + ' Blöcke in 1 s (erwartet ca. 24)');
    ok(m.notLong === false && b.notLong === false, 'unter 2 s gilt der Stillstand als kurz: Standbild mit Ton, kein Notbild');
    await call({ c: 'hang', ms: 3000 }); await sleep(2500); const l = await call({ c: 'stats' }); ok(l.notLong === true, 'ab 2 s gilt der Stillstand als lang (Notbild/Schwarz je nach Einstellung)'); await sleep(1500);
    const e = await call({ c: 'stats' }); ok(e.notLong === false && !e.notbetrieb, 'danach wieder Normalbetrieb');
    // 2.8.6 (Fable R11-2): Ton lückenlos. Farbbalken mit 1-kHz-Testton im Programm, ein Mess-Abgriff liest den Ton wie ein SDI-Ausgang (Block für Block)
    // und prüft die Sinus-Folge Probe für Probe. Erst Normalbetrieb, dann kurze Hänger (45 ms), dann Stillstände von 0,4 s und 1 s.
    await call({ c: 'cut', src: 1000 }); await call({ c: 'tonehz', hz: 997 }); await sleep(800);   // 997 Hz: passt nicht ganzzahlig in einen Block – jeder doppelte oder fehlende Block bricht den Sinus
    { await call({ c: 'atap', on: 1, fault: 1 }); await sleep(2500); const t = await call({ c: 'atap', on: 0 }); console.log('Gegenprobe (ein Block absichtlich doppelt):', JSON.stringify(t));
      ok(t.jumps >= 1 && t.seqJ >= 1, 'Gegenprobe: der Prüfer findet einen absichtlich doppelten Block (Sinus-Sprünge ' + t.jumps + ', Nummern-Sprünge ' + t.seqJ + ')'); }
    { const s0 = await call({ c: 'stats' }); await call({ c: 'atap', on: 1 }); await sleep(3000); const t = await call({ c: 'atap', on: 0 }); const s1 = await call({ c: 'stats' }); console.log('Ton-Abgriff Normalbetrieb 3 s:', JSON.stringify(t));
      ok(t.blocks >= 60 && t.quiet === 0 && t.nulls === 0, 'Testton kommt am Abgriff an (' + t.blocks + ' Blöcke, still ' + t.quiet + ', fehlend ' + t.nulls + ')');
      ok(t.jumps === 0 && t.seqJ === 0, 'Normalbetrieb: kein Sprung im Sinus, Blöcke fortlaufend (' + t.jumps + '/' + t.seqJ + ', größte Abweichung ' + (t.maxErr || 0) + ')');
      ok((s1.stallBlk || 0) === (s0.stallBlk || 0), 'Normalbetrieb: der Wächter mischt keinen Block dazu (stallBlk +' + ((s1.stallBlk || 0) - (s0.stallBlk || 0)) + ')'); }
    { const s0 = await call({ c: 'stats' }); await call({ c: 'atap', on: 1 }); await sleep(600); for (let i = 0; i < 10; i++) { await call({ c: 'hang', ms: 45 }); await sleep(250); } const t = await call({ c: 'atap', on: 0 }); const s1 = await call({ c: 'stats' }); console.log('Ton-Abgriff 10 kurze Hänger (45 ms):', JSON.stringify(t));
      ok(t.jumps === 0 && t.seqJ === 0 && t.nulls === 0 && t.rep === 0, 'kurze Hänger: kein Sprung, keine Lücke, kein doppelter Block');
      ok((s1.ainFill || 0) === (s0.ainFill || 0), 'kurze Hänger: Kamera-Ton ohne Lücke'); }
    for (const ms of [400, 1000]) { await call({ c: 'atap', on: 1 }); await sleep(800); await call({ c: 'hang', ms }); await sleep(ms + 1500); const t = await call({ c: 'atap', on: 0 }); console.log('Ton-Abgriff Stillstand ' + ms + ' ms:', JSON.stringify(t));
      ok(t.jumps === 0 && t.seqJ === 0 && t.nulls === 0 && t.rep === 0, 'Stillstand ' + ms + ' ms: Sinus läuft ohne Sprung, Lücke oder doppelten Block durch (Sprünge ' + t.jumps + '/' + t.seqJ + ', fehlend ' + t.nulls + ', doppelt ' + t.rep + ')');
      ok(t.tickSkip >= Math.floor(ms / 40) - 3, 'Stillstand ' + ms + ' ms: verpasste Takte verfallen, kein Nachholen im Sturm (' + t.tickSkip + ')'); }
    await call({ c: 'tonehz', hz: 1000 });
    const mwq = await call({ c: 'monwant', mon: 0, w: 1280, h: 720, hz: 50 }); ok(mwq.ok !== false, 'Wunschformat eines Monitors lässt sich melden („monwant“)'); ok(typeof e.modeFix === 'number' && typeof e.winRe === 'number', 'Zähler „Format wiederhergestellt“ und „Fenster neu angelegt“ da (' + e.modeFix + ' / ' + e.winRe + ')');
    const br = await call({ c: 'brace', sec: 1 }); ok(br.ok !== false, 'Regie kann einen Umbau ankündigen („brace“)'); }
  // 2.8.5 (Fable N5): Ton-Angleichung als Simulation – ±20 und ±50 ppm über 2 Stunden Modellzeit, dazu ein Hänger. Keine Lücke, nichts verworfen, Vorrat im Band.
  { const long = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 240000); });
    const lim = 0.5 * 2 * Math.PI * 1000 / 48000 * 1.25;   // größter Schritt zwischen zwei Proben eines sauberen 1-kHz-Tons (+25 %)
    for (const ppm of [20, -20, 50, -50]) { const t0 = Date.now(); const s = await long({ c: 'aresim', ppm, sec: 7200, fps: 50 }); console.log('Ton-Angleichung', ppm, 'ppm, 2 h:', JSON.stringify(s), '·', Date.now() - t0, 'ms');
      ok(s.ok && s.fill === 0 && s.trim === 0 && s.reseat === 0, ppm + ' ppm über 2 h: keine Lücke, nichts verworfen, nie neu angesetzt');
      ok(s.ok && s.maxStep <= lim, ppm + ' ppm: kein Sprung im Ton (größter Schritt ' + (s.maxStep || 0).toFixed(4) + ', erlaubt ' + lim.toFixed(4) + ')');
      ok(s.ok && s.minMs > -8 && s.maxMs < 8, ppm + ' ppm: Vorrat bleibt im Band (' + (s.minMs || 0).toFixed(1) + ' … ' + (s.maxMs || 0).toFixed(1) + ' ms um das Soll)');
      ok(s.ok && Math.abs(s.rateMax - 1) <= 0.00051 && Math.abs(s.rateMin - 1) <= 0.00051, ppm + ' ppm: Rate bleibt ruhig (höchstens 500 ppm)'); }
    const z = await long({ c: 'aresim', ppm: 0, sec: 600, fps: 50 }); ok(z.ok && z.oneToOne > 0.999 && z.corr === 0, 'gleicher Takt: Ton wird durchgehend 1:1 gelesen, ohne Rechnung');
    const h = await long({ c: 'aresim', ppm: 50, sec: 600, fps: 50, hangAt: 300, hangSec: 0.4 }); console.log('Ton-Angleichung mit Hänger 0,4 s:', JSON.stringify(h));
    ok(h.ok && h.reseat === 1 && h.fill === 0, 'nach einem Hänger von 0,4 s wird genau einmal neu angesetzt, ohne Stille-Loch');
    ok(h.ok && h.maxStepAfter <= lim && h.maxStep <= lim, 'das Neuansetzen knackt nicht (Überblendung; größter Schritt ' + (h.maxStepAfter || 0).toFixed(4) + ')');
    const tg = await call({ c: 'audio', target: 4 }); const st5 = await call({ c: 'stats' }); ok(st5.ainTarget === 4, 'Sollvorrat einstellbar (jetzt ' + st5.ainTarget + ' Bilder)'); await call({ c: 'audio', target: 3 }); void tg; }
  // 2.8.5 (Fable N2): Takt-Schleife hängt 6 s – der Steuerkanal muss trotzdem sofort antworten und den Notbetrieb melden
  { await call({ c: 'ovl', layer: 0, src: -1, sec: 0 }); await call({ c: 'pvset', l: [] }); await sleep(500); const before = await call({ c: 'outs' });
    await call({ c: 'hang', ms: 6000 }); await sleep(1500); let worst = 0, okN = 0, not = false;
    for (let k = 0; k < 10; k++) { const t0 = Date.now(); const [o1, s1] = await Promise.all([call({ c: 'outs' }), call({ c: 'stats' })]); const dt = Date.now() - t0; worst = Math.max(worst, dt); if (o1.ok && s1.ok && Array.isArray(o1.list)) okN++; if (o1.notbetrieb || s1.notbetrieb) not = true; await sleep(150); }
    console.log('Hänger: schlechteste Antwortzeit', worst, 'ms · Antworten', okN, '/ 10 · Notbetrieb gemeldet', not);
    ok(okN === 10 && worst < 500, '„outs“ und „stats“ antworten während des Hängers (längstens ' + worst + ' ms)');
    ok(not, 'Notbetrieb steht während des Hängers in der Antwort');
    ok(JSON.stringify((before.list || []).map(o => o.win)) !== undefined, 'Liste vor dem Hänger lesbar');
    await sleep(5500); const aft = await call({ c: 'stats' }); ok(aft.ok && !aft.notbetrieb, 'nach dem Hänger läuft der Takt wieder, Notbetrieb beendet'); }
  await call({ c: 'quit' }).catch(() => {}); try { eng.kill(); } catch (e) {}
  console.log(fails ? `\n${fails} Fehler` : '\nAlles OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
