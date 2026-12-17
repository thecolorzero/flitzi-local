/* Flitzi Local – App-Fenster um die Flitzi-Live-Regie.
   Startet den lokalen Flitzi-Server (läuft auch ohne Internet), öffnet die Regie in einem eigenen Fenster,
   erlaubt Kamera, Mikro und Bildschirme ohne Nachfragen und legt Ausgabe-Fenster auf anderen Monitoren direkt ins Vollbild. */
const { app, BrowserWindow, session, screen, shell, dialog, desktopCapturer, Menu, ipcMain } = require('electron');
const path = require('path');
const fs = require('fs');
const http = require('http');
const { spawn } = require('child_process');

const PORT = +process.env.FLITZI_PORT || 8080;
const ORIGIN = `http://localhost:${PORT}`;
const TEST = !!process.env.FLITZI_TEST;
let server = null, mainWin = null, quitting = false;

app.commandLine.appendSwitch('autoplay-policy', 'no-user-gesture-required');
app.commandLine.appendSwitch('disable-background-timer-throttling');
app.commandLine.appendSwitch('disable-renderer-backgrounding');
app.commandLine.appendSwitch('disable-backgrounding-occluded-windows');

if (process.env.FLITZI_USERDATA) app.setPath('userData', process.env.FLITZI_USERDATA);
if (!app.requestSingleInstanceLock()) { app.quit(); }
app.on('second-instance', () => { if (mainWin) { if (mainWin.isMinimized()) mainWin.restore(); mainWin.focus(); } });

function log(...a) { try { fs.appendFileSync(path.join(app.getPath('userData'), 'flitzi-local.log'), new Date().toISOString() + ' ' + a.join(' ') + '\n'); } catch (e) {} if (TEST) console.log(...a); }

/* ---------- lokaler Server ---------- */
function ping() { return new Promise(r => { const q = http.get(ORIGIN + '/box/status', res => { res.resume(); r(res.statusCode === 200); }); q.on('error', () => r(false)); q.setTimeout(1500, () => { q.destroy(); r(false); }); }); }
function serverExe() {
  if (process.env.FLITZI_SERVER) return process.env.FLITZI_SERVER;
  const n = process.platform === 'win32' ? 'flitzi-local.exe' : 'flitzi-local';
  const c = [path.join(process.resourcesPath || '', 'server', n), path.join(__dirname, 'server', n)];
  return c.find(f => fs.existsSync(f));
}
async function startServer() {
  if (await ping()) { log('Server läuft schon auf', PORT); return true; }
  const exe = serverExe(); if (!exe) { log('Server-Datei fehlt'); return false; }
  const dir = path.join(app.getPath('userData'), 'server'); fs.mkdirSync(dir, { recursive: true });
  server = spawn(exe, process.env.FLITZI_VORSCHAU ? ['--vorschau'] : [], { env: Object.assign({}, process.env, { FLITZI_NOOPEN: '1', FLITZI_BOX_DIR: dir, FLITZI_PORT: String(PORT) }), windowsHide: true, stdio: 'ignore' });
  server.on('exit', c => { log('Server beendet', c); server = null; if (!quitting && mainWin) mainWin.webContents.send('fz-server', 'weg'); });
  for (let i = 0; i < 60; i++) { if (await ping()) return true; await new Promise(r => setTimeout(r, 500)); }
  return false;
}

/* ---------- Rechte: alles, was die Regie braucht, ohne Nachfrage – aber nur für die lokale Regie ---------- */
const OK_PERM = new Set(['media', 'mediaKeySystem', 'window-management', 'fullscreen', 'clipboard-read', 'clipboard-sanitized-write', 'notifications', 'local-fonts', 'display-capture', 'pointerLock', 'keyboardLock', 'speaker-selection']);
const isLocal = u => { try { const x = new URL(u); return (x.hostname === 'localhost' || x.hostname === '127.0.0.1') && +x.port === PORT || u === 'about:blank' || u === ''; } catch (e) { return false; } };
function setupSession(ses) {
  ses.setPermissionRequestHandler((wc, perm, cb, det) => cb(OK_PERM.has(perm) && isLocal((det && det.requestingUrl) || wc.getURL())));
  ses.setPermissionCheckHandler((wc, perm, origin) => OK_PERM.has(perm) && isLocal(origin || (wc && wc.getURL()) || ''));
  ses.setDevicePermissionHandler(d => isLocal(d.origin));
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
function wire(wc) {
  wc.setWindowOpenHandler(({ url }) => {
    if (url && !url.startsWith('about:') && !isLocal(url)) { shell.openExternal(url); return { action: 'deny' }; }
    return { action: 'allow', overrideBrowserWindowOptions: winOpts({ backgroundColor: '#000000', title: 'Flitzi Ausgabe' }) };
  });
  wc.on('did-create-window', w => {
    wire(w.webContents);
    /* Ausgabe-Fenster auf einem anderen Monitor: gleich Vollbild, ohne Doppelklick */
    const fs_ = () => { try { const d = screen.getDisplayMatching(w.getBounds()); if (d.id !== screen.getPrimaryDisplay().id && !w.isFullScreen()) { w.setBounds(d.bounds); w.setFullScreen(true); } } catch (e) {} };
    setTimeout(fs_, 400); w.on('moved', () => setTimeout(fs_, 200));
  });
  wc.on('console-message', (e, level, msg, line, src) => { if (level >= 3) log('Seite-Fehler:', String(msg).slice(0, 500), src ? '(' + String(src).split('/').pop() + ':' + line + ')' : ''); });
  wc.on('did-fail-load', (e, code, desc, url) => log('Laden fehlgeschlagen', code, desc, url));
  wc.on('render-process-gone', (e, d) => { log('Fenster abgestürzt', d.reason, d.exitCode); if (d.reason !== 'clean-exit' && !quitting) setTimeout(() => { try { wc.reload(); } catch (x) {} }, 800); });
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
  mainWin.on('close', e => { if (quitting || TEST) return; const r = dialog.showMessageBoxSync(mainWin, { type: 'question', buttons: ['Beenden', 'Abbrechen'], defaultId: 1, cancelId: 1, title: 'Flitzi Local beenden?', message: 'Flitzi Local beenden?', detail: 'Alle Ausgaben (Programm, Bühne, Handys) werden getrennt.' }); if (r !== 0) e.preventDefault(); else quitting = true; });
  mainWin.on('closed', () => { mainWin = null; app.quit(); });
  mainWin.loadURL('data:text/html;charset=utf-8,' + encodeURIComponent('<body style="margin:0;display:grid;place-items:center;height:100vh;background:#0a0a0c;color:#a1a1aa;font:15px system-ui">Flitzi Local startet …</body>'));
  const ok = await startServer();
  if (!ok) { mainWin.loadURL(errorPage('Der lokale Flitzi-Server ließ sich nicht starten. Läuft vielleicht schon ein anderes Programm auf Port ' + PORT + '?')); return; }
  await mainWin.loadURL(ORIGIN + '/?app=1');
}

/* Regie öffnen, sobald die Seite bereit ist (Hinweis aus dem Preload) */
ipcMain.handle('fz-info', () => ({ version: app.getVersion(), port: PORT, test: TEST }));
ipcMain.on('fz-log', (e, t) => log(String(t).slice(0, 4000)));

const menu = Menu.buildFromTemplate([
  { label: 'Flitzi', submenu: [{ label: 'Neu laden', accelerator: 'Ctrl+R', click: (m, w) => w && w.webContents.reload() }, { label: 'Vollbild', accelerator: 'F11', click: (m, w) => w && w.setFullScreen(!w.isFullScreen()) }, { type: 'separator' }, { label: 'Status / Offline-Vorbereitung', click: () => shell.openExternal(ORIGIN + '/local') }, { label: 'Entwicklerwerkzeuge', accelerator: 'Ctrl+Shift+F12', click: (m, w) => w && w.webContents.openDevTools({ mode: 'detach' }) }, { type: 'separator' }, { role: 'quit', label: 'Beenden' }] },
  { label: 'Bearbeiten', submenu: [{ role: 'undo', label: 'Rückgängig' }, { role: 'redo', label: 'Wiederholen' }, { type: 'separator' }, { role: 'cut', label: 'Ausschneiden' }, { role: 'copy', label: 'Kopieren' }, { role: 'paste', label: 'Einfügen' }, { role: 'selectAll', label: 'Alles auswählen' }] }
]);

app.whenReady().then(() => { Menu.setApplicationMenu(menu); createMain(); });
app.on('before-quit', () => { quitting = true; if (server) try { server.kill(); } catch (e) {} });
app.on('window-all-closed', () => app.quit());
