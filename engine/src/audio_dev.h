// ===== Ton-Geräte der Maschine: Eingänge (Mikrofon, USB, Line) und Abhör-Ausgang über WASAPI =====
// Eine Ton-Summe für alles: SDI-Ton, Medien-Player und diese Geräte laufen im selben Block je Bild-Takt zusammen.
// Jedes Gerät hat seine eigene Uhr. Damit nichts wegläuft oder knackt, wird jeder Eingang (und der Abhör-Ausgang)
// sanft an den Maschinen-Takt angeglichen (adaptives Resampling um höchstens ±0,3 %).
#pragma once
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>

static const int AIN_N = 16, SRC_AIN0 = 3000;   // Ton-Eingang k hat die Quellen-Nummer 3000+k (nur Ton)

static WAVEFORMATEXTENSIBLE fmtF32() { WAVEFORMATEXTENSIBLE f = {}; f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE; f.Format.nChannels = 2; f.Format.nSamplesPerSec = 48000; f.Format.wBitsPerSample = 32;
  f.Format.nBlockAlign = 8; f.Format.nAvgBytesPerSec = 48000 * 8; f.Format.cbSize = 22; f.Samples.wValidBitsPerSample = 32; f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
  static const GUID F = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}; f.SubFormat = F; return f; }   // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
static std::wstring wideOf(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0); std::wstring w(n > 0 ? n - 1 : 0, L'\0'); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n); return w; }

static std::string adevList(EDataFlow flow) {   // [{id, name, def}]
  std::string a = "["; IMMDeviceEnumerator* en = nullptr; if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return "[]";
  std::wstring defId; { IMMDevice* d = nullptr; if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &d))) { LPWSTR id = nullptr; d->GetId(&id); if (id) { defId = id; CoTaskMemFree(id); } d->Release(); } }
  IMMDeviceCollection* c = nullptr; UINT n = 0; if (SUCCEEDED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &c))) c->GetCount(&n);
  for (UINT i = 0; i < n; i++) { IMMDevice* d = nullptr; if (FAILED(c->Item(i, &d))) continue; LPWSTR id = nullptr; d->GetId(&id); std::string name; IPropertyStore* ps = nullptr;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) { PROPVARIANT v; PropVariantInit(&v); if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) name = narrow(v.pwszVal); PropVariantClear(&v); ps->Release(); }
    if (a.size() > 1) a += ","; a += JW().t("id", id ? narrow(id) : "").t("name", name).b("def", id && defId == id).done(); if (id) CoTaskMemFree(id); d->Release(); }
  if (c) c->Release(); en->Release(); return a + "]"; }

/* ---------- Ring mit sanftem Uhren-Ausgleich ---------- */
struct ARing { std::mutex m; std::deque<float> q; double pos = 0; uint64_t xrun = 0;
  void push(const float* p, size_t frames, size_t cap) { std::lock_guard<std::mutex> l(m); for (size_t s = 0; s < frames * 2; s++) q.push_back(p ? p[s] : 0.f); while (q.size() > cap * 2) { q.pop_front(); q.pop_front(); } }
  // N Bilder (Stereo) herausholen; Füllstand wird auf 'target' Bilder geregelt (Verhältnis ±0,3 %)
  void pull(float* out, int N, size_t target, double& ratio) { std::lock_guard<std::mutex> l(m); size_t fill = q.size() / 2;
    double err = ((double)fill - (double)target) / std::max<double>(1, (double)target); ratio = 1.0 + std::max(-0.003, std::min(0.003, err * 0.01));
    if (fill < (size_t)N + 2) { for (int k = 0; k < N * 2; k++) out[k] = 0.f; if (fill < 2) { xrun++; return; } xrun++; }
    for (int k = 0; k < N; k++) { size_t i = (size_t)pos; double fr = pos - i; if ((i + 1) * 2 + 1 >= q.size()) { out[k * 2] = out[k * 2 + 1] = 0.f; continue; }
      out[k * 2] = (float)(q[i * 2] * (1 - fr) + q[i * 2 + 2] * fr); out[k * 2 + 1] = (float)(q[i * 2 + 1] * (1 - fr) + q[i * 2 + 3] * fr); pos += ratio; }
    size_t used = std::min((size_t)pos, q.size() / 2); q.erase(q.begin(), q.begin() + used * 2); pos -= used; } };

/* ---------- Eingänge ---------- */
struct AIn { int k = 0; std::string id, name, err; std::thread th; bool asio = false; int chL = -1, chR = -1;   // asio: Kanäle des ASIO-Geräts statt WASAPI-Gerät
  std::atomic<bool> run{false}; std::atomic<int> st{0};   // st: 0 aus, 1 läuft, 2 Fehler
  ARing ring; std::atomic<float> gain{1}; std::atomic<bool> mute{false}; std::atomic<int> follow{-999}; std::atomic<int> delayMs{0}; std::vector<float> dl; size_t dlw = 0; float pkL = 0, pkR = 0; double ratio = 1; uint64_t pkts = 0; };
static AIn* gAIn[AIN_N] = {}; static std::mutex gAInM;

static bool asioRunning();
static void ainThread(AIn* A) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED); DWORD ti = 0; HANDLE av = AvSetMmThreadCharacteristicsW(L"Pro Audio", &ti);
  IMMDeviceEnumerator* en = nullptr; IMMDevice* d = nullptr; IAudioClient* ac = nullptr; IAudioCaptureClient* cc = nullptr; HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  auto fail = [&](const char* e) { A->err = e; A->st = 2; logf("Ton-Eingang %d (%s): %s", A->k + 1, A->name.c_str(), e); };
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) fail("Ton-System nicht erreichbar");
  else if (FAILED(en->GetDevice(wideOf(A->id).c_str(), &d))) fail("Gerät nicht gefunden");
  else if (FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac))) fail("Gerät lässt sich nicht öffnen");
  else { WAVEFORMATEXTENSIBLE f = fmtF32(); HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 100000, 0, (WAVEFORMATEX*)&f, nullptr);
    if (FAILED(hr)) fail(hr == AUDCLNT_E_DEVICE_IN_USE ? "Gerät ist exklusiv belegt (anderes Programm)" : "Format wird nicht angenommen");
    else if (FAILED(ac->SetEventHandle(ev)) || FAILED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc))) fail("Aufnahme-Dienst fehlt");
    else if (FAILED(ac->Start())) fail("Start fehlgeschlagen");
    else { A->st = 1; logf("Ton-Eingang %d: %s läuft", A->k + 1, A->name.c_str());
      while (A->run) { if (WaitForSingleObject(ev, 200) != WAIT_OBJECT_0) continue; UINT32 n = 0;
        while (A->run && SUCCEEDED(cc->GetNextPacketSize(&n)) && n > 0) { BYTE* p = nullptr; UINT32 fr = 0; DWORD fl = 0; if (FAILED(cc->GetBuffer(&p, &fr, &fl, nullptr, nullptr))) break;
          A->ring.push((fl & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : (const float*)p, fr, 48000); cc->ReleaseBuffer(fr); A->pkts++; } }
      ac->Stop(); } }
  rel(cc); rel(ac); rel(d); rel(en); CloseHandle(ev); if (av) AvRevertMmThreadCharacteristics(av); CoUninitialize(); if (A->st == 1) A->st = 0;
}
static void ainClose(int k) { AIn* A; { std::lock_guard<std::mutex> l(gAInM); A = gAIn[k]; gAIn[k] = nullptr; } if (!A) return; A->run = false; if (A->th.joinable()) A->th.join();
  if (A->asio) { std::thread([A] { Sleep(1000); post([A] { delete A; }); }).detach(); return; }   // der ASIO-Rückruf könnte den Zeiger gerade noch halten
  post([A] { delete A; }); }   // löschen im Takt-Faden (dort wird gemischt)

// aus amixTick: alle Ton-Eingänge in die Summe (gleicher Block)
static void ainMix(float* M, int N, float (*vis)(int)) {
  std::vector<float> t((size_t)N * 2);
  for (int k = 0; k < AIN_N; k++) { AIn* A = gAIn[k]; if (!A || A->st != 1) { if (A) { A->pkL *= 0.8f; A->pkR *= 0.8f; } continue; }
    A->ring.pull(t.data(), N, (size_t)N * 3, A->ratio);
    int dms = A->delayMs; if (dms > 0) { size_t L = (size_t)48000 * 2 * 3; if (A->dl.size() != L) { A->dl.assign(L, 0.f); A->dlw = 0; } size_t ds = ((size_t)dms * 96) & ~(size_t)1;
      for (size_t s = 0; s < t.size(); s++) { A->dl[A->dlw] = t[s]; size_t rp = (A->dlw + L - ds) % L; t[s] = A->dl[rp]; A->dlw = (A->dlw + 1) % L; } } else if (!A->dl.empty()) std::vector<float>().swap(A->dl);
    float g = A->mute ? 0.f : A->gain.load(); int fo = A->follow; if (fo != -999) g *= std::min(1.f, vis(fo));
    float pl = 0, pr = 0; for (int s = 0; s < N; s++) { pl = std::max(pl, std::fabs(t[s * 2] * g)); pr = std::max(pr, std::fabs(t[s * 2 + 1] * g)); }
    busIn(SRC_AIN0 + k, t.data(), N, g); (void)M;   // über den Kanalzug in den Mischer
    A->pkL = std::max(pl, A->pkL * 0.85f); A->pkR = std::max(pr, A->pkR * 0.85f); }
}

/* ---------- Abhör-Ausgang (Kopfhörer / Lautsprecher der Regie) ---------- */
struct AMon { std::string id, name, err; std::thread th; std::atomic<bool> run{false}; std::atomic<int> st{0}; ARing ring; std::atomic<float> gain{1}; double ratio = 1; uint64_t underruns = 0; };
static AMon* gAMon = nullptr; static std::mutex gAMonM;
static void amonThread(AMon* O) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED); DWORD ti = 0; HANDLE av = AvSetMmThreadCharacteristicsW(L"Pro Audio", &ti);
  IMMDeviceEnumerator* en = nullptr; IMMDevice* d = nullptr; IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr; HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  auto fail = [&](const char* e) { O->err = e; O->st = 2; logf("Abhören (%s): %s", O->name.c_str(), e); };
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) fail("Ton-System nicht erreichbar");
  else if (O->id.empty() ? FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &d)) : FAILED(en->GetDevice(wideOf(O->id).c_str(), &d))) fail("Gerät nicht gefunden");
  else if (FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac))) fail("Gerät lässt sich nicht öffnen");
  else { WAVEFORMATEXTENSIBLE f = fmtF32(); UINT32 bufN = 0;
    if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 200000, 0, (WAVEFORMATEX*)&f, nullptr))) fail("Format wird nicht angenommen");
    else if (FAILED(ac->SetEventHandle(ev)) || FAILED(ac->GetBufferSize(&bufN)) || FAILED(ac->GetService(__uuidof(IAudioRenderClient), (void**)&rc))) fail("Wiedergabe-Dienst fehlt");
    else { BYTE* p = nullptr; if (SUCCEEDED(rc->GetBuffer(bufN, &p))) rc->ReleaseBuffer(bufN, AUDCLNT_BUFFERFLAGS_SILENT); ac->Start(); O->st = 1; logf("Abhören über %s", O->name.c_str());
      std::vector<float> t;
      while (O->run) { if (WaitForSingleObject(ev, 200) != WAIT_OBJECT_0) continue; UINT32 pad = 0; if (FAILED(ac->GetCurrentPadding(&pad))) break; UINT32 n = bufN - pad; if (!n) continue;
        if (FAILED(rc->GetBuffer(n, &p))) continue; t.resize((size_t)n * 2); O->ring.pull(t.data(), (int)n, 48000 / 25 * 2, O->ratio); float g = O->gain;
        float* o = (float*)p; for (size_t s = 0; s < t.size(); s++) o[s] = t[s] * g; rc->ReleaseBuffer(n, 0); }
      ac->Stop(); } }
  rel(rc); rel(ac); rel(d); rel(en); CloseHandle(ev); if (av) AvRevertMmThreadCharacteristics(av); CoUninitialize(); if (O->st == 1) O->st = 0;
}
static void amonPush(const float* M, int N) { AMon* O = gAMon; if (O && O->st == 1) O->ring.push(M, (size_t)N, 48000 / 2); }   // aus amixTick (nach Master)
static void amonClose() { AMon* O; { std::lock_guard<std::mutex> l(gAMonM); O = gAMon; gAMon = nullptr; } if (!O) return; O->run = false; if (O->th.joinable()) O->th.join(); post([O] { delete O; }); }

static std::string adHandle(const std::string& c, const JObj& o) {
  JW r; r.b("ok", true); auto db = [](float v) { return v > 1e-5f ? 20 * std::log10(v) : -100.0f; };
  if (c == "adevs") { CoInitializeEx(nullptr, COINIT_MULTITHREADED); return r.k("cap").raw(adevList(eCapture)).k("ren").raw(adevList(eRender)).done(); }
  if (c == "ain") {   // k (0–7), dev (ID aus adevs; leer = schließen), name, gain (dB), mute, delay (ms), follow (Quelle, -999 = immer hörbar)
    int k = (int)jnum(o, "k", -1);
    if (k >= 0 && k < AIN_N) {
      if (o.count("asio")) { ainClose(k); auto it = o.find("ch"); int l = -1, r2 = -1; if (it != o.end() && it->second.a.size()) { l = (int)it->second.a[0]; r2 = it->second.a.size() > 1 ? (int)it->second.a[1] : -1; }
        if (jnum(o, "asio", 0) && l >= 0) { AIn* A = new AIn(); A->k = k; A->asio = true; A->chL = l; A->chR = r2; A->id = "asio:" + std::to_string(l) + (r2 >= 0 ? "," + std::to_string(r2) : ""); A->name = jstr(o, "name", "ASIO"); A->st = asioRunning() ? 1 : 2; if (A->st == 2) A->err = "ASIO-Gerät nicht offen";
          std::lock_guard<std::mutex> l2(gAInM); gAIn[k] = A; } }
      else if (o.count("dev")) { std::string dv = jstr(o, "dev"); ainClose(k);
        if (!dv.empty()) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); AIn* A = new AIn(); A->k = k; A->id = dv; A->name = jstr(o, "name", "Gerät"); A->run = true; { std::lock_guard<std::mutex> l(gAInM); gAIn[k] = A; } A->th = std::thread(ainThread, A); Sleep(150); } }
      std::lock_guard<std::mutex> l(gAInM); AIn* A = gAIn[k];
      if (A) { if (o.count("gain")) A->gain = (float)std::pow(10.0, std::max(-90.0, std::min(24.0, jnum(o, "gain", 0))) / 20); if (o.count("mute")) A->mute = jnum(o, "mute", 0) != 0;
        if (o.count("delay")) A->delayMs = std::max(0, std::min(2000, (int)jnum(o, "delay", 0))); if (o.count("follow")) A->follow = (int)jnum(o, "follow", -999); } }
    std::string a = "["; std::lock_guard<std::mutex> l(gAInM); bool f = true; for (int q = 0; q < AIN_N; q++) { AIn* A = gAIn[q]; if (!A) continue; if (!f) a += ","; f = false;
      a += JW().n("k", q).n("src", SRC_AIN0 + q).b("asio", A->asio).n("chL", A->chL).n("chR", A->chR).t("dev", A->id).t("name", A->name).t("state", A->st == 1 ? "läuft" : A->st == 2 ? "fehler" : "aus").t("error", A->err).n("gain", std::lround(db(A->gain) * 10) / 10.0).b("mute", A->mute).n("delay", A->delayMs).n("follow", A->follow)
        .n("L", std::lround(db(A->pkL))).n("R", std::lround(db(A->pkR))).n("drift", std::lround((A->ratio - 1) * 1e6)).n("xrun", (double)A->ring.xrun).done(); }
    return r.k("list").raw(a + "]").done(); }
  if (c == "amon") {   // dev (ID; "" = Standardgerät), off, gain (dB)
    if (jnum(o, "off", 0)) amonClose();
    else if (o.count("dev")) { amonClose(); CoInitializeEx(nullptr, COINIT_MULTITHREADED); AMon* O = new AMon(); O->id = jstr(o, "dev"); O->name = jstr(o, "name", O->id.empty() ? "Standardgerät" : "Gerät"); O->run = true; { std::lock_guard<std::mutex> l(gAMonM); gAMon = O; } O->th = std::thread(amonThread, O); Sleep(200); }
    std::lock_guard<std::mutex> l(gAMonM); AMon* O = gAMon; if (O && o.count("gain")) O->gain = (float)std::pow(10.0, std::max(-90.0, std::min(12.0, jnum(o, "gain", 0))) / 20);
    if (!O) return r.b("on", false).done();
    return r.b("on", true).t("dev", O->id).t("name", O->name).t("state", O->st == 1 ? "läuft" : O->st == 2 ? "fehler" : "aus").t("error", O->err).n("gain", std::lround(db(O->gain) * 10) / 10.0).n("drift", std::lround((O->ratio - 1) * 1e6)).n("xrun", (double)O->ring.xrun).done(); }
  return JW().b("ok", false).t("error", "unbekannt").done();
}
