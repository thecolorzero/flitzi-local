/* DeckLink direkt (ohne Windows-Kameratreiber): Bild und Ton jedes SDI/HDMI-Eingangs über die Blackmagic-API.
   Läuft im Preload. Jeder geöffnete Eingang malt in ein eigenes <canvas> (WebGL, YUV→RGB auf der Grafikkarte);
   die Seite holt sich daraus per captureStream() eine ganz normale Kamera-Spur. Format wird automatisch erkannt. */
const path = require('path');

let N = null, loadErr = '';
function native() {
  if (N || loadErr) return N;
  if (process.env.FLITZI_DECKLINK_MOCK) { N = require(process.env.FLITZI_DECKLINK_MOCK); return N; }
  const C = [path.join(__dirname, 'native', 'macadam.node'), path.join(__dirname, 'native', 'macadam', 'build', 'Release', 'macadam.node')];
  for (const f of C) { try { N = require(f); return N; } catch (e) { loadErr = String(e && e.message || e); } }
  return null;
}
const bm = s => Buffer.from(s.substring(0, 4)).readUInt32BE(0);
/* Häufigste Formate zuerst; zuletzt erkanntes Format wird je Eingang gemerkt */
const MODES = [['Hp50', '1080p50', 1920, 1080, 50], ['Hi50', '1080i50', 1920, 1080, 25], ['Hp25', '1080p25', 1920, 1080, 25], ['Hp60', '1080p60', 1920, 1080, 60], ['Hi59', '1080i59.94', 1920, 1080, 29.97], ['Hp59', '1080p59.94', 1920, 1080, 59.94],
  ['Hp30', '1080p30', 1920, 1080, 30], ['Hp29', '1080p29.97', 1920, 1080, 29.97], ['24ps', '1080p24', 1920, 1080, 24], ['hp50', '720p50', 1280, 720, 50], ['hp59', '720p59.94', 1280, 720, 59.94], ['hp60', '720p60', 1280, 720, 60],
  ['4k50', '2160p50', 3840, 2160, 50], ['4k25', '2160p25', 3840, 2160, 25], ['4k60', '2160p60', 3840, 2160, 60], ['4k59', '2160p59.94', 3840, 2160, 59.94], ['4k30', '2160p30', 3840, 2160, 30], ['pal ', 'PAL', 720, 576, 25]];

const DEV = new Map();   // Index → Zustand
let LIST = null;
function lastMode(i) { try { return localStorage.getItem('fz-dl-mode-' + i) || ''; } catch (e) { return ''; } }
function saveMode(i, c) { try { localStorage.setItem('fz-dl-mode-' + i, c); } catch (e) {} }

function list() {
  if (LIST) return LIST;
  const n = native(); if (!n) { LIST = []; return LIST; }
  let info = []; try { info = n.getDeviceInfo() || []; } catch (e) { loadErr = String(e && e.message || e); info = []; }
  const seen = {};
  LIST = info.map((d, i) => {
    let name = String(d.displayName || d.modelName || 'DeckLink');
    const base = String(d.modelName || name); seen[base] = (seen[base] || 0) + 1;
    if (!/\(\d+\)$/.test(name)) name = base + ' (' + seen[base] + ')';
    const inp = d.videoInputConnections || []; return { i, name, model: String(d.modelName || ''), inputs: inp, canIn: Array.isArray(inp) ? inp.length > 0 : true };
  }).filter(d => d.canIn);
  lg('Treiber ' + version() + ' · ' + LIST.length + ' Eingänge: ' + LIST.map(d => d.name).join(', ') + (loadErr ? ' · Ladefehler: ' + loadErr : ''), true);
  return LIST;
}

/* ---------- WebGL: UYVY (8 bit 4:2:2) → RGB, BT.709 begrenzter Bereich ---------- */
const VS = 'attribute vec2 p;varying vec2 t;void main(){t=vec2(p.x*.5+.5,.5-p.y*.5);gl_Position=vec4(p,0.,1.);}';
const FS = `precision highp float;varying vec2 t;uniform sampler2D s;uniform vec2 sz;
void main(){ float x=t.x*sz.x; vec4 c=texture2D(s,vec2((floor(x*.5)+.5)/(sz.x*.5),t.y)); float y=mod(floor(x),2.)<1.?c.g:c.a;
 float Y=1.16438*(y-.0627451), U=c.r-.501961, V=c.b-.501961;
 gl_FragColor=vec4(clamp(vec3(Y+1.79274*V, Y-.21325*U-.53291*V, Y+2.11240*U),0.,1.),1.); }`;
function glSetup(cv) {
  const gl = cv.getContext('webgl', { alpha: false, antialias: false, preserveDrawingBuffer: true, desynchronized: true, powerPreference: 'high-performance' });
  if (!gl) return null;
  const sh = (t, s) => { const o = gl.createShader(t); gl.shaderSource(o, s); gl.compileShader(o); return o; };
  const pr = gl.createProgram(); gl.attachShader(pr, sh(gl.VERTEX_SHADER, VS)); gl.attachShader(pr, sh(gl.FRAGMENT_SHADER, FS)); gl.linkProgram(pr); gl.useProgram(pr);
  const b = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, b); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
  const loc = gl.getAttribLocation(pr, 'p'); gl.enableVertexAttribArray(loc); gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
  const tx = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, tx);
  for (const [k, v] of [[gl.TEXTURE_MIN_FILTER, gl.NEAREST], [gl.TEXTURE_MAG_FILTER, gl.NEAREST], [gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE]]) gl.texParameteri(gl.TEXTURE_2D, k, v);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
  return { gl, sz: gl.getUniformLocation(pr, 'sz'), tw: 0, th: 0 };
}
/* Ein gemeinsamer WebGL-Wandler für alle Eingänge (Chrome erlaubt nur ~16 WebGL-Kontexte; sonst verliert die Seite ihre 3D-Grafik).
   Jeder Eingang bekommt das fertige Bild per drawImage in sein eigenes 2D-Canvas. */
let SG = null;
function shared() { if (SG !== null) return SG; const c = document.createElement('canvas'); c.width = 1920; c.height = 1080; SG = glSetup(c) || false; if (SG) SG.cv = c; return SG; }
function paint(D, f) {
  const v = f.video, W = v.width, H = v.height, G = shared(); if (!G) return;
  const cv = D.cv; if (cv.width !== W || cv.height !== H) { cv.width = W; cv.height = H; }
  const sc = G.cv; if (sc.width !== W || sc.height !== H) { sc.width = W; sc.height = H; }
  const gl = G.gl, tw = (v.rowBytes || W * 2) / 4, data = new Uint8Array(v.data.buffer, v.data.byteOffset, tw * 4 * H);
  if (G.tw !== tw || G.th !== H) { gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, tw, H, 0, gl.RGBA, gl.UNSIGNED_BYTE, data); G.tw = tw; G.th = H; }
  else gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, tw, H, gl.RGBA, gl.UNSIGNED_BYTE, data);
  gl.viewport(0, 0, W, H); gl.uniform2f(G.sz, W, H); gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  if (!D.x) D.x = cv.getContext('2d', { alpha: false, desynchronized: true });
  D.x.drawImage(sc, 0, 0);
}
function card(D, txt, sub) { /* Hinweisbild ohne WebGL-Text: kleines 2D-Canvas als Textur */
  const c = document.createElement('canvas'); c.width = 1920; c.height = 1080; const x = c.getContext('2d');
  x.fillStyle = '#0b0b0e'; x.fillRect(0, 0, 1920, 1080); x.fillStyle = '#e4e4e7'; x.font = '600 64px system-ui,sans-serif'; x.textAlign = 'center'; x.fillText(txt, 960, 520); x.fillStyle = '#a1a1aa'; x.font = '36px system-ui,sans-serif'; x.fillText(sub || D.name, 960, 590);
  /* in UYVY umrechnen, damit derselbe Weg malt */
  const P = x.getImageData(0, 0, 1920, 1080).data, out = Buffer.alloc(1920 * 1080 * 2);
  for (let i = 0, o = 0; i < P.length; i += 8, o += 4) { const y0 = (P[i] * .2126 + P[i + 1] * .7152 + P[i + 2] * .0722), y1 = (P[i + 4] * .2126 + P[i + 5] * .7152 + P[i + 6] * .0722); out[o] = 128; out[o + 1] = 16 + y0 * 219 / 255; out[o + 2] = 128; out[o + 3] = 16 + y1 * 219 / 255; }
  paint(D, { video: { width: 1920, height: 1080, rowBytes: 3840, data: out } });
}

/* ---------- Ton: 16-bit verschachtelt → Float32 je Kanal ---------- */
function audio(D, f) {
  const a = f.audio; if (!a || !a.data) return; const ch = D.ch, n = a.sampleFrameCount || (a.data.length / (2 * ch)); if (!n) return;
  const dv = new Int16Array(a.data.buffer, a.data.byteOffset, n * ch);
  /* Pegel je Kanal mitzählen (Status/Protokoll). Ist das gewählte Paar stumm, aber ein anderes nicht → automatisch dorthin wechseln */
  if (++D.aN % 25 === 1) {
    const P = new Array(ch).fill(0); for (let i = 0; i < n; i += 3) for (let c = 0; c < ch; c++) { const x = Math.abs(dv[i * ch + c]); if (x > P[c]) P[c] = x; }
    D.aCh = P.map(x => Math.round(x / 327.68) / 100); D.aPk = Math.max(D.aCh[D.pair] || 0, D.aCh[D.pair + 1] || 0);
    let best = -1, bv = 0; for (let c = 0; c + 1 < ch; c += 2) { const v = Math.max(D.aCh[c], D.aCh[c + 1]); if (v > bv) { bv = v; best = c; } }
    if (D.aPk < 0.003 && best >= 0 && best !== D.pair && bv > 0.02) { if (++D.aSw >= 3) { D.pair = best; D.aSw = 0; lg(D.name + ': Ton auf Kanal ' + (best + 1) + '/' + (best + 2) + ' gewechselt (1/2 stumm)'); } } else D.aSw = 0;
    if (D.aN === 1 || D.aN % 1500 === 1) lg(D.name + ': Ton ' + ch + ' Kanäle, Pegel je Kanal ' + D.aCh.join(' ') + ', benutzt ' + (D.pair + 1) + '/' + (D.pair + 2));
  }
  if (!D.onAudio.size) return;
  const L = new Float32Array(n), R = new Float32Array(n), l = D.pair, r = ch > l + 1 ? l + 1 : l;
  for (let i = 0; i < n; i++) { L[i] = dv[i * ch + l] / 32768; R[i] = dv[i * ch + r] / 32768; }
  for (const cb of D.onAudio) try { cb(L, R, 48000); } catch (e) {}
}

const sleep = ms => new Promise(r => setTimeout(r, ms));
function nextFrame(cap, ms) { return Promise.race([cap.frame(), new Promise((_, rej) => setTimeout(() => rej(new Error('timeout')), ms))]); }

/* Protokoll: alles Wichtige landet in %APPDATA%\Flitzi Local\flitzi-local.log (über die App) */
let ipc = null; try { ipc = require('electron').ipcRenderer; } catch (e) {}
const seenLog = new Set();
function lg(msg, once) { if (once) { if (seenLog.has(msg)) return; seenLog.add(msg); } try { ipc && ipc.send('fz-log', '[DeckLink] ' + msg); } catch (e) {} }
const fourcc = n => { try { const b = Buffer.alloc(4); b.writeUInt32BE(n >>> 0); return b.toString('latin1'); } catch (e) { return String(n); } };
function modeOf(v) {
  const M = MODES.find(m => bm(m[0]) === (v.displayMode >>> 0));
  if (M) return { code: M[0], label: M[1], w: M[2], h: M[3], fps: M[4] };
  const fps = v.fps ? Math.round(v.fps * 100) / 100 : 0;
  return { code: fourcc(v.displayMode || 0), label: v.height + 'p' + (fps || ''), w: v.width, h: v.height, fps: fps || 25 };
}
function setOk(D, M) {
  const ch = D.mode !== M.label || D.status !== 'ok';
  D.mode = M.label; D.w = M.w; D.h = M.h; D.fps = M.fps; D.status = 'ok'; D.err = '';
  if (MODES.some(x => x[0] === M.code)) saveMode(D.i, M.code);
  if (ch) { lg(D.name + ': Signal ' + M.label); for (const cb of D.onInfo) try { cb(info(D)); } catch (e) {} }
}
function noSignal(D) {
  if (D.status === 'kein Signal') return;
  D.status = 'kein Signal'; D.mode = ''; card(D, 'Kein Signal', D.name); lg(D.name + ': kein Signal');
  for (const cb of D.onInfo) try { cb(info(D)); } catch (e) {}
}
async function openCap(D, code, detect) {
  /* möglichst viele Tonkanäle (16 → 8 → 2), damit auch Ton auf höheren Kanälen ankommt */
  const C = D.chOk ? [D.chOk] : [16, 8, 2]; let last = null;
  for (const ch of C) {
    try { const cap = await native().capture({ deviceIndex: D.i, displayMode: bm(code), pixelFormat: bm('2vuy'), channels: ch, sampleRate: 48000, sampleType: 16, formatDetection: !!detect }); D.ch = ch; D.chOk = ch; return cap; }
    catch (e) { last = e; if (!/audio/i.test(String(e && e.message || e))) throw e; }
  }
  throw last;
}
async function run(D) {
  const n = native();
  while (!D.closed) {
    const last = lastMode(D.i), order = [...MODES].sort((a, b) => (b[0] === last) - (a[0] === last));
    const errs = []; let opened = false;
    for (const M of order) {
      if (D.closed) return;
      let cap = null;
      try { cap = await openCap(D, M[0], true); }
      catch (e) {
        D.err = String(e && e.message || e).replace(/^.*found error:\s*/i, ''); errs.push(M[1] + ': ' + D.err);
        if (/busy|in use|access|belegt|currently active/i.test(D.err)) { D.status = 'belegt'; card(D, 'Eingang belegt', 'läuft in einem anderen Programm (vMix, OBS, Media Express?)'); lg(D.name + ': belegt – ' + D.err, true); await sleep(2000); break; }
        continue;
      }
      opened = true; D.cap = cap; D.detect = !!cap.formatDetection;
      lg(D.name + ': geöffnet mit ' + M[1] + (D.detect ? ' + Formaterkennung' : ' (ohne Formaterkennung)') + (cap.supportNote ? ' [' + cap.supportNote + ']' : ''), true);
      let good = 0, bad = 0, frames = 0;
      while (!D.closed) {
        let f; try { f = await nextFrame(cap, frames ? 2000 : 3000); } catch (e) { const m = String(e && e.message || e).replace(/^.*found error:\s*/i, ''); D.err = m; lg(D.name + ': keine Bilder (' + M[1] + '): ' + m, true); break; }
        if (!f || !f.video) continue; frames++;
        if (f.video.hasNoInputSource) {
          bad++;
          if (bad >= 6 || !good) { if (bad === 6 || (!good && bad === 1)) noSignal(D); }
          /* mit Formaterkennung offen bleiben: die Karte meldet sich, sobald ein Signal kommt */
          if (!D.detect && ((!good && bad >= 6) || (good && bad >= 25))) break;
          continue;
        }
        bad = 0; good++;
        setOk(D, f.video.displayMode != null ? modeOf(f.video) : { code: M[0], label: M[1], w: M[2], h: M[3], fps: M[4] });
        D.frames++; paint(D, f); audio(D, f);
      }
      try { cap.stop(); } catch (e) {} D.cap = null;
      if (D.detect && !D.closed) { await sleep(500); break; }   /* Bilder blieben aus → neu öffnen */
      if (good) break;                                           /* Signal weg/gewechselt → neu suchen */
    }
    if (D.closed) return;
    if (!opened && D.status !== 'belegt') {
      D.status = 'Fehler'; D.mode = ''; card(D, 'Eingang lässt sich nicht öffnen', (errs[0] || '').slice(0, 70));
      lg(D.name + ': lässt sich in keinem Format öffnen – ' + errs.join(' | '), true);
      for (const cb of D.onInfo) try { cb(info(D)); } catch (e) {}
      await sleep(3000);
    } else if (!D.detect && D.status !== 'ok') { noSignal(D); await sleep(1500); }
  }
}
/* Diagnose: jedes Format einzeln öffnen und schauen, was ankommt (nur für geschlossene Eingänge) */
async function probe(i) {
  i = +i; if (DEV.has(i)) return ['Eingang ' + i + ' ist gerade offen – erst schließen'];
  const n = native(); if (!n) return ['DeckLink-Modul fehlt: ' + loadErr];
  const out = [];
  for (const M of MODES) {
    let cap = null;
    try { cap = await n.capture({ deviceIndex: i, displayMode: bm(M[0]), pixelFormat: bm('2vuy'), channels: 0, formatDetection: true }); }
    catch (e) { out.push(M[1] + ' FEHLER ' + String(e && e.message || e).replace(/^.*found error:\s*/i, '')); continue; }
    let r = 'keine Bilder';
    try { const f = await nextFrame(cap, 2500); r = f && f.video ? (f.video.hasNoInputSource ? 'Bilder ohne Signal' : 'SIGNAL ' + modeOf(f.video).label) : 'leer'; } catch (e) { r = 'Bildfehler: ' + String(e && e.message || e).replace(/^.*found error:\s*/i, ''); }
    out.push(M[1] + ' offen' + (cap.formatDetection ? '+Erkennung' : '') + (cap.supportNote ? ' [' + cap.supportNote + ']' : '') + ' → ' + r);
    try { cap.stop(); } catch (e) {}
    await sleep(150);
  }
  lg('Probe Eingang ' + i + ': ' + out.join(' | '));
  return out;
}
function info(D) { return { i: D.i, name: D.name, status: D.status, mode: D.mode, width: D.w, height: D.h, fps: D.fps, frames: D.frames, err: D.err || '', detect: !!D.detect, audioPackets: D.aN, audioPeak: D.aPk, audioChannels: D.aCh, audioPair: D.pair + 1 }; }

function open(i, opt) {
  i = +i; let D = DEV.get(i);
  if (D) { D.refs++; return { id: D.cvId, ...info(D) }; }
  const L = list().find(x => x.i === i); if (!L) throw new Error('DeckLink-Eingang ' + i + ' nicht gefunden');
  const cv = document.createElement('canvas'); cv.width = 1920; cv.height = 1080; cv.id = 'fzdl-' + i + '-' + Date.now().toString(36);
  cv.style.cssText = 'position:fixed;left:-10000px;top:0;width:16px;height:9px;pointer-events:none'; (document.body || document.documentElement).appendChild(cv);
  D = { i, name: L.name, cv, cvId: cv.id, refs: 1, aPk: 0, aN: 0, aCh: [], aSw: 0, pair: 0, closed: false, status: 'sucht', mode: '', w: 1920, h: 1080, fps: 50, frames: 0, ch: 2, onAudio: new Set(), onInfo: new Set() };
  DEV.set(i, D); card(D, 'Suche Signal …', L.name); run(D).catch(e => { D.err = String(e); });
  return { id: D.cvId, ...info(D) };
}
function close(i) { const D = DEV.get(+i); if (!D) return; if (--D.refs > 0) return; D.closed = true; try { D.cap && D.cap.stop(); } catch (e) {} DEV.delete(+i); setTimeout(() => { try { D.cv.remove(); } catch (e) {} }, 300); }
function status(i) { const D = DEV.get(+i); return D ? info(D) : null; }
function onAudio(i, cb) { const D = DEV.get(+i); if (!D) return () => {}; D.onAudio.add(cb); return () => D.onAudio.delete(cb); }
function onInfo(i, cb) { const D = DEV.get(+i); if (!D) return () => {}; D.onInfo.add(cb); return () => D.onInfo.delete(cb); }
function version() { const n = native(); try { return n ? String(n.deckLinkVersion()) : ''; } catch (e) { return ''; } }

module.exports = { list, open, close, status, onAudio, onInfo, version, probe, error: () => loadErr, closeAll: () => { for (const D of DEV.values()) { D.refs = 1; close(D.i); } } };
