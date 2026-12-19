/* ===== Messwerte wie in Aximmetry/Task-Manager: GPU-Auslastung, VRAM, Arbeitsspeicher, Handles =====
   Läuft in einem eigenen Faden (1× pro Sekunde), nie im Takt-Faden. Quelle: Windows-Leistungsindikatoren (PDH) und DXGI. */
#pragma once
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "psapi.lib")

struct SysMon { double gpu3d = -1, gpuDec = -1, gpuEnc = -1, vramUsedMB = -1, vramTotalMB = 0, vramProcMB = 0, vramBudgetMB = 0, ramProcMB = 0, ramSysPct = 0, ramSysTotalMB = 0; double handles = 0, threads = 0; } gSys; static std::mutex gSysM;

static std::string luidKey(const LUID& l) { char b[48]; snprintf(b, sizeof b, "luid_0x%08X_0x%08X", (unsigned)l.HighPart, (unsigned)l.LowPart); return b; }
static void sysmonThread() {
  PDH_HQUERY q = nullptr; PDH_HCOUNTER cEng = nullptr, cMem = nullptr; bool pdh = PdhOpenQueryW(nullptr, 0, &q) == ERROR_SUCCESS;
  if (pdh) { if (PdhAddEnglishCounterW(q, L"\\GPU Engine(*)\\Utilization Percentage", 0, &cEng) != ERROR_SUCCESS) cEng = nullptr;
    if (PdhAddEnglishCounterW(q, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &cMem) != ERROR_SUCCESS) cMem = nullptr; PdhCollectQueryData(q); }
  const std::string key = luidKey(gLuid); std::vector<uint8_t> buf;
  auto arr = [&](PDH_HCOUNTER c, auto fn) { if (!c) return false; DWORD sz = 0, n = 0; if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &sz, &n, nullptr) != PDH_MORE_DATA) return false; buf.resize(sz);
    auto* it = (PDH_FMT_COUNTERVALUE_ITEM_W*)buf.data(); if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &sz, &n, it) != ERROR_SUCCESS) return false;
    for (DWORD i = 0; i < n; i++) if (it[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || it[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) fn(narrow(it[i].szName), it[i].FmtValue.doubleValue); return true; };
  while (gRun) {
    for (int i = 0; i < 10 && gRun; i++) Sleep(100); if (!gRun) break;
    SysMon S; S.vramTotalMB = gVramTotalMB;
    if (pdh && PdhCollectQueryData(q) == ERROR_SUCCESS) {
      // Wie der Task-Manager: je Motor (3D, Dekodieren, Kodieren) die Summe aller Prozesse auf unserer Karte
      std::map<std::string, double> eng3d, dec, enc; bool any = arr(cEng, [&](const std::string& nm, double v) { if (nm.find(key) == std::string::npos) return; size_t e = nm.find("_eng_"); std::string id = e == std::string::npos ? nm : nm.substr(e);
        if (nm.find("engtype_3D") != std::string::npos) eng3d[id] += v; else if (nm.find("engtype_VideoDecode") != std::string::npos) dec[id] += v; else if (nm.find("engtype_VideoEncode") != std::string::npos) enc[id] += v; });
      auto mx = [](std::map<std::string, double>& m) { double r = 0; for (auto& kv : m) r = std::max(r, kv.second); return std::min(100.0, r); };
      if (any) { S.gpu3d = mx(eng3d); S.gpuDec = mx(dec); S.gpuEnc = mx(enc); }
      double used = -1; arr(cMem, [&](const std::string& nm, double v) { if (nm.find(key) != std::string::npos) used = std::max(used, 0.0) + v / 1048576.0; }); S.vramUsedMB = used; }
    if (gAd3) { DXGI_QUERY_VIDEO_MEMORY_INFO vi = {}; if (SUCCEEDED(gAd3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vi))) { S.vramProcMB = vi.CurrentUsage / 1048576.0; S.vramBudgetMB = vi.Budget / 1048576.0; } }
    PROCESS_MEMORY_COUNTERS_EX pm = {}; pm.cb = sizeof pm; if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm)) S.ramProcMB = pm.PrivateUsage / 1048576.0;
    DWORD hc = 0; GetProcessHandleCount(GetCurrentProcess(), &hc); S.handles = hc;
    MEMORYSTATUSEX ms = {}; ms.dwLength = sizeof ms; if (GlobalMemoryStatusEx(&ms)) { S.ramSysPct = ms.dwMemoryLoad; S.ramSysTotalMB = ms.ullTotalPhys / 1048576.0; }
    { std::lock_guard<std::mutex> l(gSysM); gSys = S; } }
  if (q) PdhCloseQuery(q);
}
static void sysJson(JW& r) { SysMon S; { std::lock_guard<std::mutex> l(gSysM); S = gSys; } auto r1 = [](double v) { return std::lround(v * 10) / 10.0; };
  r.n("gpuPct", r1(S.gpu3d)).n("gpuDec", r1(S.gpuDec)).n("gpuEnc", r1(S.gpuEnc)).n("vramUsed", std::lround(S.vramUsedMB)).n("vramTotal", std::lround(S.vramTotalMB)).n("vramProc", std::lround(S.vramProcMB)).n("vramBudget", std::lround(S.vramBudgetMB))
   .n("ramProc", std::lround(S.ramProcMB)).n("ramSys", r1(S.ramSysPct)).n("ramTotal", std::lround(S.ramSysTotalMB)).n("handles", S.handles); }

/* Liste aller Grafikkarten (ohne Software-Renderer) – für die Einstellung „Grafikkarte“ */
static std::string adapterList() {
  IDXGIFactory6* f = nullptr; if (FAILED(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), (void**)&f))) return "[]";
  std::string a = "["; bool first = true;
  for (UINT i = 0;; i++) { IDXGIAdapter1* ad = nullptr; if (f->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), (void**)&ad) == DXGI_ERROR_NOT_FOUND) break; if (!ad) break;
    DXGI_ADAPTER_DESC1 d; ad->GetDesc1(&d); ad->Release(); if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
    char lu[32]; snprintf(lu, sizeof lu, "%ld,%lu", (long)d.AdapterLuid.HighPart, (unsigned long)d.AdapterLuid.LowPart);
    if (!first) a += ","; first = false;
    a += JW().t("name", narrow(d.Description)).t("luid", lu).n("vendor", d.VendorId).n("device", d.DeviceId).n("vramMB", (double)(d.DedicatedVideoMemory >> 20)).b("current", d.AdapterLuid.HighPart == gLuid.HighPart && d.AdapterLuid.LowPart == gLuid.LowPart).b("fast", i == 0).done(); }
  f->Release(); return a + "]"; }
