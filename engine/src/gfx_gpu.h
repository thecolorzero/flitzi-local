// ===== Grafik-Ebene über die Grafikkarte (geteilte Textur aus Chromium, ohne CPU-Kopie) =====
// Die Grafik-Seite (HTML-Vorlagen, Bauchbinden, Umfragen …) rendert offscreen in eine D3D11-Textur mit NT-Handle.
// Die App schickt den Handle über den Steuerkanal; die Maschine übernimmt ihn (DuplicateHandle aus dem App-Prozess),
// kopiert das Bild auf einer eigenen Kopier-Warteschlange in einen von 4 Zwischenpuffern und meldet „fertig“ –
// danach gibt die App die Textur sofort an Chromium zurück. Der Takt nimmt bei jedem Bild den neuesten fertigen Puffer.
// So bestimmt die Maschine den Takt (wie bei CasparCG/Aximmetry), nicht der Browser.
#pragma once
static std::atomic<DWORD> gParentPid{0}; static std::atomic<bool> gDetached{false};
struct GGpu { bool init = false, failed = false; std::string err; ID3D12CommandQueue* q = nullptr; ID3D12CommandAllocator* al = nullptr; ID3D12GraphicsCommandList* cl = nullptr;
  ID3D12Fence* f = nullptr; HANDLE ev = nullptr; UINT64 fv = 0; HANDLE parent = nullptr;
  Tex mid[4]; DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN; int w = 0, h = 0; std::atomic<UINT64> used[4] = {}; std::mutex m; int latest = -1, drawn = -1; uint64_t frames = 0, fails = 0; double copyMs = 0;
  std::atomic<bool> on{false}; int srvB[4] = {-1, -1, -1, -1}; };
static GGpu gGG, gGG2;   // gGG2: Vorschau-Grafik für die PVW-Kachel im Multiview (Runde 7)
static const int SRV_GG0 = 220, RTV_GFX = 62;   // SRV 220–223: Zwischenpuffer

static bool ggInit(GGpu& gGG = ::gGG) {
  if (gGG.init) return !gGG.failed; gGG.init = true;
  D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = D3D12_COMMAND_LIST_TYPE_COPY;
  if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&gGG.q)) || FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, __uuidof(ID3D12CommandAllocator), (void**)&gGG.al))
    || FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, gGG.al, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&gGG.cl)) || FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&gGG.f))) {
    gGG.failed = true; gGG.err = "Kopier-Warteschlange nicht verfügbar"; return false; }
  gGG.cl->Close(); gGG.ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (gParentPid) gGG.parent = OpenProcess(PROCESS_DUP_HANDLE, FALSE, gParentPid);
  logf(&gGG == &::gGG2 ? "Vorschau-Grafik (Multiview): GPU-Weg bereit" : "Grafik-Ebene: GPU-Weg bereit"); return true; }

static bool ggMid(DXGI_FORMAT fmt, int w, int h, GGpu& gGG = ::gGG) {   // Zwischenpuffer im Format der Chromium-Textur (Kopieren braucht gleiches Format)
  if (gGG.fmt == fmt && gGG.w == w && gGG.h == h && gGG.mid[0].r) return true;
  for (int k = 0; k < 4; k++) { relLater(gGG.mid[k].r); gGG.mid[k] = Tex(); gGG.used[k] = 0; }
  for (int k = 0; k < 4; k++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = (UINT64)w; d.Height = (UINT)h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = fmt; d.SampleDesc.Count = 1;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, __uuidof(ID3D12Resource), (void**)&gGG.mid[k].r))) return false;
    gGG.mid[k].w = w; gGG.mid[k].h = h; gGG.mid[k].st = D3D12_RESOURCE_STATE_COMMON; int sv0 = SRV_GG0 + k; if (&gGG != &::gGG) { if (gGG.srvB[k] < 0) gGG.srvB[k] = srvAlloc(); if (gGG.srvB[k] < 0) return false; sv0 = gGG.srvB[k]; } gGG.mid[k].srv = sv0;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv = {}; sv.Format = fmt; sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(gGG.mid[k].r, &sv, srvCpu(sv0)); }
  gGG.fmt = fmt; gGG.w = w; gGG.h = h; gGG.latest = gGG.drawn = -1; logf("%s (GPU): %dx%d, Format %d", &gGG == &::gGG ? "Grafik-Ebene" : "Vorschau-Grafik", w, h, (int)fmt); return true; }

// aus dem Steuerkanal: Handle übernehmen, kopieren, fertig melden
// Grafik als eigener Prozess (Architektur B): der Handle kommt aus dem Grafik-Prozess, nicht aus der App – Prozess-Handle je pid merken
static std::mutex gGGpM; static DWORD gGGpPid = 0; static HANDLE gGGpH = nullptr;
static HANDLE ggSrcProc(DWORD pid) { if (!pid) return gGG.parent; std::lock_guard<std::mutex> l(gGGpM); if (pid == gGGpPid && gGGpH) return gGGpH;
  if (gGGpH) CloseHandle(gGGpH); gGGpH = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid); gGGpPid = gGGpH ? pid : 0; if (gGGpH) logf("Grafik-Ebene: Grafik-Prozess %lu angebunden", (unsigned long)pid); return gGGpH; }
static std::string ggFrame(double hv, int cx, int cy, int cw, int ch, DWORD srcPid = 0, int layer = 0) {
  GGpu& gGG = layer == 1 ? ::gGG2 : ::gGG;
  if (!ggInit(gGG)) return JW().b("ok", false).t("error", gGG.err).b("fallback", true).done();
  double t0 = qnow(); HANDLE mine = nullptr; HANDLE from = ggSrcProc(srcPid); if (!from) return JW().b("ok", false).t("error", "Grafik-Prozess nicht erreichbar").b("fallback", true).done();
  if (!DuplicateHandle(from, (HANDLE)(uintptr_t)(uint64_t)hv, GetCurrentProcess(), &mine, 0, FALSE, DUPLICATE_SAME_ACCESS)) { gGG.fails++; return JW().b("ok", false).t("error", "Handle nicht übernehmbar").b("fallback", gGG.frames == 0).done(); }
  ID3D12Resource* sh = nullptr; HRESULT hr = dev->OpenSharedHandle(mine, __uuidof(ID3D12Resource), (void**)&sh); CloseHandle(mine);
  if (FAILED(hr) || !sh) { gGG.fails++; return JW().b("ok", false).t("error", "geteilte Textur lässt sich nicht öffnen (andere Grafikkarte?)").b("fallback", gGG.frames == 0).done(); }
  D3D12_RESOURCE_DESC sd = sh->GetDesc(); int W = ENGS_W(), H = ENGS_H();
  if (!ggMid(sd.Format, W, H, gGG)) { sh->Release(); return JW().b("ok", false).t("error", "Zwischenpuffer").b("fallback", true).done(); }
  int slot = -1; { std::lock_guard<std::mutex> l(gGG.m); for (int k = 0; k < 4; k++) if (k != gGG.latest && fence->GetCompletedValue() >= gGG.used[k]) { slot = k; break; } }
  if (slot < 0) { sh->Release(); return JW().b("ok", true).b("skipped", true).done(); }   // alle Puffer gerade in Arbeit: Bild auslassen (der Takt nimmt das vorige)
  gGG.al->Reset(); gGG.cl->Reset(gGG.al, nullptr);
  int x0 = std::max(0, cx), y0 = std::max(0, cy), w = std::min((int)sd.Width - x0, cw > 0 ? cw : (int)sd.Width), h = std::min((int)sd.Height - y0, ch > 0 ? ch : (int)sd.Height); w = std::min(w, W); h = std::min(h, H);
  D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = gGG.mid[slot].r; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = sh; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; D3D12_BOX box = {(UINT)x0, (UINT)y0, 0, (UINT)(x0 + w), (UINT)(y0 + h), 1};
  gGG.cl->CopyTextureRegion(&dst, 0, 0, 0, &src, &box); gGG.cl->Close(); ID3D12CommandList* L[] = {gGG.cl}; gGG.q->ExecuteCommandLists(1, L);
  gGG.q->Signal(gGG.f, ++gGG.fv); if (gGG.f->GetCompletedValue() < gGG.fv) { gGG.f->SetEventOnCompletion(gGG.fv, gGG.ev); WaitForSingleObject(gGG.ev, 100); }
  sh->Release();
  { std::lock_guard<std::mutex> l(gGG.m); gGG.latest = slot; } gGG.frames++; gGG.on = true; double ms = (qnow() - t0) * 1000; gGG.copyMs = gGG.copyMs * 0.95 + ms * 0.05;
  return JW().b("ok", true).n("ms", std::lround(ms * 100) / 100.0).done(); }

// im Takt (aus gfxUpload): neuesten Puffer in die Grafik-Textur zeichnen (Kanalfolge wie beim CPU-Weg)
static bool ggTick() {
  if (!gGG.on) return false; int idx; { std::lock_guard<std::mutex> l(gGG.m); idx = gGG.latest; } if (idx < 0) return gG.has;
  if (gG.tex.w != gGG.w || gG.tex.h != gGG.h || gG.tex.rtv < 0) { mkTex(gG.tex, gGG.w, gGG.h, SRV_GFX, RTV_GFX, D3D12_RESOURCE_STATE_RENDER_TARGET); gG.w = gGG.w; gG.h = gGG.h; }
  if (idx == gGG.drawn) return true;
  Tex& M = gGG.mid[idx]; barrier(M.r, M.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(gG.tex.r, gG.tex.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  draw(rtv(gG.tex.rtv), gGG.w, gGG.h, M.srv, psoSwz, 0, 0, 1, 1, 1, -1, 0);
  barrier(gG.tex.r, gG.tex.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(M.r, M.st, D3D12_RESOURCE_STATE_COMMON);
  gGG.used[idx] = fenceVal + 1;   // dieses Bild bekommt beim Absenden fenceVal+1
  gGG.drawn = idx; gG.has = true; return true; }

// ===== Vorschau-Grafik (Ebene 1) für die PVW-Kachel im Multiview (Runde 7) =====
// Zweite Grafik-Seite im Grafik-Prozess zeigt, wie das Programm nach TAKE aussähe (Vorschau-Grafik fertig eingeblendet).
// Sie wirkt nur auf die PVW-Kacheln der Multiviews – Programm, SDI, Clean Feed und Aufnahme bleiben unberührt.
struct PvGfx { Tex tex; int srv = -1; bool has = false; int drawn = -1; double last = 0; };
static PvGfx gPG; static const int RTV_PVG = 440;
static bool ggTickPv() {
  if (!gGG2.on) return false; int idx; { std::lock_guard<std::mutex> l(gGG2.m); idx = gGG2.latest; } if (idx < 0) return false;
  if (gPG.srv < 0) gPG.srv = srvAlloc(); if (gPG.srv < 0) return false;
  if (gPG.tex.w != gGG2.w || gPG.tex.h != gGG2.h || !gPG.tex.r) { if (!mkTex(gPG.tex, gGG2.w, gGG2.h, gPG.srv, RTV_PVG, D3D12_RESOURCE_STATE_RENDER_TARGET)) return false; gPG.drawn = -1; }
  if (idx == gPG.drawn) return gPG.has;
  Tex& M = gGG2.mid[idx]; barrier(M.r, M.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(gPG.tex.r, gPG.tex.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  draw(rtv(RTV_PVG), gGG2.w, gGG2.h, M.srv, psoSwz, 0, 0, 1, 1, 1, -1, 0);
  barrier(gPG.tex.r, gPG.tex.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(M.r, M.st, D3D12_RESOURCE_STATE_COMMON);
  gGG2.used[idx] = fenceVal + 1; gPG.drawn = idx; gPG.has = true; gPG.last = qnow(); return true; }
