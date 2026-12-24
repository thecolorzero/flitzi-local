/* Brücke zwischen App und Flitzi-Seite: DeckLink-Eingänge erscheinen als ganz normale Kameras. */
const { contextBridge, webFrame, ipcRenderer, webUtils } = require('electron');
const DL = require('./decklink');
const PTZ = require('./ptz');
const OSC = require('./osc');
/* Videomaschine (C++/Direct3D): DeckLink direkt auf die Grafikkarte, Mischer, Ausgabe-Fenster – nur Windows, optional */
/* Kind-Fenster (Ausgaben, 3D-Kulisse, Moderator …) laufen im selben Prozess wie das Hauptfenster. Lädt so ein Fenster
   die nativen Module (fzengine.node, macadam.node) und wird geschlossen, räumt Node die Module mit ab – das reißt den ganzen
   Prozess mit (Test 3090, 20.12.: Kulisse schließen → Haupt- und Ausgabefenster abgestürzt, Code 134).
   Darum: native Module nur im Hauptfenster. Kind-Fenster bekommen sie nicht (sie brauchen sie nicht – das Hauptfenster füttert sie). */
const IS_CHILD = (() => { try { return !!window.opener; } catch (e) { return false; } })();
let ENG = null; if (!IS_CHILD) { try { if (process.platform === 'win32') ENG = require('./native/fzengine.node'); } catch (e) { ENG = null; } }

contextBridge.exposeInMainWorld('fzApp', {
  app: true,
  decklink: {
    list: () => IS_CHILD ? [] : DL.list().map(d => ({ i: d.i, name: d.name })),
    open: i => IS_CHILD ? null : DL.open(i),
    close: i => DL.close(i),
    status: i => DL.status(i),
    onAudio: (i, cb) => { const off = DL.onAudio(i, (L, R, sr) => cb(L, R, sr)); return () => off(); },
    version: () => IS_CHILD ? '' : DL.version(),
    probe: i => IS_CHILD ? null : DL.probe(i),
    error: () => DL.error()
  },
  /* PTZ-Kameras: UDP im eigenen Netz, VISCA baut die Seite */
  ptz: {
    open: (host, port) => PTZ.open(host, port),
    send: (id, bytes) => PTZ.send(id, Array.from(bytes || [])),
    onMsg: (id, cb) => { const off = PTZ.onMsg(id, u => cb(Array.from(u))); return () => off(); },
    close: id => PTZ.close(id),
    nets: () => PTZ.nets()
  },
  /* OSC-Empfang (UDP, nur eigenes Netz): /flitzi/take, /flitzi/cut 3 … */
  osc: { cfg: o => OSC.cfg(o), on: cb => { const off = OSC.on(m => cb({ addr: m.addr, args: m.args })); return () => off(); }, last: () => OSC.last() },
  /* Monitor-Format aus Flitzi heraus (vorübergehend, beim Beenden zurück) */
  display: ENG ? {
    monitors: () => ENG.monitors(), modes: i => ENG.displayModes(i), current: i => ENG.displayCurrent(i),
    set: (i, w, h, hz) => { try { ipcRenderer.sendSync('fz-brace', 1.5); } catch (e) {} /* 2.8.5 (Fable-Bericht Punkt 2): Umbau vorher an die Maschine ankündigen */ const r = ENG.setDisplayMode(i, w, h, hz); try { ipcRenderer.send('fz-dsp-set'); } catch (e) {} return r; }, reset: i => ENG.resetDisplayMode(i), resetAll: () => ENG.resetAllDisplayModes()
  } : null,
  engine: ENG ? {
    start: (w, h, fn, fd) => ENG.start(w, h, fn, fd), stop: () => ENG.stop(), running: () => ENG.running(),
    inputs: () => ENG.inputs(), openInput: i => ENG.openInput(i), closeInput: i => ENG.closeInput(i), status: i => ENG.status(i),
    setPreview: s => ENG.setPreview(s), take: (t, sec) => ENG.take(t, sec), cut: s => ENG.cut(s), state: () => ENG.state(),
    monitors: () => ENG.monitors(), openWindow: (m, which) => ENG.openWindow(m, which), closeWindow: id => ENG.closeWindow(id),
    thumb: (which, w, h) => ENG.thumb(which, w, h), stats: () => ENG.stats(), error: () => ENG.error(), BARS: ENG.SRC_BARS, BLACK: ENG.SRC_BLACK
  } : null,
  /* Videomaschine als eigener Prozess (Direct3D 12): call({c:'…', …}) → Antwort; on(cb) für 'restart' */
  /* Spracherkennung auf der Grafikkarte (Dienst unter dem Kern): Text kommt fertig an, kein Modell im Fenster */
  /* Regie-Monitore über die eigene Bild-Pipe der Maschine: cb(quelle, nummer, jpeg) */
  pvSub: cb => { const f = (e, m) => cb(m.w, m.s, m.j); ipcRenderer.on('fz-pv', f); ipcRenderer.send('fz-pvsub', true); return () => { ipcRenderer.removeListener('fz-pv', f); ipcRenderer.send('fz-pvsub', false); }; },
  asrg: c => ipcRenderer.invoke('fz-asrg', c || {}),
  onAsrText: cb => { const f = (e, x) => cb(x); ipcRenderer.on('fz-asrtext', f); return () => ipcRenderer.removeListener('fz-asrtext', f); },
  atap: (cb, src) => { const f = (e, x) => cb(x); ipcRenderer.on('fz-atap', f); ipcRenderer.send('fz-atap', { src: src == null ? -1 : src | 0 }); return () => { ipcRenderer.removeListener('fz-atap', f); ipcRenderer.send('fz-atap', false); }; },   // Erkennungs-Ton der Maschine (Programm oder ein Eingang), mono 48 kHz
  eng: { pcm: f32 => { if (f32 && f32.length && f32.length <= 48000) ipcRenderer.send('fz-pcm', f32); }, call: cmd => ipcRenderer.invoke('fz-eng', cmd), has: () => ipcRenderer.invoke('fz-eng-has'), up: () => ipcRenderer.invoke('fz-eng-up'), on: cb => { const f = (e, ev) => cb(ev); ipcRenderer.on('fz-eng-event', f); return () => ipcRenderer.removeListener('fz-eng-event', f); } },
  /* Medien-Dateien für die Maschine: echter Pfad einer gewählten Datei, sonst einmal speichern */
  file: { path: f => { try { return webUtils.getPathForFile(f) || ''; } catch (e) { return ''; } }, save: (name, data) => ipcRenderer.invoke('fz-media-save', { name: String(name || ''), data }), exists: f => ipcRenderer.invoke('fz-media-exists', String(f || '')), read: f => ipcRenderer.invoke('fz-media-read', String(f || '')), del: f => ipcRenderer.invoke('fz-media-del', String(f || '')) },
  /* ProRes über ffmpeg der App (große Exporte): open({w,h,fps,name}) → id, frame(id, rgba), close(id), cancel(id); show(file) zeigt im Ordner */
  prores: { open: o => ipcRenderer.invoke('fz-prores', Object.assign({ op: 'open' }, o)), frame: (id, data) => ipcRenderer.invoke('fz-prores', { op: 'frame', id, data }), close: id => ipcRenderer.invoke('fz-prores', { op: 'close', id }), cancel: id => ipcRenderer.invoke('fz-prores', { op: 'cancel', id }), show: f => ipcRenderer.invoke('fz-show-file', String(f || '')) },
  /* Sicherungen der Einrichtung (Ablauf, Ausgänge, Multiviews, Maschinen-Eingänge) als Dateien – eine ältere Version kann sie nicht wegräumen */
  setup: { save: (data, why) => ipcRenderer.invoke('fz-setup', { c: 'save', data: String(data || ''), why: String(why || '') }), list: () => ipcRenderer.invoke('fz-setup', { c: 'list' }), read: f => ipcRenderer.invoke('fz-setup', { c: 'read', f: String(f || '') }), engRestore: f => ipcRenderer.invoke('fz-setup', { c: 'eng', f: String(f || '') }) },
  info: () => ipcRenderer.invoke('fz-info'),
  log: t => ipcRenderer.send('fz-log', String(t || '').slice(0, 2000)),   // Zeile ins flitzi-local.log
  ident: L => ipcRenderer.invoke('fz-ident', L),
  pptx: file => ipcRenderer.invoke('fz-pptx', { file: String(file || '') }),
  /* Updates: info/check/download/install/versions; check({v:'2.2.0'}) = auf diese Version zurück */
  upd: { call: c => ipcRenderer.invoke('fz-upd', Object.assign({}, c)), on: cb => { const f = (e, x) => cb(x); ipcRenderer.on('fz-upd', f); return () => ipcRenderer.removeListener('fz-upd', f); } },
  placeOut: (name, pos) => ipcRenderer.send('fz-place', { name: String(name), pos: Object.assign({}, pos) })
});
/* Aufräumen beim Schließen. Kind-Fenster (3D-Kulisse, Ausgaben, Moderator …) laufen im selben Prozess wie das Hauptfenster
   und teilen sich die native Maschine (fzengine.node). Sie dürfen sie beim Schließen NICHT stoppen und keine Monitor-Modi
   zurücksetzen – sonst stürzt der ganze Prozess ab (Test 3090, 20.12.: Kulisse schließen → alle Fenster weg, Code 134).
   Eigene DeckLink-/PTZ-Verbindungen räumt jedes Fenster selbst auf. */
window.addEventListener('beforeunload', () => {
  try { DL.closeAll(); } catch (e) {} try { PTZ.closeAll(); } catch (e) {}
  if (IS_CHILD) return;
  try { ENG && ENG.stop(); } catch (e) {}   // Monitor-Formate NICHT zurückstellen: Strg+R lädt nur die Regie neu, die Ausgänge laufen weiter. Beim Beenden stellt Windows selbst zurück (CDS_FULLSCREEN).
});

/* In der Seite: enumerateDevices/getUserMedia um die DeckLink-Eingänge erweitern */
const MAIN = `(() => {
  if (window.__fzAppPatched) return; window.__fzAppPatched = true;
  const A = window.fzApp, md = navigator.mediaDevices; if (!A || !md) return;
  const oEnum = md.enumerateDevices.bind(md), oGum = md.getUserMedia.bind(md);
  const devs = () => { try { return A.decklink.list(); } catch (e) { return []; } };
  const info = (kind, id, label) => ({ kind, deviceId: id, groupId: 'decklink', label, toJSON() { return { kind, deviceId: id, groupId: 'decklink', label }; } });
  md.enumerateDevices = async () => {
    let L = await oEnum(); const D = devs();
    if (D.length) L = L.filter(d => !/Blackmagic WDM Capture|Blackmagic DeckLink.*Audio/i.test(d.label || ''));
    return [...D.map(d => info('videoinput', 'decklink:' + d.i, d.name + ' · direkt')), ...L, ...D.map(d => info('audioinput', 'decklink-a:' + d.i, d.name + ' Audio · direkt'))];
  };
  const pick = c => { if (!c || c === true) return ''; let v = c.deviceId; if (v && typeof v === 'object') v = v.exact || v.ideal || (Array.isArray(v) ? v[0] : ''); return typeof v === 'string' ? v : ''; };
  async function dlVideo(i) {
    const r = A.decklink.open(i); let cv = null; for (let k = 0; k < 50 && !cv; k++) { cv = document.getElementById(r.id); if (!cv) await new Promise(x => setTimeout(x, 20)); }
    if (!cv) { A.decklink.close(i); throw new DOMException('DeckLink-Eingang ließ sich nicht öffnen', 'NotReadableError'); }
    const s = cv.captureStream(), t = s.getVideoTracks()[0]; const st = t.stop.bind(t); let done = false;
    t.stop = () => { st(); if (!done) { done = true; A.decklink.close(i); } };
    const gs = t.getSettings.bind(t); t.getSettings = () => { const S = A.decklink.status(i) || {}; return Object.assign(gs(), { width: S.width || cv.width, height: S.height || cv.height, frameRate: S.fps || 50, deviceId: 'decklink:' + i }); };
    Object.defineProperty(t, 'label', { value: (devs().find(d => d.i === +i) || {}).name + ' · direkt' });
    return t;
  }
  async function dlAudio(i) {
    if (typeof MediaStreamTrackGenerator === 'undefined') throw new DOMException('Ton nicht verfügbar', 'NotSupportedError');
    A.decklink.open(i); const g = new MediaStreamTrackGenerator({ kind: 'audio' }), w = g.writable.getWriter(); let ts = 0, done = false;
    const off = A.decklink.onAudio(i, (L, R, sr) => { if (done) return; const n = L.length, d = new Float32Array(n * 2); d.set(L, 0); d.set(R, n);
      try { const a = new AudioData({ format: 'f32-planar', sampleRate: sr, numberOfFrames: n, numberOfChannels: 2, timestamp: ts, data: d }); ts += n * 1e6 / sr; w.write(a).catch(() => {}); } catch (e) {} });
    const st = g.stop.bind(g); g.stop = () => { st(); if (!done) { done = true; off(); A.decklink.close(i); } };
    return g;
  }
  md.getUserMedia = async (c = {}) => {
    const vid = pick(c.video), aud = pick(c.audio);
    const dv = vid.startsWith('decklink:'), da = aud.startsWith('decklink-a:');
    if (!dv && !da) return oGum(c);
    const tracks = [];
    try {
      if (dv) tracks.push(await dlVideo(+vid.slice(9)));
      else if (c.video) { const s = await oGum({ video: c.video }); tracks.push(...s.getVideoTracks()); }
      if (da) tracks.push(await dlAudio(+aud.slice(11)));
      else if (c.audio) { const s = await oGum({ audio: c.audio }); tracks.push(...s.getAudioTracks()); }
    } catch (e) { tracks.forEach(t => t.stop()); throw e; }
    return new MediaStream(tracks);
  };
  /* Ausgabe-Fenster: moveTo/resizeTo/focus an die App weitergeben – im Vollbild würde Windows sie ignorieren */
  { const oOpen = window.open; window.open = function (u, n) { const w = oOpen.apply(this, arguments);
      if (w && n && A.placeOut) try { const mt = w.moveTo.bind(w), rt = w.resizeTo.bind(w), fo = w.focus.bind(w);
        w.moveTo = (x, y) => { A.placeOut(n, { x, y }); try { mt(x, y); } catch (e) {} };
        w.resizeTo = (a, b) => { A.placeOut(n, { w: a, h: b }); try { rt(a, b); } catch (e) {} };
        w.focus = () => { A.placeOut(n, {}); try { fo(); } catch (e) {} };
      } catch (e) {}
      return w; }; }
  /* App-Start: direkt in die Live-Regie */
  if (/[?&]app=1/.test(location.search)) { let n = 0; const go = () => { if (window.FZREGIE && typeof FZREGIE.open === 'function') { if (!document.querySelector('.rg')) FZREGIE.open(); return; } if (++n < 200) setTimeout(go, 100); }; if (document.readyState === 'loading') addEventListener('DOMContentLoaded', go); else go(); }
  try { document.documentElement.classList.add('fz-app'); } catch (e) {}
})();`;
webFrame.executeJavaScript(MAIN).catch(() => {});
