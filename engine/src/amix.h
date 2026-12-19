/* ===== Mischpult der Videomaschine: Kanäle → (Subgruppen) → Master, Aux-Wege, N-1, Ducking, Laufzeitausgleich =====
   Aufbau wie ein Broadcast-Pult (Fairlight/ATEM): jede Quelle hat einen Kanalzug; Routing auf Master oder Gruppe 1–4;
   Sends auf Aux 1–4 (vor/nach Fader); Aux im Modus N-1 bekommt alles außer einer Quelle (für Videocalls).
   Läuft im Takt-Faden; Einstellungen kommen über den Steuerkanal (kurz gesperrt mit gMixM). */
#pragma once
#include "dsp.h"
static const int MIX_G = 4, MIX_A = 4, MIX_R = 2, BUS_G0 = 9001, BUS_A0 = 9101, BUS_R0 = 9201;   // 9201 Hall, 9202 Delay (Effekt-Rückwege)   // Ziele für Ducking: Gruppen 9001–9004, Aux 9101–9104
/* Kanal: Eingangsstufe (Trim, Phase, Mono/Stereo) → Kanalzug → Pan → Fader. vca/mgMute kommen von VCA und Mute-Gruppen der Oberfläche. */
struct ChanCfg { fzdsp::StripCfg fx; int group = -1; float send[MIX_A] = {-90, -90, -90, -90}; bool pre[MIX_A] = {}; std::string name; int ver = 0;
  float trim = 0; bool phase = false; int mode = 0; float pan = 0; float vca = 0; bool mgMute = false; bool am = false; float fxs[MIX_R] = {-90, -90}; };   // fxs: Sends auf Hall/Delay (nach Fader)   // am: im Automix (Dugan-Prinzip)   // mode: 0 Stereo, 1 Mono (L+R), 2 nur links, 3 nur rechts
/* Aux: normale Mischung aus Sends oder N-1 (alles außer einer Quelle). n1mode 0 = wie Sendung (folgt den Fadern), 1 = eigene Mischung aus den Sends.
   Alle Aux-Wege werden vor dem Laufzeitausgleich abgegriffen (Rückwege ohne Bildverzögerung). talk = Talkback der Regie auf diesen Weg. */
struct AuxCfg { std::string name; int n1 = -999; int n1mode = 0; bool on = true; float gainDb = 0; bool talk = false; fzdsp::StripCfg fx; int ver = 0; };
/* Effekt-Rückweg: type 0 Hall (size, pre ms, damp), 1 Delay (time ms, fb, tone Hz, ping) – geht auf die Summe, nie in N-1/Aux */
struct FxrCfg { std::string name; bool on = true; float gainDb = 0; bool mute = false; int type = 0; double size = 0.6, pre = 20, damp = 0.4, time = 375, fb = 0.35, tone = 6000; bool ping = true; };
struct GrpCfg { std::string name; bool on = true; float gainDb = 0; bool mute = false; fzdsp::StripCfg fx; int ver = 0; };
struct Chan { fzdsp::Strip st; int ver = -1; std::vector<float> pre, post, preNC, postNC; fzdsp::Delay pad; bool used = false; float duck = 1, amG = 1; double amE = 0; bool am = false; double lvl = 0, lvlL = 0, lvlR = 0, lvlIn = 0; int lat = 0; };   // NC = ohne Laufzeitausgleich (für Aux/N-1)
struct Bus { fzdsp::Strip st; int ver = -1; std::vector<float> buf; double lvl = 0, lvlL = 0, lvlR = 0; float duck = 1; int lat = 0; fzdsp::Limiter safe; float grSafe = 0; };
static std::mutex gMixM;
static std::map<int, ChanCfg> gChanCfg; static GrpCfg gGrpCfg[MIX_G]; static AuxCfg gAuxCfg[MIX_A]; static fzdsp::MasterCfg gMasterCfg; static int gMasterVer = 0;
static FxrCfg gFxrCfg[MIX_R] = { [] { FxrCfg f; f.name = "Hall"; return f; }(), [] { FxrCfg f; f.name = "Delay"; f.type = 1; return f; }() }; struct Fxr { std::vector<float> in, out; fzdsp::FxHall hall; fzdsp::FxDelay dly; double lvl = 0, lvlL = 0, lvlR = 0; int quiet = 0; };   /* quiet: Takte ohne Send und ohne Nachhall – dann ruht der Effekt (spart Rechenzeit) */ static Fxr gFxr[MIX_R];
static std::map<int, Chan> gChan; static Bus gGrp[MIX_G], gAux[MIX_A]; static fzdsp::Master gMaster; static fzdsp::Delay gPostPad; static std::vector<float> gN1sum;
static int gCompSamples = 0, gLatMax = 0, gSpf = 960;   // gSpf: Samples pro Bild (für die Latenz-Tabelle)
static std::vector<float> gAuxOut[MIX_A];   // fertige Aux-Mischungen dieses Takts (für ASIO/Windows-Ausgänge)
/* Abhören: ohne Solo die Summe, mit Solo nur die gesoloten Wege (PFL = vor Fader, AFL = nach Fader). Geht auf Kopfhörer/Abhör-Ausgang, nie auf Sendung. */
static std::set<int> gSolo; static int gSoloMode = 0; static float gMonDb = 0, gDimDb = -20; static bool gDim = false; static std::vector<float> gMon; static double gMonL = 0, gMonR = 0;
static int gTalkSrc = -999; static float gTalkDim = -20;   // Talkback-Mikro (Quelle) und wie weit die Mischung im Rückweg dabei leiser wird
static int gSpecSrc = -999; static std::vector<float> gSpecBuf; static std::vector<float> gSpec;   // Spektrum für die EQ-Kurve des gewählten Kanals
static void scTap(int src, float* raw, int N);   // Virtueller Soundcheck (soundcheck.h)
static bool gRnnAvail() {
#ifdef FZ_RNNOISE
  return true;
#else
  return false;
#endif
}

/* Quelle in den Mischer: raw = vor Fader (nach Kanal-Delay), gain = Fader × Mute × Ton-folgt-Bild */
static void busIn(int src, const float* raw, int N, float gain) {
  Chan& C = gChan[src]; C.used = true; size_t n2 = (size_t)N * 2; int g = -1; float trim = 0, pan = 0, vca = 0; bool ph = false, mg = false; int mode = 0;
  { std::lock_guard<std::mutex> l(gMixM); auto it = gChanCfg.find(src); if (it != gChanCfg.end()) { const ChanCfg& cf = it->second;
      if (cf.ver != C.ver) { C.st.cfg = cf.fx; C.st.prep(); C.ver = cf.ver; C.lat = fzdsp::stripLatency(C.st.cfg, gRnnAvail()); C.st.lat = C.lat; }
      g = cf.group; trim = cf.trim; ph = cf.phase; mode = cf.mode; pan = cf.pan; vca = cf.vca; mg = cf.mgMute; C.am = cf.am; } else C.am = false; }
  // Eingangsstufe: Trim, Phase, Mono/Stereo
  C.pre.assign(raw, raw + n2); scTap(src, C.pre.data(), N); float tg = fzdsp::db2g(trim) * (ph ? -1.f : 1.f); double li = 0;
  for (int i = 0; i < N; i++) { float a = C.pre[2 * i], b = C.pre[2 * i + 1]; if (mode == 1) a = b = (a + b) * 0.5f; else if (mode == 2) b = a; else if (mode == 3) a = b; a *= tg; b *= tg; C.pre[2 * i] = a; C.pre[2 * i + 1] = b; li = std::max(li, (double)std::max(std::fabs(a), std::fabs(b))); }
  C.lvlIn = std::max(li, C.lvlIn * 0.85);
  C.st.process(C.pre.data(), N, C.lat);   // Kanalzug ohne Ausgleich
  C.preNC = C.pre; { double e = 0; for (float v : C.preNC) e += (double)v * v; e /= std::max<size_t>(1, n2); C.amE = std::max(e, C.amE * 0.6); }   // Energie für den Automix
  int pathLat = C.lat + (g >= 0 && g < MIX_G ? gGrp[g].lat : 0); C.pad.set(gMasterCfg.latComp ? std::max(0, gLatMax - pathLat) : 0);   // Laufzeitausgleich: nur für die Sendung
  for (int i = 0; i < N; i++) C.pad.run(C.pre[2 * i], C.pre[2 * i + 1]);
  float gl = std::min(1.f, 1.f - pan), gr = std::min(1.f, 1.f + pan), G = gain * C.duck * fzdsp::db2g(vca) * (mg ? 0.f : 1.f) * (C.am ? C.amG : 1.f);   // Pan/Balance: Mitte = unverändert
  C.post.resize(n2); C.postNC.resize(n2); double lv = 0, lr = 0;
  for (int i = 0; i < N; i++) { C.post[2 * i] = C.pre[2 * i] * G * gl; C.post[2 * i + 1] = C.pre[2 * i + 1] * G * gr; C.postNC[2 * i] = C.preNC[2 * i] * G * gl; C.postNC[2 * i + 1] = C.preNC[2 * i + 1] * G * gr;
    lv = std::max(lv, (double)std::fabs(C.post[2 * i])); lr = std::max(lr, (double)std::fabs(C.post[2 * i + 1])); }
  C.lvl = std::max(std::max(lv, lr), C.lvl * 0.85); C.lvlL = std::max(lv, C.lvlL * 0.85); C.lvlR = std::max(lr, C.lvlR * 0.85);
  if (src == gSpecSrc) { for (size_t k = 0; k < n2; k += 2) gSpecBuf.push_back((C.preNC[k] + C.preNC[k + 1]) * 0.5f); if (gSpecBuf.size() > 4096) gSpecBuf.erase(gSpecBuf.begin(), gSpecBuf.end() - 4096); } }

/* Spektrum (48 Bänder, logarithmisch 20 Hz – 20 kHz) für die EQ-Anzeige – einmal pro Takt, nur für den gewählten Kanal */
static void specTick() {
  if (gSpecSrc == -999 || gSpecBuf.size() < 2048) { gSpec.clear(); return; } const int F = 2048; std::vector<std::complex<double>> a(F);
  for (int i = 0; i < F; i++) { double w = 0.5 - 0.5 * std::cos(2 * fzdsp::PI * i / F); a[i] = gSpecBuf[gSpecBuf.size() - F + i] * w; } fzdsp::SpecNR::fft(a, false);
  if (gSpec.size() != 48) gSpec.assign(48, -90.f);
  for (int b = 0; b < 48; b++) { double f0 = 20 * std::pow(1000.0, b / 48.0), f1 = 20 * std::pow(1000.0, (b + 1) / 48.0); int k0 = std::max(1, (int)(f0 / 48000 * F)), k1 = std::max(k0 + 1, (int)(f1 / 48000 * F)); double m = 0;
    for (int k = k0; k < k1 && k < F / 2; k++) m = std::max(m, std::abs(a[k]) / (F / 4.0)); float d = (float)fzdsp::g2db(m); gSpec[b] = d > gSpec[b] ? d : gSpec[b] * 0.8f + d * 0.2f; } }

/* Nach allen Quellen: Gruppen, Ducking, Master, Aux und N-1 */
static void busFinish(float* M, int N, float masterFader) {
  size_t n2 = (size_t)N * 2; std::lock_guard<std::mutex> l(gMixM);
  for (int g = 0; g < MIX_G; g++) { gGrp[g].buf.assign(n2, 0.f); if (gGrpCfg[g].ver != gGrp[g].ver) { gGrp[g].st.cfg = gGrpCfg[g].fx; gGrp[g].st.prep(); gGrp[g].ver = gGrpCfg[g].ver; gGrp[g].lat = fzdsp::stripLatency(gGrp[g].st.cfg, gRnnAvail()); } }
  for (int a = 0; a < MIX_A; a++) { gAux[a].buf.assign(n2, 0.f); if (gAuxCfg[a].ver != gAux[a].ver) { gAux[a].st.cfg = gAuxCfg[a].fx; gAux[a].st.prep(); gAux[a].ver = gAuxCfg[a].ver; } }
  if (gMasterVer >= 0) gMaster.cfg = gMasterCfg;
  gN1sum.assign(n2, 0.f); std::fill(M, M + n2, 0.f); for (int r = 0; r < MIX_R; r++) { gFxr[r].in.assign(n2, 0.f); gFxr[r].out.assign(n2, 0.f); }
  // Kanäle verteilen
  for (auto& kv : gChan) { Chan& C = kv.second; if (!C.used) { C.lvl *= 0.8; C.lvlL *= 0.8; C.lvlR *= 0.8; C.lvlIn *= 0.8; C.st.activity = 0; C.pre.clear(); C.post.clear(); C.preNC.clear(); C.postNC.clear(); continue; }   /* Quelle ist weg (Clip entladen, Testton aus): gilt als still – Ducking gibt frei */ C.used = false; auto it = gChanCfg.find(kv.first); const ChanCfg* cf = it != gChanCfg.end() ? &it->second : nullptr;
    int g = cf ? cf->group : -1; float* dst = g >= 0 && g < MIX_G && gGrpCfg[g].on ? gGrp[g].buf.data() : M; for (size_t k = 0; k < n2; k++) dst[k] += C.post[k];
    if (cf) for (int r = 0; r < MIX_R; r++) if (cf->fxs[r] > -89) { float sg = fzdsp::db2g(cf->fxs[r]); for (size_t k = 0; k < n2; k++) gFxr[r].in[k] += C.post[k] * sg; }   // Effekt-Sends nach Fader, mit Laufzeitausgleich (bleibt lippensynchron)
    if (kv.first != gTalkSrc) for (size_t k = 0; k < n2; k++) gN1sum[k] += C.postNC[k];   // N-1 „wie Sendung“: ohne Laufzeitausgleich; das Talkback-Mikro nie
    if (cf) for (int a = 0; a < MIX_A; a++) { if (cf->send[a] <= -89) continue; if (gAuxCfg[a].n1 == kv.first) continue;   /* N-1: die Gegenstelle nie in ihren eigenen Rückweg */ float sg = fzdsp::db2g(cf->send[a]); const std::vector<float>& s = cf->pre[a] ? C.preNC : C.postNC; for (size_t k = 0; k < n2; k++) gAux[a].buf[k] += s[k] * sg; } }
  // Automix (Dugan-Prinzip): die Mikros im Automix teilen sich eine feste Gesamtverstärkung nach ihrem Anteil an der Energie.
  // Wer spricht, ist offen; alle anderen gehen zurück. Bei Stille bekommen alle denselben Anteil (kein Pumpen, kein Rauschteppich-Sprung).
  { double sum = 0; int n = 0; for (auto& kv : gChan) if (kv.second.am) { sum += kv.second.amE; n++; }
    for (auto& kv : gChan) { Chan& C = kv.second; if (!C.am) { C.amG = 1; continue; } double w = sum > 1e-7 ? C.amE / sum : 1.0 / std::max(1, n); float tg = (float)std::sqrt(std::max(1e-6, w)); C.amG += (tg - C.amG) * (tg > C.amG ? 0.6f : 0.25f); } }
  // Gruppen: eigener Kanalzug, dann auf den Master
  for (int g = 0; g < MIX_G; g++) { Bus& B = gGrp[g]; if (!gGrpCfg[g].on) continue; B.st.process(B.buf.data(), N, B.lat); float gg = gGrpCfg[g].mute ? 0.f : fzdsp::db2g(gGrpCfg[g].gainDb) * B.duck; double lv = 0, lr = 0; for (size_t k = 0; k < n2; k++) { B.buf[k] *= gg; M[k] += B.buf[k]; double v = std::fabs(B.buf[k]); if (k & 1) lr = std::max(lr, v); else lv = std::max(lv, v); } B.lvl = std::max(std::max(lv, lr), B.lvl * 0.85); B.lvlL = std::max(lv, B.lvlL * 0.85); B.lvlR = std::max(lr, B.lvlR * 0.85); }
  // Ducking: wer spricht, pegelt seine Ziele leiser (wirkt ab dem nächsten Takt – 20 ms, unhörbar)
  std::map<int, float> want; auto duckFrom = [&](const fzdsp::StripCfg& c, double act) { if (!c.on || !c.duck) return; bool talk = fzdsp::g2db(act) > c.duckThr; float tg = talk ? fzdsp::db2g(c.duckDb) : 1.f; for (int t : c.duckTargets) { auto w = want.find(t); if (w == want.end() || tg < w->second) want[t] = tg; } };
  std::map<int, std::pair<double, double>> tm; auto times = [&](const fzdsp::StripCfg& c) { for (int t : c.duckTargets) { auto& p = tm[t]; p.first = std::max(p.first, c.duckAtk); p.second = std::max(p.second, c.duckRel); } };
  for (auto& kv : gChan) { duckFrom(kv.second.st.cfg, kv.second.st.activity); if (kv.second.st.cfg.duck) times(kv.second.st.cfg); }
  for (int g = 0; g < MIX_G; g++) { duckFrom(gGrp[g].st.cfg, gGrp[g].st.activity); if (gGrp[g].st.cfg.duck) times(gGrp[g].st.cfg); }
  double per = N / fzdsp::SR * 1000.0; auto step = [&](float& cur, int id) { auto w = want.find(id); float tg = w == want.end() ? 1.f : w->second; auto t = tm.find(id); double atk = t != tm.end() ? t->second.first : 150, rel = t != tm.end() ? t->second.second : 600;
    double ms = tg < cur ? atk : rel; double a = std::exp(-per / std::max(1.0, ms)); cur = (float)(tg + (cur - tg) * a); };
  for (auto& kv : gChan) step(kv.second.duck, kv.first); for (int g = 0; g < MIX_G; g++) step(gGrp[g].duck, BUS_G0 + g);
  // Aux-Wege: normale Mischung oder N-1 (alles außer einer Quelle)
  for (int a = 0; a < MIX_A; a++) { Bus& B = gAux[a]; const AuxCfg& ac = gAuxCfg[a];
    if (ac.n1 != -999 && ac.n1mode == 0) { auto c = gChan.find(ac.n1); for (size_t k = 0; k < n2; k++) B.buf[k] = gN1sum[k] - (c != gChan.end() && ac.n1 != gTalkSrc ? c->second.postNC[k] : 0.f); }
    B.st.process(B.buf.data(), N, B.lat); float ag = ac.on ? fzdsp::db2g(ac.gainDb) : 0.f; for (size_t k = 0; k < n2; k++) B.buf[k] *= ag;
    if (ac.talk) { auto t = gChan.find(gTalkSrc); float dm = fzdsp::db2g(gTalkDim); for (size_t k = 0; k < n2; k++) B.buf[k] = B.buf[k] * dm + (t != gChan.end() ? t->second.preNC[k] : 0.f); }   // Talkback: Mischung leiser, Regie klar drüber
    if (ac.n1 != -999) B.safe.run(B.buf.data(), N, -1.0, 80, B.grSafe, true); else B.grSafe = 0;   // Schutz-Limiter im Rückweg: beim Anrufer übersteuert nichts
    double lv = 0, lr = 0; for (int i = 0; i < N; i++) { float x = B.buf[2 * i] = std::max(-1.f, std::min(1.f, B.buf[2 * i])), y = B.buf[2 * i + 1] = std::max(-1.f, std::min(1.f, B.buf[2 * i + 1])); lv = std::max(lv, (double)std::fabs(x)); lr = std::max(lr, (double)std::fabs(y)); }
    B.lvl = std::max(std::max(lv, lr), B.lvl * 0.85); B.lvlL = std::max(lv, B.lvlL * 0.85); B.lvlR = std::max(lr, B.lvlR * 0.85); gAuxOut[a] = B.buf; }
  // Effekt-Rückwege: Hall und Delay nur als Effektsignal auf die Summe (nicht in N-1 – die Gegenstelle hört sich sonst als Echo)
  for (int r = 0; r < MIX_R; r++) { Fxr& F = gFxr[r]; const FxrCfg& fc = gFxrCfg[r]; if (!fc.on) { F.lvl *= 0.8; F.lvlL *= 0.8; F.lvlR *= 0.8; continue; }
    { bool any = false; for (float v : F.in) if (v != 0.f) { any = true; break; } F.quiet = any ? 0 : F.quiet + 1; }
    if (F.quiet > 600) { F.lvl *= 0.8; F.lvlL *= 0.8; F.lvlR *= 0.8; continue; }   // ca. 12 s ohne Send: Hall/Delay sind sicher ausgeklungen
    if (fc.type == 0) F.hall.run(F.in.data(), F.out.data(), N, fc.size, fc.pre, fc.damp); else F.dly.run(F.in.data(), F.out.data(), N, fc.time, fc.fb, fc.tone, fc.ping);
    float g = fc.mute ? 0.f : fzdsp::db2g(fc.gainDb); double lv = 0, lr = 0; for (int i = 0; i < N; i++) { float a = F.out[2 * i] *= g, b = F.out[2 * i + 1] *= g; M[2 * i] += a; M[2 * i + 1] += b; lv = std::max(lv, (double)std::fabs(a)); lr = std::max(lr, (double)std::fabs(b)); }
    F.lvl = std::max(std::max(lv, lr), F.lvl * 0.85); F.lvlL = std::max(lv, F.lvlL * 0.85); F.lvlR = std::max(lr, F.lvlR * 0.85); }
  // Master: Kompressor → Lautheit → True-Peak-Limiter, danach Auffüllen auf ganze Bilder (Laufzeitausgleich)
  if (masterFader != 1.f) for (size_t k = 0; k < n2; k++) M[k] *= masterFader;   // Master-Fader vor der Summen-Bearbeitung
  gMaster.process(M, N);
  int lmax = 0; for (auto& kv : gChan) { auto it = gChanCfg.find(kv.first); int g = it != gChanCfg.end() ? it->second.group : -1; lmax = std::max(lmax, kv.second.lat + (g >= 0 && g < MIX_G ? gGrp[g].lat : 0)); } gLatMax = lmax;
  // Laufzeitausgleich: Bild um so viele ganze Bilder verzögern, wie der Ton am nächsten dran ist (runden, nicht aufrunden).
  // Unter einem halben Bild (z. B. nur der Summen-Limiter mit 1,5 ms) bleibt das Bild unverzögert – sonst käme der Ton zu früh.
  // Bei ganzen Bildern wird der Ton genau auf die Bildverzögerung aufgefüllt; ist er etwas länger, bleibt der Rest (unter einem halben Bild).
  int total = lmax + gMaster.latency(), spf = std::max(1, N); gSpf = spf; int F = gMasterCfg.latComp && total > 0 ? (total + spf / 2) / spf : 0; gCompF = F; gCompSamples = total;
  gPostPad.set(F > 0 ? std::max(0, F * spf - total) : 0); for (int i = 0; i < N; i++) gPostPad.run(M[2 * i], M[2 * i + 1]);
  // Abhören: Summe – oder bei Solo nur die gesoloten Wege
  gMon.assign(M, M + n2);
  if (!gSolo.empty()) { std::fill(gMon.begin(), gMon.end(), 0.f);
    for (int id : gSolo) { if (id >= BUS_A0 && id < BUS_A0 + MIX_A) { const auto& b = gAux[id - BUS_A0].buf; if (b.size() == n2) for (size_t k = 0; k < n2; k++) gMon[k] += b[k]; continue; }
      if (id >= BUS_R0 && id < BUS_R0 + MIX_R) { const auto& b = gFxr[id - BUS_R0].out; if (b.size() == n2) for (size_t k = 0; k < n2; k++) gMon[k] += b[k]; continue; }
      if (id >= BUS_G0 && id < BUS_G0 + MIX_G) { const auto& b = gGrp[id - BUS_G0].buf; if (b.size() == n2) for (size_t k = 0; k < n2; k++) gMon[k] += b[k]; continue; }
      auto c = gChan.find(id); if (c == gChan.end() || c->second.pre.size() != n2) continue; const auto& v = gSoloMode == 1 ? c->second.post : c->second.pre; for (size_t k = 0; k < n2; k++) gMon[k] += v[k]; } }
  float mg = fzdsp::db2g(gMonDb + (gDim ? gDimDb : 0)); double ml = 0, mr = 0;
  for (int i = 0; i < N; i++) { float x = gMon[2 * i] = std::max(-1.f, std::min(1.f, gMon[2 * i] * mg)), y = gMon[2 * i + 1] = std::max(-1.f, std::min(1.f, gMon[2 * i + 1] * mg)); ml = std::max(ml, (double)std::fabs(x)); mr = std::max(mr, (double)std::fabs(y)); }
  gMonL = std::max(ml, gMonL * 0.85); gMonR = std::max(mr, gMonR * 0.85);
  specTick();
}

/* ---------- Steuerkanal ---------- */
static void stripFromJson(fzdsp::StripCfg& c, const JObj& o) {
  auto B = [&](const char* k, bool& v) { if (o.count(k)) v = jnum(o, k, 0) != 0; }; auto D = [&](const char* k, double& v) { if (o.count(k)) v = jnum(o, k, v); }; auto I = [&](const char* k, int& v) { if (o.count(k)) v = (int)jnum(o, k, v); };
  B("fxOn", c.on); B("hpf", c.hpf); D("hpfHz", c.hpfHz); B("gate", c.gate); D("gateThr", c.gateThr); D("gateRange", c.gateRange); I("nr", c.nr); D("nrAmt", c.nrAmt);
  B("deess", c.deess); D("deessHz", c.deessHz); D("deessThr", c.deessThr); D("deessMax", c.deessMax);
  B("eq", c.eq); D("eqLow", c.eqLow); D("eqLowHz", c.eqLowHz); D("eqMid", c.eqMid); D("eqMidHz", c.eqMidHz); D("eqMidQ", c.eqMidQ); D("eqPres", c.eqPres); D("eqPresHz", c.eqPresHz); D("eqHigh", c.eqHigh); D("eqHighHz", c.eqHighHz);
  B("comp", c.comp); D("cThr", c.cThr); D("cRatio", c.cRatio); D("cAtk", c.cAtk); D("cRel", c.cRel); D("cKnee", c.cKnee); D("cMake", c.cMake);
  I("fx", c.fx); D("fxAmt", c.fxAmt); D("pitchSemi", c.pitchSemi); B("lim", c.lim); D("limCeil", c.limCeil);
  B("duck", c.duck); D("duckDb", c.duckDb); D("duckAtk", c.duckAtk); D("duckRel", c.duckRel); D("duckThr", c.duckThr);
  if (o.count("peqOn")) c.peq = jnum(o, "peqOn", 0) != 0;
  { auto p = o.find("peq"); if (p != o.end()) for (size_t k = 0; k + 4 < p->second.a.size() && k / 5 < 6; k += 5) { auto& B = c.pb[k / 5]; B.on = p->second.a[k] != 0; B.type = (int)p->second.a[k + 1]; B.f = p->second.a[k + 2]; B.g = p->second.a[k + 3]; B.q = p->second.a[k + 4]; } }
  auto it = o.find("duckTargets"); if (it != o.end()) { c.duckTargets.clear(); for (double v : it->second.a) c.duckTargets.push_back((int)v); }
  { auto r = o.find("order"); if (r != o.end() && r->second.a.size() == 8) { int t[8]; bool seen[8] = {}; bool ok = true; for (int k = 0; k < 8; k++) { int v = (int)r->second.a[k]; if (v < 0 || v > 7 || seen[v]) { ok = false; break; } seen[v] = true; t[k] = v; } if (ok) for (int k = 0; k < 8; k++) c.ord[k] = t[k]; } }
  c.nr = std::max(0, std::min(2, c.nr)); c.fx = std::max(0, std::min(7, c.fx)); c.cRatio = std::max(1.0, std::min(30.0, c.cRatio)); }
static std::string stripJson(const fzdsp::StripCfg& c) { JW w; w.b("fxOn", c.on).b("hpf", c.hpf).n("hpfHz", c.hpfHz).b("gate", c.gate).n("gateThr", c.gateThr).n("gateRange", c.gateRange).n("nr", c.nr).n("nrAmt", c.nrAmt)
  .b("deess", c.deess).n("deessHz", c.deessHz).n("deessThr", c.deessThr).n("deessMax", c.deessMax).b("eq", c.eq).n("eqLow", c.eqLow).n("eqLowHz", c.eqLowHz).n("eqMid", c.eqMid).n("eqMidHz", c.eqMidHz).n("eqMidQ", c.eqMidQ)
  .n("eqPres", c.eqPres).n("eqPresHz", c.eqPresHz).n("eqHigh", c.eqHigh).n("eqHighHz", c.eqHighHz).b("comp", c.comp).n("cThr", c.cThr).n("cRatio", c.cRatio).n("cAtk", c.cAtk).n("cRel", c.cRel).n("cKnee", c.cKnee).n("cMake", c.cMake)
  .n("fx", c.fx).n("fxAmt", c.fxAmt).n("pitchSemi", c.pitchSemi).b("lim", c.lim).n("limCeil", c.limCeil).b("duck", c.duck).n("duckDb", c.duckDb).n("duckAtk", c.duckAtk).n("duckRel", c.duckRel).n("duckThr", c.duckThr);
  std::string t = "["; for (size_t i = 0; i < c.duckTargets.size(); i++) { if (i) t += ","; t += std::to_string(c.duckTargets[i]); } w.k("duckTargets").raw(t + "]");
  std::string p = "["; for (int k = 0; k < 6; k++) { if (k) p += ","; p += std::string(c.pb[k].on ? "1" : "0") + "," + std::to_string(c.pb[k].type) + "," + jn(c.pb[k].f) + "," + jn(c.pb[k].g) + "," + jn(c.pb[k].q); } w.b("peqOn", c.peq).k("peq").raw(p + "]"); std::string od = "["; for (int k = 0; k < 8; k++) { if (k) od += ","; od += std::to_string(c.ord[k]); } w.k("order").raw(od + "]"); return w.done(); }
static std::string mixHandle(const std::string& cmd, const JObj& o) {
  auto db = [](double v) { return std::lround(fzdsp::g2db(v) * 10) / 10.0; };
  if (cmd == "strip") {   // src, Filter-Felder direkt (fxOn, hpf, gate …), group, send[4] (dB), pre[4] (0/1), name
    int src = (int)jnum(o, "src", -1); std::lock_guard<std::mutex> l(gMixM); ChanCfg& C = gChanCfg[src];
    stripFromJson(C.fx, o);
    if (o.count("group")) C.group = std::max(-1, std::min(MIX_G - 1, (int)jnum(o, "group", -1)));
    auto s = o.find("send"); if (s != o.end()) for (size_t a = 0; a < s->second.a.size() && a < MIX_A; a++) C.send[a] = (float)std::max(-90.0, std::min(10.0, s->second.a[a]));
    auto p = o.find("pre"); if (p != o.end()) for (size_t a = 0; a < p->second.a.size() && a < MIX_A; a++) C.pre[a] = p->second.a[a] != 0;
    auto fs = o.find("fxs"); if (fs != o.end()) for (size_t r = 0; r < fs->second.a.size() && r < (size_t)MIX_R; r++) C.fxs[r] = (float)std::max(-90.0, std::min(10.0, fs->second.a[r]));
    auto F = [&](const char* k, float& v, double lo, double hi) { if (o.count(k)) v = (float)std::max(lo, std::min(hi, jnum(o, k, v))); };
    F("trim", C.trim, -24, 24); if (o.count("am")) C.am = jnum(o, "am", 0) != 0; F("pan", C.pan, -1, 1); F("vca", C.vca, -90, 12); if (o.count("phase")) C.phase = jnum(o, "phase", 0) != 0; if (o.count("mode")) C.mode = std::max(0, std::min(3, (int)jnum(o, "mode", 0))); if (o.count("mgMute")) C.mgMute = jnum(o, "mgMute", 0) != 0;
    if (o.count("name")) C.name = jstr(o, "name"); C.ver++; return JW().b("ok", true).n("src", src).n("lat", fzdsp::stripLatency(C.fx, gRnnAvail())).done(); }
  if (cmd == "bus") {   // bus: 9001–9004 Gruppe, 9101–9104 Aux; name, on, gain, mute, n1, Filter-Felder flach (nicht „id“ – das ist die Auftragsnummer des Steuerkanals)
    int id = (int)jnum(o, "bus", 0); std::lock_guard<std::mutex> l(gMixM);
    if (id >= BUS_G0 && id < BUS_G0 + MIX_G) { GrpCfg& G = gGrpCfg[id - BUS_G0]; if (o.count("name")) G.name = jstr(o, "name"); if (o.count("on")) G.on = jnum(o, "on", 1) != 0; if (o.count("gain")) G.gainDb = (float)jnum(o, "gain", 0); if (o.count("mute")) G.mute = jnum(o, "mute", 0) != 0;
      stripFromJson(G.fx, o); G.ver++; }
    else if (id >= BUS_A0 && id < BUS_A0 + MIX_A) { AuxCfg& A = gAuxCfg[id - BUS_A0]; if (o.count("name")) A.name = jstr(o, "name"); if (o.count("on")) A.on = jnum(o, "on", 1) != 0; if (o.count("gain")) A.gainDb = (float)jnum(o, "gain", 0); if (o.count("n1")) A.n1 = (int)jnum(o, "n1", -999); if (o.count("n1mode")) A.n1mode = jnum(o, "n1mode", 0) != 0; if (o.count("talk")) A.talk = jnum(o, "talk", 0) != 0;
      stripFromJson(A.fx, o); A.ver++; }
    else if (id >= BUS_R0 && id < BUS_R0 + MIX_R) { FxrCfg& F = gFxrCfg[id - BUS_R0]; auto D = [&](const char* k, double& v, double lo, double hi) { if (o.count(k)) v = std::max(lo, std::min(hi, jnum(o, k, v))); };
      if (o.count("name")) F.name = jstr(o, "name"); if (o.count("on")) F.on = jnum(o, "on", 1) != 0; if (o.count("gain")) F.gainDb = (float)std::max(-90.0, std::min(10.0, jnum(o, "gain", 0))); if (o.count("mute")) F.mute = jnum(o, "mute", 0) != 0;
      if (o.count("type")) F.type = jnum(o, "type", 0) != 0; D("size", F.size, 0, 1); D("pre", F.pre, 0, 250); D("damp", F.damp, 0, 1); D("time", F.time, 10, 2000); D("fb", F.fb, 0, 0.92); D("tone", F.tone, 800, 16000); if (o.count("ping")) F.ping = jnum(o, "ping", 1) != 0; }
    else return JW().b("ok", false).t("error", "Bus 9001–9004 (Gruppe), 9101–9104 (Aux) oder 9201–9202 (Effekt)").done();
    return JW().b("ok", true).done(); }
  if (cmd == "mastercfg") { std::lock_guard<std::mutex> l(gMixM);
    auto B = [&](const char* k, bool& v) { if (o.count(k)) v = jnum(o, k, 0) != 0; }; auto D = [&](const char* k, double& v) { if (o.count(k)) v = jnum(o, k, v); };
    B("comp", gMasterCfg.comp); D("cThr", gMasterCfg.cThr); D("cRatio", gMasterCfg.cRatio); D("cAtk", gMasterCfg.cAtk); D("cRel", gMasterCfg.cRel); D("cMake", gMasterCfg.cMake);
    B("agc", gMasterCfg.agc); D("target", gMasterCfg.target); D("agcMax", gMasterCfg.agcMax); B("lim", gMasterCfg.lim); D("ceil", gMasterCfg.ceil); B("latComp", gMasterCfg.latComp);
    if (jnum(o, "loudReset", 0)) gMaster.loud.reset(); gMasterVer++; return JW().b("ok", true).done(); }
  if (cmd == "solo") {   // ids: Liste der gesoloten Wege (Kanäle, 9001+ Gruppen, 9101+ Aux), leer = aus; mode 0 PFL, 1 AFL; monDb, dim, dimDb
    std::lock_guard<std::mutex> l(gMixM); auto it = o.find("ids"); if (it != o.end()) { gSolo.clear(); for (double v : it->second.a) gSolo.insert((int)v); }
    if (o.count("mode")) gSoloMode = jnum(o, "mode", 0) != 0; if (o.count("monDb")) gMonDb = (float)std::max(-90.0, std::min(12.0, jnum(o, "monDb", 0))); if (o.count("dim")) gDim = jnum(o, "dim", 0) != 0; if (o.count("dimDb")) gDimDb = (float)jnum(o, "dimDb", -20);
    return JW().b("ok", true).n("n", (double)gSolo.size()).done(); }
  if (cmd == "talk") {   // src: Talkback-Mikro (-999 = keins), dimDb: wie weit die Mischung im Rückweg leiser wird
    std::lock_guard<std::mutex> l(gMixM); if (o.count("src")) gTalkSrc = (int)jnum(o, "src", -999); if (o.count("dimDb")) gTalkDim = (float)std::max(-60.0, std::min(0.0, jnum(o, "dimDb", -20))); return JW().b("ok", true).done(); }
  if (cmd == "spec") { std::lock_guard<std::mutex> l(gMixM); int s2 = (int)jnum(o, "src", -999); if (s2 != gSpecSrc) { gSpecSrc = s2; gSpecBuf.clear(); gSpec.clear(); }
    std::string a = "["; for (size_t k = 0; k < gSpec.size(); k++) { if (k) a += ","; a += std::to_string((int)std::lround(gSpec[k])); } return JW().b("ok", true).n("src", gSpecSrc).k("spec").raw(a + "]").done(); }
  if (cmd == "mixstate") { std::lock_guard<std::mutex> l(gMixM); std::string a = "["; bool f = true;
    for (auto& kv : gChan) { const Chan& C = kv.second; auto it = gChanCfg.find(kv.first); if (!f) a += ","; f = false; JW w; w.n("src", kv.first).n("lvl", db(C.lvl)).n("lvlL", db(C.lvlL)).n("lvlR", db(C.lvlR)).n("in", db(C.lvlIn)).n("gate", C.st.grGate).n("deess", C.st.grDe).n("comp", C.st.grComp).n("lim", C.st.grLim).n("duck", db(C.duck)).n("lat", C.lat).n("amG", C.am ? db(C.amG) : 0);
      if (it != gChanCfg.end()) { const ChanCfg& c = it->second; w.t("name", c.name).n("group", c.group).n("trim", c.trim).b("phase", c.phase).n("mode", c.mode).n("pan", c.pan).n("vca", c.vca).b("mgMute", c.mgMute).b("am", c.am); std::string s = "[", p = "["; for (int q = 0; q < MIX_A; q++) { if (q) { s += ","; p += ","; } s += jn(c.send[q]); p += c.pre[q] ? "true" : "false"; } w.k("send").raw(s + "]").k("pre").raw(p + "]").k("fxs").raw("[" + jn(c.fxs[0]) + "," + jn(c.fxs[1]) + "]").k("fx").raw(stripJson(c.fx)); }
      a += w.done(); }
    std::string g = "["; for (int q = 0; q < MIX_G; q++) { if (q) g += ","; g += JW().n("id", BUS_G0 + q).t("name", gGrpCfg[q].name).b("on", gGrpCfg[q].on).n("gain", gGrpCfg[q].gainDb).b("mute", gGrpCfg[q].mute).n("lvl", db(gGrp[q].lvl)).n("lvlL", db(gGrp[q].lvlL)).n("lvlR", db(gGrp[q].lvlR)).n("comp", gGrp[q].st.grComp).n("duck", db(gGrp[q].duck)).n("lat", gGrp[q].lat).k("fx").raw(stripJson(gGrpCfg[q].fx)).done(); }
    std::string x = "["; for (int q = 0; q < MIX_A; q++) { if (q) x += ","; x += JW().n("id", BUS_A0 + q).t("name", gAuxCfg[q].name).b("on", gAuxCfg[q].on).n("gain", gAuxCfg[q].gainDb).n("n1", gAuxCfg[q].n1).n("n1mode", gAuxCfg[q].n1mode).b("talk", gAuxCfg[q].talk).n("lvl", db(gAux[q].lvl)).n("lvlL", db(gAux[q].lvlL)).n("lvlR", db(gAux[q].lvlR)).n("safe", gAux[q].grSafe).k("fx").raw(stripJson(gAuxCfg[q].fx)).done(); }
    const fzdsp::Loudness& L = gMaster.loud; const fzdsp::MasterCfg& m = gMasterCfg;
    std::string ms = JW().b("comp", m.comp).n("cThr", m.cThr).n("cRatio", m.cRatio).n("cMake", m.cMake).b("agc", m.agc).n("target", m.target).n("agcMax", m.agcMax).b("lim", m.lim).n("ceil", m.ceil).b("latComp", m.latComp)
      .n("M", std::lround(L.M * 10) / 10.0).n("S", std::lround(L.S * 10) / 10.0).n("I", std::lround(L.I * 10) / 10.0).n("tp", db(L.tp)).n("agcGain", std::lround(gMaster.agcG * 10) / 10.0).n("grComp", gMaster.grComp).n("grLim", gMaster.grLim)
      .n("latMs", std::lround(gCompSamples / 48.0 * 10) / 10.0).n("compFrames", gCompF.load()).n("mlat", gMaster.latency()).n("spf", gSpf).done();
    std::string fr = "["; for (int q = 0; q < MIX_R; q++) { const FxrCfg& F = gFxrCfg[q]; if (q) fr += ","; fr += JW().n("id", BUS_R0 + q).t("name", F.name).b("on", F.on).n("gain", F.gainDb).b("mute", F.mute).n("type", F.type).n("size", F.size).n("pre", F.pre).n("damp", F.damp).n("time", F.time).n("fb", F.fb).n("tone", F.tone).b("ping", F.ping).n("lvl", db(gFxr[q].lvl)).n("lvlL", db(gFxr[q].lvlL)).n("lvlR", db(gFxr[q].lvlR)).done(); }
    std::string so = "["; { bool f2 = true; for (int id : gSolo) { if (!f2) so += ","; f2 = false; so += std::to_string(id); } } so += "]";
    std::string mon = JW().k("solo").raw(so).n("mode", gSoloMode).n("monDb", gMonDb).b("dim", gDim).n("L", db(gMonL)).n("R", db(gMonR)).n("talkSrc", gTalkSrc).n("talkDim", gTalkDim).done();
    return JW().b("ok", true).b("rnnoise", gRnnAvail()).k("mon").raw(mon).k("chans").raw(a + "]").k("groups").raw(g + "]").k("aux").raw(x + "]").k("fxr").raw(fr + "]").k("master").raw(ms).done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
