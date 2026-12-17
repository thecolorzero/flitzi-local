/* App-Test unter Linux mit Ersatz-DeckLink: node test/run.js (braucht xvfb, laufenden Flitzi-Server als Vorlage) */
const { _electron: electron } = require(process.env.PW || 'playwright');
const path = require('path');
(async () => {
  const app = await electron.launch({ executablePath: process.env.ELECTRON, args: [path.join(__dirname, '..'), '--no-sandbox'], env: Object.assign({}, process.env, { FLITZI_USERDATA: require('fs').mkdtempSync(require('os').tmpdir() + '/fzapp-'), FLITZI_TEST: '1', FLITZI_DECKLINK_MOCK: path.join(__dirname, 'mock-macadam.js') }) });
  const errs = []; let w = null;
  for (let i = 0; i < 60 && !w; i++) { for (const p of app.windows()) if (p.url().includes('localhost')) w = p; if (!w) await new Promise(r => setTimeout(r, 500)); }
  if (!w) { console.log('kein Hauptfenster', app.windows().map(p => p.url())); await app.close(); process.exit(1); }
  w.on('pageerror', e => errs.push(String(e).slice(0, 300))); w.on('console', m => { if (m.type() === 'error') errs.push('console: ' + m.text().slice(0, 200)); }); w.on('requestfailed', r => errs.push('failed ' + r.url().slice(0, 120)));
  const L = process.env.LAB || '/home/claude/lab/';
  const R = [['**/three.min.js', L + 'three.min.js'], ['**/qrcode.js', L + 'node_modules/qrcode-generator/qrcode.js'], ['**/opentype.min.js', L + 'node_modules/opentype.js/dist/opentype.min.js'], ['**/jszip.min.js', L + 'node_modules/jszip/dist/jszip.min.js']];
  for (const [pat, f] of R) await w.context().route(pat, r => r.fulfill({ path: f, contentType: 'text/javascript' }));
  await w.reload(); await w.waitForTimeout(1500);
  try { await w.waitForFunction(() => !!document.querySelector('.rg'), null, { timeout: 30000 }); } catch (e) { await w.screenshot({ path: '/tmp/app_fail.png' }); console.log('URL', w.url(), await w.evaluate(() => [typeof FZREGIE, !!window.fzApp, document.title, [...document.scripts].map(x=>x.src).filter(Boolean).slice(0,8)]), errs.slice(0,8)); throw e; }
  console.log('Regie offen:', true);
  const sk = w.locator('button:has-text("Überspringen")'); if (await sk.count()) { await sk.first().click(); await w.waitForTimeout(400); }
  const devs = await w.evaluate(async () => (await navigator.mediaDevices.enumerateDevices()).filter(d => /decklink/.test(d.deviceId)).map(d => d.kind + ':' + d.label));
  console.log('Geräte:', devs);
  await w.evaluate(() => { const b = document.querySelector('.rg-mode [data-v=live]'); b && b.click(); });
  await w.click('.rg [data-a=m-in]'); await w.waitForTimeout(9000);
  const cards = await w.evaluate(() => [...document.querySelectorAll('.inp-c')].map(c => [c.querySelector('b').textContent, c.querySelector('.inp-f').textContent]));
  console.log('Inputs:', cards);
  await w.screenshot({ path: '/tmp/app_inputs.png' });
  /* Eingang 1 als Quelle */
  await w.evaluate(() => { const c = [...document.querySelectorAll('.inp-c')].find(x => /Quad 2 \(1\)/.test(x.querySelector('b').textContent)); c.querySelector('[data-i=add]').click(); });
  await w.waitForTimeout(3000);
  await w.evaluate(() => document.querySelector('.inp [data-x]') && document.querySelector('.inp [data-x]').click());
  const cam = await w.evaluate(() => FZREGIE._all().find(x => x[1] === 'cam'));
  console.log('Quelle:', cam, await w.evaluate(id => FZREGIE._it(id), cam[0]).then(x => ({ dev: x.dev, adev: x.adev, audio: x.audio })));
  await w.evaluate(id => { const t = document.querySelector('.rg-list [data-id="' + id + '"]'); t && t.click(); }, cam[0]); await w.waitForTimeout(400);
  await w.evaluate(() => document.querySelector('.rg [data-a=take]').click()); await w.waitForTimeout(2500);
  const px = await w.evaluate(() => { const pg = document.getElementById('rgPgm'); const c = document.createElement('canvas'); c.width = 16; c.height = 9; const x = c.getContext('2d'); x.drawImage(pg, 0, 0, 16, 9); const d = x.getImageData(0, 4, 16, 1).data; const o = []; for (let i = 0; i < 16; i += 2) o.push([d[i * 4], d[i * 4 + 1], d[i * 4 + 2]].join('/')); return o; });
  console.log('Programm-Pixel (Farbbalken erwartet):', px, 'vel', await w.evaluate(id => FZREGIE._vel(id), cam[0]));
  const aud = await w.evaluate(async id => { const s = await navigator.mediaDevices.getUserMedia({ audio: { deviceId: { exact: 'decklink-a:0' } } }); const ac = new AudioContext(); const an = ac.createAnalyser(); ac.createMediaStreamSource(s).connect(an); await new Promise(r => setTimeout(r, 800)); const a = new Float32Array(an.fftSize); an.getFloatTimeDomainData(a); s.getTracks().forEach(t => t.stop()); return Math.max(...a.map(Math.abs)).toFixed(3); });
  console.log('Ton-Pegel (≈0.24 erwartet):', aud);
  await w.screenshot({ path: '/tmp/app_take.png' });
  console.log('Fehler:', errs.filter(e => !/Failed to load resource|favicon|ERR_|net::/.test(e)));
  await app.close();
})().catch(e => { console.error(e); process.exit(1); });
