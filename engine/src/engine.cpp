// ===== Flitzi Videomaschine (eigener Prozess, Direct3D 12) =====
// Ein Takt für alles (Taktgeber: SDI-Karte bzw. Referenz, sonst die Präzisions-Uhr der Maschine – nie ein Monitor), DeckLink-Eingänge schreiben direkt in
// GPU-Uploadspeicher (keine CPU-Kopie), Mischer und Farbwandlung auf der Grafikkarte, Ausgänge als Vollbild-Fenster.
// Steuerung über eine Named Pipe (JSON-Zeilen) von der Flitzi-App. Läuft die App nicht mehr, beendet sich die Maschine.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <share.h>
#include <d3d12.h>
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <avrt.h>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cstdarg>
#include <algorithm>
#include <set>
#include <thread>
#include <deque>
#include <map>
#include <vector>
#include <array>
#include <string>
#include <functional>
#include <memory>
#include <cmath>
#include <cstring>
#include <cstdio>
#include "DeckLinkAPI.h"
#include "json.h"
#include "aresync.h"

#define FZ_VERSION "0.15.3"
template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
static std::string narrow(const wchar_t* w) { if (!w) return ""; int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr); std::string s(n > 0 ? n - 1 : 0, '\0'); if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr); return s; }
static std::string bstr(BSTR b) { std::string s = narrow(b); if (b) SysFreeString(b); return s; }
static double qnow() { static LARGE_INTEGER f = {}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static FILE* gLog = nullptr; static std::wstring gLogPath; static std::mutex gLogM; static long gLogN = 0;
/* Protokoll: eine Zeile pro Ereignis, aus allen Fäden; ab 20 MB wird umgeschaltet (eine alte Datei bleibt) – 10 Tage Betrieb füllen keine Platte */
/* 2.8.3 (Fable B13): Protokoll schreibt ein eigener Faden – ein Virenscanner oder eine langsame Platte halten so nie den Takt an.
   logDrain() schreibt sofort alles (vor Absturz/Beenden). */
static std::mutex gLogQM; static std::deque<std::string> gLogQ; static std::condition_variable gLogCv; static std::atomic<bool> gLogT{false}; static std::atomic<uint64_t> gLogLost{0};
static void logDrain() { std::deque<std::string> q; { std::lock_guard<std::mutex> l(gLogQM); q.swap(gLogQ); } std::lock_guard<std::mutex> l(gLogM); if (!gLog) return;
  for (auto& x : q) { fputs(x.c_str(), gLog); if (++gLogN % 200 == 0 && !gLogPath.empty() && _ftelli64(gLog) > (20ll << 20)) { fclose(gLog); std::wstring old = gLogPath + L".1"; _wremove(old.c_str()); _wrename(gLogPath.c_str(), old.c_str()); gLog = _wfsopen(gLogPath.c_str(), L"a", _SH_DENYNO); if (!gLog) return; } }
  if (!q.empty()) fflush(gLog); }
static void logf(const char* fmt, ...) { SYSTEMTIME st; GetLocalTime(&st); char head[64]; snprintf(head, sizeof head, "%04d-%02d-%02d %02d:%02d:%02d.%03d %.3f ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, qnow());
  va_list a; va_start(a, fmt); char buf[1024]; va_list a2; va_copy(a2, a); int n = vsnprintf(buf, sizeof buf, fmt, a); std::string line = head;
  if (n >= (int)sizeof buf) { std::vector<char> big((size_t)n + 1); vsnprintf(big.data(), big.size(), fmt, a2); line += big.data(); } else if (n > 0) line += buf; va_end(a2); va_end(a); line += "\n";
  { std::lock_guard<std::mutex> l(gLogQM); if (gLogQ.size() < 20000) gLogQ.push_back(std::move(line)); else gLogLost++; }
  if (!gLogT.exchange(true)) std::thread([] { while (true) { { std::unique_lock<std::mutex> l(gLogQM); gLogCv.wait_for(l, std::chrono::milliseconds(100), [] { return !gLogQ.empty(); }); } logDrain(); } }).detach();
  else gLogCv.notify_one(); }

static const int SRC_BLACK = -1, SRC_BARS = 1000, SRC_VIEW0 = 3000;   // 3001–3012: Ansichten der Maschine (views.h), 3007/3009–3011 Multiviews
struct Tex; static Tex* viewTex(int src); static void viewsRecord(); static void pvRecord(); static void pvCheck(); static void pvAfterSignal(unsigned long long v); static Tex* ndiTex(int src); static void ndiMix(int N, float (*vis)(int)); static void ndiAudio(const float* M, int N); static Tex* plTex(int src); static Tex* k3Tex(int src); static bool isK3(int src); static void plMix(float* M, int N); static void plTick(); static bool plIsSrc(int src); static float plVis(int src);
static void jinMix(int N); static void scTick(int N); static void ainMix(float* M, int N, float (*vis)(int)); static void amonPush(const float* M, int N); static void asioPush(const float* M, const float* Mon, int N); static void asioAux(int a, const float* X, int N);
static const int FRAMES = 2;  // Bilder gleichzeitig in Arbeit

/* ---------- Grafikkarte ---------- */
static ID3D12Device* dev = nullptr; static ID3D12CommandQueue* queue = nullptr; static const char* gQueuePrio = "";
/* Kopier-Warteschlange (wie vMix/Aximmetry): SDI-Bilder laufen über die Kopier-Einheit der Karte, parallel zum Mischen des letzten Bildes */
static ID3D12CommandQueue* cqueue = nullptr; static ID3D12CommandAllocator* calloc_[FRAMES] = {}; static ID3D12GraphicsCommandList* ccl = nullptr; static ID3D12Fence* cfence = nullptr; static UINT64 cfenceVal = 0; static bool gCopyQ = false; static IDXGIFactory6* fac = nullptr;
static ID3D12CommandAllocator* alloc[FRAMES] = {}; static ID3D12GraphicsCommandList* cl = nullptr; static ID3D12Fence* fence = nullptr; static HANDLE fenceEv = nullptr;
static UINT64 fenceVal = 0, frameFence[FRAMES] = {}; static int fi = 0;
static ID3D12PipelineState *psoGfx = nullptr, *psoGfxFill = nullptr, *psoGfxKey = nullptr, *psoSwz = nullptr;
static ID3D12PipelineState *psoDeint = nullptr, *psoLut = nullptr, *psoYuvL = nullptr, *psoV210InL = nullptr;
static ID3D12PipelineState* psoPip = nullptr;   // Bild-im-Bild mit runden Ecken/Rahmen (fehlt er, geht es eckig über psoTex)
static ID3D12RootSignature* rootSig = nullptr; static ID3D12PipelineState *psoTex = nullptr, *psoYuv = nullptr, *psoBars = nullptr, *psoTexNoBlend = nullptr, *psoToUyvy = nullptr, *psoToV210 = nullptr, *psoV210In = nullptr, *psoNv12 = nullptr, *psoYcocg = nullptr;
static ID3D12DescriptorHeap *srvHeap = nullptr, *rtvHeap = nullptr; static UINT srvInc = 0, rtvInc = 0;
static ID3D12QueryHeap* tsHeap = nullptr; static ID3D12Resource* tsBuf = nullptr; static UINT64 tsFreq = 1;
static bool gAllowWarp = false;   /* Selbsttest (--test): Software-Zeichner erlaubt, das ist keine Sendung */
static bool gNoGpu = false;   /* N4: Start ohne brauchbare Grafikkarte abgebrochen */
static std::string gGpuName; static bool gWarp = false; static IDXGIAdapter3* gAd3 = nullptr; static UINT gGpuVen = 0, gGpuDev = 0; static LUID gLuid = {}; static double gVramTotalMB = 0;
static int gW = 1920, gH = 1080, gFpsN = 50, gFpsD = 1;

enum { SRV_NULL = 0, SRV_PGM = 1, SRV_PVW = 2, SRV_IN0 = 8 };
static const int SRV_HEAP = 624, SRV_PLP0 = 256;   // 320–623: 3D-Kulissen (k3d.h)
   // 256–319: Player-Ebenen aus dem Videodekoder (je Player und Bild-Platz ein Paar Y/UV)       // Eingang i: SRV_IN0+2i = UYVY, +1 = RGB
enum { RTV_PGM = 0, RTV_PVW = 1, RTV_IN0 = 4, RTV_WIN0 = 64, RTV_INW0 = 364 };   // RTV_INW0: 364–379 Zeilensprung-Vorstufe der Eingänge      // Fenster: RTV_WIN0 + 4*slot + buffer
static D3D12_CPU_DESCRIPTOR_HANDLE srvCpu(int i) { auto h = srvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * srvInc; return h; }
static D3D12_GPU_DESCRIPTOR_HANDLE srvGpu(int i) { auto h = srvHeap->GetGPUDescriptorHandleForHeapStart(); h.ptr += (UINT64)i * srvInc; return h; }
static D3D12_CPU_DESCRIPTOR_HANDLE rtv(int i) { auto h = rtvHeap->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * rtvInc; return h; }

/* Verarbeitungstiefe: 8 Bit (RGBA8), 10 Bit (R10G10B10A2 – 10 Bit je Farbe, gleicher Speicher wie 8 Bit; wie Broadcast-Server intern)
   oder 16 Bit Gleitkomma (RGBA16F – wie Aximmetry/Unreal intern: keine Stufen bei Verläufen, Überblendungen und Leuchten; doppelter Speicher). Ein- und Ausgänge laufen dann in 10 Bit. */
static std::atomic<int> gCompF{0};   // Laufzeitausgleich: Bilder, um die alle Programm-Ausgänge mitverzögert werden (Ton-Filter mit Vorausschau)
static int gBits = 8; static DXGI_FORMAT gMixFmt = DXGI_FORMAT_R8G8B8A8_UNORM; static const int RTV_HEAP = 448, RTV_PACK0 = 300;   // 300–363: Bildpakete der SDI-Ausgänge und Encoder (eigener Bereich, nicht mehr über Player-Zielen)
static DXGI_FORMAT gRtvFmt[RTV_HEAP] = {};
struct Tex { ID3D12Resource* r = nullptr; int w = 0, h = 0; D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COMMON; int srv = -1, rtv = -1; };
static void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES to) {
  if (cur == to) return; D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = cur; b.Transition.StateAfter = to; cl->ResourceBarrier(1, &b); cur = to; }
/* Verzögerte Freigabe (wie Unreal, vMix): was ein Bild in Arbeit noch braucht, wird erst nach dessen Fertig-Signal freigegeben.
   Der Takt wartet so nie auf die Grafikkarte (vorher: flushGpu = warten, bis alles fertig ist – konnte ein Bild kosten). */
struct LaterRel { IUnknown* p; int srv; UINT64 fv; std::function<void()> fn; };
static std::vector<LaterRel> gLater; static std::mutex gLaterM; static void srvFree(int s);
template <class T> static void relLater(T*& p) { if (!p) return; std::lock_guard<std::mutex> l(gLaterM); gLater.push_back({p, -1, fenceVal + 1, nullptr}); p = nullptr; }
static void srvFreeLater(int s) { if (s < 0) return; std::lock_guard<std::mutex> l(gLaterM); gLater.push_back({nullptr, s, fenceVal + 1, nullptr}); }
static void runLater(std::function<void()> fn) { std::lock_guard<std::mutex> l(gLaterM); gLater.push_back({nullptr, -1, fenceVal + 1, std::move(fn)}); }
static void laterTick(bool all = false) { UINT64 done = fence ? fence->GetCompletedValue() : UINT64_MAX; std::vector<LaterRel> go;
  { std::lock_guard<std::mutex> l(gLaterM); for (size_t i = 0; i < gLater.size();) { if (all || gLater[i].fv <= done) { go.push_back(std::move(gLater[i])); gLater[i] = std::move(gLater.back()); gLater.pop_back(); } else i++; } }
  for (auto& x : go) { if (x.p) x.p->Release(); if (x.srv >= 0) srvFree(x.srv); if (x.fn) x.fn(); } }
static void waitFence(UINT64 v);   // weiter unten
static bool mkTex(Tex& t, int w, int h, int srv, int rtvI, D3D12_RESOURCE_STATES st, DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM) {
  if (t.r && srv >= 0 && srv == t.srv) waitFence(fenceVal);   // fester Platz: Deskriptor erst überschreiben, wenn kein abgeschicktes Bild ihn mehr liest (selten: Format-/Größenwechsel)
  relLater(t.r); D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Format = fmt; d.SampleDesc.Count = 1;
  d.Flags = rtvI >= 0 ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
  D3D12_CLEAR_VALUE cv = {}; cv.Format = fmt; cv.Color[3] = 1; if (rtvI >= 0 && rtvI < RTV_HEAP) gRtvFmt[rtvI] = fmt;
  if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, rtvI >= 0 ? &cv : nullptr, __uuidof(ID3D12Resource), (void**)&t.r))) return false;
  t.w = w; t.h = h; t.st = st; t.srv = srv; t.rtv = rtvI;
  if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) { D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = fmt; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1;   // 2-Bit-Alpha nie benutzen: immer deckend lesen
    sd.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(0, 1, 2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1); dev->CreateShaderResourceView(t.r, &sd, srvCpu(srv)); }
  else dev->CreateShaderResourceView(t.r, nullptr, srvCpu(srv)); if (rtvI >= 0) dev->CreateRenderTargetView(t.r, nullptr, rtv(rtvI)); return true;
}
static void waitFence(UINT64 v) { if (fence->GetCompletedValue() < v) { fence->SetEventOnCompletion(v, fenceEv); WaitForSingleObject(fenceEv, 2000); } }
static void flushGpu() { queue->Signal(fence, ++fenceVal); waitFence(fenceVal); laterTick(); }

static const char* HLSL = R"(
struct C { float4 rect; float4 uvr; float alpha; float wipe; float srcW; float pad; float4 bx; float4 br; float4 bc; };
ConstantBuffer<C> c : register(b0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs_main(uint id : SV_VertexID) { float2 q = float2(id & 1, id >> 1); V o; o.uv = c.uvr.xy + q * c.uvr.zw; float2 p = c.rect.xy + q * c.rect.zw; o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1); return o; }
Texture2D tx : register(t0); SamplerState sl : register(s0); SamplerState sp : register(s1);
// Skalieren in Sendequalität (wie vMix „High Quality“): vergrößern bicubisch (Catmull-Rom, 9 Abfragen), verkleinern mit Flächenfilter
// über alle getroffenen Quellpunkte (keine Treppen, kein Flimmern). 1:1 bleibt bitgenau (Catmull-Rom trifft die Punkte exakt).
float4 hq(float2 uv) {   // eine Rückgabe am Ende, keine frühen Returns (WARP verträgt die nicht)
  float2 d; tx.GetDimensions(d.x, d.y); float2 sc = max(abs(ddx(uv)), abs(ddy(uv))) * d; float s = max(sc.x, sc.y); float4 o;
  [branch] if (s > 1.05) { float4 a = 0; float2 st = sc / d * 0.25;   // verkleinern: Flächenfilter über alle getroffenen Quellpunkte
    [unroll] for (int y = 0; y < 4; y++) [unroll] for (int x = 0; x < 4; x++) a += tx.SampleLevel(sl, uv + (float2(x, y) - 1.5) * st, 0);
    o = a * (1.0 / 16.0); }
  else [branch] if (s > 0.99) { o = tx.SampleLevel(sl, uv, 0); }   // 1:1 – nichts zu tun (die meisten Bilder: Programm, Ausgänge)
  else { float2 sp_ = uv * d; float2 tp = floor(sp_ - 0.5) + 0.5; float2 f = sp_ - tp;   // vergrößern: Catmull-Rom (9 Abfragen)
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f), w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2; float2 t0 = (tp - 1) / d, t3 = (tp + 2) / d, t12 = (tp + w2 / w12) / d;
    float4 b = tx.SampleLevel(sl, float2(t0.x, t0.y), 0) * w0.x * w0.y + tx.SampleLevel(sl, float2(t12.x, t0.y), 0) * w12.x * w0.y + tx.SampleLevel(sl, float2(t3.x, t0.y), 0) * w3.x * w0.y
             + tx.SampleLevel(sl, float2(t0.x, t12.y), 0) * w0.x * w12.y + tx.SampleLevel(sl, float2(t12.x, t12.y), 0) * w12.x * w12.y + tx.SampleLevel(sl, float2(t3.x, t12.y), 0) * w3.x * w12.y
             + tx.SampleLevel(sl, float2(t0.x, t3.y), 0) * w0.x * w3.y + tx.SampleLevel(sl, float2(t12.x, t3.y), 0) * w12.x * w3.y + tx.SampleLevel(sl, float2(t3.x, t3.y), 0) * w3.x * w3.y;
    o = saturate(b); }
  return o; }
float4 ps_tex(V i) : SV_Target { float4 k = hq(i.uv); if (c.wipe >= 0 && i.uv.x > c.wipe) discard; return float4(k.rgb, k.a * c.alpha); }
// Zeilensprung auflösen (bewegungsadaptiv, wie vMix/Broadcast-Wandler): Zeilen des gezeigten Halbbilds bleiben, die anderen bleiben
// stehen, wo nichts kämmt (volle Auflösung bei Standbild), und werden dort aus den Nachbarzeilen gebildet, wo Bewegung kämmt.
float4 ps_deint(V i) : SV_Target {
  float2 d; tx.GetDimensions(d.x, d.y); int2 p = int2(i.pos.xy); int fld = (int)c.pad; int mx = (int)d.y - 1;
  float4 cur = tx.Load(int3(p, 0)), up = tx.Load(int3(p.x, clamp(p.y - 1, 0, mx), 0)), dn = tx.Load(int3(p.x, clamp(p.y + 1, 0, mx), 0));
  float4 ip = (up + dn) * 0.5; float3 lo = min(up.rgb, dn.rgb), hi = max(up.rgb, dn.rgb); float3 ou = max(lo - cur.rgb, cur.rgb - hi);
  float comb = saturate((max(ou.r, max(ou.g, ou.b)) - 0.02) * 12.0); float own = 1.0 - abs(float(p.y & 1) - float(fld));
  return lerp(lerp(cur, ip, comb), cur, own); }
// 3D-LUT (.cube) je Eingang und fürs Programm: t1 = LUT als 3D-Textur, c.alpha = Stärke
Texture3D lt : register(t1);
float3 lutA(float3 k) { float3 d; lt.GetDimensions(d.x, d.y, d.z); return lt.SampleLevel(sl, saturate(k) * ((d.x - 1) / d.x) + 0.5 / d.x, 0).rgb; }
float4 ps_lut(V i) : SV_Target { float4 k = tx.Load(int3(i.pos.xy, 0)); return float4(lerp(k.rgb, lutA(k.rgb), c.alpha), k.a); }
// Bild-im-Bild-Fenster: runde Ecken (Abstandsfeld, weiche Kante 1 px) und Rahmen innen. bx = Fenster in Zielpixeln (x, y, b, h), br.x = Eckenradius px, br.y = Rahmen px, bc = Rahmenfarbe
float4 ps_pip(V i) : SV_Target { float4 k = hq(i.uv); float2 hs = c.bx.zw * 0.5; float2 q = i.pos.xy - c.bx.xy - hs; float r = min(c.br.x, min(hs.x, hs.y));
  float2 d = abs(q) - (hs - r); float sd = length(max(d, 0)) + min(max(d.x, d.y), 0) - r; float ins = saturate(0.5 - sd);
  float bm = c.br.y > 0 ? saturate(0.5 + sd + c.br.y) : 0; float3 col = lerp(k.rgb, c.bc.rgb, bm); return float4(col, ins * c.alpha); }
float4 ps_texlo(V i) : SV_Target { if (c.wipe >= 0 && i.uv.x > c.wipe) discard; float4 k = tx.Sample(sl, i.uv); return float4(k.rgb, k.a * c.alpha); }
float4 ps_gfx(V i) : SV_Target { float4 k = tx.Sample(sp, i.uv); return float4(k.b, k.g, k.r, k.a) * c.alpha; }   // Flitzi-Grafik: BGRA, vormultipliziertes Alpha
float4 ps_swz(V i) : SV_Target { float4 k = tx.Sample(sp, i.uv); return float4(k.b, k.g, k.r, k.a); }   // GPU-Grafik-Ebene → gleiche Kanalfolge wie der CPU-Weg
float4 ps_gkey(V i) : SV_Target { float a = tx.Sample(sp, i.uv).a; return float4(a, a, a, 1); }   // Key-Signal: Alpha als Graustufe
float4 ps_yuv(V i) : SV_Target {
  float W = c.srcW; float x = i.uv.x * W; float2 uv2 = float2((floor(x * 0.5) + 0.5) / (W * 0.5), i.uv.y);
  float4 u = tx.Sample(sp, uv2); float y = (fmod(floor(x), 2) < 1 ? u.g : u.a);
  y = (y * 255 - 16) / 219; float cb = (u.r * 255 - 128) / 224; float cr = (u.b * 255 - 128) / 224;
  return float4(saturate(float3(y + 1.5748 * cr, y - 0.1873 * cb - 0.4681 * cr, y + 1.8556 * cb)), 1);
}
Texture2D t1 : register(t1);
// NV12/P010 direkt aus dem Videodekoder: t0 = Helligkeit, t1 = Farbe (halbe Auflösung). c.srcW: Matrix 0 = BT.709, 1 = BT.601, 2 = BT.2020; c.wipe: 1 = begrenzter Bereich
float4 ps_nv12(V i) : SV_Target {
  float y = tx.Sample(sl, i.uv).r; float2 cc = t1.Sample(sl, i.uv).rg;
  float cb, cr; if (c.wipe > 0.5) { y = (y - 16.0 / 255) * (255.0 / 219); cb = (cc.x - 128.0 / 255) * (255.0 / 224); cr = (cc.y - 128.0 / 255) * (255.0 / 224); } else { cb = cc.x - 128.0 / 255; cr = cc.y - 128.0 / 255; }
  float3 r;
  if (c.srcW > 1.5) r = float3(y + 1.4746 * cr, y - 0.16455 * cb - 0.57135 * cr, y + 1.8814 * cb);
  else if (c.srcW > 0.5) r = float3(y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb);
  else r = float3(y + 1.5748 * cr, y - 0.1873 * cb - 0.4681 * cr, y + 1.8556 * cb);
  return float4(saturate(r), 1);
}
float4 ps_uyvy(V i) : SV_Target {
  float W = c.srcW; float x0 = (floor(i.pos.x) * 2 + 0.5) / W, x1 = (floor(i.pos.x) * 2 + 1.5) / W;
  float3 a = tx.Sample(sp, float2(x0, i.uv.y)).rgb, b = tx.Sample(sp, float2(x1, i.uv.y)).rgb, m = (a + b) * 0.5;
  float y0 = 16 + 219 * dot(a, float3(0.2126, 0.7152, 0.0722)), y1 = 16 + 219 * dot(b, float3(0.2126, 0.7152, 0.0722));
  float cb = 128 + 224 * dot(m, float3(-0.1146, -0.3854, 0.5)), cr = 128 + 224 * dot(m, float3(0.5, -0.4542, -0.0458));
  return float4(cb, y0, cr, y1) / 255;
}
// v210 (10 Bit 4:2:2, SDI-Standard): je 6 Bildpunkte 4 Wörter à 3×10 Bit – Ziel ist R10G10B10A2, ein Bildpunkt = ein Wort
float3 v2rgb(float px, float v) { return tx.Sample(sp, float2((px + 0.5) / c.srcW, v)).rgb * c.alpha; }   // alpha 0 = Schwarz
float v2y(float3 q) { return round(64 + 876 * dot(q, float3(0.2126, 0.7152, 0.0722))); }
float2 v2c(float3 a, float3 b) { float3 m = (a + b) * 0.5; return round(float2(512 + 896 * dot(m, float3(-0.1146, -0.3854, 0.5)), 512 + 896 * dot(m, float3(0.5, -0.4542, -0.0458)))); }
float4 ps_v210(V i) : SV_Target {
  float x = floor(i.pos.x), g = floor(x / 4), k = x - g * 4, p = g * 6, v = i.uv.y; float3 r;
  if (k < 0.5) { float3 a = v2rgb(p, v), b = v2rgb(p + 1, v); float2 cc = v2c(a, b); r = float3(cc.x, v2y(a), cc.y); }
  else if (k < 1.5) { float3 a = v2rgb(p + 1, v), b = v2rgb(p + 2, v), b2 = v2rgb(p + 3, v); float2 cc = v2c(b, b2); r = float3(v2y(a), cc.x, v2y(b)); }
  else if (k < 2.5) { float3 a = v2rgb(p + 2, v), a2 = v2rgb(p + 3, v), b = v2rgb(p + 4, v), b2 = v2rgb(p + 5, v); float2 c1 = v2c(a, a2), c2 = v2c(b, b2); r = float3(c1.y, v2y(a2), c2.x); }
  else { float3 a = v2rgb(p + 4, v), b = v2rgb(p + 5, v); float2 cc = v2c(a, b); r = float3(v2y(a), cc.y, v2y(b)); }
  return float4(r / 1023, 1); }
// v210 vom SDI-Eingang → RGB (Quelle: R10G10B10A2, Breite = Wörter je Zeile)
float3 yc2rgb(float y, float cb, float cr) { y = (y - 64) / 876; cb = (cb - 512) / 896; cr = (cr - 512) / 896; return saturate(float3(y + 1.5748 * cr, y - 0.1873 * cb - 0.4681 * cr, y + 1.8556 * cb)); }
float3 v2w(float wi, float v) { return round(tx.Sample(sp, float2((wi + 0.5) / c.pad, v)).rgb * 1023); }   // c.pad = Wörter je Zeile
float4 ps_v210in(V i) : SV_Target {
  float x = floor(i.uv.x * c.srcW), g = floor(x / 6), k = x - g * 6, v = i.uv.y; float3 w0 = v2w(g * 4, v), w1 = v2w(g * 4 + 1, v), w2 = v2w(g * 4 + 2, v), w3 = v2w(g * 4 + 3, v);
  float y, cb, cr; if (k < 1.5) { cb = w0.x; cr = w0.z; y = k < 0.5 ? w0.y : w1.x; } else if (k < 3.5) { cb = w1.y; cr = w2.x; y = k < 2.5 ? w1.z : w2.y; } else { cb = w2.z; cr = w3.y; y = k < 4.5 ? w3.x : w3.z; }
  return float4(yc2rgb(y, cb, cr), 1); }
float4 ps_yuvL(V i) : SV_Target { float3 k = ps_yuv(i).rgb; return float4(lerp(k, lutA(k), c.alpha), 1); }
float4 ps_v210inL(V i) : SV_Target { float3 k = ps_v210in(i).rgb; return float4(lerp(k, lutA(k), c.alpha), 1); }
// HAP Q: skaliertes YCoCg in DXT5 → RGB (Formel aus der HAP-Spezifikation)
float4 ps_ycocg(V i) : SV_Target { float4 q = tx.Sample(sp, i.uv); float sc = q.z * (255.0 / 8.0) + 1.0; float co = (q.x - 0.5 * 256.0 / 255.0) / sc, cg = (q.y - 0.5 * 256.0 / 255.0) / sc, y = q.w;
  return float4(saturate(float3(y + co - cg, y + cg, y - co - cg)), 1); }
float4 ps_bars(V i) : SV_Target {
  int k = min(6, (int)(i.uv.x * 7)); float3 q = float3(.75, .75, .75);
  if (k == 1) q = float3(.75, .75, 0); else if (k == 2) q = float3(0, .75, .75); else if (k == 3) q = float3(0, .75, 0);
  else if (k == 4) q = float3(.75, 0, .75); else if (k == 5) q = float3(.75, 0, 0); else if (k == 6) q = float3(0, 0, .75);
  if (i.uv.y > 0.75) q = (fmod(floor(i.uv.x * 16), 2) < 1) ? float3(1, 1, 1) : float3(.1, .1, .1);
  if (c.srcW > 0 && i.uv.y > 0.62 && i.uv.y < 0.74 && abs(i.uv.x - frac(c.srcW)) < 0.006) q = float3(1, 1, 1);   // Laufbalken: ruckelt er, kommen Bilder doppelt
  if (c.pad > 0 && i.uv.y > 0.50 && i.uv.y < 0.60) { float p = frac(c.pad); float x = p < 0.5 ? p * 2 : 2 - p * 2; if (abs(i.uv.x - (0.02 + x * 0.96)) < 0.02) q = float3(1, 0.85, 0); }   // Pendel-Streifen: läuft gleichmäßig hin und her, jedes Hängen fällt sofort auf
  return float4(q, 1);
}
)";
struct CB { float rect[4]; float uvr[4]; float alpha, wipe, srcW, pad; float ex[12]; };
static float gPad = 0;

/* Shader-Ablage: übersetzte Shader auf der Platte (wie vMix/Aximmetry) – zweiter Start ohne Übersetzen, keine Ruckler beim ersten Einsatz */
static std::wstring shDir() { static std::wstring d; if (d.empty()) { const wchar_t* la = _wgetenv(L"LOCALAPPDATA"); if (la && *la) { d = std::wstring(la) + L"\\Flitzi Local"; CreateDirectoryW(d.c_str(), nullptr); } else { size_t k = gLogPath.find_last_of(L"\\/"); d = k != std::wstring::npos ? gLogPath.substr(0, k) : L"."; } d += L"\\Shader"; CreateDirectoryW(d.c_str(), nullptr); } return d; }   // lokale SSD (%LOCALAPPDATA%\Flitzi Local\Shader), nicht im Roaming-Bereich
static HRESULT compileCached(const char* src, size_t n, const char* name, const char* entry, const char* prof, ID3DBlob** out, ID3DBlob** err) {
  uint64_t h = 1469598103934665603ull; auto mix = [&](const char* p, size_t k) { for (size_t i = 0; i < k; i++) { h ^= (uint8_t)p[i]; h *= 1099511628211ull; } }; mix(src, n); mix(entry, strlen(entry)); mix(prof, strlen(prof)); mix(FZ_VERSION, strlen(FZ_VERSION));
  wchar_t fn[64]; swprintf(fn, 64, L"\\%016llx.cso", (unsigned long long)h); std::wstring path = shDir() + fn;
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f != INVALID_HANDLE_VALUE) { LARGE_INTEGER sz; GetFileSizeEx(f, &sz); bool ok = false; if (sz.QuadPart > 16 && sz.QuadPart < (16 << 20) && SUCCEEDED(D3DCreateBlob((SIZE_T)sz.QuadPart, out))) { DWORD rd = 0; ok = ReadFile(f, (*out)->GetBufferPointer(), (DWORD)sz.QuadPart, &rd, nullptr) && rd == sz.QuadPart; if (!ok) rel(*out); } CloseHandle(f); if (ok) return S_OK; }
  HRESULT hr = D3DCompile(src, n, name, nullptr, nullptr, entry, prof, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, err);
  if (SUCCEEDED(hr) && *out) { std::wstring tmp = path + L".tmp"; HANDLE w = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); if (w != INVALID_HANDLE_VALUE) { DWORD wr = 0; BOOL k = WriteFile(w, (*out)->GetBufferPointer(), (DWORD)(*out)->GetBufferSize(), &wr, nullptr); CloseHandle(w); if (k) MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING); else DeleteFileW(tmp.c_str()); } }
  return hr; }
static bool gFastScale = false;   // FZ_FASTSCALE=1: einfaches Skalieren (schwache Grafikkarten)
static bool compile(const char* entry, const char* prof, ID3DBlob** out, std::string& err) {
  ID3DBlob* e = nullptr; HRESULT hr = compileCached(HLSL, strlen(HLSL), "fz", entry, prof, out, &e);
  if (FAILED(hr)) { err = std::string("Shader: ") + (e ? (const char*)e->GetBufferPointer() : "?"); rel(e); return false; } rel(e); return true;
}
struct PsoSrc { ID3DBlob* vs; ID3DBlob* ps; bool blend, pre; }; static std::map<ID3D12PipelineState*, PsoSrc> gPsoSrc; static std::map<std::pair<ID3D12PipelineState*, int>, ID3D12PipelineState*> gPsoVar;
static ID3D12PipelineState* mkPsoF(ID3DBlob* vs, ID3DBlob* ps, bool blend, bool pre, DXGI_FORMAT fmt);
static ID3D12PipelineState* mkPso(ID3DBlob* vs, ID3DBlob* ps, bool blend, bool pre = false) { ID3D12PipelineState* p = mkPsoF(vs, ps, blend, pre, DXGI_FORMAT_R8G8B8A8_UNORM); if (p) { vs->AddRef(); ps->AddRef(); gPsoSrc[p] = {vs, ps, blend, pre}; } return p; }
static ID3D12PipelineState* psoFor(ID3D12PipelineState* base, DXGI_FORMAT fmt) {   // gleiche Shader, anderes Zielformat (10 Bit, Fenster in 10 Bit, v210)
  if (!base || fmt == DXGI_FORMAT_R8G8B8A8_UNORM || fmt == DXGI_FORMAT_UNKNOWN) return base; auto k = std::make_pair(base, (int)fmt); auto it = gPsoVar.find(k); if (it != gPsoVar.end()) return it->second;
  auto s = gPsoSrc.find(base); ID3D12PipelineState* v = s == gPsoSrc.end() ? base : mkPsoF(s->second.vs, s->second.ps, s->second.blend, s->second.pre, fmt); gPsoVar[k] = v ? v : base; return gPsoVar[k]; }
static ID3D12PipelineState* mkPsoF(ID3DBlob* vs, ID3DBlob* ps, bool blend, bool pre, DXGI_FORMAT fmt) {
  D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {}; d.pRootSignature = rootSig; d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
  auto& b = d.BlendState.RenderTarget[0]; b.BlendEnable = blend; b.SrcBlend = pre ? D3D12_BLEND_ONE : D3D12_BLEND_SRC_ALPHA; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOp = D3D12_BLEND_OP_ADD; b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOpAlpha = D3D12_BLEND_OP_ADD; b.LogicOp = D3D12_LOGIC_OP_NOOP; b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  d.SampleMask = 0xffffffff; d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE; d.RasterizerState.DepthClipEnable = TRUE;
  d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.NumRenderTargets = 1; d.RTVFormats[0] = fmt; d.SampleDesc.Count = 1;
  ID3D12PipelineState* p = nullptr; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&p); return p;
}
static bool gAdWant = false; static LUID gAdLuid = {};   // fest gewählte Grafikkarte (--adapter hoch,tief) – dann kein Ausweichen auf eine andere
/* Fehlersuche Grafik (nur mit Umgebungsvariable FZ_D3DDEBUG=1): D3D12-Prüfschicht + DRED (welcher Befehl die Grafikkarte zum Aufgeben brachte) */
static ID3D12InfoQueue* gIQ = nullptr; static bool gDbg = false;
static void dbgDrain() { if (!gIQ) return; UINT64 n = gIQ->GetNumStoredMessagesAllowedByRetrievalFilter(); for (UINT64 i = 0; i < n && i < 40; i++) { SIZE_T sz = 0; gIQ->GetMessage(i, nullptr, &sz); std::vector<char> b(sz); auto* m = (D3D12_MESSAGE*)b.data(); if (SUCCEEDED(gIQ->GetMessage(i, m, &sz)) && m->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) logf("D3D12 %s: %.*s", m->Severity <= D3D12_MESSAGE_SEVERITY_ERROR ? "FEHLER" : "Warnung", (int)m->DescriptionByteLength, m->pDescription); } gIQ->ClearStoredMessages(); }
static void dredLog() { if (!dev) return; logf("Grafikkarte entfernt: Grund 0x%08lx", (unsigned long)dev->GetDeviceRemovedReason()); dbgDrain();
  ID3D12DeviceRemovedExtendedData* dr = nullptr; if (FAILED(dev->QueryInterface(__uuidof(ID3D12DeviceRemovedExtendedData), (void**)&dr)) || !dr) return;
  D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT bo = {}; if (SUCCEEDED(dr->GetAutoBreadcrumbsOutput(&bo))) for (auto* n = bo.pHeadAutoBreadcrumbNode; n; n = n->pNext) { UINT done = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0; logf("DRED Liste %ls: %u von %u Befehlen fertig", n->pCommandListDebugNameW ? n->pCommandListDebugNameW : L"?", done, n->BreadcrumbCount);
      for (UINT i = (done > 3 ? done - 3 : 0); i < n->BreadcrumbCount && i < done + 3; i++) logf("  %s%u: Befehl %d", i == done ? "→ " : "  ", i, (int)n->pCommandHistory[i]); }
  D3D12_DRED_PAGE_FAULT_OUTPUT pf = {}; if (SUCCEEDED(dr->GetPageFaultAllocationOutput(&pf)) && pf.PageFaultVA) logf("DRED Seitenfehler an 0x%llx", (unsigned long long)pf.PageFaultVA); dr->Release(); }
static bool initGpu(std::string& err, bool forceWarp) {
  { char v[8] = {}; if (GetEnvironmentVariableA("FZ_D3DDEBUG", v, 8) && v[0] == '1') { gDbg = true; ID3D12Debug* d = nullptr; if (SUCCEEDED(D3D12GetDebugInterface(__uuidof(ID3D12Debug), (void**)&d)) && d) { d->EnableDebugLayer(); { ID3D12Debug1* d1 = nullptr; char g[8] = {}; if (GetEnvironmentVariableA("FZ_D3DGBV", g, 8) && g[0] == '1' && SUCCEEDED(d->QueryInterface(__uuidof(ID3D12Debug1), (void**)&d1)) && d1) { d1->SetEnableGPUBasedValidation(TRUE); d1->Release(); logf("GPU-Prüfung an"); } } d->Release(); logf("D3D12-Prüfschicht an"); } else logf("D3D12-Prüfschicht fehlt (Grafik-Werkzeuge nicht installiert)");
      ID3D12DeviceRemovedExtendedDataSettings* ds = nullptr; if (SUCCEEDED(D3D12GetDebugInterface(__uuidof(ID3D12DeviceRemovedExtendedDataSettings), (void**)&ds)) && ds) { ds->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); ds->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON); ds->Release(); logf("DRED an"); } } }
  if (FAILED(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), (void**)&fac))) { err = "DXGI fehlt"; return false; }
  IDXGIAdapter1* ad = nullptr;
  if (gAdWant && !forceWarp) {
    for (UINT i = 0;; i++) { IDXGIAdapter1* a = nullptr; if (fac->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND || !a) break; DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
      if (d.AdapterLuid.HighPart == gAdLuid.HighPart && d.AdapterLuid.LowPart == gAdLuid.LowPart) { ad = a; break; } a->Release(); }
    if (!ad) { err = "Die gewählte Grafikkarte ist nicht da (Einstellungen → Grafikkarte)"; return false; }
    if (FAILED(D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev))) { err = "Die gewählte Grafikkarte startet Direct3D 12 nicht"; rel(ad); return false; } }
  else if (!forceWarp) { fac->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), (void**)&ad);
    if (ad) { DXGI_ADAPTER_DESC1 d0; ad->GetDesc1(&d0); if (d0.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { ad->Release(); ad = nullptr; } }   /* N4: Windows bietet ohne Karte den „Basic Render Driver“ an – das ist auch nur Software */
    if (ad && FAILED(D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev))) rel(ad); }
  /* 2.8.5 (Fable N4): Nie still auf den Software-Zeichner (WARP) ausweichen. Ohne „--warp“ endet der Start mit Fehlercode 4 – die App versucht es weiter,
     bis die richtige Karte wieder da ist (nach einem Treiber-Neustart dauert das ein paar Sekunden). */
  if (!dev && !forceWarp && !gAllowWarp) { rel(ad); gNoGpu = true; err = "Keine Grafikkarte startet Direct3D 12 (der Software-Zeichner läuft nur mit --warp)"; return false; }
  if (!dev) { rel(ad); fac->EnumWarpAdapter(__uuidof(IDXGIAdapter1), (void**)&ad); if (!ad || FAILED(D3D12CreateDevice(ad, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void**)&dev))) { err = "Direct3D 12 startet nicht"; rel(ad); return false; } gWarp = true; }
  DXGI_ADAPTER_DESC1 ad1; ad->GetDesc1(&ad1); gGpuName = narrow(ad1.Description); gLuid = ad1.AdapterLuid; gVramTotalMB = (double)(ad1.DedicatedVideoMemory >> 20); gGpuVen = ad1.VendorId; gGpuDev = ad1.DeviceId; ad->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&gAd3); rel(ad);
  /* Sendungs-Warteschlange: höchste Priorität der Grafikkarte (Echtzeit – verdrängt alles andere, auch fremde Programme), sonst hoch.
     Echtzeit schlägt ohne Rechte/Treiber-Unterstützung fehl statt still herabzustufen – dann wissen wir es sicher. */
  D3D12_COMMAND_QUEUE_DESC qd = {}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_GLOBAL_REALTIME; const char* qp = "Echtzeit";
  if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue))) { qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; qp = "hoch";
    if (FAILED(dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue))) { qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL; qp = "normal"; dev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void**)&queue); } }
  gQueuePrio = qp; logf("Sendungs-Warteschlange: Priorität %s", qp);
  queue->GetTimestampFrequency(&tsFreq); if (gDbg) { dev->QueryInterface(__uuidof(ID3D12InfoQueue), (void**)&gIQ); if (gIQ) { gIQ->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE); gIQ->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE); gIQ->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_WARNING, FALSE); } }   // nicht anhalten, nur ins Protokoll
  for (int i = 0; i < FRAMES; i++) dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&alloc[i]);
  dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc[0], nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&cl); cl->Close();
  { char v[8] = {}; bool off = GetEnvironmentVariableA("FZ_NOCOPYQ", v, 8) && v[0] == '1'; D3D12_COMMAND_QUEUE_DESC cq = {}; cq.Type = D3D12_COMMAND_LIST_TYPE_COPY; cq.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH; bool ok = !off;
    if (ok && FAILED(dev->CreateCommandQueue(&cq, __uuidof(ID3D12CommandQueue), (void**)&cqueue))) { cq.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL; ok = SUCCEEDED(dev->CreateCommandQueue(&cq, __uuidof(ID3D12CommandQueue), (void**)&cqueue)); }
    for (int i = 0; ok && i < FRAMES; i++) ok = SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, __uuidof(ID3D12CommandAllocator), (void**)&calloc_[i]));
    if (ok) ok = SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, calloc_[0], nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&ccl)); if (ok) { ccl->Close(); ok = SUCCEEDED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&cfence)); }
    gCopyQ = ok; logf(ok ? "SDI-Eingänge über die Kopier-Warteschlange" : off ? "Kopier-Warteschlange aus (FZ_NOCOPYQ)" : "Kopier-Warteschlange geht nicht – Eingänge über die Haupt-Warteschlange"); }
  dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&fence); fenceEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  D3D12_DESCRIPTOR_HEAP_DESC hd = {}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = SRV_HEAP; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE; dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&srvHeap);
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = RTV_HEAP; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE; dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&rtvHeap);
  srvInc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV); rtvInc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  { D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = 1; for (int i = 0; i < SRV_HEAP; i++) dev->CreateShaderResourceView(nullptr, &sd, srvCpu(i)); }
  // Wurzel-Signatur: 12 Konstanten + 2 Texturen (t0, t1: zweite nur für NV12/P010 – Helligkeit und Farbe getrennt) + 2 feste Sampler
  D3D12_DESCRIPTOR_RANGE rg = {}; rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 2;
  D3D12_ROOT_PARAMETER rp[2] = {}; rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[0].Constants.Num32BitValues = 24; rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[1].DescriptorTable.NumDescriptorRanges = 1; rp[1].DescriptorTable.pDescriptorRanges = &rg; rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  D3D12_STATIC_SAMPLER_DESC ss[2] = {}; for (int i = 0; i < 2; i++) { ss[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR; ss[i].AddressU = ss[i].AddressV = ss[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; ss[i].MaxLOD = D3D12_FLOAT32_MAX; ss[i].ShaderRegister = i; ss[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL; }
  D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 2; rs.pParameters = rp; rs.NumStaticSamplers = 2; rs.pStaticSamplers = ss;
  ID3DBlob *sig = nullptr, *se = nullptr; if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &se))) { err = "Wurzel-Signatur"; rel(se); return false; }
  dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), __uuidof(ID3D12RootSignature), (void**)&rootSig); rel(sig); rel(se);
  ID3DBlob *v = nullptr, *p1 = nullptr, *p2 = nullptr, *p3 = nullptr, *p4 = nullptr, *p5 = nullptr, *p6 = nullptr;
  { char v8[8] = {}; gFastScale = GetEnvironmentVariableA("FZ_FASTSCALE", v8, 8) && v8[0] == '1'; if (!gFastScale) logf("Skalieren: Sendequalität (bicubisch / Flächenfilter)"); }
  if (!compile("vs_main", "vs_5_1", &v, err) || !compile(gFastScale ? "ps_texlo" : "ps_tex", "ps_5_1", &p1, err) || !compile("ps_yuv", "ps_5_1", &p2, err) || !compile("ps_bars", "ps_5_1", &p3, err) || !compile("ps_uyvy", "ps_5_1", &p4, err) || !compile("ps_gfx", "ps_5_1", &p5, err) || !compile("ps_gkey", "ps_5_1", &p6, err)) return false;
  psoTex = mkPso(v, p1, true); psoTexNoBlend = mkPso(v, p1, false); psoYuv = mkPso(v, p2, false); psoBars = mkPso(v, p3, false); psoToUyvy = mkPso(v, p4, false); psoGfx = mkPso(v, p5, true, true); psoGfxFill = mkPso(v, p5, false); psoGfxKey = mkPso(v, p6, false); rel(p5); rel(p6); rel(v); rel(p1); rel(p2); rel(p3); rel(p4);
  { ID3DBlob *vv = nullptr, *ps = nullptr; std::string e2; if (compile("vs_main", "vs_5_1", &vv, e2) && compile("ps_pip", "ps_5_1", &ps, e2)) psoPip = mkPso(vv, ps, true); else logf("Bild-im-Bild-Shader: %s", e2.c_str()); rel(vv); rel(ps); }
  { ID3DBlob *vv = nullptr, *ps = nullptr; std::string e2; if (compile("vs_main", "vs_5_1", &vv, e2) && compile("ps_swz", "ps_5_1", &ps, e2)) psoSwz = mkPso(vv, ps, false); rel(vv); rel(ps); }
  { ID3DBlob *vv = nullptr, *ps = nullptr, *pi = nullptr; std::string e2; ID3DBlob* py = nullptr; if (compile("vs_main", "vs_5_1", &vv, e2) && compile("ps_v210", "ps_5_1", &ps, e2) && compile("ps_v210in", "ps_5_1", &pi, e2) && compile("ps_ycocg", "ps_5_1", &py, e2)) { psoToV210 = mkPso(vv, ps, false); { ID3DBlob* pn = nullptr; if (compile("ps_nv12", "ps_5_1", &pn, e2)) psoNv12 = mkPso(vv, pn, false); else logf("NV12-Shader: %s", e2.c_str()); rel(pn); } psoV210In = mkPso(vv, pi, false); { ID3DBlob* pd = nullptr; if (compile("ps_deint", "ps_5_1", &pd, e2)) { psoDeint = mkPso(vv, pd, false); rel(pd); } }
    { const char* N[] = {"ps_lut", "ps_yuvL", "ps_v210inL"}; ID3D12PipelineState** P[] = {&psoLut, &psoYuvL, &psoV210InL}; for (int q = 0; q < 3; q++) { ID3DBlob* pb = nullptr; std::string e3; if (compile(N[q], "ps_5_1", &pb, e3)) { *P[q] = mkPso(vv, pb, false); rel(pb); } else logf("LUT-Shader %s: %s", N[q], e3.c_str()); } } psoYcocg = mkPso(vv, py, false); } else logf("Zusatz-Shader: %s", e2.c_str()); rel(py); rel(vv); rel(ps); rel(pi); }
  if (!psoTex || !psoYuv || !psoBars) { err = "Pipeline ließ sich nicht bauen"; return false; }
  D3D12_QUERY_HEAP_DESC qh = {}; qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2 * FRAMES; dev->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), (void**)&tsHeap);
  { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = 8 * 2 * FRAMES; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&tsBuf); }
  return true;
}
static float gEx[12] = {};   // Zusatzwerte für den nächsten draw (Bild-im-Bild-Fenster: Pixel-Rechteck, Ecken, Rahmen, Farbe)
static float gUvr[4] = {0, 0, 1, 1};   // Ausschnitt der Quelle für den nächsten draw (Bild-im-Bild füllt sein Fenster)
static void draw(D3D12_CPU_DESCRIPTOR_HANDLE target, int tw, int th, int srv, ID3D12PipelineState* pso, float x, float y, float w, float h, float alpha, float wipe, float srcW) {
  D3D12_VIEWPORT vp = {0, 0, (float)tw, (float)th, 0, 1}; D3D12_RECT sc = {0, 0, tw, th}; cl->RSSetViewports(1, &vp); cl->RSSetScissorRects(1, &sc); cl->OMSetRenderTargets(1, &target, FALSE, nullptr);
  { SIZE_T base = rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr; int ri = target.ptr >= base ? (int)((target.ptr - base) / rtvInc) : -1; if (ri >= 0 && ri < RTV_HEAP) pso = psoFor(pso, gRtvFmt[ri]); }
  cl->SetPipelineState(pso); CB c = {{x, y, w, h}, {gUvr[0], gUvr[1], gUvr[2], gUvr[3]}, alpha, wipe, srcW, gPad, {}}; memcpy(c.ex, gEx, sizeof gEx); memset(gEx, 0, sizeof gEx); gPad = 0; gUvr[0] = 0; gUvr[1] = 0; gUvr[2] = 1; gUvr[3] = 1; cl->SetGraphicsRoot32BitConstants(0, 24, &c, 0); cl->SetGraphicsRootDescriptorTable(1, srvGpu(srv < 0 ? SRV_NULL : srv));
  cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); cl->DrawInstanced(4, 1, 0, 0);
}
/* Feed-Mapping: jeder Ausgang zeigt einen Ausschnitt der Leinwand (Program/Quelle), wie bei disguise/Watchout/Resolume.
   x/y/w/h: Ausschnitt in Anteilen der Leinwand. mode 0 = einpassen (Seitenverhältnis bleibt, Rand schwarz), 1 = füllen (strecken),
   2 = 1:1 (keine Skalierung: Pixel für Pixel, mittig; größere Ausschnitte werden mittig beschnitten). */
struct Crop { float x = 0, y = 0, w = 1, h = 1; int mode = 0; bool full() const { return x <= 0 && y <= 0 && w >= 1 && h >= 1 && mode == 0; } };
static void fit(int sw, int sh, int dw, int dh, float& x, float& y, float& w, float& h);
static void cropRect(const Crop& c, int sw, int sh, int dw, int dh, float& x, float& y, float& w, float& h);
static std::string cropJson(const Crop& c);
static void fit(int sw, int sh, int dw, int dh, float& x, float& y, float& w, float& h) {
  x = 0; y = 0; w = 1; h = 1; if (sw <= 0 || sh <= 0) return; double a = (double)sw / sh, b = (double)dw / dh;
  if (a > b + 0.01) { h = (float)(b / a); y = (1 - h) / 2; } else if (a < b - 0.01) { w = (float)(a / b); x = (1 - w) / 2; }
}
static void cropRect(const Crop& c, int sw, int sh, int dw, int dh, float& x, float& y, float& w, float& h) {   // setzt gUvr für den nächsten draw
  float ux = std::max(0.f, std::min(1.f, c.x)), uy = std::max(0.f, std::min(1.f, c.y)), uw = std::max(0.001f, std::min(1.f - ux, c.w)), uh = std::max(0.001f, std::min(1.f - uy, c.h));
  int cw = std::max(1, (int)std::lround(sw * uw)), ch = std::max(1, (int)std::lround(sh * uh));
  if (c.mode == 1) { x = 0; y = 0; w = 1; h = 1; }
  else if (c.mode == 2) { w = std::min(1.f, (float)cw / dw); h = std::min(1.f, (float)ch / dh); x = (1 - w) / 2; y = (1 - h) / 2;
    if (cw > dw) { float k = (float)dw / cw; ux += uw * (1 - k) / 2; uw *= k; } if (ch > dh) { float k = (float)dh / ch; uy += uh * (1 - k) / 2; uh *= k; } }
  else fit(cw, ch, dw, dh, x, y, w, h);
  gUvr[0] = ux; gUvr[1] = uy; gUvr[2] = uw; gUvr[3] = uh; }
static std::string cropJson(const Crop& c) { return JW().n("x", c.x).n("y", c.y).n("w", c.w).n("h", c.h).n("mode", c.mode).done(); }

/* ---------- DeckLink-Eingang: Karte schreibt direkt in GPU-Uploadspeicher ---------- */
struct In;
struct In; static std::vector<In*> gIn;
struct Pool { ID3D12Resource* buf = nullptr; uint8_t* map = nullptr; size_t slot = 0; int n = 0; std::vector<int> used; };
class Alloc : public IDeckLinkMemoryAllocator {
 public:
  explicit Alloc(In* in) : in_(in) {} virtual ~Alloc() {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, LPVOID* ppv) override { if (iid == IID_IUnknown || iid == IID_IDeckLinkMemoryAllocator) { *ppv = this; AddRef(); return S_OK; } *ppv = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; } ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
  HRESULT STDMETHODCALLTYPE AllocateBuffer(unsigned int size, void** out) override;
  HRESULT STDMETHODCALLTYPE ReleaseBuffer(void* b) override;
  HRESULT STDMETHODCALLTYPE Commit() override { return S_OK; } HRESULT STDMETHODCALLTYPE Decommit() override;
 private: In* in_; std::atomic<ULONG> ref_{1};
};
class Cb : public IDeckLinkInputCallback {
 public:
  explicit Cb(In* in) : in_(in) {} virtual ~Cb() {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; } ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
  HRESULT STDMETHODCALLTYPE VideoInputFormatChanged(BMDVideoInputFormatChangedEvents ev, IDeckLinkDisplayMode* mode, BMDDetectedVideoInputFormatFlags) override;
  HRESULT STDMETHODCALLTYPE VideoInputFrameArrived(IDeckLinkVideoInputFrame* v, IDeckLinkAudioInputPacket*) override;
 private: In* in_; std::atomic<ULONG> ref_{1};
};
/* ---------- Delay-Puffer (Ring) ----------
   Grafikspeicher: ein Textur-Array mit n Bildern (schnell, keine Last für CPU/Bus).
   Arbeitsspeicher: Bild wird zurückgelesen, im RAM gehalten und verzögert wieder hochgeladen (wie vMix, schont den Grafikspeicher).
   Automatisch: Grafikspeicher, solange genug frei ist (Reserve 1,5 GB), sonst Arbeitsspeicher. */
static std::atomic<int> gDlyMode{0}; static std::atomic<int> gDlyGen{0};
static std::atomic<int64_t> gDlyV{0}, gDlyR{0};   // belegte Bytes im Grafik- bzw. Arbeitsspeicher
static int gSrvNext = 24; static std::vector<int> gSrvFree;
static int srvAlloc() { if (!gSrvFree.empty()) { int s = gSrvFree.back(); gSrvFree.pop_back(); return s; } if (gSrvNext < 200) return gSrvNext++; return -1; }
static void srvFree(int s) { if (s >= 0) gSrvFree.push_back(s); }
// Neuer Platz statt Überschreiben: der alte Deskriptor kann noch von einem Bild in Arbeit gelesen werden
static int srvRenew(int s) { if (s >= 0) srvFreeLater(s); return srvAlloc(); }
struct Ring { int n = 0, w = 0, h = 0, mode = 0, gen = 0, bpp = 4; int64_t t = 0; ID3D12Resource* arr = nullptr; D3D12_RESOURCE_STATES ast = D3D12_RESOURCE_STATE_COMMON;
  std::vector<uint8_t> cpu; std::vector<int64_t> tag; ID3D12Resource* rb[FRAMES] = {}; int64_t rbT[FRAMES] = {}; UINT pitch = 0; };
struct DOut { Tex t; ID3D12Resource* up[FRAMES] = {}; bool ok = false; };
static void ringFree(Ring& R) { if (!R.n) return; if (R.arr) gDlyV -= (int64_t)R.n * R.w * R.h * R.bpp; if (!R.cpu.empty()) gDlyR -= (int64_t)R.cpu.size(); relLater(R.arr); for (auto& b : R.rb) relLater(b); std::vector<uint8_t>().swap(R.cpu); R.tag.clear(); R.n = 0; R.t = 0; }
static void doutFree(DOut& o) { relLater(o.t.r); srvFreeLater(o.t.srv); o.t = Tex(); for (auto& b : o.up) relLater(b); o.ok = false; }
static bool ringSize(Ring& R, int n, int w, int h) {
  if (R.n >= n && R.w == w && R.h == h && R.gen == gDlyGen) return R.n > 0;
  ringFree(R); R.bpp = gMixFmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; size_t need = (size_t)n * w * h * R.bpp; int m = gDlyMode;
  if (m == 0) { m = 1; if (gAd3) { DXGI_QUERY_VIDEO_MEMORY_INFO vi = {}; if (SUCCEEDED(gAd3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vi)) && vi.Budget > vi.CurrentUsage && vi.Budget - vi.CurrentUsage < need + (1536ull << 20)) m = 2; } }
  R.w = w; R.h = h; R.gen = gDlyGen; R.t = 0;
  if (m == 1) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = (UINT16)n; d.MipLevels = 1; d.Format = gMixFmt; d.SampleDesc.Count = 1;
    if (SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, __uuidof(ID3D12Resource), (void**)&R.arr))) { R.ast = D3D12_RESOURCE_STATE_COMMON; R.mode = 1; R.n = n; gDlyV += (int64_t)need; logf("Delay-Puffer: %d Bilder im Grafikspeicher (%d MB)", n, (int)(need >> 20)); return true; }
    logf("Delay-Puffer: Grafikspeicher voll – nehme Arbeitsspeicher"); m = 2; }
  try { R.cpu.resize(need); } catch (...) { logf("Delay-Puffer: kein Arbeitsspeicher frei (%d MB)", (int)(need >> 20)); return false; }
  R.tag.assign(n, -1); R.pitch = ((UINT)w * R.bpp + 255) & ~255u;
  for (int k = 0; k < FRAMES; k++) { R.rbT[k] = -1; D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)R.pitch * h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&R.rb[k]); }
  R.mode = 2; R.n = n; gDlyR += (int64_t)need; logf("Delay-Puffer: %d Bilder im Arbeitsspeicher (%d MB)", n, (int)(need >> 20)); return true;
}
static void ringHarvest(Ring& R, int slot) {   // Arbeitsspeicher: fertig zurückgelesenes Bild in den RAM-Ring (nach dem Warten auf den Fence dieses Platzes)
  if (R.mode != 2 || !R.n || R.rbT[slot] < 0 || !R.rb[slot]) return; uint8_t* p = nullptr; D3D12_RANGE r = {0, (SIZE_T)R.pitch * R.h};
  if (SUCCEEDED(R.rb[slot]->Map(0, &r, (void**)&p))) { size_t row = (size_t)R.w * R.bpp; uint8_t* dst = R.cpu.data() + (size_t)(R.rbT[slot] % R.n) * row * R.h; for (int y = 0; y < R.h; y++) memcpy(dst + y * row, p + (size_t)y * R.pitch, row); D3D12_RANGE none = {0, 0}; R.rb[slot]->Unmap(0, &none); R.tag[R.rbT[slot] % R.n] = R.rbT[slot]; }
  R.rbT[slot] = -1; }
static void ringRecord(Ring& R, Tex& src) {
  if (!R.n) return; barrier(src.r, src.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
  D3D12_TEXTURE_COPY_LOCATION s0 = {}; s0.pResource = src.r; s0.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  if (R.mode == 1) { barrier(R.arr, R.ast, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION d0 = {}; d0.pResource = R.arr; d0.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d0.SubresourceIndex = (UINT)(R.t % R.n); cl->CopyTextureRegion(&d0, 0, 0, 0, &s0, nullptr); }
  else { D3D12_TEXTURE_COPY_LOCATION d0 = {}; d0.pResource = R.rb[fi]; d0.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; d0.PlacedFootprint.Footprint = {gMixFmt, (UINT)R.w, (UINT)R.h, 1, R.pitch}; cl->CopyTextureRegion(&d0, 0, 0, 0, &s0, nullptr); R.rbT[fi] = R.t; }
  barrier(src.r, src.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); R.t++; }
static bool ringFetch(Ring& R, int d, DOut& o) {   // Bild von vor d Takten nach o.t (gleich danach im selben Takt benutzbar)
  int64_t want = R.t - 1 - d; if (!R.n || want < 0 || d >= R.n) return false;
  if (!o.t.r || o.t.w != R.w || o.t.h != R.h) { int sv = o.t.r ? srvRenew(o.t.srv) : (o.t.srv >= 0 ? o.t.srv : srvAlloc()); if (sv < 0) return false; mkTex(o.t, R.w, R.h, sv, -1, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); for (auto& b : o.up) rel(b); }
  D3D12_TEXTURE_COPY_LOCATION d0 = {}; d0.pResource = o.t.r; d0.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  if (R.mode == 1) { barrier(R.arr, R.ast, D3D12_RESOURCE_STATE_COPY_SOURCE); barrier(o.t.r, o.t.st, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION s0 = {}; s0.pResource = R.arr; s0.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; s0.SubresourceIndex = (UINT)(want % R.n); cl->CopyTextureRegion(&d0, 0, 0, 0, &s0, nullptr); }
  else { int64_t slot = want % R.n; if (R.tag[slot] != want) return false;   // im RAM-Modus mindestens FRAMES Bilder Delay
    if (!o.up[fi]) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)R.pitch * R.h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&o.up[fi]))) return false; }
    uint8_t* m = nullptr; D3D12_RANGE none = {0, 0}; if (FAILED(o.up[fi]->Map(0, &none, (void**)&m))) return false; size_t row = (size_t)R.w * R.bpp; const uint8_t* src = R.cpu.data() + (size_t)slot * row * R.h;
    for (int y = 0; y < R.h; y++) memcpy(m + (size_t)y * R.pitch, src + y * row, row); o.up[fi]->Unmap(0, nullptr);
    barrier(o.t.r, o.t.st, D3D12_RESOURCE_STATE_COPY_DEST); D3D12_TEXTURE_COPY_LOCATION s0 = {}; s0.pResource = o.up[fi]; s0.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s0.PlacedFootprint.Footprint = {gMixFmt, (UINT)R.w, (UINT)R.h, 1, R.pitch}; cl->CopyTextureRegion(&d0, 0, 0, 0, &s0, nullptr); }
  barrier(o.t.r, o.t.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); return true; }
static int dlyMaxFrames() { return std::max(1, (int)std::lround(3000.0 * gFpsN / gFpsD / 1000.0)); }   // 3 s

struct In {
  int idx = 0; IDeckLink* dl = nullptr; IDeckLinkInput* in = nullptr; Cb* cb = nullptr; Alloc* al = nullptr; std::string name;
  std::mutex m; std::vector<Pool*> pools; IDeckLinkVideoInputFrame* latest = nullptr; bool signal = false; int w = 0, h = 0; long row = 0;
  std::atomic<uint64_t> frames{0}, dropped{0}, used{0}, copies{0}, allocs{0}; std::string mode, status = "zu", err; double fps = 0; bool open = false; BMDDisplayMode cur = (BMDDisplayMode)0;
  uint64_t lf = 0, ld = 0; double rate = 0, dropRate = 0; std::atomic<double> lastSig{0}; bool lostLog = false;   // lastSig: Zeit des letzten Bildes mit Signal
  // nur Render-Faden
  BMDPixelFormat pf = bmdFormat8BitYUV; bool yuv10 = false; DXGI_FORMAT rgbFmt = DXGI_FORMAT_UNKNOWN;   // 10 Bit: Karte liefert v210
  Tex yuv, rgb, rgbW, yq[FRAMES]; bool yqV10 = false; int deNext = -1; /* rgbW: Vollbild mit beiden Halbbildern, deNext: zweites Halbbild im nächsten Takt */ bool hasImg = false; std::vector<uint8_t> fallback; ID3D12Resource* fbBuf = nullptr; uint8_t* fbMap = nullptr; size_t fbSize = 0;
  IDeckLinkVideoInputFrame* inFlight[FRAMES] = {};
  Ring ring; DOut dout; std::atomic<int> delay{0};
  // Ton: 48 kHz, 32 bit, 16 Kanäle von der Karte; genutzt wird ein Stereo-Paar (automatisch das erste mit Signal oder fest gewählt)
  std::mutex am; AResync ar; std::vector<float> apk; int ach = 0;   /* ar: Ton-Puffer mit Angleichung an den Takt der Maschine (2.8.5, aresync.h) · apk: Zwischenablage für ein Paket */ std::atomic<int> apair{-1}; int adet = 0; std::atomic<float> again{1}; std::atomic<bool> amute{false}, afv{true}; std::atomic<int> adelay{0};
  std::vector<float> adl; size_t adw = 0; float pkL = 0, pkR = 0; float pairPk[8] = {};
  // Blitz-Messung (Kamera gegen Kamera): je ankommendem Bild Ankunftszeit + Helligkeit von 8×8 Feldern
  std::atomic<bool> fm{false}; std::mutex fmm; std::vector<std::pair<double, std::array<uint8_t, 64>>> fmv;   // Delay je Eingang: Ring im Takt der Maschine, bis 3 s
};
HRESULT Alloc::AllocateBuffer(unsigned int size, void** out) {
  std::lock_guard<std::mutex> l(in_->m); in_->allocs++;
  for (Pool* p : in_->pools) if (p->slot >= size) for (int i = 0; i < p->n; i++) if (!p->used[i]) { p->used[i] = 1; *out = p->map + (size_t)i * p->slot; return S_OK; }
  // neuer Speicherblock: 12 Plätze, je auf 64 KB gerundet (Ausrichtung für das Kopieren auf die Grafikkarte)
  Pool* p = new Pool(); p->slot = ((size_t)size + 65535) & ~(size_t)65535; p->n = 12; p->used.assign(p->n, 0);
  D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = p->slot * p->n; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&p->buf))) { delete p; return E_OUTOFMEMORY; }
  D3D12_RANGE none = {0, 0}; p->buf->Map(0, &none, (void**)&p->map); in_->pools.push_back(p); p->used[0] = 1; *out = p->map; in_->allocs++; logf("Eingang %d: Speicherblock %zu x %d (Block %zu, angefragt bisher %llu)", in_->idx, p->slot, p->n, in_->pools.size(), (unsigned long long)in_->allocs.load()); return S_OK;
}
HRESULT Alloc::ReleaseBuffer(void* b) {
  std::lock_guard<std::mutex> l(in_->m); for (Pool* p : in_->pools) { uint8_t* q = (uint8_t*)b; if (q >= p->map && q < p->map + p->slot * p->n) { p->used[(q - p->map) / p->slot] = 0; return S_OK; } } return S_OK;
}
static void freePools(In* I) {   // nur freie Blöcke abgeben (die Karte hält evtl. noch Puffer)
  std::lock_guard<std::mutex> l(I->m); for (size_t k = 0; k < I->pools.size();) { Pool* p = I->pools[k]; bool busy = false; for (int u : p->used) if (u) busy = true;
    if (busy) { k++; continue; } D3D12_RANGE none = {0, 0}; p->buf->Unmap(0, &none); rel(p->buf); delete p; I->pools.erase(I->pools.begin() + k); } }
HRESULT Alloc::Decommit() { freePools(in_); logf("Eingang %d: Speicher freigegeben", in_->idx); return S_OK; }
static size_t poolBytes() { size_t n = 0; for (In* I : gIn) { std::lock_guard<std::mutex> l(I->m); for (Pool* p : I->pools) n += p->slot * p->n; } return n; }
HRESULT Cb::VideoInputFormatChanged(BMDVideoInputFormatChangedEvents ev, IDeckLinkDisplayMode* mode, BMDDetectedVideoInputFormatFlags) {
  if (!mode || !in_->in || !(ev & bmdVideoInputDisplayModeChanged)) return S_OK; BMDDisplayMode m = mode->GetDisplayMode(); if (m == in_->cur) return S_OK;
  in_->in->PauseStreams();
  if (in_->in->EnableVideoInput(m, in_->pf, bmdVideoInputEnableFormatDetection) == S_OK) { BMDTimeValue d = 0; BMDTimeScale sc = 0; mode->GetFrameRate(&d, &sc); BSTR n = nullptr; mode->GetName(&n);
    std::lock_guard<std::mutex> l(in_->m); in_->cur = m; in_->fps = d > 0 ? (double)sc / d : 0; in_->mode = bstr(n); logf("Eingang %d: Format %s", in_->idx, in_->mode.c_str()); }
  in_->in->FlushStreams(); in_->in->StartStreams(); return S_OK;
}
HRESULT Cb::VideoInputFrameArrived(IDeckLinkVideoInputFrame* v, IDeckLinkAudioInputPacket* a) {
  if (a && in_->ach >= 2) { void* p = nullptr; a->GetBytes(&p); long n = a->GetSampleFrameCount(); const int32_t* s = (const int32_t*)p; const int C = in_->ach, np = C / 2;
    if (p && n > 0) { float pk[8] = {}; for (long k = 0; k < n; k++) for (int q = 0; q < np && q < 8; q++) { float L = std::fabs(s[k * C + 2 * q] / 2147483648.0f); if (L > pk[q]) pk[q] = L; }
      for (int q = 0; q < np && q < 8; q++) in_->pairPk[q] = std::max(pk[q], in_->pairPk[q] * 0.95f);
      int pr = in_->apair; if (pr < 0) { if (pk[in_->adet] < 0.001f) for (int q = 0; q < np && q < 8; q++) if (pk[q] > 0.003f) { in_->adet = q; break; } pr = in_->adet; } pr = std::min(pr, np - 1);
      std::lock_guard<std::mutex> l(in_->am); auto& Q = in_->apk; Q.resize((size_t)n * 2);
      for (long k = 0; k < n; k++) { Q[(size_t)k * 2] = s[k * C + 2 * pr] / 2147483648.0f; Q[(size_t)k * 2 + 1] = s[k * C + 2 * pr + 1] / 2147483648.0f; }
      in_->ar.push(Q.data(), (size_t)n, qnow());   /* 2.8.5 (Fable N5): Puffer, Aufräumen und „mehr als 1 s: Älteres verwerfen“ macht der Baustein */
    } }
  if (!v) return S_OK; in_->frames++; bool sig = !(v->GetFlags() & bmdFrameHasNoInputSource); in_->signal = sig; if (!sig) return S_OK; in_->lastSig = qnow();
  if (in_->fm) { void* bp = nullptr; v->GetBytes(&bp); int W = (int)v->GetWidth(), H = (int)v->GetHeight(); long rb = v->GetRowBytes();
    if (bp && W >= 64 && H >= 64) { std::array<uint32_t, 64> sum{}; std::array<uint32_t, 64> cnt{}; const uint8_t* b = (const uint8_t*)bp;
      for (int y = 4; y < H; y += 8) { const uint8_t* row = b + (size_t)y * rb; int ty = y * 8 / H; for (int x = 0; x < W; x += 16) { int tx = x * 8 / W; sum[ty * 8 + tx] += row[x * 2 + 1]; cnt[ty * 8 + tx]++; } }
      std::array<uint8_t, 64> t{}; for (int k = 0; k < 64; k++) t[k] = (uint8_t)(cnt[k] ? sum[k] / cnt[k] : 0);
      std::lock_guard<std::mutex> l(in_->fmm); if (in_->fmv.size() < 3000) in_->fmv.push_back({qnow(), t}); } }
  v->AddRef(); IDeckLinkVideoInputFrame* old = nullptr;
  { std::lock_guard<std::mutex> l(in_->m); old = in_->latest; in_->latest = v; in_->w = (int)v->GetWidth(); in_->h = (int)v->GetHeight(); in_->row = v->GetRowBytes(); }
  if (old) { old->Release(); in_->dropped++; }   // nicht abgeholt: der Takt ist langsamer als die Quelle (normal bei 50 → 25)
  return S_OK;
}

/* ---------- Zustand ---------- */
static std::mutex gInM;
static Tex pgm, pvw;
static std::atomic<int> gPgm{SRC_BLACK}, gPvw{SRC_BLACK};
static int tFrom = SRC_BLACK, tTo = SRC_BLACK, tKind = 0; static double tDur = 0, tT0 = 0; static bool tOn = false;
struct Win { Crop crop; int id = 0, slot = 0, monitor = 0, which = 0; bool master = false; std::atomic<bool> dead{false}; HWND hwnd = nullptr;
  /* 2.8.6 (Fable R11-1): Übergabe zwischen Takt-Schleife und Fenster-Faden. ready = Swapchain steht, die Schleife darf hineinzeichnen.
     pres = 1: ein fertiges Bild wartet auf den Bildwechsel (Present) – solange zeichnet die Schleife kein neues hinein (Bild wird ausgelassen).
     ackReq/ackF: Der Fenster-Faden will Swapchain oder Fenster anfassen; die Schleife nennt ihm die Marke, ab der kein Bild mehr darauf zugreift.
     drawn: in diesem Durchlauf hineingezeichnet. presMax = längster Bildwechsel (ms) seit der letzten Meldung. */
  std::atomic<bool> ready{false}, ackReq{false}; std::atomic<int> pres{0}; std::atomic<unsigned long long> ackF{0}; bool drawn = false, slotFree = false; double presMax = 0, skipLogT = 0; uint64_t skip0 = 0; IDXGISwapChain3* sc = nullptr; IDXGIOutput* out = nullptr; HANDLE wait = nullptr; double lastVb = 0, period = 0; int delay = 0; DOut dly;   /* which: 0 Program, 1 Vorschau, 2 Fill (Grafik), 3 Key (Alpha) */ ID3D12Resource* bb[3] = {}; D3D12_RESOURCE_STATES st[3] = {}; int w = 0, h = 0; UINT lastPC = 0, lastRC = 0; uint64_t glitches = 0; std::wstring modeDev; bool owe = false; uint64_t skipP = 0; double lastPT = 0;
  /* 2.8.5 (Fable R10-3/R10-9): mW/mH/mHz = Format, das dieser Monitor haben soll (0 = egal), mName = Windows-Name des Monitors; fixAt = wann nachgeprüft wird;
     fixN = Versuche in Folge; pFail = fehlgeschlagene Bildwechsel in Folge; chkT = letzte Fenster-Prüfung; reN = wie oft das Fenster neu angelegt wurde */
  int mW = 0, mH = 0, mHz = 0, fixN = 0, pFail = 0, reRow = 0; std::wstring mName; double fixAt = 0, chkT = 0, lastRe = 0; uint64_t reN = 0; };   // modeDev: hier hat die Maschine das Format des Monitors gesetzt (beim Schließen zurück)
static std::map<int, Win*> gWins; static int gWinId = 0;
/* Ausgangs-Nummer: beim Wiederherstellen dieselbe wie vorher (die App kennt die Ausgänge unter ihrer Nummer), sonst die nächste freie */
static bool idUsed(int id);
static void idPend(int id);
static int wantId(const JObj& o) { int w = (int)jnum(o, "want", 0); if (w > 0 && !idUsed(w)) { if (w > gWinId) gWinId = w; idPend(w); return w; } int n = ++gWinId; idPend(n); return n; } static std::atomic<bool> gWinRecheck{false};
struct Stats { double fps = 0, cpuMs = 0, cpuMsMax = 0, gpuMs = 0, gpuMsMax = 0, cpuProc = 0, cpuSys = 0; uint64_t frames = 0, late = 0, glitches = 0; std::string clock = "Uhr"; bool free = false; int ref = -1; } gS; static std::mutex gSM;
static std::mutex gCmdM; static std::deque<std::function<void()>> gCmds;
static std::atomic<bool> gRun{true};
static void post(std::function<void()> f) { std::lock_guard<std::mutex> l(gCmdM); gCmds.push_back(std::move(f)); }
static void logf(const char* fmt, ...);
/* 2.8.3: im Steuerkanal etwas in der Takt-Schleife ausführen und auf das Ende warten (nur vom Steuerkanal aus aufrufen, nie aus der Schleife) */
/* 2.8.5 (Fable N2): Der Auftrag läuft unter einer gemeinsamen Sperre. Wird die Maschine beendet (gRun aus), gibt der Steuerkanal auf und
   markiert den Auftrag als verlassen – er läuft dann nicht mehr und fasst nichts auf dem Stapel des Aufrufers an. Rückgabe: true = ausgeführt. */
struct LoopJob { std::mutex m; std::condition_variable cv; bool done = false, gone = false; };
template <class F> static bool onLoop(F f) { auto J = std::make_shared<LoopJob>(); F* fp = &f;
  post([J, fp] { std::lock_guard<std::mutex> l(J->m); if (J->gone) return; (*fp)(); J->done = true; J->cv.notify_one(); });
  std::unique_lock<std::mutex> l(J->m); double t0 = 0; int n = 0;
  while (!J->cv.wait_for(l, std::chrono::milliseconds(200), [&] { return J->done; })) { if (!gRun) { J->gone = true; return false; } if (++n % 50 == 0) logf("Steuerkanal wartet auf die Takt-Schleife …"); }
  (void)t0; return true; }
/* 2.8.5 (Fable N2): Momentaufnahme für den Steuerkanal. Die Takt-Schleife legt sie ab (kurze Sperre); „outs“, belegte Nummern und belegte
   SDI-Anschlüsse werden nur noch daraus gelesen. So antwortet der Steuerkanal auch, wenn die Schleife hängt – die Regie sieht „Notbetrieb“. */
struct LoopSnap { std::string outs = "[]"; int wk = 0, wd = -1, nWins = 0; std::set<int> ids, dlDevs; };
static std::mutex gSnapM; static LoopSnap gSnap; static std::mutex gIdPendM; static std::map<int, double> gIdPend;   /* gIdPend: gerade vergebene Nummern, bis die Schleife sie kennt */
static void idPend(int id) { std::lock_guard<std::mutex> l(gIdPendM); gIdPend[id] = qnow(); }
// Rücklesen für Vorschaubilder und Prüfpunkte
struct Readback { ID3D12Resource* buf = nullptr; int w = 0, h = 0; UINT pitch = 0; Tex smallTex; int which = 0; UINT64 fv = 0; bool pending = false; std::function<void(const uint8_t*, int, int, UINT)> done; };
static Readback gRb;
static Ring gPR;   // Programm-Ring für verzögerte Ausgänge
static int histNeed();
// Flitzi-Grafik-Ebene: die App schickt fertig gerechnete Bilder (BGRA, vormultipliziert, nur geänderte Bereiche) über eine eigene Pipe
static const int SRV_GFX = 5;
struct Gfx { std::mutex m; std::vector<uint8_t> cpu; int w = 0, h = 0, dx0 = 0, dy0 = 0, dx1 = 0, dy1 = 0; bool dirty = false, has = false; std::atomic<bool> on{false}; std::atomic<uint64_t> frames{0}; Tex tex; ID3D12Resource* up[FRAMES] = {}; UINT pitch = 0; float alpha = 1; } gG;
static std::wstring gGfxPipe, gPipeName;
static Tex gFill, gKey, gClean; static bool gFKUsed = false, gCleanUsed = false;   // gClean: Programm ohne Grafik (Clean Feed, Quelle 4)   // nur gerechnet, wenn ein Ausgang Fill oder Key zeigt
/* ---------- Ton-Mischer der Maschine: je Takt ein Block (bei 50p 960 Proben), Ton folgt Bild (AFV), Delay je Eingang, Testton bei Farbbalken ---------- */
struct ABlk { int64_t tick = -1; std::vector<float> s; };
static const int AH_N = 256; static ABlk gAH[AH_N]; static int64_t gTick = 0; static double gAacc = 0; static std::atomic<float> gAMaster{1}; static std::atomic<bool> gTone{true};
static float gMpkL = 0, gMpkR = 0; static double gTonePh = 0; static std::mutex gAudM; static std::deque<std::vector<float>> gAudQ; static std::condition_variable gAudCv; static std::atomic<bool> gAudConn{false};
/* Erkennungs-Ton (Untertitel/Prompter): eigene Pipe, Quelle wählbar – -1 Programm-Summe, sonst ein Eingang (Kamera-Mikro) vor dem Fader */
static std::mutex gAsrM; static std::deque<std::vector<float>> gAsrQ; static std::condition_variable gAsrCv; static std::atomic<bool> gAsrConn{false}; static std::atomic<int> gAsrSrc{-1}; static std::vector<float> gAsrBlk;
static const ABlk* aBlk(int64_t tick);
/* ---------- Notbetrieb: hängt die Takt-Schleife (Treiber, Grafikkarte), füttert ein eigener Faden die SDI-Ausgänge weiter – Standbild oder Notbild, Ton still ---------- */
static std::atomic<double> gBeat{0}, gTickT{0}; static void* gAutoBadD = nullptr; static double gAutoBadUntil = 0; static int gAutoFail = 0;   /* 2.8.3 (Fable B7): automatischer Taktgeber ohne Takte wird 5 s ausgelassen */
static std::atomic<int64_t> gClkGrp{0}; static std::atomic<bool> gClkReset{false};   /* gClkGrp: Karte des Taktgebers · gClkReset: Taktgeber wurde gerade neu gewählt */
static bool gClkFb = false, gClkAuto = false; static std::atomic<void*> gClkD{nullptr}; /* gClkD: SDI-Ausgang, der gerade den Takt gibt */ static int* gClkFail = nullptr; static int gWantKind = 0, gWantDev = -1;   // gewählter Taktgeber (1 = SDI-Buchse gWantDev, 2 = Monitor gWantDev); bleibt, auch wenn der Ausgang kurz weg ist   // gTickT: Zeitpunkt des letzten Takts (Bildwechsel des Taktgebers)
static std::atomic<double> gBeatDummy{0}; static std::atomic<bool> gNot{false}; static std::atomic<uint64_t> gNotN{0}, gNotFr{0}; static std::atomic<int> gNotMode{0};   // 0 Standbild, 1 Notbild, 2 Schwarz
/* 2.8.1 Polster: Umbauten, die Windows/Treiber kurz festhalten können (Bildschirmmodus, Monitor-Fenster, SDI-Ausgang, Kamera-Eingang, Format),
   werden angekündigt. Bleibt die Takt-Schleife dabei stehen, legen die Zubringer aller SDI-Ausgänge Wiederholungen des letzten Bildes (Ton still)
   mit ca. 0,4 s Vorlauf auf die Karte. Die Karte läuft nie leer und muss nicht neu einrasten – schlimmstenfalls steht das Bild einen Moment. */
static std::atomic<double> gAinTarget{3.0}; static std::atomic<uint64_t> gAinReseat{0};   /* N5: Sollvorrat des Kamera-Tons in Bildern · neu angesetzt (mit Überblendung) */
static std::atomic<uint64_t> gAinFill{0}, gAinTrim{0}, gSdiUnderT{0}, gSdiRepT{0}, gMonSkipT{0}, gSdiLateT{0};   /* 2.8.3: Zähler nur steigend (Ausgang entfernen setzt nichts zurück) */ static std::atomic<int> gDlN{0};   // Kamera-Ton: Stille eingefügt / gekürzt (sollte im Betrieb 0 bleiben)
static std::mutex gDlClM; static std::set<int> gDlClosing;   // SDI-Anschlüsse, die gerade im Hintergrund freigegeben werden
static std::atomic<double> gBraceUntil{0}; static std::atomic<uint64_t> gBraceN{0};
static void brace(const char* why, double sec = 0.8) { gBraceUntil = qnow() + sec; gBraceN++; logf("Umbau angekündigt (SDI läuft weiter): %s", why); }
/* 2.8.5 (Fable R10-1): Kurzer Stillstand (unter 2 s) = Standbild MIT Ton, nie das Notbild. gNotLong: Stillstand dauert länger als 2 s (erst dann Notbild/Schwarz).
   gAmixM: der Ton-Mischer läuft entweder in der Takt-Schleife oder – solange sie steht – im Wächter-Faden, nie in beiden zugleich.
   gTickA: bis zu welchem Ton-Block der Mischer fertig ist (der Zubringer liest nur fertige Blöcke). gStallBlk: Ton-Blöcke, die der Wächter gemischt hat. */
/* 2.8.5 (Fable N7): Zubringer der SDI-Karten – längste Pause zwischen zwei Durchläufen und längste Dauer von ScheduleVideoFrame, in Mikrosekunden.
   …Now = seit der letzten stats-Abfrage (wird dort zurückgesetzt), …Max = seit dem Start. */
static std::atomic<int64_t> gFeedGapNow{0}, gFeedGapMax{0}, gSchedNow{0}, gSchedMax{0};
static void upMax(std::atomic<int64_t>& a, int64_t v) { int64_t o = a.load(); while (v > o && !a.compare_exchange_weak(o, v)) {} }
static std::atomic<bool> gModeBusy{false}; static std::atomic<uint64_t> gModeFixN{0}, gWinReN{0};   /* R10-3: Format wieder gesetzt · R10-9: Fenster neu angelegt */
static std::atomic<bool> gNotLong{false}; static std::mutex gAmixM; static std::atomic<int64_t> gTickA{0}; static std::atomic<uint64_t> gStallBlk{0}; static const double NOT_LONG_S = 2.0;
static void amixTick(bool stall = false);
/* 2.8.6 (Fable R11-2): Ton-Buchhaltung. Es gibt genau einen Ton-Block je vergangenem Takt – egal wer ihn mischt:
   die Takt-Schleife (Normalfall), der Wächter (Schleife steht) oder der SDI-Zubringer (Karte läuft sonst leer).
   gPerN = begonnene Takte, gTick = gemischte Blöcke. Die Schleife mischt nur, was noch fehlt (gPerN - gTick):
   kein doppelter Block nach einem Hänger, kein Bildsturm, kein Sprung. gTickSkip: Takte, die im Stillstand verfallen sind.
   gAudOnDemand: Blöcke, die der Zubringer selbst gemischt hat. gAudRep: Block doppelt gespielt (Notlösung, soll 0 bleiben).
   gAudWait: Zubringer hat auf den nächsten Block gewartet. gAJump: Ton-Sprünge auf SDI (nicht fortlaufender Block). */
static std::atomic<int64_t> gPerN{0}, gLoopTag{-1}; static std::atomic<uint64_t> gTickSkip{0}, gAudOnDemand{0}, gAudRep{0}, gAudWait{0}, gAJump{0}, gNotLastBlk{0}, gWinFrontN{0};
static std::atomic<double> gNotLastAt{0}, gNotLastMs{0}, gToneHz{1000};   /* gToneHz: Frequenz des Testtons (Test stellt 997 Hz ein, siehe atap) */ static double gCqMs = 0;   /* gCqMs: Dauer „Kopie abschicken“ in diesem Durchlauf (Takt-Schleife) */
static std::mutex gNotM; static std::vector<uint8_t> gNotImg; static int gNotW = 0, gNotH = 0; static std::atomic<int> gHangMs{0}; static std::atomic<bool> gNotBusy{false};
static Tex* srcTex(int which, int delay, DOut& dd) { if (which == SRC_BLACK) return nullptr;   /* 2.8.1: Ausgang „Nichts (aus)“ = schwarz, Signal läuft weiter */ if (which > SRC_VIEW0 && which <= SRC_VIEW0 + 12) return viewTex(which); if (which >= 100 && which < 100 + (int)gIn.size()) { In* I = gIn[which - 100]; if (!I->open || !I->hasImg) return nullptr; if (I->delay > 0) return I->dout.ok ? &I->dout.t : nullptr; return &I->rgb; }   // 100+n: Eingang n direkt (ISO-Aufnahme, Aux-Ausgang)
  if (plIsSrc(which)) return plTex(which);   // 2000+k: Medien-Player direkt
  if (which == 1) return &pvw; if (which == 4) return gClean.r ? &gClean : nullptr; if (which == 2) return gFill.r ? &gFill : nullptr; if (which == 3) return gKey.r ? &gKey : nullptr; if (delay + gCompF <= 0) return &pgm; return dd.ok ? &dd.t : nullptr; }

static void enumDeckLink() {
  IDeckLinkIterator* it = nullptr; if (FAILED(CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL, IID_IDeckLinkIterator, (void**)&it)) || !it) { logf("DeckLink-Treiber nicht gefunden"); return; }
  IDeckLink* d = nullptr; while (it->Next(&d) == S_OK) { In* I = new In(); I->idx = (int)gIn.size(); I->dl = d; BSTR n = nullptr; d->GetDisplayName(&n); I->name = bstr(n); gIn.push_back(I); } rel(it); logf("DeckLink: %zu Anschlüsse", gIn.size());
}
/* 2.8.6 (Fable R11-5): Warum lässt sich ein Anschluss nicht als Eingang öffnen? Der echte Grund statt pauschal „belegt“.
   Rückgabe: kurzes Wort für die Liste (status) und ein Satz (why). */
static bool dlUsedOut(int i);
static void inWhy(In* I, HRESULT hr, std::string& status, std::string& why) {
  if (dlUsedOut(I->idx)) { status = "Ausgang"; why = "Dieser Anschluss läuft gerade als SDI-Ausgang – als Eingang erst, wenn der Ausgang entfernt ist"; return; }
  IDeckLinkStatus* st = nullptr; LONGLONG dup = 0; bool inact = false; if (I->dl->QueryInterface(IID_IDeckLinkStatus, (void**)&st) == S_OK && st) { if (st->GetInt(bmdDeckLinkStatusDuplexMode, &dup) == S_OK && dup == bmdDuplexStatusInactive) inact = true; st->Release(); }
  IDeckLinkAttributes* at = nullptr; LONGLONG io = -1, pair = 0; if (I->dl->QueryInterface(IID_IDeckLinkAttributes, (void**)&at) == S_OK && at) { at->GetInt(BMDDeckLinkVideoIOSupport, &io); at->GetInt(BMDDeckLinkPairedDevicePersistentID, &pair); at->Release(); }
  std::string partner; if (pair) for (In* J : gIn) { if (J == I) continue; IDeckLinkAttributes* a2 = nullptr; LONGLONG pid = 0; if (J->dl->QueryInterface(IID_IDeckLinkAttributes, (void**)&a2) == S_OK && a2) { if (a2->GetInt(BMDDeckLinkPersistentID, &pid) == S_OK && pid == pair) partner = J->name; a2->Release(); } }
  if (inact) { status = "abgeschaltet"; why = "Dieser Anschluss ist auf der Karte abgeschaltet: Je zwei Anschlüsse bilden ein Paar" + (partner.empty() ? std::string("") : " (Partner: " + partner + ")") + ", und der Partner läuft als Ein- und Ausgang zugleich. Umstellen in Blackmagic Desktop Video Setup (Connector Mapping)"; return; }
  if (io >= 0 && !(io & bmdDeviceSupportsCapture)) { status = "nur Ausgang"; why = "Dieser Anschluss kann in der jetzigen Karten-Einstellung nur ausgeben (Blackmagic Desktop Video Setup)"; return; }
  char hx[16]; snprintf(hx, sizeof hx, "0x%08lX", (unsigned long)hr);
  if (hr == E_ACCESSDENIED) { status = "belegt"; why = std::string("Ein anderes Programm benutzt diesen Anschluss (vMix, OBS, Media Express, Kamera-Kachel mit „DeckLink direkt“)") + (partner.empty() ? "" : " oder sein Partner-Anschluss " + partner + " läuft als Ausgang"); return; }
  status = "Fehler"; why = std::string("Die Karte hat den Eingang abgelehnt (Code ") + hx + ")" + (partner.empty() ? "" : " – der Partner-Anschluss " + partner + " teilt sich die Einheit, läuft er als Ausgang, geht hier kein Eingang"); }
static std::string openInput(int i) {
  if (i < 0 || i >= (int)gIn.size()) return "Eingang gibt es nicht"; In* I = gIn[i]; if (I->open) return "";
  if (I->dl->QueryInterface(IID_IDeckLinkInput, (void**)&I->in) != S_OK || !I->in) { I->status = "Fehler"; return I->err = "Anschluss ist kein Eingang (Desktop Video Setup prüfen)"; }
  I->al = new Alloc(I); I->in->SetVideoInputFrameMemoryAllocator(I->al); I->cb = new Cb(I); I->in->SetCallback(I->cb);
  BMDDisplayMode modes[] = {bmdModeHD1080i50, bmdModeHD1080p50, bmdModeHD1080p25, bmdModeHD720p50, bmdModeHD1080p5994, bmdModeHD1080i5994, bmdMode4K2160p50, bmdMode4K2160p25};
  I->pf = gBits >= 10 ? bmdFormat10BitYUV : bmdFormat8BitYUV; HRESULT hr = E_FAIL; for (BMDDisplayMode m : modes) { hr = I->in->EnableVideoInput(m, I->pf, bmdVideoInputEnableFormatDetection); if (hr == S_OK) { I->cur = m; break; } }
  if (hr == S_OK) { I->ach = 0; for (int c : {16, 8, 2}) if (I->in->EnableAudioInput(bmdAudioSampleRate48kHz, bmdAudioSampleType32bitInteger, c) == S_OK) { I->ach = c; break; } { std::lock_guard<std::mutex> l(I->am); I->ar.reset(); } }
  if (hr != S_OK || I->in->StartStreams() != S_OK) { I->in->DisableVideoInput(); I->in->SetCallback(nullptr); rel(I->in); I->cb->Release(); I->cb = nullptr; I->al->Release(); I->al = nullptr; std::string stt, why; inWhy(I, hr == S_OK ? E_FAIL : hr, stt, why); I->status = stt; logf("Eingang %d (%s) lässt sich nicht öffnen: %s", i, I->name.c_str(), why.c_str()); return I->err = why; }
  I->open = true; I->status = "offen"; I->err = ""; logf("Eingang %d offen", i); return "";
}
static void teardown(In* I, IDeckLinkInput* in, Cb* cb, Alloc* al) {
  in->StopStreams(); in->DisableVideoInput(); in->SetCallback(nullptr);
  { std::lock_guard<std::mutex> l(I->m); if (I->latest) { I->latest->Release(); I->latest = nullptr; } }
  in->SetVideoInputFrameMemoryAllocator(nullptr); in->Release(); if (cb) cb->Release(); if (al) al->Release();
  for (int k = 0; k < 10; k++) { Sleep(100); freePools(I); std::lock_guard<std::mutex> l(I->m); if (I->pools.empty()) break; }
  logf("Eingang %d zu (Restspeicher %zu MB)", I->idx, poolBytes() >> 20);
}
static void closeInput(int i, bool sync = false) {
  if (i < 0 || i >= (int)gIn.size()) return; In* I = gIn[i]; if (!I->open) return; I->open = false; I->status = "zu"; I->hasImg = false;
  IDeckLinkInput* in = I->in; Cb* cb = I->cb; Alloc* al = I->al; I->in = nullptr; I->cb = nullptr; I->al = nullptr;
  if (sync) { flushGpu(); for (auto& f : I->inFlight) if (f) { f->Release(); f = nullptr; } teardown(I, in, cb, al); }
  else std::thread(teardown, I, in, cb, al).detach();   // der Takt läuft weiter; Bilder in Arbeit gibt die Schleife frei
}

/* ---------- DeckLink-Ausgang (SDI): geplante Ausgabe, die Karten-Uhr kann den Takt geben ---------- */
struct DlOut;
class OutCb : public IDeckLinkVideoOutputCallback {
 public:
  explicit OutCb(DlOut* o) : o_(o) {} virtual ~OutCb() {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, LPVOID* ppv) override { *ppv = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; } ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (!r) delete this; return r; }
  HRESULT STDMETHODCALLTYPE ScheduledFrameCompleted(IDeckLinkVideoFrame* f, BMDOutputFrameCompletionResult r) override;
  HRESULT STDMETHODCALLTYPE ScheduledPlaybackHasStopped() override { return S_OK; }
 private: DlOut* o_; std::atomic<ULONG> ref_{1};
};
/* SDI ohne zweite Kopie (Blackmagic-Weg „eigene Bildklasse“): Die Grafikkarte schreibt das fertige UYVY/v210 in einen Lesepuffer,
   die DeckLink-Karte holt es sich direkt dort ab (DMA). Kein memcpy durch den Prozessor. Ein Puffer gehört bis zum
   „Bild gezeigt“-Rückruf der Karte; dann ist er wieder frei. */
static std::atomic<int> gOutLat{3};   // In-to-Out-Latenz der SDI-Ausgänge in Bildern (Vorlauf bei der Karte), 1–8
class RbFrame : public IDeckLinkVideoFrame {
 public:
  ID3D12Resource* rb = nullptr; uint8_t* p = nullptr; long w = 0, h = 0, row = 0; BMDPixelFormat pf = bmdFormat8BitYUV; std::atomic<int> state{0}, pend{0};   // state 1: Grafikkarte schreibt; pend: so oft gerade bei der Karte eingeplant
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, LPVOID* ppv) override { if (iid == IID_IUnknown || iid == IID_IDeckLinkVideoFrame) { *ppv = static_cast<IDeckLinkVideoFrame*>(this); AddRef(); return S_OK; } *ppv = nullptr; return E_NOINTERFACE; }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; } ULONG STDMETHODCALLTYPE Release() override { return --ref_; }   // gehört dem Ausgang, wird dort gelöscht
  long STDMETHODCALLTYPE GetWidth() override { return w; } long STDMETHODCALLTYPE GetHeight() override { return h; } long STDMETHODCALLTYPE GetRowBytes() override { return row; }
  BMDPixelFormat STDMETHODCALLTYPE GetPixelFormat() override { return pf; } BMDFrameFlags STDMETHODCALLTYPE GetFlags() override { return bmdFrameFlagDefault; }
  HRESULT STDMETHODCALLTYPE GetBytes(void** b) override { *b = p; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetTimecode(BMDTimecodeFormat, IDeckLinkTimecode** t) override { *t = nullptr; return S_FALSE; }
  HRESULT STDMETHODCALLTYPE GetAncillaryData(IDeckLinkVideoFrameAncillary** a) override { *a = nullptr; return S_FALSE; }
 private: std::atomic<ULONG> ref_{1};
};
struct DlOut {
  std::vector<RbFrame*> rbf; RbFrame* slotF[FRAMES] = {}; UINT64 slotFv[FRAMES] = {}; RbFrame* lastSent = nullptr; bool zc = false; std::atomic<uint64_t> under{0}, latMiss{0}, adjust{0}, resync{0}; int prevLat = 0;
  Crop crop; DOut dly; bool aOn = false; int64_t rbTick[FRAMES] = {}; std::vector<int32_t> abuf; int id = 0, dev = 0, delay = 0, src = 0; bool master = false, dead = false; IDeckLinkOutput* out = nullptr; IDeckLinkStatus* st = nullptr; OutCb* cb = nullptr; std::string name, mode;
  std::mutex m; std::vector<IDeckLinkMutableVideoFrame*> free; HANDLE tick = nullptr; BMDTimeValue dur = 1000, next = 0; BMDTimeScale scale = 50000;
  std::atomic<uint64_t> late{0}, dropped{0}, done{0}; Tex uyvy; ID3D12Resource* rb[FRAMES] = {}; UINT pitch = 0; bool rbFull[FRAMES] = {}; int w = 0, h = 0; bool v210 = false; UINT rowB = 0; int texW = 0;
  std::mutex sm; std::vector<uint8_t> last; int lastN = 0;   // sm: Planen bei der Karte
  std::deque<std::pair<RbFrame*, int64_t>> rq; int64_t aTick = 0; HANDLE feed = nullptr, pushEv = nullptr; std::thread fth; std::atomic<bool> fstop{false}; std::atomic<uint64_t> rep{0}, skip{0}, pushN{0}, aJump{0}; float aLastL = 0, aLastR = 0; int64_t aPrev = -1;
  int64_t grp = 0;   /* 2.8.5 (Fable): Kennung der Karte – alle Anschlüsse einer Karte teilen sich einen Quarz */
  IDeckLinkConfiguration* cfg = nullptr; bool ppmOk = false; std::atomic<int> ppm{0}; double wT = 0; uint64_t wC = 0, wP = 0, wQ = 0, wN = 0; double ppmAcc = 0, phU = 0, phLast = -1, sx = 0, sy = 0, sxx = 0, sxy = 0, lastErr = 0, lastDelta = 0; int ppmSign = 1;   // Takt-Feinregelung der Karte (Blackmagic: ±127 ppm)
  // Bildsynchronisierer: fertige Bilder warten in rq, die Karte holt im eigenen Takt
};
HRESULT OutCb::ScheduledFrameCompleted(IDeckLinkVideoFrame* f, BMDOutputFrameCompletionResult r) {
  if (r == bmdOutputFrameDisplayedLate) o_->late++; else if (r == bmdOutputFrameDropped) o_->dropped++; o_->done++;
  bool mine = false; for (RbFrame* F : o_->rbf) if (static_cast<IDeckLinkVideoFrame*>(F) == f) { F->pend--; mine = true; break; }   // unser Lesepuffer: einmal weniger bei der Karte
  if (!mine) { std::lock_guard<std::mutex> l(o_->m); o_->free.push_back((IDeckLinkMutableVideoFrame*)f); }
  if (o_->feed) ReleaseSemaphore(o_->feed, 1, nullptr); if (o_->tick) ReleaseSemaphore(o_->tick, 1, nullptr); return S_OK;
}
static std::map<int, DlOut*> gDl; static std::atomic<bool> gIdentRun{false};
static BMDDisplayMode modeFor(int w, int h, int fpsN, int fpsD, bool inter) {
  double f = (double)fpsN / fpsD;
  if (w == 3840) return f > 49 ? bmdMode4K2160p50 : bmdMode4K2160p25;
  if (w == 1280) return f > 59 ? bmdModeHD720p60 : bmdModeHD720p50;
  if (inter) return f > 29.5 ? bmdModeHD1080i6000 : f > 29 ? bmdModeHD1080i5994 : bmdModeHD1080i50;
  if (f > 59.5) return bmdModeHD1080p6000; if (f > 59) return bmdModeHD1080p5994; if (f > 49) return bmdModeHD1080p50; if (f > 29) return bmdModeHD1080p30; return bmdModeHD1080p25;
}
static bool gInter = false;
/* Bildpaket für SDI/Encoder: 8 Bit UYVY oder 10 Bit v210 (Zeilen auf 48 Bildpunkte / 128 Byte gerundet, wie DeckLink es will) */
static void packSetup(Tex& t, int id, bool v210, UINT& rowB, int& texW, UINT& pitch) {
  if (v210) { rowB = (UINT)((gW + 47) / 48) * 128; texW = (int)(rowB / 4); mkTex(t, texW, gH, -1, RTV_PACK0 + id % 64, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_R10G10B10A2_UNORM); }
  else { rowB = (UINT)gW * 2; texW = gW / 2; mkTex(t, texW, gH, -1, RTV_PACK0 + id % 64, D3D12_RESOURCE_STATE_RENDER_TARGET); }
  pitch = (rowB + 255) & ~255u; }
static void packDraw(Tex& t, Tex* S, bool v210, int texW, int w, int h, const Crop* cr = nullptr) {
  float rx = 0, ry = 0, rw = 1, rh = 1; bool part = false;
  if (S && cr && !cr->full()) { cropRect(*cr, S->w, S->h, w, h, rx, ry, rw, rh); part = rx > 0.0005f || ry > 0.0005f || rw < 0.999f || rh < 0.999f;
    if (part) { float u[4] = {gUvr[0], gUvr[1], gUvr[2], gUvr[3]}; gUvr[0] = 0; gUvr[1] = 0; gUvr[2] = 1; gUvr[3] = 1; packDraw(t, nullptr, v210, texW, w, h); gUvr[0] = u[0]; gUvr[1] = u[1]; gUvr[2] = u[2]; gUvr[3] = u[3]; } }   // Rand: erst Schwarz
  if (v210) { draw(rtv(t.rtv), texW, h, S ? S->srv : pgm.srv, psoToV210, rx, ry, rw, rh, S ? 1.f : 0.f, -1, (float)w); return; }   // alpha 0 = Schwarz
  if (S) draw(rtv(t.rtv), texW, h, S->srv, psoToUyvy, rx, ry, rw, rh, 1, -1, (float)w); else { const float bl[4] = {0.5f, 0.0627f, 0.5f, 0.0627f}; cl->ClearRenderTargetView(rtv(t.rtv), bl, 0, nullptr); } }
static void v210Black(uint8_t* d, UINT rowB, int h) { const uint32_t a = 512u | 64u << 10 | 512u << 20, b = 64u | 512u << 10 | 64u << 20; for (int y = 0; y < h; y++) { uint32_t* q = (uint32_t*)(d + (size_t)y * rowB); for (UINT i = 0; i < rowB / 4; i++) q[i] = (i & 1) ? b : a; } }
static void uyvyToV210(const uint8_t* s, int w, int h, uint8_t* d, UINT rowB) {   // Notbild (8 Bit) → v210
  for (int y = 0; y < h; y++) { const uint8_t* r = s + (size_t)y * w * 2; uint32_t* q = (uint32_t*)(d + (size_t)y * rowB); auto px = [&](int x, int c) -> uint32_t { x = std::min(x, w - 1); return (uint32_t)r[(x & ~1) * 2 + c] << 2; };
    auto Y = [&](int x) -> uint32_t { x = std::min(x, w - 1); return (uint32_t)r[x * 2 + 1] << 2; };
    for (int g = 0; g * 6 < w + 5 && (UINT)(g * 4 + 3) < rowB / 4; g++) { int p = g * 6; q[g * 4] = px(p, 0) | Y(p) << 10 | px(p, 2) << 20; q[g * 4 + 1] = Y(p + 1) | px(p + 2, 0) << 10 | Y(p + 2) << 20;
      q[g * 4 + 2] = px(p + 2, 2) | Y(p + 3) << 10 | px(p + 4, 0) << 20; q[g * 4 + 3] = Y(p + 4) | px(p + 4, 2) << 10 | Y(p + 5) << 20; } } }
static void dlPool(DlOut* O, int need) {   // Lesepuffer = Bilder für die Karte (dauerhaft abgebildet)
  while ((int)O->rbf.size() < need) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)O->pitch * O->h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    RbFrame* F = new RbFrame(); if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&F->rb))) { delete F; break; }
    if (FAILED(F->rb->Map(0, nullptr, (void**)&F->p)) || !F->p) { F->rb->Release(); delete F; break; }
    F->w = O->w; F->h = O->h; F->row = (long)O->pitch; F->pf = O->v210 ? bmdFormat10BitYUV : bmdFormat8BitYUV; O->rbf.push_back(F); } }
static void dlFeed(DlOut* O); static void notFill(DlOut* O, uint8_t* d);
static std::string dlOpen(DlOut* O) {
  if (O->dev < 0 || O->dev >= (int)gIn.size()) return "Anschluss gibt es nicht";
  if (gIn[O->dev]->open) return "Anschluss ist gerade als Eingang offen";
  if (gIdentRun) return "„Ausgänge erkennen“ läuft noch – in ein paar Sekunden nochmal";
  { std::lock_guard<std::mutex> l(gDlClM); if (gDlClosing.count(O->dev)) return "Anschluss wird gerade freigegeben – in einer Sekunde nochmal"; }
  if (gIn[O->dev]->dl->QueryInterface(IID_IDeckLinkOutput, (void**)&O->out) != S_OK || !O->out) return "Anschluss kann nicht ausgeben (Desktop Video Setup: als Ausgang einstellen)";
  gIn[O->dev]->dl->QueryInterface(IID_IDeckLinkStatus, (void**)&O->st);
  { IDeckLinkAttributes* at = nullptr; BOOL ok = FALSE; if (gIn[O->dev]->dl->QueryInterface(IID_IDeckLinkAttributes, (void**)&at) == S_OK && at) { { LONGLONG g = 0; if (at->GetInt(BMDDeckLinkDeviceGroupID, &g) == S_OK) O->grp = (int64_t)g; } at->GetFlag(BMDDeckLinkSupportsClockTimingAdjustment, &ok); at->Release(); }   // Karte kann ihren Ausgabetakt fein nachführen?
    O->ppmOk = false; O->ppm = 0; O->ppmAcc = 0; if (ok && gIn[O->dev]->dl->QueryInterface(IID_IDeckLinkConfiguration, (void**)&O->cfg) == S_OK && O->cfg) { O->ppmOk = true; O->cfg->SetInt(bmdDeckLinkConfigClockTimingAdjustment, 0); } }
  BMDDisplayMode md = modeFor(gW, gH, gFpsN, gFpsD, gInter);
  if (O->out->EnableVideoOutput(md, bmdVideoOutputFlagDefault) != S_OK) { rel(O->out); rel(O->st); return "Format geht auf diesem Anschluss nicht – meist ist er im Kartenprofil (Desktop Video Setup) ein Eingang. „Ausgänge erkennen“ zeigt, welche ausgeben können"; }
  O->w = gW; O->h = gH; O->scale = (BMDTimeScale)gFpsN * 1000; O->dur = (BMDTimeValue)gFpsD * 1000;
  O->v210 = gBits >= 10; O->rowB = O->v210 ? (UINT)((gW + 47) / 48) * 128 : (UINT)gW * 2;
  for (int k = 0; k < 6; k++) { IDeckLinkMutableVideoFrame* f = nullptr; if (O->out->CreateVideoFrame(gW, gH, (int32_t)O->rowB, O->v210 ? bmdFormat10BitYUV : bmdFormat8BitYUV, bmdFrameFlagDefault, &f) == S_OK) { void* p = nullptr; f->GetBytes(&p);
      if (O->v210) v210Black((uint8_t*)p, O->rowB, gH); else for (int i = 0; i < gW * gH; i++) { ((uint8_t*)p)[i * 2] = 128; ((uint8_t*)p)[i * 2 + 1] = 16; } O->free.push_back(f); } }
  if (O->free.empty()) { O->out->DisableVideoOutput(); rel(O->out); rel(O->st); return O->v210 ? "10-Bit-Ausgabe (v210) geht auf diesem Ausgang nicht" : "Bildpuffer der Karte fehlen"; }
  O->tick = CreateSemaphoreW(nullptr, 0, 64, nullptr); O->feed = CreateSemaphoreW(nullptr, 0, 64, nullptr); if (!O->pushEv) O->pushEv = CreateEventW(nullptr, FALSE, FALSE, nullptr); O->cb = new OutCb(O); O->out->SetScheduledFrameCompletionCallback(O->cb);
  // 3 Bilder Vorlauf (Puffer), dann Wiedergabe starten
  O->aOn = O->out->EnableAudioOutput(bmdAudioSampleRate48kHz, bmdAudioSampleType32bitInteger, 2, bmdAudioOutputStreamTimestamped) == S_OK;   // Ton eingebettet (Kanal 1/2)
  for (int k = 0; k < gOutLat && !O->free.empty(); k++) { auto* f = O->free.back(); O->free.pop_back(); O->out->ScheduleVideoFrame(f, O->next, O->dur, O->scale);
    if (O->aOn) { unsigned n = (unsigned)std::lround(48000.0 * O->dur / O->scale); O->abuf.assign((size_t)n * 2, 0); unsigned wr = 0; O->out->ScheduleAudioSamples(O->abuf.data(), n, O->next, O->scale, &wr); }
    O->next += O->dur; }
  if (O->out->StartScheduledPlayback(0, O->scale, 1.0) != S_OK) { O->out->DisableVideoOutput(); rel(O->out); rel(O->st); return "Ausgabe startet nicht"; }
  { UINT rb = 0; packSetup(O->uyvy, O->id, O->v210, rb, O->texW, O->pitch); }
  O->zc = O->pitch == O->rowB; if (!O->zc) logf("SDI-Ausgang %d: Zeilenlänge passt nicht direkt (%u/%u) – Bild wird kopiert", O->id, O->pitch, O->rowB);
  dlPool(O, FRAMES + gOutLat + 3); O->prevLat = gOutLat;
  BSTR n = nullptr; gIn[O->dev]->dl->GetDisplayName(&n); O->name = bstr(n); O->mode = std::to_string(gH) + (gInter ? "i" : "p") + std::to_string((int)round((double)gFpsN / gFpsD * (gInter ? 2 : 1)));
  O->rq.clear(); O->aTick = 0; O->aPrev = -1; O->aLastL = O->aLastR = 0; O->wT = 0; O->phU = 0; O->phLast = -1; O->lastErr = 0; O->lastDelta = 0; O->ppmSign = 1; O->fstop = false; O->fth = std::thread(dlFeed, O);
  logf("SDI-Ausgang %d auf %s (%s)%s", O->id, O->name.c_str(), O->mode.c_str(), O->master ? " – gibt den Takt vor" : ""); return "";
}
static void dlClose(DlOut* O) { if (O->fth.joinable()) { O->fstop = true; ReleaseSemaphore(O->feed, 1, nullptr); if (O->pushEv) SetEvent(O->pushEv); O->fth.join(); } O->rq.clear();   // erst den Zubringer anhalten
  doutFree(O->dly); if (O->out && O->aOn) { O->out->DisableAudioOutput(); O->aOn = false; }
  if (O->out) { BMDTimeValue t = 0; O->out->StopScheduledPlayback(0, &t, O->scale); O->out->SetScheduledFrameCompletionCallback(nullptr); O->out->DisableVideoOutput(); }
  flushGpu(); { std::lock_guard<std::mutex> l(O->m); for (auto* f : O->free) f->Release(); O->free.clear(); }
  for (RbFrame* F : O->rbf) { if (F->rb) { F->rb->Unmap(0, nullptr); F->rb->Release(); } delete F; } O->rbf.clear(); O->lastSent = nullptr; for (auto& x : O->slotF) x = nullptr;
  for (auto& b : O->rb) rel(b); rel(O->uyvy.r); if (O->cfg) { O->cfg->SetInt(bmdDeckLinkConfigClockTimingAdjustment, 0); } rel(O->cfg); O->ppmOk = false; rel(O->st); rel(O->out); if (O->cb) { O->cb->Release(); O->cb = nullptr; } if (O->tick) CloseHandle(O->tick); O->tick = nullptr; if (O->feed) CloseHandle(O->feed); O->feed = nullptr; if (O->pushEv) CloseHandle(O->pushEv); O->pushEv = nullptr;
}
/* 2.8.1: SDI-Ausgang freigeben, ohne den Takt anzuhalten. Die Takt-Schleife nimmt ihn nur aus der Liste; Karte anhalten (das kann im Treiber
   dauern und andere Anschlüsse derselben Karte kurz festhalten) passiert in einem eigenen Faden, die Puffer gibt die Schleife später frei,
   wenn die Grafikkarte sicher fertig ist. */
static void dlCloseAsync(DlOut* O) {
  doutFree(O->dly); const UINT64 fv = fenceVal + 1; { std::lock_guard<std::mutex> l(gDlClM); gDlClosing.insert(O->dev); }
  std::thread([O, fv] {
    if (O->fth.joinable()) { O->fstop = true; if (O->feed) ReleaseSemaphore(O->feed, 1, nullptr); if (O->pushEv) SetEvent(O->pushEv); O->fth.join(); }
    if (O->out && O->aOn) { O->out->DisableAudioOutput(); O->aOn = false; }
    if (O->out) { BMDTimeValue t = 0; O->out->StopScheduledPlayback(0, &t, O->scale); O->out->SetScheduledFrameCompletionCallback(nullptr); O->out->DisableVideoOutput(); }
    { std::lock_guard<std::mutex> l(O->m); for (auto* f : O->free) f->Release(); O->free.clear(); }
    if (O->cfg) O->cfg->SetInt(bmdDeckLinkConfigClockTimingAdjustment, 0); rel(O->cfg); rel(O->st); rel(O->out); if (O->cb) { O->cb->Release(); O->cb = nullptr; }
    if (O->tick) CloseHandle(O->tick); O->tick = nullptr; if (O->feed) CloseHandle(O->feed); O->feed = nullptr; if (O->pushEv) CloseHandle(O->pushEv); O->pushEv = nullptr;
    const int dv = O->dev, id = O->id; logf("SDI-Ausgang %d freigegeben (Takt lief weiter)", id);
    std::lock_guard<std::mutex> l(gLaterM); gLater.push_back({nullptr, -1, fv, [O, dv] {
      for (RbFrame* F : O->rbf) { if (F->rb) { F->rb->Unmap(0, nullptr); F->rb->Release(); } delete F; } O->rbf.clear(); for (auto& b : O->rb) rel(b); rel(O->uyvy.r); delete O;
      std::lock_guard<std::mutex> l2(gDlClM); gDlClosing.erase(dv); }}); }).detach(); }
struct RefC { double t = 0; bool v = false; double lostT = 0; };
static std::map<void*, RefC> gRefC;   /* 2.8.3 (Fable B8): Referenz je Ausgang höchstens einmal je Sekunde beim Treiber abfragen (nur Takt-Schleife);
                                          ein kurzer Ausfall der Referenz (< 2,5 s) wechselt den Taktgeber nicht */
static bool dlRefLocked(DlOut* O);
static bool dlRefCached(DlOut* O) { RefC& c = gRefC[(void*)O]; const double t = qnow(); if (t - c.t < 1.0) return c.v; c.t = t; const bool now = dlRefLocked(O);
  if (now) { c.v = true; c.lostT = 0; } else if (c.v) { if (c.lostT == 0) c.lostT = t; if (t - c.lostT >= 2.5) c.v = false; } return c.v; }
static bool dlRefLocked(DlOut* O) { if (!O || !O->st) return false; LONGLONG v = 0; return SUCCEEDED(O->st->GetFlag(bmdDeckLinkStatusReferenceSignalLocked, (BOOL*)&v)) && v; }
// Programm → UYVY auf der GPU → Rücklesepuffer (Bild n), Bild n-1 an die Karte
static void dlRecord() {
  for (auto& kv : gDl) { DlOut* O = kv.second; if (O->dead || !O->out || O->w != pgm.w) continue; Tex* S = srcTex(O->src, O->delay, O->dly);
    barrier(O->uyvy.r, O->uyvy.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    packDraw(O->uyvy, S, O->v210, O->texW, O->w, O->h, &O->crop);
    barrier(O->uyvy.r, O->uyvy.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = O->uyvy.r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    RbFrame* F = nullptr; { std::lock_guard<std::mutex> sl(O->sm);   // frei = nicht in Arbeit, nicht bei der Karte, nicht wartend, nicht das zuletzt gesendete (Wiederholung)
      auto busy = [&](RbFrame* x) { if (x->state != 0 || x->pend > 0 || x == O->lastSent) return true; for (auto& q : O->rq) if (q.first == x) return true; return false; };
      for (RbFrame* x : O->rbf) if (!busy(x)) { F = x; break; }
      if (!F) { dlPool(O, (int)O->rbf.size() + 1); if (!O->rbf.empty() && !busy(O->rbf.back())) F = O->rbf.back(); }
      if (F) F->state = 1; }
    if (!F) { O->dropped++; continue; }
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = F->rb; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint.Footprint = {O->v210 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)O->texW, (UINT)O->h, 1, O->pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); O->slotF[fi] = F; O->slotFv[fi] = fenceVal + 1; O->rbTick[fi] = gTick - 1; }
}
// ---- Ausgänge erkennen: jedes freie SDI zeigt kurz ein Testbild mit seiner Nummer (wie „Identify“ in Desktop Video Setup) ----
static void identDraw(uint8_t* d, int w, int h, int rowB, int n, const std::string& name, COLORREF col, const wchar_t* fmt) {
  HDC dc = CreateCompatibleDC(nullptr); BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
  void* px = nullptr; HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &px, nullptr, 0); if (!bm || !px) { DeleteDC(dc); return; } HGDIOBJ ob = SelectObject(dc, bm);
  RECT r = {0, 0, w, h}; HBRUSH b = CreateSolidBrush(col); FillRect(dc, &r, b); DeleteObject(b);
  HBRUSH wb = CreateSolidBrush(RGB(255, 255, 255)); for (int t = 0; t < h / 60; t++) { RECT e = {t, t, w - t, h - t}; FrameRect(dc, &e, wb); } DeleteObject(wb);   // weißer Rand: Bild nicht beschnitten?
  SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
  wchar_t big[32]; swprintf(big, 32, L"SDI %d", n);
  HFONT f1 = CreateFontW(-(h * 40 / 100), 0, 0, 0, FW_HEAVY, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); HGDIOBJ of = SelectObject(dc, f1);
  RECT r1 = {0, h * 14 / 100, w, h * 64 / 100}; DrawTextW(dc, big, -1, &r1, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  HFONT f2 = CreateFontW(-(h * 6 / 100), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); SelectObject(dc, f2);
  int wl = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, nullptr, 0); std::wstring wn(wl > 0 ? wl : 1, 0); MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, &wn[0], wl); wn.resize(wcslen(wn.c_str()));
  std::wstring l2 = wn + L"  ·  " + fmt; RECT r2 = {0, h * 66 / 100, w, h * 76 / 100}; DrawTextW(dc, l2.c_str(), -1, &r2, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  RECT r3 = {0, h * 78 / 100, w, h * 86 / 100}; DrawTextW(dc, L"Flitzi Local · Ausgänge erkennen", -1, &r3, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
  SelectObject(dc, of); DeleteObject(f1); DeleteObject(f2); GdiFlush();
  const uint8_t* s = (const uint8_t*)px;   // BGRA → UYVY (BT.709, begrenzter Bereich)
  for (int y = 0; y < h; y++) { const uint8_t* a = s + (size_t)y * w * 4; uint8_t* o = d + (size_t)y * rowB;
    for (int x = 0; x + 1 < w; x += 2) { double R0 = a[x * 4 + 2], G0 = a[x * 4 + 1], B0 = a[x * 4], R1 = a[x * 4 + 6], G1 = a[x * 4 + 5], B1 = a[x * 4 + 4];
      auto Y = [](double R, double G, double B) { return (uint8_t)std::lround(16 + 0.1826 * R + 0.6142 * G + 0.0620 * B); };
      double R = (R0 + R1) / 2, G = (G0 + G1) / 2, B = (B0 + B1) / 2;
      o[x * 2] = (uint8_t)std::lround(128 - 0.1006 * R - 0.3386 * G + 0.4392 * B); o[x * 2 + 1] = Y(R0, G0, B0); o[x * 2 + 2] = (uint8_t)std::lround(128 + 0.4392 * R - 0.3989 * G - 0.0403 * B); o[x * 2 + 3] = Y(R1, G1, B1); } }
  SelectObject(dc, ob); DeleteObject(bm); DeleteDC(dc); }
static bool dlUsedOut(int i) { std::lock_guard<std::mutex> l(gSnapM); return gSnap.dlDevs.count(i) > 0; }   /* R11-5: läuft dieser Anschluss gerade als SDI-Ausgang? */
static std::string dlIdent(int secs) {
  if (gIdentRun.exchange(true)) return "[]";
  static const COLORREF C[8] = {RGB(200, 40, 40), RGB(30, 120, 220), RGB(30, 160, 80), RGB(220, 140, 20), RGB(140, 60, 200), RGB(20, 160, 170), RGB(210, 60, 140), RGB(110, 110, 120)};
  std::set<int> used; { std::lock_guard<std::mutex> l(gSnapM); used = gSnap.dlDevs; }   /* 2.8.5 (Fable N2): aus der Momentaufnahme */
  struct On { IDeckLinkOutput* o; IDeckLinkMutableVideoFrame* f; }; std::vector<On> on; std::string a = "["; bool first = true;
  struct Md { BMDDisplayMode m; const wchar_t* t; int w, h; }; const Md tryM[] = {{modeFor(gW, gH, gFpsN, gFpsD, gInter), L"wie Projekt", gW, gH}, {bmdModeHD1080p50, L"1080p50", 1920, 1080}, {bmdModeHD1080i50, L"1080i50", 1920, 1080}, {bmdModeHD720p50, L"720p50", 1280, 720}};
  for (size_t i = 0; i < gIn.size(); i++) { std::string st = "ok", fm;
    if (gIn[i]->open) st = "eingang"; else if (used.count((int)i)) st = "belegt";
    IDeckLinkOutput* o = nullptr; if (st == "ok" && (gIn[i]->dl->QueryInterface(IID_IDeckLinkOutput, (void**)&o) != S_OK || !o)) { st = "nur-eingang"; o = nullptr; }
    if (o) { const Md* ok = nullptr; for (const Md& m : tryM) if (o->EnableVideoOutput(m.m, bmdVideoOutputFlagDefault) == S_OK) { ok = &m; break; }
      if (!ok) { st = "nur-eingang"; o->Release(); o = nullptr; }
      else { IDeckLinkMutableVideoFrame* f = nullptr; int rb = ok->w * 2;
        if (o->CreateVideoFrame(ok->w, ok->h, rb, bmdFormat8BitYUV, bmdFrameFlagDefault, &f) == S_OK && f) { void* p = nullptr; f->GetBytes(&p); identDraw((uint8_t*)p, ok->w, ok->h, rb, (int)i + 1, gIn[i]->name, C[i % 8], ok->t); o->DisplayVideoFrameSync(f); on.push_back({o, f}); fm = narrow(ok->t); }
        else { st = "fehler"; o->DisableVideoOutput(); o->Release(); o = nullptr; } } }
    if (!first) a += ","; first = false; a += JW().n("i", (double)i).t("name", gIn[i]->name).t("st", st).t("fmt", fm).done(); }
  logf("Ausgänge erkennen: %d SDI zeigen ihre Nummer für %d s", (int)on.size(), secs);
  std::thread([on, secs] { Sleep((DWORD)secs * 1000); for (auto& x : on) { x.o->DisableVideoOutput(); x.f->Release(); x.o->Release(); } gIdentRun = false; }).detach();
  return a + "]"; }
static void dlSchedOne(DlOut* O, IDeckLinkVideoFrame* f, int64_t atick) {   // ein Bild (und den Ton dazu) an die Karte
  const double sT0 = qnow(); HRESULT hr = O->out->ScheduleVideoFrame(f, O->next, O->dur, O->scale); { const int64_t us = (int64_t)((qnow() - sT0) * 1e6); upMax(gSchedNow, us); upMax(gSchedMax, us); }   /* N7 */
  if (O->aOn) {   /* Ton gehört immer zu genau diesem Bild (gleiche Zeitmarke, gleicher Takt) → kein Versatz. Wird ein Bild wiederholt oder
                    ausgelassen, passiert mit dem Ton dasselbe; der Übergang wird in 2 ms weich überblendet (kein Knacken). */
    const ABlk* B = O->src == 3 || atick < 0 ? nullptr : aBlk(atick - (O->src == 0 ? O->delay : 0)); unsigned n = B ? (unsigned)(B->s.size() / 2) : (unsigned)std::lround(48000.0 * O->dur / O->scale);
    const bool cont = atick >= 0 && atick == O->aPrev + 1; if (!cont && O->aPrev >= 0) { O->aJump++; gAJump++; } const unsigned xf = cont ? 0u : std::min(96u, n);
    O->abuf.resize((size_t)n * 2);
    for (unsigned k = 0; k < n; k++) { float L = B ? B->s[(size_t)k * 2] : 0.f, R = B ? B->s[(size_t)k * 2 + 1] : 0.f;
      if (k < xf) { float w = (float)(k + 1) / (float)(xf + 1); L = O->aLastL * (1 - w) + L * w; R = O->aLastR * (1 - w) + R * w; }
      O->abuf[(size_t)k * 2] = (int32_t)std::lround(std::max(-1.f, std::min(1.f, L)) * 2147483520.0); O->abuf[(size_t)k * 2 + 1] = (int32_t)std::lround(std::max(-1.f, std::min(1.f, R)) * 2147483520.0); }
    if (n) { O->aLastL = B ? B->s[(size_t)(n - 1) * 2] : 0.f; O->aLastR = B ? B->s[(size_t)(n - 1) * 2 + 1] : 0.f; } O->aPrev = atick;
    unsigned wr = 0; O->out->ScheduleAudioSamples(O->abuf.data(), n, O->next, O->scale, &wr); }
  O->next += O->dur; (void)hr; }
/* SDI als Bildsynchronisierer (wie ein Frame-Sync im Broadcast): Die Takt-Schleife legt fertige Bilder in eine kurze Warteschlange,
   die Karte holt im eigenen Takt genau ein Bild je gezeigtem Bild ab (Zubringer-Faden). Läuft die Karte schneller, wird das letzte Bild
   wiederholt; läuft sie langsamer, fällt das älteste wartende Bild weg. Die Zeitmarken laufen dadurch immer lückenlos weiter –
   kein Neuausrichten, kein Dauer-„zu spät“, auch nicht nach einer kurzen Stockung oder einem Wechsel des Taktgebers. */
static void dlSend() {   // Takt-Schleife: fertige Bilder (Grafikkarte durch) in die Warteschlange
  UINT64 done = fence->GetCompletedValue();
  for (auto& kv : gDl) { DlOut* O = kv.second; if (O->dead || !O->out) continue;
    int ord[FRAMES]; for (int k = 0; k < FRAMES; k++) ord[k] = k; std::sort(ord, ord + FRAMES, [&](int a, int b) { return O->slotFv[a] < O->slotFv[b]; });
    for (int oi = 0; oi < FRAMES; oi++) { int k = ord[oi]; RbFrame* F = O->slotF[k]; if (!F || O->slotFv[k] > done) continue; O->slotF[k] = nullptr;
      { std::lock_guard<std::mutex> sl(O->sm); F->state = 0; O->rq.push_back({F, O->rbTick[k]}); O->pushN++;
        while ((int)O->rq.size() > gOutLat) { O->rq.pop_front(); O->skip++; } }   // Karte dauerhaft langsamer als der Takt: ältestes Bild fällt weg
      if (O->pushEv) SetEvent(O->pushEv); } }   // Zubringer sofort wecken: neues Bild kann zur Karte   // höchstens 2 wartend: Spielraum für Schwankungen, kaum Latenz   // Karte langsamer als der Takt: ältestes Bild fällt weg
}
/* 2.8.6 (Fable R11-2): Welcher Ton-Block gehört zum nächsten Bild der Karte? Der Ton läuft immer fortlaufend (Block für Block), auch wenn
   das Bild wiederholt wird oder nach einem Hänger ein älteres Bild nachkommt. Nur wenn Bilder ausgefallen sind (Abstand ab 2 Blöcke, oder
   1 Block und der übersprungene ist still), springt der Ton auf den Block des Bildes. Fehlt der nächste Block noch: warten, solange die
   Karte Vorlauf hat. Hat sie keinen mehr und steht die Takt-Schleife, mischt der Zubringer den Block selbst. Rückgabe false = warten. */
static const ABlk* aBlk(int64_t tick);
static bool aPick(int64_t& seq, int64_t ft, unsigned buf, int64_t& at) {
  int64_t need = seq + 1;
  if (ft >= 0) { const int64_t d = ft - need; bool jump = d >= 2 || d < -(AH_N / 2) || seq <= 0;
    if (!jump && d == 1) { const ABlk* b = aBlk(need); float pk = 0; if (b) for (float v : b->s) pk = std::max(pk, std::fabs(v)); jump = pk < 0.001f; }
    if (jump) need = ft; }
  if (need < gTickA.load()) { at = need; return true; }
  if (buf > 1) { gAudWait++; return false; }
  const double per = (double)gFpsD / gFpsN;
  if (qnow() - gTickT.load() > per * 1.25) { for (int tr = 0; tr < 5 && need >= gTickA.load(); tr++) { std::unique_lock<std::mutex> l(gAmixM, std::try_to_lock); if (!l.owns_lock()) { Sleep(0); continue; }
      for (int g = 0; gTick <= need && g < 3; g++) { amixTick(true); gStallBlk++; gAudOnDemand++; } } }
  if (need < gTickA.load()) { at = need; return true; }
  gAudRep++; at = seq; return true; }
static bool dlFeedOne(DlOut* O, unsigned buf) {   // ein Bild an die Karte (sm hält der Aufrufer); buf: Bilder, die die Karte noch im Vorlauf hat
  IDeckLinkVideoFrame* send = nullptr; int64_t ft = -1, at = -1; bool rpt = false;
  if (!(gNotLong && gNotMode != 0) && (!O->rq.empty() || O->lastSent)) { int64_t sq = O->aTick; if (!aPick(sq, O->rq.empty() ? -1 : O->rq.front().second, buf, at)) return false; }
  auto cardFrame = [&]() -> IDeckLinkMutableVideoFrame* { std::lock_guard<std::mutex> l(O->m); if (O->free.empty()) return nullptr; auto* f = O->free.back(); O->free.pop_back(); return f; };
  if (gNotLong && gNotMode != 0) { auto* f = cardFrame(); if (!f) return false; void* d = nullptr; f->GetBytes(&d); notFill(O, (uint8_t*)d); send = f; }   // Notbetrieb: Notbild / Schwarz
  else { RbFrame* F = nullptr;
    if (!O->rq.empty()) { F = O->rq.front().first; ft = O->rq.front().second; O->rq.pop_front(); } else { F = O->lastSent; if (F) { O->rep++; gSdiRepT++; rpt = true; } }   // nichts Neues: letztes Bild wiederholen
    if (!F) { auto* f = cardFrame(); if (!f) return false; void* d = nullptr; f->GetBytes(&d); if (O->v210) v210Black((uint8_t*)d, O->rowB, O->h); else for (size_t i = 0; i < (size_t)O->rowB * O->h; i += 2) { ((uint8_t*)d)[i] = 128; ((uint8_t*)d)[i + 1] = 16; } send = f; }
    else if (O->zc) { F->pend++; send = F; O->lastSent = F; }
    else { auto* f = cardFrame(); if (!f) { O->dropped++; return false; } void* d = nullptr; f->GetBytes(&d); for (int y = 0; y < O->h; y++) memcpy((uint8_t*)d + (size_t)y * O->rowB, F->p + (size_t)y * O->pitch, (size_t)O->rowB); send = f; O->lastSent = F; } }
  if (gNot) gNotFr++;
  /* 2.8.5 (Fable R10-1): Wiederholtes Bild bekommt den NÄCHSTEN Ton-Block, wenn es ihn schon gibt (bei Stillstand mischt der Wächter weiter) – der Ton läuft durch. */
  (void)ft; (void)rpt; if (at >= 0) O->aTick = at;   /* Ton fortlaufend (aPick); Notbild/Schwarz: Stille */
  dlSchedOne(O, send, at); return true; }
/* Takt-Nachführung (Software-PLL, nur wenn die Karte frei läuft und nicht selbst Taktgeber ist):
   Bei jedem gezeigten Bild der Karte wird die Phase gegen den Takt der Maschine gemessen (Hochpräzisions-Uhr). Die Steigung der Phase
   über 30 s ist die Taktabweichung in ppm; die Karte wird mit bmdDeckLinkConfigClockTimingAdjustment (±127 ppm, Blackmagic-Weg für
   frei laufende Ausgänge) nachgeführt. Ergebnis: keine Bildwiederholungen/-auslassungen und keine Ton-Sprünge im Dauerbetrieb. */
static void dlSteer(DlOut* O) {
  const double per = (double)O->dur / (double)O->scale, now = qnow(), tk = gTickT;
  if (tk <= 0 || per <= 0) return;
  /* 2.8.5 (Fable, R10): Phase gegen das feinere der beiden Raster messen. Läuft die Karte mit halber Bildrate des Projekts (z. B. 1080i50 bei 50p) oder
     umgekehrt, sprang die Messung sonst um ein halbes Bild hin und her – das sah wie eine riesige Taktabweichung aus (falsche „127 ppm“-Warnung). */
  const double mper = (double)gFpsD / gFpsN, g = std::min(per, mper > 0 ? mper : per);
  double ph = std::fmod(now - tk, g); if (ph < 0) ph += g;
  if (O->phLast >= 0) { double d = ph - O->phLast; if (d > g / 2) d -= g; else if (d < -g / 2) d += g; O->phU += d; } O->phLast = ph;
  if (O->wT == 0) { O->wT = now; O->sx = O->sy = O->sxx = O->sxy = 0; O->wN = 0; }
  double x = now - O->wT; O->sx += x; O->sy += O->phU; O->sxx += x * x; O->sxy += x * O->phU; O->wN++;
  if (x < 30) return;
  double n = (double)O->wN, den = n * O->sxx - O->sx * O->sx; double slope = den > 0 ? (n * O->sxy - O->sx * O->sy) / den : 0;   // s/s
  double err = slope * 1e6;   // ppm: > 0 = Karte zeigt ihre Bilder immer später gegen den Takt = Karte langsamer
  O->wT = 0; O->phU = 0; O->phLast = -1;
  const bool sameCard = O->grp != 0 && O->grp == gClkGrp.load();   /* Taktgeber sitzt auf derselben Karte: gleicher Quarz, nichts nachzuführen (Nachführen würde den Taktgeber selbst verstellen) */
  bool steer = O->ppmOk && !O->master && (void*)O != gClkD.load() && !dlRefLocked(O) && !sameCard;
  if (!steer) { if (O->ppm != 0 && O->cfg) { O->ppm = 0; O->ppmAcc = 0; O->cfg->SetInt(bmdDeckLinkConfigClockTimingAdjustment, 0); } return; }
  if (std::fabs(O->lastDelta) > 8 && std::fabs(err) > std::fabs(O->lastErr) * 1.3 && (err > 0) == (O->lastErr > 0)) { O->ppmSign = -O->ppmSign; O->ppmAcc = 0; logf("SDI %s: Richtung der Takt-Nachführung umgedreht", O->name.c_str()); }   // Karte reagiert andersherum
  double delta = O->ppmSign * err * 0.7; double na = std::max(-127.0, std::min(127.0, O->ppmAcc + delta)); O->lastDelta = na - O->ppmAcc; O->lastErr = err; O->ppmAcc = na;
  int v = (int)std::lround(na); if (v != O->ppm) { O->ppm = v; O->cfg->SetInt(bmdDeckLinkConfigClockTimingAdjustment, v); }
  static thread_local ULONGLONG lastW = 0; ULONGLONG nm = GetTickCount64();
  if (std::fabs(na) >= 126.5 && nm - lastW > 120000) { lastW = nm; logf("SDI %s: Takt dieser Karte weicht mehr als 127 ppm vom Taktgeber ab (gemessen %.0f ppm) – die Karte gleicht mit Bildwiederholung aus. Abhilfe: Referenz an beide Karten oder alle Sende-Ausgänge auf die Karte des Taktgebers.", O->name.c_str(), err); }
}
static void dlFeed(DlOut* O) {   // Zubringer: läuft im Takt der Karte (Rückruf je gezeigtem Bild) und bei jedem neuen fertigen Bild
  /* Elastischer Puffer (Blackmagic: Vorlauf halten, Nachschub aus dem Rückruf): Die Karte hält bis zu „Latenz“ Bilder. Fehlt nach einem gezeigten
     Bild gerade das neue, wird NICHT sofort wiederholt – die Karte hat noch Vorlauf; das Bild kommt einen Augenblick später (Wecken beim Einreihen).
     Nur wenn die Karte bis auf ein Bild leer zu laufen droht, wird das letzte Bild wiederholt. So übersteht SDI eine Stockung von bis zu
     (Latenz − 1) Bildern ohne Wiederholung und ohne Auslassung. */
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  /* 2.8.1: Der Zubringer verlässt sich nicht mehr allein auf die Rückrufe der Karte (die bei einem Umbau an einem anderen Anschluss derselben Karte
     ausbleiben können): spätestens jedes halbe Bild schaut er selbst nach dem Füllstand. */
  const DWORD toMs = (DWORD)std::max(4.0, std::min(20.0, (double)O->dur / (double)O->scale * 500));
  double lastRun = 0;
  while (!O->fstop) { HANDLE hs[2] = {O->feed, O->pushEv}; DWORD w = WaitForMultipleObjects(2, hs, FALSE, toMs); if (O->fstop) break;
    { const double tn = qnow(); if (lastRun > 0) { const int64_t us = (int64_t)((tn - lastRun) * 1e6); upMax(gFeedGapNow, us); upMax(gFeedGapMax, us); } lastRun = tn; }   /* N7: Pause seit dem letzten Durchlauf */
    const bool comp = w == WAIT_OBJECT_0;
    std::lock_guard<std::mutex> sl(O->sm); const int lat = gOutLat; unsigned buf = 0; O->out->GetBufferedVideoFrameCount(&buf);
    /* Steht die Takt-Schleife (kein neues Bild seit 1,5 Bildern), füllt der Zubringer selbst mit dem letzten Bild auf – die Karte läuft nie leer.
       Läuft gerade ein angekündigter Umbau, legt er dabei ca. 0,4 s Vorlauf an (falls der Treiber ihn gleich selbst festhält). Läuft alles normal,
       ändert sich nichts: kein zusätzliches Stehen, keine zusätzliche Latenz. */
    const double fper = (double)O->dur / (double)O->scale, stall = qnow() - gBeat; const bool late = stall > fper * 1.5;
    /* 2.8.6 (Fable R11-2): Kein Polster mehr bei einem angekündigten Umbau. Das Polster plante Bilder im Voraus ein, für die es noch keinen
       Ton gab – sie gingen mit Stille zur Karte (hörbare Lücke nach jedem Umbau). Der Zubringer füllt jetzt nur im Tempo der Karte nach. */
    const int tgt = lat;
    if (buf == 0) { O->under++; gSdiUnderT++; O->latMiss++; BMDTimeValue hw = 0; double sp = 0; O->out->GetScheduledStreamTime(O->scale, &hw, &sp); O->next = hw + O->dur * lat;   // Karte leer (darf nicht vorkommen): neu ansetzen
      static thread_local ULONGLONG lastLog = 0; ULONGLONG nm = GetTickCount64(); if (nm - lastLog > 5000) { lastLog = nm; logf("SDI %s: Karte war leer – neu angesetzt (Latenz %d)", O->name.c_str(), lat); } }
    for (int g = 0; (int)buf < tgt && g < 8 + tgt; g++) { if (!late && O->rq.empty() && buf > 1 && O->lastSent) break;   // noch Vorlauf: auf das neue Bild warten statt wiederholen
      if (!dlFeedOne(O, buf)) break; buf++; }
    if (comp) dlSteer(O); }
}
static void notFill(DlOut* O, uint8_t* d) {   // Bild für den Notbetrieb: Notbild (passende Größe), sonst letztes Bild, sonst Schwarz
  size_t n = (size_t)O->rowB * O->h; int md = gNotMode;
  if (md == 1) { std::lock_guard<std::mutex> l(gNotM); size_t n8 = (size_t)O->w * O->h * 2; if (gNotW == O->w && gNotH == O->h && gNotImg.size() == n8) { if (O->v210) uyvyToV210(gNotImg.data(), O->w, O->h, d, O->rowB); else memcpy(d, gNotImg.data(), n); return; } }
  if (md != 2) { if (O->lastSent) { for (int y = 0; y < O->h; y++) memcpy(d + (size_t)y * O->rowB, O->lastSent->p + (size_t)y * O->pitch, (size_t)O->rowB); return; }   // Notbetrieb: letztes gezeigtes Bild (sm hält der Aufrufer)
    if (O->last.size() == n) { memcpy(d, O->last.data(), n); return; } }
  if (O->v210) { v210Black(d, O->rowB, O->h); return; } for (size_t i = 0; i < n; i += 2) { d[i] = 128; d[i + 1] = 16; } }
static void notThread() { double hb = 0; uint64_t st0 = 0;
  while (gRun) { double b = gBeat; if (b <= 0) { Sleep(10); continue; } double per = (double)gFpsD / gFpsN, late = qnow() - b;
    bool hang = late > std::max(0.25, per * 8), lng = late > NOT_LONG_S;
    if (!hang && !gNot && late < per * 1.2) st0 = gStallBlk.load();
    if (hang != gNot) { gNot = hang; if (hang) { gNotN++; hb = b; logf("NOTBETRIEB: Takt-Schleife steht seit %.0f ms – SDI wiederholt das letzte Bild, der Ton läuft weiter", late * 1000); }
      else { const double ms = (b - hb) * 1000; const uint64_t blk = gStallBlk.load() - st0; gNotLastAt = qnow(); gNotLastMs = ms; gNotLastBlk = blk;
        logf("Notbetrieb beendet (Takt stand %.0f ms, dabei %llu Ton-Blöcke überbrückt)", ms, (unsigned long long)blk); } }
    if (lng != gNotLong) { gNotLong = lng; if (lng && gNotMode != 0) logf("Stillstand länger als %.0f s – SDI-Ausgänge bekommen jetzt %s", NOT_LONG_S, gNotMode == 1 ? "das Notbild" : "Schwarz"); }
    /* 2.8.6 (Fable R11-2): Ton überbrücken nach der Uhr, nicht nach dem Schleifen-Anfang. Der Block eines Taktes ist Sache der Schleife; erst wenn er
       1,25 Bilddauern nach dem Takt noch fehlt, mischt dieser Faden ihn (Mikrofone, Kamera-Ton, Jingles, Testton; Clips stehen mit ihrem Bild).
       Vorher zählte die Zeit ab dem Schleifen-Anfang – dazu gehört das Warten auf den Takt. Schon 6 ms Verspätung lösten einen Zusatz-Block aus,
       den dann niemand spielte (Kamera-Ton „Lücken“, stallBlk stieg ohne Notbetrieb). */
    { const double tt = gTickT.load(); const int64_t S = gPerN.load(); const double dt = qnow() - tt;
      if (tt > 0 && S > 0 && dt > per * 1.25) { const int64_t exp = S - 1 + (int64_t)std::floor(dt / per - 0.25);
        if (gTickA.load() < exp) { std::unique_lock<std::mutex> l(gAmixM, std::try_to_lock);
          if (l.owns_lock()) for (int g = 0; gTick < exp && g < 4 && gPerN.load() == S && gRun; g++) { amixTick(true); gStallBlk++; } }
        Sleep(1); }
      else Sleep(late > per ? 1 : 5); }
  }   /* die SDI-Ausgänge bedient der Zubringer im Takt der Karte weiter (Wiederholung; nach 2 s je nach Einstellung Notbild/Schwarz) */
}
static DlOut* dlMaster() { for (auto& kv : gDl) if (kv.second->master && !kv.second->dead && kv.second->out) return kv.second; return nullptr; }

/* ---------- Encoder-Ausgänge (Stream / Aufnahme): Program als UYVY über eine Pipe an ffmpeg (startet die App) ---------- */
struct EncOut { DOut dly; int id = 0, src = 0, delay = 0, w = 0, h = 0; bool dead = false; bool want10 = false, v210 = false; UINT rowB = 0; int texW = 0; std::wstring pipe; Tex uyvy; ID3D12Resource* rb[FRAMES] = {}; bool rbFull[FRAMES] = {}; UINT pitch = 0;
  std::mutex m; std::condition_variable cv; std::deque<std::vector<uint8_t>*> q; std::vector<std::vector<uint8_t>*> pool; std::atomic<bool> run{true}, conn{false}; std::thread th;
  std::atomic<uint64_t> sent{0}, dropped{0}, waits{0}; };
static std::map<int, EncOut*> gEnc;
static void encWriter(EncOut* E) {
  while (E->run) {
    HANDLE p = CreateNamedPipeW(E->pipe.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 23, 0, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    OVERLAPPED ov = {}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); ConnectNamedPipe(p, &ov);
    if (GetLastError() == ERROR_IO_PENDING) { while (E->run && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} }
    if (!E->run) { CancelIo(p); CloseHandle(ov.hEvent); CloseHandle(p); break; }
    { std::lock_guard<std::mutex> l(E->m); for (auto* b : E->q) E->pool.push_back(b); E->q.clear(); } E->conn = true; logf("Encoder %d: ffmpeg verbunden", E->id);
    while (E->run) { std::vector<uint8_t>* b = nullptr; { std::unique_lock<std::mutex> l(E->m); E->cv.wait_for(l, std::chrono::milliseconds(200), [&] { return !E->q.empty() || !E->run; }); if (E->q.empty()) continue; b = E->q.front(); E->q.pop_front(); }
      bool ok = true; size_t off = 0; while (ok && off < b->size()) { DWORD wr = 0; ResetEvent(ov.hEvent); BOOL r = WriteFile(p, b->data() + off, (DWORD)std::min<size_t>(b->size() - off, 1 << 22), &wr, &ov);
        if (!r && GetLastError() == ERROR_IO_PENDING) { while (E->run && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {}   // nie unbegrenzt warten: liest ffmpeg nicht mehr, kann trotzdem geschlossen werden
          if (!E->run) { CancelIoEx(p, &ov); GetOverlappedResult(p, &ov, &wr, TRUE); ok = false; break; } r = GetOverlappedResult(p, &ov, &wr, FALSE); }
        if (!r || !wr) ok = false; off += wr; }
      { std::lock_guard<std::mutex> l(E->m); E->pool.push_back(b); } if (!ok) break; E->sent++; }
    E->conn = false; logf("Encoder %d: ffmpeg getrennt", E->id); CancelIo(p); DisconnectNamedPipe(p); CloseHandle(ov.hEvent); CloseHandle(p);
  }
}
static void encOpen(EncOut* E) {
  E->w = gW; E->h = gH; E->v210 = E->want10 && gBits >= 10; packSetup(E->uyvy, E->id, E->v210, E->rowB, E->texW, E->pitch);
  for (int k = 0; k < FRAMES; k++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)E->pitch * gH; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&E->rb[k]); E->rbFull[k] = false; }
  { std::lock_guard<std::mutex> l(E->m); for (auto* b : E->pool) delete b; for (auto* b : E->q) delete b; E->pool.clear(); E->q.clear(); for (int k = 0; k < 8; k++) E->pool.push_back(new std::vector<uint8_t>((size_t)E->rowB * gH)); }
}
static void encFreeGpu(EncOut* E) { doutFree(E->dly); for (auto& b : E->rb) relLater(b); relLater(E->uyvy.r); E->uyvy = Tex(); }
static void encClose(EncOut* E) { E->run = false; E->cv.notify_all(); { HANDLE h = CreateFileW(E->pipe.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); } if (E->th.joinable()) E->th.join(); encFreeGpu(E);
  std::lock_guard<std::mutex> l(E->m); for (auto* b : E->pool) delete b; for (auto* b : E->q) delete b; E->pool.clear(); E->q.clear(); }

static void encRecord() {
  for (auto& kv : gEnc) { EncOut* E = kv.second; if (E->dead || !E->uyvy.r || E->w != pgm.w || !E->conn) continue; Tex* S = srcTex(E->src, E->delay, E->dly);
    barrier(E->uyvy.r, E->uyvy.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    packDraw(E->uyvy, S, E->v210, E->texW, E->w, E->h);
    barrier(E->uyvy.r, E->uyvy.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = E->uyvy.r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = E->rb[fi]; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint.Footprint = {E->v210 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)E->texW, (UINT)E->h, 1, E->pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); E->rbFull[fi] = true; }
}
static void encSend() {
  for (auto& kv : gEnc) { EncOut* E = kv.second; if (E->dead || !E->rbFull[fi]) continue; E->rbFull[fi] = false;
    std::vector<uint8_t>* b = nullptr; { std::lock_guard<std::mutex> l(E->m); if (!E->pool.empty()) { b = E->pool.back(); E->pool.pop_back(); } } if (!b) { E->dropped++; continue; }   // ffmpeg kommt nicht hinterher
    uint8_t* p = nullptr; D3D12_RANGE r = {0, (SIZE_T)E->pitch * E->h}; if (SUCCEEDED(E->rb[fi]->Map(0, &r, (void**)&p))) { if (b->size() != (size_t)E->rowB * E->h) b->resize((size_t)E->rowB * E->h); for (int y = 0; y < E->h; y++) memcpy(b->data() + (size_t)y * E->rowB, p + (size_t)y * E->pitch, (size_t)E->rowB); D3D12_RANGE none = {0, 0}; E->rb[fi]->Unmap(0, &none); }
    { std::lock_guard<std::mutex> l(E->m); E->q.push_back(b); } E->cv.notify_one(); }
}
/* ---------- Ausgabe-Fenster ---------- */
static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_CLOSE) { Win* W = (Win*)GetWindowLongPtrW(h, GWLP_USERDATA); if (W) W->dead = true; return 0; }   /* R11-1: läuft im Fenster-Faden, fasst gWins nicht an */
  if (m == WM_DISPLAYCHANGE) gWinRecheck = true;   // Auflösung/Hz/Skalierung geändert: Ausgang neu auf den Monitor legen
  if (m == WM_SETCURSOR) { SetCursor(nullptr); return TRUE; } return DefWindowProcW(h, m, w, l);
}
struct MonInfo { int i; std::string name; RECT r; bool primary; int hz = 0, pw = 0, ph = 0; };
static BOOL CALLBACK monCb(HMONITOR hm, HDC, LPRECT, LPARAM p) { auto* L = (std::vector<MonInfo>*)p; MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi); GetMonitorInfoW(hm, &mi); MonInfo M{(int)L->size(), narrow(mi.szDevice), mi.rcMonitor, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0};
  DEVMODEW dm = {}; dm.dmSize = sizeof(dm); if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) { M.hz = (int)dm.dmDisplayFrequency; M.pw = (int)dm.dmPelsWidth; M.ph = (int)dm.dmPelsHeight; }   // echter Modus der Grafikkarte (Pixel, Hz)
  L->push_back(M); return TRUE; }
static std::vector<MonInfo> monitors() { std::vector<MonInfo> L; EnumDisplayMonitors(nullptr, nullptr, monCb, (LPARAM)&L); return L; }
static void winRtvs(Win* W) { for (int b = 0; b < 3; b++) { rel(W->bb[b]); W->sc->GetBuffer(b, __uuidof(ID3D12Resource), (void**)&W->bb[b]); dev->CreateRenderTargetView(W->bb[b], nullptr, rtv(RTV_WIN0 + W->slot * 4 + b)); { DXGI_SWAP_CHAIN_DESC1 sd = {}; W->sc->GetDesc1(&sd); if (RTV_WIN0 + W->slot * 4 + b < 256) gRtvFmt[RTV_WIN0 + W->slot * 4 + b] = sd.Format; } W->st[b] = D3D12_RESOURCE_STATE_PRESENT; } }
static bool winOpen(Win* W, std::string& err) {
  static bool reg = false; if (!reg) { WNDCLASSW c = {}; c.lpfnWndProc = wndProc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"FlitziAusgang"; c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); RegisterClassW(&c); reg = true; }
  auto M = monitors(); RECT r = {0, 0, 1280, 720}; if (W->monitor >= 0 && W->monitor < (int)M.size()) r = M[W->monitor].r;
  W->w = r.right - r.left; W->h = r.bottom - r.top;
  W->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"FlitziAusgang", L"Flitzi Ausgang", WS_POPUP | WS_VISIBLE, r.left, r.top, W->w, W->h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (W->hwnd) SetWindowLongPtrW(W->hwnd, GWLP_USERDATA, (LONG_PTR)W);
  DXGI_SWAP_CHAIN_DESC1 d = {}; d.Width = W->w; d.Height = W->h; d.Format = gBits >= 10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 3; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; d.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
  IDXGISwapChain1* s1 = nullptr; if (FAILED(fac->CreateSwapChainForHwnd(queue, W->hwnd, &d, nullptr, nullptr, &s1))) { err = "Ausgabe-Fenster ging nicht"; return false; }
  s1->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&W->sc); rel(s1); fac->MakeWindowAssociation(W->hwnd, DXGI_MWA_NO_ALT_ENTER);
  W->sc->SetMaximumFrameLatency(1); W->wait = W->sc->GetFrameLatencyWaitableObject(); winRtvs(W);
  { auto M = monitors(); if (W->monitor >= 0 && W->monitor < (int)M.size()) { std::wstring dn(M[W->monitor].name.begin(), M[W->monitor].name.end()); DEVMODEW dm = {}; dm.dmSize = sizeof dm; if (EnumDisplaySettingsW(dn.c_str(), ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) W->period = 1.0 / dm.dmDisplayFrequency; } }
  logf("Ausgang %d auf Monitor %d (%.2f Hz)%s", W->id, W->monitor + 1, W->period > 0 ? 1 / W->period : 0, W->master ? " – gibt den Takt vor" : ""); return true;
}
/* ---------- Fenster-Faden (2.8.6, Fable R11-1) ----------
   Alles, was Windows oder den Grafiktreiber aufhalten kann, läuft hier und nicht mehr in der Takt-Schleife: Fenster anlegen und schließen,
   Swapchain anlegen/ändern, der Bildwechsel (Present), Fenster nach vorn holen, Monitor-Format wiederherstellen, die Fenster-Nachrichten.
   Die Takt-Schleife zeichnet nur noch in den Puffer eines Fensters und setzt eine Marke (pres). Ist der Bildwechsel des letzten Bildes noch
   nicht durch, lässt sie das Bild für diesen Monitor aus – sie wartet nie. */
struct WtJob { int kind = 0; Win* W = nullptr; unsigned long long need = 0; bool modeBack = false; std::function<void(bool, const std::string&)> done; };   /* kind: 1 anlegen, 2 schließen und löschen, 3 Puffer neu (Bit-Tiefe) */
static std::mutex gWtM; static std::deque<WtJob> gWtQ; static HANDLE gWtEv = nullptr; static std::vector<Win*> gWtWins; static std::atomic<bool> gWtQuit{false}; static std::thread gWtTh;
static void wtPost(WtJob j) { { std::lock_guard<std::mutex> l(gWtM); gWtQ.push_back(std::move(j)); } if (gWtEv) SetEvent(gWtEv); }
static void winCloseWt(Win* W) { rel(W->out); for (auto& b : W->bb) rel(b); if (W->wait) CloseHandle(W->wait); W->wait = nullptr; rel(W->sc); if (W->hwnd) { SetWindowLongPtrW(W->hwnd, GWLP_USERDATA, 0); DestroyWindow(W->hwnd); } W->hwnd = nullptr; }
/* Format des Monitors zurück auf die Windows-Einstellung. Läuft ein SDI-Ausgang, unterbleibt das: Jeder Moduswechsel hält die Grafikkarte
   kurz an (Standbild auf SDI). Der Monitor behält dann sein Format; Windows stellt es beim Beenden der Maschine von selbst zurück. */
static void wtModeBack(const std::wstring& dev, int mon) { if (dev.empty()) return;
  if (gDlN > 0) { logf("Monitor %d behält sein Format, solange ein SDI-Ausgang läuft (kein Moduswechsel auf Sendung) – Windows stellt es beim Beenden zurück", mon + 1); return; }
  brace("Bildschirmmodus wird zurückgestellt", 1.0); std::thread([dev, mon] { ChangeDisplaySettingsExW(dev.c_str(), nullptr, nullptr, 0, nullptr); logf("Monitor %d zurück auf die Windows-Einstellung", mon + 1); }).detach(); }
static void wtWaitF(HANDLE ev, unsigned long long v) { if (v && fence->GetCompletedValue() < v) { fence->SetEventOnCompletion(v, ev); WaitForSingleObject(ev, 3000); } }
/* Fenster und Swapchain eines laufenden Ausgangs neu anlegen: erst der Schleife den Zugriff nehmen und ihre Marke abwarten, dann umbauen */
static bool wtReopen(HANDLE ev, Win* W, std::string& e) { W->ready = false; W->ackReq = true; while (W->ackReq && gRun && !gWtQuit) Sleep(1); wtWaitF(ev, W->ackF.load()); winCloseWt(W); const bool ok = winOpen(W, e); W->pres = 0; W->pFail = 0; W->ready = ok; return ok; }
static void wtDo(HANDLE ev, WtJob& j) { Win* W = j.W; std::string e; bool ok = true;
  if (j.kind == 1) { ok = winOpen(W, e); if (ok) { gWtWins.push_back(W); W->pres = 0; W->ready = true; } else { logf("%s", e.empty() ? "Ausgabe-Fenster ging nicht" : e.c_str()); winCloseWt(W); W->dead = true; } }
  else if (j.kind == 2) { wtWaitF(ev, j.need); gWtWins.erase(std::remove(gWtWins.begin(), gWtWins.end(), W), gWtWins.end()); const std::wstring dev = W->modeDev; const int mon = W->monitor; winCloseWt(W); if (j.modeBack) wtModeBack(dev, mon); delete W; }
  else if (j.kind == 3) { wtWaitF(ev, j.need); if (W->sc) { for (auto& b : W->bb) rel(b); DXGI_SWAP_CHAIN_DESC1 sd = {}; W->sc->GetDesc1(&sd);
      if (FAILED(W->sc->ResizeBuffers(3, W->w, W->h, gBits >= 10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, sd.Flags))) logf("Ausgang %d: 10-Bit-Fenster geht nicht", W->id); winRtvs(W); W->pres = 0; W->ready = true; } }
  if (j.done) j.done(ok, e); }
static void wtPresent(HANDLE ev, Win* W) { const double t0 = qnow();
  if (W->wait && !W->slotFree && WaitForSingleObject(W->wait, 0) != WAIT_OBJECT_0 && t0 - W->lastPT < 1.0) return;   /* beim Monitor ist noch kein Platz frei: gleich wieder nachsehen (nach 1 s trotzdem zeigen) */
  W->slotFree = true; HRESULT ph = W->sc->Present(0, DXGI_PRESENT_DO_NOT_WAIT); if (ph == DXGI_ERROR_WAS_STILL_DRAWING) { Sleep(1); return; } W->slotFree = false;
  const double tn = qnow(); W->lastPT = tn; W->presMax = std::max(W->presMax, (tn - t0) * 1000); W->pres = 0;
  /* R10-9: Bildwechsel schlägt dauerhaft fehl (Treiber-Neustart) → Fenster und Swapchain neu, höchstens alle 2 s */
  if (FAILED(ph) || ph == DXGI_STATUS_OCCLUDED) W->pFail++; else { W->pFail = 0; if (tn - W->lastRe > 10) W->reRow = 0; }
  if (W->pFail >= 25 && tn - W->lastRe > (W->reRow < 3 ? 2.0 : 30.0) && dev->GetDeviceRemovedReason() == S_OK) { W->lastRe = tn; W->reN++; W->reRow++; gWinReN++; std::string e;
    if (!wtReopen(ev, W, e)) { logf("Ausgang %d: Monitor %d ließ sich nach dem Fehler nicht neu anlegen (%s)", W->id, W->monitor + 1, e.c_str()); W->dead = true; } else logf("Ausgang %d: Bildwechsel auf Monitor %d schlug fehl (0x%08X) – Fenster und Swapchain neu angelegt", W->id, W->monitor + 1, (unsigned)ph); } }
static void wtCare(HANDLE ev) { const double tn = qnow();
  /* R10-3: Hat Windows das Format eines Flitzi-Monitors geändert (HDMI gezogen und gesteckt → 60p), stellt die Maschine es selbst wieder ein */
  { bool due = false; for (Win* W : gWtWins) if (W->fixAt > 0 && tn >= W->fixAt) due = true;
    if (due && !gModeBusy) { auto MM = monitors(); for (Win* W : gWtWins) { if (!(W->fixAt > 0 && tn >= W->fixAt)) continue; W->fixAt = 0; if (W->dead || W->mHz <= 0 || W->monitor < 0 || W->monitor >= (int)MM.size()) continue;
        const MonInfo& m = MM[W->monitor]; if (m.pw == W->mW && m.ph == W->mH && m.hz == W->mHz) { W->fixN = 0; continue; }
        if (W->fixN >= 3) { logf("Monitor %d: Format lässt sich nicht halten (jetzt %dx%d @ %d Hz, gewünscht %dx%d @ %d Hz) – bitte in „Monitore & Takt“ prüfen", W->monitor + 1, m.pw, m.ph, m.hz, W->mW, W->mH, W->mHz); W->mHz = 0; continue; }
        W->fixN++; gModeBusy = true; gModeFixN++; brace("Monitor-Format wird wiederhergestellt", 1.0); std::wstring dn(m.name.begin(), m.name.end()); W->modeDev = dn; int mon = W->monitor, fw = W->mW, fh = W->mH, fz = W->mHz, ow = m.pw, oh = m.ph, oz = m.hz;
        std::thread([=] { DEVMODEW dm = {}; dm.dmSize = sizeof dm; dm.dmPelsWidth = fw; dm.dmPelsHeight = fh; dm.dmDisplayFrequency = fz; dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
          LONG rc = ChangeDisplaySettingsExW(dn.c_str(), &dm, nullptr, CDS_FULLSCREEN, nullptr);
          logf("Monitor %d: Windows hatte das Format auf %dx%d @ %d Hz geändert – wieder auf %dx%d @ %d Hz gestellt%s", mon + 1, ow, oh, oz, fw, fh, fz, rc == DISP_CHANGE_SUCCESSFUL ? "" : " (ging nicht)"); gModeBusy = false; gWinRecheck = true; }).detach(); break; } } }
  if (gWinRecheck.exchange(false)) { auto MM = monitors();   /* Windows meldet eine Änderung (Kabel gezogen, Auflösung geändert) */
    for (Win* W : gWtWins) { if (W->dead || !W->ready || !W->hwnd || W->monitor < 0 || W->monitor >= (int)MM.size()) continue; RECT wr = {}; GetWindowRect(W->hwnd, &wr); const RECT& mr = MM[W->monitor].r;
      if (W->mHz > 0 && (MM[W->monitor].pw != W->mW || MM[W->monitor].ph != W->mH || MM[W->monitor].hz != W->mHz) && W->fixAt <= 0) W->fixAt = qnow() + 1.5;
      if (!IsWindowVisible(W->hwnd) || IsIconic(W->hwnd)) { ShowWindow(W->hwnd, SW_SHOWNOACTIVATE); gWinFrontN++; logf("Ausgang %d: Fenster war nicht sichtbar – wieder gezeigt", W->id); } SetWindowPos(W->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      if (wr.left != mr.left || wr.top != mr.top || wr.right != mr.right || wr.bottom != mr.bottom) { std::string e; if (!wtReopen(ev, W, e)) { logf("Ausgang %d: Monitor %d nicht mehr da (%s)", W->id, W->monitor + 1, e.c_str()); W->dead = true; } else { gWinReN++; logf("Ausgang %d: Monitor %d hat sich geändert, neu angelegt (%dx%d)", W->id, W->monitor + 1, W->w, W->h); } } } }
  for (Win* W : gWtWins) { if (W->dead || !W->ready || !W->hwnd) continue;
    if (tn - W->chkT > 2.0) { W->chkT = tn; if (!IsWindowVisible(W->hwnd) || IsIconic(W->hwnd)) { ShowWindow(W->hwnd, SW_SHOWNOACTIVATE); SetWindowPos(W->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); gWinFrontN++; logf("Ausgang %d: Fenster war nicht sichtbar – wieder nach vorn geholt", W->id); } }
    /* R11-4: viele ausgelassene Bilder an einem Monitor mit Grund ins Log (höchstens alle 30 s) */
    if (tn - W->skipLogT > 10) { const uint64_t sk = W->skipP, d = sk - W->skip0; const double per = (double)gFpsD / gFpsN, pm = W->presMax; if (W->skipLogT > 0 && d > 50) { static double lastL = 0; if (tn - lastL > 30) { lastL = tn;
          logf("Monitor %d: %llu Bilder in 10 s ausgelassen – der Bildwechsel brauchte bis zu %.0f ms%s", W->monitor + 1, (unsigned long long)d, pm, pm > per * 2000 ? " (Windows oder der Fernseher nimmt die Bilder gerade langsamer ab, z. B. beim Neu-Einrasten)" : W->period > 0 && W->period > per * 1.2 ? " (der Monitor läuft langsamer als das Projekt)" : " (kein freier Platz beim Monitor)"); } }
      W->skip0 = sk; W->skipLogT = tn; W->presMax = 0; } } }
static void wtThread() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); double careT = 0;
  while (!gWtQuit) { HANDLE hs[20]; Win* hw[20] = {}; DWORD nh = 0; hs[nh++] = gWtEv; bool pend = false; for (Win* W : gWtWins) if (W->ready && W->pres.load() == 1) { pend = true; if (W->wait && !W->slotFree && nh < 18) { hw[nh] = W; hs[nh++] = W->wait; } }
    { const DWORD wr = MsgWaitForMultipleObjects(nh, hs, FALSE, pend ? 2 : 8, QS_ALLINPUT); if (wr > WAIT_OBJECT_0 && wr < WAIT_OBJECT_0 + nh && hw[wr - WAIT_OBJECT_0]) hw[wr - WAIT_OBJECT_0]->slotFree = true; }   /* das Warten hat das Platz-frei-Signal verbraucht: merken */
    MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    for (;;) { WtJob j; { std::lock_guard<std::mutex> l(gWtM); if (gWtQ.empty()) break; j = std::move(gWtQ.front()); gWtQ.pop_front(); } wtDo(ev, j); }
    for (size_t i = 0; i < gWtWins.size(); i++) { Win* W = gWtWins[i]; if (W->ready && !W->dead && W->sc && W->pres.load() == 1) wtPresent(ev, W); }
    if (qnow() - careT > 0.1) { careT = qnow(); wtCare(ev); } }
  for (;;) { WtJob j; { std::lock_guard<std::mutex> l(gWtM); if (gWtQ.empty()) break; j = std::move(gWtQ.front()); gWtQ.pop_front(); } if (j.kind == 2) { winCloseWt(j.W); gWtWins.erase(std::remove(gWtWins.begin(), gWtWins.end(), j.W), gWtWins.end()); delete j.W; } else if (j.done) j.done(false, "Maschine wird beendet"); }
  for (Win* W : gWtWins) winCloseWt(W); gWtWins.clear(); CloseHandle(ev); }
/* Takt-Schleife: einen Ausgang abgeben (schließen). Die Schleife fasst ihn danach nicht mehr an; der Fenster-Faden räumt ab, sobald die Grafikkarte
   mit allen Bildern fertig ist, die noch in seinen Puffer zeichnen. */
static void winDrop(Win* W) { W->ready = false; W->ackF = fenceVal + 1; W->ackReq = false;   /* wartet der Fenster-Faden gerade auf eine Marke dieses Ausgangs: hier ist sie */ doutFree(W->dly); bool back = !W->modeDev.empty(); for (auto& kv : gWins) if (kv.second != W && !kv.second->dead && kv.second->monitor == W->monitor && !kv.second->modeDev.empty()) back = false;
  WtJob j; j.kind = 2; j.W = W; j.need = fenceVal + 1; j.modeBack = back; wtPost(std::move(j)); }
static Win* master() { for (auto& kv : gWins) if (kv.second->master && !kv.second->dead && kv.second->sc) return kv.second; return nullptr; }

/* ---------- ein Bild rechnen ---------- */
static void drawSrc(Tex& dst, int src, float alpha, float wipe) {
  if (src > SRC_VIEW0 && src <= SRC_VIEW0 + 12) { Tex* T = viewTex(src); if (T) draw(rtv(dst.rtv), dst.w, dst.h, T->srv, psoTexNoBlend, 0, 0, 1, 1, alpha, wipe, 0); return; }   // Ansicht der Maschine (views.h)
  if (src == SRC_BARS) { static uint64_t fc = 0; if (&dst == &pgm) fc++; if (&dst == &pgm) gPad = 1.0f + (float)((fc % 100) / 100.0); draw(rtv(dst.rtv), dst.w, dst.h, -1, psoBars, 0, 0, 1, 1, alpha, wipe, &dst == &pgm ? 1.0f + (float)((fc % 250) / 250.0) : 0); return; }
  if (plIsSrc(src)) { Tex* T = plTex(src); if (!T) return; float x, y, w, h; fit(T->w, T->h, dst.w, dst.h, x, y, w, h); draw(rtv(dst.rtv), dst.w, dst.h, T->srv, psoTex, x, y, w, h, alpha, wipe, 0); return; }   // Medien-Player (mit Alpha)
  if (src < 0 || src >= (int)gIn.size()) return; In* I = gIn[src]; if (!I->hasImg) return; int d = I->delay; Tex* T = &I->rgb;
  if (d > 0) { if (!I->dout.ok) return; T = &I->dout.t; }
  float x, y, w, h; fit(T->w, T->h, dst.w, dst.h, x, y, w, h); draw(rtv(dst.rtv), dst.w, dst.h, T->srv, alpha < 1 || wipe >= 0 ? psoTex : psoTexNoBlend, x, y, w, h, alpha, wipe, 0);
}
/* ---------- LUTs: .cube je Eingang (0–11) und fürs Programm (Platz 12) – wie vMix/Aximmetry ---------- */
static const int LUT_N = 13, LUT_PGM = 12, SRV_LUT0 = 200, SRV_PGML = 252, RTV_PGML = 380;   // SRV 200–251: Paare (Bild, LUT) je Platz und Takt
struct Lut { ID3D12Resource* tex = nullptr; ID3D12Resource* up = nullptr; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {}; bool copy = false, on = false; int n = 0; float mix = 1; std::string file, name, err; };
static Lut gLut[LUT_N]; static Tex pgmL;
static std::string lutParse(const std::string& file, int& n, std::vector<float>& v) {
  std::wstring wf(MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, nullptr, 0), L'\0'); MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, &wf[0], (int)wf.size()); FILE* fp = _wfopen(wf.c_str(), L"rb"); if (!fp) return "Datei nicht gefunden"; std::string t; char b[65536]; size_t k; while ((k = fread(b, 1, sizeof b, fp)) > 0 && t.size() < (64u << 20)) t.append(b, k); fclose(fp);
  n = 0; v.clear(); float dmin[3] = {0, 0, 0}, dmax[3] = {1, 1, 1}; size_t p = 0;
  while (p < t.size()) { size_t e = t.find('\n', p); if (e == std::string::npos) e = t.size(); std::string l = t.substr(p, e - p); p = e + 1; while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) l.pop_back(); size_t s0 = l.find_first_not_of(" \t"); if (s0 == std::string::npos) continue; l = l.substr(s0);
    if (l[0] == '#') continue; if (l.rfind("TITLE", 0) == 0) continue; if (l.rfind("LUT_1D_SIZE", 0) == 0) return "1D-LUT wird nicht unterstützt (nur 3D-.cube)";
    if (l.rfind("LUT_3D_SIZE", 0) == 0) { n = atoi(l.c_str() + 11); if (n < 2 || n > 129) return "LUT-Größe ungültig"; v.reserve((size_t)n * n * n * 4); continue; }
    if (l.rfind("DOMAIN_MIN", 0) == 0) { sscanf(l.c_str() + 10, "%f %f %f", &dmin[0], &dmin[1], &dmin[2]); continue; } if (l.rfind("DOMAIN_MAX", 0) == 0) { sscanf(l.c_str() + 10, "%f %f %f", &dmax[0], &dmax[1], &dmax[2]); continue; }
    if (!((l[0] >= '0' && l[0] <= '9') || l[0] == '-' || l[0] == '.' || l[0] == '+')) continue; float r, g, bb; if (sscanf(l.c_str(), "%f %f %f", &r, &g, &bb) != 3) return "LUT-Zeile unlesbar";
    v.push_back(r); v.push_back(g); v.push_back(bb); v.push_back(1); }
  if (!n) return "Keine 3D-LUT (LUT_3D_SIZE fehlt)"; if (v.size() != (size_t)n * n * n * 4) return "LUT unvollständig";
  for (int c = 0; c < 3; c++) if (std::fabs(dmin[c]) > 1e-4f || std::fabs(dmax[c] - 1) > 1e-4f) return "LUT mit eigenem Wertebereich (DOMAIN) wird nicht unterstützt";
  return ""; }
/* Laden außerhalb des Takts: Datei lesen und Grafik-Teile anlegen im Befehls-Faden; der Takt tauscht nur noch den fertigen Satz aus */
static std::string lutPrep(const std::string& file, Lut& L) {
  int n = 0; std::vector<float> v; std::string e = lutParse(file, n, v); if (!e.empty()) return e;
  D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D; d.Width = n; d.Height = n; d.DepthOrArraySize = (UINT16)n; d.MipLevels = 1; d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; d.SampleDesc.Count = 1;
  if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&L.tex))) return "LUT: Grafikspeicher fehlt";
  UINT rows = 0; UINT64 rowB = 0, tot = 0; dev->GetCopyableFootprints(&d, 0, 1, 0, &L.fp, &rows, &rowB, &tot);
  D3D12_HEAP_PROPERTIES hu = {}; hu.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC b = {}; b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; b.Width = tot; b.Height = 1; b.DepthOrArraySize = 1; b.MipLevels = 1; b.SampleDesc.Count = 1; b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (FAILED(dev->CreateCommittedResource(&hu, D3D12_HEAP_FLAG_NONE, &b, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&L.up))) { rel(L.tex); return "LUT: Speicher fehlt"; }
  uint8_t* m = nullptr; D3D12_RANGE none = {0, 0}; if (FAILED(L.up->Map(0, &none, (void**)&m)) || !m) { rel(L.tex); rel(L.up); return "LUT: Speicher fehlt"; } size_t row = (size_t)n * 16;
  for (int z = 0; z < n; z++) for (int y = 0; y < n; y++) memcpy(m + L.fp.Offset + ((size_t)z * rows + y) * L.fp.Footprint.RowPitch, v.data() + ((size_t)z * n + y) * n * 4, row);
  L.up->Unmap(0, nullptr); L.copy = true; L.on = true; L.n = n; L.file = file; return ""; }
static void lutSwap(int slot, Lut N) {   // Render-Faden: alten Satz verzögert freigeben, neuen einsetzen
  Lut& L = gLut[slot]; relLater(L.tex); relLater(L.up); L = N;
  if (L.on) logf("LUT %s: %s (%d³)", slot == LUT_PGM ? "Programm" : ("Eingang " + std::to_string(slot + 1)).c_str(), L.file.c_str(), L.n); else logf("LUT %s aus", slot == LUT_PGM ? "Programm" : ("Eingang " + std::to_string(slot + 1)).c_str()); }
static std::mutex gLutReqM; static std::string gLutReq[13];
static void lutCopies() {   // im Takt, auf der Hauptliste: frisch geladene LUTs in die Grafikkarte
  for (auto& L : gLut) if (L.copy && L.tex && L.up) { D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = L.tex; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = L.up; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint = L.fp;
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); D3D12_RESOURCE_STATES s0 = D3D12_RESOURCE_STATE_COPY_DEST; barrier(L.tex, s0, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); L.copy = false; } }
static int lutPair(int slot, ID3D12Resource* src) {   // Paar (Bild, LUT) für diesen Takt-Platz – nur ein Platz, den die Grafikkarte gerade nicht liest
  int base = SRV_LUT0 + (slot * FRAMES + fi) * 2; dev->CreateShaderResourceView(src, nullptr, srvCpu(base)); dev->CreateShaderResourceView(gLut[slot].tex, nullptr, srvCpu(base + 1)); return base; }
static bool lutReady(int slot) { const Lut& L = gLut[slot]; return L.on && L.tex && !L.copy && L.mix > 0.001f; }
static void lutProgram() {   // nach dem Mischen: LUT aufs Programmbild (alle Ausgänge sehen es)
  if (!lutReady(LUT_PGM) || !psoLut || !pgm.r) return;
  if (!pgmL.r || pgmL.w != pgm.w || pgmL.h != pgm.h || gRtvFmt[RTV_PGML] != gMixFmt) { if (!mkTex(pgmL, pgm.w, pgm.h, SRV_PGML, RTV_PGML, D3D12_RESOURCE_STATE_RENDER_TARGET, gMixFmt)) return; }
  int pr = lutPair(LUT_PGM, pgm.r); barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(pgmL.r, pgmL.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  draw(rtv(RTV_PGML), pgm.w, pgm.h, pr, psoLut, 0, 0, 1, 1, gLut[LUT_PGM].mix, -1, 0);
  barrier(pgmL.r, pgmL.st, D3D12_RESOURCE_STATE_COPY_SOURCE); barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_COPY_DEST); cl->CopyResource(pgm.r, pgmL.r); barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
static bool inSig(In* I) { return I->open && I->lastSig > 0 && qnow() - I->lastSig < 0.3; }   // Signal = in den letzten 300 ms kam ein echtes Bild (Kabel gezogen: Karte schweigt oder meldet „keine Quelle“)
static void uploadInputs() {
  lutCopies();
  bool cq = gCopyQ, cqOpen = false;
  for (In* I : gIn) {
    if (I->inFlight[fi]) { I->inFlight[fi]->Release(); I->inFlight[fi] = nullptr; }   // GPU ist mit dem Bild von vor FRAMES Takten fertig
    if (!I->open) continue; IDeckLinkVideoInputFrame* f = nullptr; int w, h; long row;
    if (!inSig(I)) { if (I->hasImg) { I->hasImg = false; I->deNext = -1; } if (!I->lostLog && I->lastSig > 0) { I->lostLog = true; logf("Eingang %s: kein Signal – Bild schwarz statt Standbild", I->name.c_str()); } }   // Signalverlust: nie ein eingefrorenes Bild senden
    else if (I->lostLog) { I->lostLog = false; logf("Eingang %s: Signal wieder da", I->name.c_str()); }
    { std::lock_guard<std::mutex> l(I->m); f = I->latest; I->latest = nullptr; w = I->w; h = I->h; row = I->row; }
    bool ilace = (I->cur == bmdModeHD1080i50 || I->cur == bmdModeHD1080i5994 || I->cur == bmdModeHD1080i6000) && !gInter && psoDeint && I->idx < 16;
    if (!f) { if (ilace && I->deNext >= 0 && I->rgbW.r && I->hasImg) { barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_RENDER_TARGET); gPad = (float)I->deNext; draw(rtv(I->rgb.rtv), I->rgb.w, I->rgb.h, I->rgbW.srv, psoDeint, 0, 0, 1, 1, 1, -1, 0); barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); I->deNext = -1; } continue; }
    I->used++; bool v10 = f->GetPixelFormat() == bmdFormat10BitYUV; UINT tw = v10 ? (UINT)(row / 4) : (UINT)w / 2;
    if (w != I->rgb.w || h != I->rgb.h || v10 != I->yuv10 || I->rgbFmt != gMixFmt || (UINT)I->yuv.w != tw) { mkTex(I->yuv, (int)tw, h, SRV_IN0 + 2 * I->idx, -1, D3D12_RESOURCE_STATE_COPY_DEST, v10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM);
      mkTex(I->rgb, w, h, SRV_IN0 + 2 * I->idx + 1, RTV_IN0 + I->idx, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); I->yuv10 = v10; I->rgbFmt = gMixFmt; }
    void* p = nullptr; f->GetBytes(&p); Pool* pool = nullptr; size_t off = 0;
    { std::lock_guard<std::mutex> l(I->m); for (Pool* q : I->pools) if ((uint8_t*)p >= q->map && (uint8_t*)p < q->map + q->slot * q->n) { pool = q; off = (uint8_t*)p - q->map; break; } }
    ID3D12Resource* srcBuf = pool ? pool->buf : nullptr;
    if (!pool || (row % 256) != 0) {   // Ersatzweg: Zeilenlänge passt nicht zur GPU-Ausrichtung → einmal umkopieren
      UINT pitch = ((UINT)row + 255) & ~255u; size_t need = (size_t)pitch * h;
      if (!I->fbBuf || I->fbSize < need * FRAMES) { rel(I->fbBuf); D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = need * FRAMES; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&I->fbBuf); D3D12_RANGE none = {0, 0}; I->fbBuf->Map(0, &none, (void**)&I->fbMap); I->fbSize = need * FRAMES; }
      off = need * fi; for (int y = 0; y < h; y++) memcpy(I->fbMap + off + (size_t)y * pitch, (uint8_t*)p + (size_t)y * row, (size_t)row); srcBuf = I->fbBuf; row = (long)pitch; I->copies++;
    }
    D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = srcBuf; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint.Offset = off; src.PlacedFootprint.Footprint = {v10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, tw, (UINT)h, 1, (UINT)row};
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; int ysrv = I->yuv.srv;
    if (cq) {   // je Takt-Platz eigene Textur im Zustand COMMON: Kopier-Warteschlange schreibt, Haupt-Warteschlange liest (implizit), kein Überschreiben eines Bildes in Arbeit
      Tex& Y = I->yq[fi]; if (!Y.r || Y.w != (int)tw || Y.h != h || I->yqV10 != v10) { for (auto& t : I->yq) { bool had = t.r != nullptr; relLater(t.r); int sv = had ? srvRenew(t.srv) : (t.srv >= 0 ? t.srv : srvAlloc()); t = Tex(); t.srv = sv; }
        bool ok = true; for (auto& t : I->yq) ok = ok && t.srv >= 0 && mkTex(t, (int)tw, h, t.srv, -1, D3D12_RESOURCE_STATE_COMMON, v10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM);
        I->yqV10 = v10; if (!ok) { logf("Kopier-Warteschlange: Textur fehlt – zurück auf die Haupt-Warteschlange"); gCopyQ = cq = false; } }
    }
    if (cq) { Tex& Y = I->yq[fi]; if (!cqOpen) { calloc_[fi]->Reset(); ccl->Reset(calloc_[fi], nullptr); cqOpen = true; } dst.pResource = Y.r; ccl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); ysrv = Y.srv; }
    else { barrier(I->yuv.r, I->yuv.st, D3D12_RESOURCE_STATE_COPY_DEST); dst.pResource = I->yuv.r; cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); barrier(I->yuv.r, I->yuv.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
    if (ilace && (!I->rgbW.r || I->rgbW.w != w || I->rgbW.h != h || I->rgbFmt != gMixFmt || gRtvFmt[RTV_INW0 + I->idx] != gMixFmt)) { int sv = I->rgbW.r ? srvRenew(I->rgbW.srv) : (I->rgbW.srv >= 0 ? I->rgbW.srv : srvAlloc()); if (sv < 0 || !mkTex(I->rgbW, w, h, sv, RTV_INW0 + I->idx, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt)) ilace = false; }
    Tex& T = ilace ? I->rgbW : I->rgb; barrier(T.r, T.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    bool lu = I->idx < LUT_PGM && lutReady(I->idx) && (v10 ? psoV210InL : psoYuvL); ID3D12Resource* yres = cq ? I->yq[fi].r : I->yuv.r; int lsrv = lu ? lutPair(I->idx, yres) : ysrv; float la = lu ? gLut[I->idx].mix : 1;
    if (v10) { gPad = (float)tw; draw(rtv(T.rtv), w, h, lsrv, lu ? psoV210InL : psoV210In, 0, 0, 1, 1, la, -1, (float)w); } else draw(rtv(T.rtv), w, h, lsrv, lu ? psoYuvL : psoYuv, 0, 0, 1, 1, la, -1, (float)w);
    barrier(T.r, T.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (ilace) { barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_RENDER_TARGET); gPad = 0; draw(rtv(I->rgb.rtv), w, h, I->rgbW.srv, psoDeint, 0, 0, 1, 1, 1, -1, 0); barrier(I->rgb.r, I->rgb.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); I->deNext = 1; } else I->deNext = -1;
    I->hasImg = true; I->inFlight[fi] = f;   // freigeben, wenn die GPU fertig ist
  }
  gCqMs = 0; if (cqOpen) { const double c0 = qnow(); ccl->Close(); ID3D12CommandList* l[] = {ccl}; cqueue->ExecuteCommandLists(1, l); cqueue->Signal(cfence, ++cfenceVal); queue->Wait(cfence, cfenceVal); gCqMs = (qnow() - c0) * 1000; }   // Mischen wartet nur auf die Kopie, nicht die CPU
}
static bool ggTick();
static void gfxUpload() {   // geänderten Bereich der CPU-Kopie in die GPU-Textur
  if (!gG.on) return; if (ggTick()) return;   // GPU-Weg (geteilte Textur) hat Vorrang
  int x0, y0, x1, y1;
  { std::lock_guard<std::mutex> l(gG.m); if (!gG.dirty || gG.w != pgm.w || gG.h != pgm.h) return;
    if (gG.tex.w != gG.w || gG.tex.h != gG.h || !gG.up[0]) { mkTex(gG.tex, gG.w, gG.h, SRV_GFX, -1, D3D12_RESOURCE_STATE_COPY_DEST); gG.pitch = ((UINT)gG.w * 4 + 255) & ~255u;
      for (int k = 0; k < FRAMES; k++) { relLater(gG.up[k]); D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)gG.pitch * gG.h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&gG.up[k]); }
      gG.dx0 = 0; gG.dy0 = 0; gG.dx1 = gG.w; gG.dy1 = gG.h; logf("Grafik-Ebene: %dx%d angelegt", gG.w, gG.h); }
    x0 = gG.dx0; y0 = gG.dy0; x1 = gG.dx1; y1 = gG.dy1; gG.dirty = false;
    uint8_t* m = nullptr; D3D12_RANGE none = {0, 0}; if (FAILED(gG.up[fi]->Map(0, &none, (void**)&m))) return;
    for (int y = y0; y < y1; y++) memcpy(m + (size_t)y * gG.pitch + (size_t)x0 * 4, gG.cpu.data() + ((size_t)y * gG.w + x0) * 4, (size_t)(x1 - x0) * 4);
    D3D12_RANGE wr = {(SIZE_T)y0 * gG.pitch, (SIZE_T)y1 * gG.pitch}; gG.up[fi]->Unmap(0, &wr); gG.has = true; }
  barrier(gG.tex.r, gG.tex.st, D3D12_RESOURCE_STATE_COPY_DEST);
  D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = gG.tex.r; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = gG.up[fi]; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)gG.w, (UINT)gG.h, 1, gG.pitch};
  D3D12_BOX box = {(UINT)x0, (UINT)y0, 0, (UINT)x1, (UINT)y1, 1}; cl->CopyTextureRegion(&dst, (UINT)x0, (UINT)y0, 0, &src, &box);
  barrier(gG.tex.r, gG.tex.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}
static void gfxWrite(int x, int y, int w, int h, int W, int H, const uint8_t* px, bool clear) {   // von der Grafik-Pipe (anderer Faden)
  std::lock_guard<std::mutex> l(gG.m); if (gG.w != W || gG.h != H) { gG.w = W; gG.h = H; gG.cpu.assign((size_t)W * H * 4, 0); gG.dirty = false; }   // neue Größe: leer anlegen, dann den geschickten Bereich eintragen
  if (clear) { std::fill(gG.cpu.begin(), gG.cpu.end(), 0); x = 0; y = 0; w = W; h = H; px = nullptr; }
  x = std::max(0, x); y = std::max(0, y); int x1 = std::min(W, x + w), y1 = std::min(H, y + h); if (x1 <= x || y1 <= y) return;
  if (px) for (int r = y; r < y1; r++) memcpy(gG.cpu.data() + ((size_t)r * W + x) * 4, px + ((size_t)(r - y) * w) * 4, (size_t)(x1 - x) * 4);
  if (gG.dirty) { gG.dx0 = std::min(gG.dx0, x); gG.dy0 = std::min(gG.dy0, y); gG.dx1 = std::max(gG.dx1, x1); gG.dy1 = std::max(gG.dy1, y1); } else { gG.dx0 = x; gG.dy0 = y; gG.dx1 = x1; gG.dy1 = y1; }
  gG.dirty = true; gG.frames++;
}
static void fillKey() {
  auto fk = [](int w) { return w == 2 || w == 3; }; bool need = false, cl0 = false; for (auto& kv : gWins) if (!kv.second->dead) { need |= fk(kv.second->which); cl0 |= kv.second->which == 4; } for (auto& kv : gDl) if (!kv.second->dead) { need |= fk(kv.second->src); cl0 |= kv.second->src == 4; } for (auto& kv : gEnc) if (!kv.second->dead) { need |= fk(kv.second->src); cl0 |= kv.second->src == 4; }
  gCleanUsed = cl0; gFKUsed = need; if (!need) return;
  if (gFill.w != pgm.w || gFill.h != pgm.h) { flushGpu(); mkTex(gFill, pgm.w, pgm.h, 3, 60, D3D12_RESOURCE_STATE_RENDER_TARGET); mkTex(gKey, pgm.w, pgm.h, 4, 61, D3D12_RESOURCE_STATE_RENDER_TARGET); }
  const float black[4] = {0, 0, 0, 1}; bool g = gG.on && gG.has && gG.tex.w == pgm.w && gG.tex.h == pgm.h;
  barrier(gFill.r, gFill.st, D3D12_RESOURCE_STATE_RENDER_TARGET); barrier(gKey.r, gKey.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  cl->ClearRenderTargetView(rtv(gFill.rtv), black, 0, nullptr); cl->ClearRenderTargetView(rtv(gKey.rtv), black, 0, nullptr);
  if (g) { draw(rtv(gFill.rtv), pgm.w, pgm.h, gG.tex.srv, psoGfxFill, 0, 0, 1, 1, 1, -1, 0); draw(rtv(gKey.rtv), pgm.w, pgm.h, gG.tex.srv, psoGfxKey, 0, 0, 1, 1, 1, -1, 0); }
  barrier(gFill.r, gFill.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(gKey.r, gKey.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}
static float afvGain(int src) {   // Ton folgt Bild: hörbar, wenn der Eingang auf Program ist; im Übergang überblendet
  if (tOn) { double p = tDur > 0 ? std::min(1.0, (qnow() - tT0) / tDur) : 1; return (float)((tTo == src ? p : 0) + (tFrom == src ? 1 - p : 0)); } return gPgm.load() == src ? 1.f : 0.f; }
#include "amix.h"
#include "encaud.h"
static void amixTick(bool stall) {   /* stall: Aufruf aus dem Wächter, während die Takt-Schleife steht (gAmixM hält der Aufrufer) */
  double exact = 48000.0 * gFpsD / gFpsN + gAacc; int N = (int)exact; gAacc = exact - N; ABlk& B = gAH[gTick % AH_N]; B.tick = gTick; B.s.assign((size_t)N * 2, 0.f); float* M = B.s.data();
  std::vector<float> tmp((size_t)N * 2);
  for (In* I : gIn) { if (!I->open || I->ach < 2) { I->pkL *= 0.8f; I->pkR *= 0.8f; continue; }
    /* 2.8.5 (Fable N5): Kamera-Ton an den Takt der Maschine angleichen – siehe aresync.h. Im Band (Soll ± 5 ms) wird 1:1 gelesen, außerhalb sanft
       nachgeführt (24-Punkt-Filter), nach einem Hänger mit Überblendung neu angesetzt. Sollvorrat einstellbar (audio … target, Standard 3 Bilder). */
    { std::lock_guard<std::mutex> l(I->am); AResync& R = I->ar; const uint64_t f0 = R.fill, t0 = R.trim, r0 = R.reseat;
      R.pull(tmp.data(), N, gAinTarget.load() * (double)N, qnow()); gAinFill += R.fill - f0; gAinTrim += R.trim - t0; gAinReseat += R.reseat - r0; }
    int dms = I->adelay; if (dms > 0) { size_t L = (size_t)48000 * 2 * 21; if (I->adl.size() != L) { I->adl.assign(L, 0.f); I->adw = 0; } size_t ds = (size_t)dms * 96;
      for (size_t k = 0; k < tmp.size(); k++) { I->adl[I->adw] = tmp[k]; size_t rp = (I->adw + L - (ds & ~(size_t)1)) % L; tmp[k] = I->adl[rp]; I->adw = (I->adw + 1) % L; } } else if (!I->adl.empty()) std::vector<float>().swap(I->adl);
    float g = I->amute ? 0.f : I->again.load(), pl = 0, pr = 0; for (int k = 0; k < N; k++) { pl = std::max(pl, std::fabs(tmp[2 * k] * g)); pr = std::max(pr, std::fabs(tmp[2 * k + 1] * g)); }
    I->pkL = std::max(pl, I->pkL * 0.85f); I->pkR = std::max(pr, I->pkR * 0.85f);
    if (gAsrConn && gAsrSrc.load() == I->idx) { gAsrBlk.resize((size_t)N * 2); for (size_t k = 0; k < gAsrBlk.size(); k++) gAsrBlk[k] = tmp[k] * (g > 0 ? g : 1.f); }   // Kamera-Mikro für die Erkennung: unabhängig von Programm und Ton-folgt-Bild
    float f = g * (I->afv ? afvGain(I->idx) : 1.f); busIn(I->idx, tmp.data(), N, f); }   // über den Kanalzug in den Mischer
  if (!stall) plMix(M, N);   // Medien-Player: gleicher Block, gleicher Takt (bei Stillstand steht der Clip mit seinem Bild)
  ainMix(M, N, plVis);   // Mikrofone / USB / Line (WASAPI), an den Maschinen-Takt angeglichen
  jinMix(N);   // Jingle-Palette (Quelle 5000)
  if (gTone) { float f = afvGain(SRC_BARS); if (f > 0) { std::vector<float> t((size_t)N * 2); for (int k = 0; k < N; k++) { float v = 0.1f * (float)std::sin(gTonePh); gTonePh += 2 * 3.14159265358979 * gToneHz.load() / 48000; t[2 * k] = v; t[2 * k + 1] = v; } busIn(SRC_BARS, t.data(), N, f); } if (gTonePh > 1e6) gTonePh = std::fmod(gTonePh, 2 * 3.14159265358979); }
  ndiMix(N, plVis);   // NDI-Eingänge über ihre Kanalzüge
  busFinish(M, N, gAMaster);   // Gruppen, Ducking, Aux/N-1, Master (Kompressor, Lautheit, True-Peak-Limiter)
  scTick(N);   // Soundcheck: Position / Aufnahmelänge
  float pl = 0, pr = 0; for (int k = 0; k < N; k++) { float a = std::max(-1.f, std::min(1.f, M[2 * k])), b = std::max(-1.f, std::min(1.f, M[2 * k + 1])); M[2 * k] = a; M[2 * k + 1] = b; pl = std::max(pl, std::fabs(a)); pr = std::max(pr, std::fabs(b)); }
  gMpkL = std::max(pl, gMpkL * 0.85f); gMpkR = std::max(pr, gMpkR * 0.85f);
  amonPush(gMon.data(), N); asioPush(M, gMon.data(), N); if (!stall) ndiAudio(M, N); for (int a = 0; a < MIX_A; a++) if (!gAuxOut[a].empty()) asioAux(a, gAuxOut[a].data(), N);   // Aux 1–4 / N-1 auf ihre ASIO-Kanäle   // ASIO: Programm- und Abhör-Ausgang auf die gewählten Kanäle
  if (!stall) eaPush(M, N);   // Stream/Aufnahme: Programm-Summe direkt aus dem Kern (bei Stillstand kommt auch kein Bild – Bild und Ton bleiben dort zusammen)
  // Abhören in der Regie: die Summe (wie auf SDI / Stream / Aufnahme) – oder bei Solo der gesolote Weg
  if (gAudConn) { std::lock_guard<std::mutex> l(gAudM); if (gAudQ.size() < 50) { gAudQ.push_back(gMon); gAudCv.notify_one(); } }   // Abhören folgt Solo
  if (gAsrConn) { std::vector<float> b; if (gAsrSrc.load() < 0) b.assign(M, M + (size_t)N * 2); else if (gAsrBlk.size() == (size_t)N * 2) b = gAsrBlk; else b.assign((size_t)N * 2, 0.f); gAsrBlk.clear();
    std::lock_guard<std::mutex> l(gAsrM); if (gAsrQ.size() < 100) { gAsrQ.push_back(std::move(b)); gAsrCv.notify_one(); } }
  gTick++; gTickA = gTick;
}
static const ABlk* aBlk(int64_t tick) { if (tick < 0) return nullptr; const ABlk& b = gAH[tick % AH_N]; return b.tick == tick ? &b : nullptr; }
static void inHist() {   // nach uploadInputs: Eingangsbild in den Ring, verzögertes Bild heraus (nur Eingänge mit Delay)
  for (In* I : gIn) { int d = I->delay;
    if (d <= 0 || !I->open || !I->hasImg) { if (I->ring.n) { ringFree(I->ring); doutFree(I->dout); } I->dout.ok = false; continue; }
    if (!ringSize(I->ring, d + 1, I->rgb.w, I->rgb.h)) { I->dout.ok = false; continue; }
    ringHarvest(I->ring, fi); ringRecord(I->ring, I->rgb); I->dout.ok = ringFetch(I->ring, d, I->dout); }
}
/* Bild-im-Bild: bis zu 4 Fenster mit Live-Eingängen, liegen über Program und unter der Flitzi-Grafik (die Grafik kann sie also rahmen) */
/* Bild-im-Bild (PiP-Layouts wie Supersource, nur einfacher): bis zu 8 Fenster, Reihenfolge z (klein = hinten).
   Je Fenster: Lage (x/y/w/h, 0–1), Ausschnitt der Quelle (cx/cy Mitte, cz Zoom ≥ 1 – Bild wird nie verzerrt, nur beschnitten),
   Ecken (r) und Rahmen (bw, Farbe) in Anteilen der Bildhöhe, Morph: neue Lage wird in md Sekunden angefahren (fx… = Startlage zum Reinfliegen). */
struct Pip { int src = -1; float x = 0, y = 0, w = 0, h = 0, a = 0, want = 0; float cx = 0.5f, cy = 0.5f, cz = 1, r = 0, bw = 0, bc[3] = {1, 1, 1}; int z = 0;
  float f[4] = {}, t[4] = {}, m = 1, md = 0; };
static const int PIPN = 8;
static Pip gPip[PIPN]; static std::mutex gPipM;
static bool plIsSrc(int src);
static void pipDraw(Tex& dst) {
  static double last = 0; double now = qnow(), dt = last > 0 ? std::min(0.1, now - last) : 0; last = now;
  std::lock_guard<std::mutex> l(gPipM); int ord[PIPN]; for (int k = 0; k < PIPN; k++) ord[k] = k; std::stable_sort(ord, ord + PIPN, [](int p, int q) { return gPip[p].z < gPip[q].z; });
  for (int oi = 0; oi < PIPN; oi++) { Pip& P = gPip[ord[oi]]; float st = (float)(dt / 0.25); P.a = P.want > P.a ? std::min(P.want, P.a + st) : std::max(P.want, P.a - st);
    if (P.m < 1) { P.m = P.md > 0 ? std::min(1.0f, P.m + (float)(dt / P.md)) : 1; float e = P.m < 0.5f ? 4 * P.m * P.m * P.m : 1 - std::pow(-2 * P.m + 2, 3.0f) / 2;   // weich an- und ausfahren
      P.x = P.f[0] + (P.t[0] - P.f[0]) * e; P.y = P.f[1] + (P.t[1] - P.f[1]) * e; P.w = P.f[2] + (P.t[2] - P.f[2]) * e; P.h = P.f[3] + (P.t[3] - P.f[3]) * e; }
    if (P.a <= 0.001f || P.src < 0 || P.w <= 0 || P.h <= 0) continue;
    if (P.src == SRC_BARS) { draw(rtv(dst.rtv), dst.w, dst.h, -1, psoBars, P.x, P.y, P.w, P.h, P.a, -1, 0); continue; }
    Tex* T = nullptr; if (plIsSrc(P.src)) T = plTex(P.src);   // Medien-Player, NDI (Zuschaltungen), 3D-Kulisse
    else if (P.src >= 0 && P.src < (int)gIn.size()) { In* I = gIn[P.src]; if (!I->hasImg) continue; T = &I->rgb; if (I->delay > 0) { if (!I->dout.ok) continue; T = &I->dout.t; } } if (!T || T->w <= 0) continue;
    double ra = (double)P.w * dst.w / (P.h * dst.h), sa = (double)T->w / T->h;   // Quelle füllt das Fenster (Ränder werden abgeschnitten, nie verzerrt)
    float uw = 1, vh = 1; if (sa > ra) uw = (float)(ra / sa); else vh = (float)(sa / ra); float z = std::max(1.0f, P.cz); uw /= z; vh /= z;
    float u0 = std::max(0.0f, std::min(1 - uw, P.cx - uw / 2)), v0 = std::max(0.0f, std::min(1 - vh, P.cy - vh / 2)); gUvr[0] = u0; gUvr[1] = v0; gUvr[2] = uw; gUvr[3] = vh;
    bool round = psoPip && (P.r > 0 || P.bw > 0);
    if (round) { gEx[0] = P.x * dst.w; gEx[1] = P.y * dst.h; gEx[2] = P.w * dst.w; gEx[3] = P.h * dst.h; gEx[4] = P.r * dst.h; gEx[5] = P.bw * dst.h; gEx[8] = P.bc[0]; gEx[9] = P.bc[1]; gEx[10] = P.bc[2]; gEx[11] = 1; }
    draw(rtv(dst.rtv), dst.w, dst.h, T->srv, round ? psoPip : psoTex, P.x, P.y, P.w, P.h, P.a, -1, 0); } }
#include "sysmon.h"
static std::atomic<double> gPlKeepUntil{0};   /* R11-8: bis dahin startet ein am Ende stehender Clip nicht von vorn (cut/take mit keep) */
#include "player.h"
#include "audio_dev.h"
#include "asio_host.h"
#include "ndi.h"
#include "jingle.h"
#include "soundcheck.h"
#define ENGS_W() (pgm.w)
#define ENGS_H() (pgm.h)
#include "gfx_gpu.h"
#include "k3d.h"
static bool plIsSrc(int src) { return isPl(src) || isNdi(src) || isK3(src); }   // + 3D-Kulissen   // Medien-Player und NDI-Eingänge: gleiche Wege überall
static void takeTo(int to, int tr, double sec) {   // wie „take“: Preview → Program mit Übergang (läuft im Takt-Faden)
  int from = gPgm; gPvw = to; if (!tr || sec <= 0) { tOn = false; gPgm = to; } else { tFrom = from; tTo = to; tKind = tr; tDur = sec; tT0 = qnow(); tOn = true; } gPvw = from; }
static void compose() {
  const float black[4] = {0, 0, 0, 1};
  barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_RENDER_TARGET); barrier(pvw.r, pvw.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  cl->ClearRenderTargetView(rtv(pgm.rtv), black, 0, nullptr); cl->ClearRenderTargetView(rtv(pvw.rtv), black, 0, nullptr);
  if (tOn) { double p = tDur > 0 ? (qnow() - tT0) / tDur : 1; if (p >= 1) { tOn = false; gPgm = tTo; }
    else { drawSrc(pgm, tFrom, 1, -1); if (tKind == 2) drawSrc(pgm, tTo, 1, (float)p); else drawSrc(pgm, tTo, (float)(p * p * (3 - 2 * p)), -1); } }
  if (!tOn) drawSrc(pgm, gPgm.load(), 1, -1);
  pipDraw(pgm);
  if (gCleanUsed) {   // Clean Feed: Programm mit Bild-im-Bild, aber ohne Grafik und ohne Overlay-Ebenen
    if (gClean.w != pgm.w || gClean.h != pgm.h || !gClean.r) { static int cleanSrv = -1; if (cleanSrv < 0) cleanSrv = srvAlloc(); if (cleanSrv >= 0) mkTex(gClean, pgm.w, pgm.h, cleanSrv, 63, D3D12_RESOURCE_STATE_RENDER_TARGET, gMixFmt); }   /* eigener SRV-Platz (Runde 6: Platz 6 gehörte den Vorschaubildern → SDI flackerte zwischen zwei Standbildern) */
    if (gClean.r) { barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(gClean.r, gClean.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
      draw(rtv(gClean.rtv), gClean.w, gClean.h, pgm.srv, psoTexNoBlend, 0, 0, 1, 1, 1, -1, 0); barrier(gClean.r, gClean.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_RENDER_TARGET); } }
  ovlDraw(pgm, false);   // Overlay-Ebenen (Clips mit Alpha, z. B. Bauchbinden-Animationen) über Bild-im-Bild, unter der Grafik
  if (gG.on && gG.has && gG.tex.w == pgm.w && gG.tex.h == pgm.h) draw(rtv(pgm.rtv), pgm.w, pgm.h, gG.tex.srv, psoGfx, 0, 0, 1, 1, gG.alpha, -1, 0);   // Grafik über Program
  ovlDraw(pgm, true);    // Ebenen mit top=1 (Stinger, Vollbild-Zuspieler) decken auch die Grafik ab
  drawSrc(pvw, gPvw.load(), 1, -1);
  barrier(pgm.r, pgm.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); barrier(pvw.r, pvw.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}
static void outputs() {
  const float black[4] = {0, 0, 0, 1};
  for (auto& kv : gWins) { Win* W = kv.second; W->drawn = false; if (W->dead || !W->ready.load()) continue;
    if (W->pres.load()) { W->skipP++; gMonSkipT++; continue; }   /* R11-1: Bildwechsel des letzten Bildes läuft noch – dieses Bild für den Monitor auslassen, nie warten */
    W->drawn = true; UINT b = W->sc->GetCurrentBackBufferIndex(); barrier(W->bb[b], W->st[b], D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto t = rtv(RTV_WIN0 + W->slot * 4 + b); cl->ClearRenderTargetView(t, black, 0, nullptr); Tex* sp = srcTex(W->which, W->delay, W->dly); if (sp) { Tex& s = *sp; float x, y, w, h; cropRect(W->crop, s.w, s.h, W->w, W->h, x, y, w, h);
    draw(t, W->w, W->h, s.srv, psoTexNoBlend, x, y, w, h, 1, -1, 0); } barrier(W->bb[b], W->st[b], D3D12_RESOURCE_STATE_PRESENT); }
}
static void readbackRecord() {
  if (!gRb.pending || gRb.fv) return; Tex& s = gRb.which == -2 ? pvw : pgm;
  if (gRb.smallTex.w != gRb.w || gRb.smallTex.h != gRb.h) { if (!mkTex(gRb.smallTex, gRb.w, gRb.h, 6, 3, D3D12_RESOURCE_STATE_RENDER_TARGET)) { static bool once = false; if (!once) { once = true; logf("Lese-Bild ließ sich nicht anlegen"); dredLog(); } gRb.smallTex.w = 0; gRb.pending = false; if (gRb.done) { auto d = gRb.done; gRb.done = nullptr; std::vector<uint8_t> z((size_t)gRb.w * gRb.h * 4); d(z.data(), gRb.w, gRb.h, (UINT)gRb.w * 4); } return; } rel(gRb.buf); gRb.pitch = ((UINT)gRb.w * 4 + 255) & ~255u;
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)gRb.pitch * gRb.h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&gRb.buf); }
  barrier(gRb.smallTex.r, gRb.smallTex.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  if (gRb.which >= 0) { const float bl[4] = {0, 0, 0, 1}; cl->ClearRenderTargetView(rtv(gRb.smallTex.rtv), bl, 0, nullptr); drawSrc(gRb.smallTex, gRb.which, 1, -1); }
  else draw(rtv(gRb.smallTex.rtv), gRb.w, gRb.h, s.srv, psoTexNoBlend, 0, 0, 1, 1, 1, -1, 0);
  barrier(gRb.smallTex.r, gRb.smallTex.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
  D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = gRb.smallTex.r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = gRb.buf; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)gRb.w, (UINT)gRb.h, 1, gRb.pitch};
  cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); gRb.fv = UINT64_MAX;  // wird nach dem Absenden gesetzt
}
static void readbackCheck() {
  if (!gRb.pending || !gRb.fv || gRb.fv == UINT64_MAX || fence->GetCompletedValue() < gRb.fv) return;
  uint8_t* p = nullptr; D3D12_RANGE r = {0, (SIZE_T)gRb.pitch * gRb.h}; if (FAILED(gRb.buf->Map(0, &r, (void**)&p)) || !p) { static bool once = false; if (!once) { once = true; logf("Lesen vom Bild ging nicht"); dredLog(); } gRb.pending = false; gRb.fv = 0; if (gRb.done) { auto d = gRb.done; gRb.done = nullptr; std::vector<uint8_t> z((size_t)gRb.pitch * gRb.h); d(z.data(), gRb.w, gRb.h, gRb.pitch); } return; }
  if (gRb.done) gRb.done(p, gRb.w, gRb.h, gRb.pitch); D3D12_RANGE none = {0, 0}; gRb.buf->Unmap(0, &none);
  gRb.pending = false; gRb.fv = 0; gRb.done = nullptr;
}

static int histNeed() { int m = 0, c = gCompF; for (auto& kv : gWins) if (!kv.second->dead && kv.second->which == 0) m = std::max(m, kv.second->delay + c); for (auto& kv : gDl) if (!kv.second->dead && kv.second->src == 0) m = std::max(m, kv.second->delay + c); for (auto& kv : gEnc) if (!kv.second->dead && kv.second->src == 0) m = std::max(m, kv.second->delay + c); { std::lock_guard<std::mutex> l(gNdiOutM); for (auto& kv : gNdiOut) if (kv.second->src == 0) m = std::max(m, c); } return m; }
static void histRecord() {   // Programmbild in den Ring (nach compose), danach je verzögertem Ausgang sein Bild holen
  int need = histNeed(); if (need <= 0) { if (gPR.n) ringFree(gPR); return; }
  if (!ringSize(gPR, need + 1, pgm.w, pgm.h)) return; ringHarvest(gPR, fi); ringRecord(gPR, pgm);
  int c = gCompF;
  for (auto& kv : gWins) { Win* W = kv.second; if (!W->dead && W->which == 0 && W->delay + c > 0) W->dly.ok = ringFetch(gPR, W->delay + c, W->dly); }
  for (auto& kv : gDl) { DlOut* O = kv.second; if (!O->dead && O->src == 0 && O->delay + c > 0) O->dly.ok = ringFetch(gPR, O->delay + c, O->dly); }
  for (auto& kv : gEnc) { EncOut* E = kv.second; if (!E->dead && E->src == 0 && E->delay + c > 0) E->dly.ok = ringFetch(gPR, E->delay + c, E->dly); }
  { std::lock_guard<std::mutex> l(gNdiOutM); for (auto& kv : gNdiOut) { NdiOut* O = kv.second; if (O->src == 0 && c > 0) O->dly.ok = ringFetch(gPR, c, O->dly); } }
}

/* ---------- Takt-Schleife ---------- */
/* 2.8.6 (Fable R11-2): Mess-Abgriff für den Ton, wie ihn ein SDI-Ausgang bekäme (im CI gibt es keine Karte). Ein eigener Faden holt je Bilddauer
   einen Block nach derselben Regel wie der Zubringer (aPick) und prüft den 1-kHz-Testton Probe für Probe: Jeder Sprung, jede Lücke und jeder
   doppelte Block bricht die Sinus-Folge. Befehl „atap“ (on 1/0). Bei genau 1 kHz passt der Ton ganzzahlig in einen Block – ein doppelter oder
   fehlender Block fiele im Sinus nicht auf. Der Test stellt deshalb 997 Hz ein (Befehl „tonehz“) und prüft zusätzlich die Block-Nummern (seqJ).
   fault = 1: nach 20 Blöcken absichtlich einen Block doppelt lesen (Gegenprobe: der Prüfer muss das finden). */
struct ATap { std::atomic<bool> on{false}; std::thread th; std::atomic<uint64_t> blocks{0}, jumps{0}, nulls{0}, quiet{0}, seqJ{0}; int fault = 0; std::atomic<double> maxErr{0}; uint64_t od0 = 0, rep0 = 0, sk0 = 0, aw0 = 0; };
static ATap gTap;
static void atapRun(int lag) { const double c2 = 2 * std::cos(2 * 3.14159265358979 * gToneHz.load() / 48000); double x1 = 0, x2 = 0; int hist = 0; int64_t seq = gTickA.load() - 1 - lag, lastTag = seq, prev = -1; double next = qnow();
  while (gTap.on && gRun) { const double per = (double)gFpsD / gFpsN; next += per; double w = next - qnow(); if (w > 0) Sleep((DWORD)(w * 1000)); else if (w < -1) next = qnow();
    int64_t tag = gLoopTag.load() - lag, ft = -1, at = -1; if (tag > lastTag) { ft = tag; lastTag = tag; }
    aPick(seq, ft, 1, at); if (at >= 0) seq = at; if (gTap.fault == 1 && gTap.blocks.load() == 20 && prev >= 0) { at = prev; gTap.fault = 2; }
    if (prev >= 0 && at != prev + 1) gTap.seqJ++; prev = at; const ABlk* b = aBlk(at); gTap.blocks++; if (!b || b->s.empty()) { gTap.nulls++; hist = 0; continue; }
    std::vector<float> s = b->s; float amp = 0; for (size_t k = 0; k < s.size(); k += 2) amp = std::max(amp, std::fabs(s[k])); if (amp < 0.005f) { gTap.quiet++; hist = 0; continue; }
    bool jp = false; for (size_t k = 0; k < s.size(); k += 2) { const double x = s[k]; if (hist >= 2) { const double e = std::fabs(x - (c2 * x1 - x2)) / amp; if (e > gTap.maxErr.load()) gTap.maxErr = e; if (e > 0.25) jp = true; } x2 = x1; x1 = x; hist++; }
    if (jp) gTap.jumps++; } }
static std::wstring w8(const std::string& s);   /* steht weiter unten (views.h) */
/* 2.8.5 (Fable N2): Momentaufnahme der Ausgänge – nur aus der Takt-Schleife aufrufen */
static int gSnapWins() { std::lock_guard<std::mutex> l(gSnapM); return gSnap.nWins; }
static void snapUpdate() { LoopSnap S; std::string a = "["; bool f = true;
  for (auto& kv : gWins) { if (!f) a += ","; f = false; S.ids.insert(kv.first); a += JW().n("win", kv.first).t("kind", "monitor").n("mon", kv.second->monitor).b("sync", kv.second->master).n("hz", kv.second->period > 0 ? 1 / kv.second->period : 0).n("dropped", (double)kv.second->glitches).n("delay", kv.second->delay).n("src", kv.second->which).n("w", kv.second->w).n("h", kv.second->h).k("crop").raw(cropJson(kv.second->crop)).done(); }
  for (auto& kv : gDl) { if (!f) a += ","; f = false; S.ids.insert(kv.first); if (!kv.second->dead) S.dlDevs.insert(kv.second->dev);
    a += JW().n("win", kv.first).t("kind", "sdi").n("dev", kv.second->dev).t("name", kv.second->name).t("mode", kv.second->mode).b("sync", kv.second->master).b("clock", (void*)kv.second == gClkD.load()).b("ref", dlRefCached(kv.second)).n("late", (double)kv.second->late).n("dropped", (double)kv.second->dropped).n("under", (double)kv.second->under).n("latMiss", (double)kv.second->latMiss).n("rep", (double)kv.second->rep).n("skip", (double)kv.second->skip).n("aJump", (double)kv.second->aJump).n("ppm", kv.second->ppm.load()).b("ppmOk", kv.second->ppmOk).n("lat", gOutLat).b("direct", kv.second->zc).n("delay", kv.second->delay).n("src", kv.second->src).n("w", gW).n("h", gH).k("crop").raw(cropJson(kv.second->crop)).done(); }
  for (auto& kv : gEnc) { if (!f) a += ","; f = false; S.ids.insert(kv.first); a += JW().n("win", kv.first).t("kind", "enc").b("conn", kv.second->conn).n("sent", (double)kv.second->sent).n("dropped", (double)kv.second->dropped).n("delay", kv.second->delay).n("src", kv.second->src).done(); }
  for (auto it = gRefC.begin(); it != gRefC.end();) { bool live = false; for (auto& kv : gDl) if ((void*)kv.second == it->first) live = true; if (live) ++it; else it = gRefC.erase(it); }   /* 2.8.5 (Fable): Merker geschlossener Ausgänge aufräumen */
  S.outs = a + "]"; S.wk = gWantKind; S.wd = gWantDev; S.nWins = (int)gWins.size();
  { std::lock_guard<std::mutex> l(gIdPendM); for (int id : S.ids) gIdPend.erase(id); }
  std::lock_guard<std::mutex> l(gSnapM); gSnap = std::move(S); }
static void renderLoop() {
  DWORD taskIdx = 0; HANDLE av = AvSetMmThreadCharacteristicsW(L"Playback", &taskIdx); if (av) AvSetMmThreadPriority(av, AVRT_PRIORITY_HIGH); else SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS); if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
  double next = qnow(), lastStat = qnow(); uint64_t n = 0, late = 0, flyN = 0; double sumC = 0, mxC = 0, sumG = 0, mxG = 0; int gN = 0;
  FILETIME pk0, pu0, si0, sk0, su0, d; GetProcessTimes(GetCurrentProcess(), &d, &d, &pk0, &pu0); GetSystemTimes(&si0, &sk0, &su0);
  auto ft = [](FILETIME f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; };
  while (gRun) {
    while (gNotBusy) Sleep(0);   // Notbetrieb-Faden ist gerade an den Ausgängen: erst fertig werden lassen
    gBeat = qnow(); if (int hm = gHangMs.exchange(0)) { logf("Hängertest: %d ms", hm); Sleep(hm); }
    MSG msg; while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    std::deque<std::function<void()>> C; { std::lock_guard<std::mutex> l(gCmdM); C.swap(gCmds); } for (auto& f : C) f(); gDlN = (int)gDl.size(); bool snapNow = !C.empty();
    for (auto it = gWins.begin(); it != gWins.end();) { if (it->second->dead) { Win* X = it->second; it = gWins.erase(it); winDrop(X); snapNow = true; } else ++it; }   /* R11-1: schließen macht der Fenster-Faden */
    { static int snapN = 0; if (snapNow || ++snapN >= 5) { snapN = 0; snapUpdate(); } }   /* 2.8.5 (Fable N2): sofort nach jedem Auftrag, sonst alle 5 Bilder (Zähler) */
    /* 2.8.6 (Fable R11-1): Format wiederherstellen und Fenster prüfen macht jetzt der Fenster-Faden (wtCare) */
    // Takt: Ausgabe-Uhr des SDI-Taktgebers – sonst die Präzisions-Uhr der Maschine
    DlOut* D = dlMaster(); Win* M = nullptr;   /* 2.8.1: kein Monitor als Taktgeber */ const double per = (double)gFpsD / gFpsN; bool fly = false; int skipT = 0;   // bei Halbbildern (1080i50) ist gFpsN = 25 Vollbilder
    /* Taktgeber wie eingestellt. Fällt er aus (Karte liefert keine Takte mehr), übernimmt bis zu seiner Rückkehr der Ersatz
       in fester Reihenfolge: SDI mit Referenz → anderer SDI-Ausgang → Uhr der Maschine. */
    { static int failN = 0; static bool inFb = false; static void* lastClk = nullptr; DlOut* setD = D; Win* setM = M;
      if (gClkReset.exchange(false)) { inFb = false; failN = 0; }   /* 2.8.5 (Fable, R10): Taktgeber gerade neu gewählt – das ist kein „wieder da“ (sonst zwei Log-Zeilen für einen Klick) */
      bool setOk = setD ? (!setD->dead && setD->out) : setM ? (!setM->dead && setM->sc) : gWantKind == 0;   // gewählter Taktgeber-Ausgang entfernt: Ersatz-Takt statt stiller Wechsel auf die Uhr
      /* 2.8.5 (Fable N6): Ein ausgefallener SDI-Taktgeber gilt erst als „wieder da“, wenn seine Karte wirklich wieder Bilder meldet: der Rückruf-Zähler
         muss in 5 Durchläufen hintereinander gestiegen sein. Ein einzelnes altes Takt-Signal reichte vorher – der Takt sprang dann hin und her. */
      static uint64_t fbDone = 0; static int fbGood = 0, fbIdle = 0; static void* fbFor = nullptr;
      if (inFb && setOk) { bool back = true; if (setD) { const uint64_t dn = setD->done.load(); if ((void*)setD != fbFor) { fbFor = setD; fbDone = dn; fbGood = 0; } else if (dn > fbDone) { fbGood++; fbDone = dn; fbIdle = 0; } else if (++fbIdle > 10) fbGood = 0;   /* 10 Durchläufe ohne neuen Rückruf: von vorn zählen */ back = fbGood >= 5; }
        if (back) { inFb = false; failN = 0; logf("Taktgeber %s wieder da – Takt kommt wieder von dort", setD ? ("SDI " + std::to_string(setD->dev + 1)).c_str() : "Uhr der Maschine"); } }
      if (!setOk || failN >= 3) { if (!inFb) { inFb = true; fbFor = nullptr; fbGood = 0; } D = nullptr; M = nullptr;
        for (auto& kv : gDl) { DlOut* x = kv.second; if (x != setD && !x->dead && x->out && dlRefCached(x)) { D = x; break; } }
        if (!D) for (auto& kv : gDl) { DlOut* x = kv.second; if (x != setD && !x->dead && x->out) { D = x; break; } }
        /* 2.8.1: kein Ersatz-Takt vom Monitor – ohne SDI läuft die Uhr der Maschine */ }
      /* 2.8.1 (Cihan 23.12.): Sync gibt es nur bei SDI. Ist keiner ausdrücklich gewählt, aber ein SDI-Ausgang da, nimmt die Maschine automatisch
         einen SDI-Ausgang (mit Referenz zuerst) – erst ohne jeden SDI-Ausgang läuft sie auf ihrer eigenen Uhr. */
      gClkAuto = false; if (!D && gWantKind == 0) { const double tn = qnow(); auto okA = [&](DlOut* x) { return !x->dead && x->out && !((void*)x == gAutoBadD && tn < gAutoBadUntil); };
        for (auto& kv : gDl) { DlOut* x = kv.second; if (okA(x) && dlRefCached(x)) { D = x; break; } }
        if (!D) for (auto& kv : gDl) { DlOut* x = kv.second; if (okA(x)) { D = x; break; } } gClkAuto = D != nullptr; }
      gClkD = D; gClkGrp = D ? D->grp : 0;
      void* clk = D ? (void*)D : (void*)M; if (clk != lastClk) { if (M) M->lastVb = 0;   /* gerade erst Taktgeber: alte Zeit zählt nicht als Aussetzer */ if (D) while (WaitForSingleObject(D->tick, 0) == WAIT_OBJECT_0) {}   // aufgestaute Takte verwerfen (sonst kurzer Bildsturm)
        if (inFb && clk != (void*)setD && clk != (void*)setM) logf("Taktgeber ausgefallen – Ersatz-Takt kommt jetzt von %s", D ? ("SDI " + std::to_string(D->dev + 1)).c_str() : "der Uhr der Maschine"); lastClk = clk; }
      gClkFb = inFb; gClkFail = &failN; }
    if (D) {   // Takt = Ausgabe-Uhr der Karte (mit Referenz am Ref-In: genlocked)
      if (WaitForSingleObject(D->tick, (DWORD)(per * 1500)) == WAIT_OBJECT_0) { next = qnow(); if (!gClkFb) *gClkFail = 0; gAutoFail = 0;
        /* 2.8.6 (Fable R11-2): Nach einem Hänger liegen viele Takte der Karte auf Vorrat. Vorher lief die Schleife sie alle im Sturm nach
           (15 Bilder und 15 Ton-Blöcke in wenigen ms: Kamera-Ton leer, Ton-Sprung). Jetzt: bis 2 Takte aufholen, alles darüber verfällt. */
        int ex = 0; while (ex < 64 && WaitForSingleObject(D->tick, 0) == WAIT_OBJECT_0) ex++; if (ex > 0 && ex <= 2) { ReleaseSemaphore(D->tick, ex, nullptr); ex = 0; } skipT = ex; }
      else { fly = true; if (!gClkFb) (*gClkFail)++; if (gClkAuto && ++gAutoFail >= 3) { gAutoFail = 0; gAutoBadD = (void*)D; gAutoBadUntil = qnow() + 5; logf("SDI %d liefert keinen Takt – automatischer Taktgeber nimmt 5 s einen anderen", D->dev + 1); } next += per; double w = next - qnow(); if (w > 0) { LARGE_INTEGER due; due.QuadPart = -(LONGLONG)(w * 1e7); SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 1000); } else next = qnow(); } }
    else if (M) { if (!M->out) M->sc->GetContainingOutput(&M->out);
      if (M->out && SUCCEEDED(M->out->WaitForVBlank())) { double t = qnow(); if (!gClkFb) *gClkFail = 0;
        if (M->lastVb > 0 && M->period > 0) { double gap = t - M->lastVb; if (gap > M->period * 1.5) M->glitches += (uint64_t)(gap / M->period + 0.5) - 1; if (gap > M->period * 4) fly = true; } M->lastVb = t; next = t; }   // Takt = Bildwechsel genau dieses Monitors
      else { fly = true; if (!gClkFb) (*gClkFail)++; next += per; double w = next - qnow(); if (w > 0) { LARGE_INTEGER due; due.QuadPart = -(LONGLONG)(w * 1e7); SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 1000); } else next = qnow(); } }   // Flywheel: Monitor weg → Uhr im letzten Takt
    else { next += per; double w = next - qnow(); if (w < -per) { late++; skipT = (int)(-w / per); next = qnow(); } else if (w > 0) { LARGE_INTEGER due; due.QuadPart = -(LONGLONG)(w * 1e7); SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 1000); } }
    if (fly) flyN++; gTickT = next; gPerN += 1 + skipT; if (skipT) gTickSkip += (uint64_t)skipT;
    { static double pN = 0; if (D && pN > 0 && next - pN > per * 1.5) gSdiLateT++; pN = next; }   // 2.8.3 (Fable B5): „zu spät“ auch im SDI-Takt
    double t0 = qnow(); double stT[16]; int stI = 0; auto st = [&] { stT[stI++] = qnow(); };   // Zeit je Stufe (zeigt bei langsamen Bildern, welche Stufe bremst)
    st(); waitFence(frameFence[fi]); laterTick();   // Puffer dieses Platzes ist frei; Freigaben, deren Bild fertig ist
    st();
    { UINT64* ts = nullptr; D3D12_RANGE rr = {(SIZE_T)fi * 16, (SIZE_T)fi * 16 + 16}; if (frameFence[fi] && SUCCEEDED(tsBuf->Map(0, &rr, (void**)&ts))) { double g = (double)(ts[fi * 2 + 1] - ts[fi * 2]) / tsFreq * 1000; if (g >= 0 && g < 1000) { sumG += g; if (g > mxG) mxG = g; gN++; } D3D12_RANGE none = {0, 0}; tsBuf->Unmap(0, &none); } }
    if (gDbg) dbgDrain(); readbackCheck(); pvCheck(); dlSend(); encSend(); ndiSend(); st();
    alloc[fi]->Reset(); cl->Reset(alloc[fi], nullptr); cl->SetGraphicsRootSignature(rootSig); ID3D12DescriptorHeap* hs[] = {srvHeap}; cl->SetDescriptorHeaps(1, hs);
    cl->EndQuery(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, fi * 2);
    // Ton zuerst: Block gTick-1 gehört zu diesem Bild
    uploadInputs(); inHist(); st(); gfxUpload(); ggTickPv(); st(); plTick(); k3Tick(); if (gDbg) dbgDrain(); st(); ndiTick(); st(); { std::lock_guard<std::mutex> al(gAmixM); int64_t nb = gPerN.load() - gTick;   /* R11-2: nur mischen, was fehlt */
      if (nb > 25) { logf("Ton: %lld Blöcke nach langem Stillstand übersprungen", (long long)(nb - 1)); gTick += nb - 1; nb = 1; }
      for (int64_t i = 0; i < nb; i++) { const bool cu = i + 1 < nb; amixTick(cu); if (cu) gStallBlk++; }
      if (nb <= 0) { const ABlk* lb = aBlk(gTick - 1); if (lb && !lb->s.empty()) { const int N = (int)(lb->s.size() / 2); ndiAudio(lb->s.data(), N); eaPush(lb->s.data(), N); } }   /* Block kam schon vom Wächter: Aufnahme/Stream/NDI bekommen ihn hier */
      gLoopTag = gTick - 1; }
    { static uint64_t fl0 = 0; static double flLog = 0; static uint64_t flN = 0; const uint64_t fl = gAinFill.load(); if (fl != fl0) { flN += fl - fl0; fl0 = fl; }
      if (flN && qnow() - flLog > 5) { logf("Kamera-Ton: %llu-mal war der Vorrat leer (Lücke gefüllt) – Takt-Schleife zuletzt %.0f ms seit Durchlauf-Anfang, verfallene Takte bisher %llu", (unsigned long long)flN, (qnow() - gBeat) * 1000, (unsigned long long)gTickSkip.load()); flLog = qnow(); flN = 0; } }
    st(); compose(); lutProgram(); fillKey(); viewsRecord(); st(); histRecord(); outputs(); st(); dlRecord(); encRecord(); ndiRecord(); pvRecord(); readbackRecord(); if (gDbg) dbgDrain(); st();
    cl->EndQuery(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, fi * 2 + 1); cl->ResolveQueryData(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, fi * 2, 2, tsBuf, (UINT64)fi * 16);
    const double ex0 = qnow(); cl->Close(); ID3D12CommandList* lists[] = {cl}; queue->ExecuteCommandLists(1, lists); const double exMs = (qnow() - ex0) * 1000;
    /* 2.8.6 (Fable R11-1): Den Bildwechsel (Present) macht der Fenster-Faden. Die Schleife meldet nur „Bild fertig“ und läuft weiter. */
    { bool any = false; for (auto& kv : gWins) { Win* W = kv.second; if (W->drawn) { W->drawn = false; if (W->ready.load()) { W->pres = 1; any = true; } } } if (any && gWtEv) SetEvent(gWtEv); }
    queue->Signal(fence, ++fenceVal); frameFence[fi] = fenceVal;
    for (auto& kv : gWins) { Win* W = kv.second; if (W->ackReq.load()) { W->ackF = fenceVal; W->ackReq = false; } }   /* R11-1: ab dieser Marke zeichnet kein Bild mehr in den Puffer */ if (gRb.fv == UINT64_MAX) gRb.fv = fenceVal; pvAfterSignal(fenceVal); fi = (fi + 1) % FRAMES;
    /* 2.8.3 (Prüfung Fable B2): Ausfall der Grafikkarte (Treiber-Reset, TDR) erkennen. Sonst liefe die Schleife scheinbar weiter und SDI zeigte
       ein Standbild, ohne dass jemand es merkt. Bei Ausfall: protokollieren und mit eigenem Code beenden – die App startet die Maschine neu
       und stellt die Einrichtung wieder her. */
    if ((n & 7) == 0) { const HRESULT dr = dev->GetDeviceRemovedReason(); if (dr != S_OK) { logf("GRAFIKKARTE AUSGEFALLEN (0x%08lx) – Maschine beendet sich, die App startet sie neu", (unsigned long)dr); dredLog(); logDrain(); TerminateProcess(GetCurrentProcess(), 87);   /* 2.8.5 (Fable N4): sofort enden, ohne Aufräumen in Treiber-DLLs (ExitProcess konnte dort hängen bleiben) */ } }
    st(); { static const char* N[] = {"GPU-Warten", "Lesen/Senden", "Eingänge", "Grafik", "Player", "NDI", "Ton", "Mischen", "Verlauf/Fenster", "Ausgänge", "Abschicken"};
      double tot = (stT[stI - 1] - t0) * 1000; static double lastLog = 0; static int quiet = 0;
      if (tot > per * 1500) { if (qnow() - lastLog > 2) { std::string d; std::vector<std::pair<double, int>> v; for (int i = 1; i < stI && i - 1 < 11; i++) v.push_back({(stT[i] - stT[i - 1]) * 1000, i - 1});
          std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first > b.first; }); for (int i = 0; i < 3 && i < (int)v.size(); i++) { char b[64]; snprintf(b, sizeof b, "%s%s %.1f ms", i ? ", " : "", N[v[i].second], v[i].first); d += b; }
          /* 2.8.6 (Fable R11-1): dazu, wie lange die beiden Übergaben an den Grafiktreiber gedauert haben – dort hält ein Moduswechsel von Windows die Schleife an */
          char sub[96] = ""; if (gCqMs > 5 || exMs > 5) snprintf(sub, sizeof sub, " · davon Übergabe an den Grafiktreiber: Kopie %.1f ms, Bild %.1f ms", gCqMs, exMs);
          logf("Takt langsam: %.1f ms (Soll %.1f) – %s%s%s", tot, per * 1000, d.c_str(), sub, quiet ? (" (+" + std::to_string(quiet) + " weitere)").c_str() : ""); lastLog = qnow(); quiet = 0; } else quiet++; } }
    double ms = (qnow() - t0) * 1000; sumC += ms; if (ms > mxC) mxC = ms; n++;
    if (qnow() - lastStat >= 1) { double dt = qnow() - lastStat; lastStat = qnow();
      FILETIME pk, pu, si, sk, su; GetProcessTimes(GetCurrentProcess(), &d, &d, &pk, &pu); GetSystemTimes(&si, &sk, &su);
      double proc = (double)((ft(pk) - ft(pk0)) + (ft(pu) - ft(pu0))), sysT = (double)((ft(sk) - ft(sk0)) + (ft(su) - ft(su0))), idle = (double)(ft(si) - ft(si0));
      SYSTEM_INFO sinfo; GetSystemInfo(&sinfo); pk0 = pk; pu0 = pu; si0 = si; sk0 = sk; su0 = su;
      uint64_t gl = 0; for (auto& kv : gWins) gl += kv.second->glitches; for (auto& kv : gDl) gl += kv.second->late + kv.second->dropped;
      std::lock_guard<std::mutex> l(gSM); gS.fps = n / dt; gS.cpuMs = n ? sumC / n : 0; gS.cpuMsMax = mxC; gS.gpuMs = gN ? sumG / gN : 0; gS.gpuMsMax = mxG; gS.frames += n; gS.late += late; gS.glitches = gl;
      gS.cpuProc = sysT > 0 ? proc / sysT * 100 : 0; gS.cpuSys = sysT > 0 ? (sysT - idle) / sysT * 100 : 0; gS.clock = (D ? "SDI " + std::to_string(D->dev + 1) : M ? "Monitor " + std::to_string(M->monitor + 1) : std::string("Uhr der Maschine")) + (gClkFb ? " (Ersatz)" : gClkAuto ? " (automatisch)" : ""); gS.free = flyN > 0; gS.ref = D ? (dlRefLocked(D) ? 1 : 0) : -1; flyN = 0;
      n = 0; sumC = mxC = sumG = mxG = 0; gN = 0; late = 0;
      std::lock_guard<std::mutex> l2(gInM); for (In* I : gIn) { uint64_t f = I->frames, dr = I->dropped; I->rate = (f - I->lf) / dt; I->dropRate = (dr - I->ld) / dt; I->lf = f; I->ld = dr; } }
  }
  flushGpu(); if (av) AvRevertMmThreadCharacteristics(av);
}

/* ---------- Steuerkanal ---------- */
// Blitz-Kanten eines Eingangs: Feld mit dem größten Helligkeitsumfang, dann Sprünge nach oben (Zeitpunkte in s)
static std::vector<double> flashEdges(const std::vector<std::pair<double, std::array<uint8_t, 64>>>& v, int& tile, int& range) {
  std::vector<double> e; tile = -1; range = 0; if (v.size() < 10) return e;
  for (int k = 0; k < 64; k++) { int mn = 255, mx = 0; for (auto& f : v) { mn = std::min(mn, (int)f.second[k]); mx = std::max(mx, (int)f.second[k]); } if (mx - mn > range) { range = mx - mn; tile = k; } }
  if (range < 20) return e; int mid = 0; { int mn = 255, mx = 0; for (auto& f : v) { mn = std::min(mn, (int)f.second[tile]); mx = std::max(mx, (int)f.second[tile]); } mid = (mn + mx) / 2; }
  double lastE = -10; for (size_t i = 1; i < v.size(); i++) { int a = v[i - 1].second[tile], b = v[i].second[tile]; if (a < mid && b >= mid && v[i].first - lastE > 0.5) { e.push_back(v[i].first); lastE = v[i].first; } }
  return e; }
static bool idUsed(int id) { { std::lock_guard<std::mutex> l(gSnapM); if (gSnap.ids.count(id)) return true; }   /* 2.8.5 (Fable N2): aus der Momentaufnahme, wartet nie auf die Schleife */
  std::lock_guard<std::mutex> l(gIdPendM); const double t = qnow(); for (auto it = gIdPend.begin(); it != gIdPend.end();) { if (t - it->second > 30) it = gIdPend.erase(it); else ++it; } return gIdPend.count(id) > 0; }   // 2.8.3: in der Takt-Schleife nachsehen
static std::string handle(const JObj& o, std::function<void(std::string)> reply);
static void b64(const uint8_t* p, size_t n, std::string& o) { static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; o.reserve(o.size() + (n + 2) / 3 * 4);
  for (size_t i = 0; i < n; i += 3) { uint32_t v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0); o += T[v >> 18 & 63]; o += T[v >> 12 & 63]; o += i + 1 < n ? T[v >> 6 & 63] : '='; o += i + 2 < n ? T[v & 63] : '='; } }
#include <climits>
#include "views.h"
#include "svc.h"
static std::string handle(const JObj& o, std::function<void(std::string)> reply) {
  std::string c = jstr(o, "c"); JW r; r.b("ok", true);
  if (c == "hello") { { wchar_t me[MAX_PATH] = L""; GetModuleFileNameW(nullptr, me, MAX_PATH); r.n("pid", (double)GetCurrentProcessId()).t("exe", narrow(me)); } r.t("version", FZ_VERSION).b("player", ffAvailable()).t("gpu", gGpuName).b("warp", gWarp).n("inputs", (double)gIn.size()).t("luid", std::to_string((long)gLuid.HighPart) + "," + std::to_string((unsigned long)gLuid.LowPart)).n("vendor", gGpuVen).n("device", gGpuDev).n("vramMB", gVramTotalMB); return r.done(); }
  if (c == "adapters") return r.k("list").raw(adapterList()).done();
  if (c == "inputs") { std::string a = "["; for (size_t i = 0; i < gIn.size(); i++) { if (i) a += ","; const bool bo = dlUsedOut((int)i); a += JW().n("i", (double)i).t("name", gIn[i]->name).b("open", gIn[i]->open).b("sig", gIn[i]->open && gIn[i]->hasImg && inSig(gIn[i])).b("busyOut", bo).b("can", !bo).t("status", bo ? "Ausgang" : gIn[i]->open ? "offen" : gIn[i]->status).t("why", bo ? "läuft als SDI-Ausgang" : gIn[i]->open ? "" : gIn[i]->err).done(); }   /* R11-5: busyOut/can – belegte Ausgänge nicht als Eingang anbieten */ return r.k("list").raw(a + "]").done(); }
  if (c == "open") { int i = (int)jnum(o, "i", -1); std::string e; std::mutex mm; std::condition_variable cv; bool d = false;
    if (dlUsedOut(i)) return JW().b("ok", false).t("status", "Ausgang").t("error", "Dieser Anschluss läuft gerade als SDI-Ausgang – als Eingang erst, wenn der Ausgang entfernt ist").done();   /* R11-5 */
    if (gDlN > 0) brace("Kamera-Eingang wird geöffnet");
    (void)d; if (!onLoop([&] { e = openInput(i); })) return JW().b("ok", false).t("error", "Maschine wird beendet").done();   /* 2.8.5 (Fable N2): wartet sicher, gibt beim Beenden auf */
    if (!e.empty()) return JW().b("ok", false).t("error", e).done(); return r.done(); }
  if (c == "close") { int i = (int)jnum(o, "i", -1); brace("Kamera-Eingang wird geschlossen"); post([=] { closeInput(i); }); return r.done(); }
  if (c == "status") { std::string a = "["; std::lock_guard<std::mutex> l(gInM); for (size_t i = 0; i < gIn.size(); i++) { In* I = gIn[i]; if (i) a += ",";
      a += JW().n("i", (double)i).t("status", !I->open ? I->status : (inSig(I) ? "ok" : "kein Signal")).t("mode", I->mode).n("w", I->w).n("h", I->h).n("rate", I->rate).n("drop", I->dropRate).n("copies", (double)I->copies).t("error", I->err).n("delay", (double)I->delay).done(); }
    return r.k("list").raw(a + "]").done(); }
  if (c == "flashmeasure") {   // Kamera gegen Kamera: alle gewählten Eingänge sehen denselben Blitz (Flitzi-Vogel) → Unterschied der Ankunftszeit je Eingang
    auto it = o.find("inputs"); std::vector<int> ins; if (it != o.end()) for (double d : it->second.a) if ((int)d >= 0 && (int)d < (int)gIn.size() && gIn[(int)d]->open) ins.push_back((int)d);
    if (ins.size() < 2) return JW().b("ok", false).t("error", "mindestens zwei offene Eingänge wählen").done();
    int ms = std::max(2000, std::min(15000, (int)jnum(o, "ms", 6000)));
    for (int i : ins) { std::lock_guard<std::mutex> l(gIn[i]->fmm); gIn[i]->fmv.clear(); gIn[i]->fm = true; }
    std::thread([ins, ms, reply] { Sleep(ms); std::vector<std::vector<double>> E; std::string rows = "["; int ref = -1;
      for (size_t k = 0; k < ins.size(); k++) { In* I = gIn[ins[k]]; I->fm = false; std::vector<std::pair<double, std::array<uint8_t, 64>>> v; { std::lock_guard<std::mutex> l(I->fmm); v.swap(I->fmv); }
        int tile, range; E.push_back(flashEdges(v, tile, range)); if (ref < 0 && E.back().size() >= 2) ref = (int)k;
        if (k) rows += ","; rows += JW().n("i", ins[k]).n("frames", (double)v.size()).n("flashes", (double)E.back().size()).n("tile", tile).n("range", range).done(); }
      rows += "]"; if (ref < 0) { reply(JW().b("ok", false).t("error", "Kein Blitz erkannt – Handy mit dem Flitzi-Vogel so halten, dass alle Kameras es groß sehen").k("inputs").raw(rows).done()); return; }
      std::string res = "["; std::vector<double> off(ins.size(), NAN); double mx = -1e9, mn = 1e9;
      for (size_t k = 0; k < ins.size(); k++) { std::vector<double> d; for (double t : E[k]) { double best = 1e9; for (double r : E[ref]) if (std::fabs(t - r) < std::fabs(best)) best = t - r; if (std::fabs(best) < 0.45) d.push_back(best); }
        if (d.size() >= 2) { std::sort(d.begin(), d.end()); off[k] = d[d.size() / 2] * 1000; mx = std::max(mx, off[k]); mn = std::min(mn, off[k]); } }
      for (size_t k = 0; k < ins.size(); k++) { if (k) res += ","; JW w; w.n("i", ins[k]); if (std::isnan(off[k])) w.b("ok", false); else w.b("ok", true).n("lateMs", std::lround(off[k] - mn)).n("needMs", std::lround(mx - off[k])); res += w.done(); }
      reply(JW().b("ok", true).k("result").raw(res + "]").k("inputs").raw(rows).done()); }).detach();
    return ""; }
  if (c == "pip") {   // Bild-im-Bild: slot 0–7, src (Eingang, -1 = aus), x/y/w/h (0–1 vom Bild); off = ausblenden; cut = sofort da
                      // cx/cy/cz Ausschnitt, r/bw Ecken/Rahmen (Anteil der Bildhöhe), bc = Rahmenfarbe "#rrggbb", z = Reihenfolge,
                      // md = Morph-Sekunden (neue Lage wird angefahren), fx/fy/fw/fh = Startlage (zum Reinfliegen eines neuen Fensters)
    int k = (int)jnum(o, "slot", 0); if (k < 0 || k >= PIPN) return JW().b("ok", false).t("error", "slot 0–7").done();
    { std::lock_guard<std::mutex> l(gPipM); Pip& P = gPip[k]; if (jnum(o, "off", 0) || jnum(o, "src", -1) < 0) P.want = 0;
      else { auto cl01 = [](double v) { return (float)std::max(0.0, std::min(1.0, v)); };
        float nx = cl01(jnum(o, "x", 0.6)), ny = cl01(jnum(o, "y", 0.05)), nw = (float)std::max(0.02, std::min(1.0, jnum(o, "w", 0.35))), nh = (float)std::max(0.02, std::min(1.0, jnum(o, "h", 0.35)));
        float md = (float)std::max(0.0, std::min(5.0, jnum(o, "md", 0))); bool vis = P.a > 0.01f && P.want > 0 && P.src == (int)jnum(o, "src", -1);
        P.src = (int)jnum(o, "src", -1); P.want = 1; if (jnum(o, "cut", 0)) P.a = 1;
        if (md > 0 && (vis || o.count("fx"))) { if (!vis && o.count("fx")) { P.x = cl01(jnum(o, "fx", nx)); P.y = (float)std::max(-1.0, std::min(2.0, jnum(o, "fy", ny))); P.w = (float)std::max(0.02, jnum(o, "fw", nw)); P.h = (float)std::max(0.02, jnum(o, "fh", nh)); if (o.count("fx")) P.x = (float)std::max(-1.0, std::min(2.0, jnum(o, "fx", nx))); P.a = 1; }
          P.f[0] = P.x; P.f[1] = P.y; P.f[2] = P.w; P.f[3] = P.h; P.t[0] = nx; P.t[1] = ny; P.t[2] = nw; P.t[3] = nh; P.md = md; P.m = 0; }
        else { P.x = nx; P.y = ny; P.w = nw; P.h = nh; P.m = 1; }
        P.cx = cl01(jnum(o, "cx", 0.5)); P.cy = cl01(jnum(o, "cy", 0.5)); P.cz = (float)std::max(1.0, std::min(8.0, jnum(o, "cz", 1)));
        P.r = (float)std::max(0.0, std::min(0.5, jnum(o, "r", 0))); P.bw = (float)std::max(0.0, std::min(0.05, jnum(o, "bw", 0))); P.z = (int)jnum(o, "z", k);
        std::string bc = jstr(o, "bc"); if (bc.size() == 7 && bc[0] == '#') { unsigned v = (unsigned)strtoul(bc.c_str() + 1, nullptr, 16); P.bc[0] = ((v >> 16) & 255) / 255.0f; P.bc[1] = ((v >> 8) & 255) / 255.0f; P.bc[2] = (v & 255) / 255.0f; } } }
    std::string a = "["; { std::lock_guard<std::mutex> l(gPipM); for (int q = 0; q < PIPN; q++) { if (q) a += ","; a += JW().n("slot", q).n("src", gPip[q].src).b("on", gPip[q].want > 0).n("a", std::lround(gPip[q].a * 100) / 100.0).done(); } }
    return r.k("list").raw(a + "]").b("round", psoPip != nullptr).n("slots", PIPN).done(); }
  if (c == "monwant") {   /* 2.8.5 (Fable R10-3): Format „Setzen“ in der Regie – die Maschine merkt sich das neue Wunschformat dieses Monitors (stellt selbst nichts um) */
    int mon = (int)jnum(o, "mon", -1), fw = (int)jnum(o, "w", 0), fh = (int)jnum(o, "h", 0), fz = (int)jnum(o, "hz", 0); auto MM = monitors(); std::wstring dn = mon >= 0 && mon < (int)MM.size() ? w8(MM[mon].name) : L"";
    post([=] { for (auto& kv : gWins) { Win* W = kv.second; if (W->monitor != mon || W->dead) continue; W->mW = fw; W->mH = fh; W->mHz = fz; if (!dn.empty()) { W->mName = dn; W->modeDev = dn; } W->fixN = 0; W->fixAt = 0; } }); logf("Monitor %d: Wunschformat %dx%d @ %d Hz gemerkt", mon + 1, fw, fh, fz); return r.done(); }
  if (c == "aresim") {   /* 2.8.5 (Fable N5): Simulation der Ton-Angleichung für den Test (rechnet Modellzeit, keine echte Zeit) */
    AResimOut s = aresim(jnum(o, "ppm", 20), std::max(1.0, std::min(8000.0, jnum(o, "sec", 600))), std::max(24, std::min(60, (int)jnum(o, "fps", 50))), std::max(1.0, std::min(8.0, jnum(o, "target", 3))), jnum(o, "hangAt", 0), jnum(o, "hangSec", 0));
    return r.n("fill", (double)s.fill).n("trim", (double)s.trim).n("reseat", (double)s.reseat).n("corr", (double)s.corr).n("blocks", (double)s.blocks).n("minMs", s.minMs).n("maxMs", s.maxMs).n("maxStep", s.maxStep).n("maxStepAfter", s.maxStepAfter).n("rateMin", s.rateMin).n("rateMax", s.rateMax).n("oneToOne", s.oneToOne).done(); }
  if (c == "brace") { brace("von der Regie angekündigt", std::max(0.2, std::min(3.0, jnum(o, "sec", 1.0)))); return r.done(); }   /* 2.8.5 (Fable R10-1): Regie kündigt einen Umbau an (z. B. Format „Setzen“) */
  if (c == "atap") { const bool on = jnum(o, "on", 1) != 0;
    if (on && !gTap.on) { if (gTap.th.joinable()) gTap.th.join(); gTap.blocks = 0; gTap.jumps = 0; gTap.nulls = 0; gTap.quiet = 0; gTap.seqJ = 0; gTap.fault = jnum(o, "fault", 0) != 0 ? 1 : 0; gTap.maxErr = 0; gTap.od0 = gAudOnDemand; gTap.rep0 = gAudRep; gTap.sk0 = gTickSkip; gTap.aw0 = gAudWait; gTap.on = true; gTap.th = std::thread(atapRun, (int)std::max(0.0, std::min(6.0, jnum(o, "lag", 2)))); }
    if (!on && gTap.on) { gTap.on = false; if (gTap.th.joinable()) gTap.th.join(); }
    return r.b("on", gTap.on).n("blocks", (double)gTap.blocks).n("jumps", (double)gTap.jumps).n("nulls", (double)gTap.nulls).n("quiet", (double)gTap.quiet).n("seqJ", (double)gTap.seqJ).n("maxErr", std::lround(gTap.maxErr.load() * 1e6) / 1e6).n("onDemand", (double)(gAudOnDemand - gTap.od0)).n("rep", (double)(gAudRep - gTap.rep0)).n("tickSkip", (double)(gTickSkip - gTap.sk0)).done(); }
  if (c == "tonehz") { gToneHz = std::max(20.0, std::min(20000.0, jnum(o, "hz", 1000))); return r.n("hz", gToneHz.load()).done(); }   /* nur für den Test */
  if (c == "hang") { gHangMs = std::max(0, std::min(20000, (int)jnum(o, "ms", 1000))); return r.done(); }   // Test: Takt-Schleife absichtlich anhalten
  if (c == "notbild") {   // Notbetrieb einstellen: mode 0 Standbild, 1 Notbild (Datei mit UYVY in Projektgröße), 2 Schwarz
    if (o.count("mode")) gNotMode = std::max(0, std::min(2, (int)jnum(o, "mode", 0)));
    std::string f = jstr(o, "file"); if (!f.empty()) { int w = (int)jnum(o, "w", 0), h = (int)jnum(o, "h", 0); std::vector<uint8_t> v; FILE* fp = _wfopen(std::wstring(f.begin(), f.end()).c_str(), L"rb");
      if (fp) { v.resize((size_t)w * h * 2); size_t rd = w > 0 && h > 0 ? fread(v.data(), 1, v.size(), fp) : 0; fclose(fp); if (rd == v.size() && rd) { std::lock_guard<std::mutex> l(gNotM); gNotImg.swap(v); gNotW = w; gNotH = h; } else return JW().b("ok", false).t("error", "Notbild-Datei passt nicht zur Größe").done(); }
      else return JW().b("ok", false).t("error", "Notbild-Datei fehlt").done(); }
    std::lock_guard<std::mutex> l(gNotM); return r.n("mode", gNotMode).b("img", !gNotImg.empty()).n("w", gNotW).n("h", gNotH).b("active", gNot).n("count", (double)gNotN).n("frames", (double)gNotFr).done(); }
  if (c == "audio") {   // Ton je Eingang: gain (dB), mute, afv, pair (-1 automatisch, 0 = Kanal 1/2 …), delay (ms); master (dB), tone (Testton bei Farbbalken)
    int i = (int)jnum(o, "i", -1);
    if (i >= 0 && i < (int)gIn.size()) { In* I = gIn[i];
      if (o.count("gain")) I->again = (float)std::pow(10.0, std::max(-90.0, std::min(12.0, jnum(o, "gain", 0))) / 20);
      if (o.count("mute")) I->amute = jnum(o, "mute", 0) != 0; if (o.count("afv")) I->afv = jnum(o, "afv", 1) != 0;
      if (o.count("pair")) I->apair = std::max(-1, std::min(7, (int)jnum(o, "pair", -1)));
      if (o.count("delay")) I->adelay = std::max(0, std::min(20000, (int)jnum(o, "delay", 0))); }
    if (o.count("master")) gAMaster = (float)std::pow(10.0, std::max(-90.0, std::min(12.0, jnum(o, "master", 0))) / 20);
    if (o.count("tone")) gTone = jnum(o, "tone", 1) != 0;
    if (o.count("target")) { gAinTarget = std::max(1.0, std::min(8.0, jnum(o, "target", 3))); logf("Kamera-Ton: Sollvorrat %.1f Bilder", gAinTarget.load()); }   /* 2.8.5 (Fable N5) */
    auto db = [](float v) { return v > 1e-5f ? 20 * std::log10(v) : -100.0f; };
    std::string a = "["; for (size_t k = 0; k < gIn.size(); k++) { In* I = gIn[k]; if (k) a += ","; std::string pp = "["; for (int q = 0; q < std::min(8, I->ach / 2); q++) { if (q) pp += ","; pp += jn(std::lround(db(I->pairPk[q]))); } pp += "]";
      a += JW().n("i", (double)k).n("ch", I->ach).n("pair", I->apair).n("det", I->adet).n("gain", std::lround(db(I->again) * 10) / 10.0).b("mute", I->amute).b("afv", I->afv).n("delay", I->adelay).n("L", std::lround(db(I->pkL))).n("R", std::lround(db(I->pkR))).k("pairs").raw(pp).done(); }
    return r.k("list").raw(a + "]").n("master", std::lround(db(gAMaster) * 10) / 10.0).b("tone", gTone).n("L", std::lround(db(gMpkL))).n("R", std::lround(db(gMpkR))).b("pipe", gAudConn).done(); }
  if (c == "encaud") { int id = (int)jnum(o, "out", jnum(o, "enc", 0));   /* Runde 7: vorher „id“ = Nummer der Anfrage → traf nie den Encoder */ std::lock_guard<std::mutex> l(gEaM); auto it = gEa.find(id); if (it == gEa.end()) return JW().b("ok", false).t("error", "kein Encoder-Ton").done();
    if (o.count("adelay")) it->second->delayMs = std::max(0, std::min(20000, (int)jnum(o, "adelay", 0))); float pk = it->second->peak.exchange(0.f); return r.n("adelay", it->second->delayMs.load()).b("conn", it->second->conn).n("dropped", (double)it->second->dropped).n("sent", (double)it->second->sent.load()).n("peakDb", pk > 1e-6f ? std::round(200.0 * std::log10(pk)) / 10.0 : -120.0).done(); }
  if (c == "svcstart" || c == "svcstop" || c == "svcin" || c == "svclist") return svcHandle(c, o);
  if (c == "asrsrc") { if (o.count("src")) gAsrSrc = std::max(-1, std::min(63, (int)jnum(o, "src", -1))); return r.n("src", gAsrSrc.load()).b("conn", gAsrConn).done(); }   // Erkennungs-Ton: -1 Programm, sonst Eingang
  if (c == "pvw") { gPvw = (int)jnum(o, "src", -1); return r.done(); }
  if (c == "cut") { int s = (int)jnum(o, "src", -1); if (jnum(o, "keep", 0) != 0) gPlKeepUntil = qnow() + 1.0; post([=] { tOn = false; gPgm = s; }); return r.done(); }
  if (c == "take") { int tr = (int)jnum(o, "tr", 0); double sec = jnum(o, "sec", 0); if (jnum(o, "keep", 0) != 0) gPlKeepUntil = qnow() + sec + 1.0; post([=] { takeTo(gPvw, tr, sec); }); return r.done(); }
  if (c == "adevs" || c == "ain" || c == "amon") return adHandle(c, o);
  if (c == "asiolist" || c == "asio" || c == "asiopanel") return asioHandle(c, o);
  if (c == "strip" || c == "bus" || c == "mastercfg" || c == "mixstate" || c == "solo" || c == "talk" || c == "spec") return mixHandle(c, o);
  if (c == "jload" || c == "jcfg" || c == "jplay" || c == "jstop" || c == "jfade" || c == "jvol" || c == "jstate") return jinHandle(c, o);
  if (c == "screc" || c == "scplay" || c == "scstate" || c == "scdel") return scHandle(c, o);
  if (c == "ndilist" || c == "ndiin" || c == "ndiout" || c == "ndistate") return ndiHandle(c, o);
  if (c.rfind("k3", 0) == 0) return k3Handle(c, o, reply);   // 3D-Kulisse (k3d.h)
  if (c.rfind("pl", 0) == 0 && (c == "pllist" || c == "plload" || c == "plplay" || c == "plpause" || c == "plcue" || c == "plseek" || c == "plset" || c == "plclose")) return plHandle(c, o, reply);
  if (c == "ovl") {   // Overlay-Ebene 0/1: src (Player, Eingang; -1 = aus), on, sec (Blende)
    int L = (int)jnum(o, "layer", 0); if (L < 0 || L > 1) return JW().b("ok", false).t("error", "layer 0–1").done(); double sec = std::max(0.0, std::min(10.0, jnum(o, "sec", 0.3)));
    { std::lock_guard<std::mutex> l(gOvlM); Ovl& O = gOvl[L]; if (o.count("src")) O.src = (int)jnum(o, "src", SRC_BLACK); if (o.count("top")) O.top = jnum(o, "top", 0) != 0; bool on = o.count("on") ? jnum(o, "on", 1) != 0 : O.src != SRC_BLACK; O.want = on && O.src != SRC_BLACK ? 1.f : 0.f; O.rate = sec > 0 ? (float)(1.0 / sec) : 1000.f; }
    std::string a = "["; { std::lock_guard<std::mutex> l(gOvlM); for (int q = 0; q < 2; q++) { if (q) a += ","; a += JW().n("layer", q).n("src", gOvl[q].src).b("on", gOvl[q].want > 0).b("top", gOvl[q].top).n("a", std::lround(gOvl[q].a * 100) / 100.0).done(); } }
    { std::lock_guard<std::mutex> l(gOvlM); static int lastS[2] = {-9, -9}; if (gOvl[L].src != lastS[L]) { lastS[L] = gOvl[L].src; logf("Overlay %d: Quelle %d%s, Programm darunter %d", L + 1, gOvl[L].src, gOvl[L].top ? " (über der Grafik)" : " (unter der Grafik)", gPgm.load()); } }   /* 0.15.3 (Runde 14): Spur für „Logo deckt schwarz ab“ */
    return r.k("list").raw(a + "]").done(); }
  if (c == "state") return r.n("program", gPgm).n("preview", gPvw).b("trans", tOn).n("plev", (double)gPlEv).done();
  if (c == "monitors") { std::string a = "["; auto M = monitors(); for (size_t i = 0; i < M.size(); i++) { if (i) a += ","; a += JW().n("i", (double)i).t("name", M[i].name).n("x", M[i].r.left).n("y", M[i].r.top).n("w", M[i].r.right - M[i].r.left).n("h", M[i].r.bottom - M[i].r.top).b("primary", M[i].primary).n("hz", M[i].hz).n("pw", M[i].pw).n("ph", M[i].ph).done(); } return r.k("list").raw(a + "]").done(); }
  if (c == "win") { int mon = (int)jnum(o, "mon", 0), which = (int)jnum(o, "which", 0); bool ms = jnum(o, "master", 0) != 0; int id = wantId(o); std::wstring mdev, mname; int mw = 0, mh = 0, mhz = 0;
    if (o.count("w") && o.count("hz")) { auto MM = monitors(); if (mon < 0 || mon >= (int)MM.size()) return JW().b("ok", false).t("error", "Monitor gibt es nicht").done();
      if (MM[mon].primary) return JW().b("ok", false).t("error", "Das ist der Arbeitsmonitor – Flitzi stellt ihn nicht um").done();
      int fw = (int)jnum(o, "w", 1920), fh = (int)jnum(o, "h", 1080), fz = (int)jnum(o, "hz", 50); std::wstring dn = w8(MM[mon].name); mname = dn; mw = fw; mh = fh; mhz = fz;
      if (MM[mon].pw != fw || MM[mon].ph != fh || MM[mon].hz != fz) { DEVMODEW dm = {}; dm.dmSize = sizeof dm; dm.dmPelsWidth = fw; dm.dmPelsHeight = fh; dm.dmDisplayFrequency = fz; dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
        brace("Bildschirmmodus wird umgestellt", 1.0); LONG rc = ChangeDisplaySettingsExW(dn.c_str(), &dm, nullptr, CDS_FULLSCREEN, nullptr);   // CDS_FULLSCREEN: gilt nur, solange die Maschine läuft – Windows stellt danach selbst zurück
        if (rc != DISP_CHANGE_SUCCESSFUL) return JW().b("ok", false).t("error", "Der Monitor kann dieses Format nicht").done();
        logf("Monitor %d auf %dx%d @ %d Hz gestellt", mon + 1, fw, fh, fz); mdev = dn; Sleep(300); } } { auto MM = monitors(); if (mon >= 0 && mon < (int)MM.size()) logf("Monitor-Ausgang %d: %s, Fenster %dx%d, Grafikkarte %dx%d @ %d Hz", mon + 1, MM[mon].name.c_str(), (int)(MM[mon].r.right - MM[mon].r.left), (int)(MM[mon].r.bottom - MM[mon].r.top), MM[mon].pw, MM[mon].ph, MM[mon].hz); }
    /* 2.8.5 (Fable N2): Das Fenster wird in der Takt-Schleife angelegt und die Antwort wartet darauf – sie sagt jetzt ehrlich, ob es geklappt hat.
       Vorher kam „ok“ sofort; viele Aufträge hintereinander stauten sich in der Schleife (im Test über 1000 Fenster in einem Durchlauf → Absturz). */
    struct WinJ { std::mutex m; std::condition_variable cv; bool done = false, ok = false; std::string err; }; auto WJ = std::make_shared<WinJ>(); bool posted = false;
    std::string werr; if (!onLoop([&, id, mon, which, ms] { Win* W = new Win(); W->id = id; W->monitor = mon; W->which = which; W->modeDev = mdev; W->mName = mname; W->mW = mw; W->mH = mh; W->mHz = mhz; int slot = 0; for (bool f = true; f; ) { f = false; for (auto& kv : gWins) if (kv.second->slot == slot) { slot++; f = true; } } W->slot = slot;
      /* 2.8.5 (Fable R10-2): Ein Monitor = ein Ausgang, auch in der Maschine. Lag dort schon ein Fenster (oder trägt eines dieselbe Nummer), wird es zuerst
         geschlossen. Sonst liegen zwei Fenster übereinander: „Nichts (schwarz)“ schaltet dann nur eines, das andere zeigt weiter sein Bild. */
      for (auto it = gWins.begin(); it != gWins.end();) { Win* X = it->second; if (X->monitor == mon || it->first == id) { logf("Monitor %d hatte schon Ausgang %d – ersetzt durch Ausgang %d", mon + 1, X->id, id); if (W->modeDev.empty()) W->modeDev = X->modeDev; X->modeDev.clear(); it = gWins.erase(it); winDrop(X); } else ++it; }
      (void)ms; W->master = false;   /* 2.8.1 (Cihan 23.12.): Monitore geben nie den Takt vor – nur SDI/Referenz, sonst die Uhr der Maschine */ if (slot >= 16) { werr = "Zu viele Monitor-Ausgänge (höchstens 16)"; delete W; return; }
      /* 2.8.6 (Fable R11-1): Fenster und Swapchain legt der Fenster-Faden an; die Schleife trägt den Ausgang nur ein und läuft weiter */
      gWins[id] = W; WtJob j; j.kind = 1; j.W = W; j.done = [WJ](bool ok, const std::string& e) { std::lock_guard<std::mutex> l(WJ->m); WJ->ok = ok; WJ->err = e; WJ->done = true; WJ->cv.notify_all(); }; wtPost(std::move(j)); posted = true; })) return JW().b("ok", false).t("error", "Maschine wird beendet").done();
    if (!werr.empty()) return JW().b("ok", false).t("error", werr).done();
    if (posted) { std::unique_lock<std::mutex> l(WJ->m); if (!WJ->cv.wait_for(l, std::chrono::seconds(15), [&] { return WJ->done; })) return JW().b("ok", false).t("error", "Ausgabe-Fenster: keine Antwort vom Fenster-Faden").done();
      if (!WJ->ok) return JW().b("ok", false).t("error", WJ->err.empty() ? "Ausgabe-Fenster ging nicht" : WJ->err).done(); }
    return r.n("win", id).done(); }
  if (c == "outlat") { if (o.count("lat")) { int v = (int)jnum(o, "lat", 3); gOutLat = std::max(1, std::min(8, v)); logf("In-to-Out-Latenz SDI: %d Bilder", (int)gOutLat); } return r.n("lat", gOutLat).done(); }
  if (c == "view") return viewCmd(o);
  if (c == "mv") return mvCmd(o);
  if (c == "mv2") return mv2Cmd(o);
  if (c == "pvset") return pvSet(o);
  if (c == "pv") return pvGet(o);
  if (c == "dlident") { int sec = std::max(3, std::min(60, (int)jnum(o, "sec", 15))); return r.k("list").raw(dlIdent(sec)).done(); }
  if (c == "dlouts") { std::string a = "["; bool f = true; for (size_t i = 0; i < gIn.size(); i++) { IDeckLinkOutput* o = nullptr; if (gIn[i]->dl->QueryInterface(IID_IDeckLinkOutput, (void**)&o) == S_OK && o) { o->Release(); if (!f) a += ","; f = false; const bool bo = dlUsedOut((int)i); a += JW().n("i", (double)i).t("name", gIn[i]->name).b("busyIn", gIn[i]->open).b("busyOut", bo).b("can", !bo && !gIn[i]->open).done(); }   /* R11-5: busyOut/can – schon laufende Ausgänge nicht noch einmal anbieten */ } return r.k("list").raw(a + "]").done(); }
  if (c == "dlout") { int dv = (int)jnum(o, "dev", -1), sr = (int)jnum(o, "src", 0); sr = sr == SRC_BLACK || (sr > SRC_VIEW0 && sr <= SRC_VIEW0 + 12) ? sr : std::max(0, std::min(4, sr)); bool ms = jnum(o, "master", 0) != 0; int id = wantId(o); std::string e; std::mutex mm; std::condition_variable cv; bool d = false; if (gDlN > 0) brace("SDI-Ausgang wird angelegt");
    (void)d; if (!onLoop([&] { bool ms2 = ms || (gWantKind == 1 && gWantDev == dv && !dlMaster()); DlOut* O = new DlOut(); O->id = id; O->dev = dv; O->master = ms2; O->src = sr == 1 ? 0 : sr; e = dlOpen(O); if (e.empty()) { if (ms2) { for (auto& kv : gDl) kv.second->master = false; for (auto& kv : gWins) kv.second->master = false; gWantKind = 1; gWantDev = dv; /* Meldung kommt einmal aus der Takt-Schleife („Taktgeber … wieder da“) */ } gDl[id] = O; } else delete O; })) return JW().b("ok", false).t("error", "Maschine wird beendet").done(); if (!e.empty()) return JW().b("ok", false).t("error", e).done(); return r.n("win", id).done(); }
  if (c == "dlclose") { int id = (int)jnum(o, "out", jnum(o, "id", 0)); brace("SDI-Ausgang wird freigegeben"); post([=] { auto it = gDl.find(id); if (it != gDl.end()) { DlOut* O = it->second; gDl.erase(it); dlCloseAsync(O); } }); return r.done(); }
  if (c == "map") {   // Feed-Mapping: win (Fenster/SDI) oder ndi (NDI-Sender); x, y, w, h (Anteile der Leinwand), mode 0 einpassen / 1 füllen / 2 1:1
    Crop C; C.x = (float)jnum(o, "x", 0); C.y = (float)jnum(o, "y", 0); C.w = (float)jnum(o, "w", 1); C.h = (float)jnum(o, "h", 1); C.mode = std::max(0, std::min(2, (int)jnum(o, "mode", 0)));
    if (C.w <= 0 || C.h <= 0 || C.x < 0 || C.y < 0 || C.x + C.w > 1.0001f || C.y + C.h > 1.0001f) return JW().b("ok", false).t("error", "Ausschnitt liegt nicht auf der Leinwand").done();
    int win = (int)jnum(o, "win", -1), nd = (int)jnum(o, "ndi", -1);
    post([=] { if (win >= 0) { auto a = gWins.find(win); if (a != gWins.end()) a->second->crop = C; auto b = gDl.find(win); if (b != gDl.end()) b->second->crop = C; }
      if (nd >= 0) { std::lock_guard<std::mutex> l(gNdiOutM); auto n = gNdiOut.find(nd); if (n != gNdiOut.end()) n->second->crop = C; } });
    return r.done(); }
  if (c == "outs") { std::string a; int wk = 0, wd = -1; { std::lock_guard<std::mutex> l(gSnapM); a = gSnap.outs; wk = gSnap.wk; wd = gSnap.wd; }   /* 2.8.5 (Fable N2): Momentaufnahme der Takt-Schleife – antwortet auch bei einem Hänger */
    return r.n("wantKind", wk).n("wantDev", wd).b("notbetrieb", gNot).k("list").raw(a).done(); }
  if (c == "winclose") { int id = (int)jnum(o, "out", jnum(o, "id", 0)); brace("Monitor-Ausgang wird entfernt"); post([=] { auto it = gWins.find(id); if (it != gWins.end()) it->second->dead = true; }); return r.done(); }
  if (c == "enc") {   // Encoder-Ausgang anlegen → Antwort: Pipe-Name, aus der ffmpeg das Bild liest (UYVY, Projektformat)
    int sr0 = (int)jnum(o, "src", 0), sr = (sr0 >= 100 && sr0 < 200) || (sr0 > SRC_VIEW0 && sr0 <= SRC_VIEW0 + 12) ? sr0 : std::max(0, std::min(4, sr0)); int id = wantId(o); std::wstring nm = gPipeName + L"-enc" + std::to_wstring(id); std::mutex mm; std::condition_variable cv; bool d = false;
    bool w10 = jnum(o, "bits", 8) == 10; bool v10 = false;
    (void)d; if (!onLoop([&] { EncOut* E = new EncOut(); E->id = id; E->src = sr == 1 ? 0 : sr; E->pipe = nm; E->want10 = w10; encOpen(E); v10 = E->v210; E->th = std::thread(encWriter, E); gEnc[id] = E; })) return JW().b("ok", false).t("error", "Maschine wird beendet").done();
    bool aud = jnum(o, "aud", 0) != 0; if (aud) eaOpen(id, nm, (int)jnum(o, "adelay", 0));
    return r.n("win", id).t("pipe", narrow(nm.c_str())).t("apipe", aud ? narrow((nm + L"-a").c_str()) : std::string()).n("w", gW).n("h", gH).n("fps", (double)gFpsN / gFpsD).b("inter", gInter).b("v210", v10).n("bits", v10 ? 10 : 8).done(); }
  if (c == "encclose") { int id = (int)jnum(o, "out", jnum(o, "id", 0)); eaClose(id);   // Takt-Faden gibt nur die GPU-Teile frei; auf den Schreib-Faden wartet ein eigener Faden (ein hängendes ffmpeg hält nie das Bild an)
    post([=] { auto it = gEnc.find(id); if (it == gEnc.end()) return; EncOut* E = it->second; gEnc.erase(it); E->run = false; E->cv.notify_all(); encFreeGpu(E);
      std::thread([E] { { HANDLE h = CreateFileW(E->pipe.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); } if (E->th.joinable()) E->th.join();
        { std::lock_guard<std::mutex> l(E->m); for (auto* b : E->pool) delete b; for (auto* b : E->q) delete b; E->pool.clear(); E->q.clear(); } delete E; }).detach(); }); return r.done(); }
  if (c == "dlymode") { if (o.count("mode")) { gDlyMode = std::max(0, std::min(2, (int)jnum(o, "mode", 0))); gDlyGen++; }   // 0 automatisch, 1 Grafikspeicher, 2 Arbeitsspeicher
    int64_t vu = 0, vb = 0; if (gAd3) { DXGI_QUERY_VIDEO_MEMORY_INFO vi = {}; if (SUCCEEDED(gAd3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vi))) { vu = (int64_t)vi.CurrentUsage; vb = (int64_t)vi.Budget; } }
    MEMORYSTATUSEX ms = {}; ms.dwLength = sizeof ms; GlobalMemoryStatusEx(&ms);
    return r.n("mode", gDlyMode).n("vramMB", (double)(gDlyV >> 20)).n("ramMB", (double)(gDlyR >> 20)).n("gpuUsedMB", (double)(vu >> 20)).n("gpuBudgetMB", (double)(vb >> 20)).n("ramFreeMB", (double)(ms.ullAvailPhys >> 20)).n("maxMs", dlyMaxFrames() * 1000.0 * gFpsD / gFpsN).done(); }
  if (c == "lut") { int i = (int)jnum(o, "i", -2); int slot = i == -1 ? LUT_PGM : i; if (slot < 0 || slot >= LUT_N) return JW().b("ok", false).t("error", "LUT geht nur für Eingang 1–12 und das Programm").done();
    std::string f = jstr(o, "file"); float mix = (float)std::max(0.0, std::min(1.0, jnum(o, "mix", 1)));
    std::lock_guard<std::mutex> lq(gLutReqM);
    if (f.empty()) { gLutReq[slot].clear(); post([slot] { lutSwap(slot, Lut()); }); return r.done(); }
    if (f == gLutReq[slot]) { post([slot, mix] { gLut[slot].mix = mix; }); return r.n("size", gLut[slot].n).done(); }   // nur Stärke
    Lut N; N.mix = mix; std::string e = lutPrep(f, N); if (!e.empty()) { post([slot, e] { gLut[slot].err = e; }); return JW().b("ok", false).t("error", e).done(); }
    gLutReq[slot] = f; int n = N.n; post([slot, N] { lutSwap(slot, N); }); return r.n("size", n).done(); }
  if (c == "luts") { std::string a = "["; for (int k = 0; k < LUT_N; k++) { const Lut& L = gLut[k]; if (!L.on && L.err.empty()) continue; if (a.size() > 1) a += ","; a += JW().n("i", k == LUT_PGM ? -1 : k).t("file", L.file).n("size", L.n).n("mix", L.mix).t("error", L.err).done(); } return r.k("list").raw(a + "]").done(); }
  if (c == "indelay") { int i = (int)jnum(o, "i", -1); double ms = jnum(o, "ms", 0), per = 1000.0 * gFpsD / gFpsN; int fr = std::max(0, std::min(dlyMaxFrames(), (int)std::lround(ms / per)));
    if (i < 0 || i >= (int)gIn.size() || i > 15) return JW().b("ok", false).t("error", "Eingang gibt es nicht").done(); gIn[i]->delay = fr; return r.n("frames", fr).n("ms", fr * per).n("max", dlyMaxFrames() * per).done(); }
  if (c == "src") { int id = (int)jnum(o, "out", jnum(o, "id", 0)), sr0 = (int)jnum(o, "src", 0), sr = sr0 == SRC_BLACK || (sr0 >= 100 && sr0 < 200) || (sr0 > SRC_VIEW0 && sr0 <= SRC_VIEW0 + 12) ? sr0 : std::max(0, std::min(4, sr0)); logf("Ausgang %d zeigt jetzt Quelle %d", id, sr); post([=] { if (gWins.count(id)) gWins[id]->which = sr; if (gDl.count(id)) gDl[id]->src = sr == 1 ? 0 : sr; if (gEnc.count(id)) gEnc[id]->src = sr == 1 ? 0 : sr == SRC_BLACK ? 0 : sr; }); return r.done(); }
  if (c == "gfx") {   // Grafik-Ebene an/aus, Deckkraft; Antwort: Name der Grafik-Pipe
    if (o.count("on")) gG.on = jnum(o, "on", 0) != 0; if (o.count("alpha")) gG.alpha = (float)std::max(0.0, std::min(1.0, jnum(o, "alpha", 1)));
    if (o.count("clear")) { gfxWrite(0, 0, 0, 0, gW, gH, nullptr, true); gGG.on = false; std::lock_guard<std::mutex> l(gGG.m); gGG.latest = gGG.drawn = -1; }
    if ((o.count("on") && !jnum(o, "on", 0)) || o.count("clear")) { gGG2.on = false; { std::lock_guard<std::mutex> l(gGG2.m); gGG2.latest = -1; } gPG.has = false; gPG.drawn = -1; }   // Vorschau-Grafik mit der Grafik-Ebene zurücksetzen
    if (o.count("gpu") && !jnum(o, "gpu", 1)) gGG.on = false;
    return r.b("on", gG.on).n("alpha", gG.alpha).t("pipe", narrow(gGfxPipe.c_str())).n("frames", (double)gG.frames).b("has", gG.has).t("mode", gGG.on ? "gpu" : "cpu").n("gpuFrames", (double)gGG.frames).n("gpuFails", (double)gGG.fails).n("copyMs", std::lround(gGG.copyMs * 100) / 100.0).t("gpuError", gGG.err).done(); }
  if (c == "gfxtex") return ggFrame(jnum(o, "hd", 0), (int)jnum(o, "x", 0), (int)jnum(o, "y", 0), (int)jnum(o, "cw", 0), (int)jnum(o, "ch", 0), (DWORD)jnum(o, "pid", 0), (int)jnum(o, "layer", 0));   /* layer 1 = Vorschau-Grafik für den Multiview */   // GPU-Weg: Chromium-Textur übernehmen
  if (c == "delay") {   // Verzögerung je Ausgang in ms → ganze Bilder (Bildtakt des Projekts)
    int id = (int)jnum(o, "out", jnum(o, "id", 0)); double ms = jnum(o, "ms", 0); double per = 1000.0 * gFpsD / gFpsN; int fr = (int)std::lround(std::max(0.0, ms) / per); if (fr > dlyMaxFrames()) fr = dlyMaxFrames();
    post([=] { if (gWins.count(id)) gWins[id]->delay = fr; if (gDl.count(id)) gDl[id]->delay = fr; if (gEnc.count(id)) gEnc[id]->delay = fr; });
    return r.n("frames", fr).n("ms", fr * per).n("max", dlyMaxFrames() * per).done(); }
  if (c == "master") {   /* Taktgeber wählen: nur ein SDI-Ausgang (id) oder id 0 = Uhr der Maschine. Monitore nie (2.8.1). */
    int id = (int)jnum(o, "out", jnum(o, "id", 0)); std::string e; std::mutex mm; std::condition_variable cv; bool d = false;
    (void)d; if (!onLoop([&] { if (id && gWins.count(id)) e = "Sync geht nur über einen SDI-Ausgang (oder Referenz) – dieser Ausgang kann keinen Takt vorgeben";
      else if (id && !gDl.count(id)) e = "Ausgang gibt es nicht";
      else { gWantKind = 0; gWantDev = -1; for (auto& kv : gWins) kv.second->master = false; for (auto& kv : gDl) { kv.second->master = kv.first == id; if (kv.first == id) { gWantKind = 1; gWantDev = kv.second->dev; } }
        gClkReset = true; logf("Taktgeber: %s", id ? ("SDI " + std::to_string(gWantDev + 1)).c_str() : "Uhr der Maschine"); } })) return JW().b("ok", false).t("error", "Maschine wird beendet").done();
    if (!e.empty()) return JW().b("ok", false).t("error", e).done(); return r.done(); }
  if (c == "format") { int w = (int)jnum(o, "w", 1920), h = (int)jnum(o, "h", 1080), f = (int)jnum(o, "fps", 50), dd = (int)jnum(o, "den", 1); bool in = jnum(o, "inter", 0) != 0; int bits = o.count("bits") ? (jnum(o, "bits", 8) == 16 ? 16 : jnum(o, "bits", 8) == 10 ? 10 : 8) : gBits;
    { bool chg = (w != gW || h != gH || f != gFpsN || dd != gFpsD || in != gInter || bits != gBits); if (chg && gDlN > 0) brace("Format wird umgestellt"); }
    post([=] { bool bch = bits != gBits; bool ch = (w != gW || h != gH || f != gFpsN || dd != gFpsD || in != gInter || bch); if (ch) flushGpu(); gW = w; gH = h; gFpsN = f; gFpsD = dd; gInter = in;
      if (bch) { gBits = bits; gMixFmt = bits == 16 ? DXGI_FORMAT_R16G16B16A16_FLOAT : bits == 10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM; gDlyGen++; logf("Verarbeitung jetzt %s", bits == 16 ? "16 Bit Gleitkomma" : bits == 10 ? "10 Bit" : "8 Bit");
        for (auto& kv : gWins) { Win* W = kv.second; doutFree(W->dly); if (W->dead || !W->ready.load()) continue; W->ready = false; WtJob j; j.kind = 3; j.W = W; j.need = fenceVal; wtPost(std::move(j)); }   /* R11-1: Puffer tauscht der Fenster-Faden */
        for (auto& kv : gEnc) doutFree(kv.second->dly);
        for (In* I : gIn) { if (!I->open || !I->in) continue; I->pf = bits >= 10 ? bmdFormat10BitYUV : bmdFormat8BitYUV; I->in->PauseStreams(); if (I->in->EnableVideoInput(I->cur, I->pf, bmdVideoInputEnableFormatDetection) != S_OK) logf("Eingang %d: %d Bit nicht möglich", I->idx, bits); I->in->FlushStreams(); I->in->StartStreams(); } }
      if (ch) for (auto& kv : gEnc) { encFreeGpu(kv.second); encOpen(kv.second); }
      if (ch) for (auto& kv : gDl) { DlOut* O = kv.second; bool ms = O->master; int dv = O->dev; dlClose(O); O->master = ms; O->dev = dv; O->next = 0; std::string e = dlOpen(O); if (!e.empty()) { logf("SDI-Ausgang %d: %s", O->id, e.c_str()); O->dead = true; } } mkTex(pgm, w, h, SRV_PGM, RTV_PGM, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); mkTex(pvw, w, h, SRV_PVW, RTV_PVW, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); }); return r.done(); }
  if (c == "stats") { { PROCESS_MEMORY_COUNTERS pm = {}; if (GetProcessMemoryInfo(GetCurrentProcess(), &pm, sizeof pm)) r.n("memMB", std::round(pm.WorkingSetSize / 1048576.0)); } std::lock_guard<std::mutex> l(gSM); r.t("queuePrio", gQueuePrio).n("fps", gS.fps).n("target", (double)gFpsN / gFpsD).n("cpuMs", gS.cpuMs).n("cpuMsMax", gS.cpuMsMax).n("gpuMs", gS.gpuMs).n("gpuMsMax", gS.gpuMsMax)
      .n("cpuProc", gS.cpuProc).n("cpuSys", gS.cpuSys).n("frames", (double)gS.frames).n("late", (double)gS.late).n("dropped", (double)gS.glitches).t("clock", gS.clock).t("gpu", gGpuName).n("w", gW).n("h", gH).n("windows", (double)gSnapWins()).n("modeFix", (double)gModeFixN.load()).n("winRe", (double)(gWinReN.load() + gWinFrontN.load())).n("winNew", (double)gWinReN.load()).n("stallBlk", (double)gStallBlk.load()).n("tickSkip", (double)gTickSkip.load()).n("audOnDemand", (double)gAudOnDemand.load()).n("audRep", (double)gAudRep.load()).n("audWait", (double)gAudWait.load()).n("aJump", (double)gAJump.load()).n("notLastAgo", gNotLastAt.load() > 0 ? qnow() - gNotLastAt.load() : -1).n("notLastMs", gNotLastMs.load()).n("notLastBlk", (double)gNotLastBlk.load()).n("winFront", (double)gWinFrontN.load()).b("notLong", gNotLong).n("bufMB", (double)(poolBytes() >> 20)).b("notbetrieb", gNot).n("notCount", (double)gNotN).n("sdiUnder", (double)gSdiUnderT).n("feedGapMs", gFeedGapNow.exchange(0) / 1000.0).n("feedGapMaxMs", gFeedGapMax.load() / 1000.0).n("schedMs", gSchedNow.exchange(0) / 1000.0).n("schedMaxMs", gSchedMax.load() / 1000.0).n("sdiRep", (double)gSdiRepT).n("monSkip", (double)gMonSkipT).n("sdiLate", (double)gSdiLateT).n("braceN", (double)gBraceN).n("ainReseat", (double)gAinReseat.load()).n("ainTarget", gAinTarget.load()).n("ainFill", (double)gAinFill).n("ainTrim", (double)gAinTrim).n("pvEnc", (double)gPvEnc).n("pvDrop", (double)gPvDrop).n("pvEncMs", gPvEncUs / 1000.0).n("pvBlockMs", gPvBlockNow.exchange(0) / 1000.0).n("pvBlockMaxMs", gPvBlockMax.load() / 1000.0).n("pvBlockN", (double)gPvBlockN.load()).n("pvPipeDrop", (double)gPvPipeDrop.load()).b("pvPipe", gPvPipeConn).k("pv").raw(pvStatJson()).n("beatMs", std::lround((qnow() - gBeat) * 1000)).b("freerun", gS.free).n("ref", gS.ref).b("inter", gInter).n("bits", gBits); sysJson(r); return r.done(); }
  if (c == "thumb" || c == "probe") { int which = (int)jnum(o, "which", -1), w = (int)jnum(o, "w", 320), h = (int)jnum(o, "h", 180); auto it = o.find("pts"); std::vector<double> pts = it != o.end() ? it->second.a : std::vector<double>();
    w = std::max(16, std::min(1920, w)); h = std::max(9, std::min(1080, h)); bool probe = c == "probe";
    post([=] { if (gRb.pending) { reply(JW().b("ok", false).t("error", "beschäftigt").done()); return; } gRb.pending = true; gRb.fv = 0; gRb.which = which; gRb.w = w; gRb.h = h;
      gRb.done = [=](const uint8_t* p, int W, int H, UINT pitch) { JW q; q.b("ok", true).n("w", W).n("h", H);
        if (probe) { std::string a = "["; for (size_t k = 0; k + 1 < pts.size(); k += 2) { int x = std::min(W - 1, (int)(pts[k] * W)), y = std::min(H - 1, (int)(pts[k + 1] * H)); const uint8_t* px = p + (size_t)y * pitch + (size_t)x * 4; if (k) a += ","; a += "[" + jn(px[0]) + "," + jn(px[1]) + "," + jn(px[2]) + "]"; } q.k("px").raw(a + "]"); }
        else { auto rgba = std::make_shared<std::vector<uint8_t>>((size_t)W * H * 4); for (int y = 0; y < H; y++) memcpy(&(*rgba)[(size_t)y * W * 4], p + (size_t)y * pitch, (size_t)W * 4);
          std::thread([rgba, W, H, reply] { std::string s; b64(rgba->data(), rgba->size(), s); reply(JW().b("ok", true).n("w", W).n("h", H).t("rgba", s).done()); }).detach(); return; }   // Umrechnen/Senden nicht im Takt (großes Bild = viele ms)
        reply(q.done()); }; });
    return ""; }  // Antwort kommt später
  if (c == "detach") { logf("„detach“ wird nicht mehr unterstützt: Beenden der App = alles aus (Entscheidung 22.12.)"); return r.done(); }
  if (c == "parent") { DWORD pid = (DWORD)jnum(o, "pid", 0); if (pid) { gDetached = false; post([pid] { if (gGG.parent) { CloseHandle(gGG.parent); gGG.parent = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid); } }); gParentPid = pid; logf("App verbunden (pid %lu) – Maschine gehört wieder zur App", (unsigned long)pid); } return r.done(); }
  if (c == "quit") { logf("App beendet – Maschine geht aus"); svcStopStrWait(12000); svcStopAll(); scStopAll(); k3Shutdown(); gRun = false; std::thread([] { Sleep(15000); logf("Beenden dauert zu lange – harter Ausstieg"); logDrain(); TerminateProcess(GetCurrentProcess(), 0); }).detach(); return r.done(); }
  if (c == "crash") { logf("Absturztest auf Wunsch"); std::thread([] { Sleep(200); logDrain(); TerminateProcess(GetCurrentProcess(), 99); }).detach(); return r.done(); }
  return JW().b("ok", false).t("error", "unbekannt: " + c).done();
}
/* Grafik-Pipe: Kopf 32 Byte = "FZG1", x, y, w, h, W, H, Schalter (1 = alles leeren), danach w*h*4 Byte BGRA */
static bool readAll(HANDLE p, OVERLAPPED& ov, uint8_t* d, size_t n) {
  while (n) { DWORD rd = 0; ResetEvent(ov.hEvent); BOOL ok = ReadFile(p, d, (DWORD)std::min<size_t>(n, 1 << 24), &rd, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) { while (gRun && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} if (!gRun) return false; ok = GetOverlappedResult(p, &ov, &rd, FALSE); }
    if (!ok || rd == 0) return false; d += rd; n -= rd; } return true; }
static void audPipe(std::wstring name) {   // Programm-Ton der Maschine als f32le Stereo 48 kHz (für Streams/Aufnahme über den Ton-Bus der App)
  while (gRun) {
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 12, 0, nullptr);   // DUPLEX: siehe Grafik-Pipe
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    if (!ConnectNamedPipe(p, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
    { std::lock_guard<std::mutex> l(gAudM); gAudQ.clear(); } gAudConn = true; logf("Ton-Pipe verbunden");
    while (gRun) { std::vector<float> b; { std::unique_lock<std::mutex> l(gAudM); gAudCv.wait_for(l, std::chrono::milliseconds(200), [] { return !gAudQ.empty() || !gRun; }); if (gAudQ.empty()) continue; b = std::move(gAudQ.front()); gAudQ.pop_front(); }
      DWORD wr = 0; if (!WriteFile(p, b.data(), (DWORD)(b.size() * 4), &wr, nullptr)) break; }
    gAudConn = false; logf("Ton-Pipe getrennt"); DisconnectNamedPipe(p); CloseHandle(p);
  }
}
static void asrPipe(std::wstring name) {   // Ton für die Spracherkennung (f32le Stereo 48 kHz), Quelle per Befehl „asrsrc“
  while (gRun) {
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 12, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    if (!ConnectNamedPipe(p, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
    { std::lock_guard<std::mutex> l(gAsrM); gAsrQ.clear(); } gAsrConn = true; logf("Erkennungs-Ton verbunden (Quelle %d)", gAsrSrc.load());
    while (gRun) { std::vector<float> b; { std::unique_lock<std::mutex> l(gAsrM); gAsrCv.wait_for(l, std::chrono::milliseconds(200), [] { return !gAsrQ.empty() || !gRun; }); if (gAsrQ.empty()) continue; b = std::move(gAsrQ.front()); gAsrQ.pop_front(); }
      DWORD wr = 0; if (!WriteFile(p, b.data(), (DWORD)(b.size() * 4), &wr, nullptr)) break; }
    gAsrConn = false; logf("Erkennungs-Ton getrennt"); DisconnectNamedPipe(p); CloseHandle(p);
  }
}
static void gfxPipe(std::wstring name) {
  std::vector<uint8_t> buf;
  while (gRun) {
    // DUPLEX statt nur Eingang: Node/libuv (net.connect) öffnet Pipes zum Lesen und Schreiben – bei einer reinen Eingangs-Pipe bekommt es nur Schreibrechte und schließt sofort wieder (Fehler 18.12.: „verbunden … getrennt“ nach 5 ms)
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 24, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    OVERLAPPED ov = {}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); ConnectNamedPipe(p, &ov);
    if (GetLastError() == ERROR_IO_PENDING) { while (gRun && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} } if (!gRun) { CloseHandle(ov.hEvent); CloseHandle(p); break; }
    logf("Grafik-Pipe verbunden");
    while (gRun) { int32_t hd[8]; if (!readAll(p, ov, (uint8_t*)hd, sizeof hd)) break; if (memcmp(hd, "FZG1", 4) != 0) { logf("Grafik-Pipe: falscher Kopf"); break; }
      int x = hd[1], y = hd[2], w = hd[3], h = hd[4], W = hd[5], H = hd[6], fl = hd[7]; if (W <= 0 || H <= 0 || W > 7680 || H > 4320 || w < 0 || h < 0 || w > W || h > H) { logf("Grafik-Pipe: Größe falsch"); break; }
      size_t n = (size_t)w * h * 4; if (buf.size() < n) buf.resize(n); if (n && !readAll(p, ov, buf.data(), n)) break; gfxWrite(x, y, w, h, W, H, n ? buf.data() : nullptr, (fl & 1) != 0); }
    logf("Grafik-Pipe getrennt"); CancelIo(p); DisconnectNamedPipe(p); CloseHandle(ov.hEvent); CloseHandle(p);
  }
}
/* Eigener Steuerkanal für den Grafik-Prozess (Architektur B): Grafik-Bilder blockieren nie die Befehle der Bedienung.
   Nur Grafik-Befehle sind hier erlaubt. */
static void gfxCtlServer(std::wstring name) {
  while (gRun) {
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    if (!ConnectNamedPipe(p, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
    logf("Grafik-Steuerkanal verbunden"); std::string buf; char tmp[8192];
    while (gRun) { DWORD rd = 0; if (!ReadFile(p, tmp, sizeof tmp, &rd, nullptr) || rd == 0) break; buf.append(tmp, rd); size_t nl;
      while ((nl = buf.find('\n')) != std::string::npos) { std::string line = buf.substr(0, nl); buf.erase(0, nl + 1); JObj o; if (!jparse(line, o)) continue; std::string c = jstr(o, "c"); double id = jnum(o, "id", 0);
        std::string res = (c == "gfxtex" || c == "gfx" || c == "hello") ? handle(o, nullptr) : JW().b("ok", false).t("error", "nur Grafik").done();
        if (res.size() > 1 && res[0] == '{') res = "{\"id\":" + jn(id) + "," + res.substr(1); res += "\n"; DWORD wr = 0; if (!WriteFile(p, res.data(), (DWORD)res.size(), &wr, nullptr)) break; } }
    logf("Grafik-Steuerkanal getrennt"); DisconnectNamedPipe(p); CloseHandle(p); } }
static void pipeServer(std::wstring name) {
  while (gRun) {
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 16, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    OVERLAPPED ov = {}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); ConnectNamedPipe(p, &ov);
    if (GetLastError() == ERROR_IO_PENDING) { while (gRun && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} } if (!gRun) { CloseHandle(ov.hEvent); CloseHandle(p); break; }
    logf("Steuerkanal verbunden"); std::mutex wm; auto send = [&](const std::string& s) { std::lock_guard<std::mutex> l(wm); std::string t = s + "\n"; OVERLAPPED o2 = {}; o2.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); DWORD wr = 0;
      if (!WriteFile(p, t.data(), (DWORD)t.size(), &wr, &o2) && GetLastError() == ERROR_IO_PENDING) GetOverlappedResult(p, &o2, &wr, TRUE); CloseHandle(o2.hEvent); };
    std::string buf; char tmp[65536];
    while (gRun) { DWORD rd = 0; ResetEvent(ov.hEvent); BOOL ok = ReadFile(p, tmp, sizeof tmp, &rd, &ov);
      if (!ok && GetLastError() == ERROR_IO_PENDING) { while (gRun && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} if (!gRun) break; ok = GetOverlappedResult(p, &ov, &rd, FALSE); }
      if (!ok || rd == 0) break; buf.append(tmp, rd); size_t nl;
      while ((nl = buf.find('\n')) != std::string::npos) { std::string line = buf.substr(0, nl); buf.erase(0, nl + 1); JObj o; if (!jparse(line, o)) continue; double id = jnum(o, "id", 0);
        auto reply = [=, &send](std::string body) { if (body.size() > 1 && body[0] == '{') body = "{\"id\":" + jn(id) + "," + body.substr(1); send(body); };
        std::string res = handle(o, reply); if (!res.empty()) reply(res); } }
    logf("Steuerkanal getrennt"); CancelIo(p); DisconnectNamedPipe(p); CloseHandle(ov.hEvent); CloseHandle(p);
  }
}

/* ---------- Selbsttest (Build): Balken aufs Programm, Pixel prüfen ---------- */
static int selfTest() {
  gPgm = SRC_BARS; std::atomic<int> res{-1};
  std::thread t([&] { Sleep(600); std::mutex m; std::condition_variable cv; std::string out; bool d = false; JObj o; jparse("{\"c\":\"probe\",\"pts\":[0.03,0.3,0.74,0.3,0.88,0.3]}", o);
    std::string imm = handle(o, [&](std::string s) { std::lock_guard<std::mutex> l(m); out = s; d = true; cv.notify_one(); }); (void)imm;
    std::unique_lock<std::mutex> l(m); while (!cv.wait_for(l, std::chrono::seconds(10), [&] { return d; })) logf("Steuerkanal wartet auf die Takt-Schleife …") /* 2.8.3 (Fable B6): nie vor dem Ende zurückkehren – der Auftrag nutzt Werte auf diesem Stapel */; printf("Prüfpunkte: %s\n", out.c_str()); l.unlock();
    JObj st; jparse("{\"c\":\"stats\"}", st); Sleep(1200); printf("Messwerte: %s\n", handle(st, nullptr).c_str());
    bool ok = out.find("[191,191,191],[191,0,0],[0,0,191]") != std::string::npos;
    // Grafik-Ebene: halb deckendes Weiß (vormultipliziert 128,128,128,128) links oben → Grau 191 wird ~223
    { std::vector<uint8_t> px((size_t)gW / 10 * (gH / 2) * 4, 128); gG.on = true; gfxWrite(0, 0, gW / 10, gH / 2, gW, gH, px.data(), false); Sleep(400); d = false; out.clear();
      handle(o, [&](std::string s) { std::lock_guard<std::mutex> l(m); out = s; d = true; cv.notify_one(); }); std::unique_lock<std::mutex> l2(m); cv.wait_for(l2, std::chrono::seconds(10), [&] { return d; });
      printf("Grafik-Ebene: %s\n", out.c_str()); size_t q = out.find("[["); int v = q != std::string::npos ? atoi(out.c_str() + q + 2) : 0; bool g = v >= 219 && v <= 228 && out.find("[191,0,0]") != std::string::npos; if (!g) printf("Grafik-Ebene FEHLER (%d)\n", v); ok = ok && g; }
    res = ok ? 0 : 1; gRun = false; });
  renderLoop(); t.join(); return res;
}

/* Absturz-Protokoll: Stelle und Aufrufkette mit Funktionsnamen (wenn die PDB daneben liegt), damit ein Fehler im Betrieb nachvollziehbar ist */
#include <dbghelp.h>
#include <csignal>
#pragma comment(lib, "dbghelp.lib")
static LONG WINAPI crashLog(EXCEPTION_POINTERS* ep) {
  HANDLE pr = GetCurrentProcess(); SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES); SymInitialize(pr, nullptr, TRUE);
  auto one = [&](DWORD64 a, int i) { char buf[sizeof(SYMBOL_INFO) + 256] = {}; SYMBOL_INFO* si = (SYMBOL_INFO*)buf; si->SizeOfStruct = sizeof(SYMBOL_INFO); si->MaxNameLen = 255; DWORD64 d = 0;
    IMAGEHLP_LINE64 ln = {}; ln.SizeOfStruct = sizeof ln; DWORD dl = 0; HMODULE m = nullptr; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &m);
    wchar_t mn[MAX_PATH] = L"?"; if (m) GetModuleFileNameW(m, mn, MAX_PATH); std::wstring ms = mn; ms = ms.substr(ms.find_last_of(L"\\/") + 1);
    bool hasS = SymFromAddr(pr, a, &d, si) != 0, hasL = SymGetLineFromAddr64(pr, a, &dl, &ln) != 0;
    logf("  #%d %ls+0x%llx %s%s%s:%lu", i, ms.c_str(), (unsigned long long)(a - (DWORD64)m), hasS ? si->Name : "?", hasL ? " " : "", hasL ? ln.FileName : "", hasL ? ln.LineNumber : 0); };
  logf("ABSTURZ: Ausnahme 0x%08lx an 0x%llx (Faden %lu)", ep->ExceptionRecord->ExceptionCode, (unsigned long long)ep->ContextRecord->Rip, GetCurrentThreadId());
  CONTEXT c = *ep->ContextRecord; STACKFRAME64 f = {}; f.AddrPC.Offset = c.Rip; f.AddrPC.Mode = AddrModeFlat; f.AddrFrame.Offset = c.Rbp; f.AddrFrame.Mode = AddrModeFlat; f.AddrStack.Offset = c.Rsp; f.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 24; i++) { if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, pr, GetCurrentThread(), &f, &c, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || !f.AddrPC.Offset) break; one(f.AddrPC.Offset, i); }
  /* Runde 7: Speicherabbild neben das Protokoll (AppData\Roaming\Flitzi Local\flitzi-engine-<Zeit>.dmp, höchstens 3 behalten) und ohne Windows-Dialog
     („funktioniert nicht mehr – debuggen?“ hielt den Prozess fest, die Karten blieben belegt) */
  if (!gLogPath.empty()) { size_t k = gLogPath.find_last_of(L"\\/"); std::wstring dir = k != std::wstring::npos ? gLogPath.substr(0, k) : L".";
    { std::vector<std::wstring> old; WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((dir + L"\\flitzi-engine-*.dmp").c_str(), &fd); if (fh != INVALID_HANDLE_VALUE) { do old.push_back(fd.cFileName); while (FindNextFileW(fh, &fd)); FindClose(fh); }
      std::sort(old.begin(), old.end()); while (old.size() >= 3) { DeleteFileW((dir + L"\\" + old.front()).c_str()); old.erase(old.begin()); } }
    SYSTEMTIME st; GetLocalTime(&st); wchar_t nm[64]; swprintf(nm, 64, L"\\flitzi-engine-%04d%02d%02d-%02d%02d%02d.dmp", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring dp = dir + nm; HANDLE fh = CreateFileW(dp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh != INVALID_HANDLE_VALUE) { MINIDUMP_EXCEPTION_INFORMATION mi = {}; mi.ThreadId = GetCurrentThreadId(); mi.ExceptionPointers = ep; mi.ClientPointers = FALSE;
      BOOL okD = MiniDumpWriteDump(pr, GetCurrentProcessId(), fh, (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory), &mi, nullptr, nullptr); CloseHandle(fh);
      logf(okD ? "Speicherabbild: %ls" : "Speicherabbild ließ sich nicht schreiben: %ls", dp.c_str()); } }
  logDrain();
  return EXCEPTION_EXECUTE_HANDLER; }   // beendet ohne Windows-Fehlerdialog
int wmain(int argc, wchar_t** argv) {
  // Echte Pixel wie vMix/Aximmetry: Windows-Skalierung (125 %, 150 % …) darf Monitor-Ausgänge nie verkleinern oder hochrechnen
  { HMODULE u = GetModuleHandleW(L"user32.dll"); typedef BOOL(WINAPI* SDAC)(HANDLE); auto f = u ? (SDAC)GetProcAddress(u, "SetProcessDpiAwarenessContext") : nullptr;
    if (!f || !f((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */)) SetProcessDPIAware(); }
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);   // kein Windows-Dialog, der den Prozess (und die DeckLink-Karten) festhält
  SetUnhandledExceptionFilter(crashLog);
  _set_purecall_handler([] { logf("ABSTURZ: reiner virtueller Aufruf"); logDrain(); RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr); });
  _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { logf("ABSTURZ: ungültiger Parameter an eine C-Funktion"); logDrain(); RaiseException(0xE0000002, EXCEPTION_NONCONTINUABLE, 0, nullptr); });
  signal(SIGABRT, [](int) { logf("ABSTURZ: abort()"); logDrain(); RaiseException(0xE0000003, EXCEPTION_NONCONTINUABLE, 0, nullptr); });
  AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS* ep) -> LONG { if (gIQ && ep->ExceptionRecord->ExceptionCode == 0x87D) { logf("D3D12-Prüfschicht meldet:"); dbgDrain(); } return EXCEPTION_CONTINUE_SEARCH; });
  std::wstring pipe = L"\\\\.\\pipe\\flitzi-engine"; DWORD parent = 0; bool test = false, warp = false; std::wstring logPath;
  for (int i = 1; i < argc; i++) { std::wstring a = argv[i]; if (a == L"--pipe" && i + 1 < argc) pipe = L"\\\\.\\pipe\\" + std::wstring(argv[++i]); else if (a == L"--parent" && i + 1 < argc) { parent = _wtoi(argv[++i]); gParentPid = parent; }
    else if (a == L"--adapter" && i + 1 < argc) { long hi = 0; unsigned long lo = 0; if (swscanf(argv[++i], L"%ld,%lu", &hi, &lo) == 2) { gAdWant = true; gAdLuid.HighPart = hi; gAdLuid.LowPart = lo; } }
    else if (a == L"--test") test = true; else if (a == L"--warp") warp = true; else if (a == L"--log" && i + 1 < argc) logPath = argv[++i]; }
  if (!logPath.empty()) { gLogPath = logPath; gLog = _wfsopen(logPath.c_str(), L"a", _SH_DENYNO); if (!gLog) { gLogPath = logPath + L"." + std::to_wstring(GetCurrentProcessId()) + L".log"; gLog = _wfsopen(gLogPath.c_str(), L"a", _SH_DENYNO); } }   /* Datei noch von der alten Maschine belegt: eigene Datei statt gar kein Log */ logf("Flitzi Videomaschine %s startet", FZ_VERSION);
  SetConsoleOutputCP(CP_UTF8); CoInitializeEx(nullptr, COINIT_MULTITHREADED); timeBeginPeriod(1);
  SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
  SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);   // kein Standby, kein Bildschirm-Aus, solange die Maschine läuft
  { PROCESS_POWER_THROTTLING_STATE pt = {}; pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION; pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED; pt.StateMask = 0; SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt); }
  gAllowWarp = test; std::string err; if (!initGpu(err, warp)) { printf("Fehler: %s\n", err.c_str()); logf("Fehler: %s", err.c_str()); return gNoGpu ? 4 : gAdWant ? 3 : 2; }   // 3 = gewählte Karte fehlt: App startet nicht endlos neu
  std::thread(sysmonThread).detach(); std::thread(asioWatch).detach();
  logf("Grafikkarte: %s", gGpuName.c_str()); printf("Grafikkarte: %s\n", gGpuName.c_str());
  if (test) { gW = 640; gH = 360; gFpsN = 25; } mkTex(pgm, gW, gH, SRV_PGM, RTV_PGM, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, gMixFmt); mkTex(pvw, gW, gH, SRV_PVW, RTV_PVW, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  if (test) { int r = selfTest(); printf(r == 0 ? "Selbsttest OK\n" : "Selbsttest FEHLER\n"); return r; }
  enumDeckLink();
  /* Bindung an die App (Entscheidung 22.12. 20:45): Beenden der App = alles aus (die App schickt „quit“).
     Verschwindet die App OHNE „quit“ (Absturz der Oberfläche), laufen Programm und Ausgänge 60 s weiter – meldet sich in der Zeit
     eine neue App mit „parent“, übernimmt sie; sonst geht die Maschine sauber aus (Aufnahmen werden abgeschlossen, Karten freigegeben). */
  if (parent) std::thread([] { for (;;) { DWORD pid = gParentPid; HANDLE h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
      if (h) { while (gRun && WaitForSingleObject(h, 300) == WAIT_TIMEOUT) { if (gParentPid != pid) break; } CloseHandle(h); }
      if (!gRun) return; if (gParentPid != pid) continue;   // neue App hat übernommen
      logf("App ist weg, ohne zu beenden (Absturz der Oberfläche?) – Ausgänge laufen 60 s weiter, bis die App wieder da ist"); gParentPid = 0;
      double t0 = qnow(); while (gRun && gParentPid == 0 && qnow() - t0 < 60) Sleep(300); if (!gRun) return; if (gParentPid != 0) continue;
      logf("Keine App in 60 s – Maschine geht sauber aus"); svcStopStrWait(12000); svcStopAll(); scStopAll(); k3Shutdown(); Sleep(200); gRun = false;
      std::thread([] { Sleep(15000); logf("Beenden dauert zu lange – harter Ausstieg"); logDrain(); TerminateProcess(GetCurrentProcess(), 0); }).detach(); return; } }).detach();
  gPipeName = pipe; gGfxPipe = pipe + L"-gfx"; std::thread gfxT(gfxPipe, gGfxPipe); gfxT.detach(); std::thread audT(audPipe, pipe + L"-aud"); audT.detach(); std::thread asrT(asrPipe, pipe + L"-asr"); asrT.detach(); std::thread notT(notThread); notT.detach(); gWtEv = CreateEventW(nullptr, FALSE, FALSE, nullptr); gWtTh = std::thread(wtThread); std::thread gctT(gfxCtlServer, pipe + L"-gfxctl"); gctT.detach(); std::thread pvT(pvPipe, pipe + L"-pv"); pvT.detach();
  /* Runde 6: Speicher der Maschine sprang beim Start der Spracherkennung von 3,5 auf 8,4 GB. Springt er um mehr als 1 GB in 10 s, steht die Aufteilung im Protokoll
     (Delay-Puffer im Arbeitsspeicher, Grafikspeicher, Player, Encoder) – vermutet: Delay-Puffer weichen bei vollem Grafikspeicher in den Arbeitsspeicher aus. */
  std::thread([] { double prev[3] = {0, 0, 0}; int k = 0; while (gRun) { Sleep(5000); PROCESS_MEMORY_COUNTERS_EX pm = {}; pm.cb = sizeof pm; if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm)) continue;
      double now = pm.PrivateUsage / 1048576.0, old = prev[k % 2]; prev[k % 2] = now; k++; if (old > 0 && now - old > 1024) { double vr = 0; if (gAd3) { DXGI_QUERY_VIDEO_MEMORY_INFO vi = {}; if (SUCCEEDED(gAd3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vi))) vr = vi.CurrentUsage / 1048576.0; }
        int pls = 0; for (int i = 0; i < PL_N; i++) if (gPl[i]) pls++; logf("Speicher springt: %.0f → %.0f MB in 10 s · Delay-Puffer im Arbeitsspeicher %.0f MB · Grafikspeicher der Maschine %.0f MB · Player %d · Encoder %d · Erkennung %s", old, now, gDlyR / 1048576.0, vr, pls, (int)gEnc.size(), gAsrConn ? "verbunden" : "aus"); } } }).detach();
  std::thread ipc(pipeServer, pipe); renderLoop();
  Sleep(400);   // ASIO-Faden gibt den Treiber frei (sonst bleibt er für andere Programme belegt)
  flushGpu(); for (auto& kv : gEnc) encClose(kv.second); for (auto& kv : gDl) dlClose(kv.second); for (size_t i = 0; i < gIn.size(); i++) closeInput((int)i, true);
  { HANDLE h = CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr); if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
  if (ipc.joinable()) ipc.join(); gWtQuit = true; if (gWtEv) SetEvent(gWtEv); if (gWtTh.joinable()) gWtTh.join(); timeEndPeriod(1); logf("Ende"); logDrain(); return 0;
}
