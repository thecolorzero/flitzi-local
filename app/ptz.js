/* PTZ-Kameras (Canon CR-N, Sony, PTZOptics …): nur der Netzwerk-Teil.
   Die Befehle selbst (VISCA) baut die Flitzi-Seite – so lassen sich Steuerung und Tracking
   verbessern, ohne dass die App neu installiert werden muss.
   Sicherheit: nur Adressen im eigenen Netz (privat / link-local), keine Verbindungen ins Internet. */
const dgram = require('dgram');
const net = require('net');

const S = new Map(); let nid = 0;
function lanOk(host) {
  if (!net.isIPv4(host)) return false;
  const [a, b] = host.split('.').map(Number);
  return a === 10 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168) || (a === 169 && b === 254) || a === 127;
}
function open(host, port) {
  host = String(host || '').trim(); port = +port || 52381;
  if (!lanOk(host)) throw new Error('Nur Kameras im eigenen Netz (z. B. 192.168.x.x)');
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
module.exports = { open, send, onMsg, close, closeAll, lanOk };
