// NDI-Schleife auf dem Build-Rechner: Maschine sendet Preview (Farbbalken) als NDI, empfängt das eigene Signal als NDI-Eingang,
// legt es auf Program und prüft die Farbe. Ohne NDI-Laufzeit: prüft nur, dass die Maschine sauber weiterläuft.
const { spawn } = require('child_process'); const net = require('net'); const path = require('path');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzndi'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-ndi.log')], { stdio: 'ignore', env: process.env }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 15000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  const px = async (x, y) => { const r = await call({ c: 'probe', pts: [x, y] }); return r.px ? r.px[0] : null; };
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'pvw', src: 1000 }); await call({ c: 'cut', src: -1 }); await sleep(500);

  const L = await call({ c: 'ndilist' }); console.log('ndilist', JSON.stringify(L));
  if (!L.avail) { ok(L.ok && typeof L.error === 'string', 'Ohne NDI-Laufzeit: klare Meldung, Maschine läuft (' + L.error + ')'); }
  else {
    ok(true, 'NDI-Laufzeit geladen ' + L.version);
    const O = await call({ c: 'ndiout', out: 1, name: 'Flitzi Test', src: 1, audio: -1 }); ok(O.ok, 'NDI-Sender „Flitzi Test“ (Preview = Farbbalken)');
    let full = ''; for (let t = 0; t < 40 && !full; t++) { await sleep(500); const S = await call({ c: 'ndilist' }); const f = (S.sources || []).find(s => /\(Flitzi Test\)$/.test(s.name)); if (f) full = f.name; }
    ok(!!full, 'Eigener Sender im Netz gefunden: ' + full);
    if (full) {
      const I = await call({ c: 'ndiin', k: 0, src: full, name: 'Schleife' }); ok(I.ok && I.src === 4000, 'NDI-Eingang 1 verbunden (Quelle 4000)');
      let st = null; for (let t = 0; t < 30; t++) { await sleep(500); const S = await call({ c: 'ndistate' }); st = S; const i0 = (S.ins || [])[0]; if (i0 && i0.state === 'läuft' && i0.frames > 10) break; }
      console.log('ndistate', JSON.stringify(st)); const i0 = (st.ins || [])[0] || {};
      ok(i0.state === 'läuft' && i0.w === 640 && i0.h === 360, 'Bild kommt an (' + i0.w + 'x' + i0.h + ', ' + i0.fps + ' fps, ' + i0.frames + ' Bilder)');
      ok(((st.outs || [])[0] || {}).conns >= 1 && ((st.outs || [])[0] || {}).sent > 10, 'Sender hat einen Empfänger und liefert');
      await call({ c: 'cut', src: 4000 }); await sleep(1200); const p = await px(0.03, 0.3); console.log('Program über NDI', JSON.stringify(p));
      ok(p && Math.abs(p[0] - 191) < 10 && Math.abs(p[1] - 191) < 10 && Math.abs(p[2] - 191) < 10, 'Farbbalken über NDI zurück: Farbe stimmt');
      const p2 = await px(0.95, 0.3); console.log('rechts', JSON.stringify(p2));
      const M = await call({ c: 'mixstate' }); ok((M.chans || []).some(c => c.src === 4000) || !i0.audio, 'NDI-Ton liegt als Kanal im Mischpult');
      for (let r = 0; r < 4; r++) { await call({ c: 'ndiin', k: 0, src: '' }); await call({ c: 'ndiin', k: 0, src: full }); await sleep(400); }
      ok((await call({ c: 'hello' })).ok, 'NDI-Eingang mehrfach geschlossen/geöffnet');
      await call({ c: 'cut', src: -1 }); await call({ c: 'ndiin', k: 0, src: '' }); }
    for (let r = 0; r < 3; r++) { await call({ c: 'ndiout', out: 1, close: 1 }); await sleep(200); await call({ c: 'ndiout', out: 1, name: 'Flitzi Test', src: 1 }); await sleep(300); }
    await call({ c: 'ndiout', out: 1, close: 1 }); }
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft');
  aud.destroy(); await call({ c: 'quit' }); await sleep(600); try { eng.kill(); } catch (e) {}
  try { console.log(require('fs').readFileSync(path.join(TMP, 'eng-ndi.log'), 'utf8').split('\n').filter(l => /NDI/.test(l)).slice(-12).join('\n')); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : 'NDI-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
