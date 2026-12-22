// Mischpult der Videomaschine (Build-Test auf Windows, WARP): Kanalzug, Subgruppe, Aux, N-1, Ducking, Summe (Lautheit, Limiter), Laufzeitausgleich, KI-Entrauscher.
// Quelle ist der 1-kHz-Testton der Maschine (Farbbalken auf Program, −20 dBFS) – alles wird über „mixstate“ gemessen.
const { spawn } = require('child_process'); const net = require('net'); const path = require('path'); const fs = require('fs');
const TMP = process.env.RUNNER_TEMP || '.'; const PIPE = 'fzmix'; const sleep = ms => new Promise(r => setTimeout(r, ms));
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  const eng = spawn(path.resolve('flitzi-engine.exe'), ['--pipe', PIPE, '--warp', '--log', path.join(TMP, 'eng-mix.log')], { stdio: 'ignore' }); await sleep(2000);
  const ctl = net.connect('\\\\.\\pipe\\' + PIPE); await new Promise((r, x) => { ctl.once('connect', r); ctl.once('error', x); });
  let buf = '', id = 0; const W = new Map(); ctl.setEncoding('utf8'); ctl.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i); buf = buf.slice(i + 1); try { const o = JSON.parse(l); const w = W.get(o.id); if (w) { W.delete(o.id); w(o); } } catch (e) {} } });
  const call = o => new Promise(r => { const i = ++id; W.set(i, r); const b = Object.assign({}, o); b.id = i; ctl.write(JSON.stringify(b) + '\n'); setTimeout(() => { if (W.has(i)) { W.delete(i); r({ ok: false, error: 'Zeit' }); } }, 10000); });
  const aud = net.connect('\\\\.\\pipe\\' + PIPE + '-aud'); aud.on('error', () => {}); aud.on('data', () => {});
  const st = async () => (await call({ c: 'mixstate' })); const ch = (S, src) => (S.chans || []).find(c => c.src === src) || {};
  await call({ c: 'format', w: 640, h: 360, fps: 25, den: 1 }); await call({ c: 'cut', src: 1000 }); await call({ c: 'audio', tone: true }); await sleep(1500);

  let S = await st(); console.log('rnnoise', S.rnnoise); ok(S.ok && ch(S, 1000).lvl > -24 && ch(S, 1000).lvl < -16, 'Testton im Kanal (Pegel ' + ch(S, 1000).lvl + ' dBFS, erwartet ≈ −20)');
  await sleep(4000); S = await st(); ok(Math.abs(S.master.S + 20) < 1.5, 'Lautheit der Summe ≈ −20 LUFS (' + S.master.S + ')');
  ok(S.master.compFrames === 0 && S.master.latMs < 2, 'Ab Werk keine Bildverzögerung (nur Summen-Limiter ' + S.master.latMs + ' ms, Bild +' + S.master.compFrames + ')');

  // Kompressor im Kanal: Schwelle −30, 4:1 → ca. 7,5 dB Pegelreduktion
  await call({ c: 'strip', src: 1000, fxOn: 1, comp: 1, cThr: -30, cRatio: 4, cAtk: 5, cRel: 100, cKnee: 0, cMake: 0 }); await sleep(1500); S = await st();
  ok(ch(S, 1000).comp < -6 && ch(S, 1000).comp > -9, 'Kompressor im Kanalzug arbeitet (' + ch(S, 1000).comp + ' dB)');
  // Limiter im Kanal: Decke −26 dBFS → Kanalpegel ≤ −26
  await call({ c: 'strip', src: 1000, comp: 0, lim: 1, limCeil: -26 }); await sleep(1500); S = await st();
  ok(ch(S, 1000).lvl <= -25.7 && ch(S, 1000).lat === 72, 'Limiter im Kanal: Pegel ' + ch(S, 1000).lvl + ' dBFS, Verzögerung ' + ch(S, 1000).lat + ' Samples (1,5 ms)');
  await call({ c: 'strip', src: 1000, lim: 0 });

  // Subgruppe 1 mit −6 dB, Kanal darauf → Summe ≈ −26 LUFS
  await call({ c: 'bus', bus: 9001, name: 'Sprecher', on: 1, gain: -6 }); await call({ c: 'strip', src: 1000, group: 0 }); await call({ c: 'mastercfg', loudReset: 1 }); await sleep(4500); S = await st();
  ok(Math.abs(S.master.S + 26) < 1.5 && S.groups[0].lvl > -30, 'Subgruppe auf die Summe (Summe ' + S.master.S + ' LUFS, Gruppe ' + S.groups[0].lvl + ' dBFS)');
  await call({ c: 'strip', src: 1000, group: -1 });

  // Aux 1 per Send −10 dB; Aux 2 als N-1 für den Testton → still
  await call({ c: 'strip', src: 1000, send: [-10, -90, -90, -90] }); await call({ c: 'bus', bus: 9102, n1: 1000, name: 'Call N-1' }); await sleep(1000); S = await st();
  ok(S.aux[0].lvl > -33 && S.aux[0].lvl < -27, 'Aux 1 bekommt den Send (' + S.aux[0].lvl + ' dBFS)'); ok(S.aux[1].lvl < -80, 'N-1: Aux 2 hört alles außer der Quelle (' + S.aux[1].lvl + ' dBFS)');

  // Summe: Lautheits-Automatik auf −16 LUFS, True-Peak-Limiter −1
  await call({ c: 'mastercfg', agc: 1, target: -16, agcMax: 12, lim: 1, ceil: -1 }); await sleep(9000); S = await st();
  ok(Math.abs(S.master.S + 16) < 2, 'Lautheits-Automatik führt auf −16 LUFS (' + S.master.S + ', Verstärkung ' + S.master.agcGain + ' dB)'); ok(S.master.tp <= -0.9, 'True-Peak unter −1 dBFS (' + S.master.tp + ')');
  await call({ c: 'mastercfg', agc: 0 });

  // Laufzeitausgleich: Spektral-Rauschminderung (1024 Samples) → ganzzahlige Bilder Bild-Verzögerung
  await call({ c: 'strip', src: 1000, nr: 1 }); await call({ c: 'mastercfg', latComp: 1 }); await sleep(800); S = await st();
  ok(S.master.compFrames === 1 && S.master.latMs > 20 && S.master.latMs < 40, 'Laufzeitausgleich: ' + S.master.latMs + ' ms → Bild +' + S.master.compFrames + ' (bei 25 fps)');
  // KI-Entrauscher (RNNoise): 480 Samples = 10 ms
  const r = await call({ c: 'strip', src: 1000, nr: 2 }); ok(S.rnnoise === true && r.lat === 480 + 0, 'KI-Entrauscher RNNoise eingebaut (Verzögerung ' + r.lat + ' Samples = 10 ms)');
  await sleep(1000); S = await st(); ok(ch(S, 1000).lvl < -15, 'KI-Entrauscher läuft (Pegel ' + ch(S, 1000).lvl + ' dBFS – ein Sinuston ist keine Sprache und wird gedämpft)');
  await call({ c: 'strip', src: 1000, nr: 0 }); await call({ c: 'mastercfg', latComp: 0 });

  // Ducking: Testton duckt Gruppe 2 – Player-Ton gibt es hier nicht, daher prüfen wir die Gruppe selbst über einen zweiten Weg: Ziel-Kanal 1000 duckt sich nicht selbst
  await call({ c: 'strip', src: 1000, duck: 1, duckTargets: [9002], duckDb: -12, duckThr: -40, duckAtk: 50, duckRel: 300 }); await sleep(1000); S = await st();
  ok(S.groups[1].duck <= -11, 'Ducking: Gruppe 2 wird leiser gepegelt, solange der Kanal aktiv ist (' + S.groups[1].duck + ' dB)');
  await call({ c: 'audio', tone: false }); await sleep(1500); S = await st(); ok(S.groups[1].duck > -2, 'Ducking: kommt wieder hoch, wenn der Kanal still ist (' + S.groups[1].duck + ' dB)');

  // Mischpult 2: Eingangsstufe, 6-Band-EQ, Pan, Spektrum, Solo/Abhören, N-1 eigene Mischung, Talkback
  await call({ c: 'audio', tone: true }); await call({ c: 'strip', src: 1000, duck: 0, trim: -6 }); await sleep(1000); S = await st();
  ok(ch(S, 1000).lvl < -24 && ch(S, 1000).lvl > -28 && ch(S, 1000).trim === -6, 'Trim −6 dB (' + ch(S, 1000).lvl + ' dBFS)');
  await call({ c: 'strip', src: 1000, trim: 0, pan: -1 }); await sleep(1600); S = await st();
  ok(ch(S, 1000).lvlR < -50 && ch(S, 1000).lvlL > -22, 'Pan ganz links (L ' + ch(S, 1000).lvlL + ', R ' + ch(S, 1000).lvlR + ')');
  await call({ c: 'strip', src: 1000, pan: 0, mode: 1, phase: 1 }); await sleep(800); S = await st(); ok(ch(S, 1000).mode === 1 && ch(S, 1000).phase === true && ch(S, 1000).lvl > -22, 'Mono und Phase gesetzt, Pegel bleibt (' + ch(S, 1000).lvl + ')');
  await call({ c: 'strip', src: 1000, mode: 0, phase: 0, fxOn: 1, peqOn: 1, peq: [0, 0, 80, 0, 0.7, 1, 2, 1000, 6, 1, 0, 2, 3000, 0, 1, 0, 2, 5000, 0, 1, 0, 3, 9000, 0, 0.7, 0, 4, 18000, 0, 0.7] }); await sleep(1000); S = await st();
  ok(ch(S, 1000).lvl > -16 && ch(S, 1000).lvl < -12, '6-Band-EQ: Glocke +6 dB bei 1 kHz (' + ch(S, 1000).lvl + ' dBFS, erwartet ≈ −14)');
  ok(ch(S, 1000).fx && ch(S, 1000).fx.peqOn === true && ch(S, 1000).fx.peq.length === 30, 'EQ-Bänder kommen im Zustand zurück');
  await call({ c: 'strip', src: 1000, peqOn: 0 });
  await call({ c: 'spec', src: 1000 }); await sleep(1200); let sp = (await call({ c: 'spec', src: 1000 })).spec || []; const pk = sp.indexOf(Math.max(...sp)); const fpk = 20 * Math.pow(1000, (pk + 0.5) / 48);
  ok(sp.length === 48 && fpk > 700 && fpk < 1400, 'Spektrum: Spitze bei ' + Math.round(fpk) + ' Hz (Testton 1 kHz)'); await call({ c: 'spec', src: -999 });
  await call({ c: 'solo', ids: [1000], mode: 0, monDb: 0 }); await call({ c: 'audio', master: -20 }); await sleep(1000); S = await st();
  ok(S.mon && S.mon.solo[0] === 1000 && S.mon.L > -23 && S.mon.L < -17, 'Solo PFL: Abhören hört den Kanal vor dem Fader (' + S.mon.L + ' dBFS, Summe ist um 20 dB leiser)');
  await call({ c: 'solo', ids: [] }); await sleep(800); S = await st(); ok(S.mon.solo.length === 0 && S.mon.L < -35, 'Ohne Solo hört das Abhören die Summe (' + S.mon.L + ' dBFS)'); await call({ c: 'audio', master: 0 });
  await call({ c: 'strip', src: 1000, send: [-90, 0, -90, -90] }); await call({ c: 'bus', bus: 9102, n1: 1000, n1mode: 1 }); await sleep(800); S = await st();
  ok(S.aux[1].lvl < -80 && S.aux[1].n1mode === 1, 'N-1 eigene Mischung: Gegenstelle bleibt draußen, auch mit Send (' + S.aux[1].lvl + ')');
  await call({ c: 'talk', src: 1000, dimDb: -20 }); await call({ c: 'bus', bus: 9103, talk: 1, on: 1, gain: 0 }); await sleep(800); S = await st();
  ok(S.aux[2].lvl > -23 && S.aux[2].lvl < -17 && S.aux[2].talk === true, 'Talkback auf Aux 3 (' + S.aux[2].lvl + ' dBFS)');
  ok(S.aux[1].lvl < -80, 'Talkback-Mikro geht nie in N-1-Rückwege ohne Talkback (' + S.aux[1].lvl + ')');
  await call({ c: 'bus', bus: 9103, talk: 0 }); await call({ c: 'talk', src: -999 }); await call({ c: 'strip', src: 1000, send: [-90, -90, -90, -90], vca: -10 }); await sleep(800); S = await st();
  ok(ch(S, 1000).lvl < -27 && ch(S, 1000).lvl > -33, 'VCA −10 dB (' + ch(S, 1000).lvl + ')');
  await call({ c: 'strip', src: 1000, vca: 0, mgMute: 1 }); await sleep(1600); S = await st(); ok(ch(S, 1000).lvl < -50, 'Mute-Gruppe schaltet stumm (' + ch(S, 1000).lvl + ', Anzeige fällt langsam ab)');
  await call({ c: 'strip', src: 1000, mgMute: 0 });
  await call({ c: 'strip', src: 1000, am: 1 }); await sleep(800); S = await st(); ok(ch(S, 1000).am === true && Math.abs(ch(S, 1000).amG) < 0.5, 'Automix: ein einzelnes Mikro bekommt die volle Verstärkung (' + ch(S, 1000).amG + ' dB)'); await call({ c: 'strip', src: 1000, am: 0 });

  // Virtueller Soundcheck: 2 s mitschneiden, Liste, abspielen statt live, löschen
  await call({ c: 'audio', tone: true }); let r1 = await call({ c: 'screc', on: 1 }); ok(r1.ok && r1.take, 'Soundcheck-Aufnahme startet (' + r1.take + ')'); await sleep(2200); let r2 = await call({ c: 'screc', on: 0 });
  let SC = await call({ c: 'scstate', list: 1 }); const tk = (SC.takes || []).find(t => t.name === r1.take); ok(tk && tk.chans >= 1 && tk.sec > 1.5 && tk.sec < 3, 'Aufnahme liegt vor (' + JSON.stringify(tk) + ')');
  let r3 = await call({ c: 'scplay', on: 1, take: r1.take, loop: 1 }); ok(r3.ok && r3.chans >= 1, 'Wiedergabe startet (' + r3.chans + ' Kanäle, ' + r3.len + ' s)'); await sleep(1500); SC = await call({ c: 'scstate' }); S = await st();
  ok(SC.mode === 'Wiedergabe' && SC.chans.includes(1000) && SC.sec > 0.5 && ch(S, 1000).lvl > -24, 'Kanal hört die Aufnahme statt live (Position ' + SC.sec + ' s, Pegel ' + ch(S, 1000).lvl + ')');
  await sleep(1500); SC = await call({ c: 'scstate' }); ok(SC.sec < 2.5, 'Schleife: nach dem Ende von vorn (' + SC.sec + ' s)');
  await call({ c: 'scplay', on: 0 }); ok((await call({ c: 'scdel', take: r1.take })).ok && !((await call({ c: 'scstate', list: 1 })).takes || []).some(t => t.name === r1.take), 'Aufnahme gelöscht');

  // Reihenfolge der Bausteine: frei sortierbar, ungültige Listen werden verworfen
  await call({ c: 'strip', src: 1000, order: [7, 5, 4, 0, 1, 2, 3, 6] }); S = await st(); ok(JSON.stringify(ch(S, 1000).fx.order) === '[7,5,4,0,1,2,3,6]', 'Reihenfolge der Effekte übernommen (' + JSON.stringify(ch(S, 1000).fx.order) + ')');
  await call({ c: 'strip', src: 1000, order: [0, 0, 1, 2, 3, 4, 5, 6] }); S = await st(); ok(JSON.stringify(ch(S, 1000).fx.order) === '[7,5,4,0,1,2,3,6]', 'Ungültige Reihenfolge wird verworfen');
  await call({ c: 'strip', src: 1000, order: [0, 1, 2, 3, 4, 5, 6, 7], comp: 1, lim: 1 }); await sleep(400); S = await st(); ok(ch(S, 1000).lvl > -60, 'Kanal läuft mit Kompressor und Limiter in Standard-Reihenfolge'); await call({ c: 'strip', src: 1000, comp: 0, lim: 0 });
  // Effekt-Rückwege: Hall (9201) und Delay (9202) über Sends, nur Effektsignal auf die Summe, nie im N-1-Rückweg
  await call({ c: 'audio', tone: true }); await call({ c: 'strip', src: 1000, fxs: [0, -90] }); await sleep(1200); S = await st(); let R = (S.fxr || []).find(x => x.id === 9201) || {};
  ok(R.name === 'Hall' && R.lvl > -50, 'Hall-Rückweg hat Pegel über den Send (' + R.lvl + ' dBFS)');
  await call({ c: 'bus', bus: 9201, mute: 1 }); await sleep(1500); S = await st(); R = (S.fxr || []).find(x => x.id === 9201) || {}; ok(R.lvl < -60, 'Hall-Rückweg stumm (' + R.lvl + ')'); await call({ c: 'bus', bus: 9201, mute: 0 });
  await call({ c: 'strip', src: 1000, fxs: [-90, 0] }); await call({ c: 'bus', bus: 9202, time: 250, fb: 0.4, ping: 1 }); await sleep(1500); S = await st(); R = (S.fxr || []).find(x => x.id === 9202) || {};
  ok(R.type === 1 && R.time === 250 && R.lvl > -50, 'Delay-Rückweg (250 ms, Ping-Pong) hat Pegel (' + R.lvl + ')');
  await call({ c: 'bus', bus: 9202, time: 99999, fb: 5 }); S = await st(); R = (S.fxr || []).find(x => x.id === 9202) || {}; ok(R.time === 2000 && R.fb <= 0.92, 'Delay-Werte begrenzt (Zeit ' + R.time + ' ms, Rückkopplung ' + R.fb + ')');
  ok(typeof S.master.mlat === 'number' && S.master.spf > 0 && (S.groups || []).every(g => typeof g.lat === 'number'), 'Latenz-Werte für die Tabelle (Summe ' + S.master.mlat + ' Samples, ' + S.master.spf + ' pro Bild)');
  await call({ c: 'strip', src: 1000, fxs: [-90, -90] });

  // Effekte laufen ohne Absturz
  await call({ c: 'audio', tone: true }); for (const fx of [1, 2, 3, 4, 5, 6, 7]) { await call({ c: 'strip', src: 1000, fx, pitchSemi: 5, fxAmt: 0.6 }); await sleep(300); } S = await st(); ok(ch(S, 1000).lvl > -60, 'Stimmeffekte (Tonhöhe, Comic, Riese, Roboter, Telefon, Halle, Megafon) laufen');
  await call({ c: 'strip', src: 1000, fx: 0, duck: 0 });
  ok((await call({ c: 'hello' })).ok, 'Maschine läuft');
  aud.destroy(); await call({ c: 'quit' }); await sleep(600); try { eng.kill(); } catch (e) {}
  console.log(fails ? fails + ' Fehler' : 'Mischpult-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
