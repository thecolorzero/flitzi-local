// Ton für Stream und Aufnahme direkt aus der Maschine (Architektur B: Ton im Kern, eigener Faden je Encoder).
// Programm-Summe nach Master/Limiter, Block für Block im selben Takt wie das Bild – kein Umweg über die Bedienoberfläche.
// Je Encoder eine eigene Pipe „<enc-pipe>-a“ (f32le, Stereo, 48 kHz) mit eigener Verzögerung (0–20 s, live einstellbar).
#pragma once
struct EncAud { int id = 0; std::wstring pipe; std::mutex m; std::condition_variable cv; std::deque<std::vector<float>> q; std::atomic<bool> conn{false}, run{true}; std::atomic<int> delayMs{0};
  std::vector<float> dl; size_t dw = 0; std::thread th; std::atomic<long long> sent{0}, dropped{0}; std::atomic<float> peak{0.f}; };
static std::mutex gEaM; static std::map<int, std::shared_ptr<EncAud>> gEa;
static void eaThread(std::shared_ptr<EncAud> A) {
  while (A->run && gRun) {
    HANDLE p = CreateNamedPipeW(A->pipe.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 12, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    if (!ConnectNamedPipe(p, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
    if (!A->run) { CloseHandle(p); break; }
    { std::lock_guard<std::mutex> l(A->m); A->q.clear(); } A->conn = true; logf("Encoder-Ton %d verbunden", A->id);
    while (A->run && gRun) { std::vector<float> b; { std::unique_lock<std::mutex> l(A->m); A->cv.wait_for(l, std::chrono::milliseconds(200), [&] { return !A->q.empty() || !A->run; }); if (A->q.empty()) continue; b = std::move(A->q.front()); A->q.pop_front(); }
      DWORD wr = 0; if (!WriteFile(p, b.data(), (DWORD)(b.size() * 4), &wr, nullptr)) break; A->sent += (long long)b.size() / 2; }
    A->conn = false; logf("Encoder-Ton %d getrennt", A->id); DisconnectNamedPipe(p); CloseHandle(p); } }
static void eaOpen(int id, const std::wstring& encPipe, int delayMs) { auto A = std::make_shared<EncAud>(); A->id = id; A->pipe = encPipe + L"-a"; A->delayMs = std::max(0, std::min(20000, delayMs));
  { std::lock_guard<std::mutex> l(gEaM); auto it = gEa.find(id); if (it != gEa.end()) { it->second->run = false; it->second->cv.notify_all(); } gEa[id] = A; }
  std::thread(eaThread, A).detach(); }
static void eaClose(int id) { std::shared_ptr<EncAud> A; { std::lock_guard<std::mutex> l(gEaM); auto it = gEa.find(id); if (it == gEa.end()) return; A = it->second; gEa.erase(it); }
  A->run = false; A->cv.notify_all(); HANDLE h = CreateFileW(A->pipe.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
static void eaPush(const float* M, int N) {   // aus amixTick: jeder verbundene Encoder bekommt den Block, mit seiner Verzögerung
  std::lock_guard<std::mutex> l(gEaM); if (gEa.empty()) return;
  for (auto& kv : gEa) { EncAud& A = *kv.second; if (!A.conn) continue; std::vector<float> b(M, M + (size_t)N * 2); int dms = A.delayMs; { float p = A.peak.load(); for (int k = 0; k < N * 2; k++) p = std::max(p, std::fabs(M[k])); A.peak = p; }
    if (dms > 0) { size_t L = (size_t)48000 * 2 * 21; if (A.dl.size() != L) { A.dl.assign(L, 0.f); A.dw = 0; } size_t ds = (size_t)dms * 96;
      for (size_t k = 0; k < b.size(); k++) { A.dl[A.dw] = b[k]; size_t rp = (A.dw + L - (ds & ~(size_t)1)) % L; b[k] = A.dl[rp]; A.dw = (A.dw + 1) % L; } } else if (!A.dl.empty()) std::vector<float>().swap(A.dl);
    std::lock_guard<std::mutex> l2(A.m); if (A.q.size() < 100) { A.q.push_back(std::move(b)); A.cv.notify_one(); } else A.dropped++; } }
