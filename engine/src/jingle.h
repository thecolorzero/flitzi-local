/* ===== Jingle-Palette: Tondateien im Speicher, auf Knopfdruck sofort ab (wie eine Cart Wall im Radio) =====
   27 Plätze (3 Bänke × 9). Datei wird beim Laden ganz in den Speicher dekodiert (48 kHz Stereo) – Abspielen braucht dann keine Platte und kein Warten.
   Beim Laden: Lautheit nach EBU R128 messen (Angleich auf −23 LUFS), Stille am Anfang finden, Wellenform für die Anzeige.
   Abspielen läuft im Takt der Maschine und geht über einen eigenen Kanal (Quelle 5000) ins Mischpult – Fader, Ducking, Szenen gelten wie überall. */
#pragma once
static const int SRC_JIN = 5000, JIN_N = 27;
struct Jingle {
  // Einstellungen
  std::string file, name; int mode = 0;   // 0 einmal, 1 Schleife, 2 solange gedrückt
  int again = 1;   // nochmal drücken: 0 neu starten, 1 ausblenden, 2 stopp
  double fin = 0, fout = 2, gainDb = 0, start = -1, end = 0; bool excl = true, normOn = true;   // start −1 = automatisch (Stille weg), end 0 = bis Dateiende
  // Inhalt
  std::vector<float> s; double dur = 0, autoStart = 0; float norm = 0; std::vector<int> wave; int state = 0; std::string err; int gen = 0;   // state: 0 leer, 1 lädt, 2 bereit, 3 Fehler
  // Laufzeit
  bool play = false; size_t pos = 0; float env = 0, envT = 0, envStep = 0; };
static Jingle gJin[JIN_N]; static std::mutex gJinM; static float gJinVol = 1; static bool gJinMute = false; static bool gJinAny = false;

static void jinDecode(int k, std::string file, int gen) {
  std::vector<float> out; std::string err; double dur = 0;
  AVFormatContext* fc = nullptr;
  if (avformat_open_input(&fc, file.c_str(), nullptr, nullptr) < 0) err = "Datei lässt sich nicht öffnen";
  else if (avformat_find_stream_info(fc, nullptr) < 0) err = "Datei unlesbar";
  int ai = err.empty() ? av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) : -1; if (err.empty() && ai < 0) err = "Kein Ton in der Datei";
  AVCodecContext* ac = nullptr; SwrContext* swr = nullptr;
  if (err.empty()) { const AVCodec* cd = avcodec_find_decoder(fc->streams[ai]->codecpar->codec_id); ac = cd ? avcodec_alloc_context3(cd) : nullptr;
    if (!ac || avcodec_parameters_to_context(ac, fc->streams[ai]->codecpar) < 0 || avcodec_open2(ac, cd, nullptr) < 0) err = "Ton-Format wird nicht unterstützt";
    else { AVChannelLayout outL; av_channel_layout_default(&outL, 2); AVChannelLayout inL; if (ac->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &ac->ch_layout); else av_channel_layout_default(&inL, 2);
      if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, 48000, &inL, ac->sample_fmt, ac->sample_rate, 0, nullptr) < 0 || swr_init(swr) < 0) err = "Ton lässt sich nicht umrechnen"; av_channel_layout_uninit(&inL); } }
  if (err.empty()) { AVPacket* pk = av_packet_alloc(); AVFrame* f = av_frame_alloc(); const size_t MAXS = (size_t)48000 * 2 * 60 * 15;   // höchstens 15 Minuten
    auto drain = [&]() { while (avcodec_receive_frame(ac, f) == 0) { int maxOut = swr_get_out_samples(swr, f->nb_samples) + 64; size_t o0 = out.size(); out.resize(o0 + (size_t)maxOut * 2); uint8_t* op[1] = {(uint8_t*)(out.data() + o0)};
        int got = swr_convert(swr, op, maxOut, (const uint8_t**)f->extended_data, f->nb_samples); out.resize(o0 + (size_t)std::max(0, got) * 2); } };
    while (av_read_frame(fc, pk) >= 0 && out.size() < MAXS) { if (pk->stream_index == ai && avcodec_send_packet(ac, pk) >= 0) drain(); av_packet_unref(pk); }
    avcodec_send_packet(ac, nullptr); drain(); av_packet_free(&pk); av_frame_free(&f); if (out.size() < 96) err = "Datei ist leer"; }
  if (swr) swr_free(&swr); if (ac) avcodec_free_context(&ac); if (fc) avformat_close_input(&fc);
  // Messen: Lautheit, Stille am Anfang, Wellenform
  float norm = 0; double autoStart = 0; std::vector<int> wave;
  if (err.empty()) { size_t n = out.size() / 2; dur = n / 48000.0; fzdsp::Loudness L; const size_t B = 4800; for (size_t i = 0; i < n; i += B) L.run(out.data() + i * 2, (int)std::min(B, n - i));
    double I = L.I; if (I <= -69) { double e = 0; for (float v : out) e += (double)v * v; I = e > 0 ? -0.691 + 10 * std::log10(e / n) : -70; }   // sehr kurz: Energie statt Torschaltung
    norm = I > -69 ? (float)std::max(-20.0, std::min(20.0, -23.0 - I)) : 0.f;
    float th = fzdsp::db2g(-50); for (size_t i = 0; i < n; i++) if (std::fabs(out[2 * i]) > th || std::fabs(out[2 * i + 1]) > th) { autoStart = std::max(0.0, i / 48000.0 - 0.01); break; }
    wave.assign(200, 0); for (size_t i = 0; i < n; i++) { int b = (int)(i * 200 / n); float a = std::max(std::fabs(out[2 * i]), std::fabs(out[2 * i + 1])); int v = (int)std::min(255.f, a * 255.f); if (v > wave[b]) wave[b] = v; } }
  std::lock_guard<std::mutex> l(gJinM); Jingle& J = gJin[k]; if (J.gen != gen) return;   // inzwischen ersetzt
  if (!err.empty()) { J.state = 3; J.err = err; J.s.clear(); return; }
  J.s.swap(out); J.dur = dur; J.norm = norm; J.autoStart = autoStart; J.wave.swap(wave); J.state = 2; J.err.clear(); J.play = false; J.pos = 0; gJinAny = true; }

static size_t jinStart(const Jingle& J) { double s = J.start < 0 ? J.autoStart : J.start; return std::min(J.s.size() / 2, (size_t)(std::max(0.0, s) * 48000)); }
static size_t jinEnd(const Jingle& J) { size_t n = J.s.size() / 2; return J.end > 0 ? std::min(n, (size_t)(J.end * 48000)) : n; }
static void jinFade(Jingle& J, double sec) { if (!J.play) return; J.envT = 0; J.envStep = sec > 0.005 ? (float)(1.0 / (sec * 48000)) : 1.f / 240; }   // Stopp = 5 ms Rampe (kein Knacken)
static void jinGo(int k) { Jingle& J = gJin[k]; if (J.state != 2) return;
  if (J.play && J.envT > 0) { if (J.again == 1) { jinFade(J, J.fout); return; } if (J.again == 2) { jinFade(J, 0); return; } }   // nochmal gedrückt
  if (J.excl) for (int q = 0; q < JIN_N; q++) if (q != k && gJin[q].play) jinFade(gJin[q], std::max(0.3, gJin[q].fout));   // andere Jingles weichen
  J.pos = jinStart(J); J.play = true; J.envT = 1; if (J.fin > 0.005) { J.env = 0; J.envStep = (float)(1.0 / (J.fin * 48000)); } else { J.env = 1; J.envStep = 0; } }

/* im Takt: alle laufenden Jingles in den Jingle-Kanal */
static void jinMix(int N) {
  std::vector<float> t((size_t)N * 2, 0.f); bool any;
  { std::lock_guard<std::mutex> l(gJinM); any = gJinAny; if (!any) { gJinPlaying = false; return; }
    for (int k = 0; k < JIN_N; k++) { Jingle& J = gJin[k]; if (!J.play || J.state != 2) continue; size_t e = jinEnd(J), st = jinStart(J); float g = fzdsp::db2g(J.gainDb + (J.normOn ? J.norm : 0));
      for (int i = 0; i < N; i++) { if (J.pos >= e) { if (J.mode == 1 && e > st) J.pos = st; else { J.play = false; break; } }
        if (J.env < J.envT) J.env = std::min(J.envT, J.env + (J.envStep > 0 ? J.envStep : 1.f)); else if (J.env > J.envT) { J.env = std::max(J.envT, J.env - (J.envStep > 0 ? J.envStep : 1.f)); if (J.env <= 0) { J.play = false; break; } }
        float a = g * J.env; t[2 * i] += J.s[J.pos * 2] * a; t[2 * i + 1] += J.s[J.pos * 2 + 1] * a; J.pos++; } }
    bool pl = false; for (int k = 0; k < JIN_N; k++) if (gJin[k].play && gJin[k].state == 2 && gJin[k].envT > 0) { pl = true; break; } gJinPlaying = pl && !gJinMute && gJinVol > 0; }
  busIn(SRC_JIN, t.data(), N, gJinMute ? 0.f : gJinVol); }

static std::string jinJson(int k, bool wave) { const Jingle& J = gJin[k]; size_t st = jinStart(J), e = jinEnd(J); double pos = J.play ? J.pos / 48000.0 : 0, left = J.play ? (e > J.pos ? (e - J.pos) / 48000.0 : 0) : 0;
  static const char* SN[4] = {"leer", "lädt", "bereit", "Fehler"}; JW w; w.n("slot", k).t("state", SN[std::max(0, std::min(3, J.state))]).t("name", J.name).t("file", J.file).n("dur", std::lround(J.dur * 100) / 100.0)
    .b("play", J.play).n("pos", std::lround(pos * 100) / 100.0).n("left", std::lround(left * 100) / 100.0).n("mode", J.mode).n("again", J.again).n("fin", J.fin).n("fout", J.fout).n("gain", J.gainDb).n("norm", std::lround(J.norm * 10) / 10.0).b("normOn", J.normOn)
    .n("start", std::lround(st / 480.0) / 100.0).b("autoStart", J.start < 0).n("end", std::lround(e / 480.0) / 100.0).b("excl", J.excl).t("error", J.err);
  if (wave) { std::string a = "["; for (size_t i = 0; i < J.wave.size(); i++) { if (i) a += ","; a += std::to_string(J.wave[i]); } w.k("wave").raw(a + "]"); } return w.done(); }

static std::string jinHandle(const std::string& c, const JObj& o) {
  int k = (int)jnum(o, "slot", -1); bool one = k >= 0 && k < JIN_N; std::lock_guard<std::mutex> l(gJinM);
  if (c == "jload") { if (!one) return JW().b("ok", false).t("error", "Platz 0–26").done(); std::string f = jstr(o, "file"); Jingle& J = gJin[k];
    J.play = false; J.s.clear(); J.file = f; J.name = o.count("name") ? jstr(o, "name") : f.substr(f.find_last_of("/\\") + 1); J.state = f.empty() ? 0 : 1; J.err.clear(); int gen = ++J.gen;
    if (!f.empty()) std::thread(jinDecode, k, f, gen).detach(); return JW().b("ok", true).n("slot", k).t("state", J.state ? "lädt" : "leer").done(); }
  if (c == "jcfg") { if (!one) return JW().b("ok", false).t("error", "Platz 0–26").done(); Jingle& J = gJin[k];
    auto D = [&](const char* n, double& v, double lo, double hi) { if (o.count(n)) v = std::max(lo, std::min(hi, jnum(o, n, v))); }; auto I = [&](const char* n, int& v, int lo, int hi) { if (o.count(n)) v = std::max(lo, std::min(hi, (int)jnum(o, n, v))); };
    I("mode", J.mode, 0, 2); I("again", J.again, 0, 2); D("fin", J.fin, 0, 30); D("fout", J.fout, 0, 30); D("gain", J.gainDb, -60, 12); D("start", J.start, -1, 36000); D("end", J.end, 0, 36000);
    if (o.count("excl")) J.excl = jnum(o, "excl", 1) != 0; if (o.count("normOn")) J.normOn = jnum(o, "normOn", 1) != 0; if (o.count("name")) J.name = jstr(o, "name"); return JW().b("ok", true).done(); }
  if (c == "jplay") { if (!one) return JW().b("ok", false).t("error", "Platz 0–26").done(); Jingle& J = gJin[k];
    if (jnum(o, "up", 0)) { if (J.mode == 2) jinFade(J, std::max(0.05, J.fout)); return JW().b("ok", true).done(); }   // Taste losgelassen (Modus „solange gedrückt“)
    if (J.state != 2) return JW().b("ok", false).t("error", J.state == 1 ? "lädt noch" : "Platz ist leer").done(); jinGo(k); return JW().b("ok", true).b("play", J.play).done(); }
  if (c == "jstop" || c == "jfade") { double sec = c == "jstop" ? 0 : jnum(o, "ms", -1) / 1000.0; for (int q = 0; q < JIN_N; q++) if (!one || q == k) jinFade(gJin[q], c == "jstop" ? 0 : (sec >= 0 ? sec : std::max(0.3, gJin[q].fout))); return JW().b("ok", true).done(); }
  if (c == "jvol") { if (o.count("gain")) gJinVol = jnum(o, "gain", 0) <= -89 ? 0.f : fzdsp::db2g(jnum(o, "gain", 0)); if (o.count("mute")) gJinMute = jnum(o, "mute", 0) != 0;
    if (o.count("duck")) gJinDuckOn = jnum(o, "duck", 0) != 0; if (o.count("duckDb")) gJinDuckDb = (float)std::max(-40.0, std::min(0.0, jnum(o, "duckDb", -12))); return JW().b("ok", true).done(); }
  if (c == "jstate") { bool wv = jnum(o, "wave", 0) != 0; std::string a = "["; bool f = true; for (int q = 0; q < JIN_N; q++) { if (gJin[q].state == 0 && !(one && q == k)) continue; if (one && q != k) continue; if (!f) a += ","; f = false; a += jinJson(q, wv); }
    return JW().b("ok", true).n("src", SRC_JIN).n("gain", std::lround(fzdsp::g2db(gJinVol) * 10) / 10.0).b("mute", gJinMute).b("duck", gJinDuckOn.load()).n("duckDb", gJinDuckDb.load()).b("ducking", gJinPlaying.load()).k("slots").raw(a + "]").done(); }
  return JW().b("ok", false).t("error", "unbekannt").done(); }
