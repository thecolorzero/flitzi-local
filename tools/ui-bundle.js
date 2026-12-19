// Feste Show-Version: lädt die Flitzi-Oberfläche (Kern) von der Website in einen Ordner, der der App beiliegt.
// Aufruf: node tools/ui-bundle.js <Quelle, z. B. https://flitzi.app> <Zielordner>
// Große Zusatz-Pakete (Sprachausgabe, Weihnachten, Hintergründe, Partikel …) bleiben weg – die holt der lokale Server bei Bedarf
// und legt sie in seinen Zwischenspeicher (und mit „Offline vorbereiten“ vorab).
const fs = require('fs'), path = require('path'), https = require('https'), http = require('http');
const BASE = String(process.argv[2] || 'https://flitzi.app').replace(/\/+$/, ''), OUT = path.resolve(process.argv[3] || 'ui');
const SKIP = new Set(['tts', 'xmas', 'cards', 'bg3d', 'particles', 'music', 'scenes', 'previews', 'invite', 'sedcard', 'vorlagen']);
const get = (u, n = 0) => new Promise((ok, no) => { (u.startsWith('http:') ? http : https).get(u, { headers: { 'user-agent': 'flitzi-local-build' } }, r => {
  if ([301, 302, 307, 308].includes(r.statusCode) && r.headers.location && n < 5) { r.resume(); return get(new URL(r.headers.location, u).href, n + 1).then(ok, no); }
  if (r.statusCode !== 200) { r.resume(); return no(new Error(r.statusCode + ' ' + u)); } const b = []; r.on('data', d => b.push(d)); r.on('end', () => ok(Buffer.concat(b))); }).on('error', no); });
(async () => {
  const list = JSON.parse((await get(BASE + '/box-files.json')).toString('utf8'));
  const files = (list.files || []).filter(([p]) => !SKIP.has(p.split('/')[0]) && !/^_|\.map$/.test(p));
  fs.rmSync(OUT, { recursive: true, force: true }); fs.mkdirSync(OUT, { recursive: true });
  let bytes = 0, i = 0, fails = [];
  const worker = async () => { while (i < files.length) { const [p, sz] = files[i++]; for (let t = 0; t < 3; t++) { try { const b = await get(BASE + '/' + p.split('/').map(encodeURIComponent).join('/'));
          const f = path.join(OUT, p); fs.mkdirSync(path.dirname(f), { recursive: true }); fs.writeFileSync(f, b); bytes += b.length; break; } catch (e) { if (t === 2) fails.push(p + ': ' + e.message); else await new Promise(r => setTimeout(r, 500)); } } } };
  await Promise.all(Array.from({ length: 12 }, worker));
  const must = ['index.html']; for (const m of must) if (!fs.existsSync(path.join(OUT, m))) fails.push('fehlt: ' + m);
  if (fails.length) { console.error('Fehler beim Laden der Oberfläche:\n' + fails.slice(0, 20).join('\n')); process.exit(1); }
  const idx = fs.readFileSync(path.join(OUT, 'index.html'), 'utf8'), app = (idx.match(/a\/app\.([0-9a-f]+)\.js/) || [])[1] || '';
  const ver = { quelle: BASE, stand: new Date().toISOString(), app, dateien: files.length, mb: Math.round(bytes / 1e5) / 10 };
  fs.writeFileSync(path.join(OUT, 'ui-version.json'), JSON.stringify(ver, null, 1));
  console.log('Oberfläche gebündelt:', JSON.stringify(ver));
})().catch(e => { console.error(e); process.exit(1); });
