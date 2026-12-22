// Windows-Show-Profil: Rechner für die Show vorbereiten und danach alles genau so zurückstellen, wie es war.
// Jeder Punkt wird nach dem Setzen zurückgelesen (Anzeige zeigt den echten Zustand, nicht den Wunsch).
// Nur Windows Update braucht Administratorrechte – dafür fragt Windows selbst nach (UAC), sonst wird nichts erhöht.
'use strict';
const { execFile } = require('child_process');
const fs = require('fs'); const path = require('path'); const os = require('os');

const HIGH = '8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c', ULT = 'e9a42b02-d5df-448d-aa00-03f14749eb61';
const UPD = 'HKLM\\SOFTWARE\\Microsoft\\WindowsUpdate\\UX\\Settings';
const TOAST = 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\PushNotifications';
const UPD_VALS = ['PauseUpdatesStartTime', 'PauseUpdatesExpiryTime', 'PauseFeatureUpdatesStartTime', 'PauseFeatureUpdatesEndTime', 'PauseQualityUpdatesStartTime', 'PauseQualityUpdatesEndTime'];

function run(file, args, ms) { return new Promise(res => { execFile(file, args, { windowsHide: true, timeout: ms || 15000 }, (e, out, err) => res({ ok: !e, out: String(out || ''), err: String(err || (e && e.message) || '') })); }); }
const ps = (cmd, ms) => run('powershell.exe', ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-Command', cmd], ms);
const SPI = "Add-Type -Namespace Fz -Name Spi -MemberDefinition '[DllImport(\"user32.dll\")] public static extern bool SystemParametersInfo(uint a, uint b, ref int c, uint d); [DllImport(\"user32.dll\", EntryPoint=\"SystemParametersInfo\")] public static extern bool Set(uint a, uint b, System.IntPtr c, uint d);';";

async function activeScheme() { const r = await run('powercfg', ['/getactivescheme']); const m = r.out.match(/([0-9a-f]{8}-[0-9a-f-]{27})\s*\((.*)\)/i); return m ? { id: m[1].toLowerCase(), name: m[2] } : null; }
async function schemes() { const r = await run('powercfg', ['/list']); return [...r.out.matchAll(/([0-9a-f]{8}-[0-9a-f-]{27})\s*\((.*?)\)/ig)].map(m => ({ id: m[1].toLowerCase(), name: m[2] })); }
async function screensaver() { const r = await ps(SPI + ' $v=0; [void][Fz.Spi]::SystemParametersInfo(16,0,[ref]$v,0); $v'); return r.ok ? /1/.test(r.out.trim()) : null; }
async function setScreensaver(on) { return (await ps(SPI + ` [void][Fz.Spi]::Set(17,${on ? 1 : 0},[System.IntPtr]::Zero,3)`)).ok; }   // SPI_SETSCREENSAVEACTIVE, SPIF_UPDATEINIFILE|SPIF_SENDCHANGE
async function regGet(key, val) { const r = await run('reg', ['query', key, '/v', val]); if (!r.ok) return null; const m = r.out.match(new RegExp(val + '\\s+REG_\\w+\\s+(.*)')); return m ? m[1].trim() : null; }
async function toastOn() { const v = await regGet(TOAST, 'ToastEnabled'); return v == null ? true : parseInt(v) !== 0; }
async function updPausedUntil() { const v = await regGet(UPD, 'PauseUpdatesExpiryTime'); return v || ''; }

// Windows Update braucht Administratorrechte. Die App startet sich dafür selbst einmal erhöht (Windows zeigt „Flitzi Local“ in der Abfrage,
// nicht PowerShell), schreibt nur die Pausen-Werte und beendet sich sofort wieder. Ergebnis wird danach aus der Registry zurückgelesen.
async function elevated(mode) {
  const exe = process.execPath.replace(/'/g, "''"), args = process.defaultApp ? `'${path.resolve(process.argv[1] || '.').replace(/'/g, "''")}','--fz-elev','${mode}'` : `'--fz-elev','${mode}'`;
  const r = await ps(`try { $p = Start-Process -FilePath '${exe}' -ArgumentList ${args} -Verb RunAs -Wait -PassThru -ErrorAction Stop; exit $p.ExitCode } catch { exit 1223 }`, 120000);
  return { ok: r.ok, declined: !r.ok };
}
// Läuft im erhöhten Zweitprozess (main.js ruft das vor allem anderen auf)
async function elevMain(mode) {
  const now = new Date(), end = new Date(now.getTime() + 7 * 86400000), iso = d => d.toISOString().replace(/\.\d+Z$/, 'Z'); let ok = true;
  for (const v of UPD_VALS) {
    const r = mode === 'on' ? await run('reg', ['add', UPD, '/v', v, '/t', 'REG_SZ', '/d', /Start/.test(v) ? iso(now) : iso(end), '/f']) : await run('reg', ['delete', UPD, '/v', v, '/f']);
    if (!r.ok && mode === 'on') ok = false; }
  return ok ? 0 : 2;
}

function create({ userData, enginePid, blocker }) {
  const SF = path.join(userData, 'showprofil.json'); let S = { on: false }; try { S = JSON.parse(fs.readFileSync(SF, 'utf8')); } catch (e) {}
  const save = () => { try { fs.writeFileSync(SF, JSON.stringify(S)); } catch (e) {} };
  let block = null;
  async function status() {
    const [sc, all, ss, to, up] = await Promise.all([activeScheme(), schemes(), screensaver(), toastOn(), updPausedUntil()]);
    const pid = enginePid(); let prio = null; try { if (pid) prio = os.getPriority(pid); } catch (e) {}
    const fast = sc && (sc.id === HIGH || sc.id === ULT || all.some(x => x.id === sc.id && /ultimat|höchst|hochleist|high perf/i.test(x.name)));
    return { ok: true, win: process.platform === 'win32', on: !!S.on, since: S.at || null,
      items: [
        { k: 'power', name: 'Energie: Höchstleistung', ok: !!fast, now: sc ? sc.name : '?', was: S.scheme ? S.schemeName : null },
        { k: 'ss', name: 'Bildschirmschoner aus', ok: ss === false, now: ss == null ? '?' : ss ? 'an' : 'aus' },
        { k: 'sleep', name: 'Kein Standby, Bildschirm bleibt an', ok: !!block || !!pid, now: block ? 'gesperrt, solange das Show-Profil an ist' : pid ? 'gesperrt, solange die Videomaschine läuft' : 'aus' },
        { k: 'toast', name: 'Benachrichtigungen von Apps aus', ok: to === false, now: to ? 'an' : 'aus' },
        { k: 'upd', name: 'Windows Update pausiert', ok: !!up, now: up ? 'bis ' + up.replace('T', ' ').replace('Z', ' UTC') : 'nicht pausiert', admin: true },
        { k: 'prio', name: 'Maschine mit hoher Priorität', ok: prio != null && prio <= os.constants.priority.PRIORITY_HIGH, now: prio == null ? (S.on ? 'wird gesetzt, sobald die Videomaschine startet' : 'aus') : prio <= os.constants.priority.PRIORITY_HIGH ? 'hoch' : 'normal', wait: prio == null && !!S.on }] }; }
  async function on(opt) {
    if (process.platform !== 'win32') return { ok: false, error: 'Nur unter Windows' };
    const log = [];
    if (!S.on) { const sc = await activeScheme(); S = { on: true, at: new Date().toISOString(), scheme: sc && sc.id, schemeName: sc && sc.name, ss: await screensaver(), toast: await toastOn(), upd: false, prio: false }; save(); }
    // Energie
    { const all = await schemes(); let t = all.find(x => x.id === ULT) || all.find(x => x.id === HIGH) || all.find(x => /ultimat|höchst|hochleist|high perf/i.test(x.name));
      if (!t) { const d = await run('powercfg', ['/duplicatescheme', HIGH]); const m = d.out.match(/([0-9a-f]{8}-[0-9a-f-]{27})/i); if (m) { t = { id: m[1].toLowerCase() }; S.created = t.id; save(); } }
      if (t) { await run('powercfg', ['/setactive', t.id]); log.push('Energieplan'); } }
    if (S.ss !== false) await setScreensaver(false);
    if (!block && blocker) block = blocker.start();
    await run('reg', ['add', TOAST, '/v', 'ToastEnabled', '/t', 'REG_DWORD', '/d', '0', '/f']);
    { const pid = enginePid(); if (pid) { try { os.setPriority(pid, os.constants.priority.PRIORITY_HIGH); S.prio = true; } catch (e) {} } }
    let updErr = ''; if (opt && opt.updates) {
      const e = await elevated('on'); if (await updPausedUntil()) S.upd = true; else updErr = e.declined ? 'Administratorrechte nicht bestätigt (Windows-Abfrage abgelehnt oder geschlossen)' : 'Windows hat die Pause nicht übernommen'; }
    save(); return Object.assign(await status(), { done: log, updErr }); }
  async function off() {
    if (process.platform !== 'win32') return { ok: false, error: 'Nur unter Windows' };
    if (S.scheme) await run('powercfg', ['/setactive', S.scheme]);
    if (S.created) await run('powercfg', ['/delete', S.created]);
    if (S.ss != null) await setScreensaver(!!S.ss);
    if (S.toast !== false) await run('reg', ['add', TOAST, '/v', 'ToastEnabled', '/t', 'REG_DWORD', '/d', '1', '/f']);
    if (block != null && blocker) { blocker.stop(block); block = null; }
    { const pid = enginePid(); if (pid) { try { os.setPriority(pid, os.constants.priority.PRIORITY_NORMAL); } catch (e) {} } }
    if (S.upd) await elevated('off');
    S = { on: false }; save(); return status(); }
  // Maschine neu gestartet: Priorität wieder setzen, solange das Profil an ist
  function engineStarted() { if (S.on) { const pid = enginePid(); if (pid) { try { os.setPriority(pid, os.constants.priority.PRIORITY_HIGH); } catch (e) {} } } }
  return { status, on, off, engineStarted, active: () => !!S.on };
}
module.exports = { create, elevMain };
