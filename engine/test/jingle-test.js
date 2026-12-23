// Jingle-Palette der Videomaschine (Build-Test auf Windows, WARP): Laden in den Speicher, Lautheits-Angleich, Stille am Anfang, Abspielen,
// nochmal drücken = ausblenden, Schleife, „andere weichen“, Stopp. Gemessen über den Jingle-Kanal (Quelle 5000) im Mischpult.
const { spawn } = require('child_process'); const net = require('net'); const path = require('path'); const fs = require('fs');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzjin'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
function wav(file, sec, hz, db, silence) {   // 48 kHz Stereo 16 Bit, vorne Stille
  const n = Math.round((sec + silence) * 48000), b = Buffer.alloc(44 + n * 4), a = Math.pow(10, db / 20) * 32767;
  b.write('RIFF', 0); b.writeUInt32LE(36 + n * 4, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(2, 22); b.writeUInt32LE(48000, 24); b.writeUInt32LE(192000, 28); b.writeUInt16LE(4, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(n * 4, 40);
  for (let i = 0; i < n; i++) { const v = i < silence * 48000 ? 0 : Math.round(a * Math.sin(2 * Math.PI * hz * i / 48000)); b.writeInt16LE(v, 44 + i * 4); b.writeInt16LE(v, 46 + i * 4); }
  fs.writeFileSync(file, b); }
(async () => {
  const f1 = path.join(TMP, 'jin-a.wav'), f2 = path.join(TMP, 'jin-b.wav'); wav(f1, 3, 440, -12, 0.5); wav(f2, 1, 880, -30, 0);
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-jin.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); if (W.has(o.id)) { W.get(o.id)(o); W.delete(o.id); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 8000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'audio', tone: false });
  const lvl = async () => { const S = await call({ c: 'mixstate' }); const c = (S.chans || []).find(x => x.src === 5000); return c ? c.lvl : -200; };
  const slot = async k => ((await call({ c: 'jstate', slot: k, wave: 1 })).slots || [])[0] || {};

  ok((await call({ c: 'jload', slot: 0, file: f1 })).ok && (await call({ c: 'jload', slot: 1, file: f2 })).ok, 'Zwei Jingles laden');
  let J; for (let i = 0; i < 40; i++) { J = await slot(0); if (J.state !== 'lädt') break; await sleep(100); }
  ok(J.state === 'bereit' && Math.abs(J.dur - 3.5) < 0.05, 'Jingle 1 bereit, Länge ' + J.dur + ' s');
  ok(Math.abs(J.start - 0.49) < 0.03 && J.autoStart, 'Stille am Anfang erkannt: Start bei ' + J.start + ' s');
  ok(J.wave && J.wave.length === 200, 'Wellenform für die Anzeige (200 Werte)');
  ok(J.norm < -8.5 && J.norm > -12, 'Lautheit angeglichen: ' + J.norm + ' dB auf −23 LUFS (Stereo-Sinus −12 dBFS ≈ −12,7 LUFS)');
  await sleep(300); const J2 = await slot(1); ok(J2.state === 'bereit' && J2.norm > 5, 'Leiser Jingle wird angehoben (' + J2.norm + ' dB)');

  await call({ c: 'jcfg', slot: 0, fout: 0.3 }); ok((await call({ c: 'jplay', slot: 0 })).play === true, 'Abspielen'); await sleep(600);
  let L = await lvl(); ok(L > -30 && L < -16, 'Jingle-Kanal im Mischpult hat Pegel (' + L + ' dBFS)');
  J = await slot(0); ok(J.play && J.left > 2 && J.left < 3, 'Restzeit läuft (' + J.left + ' s)');
  await call({ c: 'jplay', slot: 0 }); await sleep(700); J = await slot(0); ok(!J.play, 'Nochmal drücken blendet aus und stoppt');
  await call({ c: 'jcfg', slot: 0, mode: 1, end: 1.0 }); await call({ c: 'jplay', slot: 0 }); await sleep(1500); J = await slot(0); ok(J.play, 'Schleife läuft über das Ende hinaus');
  await call({ c: 'jcfg', slot: 1, fout: 0.2 }); await call({ c: 'jplay', slot: 1 }); await sleep(800); ok(!(await slot(0)).play, 'Neuer Jingle: der alte weicht (blendet aus)');
  await call({ c: 'jcfg', slot: 0, mode: 0, end: 0 }); await call({ c: 'jplay', slot: 0 }); await sleep(300); await call({ c: 'jstop' }); await sleep(200);
  J = await slot(0); ok(!J.play, 'Alle stopp'); await sleep(1500); L = await lvl(); ok(L < -45, 'Danach still (' + L + ', Anzeige fällt langsam ab)');
  await call({ c: 'jvol', mute: 1 }); await call({ c: 'jplay', slot: 0 }); await sleep(1500); L = await lvl(); ok(L < -60, 'Jingle-Kanal stumm (' + L + ')'); await call({ c: 'jstop' }); await call({ c: 'jvol', mute: 0 });
  // 2.8.6: „PGM-Ton leiser, solange ein Jingle läuft“ – der Testton (Farbbalken) muss gedrückt werden, die Jingle-Palette nicht
  await call({ c: 'cut', src: 1000 }); await call({ c: 'audio', tone: true }); await sleep(1500); const others = async () => { const S = await call({ c: 'mixstate' }); return (S.chans || []).filter(x => x.src !== 5000 && x.lvl > -60); };
  let O = await others(); ok(O.length > 0, 'Anderer Kanal mit Pegel für den Ducking-Test (' + O.map(x => x.src).join(',') + ')');
  await call({ c: 'jcfg', slot: 0, mode: 0, end: 0, fout: 0.2 }); await call({ c: 'jvol', duck: 1, duckDb: -12 }); await call({ c: 'jplay', slot: 0 }); await sleep(900);
  O = await others(); let S5 = ((await call({ c: 'mixstate' })).chans || []).find(x => x.src === 5000) || {};
  ok(O.length && O.every(x => x.duck < -8), 'Jingle läuft: anderer Ton gedrückt (' + O.map(x => x.duck).join(',') + ' dB)'); ok(!(S5.duck < -1), 'Jingle selbst wird nicht gedrückt (' + S5.duck + ')');
  const JS = await call({ c: 'jstate' }); ok(JS.duck === true && JS.duckDb === -12 && JS.ducking === true, 'jstate meldet Ducking an');
  await call({ c: 'jstop' }); await sleep(1800); O = ((await call({ c: 'mixstate' })).chans || []).filter(x => x.src !== 5000 && x.lvl > -60); ok(O.length && O.every(x => x.duck > -2), 'Nach dem Jingle wieder voll (' + O.map(x => x.duck).join(',') + ')');
  await call({ c: 'jvol', duck: 0 }); await call({ c: 'jplay', slot: 0 }); await sleep(900); O = await others(); ok(O.every(x => x.duck > -2), 'Schalter aus: kein Ducking'); await call({ c: 'jstop' }); await call({ c: 'audio', tone: false });
  const bad = await call({ c: 'jload', slot: 2, file: path.join(TMP, 'gibt-es-nicht.wav') }); await sleep(800); ok((await slot(2)).state === 'Fehler', 'Fehlende Datei meldet Fehler');
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft');
  aud.destroy(); await call({ c: 'quit' }); await sleep(600); try { eng.kill(); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : 'Jingle-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
