/* ===== Mischpult der Videomaschine: Kanäle → (Subgruppen) → Master, Aux-Wege, N-1, Ducking, Laufzeitausgleich =====
   Aufbau wie ein Broadcast-Pult (Fairlight/ATEM): jede Quelle hat einen Kanalzug; Routing auf Master oder Gruppe 1–4;
   Sends auf Aux 1–4 (vor/nach Fader); Aux im Modus N-1 bekommt alles außer einer Quelle (für Videocalls).
   Läuft im Takt-Faden; Einstellungen kommen über den Steuerkanal (kurz gesperrt mit gMixM). */
#pragma once
#include "dsp.h"
static const int MIX_G = 4, MIX_A = 4, BUS_G0 = 9001, BUS_A0 = 9101;   // Ziele für Ducking: Gruppen 9001–9004, Aux 9101–9104
struct ChanCfg { fzdsp::StripCfg fx; int group = -1; float send[MIX_A] = {-90, -90, -90, -90}; bool pre[MIX_A] = {}; std::string name; int ver = 0; };
struct AuxCfg { std::string name; int n1 = -999; bool on = true; float gainDb = 0; fzdsp::StripCfg fx; int ver = 0; };   // n1: Quelle, die fehlt (-999 = normaler Aux)
struct GrpCfg { std::string name; bool on = true; float gainDb = 0; bool mute = false; fzdsp::StripCfg fx; int ver = 0; };
struct Chan { fzdsp::Strip st; int ver = -1; std::vector<float> pre, post; bool used = false; float duck = 1; double lvl = 0; int lat = 0; };
struct Bus { fzdsp::Strip st; int ver = -1; std::vector<float> buf; double lvl = 0, lvlR = 0; float duck = 1; int lat = 0; };
static std::mutex gMixM;
static std::map<int, ChanCfg> gChanCfg; static GrpCfg gGrpCfg[MIX_G]; static AuxCfg gAuxCfg[MIX_A]; static fzdsp::MasterCfg gMasterCfg; static int gMasterVer = 0;
static std::map<int, Chan> gChan; static Bus gGrp[MIX_G], gAux[MIX_A]; static fzdsp::Master gMaster; static fzdsp::Delay gPostPad; static std::vector<float> gN1sum;
static int gCompSamples = 0, gLatMax = 0;
static std::vector<float> gAuxOut[MIX_A];   // fertige Aux-Mischungen dieses Takts (für ASIO/Windows-Ausgänge)
static bool gRnnAvail() {
#ifdef FZ_RNNOISE
  return true;
#else
  return false;
#endif
}

/* Quelle in den Mischer: raw = vor Fader (nach Kanal-Delay), gain = Fader × Mute × Ton-folgt-Bild */
static void busIn(int src, const float* raw, int N, float gain) {
  Chan& C = gChan[src]; C.used = true; size_t n2 = (size_t)N * 2;
  { std::lock_guard<std::mutex> l(gMixM); auto it = gChanCfg.find(src); if (it != gChanCfg.end() && it->second.ver != C.ver) { C.st.cfg = it->second.fx; C.st.prep(); C.ver = it->second.ver; C.lat = fzdsp::stripLatency(C.st.cfg, gRnnAvail()); C.st.lat = C.lat; } }
  C.pre.assign(raw, raw + n2); int g = -1; { std::lock_guard<std::mutex> l(gMixM); auto it = gChanCfg.find(src); if (it != gChanCfg.end()) g = it->second.group; }
  int pathLat = C.lat + (g >= 0 && g < MIX_G ? gGrp[g].lat : 0);
  C.st.process(C.pre.data(), N, gMasterCfg.latComp ? gLatMax - pathLat + C.lat : C.lat);   // Laufzeitausgleich: auf die langsamste Spur auffüllen
  C.post.resize(n2); float dg = C.duck; for (size_t k = 0; k < n2; k++) C.post[k] = C.pre[k] * gain * dg; double lv = 0; for (float v : C.post) lv = std::max(lv, (double)std::fabs(v)); C.lvl = std::max(lv, C.lvl * 0.85); }

/* Nach allen Quellen: Gruppen, Ducking, Master, Aux und N-1 */
static void busFinish(float* M, int N, float masterFader) {
  size_t n2 = (size_t)N * 2; std::lock_guard<std::mutex> l(gMixM);
  for (int g = 0; g < MIX_G; g++) { gGrp[g].buf.assign(n2, 0.f); if (gGrpCfg[g].ver != gGrp[g].ver) { gGrp[g].st.cfg = gGrpCfg[g].fx; gGrp[g].st.prep(); gGrp[g].ver = gGrpCfg[g].ver; gGrp[g].lat = fzdsp::stripLatency(gGrp[g].st.cfg, gRnnAvail()); } }
  for (int a = 0; a < MIX_A; a++) { gAux[a].buf.assign(n2, 0.f); if (gAuxCfg[a].ver != gAux[a].ver) { gAux[a].st.cfg = gAuxCfg[a].fx; gAux[a].st.prep(); gAux[a].ver = gAuxCfg[a].ver; } }
  if (gMasterVer >= 0) gMaster.cfg = gMasterCfg;
  gN1sum.assign(n2, 0.f); std::fill(M, M + n2, 0.f);
  // Kanäle verteilen
  for (auto& kv : gChan) { Chan& C = kv.second; if (!C.used) { C.lvl *= 0.8; C.st.activity = 0; continue; }   /* Quelle ist weg (Clip entladen, Testton aus): gilt als still – Ducking gibt frei */ C.used = false; auto it = gChanCfg.find(kv.first); const ChanCfg* cf = it != gChanCfg.end() ? &it->second : nullptr;
    int g = cf ? cf->group : -1; float* dst = g >= 0 && g < MIX_G && gGrpCfg[g].on ? gGrp[g].buf.data() : M; for (size_t k = 0; k < n2; k++) dst[k] += C.post[k];
    for (size_t k = 0; k < n2; k++) gN1sum[k] += C.post[k];
    if (cf) for (int a = 0; a < MIX_A; a++) { if (cf->send[a] <= -89) continue; float sg = fzdsp::db2g(cf->send[a]); const std::vector<float>& s = cf->pre[a] ? C.pre : C.post; for (size_t k = 0; k < n2; k++) gAux[a].buf[k] += s[k] * sg; } }
  // Gruppen: eigener Kanalzug, dann auf den Master
  for (int g = 0; g < MIX_G; g++) { Bus& B = gGrp[g]; if (!gGrpCfg[g].on) continue; B.st.process(B.buf.data(), N, B.lat); float gg = gGrpCfg[g].mute ? 0.f : fzdsp::db2g(gGrpCfg[g].gainDb) * B.duck; double lv = 0; for (size_t k = 0; k < n2; k++) { B.buf[k] *= gg; M[k] += B.buf[k]; lv = std::max(lv, (double)std::fabs(B.buf[k])); } B.lvl = std::max(lv, B.lvl * 0.85); }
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
    if (ac.n1 != -999) { auto c = gChan.find(ac.n1); for (size_t k = 0; k < n2; k++) B.buf[k] = gN1sum[k] - (c != gChan.end() ? c->second.post[k] : 0.f); }
    B.st.process(B.buf.data(), N, B.lat); float ag = ac.on ? fzdsp::db2g(ac.gainDb) : 0.f; double lv = 0; for (size_t k = 0; k < n2; k++) { B.buf[k] = std::max(-1.f, std::min(1.f, B.buf[k] * ag)); lv = std::max(lv, (double)std::fabs(B.buf[k])); } B.lvl = std::max(lv, B.lvl * 0.85); gAuxOut[a] = B.buf; }
  // Master: Kompressor → Lautheit → True-Peak-Limiter, danach Auffüllen auf ganze Bilder (Laufzeitausgleich)
  if (masterFader != 1.f) for (size_t k = 0; k < n2; k++) M[k] *= masterFader;   // Master-Fader vor der Summen-Bearbeitung
  gMaster.process(M, N);
  int lmax = 0; for (auto& kv : gChan) { auto it = gChanCfg.find(kv.first); int g = it != gChanCfg.end() ? it->second.group : -1; lmax = std::max(lmax, kv.second.lat + (g >= 0 && g < MIX_G ? gGrp[g].lat : 0)); } gLatMax = lmax;
  // Laufzeitausgleich: Bild um so viele ganze Bilder verzögern, wie der Ton am nächsten dran ist (runden, nicht aufrunden).
  // Unter einem halben Bild (z. B. nur der Summen-Limiter mit 1,5 ms) bleibt das Bild unverzögert – sonst käme der Ton zu früh.
  // Bei ganzen Bildern wird der Ton genau auf die Bildverzögerung aufgefüllt; ist er etwas länger, bleibt der Rest (unter einem halben Bild).
  int total = lmax + gMaster.latency(), spf = std::max(1, N); int F = gMasterCfg.latComp && total > 0 ? (total + spf / 2) / spf : 0; gCompF = F; gCompSamples = total;
  gPostPad.set(F > 0 ? std::max(0, F * spf - total) : 0); for (int i = 0; i < N; i++) gPostPad.run(M[2 * i], M[2 * i + 1]);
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
  auto it = o.find("duckTargets"); if (it != o.end()) { c.duckTargets.clear(); for (double v : it->second.a) c.duckTargets.push_back((int)v); }
  c.nr = std::max(0, std::min(2, c.nr)); c.fx = std::max(0, std::min(7, c.fx)); c.cRatio = std::max(1.0, std::min(30.0, c.cRatio)); }
static std::string stripJson(const fzdsp::StripCfg& c) { JW w; w.b("fxOn", c.on).b("hpf", c.hpf).n("hpfHz", c.hpfHz).b("gate", c.gate).n("gateThr", c.gateThr).n("gateRange", c.gateRange).n("nr", c.nr).n("nrAmt", c.nrAmt)
  .b("deess", c.deess).n("deessHz", c.deessHz).n("deessThr", c.deessThr).n("deessMax", c.deessMax).b("eq", c.eq).n("eqLow", c.eqLow).n("eqLowHz", c.eqLowHz).n("eqMid", c.eqMid).n("eqMidHz", c.eqMidHz).n("eqMidQ", c.eqMidQ)
  .n("eqPres", c.eqPres).n("eqPresHz", c.eqPresHz).n("eqHigh", c.eqHigh).n("eqHighHz", c.eqHighHz).b("comp", c.comp).n("cThr", c.cThr).n("cRatio", c.cRatio).n("cAtk", c.cAtk).n("cRel", c.cRel).n("cKnee", c.cKnee).n("cMake", c.cMake)
  .n("fx", c.fx).n("fxAmt", c.fxAmt).n("pitchSemi", c.pitchSemi).b("lim", c.lim).n("limCeil", c.limCeil).b("duck", c.duck).n("duckDb", c.duckDb).n("duckAtk", c.duckAtk).n("duckRel", c.duckRel).n("duckThr", c.duckThr);
  std::string t = "["; for (size_t i = 0; i < c.duckTargets.size(); i++) { if (i) t += ","; t += std::to_string(c.duckTargets[i]); } w.k("duckTargets").raw(t + "]"); return w.done(); }
static std::string mixHandle(const std::string& cmd, const JObj& o) {
  auto db = [](double v) { return std::lround(fzdsp::g2db(v) * 10) / 10.0; };
  if (cmd == "strip") {   // src, Filter-Felder direkt (fxOn, hpf, gate …), group, send[4] (dB), pre[4] (0/1), name
    int src = (int)jnum(o, "src", -1); std::lock_guard<std::mutex> l(gMixM); ChanCfg& C = gChanCfg[src];
    stripFromJson(C.fx, o);
    if (o.count("group")) C.group = std::max(-1, std::min(MIX_G - 1, (int)jnum(o, "group", -1)));
    auto s = o.find("send"); if (s != o.end()) for (size_t a = 0; a < s->second.a.size() && a < MIX_A; a++) C.send[a] = (float)std::max(-90.0, std::min(10.0, s->second.a[a]));
    auto p = o.find("pre"); if (p != o.end()) for (size_t a = 0; a < p->second.a.size() && a < MIX_A; a++) C.pre[a] = p->second.a[a] != 0;
    if (o.count("name")) C.name = jstr(o, "name"); C.ver++; return JW().b("ok", true).n("src", src).n("lat", fzdsp::stripLatency(C.fx, gRnnAvail())).done(); }
  if (cmd == "bus") {   // bus: 9001–9004 Gruppe, 9101–9104 Aux; name, on, gain, mute, n1, Filter-Felder flach (nicht „id“ – das ist die Auftragsnummer des Steuerkanals)
    int id = (int)jnum(o, "bus", 0); std::lock_guard<std::mutex> l(gMixM);
    if (id >= BUS_G0 && id < BUS_G0 + MIX_G) { GrpCfg& G = gGrpCfg[id - BUS_G0]; if (o.count("name")) G.name = jstr(o, "name"); if (o.count("on")) G.on = jnum(o, "on", 1) != 0; if (o.count("gain")) G.gainDb = (float)jnum(o, "gain", 0); if (o.count("mute")) G.mute = jnum(o, "mute", 0) != 0;
      stripFromJson(G.fx, o); G.ver++; }
    else if (id >= BUS_A0 && id < BUS_A0 + MIX_A) { AuxCfg& A = gAuxCfg[id - BUS_A0]; if (o.count("name")) A.name = jstr(o, "name"); if (o.count("on")) A.on = jnum(o, "on", 1) != 0; if (o.count("gain")) A.gainDb = (float)jnum(o, "gain", 0); if (o.count("n1")) A.n1 = (int)jnum(o, "n1", -999);
      stripFromJson(A.fx, o); A.ver++; }
    else return JW().b("ok", false).t("error", "Bus 9001–9004 (Gruppe) oder 9101–9104 (Aux)").done();
    return JW().b("ok", true).done(); }
  if (cmd == "mastercfg") { std::lock_guard<std::mutex> l(gMixM);
    auto B = [&](const char* k, bool& v) { if (o.count(k)) v = jnum(o, k, 0) != 0; }; auto D = [&](const char* k, double& v) { if (o.count(k)) v = jnum(o, k, v); };
    B("comp", gMasterCfg.comp); D("cThr", gMasterCfg.cThr); D("cRatio", gMasterCfg.cRatio); D("cAtk", gMasterCfg.cAtk); D("cRel", gMasterCfg.cRel); D("cMake", gMasterCfg.cMake);
    B("agc", gMasterCfg.agc); D("target", gMasterCfg.target); D("agcMax", gMasterCfg.agcMax); B("lim", gMasterCfg.lim); D("ceil", gMasterCfg.ceil); B("latComp", gMasterCfg.latComp);
    if (jnum(o, "loudReset", 0)) gMaster.loud.reset(); gMasterVer++; return JW().b("ok", true).done(); }
  if (cmd == "mixstate") { std::lock_guard<std::mutex> l(gMixM); std::string a = "["; bool f = true;
    for (auto& kv : gChan) { const Chan& C = kv.second; auto it = gChanCfg.find(kv.first); if (!f) a += ","; f = false; JW w; w.n("src", kv.first).n("lvl", db(C.lvl)).n("in", db(C.st.lvlIn)).n("gate", C.st.grGate).n("deess", C.st.grDe).n("comp", C.st.grComp).n("lim", C.st.grLim).n("duck", db(C.duck)).n("lat", C.lat);
      if (it != gChanCfg.end()) { const ChanCfg& c = it->second; w.t("name", c.name).n("group", c.group); std::string s = "[", p = "["; for (int q = 0; q < MIX_A; q++) { if (q) { s += ","; p += ","; } s += jn(c.send[q]); p += c.pre[q] ? "true" : "false"; } w.k("send").raw(s + "]").k("pre").raw(p + "]").k("fx").raw(stripJson(c.fx)); }
      a += w.done(); }
    std::string g = "["; for (int q = 0; q < MIX_G; q++) { if (q) g += ","; g += JW().n("id", BUS_G0 + q).t("name", gGrpCfg[q].name).b("on", gGrpCfg[q].on).n("gain", gGrpCfg[q].gainDb).b("mute", gGrpCfg[q].mute).n("lvl", db(gGrp[q].lvl)).n("comp", gGrp[q].st.grComp).n("duck", db(gGrp[q].duck)).k("fx").raw(stripJson(gGrpCfg[q].fx)).done(); }
    std::string x = "["; for (int q = 0; q < MIX_A; q++) { if (q) x += ","; x += JW().n("id", BUS_A0 + q).t("name", gAuxCfg[q].name).b("on", gAuxCfg[q].on).n("gain", gAuxCfg[q].gainDb).n("n1", gAuxCfg[q].n1).n("lvl", db(gAux[q].lvl)).k("fx").raw(stripJson(gAuxCfg[q].fx)).done(); }
    const fzdsp::Loudness& L = gMaster.loud; const fzdsp::MasterCfg& m = gMasterCfg;
    std::string ms = JW().b("comp", m.comp).n("cThr", m.cThr).n("cRatio", m.cRatio).n("cMake", m.cMake).b("agc", m.agc).n("target", m.target).n("agcMax", m.agcMax).b("lim", m.lim).n("ceil", m.ceil).b("latComp", m.latComp)
      .n("M", std::lround(L.M * 10) / 10.0).n("S", std::lround(L.S * 10) / 10.0).n("I", std::lround(L.I * 10) / 10.0).n("tp", db(L.tp)).n("agcGain", std::lround(gMaster.agcG * 10) / 10.0).n("grComp", gMaster.grComp).n("grLim", gMaster.grLim)
      .n("latMs", std::lround(gCompSamples / 48.0 * 10) / 10.0).n("compFrames", gCompF.load()).done();
    return JW().b("ok", true).b("rnnoise", gRnnAvail()).k("chans").raw(a + "]").k("groups").raw(g + "]").k("aux").raw(x + "]").k("master").raw(ms).done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
