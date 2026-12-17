// Flitzi Videomaschine – Kern. Siehe engine.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <map>
#include <deque>
#include <functional>
#include <cmath>
#include <cstring>
#include "DeckLinkAPI.h"
#include "engine.h"

namespace fz {
namespace {

template <class T> void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
std::string narrow(const wchar_t* w) { if (!w) return ""; int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr); std::string s(n > 0 ? n - 1 : 0, '\0'); if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr); return s; }
std::string bstr(BSTR b) { std::string s = narrow(b); if (b) SysFreeString(b); return s; }

std::mutex gErrM; std::string gErr;
void setErr(const std::string& e) { std::lock_guard<std::mutex> l(gErrM); gErr = e; }

/* ---------- Eingang ---------- */
struct In;
class Cb : public IDeckLinkInputCallback {
 public:
  explicit Cb(In* in) : in_(in) {}
  virtual ~Cb() {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
  ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
  HRESULT STDMETHODCALLTYPE VideoInputFormatChanged(BMDVideoInputFormatChangedEvents ev, IDeckLinkDisplayMode* mode, BMDDetectedVideoInputFormatFlags) override;
  HRESULT STDMETHODCALLTYPE VideoInputFrameArrived(IDeckLinkVideoInputFrame* v, IDeckLinkAudioInputPacket*) override;
 private:
  In* in_; std::atomic<ULONG> ref_{1};
};

struct In {
  IDeckLink* dl = nullptr; IDeckLinkInput* in = nullptr; Cb* cb = nullptr; std::string name;
  std::mutex m; std::vector<uint8_t> buf; int w = 0, h = 0; long row = 0; bool fresh = false; bool signal = false;
  std::atomic<uint64_t> frames{0}; std::string mode, status = "zu", err; double fps = 0; bool open = false; BMDDisplayMode cur = (BMDDisplayMode)0;
  uint64_t lastFrames = 0; double rate = 0;
  // nur Render-Faden
  ID3D11Texture2D* yuv = nullptr; ID3D11ShaderResourceView* yuvSrv = nullptr;
  ID3D11Texture2D* rgb = nullptr; ID3D11RenderTargetView* rgbRtv = nullptr; ID3D11ShaderResourceView* rgbSrv = nullptr;
  int tw = 0, th = 0; bool hasImg = false;
};

HRESULT Cb::VideoInputFormatChanged(BMDVideoInputFormatChangedEvents ev, IDeckLinkDisplayMode* mode, BMDDetectedVideoInputFormatFlags) {
  if (!mode || !in_->in || !(ev & bmdVideoInputDisplayModeChanged)) return S_OK;
  BMDDisplayMode m = mode->GetDisplayMode(); if (m == in_->cur) return S_OK;
  in_->in->PauseStreams();
  if (in_->in->EnableVideoInput(m, bmdFormat8BitYUV, bmdVideoInputEnableFormatDetection) == S_OK) {
    BMDTimeValue d = 0; BMDTimeScale sc = 0; mode->GetFrameRate(&d, &sc);
    BSTR n = nullptr; mode->GetName(&n);
    std::lock_guard<std::mutex> l(in_->m); in_->cur = m; in_->fps = d > 0 ? (double)sc / (double)d : 0; in_->mode = bstr(n);
  }
  in_->in->FlushStreams(); in_->in->StartStreams();
  return S_OK;
}
HRESULT Cb::VideoInputFrameArrived(IDeckLinkVideoInputFrame* v, IDeckLinkAudioInputPacket*) {
  if (!v) return S_OK;
  bool sig = !(v->GetFlags() & bmdFrameHasNoInputSource);
  void* p = nullptr; long w = v->GetWidth(), h = v->GetHeight(), rb = v->GetRowBytes();
  if (sig && v->GetBytes(&p) == S_OK && p) {
    std::lock_guard<std::mutex> l(in_->m);
    size_t n = (size_t)rb * (size_t)h; if (in_->buf.size() != n) in_->buf.resize(n);
    memcpy(in_->buf.data(), p, n); in_->w = (int)w; in_->h = (int)h; in_->row = rb; in_->fresh = true;
  }
  in_->signal = sig; in_->frames++;
  return S_OK;
}

/* ---------- Fenster ---------- */
struct Win { int id = 0, monitor = 0, which = 0; HWND hwnd = nullptr; IDXGISwapChain1* sc = nullptr; ID3D11RenderTargetView* rtv = nullptr; int w = 0, h = 0; bool dead = false; };

/* ---------- Zustand ---------- */
struct Tex { ID3D11Texture2D* t = nullptr; ID3D11RenderTargetView* rtv = nullptr; ID3D11ShaderResourceView* srv = nullptr; int w = 0, h = 0; };
struct Thumb { int which = 0, w = 0, h = 0; Tex rt; ID3D11Texture2D* staging = nullptr; std::vector<uint8_t> data; bool ready = false; uint64_t asked = 0; };

std::atomic<bool> gRun{false};
std::thread gThread;
std::mutex gCmdM; std::deque<std::function<void()>> gCmds;
std::vector<In*> gIn; std::mutex gInM;
int gW = 1920, gH = 1080, gFpsN = 50, gFpsD = 1;
std::atomic<int> gPgm{SRC_BLACK}, gPvw{SRC_BLACK};
// Übergang (nur Render-Faden)
int tFrom = SRC_BLACK, tTo = SRC_BLACK, tKind = CUT; double tDur = 0, tT0 = 0; bool tOn = false;
std::mutex gStatM; Stats gStats;
std::map<int, Win*> gWins; std::atomic<int> gWinId{0};
std::mutex gThM; std::map<int, Thumb*> gTh;
std::atomic<uint64_t> gTick{0};

ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; IDXGIFactory2* fac = nullptr;
ID3D11VertexShader* vs = nullptr; ID3D11PixelShader* psYuv = nullptr; ID3D11PixelShader* psTex = nullptr; ID3D11PixelShader* psBars = nullptr;
ID3D11Buffer* cbuf = nullptr; ID3D11SamplerState* smpLin = nullptr; ID3D11SamplerState* smpPt = nullptr; ID3D11BlendState* blend = nullptr; ID3D11RasterizerState* rast = nullptr;
Tex pgm, pvw;

const char* HLSL = R"(
cbuffer P : register(b0) { float4 rect; float4 uvr; float alpha; float wipe; float srcW; float pad; };
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs_main(uint id : SV_VertexID) { float2 q = float2(id & 1, id >> 1); V o; o.uv = uvr.xy + q * uvr.zw; float2 p = rect.xy + q * rect.zw; o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1); return o; }
Texture2D tx : register(t0); SamplerState sl : register(s0); SamplerState sp : register(s1);
float4 ps_tex(V i) : SV_Target { if (wipe >= 0 && i.uv.x > wipe) discard; float4 c = tx.Sample(sl, i.uv); return float4(c.rgb, c.a * alpha); }
float4 ps_yuv(V i) : SV_Target {
  float W = srcW; float x = i.uv.x * W; float2 uv2 = float2((floor(x * 0.5) + 0.5) / (W * 0.5), i.uv.y);
  float4 u = tx.Sample(sp, uv2); /* UYVY: r=U g=Y0 b=V a=Y1 */
  float y = (fmod(floor(x), 2) < 1 ? u.g : u.a);
  y = (y * 255 - 16) / 219; float cb = (u.r * 255 - 128) / 224; float cr = (u.b * 255 - 128) / 224;
  float3 rgb = float3(y + 1.5748 * cr, y - 0.1873 * cb - 0.4681 * cr, y + 1.8556 * cb);
  return float4(saturate(rgb), 1);
}
float4 ps_bars(V i) : SV_Target {
  int k = min(6, (int)(i.uv.x * 7)); float3 c = float3(.75, .75, .75);
  if (k == 1) c = float3(.75, .75, 0); else if (k == 2) c = float3(0, .75, .75); else if (k == 3) c = float3(0, .75, 0);
  else if (k == 4) c = float3(.75, 0, .75); else if (k == 5) c = float3(.75, 0, 0); else if (k == 6) c = float3(0, 0, .75);
  if (i.uv.y > 0.75) c = (fmod(floor(i.uv.x * 16), 2) < 1) ? float3(1, 1, 1) : float3(.1, .1, .1);
  return float4(c, 1);
}
)";
struct CB { float rect[4]; float uvr[4]; float alpha, wipe, srcW, pad; };

bool compile(const char* entry, const char* prof, ID3DBlob** out) {
  ID3DBlob* e = nullptr; HRESULT hr = D3DCompile(HLSL, strlen(HLSL), "fz", nullptr, nullptr, entry, prof, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &e);
  if (FAILED(hr)) { setErr(std::string("Shader: ") + (e ? (const char*)e->GetBufferPointer() : "?")); rel(e); return false; } rel(e); return true;
}
bool mkTex(Tex& t, int w, int h, DXGI_FORMAT f = DXGI_FORMAT_R8G8B8A8_UNORM) {
  rel(t.srv); rel(t.rtv); rel(t.t); D3D11_TEXTURE2D_DESC d = {}; d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = f; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&d, nullptr, &t.t))) return false; dev->CreateRenderTargetView(t.t, nullptr, &t.rtv); dev->CreateShaderResourceView(t.t, nullptr, &t.srv); t.w = w; t.h = h; return true;
}
void draw(ID3D11RenderTargetView* rtv, int rw, int rh, ID3D11ShaderResourceView* srv, ID3D11PixelShader* ps, float x, float y, float w, float h, float alpha, float wipe, float srcW) {
  D3D11_VIEWPORT vp = {0, 0, (float)rw, (float)rh, 0, 1}; ctx->RSSetViewports(1, &vp); ctx->OMSetRenderTargets(1, &rtv, nullptr);
  CB c = {{x, y, w, h}, {0, 0, 1, 1}, alpha, wipe, srcW, 0}; ctx->UpdateSubresource(cbuf, 0, nullptr, &c, 0, 0);
  ctx->VSSetShader(vs, nullptr, 0); ctx->VSSetConstantBuffers(0, 1, &cbuf); ctx->PSSetShader(ps, nullptr, 0); ctx->PSSetConstantBuffers(0, 1, &cbuf);
  ID3D11SamplerState* ss[2] = {smpLin, smpPt}; ctx->PSSetSamplers(0, 2, ss); ctx->PSSetShaderResources(0, 1, &srv);
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx->IASetInputLayout(nullptr); ctx->Draw(4, 0);
  ID3D11ShaderResourceView* none = nullptr; ctx->PSSetShaderResources(0, 1, &none);
}
// Seitenverhältnis erhalten (Balken statt verzerrt)
void fit(int sw, int sh, int dw, int dh, float& x, float& y, float& w, float& h) {
  x = 0; y = 0; w = 1; h = 1; if (sw <= 0 || sh <= 0) return; double a = (double)sw / sh, b = (double)dw / dh;
  if (a > b + 0.01) { h = (float)(b / a); y = (1 - h) / 2; } else if (a < b - 0.01) { w = (float)(a / b); x = (1 - w) / 2; }
}
// Quelle in ein Ziel zeichnen
void drawSrc(Tex& dst, int src, float alpha, float wipe) {
  if (src == SRC_BARS) { draw(dst.rtv, dst.w, dst.h, nullptr, psBars, 0, 0, 1, 1, alpha, wipe, (float)(gTick.load() % 32) / 32.f * 0); return; }
  if (src < 0) return;
  In* I = nullptr; { std::lock_guard<std::mutex> l(gInM); if (src < (int)gIn.size()) I = gIn[src]; }
  if (!I || !I->hasImg) return; float x, y, w, h; fit(I->tw, I->th, dst.w, dst.h, x, y, w, h);
  draw(dst.rtv, dst.w, dst.h, I->rgbSrv, psTex, x, y, w, h, alpha, wipe, 0);
}
// neue DeckLink-Bilder auf die GPU
void upload() {
  std::vector<In*> L; { std::lock_guard<std::mutex> l(gInM); L = gIn; }
  for (In* I : L) {
    if (!I->open) continue; std::unique_lock<std::mutex> l(I->m); if (!I->fresh) continue;
    int w = I->w, h = I->h; long row = I->row;
    if (w != I->tw || h != I->th || !I->yuv) {
      rel(I->yuvSrv); rel(I->yuv); rel(I->rgbSrv); rel(I->rgbRtv); rel(I->rgb);
      D3D11_TEXTURE2D_DESC d = {}; d.Width = w / 2; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      if (FAILED(dev->CreateTexture2D(&d, nullptr, &I->yuv))) continue; dev->CreateShaderResourceView(I->yuv, nullptr, &I->yuvSrv);
      Tex t; if (!mkTex(t, w, h)) continue; I->rgb = t.t; I->rgbRtv = t.rtv; I->rgbSrv = t.srv; I->tw = w; I->th = h;
    }
    ctx->UpdateSubresource(I->yuv, 0, nullptr, I->buf.data(), (UINT)row, 0); I->fresh = false; l.unlock();
    draw(I->rgbRtv, w, h, I->yuvSrv, psYuv, 0, 0, 1, 1, 1, -1, (float)w); I->hasImg = true;
  }
}
double now() { static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
void compose() {
  const float black[4] = {0, 0, 0, 1};
  ctx->ClearRenderTargetView(pgm.rtv, black); ctx->ClearRenderTargetView(pvw.rtv, black); ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
  if (tOn) {
    double p = tDur > 0 ? (now() - tT0) / tDur : 1; if (p >= 1) { tOn = false; gPgm = tTo; }
    else { drawSrc(pgm, tFrom, 1, -1); if (tKind == WIPE) drawSrc(pgm, tTo, 1, (float)p); else drawSrc(pgm, tTo, (float)(p * p * (3 - 2 * p)), -1); }
  }
  if (!tOn) drawSrc(pgm, gPgm.load(), 1, -1);
  drawSrc(pvw, gPvw.load(), 1, -1);
}
/* Ausgabe-Fenster */
LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_CLOSE) { for (auto& kv : gWins) if (kv.second->hwnd == h) kv.second->dead = true; return 0; }
  if (m == WM_SETCURSOR) { SetCursor(nullptr); return TRUE; }
  return DefWindowProcW(h, m, w, l);
}
struct MonEnum { std::vector<MonitorInfo> L; };
BOOL CALLBACK monCb(HMONITOR hm, HDC, LPRECT, LPARAM p) {
  auto* E = (MonEnum*)p; MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi); GetMonitorInfoW(hm, &mi);
  MonitorInfo M; M.index = (int)E->L.size(); M.name = narrow(mi.szDevice); M.x = mi.rcMonitor.left; M.y = mi.rcMonitor.top; M.w = mi.rcMonitor.right - mi.rcMonitor.left; M.h = mi.rcMonitor.bottom - mi.rcMonitor.top; M.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0; E->L.push_back(M); return TRUE;
}
std::vector<MonitorInfo> enumMon() { MonEnum E; EnumDisplayMonitors(nullptr, nullptr, monCb, (LPARAM)&E); return E.L; }
void winOpen(Win* W) {
  static bool reg = false; if (!reg) { WNDCLASSW c = {}; c.lpfnWndProc = wndProc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"FlitziAusgabe"; c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); RegisterClassW(&c); reg = true; }
  auto M = enumMon(); MonitorInfo m = {0, "", 0, 0, gW, gH, true}; if (W->monitor >= 0 && W->monitor < (int)M.size()) m = M[W->monitor];
  W->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"FlitziAusgabe", W->which == PREVIEW ? L"Flitzi Vorschau" : L"Flitzi Programm", WS_POPUP | WS_VISIBLE, m.x, m.y, m.w, m.h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  W->w = m.w; W->h = m.h; DXGI_SWAP_CHAIN_DESC1 d = {}; d.Width = m.w; d.Height = m.h; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  if (FAILED(fac->CreateSwapChainForHwnd(dev, W->hwnd, &d, nullptr, nullptr, &W->sc))) { setErr("Ausgabe-Fenster: Swapchain ging nicht"); return; }
  fac->MakeWindowAssociation(W->hwnd, DXGI_MWA_NO_ALT_ENTER);
  ID3D11Texture2D* bb = nullptr; W->sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb); dev->CreateRenderTargetView(bb, nullptr, &W->rtv); rel(bb);
}
void winClose(Win* W) { rel(W->rtv); rel(W->sc); if (W->hwnd) DestroyWindow(W->hwnd); W->hwnd = nullptr; }
void present() {
  const float black[4] = {0, 0, 0, 1};
  for (auto it = gWins.begin(); it != gWins.end();) {
    Win* W = it->second; if (W->dead) { winClose(W); delete W; it = gWins.erase(it); continue; }
    if (W->sc && W->rtv) { ctx->ClearRenderTargetView(W->rtv, black); Tex& s = W->which == PREVIEW ? pvw : pgm; float x, y, w, h; fit(s.w, s.h, W->w, W->h, x, y, w, h); draw(W->rtv, W->w, W->h, s.srv, psTex, x, y, w, h, 1, -1, 0); W->sc->Present(0, 0); }
    ++it;
  }
}
/* kleine Vorschaubilder für die Regie */
void thumbs() {
  std::lock_guard<std::mutex> l(gThM);
  for (auto& kv : gTh) {
    Thumb* T = kv.second; if (gTick.load() - T->asked > 250) continue; /* niemand fragt mehr */
    if (T->rt.w != T->w || T->rt.h != T->h) { mkTex(T->rt, T->w, T->h); rel(T->staging); D3D11_TEXTURE2D_DESC d = {}; d.Width = T->w; d.Height = T->h; d.MipLevels = 1; d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; dev->CreateTexture2D(&d, nullptr, &T->staging); }
    const float black[4] = {0, 0, 0, 1}; ctx->ClearRenderTargetView(T->rt.rtv, black);
    if (T->which == -1) draw(T->rt.rtv, T->w, T->h, pgm.srv, psTex, 0, 0, 1, 1, 1, -1, 0); else if (T->which == -2) draw(T->rt.rtv, T->w, T->h, pvw.srv, psTex, 0, 0, 1, 1, 1, -1, 0); else drawSrc(T->rt, T->which, 1, -1);
    ctx->CopyResource(T->staging, T->rt.t); D3D11_MAPPED_SUBRESOURCE ms;
    if (SUCCEEDED(ctx->Map(T->staging, 0, D3D11_MAP_READ, 0, &ms))) { T->data.resize((size_t)T->w * T->h * 4); for (int y = 0; y < T->h; y++) memcpy(&T->data[(size_t)y * T->w * 4], (uint8_t*)ms.pData + (size_t)y * ms.RowPitch, (size_t)T->w * 4); ctx->Unmap(T->staging, 0); T->ready = true; }
  }
}
bool initD3D(std::string& err) {
  IDXGIFactory6* f6 = nullptr; IDXGIAdapter1* ad = nullptr;
  if (SUCCEEDED(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), (void**)&f6))) { f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), (void**)&ad); f6->QueryInterface(__uuidof(IDXGIFactory2), (void**)&fac); rel(f6); }
  if (!fac) CreateDXGIFactory2(0, __uuidof(IDXGIFactory2), (void**)&fac);
  D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
  HRESULT hr = D3D11CreateDevice(ad, ad ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
  if (ad) { DXGI_ADAPTER_DESC1 d; ad->GetDesc1(&d); std::lock_guard<std::mutex> l(gStatM); gStats.gpu = narrow(d.Description); } rel(ad);
  if (FAILED(hr)) { hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx); std::lock_guard<std::mutex> l(gStatM); gStats.gpu = "WARP (ohne Grafikkarte – nur Notbetrieb)"; }
  if (FAILED(hr)) { err = "Direct3D 11 ließ sich nicht starten"; return false; }
  ID3DBlob *b1 = nullptr, *b2 = nullptr, *b3 = nullptr, *b4 = nullptr;
  if (!compile("vs_main", "vs_5_0", &b1) || !compile("ps_yuv", "ps_5_0", &b2) || !compile("ps_tex", "ps_5_0", &b3) || !compile("ps_bars", "ps_5_0", &b4)) { err = "Shader ließen sich nicht bauen"; return false; }
  dev->CreateVertexShader(b1->GetBufferPointer(), b1->GetBufferSize(), nullptr, &vs); dev->CreatePixelShader(b2->GetBufferPointer(), b2->GetBufferSize(), nullptr, &psYuv);
  dev->CreatePixelShader(b3->GetBufferPointer(), b3->GetBufferSize(), nullptr, &psTex); dev->CreatePixelShader(b4->GetBufferPointer(), b4->GetBufferSize(), nullptr, &psBars); rel(b1); rel(b2); rel(b3); rel(b4);
  D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = sizeof(CB); bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; dev->CreateBuffer(&bd, nullptr, &cbuf);
  D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; dev->CreateSamplerState(&sd, &smpLin); sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; dev->CreateSamplerState(&sd, &smpPt);
  D3D11_BLEND_DESC bl = {}; bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
  bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL; dev->CreateBlendState(&bl, &blend);
  D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; dev->CreateRasterizerState(&rd, &rast); ctx->RSSetState(rast);
  if (!mkTex(pgm, gW, gH) || !mkTex(pvw, gW, gH)) { err = "Programm-Textur ging nicht"; return false; }
  return true;
}
void freeD3D() {
  for (auto& kv : gWins) { winClose(kv.second); delete kv.second; } gWins.clear();
  { std::lock_guard<std::mutex> l(gThM); for (auto& kv : gTh) { rel(kv.second->rt.srv); rel(kv.second->rt.rtv); rel(kv.second->rt.t); rel(kv.second->staging); delete kv.second; } gTh.clear(); }
  { std::lock_guard<std::mutex> l(gInM); for (In* I : gIn) { rel(I->yuvSrv); rel(I->yuv); rel(I->rgbSrv); rel(I->rgbRtv); rel(I->rgb); I->hasImg = false; I->tw = I->th = 0; } }
  rel(pgm.srv); rel(pgm.rtv); rel(pgm.t); rel(pvw.srv); rel(pvw.rtv); rel(pvw.t);
  rel(vs); rel(psYuv); rel(psTex); rel(psBars); rel(cbuf); rel(smpLin); rel(smpPt); rel(blend); rel(rast); rel(ctx); rel(dev); rel(fac);
}
void loop(std::string* errOut, std::atomic<int>* ready) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED); timeBeginPeriod(1);
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  std::string err; if (!initD3D(err)) { *errOut = err; freeD3D(); *ready = -1; timeEndPeriod(1); CoUninitialize(); return; }
  *ready = 1; const double per = (double)gFpsD / (double)gFpsN; double next = now(), lastStat = now(); uint64_t n = 0, late = 0; double sum = 0, mx = 0;
  while (gRun) {
    MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    std::deque<std::function<void()>> C; { std::lock_guard<std::mutex> l(gCmdM); C.swap(gCmds); } for (auto& f : C) f();
    double t0 = now(); gTick++;
    upload(); compose(); present(); if (gTick % 5 == 0) thumbs();
    ctx->Flush(); double ms = (now() - t0) * 1000; sum += ms; if (ms > mx) mx = ms; n++;
    next += per; double w = next - now(); if (w < -per) { late++; next = now(); } else if (w > 0.002) Sleep((DWORD)((w - 0.0015) * 1000)); while (now() < next) {}
    if (now() - lastStat >= 1) { double dt = now() - lastStat; lastStat = now();
      std::lock_guard<std::mutex> l(gStatM); gStats.fps = n / dt; gStats.renderMs = n ? sum / n : 0; gStats.renderMsMax = mx; gStats.ticks = gTick; gStats.late += late; gStats.windows = (int)gWins.size(); gStats.width = gW; gStats.height = gH;
      n = 0; sum = 0; mx = 0; late = 0;
      std::lock_guard<std::mutex> l2(gInM); for (In* I : gIn) { uint64_t f = I->frames.load(); I->rate = (f - I->lastFrames) / dt; I->lastFrames = f; } }
  }
  freeD3D(); timeEndPeriod(1); CoUninitialize();
}
void post(std::function<void()> f) { std::lock_guard<std::mutex> l(gCmdM); gCmds.push_back(std::move(f)); }
void enumDeckLink() {
  std::lock_guard<std::mutex> l(gInM); if (!gIn.empty()) return;
  IDeckLinkIterator* it = nullptr; if (FAILED(CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL, IID_IDeckLinkIterator, (void**)&it)) || !it) return;
  IDeckLink* d = nullptr; while (it->Next(&d) == S_OK) { In* I = new In(); I->dl = d; BSTR n = nullptr; d->GetDisplayName(&n); I->name = bstr(n); gIn.push_back(I); } rel(it);
}
}  // namespace

bool start(int w, int h, int fn, int fd, std::string& err) {
  if (gRun) return true; CoInitializeEx(nullptr, COINIT_MULTITHREADED); enumDeckLink();
  gW = w > 0 ? w : 1920; gH = h > 0 ? h : 1080; gFpsN = fn > 0 ? fn : 50; gFpsD = fd > 0 ? fd : 1;
  gRun = true; std::atomic<int> ready{0}; std::string e; gThread = std::thread(loop, &e, &ready);
  for (int i = 0; i < 500 && ready == 0; i++) Sleep(10);
  if (ready != 1) { gRun = false; if (gThread.joinable()) gThread.join(); err = e.empty() ? "Videomaschine startet nicht" : e; setErr(err); return false; }
  return true;
}
void stop() {
  if (!gRun) return; std::vector<In*> L; { std::lock_guard<std::mutex> l(gInM); L = gIn; } for (size_t i = 0; i < L.size(); i++) closeInput((int)i);
  gRun = false; if (gThread.joinable()) gThread.join();
}
bool running() { return gRun; }
std::vector<InputInfo> inputs() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); enumDeckLink(); std::vector<InputInfo> o; std::lock_guard<std::mutex> l(gInM); for (size_t i = 0; i < gIn.size(); i++) o.push_back({(int)i, gIn[i]->name}); return o; }
bool openInput(int i, std::string& err) {
  In* I = nullptr; { std::lock_guard<std::mutex> l(gInM); if (i < 0 || i >= (int)gIn.size()) { err = "Eingang gibt es nicht"; return false; } I = gIn[i]; }
  if (I->open) return true;
  if (I->dl->QueryInterface(IID_IDeckLinkInput, (void**)&I->in) != S_OK || !I->in) { err = "Anschluss ist kein Eingang (Desktop Video Setup prüfen)"; I->status = "Fehler"; I->err = err; return false; }
  I->cb = new Cb(I); I->in->SetCallback(I->cb);
  BMDDisplayMode modes[] = {bmdModeHD1080i50, bmdModeHD1080p50, bmdModeHD1080p25, bmdModeHD720p50, bmdModeHD1080p5994, bmdModeHD1080i5994};
  HRESULT hr = E_FAIL; for (BMDDisplayMode m : modes) { hr = I->in->EnableVideoInput(m, bmdFormat8BitYUV, bmdVideoInputEnableFormatDetection); if (hr == S_OK) { I->cur = m; break; } }
  if (hr != S_OK) { err = "Eingang lässt sich nicht öffnen (belegt von vMix/OBS oder als Ausgang eingestellt?)"; I->in->SetCallback(nullptr); rel(I->in); I->cb->Release(); I->cb = nullptr; I->status = "belegt"; I->err = err; return false; }
  if (I->in->StartStreams() != S_OK) { err = "Eingang startet nicht"; I->in->DisableVideoInput(); I->in->SetCallback(nullptr); rel(I->in); I->cb->Release(); I->cb = nullptr; I->status = "Fehler"; I->err = err; return false; }
  I->open = true; I->status = "offen"; I->err = ""; return true;
}
void closeInput(int i) {
  In* I = nullptr; { std::lock_guard<std::mutex> l(gInM); if (i < 0 || i >= (int)gIn.size()) return; I = gIn[i]; }
  if (!I->open) return; I->open = false; I->in->StopStreams(); I->in->DisableVideoInput(); I->in->SetCallback(nullptr); rel(I->in); if (I->cb) { I->cb->Release(); I->cb = nullptr; } I->status = "zu"; I->hasImg = false;
}
InputStatus inputStatus(int i) {
  InputStatus s; In* I = nullptr; { std::lock_guard<std::mutex> l(gInM); if (i < 0 || i >= (int)gIn.size()) { s.status = "fehlt"; return s; } I = gIn[i]; }
  std::lock_guard<std::mutex> l(I->m); s.status = !I->open ? I->status : (I->signal ? "ok" : "kein Signal"); s.mode = I->mode; s.width = I->w; s.height = I->h; s.fps = I->fps; s.rate = I->rate; s.frames = I->frames; s.error = I->err; return s;
}
void setPreview(int src) { gPvw = src; }
void take(int trans, double sec) { int to = gPvw.load(); post([=] { int from = gPgm.load(); if (trans == CUT || sec <= 0) { tOn = false; gPgm = to; } else { tFrom = from; tTo = to; tKind = trans; tDur = sec; tT0 = now(); tOn = true; } gPvw = from; }); }
void cut(int src) { post([=] { tOn = false; gPgm = src; }); }
int programSrc() { return gPgm; }
int previewSrc() { return gPvw; }
std::vector<MonitorInfo> monitors() { return enumMon(); }
int openWindow(int monitor, int which) { int id = ++gWinId; post([=] { Win* W = new Win(); W->id = id; W->monitor = monitor; W->which = which; winOpen(W); gWins[id] = W; }); return id; }
void closeWindow(int id) { post([=] { auto it = gWins.find(id); if (it != gWins.end()) it->second->dead = true; }); }
bool thumb(int which, int w, int h, std::vector<uint8_t>& out, int& ow, int& oh) {
  w = std::max(16, std::min(960, w)); h = std::max(9, std::min(540, h)); std::lock_guard<std::mutex> l(gThM); Thumb*& T = gTh[which * 10000 + w];
  if (!T) { T = new Thumb(); T->which = which; } T->w = w; T->h = h; T->asked = gTick.load(); if (!T->ready) return false; out = T->data; ow = T->w; oh = T->h; return true;
}
Stats stats() { std::lock_guard<std::mutex> l(gStatM); return gStats; }
std::string lastError() { std::lock_guard<std::mutex> l(gErrM); return gErr; }

namespace { std::mutex gDispM; std::vector<std::wstring> gDispChanged; }
static bool devName(int monitor, std::wstring& out) {
  auto M = enumMon(); if (monitor < 0 || monitor >= (int)M.size()) return false;
  int n = MultiByteToWideChar(CP_UTF8, 0, M[monitor].name.c_str(), -1, nullptr, 0); out.assign(n > 0 ? n - 1 : 0, L'\0'); if (n > 1) MultiByteToWideChar(CP_UTF8, 0, M[monitor].name.c_str(), -1, &out[0], n); return true;
}
std::vector<DispMode> displayModes(int monitor) {
  std::vector<DispMode> o; std::wstring dn; if (!devName(monitor, dn)) return o;
  DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
  for (DWORD i = 0; EnumDisplaySettingsW(dn.c_str(), i, &dm); i++) {
    if (dm.dmBitsPerPel != 32) continue; DispMode m; m.w = dm.dmPelsWidth; m.h = dm.dmPelsHeight; m.hz = dm.dmDisplayFrequency; m.interlaced = (dm.dmDisplayFlags & DM_INTERLACED) != 0;
    bool dup = false; for (auto& x : o) if (x.w == m.w && x.h == m.h && x.hz == m.hz && x.interlaced == m.interlaced) { dup = true; break; } if (!dup) o.push_back(m);
  }
  return o;
}
bool displayCurrent(int monitor, DispMode& m) {
  std::wstring dn; if (!devName(monitor, dn)) return false; DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
  if (!EnumDisplaySettingsW(dn.c_str(), ENUM_CURRENT_SETTINGS, &dm)) return false; m.w = dm.dmPelsWidth; m.h = dm.dmPelsHeight; m.hz = dm.dmDisplayFrequency; m.interlaced = (dm.dmDisplayFlags & DM_INTERLACED) != 0; return true;
}
bool setDisplayMode(int monitor, int w, int h, int hz, std::string& err) {
  std::wstring dn; if (!devName(monitor, dn)) { err = "Monitor gibt es nicht"; return false; }
  DEVMODEW dm = {}; dm.dmSize = sizeof(dm); bool found = false;
  for (DWORD i = 0; EnumDisplaySettingsW(dn.c_str(), i, &dm); i++) if ((int)dm.dmPelsWidth == w && (int)dm.dmPelsHeight == h && (int)dm.dmDisplayFrequency == hz && dm.dmBitsPerPel == 32) { found = true; break; }
  if (!found) { err = "Dieses Format bietet der Monitor nicht an"; return false; }
  dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL | DM_DISPLAYFLAGS;
  LONG r = ChangeDisplaySettingsExW(dn.c_str(), &dm, nullptr, CDS_FULLSCREEN, nullptr);
  if (r != DISP_CHANGE_SUCCESSFUL) { err = r == DISP_CHANGE_BADMODE ? "Format wird nicht unterstützt" : r == DISP_CHANGE_RESTART ? "Windows will dafür neu starten" : "Umstellen ging nicht"; return false; }
  std::lock_guard<std::mutex> l(gDispM); bool have = false; for (auto& x : gDispChanged) if (x == dn) have = true; if (!have) gDispChanged.push_back(dn); return true;
}
void resetDisplayMode(int monitor) { std::wstring dn; if (!devName(monitor, dn)) return; ChangeDisplaySettingsExW(dn.c_str(), nullptr, nullptr, 0, nullptr); std::lock_guard<std::mutex> l(gDispM); for (size_t i = 0; i < gDispChanged.size(); i++) if (gDispChanged[i] == dn) { gDispChanged.erase(gDispChanged.begin() + i); break; } }
void resetAllDisplayModes() { std::lock_guard<std::mutex> l(gDispM); for (auto& dn : gDispChanged) ChangeDisplaySettingsExW(dn.c_str(), nullptr, nullptr, 0, nullptr); gDispChanged.clear(); }

}  // namespace fz
