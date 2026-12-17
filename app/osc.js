/* OSC-Empfang (UDP) für die Regie: QLab, TouchOSC, Companion „Generic OSC“.
   Nur Absender aus dem eigenen Netz (wie PTZ). Adressen beginnen mit /flitzi/… – die Seite setzt sie in Regie-Befehle um. */
const dgram = require('dgram');
const PTZ = require('./ptz');
let sock = null, port = 0; const subs = new Set(); let last = null;

function str(b, o) { let e = o; while (e < b.length && b[e] !== 0) e++; const s = b.toString('utf8', o, e); return [s, (e + 4) & ~3]; }
function parse(b, out) {
  if (b.length >= 8 && b.toString('ascii', 0, 7) === '#bundle') { let o = 16; while (o + 4 <= b.length) { const n = b.readInt32BE(o); o += 4; if (n <= 0 || o + n > b.length) break; parse(b.subarray(o, o + n), out); o += n; } return out; }
  let [addr, o] = str(b, 0); if (!addr.startsWith('/')) return out; let tags = ',';
  if (o < b.length && b[o] === 44) [tags, o] = str(b, o);
  const args = [];
  for (const t of tags.slice(1)) {
    if (t === 'i') { args.push(b.readInt32BE(o)); o += 4; } else if (t === 'f') { args.push(Math.round(b.readFloatBE(o) * 1e4) / 1e4); o += 4; }
    else if (t === 's') { let s; [s, o] = str(b, o); args.push(s.slice(0, 300)); } else if (t === 'd') { args.push(b.readDoubleBE(o)); o += 8; } else if (t === 'h') { args.push(Number(b.readBigInt64BE(o))); o += 8; }
    else if (t === 'T') args.push(1); else if (t === 'F') args.push(0); else if (t === 'b') { const n = b.readInt32BE(o); o += 4 + ((n + 3) & ~3); } else break;
  }
  out.push({ addr: addr.slice(0, 80), args: args.slice(0, 6) }); return out;
}
function stop() { if (sock) { try { sock.close(); } catch (e) {} } sock = null; port = 0; }
function cfg(o) {
  return new Promise(ok => {
    const want = !!(o && o.on), p = Math.max(1024, Math.min(65535, +(o && o.port) || 9050));
    if (!want) { stop(); return ok({ ok: true, on: false }); }
    if (sock && port === p) return ok({ ok: true, on: true, port, ips: PTZ.nets().map(n => n.ip) });
    stop(); const s = dgram.createSocket({ type: 'udp4', reuseAddr: true });
    s.on('message', (b, r) => { if (!PTZ.lanOk(r.address)) return; let L = []; try { L = parse(b, []); } catch (e) { return; }
      for (const m of L) { if (!/^\/flitzi(\/|$)/i.test(m.addr)) continue; last = { at: Date.now(), from: r.address, addr: m.addr }; for (const f of subs) { try { f(m); } catch (e) {} } } });
    s.once('error', e => { stop(); ok({ ok: false, error: e.code === 'EADDRINUSE' ? 'Port ' + p + ' ist schon belegt' : String(e.message || e) }); });
    s.bind(p, () => { sock = s; port = p; ok({ ok: true, on: true, port, ips: PTZ.nets().map(n => n.ip) }); });
  });
}
function on(cb) { subs.add(cb); return () => subs.delete(cb); }
module.exports = { cfg, on, stop, parse, last: () => last };
