/* Grafik-Prozess (Architektur B, wie der Template-Host bei CasparCG):
   eine eigene Electron-Instanz nur für die Grafik-Ebene. Der Kern (Videomaschine) startet und überwacht sie.
   Die Seite rendert offscreen; jedes Bild geht als geteilte GPU-Textur (sonst als BGRA über die Pipe) in die Maschine.
   Eigener Hauptprozess, eigener Steuerkanal: Grafik-Bilder blockieren nie die Bedienung, und die Bedienung nie die Grafik. */
const { app, BrowserWindow } = require('electron');
const path = require('path');
const net = require('net');

function arg(n, d) { const i = process.argv.indexOf(n); return i >= 0 && i + 1 < process.argv.length ? process.argv[i + 1] : d; }
const out = (k, v) => { try { process.stdout.write(k + '=' + String(v).replace(/[\r\n]+/g, ' ') + '\n'); } catch (e) {} };

exports.run = function () {
  const PIPE = arg('--fz-pipe', ''), URL_ = Buffer.from(arg('--fz-url', ''), 'base64').toString('utf8');
  const W = +arg('--fz-w', 1920) | 0, H = +arg('--fz-h', 1080) | 0, FPS = Math.max(10, Math.min(60, +arg('--fz-fps', 50) || 50)), MODE = arg('--fz-path', 'gpu') === 'cpu' ? 'cpu' : 'gpu';
  const UD = arg('--fz-ud', ''), LUID = arg('--fz-luid', '');
  if (UD) app.setPath('userData', UD);   // eigenes Profil: kein Konflikt mit der Bedienung (Chromium-Sperre)
  for (const sw of ['disable-background-timer-throttling', 'disable-renderer-backgrounding', 'disable-backgrounding-occluded-windows', 'force_high_performance_gpu', 'enable-gpu-rasterization', 'ignore-gpu-blocklist']) app.commandLine.appendSwitch(sw);
  if (/^-?\d+,\d+$/.test(LUID)) app.commandLine.appendSwitch('use-adapter-luid', LUID);   // gleiche Grafikkarte wie die Maschine
  app.commandLine.appendSwitch('autoplay-policy', 'no-user-gesture-required');
  if (!PIPE || !/^https?:\/\/(localhost|127\.0\.0\.1)(:\d+)?\//.test(URL_)) { out('gfxerr', 'Aufruf ohne Pipe oder Adresse'); app.exit(2); return; }

  const S = { ctl: null, dat: null, buf: '', id: 0, wait: new Map(), busy: false, full: true, sent: 0, ok: 0, fail: 0, drop: 0, skip: 0, err: '', mode: MODE, win: null };
  const ctl = c => new Promise(ok => { if (!S.ctl || S.ctl.destroyed) return ok({ ok: false, error: 'Kern nicht verbunden' }); const id = ++S.id; const t = setTimeout(() => { S.wait.delete(id); ok({ ok: false, error: 'Zeitüberschreitung' }); }, 600);
    S.wait.set(id, { ok, t }); S.ctl.write(JSON.stringify(Object.assign({}, c, { id })) + '\n'); });
  const connect = (name, tries) => new Promise((ok, no) => { const go = n => { const s = net.connect('\\\\.\\pipe\\' + name); s.once('connect', () => ok(s)); s.once('error', () => { if (n <= 0) return no(new Error('Pipe ' + name)); setTimeout(() => go(n - 1), 200); }); }; go(tries); });
  const send = (x, y, w, h, px) => { const s = S.dat; if (!s || s.destroyed) return false; if (s.writableLength > 48 * 1048576) { S.skip++; S.full = true; return false; }
    const hd = Buffer.alloc(32); hd.write('FZG1', 0, 'ascii'); [x, y, w, h, W, H, 0].forEach((v, i) => hd.writeInt32LE(v | 0, 4 + i * 4)); s.write(hd); if (px && px.length) s.write(px); S.sent++; return true; };

  app.whenReady().then(async () => {
    try { S.ctl = await connect(PIPE + '-gfxctl', 50); } catch (e) { out('gfxerr', 'Grafik-Steuerkanal der Maschine nicht erreichbar'); app.exit(3); return; }
    S.ctl.setEncoding('utf8'); S.ctl.on('data', d => { S.buf += d; let i; while ((i = S.buf.indexOf('\n')) >= 0) { const l = S.buf.slice(0, i); S.buf = S.buf.slice(i + 1); let o; try { o = JSON.parse(l); } catch (e) { continue; } const w = S.wait.get(o.id); if (w) { S.wait.delete(o.id); clearTimeout(w.t); w.ok(o); } } });
    S.ctl.on('close', () => { out('gfxerr', 'Maschine getrennt – Grafik-Prozess endet'); app.exit(0); }); S.ctl.on('error', () => {});
    const g = await ctl({ c: 'gfx', on: true, clear: 1 }); if (!g || !g.ok || !g.pipe) { out('gfxerr', (g && g.error) || 'Grafik-Ebene nicht verfügbar'); app.exit(4); return; }
    try { S.dat = await connect(String(g.pipe).replace(/^\\\\\.\\pipe\\/, ''), 20); S.dat.on('error', () => {}); } catch (e) { if (MODE === 'cpu') { out('gfxerr', 'Grafik-Pipe nicht erreichbar'); app.exit(5); return; } }
    const w = new BrowserWindow({ show: false, width: W, height: H, useContentSize: true, frame: false, transparent: true, backgroundColor: '#00000000',
      webPreferences: { offscreen: MODE === 'gpu' ? { useSharedTexture: true } : true, backgroundThrottling: false, contextIsolation: true, sandbox: true } });
    S.win = w; w.webContents.setFrameRate(FPS); w.webContents.setAudioMuted(true);
    w.webContents.on('paint', (e, dirty, image) => { try {
      const tex = e && e.texture;
      if (tex) {   // GPU-Weg: Handle an die Maschine (sie übernimmt ihn aus diesem Prozess), danach sofort zurückgeben
        if (S.busy) { S.drop++; try { tex.release(); } catch (x) {} return; }
        const inf = tex.textureInfo || {}; let hd = 0; try { const hb = (inf.handle && inf.handle.ntHandle) || inf.sharedTextureHandle;   // Electron 45: handle.ntHandle, alt: sharedTextureHandle
 hd = Buffer.isBuffer(hb) ? Number(hb.length >= 8 ? hb.readBigUInt64LE(0) : hb.readUInt32LE(0)) : Number(hb || 0); } catch (x) {}
        const vr = inf.visibleRect || inf.contentRect || { x: 0, y: 0, width: (inf.codedSize || {}).width || W, height: (inf.codedSize || {}).height || H };
        S.busy = true; ctl({ c: 'gfxtex', hd, pid: process.pid, x: vr.x | 0, y: vr.y | 0, cw: vr.width | 0, ch: vr.height | 0 }).then(r => { try { tex.release(); } catch (x) {} S.busy = false;
          if (r && r.ok) { S.ok++; return; } S.fail++; if (r && r.fallback && !S.err) { S.err = 'Grafik über die Grafikkarte klappt hier nicht (' + (r.error || '?') + '). Einstellungen → Grafikkarte: gleiche Karte für alles wählen oder „Kompatibel (über Prozessor)“.'; out('gfxerr', S.err); } });
        return; }
      let img = image; const sz = img.getSize(); if (sz.width !== W || sz.height !== H) { img = img.resize({ width: W, height: H, quality: 'good' }); S.full = true; }
      let d = S.full ? { x: 0, y: 0, width: W, height: H } : { x: dirty.x, y: dirty.y, width: dirty.width, height: dirty.height }; if (d.width * d.height > W * H * 0.6) d = { x: 0, y: 0, width: W, height: H };
      const part = d.width === W && d.height === H ? img : img.crop(d); const px = part.toBitmap(); if (px.length !== d.width * d.height * 4) { S.full = true; return; }
      if (send(d.x, d.y, d.width, d.height, px)) S.full = false; } catch (err) { out('gfxerr', err.message); } });
    w.webContents.on('render-process-gone', () => { out('gfxerr', 'Grafik-Seite abgestürzt – lade neu'); setTimeout(() => { if (!w.isDestroyed()) w.webContents.reload(); }, 500); });
    w.webContents.on('did-fail-load', (e, code, desc) => { out('gfxerr', 'Seite lädt nicht: ' + desc); setTimeout(() => { if (!w.isDestroyed()) w.loadURL(URL_).catch(() => {}); }, 2000); });
    w.webContents.setWindowOpenHandler(() => ({ action: 'deny' }));
    w.webContents.on('console-message', (e, l0, m0) => { const m = String(e && e.message != null ? e.message : m0 || ''); if (/^FZ-/.test(m)) { try { process.stdout.write(new Date().toISOString() + ' ' + m.slice(0, 300) + '\n'); } catch (x) {} } });   // Diagnosezeilen der Grafik-Seite ins Protokoll grafik-prozess.log
    w.loadURL(URL_).catch(() => {}); out('gfxmode', MODE); out('gfxsize', W + 'x' + H);
    /* Vorschau-Grafik für den Multiview (Runde 7): zweite Seite (#out=….em.pvw) zeigt, wie das Programm nach TAKE aussähe.
       Nur über die Grafikkarte, mit 25 Bildern/s; die Maschine legt sie ausschließlich über die PVW-Kacheln. */
    if (MODE === 'gpu' && /#out=[a-z0-9]{16,40}\.em$/.test(URL_)) {
      const P = { busy: false, ok: 0, fail: 0, drop: 0, err: '' };
      const pv = new BrowserWindow({ show: false, width: W, height: H, useContentSize: true, frame: false, transparent: true, backgroundColor: '#00000000',
        webPreferences: { offscreen: { useSharedTexture: true }, backgroundThrottling: false, contextIsolation: true, sandbox: true } });
      pv.webContents.setFrameRate(25); pv.webContents.setAudioMuted(true); pv.webContents.setWindowOpenHandler(() => ({ action: 'deny' }));
      pv.webContents.on('paint', (e) => { const tex = e && e.texture; if (!tex) return; if (P.busy) { P.drop++; try { tex.release(); } catch (x) {} return; }
        const inf = tex.textureInfo || {}; let hd = 0; try { const hb = (inf.handle && inf.handle.ntHandle) || inf.sharedTextureHandle; hd = Buffer.isBuffer(hb) ? Number(hb.length >= 8 ? hb.readBigUInt64LE(0) : hb.readUInt32LE(0)) : Number(hb || 0); } catch (x) {}
        const vr = inf.visibleRect || inf.contentRect || { x: 0, y: 0, width: (inf.codedSize || {}).width || W, height: (inf.codedSize || {}).height || H };
        P.busy = true; ctl({ c: 'gfxtex', layer: 1, hd, pid: process.pid, x: vr.x | 0, y: vr.y | 0, cw: vr.width | 0, ch: vr.height | 0 }).then(r => { try { tex.release(); } catch (x) {} P.busy = false;
          if (r && r.ok) { P.ok++; return; } P.fail++; if (!P.err) { P.err = (r && r.error) || '?'; out('gfxerr', 'Vorschau-Grafik (Multiview): ' + P.err); } }); });
      pv.webContents.on('render-process-gone', () => { setTimeout(() => { if (!pv.isDestroyed()) pv.webContents.reload(); }, 800); });
      pv.webContents.on('did-fail-load', () => { setTimeout(() => { if (!pv.isDestroyed()) pv.loadURL(URL_ + '.pvw').catch(() => {}); }, 2000); });
      pv.loadURL(URL_ + '.pvw').catch(() => {}); out('gfxpvw', 'an');
      setInterval(() => { out('gfxpvwok', P.ok); out('gfxpvwfail', P.fail); }, 5000); }
    setInterval(() => { out('gfxsent', S.sent); out('gfxok', S.ok); out('gfxfail', S.fail); out('gfxdrop', S.drop); out('gfxskip', S.skip); out('gfxmem', Math.round(process.memoryUsage().rss / 1048576)); }, 2000);
  });
  app.on('window-all-closed', () => {});
};
