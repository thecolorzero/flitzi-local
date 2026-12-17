/* PTZ-Kameras (Canon CR-N, Sony, PTZOptics …): nur der Netzwerk-Teil.
   Die Befehle selbst (VISCA) baut die Flitzi-Seite – so lassen sich Steuerung und Tracking
   verbessern, ohne dass die App neu installiert werden muss.
   Sicherheit: nur Adressen im eigenen Netz (privat / link-local), keine Verbindungen ins Internet. */
const dgram = require('dgram');
const net = require('net');

const S = new Map(); let nid = 0;
const os = require('os');
const ip2n = ip => ip.split('.').reduce((a, x) => (a * 256) + (+x), 0);
/* Netzwerkkarten dieses Rechners (für den Hinweis „Kamera im selben Bereich?“) */
function nets() {
  const o = [];
  for (const [name, L] of Object.entries(os.networkInterfaces())) for (const a of L || []) if (a.family === 'IPv4' || a.family === 4) if (!a.internal) o.push({ name, ip: a.address, mask: a.netmask });
  return o;
}
/* Erlaubt: private Bereiche und jeder eigene Adresskreis, in dem eine Netzwerkkarte dieses Rechners hängt (z. B. 2.x.x.x im Broadcast-Netz) */
function lanOk(host) {
  if (!net.isIPv4(host)) return false;
  const [a, b] = host.split('.').map(Number);
  if (a === 10 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168) || (a === 169 && b === 254) || a === 127) return true;
  const h = ip2n(host);
  return nets().some(n => { const m = ip2n(n.mask); return ((ip2n(n.ip) & m) >>> 0) === ((h & m) >>> 0); });
}
function open(host, port) {
  host = String(host || '').trim(); port = +port || 52381;
  if (!lanOk(host)) throw new Error('Diese Adresse liegt in keinem Netz dieses Rechners – Netzwerkkarte und Kamera müssen im selben Adressbereich sein');
  if (port < 1 || port > 65535) throw new Error('Port ungültig');
  const id = ++nid, sock = dgram.createSocket('udp4'), cbs = new Set();
  sock.on('message', (m, r) => { if (r.address !== host) return; const u = new Uint8Array(m); for (const cb of cbs) try { cb(u); } catch (e) {} });
  sock.on('error', () => {});
  sock.bind(0);
  S.set(id, { sock, host, port, cbs });
  return id;
}
function send(id, bytes) {
  const s = S.get(id); if (!s) return false;
  const b = Buffer.from(Uint8Array.from(bytes || []));
  if (!b.length || b.length > 64) return false;
  s.sock.send(b, s.port, s.host);
  return true;
}
function onMsg(id, cb) { const s = S.get(id); if (!s) return () => {}; s.cbs.add(cb); return () => s.cbs.delete(cb); }
function close(id) { const s = S.get(id); if (!s) return; S.delete(id); try { s.sock.close(); } catch (e) {} }
function closeAll() { for (const id of [...S.keys()]) close(id); }
module.exports = { open, send, onMsg, close, closeAll, lanOk, nets };
