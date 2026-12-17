/* PTZ-Test mit Ersatz-Kamera (VISCA über IP auf 127.0.0.1:52381): node test/ptz.js – gleiche Umgebung wie run.js */
const { _electron: electron } = require(process.env.PW || 'playwright');
const path = require('path'), dgram = require('dgram');
const hex = b => [...b].map(x => x.toString(16).padStart(2, '0')).join(' ');
const got = [];
const cam = dgram.createSocket('udp4');
cam.on('message', (m, r) => {
  const pl = m.slice(8); got.push(hex(pl));
  const hdr = n => Buffer.from([0x01, 0x11, 0, n, m[4], m[5], m[6], m[7]]);
  const rep = p => cam.send(Buffer.concat([hdr(p.length), Buffer.from(p)]), r.port, r.address);
  if (m[0] === 0x02) return;
  if (m[1] === 0x10) { if (pl[3] === 0x12) rep([0x90, 0x50, 0, 1, 2, 3, 0x0f, 0x0e, 0x0d, 0x0c, 0xff]); else if (pl[3] === 0x47) rep([0x90, 0x50, 2, 0, 0, 0, 0xff]); return; }
  rep([0x90, 0x41, 0xff]); rep([0x90, 0x51, 0xff]);
});
cam.bind(52381, '127.0.0.1');
(async () => {
  const app = await electron.launch({ executablePath: process.env.ELECTRON, args: [path.join(__dirname, '..'), '--no-sandbox'], env: Object.assign({}, process.env, { FLITZI_USERDATA: require('fs').mkdtempSync(require('os').tmpdir() + '/fzapp-'), FLITZI_TEST: '1', FLITZI_DECKLINK_MOCK: path.join(__dirname, 'mock-macadam.js') }) });
  let w = null; for (let i = 0; i < 60 && !w; i++) { for (const p of app.windows()) if (p.url().includes('localhost')) w = p; if (!w) await new Promise(r => setTimeout(r, 500)); }
  const errs = []; w.on('pageerror', e => errs.push(String(e).slice(0, 300)));
  const L = process.env.LAB || '/home/claude/lab/';
  for (const [pat, f] of [['**/three.min.js', L + 'three.min.js'], ['**/qrcode.js', L + 'node_modules/qrcode-generator/qrcode.js'], ['**/opentype.min.js', L + 'node_modules/opentype.js/dist/opentype.min.js'], ['**/jszip.min.js', L + 'node_modules/jszip/dist/jszip.min.js']]) await w.context().route(pat, r => r.fulfill({ path: f, contentType: 'text/javascript' }));
  w.on('console', m => { if (m.type() === 'error') errs.push('c: ' + m.text().slice(0, 200)); }); await w.reload(); try { await w.waitForFunction(() => !!document.querySelector('.rg'), null, { timeout: 60000 }); } catch (e) { console.log('kein .rg', await w.evaluate(() => [typeof FZREGIE, document.readyState, typeof THREE]), errs); throw e; }
  const sk = w.locator('button:has-text("Überspringen")'); if (await sk.count()) { await sk.first().click(); await w.waitForTimeout(300); }
  console.log('Netz-Sperre (Internet-IP):', await w.evaluate(() => { try { fzApp.ptz.open('8.8.8.8', 52381); return 'offen!'; } catch (e) { return 'gesperrt: ' + e.message; } }));
  await w.click('.rg [data-a=m-ptz]'); await w.waitForTimeout(300);
  await w.click('.ptz [data-p=new]'); await w.fill('.ptz-set [data-k=ip]', '127.0.0.1'); await w.fill('.ptz-set [data-k=name]', 'Pult');
  console.log('Netz-Zeile:', await w.textContent('.ptz-net')); await w.click('.ptz-set [data-s=ok]'); await w.waitForTimeout(300); if (await w.locator('.ptz-set').count()) { console.log('Warnung kam (127.0.0.1 nicht im eth0-Netz)'); await w.click('.ptz-set [data-s=ok]'); } await w.waitForTimeout(1200);
  console.log('Status:', await w.textContent('.ptz-st span'));
  await w.screenshot({ path: '/tmp/ptz1.png' });
  const pad = await w.locator('.ptz-pad').boundingBox();
  await w.mouse.move(pad.x + pad.width / 2, pad.y + pad.height / 2); await w.mouse.down(); await w.mouse.move(pad.x + pad.width - 10, pad.y + 20, { steps: 5 }); await w.waitForTimeout(300);
  await w.screenshot({ path: '/tmp/ptz2.png' });
  await w.mouse.up(); await w.waitForTimeout(300);
  const zm = await w.locator('.ptz-zm').boundingBox();
  await w.mouse.move(zm.x + zm.width / 2, zm.y + zm.height / 2); await w.mouse.down(); await w.mouse.move(zm.x + zm.width / 2, zm.y + 5, { steps: 3 }); await w.waitForTimeout(200); await w.mouse.up(); await w.waitForTimeout(300);
  await w.click('.ptz [data-pre="2"]'); await w.waitForTimeout(150);
  await w.click('.ptz [data-p=store]'); await w.click('.ptz [data-pre="3"]'); await w.fill('.ptz-ask input', 'Totale'); await w.click('.ptz-ask [data-q=ok]'); await w.waitForTimeout(200);
  await w.focus('.ptz'); await w.keyboard.down('ArrowLeft'); await w.waitForTimeout(200); await w.keyboard.up('ArrowLeft'); await w.waitForTimeout(250);
  await w.keyboard.press('5'); await w.waitForTimeout(200);
  console.log('Presets:', await w.evaluate(() => [...document.querySelectorAll('.ptz-pg button')].slice(0, 4).map(b => b.textContent)));
  console.log('Pvw unverändert (Taste 5 ging an PTZ):', await w.evaluate(() => FZREGIE._ptz.cams().length));
  await w.screenshot({ path: '/tmp/ptz3.png' });
  console.log('Kamera bekam:\n ' + got.join('\n '));
  console.log('Fehler:', errs);
  await app.close(); cam.close();
})().catch(e => { console.error(e); process.exit(1); });
