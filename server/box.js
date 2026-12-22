// Flitzi Local: Flitzi komplett lokal im Hallen-WLAN – ohne Internet.
// • liefert die App aus (einmal online vorbereitet, danach aus dem eigenen Speicher)
// • lädt Bibliotheken/KI-Modelle von CDNs einmal und hält sie lokal (/x/<host>/…)
// • ersetzt den Cloud-Vermittler: Abstimmungen, Fragen, Handy-Fernbedienung, Bühnen-Monitor, OBS-Ausgabe, Stream Deck
// Start: flitzi-local.exe (Windows) bzw. ./flitzi-local – danach öffnet sich http://localhost:8080/box
// Bauen: bun build tools/box/box.js --compile --target=bun-windows-x64 --outfile flitzi-local.exe
import os from 'node:os';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

const VERSION = '1.2';
const BASE = process.env.FLITZI_BOX_DIR || (/[\\/]bun(\.exe)?$/i.test(process.execPath) ? import.meta.dir : path.dirname(process.execPath));
const CONF_FILE = path.join(BASE, 'flitzi-local.json');
let CONF = { port: 8080, up: 'https://flitzi.app', open: true };
try { CONF = Object.assign(CONF, JSON.parse(fs.readFileSync(CONF_FILE, 'utf8'))); } catch (e) {}
if (process.env.FLITZI_PORT) CONF.port = +process.env.FLITZI_PORT;
if (process.env.FLITZI_UP) CONF.up = process.env.FLITZI_UP;
if (process.env.FLITZI_NOOPEN) CONF.open = false;
if (process.argv.includes('--vorschau')) CONF.up = 'https://main-titler-core.cihan-hazar.workers.dev';
const UP = CONF.up.replace(/\/+$/, '');
/* Feste Show-Version (Flitzi-App): die Oberfläche liegt der App bei (resources/ui). Was dort liegt, kommt immer von dort –
   ein Web-Release ändert die laufende App also nicht. Nur was fehlt (große Zusatzdateien), kommt wie bisher online/aus dem Cache. */
const UI_DIR = process.env.FLITZI_UI_DIR && fs.existsSync(path.join(process.env.FLITZI_UI_DIR, 'index.html')) ? path.resolve(process.env.FLITZI_UI_DIR) : null;
let UI_VER = null; try { if (UI_DIR) UI_VER = JSON.parse(fs.readFileSync(path.join(UI_DIR, 'ui-version.json'), 'utf8')); } catch (e) {}
function uiFile(p) { if (!UI_DIR) return null; const f = path.resolve(UI_DIR, '.' + decodeURIComponent(p)); if (!f.startsWith(UI_DIR + path.sep)) return null; try { return fs.statSync(f).isFile() ? f : null; } catch (e) { return null; } }
const DATA = path.join(BASE, 'flitzi-local-daten');
const CACHE = path.join(DATA, 'cache');
const HOSTS = ['cdnjs.cloudflare.com', 'cdn.jsdelivr.net', 'unpkg.com', 'storage.googleapis.com', 'huggingface.co'];
fs.mkdirSync(CACHE, { recursive: true });

/* ---------- Netz: LAN-Adresse, online? ---------- */
function lanIP() {
  const L = [];
  for (const [n, arr] of Object.entries(os.networkInterfaces())) for (const a of arr || []) {
    if (a.family !== 'IPv4' && a.family !== 4) continue; if (a.internal) continue;
    const pr = /^192\.168\./.test(a.address) ? 0 : /^10\./.test(a.address) ? 1 : /^172\.(1[6-9]|2\d|3[01])\./.test(a.address) ? 2 : 3;
    const virt = /vmware|virtual|vbox|hyper-v|vethernet|docker|wsl|loopback|tailscale|zerotier/i.test(n) ? 5 : 0;
    L.push({ ip: a.address, s: pr + virt, n });
  }
  L.sort((a, b) => a.s - b.s); return L.length ? L[0].ip : '127.0.0.1';
}
let LAN = `http://${lanIP()}:${CONF.port}`;
setInterval(() => { LAN = `http://${lanIP()}:${CONF.port}`; }, 30000);
let ONLINE = null;
async function checkOnline() { try { const r = await fetch(UP + '/box-files.json', { method: 'HEAD', signal: AbortSignal.timeout(4000) }); ONLINE = r.ok || r.status < 500; } catch (e) { ONLINE = false; } }
checkOnline(); setInterval(checkOnline, 30000);

/* ---------- Speicher ---------- */
const MIME = { html: 'text/html; charset=utf-8', js: 'text/javascript; charset=utf-8', mjs: 'text/javascript; charset=utf-8', css: 'text/css; charset=utf-8', json: 'application/json', webmanifest: 'application/manifest+json', svg: 'image/svg+xml', png: 'image/png', jpg: 'image/jpeg', jpeg: 'image/jpeg', webp: 'image/webp', gif: 'image/gif', ico: 'image/x-icon', woff2: 'font/woff2', woff: 'font/woff', ttf: 'font/ttf', otf: 'font/otf', wasm: 'application/wasm', mp3: 'audio/mpeg', m4a: 'audio/mp4', wav: 'audio/wav', ogg: 'audio/ogg', mp4: 'video/mp4', webm: 'video/webm', mov: 'video/quicktime', pdf: 'application/pdf', glb: 'model/gltf-binary', gltf: 'model/gltf+json', hdr: 'application/octet-stream', txt: 'text/plain; charset=utf-8', xml: 'application/xml', onnx: 'application/octet-stream', task: 'application/octet-stream', tflite: 'application/octet-stream' };
const mimeOf = p => MIME[(p.split('?')[0].split('.').pop() || '').toLowerCase()] || 'application/octet-stream';
const isText = p => /\.(html|js|mjs|css|json|webmanifest|svg|txt)(\?|$)/i.test(p) || /\/$/.test(p);
function safeJoin(root, rel) {
  rel = decodeURIComponent(rel).replace(/\\/g, '/');
  if (rel.split('/').some(x => x === '..')) return null;
  const p = path.join(root, rel); return p.startsWith(root) ? p : null;
}
function cachePath(host, p, search) {
  let rel = p.replace(/^\/+/, ''); if (!rel || rel.endsWith('/')) rel += 'index.html';
  if (search) rel += '__q' + crypto.createHash('sha1').update(search).digest('hex').slice(0, 12);
  return safeJoin(path.join(CACHE, host), rel);
}
/* externe Adressen auf Flitzi Local umbiegen, damit alles lokal geladen wird */
function rewrite(txt, isIndex) {
  for (const h of HOSTS) txt = txt.split('https://' + h + '/').join('/x/' + h + '/');
  if (isIndex) txt = txt.replace(/<head[^>]*>/i, m => m + `<script>window.FLITZI_BOX=${JSON.stringify({ lan: LAN, v: VERSION, up: UP, ui: UI_VER })};</script>`);
  return txt;
}
async function upFetch(url, ms) {
  const r = await fetch(url, { signal: AbortSignal.timeout(ms || 30000), headers: { 'user-agent': 'Flitzi-Local/' + VERSION } });
  return r;
}
async function store(file, buf) { fs.mkdirSync(path.dirname(file), { recursive: true }); const tmp = file + '.part'; await Bun.write(tmp, buf); fs.renameSync(tmp, file); }

/* Datei liefern: aus dem Speicher, sonst (falls online) holen und merken */
async function serveCached(host, upUrl, p, search, opts) {
  if (host === '_origin') { const uf = uiFile(p); if (uf) return sendFile(uf, p, opts); }   // mitgelieferte Oberfläche zuerst
  const file = cachePath(host, p, search); if (!file) return new Response('Nein', { status: 400 });
  const fresh = opts && opts.fresh; const has = fs.existsSync(file);
  if (has && !fresh) return sendFile(file, p, opts);
  if (ONLINE !== false || !has) {
    try {
      const r = await upFetch(upUrl, fresh ? 4000 : 60000);
      if (r.ok) { const buf = new Uint8Array(await r.arrayBuffer()); await store(file, buf); return sendFile(file, p, opts, r.headers.get('content-type')); }
      if (!has) return new Response(r.status === 404 ? 'Nicht gefunden' : 'Quelle meldet ' + r.status, { status: r.status });
    } catch (e) { if (!has) return new Response('Offline – diese Datei wurde noch nicht vorbereitet: ' + p, { status: 504, headers: { 'content-type': 'text/plain; charset=utf-8' } }); }
  }
  return sendFile(file, p, opts);
}
const textMem = new Map();
async function sendFile(file, p, opts, ct) {
  const h = new Headers({ 'content-type': ct && !/octet/.test(ct) && !isText(p) ? ct : mimeOf(p), 'access-control-allow-origin': '*', 'cross-origin-resource-policy': 'cross-origin' });
  if (opts && opts.nocache) h.set('cache-control', 'no-cache'); else if (/^\/a\//.test(p) || (opts && opts.cdn)) h.set('cache-control', 'public, max-age=31536000, immutable'); else h.set('cache-control', 'public, max-age=3600');
  if (isText(p) || /\.(html|js|mjs|css)$/i.test(file)) {
    const st = fs.statSync(file), k = file + ':' + st.mtimeMs + ':' + LAN; let t = textMem.get(k);
    if (t == null) { t = rewrite(await Bun.file(file).text(), opts && opts.index); textMem.set(k, t); if (textMem.size > 200) textMem.delete(textMem.keys().next().value); }
    return new Response(t, { headers: h });
  }
  return new Response(Bun.file(file), { headers: h });
}

/* ---------- Vermittler (gleiches Verhalten wie der Cloudflare-Worker) ---------- */
const ROOMS = new Map(); // key → {ws:Set, st:{kh,cfg,last,ia}}
const ROOMS_FILE = path.join(DATA, 'kanaele.json');
let saved = {}; try { saved = JSON.parse(fs.readFileSync(ROOMS_FILE, 'utf8')); } catch (e) {}
let saveT = 0; function saveRooms() { clearTimeout(saveT); saveT = setTimeout(() => { const o = {}; for (const [k, R] of ROOMS) if (k.startsWith('ch:') && Object.keys(R.st).length) o[k] = R.st; for (const k in saved) if (!(k in o)) o[k] = saved[k]; saved = o; try { fs.writeFileSync(ROOMS_FILE, JSON.stringify(o)); } catch (e) {} }, 500); }
function room(k) { let R = ROOMS.get(k); if (!R) { R = { ws: new Set(), st: Object.assign({}, saved[k] || {}) }; ROOMS.set(k, R); } return R; }
const byRole = (R, r) => [...R.ws].filter(w => w.data.role === r);
const sha = t => crypto.createHash('sha256').update(String(t)).digest('hex');
const CORS = { 'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' };
function keyOk(R, key, create) { if (key.length < 16) return false; const k = sha(key); if (!R.st.kh) { if (!create) return false; R.st.kh = k; saveRooms(); return true; } return R.st.kh === k; }
function chHttp(req, u, id) {
  const R = room('ch:' + id), key = u.searchParams.get('k') || '';
  if (req.method === 'OPTIONS') return new Response(null, { headers: Object.assign({ 'Access-Control-Allow-Methods': 'GET, POST' }, CORS) });
  const mk = (u.searchParams.get('m') || '').slice(0, 64), st = u.pathname.endsWith('/state');   // m = Moderator-Schlüssel (die Regie prüft ihn selbst)
  if ((st || mk.length < 16) && (!R.st.kh || !keyOk(R, key, false))) return new Response('Schlüssel falsch', { status: 403, headers: CORS });
  const hosts = byRole(R, 'host');
  if (st) return new Response(R.st.api || JSON.stringify({ open: !!hosts.length }), { headers: Object.assign({ 'Content-Type': 'application/json; charset=utf-8' }, CORS) });
  if (!hosts.length) return new Response('Regie ist nicht offen', { status: 409, headers: CORS });
  const g = (k, n) => (u.searchParams.get(k) || '').slice(0, n);
  const o = { t: 'rgc', c: g('c', 20), v: g('v', 300), f: g('f', 40), i: g('i', 8), via: mk.length >= 16 ? 'mod' : 'http' }; if (mk.length >= 16) o.m = mk;
  for (const w of hosts) { try { w.send('@x' + JSON.stringify(o)); } catch (e) {} }
  return new Response('ok', { headers: CORS });
}
function chUpgrade(req, u, id, server) {
  if (req.headers.get('upgrade') !== 'websocket') return new Response('Nur WebSocket', { status: 426 });
  const R = room('ch:' + id), rp = u.searchParams.get('role'), role = rp === 'host' ? 'host' : rp === 'out' ? 'out' : 'viewer';
  if (role === 'host') { if (!keyOk(R, u.searchParams.get('k') || '', true)) return new Response('Schlüssel falsch', { status: 403 }); for (const w of byRole(R, 'host')) { try { w.close(4000, 'ersetzt'); } catch (e) {} } }
  else if (role === 'viewer' && byRole(R, 'viewer').length >= 5000) return new Response('voll', { status: 429 });
  else if (role === 'out' && byRole(R, 'out').length >= 20) return new Response('voll', { status: 429 });
  if (server.upgrade(req, { data: { k: 'ch:' + id, ch: true, role, t: 0 } })) return; return new Response('Upgrade fehlgeschlagen', { status: 400 });
}
function relayUpgrade(req, u, code, server) {
  if (req.headers.get('upgrade') !== 'websocket') return new Response('Nur WebSocket', { status: 426 });
  const R = room(code), rp = u.searchParams.get('role'), role = rp === 'host' ? 'host' : rp === 'voter' ? 'voter' : 'remote';
  if (role === 'host') for (const w of byRole(R, 'host')) { try { w.close(4000, 'ersetzt'); } catch (e) {} }
  else if (role === 'remote' && byRole(R, 'remote').length >= 4) return new Response('voll', { status: 429 });
  else if (role === 'voter' && byRole(R, 'voter').length >= 3000) return new Response('voll', { status: 429 });
  if (server.upgrade(req, { data: { k: code, ch: false, role, t: 0 } })) return; return new Response('Upgrade fehlgeschlagen', { status: 400 });
}
const WS = {
  idleTimeout: 120,
  open(ws) {
    if (ws.data.evp) { let up; try { up = new WebSocket(ws.data.evp); } catch (e) { ws.close(1011, 'kein Server'); return; } ws.data.up = up;
      up.onopen = () => { for (const m of ws.data.q) up.send(m); ws.data.q = []; };
      up.onmessage = e => { try { ws.send(e.data); } catch (x) {} };
      up.onclose = () => { try { ws.close(); } catch (x) {} }; up.onerror = () => { try { ws.close(1011, 'kein Server'); } catch (x) {} };
      return; }
    const R = room(ws.data.k); R.ws.add(ws); const role = ws.data.role;
    if (ws.data.ch) {
      if (role !== 'host') { for (const k of ['cfg', 'last', 'ia']) if (R.st[k]) { try { ws.send(R.st[k]); } catch (e) {} } if (role === 'out') for (const w of byRole(R, 'host')) { try { w.send('@join'); } catch (e) {} } }
      else { try { ws.send(JSON.stringify({ sys: 'hi', viewers: byRole(R, 'viewer').length })); } catch (e) {} }
      return;
    }
    if (role === 'voter') { for (const w of byRole(R, 'host')) { try { w.send('@vjoin'); } catch (e) {} } return; }
    const other = role === 'host' ? 'remote' : 'host';
    try { ws.send(JSON.stringify({ sys: 'hi', peers: byRole(R, other).length })); } catch (e) {}
    for (const w of byRole(R, other)) { try { w.send(JSON.stringify({ sys: 'join', role })); } catch (e) {} }
  },
  message(ws, msg) {
    if (ws.data.evp) { const up = ws.data.up; if (up && up.readyState === 1) up.send(msg); else if (ws.data.q.length < 50) ws.data.q.push(msg); return; }
    if (typeof msg !== 'string') msg = Buffer.from(msg).toString(); if (msg.length > 300000) return;
    if (msg === 'ping') { try { ws.send('pong'); } catch (e) {} return; }
    const R = room(ws.data.k), role = ws.data.role;
    if (ws.data.ch) {
      if (role === 'out') return;
      if (role === 'viewer') { if (!byRole(R, 'host').length || msg.length > 600) return; const now = Date.now(); if (now - ws.data.t < 900) return; ws.data.t = now; for (const w of byRole(R, 'host')) { try { w.send('@v' + msg); } catch (e) {} } return; }
      if (msg.startsWith('@api')) { if (msg.length < 4000) R.st.api = msg.slice(4); return; }   // Zustand für Companion (GET …/state)
      if (msg.startsWith('{"t":"o')) { for (const w of byRole(R, 'out')) { try { w.send(msg); } catch (e) {} } return; }
      if (msg.startsWith('{"t":"cfg"') || msg.startsWith('{"t":"cap"') || msg.startsWith('{"t":"ia"')) { if (msg.length > 200000) return; const key = msg.startsWith('{"t":"cfg"') ? 'cfg' : msg.startsWith('{"t":"cap"') ? 'last' : 'ia'; R.st[key] = msg; saveRooms(); for (const r of ['viewer', 'out']) for (const w of byRole(R, r)) { try { w.send(msg); } catch (e) {} } return; }
      return;
    }
    if (role === 'voter') { if (msg.length > 300) return; const now = Date.now(); if (now - ws.data.t < 1000) return; ws.data.t = now; for (const w of byRole(R, 'host')) { try { w.send('@v' + msg); } catch (e) {} } return; }
    if (role === 'host' && msg.startsWith('@v')) { const m = msg.slice(2); for (const w of byRole(R, 'voter')) { try { w.send(m); } catch (e) {} } return; }
    const other = role === 'host' ? 'remote' : 'host';
    for (const w of byRole(R, other)) { try { w.send(msg); } catch (e) {} }
  },
  close(ws) {
    if (ws.data.evp) { try { ws.data.up && ws.data.up.close(); } catch (e) {} return; }
    const R = room(ws.data.k); R.ws.delete(ws); const role = ws.data.role;
    if (!ws.data.ch && role !== 'voter') { const other = role === 'host' ? 'remote' : 'host'; for (const w of byRole(R, other)) { try { w.send(JSON.stringify({ sys: 'left', role })); } catch (e) {} } }
    if (!R.ws.size && !ws.data.ch) ROOMS.delete(ws.data.k);
  }
};

/* ---------- Vorbereiten: alles für die Live-Regie offline holen ---------- */
const PREP = { run: false, done: 0, total: 0, err: 0, bytes: 0, msg: '', at: 0 };
const LIVE_SET = /^(index\.html|sw\.js|manifest\.webmanifest|box-files\.json|a\/|fonts\/|pwa\/|cardfonts\/|lookfonts\/|looks\/|flitzi\/)/;
const EXTRA = ['https://cdnjs.cloudflare.com/ajax/libs/pdf.js/3.11.174/pdf.min.js', 'https://cdnjs.cloudflare.com/ajax/libs/pdf.js/3.11.174/pdf.worker.min.js'];
async function pool(list, n, fn) { let i = 0; await Promise.all(Array.from({ length: n }, async () => { while (i < list.length) { const x = list[i++]; try { await fn(x); } catch (e) { PREP.err++; } PREP.done++; } })); }
async function prep(all) {
  if (PREP.run) return; Object.assign(PREP, { run: true, done: 0, total: 0, err: 0, bytes: 0, msg: 'Dateiliste wird geholt …', at: Date.now() });
  try {
    const r = await upFetch(UP + '/box-files.json', 15000); if (!r.ok) throw new Error('Dateiliste nicht erreichbar (' + r.status + ')');
    const M = await r.json(); await store(path.join(CACHE, '_origin', 'box-files.json'), JSON.stringify(M));
    const L = M.files.filter(([p]) => all || LIVE_SET.test(p));
    PREP.total = L.length; PREP.msg = 'App-Dateien werden geladen …';
    await pool(L, 6, async ([p, size]) => { const f = cachePath('_origin', '/' + p); if (fs.existsSync(f) && fs.statSync(f).size === size && !/^(index\.html|sw\.js|manifest\.webmanifest)$/.test(p)) return; const x = await upFetch(UP + '/' + p.split('/').map(encodeURIComponent).join('/'), 120000); if (!x.ok) throw new Error(p); const b = new Uint8Array(await x.arrayBuffer()); PREP.bytes += b.length; await store(f, b); });
    /* Bibliotheken aus dem App-Code */
    PREP.msg = 'Bibliotheken werden geladen …'; const urls = new Set(EXTRA);
    const scan = d => { if (!fs.existsSync(d)) return; for (const f of fs.readdirSync(d)) { const p = path.join(d, f); if (fs.statSync(p).isDirectory()) { scan(p); continue; } if (!/\.(js|html)$/.test(f)) continue; const t = fs.readFileSync(p, 'utf8'); for (const m of t.matchAll(/https:\/\/(cdnjs\.cloudflare\.com|cdn\.jsdelivr\.net|unpkg\.com)\/[^'"`\s)]+?\.(?:js|mjs|css|wasm)(?=['"`\s)])/g)) urls.add(m[0]); } };
    scan(path.join(CACHE, '_origin', 'a')); scan(path.join(CACHE, '_origin'));
    const U = [...urls].filter(x => !/\$\{|\+/.test(x)); PREP.total += U.length;
    await pool(U, 4, async x => { const u = new URL(x); const f = cachePath(u.host, u.pathname, u.search); if (fs.existsSync(f)) return; const r2 = await upFetch(x, 120000); if (!r2.ok) throw new Error(x); const b = new Uint8Array(await r2.arrayBuffer()); PREP.bytes += b.length; await store(f, b); });
    PREP.msg = PREP.err ? `Fertig – ${PREP.err} Dateien fehlen (nochmal versuchen).` : 'Fertig – Flitzi läuft jetzt auch ohne Internet.';
    try { fs.writeFileSync(path.join(DATA, 'vorbereitet.json'), JSON.stringify({ at: Date.now(), up: UP, err: PREP.err })); } catch (e) {}
  } catch (e) { PREP.msg = 'Abgebrochen: ' + (e && e.message || e) + (ONLINE === false ? ' – kein Internet.' : ''); }
  PREP.run = false;
}
function prepInfo() { try { return JSON.parse(fs.readFileSync(path.join(DATA, 'vorbereitet.json'), 'utf8')); } catch (e) { return null; } }

/* ---------- Statusseite ---------- */
function boxPage() {
  const P = prepInfo();
  return `<!doctype html><html lang="de"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Flitzi Local</title>
<style>body{font:15px/1.5 system-ui,Segoe UI,sans-serif;background:#0d0d10;color:#eee;margin:0;padding:32px;max-width:760px}h1{font-size:26px;margin:0 0 4px}.m{color:#999}.c{background:#17171c;border:1px solid #2a2a33;border-radius:12px;padding:18px 20px;margin:16px 0}
b.big{font-size:22px;font-family:ui-monospace,Menlo,monospace;color:#ffb07a}button,a.b{font:inherit;background:#ff6b2c;color:#111;border:0;border-radius:8px;padding:10px 16px;cursor:pointer;text-decoration:none;display:inline-block;margin:4px 6px 4px 0;font-weight:600}button.s{background:#2a2a33;color:#eee}.ok{color:#7fe3b0}.no{color:#ff8a65}progress{width:100%;height:10px}</style>
<h1>Flitzi Local</h1><div class="m">Flitzi komplett lokal – Version ${VERSION}</div>
<div class="c"><div>Regie auf <b>diesem Rechner</b> öffnen:</div><a class="b" href="/?regie=1">Live-Regie öffnen</a><a class="b s" href="/">Flitzi öffnen</a>
<p class="m">Wichtig: die Regie immer über <b>http://localhost:${CONF.port}</b> öffnen (Kameras, Export und Offline-Speicher brauchen das).</p></div>
<div class="c"><div>Handys, Tablets, Bühnen-Monitor im <b>gleichen WLAN</b>:</div><b class="big">${LAN}</b><p class="m">QR-Codes in der Regie zeigen automatisch auf diese Adresse. Am besten einen eigenen Router für die Show nehmen – Gäste-WLANs von Hallen blockieren oft Verbindungen zwischen Geräten.</p></div>
<div class="c"><div>Internet: <b id="on" class="${ONLINE ? 'ok' : 'no'}">${ONLINE ? 'verbunden' : ONLINE === false ? 'nicht verbunden – Flitzi Local arbeitet lokal' : 'wird geprüft …'}</b></div>
<div>Offline vorbereitet: <b id="pi">${P ? new Date(P.at).toLocaleString('de-DE') + (P.err ? ` (${P.err} fehlen)` : ' ✓') : 'noch nie'}</b></div>
<p class="m">Einmal mit Internet vorbereiten – dann läuft die Live-Regie ohne Internet. KI-Funktionen (Untertitel, Freistellen …) einmal mit Internet benutzen, dann sind auch deren Modelle gespeichert.</p>
<button id="go">Für offline vorbereiten</button><button id="all" class="s">Alles laden (auch Musik, Vorlagen – groß)</button>
<div id="pr" style="margin-top:10px"></div></div>
<script>const $=i=>document.getElementById(i);async function st(){const r=await fetch('/box/status');const s=await r.json();$('on').textContent=s.online?'verbunden':s.online===false?'nicht verbunden – Flitzi Local arbeitet lokal':'wird geprüft …';$('on').className=s.online?'ok':'no';
$('pr').innerHTML=s.prep.total||s.prep.run?'<progress max="'+(s.prep.total||1)+'" value="'+s.prep.done+'"></progress><div class="m">'+s.prep.msg+' '+s.prep.done+' / '+s.prep.total+' · '+(s.prep.bytes/1e6).toFixed(1)+' MB</div>':'';if(s.prepInfo)$('pi').textContent=new Date(s.prepInfo.at).toLocaleString('de-DE')+(s.prepInfo.err?' ('+s.prepInfo.err+' fehlen)':' ✓');}
$('go').onclick=()=>fetch('/box/prep',{method:'POST'}).then(st);$('all').onclick=()=>fetch('/box/prep?all=1',{method:'POST'}).then(st);setInterval(st,1000);st();</script></html>`;
}

/* ---------- Events (Sendungspunkte, Fahrplan, Am Handy): durchreichen an den Flitzi-Server ----------
   Die Event-Daten liegen beim Flitzi-Server (mehrere Kunden, Schlüssel je Event). Die Regie in der App spricht über diesen Weg mit ihm.
   Publikums-Handys gehen direkt auf die Internet-Adresse (QR-Code zeigt dorthin), nicht über diesen Rechner. */
async function evProxy(req, u, p) {
  const h = {}; for (const k of ['content-type', 'x-ev-key', 'accept']) { const v = req.headers.get(k); if (v) h[k] = v; }
  try {
    const r = await fetch(UP + p + u.search, { method: req.method, headers: h, body: req.method === 'GET' || req.method === 'HEAD' ? undefined : await req.arrayBuffer(), redirect: 'manual', signal: AbortSignal.timeout(15000) });
    const o = new Headers(); for (const k of ['content-type', 'cache-control', 'etag']) { const v = r.headers.get(k); if (v) o.set(k, v); }
    if (!o.has('cache-control')) o.set('cache-control', 'no-store');
    return new Response(await r.arrayBuffer(), { status: r.status, headers: o });
  } catch (e) { return Response.json({ ok: false, error: 'Keine Verbindung zum Flitzi-Server – Internet prüfen.' }, { status: 503, headers: { 'cache-control': 'no-store' } }); }
}

/* ---------- Server ---------- */
const BLOBS = new Map();   // Kanal/Name → Bild (nur im Speicher)
const NOCACHE = /^\/(index\.html|sw\.js|manifest\.webmanifest)?$/;
const server = Bun.serve({
  port: CONF.port, hostname: '0.0.0.0', maxRequestBodySize: 16 * 1024 * 1024, websocket: WS,
  fetch(req, server) { /* WebSocket-Upgrades synchron beantworten (sonst bricht der Browser die Verbindung ab) */
    const u = new URL(req.url), p = u.pathname;
    let w = p.match(/^\/ch\/([a-z0-9]{16,40})$/); if (w) return chUpgrade(req, u, w[1], server);
    w = p.match(/^\/relay\/(\d{6})$/); if (w) return relayUpgrade(req, u, w[1], server);
    w = p.match(/^\/ev\/([A-Za-z0-9]{16,40})\/ws$/); if (w) return server.upgrade(req, { data: { evp: UP.replace(/^http/, 'ws') + p + u.search, q: [] } }) ? undefined : new Response('WebSocket erwartet', { status: 426 });
    return handle(req, server, u, p);
  }
});
async function handle(req, server, u, p) {
    try {
      if (p === '/box' || p === '/box/' || p === '/local' || p === '/local/') return new Response(boxPage(), { headers: { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' } });
      if (p === '/box/status') { const con = { regie: 0, publikum: 0, ausgaben: 0, fern: 0 }; for (const R of ROOMS.values()) for (const w of R.ws) { const r = w.data.role; if (r === 'host') con.regie++; else if (r === 'viewer' || r === 'voter') con.publikum++; else if (r === 'out') con.ausgaben++; else con.fern++; } return Response.json({ v: VERSION, lan: LAN, online: ONLINE, up: UP, prep: PREP, prepInfo: prepInfo(), con }, { headers: CORS }); }
      if (p === '/box/prep' && req.method === 'POST') { const isLocal = /^(127\.|::1|::ffff:127\.)/.test((server.requestIP(req) || {}).address || ''); if (!isLocal) return new Response('Nur am Regie-Rechner', { status: 403 }); prep(u.searchParams.get('all') === '1'); return Response.json({ ok: true }); }
      if (p === '/box-info.json') return Response.json({ lan: LAN, v: VERSION, online: ONLINE }, { headers: CORS });
      if (p === '/fern' || p === '/fern/') return Response.redirect(u.origin + '/#fern', 302);
      if (p === '/kam' || p === '/kam/') return Response.redirect(u.origin + '/#mc', 302);
      let m = p.match(/^\/ch\/([a-z0-9]{16,40})\/(cmd|state)$/); if (m) return chHttp(req, u, m[1]);
      if (p === '/zeit') return Response.json({ t: Date.now() }, { headers: { 'cache-control': 'no-store', ...CORS } });   // Uhr der Regie für die Geräte (gleicher Rechner)
      m = p.match(/^\/ch\/([a-z0-9]{16,40})\/blob\/(slide|prompter)$/); if (m) {   // aktuelles Folienbild bzw. Prompter-Text für die kleine Geräteseite: schreiben nur vom Regie-Rechner, lesen im WLAN
        const k = m[1] + '/' + m[2];
        if (req.method === 'POST') { const isLocal = /^(127\.|::1|::ffff:127\.)/.test((server.requestIP(req) || {}).address || ''); if (!isLocal) return new Response('Nur vom Regie-Rechner', { status: 403 });
          const buf = new Uint8Array(await req.arrayBuffer()); if (buf.length > 8 * 1024 * 1024) return new Response('Zu groß', { status: 413 }); BLOBS.set(k, { type: req.headers.get('content-type') || 'image/jpeg', buf }); return Response.json({ ok: true }); }
        const b = BLOBS.get(k); if (!b) return new Response('', { status: 404, headers: { 'cache-control': 'no-store' } }); return new Response(b.buf, { headers: { 'content-type': b.type, 'cache-control': 'no-store', ...CORS } }); }
      if (/^\/ev\/[A-Za-z0-9]{16,40}\/(pub|img\/[a-f0-9]{32}|api|up)$/.test(p)) return evProxy(req, u, p);
      if (/^\/ev\/[\w-]+\.(js|css|html|svg|png|woff2)$/.test(p)) return serveCached('_origin', UP + p, p, '', { fresh: NOCACHE.test(p), nocache: NOCACHE.test(p) });   // Seiten-Dateien der Publikums-Verwaltung (portal.js, event.css …) – fehlten, Fenster blieb schwarz (Runde 5)
      if (/^\/ev\//.test(p)) return Response.json({ ok: false, error: 'Unbekannte Event-Adresse' }, { status: 404, headers: { 'cache-control': 'no-store' } });
      m = p.match(/^\/hf\/((?:onnx-community|Xenova)\/[\w.-]+\/resolve\/[\w.-]+\/[\w./-]+)$/); if (m) return serveCached('huggingface.co', 'https://huggingface.co/' + m[1], '/' + m[1], '', { cdn: true });
      m = p.match(/^\/x\/([a-z0-9.-]+)(\/.*)$/); if (m) { if (!HOSTS.includes(m[1])) return new Response('Nicht erlaubt', { status: 403 }); return serveCached(m[1], 'https://' + m[1] + m[2] + u.search, m[2], u.search, { cdn: true }); }
      if (req.method !== 'GET' && req.method !== 'HEAD') return new Response('Nur GET', { status: 405 });
      const isIdx = p === '/' || p === '/index.html';
      if (/^\/p\/[A-Za-z0-9]{16,40}$/.test(p)) return serveCached('_origin', UP + '/portal.html', '/portal.html', '', { fresh: true, nocache: true, index: true });   // Publikums-Verwaltung lokal (Daten über /ev/ → Cloud), Links zeigen weiter auf die Cloud
      return serveCached('_origin', UP + (isIdx ? '/' : p), isIdx ? '/index.html' : p, '', { fresh: NOCACHE.test(p), nocache: NOCACHE.test(p), index: isIdx });
    } catch (e) { return new Response('Fehler: ' + (e && e.message || e), { status: 500 }); }
}
console.log(`\n  Flitzi Local ${VERSION} läuft.\n\n  Regie (dieser Rechner):  http://localhost:${server.port}/?regie=1\n  Handys im WLAN:          ${LAN}\n  Status / Vorbereiten:    http://localhost:${server.port}/local\n\n  Quelle: ${UP}\n  Speicher: ${DATA}\n  Fenster offen lassen – Schließen beendet Flitzi Local.\n`);
if (CONF.open) { try { const url = `http://localhost:${server.port}/local`; if (process.platform === 'win32') Bun.spawn(['cmd', '/c', 'start', '', url]); else if (process.platform === 'darwin') Bun.spawn(['open', url]); else Bun.spawn(['xdg-open', url]); } catch (e) {} }
