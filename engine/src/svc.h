// Kern als Aufseher (Architektur B, wie CasparCG-Server / OBS): die Maschine startet und überwacht die Hilfsprozesse
// (Netz-Server, Stream/Aufnahme über ffmpeg, Spracherkennung, Grafik). Jeder Dienst läuft als eigener Prozess mit eigener
// Priorität; stürzt einer ab, startet ihn die Maschine neu – unabhängig davon, ob die Bedienoberfläche gerade offen ist.
// Alle Dienste hängen an einem Job-Objekt: stirbt die Maschine, gehen sie mit (keine verwaisten ffmpeg-Prozesse).
// Steuerkanal: svcstart / svcstop / svcin / svclist (flaches JSON, Befehlszeile und Umgebung als Text).
#pragma once
#include <windows.h>
#include <psapi.h>
#include <string>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <atomic>

struct Svc {
  std::string name; std::wstring exe, cmd, cwd, env, logPath; std::string mask; int restart = 1, prio = 0; bool wantIn = false;
  std::atomic<bool> want{true}; std::atomic<bool> running{false}; std::atomic<int> restarts{0}; std::atomic<DWORD> pid{0}; std::atomic<int> gen{0};
  HANDLE proc = nullptr, inW = nullptr; std::mutex m; std::string errTail, lastLine; std::map<std::string, std::string> prog; bool live = false;
  DWORD exitCode = 0; double started = 0, lastExit = 0; ULONGLONG cpuPrev = 0; double cpuT = 0, cpuPct = 0; FILE* log = nullptr; long long logBytes = 0;
};
static std::mutex gSvcM; static std::map<std::string, std::shared_ptr<Svc>> gSvc; static HANDLE gSvcJob = nullptr;

static std::wstring svcW(const std::string& s) { if (s.empty()) return L""; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }
static double svcNow() { return GetTickCount64() / 1000.0; }
static std::string svcMask(const Svc& S, std::string t) {   // Stream-Schlüssel nie ins Protokoll oder in Antworten
  if (!S.mask.empty()) { size_t p = 0; while ((p = t.find(S.mask, p)) != std::string::npos) { t.replace(p, S.mask.size(), "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2"); p += 12; } } return t; }
static void svcLogLine(Svc& S, const std::string& line) {
  if (!S.log) return; std::string t = svcMask(S, line) + "\n"; fwrite(t.data(), 1, t.size(), S.log); fflush(S.log); S.logBytes += (long long)t.size();
  if (S.logBytes > 10ll * 1048576) {   // ab 10 MB umschalten: eine alte Datei behalten
    fclose(S.log); S.log = nullptr; std::wstring old = S.logPath + L".1"; DeleteFileW(old.c_str()); MoveFileW(S.logPath.c_str(), old.c_str()); S.log = _wfsopen(S.logPath.c_str(), L"a", _SH_DENYNO); S.logBytes = 0; } }
static void svcReader(std::shared_ptr<Svc> S, HANDLE rd, bool isOut) {
  std::string buf; char tmp[4096]; DWORD n = 0;
  while (ReadFile(rd, tmp, sizeof tmp, &n, nullptr) && n) { buf.append(tmp, n); size_t p;
    while ((p = buf.find_first_of("\r\n")) != std::string::npos) { std::string l = buf.substr(0, p); buf.erase(0, p + 1); if (l.empty()) continue;
      std::lock_guard<std::mutex> lk(S->m);
      size_t eq = l.find('='); bool kv = isOut && eq != std::string::npos && eq > 0 && eq < 24 && l.find(' ') > eq;
      if (kv) { std::string k = l.substr(0, eq), v = l.substr(eq + 1); if (S->prog.size() < 40 || S->prog.count(k)) S->prog[k] = v; if (k == "progress" && v == "continue") S->live = true; continue; }   // ffmpeg -progress pipe:1
      S->lastLine = svcMask(*S, l).substr(0, 300); S->errTail = (S->errTail + S->lastLine + "\n"); if (S->errTail.size() > 3000) S->errTail.erase(0, S->errTail.size() - 3000);
      svcLogLine(*S, l); } }
  CloseHandle(rd); }
static bool svcLaunch(const std::shared_ptr<Svc>& S, std::string& err) {
  SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE }; HANDLE oR = nullptr, oW = nullptr, eR = nullptr, eW = nullptr, iR = nullptr, iW = nullptr;
  if (!CreatePipe(&oR, &oW, &sa, 0) || !CreatePipe(&eR, &eW, &sa, 0)) { err = "Pipe"; return false; }
  SetHandleInformation(oR, HANDLE_FLAG_INHERIT, 0); SetHandleInformation(eR, HANDLE_FLAG_INHERIT, 0);
  if (S->wantIn) { CreatePipe(&iR, &iW, &sa, 0); SetHandleInformation(iW, HANDLE_FLAG_INHERIT, 0); }
  else iR = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  STARTUPINFOW si = {}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; si.hStdInput = iR; si.hStdOutput = oW; si.hStdError = eW;
  PROCESS_INFORMATION pi = {}; std::wstring cl = L"\"" + S->exe + L"\" " + S->cmd;
  /* %FZ_T0%: Uhrzeit dieses Starts (Unix-Sekunden). Stream/Aufnahme ziehen sie von Bild- und Ton-Zeitstempeln ab – gemeinsamer Nullpunkt
     für beide Spuren (ffmpeg 8 ließ den Ton sonst auf der absoluten Uhrzeit: Datei „ohne Ton“, Ende nicht abspielbar, Runde 7). Bei jedem Neustart frisch. */
  for (size_t q; (q = cl.find(L"%FZ_T0%")) != std::wstring::npos;) { FILETIME ft; GetSystemTimePreciseAsFileTime(&ft); ULONGLONG t = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    wchar_t b[32]; swprintf(b, 32, L"%.3f", (double)(t - 116444736000000000ull) / 1e7); cl.replace(q, 7, b); } std::vector<wchar_t> clb(cl.begin(), cl.end()); clb.push_back(0);
  // Umgebung: die der Maschine plus die gewünschten Einträge (Zeilen „NAME=Wert“)
  std::wstring envB; { wchar_t* e = GetEnvironmentStringsW(); std::map<std::wstring, std::wstring, std::less<>> M;
    for (wchar_t* p = e; p && *p; p += wcslen(p) + 1) { std::wstring s = p; size_t q = s.find(L'=', 1); if (q != std::wstring::npos) M[s.substr(0, q)] = s.substr(q + 1); } FreeEnvironmentStringsW(e);
    size_t a = 0; while (a < S->env.size()) { size_t b = S->env.find(L'\n', a); if (b == std::wstring::npos) b = S->env.size(); std::wstring s = S->env.substr(a, b - a); size_t q = s.find(L'='); if (q != std::wstring::npos && q > 0) M[s.substr(0, q)] = s.substr(q + 1); a = b + 1; }
    for (auto& kv : M) { envB += kv.first + L"=" + kv.second; envB.push_back(0); } envB.push_back(0); }
  DWORD pc = S->prio < 0 ? BELOW_NORMAL_PRIORITY_CLASS : S->prio > 1 ? HIGH_PRIORITY_CLASS : S->prio > 0 ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS;
  BOOL ok = CreateProcessW(S->exe.c_str(), clb.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | pc, (LPVOID)envB.data(), S->cwd.empty() ? nullptr : S->cwd.c_str(), &si, &pi);
  CloseHandle(oW); CloseHandle(eW); if (iR) CloseHandle(iR);
  if (!ok) { err = "Start fehlgeschlagen (" + std::to_string(GetLastError()) + ")"; CloseHandle(oR); CloseHandle(eR); if (iW) CloseHandle(iW); return false; }
  if (gSvcJob) AssignProcessToJobObject(gSvcJob, pi.hProcess); ResumeThread(pi.hThread); CloseHandle(pi.hThread);
  { std::lock_guard<std::mutex> lk(S->m); S->proc = pi.hProcess; S->inW = iW; S->pid = pi.dwProcessId; S->running = true; S->started = svcNow(); S->live = false; S->prog.clear(); S->cpuPrev = 0; }
  std::thread(svcReader, S, oR, true).detach(); std::thread(svcReader, S, eR, false).detach(); return true; }
static void svcRun(std::shared_ptr<Svc> S, int myGen) {
  int fails = 0;
  while (gRun && S->want && S->gen == myGen) {
    std::string err; if (!svcLaunch(S, err)) { { std::lock_guard<std::mutex> lk(S->m); S->lastLine = err; } logf("Dienst %s: %s", S->name.c_str(), err.c_str()); }
    else { logf("Dienst %s gestartet (pid %lu)", S->name.c_str(), (unsigned long)S->pid.load());
      while (gRun && WaitForSingleObject(S->proc, 300) == WAIT_TIMEOUT) {}
      DWORD code = 0; GetExitCodeProcess(S->proc, &code); double ran;
      { std::lock_guard<std::mutex> lk(S->m); CloseHandle(S->proc); S->proc = nullptr; if (S->inW) { CloseHandle(S->inW); S->inW = nullptr; } S->running = false; S->pid = 0; S->exitCode = code; S->lastExit = svcNow(); ran = S->lastExit - S->started; }
      if (!gRun) return; if (!S->want || S->gen != myGen) { logf("Dienst %s beendet", S->name.c_str()); return; }
      logf("Dienst %s unerwartet beendet (Code %lu, lief %.0f s)", S->name.c_str(), (unsigned long)code, ran);
      if (S->restart == 0 || (S->restart == 2 && code == 0)) { S->want = false; return; }
      if (ran > 30) fails = 0; }
    S->restarts++; int wait = std::min(10000, 500 << std::min(fails, 5)); fails++;   // 0,5 s, 1 s, 2 s … höchstens 10 s
    for (int t = 0; t < wait && gRun && S->want && S->gen == myGen; t += 100) Sleep(100); } }
static void svcKill(const std::shared_ptr<Svc>& S, int graceMs) {   // freundlich beenden („q“ an ffmpeg), sonst hart – in eigenem Faden, der Steuerkanal wartet nie
  S->want = false; S->gen++;
  std::thread([S, graceMs] { HANDLE h = nullptr; { std::lock_guard<std::mutex> lk(S->m); if (S->proc) DuplicateHandle(GetCurrentProcess(), S->proc, GetCurrentProcess(), &h, 0, FALSE, DUPLICATE_SAME_ACCESS);
      if (S->inW && graceMs > 0) { DWORD w = 0; WriteFile(S->inW, "q", 1, &w, nullptr); } }
    if (!h) return; if (graceMs <= 0) TerminateProcess(h, 1); else if (WaitForSingleObject(h, graceMs) == WAIT_TIMEOUT) { logf("Dienst %s reagiert nicht auf „q“ – nach %d ms hart beendet (Dateiende kann fehlen)", S->name.c_str(), graceMs); TerminateProcess(h, 1); } CloseHandle(h); }).detach(); }
static void svcInit() { if (gSvcJob) return; gSvcJob = CreateJobObjectW(nullptr, nullptr); if (!gSvcJob) return;
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(gSvcJob, JobObjectExtendedLimitInformation, &li, sizeof li); }
/* Beenden: zuerst Stream/Aufnahme freundlich stoppen und warten, bis ffmpeg die Datei abgeschlossen hat – Bild und Ton laufen so lange weiter
   (vorher: Takt stand sofort, Prozess-Ende riss ffmpeg über den Job mit → Aufnahme ohne sauberes Ende) */
static void svcStopStrWait(int ms) { std::vector<std::shared_ptr<Svc>> L; { std::lock_guard<std::mutex> l(gSvcM); for (auto& kv : gSvc) if (kv.first.rfind("str", 0) == 0) { L.push_back(kv.second); svcKill(kv.second, ms); } }
  if (L.empty()) return; double t0 = svcNow(); for (;;) { bool any = false; for (auto& S : L) { std::lock_guard<std::mutex> lk(S->m); if (S->proc && WaitForSingleObject(S->proc, 0) == WAIT_TIMEOUT) any = true; } if (!any || svcNow() - t0 > ms / 1000.0 + 0.5) break; Sleep(100); }
  logf("Stream/Aufnahme beim Beenden abgeschlossen nach %.1f s", svcNow() - t0); }
static void svcStopAll() { std::lock_guard<std::mutex> l(gSvcM); for (auto& kv : gSvc) svcKill(kv.second, kv.first.rfind("str", 0) == 0 ? 12000 : 0); }
static std::string svcHandle(const std::string& c, const JObj& o) {
  JW r; r.b("ok", true); std::string name = jstr(o, "name");
  if (c == "svclist") {
    std::string a = "["; bool f = true; std::lock_guard<std::mutex> l(gSvcM); ULONGLONG cores = 1; { SYSTEM_INFO si; GetSystemInfo(&si); cores = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1; }
    for (auto& kv : gSvc) { Svc& S = *kv.second; std::lock_guard<std::mutex> lk(S.m); double mem = 0;
      if (S.proc) { FILETIME a1, a2, k, u; if (GetProcessTimes(S.proc, &a1, &a2, &k, &u)) { ULONGLONG t = (((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime); double now = svcNow();
          if (S.cpuPrev && now > S.cpuT) S.cpuPct = (double)(t - S.cpuPrev) / 1e7 / (now - S.cpuT) * 100.0 / cores; S.cpuPrev = t; S.cpuT = now; }
        PROCESS_MEMORY_COUNTERS pm = {}; if (GetProcessMemoryInfo(S.proc, &pm, sizeof pm)) mem = pm.WorkingSetSize / 1048576.0; }
      std::string pg = "{"; bool f2 = true; for (auto& p : S.prog) { if (!f2) pg += ","; f2 = false; pg += jesc(p.first) + ":" + jesc(svcMask(S, p.second)); } pg += "}";
      if (!f) a += ","; f = false;
      a += JW().t("name", S.name).b("want", S.want).b("running", S.running).b("live", S.live).n("pid", S.pid).n("restarts", S.restarts).n("exit", (double)S.exitCode).n("up", S.running ? svcNow() - S.started : 0)
             .n("cpu", std::round(S.cpuPct * 10) / 10).n("memMB", std::round(mem)).t("err", S.lastLine).k("prog").raw(pg).done(); }
    return r.k("list").raw(a + "]").done(); }
  if (name.empty() || name.size() > 40) return JW().b("ok", false).t("error", "Name fehlt").done();
  if (c == "svcstart") {
    std::wstring exe = svcW(jstr(o, "exe")), cmd = svcW(jstr(o, "cmd")), cwd = svcW(jstr(o, "cwd")), env = svcW(jstr(o, "env")), lp = svcW(jstr(o, "log"));
    if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return JW().b("ok", false).t("error", "Programm fehlt").done();
    svcInit(); std::lock_guard<std::mutex> l(gSvcM); auto it = gSvc.find(name);
    if (it != gSvc.end()) { Svc& O = *it->second; if (O.want && O.exe == exe && O.cmd == cmd && O.env == env) return r.b("already", true).n("pid", O.pid).done();   // läuft schon so (z. B. nach Übernahme durch eine neue App)
      svcKill(it->second, name.rfind("str", 0) == 0 ? 3000 : 0); if (O.log) { std::lock_guard<std::mutex> lk(O.m); fclose(O.log); O.log = nullptr; } gSvc.erase(it); }
    auto S = std::make_shared<Svc>(); S->name = name; S->exe = exe; S->cmd = cmd; S->cwd = cwd; S->env = env; S->mask = jstr(o, "mask"); S->restart = (int)jnum(o, "restart", 1); S->prio = (int)jnum(o, "prio", 0); S->wantIn = jnum(o, "stdin", 0) != 0;
    if (!lp.empty()) { S->logPath = lp; S->log = _wfsopen(lp.c_str(), L"a", _SH_DENYNO); if (S->log) { fseek(S->log, 0, SEEK_END); S->logBytes = ftell(S->log); } }
    gSvc[name] = S; int g = S->gen; std::thread(svcRun, S, g).detach(); logf("Dienst %s angefordert", name.c_str()); return r.done(); }
  if (c == "svcstop") { std::lock_guard<std::mutex> l(gSvcM); auto it = gSvc.find(name); if (it == gSvc.end()) return r.done();
    svcKill(it->second, (int)jnum(o, "grace", 0)); gSvc.erase(it); return r.done(); }
  if (c == "svcin") { std::lock_guard<std::mutex> l(gSvcM); auto it = gSvc.find(name); if (it == gSvc.end()) return JW().b("ok", false).t("error", "Dienst läuft nicht").done();
    std::string t = jstr(o, "text"); std::lock_guard<std::mutex> lk(it->second->m); if (!it->second->inW) return JW().b("ok", false).t("error", "keine Eingabe").done(); DWORD w = 0; WriteFile(it->second->inW, t.data(), (DWORD)t.size(), &w, nullptr); return r.done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
