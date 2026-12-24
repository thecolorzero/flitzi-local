#include "hap.h"
// ===== Medien-Player der Videomaschine (Clips, Bilder, Ton von der Festplatte) =====
// Wie bei vMix/QLab läuft alles in der Maschine: Dekodieren in eigenen Fäden (FFmpeg, LGPL, Hardware-Dekoder wenn möglich),
// das Bild wird im Takt der Maschine ausgewählt (nicht nach Wanduhr), der Ton geht blockweise in dieselbe Summe wie die SDI-Eingänge.
// Damit laufen Bild und Ton bildgenau zusammen, und Clip-Ende (HOLD / LOOP / NEXT) führt die Maschine selbst aus –
// auch wenn die Oberfläche gerade hängt oder neu lädt.
//
// Quellen-Nummern: Player k = SRC_PL0 + k (k = 0 … PL_N-1). Sie gehen überall, wo Quellen gehen: Program, Preview, Übergang,
// Bild-im-Bild, Overlay-Ebenen.
//
// Eingebunden in engine.cpp (eine Übersetzungseinheit), nutzt dessen Grafik-Helfer.
#pragma once
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/hwcontext.h>
#include <libavutil/channel_layout.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d12va.h>
}

static const int SRC_PL0 = 2000, PL_N = 16;
static const int RTV_PL0 = 200;   // Render-Ziele der Player (RGB nach der Farbwandlung)

// FFmpeg wird verzögert geladen (DLLs neben der Maschine). Fehlen sie, läuft die Maschine ohne Player weiter.
static int gFfOk = -1;   // -1 ungeprüft, 0 fehlt, 1 da
static bool ffAvailable() {
  if (gFfOk >= 0) return gFfOk == 1;
  wchar_t me[MAX_PATH]; GetModuleFileNameW(nullptr, me, MAX_PATH); std::wstring d = me; d = d.substr(0, d.find_last_of(L"\\/") + 1);
  const wchar_t* need[] = {L"avutil-60.dll", L"swresample-6.dll", L"swscale-9.dll", L"avcodec-62.dll", L"avformat-62.dll"};
  gFfOk = 1; for (auto n : need) { HMODULE h = LoadLibraryExW((d + n).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH); if (!h) { logf("Player: %ls fehlt – Clips laufen nicht in der Maschine", n); gFfOk = 0; break; } }
  if (gFfOk) logf("Player: FFmpeg %s geladen", av_version_info());
  return gFfOk == 1;
}

// fmt 0 = UYVY (BT.709 begrenzt), 1 = RGBA (gerades Alpha), 2/3 = 10/16 Bit RGB(A), 4–7 = HAP (komprimiert direkt),
//     8 = NV12 / 9 = P010 direkt aus dem D3D12-Videodekoder (kein Byte über den Prozessor; hw hält das Bild, bis die GPU fertig ist)
struct PFrame { double t = 0; int fmt = 0; int w = 0, h = 0; UINT pitch = 0; std::vector<uint8_t> px; AVFrame* hw = nullptr; int mat = 0; bool lim = true;
  void drop() { if (hw) av_frame_free(&hw); }
  ~PFrame() { drop(); } };

struct Player {
  int k = 0;
  // ---- Einstellungen (vom Steuerkanal, unter m) ----
  std::string file; double in = 0, out = 0; int endMode = 0; int nextSrc = SRC_BLACK, nextTr = 1; double nextSec = 0.5;   // endMode: 0 HOLD, 1 LOOP, 2 NEXT, 3 STOP (Schwarz)
  int loops = 0, loopsDone = 0, loopGen = -1, afterMode = 0;   // Schleife n-mal (0 = endlos), danach afterMode (0 HOLD, 2 NEXT, 3 STOP)
  bool autoPlay = true; int offAir = 2;   // offAir: 0 weiterlaufen, 1 Pause, 2 zurück auf IN (gecued)
  std::atomic<float> vol{1}; std::atomic<bool> mute{false}, afv{true}, hw{true}, d12{true};
  // ---- Zustand ----
  std::mutex m; std::condition_variable cv;
  std::atomic<int> state{0};   // 0 leer, 1 lädt, 2 bereit (gecued), 3 läuft, 4 Pause, 5 Ende (HOLD), 6 Fehler
  std::string err, codec; double dur = 0, fps = 0; int w = 0, h = 0; bool hasA = false, alpha = false, still = false, hwUsed = false, hw12 = false;
  std::deque<PFrame*> q; std::vector<PFrame*> pool; bool decEnd = false; int decGen = -1; int gen = 0; double seekTo = -1; bool stop = false;
  std::deque<float> aq;   // Ton ab Abspielkopf (Stereo verschachtelt, 48 kHz)
  std::thread th; std::function<void(std::string)> loadReply; std::atomic<bool> decDone{false}; std::atomic<int> where{0};   // where: Schritt des Dekoders (Diagnose bei Hängern)
  // ---- Abspielkopf (nur Takt-Faden) ----
  double ph = 0, offAt = 0; int offTo = 0; bool wasOn = false, rwPend = false;   /* offAt/offTo (R11-8): wann der Clip vom Programm ging und wohin geschaltet wurde */ uint64_t under = 0, aUnder = 0; int64_t endTick = -1;
  float pkL = 0, pkR = 0;
  // ---- GPU (nur Takt-Faden) ----
  Tex yuv, rgb; ID3D12Resource* up[FRAMES] = {}; UINT upPitch = 0; int upFmt = -1, upW = 0, upH = 0, upBits = 0; bool hasImg = false; PFrame* show = nullptr; int srvY = -1, srvR = -1; int texW = 0, texH = 0;
};
static Player* gPl[PL_N] = {};
static std::mutex gPlM;
static std::mutex gPlAliveM; static std::set<Player*> gPlAlive;   // lebende Player (für den Lade-Wächter: nie auf einen gelöschten zugreifen)
static const char* plWhere(int w) { static const char* N[] = {"–", "wartet", "liest Datei", "dekodiert Bild", "holt Bild", "wandelt Bild", "dekodiert Ton", "HAP", "spult", "reiht ein", "antwortet"}; return w >= 0 && w <= 10 ? N[w] : "?"; }   // schützt das Anlegen/Entfernen von Playern

static inline bool isPl(int src) { return src >= SRC_PL0 && src < SRC_PL0 + PL_N; }
static inline Player* plOf(int src) { return isPl(src) ? gPl[src - SRC_PL0] : nullptr; }
static double plSegLen(Player* P) { double o = P->out > 0 ? std::min(P->out, P->dur > 0 ? P->dur : P->out) : P->dur; return std::max(0.0, o - P->in); }

/* ---------- Dekoder-Faden ---------- */
static enum AVPixelFormat plHwFmt(AVCodecContext*, const enum AVPixelFormat* f) { for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_D3D11) return *p; return f[0]; }
static enum AVPixelFormat plHwFmt12(AVCodecContext*, const enum AVPixelFormat* f) { for (const enum AVPixelFormat* p = f; *p != AV_PIX_FMT_NONE; p++) if (*p == AV_PIX_FMT_D3D12) return *p; return f[0]; }
/* Ein D3D12-Videogerät für alle Player – auf demselben ID3D12Device wie Mischer und Ausgänge. So bleibt das dekodierte Bild in der
   Grafikkarte: kein Umweg über den Arbeitsspeicher, keine Farbwandlung auf dem Prozessor (wie Microsoft/FFmpeg es für D3D12 vorsehen). */
static AVBufferRef* gD12Hw = nullptr; static std::mutex gD12HwM; static int gD12HwOk = -1;
static AVBufferRef* plD12Device() { std::lock_guard<std::mutex> l(gD12HwM); if (gD12HwOk == 0) return nullptr; if (gD12Hw) return av_buffer_ref(gD12Hw);
  AVBufferRef* r = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D12VA); if (!r) { gD12HwOk = 0; return nullptr; }
  AVD3D12VADeviceContext* d = (AVD3D12VADeviceContext*)((AVHWDeviceContext*)r->data)->hwctx; d->device = dev; dev->AddRef();
  if (av_hwdevice_ctx_init(r) < 0) { av_buffer_unref(&r); gD12HwOk = 0; logf("Player: D3D12-Videodekoder nicht verfügbar – Clips laufen über D3D11 mit Kopie"); return nullptr; }
  gD12Hw = r; gD12HwOk = 1; logf("Player: D3D12-Videodekoder auf dem Gerät der Maschine (ohne Kopie)"); return av_buffer_ref(gD12Hw); }
static PFrame* plGetFrame(Player* P) { std::lock_guard<std::mutex> l(P->m); if (!P->pool.empty()) { PFrame* f = P->pool.back(); P->pool.pop_back(); return f; } return new PFrame(); }
static void plFreeFrame(Player* P, PFrame* f) { if (!f) return; std::lock_guard<std::mutex> l(P->m); if (P->pool.size() < 8) { f->drop(); P->pool.push_back(f); } else delete f; }

static void plDecode(Player* P) {
  struct Done { Player* P; ~Done() { P->where = 0; P->decDone = true; } } done{P};
  std::string file; { std::lock_guard<std::mutex> l(P->m); file = P->file; }
  auto fail = [&](const std::string& e) { { std::lock_guard<std::mutex> l(P->m); P->err = e; } P->state = 6; logf("Player %d: %s (%s)", P->k + 1, e.c_str(), file.c_str());
    std::function<void(std::string)> rp; { std::lock_guard<std::mutex> l(P->m); rp.swap(P->loadReply); } if (rp) rp(JW().b("ok", false).t("error", e).done()); };
  AVFormatContext* fc = nullptr; if (avformat_open_input(&fc, file.c_str(), nullptr, nullptr) < 0) { fail("Datei lässt sich nicht öffnen"); return; }
  if (avformat_find_stream_info(fc, nullptr) < 0) { avformat_close_input(&fc); fail("Datei unlesbar"); return; }
  int vi = av_find_best_stream(fc, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0), ai = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, vi, nullptr, 0);
  if (vi < 0 && ai < 0) { avformat_close_input(&fc); fail("kein Bild und kein Ton in der Datei"); return; }
  AVCodecContext *vc = nullptr, *ac = nullptr; AVBufferRef* hwDev = nullptr; SwrContext* swr = nullptr; SwsContext* sws = nullptr; bool hwOn = false, hw12 = false;
  AVStream* vs = vi >= 0 ? fc->streams[vi] : nullptr; AVStream* as = ai >= 0 ? fc->streams[ai] : nullptr;
  if (vs) { const AVCodec* dc = avcodec_find_decoder(vs->codecpar->codec_id); if (dc) { vc = avcodec_alloc_context3(dc); avcodec_parameters_to_context(vc, vs->codecpar); vc->thread_count = 0; vc->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
      AVCodecID id = vs->codecpar->codec_id; bool hwOk = P->hw && (id == AV_CODEC_ID_H264 || id == AV_CODEC_ID_HEVC || id == AV_CODEC_ID_AV1 || id == AV_CODEC_ID_VP9 || id == AV_CODEC_ID_MPEG2VIDEO);
      if (hwOk && P->d12 && (hwDev = plD12Device()) != nullptr) { vc->hw_device_ctx = av_buffer_ref(hwDev); vc->get_format = plHwFmt12; vc->extra_hw_frames = 16; hwOn = true; hw12 = true; }
      else if (hwOk && av_hwdevice_ctx_create(&hwDev, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) == 0) { vc->hw_device_ctx = av_buffer_ref(hwDev); vc->get_format = plHwFmt; hwOn = true; }
      if (avcodec_open2(vc, dc, nullptr) < 0) { avcodec_free_context(&vc); if (hwOn) { av_buffer_unref(&hwDev); hwOn = false; vc = avcodec_alloc_context3(dc); avcodec_parameters_to_context(vc, vs->codecpar); vc->thread_count = 0; if (avcodec_open2(vc, dc, nullptr) < 0) avcodec_free_context(&vc); } } } }
  if (as) { const AVCodec* dc = avcodec_find_decoder(as->codecpar->codec_id); if (dc) { ac = avcodec_alloc_context3(dc); avcodec_parameters_to_context(ac, as->codecpar); if (avcodec_open2(ac, dc, nullptr) < 0) avcodec_free_context(&ac); } }
  if (!vc && !ac && !(vs && vs->codecpar->codec_id == AV_CODEC_ID_HAP)) { avformat_close_input(&fc); if (hwDev) av_buffer_unref(&hwDev); fail("Format wird nicht unterstützt"); return; }
  if (ac) { AVChannelLayout outL; av_channel_layout_default(&outL, 2); AVChannelLayout inL; if (ac->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &ac->ch_layout); else av_channel_layout_default(&inL, 2);
    if (swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, 48000, &inL, ac->sample_fmt, ac->sample_rate, 0, nullptr) < 0 || swr_init(swr) < 0) { swr_free(&swr); avcodec_free_context(&ac); } av_channel_layout_uninit(&inL); }
  bool hapOn = vs && vs->codecpar->codec_id == AV_CODEC_ID_HAP; std::vector<uint8_t> hapBuf;   // HAP: direkt als GPU-Textur
  const AVPixFmtDescriptor* pd = vc ? av_pix_fmt_desc_get(vc->pix_fmt) : nullptr;
  double fdur = fc->duration > 0 ? fc->duration / (double)AV_TIME_BASE : 0; double vfps = vs ? av_q2d(vs->avg_frame_rate.num ? vs->avg_frame_rate : vs->r_frame_rate) : 0;
  bool isStill = vs && (vs->nb_frames == 1 || (fdur <= 0 && !ac) || (vc && (vc->codec_id == AV_CODEC_ID_PNG || vc->codec_id == AV_CODEC_ID_MJPEG || vc->codec_id == AV_CODEC_ID_WEBP || vc->codec_id == AV_CODEC_ID_BMP || vc->codec_id == AV_CODEC_ID_TIFF) && fdur < 0.2));
  double t0 = fc->start_time != AV_NOPTS_VALUE ? fc->start_time / (double)AV_TIME_BASE : 0;
  { std::lock_guard<std::mutex> l(P->m); P->dur = isStill ? 0 : fdur; P->fps = vfps; P->w = vc ? vc->width : vs ? vs->codecpar->width : 0; P->h = vc ? vc->height : vs ? vs->codecpar->height : 0; P->hasA = ac != nullptr; P->still = isStill; P->hwUsed = hwOn; P->hw12 = hw12;
    P->alpha = (pd && (pd->flags & AV_PIX_FMT_FLAG_ALPHA)) || (vs && vs->codecpar->codec_id == AV_CODEC_ID_HAP && vs->codecpar->codec_tag != MKTAG('H', 'a', 'p', '1') && vs->codecpar->codec_tag != MKTAG('H', 'a', 'p', 'Y')); P->codec = vc ? avcodec_get_name(vc->codec_id) : vs ? avcodec_get_name(vs->codecpar->codec_id) : (ac ? avcodec_get_name(ac->codec_id) : ""); }
  /* 2.8.6 (Fable R11-7): eine Zeile je geladenem Clip – Codec, Bildformat der Datei und ob sie einen Alpha-Kanal hat (für Overlay/DSK entscheidend) */
  { const bool al = P->alpha; const char* pf = vc ? av_get_pix_fmt_name(vc->pix_fmt) : nullptr; const std::string cd = P->codec;
    logf("Player %d: Clip %s – Codec %s, Bildformat %s, %dx%d, Alpha-Kanal: %s", P->k + 1, file.c_str(), cd.empty() ? "?" : cd.c_str(), pf ? pf : (vs ? "wird beim ersten Bild bestimmt" : "kein Bild"), vs ? vs->codecpar->width : 0, vs ? vs->codecpar->height : 0,
      !vs ? "–" : al ? "ja" : "nein (deckt als Overlay alles ab)"); }
  AVPacket* pk = av_packet_alloc(); AVFrame* fr = av_frame_alloc(); AVFrame* sw = av_frame_alloc(); AVFrame* af = av_frame_alloc();
  int myGen = -1; double base = 0, tlBase = 0, aNext = 0; bool needSeek = true, firstDone = false, eof = false, readSome = false;   /* readSome: Datei wurde schon gelesen → jeder Neustart muss wirklich springen */ double segIn = 0, segOut = 0;
  for (;;) {
    P->where = 1; { std::unique_lock<std::mutex> l(P->m);
      // genug Vorrat → warten (bei Standbild: ein Bild reicht)
      P->cv.wait(l, [&] { if (P->stop || P->gen != myGen || P->seekTo >= 0) return true; if (P->decEnd) return false;
        double vA = P->q.empty() ? 0 : P->q.back()->t - P->ph; double aA = (double)P->aq.size() / 96000.0; bool vFull = !vc || P->q.size() >= (size_t)(hw12 ? 12 : 25) || vA > 0.6 || (isStill && !P->q.empty()); bool aFull = !ac || aA > 0.6 || P->aq.size() > 96000 * 3;
        return !(vFull && aFull); });
      if (P->stop) break;
      if (P->gen != myGen || P->seekTo >= 0) { myGen = P->gen; double st = P->seekTo >= 0 ? P->seekTo : P->in; P->seekTo = -1; segIn = P->in; segOut = P->out > 0 ? P->out : 1e18;
        for (PFrame* f : P->q) { if (P->pool.size() < 8) { f->drop(); P->pool.push_back(f); } else delete f; } P->q.clear(); P->aq.clear(); P->decEnd = false;
        base = st; tlBase = 0; aNext = st - segIn; needSeek = true; eof = false; } }   /* 0.15.2 (Runde 13): Zeitleiste = Dateizeit − IN. Vorher zusätzlich + Sprungweite → nach LAST 10 s kamen die Bilder mit doppelter Zeit an und erschienen erst am Ende */
    if (needSeek) { P->where = 8; needSeek = false; int64_t ts = (int64_t)((base + t0) * AV_TIME_BASE); if (base > 0.001 || readSome) avformat_seek_file(fc, -1, INT64_MIN, ts, ts, 0);   /* Runde 7: vorher „|| !firstDone“ – Clip ohne IN-Punkt sprang bei Von vorn / erneutem CUT / Schleife nie zurück und las am Dateiende weiter */
      if (vc) avcodec_flush_buffers(vc); if (ac) avcodec_flush_buffers(ac); if (swr) { swr_free(&swr); AVChannelLayout outL; av_channel_layout_default(&outL, 2); AVChannelLayout inL; if (ac->ch_layout.nb_channels > 0) av_channel_layout_copy(&inL, &ac->ch_layout); else av_channel_layout_default(&inL, 2); swr_alloc_set_opts2(&swr, &outL, AV_SAMPLE_FMT_FLT, 48000, &inL, ac->sample_fmt, ac->sample_rate, 0, nullptr); swr_init(swr); av_channel_layout_uninit(&inL); } }
    P->where = 2; int rr = eof ? AVERROR_EOF : av_read_frame(fc, pk); readSome = true;
    bool flushing = rr < 0; if (flushing) eof = true;
    auto queueFrame = [&](PFrame* pf, double pts) -> bool {
      pf->t = tlBase + (pts - segIn);
      { std::lock_guard<std::mutex> l(P->m); if (P->gen != myGen) { if (P->pool.size() < 8) { pf->drop(); P->pool.push_back(pf); } else delete pf; return false; } P->q.push_back(pf); }
      if (!firstDone && (pf->fmt == 1 || pf->fmt == 3) && P->alpha && !pf->px.empty()) {   /* 0.15.3 (Runde 14): wie viel vom ersten Bild ist durchsichtig? (Spur für „Logo deckt schwarz ab“) */
        size_t n = 0, tr = 0; const int bpp = pf->fmt == 3 ? 8 : 4; for (int y = 0; y < pf->h; y += 8) for (int x = 0; x < pf->w; x += 8) { const uint8_t* q = pf->px.data() + (size_t)y * pf->pitch + (size_t)x * bpp; unsigned a = pf->fmt == 3 ? (unsigned)(q[6] | (q[7] << 8)) >> 8 : q[3]; n++; if (a < 128) tr++; }
        if (n) logf("Player %d: erstes Bild %d %% durchsichtig (Format %s)", P->k + 1, (int)(tr * 100 / n), pf->fmt == 3 ? "RGBA 16 Bit" : "RGBA 8 Bit"); }
      if (!firstDone) { firstDone = true; if (P->state == 1) P->state = 2; std::function<void(std::string)> rp; { std::lock_guard<std::mutex> l(P->m); rp.swap(P->loadReply); }
        if (rp) { std::string msg; { std::lock_guard<std::mutex> l(P->m); msg = JW().b("ok", true).n("p", P->k).n("src", SRC_PL0 + P->k).n("dur", P->dur).n("fps", P->fps).n("w", P->w).n("h", P->h).b("audio", P->hasA).b("alpha", P->alpha).b("still", P->still).b("hw", P->hwUsed).b("zeroCopy", P->hw12).t("codec", P->codec).done(); } rp(msg); } }
      return false; };
    auto handleHap = [&](AVPacket* kp) -> int {   // 1 = Segment-Ende, 0 = ok, -1 = diese HAP-Variante nicht direkt
      double pts = (kp->pts != AV_NOPTS_VALUE ? kp->pts * av_q2d(vs->time_base) : 0) - t0;
      if (pts < base - 0.5 / std::max(1.0, vfps > 0 ? vfps : 50)) return 0; if (pts >= segOut - 1e-4) return 1;
      int fm = 0; if (!hapDecode(kp->data, (size_t)kp->size, fm, hapBuf)) { hapOn = false; logf("Player %d: diese HAP-Variante dekodiert FFmpeg (Prozessor)", P->k + 1); return -1; }
      int tw = (vs->codecpar->width + 3) & ~3, th = (vs->codecpar->height + 3) & ~3; size_t rb = (size_t)(tw / 4) * hapBlockBytes(fm), bh = (size_t)th / 4; if (hapBuf.size() < rb * bh) return 0;
      PFrame* pf = plGetFrame(P); pf->fmt = fm; pf->w = tw; pf->h = th; pf->pitch = (UINT)((rb + 255) & ~(size_t)255); pf->px.resize((size_t)pf->pitch * bh);
      for (size_t y = 0; y < bh; y++) memcpy(pf->px.data() + y * pf->pitch, hapBuf.data() + y * rb, rb);
      return queueFrame(pf, pts) ? 1 : 0; };
    auto handleVideo = [&](AVFrame* f) -> bool {   // true = Segment-Ende erreicht
      double pts = (f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp * av_q2d(vs->time_base) : 0) - t0;
      if (pts < base - 0.5 / std::max(1.0, vfps > 0 ? vfps : 50)) return false;   // vor dem Einstiegspunkt
      if (pts >= segOut - 1e-4) return true;
      if (f->format == AV_PIX_FMT_D3D12) {   // Bild bleibt in der Grafikkarte: nur eine Referenz in die Warteschlange
        AVHWFramesContext* fc2 = f->hw_frames_ctx ? (AVHWFramesContext*)f->hw_frames_ctx->data : nullptr; bool p010 = fc2 && (fc2->sw_format == AV_PIX_FMT_P010 || fc2->sw_format == AV_PIX_FMT_P016);
        if (fc2 && fc2->sw_format != AV_PIX_FMT_NV12 && !p010) { static bool once = false; if (!once) { once = true; logf("Player %d: D3D12-Bildformat %s nicht direkt darstellbar", P->k + 1, av_get_pix_fmt_name(fc2->sw_format)); } return false; }
        PFrame* pf = plGetFrame(P); pf->drop(); pf->hw = av_frame_clone(f); if (!pf->hw) { plFreeFrame(P, pf); return false; }
        pf->fmt = p010 ? 9 : 8; pf->w = f->width; pf->h = f->height; pf->pitch = 0; pf->px.clear();
        pf->mat = f->colorspace == AVCOL_SPC_BT2020_NCL || f->colorspace == AVCOL_SPC_BT2020_CL ? 2 : (f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 700)) ? 0 : 1;
        pf->lim = f->color_range != AVCOL_RANGE_JPEG; return queueFrame(pf, pts); }
      AVFrame* src = f; if (f->format == AV_PIX_FMT_D3D11) { av_frame_unref(sw); if (av_hwframe_transfer_data(sw, f, 0) < 0) return false; sw->pts = f->pts; src = sw; }
      const AVPixFmtDescriptor* d = av_pix_fmt_desc_get((AVPixelFormat)src->format); bool hasAl = d && (d->flags & AV_PIX_FMT_FLAG_ALPHA);
      bool is709 = src->colorspace == AVCOL_SPC_BT709 || (src->colorspace == AVCOL_SPC_UNSPECIFIED && src->height >= 700);
      bool limited = src->color_range != AVCOL_RANGE_JPEG && !(d && (d->flags & AV_PIX_FMT_FLAG_RGB)) && src->format != AV_PIX_FMT_YUVJ420P && src->format != AV_PIX_FMT_YUVJ422P && src->format != AV_PIX_FMT_YUVJ444P;
      int fmt = (!hasAl && is709 && limited && !(d && (d->flags & AV_PIX_FMT_FLAG_RGB)) && (src->width % 2) == 0) ? 0 : 1;   // schneller Weg: UYVY → gleiche GPU-Wandlung wie SDI
      // 10-Bit-Verarbeitung und Quelle mit mehr als 8 Bit (ProRes 422/4444, HEVC Main10, DNxHR HQX …): Tiefe behalten
      if (gBits >= 10 && d && d->comp[0].depth > 8) { static int x2 = -1; if (x2 < 0) x2 = sws_isSupportedOutput(AV_PIX_FMT_X2BGR10LE) ? 1 : 0; fmt = hasAl || !x2 ? 3 : 2; }
      AVPixelFormat dst = fmt == 0 ? AV_PIX_FMT_UYVY422 : fmt == 2 ? AV_PIX_FMT_X2BGR10LE : fmt == 3 ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_RGBA;
      sws = sws_getCachedContext(sws, src->width, src->height, (AVPixelFormat)src->format, src->width, src->height, dst, SWS_BILINEAR, nullptr, nullptr, nullptr);
      if (!sws) return false;
      if (fmt >= 1) { const int* cf = sws_getCoefficients(is709 ? SWS_CS_ITU709 : SWS_CS_ITU601); int sr = limited ? 0 : 1; sws_setColorspaceDetails(sws, cf, sr, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16); }
      PFrame* pf = plGetFrame(P); pf->fmt = fmt; pf->w = src->width; pf->h = src->height; pf->pitch = (((UINT)src->width * (fmt == 0 ? 2 : fmt == 3 ? 8 : 4)) + 255) & ~255u; pf->px.resize((size_t)pf->pitch * src->height);
      uint8_t* dd[4] = {pf->px.data(), nullptr, nullptr, nullptr}; int dl[4] = {(int)pf->pitch, 0, 0, 0}; sws_scale(sws, src->data, src->linesize, 0, src->height, dd, dl);
      return queueFrame(pf, pts); };
    auto handleAudio = [&](AVFrame* f) -> bool {
      double pts = (f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp * av_q2d(as->time_base) : aNext + segIn - tlBase) - t0;
      int maxOut = swr_get_out_samples(swr, f->nb_samples); std::vector<float> o((size_t)std::max(0, maxOut) * 2); uint8_t* op[1] = {(uint8_t*)o.data()};
      int got = swr_convert(swr, op, maxOut, (const uint8_t**)f->extended_data, f->nb_samples); if (got <= 0) return false; o.resize((size_t)got * 2);
      double fs = pts, fe = pts + got / 48000.0; bool end = fe >= segOut; size_t s0 = 0, s1 = (size_t)got;
      if (fs < base) s0 = (size_t)std::min<double>(got, std::lround((base - fs) * 48000)); if (end) s1 = (size_t)std::max<double>(0, std::lround((segOut - fs) * 48000));
      if (s1 > s0) { std::lock_guard<std::mutex> l(P->m); if (P->gen == myGen) { for (size_t s = s0 * 2; s < s1 * 2; s++) P->aq.push_back(o[s]); } aNext = tlBase + (fs + s1 / 48000.0 - segIn); }
      if (!vc && !firstDone) { firstDone = true; if (P->state == 1) P->state = 2; std::function<void(std::string)> rp; { std::lock_guard<std::mutex> l(P->m); rp.swap(P->loadReply); }
        if (rp) rp(JW().b("ok", true).n("p", P->k).n("src", SRC_PL0 + P->k).n("dur", P->dur).n("fps", 0).n("w", 0).n("h", 0).b("audio", true).b("alpha", false).b("still", false).b("hw", false).t("codec", P->codec).done()); }
      return end; };
    bool vEnd = false, aEnd = false; int hapR = 0;
    if (!flushing) {
      if (pk->stream_index == vi && hapOn && (P->where = 7) && (hapR = handleHap(pk)) >= 0) { if (hapR == 1) vEnd = true; }
      else if (vc && pk->stream_index == vi) { P->where = 3; if (avcodec_send_packet(vc, pk) >= 0) { P->where = 4; while (avcodec_receive_frame(vc, fr) >= 0) { P->where = 5; if (handleVideo(fr)) vEnd = true; av_frame_unref(fr); P->where = 4; } } }
      else if (ac && pk->stream_index == ai) { P->where = 6; if (avcodec_send_packet(ac, pk) >= 0) while (avcodec_receive_frame(ac, af) >= 0) { if (handleAudio(af)) aEnd = true; av_frame_unref(af); } }
      av_packet_unref(pk);
    } else {
      if (vc) { avcodec_send_packet(vc, nullptr); while (avcodec_receive_frame(vc, fr) >= 0) { handleVideo(fr); av_frame_unref(fr); } }
      if (ac) { avcodec_send_packet(ac, nullptr); while (avcodec_receive_frame(ac, af) >= 0) { handleAudio(af); av_frame_unref(af); } }
      vEnd = aEnd = true; }
    bool segDone = flushing || ((!vc || vEnd) && (!ac || aEnd)) || (vEnd && !ac) || (aEnd && !vc);
    if (segDone && !isStill) {
      double segLen = (std::min(segOut, fdur > 0 ? fdur : segOut) - segIn); if (segLen <= 0 || segLen > 1e17) segLen = std::max(aNext, P->q.empty() ? 0.0 : P->q.back()->t + 1.0 / std::max(1.0, vfps)) - tlBase;
      bool loop; { std::lock_guard<std::mutex> l(P->m); loop = P->endMode == 1 && P->gen == myGen; if (P->loopGen != myGen) { P->loopGen = myGen; P->loopsDone = 0; } if (loop && P->loops > 0) { if (P->loopsDone + 1 >= P->loops) loop = false; else P->loopsDone++; } }   // n-mal: nach dem letzten Durchlauf endet der Clip (danach wie eingestellt)
      if (loop && segLen > 0.04) {   // nahtlos: gleich wieder vom IN-Punkt dekodieren, Zeitleiste läuft weiter
        { std::lock_guard<std::mutex> l(P->m); if (ac) { double want = tlBase + segLen; long miss = std::lround((want - aNext) * 48000); if (miss > 0 && miss < 48000) for (long s = 0; s < miss * 2; s++) P->aq.push_back(0.f); } }
        tlBase += segLen; aNext = tlBase; base = segIn; needSeek = true; eof = false; continue; }
      { std::lock_guard<std::mutex> l(P->m); if (P->gen == myGen) { P->decEnd = true; P->decGen = myGen; } }
    } else if (segDone && isStill) { std::lock_guard<std::mutex> l(P->m); if (P->gen == myGen) { P->decEnd = true; P->decGen = myGen; } }
    if (flushing && !firstDone) { fail(vc ? "kein Bild dekodierbar" : "kein Ton dekodierbar"); break; }
  }
  av_frame_free(&fr); av_frame_free(&sw); av_frame_free(&af); av_packet_free(&pk); if (sws) sws_freeContext(sws); if (swr) swr_free(&swr);
  if (vc) avcodec_free_context(&vc); if (ac) avcodec_free_context(&ac); if (hwDev) av_buffer_unref(&hwDev); avformat_close_input(&fc);
}

/* Player abbauen, ohne dass der Steuerkanal wartet: Faden nebenher beenden, GPU-Teil im Takt freigeben.
   Hängt ein Dekoder (Datei, Codec, Treiber), läuft die Maschine weiter, und im Protokoll steht, wo er steht. */
static void plReap(Player* P) {
  std::thread([P] { double t0 = qnow(); bool warned = false; { std::lock_guard<std::mutex> l(P->m); P->stop = true; } P->cv.notify_all();
    while (!P->decDone.load()) { Sleep(10); if (!warned && qnow() - t0 > 2) { warned = true; logf("Player %d: Dekoder beendet sich nicht (Schritt: %s) – Maschine läuft weiter", P->k + 1, plWhere(P->where.load())); } }
    if (P->th.joinable()) P->th.join(); if (warned) logf("Player %d: Dekoder nach %.1f s beendet", P->k + 1, qnow() - t0);
    post([P] { runLater([P] { rel(P->yuv.r); rel(P->rgb.r); for (auto& u : P->up) rel(u); srvFree(P->srvY); srvFree(P->srvR);   // erst wenn kein Bild in Arbeit ihn mehr braucht
      for (PFrame* f : P->q) delete f; for (PFrame* f : P->pool) delete f; delete P->show; { std::lock_guard<std::mutex> l(gPlAliveM); gPlAlive.erase(P); } delete P; }); }); }).detach(); }
static void plClose(int k) {   // Faden beenden, Speicher freigeben (GPU-Teil im Takt-Faden)
  // Sofort aus der Liste nehmen (unter gPlM): ein gleich danach folgendes Laden in denselben Platz sieht den alten Player nicht mehr
  // und gibt ihn nicht ein zweites Mal frei (Dauertest 19.12.: Schließen + Neuladen → doppeltes Freigeben → Absturz).
  Player* P; { std::lock_guard<std::mutex> l(gPlM); P = gPl[k]; gPl[k] = nullptr; } if (!P) return; plReap(P);
}

/* ---------- im Takt: sichtbar? Abspielkopf, Bild wählen, hochladen ---------- */
static DXGI_FORMAT plDxgi(int fmt) { return fmt == 2 ? DXGI_FORMAT_R10G10B10A2_UNORM : fmt == 3 ? DXGI_FORMAT_R16G16B16A16_UNORM : fmt == 4 ? DXGI_FORMAT_BC1_UNORM : fmt == 5 || fmt == 6 ? DXGI_FORMAT_BC3_UNORM : fmt == 7 ? DXGI_FORMAT_BC7_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM; }
struct Ovl { int src = SRC_BLACK; float a = 0, want = 0, rate = 4; bool top = false; };   // top: über der Grafik (Stinger, Vollbild-Clips)   // Overlay-Ebenen: Clips mit Alpha über Program, unter der Grafik
static Ovl gOvl[2]; static std::mutex gOvlM;
static float plVis(int src) {   // wie stark die Quelle gerade zu sehen ist (für Ton folgt Bild und Auto-Start)
  float v = afvGain(src);
  { std::lock_guard<std::mutex> l(gOvlM); for (auto& o : gOvl) if (o.src == src) v = std::max(v, o.a > 0 ? o.a : (o.want > 0 ? 0.001f : 0.f)); }
  { std::lock_guard<std::mutex> l(gPipM); for (auto& p : gPip) if (p.src == src) v = std::max(v, p.want > 0 ? std::max(p.a, 0.001f) : p.a); }
  return v; }
static void takeTo(int to, int tr, double sec);   // in engine.cpp
static std::atomic<uint64_t> gPlEv{0};   // zählt Ereignisse (Ende, NEXT), damit die Oberfläche nachfragt

/* NV12/P010 aus dem D3D12-Videodekoder: kein Hochladen. Die Maschine wartet auf der GPU auf den Dekoder (Fence), liest Helligkeit
   und Farbe direkt aus dessen Textur und rechnet im Shader nach RGB (8 oder 10 Bit). Das Videobild wird erst freigegeben,
   wenn dieser Bild-Platz wieder dran ist – dann ist die GPU sicher fertig damit. */
static std::vector<AVFrame*> gHwRel[FRAMES];
static void plDrawHw(Player* P, int k, PFrame* f) {
  AVD3D12VAFrame* hf = f->hw ? (AVD3D12VAFrame*)f->hw->data[0] : nullptr; if (!hf || !hf->texture || !psoNv12) return;
  DXGI_FORMAT rf = f->fmt == 9 && gBits >= 10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
  if (P->upFmt != f->fmt || P->upW != f->w || P->upH != f->h || P->upBits != gBits) { bool hadR = P->rgb.r != nullptr; for (auto& u : P->up) relLater(u); relLater(P->yuv.r); relLater(P->rgb.r);
    if (hadR || P->srvR < 0) P->srvR = srvRenew(P->srvR); if (P->srvR < 0) { logf("Player %d: keine Grafik-Plätze frei", k + 1); return; }
    mkTex(P->rgb, f->w, f->h, P->srvR, RTV_PL0 + k, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, rf);
    P->upFmt = f->fmt; P->upW = f->w; P->upH = f->h; P->upPitch = 0; P->upBits = gBits;
    logf("Player %d: %dx%d %s direkt aus dem Videodekoder (D3D12, ohne Kopie) → %s", k + 1, f->w, f->h, f->fmt == 9 ? "P010 (10 Bit)" : "NV12", rf == DXGI_FORMAT_R10G10B10A2_UNORM ? "10 Bit RGB" : "8 Bit RGB"); }
  if (hf->sync_ctx.fence) queue->Wait(hf->sync_ctx.fence, hf->sync_ctx.fence_value);   // GPU wartet auf den Dekoder, der Takt nicht
  D3D12_RESOURCE_DESC td = hf->texture->GetDesc(); ID3D12Resource* tex = hf->texture; UINT sub = (UINT)hf->subresource_index;
  if (td.DepthOrArraySize > 1) {   // Dekoder mit Textur-Array: beide Ebenen auf der GPU in eine eigene Textur (kein Weg über den Prozessor)
    if (!P->yuv.r || P->yuv.w != (int)td.Width || P->yuv.h != (int)td.Height) { rel(P->yuv.r); D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT; D3D12_RESOURCE_DESC d = td; d.DepthOrArraySize = 1; d.MipLevels = 1; d.Flags = D3D12_RESOURCE_FLAG_NONE;
      if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, __uuidof(ID3D12Resource), (void**)&P->yuv.r))) return; P->yuv.w = (int)td.Width; P->yuv.h = (int)td.Height; P->yuv.st = D3D12_RESOURCE_STATE_COMMON; }
    barrier(P->yuv.r, P->yuv.st, D3D12_RESOURCE_STATE_COPY_DEST);
    for (UINT pl = 0; pl < 2; pl++) { D3D12_TEXTURE_COPY_LOCATION d = {}; d.pResource = P->yuv.r; d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.SubresourceIndex = pl;
      D3D12_TEXTURE_COPY_LOCATION sl = {}; sl.pResource = tex; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; sl.SubresourceIndex = sub + pl * td.MipLevels * td.DepthOrArraySize; cl->CopyTextureRegion(&d, 0, 0, 0, &sl, nullptr); }
    barrier(P->yuv.r, P->yuv.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); tex = P->yuv.r; sub = 0; }
  int sp = SRV_PLP0 + (k * FRAMES + fi) * 2;
  for (UINT pl = 0; pl < 2; pl++) { D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Format = f->fmt == 9 ? (pl ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16_UNORM) : (pl ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R8_UNORM);
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Texture2D.MipLevels = 1; sd.Texture2D.PlaneSlice = pl; dev->CreateShaderResourceView(tex, &sd, srvCpu(sp + (int)pl)); }
  barrier(P->rgb.r, P->rgb.st, D3D12_RESOURCE_STATE_RENDER_TARGET);
  gUvr[0] = 0; gUvr[1] = 0; gUvr[2] = (float)f->w / (float)td.Width; gUvr[3] = (float)f->h / (float)td.Height;   // Dekoder-Fläche ist auf 16/64 Pixel aufgerundet
  draw(rtv(P->rgb.rtv), f->w, f->h, sp, psoNv12, 0, 0, 1, 1, 1, f->lim ? 1.f : 0.f, (float)f->mat);
  barrier(P->rgb.r, P->rgb.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  gHwRel[fi].push_back(f->hw); f->hw = nullptr; P->hasImg = true; }

static void plTick() {   // vor compose(): je Player den Abspielkopf um einen Takt weiter, passendes Bild auf die GPU
  const double per = (double)gFpsD / gFpsN;
  for (AVFrame*& a : gHwRel[fi]) av_frame_free(&a); gHwRel[fi].clear();   // dieser Bild-Platz ist fertig (Fence abgewartet) → Videobilder zurück an den Dekoder
  for (int k = 0; k < PL_N; k++) { Player* P = gPl[k]; if (!P) continue; int st = P->state; if (st == 0 || st == 1 || st == 6) continue;
    int src = SRC_PL0 + k; bool on = plVis(src) > 0;
    if (on && !P->wasOn && P->autoPlay && (st == 2 || st == 4)) { if (qnow() < gPlKeepUntil.load()) logf("Player %d: auf Sendung – startet nicht von selbst (von der Regie so verlangt)", k + 1); else P->state = st = 3; }
    /* 2.8.6 (Fable R11-8): Ein Clip, der am Ende steht, startet nur bei einem echten neuen Einsatz von vorn. Er bleibt stehen, wenn er nur
       hinter Schwarz lag (FTB an/aus), nur einen Augenblick vom Programm war (die Regie hat beim „Weiter“ kurz umgeschaltet) oder die Regie es
       ausdrücklich verlangt (cut/take mit keep). FTB und ein Overlay darüber nehmen den Clip nicht vom Programm. */
    if (!on && P->wasOn) { P->offAt = qnow(); P->offTo = tOn ? tTo : gPgm.load(); }
    /* 0.15.2 (Runde 13): Lag nach dem Schwarz noch eine andere Quelle auf Sendung (z. B. eine Kamera), ist das ein neuer Einsatz – nicht mehr „aus Schwarz zurück“. */
    if (!on && st == 5 && P->offTo == SRC_BLACK && !tOn) { const int pg = gPgm.load(); if (pg != SRC_BLACK && pg != src) P->offTo = pg; }
    if (on && !P->wasOn && P->autoPlay && st == 5) { const double tn = qnow(); const char* why = P->offTo == SRC_BLACK ? "kam aus Schwarz zurück (FTB)" : tn - P->offAt < 0.7 ? "war nur kurz vom Programm" : tn < gPlKeepUntil.load() ? "von der Regie so verlangt" : nullptr;
      if (why) logf("Player %d: wieder auf Sendung – bleibt am Ende stehen (%s)", k + 1, why);
      else { std::lock_guard<std::mutex> l(P->m); P->gen++; P->ph = 0; P->seekTo = P->in; P->state = st = 3; P->cv.notify_all(); logf("Player %d: wieder auf Sendung – startet von vorn", k + 1); } }   // Runde 7: CUT auf gelaufenen Clip   // auf Sendung → läuft los (wie vMix „Auto Play“)
    if (!on && P->wasOn && st != 5) { if (P->offAir == 1 && st == 3) P->state = st = 4; else if (P->offAir == 2) { std::lock_guard<std::mutex> l(P->m); P->gen++; P->ph = 0; P->state = st = 2; P->cv.notify_all(); } }
    /* R11-8: Zurückspulen eines beendeten Clips erst, wenn er 0,7 s vom Programm ist – und nie hinter Schwarz (FTB). Sonst spulte schon ein
       kurzes Umschalten der Regie zurück, und der Clip lief beim Zurückkommen von vorn. */
    if (!on && P->wasOn && st == 5 && P->offAir == 2 && P->offTo != SRC_BLACK) P->rwPend = true;
    if (P->rwPend) { if (on || st != 5) P->rwPend = false; else if (qnow() - P->offAt > 0.7) { P->rwPend = false; std::lock_guard<std::mutex> l(P->m); P->gen++; P->ph = 0; P->state = st = 2; P->cv.notify_all(); } }
    P->wasOn = on;
    PFrame* pick = nullptr; bool ended = false;
    { std::lock_guard<std::mutex> l(P->m);
      if (st == 3) P->ph += per;
      double eps = per * 0.5;
      while (!P->q.empty() && P->q.front()->t <= P->ph + eps) { if (pick) { if (P->pool.size() < 8) { pick->drop(); P->pool.push_back(pick); } else delete pick; } pick = P->q.front(); P->q.pop_front(); }
      if (P->still && pick) { /* Standbild: bleibt */ }
      if (st == 3 && !P->still) { double L = plSegLen(P); bool noMore = P->decEnd && P->decGen == P->gen && P->q.empty() && !pick;   // Dateiende gilt nur für den aktuellen Durchgang (nach Cue/Seek/Neustart nicht)
        bool nLoop = P->endMode == 1 && P->loops > 0; double Lend = nLoop ? L * P->loops : L;
        if ((P->endMode != 1 || nLoop) && ((L > 0 && P->ph >= Lend - eps) || noMore)) ended = true;
        else if (!pick && P->q.empty() && !P->decEnd) P->under++; }
      P->cv.notify_all(); }
    if (pick) { if (P->show) plFreeFrame(P, P->show); P->show = pick; }
    if (ended) { P->state = 5; gPlEv++; int em = P->endMode == 1 ? P->afterMode : P->endMode, nx = P->nextSrc, tr = P->nextTr; double sec = P->nextSec; logf("Player %d: Ende (%s)", k + 1, em == 2 ? "NEXT" : em == 3 ? "STOP" : "HOLD");
      if (em == 2 && nx != SRC_BLACK && nx != src && afvGain(src) > 0) takeTo(nx, tr, sec);
      else if (em == 3 && gPgm.load() == src) takeTo(SRC_BLACK, tr, sec); }
    // ---- Bild auf die GPU (nur wenn ein neues da ist) ----
    if (!pick) continue; PFrame* f = pick;
    if (f->fmt >= 8) { plDrawHw(P, k, f); continue; }
    if (P->upFmt != f->fmt || P->upW != f->w || P->upH != f->h || P->upPitch != f->pitch) { bool hadY = P->yuv.r != nullptr, hadR = P->rgb.r != nullptr; for (auto& u : P->up) relLater(u); relLater(P->yuv.r); relLater(P->rgb.r);
      if (hadY || P->srvY < 0) P->srvY = srvRenew(P->srvY); if (hadR || P->srvR < 0) P->srvR = srvRenew(P->srvR); if (P->srvY < 0 || P->srvR < 0) { logf("Player %d: keine Grafik-Plätze frei", k + 1); continue; }
      if (f->fmt == 0) { mkTex(P->yuv, f->w / 2, f->h, P->srvY, -1, D3D12_RESOURCE_STATE_COPY_DEST); mkTex(P->rgb, f->w, f->h, P->srvR, RTV_PL0 + k, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
      else if (f->fmt == 6) { mkTex(P->yuv, f->w, f->h, P->srvY, -1, D3D12_RESOURCE_STATE_COPY_DEST, DXGI_FORMAT_BC3_UNORM); mkTex(P->rgb, f->w, f->h, P->srvR, RTV_PL0 + k, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }   // HAP Q: YCoCg → RGB im Shader
      else if (f->fmt >= 4) mkTex(P->rgb, f->w, f->h, P->srvR, -1, D3D12_RESOURCE_STATE_COPY_DEST, plDxgi(f->fmt));   // HAP: komprimierte Textur direkt
      else mkTex(P->rgb, f->w, f->h, P->srvR, RTV_PL0 + k, D3D12_RESOURCE_STATE_COPY_DEST, plDxgi(f->fmt));
      for (int s = 0; s < FRAMES; s++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)f->pitch * f->h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&P->up[s]); }
      P->upFmt = f->fmt; P->upW = f->w; P->upH = f->h; P->upPitch = f->pitch; logf("Player %d: %dx%d %s", k + 1, f->w, f->h, f->fmt == 0 ? "YUV (GPU-Wandlung)" : f->fmt == 2 ? "10 Bit RGB" : f->fmt == 3 ? "16 Bit RGBA (10/12 Bit mit Alpha)" : f->fmt == 4 ? "HAP (DXT1 direkt auf der GPU)" : f->fmt == 5 ? "HAP Alpha (DXT5 direkt auf der GPU)" : f->fmt == 6 ? "HAP Q (YCoCg auf der GPU)" : f->fmt == 7 ? "HAP R (BC7 direkt auf der GPU)" : "RGBA"); }
    uint8_t* mp = nullptr; D3D12_RANGE none = {0, 0}; if (!P->up[fi] || FAILED(P->up[fi]->Map(0, &none, (void**)&mp))) continue; memcpy(mp, f->px.data(), f->px.size()); D3D12_RANGE wr = {0, f->px.size()}; P->up[fi]->Unmap(0, &wr);
    Tex& T = f->fmt == 0 || f->fmt == 6 ? P->yuv : P->rgb; barrier(T.r, T.st, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = T.r; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION sl = {}; sl.pResource = P->up[fi]; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; sl.PlacedFootprint.Footprint = {f->fmt == 6 ? DXGI_FORMAT_BC3_UNORM : plDxgi(f->fmt), (UINT)(f->fmt == 0 ? f->w / 2 : f->w), (UINT)f->h, 1, f->pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &sl, nullptr); barrier(T.r, T.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (f->fmt == 0 || f->fmt == 6) { barrier(P->rgb.r, P->rgb.st, D3D12_RESOURCE_STATE_RENDER_TARGET); draw(rtv(P->rgb.rtv), f->w, f->h, P->yuv.srv, f->fmt == 6 ? psoYcocg : psoYuv, 0, 0, 1, 1, 1, -1, (float)f->w); barrier(P->rgb.r, P->rgb.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
    P->hasImg = true;
  }
}
static Tex* plTex(int src) { if (isK3(src)) return k3Tex(src); if (src >= 4000 && src < 4008) return ndiTex(src);   /* NDI-Eingänge (ndi.h) */ Player* P = plOf(src); return P && P->hasImg && P->rgb.r ? &P->rgb : nullptr; }

/* ---------- Ton der Player in die Summe (aus amixTick, gleicher Block) ---------- */
static void plMix(float* M, int N) {
  for (int k = 0; k < PL_N; k++) { Player* P = gPl[k]; if (!P || !P->hasA) continue; int st = P->state;
    if (st != 3) { P->pkL *= 0.8f; P->pkR *= 0.8f; continue; }
    float g = P->mute ? 0.f : P->vol.load(); if (P->afv) g *= std::min(1.f, plVis(SRC_PL0 + k));
    size_t want = (size_t)N * 2, got = 0; float pl = 0, pr = 0; std::vector<float> t(want, 0.f);
    { std::lock_guard<std::mutex> l(P->m); got = std::min(want, P->aq.size());
      for (size_t s = 0; s < got; s += 2) { t[s] = P->aq[s]; t[s + 1] = P->aq[s + 1]; pl = std::max(pl, std::fabs(t[s] * g)); pr = std::max(pr, std::fabs(t[s + 1] * g)); }
      P->aq.erase(P->aq.begin(), P->aq.begin() + got); P->cv.notify_all(); }
    busIn(SRC_PL0 + k, t.data(), N, g); (void)M;   // über den Kanalzug in den Mischer
    if (got < want && !P->decEnd) P->aUnder++;
    P->pkL = std::max(pl, P->pkL * 0.85f); P->pkR = std::max(pr, P->pkR * 0.85f); }
}

/* ---------- Overlay-Ebenen zeichnen (nach Bild-im-Bild, vor der Grafik) ---------- */
static void ovlDraw(Tex& dst, bool topPass) {   // zweimal pro Bild: unter der Grafik (topPass=false, Blenden fortschreiben), dann darüber
  static double last = 0; double now = qnow(), dt = last > 0 ? std::min(0.1, now - last) : 0; if (!topPass) last = now;
  std::lock_guard<std::mutex> l(gOvlM);
  for (Ovl& O : gOvl) { if (!topPass) { float st = (float)(dt * O.rate); O.a = O.want > O.a ? std::min(O.want, O.a + st) : std::max(O.want, O.a - st); }
    if (O.top != topPass || O.a <= 0.001f || O.src == SRC_BLACK) continue;
    Tex* T = isPl(O.src) || isK3(O.src) ? plTex(O.src) : nullptr;   /* Clips und 3D-Kulissen als Ebene; 2.8.4 (Fable N1): die Prüfung dahinter stand im Kommentar – ohne Bild stürzte die Maschine ab */
    if (!T && O.src >= 0 && O.src < (int)gIn.size() && gIn[O.src]->hasImg) T = &gIn[O.src]->rgb; if (!T) continue;
    float x, y, w, h; fit(T->w, T->h, dst.w, dst.h, x, y, w, h); draw(rtv(dst.rtv), dst.w, dst.h, T->srv, psoTex, x, y, w, h, O.a, -1, 0); }
}

/* ---------- Steuerkanal ---------- */
static std::string plInfo(Player* P, int k) {
  static const char* SN[] = {"leer", "lädt", "bereit", "läuft", "pause", "ende", "fehler"}; static const char* EN[] = {"hold", "loop", "next", "stop"};
  std::lock_guard<std::mutex> l(P->m); double L = plSegLen(P); auto db = [](float v) { return v > 1e-5f ? 20 * std::log10(v) : -100.0f; };
  return JW().n("p", k).n("src", SRC_PL0 + k).t("state", SN[std::max(0, std::min(6, P->state.load()))]).t("file", P->file).n("pos", std::lround(std::fmod(P->ph, L > 0 && P->endMode == 1 ? L : 1e18) * 1000) / 1000.0)
    .n("shown", P->show ? std::lround(P->show->t * 1000) / 1000.0 : -1.0).n("len", std::lround(L * 1000) / 1000.0).n("dur", P->dur).n("in", P->in).n("out", P->out).t("end", EN[std::max(0, std::min(3, P->endMode))]).n("next", P->nextSrc).n("w", P->w).n("h", P->h).n("fps", P->fps)
    .b("audio", P->hasA).b("alpha", P->alpha).b("still", P->still).b("hw", P->hwUsed).b("zeroCopy", P->hw12).t("codec", P->codec).n("vol", std::lround(db(P->vol) * 10) / 10.0).b("mute", P->mute).b("afv", P->afv).b("auto", P->autoPlay).n("offair", P->offAir)
    .n("under", (double)P->under).n("aunder", (double)P->aUnder).n("vis", std::lround(plVis(SRC_PL0 + k) * 100) / 100.0).n("L", std::lround(db(P->pkL))).n("R", std::lround(db(P->pkR))).t("error", P->err).done(); }
static void plApply(Player* P, const JObj& o) {   // Einstellungen übernehmen (unter P->m aufrufen)
  if (o.count("in")) P->in = std::max(0.0, jnum(o, "in", 0)); if (o.count("out")) P->out = std::max(0.0, jnum(o, "out", 0));
  std::string e = jstr(o, "end"); if (!e.empty()) P->endMode = e == "loop" ? 1 : e == "next" ? 2 : e == "stop" ? 3 : 0;
  if (o.count("loop") && jnum(o, "loop", 0)) P->endMode = 1;
  if (o.count("loops")) { P->loops = std::max(0, std::min(999, (int)jnum(o, "loops", 0))); P->loopsDone = 0; } if (o.count("after")) { int a = (int)jnum(o, "after", 0); P->afterMode = a == 2 || a == 3 ? a : 0; }
  if (o.count("next")) P->nextSrc = (int)jnum(o, "next", SRC_BLACK); if (o.count("tr")) P->nextTr = (int)jnum(o, "tr", 1); if (o.count("sec")) P->nextSec = std::max(0.0, std::min(10.0, jnum(o, "sec", 0.5)));
  if (o.count("vol")) P->vol = (float)std::pow(10.0, std::max(-90.0, std::min(12.0, jnum(o, "vol", 0))) / 20); if (o.count("mute")) P->mute = jnum(o, "mute", 0) != 0; if (o.count("afv")) P->afv = jnum(o, "afv", 1) != 0;
  if (o.count("auto")) P->autoPlay = jnum(o, "auto", 1) != 0; if (o.count("offair")) P->offAir = std::max(0, std::min(2, (int)jnum(o, "offair", 2))); if (o.count("hw")) P->hw = jnum(o, "hw", 1) != 0; if (o.count("d12")) P->d12 = jnum(o, "d12", 1) != 0; }
static std::string plHandle(const std::string& c, const JObj& o, std::function<void(std::string)> reply) {
  JW r; r.b("ok", true);
  std::unique_lock<std::mutex> plLock(gPlM);   // Player werden im Takt-Faden gelöscht – solange wir lesen, bleibt jeder gültig
  if (c == "pllist") { std::string a = "["; bool f = true; for (int k = 0; k < PL_N; k++) { Player* P = gPl[k]; if (!P) continue; if (!f) a += ","; f = false; a += plInfo(P, k); }
    return r.k("list").raw(a + "]").n("ev", (double)gPlEv).b("ffmpeg", ffAvailable()).n("program", gPgm).n("preview", gPvw).done(); }
  int k = (int)jnum(o, "p", -1);
  if (c == "plload") {   // Datei in Player k laden (k −1: freien nehmen); Antwort kommt, wenn das erste Bild da ist
    plLock.unlock();   // Laden wartet ggf. auf den Takt-Faden, der selbst gPlM braucht
    if (!ffAvailable()) return JW().b("ok", false).t("error", "Player-Bausteine (FFmpeg) fehlen in dieser App-Version").done();
    std::string file = jstr(o, "file"); if (file.empty()) return JW().b("ok", false).t("error", "keine Datei").done();
    { std::wstring wf; int n = MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, nullptr, 0); wf.resize(n > 0 ? n - 1 : 0); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, file.c_str(), -1, &wf[0], n); if (GetFileAttributesW(wf.c_str()) == INVALID_FILE_ATTRIBUTES) return JW().b("ok", false).t("error", "Datei nicht gefunden").done(); }
    if (k < 0) { for (int q = 0; q < PL_N; q++) if (!gPl[q]) { k = q; break; } if (k < 0) return JW().b("ok", false).t("error", "alle 16 Player belegt").done(); }
    if (k >= PL_N) return JW().b("ok", false).t("error", "Player 0–15").done();
    Player* P = new Player(); P->k = k; P->file = file; plApply(P, o); P->state = 1; P->loadReply = reply;
    { std::lock_guard<std::mutex> l(gPlAliveM); gPlAlive.insert(P); }
    Player* old = nullptr; { std::lock_guard<std::mutex> l(gPlM); old = gPl[k]; gPl[k] = P; } if (old) plReap(old);   // alter Player im selben Platz: nebenher abbauen
    P->th = std::thread(plDecode, P); logf("Player %d: lade %s", k + 1, file.c_str());
    std::thread([P] { Sleep(15000); std::lock_guard<std::mutex> a(gPlAliveM); if (!gPlAlive.count(P)) return; std::function<void(std::string)> rp; { std::lock_guard<std::mutex> l(P->m); rp.swap(P->loadReply); } if (rp) rp(JW().b("ok", false).t("error", "Laden dauert zu lange").done()); }).detach();
    return ""; }
  if (k < 0 || k >= PL_N || !gPl[k]) return JW().b("ok", false).t("error", "Player nicht geladen").done();
  Player* P = gPl[k];
  if (c == "plplay") { int st = P->state; if (st == 5) { std::lock_guard<std::mutex> l(P->m); P->gen++; P->ph = 0; P->decEnd = false; P->seekTo = P->in; P->cv.notify_all(); } if (st >= 2 && st <= 5) P->state = 3; return r.done(); }
  if (c == "plpause") { if (P->state == 3) P->state = 4; return r.done(); }
  if (c == "plcue") { std::lock_guard<std::mutex> l(P->m); P->gen++; P->ph = 0; P->seekTo = -1; if (P->state != 6) P->state = 2; P->cv.notify_all(); return r.done(); }
  if (c == "plseek") { double t = std::max(0.0, jnum(o, "t", 0)); std::lock_guard<std::mutex> l(P->m); double L = plSegLen(P); if (L > 0) t = std::min(t, std::max(0.0, L - 0.08)); /* 0.15.3: nie genau aufs Ende – sonst kommt kein Bild mehr (schwarz) */ P->seekTo = P->in + t; P->ph = t; P->gen++; P->decEnd = false;   /* sonst sieht der Takt noch das alte Dateiende und meldet sofort wieder „Ende“ (Runde 6: „Von vorn“ blieb bei 0,04 s stehen) */ if (P->state == 5) P->state = 4; P->cv.notify_all(); return r.done(); }
  if (c == "plset") { std::lock_guard<std::mutex> l(P->m); bool reseek = o.count("in") || o.count("out"); plApply(P, o); if (reseek && P->state == 2) { P->gen++; P->ph = 0; } P->cv.notify_all(); return r.done(); }
  if (c == "plclose") { plLock.unlock(); plClose(k); return r.done(); }
  return JW().b("ok", false).t("error", "unbekannter Player-Befehl").done();
}
