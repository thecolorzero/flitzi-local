/* Flitzi Local – App-Fenster um die Flitzi-Live-Regie.
   Startet den lokalen Flitzi-Server (läuft auch ohne Internet), öffnet die Regie in einem eigenen Fenster,
   erlaubt Kamera, Mikro und Bildschirme ohne Nachfragen und legt Ausgabe-Fenster auf anderen Monitoren direkt ins Vollbild. */
const { app, BrowserWindow, session, screen, shell, dialog, desktopCapturer, Menu, ipcMain, powerSaveBlocker } = require('electron');
const path = require('path');
const fs = require('fs');
const http = require('http');
const { spawn } = require('child_process');

// Erhöhter Zweitprozess nur für die Windows-Update-Pause (Show-Profil): erledigt das und beendet sich, startet sonst nichts
/* Grafik-Prozess (Architektur B): eigene Instanz nur für die Grafik-Ebene, vom Kern gestartet – sonst nichts */
if (process.argv.includes('--fz-gfx')) { require('./gfxproc').run(); return; }
if (process.argv.includes('--fz-elev')) { const m = process.argv[process.argv.indexOf('--fz-elev') + 1] === 'off' ? 'off' : 'on'; require('./showprof').elevMain(m).then(c => app.exit(c), () => app.exit(3)); return; }
const PORT = +process.env.FLITZI_PORT || 8080;
const ORIGIN = `http://localhost:${PORT}`;
const TEST = !!process.env.FLITZI_TEST;
let server = null, mainWin = null, quitting = false;

app.commandLine.appendSwitch('autoplay-policy', 'no-user-gesture-required');
app.commandLine.appendSwitch('disable-background-timer-throttling');
app.commandLine.appendSwitch('disable-renderer-backgrounding');
app.commandLine.appendSwitch('disable-backgrounding-occluded-windows');
/* Immer die starke Grafikkarte (RTX statt Onboard): Chromium-Schalter + Windows-Grafikeinstellung nur für diese App */
app.commandLine.appendSwitch('force_high_performance_gpu');
/* Feste Hardware-Wahl (Einstellungen → Grafikkarte): Maschine und Chromium laufen auf derselben Karte, nichts springt live um */
const HWS = { adapter: '', adapterName: '', gfxPath: 'gpu' };
try { Object.assign(HWS, JSON.parse(fs.readFileSync(path.join(app.getPath('userData'), 'hardware.json'), 'utf8'))); } catch (e) {}
if (/^-?\d+,\d+$/.test(HWS.adapter || '')) app.commandLine.appendSwitch('use-adapter-luid', HWS.adapter);   // Chromium-Format: hoch,tief
function hwsSave() { try { fs.writeFileSync(path.join(app.getPath('userData'), 'hardware.json'), JSON.stringify(HWS, null, 1)); } catch (e) {} }
app.commandLine.appendSwitch('enable-gpu-rasterization');
app.commandLine.appendSwitch('ignore-gpu-blocklist');
function gpuPref() {
  if (process.platform !== 'win32' || TEST) return;
  try {
    const exe = process.execPath;
    require('child_process').execFile('reg', ['add', 'HKCU\\Software\\Microsoft\\DirectX\\UserGpuPreferences', '/v', exe, '/t', 'REG_SZ', '/d', 'GpuPreference=2;', '/f'], { windowsHide: true }, err => log(err ? 'Grafik-Vorgabe nicht gesetzt: ' + err.message : 'Grafik-Vorgabe: Hohe Leistung für ' + exe));
  } catch (e) { log('Grafik-Vorgabe Fehler', e.message); }
}
let GPU = { name: '', vendor: '', integrated: false, all: [], ven: 0, dev: 0 };
async function gpuCheck() {
  try {
    let I = await app.getGPUInfo('basic'); try { const C = await app.getGPUInfo('complete'); if (C && C.gpuDevice && C.gpuDevice.some(d => d.deviceString)) I = C; } catch (e) {} const D = (I && I.gpuDevice) || [];
    const ven = v => ({ 0x10de: 'NVIDIA', 0x1002: 'AMD', 0x8086: 'Intel', 0x1414: 'Microsoft' }[v] || ('0x' + (v || 0).toString(16)));
    const act = D.find(d => d.active) || D[0] || {};
    GPU = { ven: act.vendorId || 0, dev: act.deviceId || 0, name: act.deviceString || ven(act.vendorId), vendor: ven(act.vendorId), integrated: act.vendorId === 0x8086, all: D.map(d => (d.deviceString || ven(d.vendorId)) + (d.active ? ' (aktiv)' : '')) };
    log('Grafikkarte:', GPU.name, '| alle:', GPU.all.join(', '));
    const strong = D.find(d => d.vendorId === 0x10de || d.vendorId === 0x1002);
    if (GPU.integrated && strong && mainWin && !HWS.adapter) dialog.showMessageBox(mainWin, { type: 'warning', title: 'Falsche Grafikkarte', message: 'Flitzi läuft gerade auf der Onboard-Grafik.', detail: 'Die starke Karte (' + (strong.deviceString || ven(strong.vendorId)) + ') ist jetzt eingestellt und wird nach einem Neustart von Flitzi Local benutzt. Wichtig: alle Monitore an die Grafikkarte anschließen, nicht ans Mainboard.', buttons: ['OK'] });
  } catch (e) { log('Grafik-Info Fehler', e.message); }
}

if (process.env.FLITZI_USERDATA) app.setPath('userData', process.env.FLITZI_USERDATA);
if (!app.requestSingleInstanceLock()) { app.quit(); }
app.on('second-instance', () => { if (mainWin) { if (mainWin.isMinimized()) mainWin.restore(); mainWin.focus(); } });

let LOGN = 0;
function log(...a) { try { const f = path.join(app.getPath('userData'), 'flitzi-local.log'); fs.appendFileSync(f, new Date().toISOString() + ' ' + a.join(' ') + '\n');
    if (++LOGN % 200 === 0 && fs.statSync(f).size > 20 * 1048576) { try { fs.rmSync(f + '.1', { force: true }); } catch (e) {} fs.renameSync(f, f + '.1'); } } catch (e) {} if (TEST) console.log(...a); }   // ab 20 MB umschalten (10 Tage Betrieb)

/* ---------- lokaler Server ---------- */
function ping() { return new Promise(r => { const q = http.get(ORIGIN + '/box/status', res => { res.resume(); r(res.statusCode === 200); }); q.on('error', () => r(false)); q.setTimeout(1500, () => { q.destroy(); r(false); }); }); }
function serverExe() {
  if (process.env.FLITZI_SERVER) return process.env.FLITZI_SERVER;
  const n = process.platform === 'win32' ? 'flitzi-local.exe' : 'flitzi-local';
  const c = [path.join(process.resourcesPath || '', 'server', n), path.join(__dirname, 'server', n)];
  return c.find(f => fs.existsSync(f));
}
/* Feste Show-Version: die Oberfläche liegt der App bei (resources/ui) – ändert sich nur mit einem App-Update */
let UIV = null; function uiDir() { const d = path.join(process.resourcesPath || __dirname, 'ui'); if (!fs.existsSync(path.join(d, 'index.html'))) return null; try { UIV = JSON.parse(fs.readFileSync(path.join(d, 'ui-version.json'), 'utf8')); } catch (e) {} return d; }
/* Kern zuerst (wie CasparCG-Server): läuft immer, auch ohne gestartete Sendung; Format/Ausgänge kommen erst mit „Starten“ */
async function kernUp() { if (process.platform !== 'win32' || !engExe()) return false; if (ENG.sock) return true; try { if (!(await engCleanup())) return false; await engStart(); return !!ENG.sock; } catch (e) { log('Kern startet nicht: ' + e.message); return false; } }
/* ===== Beim Start: verwaiste Videomaschinen wegräumen (Entscheidung 22.12. 20:45, Runde 7: zwei Versionen kämpften um die DeckLink-Karten) =====
   - gleiche Programmdatei, App weg (Absturz der Oberfläche, < 60 s): wird übernommen (engStart)
   - andere Version oder anderer Ordner, App weg: freundlich beenden („quit“ über ihre Pipe), sonst hart
   - die App dazu läuft noch (andere Flitzi-Version offen): fragen */
const pAlive = pid => { try { process.kill(pid, 0); return true; } catch (e) { return e.code === 'EPERM'; } };
const pSleep = ms => new Promise(r => setTimeout(r, ms));
function engProcs() { return new Promise(ok => { require('child_process').execFile('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', "Get-CimInstance Win32_Process -Filter \"Name='flitzi-engine.exe'\" | Select-Object ProcessId,ParentProcessId,ExecutablePath,CommandLine | ConvertTo-Json -Compress"], { windowsHide: true, timeout: 10000 }, (err, out) => {
  try { let j = JSON.parse(String(out || '').trim() || '[]'); if (!Array.isArray(j)) j = [j]; ok(j.filter(Boolean).map(x => ({ pid: +x.ProcessId, ppid: +x.ParentProcessId, exe: String(x.ExecutablePath || ''), cmd: String(x.CommandLine || '') }))); } catch (e) { ok([]); } }); }); }
function pipeUp(pipe) { return new Promise(ok => { const s = require('net').connect('\\\\.\\pipe\\' + pipe); s.once('connect', () => { try { s.destroy(); } catch (e) {} ok(true); }); s.once('error', () => ok(false)); }); }
async function engQuitPipe(pipe) { return new Promise(ok => { const s = require('net').connect('\\\\.\\pipe\\' + pipe); s.once('connect', () => { try { s.write('{"c":"quit","id":0}\n'); } catch (e) {} setTimeout(() => { try { s.destroy(); } catch (e) {} ok(true); }, 300); }); s.once('error', () => ok(false)); setTimeout(() => ok(false), 2000); }); }
async function engCleanup() { const mine = (engExe() || '').toLowerCase(); let L = await engProcs(); if (!L.length) return true;
  for (const P of L) { const par = +((/--parent\s+(\d+)/.exec(P.cmd) || [])[1] || P.ppid || 0), pipe = (/--pipe\s+("?)([^\s"]+)\1/.exec(P.cmd) || [])[2] || '';
    const same = P.exe.toLowerCase() === mine, appAlive = par && par !== process.pid && pAlive(par);
    if (same && pipe === ENG_PIPE && !appAlive) { log('Videomaschine (pid ' + P.pid + ') lief noch von dieser Version ohne App – wird übernommen'); continue; }
    if (appAlive) { log('Andere Flitzi-App läuft noch (App pid ' + par + ', Maschine pid ' + P.pid + ', ' + P.exe + ')');
      const r = dialog.showMessageBoxSync({ type: 'warning', buttons: ['Andere beenden und hier starten', 'Abbrechen'], defaultId: 1, cancelId: 1, noLink: true, title: 'Flitzi Local läuft schon', message: 'Es läuft noch eine andere Flitzi-Local-Version mit eigener Videomaschine.', detail: P.exe + '\n\nZwei Maschinen gleichzeitig kämpfen um die DeckLink-Karten (SDI-Aussetzer). Am besten dort beenden. „Andere beenden“ schaltet dort alle Ausgänge, Aufnahmen und Streams ab.' });
      if (r !== 0) { log('Start abgebrochen: andere Version läuft'); app.exit(0); return false; } }
    else log('Verwaiste Videomaschine (pid ' + P.pid + (same ? '' : ', andere Version: ' + P.exe) + ') – wird sauber beendet');
    if (pipe) await engQuitPipe(pipe); const t0 = Date.now(); while (Date.now() - t0 < 16000 && pAlive(P.pid)) await pSleep(250);
    if (pAlive(P.pid)) { log('Videomaschine pid ' + P.pid + ' reagiert nicht – wird hart beendet'); try { process.kill(P.pid); } catch (e) { log('Beenden ging nicht: ' + e.message); } await pSleep(500); }
    if (appAlive && pAlive(par)) try { process.kill(par); } catch (e) {} }
  return true; }
/* ===== Beenden = alles aus (wie vMix/Aximmetry): Aufnahmen/Streams sauber abschließen, dann Maschine (SDI, Monitore, Dienste) aus ===== */
let SHUT = null;
function shutdownAll(why) { if (SHUT) return SHUT; quitting = true; ENG.want = false; SHUT = (async () => { log('Beenden: alles aus (' + why + ')');
  const L = [...STR.values()]; for (const S of L) strStop(S);
  if (L.length && ENG.sock) { const t0 = Date.now(); while (Date.now() - t0 < 15500) { const sv = await svcList().catch(() => []); if (!sv.some(v => /^str-/.test(v.name) && v.running)) break; await pSleep(300); } log('Aufnahmen/Streams abgeschlossen nach ' + (Date.now() - t0) + ' ms'); }
  const pid = ENG.pid || (ENG.proc && ENG.proc.pid); try { ENG.sock && ENG.sock.write('{"c":"quit","id":0}\n'); } catch (e) {}
  if (pid) { const t1 = Date.now(); while (Date.now() - t1 < 16000 && pAlive(pid)) await pSleep(200); if (pAlive(pid)) { log('Maschine reagiert nicht auf Beenden – wird hart beendet'); try { process.kill(pid); } catch (e) {} } else log('Maschine beendet nach ' + (Date.now() - t1) + ' ms'); }
  if (server) try { server.kill(); } catch (e) {} })().catch(e => log('Beenden: ' + e.message)); return SHUT; }
async function startServer() {
  if (!(process.platform === 'win32' && engExe()) && await ping()) { log('Server läuft schon auf', PORT); return true; }
  const exe = serverExe(); if (!exe) { log('Server-Datei fehlt'); return false; }
  const dir = path.join(app.getPath('userData'), 'server'); fs.mkdirSync(dir, { recursive: true });
  /* Test-Builds von Feature-Branches: vorschau-quelle.txt (vom Build angelegt) zeigt auf die passende Vorschau der Seite – nur *-titler-core-Vorschauen erlaubt */
  let up = null; try { const t = fs.readFileSync(path.join(__dirname, 'vorschau-quelle.txt'), 'utf8').trim(); if (/^https:\/\/[a-z0-9-]+-titler-core\.cihan-hazar\.workers\.dev$/.test(t)) up = t; } catch (e) {}
  if (up) log('Seite kommt aus der Vorschau', up);
  const ui = uiDir(); if (ui) log('Oberfläche aus der App (feste Show-Version):', UIV ? UIV.stand + ' · ' + UIV.app : ui);
  const envO = Object.assign({ FLITZI_NOOPEN: '1', FLITZI_BOX_DIR: dir, FLITZI_PORT: String(PORT) }, up ? { FLITZI_UP: up } : {}, ui ? { FLITZI_UI_DIR: ui } : {});
  /* Architektur B: der Kern startet und überwacht den Netz-Server (läuft weiter, wenn die Bedienung neu startet) */
  if (await kernUp().catch(() => false)) {
    const r = await svcStart('netz', { exe, cmd: winq(process.env.FLITZI_VORSCHAU ? ['--vorschau'] : []), env: svcEnvStr(envO), log: path.join(app.getPath('userData'), 'netz-server.log'), restart: 1, prio: 1 });
    if (r && r.ok) { log('Netz-Server läuft unter dem Kern'); for (let i = 0; i < 60; i++) { if (await ping()) return true; await new Promise(q => setTimeout(q, 500)); } log('Netz-Server unter dem Kern antwortet nicht – starte ihn direkt'); await svcStop('netz'); } }
  server = spawn(exe, process.env.FLITZI_VORSCHAU ? ['--vorschau'] : [], { env: Object.assign({}, process.env, envO), windowsHide: true, stdio: 'ignore' });
  server.on('exit', c => { log('Server beendet', c); server = null; if (!quitting && mainWin) mainWin.webContents.send('fz-server', 'weg'); });
  for (let i = 0; i < 60; i++) { if (await ping()) return true; await new Promise(r => setTimeout(r, 500)); }
  return false;
}

/* ---------- Rechte: alles, was die Regie braucht, ohne Nachfrage – aber nur für die lokale Regie ---------- */
const OK_PERM = new Set(['media', 'mediaKeySystem', 'window-management', 'fullscreen', 'clipboard-read', 'clipboard-sanitized-write', 'notifications', 'local-fonts', 'display-capture', 'pointerLock', 'keyboardLock', 'speaker-selection', 'hid']);
const isOwnLan = u => { try { const x = new URL(u); if (+x.port !== PORT || !/^https?:$/.test(x.protocol)) return false; const ips = Object.values(require('os').networkInterfaces()).flat().map(n => n && n.address); return ips.includes(x.hostname); } catch (e) { return false; } };
const isLocal = u => { try { const x = new URL(u); return (x.hostname === 'localhost' || x.hostname === '127.0.0.1') && +x.port === PORT || u === 'about:blank' || u === ''; } catch (e) { return false; } };
function setupSession(ses) {
  ses.setPermissionRequestHandler((wc, perm, cb, det) => cb(OK_PERM.has(perm) && isLocal((det && det.requestingUrl) || wc.getURL())));
  ses.setPermissionCheckHandler((wc, perm, origin) => OK_PERM.has(perm) && isLocal(origin || (wc && wc.getURL()) || ''));
  ses.setDevicePermissionHandler(d => isLocal(d.origin));
  /* Stream Deck direkt (WebHID): Electron hat keinen Auswahl-Dialog – nur Elgato-Geräte (Hersteller 0x0fd9) und nur für eigene Seiten.
     Kein Gerät → leere Antwort, die Oberfläche meldet dann „Kein Stream Deck gefunden“. */
  ses.on('select-hid-device', (ev, det, cb) => { ev.preventDefault(); let ok = false; try { ok = isLocal(det.frame ? det.frame.url : ''); } catch (e) {} const d = ok && (det.deviceList || []).find(x => x.vendorId === 0x0fd9); cb(d ? d.deviceId : ''); });
  /* Bildschirm oder Fenster teilen: kleine Auswahl statt Browser-Dialog */
  ses.setDisplayMediaRequestHandler(async (req, cb) => {
    try {
      const S = await desktopCapturer.getSources({ types: ['screen', 'window'], thumbnailSize: { width: 0, height: 0 } });
      const L = S.slice(0, 9); if (!L.length) return cb({});
      const r = await dialog.showMessageBox(mainWin, { type: 'question', title: 'Was teilen?', message: 'Welchen Bildschirm oder welches Fenster?', buttons: [...L.map(s => s.name.slice(0, 60)), 'Abbrechen'], cancelId: L.length, noLink: true });
      if (r.response >= L.length) return cb({});
      cb({ video: L[r.response], audio: L[r.response].id.startsWith('screen') && process.platform === 'win32' ? 'loopback' : undefined });
    } catch (e) { cb({}); }
  });
}

/* ---------- Fenster ---------- */
const PRELOAD = path.join(__dirname, 'preload.js');
function winOpts(extra) { return Object.assign({ backgroundColor: '#0a0a0c', autoHideMenuBar: true, icon: path.join(__dirname, 'icon.png'), webPreferences: { preload: PRELOAD, contextIsolation: true, sandbox: false, backgroundThrottling: false } }, extra || {}); }
const SEPW = new Map();   // eigenständige Fenster (eigener Prozess), Schlüssel = Fenstername
function wire(wc) {
  wc.setWindowOpenHandler(({ url, frameName }) => {
    /* Eigene Cloud-Seiten (Publikums-Verwaltung, Zugänge, Fahrplan) in einem App-Fenster statt im externen Browser –
       ohne Preload und in der Sandbox: die Seite bekommt keinen Zugriff auf Maschine oder Dateien. */
    if (url && /^https:\/\/(([a-z0-9-]+\.)*flitzi\.app|[a-z0-9-]+\.cihan-hazar\.workers\.dev)(\/|$)/i.test(url)) {
      const key = 'web:' + (frameName || url); const old = SEPW.get(key);
      if (old && !old.isDestroyed()) { try { if (old.webContents.getURL() !== url) old.loadURL(url); old.show(); old.focus(); } catch (e) {} return { action: 'deny' }; }
      const w = new BrowserWindow({ width: 1360, height: 900, title: 'Flitzi', backgroundColor: '#101012', autoHideMenuBar: true, webPreferences: { contextIsolation: true, sandbox: true, nodeIntegration: false } });
      SEPW.set(key, w); w.on('closed', () => { if (SEPW.get(key) === w) SEPW.delete(key); });
      w.webContents.setWindowOpenHandler(({ url: u }) => { if (/^https?:/.test(u)) shell.openExternal(u); return { action: 'deny' }; });
      w.loadURL(url).catch(e => log('Fenster laden fehlgeschlagen', e && e.message)); return { action: 'deny' };
    }
    if (url && !url.startsWith('about:') && !isLocal(url) && !isOwnLan(url)) { shell.openExternal(url); return { action: 'deny' }; }   // eigene Seiten über die LAN-Adresse (z. B. Moderator-Ansicht) bleiben in der App
    /* Eigene Seiten mit Adresse (3D-Kulisse ?kul=1, Moderator …) als eigenständiges Fenster mit eigenem Prozess öffnen.
       Per window.open liefen sie im Prozess des Hauptfensters – beim Schließen stürzte dann der ganze Prozess ab
       (Haupt- und Ausgabefenster, Code 134; Test 3090, 20.12.). Leere Fenster (about:blank) beschreibt das Hauptfenster selbst
       (Ausgaben, Dock) – die bleiben wie bisher im selben Prozess. */
    if (url && /^https?:/.test(url) && frameName !== '_self') {
      const key = frameName || url; const old = SEPW.get(key);
      if (old && !old.isDestroyed()) { try { if (old.webContents.getURL() !== url) old.loadURL(url); old.show(); old.focus(); } catch (e) {} return { action: 'deny' }; }
      const w = new BrowserWindow(winOpts({ width: 1400, height: 900, title: 'Flitzi' })); SEPW.set(key, w); w.on('closed', () => { if (SEPW.get(key) === w) SEPW.delete(key); });
      wire(w.webContents); w.loadURL(url).catch(e => log('Fenster laden fehlgeschlagen', url, e && e.message)); return { action: 'deny' };
    }
    return { action: 'allow', overrideBrowserWindowOptions: winOpts({ backgroundColor: '#000000', title: 'Flitzi Ausgabe' }) };
  });
  wc.on('did-create-window', (w, det) => {
    wire(w.webContents);
    const nm = det && det.frameName; if (nm) { OUTW.set(nm, w); w.on('closed', () => { if (OUTW.get(nm) === w) OUTW.delete(nm); }); }
    /* Ausgabe-Fenster auf einem anderen Monitor: gleich Vollbild, ohne Doppelklick */
    const fs_ = () => { try { const d = screen.getDisplayMatching(w.getBounds()); if (d.id !== screen.getPrimaryDisplay().id && !w.isFullScreen()) { w.setBounds(d.bounds); w.setFullScreen(true); } } catch (e) {} };
    setTimeout(fs_, 400); w.on('moved', () => setTimeout(fs_, 200));
  });
  wc.on('console-message', (e, l0, m0, n0, s0) => { const level = e && e.level != null ? e.level : l0, msg = e && e.message != null ? e.message : m0, line = e && e.lineNumber != null ? e.lineNumber : n0, src = e && e.sourceId != null ? e.sourceId : s0;   // Electron 45: Angaben am Ereignis
    if (/^FZ-/.test(String(msg))) log('Diagnose:', String(msg).slice(0, 300));
    if (level === 'error' || level >= 3) log('Seite-Fehler:', String(msg).slice(0, 500), src ? '(' + String(src).split('/').pop() + ':' + line + ')' : ''); });
  wc.on('did-fail-load', (e, code, desc, url) => log('Laden fehlgeschlagen', code, desc, url));
  wc.on('render-process-gone', (e, d) => { log('Fenster abgestürzt', d.reason, d.exitCode); if (d.reason !== 'clean-exit' && !quitting) setTimeout(() => { try { wc.reload(); } catch (x) {} }, 800); });
  /* Ablauf-Kern: hängt die Oberfläche, läuft das Bild in der Maschine weiter (Player, NEXT, Uhrzeit-Auslöser übernimmt KERN).
     Hängt sie länger als 8 s, wird sie neu geladen – sie holt sich danach den Zustand aus der Maschine. */
  wc.on('unresponsive', () => { log('Oberfläche antwortet nicht – Maschine läuft weiter'); clearTimeout(wc._fzHang); wc._fzHang = setTimeout(() => { if (quitting) return; log('Oberfläche hängt seit 8 s – lade neu'); try { wc.forcefullyCrashRenderer(); } catch (x) {} setTimeout(() => { try { wc.reload(); } catch (x) {} }, 500); }, 8000); });
  wc.on('responsive', () => { clearTimeout(wc._fzHang); log('Oberfläche antwortet wieder'); });
  wc.on('before-input-event', (e, i) => {
    if (i.type !== 'keyDown') return;
    if (i.key === 'F11') { const w = BrowserWindow.fromWebContents(wc); if (w) w.setFullScreen(!w.isFullScreen()); e.preventDefault(); }
    if (i.key === 'F12' && i.control && i.shift) { wc.openDevTools({ mode: 'detach' }); e.preventDefault(); }
    if (i.key === 'F5' && i.control) { wc.reloadIgnoringCache(); e.preventDefault(); }
  });
}
function errorPage(msg) { return 'data:text/html;charset=utf-8,' + encodeURIComponent(`<!doctype html><meta charset=utf-8><body style="margin:0;display:grid;place-items:center;height:100vh;background:#0a0a0c;color:#eee;font:16px system-ui"><div style="max-width:560px;text-align:center"><h1 style="font-size:22px">Flitzi Local startet nicht</h1><p style="color:#a1a1aa">${msg}</p><p style="color:#71717a;font-size:13px">Protokoll: ${app.getPath('userData').replace(/\\/g, '/')}/flitzi-local.log</p></div>`); }

async function createMain() {
  log('Start Flitzi Local', app.getVersion(), 'Electron', process.versions.electron, 'Port', PORT);
  setupSession(session.defaultSession);
  mainWin = new BrowserWindow(winOpts({ width: 1600, height: 960, minWidth: 1100, minHeight: 700, title: 'Flitzi Local', show: false }));
  wire(mainWin.webContents);
  mainWin.once('ready-to-show', () => { mainWin.maximize(); mainWin.show(); });
  mainWin.on('close', e => { if (TEST) return; if (SHUT) { e.preventDefault(); return; } if (quitting) return;
    /* Entscheidung 22.12. 20:45: Beenden = alles aus. Läuft etwas, kommt eine klare Frage. */
    const live = [...STR.values()].filter(S => S.state === 'live' || S.state === 'start'); const sdi = [...DLLIVE].filter(k => ENGS.dls.has(k)).length, mon = ENGS.wins ? ENGS.wins.size : 0;
    const runs = []; if (engOn()) { if (sdi) runs.push(sdi + ' SDI-Ausgang' + (sdi > 1 ? 'e' : '')); if (mon) runs.push(mon + ' Monitor-Ausgang' + (mon > 1 ? 'e' : '')); }
    for (const S of live) runs.push(S.cfg && S.cfg.kind === 'file' ? 'Aufnahme' : 'Stream');
    const r = dialog.showMessageBoxSync(mainWin, runs.length
      ? { type: 'warning', buttons: ['Alles beenden', 'Abbrechen'], defaultId: 1, cancelId: 1, noLink: true, title: 'Flitzi Local beenden?', message: 'Sendung läuft (' + runs.join(', ') + ') – wirklich beenden?', detail: 'Alles geht aus: SDI- und Monitor-Ausgänge, Grafiken, Handys und QR-Geräte.' + (live.length ? ' Aufnahmen und Streams werden vorher sauber abgeschlossen.' : '') }
      : { type: 'question', buttons: ['Beenden', 'Abbrechen'], defaultId: 1, cancelId: 1, noLink: true, title: 'Flitzi Local beenden?', message: 'Flitzi Local beenden?', detail: 'Alle Ausgaben (Bühne, Handys) werden getrennt.' });
    e.preventDefault(); if (r !== 0) return;
    try { mainWin.loadURL('data:text/html;charset=utf-8,' + encodeURIComponent('<body style="margin:0;display:grid;place-items:center;height:100vh;background:#0a0a0c;color:#a1a1aa;font:15px system-ui">Flitzi Local wird beendet …' + (live.length ? '<br>Aufnahme/Stream wird sauber abgeschlossen.' : '') + '</body>')); } catch (x) {}
    shutdownAll('Fenster geschlossen').then(() => app.exit(0)); });
  mainWin.on('closed', () => { mainWin = null; app.quit(); });
  mainWin.loadURL('data:text/html;charset=utf-8,' + encodeURIComponent('<body style="margin:0;display:grid;place-items:center;height:100vh;background:#0a0a0c;color:#a1a1aa;font:15px system-ui">Flitzi Local startet …</body>'));
  const ok = await startServer();
  if (!ok) { mainWin.loadURL(errorPage('Der lokale Flitzi-Server ließ sich nicht starten. Läuft vielleicht schon ein anderes Programm auf Port ' + PORT + '?')); return; }
  await mainWin.loadURL(ORIGIN + '/?app=1');
}

/* Regie öffnen, sobald die Seite bereit ist (Hinweis aus dem Preload) */
ipcMain.handle('fz-info', () => ({ version: app.getVersion(), port: PORT, test: TEST, gpu: GPU, ui: UIV }));
/* ===== Updates (Installer + Updater + Zurück auf eine frühere Version) =====
   Versionen liegen als Releases auf GitHub (thecolorzero/flitzi-local), behalten werden die letzten 2 (später mehr).
   Nichts passiert automatisch: prüfen ja, laden und installieren nur auf Knopfdruck – und nie im Live- oder Show-Modus. */
const UPD = { st: 'idle', v: '', notes: '', pct: 0, err: '', list: null, au: null, target: '' };
const UPD_REPO = 'thecolorzero/flitzi-local', UPD_LATEST = 'https://github.com/' + UPD_REPO + '/releases/latest/download';
/* Test-Kanal (2.9.0): Test-Builds von Feature-Branches (erkennbar an vorschau-quelle.txt) holen ihre Updates aus der Vorabversion „test-kanal“,
   nicht aus den öffentlichen Releases. Release-Builds von main bleiben bei den Releases, die nur Cihan freigibt. */
const UPD_TEST = (() => { try { return fs.existsSync(path.join(__dirname, 'vorschau-quelle.txt')); } catch (e) { return false; } })(), UPD_TESTURL = 'https://github.com/' + UPD_REPO + '/releases/download/test-kanal';
/* Installation je Benutzer (ab 2.9.0, unter %LOCALAPPDATA%): Update läuft still und ohne Rechte-Abfrage. Ältere Installation für alle Benutzer: wie bisher mit Installer-Fenster. */
const UPD_USER = (() => { try { const l = String(process.env.LOCALAPPDATA || '').toLowerCase(); return !!l && process.execPath.toLowerCase().startsWith(l); } catch (e) { return false; } })();
function updAu() { if (UPD.au !== null) return UPD.au; try { const { autoUpdater } = require('electron-updater'); autoUpdater.autoDownload = false; autoUpdater.autoInstallOnAppQuit = false; autoUpdater.logger = { info: m => log('Update:', String(m).slice(0, 200)), warn: m => log('Update (Warnung):', String(m).slice(0, 200)), error: m => log('Update (Fehler):', String(m).slice(0, 200)), debug: () => {} };
    autoUpdater.on('checking-for-update', () => updSet({ st: 'checking' })); autoUpdater.on('update-not-available', () => updSet({ st: 'none' }));
    autoUpdater.on('update-available', i => updSet({ st: 'available', v: i.version, notes: typeof i.releaseNotes === 'string' ? i.releaseNotes.replace(/<[^>]+>/g, '').slice(0, 2000) : '' }));
    autoUpdater.on('download-progress', p => updSet({ st: 'downloading', pct: Math.round(p.percent || 0) })); autoUpdater.on('update-downloaded', i => updSet({ st: 'ready', v: i.version }));
    autoUpdater.on('error', e => { const m = String(e && e.message || e); if (UPD_TEST && !UPD.target && /404|Cannot find .*latest\.yml/i.test(m)) return updSet({ st: 'none' }); /* Test-Kanal noch leer: kein Fehler */ updSet({ st: 'error', err: m.slice(0, 300) }); }); UPD.au = autoUpdater; } catch (e) { log('Updater fehlt in diesem Build:', e.message); UPD.au = false; } return UPD.au; }
function updSet(o) { Object.assign(UPD, o); for (const w of BrowserWindow.getAllWindows()) try { w.webContents.send('fz-upd', updInfo()); } catch (e) {} }
function updInfo() { return { st: UPD.st, v: UPD.v, notes: UPD.notes, pct: UPD.pct, err: UPD.err, cur: app.getVersion(), ui: UIV, target: UPD.target, mode: KERN.mode || '', can: !!updAu(), kanal: UPD_TEST ? 'test' : '', still: UPD_USER }; }
function updFeed(ver) { const au = updAu(); if (!au) return false; au.allowDowngrade = !!ver; au.setFeedURL({ provider: 'generic', url: ver ? 'https://github.com/' + UPD_REPO + '/releases/download/v' + ver : (UPD_TEST ? UPD_TESTURL : UPD_LATEST) }); UPD.target = ver || ''; return true; }
function updBusy() { if (KERN.mode === 'live' || KERN.mode === 'show') return 'Im Live- oder Show-Modus wird nicht aktualisiert – erst auf „Vorbereiten“ stellen.'; if ([...STR.values()].some(S => S.state === 'live')) return 'Stream oder Aufnahme läuft – erst beenden.'; return ''; }
function updVersions() { return new Promise(ok => { require('https').get('https://api.github.com/repos/' + UPD_REPO + '/releases?per_page=20', { headers: { 'user-agent': 'flitzi-local', accept: 'application/vnd.github+json' } }, r => { let b = ''; r.on('data', d => b += d); r.on('end', () => {
  try { const L = JSON.parse(b); ok(Array.isArray(L) ? L.filter(x => /^v\d+\.\d+\.\d+$/.test(x.tag_name) && !x.draft).map(x => ({ v: x.tag_name.slice(1), date: x.published_at, notes: String(x.body || '').slice(0, 1500), pre: !!x.prerelease })) : []); } catch (e) { ok([]); } }); }).on('error', () => ok([])); }); }
ipcMain.handle('fz-upd', async (e, c) => { const au = updAu(); c = c || {};
  if (c.c === 'info') return updInfo();
  if (!au) return Object.assign(updInfo(), { error: 'Updates gibt es nur in der installierten App (ab Version 2.2).' });
  if (c.c === 'versions') return { ok: true, list: await updVersions(), cur: app.getVersion() };
  if (c.c === 'check') { updFeed(c.v || ''); try { await au.checkForUpdates(); } catch (err) { updSet({ st: 'error', err: err.message }); } return updInfo(); }
  if (c.c === 'download') { const b = updBusy(); if (b) return Object.assign(updInfo(), { error: b }); try { au.downloadUpdate().catch(err => updSet({ st: 'error', err: err.message })); updSet({ st: 'downloading', pct: 0 }); } catch (err) { updSet({ st: 'error', err: err.message }); } return updInfo(); }
  if (c.c === 'install') { const b = updBusy(); if (b) return Object.assign(updInfo(), { error: b }); if (UPD.st !== 'ready') return Object.assign(updInfo(), { error: 'Update ist noch nicht geladen.' });
    log('Update: installiere ' + UPD.v + ' und starte neu' + (UPD_USER ? ' (still, je Benutzer)' : ' (Installer-Fenster, Installation für alle Benutzer)') + (UPD_TEST ? ' · Test-Kanal' : '')); shutdownAll('Update').then(() => au.quitAndInstall(UPD_USER, true)); return { ok: true }; }
  return { ok: false, error: 'unbekannt' }; });
setTimeout(() => { if (TEST || !updAu()) return; updFeed(''); updAu().checkForUpdates().catch(() => {}); setInterval(() => { if (UPD.st === 'idle' || UPD.st === 'none' || UPD.st === 'error') { updFeed(''); updAu().checkForUpdates().catch(() => {}); } }, 6 * 3600 * 1000); }, 30000);
/* ===== Videomaschine (eigener Prozess, Direct3D 12) – Start, Steuerkanal, Wiederanlauf =====
   Die Maschine läuft getrennt von der Oberfläche: hängt oder lädt die Oberfläche neu, läuft das Bild weiter.
   Stürzt die Maschine ab, startet sie hier sofort neu; die Oberfläche bekommt 'restart' und schickt ihren Zustand neu. */
const ENG = { proc: null, sock: null, buf: '', id: 0, wait: new Map(), starting: null, want: false, restarts: 0 };
/* Fester Name je Windows-Benutzer: nur so findet eine neu gestartete App die weiterlaufende Maschine wieder (vorher pid im Namen – Übernahme ging nie) */
const ENG_PIPE = 'flitzi-engine-' + (String((() => { try { return require('os').userInfo().username; } catch (e) { return 'u'; } })()).replace(/[^A-Za-z0-9]/g, '').slice(0, 24) || 'u');
/* ===== Architektur B: der Kern (Videomaschine) startet und überwacht die Dienste =====
   Netz-Server, Stream/Aufnahme (ffmpeg), Grafik-Prozess und Spracherkennung laufen als eigene Prozesse unter der Maschine.
   Die Bedienung ist nur noch Client: schließt oder hängt sie, laufen Dienste und Ausgänge weiter. Stürzt ein Dienst ab, startet ihn der Kern neu. */
const SVC = new Map();   // Name → Auftrag (wird nach einem Neustart der Maschine erneut geschickt)
function winq(a) { return a.map(x => { x = String(x); if (x && !/[\s"]/.test(x)) return x; return '"' + x.replace(/(\\*)"/g, '$1$1\\"').replace(/(\\+)$/, '$1$1') + '"'; }).join(' '); }
function svcEnvStr(o) { return Object.entries(o || {}).filter(([k, v]) => v != null && v !== '').map(([k, v]) => k + '=' + String(v).replace(/[\r\n]/g, '')).join('\n'); }
async function svcStart(name, spec) { SVC.set(name, spec); if (!ENG.sock) return { ok: false, error: 'Kern läuft nicht' }; const r = await engRaw(Object.assign({ c: 'svcstart', name }, spec), 5000); if (!r || !r.ok) log('Dienst ' + name + ' ließ sich nicht starten: ' + ((r && r.error) || '?')); return r; }
async function svcStop(name, grace) { SVC.delete(name); if (!ENG.sock) return { ok: true }; return engRaw({ c: 'svcstop', name, grace: grace | 0 }); }
async function svcList() { if (!ENG.sock) return []; const r = await engRaw({ c: 'svclist' }, 2000); return (r && r.ok && r.list) || []; }
function svcEnsure() { for (const [n, sp] of SVC) if (sp && !n.startsWith('str-')) engRaw(Object.assign({ c: 'svcstart', name: n }, sp), 5000).catch(() => {}); }
const engOn = () => !!ENG.sock && !ENG.idle;   // Maschine „gestartet“ (Format gesetzt) – der Kern allein läuft immer
function engExe() { const p = path.join(__dirname, 'engine', 'flitzi-engine.exe'); return fs.existsSync(p) ? p : null; }
function engEvent(ev) { for (const w of BrowserWindow.getAllWindows()) try { w.webContents.send('fz-eng-event', ev); } catch (e) {} }
function engConnect(tries, gone) { return new Promise((ok, no) => { const net = require('net'); const go = n => { if (gone && gone()) return no(new Error('Maschine hat sich beendet')); const s = net.connect('\\\\.\\pipe\\' + ENG_PIPE);
  s.once('connect', () => { ENG.sock = s; ENG.buf = ''; s.setEncoding('utf8'); setTimeout(svcEnsure, 50);
    s.on('data', d => { ENG.buf += d; let i; while ((i = ENG.buf.indexOf('\n')) >= 0) { const line = ENG.buf.slice(0, i); ENG.buf = ENG.buf.slice(i + 1); let o; try { o = JSON.parse(line); } catch (e) { continue; } const w = ENG.wait.get(o.id); if (w) { ENG.wait.delete(o.id); clearTimeout(w.t); w.ok(o); } } });
    s.on('close', () => { ENG.sock = null; if (ENG.adopted) { ENG.adopted = false; ENG.starting = null; if (ENG.want && ENG.restarts < 20) { ENG.restarts++; log('Übernommene Maschine ist weg – starte neu'); setTimeout(() => engStart().then(() => engRestore()).then(() => engEvent({ t: 'restart', n: ENG.restarts, restored: true })).catch(() => {}), 300); } } for (const w of ENG.wait.values()) { clearTimeout(w.t); w.ok({ ok: false, error: 'Verbindung zur Maschine getrennt' }); } ENG.wait.clear(); }); ok(); });
  s.once('error', () => { if (n <= 0) return no(new Error('Maschine antwortet nicht')); setTimeout(() => go(n - 1), 150); }); }; go(tries); }); }
/* 2.8.5 (Fable N4): Nach einem Neustart wegen der Grafikkarte ins Log schreiben, auf welcher Karte die Maschine jetzt läuft */
async function engGpuBack() { if (!ENG.gpuLost) return; const h = await engRaw({ c: 'hello' }, 2000).catch(() => null); const sec = ((Date.now() - ENG.gpuLost) / 1000).toFixed(1);
  log('Videomaschine läuft wieder nach ' + sec + ' s – Grafikkarte: ' + ((h && h.gpu) || '?') + (h && h.warp ? ' (SOFTWARE-ZEICHNER!)' : '')); ENG.gpuLost = 0; ENG.gpuTry = 0; ENG.fatal = ''; }
function engStart() {
  if (ENG.starting) return ENG.starting; const exe = engExe(); if (!exe) return Promise.reject(new Error('Videomaschine fehlt in dieser App-Version'));
  ENG.want = true; ENG.starting = new Promise((ok, no) => {
   /* Läuft die Maschine noch (Oberfläche abgestürzt, Maschine wartet 60 s)? Gleiche Programmdatei → übernehmen; fremde Version → beenden und eigene starten. */
   engConnect(2).then(async () => { const h = await engRaw({ c: 'hello' }, 2000).catch(() => null); const mine = (engExe() || '').toLowerCase();
     if (!h || !h.ok || String(h.exe || '').toLowerCase() !== mine) { log('Unter dem Pipe-Namen läuft eine andere Videomaschine (' + ((h && h.exe) || 'alte Version') + ') – wird beendet'); try { ENG.sock.write('{"c":"quit","id":0}\n'); } catch (e) {}
       const op = h && h.pid; try { ENG.sock.destroy(); } catch (e) {} ENG.sock = null; const t0 = Date.now(); while (Date.now() - t0 < 16000 && (op ? pAlive(op) : await pipeUp(ENG_PIPE))) await pSleep(300);
       if (op && pAlive(op)) try { process.kill(op); } catch (e) {} ENG.starting = null; return engStart().then(ok, no); }
     ENG.pid = h.pid; ENG.adopted = true; ENG.idle = true; { const z = engsRead(); ENG.idle = !(z && z.fmt); } log('Videomaschine lief nach einem Absturz der Oberfläche weiter – übernommen'); try { await engRaw({ c: 'parent', pid: process.pid }); } catch (e) {}
     try { const o = engsRead(); if (o && o.gfx) { GFX.cfg = o.gfx; setTimeout(() => gfxOpen(GFX.cfg).catch(() => {}), 500); } else if (o && o.fmt) log('Grafik-Ebene fehlt im gespeicherten Zustand – die Oberfläche legt sie beim Start neu an'); } catch (e) {}
     setTimeout(() => strAdopt().catch(() => {}), 800); engEvent({ t: 'adopt' }); ok(); }, () => {
    ENG.idle = !ENGS.fmt;
    const p = spawn(exe, ['--pipe', ENG_PIPE, '--parent', String(process.pid), '--log', path.join(app.getPath('userData'), 'videomaschine.log')].concat(/^-?\d+,\d+$/.test(HWS.adapter || '') ? ['--adapter', HWS.adapter] : [], process.env.FLITZI_WARP ? ['--warp'] : [] /* N4: Software-Zeichner nur noch ausdrücklich (Umgebungsvariable FLITZI_WARP=1) */), { windowsHide: true, stdio: 'ignore', detached: true }); if (!ENG.gpuLost) ENG.fatal = '';   /* detached: sonst hängt Node (libuv) die Maschine an einen Job, der sie beim Beenden der App mitreißt – „Ausgänge weiterlaufen lassen“ ging deshalb nie (Runde 6) */
    ENG.proc = p; ENG.pid = p.pid; log('Videomaschine gestartet (pid ' + p.pid + ')'); setTimeout(() => { try { showProf().engineStarted(); } catch (e) {} }, 500);
    p.on('exit', code => { log('Videomaschine beendet (' + code + ')'); DLLIVE.clear(); ENG.proc = null; ENG.starting = null; if (ENG.sock) try { ENG.sock.destroy(); } catch (e) {}
      if (code === 87) { ENG.gpuLost = Date.now(); ENG.gpuTry = 0; log('Grafikkarte war ausgefallen (Treiber-Reset) – Videomaschine startet neu und stellt die Einrichtung wieder her'); engEvent({ t: 'warn', text: 'Grafikkarte war kurz weg (Treiber-Reset). Die Videomaschine startet neu – SDI ist ein paar Sekunden aus.' }); }
      /* 2.8.5 (Fable N4): Nach einem Ausfall der Grafikkarte ist die richtige Karte oft erst nach einigen Sekunden wieder da. Bis zu 30 s jede Sekunde neu versuchen
         (Code 3 = eingestellte Karte fehlt, Code 4 = gar keine Karte mit Direct3D 12) – nie still auf den Software-Zeichner ausweichen. */
      if ((code === 3 || code === 4) && ENG.want && ENG.gpuLost && Date.now() - ENG.gpuLost < 30000) { ENG.gpuTry = (ENG.gpuTry | 0) + 1; log('Grafikkarte ist noch nicht wieder da – Versuch ' + ENG.gpuTry + ', nächster in 1 s');
        setTimeout(() => engStart().then(() => engRestore()).then(() => engGpuBack()).then(() => engEvent({ t: 'restart', n: ENG.restarts, restored: true })).catch(() => {}), 1000); return; }
      if (code === 4) { ENG.fatal = 'Keine Grafikkarte mit Direct3D 12 gefunden. Die Videomaschine startet nicht auf dem Software-Zeichner. Treiber prüfen – Flitzi versucht es weiter.'; log(ENG.fatal); engEvent({ t: 'fatal', error: ENG.fatal });
        if (ENG.want && ENG.restarts < 20) { ENG.restarts++; setTimeout(() => engStart().then(() => engRestore()).then(() => engGpuBack()).then(() => engEvent({ t: 'restart', n: ENG.restarts, restored: true })).catch(() => {}), 3000); } return; }
      if (code === 3) { ENG.fatal = 'Die eingestellte Grafikkarte (' + (HWS.adapterName || HWS.adapter) + ') ist nicht da. Einstellungen → Grafikkarte.'; log(ENG.fatal); engEvent({ t: 'fatal', error: ENG.fatal }); return; }   // kein stilles Ausweichen
      if (ENG.want && ENG.restarts < 20) { ENG.restarts++; setTimeout(() => engStart().then(() => engRestore()).then(() => engGpuBack()).then(() => engEvent({ t: 'restart', n: ENG.restarts, restored: true })).catch(() => {}), 300); } });
    const tw = Date.now(); engConnect(300, () => p.exitCode !== null).then(c => { const s = ((Date.now() - tw) / 1000); if (s > 5) log('Videomaschine hat sich erst nach ' + s.toFixed(1) + ' s gemeldet (erster Start einer neuen Version: Windows prüft die Datei)'); ok(c); }, e => { ENG.starting = null; no(e); });
   }); }); return ENG.starting;
}
/* Zustand merken, damit die Maschine nach einem Absturz genau so weiterläuft (Format, Eingänge, Ausgänge mit Sync, Programm/Vorschau) */
const DLLIVE = new Set();   /* Runde 12: nur SDI-Ausgänge, die wirklich laufen (ohne Karte: keine) – für die Rückfrage beim Beenden */
const ENGS = { indl: new Map(), fmt: null, inputs: new Set(), wins: new Map(), dls: new Map(), map: new Map(), pgm: null, pvw: null, pl: new Map(), plpos: new Map(), ovl: {}, lut: new Map() };
/* Zustand auch über einen App-Neustart: lief die Maschine beim Beenden, startet sie beim nächsten Start von selbst wieder
   (Format, Eingänge, Monitor-/SDI-Ausgänge, LUTs, Player, Grafik-Ebene, Programm). „Stoppen“ in der Regie löscht das. */
const ENGS_FILE = () => path.join(app.getPath('userData'), 'maschine-zustand.json'); let engsT = null;
/* gewählten Taktgeber aus der Maschine übernehmen (er kann auch automatisch zurückkommen, z. B. SDI 5 neu angelegt) – Ersatz-Takt wird nie gespeichert */
async function engsWant() { if (!ENG.sock) return; try { const r = await engRaw({ c: 'outs' }, 1500); if (!r || !r.ok || r.wantKind == null) return; const K = r.wantKind | 0, D = r.wantDev | 0;
  for (const w of ENGS.wins.values()) w.master = K === 2 && w.mon === D; for (const d of ENGS.dls.values()) d.master = K === 1 && d.dev === D; } catch (e) {} }
/* 2.8.3 (Fable B11): Zustand der Maschine sicher schreiben – mit App-Version, über eine Zwischendatei (Stromausfall lässt nie eine leere Datei),
   vorige Fassung bleibt als .bak. Hat eine NEUERE Version gespeichert, überschreibt diese (ältere) App die Datei nicht, sondern legt eine eigene Kopie an. */
const semv = v => String(v || '0').split('.').map(n => +n || 0).reduce((a, n) => a * 1000 + n, 0);
let ENGS_OLDWARN = false;
function engsWrite(o) { o.app = app.getVersion(); const f = ENGS_FILE(); let cur = null; try { cur = JSON.parse(fs.readFileSync(f, 'utf8')); } catch (e) {}
  if (cur && cur.app && semv(cur.app) > semv(o.app)) { if (!ENGS_OLDWARN) { ENGS_OLDWARN = true; log('Maschinen-Zustand stammt von der neueren Version ' + cur.app + ' – diese App (' + o.app + ') überschreibt ihn nicht, sondern speichert daneben'); } fs.writeFileSync(f + '.v' + o.app + '.json', JSON.stringify(o)); return; }
  const tmp = f + '.tmp'; fs.writeFileSync(tmp, JSON.stringify(o)); try { if (fs.existsSync(f)) fs.copyFileSync(f, f + '.bak'); } catch (e) {} fs.renameSync(tmp, f); }
function engsRead() { const f = ENGS_FILE(); for (const x of [f, f + '.bak']) { try { const o = JSON.parse(fs.readFileSync(x, 'utf8')); if (o && typeof o === 'object') { if (x !== f) log('Maschinen-Zustand war beschädigt – nehme die vorige Fassung (.bak)'); return o; } } catch (e) {} } return null; }
function engsSave() { if (ENG.parked) return; /* 2.8.8: gestoppt – gespeicherte Einrichtung nicht mit dem leeren Zustand überschreiben */ clearTimeout(engsT); engsT = setTimeout(async () => { if (ENG.parked) return; await engsWant(); try {
  const o = ENGS.fmt ? { fmt: ENGS.fmt, inputs: [...ENGS.inputs], indl: [...ENGS.indl], lut: [...ENGS.lut], wins: [...ENGS.wins], dls: [...ENGS.dls], pgm: ENGS.pgm, pvw: ENGS.pvw, pl: [...ENGS.pl], ovl: ENGS.ovl, gfx: GFX.cfg || null } : { fmt: null };
  engsWrite(o); } catch (e) {} }, 400); }
/* 2.8.5 (Fable N8): Der Maschinen-Zustand trägt die App-Version, die ihn geschrieben hat. Fehlt sie (Datei von Hand geändert, sehr alte Fassung,
   halb geschriebene Datei), die vorige Fassung (.bak) hat aber eine, dann im Log warnen und anbieten, die .bak zu nehmen. Der Start wartet nicht auf die Antwort. */
let ENGS_BAKASK = false;
function engsBakCheck(o) { try { if (!o || o.app || ENGS_BAKASK) return; const f = ENGS_FILE(); let b = null; try { b = JSON.parse(fs.readFileSync(f + '.bak', 'utf8')); } catch (e) {} if (!b || typeof b !== 'object' || !b.app) return; ENGS_BAKASK = true;
    const keep = f + '.bak-v' + String(b.app).replace(/[^0-9a-z.]/gi, '') + '.json'; fs.copyFileSync(f + '.bak', keep);   /* sichern: das nächste Speichern überschreibt die .bak */
    const cnt = z => ((z.dls || []).length + (z.wins || []).length) + ' Ausgänge, ' + (z.inputs || []).length + ' Eingänge';
    log('WARNUNG: Maschinen-Zustand ohne Versionsangabe (' + cnt(o) + '). Die vorige Fassung (.bak) stammt von Version ' + b.app + ' (' + cnt(b) + ') – sie lässt sich wiederherstellen.');
    engEvent({ t: 'warn', text: 'Die gespeicherte Einrichtung der Videomaschine hat keine Versionsangabe. Es gibt eine vorige Fassung von Version ' + b.app + '.' });
    const ask = () => { if (!mainWin || mainWin.isDestroyed()) return; dialog.showMessageBox(mainWin, { type: 'warning', title: 'Einrichtung der Videomaschine', noLink: true, buttons: ['Vorige Fassung nehmen und neu starten', 'So lassen'], defaultId: 1, cancelId: 1,
      message: 'Die gespeicherte Einrichtung hat keine Versionsangabe.', detail: 'Jetzt geladen: ' + cnt(o) + '.\nVorige Fassung (Version ' + b.app + '): ' + cnt(b) + '.\n\nNimmst du die vorige Fassung, bleibt die jetzige als Kopie daneben liegen (…ohne-version.json). Flitzi startet danach neu.' }).then(r => {
        if (r.response !== 0) { log('Maschinen-Zustand: jetzige Fassung behalten (Antwort im Dialog)'); return; }
        try { fs.copyFileSync(f, f + '.ohne-version.json'); fs.copyFileSync(keep, f); try { fs.copyFileSync(keep, f + '.bak'); } catch (e) {} log('Maschinen-Zustand: vorige Fassung (.bak, Version ' + b.app + ') wiederhergestellt – Neustart'); app.relaunch(); app.quit(); } catch (e) { log('Maschinen-Zustand: .bak ließ sich nicht übernehmen: ' + e.message); } }).catch(() => {}); };
    if (mainWin) setTimeout(ask, 2500); else app.once('browser-window-created', () => setTimeout(ask, 4000)); } catch (e) {} }
function engsFill(o) { ENGS.fmt = o.fmt; for (const i of o.inputs || []) ENGS.inputs.add(i); for (const [k, v] of o.indl || []) ENGS.indl.set(k, v); for (const [k, v] of o.lut || []) ENGS.lut.set(k, v);
  for (const [k, v] of o.wins || []) ENGS.wins.set(k, v); for (const [k, v] of o.dls || []) ENGS.dls.set(k, v); ENGS.pgm = o.pgm; ENGS.pvw = o.pvw; for (const [k, v] of o.pl || []) ENGS.pl.set(k, v); ENGS.ovl = o.ovl || {}; if (o.gfx) GFX.cfg = o.gfx; }
async function engsAuto() { let o = null; o = engsRead(); if (!o) return; engsBakCheck(o); if (!o || !o.fmt || !engExe() || (ENG.sock && !ENG.idle)) return;
  engsFill(o);
  log('Start: Einrichtung der Videomaschine wird wiederhergestellt (Format, Eingänge, Ausgänge)'); try { await engStart(); ENG.idle = false; if (!ENG.adopted) await engRestore(); engEvent({ t: 'restart', n: 0, restored: true, auto: true }); } catch (e) { log('Videomaschine Autostart: ' + e.message); } }
/* ---------- In-to-Out-Latenz der SDI-Ausgänge (wie Aximmetry): Bilder Vorlauf bei der Karte. Wird sie nicht gehalten, kommt eine Meldung mit Lösung. ---------- */
const LAT = { prev: new Map(), lastMsg: new Map(), born: new Map(), busy: false };
async function latApply() { if (ENG.sock && HWS.outLat) await engRaw({ c: 'outlat', lat: HWS.outLat }); }
setInterval(async () => { if (!ENG.sock || LAT.busy) return; const r = await engRaw({ c: 'outs' }, 2500); if (!r || !r.ok) return; const now = Date.now();
  for (const o of r.list || []) { if (o.kind !== 'sdi') continue; const bad = (o.latMiss || 0) + (o.late || 0) + (o.dropped || 0), p = LAT.prev.get(o.win); LAT.prev.set(o.win, bad); if (!LAT.born.has(o.win)) LAT.born.set(o.win, now);
    if (p == null || bad <= p || now - LAT.born.get(o.win) < 5000) continue;   /* Anlaufbilder beim Anlegen/Umstellen zählen nicht */
      if (now - (LAT.lastMsg.get(o.win) || 0) < 15000) continue; LAT.lastMsg.set(o.win, now);
    const msg = `SDI-Ausgang ${o.name || o.win}: In-to-Out-Latenz von ${o.lat} Bildern wird nicht gehalten (${bad - p} Bilder zu spät).`, hint = `Lösung: ⚙ Einstellungen → Hardware → In-to-Out-Latenz auf ${Math.min(8, (o.lat || 3) + 1)} stellen oder „Latenz automatisch ermitteln“.`;
    log(msg + ' ' + hint); engEvent({ t: 'latency', win: o.win, lat: o.lat, msg, hint }); } }, 2000);
async function latAuto() {   // kleinsten Wert suchen, der sauber läuft (je Stufe 4 s messen)
  if (KERN.mode === 'live' || KERN.mode === 'show') return { ok: false, error: 'Nur in der Vorbereitung – beim Messen kann ein Bild hängen.' };
  const sdi = async () => { const r = await engRaw({ c: 'outs' }, 2500); return ((r && r.list) || []).filter(o => o.kind === 'sdi'); };
  if (!(await sdi()).length) return { ok: false, error: 'Kein SDI-Ausgang offen – erst einen Ausgang anlegen.' };
  LAT.busy = true; const res = []; let found = 0;
  try { for (let lat = 1; lat <= 6 && !found; lat++) { await engRaw({ c: 'outlat', lat }); await new Promise(r => setTimeout(r, 1500));
      const a = await sdi(); const sum = L => L.reduce((n, o) => n + (o.latMiss || 0) + (o.late || 0) + (o.dropped || 0), 0); const s0 = sum(a);
      await new Promise(r => setTimeout(r, 4000)); const s1 = sum(await sdi()); res.push({ lat, bad: s1 - s0 }); if (s1 - s0 === 0) found = lat; } }
  finally { LAT.busy = false; LAT.prev.clear(); }
  const lat = found || 6; HWS.outLat = lat; hwsSave(); await engRaw({ c: 'outlat', lat }); log('In-to-Out-Latenz automatisch: ' + lat + ' Bilder', JSON.stringify(res)); return { ok: true, lat, tried: res, clean: !!found }; }
/* ---------- Langzeit-Protokoll (z. B. 8-h-Test): alle 10 s eine Zeile CSV mit Takt, Bildern, Drift, Last, Ton, Notbetrieb ---------- */
const PROT = { on: false, file: '', t0: 0, f0: 0, n: 0, last: null, sum: null, tm: null };
function protDir() { const d = path.join(app.getPath('userData'), 'protokolle'); try { fs.mkdirSync(d, { recursive: true }); } catch (e) {} return d; }
async function protTick() { if (!PROT.on) return; const [S, O, A] = await Promise.all([engRaw({ c: 'stats' }, 2500), engRaw({ c: 'outs' }, 2500), engRaw({ c: 'audio' }, 2500)]); const now = Date.now(), up = (now - PROT.t0) / 1000;
  const ok = S && S.ok; if (ok && !PROT.f0) { PROT.f0 = S.frames; PROT.t0f = now; }
  const exp = ok && PROT.t0f ? (now - PROT.t0f) / 1000 * (S.target || 50) : 0, drift = ok && PROT.f0 ? Math.round((S.frames - PROT.f0) - exp) : '';
  const od = ((O && O.list) || []).map(o => (o.kind === 'sdi' ? 'SDI' + (o.dev + 1) : o.kind === 'enc' ? 'Enc' + o.win : 'Mon' + ((o.mon | 0) + 1)) + ':' + ((o.dropped || 0) + (o.late || 0))).join(' ');
  const row = [new Date(now).toISOString(), Math.round(up), ok ? 1 : 0, ok ? S.fps.toFixed(2) : '', ok ? S.frames : '', drift, ok ? (S.dropped || 0) + (S.late || 0) : '', ok ? Math.round(S.cpuSys || 0) : '', ok ? (S.cpuMs || 0).toFixed(2) : '', ok ? (S.cpuMsMax || 0).toFixed(2) : '', ok ? (S.gpuMs || 0).toFixed(2) : '', ok ? (S.gpuMsMax || 0).toFixed(2) : '', ok ? S.clock : '', ok ? (S.freerun ? 1 : 0) : '', ok ? (S.notbetrieb ? 1 : 0) : '', ok ? S.bufMB : '', Math.round(process.memoryUsage().rss / 1048576), A && A.ok ? Math.max(A.L, A.R) : '', NOT.hangs, NOT.kills, ENG.restarts || 0, '"' + od + '"'];
  try { fs.appendFileSync(PROT.file, row.join(';') + '\r\n'); } catch (e) {} PROT.n++;
  const Z = PROT.sum; if (ok) { Z.maxGpu = Math.max(Z.maxGpu, S.gpuMsMax || 0); Z.maxCpu = Math.max(Z.maxCpu, S.cpuMsMax || 0); Z.drop = (S.dropped || 0) + (S.late || 0) - Z.drop0; Z.drift = drift; Z.fpsMin = Math.min(Z.fpsMin, S.fps); if (S.freerun) Z.free++; } else Z.miss++;
  PROT.last = { up, drift, fps: ok ? S.fps : 0 }; }
function protState() { return { on: PROT.on, file: PROT.file, rows: PROT.n, sec: PROT.on ? Math.round((Date.now() - PROT.t0) / 1000) : 0, sum: PROT.sum, last: PROT.last }; }
/* ---------- Ausfallschutz: Notbild für den Notbetrieb der Maschine + App-Wächter (startet eine hängende Maschine neu) ---------- */
const NOT = { cfg: { mode: 0, has: false, restartSec: 10 }, since: 0, miss: 0, hangs: 0, kills: 0, last: false };
try { Object.assign(NOT.cfg, JSON.parse(fs.readFileSync(path.join(app.getPath('userData'), 'notbild.json'), 'utf8'))); } catch (e) {}
function notSave() { try { fs.writeFileSync(path.join(app.getPath('userData'), 'notbild.json'), JSON.stringify(NOT.cfg)); } catch (e) {} }
function uyvyFrom(bgra, W, H) { const o = Buffer.alloc(W * H * 2); for (let i = 0, j = 0; i < W * H; i += 2, j += 4) { const a = i * 4, b = a + 4;   // BT.709, begrenzter Bereich
    const y = (B, G, R) => 16 + (0.1826 * R + 0.6142 * G + 0.0620 * B), r1 = bgra[a + 2], g1 = bgra[a + 1], b1 = bgra[a], r2 = bgra[b + 2], g2 = bgra[b + 1], b2 = bgra[b], R = (r1 + r2) / 2, G = (g1 + g2) / 2, B = (b1 + b2) / 2;
    o[j] = Math.round(128 - 0.1006 * R - 0.3386 * G + 0.4392 * B); o[j + 1] = Math.round(y(b1, g1, r1)); o[j + 2] = Math.round(128 + 0.4392 * R - 0.3989 * G - 0.0403 * B); o[j + 3] = Math.round(y(b2, g2, r2)); } return o; }
async function notPush() { if (!ENG.sock) return null; const o = { c: 'notbild', mode: NOT.cfg.mode };
  const png = path.join(app.getPath('userData'), 'notbild.png');
  if (NOT.cfg.has && ENGS.fmt && fs.existsSync(png)) { try { const { nativeImage } = require('electron'); const W = ENGS.fmt.w, H = ENGS.fmt.h; const im = nativeImage.createFromPath(png).resize({ width: W, height: H, quality: 'best' }); const bm = im.toBitmap();
      if (bm.length === W * H * 4) { const f = path.join(app.getPath('userData'), 'notbild.uyvy'); fs.writeFileSync(f, uyvyFrom(bm, W, H)); Object.assign(o, { file: f, w: W, h: H }); } } catch (e) { log('Notbild: ' + e.message); } }
  return engRaw(o); }
setInterval(async () => { if (!ENG.sock || !ENG.proc) { NOT.miss = 0; NOT.since = 0; return; } const r = await engRaw({ c: 'stats' }, 2500);
  if (!r || !r.ok) { if (++NOT.miss >= 4 && ENG.proc) { NOT.kills++; log('Wächter: Maschine antwortet nicht mehr – Neustart'); engEvent({ t: 'notkill', why: 'antwortet nicht' }); try { ENG.proc.kill(); } catch (e) {} NOT.miss = 0; } return; }
  NOT.miss = 0; const on = !!r.notbetrieb; if (on !== NOT.last) { NOT.last = on; if (on) { NOT.hangs++; NOT.since = Date.now(); } engEvent({ t: 'not', on, ms: r.beatMs }); }
  if (on && NOT.cfg.restartSec > 0 && Date.now() - NOT.since > NOT.cfg.restartSec * 1000 && ENG.proc) { NOT.kills++; log('Wächter: Takt hängt seit ' + NOT.cfg.restartSec + ' s – Maschine wird neu gestartet'); engEvent({ t: 'notkill', why: 'Takt hängt' }); NOT.since = Date.now(); try { ENG.proc.kill(); } catch (e) {} } }, 1000);
// Ton-Einstellungen der Maschine (je Eingang Pegel/Stumm/Ton-folgt-Bild/Kanalpaar/Delay, Summe, Testton) bleiben auch über App-Neustarts erhalten
const ATON = { in: {}, g: {} }; try { Object.assign(ATON, JSON.parse(fs.readFileSync(path.join(app.getPath('userData'), 'maschinenton.json'), 'utf8'))); } catch (e) {}
function atonSave() { try { fs.writeFileSync(path.join(app.getPath('userData'), 'maschinenton.json'), JSON.stringify(ATON)); } catch (e) {} }
function atonApply(i) { const x = ATON.in[i]; if (x && Object.keys(x).length) engRaw(Object.assign({ c: 'audio', i }, x)).catch(() => {}); }
function engTrack(cmd, res) { if (!res || !res.ok) return; const c = cmd.c; if (c !== 'state' || ENGS.pgm !== res.program || ENGS.pvw !== res.preview) engsSave();
  if (c === 'audio') { const K = ['gain', 'mute', 'afv', 'pair', 'delay']; let ch = false;
    if (cmd.i != null && cmd.i >= 0) { const x = ATON.in[cmd.i] || (ATON.in[cmd.i] = {}); for (const k of K) if (k in cmd) { x[k] = cmd[k]; ch = true; } }
    for (const k of ['master', 'tone', 'target' /* N5: Sollvorrat Kamera-Ton */]) if (k in cmd) { ATON.g[k] = cmd[k]; ch = true; } if (ch) atonSave(); return; }
  if (c === 'pip') { ENGS.pip = ENGS.pip || {}; ENGS.pip[cmd.slot | 0] = Object.assign({}, cmd, { cut: 1 }); return; }
  if (c === 'plload') { const k = res.p != null ? res.p : cmd.p; const o = Object.assign({}, cmd); delete o.id; o.p = k; ENGS.pl.set(k, o); return; }
  if (c === 'plset') { const o = ENGS.pl.get(cmd.p); if (o) { const x = Object.assign({}, cmd); delete x.id; delete x.c; Object.assign(o, x); } return; }
  if (c === 'plclose') { ENGS.pl.delete(cmd.p); ENGS.plpos.delete(cmd.p); return; }
  if (c === 'ovl') { ENGS.ovl[cmd.layer | 0] = Object.assign({}, cmd, { sec: 0 }); return; }
  // Mischpult: Kanalzüge, Gruppen/Aux und Summe merken (Feld für Feld, flach – wie die Maschine sie bekommt)
  if (c === 'strip' && cmd.src != null) { const M = ATON.mix = ATON.mix || { s: {}, b: {}, m: {} }; const x = M.s[cmd.src] || (M.s[cmd.src] = {}); for (const [k, v] of Object.entries(cmd)) if (k !== 'c' && k !== 'id' && k !== 'src') x[k] = v; atonSave(); return; }
  if (c === 'bus' && cmd.bus != null) { const M = ATON.mix = ATON.mix || { s: {}, b: {}, m: {} }; const x = M.b[cmd.bus] || (M.b[cmd.bus] = {}); for (const [k, v] of Object.entries(cmd)) if (k !== 'c' && k !== 'id' && k !== 'bus' && k !== 'talk') x[k] = v; atonSave(); return; }   // Talkback ist ein Tastendruck – nie speichern
  // NDI: Eingänge und Ausgänge merken (kommen nach einem Neustart der Maschine wieder)
  if (c === 'ndiin' && cmd.k != null && 'src' in cmd) { const N = ATON.ndi = ATON.ndi || { in: {}, out: {} }; if (cmd.src) N.in[cmd.k] = { src: cmd.src, name: cmd.name || '' }; else delete N.in[cmd.k]; atonSave(); return; }
  if (c === 'ndiout' && cmd.out != null) { const N = ATON.ndi = ATON.ndi || { in: {}, out: {} }; if (cmd.close) delete N.out[cmd.out]; else N.out[cmd.out] = Object.assign(N.out[cmd.out] || {}, ...['name', 'src', 'audio'].filter(q => q in cmd).map(q => ({ [q]: cmd[q] }))); atonSave(); return; }
  if (c === 'talk') { const M = ATON.mix = ATON.mix || { s: {}, b: {}, m: {} }; M.t = Object.assign(M.t || {}, ...['src', 'dimDb'].filter(q => q in cmd).map(q => ({ [q]: cmd[q] }))); atonSave(); return; }
  if (c === 'jload' && cmd.slot != null) { const J = ATON.jin = ATON.jin || { s: {}, v: {} }; if (cmd.file) J.s[cmd.slot] = Object.assign(J.s[cmd.slot] || {}, { file: cmd.file, name: cmd.name || '' }); else delete J.s[cmd.slot]; atonSave(); return; }
  if (c === 'jcfg' && cmd.slot != null) { const J = ATON.jin = ATON.jin || { s: {}, v: {} }; const x = J.s[cmd.slot]; if (x) { x.cfg = x.cfg || {}; for (const [k, v] of Object.entries(cmd)) if (!['c', 'id', 'slot'].includes(k)) x.cfg[k] = v; atonSave(); } return; }
  if (c === 'jvol') { const J = ATON.jin = ATON.jin || { s: {}, v: {} }; for (const q of ['gain', 'mute']) if (q in cmd) J.v[q] = cmd[q]; atonSave(); return; }
  if (c === 'mastercfg') { const M = ATON.mix = ATON.mix || { s: {}, b: {}, m: {} }; for (const [k, v] of Object.entries(cmd)) if (k !== 'c' && k !== 'id' && k !== 'loudReset') M.m[k] = v; atonSave(); return; }
  if (c === 'asio') { const A = ATON.asio = ATON.asio || {}; for (const q of ['driver', 'master', 'monitor', 'mongain', 'aux0', 'aux1', 'aux2', 'aux3']) if (q in cmd) A[q] = cmd[q]; if (cmd.driver === '') ATON.asio = null; atonSave(); return; }
  if (c === 'ain' && 'asio' in cmd) { const k = cmd.k | 0; if (cmd.asio) ATON.ain = Object.assign(ATON.ain || {}, { [k]: { asio: 1, ch: cmd.ch, name: cmd.name || '' } }); else if (ATON.ain) delete ATON.ain[k]; atonSave(); return; }
  if (c === 'ain' && 'dev' in cmd) { const k = cmd.k | 0; if (cmd.dev) ATON.ain = Object.assign(ATON.ain || {}, { [k]: { dev: cmd.dev, name: cmd.name || '' } }); else if (ATON.ain) delete ATON.ain[k]; atonSave(); }
  if (c === 'ain' && cmd.k != null) { const x = (ATON.ain || {})[cmd.k | 0]; if (x) { for (const q of ['gain', 'mute', 'delay', 'follow']) if (q in cmd) x[q] = cmd[q]; atonSave(); } return; }
  if (c === 'amon') { if (cmd.off) ATON.amon = null; else ATON.amon = Object.assign(ATON.amon || {}, ...['dev', 'name', 'gain'].filter(q => q in cmd).map(q => ({ [q]: cmd[q] }))); atonSave(); return; }
  if (c === 'open') setTimeout(() => atonApply(cmd.i), 50);
  if (c === 'format') setTimeout(() => notPush().catch(() => {}), 80);
  if (c === 'format') setTimeout(() => latApply().catch(() => {}), 60);
  if (c === 'format' && Object.keys(ATON.g).length) setTimeout(() => engRaw(Object.assign({ c: 'audio' }, ATON.g)).catch(() => {}), 50);
  if (c === 'format' && !ENGS._devs) { ENGS._devs = true; setTimeout(() => atonDevs().catch(() => {}), 120); }
  if (c === 'format') { ENGS.fmt = { w: cmd.w, h: cmd.h, fps: cmd.fps, den: cmd.den, inter: !!cmd.inter, bits: cmd.bits | 0 || 8 }; if (GFX.cfg && (GFX.w !== cmd.w || GFX.h !== cmd.h)) setTimeout(() => gfxOpen(GFX.cfg).catch(() => {}), 300); }
  else if (c === 'dlout') { if (cmd.master) { for (const w of ENGS.wins.values()) w.master = false; for (const w of ENGS.dls.values()) w.master = false; } ENGS.dls.set(res.win, { dev: cmd.dev, master: !!cmd.master, src: cmd.src | 0 }); ENGS.map.set(res.win, res.win); DLLIVE.add(res.win); }
  else if (c === 'dlclose') { ENGS.dls.delete(cmd._orig || cmd.id); DLLIVE.delete(cmd._orig || cmd.id); DLLIVE.delete(cmd.id); }
  else if (c === 'indelay') { if (+cmd.ms > 0) ENGS.indl.set(cmd.i, +cmd.ms); else ENGS.indl.delete(cmd.i); }
  else if (c === 'src') { const id = cmd._orig || cmd.id, w = ENGS.wins.get(id), d = ENGS.dls.get(id); if (w) w.which = cmd.src; if (d) d.src = cmd.src; }
  else if (c === 'delay') { const id = cmd._orig || cmd.id, w = ENGS.wins.get(id) || ENGS.dls.get(id); if (w) w.ms = cmd.ms; }
  else if (c === 'master') { const id = cmd._orig || cmd.id; for (const [k, w] of ENGS.wins) w.master = k === id; for (const [k, w] of ENGS.dls) w.master = k === id; }
  else if (c === 'lut') { if (cmd.file) ENGS.lut.set(cmd.i, { file: cmd.file, mix: cmd.mix }); else ENGS.lut.delete(cmd.i); }
  else if (c === 'open') ENGS.inputs.add(cmd.i); else if (c === 'close') ENGS.inputs.delete(cmd.i);
  else if (c === 'win') { for (const [k, w] of ENGS.wins) if (w.mon === cmd.mon) ENGS.wins.delete(k);   /* ein Monitor = ein Ausgang */ ENGS.wins.set(res.win, Object.assign({ mon: cmd.mon, which: cmd.which, master: false /* 2.8.1: Monitore nie Takt */ }, cmd.w ? { w: cmd.w, h: cmd.h, hz: cmd.hz } : {})); ENGS.map.set(res.win, res.win);
    if (!cmd.w) { const key = res.win; engRaw({ c: 'monitors' }).then(m => { const x = ((m && m.list) || []).find(z => z.i === cmd.mon), w = ENGS.wins.get(key);   /* ohne gewähltes Format: das gerade laufende merken (nach PC-Neustart stellt Windows sonst 60 Hz ein) */
      if (x && w && !x.primary && x.pw && x.hz) { w.w = x.pw; w.h = x.ph; w.hz = x.hz; engsSave(); } }).catch(() => {}); } }
  else if (c === 'winclose') ENGS.wins.delete(cmd._orig || cmd.id);
  else if (c === 'map' && cmd.win != null) { const id = cmd._orig || cmd.win, w = ENGS.wins.get(id) || ENGS.dls.get(id); if (w) w.crop = { x: cmd.x, y: cmd.y, w: cmd.w, h: cmd.h, mode: cmd.mode | 0 }; }   // Feed-Mapping: Ausschnitt merken
  else if (c === 'state') { ENGS.pgm = res.program; ENGS.pvw = res.preview; }
  else if (c === 'cut') ENGS.pgm = cmd.src; else if (c === 'pvw') ENGS.pvw = cmd.src; }
/* Player nach einem Maschinen-Absturz: gleiche Datei, gleicher Platz, an der letzten Stelle weiter (wie vMix nach einem Neustart) */
async function plRestore() {
  for (const [k, o] of ENGS.pl) { const r = await engRaw(Object.assign({}, o, { c: 'plload', p: k }), 20000); const P = ENGS.plpos.get(k);
    if (r && r.ok && P) { const lost = P.state === 'läuft' ? (Date.now() - P.t) / 1000 : 0; if (P.pos > 0.05 || lost > 0) await engRaw({ c: 'plseek', p: k, t: P.state === 'ende' ? Math.max(0, P.pos - 0.2) : P.pos + lost });   /* 2.8.9 (Runde 14): genau aufs Ende gesprungen gab es kein Bild mehr (schwarz) */ if (P.state === 'läuft') await engRaw({ c: 'plplay', p: k }); } }
  for (const o of Object.values(ENGS.ovl)) await engRaw(o);
  await atonDevs(); }
async function atonDevs() {   // Ton-Geräte (ASIO, Mikrofone, Abhören) – auch nach App-Neustart
  if (ATON.asio && ATON.asio.driver) { const r = await engRaw(Object.assign({ c: 'asio' }, ATON.asio), 20000); log('ASIO:', ATON.asio.driver, r && r.state, r && r.error || ''); }
  for (const [k, x] of Object.entries(ATON.ain || {})) if (x && (x.dev || x.asio)) await engRaw(Object.assign({ c: 'ain', k: +k }, x));
  if (ATON.amon) await engRaw(Object.assign({ c: 'amon' }, ATON.amon));
  const MX = ATON.mix; if (MX) { for (const [id, x] of Object.entries(MX.b || {})) await engRaw(Object.assign({ c: 'bus', bus: +id }, x)); for (const [src, x] of Object.entries(MX.s || {})) await engRaw(Object.assign({ c: 'strip', src: +src }, x)); if (MX.m && Object.keys(MX.m).length) await engRaw(Object.assign({ c: 'mastercfg' }, MX.m)); if (MX.t) await engRaw(Object.assign({ c: 'talk' }, MX.t)); }
  const JN = ATON.jin; if (JN) { for (const [k, x] of Object.entries(JN.s || {})) if (x && x.file) { await engRaw({ c: 'jload', slot: +k, file: x.file, name: x.name || '' }); if (x.cfg) await engRaw(Object.assign({ c: 'jcfg', slot: +k }, x.cfg)); } if (JN.v && Object.keys(JN.v).length) await engRaw(Object.assign({ c: 'jvol' }, JN.v)); }
  const ND = ATON.ndi; if (ND) { for (const [k, x] of Object.entries(ND.in || {})) await engRaw({ c: 'ndiin', k: +k, src: x.src, name: x.name }); for (const [o, x] of Object.entries(ND.out || {})) await engRaw(Object.assign({ c: 'ndiout', out: +o }, x)); } }
setInterval(async () => { if (!ENG.sock || !ENGS.pl.size) return; const r = await engRaw({ c: 'pllist' }, 1500); if (!r || !r.ok) return; const now = Date.now(); for (const x of r.list || []) ENGS.plpos.set(x.p, { pos: x.pos, state: x.state, t: now }); }, 1000);
/* Format eines Monitors über „Monitore & Takt“ geändert: laufende Monitor-Ausgänge merken sich das jetzt laufende Format (für den Wiederanlauf) */
/* 2.8.5: Format „Setzen“ – Maschine vorher warnen, damit SDI das letzte Bild mit Ton hält (antwortet sofort, wartet nicht auf die Maschine) */
ipcMain.on('fz-brace', (e, sec) => { e.returnValue = true; if (ENG.sock) engRaw({ c: 'brace', sec: Math.max(0.2, Math.min(3, +sec || 1.5)) }, 1000).catch(() => {}); });
ipcMain.on('fz-dsp-set', () => { setTimeout(() => { if (!ENG.sock) return; engRaw({ c: 'monitors' }).then(m => { const L = (m && m.list) || []; let ch = false;
  for (const w of ENGS.wins.values()) { const x = L.find(z => z.i === w.mon); if (x && !x.primary && x.pw && x.hz && (w.w !== x.pw || w.h !== x.ph || w.hz !== x.hz)) { w.w = x.pw; w.h = x.ph; w.hz = x.hz; ch = true; engRaw({ c: 'monwant', mon: w.mon, w: x.pw, h: x.ph, hz: x.hz }).catch(() => {}); /* 2.8.5 (Fable R10-3): Maschine kennt das neue Wunschformat und stellt es nicht zurück */ } } if (ch) engsSave(); }).catch(() => {}); }, 600); });
async function engRestore() { if (!ENGS.fmt) return; log('Videomaschine: stelle letzten Zustand wieder her');
  await engRaw(Object.assign({ c: 'format' }, ENGS.fmt)); await latApply().catch(() => {}); for (const i of ENGS.inputs) { await engRaw({ c: 'open', i }); if (ENGS.indl.get(i)) await engRaw({ c: 'indelay', i, ms: ENGS.indl.get(i) }); atonApply(i); }
  for (const [i, x] of ENGS.lut) await engRaw({ c: 'lut', i, file: x.file, mix: x.mix });
  if (Object.keys(ATON.g).length) await engRaw(Object.assign({ c: 'audio' }, ATON.g)); await notPush().catch(() => {});
  ENGS.map.clear(); const seenMon = new Set(); for (const [orig, w] of [...ENGS.wins].reverse()) { if (seenMon.has(w.mon)) { ENGS.wins.delete(orig); continue; } seenMon.add(w.mon); const r = await engRaw(Object.assign({ c: 'win', mon: w.mon, which: w.which, master: false, want: orig }, w.w ? { w: w.w, h: w.h, hz: w.hz } : {}));   /* gleiche Nummer wie vorher: die Regie kennt den Ausgang darunter */ if (r && r.ok) { if (r.win !== orig) { ENGS.wins.delete(orig); ENGS.wins.set(r.win, w); } ENGS.map.set(r.win, r.win); if (w.ms) await engRaw({ c: 'delay', id: r.win, ms: w.ms }); if (w.crop) await engRaw(Object.assign({ c: 'map', win: r.win }, w.crop)); } }
  for (const [orig, d] of [...ENGS.dls]) { const r = await engRaw({ c: 'dlout', dev: d.dev, master: d.master, src: d.src | 0, want: orig }); if (r && r.ok) { if (r.win !== orig) { ENGS.dls.delete(orig); ENGS.dls.set(r.win, d); } ENGS.map.set(r.win, r.win); DLLIVE.add(r.win); if (d.ms) await engRaw({ c: 'delay', id: r.win, ms: d.ms }); if (d.crop) await engRaw(Object.assign({ c: 'map', win: r.win }, d.crop)); } }
  if (ENGS.pgm != null) await engRaw({ c: 'cut', src: ENGS.pgm }); for (const p of Object.values(ENGS.pip || {})) await engRaw(p); if (ENGS.pvw != null) await engRaw({ c: 'pvw', src: ENGS.pvw });
  await plRestore();
  if (GFX.cfg) await gfxOpen(GFX.cfg).catch(() => {});
  for (const S of STR.values()) { S.encId = 0; if (S.adopted && S.cfg.kind !== 'file') { S.state = 'error'; S.err = 'Nach dem Neustart der Maschine bitte den Stream neu starten'; continue; } strRun(S).catch(() => {}); } }
function engRaw(cmd, tmo) { if (!ENG.sock) return Promise.resolve({ ok: false, error: 'Maschine läuft nicht' });
  const id = ++ENG.id; return new Promise(ok => { const t = setTimeout(() => { ENG.wait.delete(id); ok({ ok: false, error: 'Zeitüberschreitung' }); }, tmo || 15000); ENG.wait.set(id, { ok, t }); const body = Object.assign({}, cmd); if (body.id != null) body.out = body.id; body.id = id; ENG.sock.write(JSON.stringify(body) + '\n'); }); }   // id = Anfrage-Nummer, out = Ausgang
setInterval(() => { if (ENG.sock && ENGS.fmt) engRaw({ c: 'state' }).then(r => engTrack({ c: 'state' }, r)).catch(() => {}); }, 1000);
/* ---------- Flitzi-Grafik als Ebene in der Videomaschine ----------
   Unsichtbare Grafik-Seite (#out=…, transparent) rendert offscreen; jeder geänderte Bereich geht als BGRA über die Grafik-Pipe in die Maschine. */
const GFX = { win: null, sock: null, w: 0, h: 0, full: true, sent: 0, skipped: 0, cfg: null, gpu: true, busyTex: false, gpuOk: 0, gpuFail: 0, gpuDrop: 0, mode: '' };
function gfxClose() { if (GFX.proc) { GFX.proc = false; svcStop('grafik').catch(() => {}); } const w = GFX.win; GFX.win = null; try { w && !w.isDestroyed() && w.destroy(); } catch (e) {} try { GFX.sock && GFX.sock.destroy(); } catch (e) {} GFX.sock = null; }
function gfxSend(x, y, w, h, px, clear) { const s = GFX.sock; if (!s || s.destroyed) return false;
  if (s.writableLength > 48 * 1024 * 1024) { GFX.skipped++; GFX.full = true; return false; }   // Maschine kommt nicht hinterher: Bild auslassen, danach ganzes Bild
  const hd = Buffer.alloc(32); hd.write('FZG1', 0, 'ascii'); [x, y, w, h, GFX.w, GFX.h, clear ? 1 : 0].forEach((v, i) => hd.writeInt32LE(v | 0, 4 + i * 4));
  s.write(hd); if (px && px.length) s.write(px); GFX.sent++; return true; }
/* Grafik-Ebene als eigener Prozess unter dem Kern. Geht das nicht (alter Kern, kein Windows), läuft sie wie bisher in der App. */
/* 2.8.5 (Fable, R10): Beim Start riefen drei Stellen kurz nacheinander gfxOpen auf (gespeicherter Zustand, Wiederherstellen, Format) – der Grafik-Dienst
   startete zweimal. Gleicher Aufruf (Adresse, Format, Weg, selbe Verbindung zur Maschine) innerhalb von 3 s läuft jetzt nur einmal. */
const GFXO = { key: '', t: 0, p: null, n: 0 };
function gfxOpen(cfg) { const f = ENGS.fmt || { w: 1920, h: 1080, fps: 50 }; const sk = ENG.sock ? (ENG.sock._fzN || (ENG.sock._fzN = ++GFXO.n)) : 0;
  const key = JSON.stringify([cfg && cfg.url, f.w, f.h, f.fps, !!f.inter, HWS.gfxPath || '', sk]);
  if (GFXO.p && GFXO.key === key && Date.now() - GFXO.t < 3000) { log('Grafik-Ebene: Start läuft schon – doppelter Aufruf übersprungen'); return GFXO.p; }
  GFXO.key = key; GFXO.t = Date.now(); return GFXO.p = gfxOpen1(cfg); }
async function gfxOpen1(cfg) {
  if (process.platform === 'win32' && ENG.sock && !process.env.FLITZI_GFX_INAPP) {
    gfxClose(); const f = ENGS.fmt || { w: 1920, h: 1080, fps: 50 }; GFX.w = f.w; GFX.h = f.h; GFX.cfg = cfg; GFX.err = ''; engsSave();
    const useGpu = HWS.gfxPath !== 'cpu' && !process.env.FLITZI_GFX_CPU; GFX.mode = useGpu ? 'gpu' : 'cpu';
    const a = (app.isPackaged ? [] : [app.getAppPath()]).concat(['--fz-gfx', '--fz-pipe', ENG_PIPE, '--fz-url', Buffer.from(cfg.url).toString('base64'), '--fz-w', f.w, '--fz-h', f.h, '--fz-fps', Math.round((f.fps || 50) * (f.inter ? 2 : 1)), '--fz-path', GFX.mode, '--fz-ud', path.join(app.getPath('userData'), 'grafik-prozess')], /^-?\d+,\d+$/.test(HWS.adapter || '') ? ['--fz-luid', HWS.adapter] : []);
    const r = await svcStart('grafik', { exe: process.execPath, cmd: winq(a), restart: 1, prio: 1, log: path.join(app.getPath('userData'), 'grafik-prozess.log') });
    if (r && r.ok) { GFX.proc = true; log('Grafik-Ebene als eigener Prozess', f.w + 'x' + f.h, GFX.mode); return { ok: true, w: f.w, h: f.h, mode: GFX.mode, proc: true }; }
    log('Grafik-Prozess ging nicht – Grafik läuft in der App'); }
  return gfxOpenInApp(cfg); }
async function gfxOpenInApp(cfg) {
  gfxClose(); const f = ENGS.fmt || { w: 1920, h: 1080, fps: 50 }; GFX.w = f.w; GFX.h = f.h; GFX.full = true; GFX.cfg = cfg; engsSave();
  const r = await engRaw({ c: 'gfx', on: true, clear: 1 }); if (!r || !r.ok || !r.pipe) return { ok: false, error: (r && r.error) || 'Maschine kennt die Grafik-Ebene nicht (alte Version?)' };
  await new Promise((ok, no) => { const net = require('net'); const s = net.connect(r.pipe); s.once('connect', () => { GFX.sock = s; ok(); }); s.once('error', no); s.on('close', () => { if (GFX.sock === s) GFX.sock = null; }); s.on('error', () => {}); }).catch(e => { log('Grafik-Pipe:', e.message); });
  if (!GFX.sock) return { ok: false, error: 'Grafik-Pipe nicht erreichbar' };
  /* GPU-Weg (wie CasparCG/Aximmetry): Chromium rendert in eine geteilte D3D11-Textur, die Maschine kopiert sie auf der Grafikkarte.
     Klappt das auf diesem Rechner nicht (andere Grafikkarte, alter Treiber), geht es automatisch über den CPU-Weg (Pipe) weiter. */
  const useGpu = HWS.gfxPath !== 'cpu' && process.platform === 'win32' && !process.env.FLITZI_GFX_CPU; GFX.err = ''; GFX.mode = useGpu ? 'gpu' : 'cpu';
  const w = new BrowserWindow({ show: false, width: GFX.w, height: GFX.h, useContentSize: true, frame: false, transparent: true, backgroundColor: '#00000000', webPreferences: { offscreen: useGpu ? { useSharedTexture: true } : true, backgroundThrottling: false, contextIsolation: true, sandbox: true } });
  GFX.win = w; w.webContents.setFrameRate(Math.max(10, Math.min(60, Math.round((f.fps || 50) * (f.inter ? 2 : 1)))));
  w.webContents.on('paint', (e, dirty, image) => { try {
    const tex = e && e.texture;
    if (tex) {   // GPU-Weg: Handle an die Maschine, sofort nach dem Kopieren zurückgeben
      if (GFX.busyTex || !ENG.sock) { GFX.gpuDrop++; try { tex.release(); } catch (x) {} return; }
      const inf = tex.textureInfo || {}; let hd = 0; try { const hb = (inf.handle && inf.handle.ntHandle) || inf.sharedTextureHandle;   // Electron 45: handle.ntHandle, alt: sharedTextureHandle
 hd = Buffer.isBuffer(hb) ? Number(hb.length >= 8 ? hb.readBigUInt64LE(0) : hb.readUInt32LE(0)) : Number(hb || 0); } catch (x) {}
      const vr = inf.visibleRect || inf.contentRect || { x: 0, y: 0, width: (inf.codedSize || {}).width || GFX.w, height: (inf.codedSize || {}).height || GFX.h };
      GFX.busyTex = true;
      engRaw({ c: 'gfxtex', hd, x: vr.x | 0, y: vr.y | 0, cw: vr.width | 0, ch: vr.height | 0 }, 400).then(r => { try { tex.release(); } catch (x) {} GFX.busyTex = false;
        if (r && r.ok) { GFX.gpuOk++; return; } GFX.gpuFail++;
        if (r && r.fallback && !GFX.err) { GFX.err = 'Grafik über die Grafikkarte klappt hier nicht (' + (r.error || '?') + '). Die Maschine hält das letzte Grafikbild. Einstellungen → Grafikkarte: gleiche Karte für alles wählen oder „Kompatibel (über Prozessor)“.';
          log('Grafik-Ebene:', GFX.err); engEvent({ t: 'gfx-error', error: GFX.err }); } });   // kein automatischer Wechsel des Weges – Entscheidung liegt beim Bediener
      return; }
    let img = image; const sz = img.getSize(); if (sz.width !== GFX.w || sz.height !== GFX.h) { img = img.resize({ width: GFX.w, height: GFX.h, quality: 'good' }); GFX.full = true; }
    let d = GFX.full ? { x: 0, y: 0, width: GFX.w, height: GFX.h } : { x: dirty.x, y: dirty.y, width: dirty.width, height: dirty.height };
    if (d.width * d.height > GFX.w * GFX.h * 0.6) d = { x: 0, y: 0, width: GFX.w, height: GFX.h };
    const part = d.width === GFX.w && d.height === GFX.h ? img : img.crop(d); const px = part.toBitmap(); if (px.length !== d.width * d.height * 4) { GFX.full = true; return; }
    if (gfxSend(d.x, d.y, d.width, d.height, px, false)) GFX.full = false; } catch (err) { log('Grafik-Ebene:', err.message); } });
  w.webContents.on('render-process-gone', () => { log('Grafik-Seite abgestürzt – lade neu'); setTimeout(() => { if (GFX.win === w && !w.isDestroyed()) w.webContents.reload(); }, 500); });
  w.loadURL(cfg.url).catch(e => log('Grafik-Seite:', e.message)); w.webContents.setAudioMuted(true); log('Grafik-Ebene an', GFX.w + 'x' + GFX.h, cfg.url.replace(/#.*$/, '#…'));
  return { ok: true, w: GFX.w, h: GFX.h, mode: GFX.mode };
}
/* ---------- Stream + Aufnahme: Maschine → Pipe (UYVY) → ffmpeg (NVENC, sonst Media Foundation) ----------
   ffmpeg (LGPL-Build von BtbN) wird beim ersten Mal nach %APPDATA%/Flitzi Local/ffmpeg geladen. Stream-Schlüssel landen nie im Protokoll. */
const FF = { busy: null }; const STR = new Map(); let strN = 0;
function ffExe() { const b = path.join(__dirname, 'engine', 'ffmpeg.exe'); if (fs.existsSync(b)) return b;   // mitgeliefert (offline-fest, gleiche Version wie der Player)
  const f = path.join(app.getPath('userData'), 'ffmpeg', 'bin', 'ffmpeg.exe'); return fs.existsSync(f) ? f : null; }
function ffGet() { if (ffExe()) return Promise.resolve(ffExe()); if (FF.busy) return FF.busy;
  FF.busy = new Promise((ok, no) => { const https = require('https'); const zip = path.join(app.getPath('temp'), 'flitzi-ffmpeg.zip'), dir = path.join(app.getPath('userData'), 'ffmpeg-tmp');
    const get = (u, n) => https.get(u, { headers: { 'User-Agent': 'Flitzi-Local' } }, res => { if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location && n < 6) { res.resume(); return get(res.headers.location, n + 1); }
      if (res.statusCode !== 200) { res.resume(); return no(new Error('Download ' + res.statusCode)); } const f = fs.createWriteStream(zip); res.pipe(f); f.on('finish', () => f.close(() => {
        log('ffmpeg geladen, entpacke …'); try { fs.rmSync(dir, { recursive: true, force: true }); } catch (e) {}
        require('child_process').execFile('powershell', ['-NoProfile', '-Command', `Expand-Archive -LiteralPath '${zip}' -DestinationPath '${dir}' -Force`], { windowsHide: true }, err => { if (err) return no(err);
          try { const sub = fs.readdirSync(dir).map(x => path.join(dir, x)).find(x => fs.existsSync(path.join(x, 'bin', 'ffmpeg.exe'))); const dst = path.join(app.getPath('userData'), 'ffmpeg'); try { fs.rmSync(dst, { recursive: true, force: true }); } catch (e) {}
            fs.renameSync(sub, dst); fs.rmSync(dir, { recursive: true, force: true }); fs.rmSync(zip, { force: true }); ok(ffExe()); } catch (e) { no(e); } }); })); }).on('error', no);
    log('lade ffmpeg (LGPL) …'); get('https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-lgpl.zip', 0); }).finally(() => { FF.busy = null; });
  return FF.busy; }
const strMask = u => String(u || '').replace(/(\/\/[^/]+\/[^?]*\/)[^/?]+$/, '$1••••').replace(/(streamid|passphrase|key)=[^&]+/gi, '$1=••••');
const nvGpu = () => (Number.isInteger(HWS.encGpu) ? ['-gpu', String(HWS.encGpu)] : []);   // Encoder auf einer zweiten NVIDIA-Karte (Einstellung Hardware)
function strArgs(S, e, enc) {
  const C = S.cfg, fps = e.fps || 50, g = String(Math.round(fps * 2)), vb = Math.max(500, Math.min(80000, +C.vb || (C.kind === 'file' ? 40000 : 6000))), ab = String(Math.max(64, Math.min(320, +C.ab || 160))) + 'k';
  const inF = e.v210 ? ['-f', 'v210'] : ['-f', 'rawvideo', '-pix_fmt', 'uyvy422'];   // 10-Bit-Aufnahme: v210 aus der Maschine
  const a = ['-hide_banner', '-loglevel', 'warning', '-nostats', '-progress', 'pipe:1', ...inF, '-video_size', `${e.w}x${e.h}`, '-framerate', String(fps), '-use_wallclock_as_timestamps', '1', '-i', e.pipe,   // kein -thread_queue_size: neues ffmpeg kennt es nur noch am Ausgang („Invalid argument“, Test 18.12.)
    ];
  /* Ton kommt immer vom Ton-Bus (Regie + Audio-Eingang, gemischt und verzögert in der App) über eine lokale TCP-Verbindung */
  /* Ton im Kern (Architektur B): Programm-Summe direkt aus der Maschine über die Encoder-Ton-Pipe. Nur wenn im Ton-Bus ein
     zusätzliches Windows-Audiogerät gewählt ist, kommt der Ton noch über den alten Weg aus der App. */
  a.push('-f', 'f32le', '-ar', '48000', '-ac', '2', '-use_wallclock_as_timestamps', '1', '-i', e.apipe && !S.viaApp ? e.apipe : `tcp://127.0.0.1:${AB.port}`, '-map', '0:v', '-map', '1:a', '-copyts', '-vf', 'setpts=PTS-%FZ_T0%/TB', '-af', 'aresample=async=1000,asetpts=PTS-%FZ_T0%/TB', '-ac', '2', '-fps_mode', 'cfr', '-r', String(fps));
  /* Bild und Ton tragen die Uhrzeit des Lesens (wallclock). %FZ_T0% setzt die Maschine beim Start von ffmpeg ein: gemeinsamer Nullpunkt, Abstand Bild↔Ton bleibt erhalten.
     Vorher: ffmpeg 8 rechnete nur das Bild auf 0, der Ton blieb auf der absoluten Uhrzeit → Aufnahme scheinbar ohne Ton, Dateiende kaputt (Runde 7, nachgestellt: Blitz/Klick jetzt 6 ms auseinander). */
  const cod = C.kind === 'file' ? (C.codec || 'h264') : 'h264';
  if (cod === 'prores') a.push('-c:v', 'prores_ks', '-profile:v', '3', '-vendor', 'apl0', '-pix_fmt', e.v210 ? 'yuv422p10le' : 'yuv422p10le');   // ProRes 422 HQ, immer 10 Bit (Profi-Schnitt)
  else if (cod === 'hevc10' && enc === 'nvenc') a.push('-c:v', 'hevc_nvenc', ...nvGpu(), '-preset', 'p5', '-tune', 'hq', '-rc', 'cbr', '-b:v', vb + 'k', '-maxrate', vb + 'k', '-bufsize', vb * 2 + 'k', '-g', g, '-profile:v', 'main10', '-pix_fmt', 'p010le');
  else if (enc === 'nvenc') a.push('-c:v', 'h264_nvenc', ...nvGpu(), '-preset', C.kind === 'file' ? 'p5' : 'p4', '-tune', C.kind === 'file' ? 'hq' : 'll', '-rc', 'cbr', '-b:v', vb + 'k', '-maxrate', vb + 'k', '-bufsize', vb * 2 + 'k', '-g', g, '-bf', '2', '-profile:v', 'high', '-pix_fmt', 'yuv420p');
  else a.push('-c:v', 'h264_mf', '-rate_control', 'cbr', '-b:v', vb + 'k', '-g', g, '-pix_fmt', 'nv12');
  a.push('-colorspace', 'bt709', '-color_primaries', 'bt709', '-color_trc', 'bt709', '-color_range', 'tv');   // Kennzeichnung: so liefert die Maschine (BT.709, begrenzter Bereich)
  if (cod === 'prores') a.push('-c:a', 'pcm_s24le', '-ar', '48000'); else a.push('-c:a', 'aac', '-b:a', ab, '-ar', '48000');
  if (C.kind === 'file') a.push('-f', cod === 'prores' ? 'mov' : 'matroska', S.file); else if (C.kind === 'srt') a.push('-f', 'mpegts', C.url); else a.push('-flvflags', 'no_duration_filesize', '-f', 'flv', String(C.url || '').replace(/\/+$/, '') + (C.key ? '/' + C.key : ''));
  return a; }
/* ---------- Ton-Bus: Regie-Ton (aus dem Browser) + Audio-Eingang (DirectShow über ffmpeg) → mischen → Delay (bis 20 s, live einstellbar) → alle Encoder ----------
   Takt: Uhr des Rechners (48 kHz). Hängt eine Quelle hinterher oder läuft voraus, wird nachgefüllt bzw. gekürzt (höchstens 250 ms Vorrat). */
const AB = { cfg: { dev: '', regie: true, eng: true, delay: 0, gain: 1 }, port: 0, srv: null, clients: new Set(), q: { regie: [], dev: [], eng: [] }, qn: { regie: 0, dev: 0, eng: 0 }, lvlE: 0, engSock: null, dl: new Float32Array(48000 * 2 * 21), wp: 0, t0: 0, made: 0, level: 0, lvlR: 0, lvlD: 0, devProc: null, devErr: '', listenT: 0 };
try { Object.assign(AB.cfg, JSON.parse(fs.readFileSync(path.join(app.getPath('userData'), 'tonbus.json'), 'utf8'))); } catch (e) {}
function abSave() { try { fs.writeFileSync(path.join(app.getPath('userData'), 'tonbus.json'), JSON.stringify(AB.cfg)); } catch (e) {} }
function abStart() { if (AB.srv) return Promise.resolve(); return new Promise(ok => { const net = require('net'); const srv = net.createServer(sock => { sock.setNoDelay(true); AB.clients.add(sock); sock.on('error', () => {}); sock.on('close', () => AB.clients.delete(sock)); });
  srv.listen(0, '127.0.0.1', () => { AB.srv = srv; AB.port = srv.address().port; AB.t0 = process.hrtime.bigint(); AB.made = 0; ok(); }); srv.on('error', () => ok()); }); }
function abPush(k, f32) { AB.q[k].push(f32); AB.qn[k] += f32.length; while (AB.qn[k] > 48000 * 2 * 0.25) { const x = AB.q[k].shift(); AB.qn[k] -= x.length; } }   // Vorrat begrenzen (Uhrenabweichung)
function abPull(k, n, out) { let i = 0; const Q = AB.q[k]; while (i < n && Q.length) { const x = Q[0]; const m = Math.min(n - i, x.length); for (let j = 0; j < m; j++) out[i + j] += x[j] * AB.cfg.gain; if (m === x.length) Q.shift(); else Q[0] = x.subarray(m); AB.qn[k] -= m; i += m; } return i; }
ipcMain.on('fz-pcm', (e, f32) => { if (AB.cfg.regie && (AB.clients.size || Date.now() < AB.listenT)) abPush('regie', f32 instanceof Float32Array ? f32 : new Float32Array(f32)); });
// Ton der Videomaschine (SDI-Eingänge, Ton folgt Bild) über deren Ton-Pipe holen – nur solange jemand zuhört
/* Programm-Ton der Maschine für Untertitel und Prompter-Erkennung (Kamera-Mikro kommt so über die Maschine – die Karte ist dort schon belegt) */
const ATAP = new Map();   // Fenster → Quelle (-1 Programm, sonst Eingang/Kamera)
ipcMain.on('fz-atap', (e, on) => { const wc = e.sender; if (on || on === 0) { const src = typeof on === 'object' ? (on.src | 0) : -1; if (!ATAP.has(wc)) wc.once('destroyed', () => { ATAP.delete(wc); asrTap(); }); ATAP.set(wc, src); } else ATAP.delete(wc); asrTap(); });
/* Erkennungs-Ton kommt über eine eigene Pipe der Maschine (-asr) – unabhängig vom Ton-Bus für Stream/Aufnahme */
/* Regie-Monitore (Architektur B, Weg A): JPEG aus der Maschine über eine eigene Bild-Pipe, binär, direkt an die abonnierten Fenster.
   Der Steuerkanal bleibt frei; das Fenster dekodiert mit createImageBitmap (außerhalb des Hauptfadens). Bedien-Monitore dürfen 1–3 Bilder nachlaufen. */
const PVP = { sock: null, subs: new Set(), n: 0 };
ipcMain.on('fz-pvsub', (e, on) => { const wc = e.sender; if (on) { if (!PVP.subs.has(wc)) wc.once('destroyed', () => PVP.subs.delete(wc)); PVP.subs.add(wc); } else PVP.subs.delete(wc); pvpTick(); });
function pvpTick() { const want = !!ENG.sock && PVP.subs.size > 0;
  if (!want) { if (PVP.sock) { try { PVP.sock.destroy(); } catch (e) {} PVP.sock = null; } return; } if (PVP.sock) return;
  const s = require('net').connect('\\\\.\\pipe\\' + ENG_PIPE + '-pv'); PVP.sock = s; PVP.last = 0; let buf = Buffer.alloc(0);
  s.on('data', d => { buf = buf.length ? Buffer.concat([buf, d]) : d; { const tn = Date.now(); if (PVP.last && tn - PVP.last > 400) { PVP.gapN = (PVP.gapN || 0) + 1; if (tn - (PVP.gapLog || 0) > 5000) { PVP.gapLog = tn; log('Regie-Vorschau: ' + (tn - PVP.last) + ' ms kein Bild über die Bild-Pipe (Hauptprozess zuletzt ' + (PVP.lagMax || 0) + ' ms beschäftigt)'); PVP.lagMax = 0; } } PVP.last = tn; }
    while (buf.length >= 16) { if (buf.toString('ascii', 0, 4) !== 'FZP1') { buf = Buffer.alloc(0); try { s.destroy(); } catch (e) {} return; } const n = buf.readUInt32LE(12); if (buf.length < 16 + n) break;
      const w = buf.readInt32LE(4), sq = buf.readUInt32LE(8), j = Buffer.from(buf.subarray(16, 16 + n)); buf = buf.subarray(16 + n); PVP.n++;
      for (const wc of PVP.subs) { try { if (!wc.isDestroyed()) wc.send('fz-pv', { w, s: sq, j }); } catch (e) {} } } });
  const end = () => { if (PVP.sock === s) PVP.sock = null; }; s.on('error', end); s.on('close', end); }
setInterval(pvpTick, 1000);
/* 2.8.6 (Fable R11-3): Blockaden der Regie-Vorschau eingrenzen. Die Vorschaubilder laufen durch den Hauptprozess der App; ist er beschäftigt
   (z. B. mit einem gleichzeitigen Aufruf, der wartet), stauen sie sich. Gemessen wird, wie viel später als geplant ein 50-ms-Wecker kommt.
   Ab 250 ms eine Log-Zeile mit Uhrzeit (höchstens alle 5 s). */
{ let t = Date.now(); setInterval(() => { const n = Date.now(), lag = n - t - 50; t = n; if (lag > (PVP.lagMax || 0)) PVP.lagMax = lag;
    if (lag > 250 && PVP.subs.size && n - (PVP.lagLog || 0) > 5000) { PVP.lagLog = n; log('Regie-Vorschau: Hauptprozess der App war ' + lag + ' ms beschäftigt – so lange kam kein Vorschaubild im Fenster an'); } }, 50); }
const ASRG = require('./asrgpu')({ app, log, svcStart, svcStop, winq, gpu: () => GPU });   // Spracherkennung auf der Grafikkarte (Dienst unter dem Kern)
ipcMain.handle('fz-asrg', async (e, c) => { c = c || {}; if (c.c === 'install') return ASRG.install(); if (c.c === 'stop') { ASRG.stop(); return { ok: true }; }
  if (c.c === 'start') { if (!(await ASRG.up())) return Object.assign(ASRG.status(), { ok: false }); const r = ASRG.start(e.sender, c); asrTap(); return r; } return ASRG.status(); });
const ASRT = { sock: null, src: null };
function asrTap() { const want = !!ENG.sock && (ATAP.size > 0 || ASRG.active());
  if (!want) { if (ASRT.sock) { try { ASRT.sock.destroy(); } catch (e) {} ASRT.sock = null; } ASRT.src = null; return; }
  const src = ASRG.active() ? ASRG.src() : [...ATAP.values()].pop(); if (ASRT.src !== src) { ASRT.src = src; engRaw({ c: 'asrsrc', src }, 1500).catch(() => {}); }
  if (ASRT.sock) return; const net = require('net'); const s = net.connect('\\\\.\\pipe\\' + ENG_PIPE + '-asr'); ASRT.sock = s; let rest = null;
  s.on('data', d => { if (rest) { d = Buffer.concat([rest, d]); rest = null; } const n = d.length & ~3; if (n < d.length) rest = Buffer.from(d.subarray(n)); if (!n) return;
    const f = new Float32Array(n / 4); Buffer.from(d.subarray(0, n)).copy(Buffer.from(f.buffer)); const m = new Float32Array(f.length >> 1); for (let i = 0; i < m.length; i++) m[i] = (f[2 * i] + f[2 * i + 1]) * 0.5;
    ASRG.feed(m); for (const wc of ATAP.keys()) { try { if (!wc.isDestroyed()) wc.send('fz-atap', m); } catch (e) {} } });
  const end = () => { if (ASRT.sock === s) { ASRT.sock = null; ASRT.src = null; } }; s.on('error', end); s.on('close', end); }
setInterval(asrTap, 1000);
function abEng() { const want = !!ENG.sock && !!AB.cfg.eng && (AB.clients.size > 0 || Date.now() < AB.listenT);
  if (!want) { if (AB.engSock) { try { AB.engSock.destroy(); } catch (e) {} AB.engSock = null; } return; } if (AB.engSock) return;
  const net = require('net'); const s = net.connect('\\\\.\\pipe\\' + ENG_PIPE + '-aud'); AB.engSock = s; let rest = null;
  s.on('data', d => { if (rest) { d = Buffer.concat([rest, d]); rest = null; } const n = d.length & ~3; if (n < d.length) rest = Buffer.from(d.subarray(n)); if (!n) return;
    const f = new Float32Array(n / 4); Buffer.from(d.subarray(0, n)).copy(Buffer.from(f.buffer)); if (AB.cfg.eng) abPush('eng', f);
 });
  const end = () => { if (AB.engSock === s) AB.engSock = null; }; s.on('error', end); s.on('close', end); }
setInterval(abEng, 1000);
function abDev() { const want = !!AB.cfg.dev && (AB.clients.size > 0 || Date.now() < AB.listenT); const exe = ffExe();
  if (!want || !exe) { if (AB.devProc) { try { AB.devProc.kill(); } catch (e) {} AB.devProc = null; } return; }
  if (AB.devProc && AB.devProc._dev === AB.cfg.dev) return; if (AB.devProc) { try { AB.devProc.kill(); } catch (e) {} }
  const p = spawn(exe, ['-hide_banner', '-loglevel', 'error', '-f', 'dshow', '-audio_buffer_size', '20', '-i', 'audio=' + AB.cfg.dev, '-f', 'f32le', '-ar', '48000', '-ac', '2', 'pipe:1'], { windowsHide: true }); p._dev = AB.cfg.dev; AB.devProc = p; AB.devErr = ''; AB.q.dev = []; AB.qn.dev = 0;
  let rest = Buffer.alloc(0); p.stdout.on('data', d => { const b = rest.length ? Buffer.concat([rest, d]) : d; const n = Math.floor(b.length / 8) * 8; if (n) { const c = Buffer.from(b.subarray(0, n)); abPush('dev', new Float32Array(c.buffer, c.byteOffset, n / 4)); } rest = b.subarray(n); });
  p.stderr.on('data', d => { AB.devErr = String(d).trim().split(/\r?\n/).pop().slice(0, 160); }); p.on('exit', () => { if (AB.devProc === p) { AB.devProc = null; } }); log('Ton-Bus: Audio-Eingang', AB.cfg.dev); }
setInterval(abDev, 1000);
setInterval(() => { if (!AB.srv) return; const due = Number((process.hrtime.bigint() - AB.t0) / 1000n) * 48 / 1000 | 0; let n = due - AB.made; if (n <= 0) return; if (n > 4800) { AB.made = due - 480; n = 480; }   // 48 Proben je ms
  const fr = new Float32Array(n * 2); let pr = 0, pd = 0; if (AB.cfg.regie) pr = abPull('regie', n * 2, fr); if (AB.cfg.dev) pd = abPull('dev', n * 2, fr); let pe = 0; if (AB.cfg.eng) pe = abPull('eng', n * 2, fr);
  const D = AB.dl, L = D.length, dS = Math.max(0, Math.min(20000, +AB.cfg.delay || 0)) * 96 | 0, out = new Float32Array(n * 2); let pk = 0;
  for (let i = 0; i < n * 2; i++) { D[AB.wp] = fr[i]; let rp = AB.wp - (dS & ~1); if (rp < 0) rp += L; const v = D[rp]; out[i] = v; const a = v < 0 ? -v : v; if (a > pk) pk = a; AB.wp = (AB.wp + 1) % L; }
  AB.made += n; AB.level = Math.max(pk, AB.level * 0.9); AB.lvlR = pr ? Math.max(AB.lvlR * 0.9, 0.01) : AB.lvlR * 0.9; AB.lvlD = pd ? Math.max(AB.lvlD * 0.9, 0.01) : AB.lvlD * 0.9; AB.lvlE = pe ? Math.max(AB.lvlE * 0.9, 0.01) : AB.lvlE * 0.9;
  if (AB.clients.size) { const b = Buffer.from(out.buffer); for (const c of AB.clients) if (!c.destroyed && c.writableLength < 4e6) c.write(b); } }, 5);
async function strRun(S) {
  S.viaApp = !!AB.cfg.dev; if (S.viaApp) await abStart();
  if (S.stop) return; const exe = await ffGet().catch(e => { S.state = 'error'; S.err = 'ffmpeg ließ sich nicht laden: ' + e.message; return null; }); if (!exe || S.stop) return;
  if (!S.encId) { const e = await engRaw({ c: 'enc', src: S.cfg.src | 0, bits: S.cfg.kind === 'file' && (S.cfg.codec === 'prores' || S.cfg.codec === 'hevc10') ? 10 : 8, aud: S.viaApp ? 0 : 1, adelay: Math.round(+S.cfg.adelay || AB.cfg.delay || 0) }); if (!e || !e.ok) { S.state = 'error'; S.err = (e && e.error) || 'Encoder-Ausgang ging nicht'; return; } S.e = e; S.encId = e.win; }
  const args = strArgs(S, S.e, S.enc); S.state = 'start'; S.t0 = S.t0 || Date.now(); S.err = ''; S.prog = {}; log('Stream/Aufnahme', S.id, S.cfg.kind, S.enc, S.cfg.kind === 'file' ? S.file : strMask(S.cfg.url), S.viaApp ? 'Ton über die App' : 'Ton aus dem Kern');
  /* ffmpeg läuft unter dem Kern: schließt die Bedienung, laufen Stream und Aufnahme weiter; stürzt ffmpeg ab, startet der Kern es neu */
  const r = await svcStart('str-' + S.id, { exe, cmd: winq(args), stdin: 1, restart: 1, prio: S.cfg.kind === 'file' ? 0 : 1, mask: S.cfg.key || '', log: path.join(app.getPath('userData'), 'stream-' + S.id + '.log') });
  if (!r || !r.ok) { S.state = 'error'; S.err = (r && r.error) || 'Stream ließ sich nicht starten'; return; }
  S.args = args; strSave(); }
/* Zustand der Streams aus dem Kern holen (Fortschritt, Fehler, Neustarts) – NVENC fällt bei Bedarf auf Media Foundation zurück */
const STR_FILE = () => path.join(app.getPath('userData'), 'streams.json');
function strSave() { try { fs.writeFileSync(STR_FILE(), JSON.stringify([...STR.values()].map(S => ({ id: S.id, cfg: Object.assign({}, S.cfg, { key: '' }), file: S.file || null, enc: S.enc, encId: S.encId, e: S.e, t0: S.t0 })))); } catch (e) {} }   // Schlüssel nie auf die Platte
setInterval(async () => { if (!STR.size || !ENG.sock) return; const L = await svcList(); const M = new Map(L.map(x => [x.name, x]));
  for (const S of STR.values()) { const x = M.get('str-' + S.id); if (!x || S.stop) continue; S.prog = x.prog || {}; S.restarts = x.restarts | 0;
    S.state = x.running ? (x.live ? 'live' : 'start') : 'retry'; if (x.err) S.err = x.err.slice(0, 200);
    if (!x.running && S.enc === 'nvenc' && /nvenc|nvcuda|No capable devices|Cannot load|OpenEncodeSessionEx/i.test(x.err || '')) { S.enc = 'mf'; log('NVENC geht nicht – nehme Media Foundation'); strRun(S).catch(() => {}); } } }, 1000);
/* Neue Bedienung, Stream lief weiter: aus dem Kern übernehmen (Name, Ziel, Datei kommen aus streams.json) */
async function strAdopt() { let L = []; try { L = JSON.parse(fs.readFileSync(STR_FILE(), 'utf8')); } catch (e) { return; } const run = new Set((await svcList()).filter(x => x.want && x.name.startsWith('str-')).map(x => x.name));
  for (const o of L) { if (!run.has('str-' + o.id) || STR.has(o.id)) continue; const S = { id: o.id, cfg: o.cfg, file: o.file, enc: o.enc, encId: o.encId, e: o.e, t0: o.t0, state: 'live', prog: {}, adopted: true }; STR.set(S.id, S); SVC.set('str-' + S.id, null); strN = Math.max(strN, +String(o.id).slice(1) || 0); log('Stream/Aufnahme übernommen', S.id, S.cfg.kind); }
  for (const [k, v] of SVC) if (v === null) SVC.delete(k);   // nur merken, nicht neu anfordern (Befehlszeile mit Schlüssel liegt nur im Kern)
  strSave(); }
function strStop(S) { S.stop = true; S.state = 'stop'; const nm = 'str-' + S.id, t0 = Date.now(); svcStop(nm, 15000).catch(() => {});   // „q“ an ffmpeg, Datei wird sauber geschlossen (Runde 7: 4 s reichten nicht immer → kaputtes Dateiende)
  /* Bild und Ton laufen weiter, bis ffmpeg wirklich fertig ist – erst dann Encoder schließen */
  const done = () => { if (S.encId && ENG.sock) engRaw({ c: 'encclose', id: S.encId }).catch(() => {}); };
  (async () => { while (Date.now() - t0 < 15500) { await new Promise(r => setTimeout(r, 300)); const L = await svcList().catch(() => []); const x = L.find(v => v.name === nm); if (!x || !x.running) { log('Stream/Aufnahme ' + S.id + ' sauber beendet nach ' + (Date.now() - t0) + ' ms'); return done(); } } log('Stream/Aufnahme ' + S.id + ': ffmpeg nach 15 s noch nicht fertig'); done(); })();
  STR.delete(S.id); strSave(); }
/* Ton-Wächter (Runde 7: Aufnahme ohne Ton): kommt beim Encoder 15 s lang nur Stille an, steht es im Protokoll und in der Regie */
setInterval(async () => { if (!ENG.sock) return; for (const S of STR.values()) { if (S.state !== 'live' || !S.encId || S.viaApp) continue; const r = await engRaw({ c: 'encaud', id: S.encId }, 1500).catch(() => null); if (!r || !r.ok) continue;
  S.aPk = r.peakDb; if (r.peakDb > -90) { S.silent = 0; if (S.aWarn) { S.aWarn = false; log('Stream/Aufnahme ' + S.id + ': Ton ist da (' + r.peakDb + ' dB)'); } continue; }
  S.silent = (S.silent || 0) + 5; if (S.silent >= 15 && !S.aWarn) { S.aWarn = true; log('Stream/Aufnahme ' + S.id + ': seit ' + S.silent + ' s kein Ton im Encoder (Programm-Summe still?) – gesendet ' + r.sent + ' Samples, verbunden ' + r.conn); engEvent({ t: 'warn', text: (S.cfg.kind === 'file' ? 'Aufnahme' : 'Stream') + ': seit 15 s kein Ton. Pegel „Programm“ im Ton-Mischer prüfen.' }); } } }, 5000);
/* Auto-Sync: Testsignal (Blitz + Piep, z. B. Flitzi-Vogel am Handy) vor Kamera und Mikro. Gemessen wird am Ende der Kette –
   genau so, wie Stream und Aufnahme es bekommen: Bild aus der Maschine, Ton vom Ton-Bus (mit dem eingestellten Ton-Delay). */
let SYNC_BUSY = false;
async function syncMeasure(sec, src) {
  if (SYNC_BUSY) return { ok: false, error: 'Messung läuft schon' }; if (!ENG.sock) return { ok: false, error: 'Maschine läuft nicht' };
  SYNC_BUSY = true; let encId = 0;
  try { const exe = await ffGet(); await abStart(); AB.listenT = Date.now() + (sec + 4) * 1000; abDev();
    const e = await engRaw({ c: 'enc', src }); if (!e || !e.ok) return { ok: false, error: (e && e.error) || 'Encoder-Ausgang ging nicht' }; encId = e.win;
    const tmp = app.getPath('temp'), vf = path.join(tmp, 'fz-sync-v.txt'), af = path.join(tmp, 'fz-sync-a.txt'); for (const f of [vf, af]) try { fs.rmSync(f); } catch (x) {}
    const esc = f => f.replace(/\\/g, '/').replace(/:/g, '\\:');
    const args = ['-hide_banner', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'uyvy422', '-video_size', `${e.w}x${e.h}`, '-framerate', String(e.fps || 50), '-use_wallclock_as_timestamps', '1', '-i', e.pipe,
      '-f', 'f32le', '-ar', '48000', '-ac', '2', '-use_wallclock_as_timestamps', '1', '-i', `tcp://127.0.0.1:${AB.port}`,
      '-filter_complex', `[0:v]scale=64:36,signalstats,metadata=print:key=lavfi.signalstats.YAVG:file='${esc(vf)}'[v];[1:a]asetnsamples=n=96:p=0,astats=metadata=1:reset=1,ametadata=print:key=lavfi.astats.Overall.Peak_level:file='${esc(af)}'[a]`,
      '-map', '[v]', '-map', '[a]', '-t', String(sec), '-f', 'null', '-'];
    const err = await new Promise(ok => { const p = spawn(exe, args, { windowsHide: true }); let t = ''; p.stderr.on('data', d => t += d); const k = setTimeout(() => { try { p.kill(); } catch (x) {} }, (sec + 15) * 1000); p.on('exit', () => { clearTimeout(k); ok(t); }); });
    const parse = (f, key) => { const out = []; let tm = null; try { for (const l of fs.readFileSync(f, 'utf8').split(/\r?\n/)) { const m = l.match(/pts_time:([\d.]+)/); if (m) tm = +m[1]; const v = l.match(new RegExp(key.replace(/\./g, '\\.') + '=(.+)$')); if (v && tm != null) out.push([tm, parseFloat(v[1])]); } } catch (x) {} return out; };
    const V = parse(vf, 'lavfi.signalstats.YAVG'), A = parse(af, 'lavfi.astats.Overall.Peak_level').map(([t, v]) => [t, isFinite(v) ? v : -120]);
    if (V.length < 20 || A.length < 50) return { ok: false, error: 'Zu wenig Daten (' + (err.trim().split(/\r?\n/).pop() || 'kein Bild oder Ton') + ')' };
    const ed = (L, thr, gap) => { const o = []; let last = -9, hi = false; for (const [t, v] of L) { if (!hi && v > thr && t - last > gap) { o.push(t); last = t; } hi = v > thr; } return o; };
    const vmin = Math.min(...V.map(x => x[1])), vmax = Math.max(...V.map(x => x[1])), amax = Math.max(...A.map(x => x[1]));
    if (vmax - vmin < 40) return { ok: false, error: 'Kein Blitz im Bild erkannt – Testseite (Vogel) groß vor die Kamera halten' };
    if (amax < -45) return { ok: false, error: 'Kein Piep im Ton erkannt – Mikro bzw. Audio-Eingang prüfen, Handy lauter stellen' };
    const F = ed(V, (vmin + vmax) / 2, 0.5), B = ed(A, Math.max(-35, amax - 18), 0.5), D = [];
    for (const f of F) { let best = null; for (const b of B) { const d = b - f; if (Math.abs(d) < 0.45 && (best == null || Math.abs(d) < Math.abs(best))) best = d; } if (best != null) D.push(best * 1000); }
    if (D.length < 2) return { ok: false, error: `Blitz und Piep passen nicht zusammen (${F.length} Blitze, ${B.length} Pieps erkannt)` };
    D.sort((a, b) => a - b); const med = D[D.length >> 1], spread = D[D.length - 1] - D[0], per = 1000 / (e.fps || 50);
    const late = Math.round(med), want = Math.max(0, Math.round((AB.cfg.delay || 0) - late));
    log('Auto-Sync:', D.length, 'Paare, Ton', late > 0 ? late + ' ms zu spät' : -late + ' ms zu früh', 'Streuung', Math.round(spread), 'ms');
    return { ok: true, lateMs: late, pairs: D.length, spreadMs: Math.round(spread), curDelay: AB.cfg.delay || 0, suggestDelay: want, videoNeedMs: late > (AB.cfg.delay || 0) ? Math.round(late - (AB.cfg.delay || 0)) : 0, frameMs: per };
  } catch (x) { return { ok: false, error: String(x.message || x) } }
  finally { SYNC_BUSY = false; if (encId && ENG.sock) engRaw({ c: 'encclose', id: encId }).catch(() => {}); }
}
/* ===== Ablauf-Kern ===== Die Regie meldet alle 0,5 s ihren Puls und die anstehenden Uhrzeit-Auslöser, die die Maschine allein kann
   (Player, SDI-Eingänge). Bleibt der Puls länger als 1,5 s aus, löst der Hauptprozess sie selbst aus – die Show läuft weiter. */
const KERN = { hb: 0, sched: [], fired: new Set(), n: 0, mode: '' };
/* ===== Speicher-Wächter für Dauerbetrieb (10 Tage): jede Minute alle Teile messen, stündlich ins Protokoll, Trend prüfen =====
   Wächst ein Teil über Stunden stetig (Leck), kommt eine Warnung in die Regie – lange bevor der Rechner eng wird. Es wird nichts automatisch neu gestartet. */
const MEMW = { hist: [], warn: {}, lastLog: 0 };
async function memTick() { try {
    const M = app.getAppMetrics(); const kb = p => (p.memory && (p.memory.privateBytes || p.memory.workingSetSize)) || 0;
    const ui = M.filter(p => p.type === 'Tab' || p.type === 'Browser' || p.type === 'GPU' || p.type === 'Utility').reduce((a, p) => a + kb(p), 0) / 1024;
    const S = ENG.sock ? await engRaw({ c: 'stats' }, 2500) : null; const now = Date.now();
    const row = { t: now, app: Math.round(ui), eng: S && S.ok ? S.ramProc : null, h: S && S.ok ? S.handles : null, vram: S && S.ok ? S.vramProc : null, sys: S && S.ok ? S.ramSys : null };
    MEMW.hist.push(row); while (MEMW.hist.length > 60 * 48) MEMW.hist.shift();   // 48 Stunden Verlauf
    if (now - MEMW.lastLog > 300000) { MEMW.lastLog = now;   // alle 5 min, mit Aufteilung je Prozess (für die Lecksuche)
      const parts = M.map(p => { let n = p.type; try { const w = BrowserWindow.getAllWindows().find(x => x.webContents.getOSProcessId() === p.pid); if (w) n = (w.getTitle() || 'Fenster').slice(0, 24); } catch (e) {} return n + ' ' + Math.round(kb(p) / 1024); }).join(' · ');
      const mu = process.memoryUsage(); log('Speicher: App', row.app, 'MB · Maschine', row.eng, 'MB · Handles', row.h, '· VRAM', row.vram, 'MB · System', row.sys, '% · Main-JS', Math.round(mu.heapUsed / 1048576), 'MB · Buffer', Math.round(mu.arrayBuffers / 1048576), 'MB ·', parts); }
    const med = a => { const b = a.filter(x => x != null).sort((x, y) => x - y); return b.length ? b[b.length >> 1] : null; };
    const win = (from, to) => MEMW.hist.filter(r => r.t >= now - from && r.t < now - to);
    if (MEMW.hist.length > 60 * 6) for (const [k, lim, nm] of [['app', 400, 'Oberfläche'], ['eng', 300, 'Videomaschine'], ['vram', 400, 'Grafikspeicher'], ['h', 500, 'Handles']]) {   // jetzt vs. vor 6 Stunden
      const a = med(win(6.5 * 3600000, 6 * 3600000).map(r => r[k])), b = med(win(30 * 60000, 0).map(r => r[k])); if (a == null || b == null) continue;
      const up = b - a; if (up > lim && up > a * 0.25 && !(MEMW.warn[k] > now - 6 * 3600000)) { MEMW.warn[k] = now; const msg = `${nm} wächst seit Stunden (${a} → ${b}${k === 'h' ? '' : ' MB'}). Läuft weiter – bei Gelegenheit (Pause) App neu starten.`; log('Speicher-Warnung:', msg); engEvent({ t: 'mem-warn', error: msg }); } }
    if (row.sys != null && row.sys > 92 && !(MEMW.warn.sys > now - 600000)) { MEMW.warn.sys = now; const msg = `Arbeitsspeicher des Rechners fast voll (${row.sys} %).`; log('Speicher-Warnung:', msg); engEvent({ t: 'mem-warn', error: msg }); }
  } catch (e) {} }
setInterval(memTick, 60000);
function kernDay(d) { return d.getFullYear() + '-' + (d.getMonth() + 1) + '-' + d.getDate(); }
setInterval(async () => { if (!KERN.sched.length || !ENG.sock) return; const now = new Date(), day = kernDay(now); if (Date.now() - KERN.hb < 1500) return;
  for (const x of KERN.sched) { const m = String(x.at || '').match(/^(\d{1,2}):(\d{2})(?::(\d{2}))?$/); if (!m) continue; const t = new Date(now); t.setHours(+m[1], +m[2], +(m[3] || 0), 0); const key = day + '|' + x.id + '|' + x.at;
    if (now >= t && now - t < 5000 && !KERN.fired.has(key)) { KERN.fired.add(key); KERN.n++; log('Ablauf-Kern: Oberfläche hängt – löse „' + (x.name || x.id) + '“ (' + x.at + ') selbst aus');
      await engRaw({ c: 'pvw', src: x.src }); await engRaw({ c: 'take', tr: x.tr | 0, sec: +x.sec || 0 }); } } }, 100);
/* ===== 3D-Kulisse „Als Video rechnen“: die Maschine rechnet die Bilder (eigener Faden, so schnell die Grafikkarte kann),
   ffmpeg schreibt daraus das Video in den Medien-Ordner – dazu eine kleine Vorschau (640 px) für Liste und Vorschaubilder der Regie.
   Durchsichtig → ProRes 4444 mit Alpha (.mov), sonst H.264 hoher Qualität (NVENC, sonst Media Foundation). */
const K3R = { job: null, enc: 'nvenc' };
function k3Safe(n) { return String(n || 'Kulisse').replace(/[^\p{L}\p{N} _.-]/gu, '').trim().slice(0, 60) || 'Kulisse'; }
async function k3Render(cmd) {
  if (KERN.mode === 'live' || KERN.mode === 'show') return { ok: false, live: true, error: 'Rendern nur in der Vorbereitung – Hintergründe und Logo-Animationen bitte vor der Sendung rendern. Das schützt die Sendung.' };
  if (K3R.job && (K3R.job.state === 'rechnet' || K3R.job.state === 'startet')) return { ok: false, error: 'Es wird schon eine Kulisse gerechnet' };
  if (!ffExe()) { try { await ffGet(); } catch (e) {} } const ff = ffExe(); if (!ff) return { ok: false, error: 'ffmpeg fehlt noch – kurz warten (wird geladen) und nochmal' };
  const alpha = !!cmd.alpha, dir = path.join(app.getPath('userData'), 'medien', 'kulissen'); fs.mkdirSync(dir, { recursive: true });
  const st = new Date(), stamp = `${st.getFullYear()}-${String(st.getMonth() + 1).padStart(2, '0')}-${String(st.getDate()).padStart(2, '0')} ${String(st.getHours()).padStart(2, '0')}-${String(st.getMinutes()).padStart(2, '0')}-${String(st.getSeconds()).padStart(2, '0')}`;
  const base = path.join(dir, k3Safe(cmd.name) + ' ' + stamp), file = base + (alpha ? '.mov' : '.mp4'), proxy = base + ' Vorschau.mp4';
  const J = { state: 'startet', done: 0, total: 0, file, proxy, alpha, err: '', t0: Date.now() }; K3R.job = J;
  const go = async enc => {
    const e = await engRaw({ c: 'k3render', k: cmd.k | 0, w: cmd.w | 0 || undefined, h: cmd.h | 0 || undefined, fps: +cmd.fps || undefined }, 15000);
    if (!e || !e.ok) { J.state = 'fehler'; J.err = (e && e.error) || 'Maschine rechnet nicht'; return; }
    J.total = e.frames; J.state = 'rechnet';
    const a = ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-video_size', `${e.w}x${e.h}`, '-framerate', String(e.fps), '-i', e.pipe, '-map', '0:v'];
    if (alpha) a.push('-c:v', 'prores_ks', '-profile:v', '4', '-vendor', 'apl0', '-pix_fmt', 'yuva444p10le', '-f', 'mov', file);
    else if (enc === 'nvenc') a.push('-c:v', 'h264_nvenc', ...nvGpu(), '-preset', 'p6', '-tune', 'hq', '-rc', 'vbr', '-cq', '16', '-b:v', '40M', '-maxrate', '60M', '-bufsize', '80M', '-profile:v', 'high', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', file);
    else a.push('-c:v', 'h264_mf', '-rate_control', 'cbr', '-b:v', '40M', '-pix_fmt', 'nv12', '-movflags', '+faststart', file);
    a.push('-map', '0:v', '-vf', 'scale=640:-2,format=nv12', '-c:v', 'h264_mf', '-b:v', '2M', '-movflags', '+faststart', proxy);
    const p = spawn(ff, a, { windowsHide: true }); J.proc = p; try { require('os').setPriority(p.pid, require('os').constants.priority.PRIORITY_BELOW_NORMAL); } catch (x) {}   /* Sendung behält die CPU */
    let errTxt = ''; p.stderr.on('data', d => { errTxt = (errTxt + d).slice(-2000); });
    const code = await new Promise(r => p.on('close', r)); J.proc = null;
    let S = null; for (let i = 0; i < 50; i++) { S = await engRaw({ c: 'k3stat', k: cmd.k | 0 }, 3000); if (!S || S.rstate >= 3 || S.rstate === 0) break; await new Promise(r => setTimeout(r, 100)); }
    if (J.state === 'abgebrochen') { for (const f of [file, proxy]) { for (let i = 0; i < 20; i++) { try { if (fs.existsSync(f)) fs.unlinkSync(f); break; } catch (x) { await new Promise(r => setTimeout(r, 150)); } } } log('3D-Kulisse abgebrochen – halbe Datei gelöscht'); return; }   // keine kaputte Halb-Datei liegen lassen
    if (code !== 0 && !alpha && enc === 'nvenc' && /nvenc|nvcuda|No capable devices|Cannot load|OpenEncodeSessionEx|Unknown encoder/i.test(errTxt)) { K3R.enc = 'mf'; log('3D-Kulisse: NVENC geht nicht – nehme Media Foundation'); J.state = 'startet'; return go('mf'); }
    if (code !== 0 || !fs.existsSync(file)) { J.state = 'fehler'; J.err = (S && S.rerror) || errTxt.trim().split('\n').pop() || 'ffmpeg brach ab'; log('3D-Kulisse rechnen:', J.err); for (const f of [file, proxy]) try { fs.existsSync(f) && fs.unlinkSync(f); } catch (x) {} return; }
    J.done = J.total; J.state = 'fertig'; J.size = fs.statSync(file).size; log('3D-Kulisse gerechnet:', file, Math.round(J.size / 1e6) + ' MB', Math.round((Date.now() - J.t0) / 1000) + ' s'); };
  go(alpha ? 'prores' : K3R.enc).catch(e => { J.state = 'fehler'; J.err = e.message; });
  return { ok: true, file, proxy };
}
async function k3RStat() { const J = K3R.job; if (!J) return { ok: true, state: 'keins' };
  if (J.state === 'rechnet') { const S = ENG.sock ? await engRaw({ c: 'k3stat', k: 0 }, 2000) : null; if (S && S.ok) J.done = S.rdone || J.done; }
  return { ok: true, state: J.state, done: J.done, total: J.total, file: J.file, proxy: J.proxy, alpha: J.alpha, err: J.err, size: J.size || 0, sec: Math.round((Date.now() - J.t0) / 1000) }; }
async function engCall(cmd) {
  if (cmd.c === 'kern') { KERN.hb = Date.now(); if (cmd.mode) KERN.mode = String(cmd.mode); if (Array.isArray(cmd.sched)) KERN.sched = cmd.sched.slice(0, 200).map(x => ({ id: String(x.id), at: String(x.at), src: x.src | 0, tr: x.tr | 0, sec: +x.sec || 0, name: String(x.name || '').slice(0, 60) })); return { ok: true, n: KERN.n }; }
  if (cmd.c === 'strstart') { if (!ENG.sock) return { ok: false, error: 'Maschine läuft nicht', off: true }; const C = cmd.cfg || {}; if (!['rtmp', 'srt', 'file'].includes(C.kind)) return { ok: false, error: 'Ziel fehlt' };
    if (C.kind !== 'file' && !/^(rtmps?|srt):\/\//i.test(String(C.url || ''))) return { ok: false, error: 'Adresse muss mit rtmp://, rtmps:// oder srt:// beginnen' };
    const S = { id: 's' + (++strN), cfg: { kind: C.kind, url: String(C.url || ''), key: String(C.key || ''), vb: +C.vb || 0, ab: +C.ab || 0, src: C.src | 0, name: String(C.name || '').slice(0, 40), audio: String(C.audio || '').replace(/["\r\n]/g, '').slice(0, 200), adelay: +C.adelay || 0, regie: C.regie !== false }, enc: C.enc === 'mf' ? 'mf' : 'nvenc', state: 'load' };
    if (C.kind === 'file') { const dir = path.join(app.getPath('videos'), 'Flitzi'); fs.mkdirSync(dir, { recursive: true }); const d = new Date(), z = n => String(n).padStart(2, '0'); S.file = path.join(dir, `Aufnahme ${d.getFullYear()}-${z(d.getMonth() + 1)}-${z(d.getDate())} ${z(d.getHours())}-${z(d.getMinutes())}-${z(d.getSeconds())}${C.iso ? ' ' + String(C.name || '').replace(/[^\w äöüÄÖÜß-]/g, '').slice(0, 30) : ''}.${C.codec === 'prores' ? 'mov' : 'mkv'}`); }
    STR.set(S.id, S); strRun(S); return { ok: true, id: S.id, file: S.file || null }; }
  if (cmd.c === 'strstop') { const S = STR.get(cmd.id); if (S) strStop(S); return { ok: true }; }
  if (cmd.c === 'strlist') return { ok: true, kern: true, regie: AB.cfg.regie && (STR.size > 0 || Date.now() < AB.listenT), ff: !!ffExe(), loading: !!FF.busy, list: [...STR.values()].map(S => ({ id: S.id, kind: S.cfg.kind, name: S.cfg.name, url: S.cfg.kind === 'file' ? S.file : strMask(S.cfg.url), state: S.state, err: S.err || '', enc: S.enc, t0: S.t0 || 0, restarts: S.restarts || 0, fps: +(S.prog && S.prog.fps) || 0, kbps: parseFloat((S.prog && S.prog.bitrate) || 0) || 0, size: +(S.prog && S.prog.total_size) || 0, speed: (S.prog && S.prog.speed) || '' })) };
  if (cmd.c === 'audiodevs') { const exe = await ffGet().catch(() => null); if (!exe) return { ok: false, error: 'ffmpeg fehlt' };
    return new Promise(ok => { require('child_process').execFile(exe, ['-hide_banner', '-list_devices', 'true', '-f', 'dshow', '-i', 'dummy'], { windowsHide: true, timeout: 15000 }, (err, so, se) => {
      const L = []; for (const l of String(se || '').split(/\r?\n/)) { const m = l.match(/"([^"]+)"\s*\(audio\)/); if (m) L.push(m[1]); } ok({ ok: true, list: L }); }); }); }
  if (cmd.c === 'prot') {   // Langzeit-Protokoll: { start | stop | open }
    if (cmd.start && !PROT.on) { const S = await engRaw({ c: 'stats' }, 2500); const d = new Date(); const nm = 'flitzi-protokoll-' + d.toISOString().slice(0, 16).replace(/[:T]/g, '-') + '.csv';
      PROT.file = path.join(protDir(), nm); fs.writeFileSync(PROT.file, '\ufeffZeit;Laufzeit s;Maschine;fps;Bilder;Drift Bilder;Dropped gesamt;CPU Rechner %;Bildzeit ms;Bildzeit max ms;GPU ms;GPU max ms;Takt;Freilauf;Notbetrieb;Puffer MB;App MB;Ton dBFS;Notbetrieb gesamt;Wächter-Neustarts;Neustarts gesamt;Ausgänge verloren\r\n');
      PROT.on = true; PROT.t0 = Date.now(); PROT.f0 = 0; PROT.t0f = 0; PROT.n = 0; PROT.sum = { maxGpu: 0, maxCpu: 0, drop0: S && S.ok ? (S.dropped || 0) + (S.late || 0) : 0, drop: 0, drift: 0, fpsMin: 999, free: 0, miss: 0 };
      clearInterval(PROT.tm); PROT.tm = setInterval(() => protTick().catch(() => {}), 10000); protTick().catch(() => {}); log('Langzeit-Protokoll gestartet: ' + PROT.file); }
    if (cmd.stop && PROT.on) { await protTick().catch(() => {}); PROT.on = false; clearInterval(PROT.tm); log('Langzeit-Protokoll beendet (' + PROT.n + ' Zeilen)'); }
    if (cmd.open && PROT.file) shell.showItemInFolder(PROT.file);
    return Object.assign({ ok: true }, protState()); }
  if (cmd.c === 'notbild') {   // Ausfallschutz: { mode: 0 Standbild | 1 Notbild | 2 Schwarz, png: dataURL, restartSec }
    if ('mode' in cmd) NOT.cfg.mode = Math.max(0, Math.min(2, cmd.mode | 0)); if ('restartSec' in cmd) NOT.cfg.restartSec = Math.max(0, Math.min(120, +cmd.restartSec || 0));
    if (cmd.png) { const b = Buffer.from(String(cmd.png).replace(/^data:image\/\w+;base64,/, ''), 'base64'); if (b.length > 30e6) return { ok: false, error: 'Bild zu groß' }; fs.writeFileSync(path.join(app.getPath('userData'), 'notbild.png'), b); NOT.cfg.has = true; }
    if (cmd.clear) { try { fs.unlinkSync(path.join(app.getPath('userData'), 'notbild.png')); } catch (e) {} NOT.cfg.has = false; }
    notSave(); const r = await notPush(); return Object.assign({ ok: true, cfg: NOT.cfg, hangs: NOT.hangs, restarts: NOT.kills, png: NOT.cfg.has ? 'data:image/png;base64,' + fs.readFileSync(path.join(app.getPath('userData'), 'notbild.png')).toString('base64') : null }, r && r.ok === false ? { warn: r.error } : {}); }
  if (cmd.c === 'abus') {   // Ton-Bus lesen/setzen: { dev, regie, delay(ms), gain, listen }
    if (cmd.set) { const x = cmd.set; if ('dev' in x) AB.cfg.dev = String(x.dev || '').replace(/["\r\n]/g, '').slice(0, 200); if ('regie' in x) AB.cfg.regie = !!x.regie; if ('eng' in x) AB.cfg.eng = !!x.eng; if ('delay' in x) AB.cfg.delay = Math.max(0, Math.min(20000, Math.round(+x.delay || 0))); if ('gain' in x) AB.cfg.gain = Math.max(0, Math.min(4, +x.gain || 0)); abSave(); }
    if (cmd.listen) { AB.listenT = Date.now() + 6000; await abStart(); abDev(); abEng(); if (cmd.listen && AB.cfg.dev && !ffExe()) ffGet().catch(() => {}); }
    let lvK = null; if (!AB.cfg.dev && ENG.sock) { const A = await engRaw({ c: 'audio' }, 1500).catch(() => null); if (A && A.ok) lvK = Math.pow(10, Math.max(A.L, A.R, -90) / 20); }
    return { ok: true, kern: !AB.cfg.dev, cfg: AB.cfg, level: lvK != null ? lvK : AB.level, regie: AB.lvlR > 0.005, dev: AB.lvlD > 0.005, eng: AB.lvlE > 0.005, engOn: !!AB.engSock, devErr: AB.devErr, encoders: AB.clients.size, ff: !!ffExe() }; }
  if (cmd.c === 'k3rstat') return k3RStat();
  if (cmd.c === 'k3rcancel') { const J = K3R.job; if (J && (J.state === 'rechnet' || J.state === 'startet')) { J.state = 'abgebrochen'; if (ENG.sock) await engRaw({ c: 'k3cancel', k: 0 }); try { J.proc && J.proc.kill(); } catch (e) {} } return { ok: true }; }
  if (cmd.c === 'syncmeasure') return syncMeasure(+cmd.sec || 6, cmd.src | 0);
  if (cmd.c === 'strshow') { if (cmd.file) shell.showItemInFolder(String(cmd.file)); return { ok: true }; }

  if (cmd.c === 'gfxwin') {   // { on, url } – url muss auf den lokalen Flitzi-Server zeigen
    if (!cmd.on) { GFX.cfg = null; gfxClose(); engsSave(); if (ENG.sock) await engRaw({ c: 'gfx', on: false, clear: 1 }); return { ok: true, on: false }; }
    if (!ENG.sock) return { ok: false, error: 'Maschine läuft nicht', off: true }; if (!isLocal(String(cmd.url || '').replace(/#.*$/, ''))) return { ok: false, error: 'Nur der lokale Flitzi-Server ist erlaubt' };
    return gfxOpen({ url: String(cmd.url) }); }
  if (cmd.c === 'hw') { const A = ENG.sock ? await engRaw({ c: 'adapters' }, 3000) : null, H = ENG.sock ? await engRaw({ c: 'hello' }, 2000) : null;
    const same = H && H.ok && GPU.ven ? (GPU.ven === H.vendor && GPU.dev === H.device) : null;
    return { ok: true, cfg: HWS, adapters: (A && A.list) || [], engine: H && H.ok ? { name: H.gpu, luid: H.luid, vramMB: H.vramMB, warp: H.warp } : null, chrome: { name: GPU.name, ven: GPU.ven, dev: GPU.dev }, same, fatal: ENG.fatal || '', gfx: { mode: GFX.mode, err: GFX.err || '' } }; }
  if (cmd.c === 'lutsave') {   // .cube aus dem Fenster in den App-Ordner (die Maschine liest Dateien von der Platte)
    const t = String(cmd.text || ''); if (!/LUT_3D_SIZE/.test(t) || t.length > 64 * 1024 * 1024) return { ok: false, error: 'Keine 3D-LUT (.cube)' };
    const dir = path.join(app.getPath('userData'), 'luts'); try { fs.mkdirSync(dir, { recursive: true }); } catch (e) {}
    const nm = String(cmd.name || 'lut').replace(/[^\w\- .äöüÄÖÜß]+/g, '_').replace(/\.cube$/i, '').slice(0, 80) || 'lut'; const f = path.join(dir, nm + '.cube');
    try { fs.writeFileSync(f, t); } catch (e) { return { ok: false, error: 'Konnte LUT nicht speichern' }; } return { ok: true, file: f, name: nm }; }
  if (cmd.c === 'hwset') { if (cmd.adapter != null) { HWS.adapter = String(cmd.adapter || ''); HWS.adapterName = String(cmd.name || ''); } if (cmd.gfxPath === 'gpu' || cmd.gfxPath === 'cpu') HWS.gfxPath = cmd.gfxPath; if (cmd.encGpu != null) HWS.encGpu = /^\d$/.test(String(cmd.encGpu)) ? +cmd.encGpu : null; hwsSave(); log('Hardware-Einstellung:', JSON.stringify(HWS)); return { ok: true, cfg: HWS, restart: true }; }
  if (cmd.c === 'relaunch') { if (KERN.mode === 'live' || KERN.mode === 'show') return { ok: false, error: 'Im Live- oder Show-Modus wird nicht neu gestartet – erst auf „Vorbereiten“ stellen.' }; log('Neustart auf Wunsch (Hardware-Einstellung)'); shutdownAll('Neustart').then(() => { app.relaunch(); app.exit(0); }); return { ok: true }; }
  // Windows-Show-Profil (Energie, Bildschirmschoner, Benachrichtigungen, Windows Update, Priorität) – an/aus/Status
  if (cmd.c === 'winprof') { const P = showProf(); if (cmd.on === true) return P.on({ updates: !!cmd.updates }); if (cmd.on === false) return P.off(); return P.status(); }
  /* Last je Prozess (Architektur B): Kern, Dienste (Netz, Grafik, Sprache, Stream/Aufnahme) und die Fenster der Bedienung */
  if (cmd.c === 'procs') { const L = []; const st = ENG.sock ? await engRaw({ c: 'stats' }, 1500) : null;
    if (st && st.ok) L.push({ name: 'Kern (Videomaschine)', kind: 'kern', cpu: Math.round((st.cpuProc != null ? st.cpuProc : st.cpuSys || 0) * 10) / 10, memMB: st.memMB || 0, extra: `${(st.fps || 0).toFixed(1)} fps · Bildzeit ${(st.cpuMs || 0).toFixed(1)} ms · GPU ${(st.gpuMs || 0).toFixed(1)} ms` });
    const nm = { netz: 'Netz-Server', grafik: 'Grafik', sprache: 'Spracherkennung' };
    for (const x of await svcList()) L.push({ name: nm[x.name] || (x.name.startsWith('str-') ? 'Stream/Aufnahme ' + x.name.slice(4) : x.name), kind: 'dienst', cpu: x.cpu, memMB: x.memMB, running: x.running, restarts: x.restarts, extra: x.running ? 'läuft seit ' + (x.up < 60 ? Math.round(x.up) + ' s' : x.up < 3600 ? Math.floor(x.up / 60) + ' min ' + Math.floor(x.up % 60) + ' s' : Math.floor(x.up / 3600) + ' h ' + Math.floor(x.up % 3600 / 60) + ' min') : (x.err || 'gestoppt') });
    try { const types = { Browser: 'Bedienung (Hauptprozess)', GPU: 'Bedienung (Grafik-Prozess)', Tab: 'Fenster', Utility: 'Hilfsprozess' };
      for (const m of app.getAppMetrics()) L.push({ name: types[m.type] || m.type, kind: 'ui', cpu: Math.round((m.cpu && m.cpu.percentCPUUsage || 0) * 10) / 10, memMB: Math.round(((m.memory && m.memory.workingSetSize) || 0) / 1024), pid: m.pid }); } catch (e) {}
    return { ok: true, list: L }; }
  if (cmd.c === 'health') return { ok: true, hist: MEMW.hist.slice(-(cmd.n | 0 || 120)), warn: MEMW.warn, up: Math.round(process.uptime()) };
  if (cmd.c === 'gfxstat' && GFX.proc) { const x = (await svcList()).find(q => q.name === 'grafik') || {}, P = x.prog || {}; return { ok: true, proc: true, err: P.gfxerr || GFX.err || '', on: !!x.want, running: !!x.running, restarts: x.restarts | 0, sent: +P.gfxsent || 0, skipped: +P.gfxskip || 0, w: GFX.w, h: GFX.h, pipe: true, mode: P.gfxmode || GFX.mode, gpuOk: +P.gfxok || 0, gpuFail: +P.gfxfail || 0, gpuDrop: +P.gfxdrop || 0, cpu: x.cpu || 0, memMB: x.memMB || 0 }; }
  if (cmd.c === 'gfxstat') return { ok: true, err: GFX.err || '', on: !!GFX.win, sent: GFX.sent, skipped: GFX.skipped, w: GFX.w, h: GFX.h, pipe: !!GFX.sock, mode: GFX.mode, gpuOk: GFX.gpuOk, gpuFail: GFX.gpuFail, gpuDrop: GFX.gpuDrop };

  /* nur „Starten“ (format/start) startet die Maschine – alle anderen Abfragen wecken eine gestoppte Maschine nicht auf */
  if (!engOn()) { if (cmd.c !== 'format' && cmd.c !== 'start') return { ok: false, error: 'Maschine läuft nicht', off: true };
    if (ENG.parked) { ENG.parked = false; const o = engsRead();   /* 2.8.8 (Runde 13): nach „Maschine stoppen“ kommt beim Starten die ganze Einrichtung zurück (Ausgänge, Eingänge, Grafik) */
      if (o && o.fmt) { engsFill(o); log('Maschine von Hand gestartet – Einrichtung wird wiederhergestellt'); await engStart(); ENG.idle = false; await engRestore(); engEvent({ t: 'restart', n: 0, restored: true }); return { ok: true, restored: true }; } }
    await engStart(); ENG.idle = false; }
  if ((cmd.c === 'winclose' || cmd.c === 'dlclose' || cmd.c === 'master' || cmd.c === 'delay' || cmd.c === 'src') && ENGS.map.has(cmd.id)) cmd = Object.assign({}, cmd, { _orig: cmd.id, id: ENGS.map.get(cmd.id) });
  if (cmd.c === 'map' && cmd.win != null && ENGS.map.has(cmd.win)) cmd = Object.assign({}, cmd, { _orig: cmd.win, win: ENGS.map.get(cmd.win) });
  if (cmd.c === 'start') return { ok: true };
  if (cmd.c === 'k3render') return k3Render(cmd);
  if (cmd.c === 'latauto') return latAuto();
  if (cmd.c === 'outlatset') { const v = Math.max(1, Math.min(8, cmd.lat | 0 || 3)); HWS.outLat = v; hwsSave(); if (ENG.sock) await engRaw({ c: 'outlat', lat: v }); LAT.prev.clear(); return { ok: true, lat: v }; }
  if (cmd.c === 'outlatget') { const r = ENG.sock ? await engRaw({ c: 'outlat' }) : null; return { ok: true, lat: (r && r.lat) || HWS.outLat || 3 }; }
  const res = await engRaw(cmd, cmd.c === 'asio' || cmd.c === 'asiolist' ? 20000 : undefined); engTrack(cmd, res); return res;
}
ipcMain.handle('fz-eng', async (e, cmd) => { try { if (cmd && cmd.c === 'stop') { log('Maschine von Hand gestoppt – die Einrichtung bleibt gespeichert, „Maschine starten“ stellt sie wieder her'); clearTimeout(engsT); ENG.parked = true; ENG.want = false; GFX.cfg = null; gfxClose(); for (const S of [...STR.values()]) strStop(S); ENGS.fmt = null; ENGS.inputs.clear(); ENGS.wins.clear(); ENGS.dls.clear(); ENGS.map.clear(); ENGS.pgm = ENGS.pvw = null; ENGS.pl.clear(); ENGS.plpos.clear(); ENGS.lut.clear(); ENGS.ovl = {}; for (const n of [...SVC.keys()]) if (n.startsWith('str-') || n === 'grafik') SVC.delete(n); const p = ENG.proc; if (ENG.sock) await engRaw({ c: 'quit' }); setTimeout(() => { if (!quitting) kernUp().catch(() => {}); }, 1500); if (p) setTimeout(() => { try { if (p.exitCode === null) { log('Videomaschine hart beendet'); p.kill(); } } catch (e) {} }, 5000); return { ok: true }; } return await engCall(cmd || {}); } catch (err) { return { ok: false, error: err.message }; } });
ipcMain.handle('fz-eng-has', () => !!engExe());
/* Medien für die Maschine: liegt eine Datei nur in der Regie-Datenbank, schreiben wir sie einmal nach %APPDATA%/Flitzi Local/medien */
/* ===== Sicherungen der Einrichtung (Runde 7: die alte 2.7.1 lief mit demselben Datenordner und hat Kamera-Eingänge und Multiviews überschrieben) =====
   Je Sicherung: Oberfläche (Ablauf, Ausgänge, Multiviews, Look) + maschine-zustand.json (Eingänge, Ausgänge der Maschine) + App-Version. 40 neueste bleiben,
   dazu die letzte jeder älteren Version. Liegt in AppData\Roaming\Flitzi Local\sicherungen. */
const SETUP_DIR = () => path.join(app.getPath('userData'), 'sicherungen');
function setupList() { try { return fs.readdirSync(SETUP_DIR()).filter(f => /^einrichtung-.*\.json$/.test(f)).sort().reverse(); } catch (e) { return []; } }
function setupPrune() { const L = setupList(), seenV = new Set(); L.forEach((f, i) => { const v = (f.match(/-v([\d.]+)\.json$/) || [])[1] || ''; const keep = i < 40 || !seenV.has(v); seenV.add(v); if (!keep) try { fs.unlinkSync(path.join(SETUP_DIR(), f)); } catch (e) {} }); }
let SETUP_LAST = '';
/* Runde 8: Die Sicherungen der App selbst (Start, alle 10 min) hatten nur die Maschine („regie: null“, 0 Ablauf-Punkte).
   Jetzt kommt der letzte bekannte Stand der Oberfläche mit – beim ersten Mal aus der neuesten Sicherung, die einen hat. */
let SETUP_UI = null;
function setupLastUi() { if (SETUP_UI) return SETUP_UI; for (const f of setupList().slice(0, 60)) { try { const o = JSON.parse(fs.readFileSync(path.join(SETUP_DIR(), f), 'utf8')); if (o && o.regie) return (SETUP_UI = o.regie); } catch (e) {} } return null; }
function setupSave(ui, why) { try { fs.mkdirSync(SETUP_DIR(), { recursive: true }); if (ui) SETUP_UI = ui; else ui = setupLastUi(); let eng = engsRead();
  const sig = require('crypto').createHash('sha1').update(String(ui || '') + JSON.stringify(eng)).digest('hex'); if (sig === SETUP_LAST) return { ok: true, same: true }; SETUP_LAST = sig;
  const d = new Date(), p2 = n => String(n).padStart(2, '0'), ts = d.getFullYear() + p2(d.getMonth() + 1) + p2(d.getDate()) + '-' + p2(d.getHours()) + p2(d.getMinutes()) + p2(d.getSeconds());
  const f = 'einrichtung-' + ts + '-v' + app.getVersion() + '.json'; fs.writeFileSync(path.join(SETUP_DIR(), f), JSON.stringify({ v: 1, app: app.getVersion(), ui: UIV ? UIV.stand + ' · ' + UIV.app : '', at: d.toISOString(), why: why || '', regie: ui || null, maschine: eng }));
  setupPrune(); return { ok: true, file: f }; } catch (e) { log('Sicherung der Einrichtung ging nicht: ' + e.message); return { ok: false, error: e.message }; } }
ipcMain.handle('fz-setup', async (e, c) => { c = c || {};
  if (c.c === 'save') return setupSave(c.data, c.why);
  if (c.c === 'list') return { ok: true, cur: app.getVersion(), list: setupList().slice(0, 60).map(f => { try { const j = JSON.parse(fs.readFileSync(path.join(SETUP_DIR(), f), 'utf8')); let r = null; try { r = JSON.parse(j.regie || 'null'); } catch (x) {}
    const out = (r && r.out) || {}, A = out.aus || {}, P = r && r.prog, items = P ? (P.days || []).reduce((n, d) => n + (d.slots || []).reduce((m, s2) => m + (s2.items || []).length, 0), 0) + (P.glob || []).length : 0;
    return { f, app: j.app, at: j.at, why: j.why, ui: !!r, items, mvs: (A.mvs || []).length, names: Object.keys(A.names || {}).length, inputs: ((j.maschine && j.maschine.inputs) || []).length, outs: ((j.maschine && j.maschine.dls) || []).length + ((j.maschine && j.maschine.wins) || []).length }; } catch (x) { return { f, err: true }; } }) };
  if (c.c === 'read') { if (!/^einrichtung-[\w.-]+\.json$/.test(c.f)) return { ok: false, error: 'Name' }; try { return Object.assign({ ok: true }, JSON.parse(fs.readFileSync(path.join(SETUP_DIR(), c.f), 'utf8'))); } catch (x) { return { ok: false, error: x.message }; } }
  if (c.c === 'eng') { if (!/^einrichtung-[\w.-]+\.json$/.test(c.f)) return { ok: false, error: 'Name' }; try { const j = JSON.parse(fs.readFileSync(path.join(SETUP_DIR(), c.f), 'utf8')); if (!j.maschine || !j.maschine.fmt) return { ok: false, error: 'In dieser Sicherung ist keine Maschinen-Einrichtung.' };
      if ([...STR.values()].some(S => S.state === 'live')) return { ok: false, error: 'Aufnahme oder Stream läuft – erst beenden.' };
      setupSave(null, 'vor dem Wiederherstellen'); log('Maschinen-Einrichtung wird wiederhergestellt aus ' + c.f + ' – Maschine startet neu');
      ENG.want = false; GFX.cfg = null; try { gfxClose(); } catch (x) {} clearTimeout(engsT); ENGS.fmt = null; ENGS.inputs.clear(); ENGS.indl.clear(); ENGS.wins.clear(); ENGS.dls.clear(); ENGS.map.clear(); ENGS.pl.clear(); ENGS.lut.clear(); ENGS.ovl = {};
      const pid = ENG.pid; try { ENG.sock && ENG.sock.write('{"c":"quit","id":0}\n'); } catch (x) {} const t0 = Date.now(); while (pid && pAlive(pid) && Date.now() - t0 < 16000) await pSleep(200); if (pid && pAlive(pid)) try { process.kill(pid); } catch (x) {}
      engsWrite(Object.assign({}, j.maschine)); ENG.starting = null; ENG.adopted = false; ENG.sock = null; await pSleep(300);
      await kernUp(); await engsAuto(); engEvent({ t: 'restart', n: 0, restored: true }); return { ok: true }; } catch (x) { return { ok: false, error: x.message }; } }
  return { ok: false, error: 'unbekannt' }; });
/* beim Start und dann alle 10 min: Maschinen-Teil sichern (die Oberfläche schickt ihren Teil selbst) */
setTimeout(() => setupSave(null, 'Start'), 20000); setInterval(() => setupSave(null, 'alle 10 min'), 600000);
ipcMain.handle('fz-media-save', async (e, a) => { try { const crypto = require('crypto'); const buf = Buffer.from(a.data); const h = crypto.createHash('sha1').update(buf).digest('hex').slice(0, 16);
  const ext = (String(a.name || '').match(/\.[a-z0-9]{1,5}$/i) || [''])[0].toLowerCase() || '.bin'; const dir = path.join(app.getPath('userData'), 'medien'); fs.mkdirSync(dir, { recursive: true });
  const f = path.join(dir, h + ext); if (!fs.existsSync(f) || fs.statSync(f).size !== buf.length) fs.writeFileSync(f, buf); return { ok: true, path: f }; } catch (err) { return { ok: false, error: err.message }; } });
/* PowerPoint → PDF für die Folien: zuerst PowerPoint selbst (Schriften und Layout exakt wie beim Redner), sonst LibreOffice (kostenlos).
   Ergebnis liegt in userData/medien/folien und wird als Bytes zurückgegeben. Die Originaldatei wird nur gelesen. */
ipcMain.handle('fz-pptx', async (e, a) => {
  const src = path.resolve(String(a && a.file || '')); if (!/\.(pptx?|odp|key)$/i.test(src) || !fs.existsSync(src)) return { ok: false, error: 'Datei nicht gefunden' };
  const outDir = path.join(app.getPath('userData'), 'medien', 'folien'); fs.mkdirSync(outDir, { recursive: true });
  const base = path.basename(src).replace(/\.[^.]+$/, '').replace(/[^\w\- äöüÄÖÜß().]/g, '_').slice(0, 80) || 'praesentation'; const out = path.join(outDir, base + '-' + Date.now().toString(36) + '.pdf');
  const run = (exe, args, ms) => new Promise(ok => { const p = require('child_process').execFile(exe, args, { windowsHide: true, timeout: ms }, (err, so, se) => ok({ err, so: String(so || ''), se: String(se || '') })); });
  let how = '';
  if (process.platform === 'win32' && !/\.key$/i.test(src)) {   // PowerPoint über COM (nur lesen, ohne Fenster)
    const q = x => "'" + String(x).replace(/'/g, "''") + "'";
    const ps = `$ErrorActionPreference='Stop'; $pp=New-Object -ComObject PowerPoint.Application; try { $p=$pp.Presentations.Open(${q(src)}, -1, 0, 0); $p.SaveAs(${q(out)}, 32); $p.Close() } finally { $pp.Quit() }`;
    const r = await run('powershell.exe', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-Command', ps], 180000);
    if (fs.existsSync(out)) how = 'PowerPoint'; else log('PowerPoint-Umwandlung ging nicht:', (r.se || (r.err && r.err.message) || '').slice(0, 200)); }
  if (!how) {   // LibreOffice
    const cands = [process.env.ProgramFiles, process.env['ProgramFiles(x86)']].filter(Boolean).map(d => path.join(d, 'LibreOffice', 'program', 'soffice.exe')).concat(['/usr/bin/soffice', '/Applications/LibreOffice.app/Contents/MacOS/soffice']);
    const so = cands.find(f => { try { return fs.existsSync(f); } catch (x) { return false; } });
    if (so) { const tmp = fs.mkdtempSync(path.join(app.getPath('temp'), 'fz-pptx-')); await run(so, ['--headless', '--convert-to', 'pdf', '--outdir', tmp, src], 180000);
      const f = fs.readdirSync(tmp).find(x => /\.pdf$/i.test(x)); if (f) { fs.copyFileSync(path.join(tmp, f), out); how = 'LibreOffice'; } try { fs.rmSync(tmp, { recursive: true, force: true }); } catch (x) {} } }
  if (!how) return { ok: false, error: 'Weder PowerPoint noch LibreOffice gefunden', need: true };
  log('Folien umgewandelt mit', how, '→', path.basename(out)); return { ok: true, how, file: out, name: base + '.pdf', data: fs.readFileSync(out) }; });
ipcMain.handle('fz-media-read', (e, f) => { try { const dir = path.join(app.getPath('userData'), 'medien'), p = path.resolve(String(f || ''));
  if (!p.toLowerCase().startsWith(dir.toLowerCase() + path.sep)) return { ok: false, error: 'Nur Dateien aus dem Medien-Ordner' }; const st = fs.statSync(p); if (st.size > 300e6) return { ok: false, error: 'Datei zu groß' };
  return { ok: true, data: fs.readFileSync(p) }; } catch (x) { return { ok: false, error: x.message }; } });
/* nur alte 3D-Kulissen-Szenen (.fzk3) im Medien-Ordner – sonst nichts */
ipcMain.handle('fz-media-del', (e, f) => { try { const dir = path.join(app.getPath('userData'), 'medien'), p = path.resolve(String(f || ''));
  if (!p.toLowerCase().startsWith(dir.toLowerCase() + path.sep) || path.dirname(p).toLowerCase() !== dir.toLowerCase() || !/\.fzk3$/i.test(p)) return { ok: false, error: 'Nur Szene-Dateien aus dem Medien-Ordner' };
  if (fs.existsSync(p) && fs.statSync(p).isFile()) fs.unlinkSync(p); return { ok: true }; } catch (x) { return { ok: false, error: x.message }; } });
/* ProRes 4444 aus dem Fenster über ffmpeg der App: Bild für Bild (RGBA) in ffmpeg – keine 2-GB-Grenze des Browsers.
   Ziel: Medien-Ordner/exporte (bleibt im App-Ordner). */
const PRR = new Map(); let prrN = 0;
ipcMain.handle('fz-prores', async (e, a) => { try {
  if (a.op === 'open') { if (!ffExe()) { try { await ffGet(); } catch (x) {} } const ff = ffExe(); if (!ff) return { ok: false, error: 'ffmpeg fehlt noch – kurz warten und nochmal' };
    const w = a.w | 0, h = a.h | 0, fps = +a.fps || 25; if (w < 16 || h < 16 || w > 8192 || h > 8192) return { ok: false, error: 'Format ungültig' };
    const dir = path.join(app.getPath('userData'), 'medien', 'exporte'); fs.mkdirSync(dir, { recursive: true });
    const nm = String(a.name || 'Export').replace(/[^\p{L}\p{N} _.-]/gu, '_').slice(0, 100) || 'Export'; let file = path.join(dir, nm + '.mov'); for (let i = 2; fs.existsSync(file) && i < 999; i++) file = path.join(dir, nm + ' ' + i + '.mov');
    const p = spawn(ff, ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgba', '-video_size', w + 'x' + h, '-framerate', String(fps), '-i', '-', '-c:v', 'prores_ks', '-profile:v', '4444', '-pix_fmt', 'yuva444p10le', '-alpha_bits', '8', '-vendor', 'apl0', '-f', 'mov', file], { windowsHide: true, stdio: ['pipe', 'ignore', 'pipe'] });
    try { require('os').setPriority(p.pid, require('os').constants.priority.PRIORITY_BELOW_NORMAL); } catch (x) {}
    const id = ++prrN, J = { p, file, err: '', n: w * h * 4, closed: false }; p.stderr.on('data', d => { J.err = (J.err + d).slice(-1500); }); J.done = new Promise(r => p.on('close', c => { J.closed = true; r(c); })); p.stdin.on('error', () => {}); PRR.set(id, J); return { ok: true, id, file }; }
  const J = PRR.get(a.id); if (!J) return { ok: false, error: 'Export nicht offen' };
  if (a.op === 'frame') { if (J.closed) return { ok: false, error: J.err.trim().split('\n').pop() || 'ffmpeg beendet' }; const b = Buffer.from(a.data.buffer || a.data, a.data.byteOffset || 0, a.data.byteLength); if (b.length !== J.n) return { ok: false, error: 'Bildgröße passt nicht' };
    if (!J.p.stdin.write(b)) await new Promise(r => J.p.stdin.once('drain', r)); return { ok: true }; }
  if (a.op === 'close') { J.p.stdin.end(); const c = await J.done; PRR.delete(a.id); if (c !== 0 || !fs.existsSync(J.file)) { try { fs.unlinkSync(J.file); } catch (x) {} return { ok: false, error: J.err.trim().split('\n').pop() || 'ffmpeg brach ab' }; } return { ok: true, file: J.file, size: fs.statSync(J.file).size }; }
  if (a.op === 'cancel') { try { J.p.kill(); } catch (x) {} await J.done; PRR.delete(a.id); try { fs.unlinkSync(J.file); } catch (x) {} return { ok: true }; }
  return { ok: false, error: 'unbekannt' }; } catch (x) { return { ok: false, error: x.message }; } });
ipcMain.handle('fz-ident', (e, L) => { const W = [];
  for (const m of (Array.isArray(L) ? L : []).slice(0, 16)) { try { const r = screen.screenToDipRect(null, { x: m.x | 0, y: m.y | 0, width: Math.max(200, m.w | 0), height: Math.max(200, m.h | 0) });
    const w = new BrowserWindow({ x: r.x, y: r.y, width: r.width, height: r.height, frame: false, transparent: true, alwaysOnTop: true, skipTaskbar: true, focusable: false, show: false, webPreferences: { sandbox: true, javascript: false } });
    w.setAlwaysOnTop(true, 'screen-saver'); w.setIgnoreMouseEvents(true); const n = String(m.n || '').replace(/[^0-9A-Za-zÄÖÜäöü ()·.-]/g, '').slice(0, 40), sub = String(m.sub || '').replace(/[<>&"]/g, '').slice(0, 80);
    w.loadURL('data:text/html;charset=utf-8,' + encodeURIComponent(`<body style="margin:0;height:100vh;display:grid;place-items:center;background:rgba(0,0,0,.6);color:#fff;font-family:Segoe UI,sans-serif;text-align:center;border:12px solid #e8483b;box-sizing:border-box"><div><div style="font-size:42vh;font-weight:700;line-height:1">${n}</div><div style="font-size:4.5vh;opacity:.9">${sub}</div></div></body>`));
    w.once('ready-to-show', () => w.showInactive()); W.push(w); } catch (x) {} }
  setTimeout(() => W.forEach(w => { try { w.destroy(); } catch (x) {} }), 3500); return { ok: true, n: W.length }; });
ipcMain.handle('fz-show-file', (e, f) => { try { const dir = path.join(app.getPath('userData'), 'medien'), p = path.resolve(String(f || '')); if (p.toLowerCase().startsWith(dir.toLowerCase() + path.sep)) shell.showItemInFolder(p); } catch (x) {} return true; });
ipcMain.handle('fz-media-exists', (e, f) => { try { return fs.existsSync(String(f)); } catch (x) { return false; } });
ipcMain.handle('fz-eng-up', () => engOn());
app.on('before-quit', e => { if (TEST) { ENG.want = false; try { ENG.sock && ENG.sock.write('{"c":"quit","id":0}\n'); } catch (x) {} return; } if (SHUT && SHUT.done) return; e.preventDefault(); shutdownAll('App beendet').then(() => app.exit(0)); });
/* Ausgabe-Fenster umsetzen: die Regie ruft moveTo/resizeTo/focus auf dem Fenster auf (über preload weitergereicht).
   Ein Fenster im Vollbild ignoriert moveTo, und focus() holt es nicht nach vorn – das erledigen wir hier.
   (Sonst blieb Program hinter Stage auf dem Fernseher bzw. ließ sich nicht mehr umsetzen.) */
const OUTW = new Map(), PLACE = new Map();
function placeOut(nm) {
  const w = OUTW.get(nm), P = PLACE.get(nm); PLACE.delete(nm); if (!w || w.isDestroyed() || !P) return;
  const front = () => { try { if (w.isMinimized()) w.restore(); w.show(); w.moveTop(); w.focus(); } catch (x) {} };
  try {
    const cur = w.getBounds();
    if (P.x == null) { front(); return; }
    const b = { x: Math.round(P.x), y: Math.round(P.y), width: Math.round(P.w || cur.width), height: Math.round(P.h || cur.height) };
    const to = screen.getDisplayMatching(b), from = screen.getDisplayMatching(cur), prim = to.id === screen.getPrimaryDisplay().id;
    const put = () => { try { w.setBounds(prim ? b : to.bounds); if (!prim) w.setFullScreen(true); front(); log('Ausgabe-Fenster', nm, '→', prim ? 'Hauptbildschirm (Fenster)' : 'Bildschirm ' + (to.label || to.id) + ' (Vollbild)'); } catch (x) {} };
    if (w.isFullScreen() && to.id !== from.id) { w.once('leave-full-screen', () => setTimeout(put, 150)); w.setFullScreen(false); }
    else if (to.id !== from.id || !w.isFullScreen()) put();
    else front();
  } catch (x) { log('Fenster umsetzen fehlgeschlagen', String(x)); }
}
ipcMain.on('fz-place', (e, m) => { if (!m || !m.name) return; const P = PLACE.get(m.name) || {}; Object.assign(P, m.pos || {}); PLACE.set(m.name, P); clearTimeout(P.t); P.t = setTimeout(() => placeOut(m.name), 120); });
ipcMain.on('fz-log', (e, t) => log(String(t).slice(0, 4000)));

const menu = Menu.buildFromTemplate([
  { label: 'Flitzi', submenu: [{ label: 'Neu laden', accelerator: 'Ctrl+R', click: (m, w) => w && w.webContents.reload() }, { label: 'Vollbild', accelerator: 'F11', click: (m, w) => w && w.setFullScreen(!w.isFullScreen()) }, { type: 'separator' }, { label: 'Status / Offline-Vorbereitung', click: () => shell.openExternal(ORIGIN + '/local') }, { label: 'Entwicklerwerkzeuge', accelerator: 'Ctrl+Shift+F12', click: (m, w) => w && w.webContents.openDevTools({ mode: 'detach' }) }, { type: 'separator' }, { role: 'quit', label: 'Beenden' }] },
  { label: 'Bearbeiten', submenu: [{ role: 'undo', label: 'Rückgängig' }, { role: 'redo', label: 'Wiederholen' }, { type: 'separator' }, { role: 'cut', label: 'Ausschneiden' }, { role: 'copy', label: 'Kopieren' }, { role: 'paste', label: 'Einfügen' }, { role: 'selectAll', label: 'Alles auswählen' }] }
]);

let SP = null; function showProf() { if (!SP) SP = require('./showprof').create({ userData: app.getPath('userData'), enginePid: () => ENG.proc && ENG.proc.pid, blocker: { start: () => powerSaveBlocker.start('prevent-display-sleep'), stop: id => powerSaveBlocker.stop(id) } }); return SP; }
app.whenReady().then(() => { Menu.setApplicationMenu(menu); gpuPref(); createMain(); setTimeout(gpuCheck, 2500); setTimeout(() => engsAuto().catch(() => {}), 1500); });
app.on('will-quit', () => { quitting = true; if (server) try { server.kill(); } catch (e) {} });
app.on('window-all-closed', () => app.quit());
setInterval(() => { if (ENG.sock && ENGS.fmt) engsSave(); }, 60000);   // Taktgeber-Wahl der Maschine regelmäßig sichern
