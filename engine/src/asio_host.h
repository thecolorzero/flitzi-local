/* ===== ASIO in der Videomaschine (Profi-Standard wie vMix, Watchout, disguise) =====
   Ein ASIO-Gerät (ASIO erlaubt pro Programm nur eins), alle Ein- und Ausgangskanäle werden beim Öffnen angelegt –
   Kanalwahl pro Ton-Eingang und die Ausgänge lassen sich dann ohne Neustart umstecken.
   Takt: ASIO läuft auf der Uhr des Geräts, die Maschine auf ihrem Bildtakt – dazwischen sitzt der gleiche geregelte Puffer
   wie bei WASAPI (ARing, ±0,3 %), damit auf Dauer nichts wegläuft (10 Tage Betrieb).
   WASAPI bleibt als eigene, fest gewählte Geräteart für Geräte ohne ASIO-Treiber – kein automatischer Wechsel. */
#pragma once
#ifdef FZ_ASIO
#include "asiosys.h"
#include "asio.h"
#include "asiodrivers.h"
#pragma comment(lib, "advapi32.lib")
extern AsioDrivers* asioDrivers; bool loadAsioDriver(char* name);

static const int ASIO_MAXCH = 64;
template <class T> struct AsioArg; template <class R, class A, class B> struct AsioArg<R (*)(A*, B*)> { using type = A; };
using AL = typename AsioArg<decltype(&ASIOGetChannels)>::type;   // long (ältere SDKs) oder ASIOInt32 (ab 2.3.5)
struct AsioDev {
  std::string driver, err; std::atomic<int> st{0};   // 0 aus, 1 läuft, 2 Fehler
  AL nIn = 0, nOut = 0, buf = 0, latIn = 0, latOut = 0; double rate = 0; bool outReady = false; std::atomic<uint64_t> cbs{0}, resets{0}, overloads{0};
  std::vector<std::string> inName, outName; std::vector<ASIOSampleType> inType, outType; std::vector<ASIOBufferInfo> bi; int biIn = 0, biOut = 0;
  float inPk[ASIO_MAXCH] = {};   // Pegel je Eingangskanal (für die Kanalwahl: welcher Kanal hat Signal?)
  std::atomic<int> mL{-1}, mR{-1}, oL{-1}, oR{-1};   // Programm (Master) und Abhören auf Ausgangskanäle; -1 = keiner
  std::atomic<int> xL[4] = {-1, -1, -1, -1}, xR[4] = {-1, -1, -1, -1};   // Aux 1–4 (Mischpult) auf Ausgangskanäle
  ARing aux[4]; double xRatio[4] = {1, 1, 1, 1};
  ARing master, mon; double mRatio = 1, oRatio = 1; std::atomic<float> monGain{1}; std::atomic<bool> resetReq{false};
  std::vector<float> tmp, tmp2;
} gAsio;
static std::mutex gAsioCtl;   // Öffnen/Schließen nie gleichzeitig

static inline float asioRead(const void* b, ASIOSampleType t, long i) {
  switch (t) {
    case ASIOSTInt16LSB: return ((const int16_t*)b)[i] / 32768.f;
    case ASIOSTInt24LSB: { const uint8_t* p = (const uint8_t*)b + i * 3; int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24); return v / 2147483648.f; }
    case ASIOSTInt32LSB: return ((const int32_t*)b)[i] / 2147483648.f;
    case ASIOSTFloat32LSB: return ((const float*)b)[i];
    case ASIOSTFloat64LSB: return (float)((const double*)b)[i];
    case ASIOSTInt32LSB16: return ((const int32_t*)b)[i] / 32768.f;
    case ASIOSTInt32LSB18: return ((const int32_t*)b)[i] / 131072.f;
    case ASIOSTInt32LSB20: return ((const int32_t*)b)[i] / 524288.f;
    case ASIOSTInt32LSB24: return ((const int32_t*)b)[i] / 8388608.f;
    default: return 0.f; } }
static inline void asioWrite(void* b, ASIOSampleType t, long i, float f) {
  f = std::max(-1.f, std::min(1.f, f)); double d = f;
  switch (t) {
    case ASIOSTInt16LSB: ((int16_t*)b)[i] = (int16_t)std::lround(d * 32767); break;
    case ASIOSTInt24LSB: { int32_t v = (int32_t)std::lround(d * 8388607); uint8_t* p = (uint8_t*)b + i * 3; p[0] = v & 255; p[1] = (v >> 8) & 255; p[2] = (v >> 16) & 255; break; }
    case ASIOSTInt32LSB: ((int32_t*)b)[i] = (int32_t)std::llround(d * 2147483647.0); break;
    case ASIOSTFloat32LSB: ((float*)b)[i] = f; break;
    case ASIOSTFloat64LSB: ((double*)b)[i] = d; break;
    case ASIOSTInt32LSB16: ((int32_t*)b)[i] = (int32_t)std::lround(d * 32767); break;
    case ASIOSTInt32LSB18: ((int32_t*)b)[i] = (int32_t)std::lround(d * 131071); break;
    case ASIOSTInt32LSB20: ((int32_t*)b)[i] = (int32_t)std::lround(d * 524287); break;
    case ASIOSTInt32LSB24: ((int32_t*)b)[i] = (int32_t)std::lround(d * 8388607); break;
    default: break; } }
static bool asioTypeOk(ASIOSampleType t) { return t == ASIOSTInt16LSB || t == ASIOSTInt24LSB || t == ASIOSTInt32LSB || t == ASIOSTFloat32LSB || t == ASIOSTFloat64LSB || (t >= ASIOSTInt32LSB16 && t <= ASIOSTInt32LSB24); }

/* Treiber-Rückruf: läuft im Faden des Treibers, so kurz wie möglich */
static void asioSwitch(AL idx, ASIOBool) {
  AsioDev& D = gAsio; AL n = D.buf; if (n <= 0) return; D.cbs++;
  // Eingänge: Kanäle an die Ton-Eingänge der Maschine (je Eingang ein oder zwei ASIO-Kanäle)
  for (int c = 0; c < D.biIn; c++) { const void* b = D.bi[c].buffers[idx]; float pk = 0; for (long i = 0; i < n; i += 4) pk = std::max(pk, std::fabs(asioRead(b, D.inType[c], i))); D.inPk[c] = std::max(pk, D.inPk[c] * 0.97f); }
  if ((long)D.tmp.size() < n * 2) D.tmp.resize((size_t)n * 2);
  for (int k = 0; k < AIN_N; k++) { AIn* A = gAIn[k]; if (!A || !A->asio || A->st != 1) continue; int l = A->chL, r = A->chR < 0 ? A->chL : A->chR; if (l < 0 || l >= D.biIn || r >= D.biIn) continue;
    const void* bl = D.bi[l].buffers[idx]; const void* br = D.bi[r].buffers[idx];
    for (long i = 0; i < n; i++) { D.tmp[i * 2] = asioRead(bl, D.inType[l], i); D.tmp[i * 2 + 1] = asioRead(br, D.inType[r], i); }
    A->ring.push(D.tmp.data(), (size_t)n, 48000); A->pkts++; }
  // Ausgänge: erst alles still, dann Programm und Abhören auf die gewählten Kanäle
  for (int c = 0; c < D.biOut; c++) { void* b = D.bi[D.biIn + c].buffers[idx]; ASIOSampleType t = D.outType[c]; for (long i = 0; i < n; i++) asioWrite(b, t, i, 0.f); }
  auto out = [&](ARing& R, double& ratio, int L, int Rr, float g) { if (L < 0 && Rr < 0) return; if ((long)D.tmp2.size() < n * 2) D.tmp2.resize((size_t)n * 2);
    R.pull(D.tmp2.data(), (int)n, (size_t)std::max<long>(n, 1920) * 2, ratio);
    if (L >= 0 && L < D.biOut) { void* b = D.bi[D.biIn + L].buffers[idx]; for (long i = 0; i < n; i++) asioWrite(b, D.outType[L], i, D.tmp2[i * 2] * g); }
    if (Rr >= 0 && Rr < D.biOut) { void* b = D.bi[D.biIn + Rr].buffers[idx]; for (long i = 0; i < n; i++) asioWrite(b, D.outType[Rr], i, D.tmp2[i * 2 + 1] * g); } };
  out(D.master, D.mRatio, D.mL, D.mR, 1.f); out(D.mon, D.oRatio, D.oL, D.oR, D.monGain.load());
  for (int a = 0; a < 4; a++) out(D.aux[a], D.xRatio[a], D.xL[a], D.xR[a], 1.f);
  if (D.outReady) ASIOOutputReady(); }
static ASIOTime* asioSwitchTI(ASIOTime* t, AL idx, ASIOBool d) { asioSwitch(idx, d); return t; }
static void asioRateChanged(ASIOSampleRate r) { logf("ASIO: Abtastrate geändert auf %.0f Hz", (double)r); gAsio.rate = r; if ((long)r != 48000) { gAsio.err = "Gerät läuft nicht mehr auf 48 kHz"; gAsio.resetReq = true; } }
static AL asioMsg(AL sel, AL val, void*, double*) {
  switch (sel) {
    case kAsioSelectorSupported: return (val == kAsioResetRequest || val == kAsioEngineVersion || val == kAsioResyncRequest || val == kAsioLatenciesChanged || val == kAsioSupportsTimeInfo || val == kAsioOverload) ? 1L : 0L;
    case kAsioEngineVersion: return 2L;
    case kAsioResetRequest: gAsio.resetReq = true; return 1L;   // Neu-Öffnen im Steuer-Faden, nie im Rückruf
    case kAsioResyncRequest: gAsio.resets++; return 1L;
    case kAsioLatenciesChanged: ASIOGetLatencies(&gAsio.latIn, &gAsio.latOut); return 1L;
    case kAsioSupportsTimeInfo: return 1L;
    case kAsioOverload: gAsio.overloads++; return 1L; }
  return 0L; }
static ASIOCallbacks gAsioCb = {asioSwitch, asioRateChanged, asioMsg, asioSwitchTI};

static void asioCloseLocked() {
  AsioDev& D = gAsio; if (D.st == 1) { ASIOStop(); } if (!D.bi.empty()) ASIODisposeBuffers(); if (!D.driver.empty() && asioDrivers) { ASIOExit(); asioDrivers->removeCurrentDriver(); }
  D.bi.clear(); D.biIn = D.biOut = 0; D.buf = 0; D.st = 0; for (int k = 0; k < AIN_N; k++) { AIn* A = gAIn[k]; if (A && A->asio) A->st = 2, A->err = "ASIO-Gerät geschlossen"; } }
static bool asioOpenLocked(const std::string& name) {
  AsioDev& D = gAsio; D.err.clear(); D.driver = name; D.st = 0;
  auto fail = [&](const char* e) { D.err = e; D.st = 2; logf("ASIO (%s): %s", name.c_str(), e); return false; };
  if (!asioDrivers) asioDrivers = new AsioDrivers();
  std::vector<char> nm(name.begin(), name.end()); nm.push_back(0); if (!loadAsioDriver(nm.data())) { D.driver.clear(); return fail("Treiber lässt sich nicht laden"); }
  ASIODriverInfo di = {}; di.asioVersion = 2; di.sysRef = GetDesktopWindow(); if (ASIOInit(&di) != ASE_OK) { asioDrivers->removeCurrentDriver(); D.driver.clear(); return fail(di.errorMessage[0] ? di.errorMessage : "Treiber startet nicht (anderes Programm hat ihn?)"); }
  if (ASIOGetChannels(&D.nIn, &D.nOut) != ASE_OK) return fail("Kanäle nicht lesbar");
  AL mn, mx, pref, gran; if (ASIOGetBufferSize(&mn, &mx, &pref, &gran) != ASE_OK) return fail("Puffergröße nicht lesbar"); D.buf = pref;
  ASIOSampleRate sr = 0; if (ASIOCanSampleRate(48000.0) != ASE_OK) return fail("Gerät kann keine 48 kHz"); ASIOGetSampleRate(&sr); if ((long)sr != 48000 && ASIOSetSampleRate(48000.0) != ASE_OK) return fail("48 kHz lassen sich nicht einstellen"); D.rate = 48000;
  D.outReady = ASIOOutputReady() == ASE_OK;
  D.biIn = (int)std::min<long>(D.nIn, ASIO_MAXCH); D.biOut = (int)std::min<long>(D.nOut, ASIO_MAXCH); D.bi.assign((size_t)(D.biIn + D.biOut), ASIOBufferInfo{});
  for (int c = 0; c < D.biIn; c++) { D.bi[c].isInput = ASIOTrue; D.bi[c].channelNum = c; } for (int c = 0; c < D.biOut; c++) { D.bi[D.biIn + c].isInput = ASIOFalse; D.bi[D.biIn + c].channelNum = c; }
  if (ASIOCreateBuffers(D.bi.data(), D.biIn + D.biOut, D.buf, &gAsioCb) != ASE_OK) { D.bi.clear(); return fail("Puffer lassen sich nicht anlegen"); }
  D.inName.assign(D.biIn, ""); D.outName.assign(D.biOut, ""); D.inType.assign(D.biIn, ASIOSTInt32LSB); D.outType.assign(D.biOut, ASIOSTInt32LSB);
  for (int c = 0; c < D.biIn + D.biOut; c++) { ASIOChannelInfo ci = {}; ci.channel = c < D.biIn ? c : c - D.biIn; ci.isInput = c < D.biIn ? ASIOTrue : ASIOFalse; if (ASIOGetChannelInfo(&ci) != ASE_OK) continue;
    if (!asioTypeOk(ci.type)) return fail("Sample-Format des Treibers wird nicht unterstützt");
    if (c < D.biIn) { D.inName[c] = ci.name; D.inType[c] = ci.type; } else { D.outName[c - D.biIn] = ci.name; D.outType[c - D.biIn] = ci.type; } }
  ASIOGetLatencies(&D.latIn, &D.latOut);
  if (ASIOStart() != ASE_OK) return fail("Start fehlgeschlagen");
  D.st = 1; for (int k = 0; k < AIN_N; k++) { AIn* A = gAIn[k]; if (A && A->asio) { A->st = 1; A->err.clear(); } }
  logf("ASIO: %s läuft – %ld Ein / %ld Aus, Puffer %ld, Latenz %ld/%ld Samples", name.c_str(), D.nIn, D.nOut, D.buf, D.latIn, D.latOut); return true; }

/* Steuer-Faden: führt Reset-Wünsche des Treibers aus und öffnet nach einem Fehler erneut (gleicher Treiber, kein Gerätewechsel) */
/* Alle Treiber-Aufrufe (laden, öffnen, schließen, Systemsteuerung) laufen in genau diesem einen Faden – manche Treiber vertragen nichts anderes */
static std::mutex gAsioQM; static std::condition_variable gAsioQC; static std::deque<std::function<void()>> gAsioQ;
static void asioRun(std::function<void()> f) { std::mutex m; std::condition_variable cv; bool d = false;
  { std::lock_guard<std::mutex> l(gAsioQM); gAsioQ.push_back([&] { f(); std::lock_guard<std::mutex> l2(m); d = true; cv.notify_one(); }); } gAsioQC.notify_one();
  std::unique_lock<std::mutex> l(m); cv.wait_for(l, std::chrono::seconds(15), [&] { return d; }); }
static void asioWatch() { CoInitialize(nullptr);
  while (gRun) { std::function<void()> f; { std::unique_lock<std::mutex> l(gAsioQM); gAsioQC.wait_for(l, std::chrono::milliseconds(250), [] { return !gAsioQ.empty(); }); if (!gAsioQ.empty()) { f = std::move(gAsioQ.front()); gAsioQ.pop_front(); } }
    if (f) { std::lock_guard<std::mutex> l(gAsioCtl); f(); continue; }
    if (!gAsio.resetReq) continue; gAsio.resetReq = false; std::lock_guard<std::mutex> l(gAsioCtl); std::string nm = gAsio.driver; if (nm.empty()) continue;
    logf("ASIO: Treiber bittet um Neustart – öffne %s neu", nm.c_str()); gAsio.resets++; asioCloseLocked(); Sleep(200); asioOpenLocked(nm); }
  { std::lock_guard<std::mutex> l(gAsioCtl); asioCloseLocked(); }   // beim Beenden: Treiber freigeben
  CoUninitialize(); }

static std::string asioInfo() { AsioDev& D = gAsio; JW r; r.b("ok", true).b("avail", true).t("driver", D.driver).t("state", D.st == 1 ? "läuft" : D.st == 2 ? "fehler" : "aus").t("error", D.err)
  .n("buf", D.buf).n("rate", D.rate).n("latIn", std::lround(D.latIn / 48.0 * 10) / 10.0).n("latOut", std::lround(D.latOut / 48.0 * 10) / 10.0).n("cbs", (double)D.cbs).n("resets", (double)D.resets).n("overloads", (double)D.overloads)
  .n("mL", D.mL).n("mR", D.mR).n("oL", D.oL).n("oR", D.oR).k("aux").raw("[" + std::to_string(D.xL[0]) + "," + std::to_string(D.xR[0]) + "," + std::to_string(D.xL[1]) + "," + std::to_string(D.xR[1]) + "," + std::to_string(D.xL[2]) + "," + std::to_string(D.xR[2]) + "," + std::to_string(D.xL[3]) + "," + std::to_string(D.xR[3]) + "]").n("mXrun", (double)D.master.xrun).n("oXrun", (double)D.mon.xrun).n("mDrift", std::lround((D.mRatio - 1) * 1e6));
  auto db = [](float v) { return v > 1e-5f ? 20 * std::log10(v) : -100.0f; };
  std::string a = "["; for (int c = 0; c < D.biIn; c++) { if (c) a += ","; a += JW().n("i", c).t("name", D.inName[c]).n("pk", std::lround(db(D.inPk[c]))).done(); } r.k("ins").raw(a + "]");
  a = "["; for (int c = 0; c < D.biOut; c++) { if (c) a += ","; a += JW().n("i", c).t("name", D.outName[c]).done(); } r.k("outs").raw(a + "]"); return r.done(); }
static bool asioRunning() { return gAsio.st == 1; }
static void asioAux(int a, const float* X, int N) { if (gAsio.st != 1 || a < 0 || a > 3) return; if (gAsio.xL[a] >= 0 || gAsio.xR[a] >= 0) gAsio.aux[a].push(X, (size_t)N, 48000 / 2); }
static void asioPush(const float* M, const float* Mon, int N) { if (gAsio.st != 1) return; if (gAsio.mL >= 0 || gAsio.mR >= 0) gAsio.master.push(M, (size_t)N, 48000 / 2); if (gAsio.oL >= 0 || gAsio.oR >= 0) gAsio.mon.push(Mon, (size_t)N, 48000 / 2); }
static std::string asioHandle(const std::string& c, const JObj& o) {
  if (c == "asiolist") { std::string a = "["; asioRun([&] { if (!asioDrivers) asioDrivers = new AsioDrivers(); char* nm[32]; char buf[32][64]; for (int i = 0; i < 32; i++) nm[i] = buf[i]; long n = asioDrivers->getDriverNames(nm, 32);
      for (long i = 0; i < n; i++) { if (i) a += ","; a += jesc(nm[i]); } }); return JW().b("ok", true).b("avail", true).k("list").raw(a + "]").done(); }
  if (c == "asio") {   // driver: Name öffnen ("" = schließen); master:[l,r], monitor:[l,r] (Kanal-Index, -1 = keiner), mongain (dB)
    if (o.count("driver")) { std::string nm = jstr(o, "driver"); asioRun([nm] { asioCloseLocked(); gAsio.driver.clear(); gAsio.err.clear(); if (!nm.empty()) asioOpenLocked(nm); }); }
    auto pair = [&](const char* k, std::atomic<int>& L, std::atomic<int>& R) { auto it = o.find(k); if (it == o.end()) return; auto& v = it->second.a; L = v.size() > 0 ? (int)v[0] : -1; R = v.size() > 1 ? (int)v[1] : -1; };
    pair("master", gAsio.mL, gAsio.mR); for (int a = 0; a < 4; a++) pair(("aux" + std::to_string(a)).c_str(), gAsio.xL[a], gAsio.xR[a]); pair("monitor", gAsio.oL, gAsio.oR); if (o.count("mongain")) gAsio.monGain = (float)std::pow(10.0, std::max(-90.0, std::min(12.0, jnum(o, "mongain", 0))) / 20);
    return asioInfo(); }
  if (c == "asiopanel") { if (gAsio.st != 1) return JW().b("ok", false).t("error", "kein ASIO-Gerät offen").done(); { std::lock_guard<std::mutex> l(gAsioQM); gAsioQ.push_back([] { ASIOControlPanel(); }); } gAsioQC.notify_one(); return JW().b("ok", true).done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
#else
static bool asioRunning() { return false; }
static void asioPush(const float*, const float*, int) {}
static void asioAux(int, const float*, int) {}
static void asioWatch() {}
static std::string asioHandle(const std::string& c, const JObj&) { return JW().b("ok", false).b("avail", false).t("error", "ASIO ist in diesem Build nicht enthalten").done(); }
#endif
