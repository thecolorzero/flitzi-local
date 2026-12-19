// Show-Profil auf dem Build-Rechner: Status lesen, einschalten, prüfen, ausschalten – danach muss alles wie vorher sein.
// Windows Update wird hier nicht pausiert (bräuchte eine UAC-Freigabe).
const os = require('os'); const path = require('path');
let fails = 0; const ok = (c, m) => { console.log((c ? 'OK   ' : 'FEHLER ') + m); if (!c) fails++; };
(async () => {
  const P = require('../showprof').create({ userData: os.tmpdir(), enginePid: () => process.pid, blocker: null });
  const a = await P.status(); console.log('vorher', JSON.stringify(a.items.map(i => [i.k, i.ok, i.now])));
  ok(a.ok && a.items.length === 6, 'Status lesbar (6 Punkte)');
  const b = await P.on({ updates: false }); console.log('an', JSON.stringify(b.items.map(i => [i.k, i.ok, i.now])));
  const g = k => b.items.find(i => i.k === k);
  ok(g('power').ok, 'Energie: Höchstleistung aktiv (' + g('power').now + ')'); ok(g('ss').ok, 'Bildschirmschoner aus'); ok(g('toast').ok, 'Benachrichtigungen aus'); ok(g('prio').ok, 'hohe Priorität gesetzt');
  const c = await P.off(); console.log('aus', JSON.stringify(c.items.map(i => [i.k, i.ok, i.now])));
  const same = k => (a.items.find(i => i.k === k) || {}).now === (c.items.find(i => i.k === k) || {}).now;
  ok(same('power'), 'Energieplan wie vorher'); ok(same('ss'), 'Bildschirmschoner wie vorher'); ok(same('toast'), 'Benachrichtigungen wie vorher'); ok(same('prio'), 'Priorität wie vorher');
  ok(!c.on, 'Profil aus');
  console.log(fails ? fails + ' Fehler' : 'Show-Profil-Test OK'); process.exit(fails ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
