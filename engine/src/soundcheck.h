/* ===== Virtueller Soundcheck: alle Kanäle roh mitschneiden (vor Trim und Filtern) und später statt der echten Eingänge abspielen =====
   Aufnahme: je Kanal eine WAV-Datei (32-Bit-Gleitkomma, Stereo, 48 kHz) in %LOCALAPPDATA%\Flitzi\Soundcheck\<Zeitpunkt>\ch_<Quelle>.wav.
   Wiedergabe: die Dateien laufen synchron im Takt der Maschine und ersetzen den Roh-Ton der Kanäle – Trim, EQ, Dynamik, Effekte, Fader, Sends wirken wie live.
   Geschrieben und gelesen wird in einem eigenen Faden (nie im Takt), mit 2 s Vorrat. Quellen ohne Datei bleiben live. */
#pragma once
struct ScTrack { int src = 0; FILE* f = nullptr; uint64_t pad = 0; std::vector<float> q; std::vector<float> ring; size_t rw = 0, rr = 0, fill = 0; uint64_t frames = 0; bool eof = false; };
static std::mutex gScM; static std::atomic<int> gScMode{0};   // 0 aus, 1 Aufnahme, 2 Wiedergabe
static std::map<int, ScTrack*> gScT; static std::wstring gScDir; static std::string gScName; static uint64_t gScFrames = 0, gScLen = 0, gScPos = 0; static bool gScLoop = true;
static std::thread gScTh; static std::atomic<bool> gScRun{false}; static std::string gScErr; static const size_t SC_RING = 48000 * 2 * 2;   // 2 s Stereo

static std::wstring scRoot() { const wchar_t* la = _wgetenv(L"LOCALAPPDATA"); std::wstring r = la ? std::wstring(la) + L"\\Flitzi" : L"."; CreateDirectoryW(r.c_str(), nullptr); r += L"\\Soundcheck"; CreateDirectoryW(r.c_str(), nullptr); return r; }
static std::string u8Of(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr); std::string s(n > 0 ? n - 1 : 0, '\0'); if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr); return s; }
static void scHeader(FILE* f, uint64_t frames) { uint32_t data = (uint32_t)std::min<uint64_t>(frames * 8, 0xFFFFFFF0ull); uint8_t h[44] = {'R', 'I', 'F', 'F'}; auto u32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); }; auto u16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };
  u32(4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8); u32(16, 16); u16(20, 3); u16(22, 2); u32(24, 48000); u32(28, 48000 * 8); u16(32, 8); u16(34, 32); memcpy(h + 36, "data", 4); u32(40, data); fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f); }

/* Aus busIn: Roh-Ton mitschneiden oder durch die Aufnahme ersetzen */
static void scTap(int src, float* raw, int N) {
  int m = gScMode.load(); if (!m || src == 5000) return; /* Jingles bleiben immer live */ size_t n2 = (size_t)N * 2; std::lock_guard<std::mutex> l(gScM);
  if (m == 1) { auto it = gScT.find(src); ScTrack* T = it != gScT.end() ? it->second : nullptr;
    if (!T) { if (gScT.size() >= 64) return; T = new ScTrack(); T->src = src; std::wstring p = gScDir + L"\\ch_" + std::to_wstring(src) + L".wav"; T->f = _wfopen(p.c_str(), L"wb"); if (!T->f) { delete T; gScErr = "Aufnahme-Datei lässt sich nicht anlegen"; return; }
      scHeader(T->f, 0); T->pad = gScFrames; T->frames = gScFrames; gScT[src] = T; }   // spät dazugekommen: vorne Stille (schreibt der Faden), damit alle Spuren gleich lang sind
    T->q.insert(T->q.end(), raw, raw + n2); T->frames += N; return; }
  if (m == 2) { auto it = gScT.find(src); if (it == gScT.end()) return; ScTrack* T = it->second; for (size_t k = 0; k < n2; k++) { if (T->fill) { raw[k] = T->ring[T->rr]; T->rr = (T->rr + 1) % SC_RING; T->fill--; } else raw[k] = 0.f; } } }
/* Aus amixTick (einmal pro Takt) */
static void scTick(int N) { int m = gScMode.load(); if (m == 1) { std::lock_guard<std::mutex> l(gScM); gScFrames += N; } else if (m == 2) { std::lock_guard<std::mutex> l(gScM); gScPos += N; if (gScLen && gScPos >= gScLen) gScPos = gScLoop ? gScPos - gScLen : gScLen; } }
static void scWorker() {
  std::vector<float> tmp, zero((size_t)48000 * 2, 0.f); while (gScRun) { int m = gScMode.load(); std::vector<ScTrack*> L; { std::lock_guard<std::mutex> l(gScM); for (auto& kv : gScT) L.push_back(kv.second); }
    if (m == 1) for (ScTrack* T : L) { if (T->pad) { uint64_t z = std::min<uint64_t>(T->pad, 48000); fwrite(zero.data(), sizeof(float), (size_t)z * 2, T->f); T->pad -= z; continue; }   // Platte nie im Takt: tauschen, dann schreiben
        std::vector<float> out; { std::lock_guard<std::mutex> l(gScM); out.swap(T->q); } if (!out.empty()) fwrite(out.data(), sizeof(float), out.size(), T->f); }
    else if (m == 2) for (ScTrack* T : L) { size_t want; { std::lock_guard<std::mutex> l(gScM); want = SC_RING - T->fill; } if (want < 9600) continue; want = std::min(want, (size_t)48000);
        tmp.resize(want); size_t got = T->f ? fread(tmp.data(), sizeof(float), want, T->f) : 0; if (got < want && gScLoop && T->f) { _fseeki64(T->f, 44, SEEK_SET); got += fread(tmp.data() + got, sizeof(float), want - got, T->f); }
        std::lock_guard<std::mutex> l(gScM); for (size_t k = 0; k < got; k++) { T->ring[T->rw] = tmp[k]; T->rw = (T->rw + 1) % SC_RING; } T->fill += got; }
    Sleep(m ? 40 : 100); } }
static void scStopAll() { int m = gScMode.exchange(0); gScRun = false; if (gScTh.joinable()) gScTh.join(); std::lock_guard<std::mutex> l(gScM);
  for (auto& kv : gScT) { ScTrack* T = kv.second; if (T->f) { if (m == 1) { std::vector<float> z(96000, 0.f); while (T->pad) { uint64_t n = std::min<uint64_t>(T->pad, 48000); fwrite(z.data(), sizeof(float), (size_t)n * 2, T->f); T->pad -= n; } if (!T->q.empty()) fwrite(T->q.data(), sizeof(float), T->q.size(), T->f); scHeader(T->f, T->frames); } fclose(T->f); } delete T; } gScT.clear(); }
static std::string scList() { std::wstring root = scRoot(); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd); std::string a = "["; bool f = true; if (h == INVALID_HANDLE_VALUE) return "[]";
  do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue; std::wstring d = root + L"\\" + fd.cFileName; WIN32_FIND_DATAW f2; HANDLE h2 = FindFirstFileW((d + L"\\ch_*.wav").c_str(), &f2); int n = 0; uint64_t bytes = 0, mx = 0;
    if (h2 != INVALID_HANDLE_VALUE) { do { n++; uint64_t b = ((uint64_t)f2.nFileSizeHigh << 32) | f2.nFileSizeLow; bytes += b; mx = std::max(mx, b); } while (FindNextFileW(h2, &f2)); FindClose(h2); }
    if (!n) continue; if (!f) a += ","; f = false; a += JW().t("name", u8Of(fd.cFileName)).n("chans", n).n("sec", std::lround((mx > 44 ? (mx - 44) / 8.0 : 0) / 48000.0 * 10) / 10.0).n("mb", std::lround(bytes / 1048576.0)).done(); } while (FindNextFileW(h, &fd)); FindClose(h); return a + "]"; }
static std::string scHandle(const std::string& c, const JObj& o) {
  if (c == "screc") { if (jnum(o, "on", 0)) { scStopAll(); SYSTEMTIME t; GetLocalTime(&t); wchar_t nm[64]; swprintf(nm, 64, L"%04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
      gScName = u8Of(nm); gScDir = scRoot() + L"\\" + nm; CreateDirectoryW(gScDir.c_str(), nullptr); gScFrames = 0; gScErr.clear(); gScRun = true; gScMode = 1; gScTh = std::thread(scWorker); return JW().b("ok", true).t("take", gScName).done(); }
    std::string nm = gScName; scStopAll(); return JW().b("ok", true).t("take", nm).done(); }
  if (c == "scplay") { if (!jnum(o, "on", 0)) { scStopAll(); return JW().b("ok", true).done(); }
    std::string take = jstr(o, "take"); if (take.empty()) return JW().b("ok", false).t("error", "Welche Aufnahme?").done(); scStopAll(); gScDir = scRoot() + L"\\" + wideOf(take); gScName = take; gScLoop = jnum(o, "loop", 1) != 0; double pos = std::max(0.0, jnum(o, "pos", 0));
    { std::lock_guard<std::mutex> l(gScM); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((gScDir + L"\\ch_*.wav").c_str(), &fd); gScLen = 0;
      if (h != INVALID_HANDLE_VALUE) { do { int src = _wtoi(fd.cFileName + 3); FILE* f = _wfopen((gScDir + L"\\" + fd.cFileName).c_str(), L"rb"); if (!f) continue; ScTrack* T = new ScTrack(); T->src = src; T->f = f; T->ring.assign(SC_RING, 0.f);
          uint64_t b = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow; T->frames = b > 44 ? (b - 44) / 8 : 0; gScLen = std::max(gScLen, T->frames); uint64_t p = std::min<uint64_t>((uint64_t)(pos * 48000), T->frames); _fseeki64(f, 44 + (int64_t)p * 8, SEEK_SET); gScT[src] = T; } while (FindNextFileW(h, &fd)); FindClose(h); }
      gScPos = (uint64_t)(pos * 48000); }
    if (gScT.empty()) return JW().b("ok", false).t("error", "Aufnahme nicht gefunden").done(); gScRun = true; gScMode = 2; gScTh = std::thread(scWorker); return JW().b("ok", true).n("len", std::lround(gScLen / 4800.0) / 10.0).n("chans", (double)gScT.size()).done(); }
  if (c == "scstate") { std::lock_guard<std::mutex> l(gScM); static const char* MN[3] = {"aus", "Aufnahme", "Wiedergabe"}; std::string ch = "["; bool f = true; for (auto& kv : gScT) { if (!f) ch += ","; f = false; ch += std::to_string(kv.first); }
    double sec = gScMode == 1 ? gScFrames / 48000.0 : gScPos / 48000.0; return JW().b("ok", true).t("mode", MN[std::max(0, std::min(2, gScMode.load()))]).t("take", gScName).n("sec", std::lround(sec * 10) / 10.0).n("len", std::lround(gScLen / 4800.0) / 10.0).k("chans").raw(ch + "]").t("error", gScErr).k("takes").raw(jnum(o, "list", 0) ? scList() : "[]").done(); }
  if (c == "scdel") { std::string take = jstr(o, "take"); if (take.empty() || take.find("..") != std::string::npos || take.find_first_of("\\/") != std::string::npos) return JW().b("ok", false).t("error", "Name").done(); if (gScMode && gScName == take) scStopAll();
    std::wstring d = scRoot() + L"\\" + wideOf(take); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((d + L"\\ch_*.wav").c_str(), &fd); if (h != INVALID_HANDLE_VALUE) { do { DeleteFileW((d + L"\\" + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd)); FindClose(h); } RemoveDirectoryW(d.c_str()); return JW().b("ok", true).done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
