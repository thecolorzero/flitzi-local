/* ===== NDI in der Videomaschine: Empfänger als Quellen (4000+k), Sender für Program/Preview/jede Quelle mit Ton aus Summe oder Aux =====
   So, wie NDI es Entwicklern empfiehlt: Die NDI-Laufzeit wird zur Laufzeit geladen (NDIlib_v6_load aus dem Ordner in
   NDI_RUNTIME_DIR_V6 – installiert von NDI Tools, NDI Runtime oder vMix), nicht fest eingebunden. Fehlt sie, läuft alles andere weiter.
   Empfang: UYVY (ohne Alpha) bzw. RGBA (mit Alpha) – die Farbwandlung macht die GPU, wie bei SDI. Ton geht als eigener Kanal in den Mischer.
   Senden: GPU packt UYVY, nach dem Fence wird gelesen, ein eigener Faden pro Sender übergibt Bild und Ton an NDI (Takt wartet nie). */
#pragma once
#include <Processing.NDI.Lib.h>

static const int SRC_NDI0 = 4000, NDI_N = 8, RTV_NDI0 = 260;   // RTV 260–267 Eingänge, 268–275 Sender
static inline bool isNdi(int src) { return src >= SRC_NDI0 && src < SRC_NDI0 + NDI_N; }

/* ---------- Laufzeit laden ---------- */
static const NDIlib_v6* gNdi = nullptr; static int gNdiOk = -1; static std::string gNdiErr, gNdiVer; static std::mutex gNdiLM;
static NDIlib_find_instance_t gNdiFind = nullptr;
static bool ndiLoad() {
  std::lock_guard<std::mutex> l(gNdiLM); if (gNdiOk >= 0) return gNdiOk == 1; gNdiOk = 0;
  std::vector<std::wstring> dirs; wchar_t b[MAX_PATH * 2];
  for (const wchar_t* ev : {L"NDI_RUNTIME_DIR_V6", L"NDI_RUNTIME_DIR_V5"}) { DWORD n = GetEnvironmentVariableW(ev, b, MAX_PATH * 2); if (n > 0 && n < MAX_PATH * 2) dirs.push_back(b); }
  GetModuleFileNameW(nullptr, b, MAX_PATH); { std::wstring d = b; dirs.push_back(d.substr(0, d.find_last_of(L"\\/"))); }
  for (auto& d : dirs) { std::wstring p = d + L"\\Processing.NDI.Lib.x64.dll"; HMODULE h = LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH); if (!h) continue;
    auto ld = (const NDIlib_v6* (*)(void))GetProcAddress(h, "NDIlib_v6_load"); if (!ld) { FreeLibrary(h); continue; }
    const NDIlib_v6* N = ld(); if (!N || !N->initialize()) { gNdiErr = "NDI-Laufzeit lässt sich auf diesem Rechner nicht starten"; continue; }
    gNdi = N; gNdiOk = 1; gNdiVer = N->version ? N->version() : ""; logf("NDI: Laufzeit geladen (%s)", gNdiVer.c_str()); return true; }
  if (gNdiErr.empty()) gNdiErr = "NDI-Laufzeit nicht gefunden – NDI Tools oder NDI Runtime installieren (ndi.link/NDIRedistV6)";
  logf("NDI: %s", gNdiErr.c_str()); return false; }

/* ---------- Empfänger ---------- */
struct NdiIn { int k = 0; std::string src, name; NDIlib_recv_instance_t r = nullptr; std::thread th; std::atomic<bool> run{false}; std::atomic<int> st{0}; std::string err;   // st: 0 aus, 1 wartet auf Signal, 2 läuft, 3 Fehler
  std::mutex m; std::vector<uint8_t> buf; int w = 0, h = 0; bool rgba = false; UINT pitch = 0; bool fresh = false; std::atomic<uint64_t> frames{0}, used{0}; double fps = 0;
  ARing ring; double ratio = 1; std::atomic<float> gain{1}; std::atomic<bool> mute{false}, afv{true}; std::atomic<bool> hasAudio{false};
  // nur Takt-Faden
  Tex yuv, rgb; ID3D12Resource* up[FRAMES] = {}; uint8_t* upMap[FRAMES] = {}; size_t upSize = 0; int upW = 0, upH = 0; bool upRgba = false; int upFmtMix = -1; bool hasImg = false; int srvY = -1, srvR = -1; float pkL = 0, pkR = 0; };
static NdiIn* gNdiIn[NDI_N] = {}; static std::mutex gNdiM;

static void ndiRecvRun(NdiIn* I) {
  std::vector<float> st;
  while (I->run) {
    NDIlib_video_frame_v2_t v; NDIlib_audio_frame_v3_t a; NDIlib_frame_type_e t = gNdi->recv_capture_v3(I->r, &v, &a, nullptr, 200);
    if (t == NDIlib_frame_type_video) {
      bool rg = v.FourCC == NDIlib_FourCC_video_type_RGBA || v.FourCC == NDIlib_FourCC_video_type_RGBX, uy = v.FourCC == NDIlib_FourCC_video_type_UYVY;
      if ((rg || uy) && v.xres > 0 && v.yres > 0 && v.p_data) { UINT rb = (UINT)v.xres * (rg ? 4 : 2); UINT pitch = (rb + 255) & ~255u;
        { std::lock_guard<std::mutex> l(I->m); if (I->buf.size() != (size_t)pitch * v.yres) I->buf.resize((size_t)pitch * v.yres);
          for (int y = 0; y < v.yres; y++) memcpy(I->buf.data() + (size_t)y * pitch, v.p_data + (size_t)y * v.line_stride_in_bytes, rb);
          I->w = v.xres; I->h = v.yres; I->rgba = rg && v.FourCC == NDIlib_FourCC_video_type_RGBA; I->pitch = pitch; I->fresh = true; I->fps = v.frame_rate_D ? (double)v.frame_rate_N / v.frame_rate_D : 0; }
        I->frames++; I->st = 2; }
      gNdi->recv_free_video_v2(I->r, &v); }
    else if (t == NDIlib_frame_type_audio) {
      if (a.FourCC == NDIlib_FourCC_audio_type_FLTP && a.no_samples > 0 && a.no_channels > 0 && a.p_data) {
        const float* L = (const float*)a.p_data; const float* R = a.no_channels > 1 ? (const float*)(a.p_data + a.channel_stride_in_bytes) : L;
        if (a.sample_rate == 48000) { st.resize((size_t)a.no_samples * 2); for (int s = 0; s < a.no_samples; s++) { st[s * 2] = L[s]; st[s * 2 + 1] = R[s]; } }
        else { double rr = (double)a.sample_rate / 48000.0; int n = (int)std::floor(a.no_samples / rr); st.resize((size_t)n * 2);   // selten: anderer Takt → linear auf 48 kHz
          for (int s = 0; s < n; s++) { double p = s * rr; int i = (int)p; double f = p - i; int j = std::min(i + 1, a.no_samples - 1); st[s * 2] = (float)(L[i] * (1 - f) + L[j] * f); st[s * 2 + 1] = (float)(R[i] * (1 - f) + R[j] * f); } }
        I->ring.push(st.data(), st.size() / 2, 48000 / 2); I->hasAudio = true; }
      gNdi->recv_free_audio_v3(I->r, &a); }
    else if (t == NDIlib_frame_type_status_change) { /* Quelle hat Einstellungen geändert – nichts zu tun */ }
    else if (t == NDIlib_frame_type_error) { I->err = "Verbindung verloren"; I->st = 3; Sleep(200); }
  }
}
static std::string ndiInOpen(int k, const std::string& src, const std::string& name) {
  if (k < 0 || k >= NDI_N) return "NDI-Eingang 1–8"; if (!ndiLoad()) return gNdiErr;
  NdiIn* I = new NdiIn(); I->k = k; I->src = src; I->name = name.empty() ? src : name;
  NDIlib_source_t s; s.p_ndi_name = I->src.c_str(); s.p_url_address = nullptr;
  NDIlib_recv_create_v3_t rc; rc.source_to_connect_to = s; rc.color_format = NDIlib_recv_color_format_UYVY_RGBA; rc.bandwidth = NDIlib_recv_bandwidth_highest; rc.allow_video_fields = false; rc.p_ndi_recv_name = "Flitzi Videomaschine";
  I->r = gNdi->recv_create_v3(&rc); if (!I->r) { delete I; return "NDI-Empfänger ließ sich nicht anlegen"; }
  I->st = 1; I->run = true; I->th = std::thread(ndiRecvRun, I);
  NdiIn* old; { std::lock_guard<std::mutex> l(gNdiM); old = gNdiIn[k]; gNdiIn[k] = I; }
  if (old) { old->run = false; if (old->th.joinable()) old->th.join(); gNdi->recv_destroy(old->r); old->r = nullptr; post([old] { runLater([old] { rel(old->yuv.r); rel(old->rgb.r); for (auto& u : old->up) rel(u); srvFree(old->srvY); srvFree(old->srvR); delete old; }); }); }
  logf("NDI-Eingang %d: %s", k + 1, src.c_str()); return ""; }
static void ndiInClose(int k) { if (k < 0 || k >= NDI_N) return; NdiIn* I; { std::lock_guard<std::mutex> l(gNdiM); I = gNdiIn[k]; gNdiIn[k] = nullptr; } if (!I) return;
  I->run = false; if (I->th.joinable()) I->th.join(); if (gNdi && I->r) gNdi->recv_destroy(I->r); I->r = nullptr;
  post([I] { runLater([I] { rel(I->yuv.r); rel(I->rgb.r); for (auto& u : I->up) rel(u); srvFree(I->srvY); srvFree(I->srvR); delete I; }); }); logf("NDI-Eingang %d: geschlossen", k + 1); }

/* im Takt: neues Bild hochladen (ein Kopiervorgang in den Upload-Puffer, Farbwandlung auf der GPU) */
static void ndiTick() {
  for (int k = 0; k < NDI_N; k++) { NdiIn* I = gNdiIn[k]; if (!I) continue; int w, h; bool rg; UINT pitch;
    { std::lock_guard<std::mutex> l(I->m); if (!I->fresh) continue; w = I->w; h = I->h; rg = I->rgba; pitch = I->pitch;
      size_t need = (size_t)pitch * h;
      if (I->upW != w || I->upH != h || I->upRgba != rg || I->upSize < need || I->upFmtMix != (int)gMixFmt) {
        bool hadY = I->yuv.r != nullptr, hadR = I->rgb.r != nullptr; for (auto& u : I->up) relLater(u); relLater(I->yuv.r); relLater(I->rgb.r); if (hadY || I->srvY < 0) I->srvY = srvRenew(I->srvY); if (hadR || I->srvR < 0) I->srvR = srvRenew(I->srvR); if (I->srvY < 0 || I->srvR < 0) { I->fresh = false; continue; }
        if (!rg) { mkTex(I->yuv, w / 2, h, I->srvY, -1, D3D12_RESOURCE_STATE_COPY_DEST); mkTex(I->rgb, w, h, I->srvR, RTV_NDI0 + k, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); }
        else mkTex(I->rgb, w, h, I->srvR, -1, D3D12_RESOURCE_STATE_COPY_DEST);
        for (int s = 0; s < FRAMES; s++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = need; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
          if (SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&I->up[s]))) { D3D12_RANGE none = {0, 0}; I->up[s]->Map(0, &none, (void**)&I->upMap[s]); } }
        I->upW = w; I->upH = h; I->upRgba = rg; I->upSize = need; I->upFmtMix = (int)gMixFmt; logf("NDI-Eingang %d: %dx%d %s", k + 1, w, h, rg ? "RGBA (mit Alpha)" : "UYVY → GPU-Wandlung"); }
      if (!I->upMap[fi]) { I->fresh = false; continue; } memcpy(I->upMap[fi], I->buf.data(), need); I->fresh = false; }
    I->used++; Tex& T = rg ? I->rgb : I->yuv; barrier(T.r, T.st, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = T.r; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION sl = {}; sl.pResource = I->up[fi]; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; sl.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)(rg ? w : w / 2), (UINT)h, 1, pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &sl, nullptr); barrier(T.r, T.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (!rg) { barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_RENDER_TARGET); draw(rtv(I->rgb.rtv), w, h, I->yuv.srv, psoYuv, 0, 0, 1, 1, 1, -1, (float)w); barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
    I->hasImg = true; }
}
static Tex* ndiTex(int src) { if (!isNdi(src)) return nullptr; NdiIn* I = gNdiIn[src - SRC_NDI0]; return I && I->hasImg && I->rgb.r ? &I->rgb : nullptr; }
static void ndiMix(int N, float (*vis)(int)) {   // Ton der NDI-Eingänge über die Kanalzüge in den Mischer (vor busFinish)
  std::vector<float> t((size_t)N * 2);
  for (int k = 0; k < NDI_N; k++) { NdiIn* I = gNdiIn[k]; if (!I || !I->hasAudio) continue; I->ring.pull(t.data(), N, (size_t)N * 3, I->ratio);
    float g = I->mute ? 0.f : I->gain.load(); if (I->afv) g *= std::min(1.f, vis(SRC_NDI0 + k));
    float pl = 0, pr = 0; for (int s = 0; s < N; s++) { pl = std::max(pl, std::fabs(t[s * 2] * g)); pr = std::max(pr, std::fabs(t[s * 2 + 1] * g)); }
    busIn(SRC_NDI0 + k, t.data(), N, g); I->pkL = std::max(pl, I->pkL * 0.85f); I->pkR = std::max(pr, I->pkR * 0.85f); } }

/* ---------- Sender ---------- */
struct NdiOut { Crop crop; int id = 0; std::string name; int src = 0; int abus = -1; NDIlib_send_instance_t s = nullptr; bool dead = false; int w = 0, h = 0;   // abus: -1 Summe, 0–3 Aux 1–4 (z. B. N-1 für den Videocall)
  DOut dly; Tex uyvy; ID3D12Resource* rb[FRAMES] = {}; bool rbFull[FRAMES] = {}; UINT pitch = 0;
  std::mutex m; std::condition_variable cv; std::deque<std::vector<uint8_t>*> q; std::vector<std::vector<uint8_t>*> pool; std::deque<float> aq; std::atomic<bool> run{true}; std::thread th;
  std::atomic<uint64_t> sent{0}, dropped{0}; std::atomic<int> conns{0}; };
static std::map<int, NdiOut*> gNdiOut; static std::mutex gNdiOutM;   // Liste: Steuerkanal legt an/entfernt, der Takt liest – immer unter gNdiOutM
static void ndiSendRun(NdiOut* O) {
  std::vector<float> pl; int64_t lastConn = 0;
  while (O->run) {
    std::vector<uint8_t>* b = nullptr; std::vector<float> au;
    { std::unique_lock<std::mutex> l(O->m); O->cv.wait_for(l, std::chrono::milliseconds(100), [&] { return !O->run || !O->q.empty(); }); if (!O->run) break;
      if (!O->q.empty()) { b = O->q.front(); O->q.pop_front(); } au.assign(O->aq.begin(), O->aq.end()); O->aq.clear(); }
    if (!au.empty()) { int n = (int)(au.size() / 2); pl.resize((size_t)n * 2); for (int s = 0; s < n; s++) { pl[s] = au[s * 2]; pl[n + s] = au[s * 2 + 1]; }
      NDIlib_audio_frame_v3_t a; a.sample_rate = 48000; a.no_channels = 2; a.no_samples = n; a.FourCC = NDIlib_FourCC_audio_type_FLTP; a.p_data = (uint8_t*)pl.data(); a.channel_stride_in_bytes = n * 4; gNdi->send_send_audio_v3(O->s, &a); }
    if (b) { NDIlib_video_frame_v2_t v; v.xres = O->w; v.yres = O->h; v.FourCC = NDIlib_FourCC_video_type_UYVY; v.frame_rate_N = (int)gFpsN; v.frame_rate_D = (int)gFpsD; v.picture_aspect_ratio = (float)O->w / O->h;
      v.frame_format_type = NDIlib_frame_format_type_progressive; v.p_data = b->data(); v.line_stride_in_bytes = O->w * 2; gNdi->send_send_video_v2(O->s, &v); O->sent++;
      { std::lock_guard<std::mutex> l(O->m); O->pool.push_back(b); } }
    int64_t now = (int64_t)GetTickCount64(); if (now - lastConn > 1000) { lastConn = now; O->conns = gNdi->send_get_no_connections(O->s, 0); } }
}
static std::string ndiOutOpen(int id, const std::string& name, int src, int abus) {
  if (!ndiLoad()) return gNdiErr; { std::lock_guard<std::mutex> l(gNdiOutM); if (gNdiOut.count(id)) return "Sender gibt es schon"; }
  NdiOut* O = new NdiOut(); O->id = id; O->name = name.empty() ? "Flitzi Program" : name; O->src = src; O->abus = std::max(-1, std::min(3, abus));
  NDIlib_send_create_t sc; sc.p_ndi_name = O->name.c_str(); sc.p_groups = nullptr; sc.clock_video = false; sc.clock_audio = false;   // Takt kommt von der Maschine
  O->s = gNdi->send_create(&sc); if (!O->s) { delete O; return "NDI-Sender ließ sich nicht anlegen (Name schon vergeben?)"; }
  for (int i = 0; i < 4; i++) O->pool.push_back(new std::vector<uint8_t>());
  O->th = std::thread(ndiSendRun, O); { std::lock_guard<std::mutex> l(gNdiOutM); gNdiOut[id] = O; } logf("NDI-Sender %d: „%s“ (Quelle %d, Ton %s)", id, O->name.c_str(), src, O->abus < 0 ? "Summe" : ("Aux " + std::to_string(O->abus + 1)).c_str()); return ""; }
static void ndiOutClose(int id) { NdiOut* O = nullptr; { std::lock_guard<std::mutex> l(gNdiOutM); auto it = gNdiOut.find(id); if (it == gNdiOut.end()) return; O = it->second; gNdiOut.erase(it); }
  post([O] { relLater(O->uyvy.r); for (auto& r : O->rb) relLater(r);   // GPU-Teil im Takt, Faden und NDI-Sender daneben abbauen (Takt wartet nicht)
    std::thread([O] { O->run = false; O->cv.notify_all(); if (O->th.joinable()) O->th.join(); gNdi->send_destroy(O->s); for (auto* b : O->q) delete b; for (auto* b : O->pool) delete b; delete O; }).detach(); });
  logf("NDI-Sender %d: geschlossen", id); }
static void ndiRecord() {   // nach compose: Quelle als UYVY packen und in den Lese-Puffer dieses Platzes kopieren
  std::lock_guard<std::mutex> lk(gNdiOutM); for (auto& kv : gNdiOut) { NdiOut* O = kv.second; if (O->dead || O->conns <= 0) continue; Tex* S = srcTex(O->src, 0, O->dly); if (!S) continue;
    Crop cf = O->crop; cf.mode = 1; int w = std::max(2, (int)std::lround(S->w * std::min(1.f, cf.w))) & ~1, h = std::max(2, (int)std::lround(S->h * std::min(1.f, cf.h))) & ~1;   // Sender hat genau die Größe seines Ausschnitts (1:1)
    if (O->w != w || O->h != h || !O->uyvy.r) { relLater(O->uyvy.r); for (auto& r : O->rb) relLater(r); mkTex(O->uyvy, w / 2, h, -1, RTV_NDI0 + NDI_N + (O->id % 8), D3D12_RESOURCE_STATE_RENDER_TARGET);
      O->pitch = ((UINT)w * 2 + 255) & ~255u; for (int s = 0; s < FRAMES; s++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)O->pitch * h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&O->rb[s]); O->rbFull[s] = false; }
      O->w = w; O->h = h; }
    barrier(O->uyvy.r, O->uyvy.st, D3D12_RESOURCE_STATE_RENDER_TARGET); packDraw(O->uyvy, S, false, w / 2, w, h, &cf); barrier(O->uyvy.r, O->uyvy.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION sl = {}; sl.pResource = O->uyvy.r; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION dl = {}; dl.pResource = O->rb[fi]; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)(w / 2), (UINT)h, 1, O->pitch};
    cl->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr); O->rbFull[fi] = true; }
}
static void ndiSend() {   // nach dem Fence dieses Platzes: lesen und an den Sender-Faden geben (fehlt ein freier Puffer, wird das Bild ausgelassen – nie warten)
  std::lock_guard<std::mutex> lk(gNdiOutM); for (auto& kv : gNdiOut) { NdiOut* O = kv.second; if (!O->rbFull[fi]) continue; O->rbFull[fi] = false;
    std::vector<uint8_t>* b = nullptr; { std::lock_guard<std::mutex> l(O->m); if (!O->pool.empty()) { b = O->pool.back(); O->pool.pop_back(); } } if (!b) { O->dropped++; continue; }
    uint8_t* p = nullptr; size_t rb = (size_t)O->w * 2; D3D12_RANGE r = {0, (SIZE_T)O->pitch * O->h};
    if (SUCCEEDED(O->rb[fi]->Map(0, &r, (void**)&p))) { b->resize(rb * O->h); for (int y = 0; y < O->h; y++) memcpy(b->data() + y * rb, p + (size_t)y * O->pitch, rb); D3D12_RANGE none = {0, 0}; O->rb[fi]->Unmap(0, &none); }
    { std::lock_guard<std::mutex> l(O->m); O->q.push_back(b); } O->cv.notify_one(); }
}
static void ndiAudio(const float* M, int N) {   // aus amixTick: Summe oder Aux an jeden Sender (höchstens 1 s Vorrat)
  std::lock_guard<std::mutex> lk(gNdiOutM); for (auto& kv : gNdiOut) { NdiOut* O = kv.second; if (O->conns <= 0) continue; const float* X = O->abus < 0 ? M : (gAuxOut[O->abus].size() >= (size_t)N * 2 ? gAuxOut[O->abus].data() : nullptr); if (!X) continue;
    std::lock_guard<std::mutex> l(O->m); for (int s = 0; s < N * 2; s++) O->aq.push_back(X[s]); while (O->aq.size() > 96000) O->aq.pop_front(); } }

/* ---------- Steuerbefehle ---------- */
static std::string ndiHandle(const std::string& c, const JObj& o) {
  if (c == "ndilist") { if (!ndiLoad()) return JW().b("ok", true).b("avail", false).t("error", gNdiErr).done();
    if (!gNdiFind) { NDIlib_find_create_t fc; fc.show_local_sources = true; fc.p_groups = nullptr; fc.p_extra_ips = nullptr; gNdiFind = gNdi->find_create_v2(&fc); }
    uint32_t n = 0; const NDIlib_source_t* S = gNdiFind ? gNdi->find_get_current_sources(gNdiFind, &n) : nullptr; std::string a = "[";
    for (uint32_t i = 0; i < n; i++) { if (i) a += ","; std::string nm = S[i].p_ndi_name ? S[i].p_ndi_name : ""; bool own = false; std::lock_guard<std::mutex> lk(gNdiOutM); for (auto& kv : gNdiOut) if (nm.find("(" + kv.second->name + ")") != std::string::npos) own = true; a += JW().t("name", nm).b("own", own).done(); }
    return JW().b("ok", true).b("avail", true).t("version", gNdiVer).k("sources").raw(a + "]").done(); }
  if (c == "ndiin") { int k = (int)jnum(o, "k", -1); if (k < 0 || k >= NDI_N) return JW().b("ok", false).t("error", "NDI-Eingang 1–8").done();
    if (o.count("src")) { std::string s = jstr(o, "src"); if (s.empty()) ndiInClose(k); else { std::string e = ndiInOpen(k, s, jstr(o, "name")); if (!e.empty()) return JW().b("ok", false).t("error", e).done(); } }
    NdiIn* I = gNdiIn[k]; if (I) { if (o.count("gain")) I->gain = (float)std::pow(10.0, std::max(-90.0, std::min(24.0, jnum(o, "gain", 0))) / 20); if (o.count("mute")) I->mute = jnum(o, "mute", 0) != 0; if (o.count("afv")) I->afv = jnum(o, "afv", 1) != 0; }
    return JW().b("ok", true).n("src", SRC_NDI0 + k).done(); }
  if (c == "ndiout") { int id = (int)jnum(o, "out", 0); if (jnum(o, "close", 0)) { ndiOutClose(id); return JW().b("ok", true).done(); }
    { std::lock_guard<std::mutex> lk(gNdiOutM); auto it = gNdiOut.find(id); if (it != gNdiOut.end()) { if (o.count("src")) it->second->src = (int)jnum(o, "src", 0); if (o.count("audio")) it->second->abus = std::max(-1, std::min(3, (int)jnum(o, "audio", -1))); return JW().b("ok", true).done(); } }
    std::string e = ndiOutOpen(id, jstr(o, "name"), (int)jnum(o, "src", 0), (int)jnum(o, "audio", -1)); return e.empty() ? JW().b("ok", true).n("out", id).done() : JW().b("ok", false).t("error", e).done(); }
  if (c == "ndistate") { std::string a = "["; bool f = true;
    for (int k = 0; k < NDI_N; k++) { NdiIn* I = gNdiIn[k]; if (!I) continue; if (!f) a += ","; f = false; int st = I->st;
      a += JW().n("k", k).n("src", SRC_NDI0 + k).t("name", I->name).t("source", I->src).t("state", st == 2 ? "läuft" : st == 1 ? "wartet auf Signal" : st == 3 ? "fehler" : "aus").t("error", I->err).n("w", I->w).n("h", I->h).n("fps", std::lround(I->fps * 100) / 100.0)
        .n("frames", (double)I->frames).b("audio", I->hasAudio).n("L", std::lround(20 * std::log10(std::max(1e-6f, I->pkL)))).n("R", std::lround(20 * std::log10(std::max(1e-6f, I->pkR)))).n("gain", std::lround(20 * std::log10(std::max(1e-6f, I->gain.load())) * 10) / 10.0).b("mute", I->mute).b("afv", I->afv).done(); }
    std::string b = "["; f = true; std::lock_guard<std::mutex> lk(gNdiOutM); for (auto& kv : gNdiOut) { NdiOut* O = kv.second; if (!f) b += ","; f = false; b += JW().n("out", O->id).t("name", O->name).n("src", O->src).k("crop").raw(cropJson(O->crop)).n("audio", O->abus).n("conns", O->conns).n("sent", (double)O->sent).n("dropped", (double)O->dropped).done(); }
    return JW().b("ok", true).b("avail", gNdiOk == 1).t("error", gNdiOk == 0 ? gNdiErr : "").k("ins").raw(a + "]").k("outs").raw(b + "]").done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
