/* Spracherkennung auf der Grafikkarte (Architektur B): whisper.cpp (CUDA) als eigener Dienst unter dem Kern.
   Ton kommt aus der Erkennungs-Pipe der Maschine, das Zerlegen in Sätze passiert hier im Hauptprozess,
   die Regie bekommt nur noch fertigen Text. Kein Modell, kein Ton und keine Rechenlast mehr im Regie-Fenster.
   Einrichtung einmalig auf Knopfdruck (Programm von GitHub, Modell von Hugging Face, zusammen ca. 1 GB). */
const path = require('path'), fs = require('fs'), http = require('http'), https = require('https');
const ZIP_URL = 'https://github.com/ggml-org/whisper.cpp/releases/download/v1.7.6/whisper-cublas-12.4.0-bin-x64.zip';
const MODEL_URL = 'https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo-q5_0.bin', MODEL_MIN = 400 * 1048576;
const PORT = 8178;
module.exports = function (ctx) {   // ctx: { app, log, svcStart, svcStop, winq, gpu: () => GPU }
  const { app, log } = ctx; const dir = () => path.join(app.getPath('userData'), 'sprache');
  const G = { state: 'none', pct: 0, err: '', exe: '', model: '', run: null, buf: [], len: 0, busy: false, t: null, lvl: 0 };
  const findExe = d => { try { for (const f of fs.readdirSync(d, { withFileTypes: true })) { const p = path.join(d, f.name); if (f.isDirectory()) { const r = findExe(p); if (r) return r; } else if (/^(whisper-server|server)\.exe$/i.test(f.name)) return p; } } catch (e) {} return ''; };
  function check() { const d = dir(); G.exe = findExe(path.join(d, 'bin')); G.model = path.join(d, 'ggml-large-v3-turbo-q5_0.bin');
    let ok = false; try { ok = !!G.exe && fs.statSync(G.model).size > MODEL_MIN; } catch (e) {} if (ok && G.state !== 'running') G.state = 'ready'; return ok; }
  function get(url, file, onPct, n) { return new Promise((ok, no) => { https.get(url, { headers: { 'User-Agent': 'Flitzi-Local' } }, res => {
      if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location && (n || 0) < 8) { res.resume(); return get(new URL(res.headers.location, url).toString(), file, onPct, (n || 0) + 1).then(ok, no); }
      if (res.statusCode !== 200) { res.resume(); return no(new Error('Download ' + res.statusCode)); }
      const tot = +res.headers['content-length'] || 0; let got = 0; const f = fs.createWriteStream(file + '.part');
      res.on('data', d => { got += d.length; if (tot) onPct(got / tot); }); res.pipe(f); f.on('finish', () => f.close(() => { try { fs.renameSync(file + '.part', file); ok(); } catch (e) { no(e); } })); f.on('error', no); }).on('error', no); }); }
  async function install() {
    if (G.state === 'loading') return status(); const gpu = ctx.gpu() || {};
    if (gpu.vendor && gpu.vendor !== 'NVIDIA') { G.state = 'error'; G.err = 'Braucht eine NVIDIA-Grafikkarte. Die Erkennung läuft weiter wie bisher.'; return status(); }
    G.state = 'loading'; G.pct = 0; G.err = ''; const d = dir(); fs.mkdirSync(d, { recursive: true });
    (async () => { try {
      if (!findExe(path.join(d, 'bin'))) { const zip = path.join(d, 'whisper.zip'); log('Spracherkennung: lade Programm …'); await get(ZIP_URL, zip, p => { G.pct = Math.round(p * 25); });
        await new Promise((ok, no) => require('child_process').execFile('powershell', ['-NoProfile', '-Command', `Expand-Archive -LiteralPath '${zip}' -DestinationPath '${path.join(d, 'bin')}' -Force`], { windowsHide: true }, e => e ? no(e) : ok()));
        try { fs.rmSync(zip, { force: true }); } catch (e) {} }
      const m = path.join(d, 'ggml-large-v3-turbo-q5_0.bin'); let have = 0; try { have = fs.statSync(m).size; } catch (e) {}
      if (have < MODEL_MIN) { log('Spracherkennung: lade Modell …'); await get(MODEL_URL, m, p => { G.pct = 25 + Math.round(p * 75); }); }
      if (!check()) throw new Error('Dateien unvollständig'); G.pct = 100; log('Spracherkennung auf der Grafikkarte eingerichtet'); await up();
    } catch (e) { G.state = 'error'; G.err = 'Einrichten ging nicht: ' + e.message; log('Spracherkennung: ' + G.err); } })();
    return status(); }
  async function up() { if (!check()) return false; if (G.state === 'running') return true;
    const r = await ctx.svcStart('sprache', { exe: G.exe, cwd: path.dirname(G.exe), cmd: ctx.winq(['-m', G.model, '--host', '127.0.0.1', '--port', String(PORT), '-t', '4']), restart: 1, prio: -1, log: path.join(app.getPath('userData'), 'sprache.log') });
    if (!r || !r.ok) { G.err = (r && r.error) || 'Dienst startet nicht'; return false; }
    for (let i = 0; i < 60; i++) { if (await ping()) { G.state = 'running'; return true; } await new Promise(q => setTimeout(q, 500)); }
    G.err = 'Spracherkennung antwortet nicht'; return false; }
  function ping() { return new Promise(r => { const q = http.get({ host: '127.0.0.1', port: PORT, path: '/' }, res => { res.resume(); r(true); }); q.on('error', () => r(false)); q.setTimeout(1000, () => { q.destroy(); r(false); }); }); }
  function wav16(f32) { const n = f32.length, b = Buffer.alloc(44 + n * 2); b.write('RIFF', 0); b.writeUInt32LE(36 + n * 2, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(1, 22); b.writeUInt32LE(16000, 24); b.writeUInt32LE(32000, 28); b.writeUInt16LE(2, 32); b.writeUInt16LE(16, 34); b.write('data', 36); b.writeUInt32LE(n * 2, 40);
    for (let i = 0; i < n; i++) b.writeInt16LE(Math.max(-32768, Math.min(32767, Math.round(f32[i] * 32767))), 44 + i * 2); return b; }
  function infer(f32, lang) { return new Promise(ok => { const bd = '----fz' + Date.now().toString(36), parts = [];
    const field = (k, v) => parts.push(Buffer.from(`--${bd}\r\nContent-Disposition: form-data; name="${k}"\r\n\r\n${v}\r\n`));
    parts.push(Buffer.from(`--${bd}\r\nContent-Disposition: form-data; name="file"; filename="a.wav"\r\nContent-Type: audio/wav\r\n\r\n`)); parts.push(wav16(f32)); parts.push(Buffer.from('\r\n'));
    field('response_format', 'verbose_json'); field('temperature', '0'); if (lang && lang !== 'auto') field('language', lang); parts.push(Buffer.from(`--${bd}--\r\n`)); const body = Buffer.concat(parts);
    const q = http.request({ host: '127.0.0.1', port: PORT, path: '/inference', method: 'POST', headers: { 'Content-Type': 'multipart/form-data; boundary=' + bd, 'Content-Length': body.length } }, res => { let t = ''; res.on('data', d => t += d); res.on('end', () => { try { const j = JSON.parse(t); const segs = Array.isArray(j.segments) ? j.segments.map(g => ({ s: +(g.start != null ? g.start : (g.t0 != null ? g.t0 / 100 : NaN)), e: +(g.end != null ? g.end : (g.t1 != null ? g.t1 / 100 : NaN)), t: String(g.text || '').trim() })).filter(g => g.t && isFinite(g.e)) : null; ok({ text: String(j.text || '').trim(), segs }); } catch (e) { ok({ text: '', segs: null }); } }); });
    q.on('error', () => ok({ text: '', segs: null })); q.setTimeout(15000, () => { q.destroy(); ok({ text: '', segs: null }); }); q.end(body); }); }
  /* gleiche Satz-Logik wie bisher in der Regie: alle 1,8 s Zwischenstand, nach Pause oder 10 s festschreiben */
  function feed(m) { if (!G.run) return; G.buf.push(m); G.len += m.length; let q = 0; for (let i = 0; i < m.length; i += 4) q = Math.max(q, Math.abs(m[i])); G.lvl = Math.max(q, G.lvl * 0.85); }
  const rms = (x, a, b) => { let q = 0; a = Math.max(0, a); for (let i = a; i < b; i++) q += x[i] * x[i]; return Math.sqrt(q / Math.max(1, b - a)); };
  /* Live-Erkennung nach Stand der Technik (S2, freigegeben 11:50):
     - Stille-Schwelle vor dem Modell: ohne Sprache wird nicht erkannt (spart GPU, keine erfundenen Sätze).
     - LocalAgreement: ein Satzstück, das zwei Erkennungen nacheinander gleich liefern und das nicht ganz am Ende liegt, ist fest.
       Es geht sofort als fertiger Text raus, sein Ton wird aus dem Puffer geschnitten – fester Text springt nicht mehr um, lange Sätze werden nicht bei 10 s abgeschnitten.
     - Liefert der Server keine Zeitstempel, gilt die alte Satz-Logik (Pause oder 10 s). */
  const norm = t => String(t || '').toLowerCase().replace(/[^\p{L}\p{N}]+/gu, ' ').trim();
  async function tick() { const R = 48000; if (!G.run || G.busy || G.len < R * 0.8) return; G.busy = true; const wc = G.run.wc;
    const send = (text, fin) => { if (text && !/^\[.*\]$/.test(text) && wc && !wc.isDestroyed()) wc.send('fz-asrtext', { text, fin }); };
    try { const all = new Float32Array(G.len); let p = 0; for (const b of G.buf) { all.set(b, p); p += b.length; }
      const tail = rms(all, all.length - Math.round(R * 0.6), all.length), loud = rms(all, 0, all.length); if (loud < 0.004) { G.buf = []; G.len = 0; G.prev = null; G.busy = false; return; }
      const dur = all.length / R, pause = tail < 0.006 && G.len > R * 1.2; const k = 3, o = new Float32Array(Math.floor(all.length / k)); for (let i = 0; i < o.length; i++) o[i] = all[i * k];
      const res = await infer(o, G.run.lang); const txt = res.text, segs = res.segs;
      if (!segs || !segs.length) {   // alter Weg
        const fin = pause || G.len > 10 * R; if (fin) { G.buf = []; G.len = 0; G.prev = null; } send(txt, fin); G.busy = false; return; }
      if (pause || dur > 28) { send(segs.map(g => g.t).join(' '), true); G.buf = []; G.len = 0; G.prev = null; G.busy = false; return; }   // Pause: alles fest
      let n = 0; const prev = G.prev || []; while (n < segs.length && n < prev.length && norm(segs[n].t) === norm(prev[n].t) && segs[n].e < dur - 1.0) n++;
      if (n > 0) { const cut = Math.min(all.length, Math.round(segs[n - 1].e * R)); send(segs.slice(0, n).map(g => g.t).join(' '), true);
        const rest = all.subarray(cut); G.buf = rest.length ? [new Float32Array(rest)] : []; G.len = rest.length; G.prev = segs.slice(n).map(g => ({ s: g.s - segs[n - 1].e, e: g.e - segs[n - 1].e, t: g.t }));
        const open = segs.slice(n).map(g => g.t).join(' '); if (open) send(open, false); }
      else { G.prev = segs; send(segs.map(g => g.t).join(' '), false); }
    } catch (e) {} G.busy = false; }
  function start(wc, o) { if (G.state !== 'running') return { ok: false, error: G.err || 'nicht eingerichtet' }; G.run = { wc, lang: String((o && o.lang) || 'de'), src: o && o.src != null ? o.src | 0 : -1 }; G.buf = []; G.len = 0; G.prev = null;
    clearInterval(G.t); G.t = setInterval(() => tick().catch(() => {}), 1800); wc.once('destroyed', () => { if (G.run && G.run.wc === wc) stop(); }); return { ok: true }; }
  function stop() { G.run = null; clearInterval(G.t); G.t = null; G.buf = []; G.len = 0; }
  function status() { check(); return { ok: true, state: G.state, pct: G.pct, err: G.err, on: !!G.run, lvl: G.lvl, nvidia: (ctx.gpu() || {}).vendor === 'NVIDIA' }; }
  return { install, up, start, stop, status, feed, src: () => (G.run ? G.run.src : null), active: () => !!G.run };
};
