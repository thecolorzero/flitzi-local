/* ===== Ton-Bearbeitung der Videomaschine: Kanalzug pro Quelle + Summe =====
   Alles 32-Bit-Gleitkomma, 48 kHz, Stereo, im Takt der Maschine (Block = ein Bild). Reines C++ ohne Betriebssystem-Bezug.
   Kanalzug (Reihenfolge wie im Broadcast-Pult): Trittschall → Gate → Rauschminderung → De-Esser → EQ → Kompressor → Effekt → Limiter → Ducking.
   Summe: Kompressor → Lautheit (EBU R128 / ITU-R BS.1770) → True-Peak-Limiter.
   Jede Stufe meldet, ob und wie viel sie verzögert; der Laufzeitausgleich richtet alle Spuren auf die langsamste aus. */
#pragma once
#include <cmath>
#include <vector>
#include <array>
#include <complex>
#include <algorithm>
#include <string>
#include <map>
#include <mutex>
#include <cstring>
#ifdef FZ_RNNOISE
extern "C" { typedef struct DenoiseState DenoiseState; DenoiseState* rnnoise_create(void* model); void rnnoise_destroy(DenoiseState* st); float rnnoise_process_frame(DenoiseState* st, float* out, const float* in); }
#endif

namespace fzdsp {
static const double SR = 48000.0, PI = 3.14159265358979323846;
static inline float db2g(double d) { return (float)std::pow(10.0, d / 20.0); }
static inline double g2db(double g) { return g > 1e-9 ? 20.0 * std::log10(g) : -180.0; }
static inline double coef(double ms) { return ms <= 0 ? 0.0 : std::exp(-1.0 / (ms * 0.001 * SR)); }

/* ---------- Biquad (RBJ-Kochbuch) ---------- */
struct Biquad { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] = {0, 0}, z2[2] = {0, 0};
  void set(int type, double f, double q, double gdb) { double A = std::pow(10.0, gdb / 40.0), w = 2 * PI * std::min(f, SR * 0.49) / SR, c = std::cos(w), s = std::sin(w), al = s / (2 * q), B0, B1, B2, A0, A1, A2;
    switch (type) {
      case 0: B0 = (1 + c) / 2; B1 = -(1 + c); B2 = (1 + c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;   // Hochpass
      case 1: B0 = (1 - c) / 2; B1 = 1 - c; B2 = (1 - c) / 2; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;      // Tiefpass
      case 2: B0 = 1 + al * A; B1 = -2 * c; B2 = 1 - al * A; A0 = 1 + al / A; A1 = -2 * c; A2 = 1 - al / A; break; // Glocke
      case 3: { double sq = 2 * std::sqrt(A) * al; B0 = A * ((A + 1) - (A - 1) * c + sq); B1 = 2 * A * ((A - 1) - (A + 1) * c); B2 = A * ((A + 1) - (A - 1) * c - sq); A0 = (A + 1) + (A - 1) * c + sq; A1 = -2 * ((A - 1) + (A + 1) * c); A2 = (A + 1) + (A - 1) * c - sq; break; }   // Kuhschwanz tief
      case 4: { double sq = 2 * std::sqrt(A) * al; B0 = A * ((A + 1) + (A - 1) * c + sq); B1 = -2 * A * ((A - 1) + (A + 1) * c); B2 = A * ((A + 1) + (A - 1) * c - sq); A0 = (A + 1) - (A - 1) * c + sq; A1 = 2 * ((A - 1) - (A + 1) * c); A2 = (A + 1) - (A - 1) * c - sq; break; }    // Kuhschwanz hoch
      default: B0 = al; B1 = 0; B2 = -al; A0 = 1 + al; A1 = -2 * c; A2 = 1 - al; break;   // Bandpass
    } b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0; }
  inline float run(int ch, float x) { double y = b0 * x + z1[ch]; z1[ch] = b1 * x - a1 * y + z2[ch]; z2[ch] = b2 * x - a2 * y; return (float)y; } };

/* ---------- Verzögerungsleitung (für Laufzeitausgleich und Vorausschau) ---------- */
struct Delay { std::vector<float> b; size_t w = 0; int n = 0;
  void set(int samples) { if (samples == n && !b.empty()) return; n = std::max(0, samples); b.assign((size_t)(n + 1) * 2, 0.f); w = 0; }
  inline void run(float& l, float& r) { if (n <= 0) return; size_t L = b.size() / 2; b[w * 2] = l; b[w * 2 + 1] = r; size_t rd = (w + L - (size_t)n) % L; l = b[rd * 2]; r = b[rd * 2 + 1]; w = (w + 1) % L; } };

/* ---------- Gate ---------- */
struct Gate { double env = 0, g = 0; int hold = 0;
  void run(float* x, int N, double thrDb, double rangeDb, float& red) { double th = db2g(thrDb), lo = db2g(rangeDb), at = coef(1), rl = coef(150), ev = coef(5); double mn = 1;
    for (int i = 0; i < N; i++) { double a = std::max(std::fabs(x[2 * i]), std::fabs(x[2 * i + 1])); env = a > env ? a : env * ev + a * (1 - ev);
      bool open = env > th || (env > th * 0.7 && g > 0.5); if (open) hold = (int)(SR * 0.12); else if (hold > 0) hold--;
      double tgt = (open || hold > 0) ? 1.0 : lo; g = tgt > g ? tgt + (g - tgt) * at : tgt + (g - tgt) * rl; x[2 * i] *= (float)g; x[2 * i + 1] *= (float)g; mn = std::min(mn, g); }
    red = (float)g2db(mn); } };

/* ---------- Kompressor (vorwärts, Stereo gekoppelt, weiches Knie) ---------- */
struct Comp { double env = 0, gr = 0;
  void run(float* x, int N, double thr, double ratio, double atk, double rel, double knee, double makeup, float& red) {
    double ca = coef(atk), cr = coef(rel), mk = db2g(makeup), mx = 0;
    double cd = coef(40); for (int i = 0; i < N; i++) { double a0 = std::max(std::fabs(x[2 * i]), std::fabs(x[2 * i + 1])); env = a0 > env ? a0 : env * cd; double lv = g2db(env), over = lv - thr, want;   // Spitzenhalten: kein Wackeln mit der Schwingung
      if (2 * over < -knee) want = 0; else if (2 * std::fabs(over) <= knee) want = (1 / ratio - 1) * (over + knee / 2) * (over + knee / 2) / (2 * knee); else want = (1 / ratio - 1) * over;
      double t = -want; gr = t > gr ? t + (gr - t) * ca : t + (gr - t) * cr; double g = db2g(-gr) * mk; x[2 * i] *= (float)g; x[2 * i + 1] *= (float)g; mx = std::max(mx, gr); }
    red = (float)-mx; } };

/* ---------- Limiter mit Vorausschau (Spitzen werden erkannt, bevor sie ankommen) ---------- */
struct Limiter { Delay dl; std::vector<float> pk; size_t pw = 0; double g = 1; int la = 72; double tpl = 0, tpr = 0;
  int latency() const { return la; }
  void run(float* x, int N, double ceilDb, double relMs, float& red, bool truePeak = false) {
    if ((int)pk.size() != la + 1) { pk.assign((size_t)la + 1, 0.f); dl.set(la); pw = 0; }
    double c = db2g(ceilDb), cr = coef(relMs), mn = 1;
    for (int i = 0; i < N; i++) { float l = x[2 * i], r = x[2 * i + 1]; double a = std::max(std::fabs(l), std::fabs(r));
      if (truePeak) { for (int k = 1; k < 4; k++) { double t = k / 4.0; a = std::max(a, std::max(std::fabs(tpl + (l - tpl) * t), std::fabs(tpr + (r - tpr) * t))); } a *= 1.02; tpl = l; tpr = r; }   // Zwischen-Abtastwerte (4-fach) gegen True-Peak
      pk[pw] = (float)a; pw = (pw + 1) % pk.size(); double m = 0; for (float v : pk) m = std::max(m, (double)v);   // Spitze im Vorausschau-Fenster
      double tgt = m > c ? c / m : 1.0; g = tgt < g ? g + (tgt - g) * (1.0 / std::max(1, la / 2)) : tgt + (g - tgt) * cr; if (m * g > c) g = c / m;
      dl.run(l, r); x[2 * i] = (float)(l * g); x[2 * i + 1] = (float)(r * g); mn = std::min(mn, g); }
    red = (float)g2db(mn); } };

/* ---------- De-Esser: S-Laute (5–9 kHz) nur dann leiser, wenn sie herausstechen ---------- */
struct DeEss { Biquad hp, bp; double env = 0, gr = 0;
  void prep(double f) { hp.set(0, f, 0.707, 0); bp.set(5, f * 1.3, 1.2, 0); }
  void run(float* x, int N, double thr, double maxRed, float& red) { double ca = coef(1), cr = coef(60), mx = 0;
    for (int i = 0; i < N; i++) { for (int ch = 0; ch < 2; ch++) { float s = x[2 * i + ch], hi = hp.run(ch, s), sc = bp.run(ch, s); double a = std::fabs(sc); if (ch == 0) env = a > env ? a + (env - a) * ca : a + (env - a) * cr;
        double over = g2db(env) - thr, t = over > 0 ? std::min(maxRed, over * 0.7) : 0; if (ch == 0) { gr = t > gr ? t : t + (gr - t) * cr; mx = std::max(mx, gr); }
        x[2 * i + ch] = (s - hi) + hi * db2g(-gr); } }
    red = (float)-mx; } };

/* ---------- Klassische Rauschminderung (Spektral, ohne KI): lernt das Rauschen in Sprechpausen ---------- */
struct SpecNR { static const int F = 1024, H = 512; std::vector<float> win, inb[2], outb[2]; std::vector<double> noise; int fill = 0; bool learned = false; int learnN = 0; std::vector<float> outq[2]; size_t oq = 0;
  int latency() const { return F; }
  void init() { win.resize(F); for (int i = 0; i < F; i++) win[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2 * PI * i / F)); for (int c = 0; c < 2; c++) { inb[c].assign(F, 0.f); outb[c].assign(F, 0.f); outq[c].assign(0, 0.f); } noise.assign(F / 2 + 1, 0.0); fill = 0; }
  static void fft(std::vector<std::complex<double>>& a, bool inv) { size_t n = a.size(); for (size_t i = 1, j = 0; i < n; i++) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) { double ang = 2 * PI / len * (inv ? 1 : -1); std::complex<double> wl(std::cos(ang), std::sin(ang)); for (size_t i = 0; i < n; i += len) { std::complex<double> w(1); for (size_t j = 0; j < len / 2; j++) { auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } } }
    if (inv) for (auto& v : a) v /= (double)n; }
  void frame(double amount) { std::vector<std::complex<double>> s[2]; double e = 0; std::vector<double> mag(F / 2 + 1, 0.0);
    for (int c = 0; c < 2; c++) { s[c].resize(F); for (int i = 0; i < F; i++) s[c][i] = inb[c][i] * win[i]; fft(s[c], false); }
    for (int k = 0; k <= F / 2; k++) { mag[k] = (std::abs(s[0][k]) + std::abs(s[1][k])) * 0.5; e += mag[k]; }
    // Rauschprofil: in leisen Abschnitten (Energie nahe am bisherigen Minimum) nachführen
    double ne = 0; for (double v : noise) ne += v; if (!learned || e < ne * 1.6) { double a = learned ? 0.92 : 0.5; for (int k = 0; k <= F / 2; k++) noise[k] = a * noise[k] + (1 - a) * mag[k]; if (++learnN > 8) learned = true; }
    for (int k = 0; k <= F / 2; k++) { double g = mag[k] > 1e-12 ? std::max(0.0, 1.0 - amount * noise[k] / mag[k]) : 0.0; g = std::max(g, 0.12); for (int c = 0; c < 2; c++) { s[c][k] *= g; if (k > 0 && k < F / 2) s[c][F - k] = std::conj(s[c][k]); } }
    for (int c = 0; c < 2; c++) { fft(s[c], true); for (int i = 0; i < F; i++) outb[c][i] += (float)s[c][i].real() * win[i]; for (int i = 0; i < H; i++) outq[c].push_back(outb[c][i]); outb[c].erase(outb[c].begin(), outb[c].begin() + H); outb[c].resize(F, 0.f); inb[c].erase(inb[c].begin(), inb[c].begin() + H); inb[c].resize(F, 0.f); } }
  void run(float* x, int N, double amount) { if (win.empty()) init();
    for (int i = 0; i < N; i++) { for (int c = 0; c < 2; c++) inb[c][F - H + fill] = x[2 * i + c]; if (++fill == H) { fill = 0; frame(amount); }
      for (int c = 0; c < 2; c++) { if (oq < outq[c].size()) x[2 * i + c] = outq[c][oq]; else x[2 * i + c] = 0.f; } if (oq < outq[0].size()) oq++; if (oq >= 4096) { for (int c = 0; c < 2; c++) outq[c].erase(outq[c].begin(), outq[c].begin() + oq); oq = 0; } } } };

/* ---------- KI-Entrauscher RNNoise (Xiph, BSD-Lizenz): 10-ms-Rahmen, je Kanal ein Zustand ---------- */
struct RNN {
#ifdef FZ_RNNOISE
  DenoiseState* st[2] = {nullptr, nullptr};
#endif
  float in[2][480] = {}, out[2][480] = {}; int pos = 0; bool ok = false;
  int latency() const { return 480; }
  bool avail() const {
#ifdef FZ_RNNOISE
    return true;
#else
    return false;
#endif
  }
  ~RNN() {
#ifdef FZ_RNNOISE
    for (auto* s : st) if (s) rnnoise_destroy(s);
#endif
  }
  void run(float* x, int N, double mix) {
#ifdef FZ_RNNOISE
    if (!st[0]) { st[0] = rnnoise_create(nullptr); st[1] = rnnoise_create(nullptr); }
    for (int i = 0; i < N; i++) { for (int c = 0; c < 2; c++) { float o = out[c][pos]; in[c][pos] = x[2 * i + c] * 32768.f; x[2 * i + c] = o / 32768.f; }
      if (++pos == 480) { pos = 0; for (int c = 0; c < 2; c++) { float tmp[480]; rnnoise_process_frame(st[c], tmp, in[c]); for (int k = 0; k < 480; k++) out[c][k] = tmp[k] * (float)mix + in[c][k] * (float)(1 - mix); } } }
#else
    (void)x; (void)N; (void)mix;
#endif
  } };

/* ---------- Stimmeffekte: Tonhöhe (zwei überblendete Lese-Köpfe), Roboter, Telefon, Halle ---------- */
struct Pitch { std::vector<float> b; size_t w = 0; double ph = 0; static const int L = 4096, WIN = 1920;
  int latency() const { return WIN / 2; }
  void run(float* x, int N, double semis) { if (b.empty()) b.assign((size_t)L * 2, 0.f); double r = std::pow(2.0, semis / 12.0), step = 1.0 - r;
    for (int i = 0; i < N; i++) { b[w * 2] = x[2 * i]; b[w * 2 + 1] = x[2 * i + 1];
      ph += step; while (ph < 0) ph += WIN; while (ph >= WIN) ph -= WIN; double p2 = std::fmod(ph + WIN / 2.0, (double)WIN);
      auto tap = [&](double d, int c) { double rp = (double)w - d - 2; while (rp < 0) rp += L; size_t i0 = (size_t)rp % L, i1 = (i0 + 1) % L; double f = rp - std::floor(rp); return b[i0 * 2 + c] * (1 - f) + b[i1 * 2 + c] * f; };
      double g1 = std::sin(PI * ph / WIN), g2 = std::sin(PI * p2 / WIN); g1 *= g1; g2 *= g2;
      for (int c = 0; c < 2; c++) x[2 * i + c] = (float)(tap(ph, c) * g1 + tap(p2, c) * g2);
      w = (w + 1) % L; } } };
struct Reverb {   // Freeverb (gemeinfrei): 8 Kammfilter + 4 Allpässe je Seite
  struct CombF { std::vector<float> b; size_t i = 0; float st = 0; float run(float x, float fb, float damp) { float o = b[i]; st = o * (1 - damp) + st * damp; b[i] = x + st * fb; if (++i >= b.size()) i = 0; return o; } };
  struct AllP { std::vector<float> b; size_t i = 0; float run(float x) { float o = b[i]; float y = -x + o; b[i] = x + o * 0.5f; if (++i >= b.size()) i = 0; return y; } };
  CombF cb[2][8]; AllP ap[2][4]; bool init = false;
  void run(float* x, int N, double room, double wet) { if (!init) { const int C[8] = {1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116}, A[4] = {556, 441, 341, 225}; for (int c = 0; c < 2; c++) { for (int k = 0; k < 8; k++) cb[c][k].b.assign((size_t)((C[k] + c * 23) * 48000 / 44100), 0.f); for (int k = 0; k < 4; k++) ap[c][k].b.assign((size_t)((A[k] + c * 23) * 48000 / 44100), 0.f); } init = true; }
    float fb = (float)(0.7 + room * 0.28), dm = 0.2f; for (int i = 0; i < N; i++) { float in = (x[2 * i] + x[2 * i + 1]) * 0.015f; for (int c = 0; c < 2; c++) { float o = 0; for (auto& k : cb[c]) o += k.run(in, fb, dm); for (auto& a : ap[c]) o = a.run(o); x[2 * i + c] = (float)(x[2 * i + c] * (1 - wet * 0.5) + o * wet); } } } };

/* ---------- Effekt-Rückwege (wie am Pult: Sends → ein Hall bzw. ein Delay für alle, nur Effektsignal) ---------- */
struct FxHall { Reverb r; Delay pre; Biquad lo, hi;
  void run(const float* in, float* out, int N, double size, double preMs, double damp) { pre.set((int)(std::max(0.0, std::min(250.0, preMs)) * SR / 1000)); lo.set(0, 180, 0.707, 0); hi.set(1, 9000 - damp * 6000, 0.707, 0);
    if (!r.init) { std::vector<float> z(2, 0.f); r.run(z.data(), 1, 0.5, 0); }
    float fb = (float)(0.72 + std::max(0.0, std::min(1.0, size)) * 0.27), dm = (float)(0.15 + damp * 0.5);
    for (int i = 0; i < N; i++) { float a = in[2 * i], b = in[2 * i + 1]; pre.run(a, b); float m = (lo.run(0, a) + lo.run(1, b)) * 0.015f;
      for (int c = 0; c < 2; c++) { float o = 0; for (auto& k : r.cb[c]) o += k.run(m, fb, dm); for (auto& ap : r.ap[c]) o = ap.run(o); out[2 * i + c] = hi.run(c, o); } } } };
struct FxDelay { std::vector<float> b; size_t w = 0; Biquad tone[2]; double cur = 0;
  void run(const float* in, float* out, int N, double ms, double fb, double toneHz, bool ping) { const size_t L = (size_t)(SR * 2.1); if (b.empty()) b.assign(L * 2, 0.f);
    double tgt = std::max(10.0, std::min(2000.0, ms)) * SR / 1000.0; if (cur <= 0) cur = tgt; tone[0].set(1, toneHz, 0.707, 0); tone[1].set(1, toneHz, 0.707, 0); float f = (float)std::max(0.0, std::min(0.92, fb));
    for (int i = 0; i < N; i++) { cur += (tgt - cur) * 0.0005; double rp = (double)w - cur; while (rp < 0) rp += L; size_t i0 = (size_t)rp % L, i1 = (i0 + 1) % L; double fr = rp - std::floor(rp);
      float dl = (float)(b[i0 * 2] * (1 - fr) + b[i1 * 2] * fr), dr = (float)(b[i0 * 2 + 1] * (1 - fr) + b[i1 * 2 + 1] * fr);
      float fl = tone[0].run(0, dl), fr2 = tone[1].run(0, dr);   // Klangfarbe im Rücklauf: jede Wiederholung etwas dunkler
      if (ping) { b[w * 2] = (in[2 * i] + in[2 * i + 1]) * 0.5f + fr2 * f; b[w * 2 + 1] = fl * f; }   // Ping-Pong: links → rechts → links …
      else { b[w * 2] = in[2 * i] + fl * f; b[w * 2 + 1] = in[2 * i + 1] + fr2 * f; }
      out[2 * i] = dl; out[2 * i + 1] = dr; w = (w + 1) % L; } } };

/* ---------- Einstellungen eines Kanalzugs ---------- */
struct StripCfg {
  bool on = true;
  bool hpf = false; double hpfHz = 80;
  bool gate = false; double gateThr = -50, gateRange = -40;
  int nr = 0; double nrAmt = 1.0;   // 0 aus, 1 klassisch (Spektral), 2 KI RNNoise
  bool deess = false; double deessHz = 6000, deessThr = -30, deessMax = 8;
  bool eq = false; double eqLow = 0, eqLowHz = 120, eqMid = 0, eqMidHz = 800, eqMidQ = 1, eqPres = 0, eqPresHz = 3500, eqHigh = 0, eqHighHz = 10000;
  bool comp = false; double cThr = -20, cRatio = 3, cAtk = 10, cRel = 150, cKnee = 6, cMake = 0;
  int fx = 0; double fxAmt = 0.5;   // 0 aus, 1 Tonhöhe, 2 Comic, 3 Riese, 4 Roboter, 5 Telefon, 6 Halle, 7 Megafon
  double pitchSemi = 0;
  bool lim = false; double limCeil = -1;
  bool duck = false; std::vector<int> duckTargets; double duckDb = -12, duckAtk = 150, duckRel = 600, duckThr = -40;
  /* 6-Band-EQ (frei wählbar, wie Pro-Q): ersetzt die vier festen Bänder, wenn peq an ist.
     Typ: 0 Low-Cut, 1 Kuhschwanz tief, 2 Glocke, 3 Kuhschwanz hoch, 4 High-Cut */
  bool peq = false; struct Band { bool on = false; int type = 2; double f = 1000, g = 0, q = 1; } pb[6];
  /* Reihenfolge der Bausteine (frei sortierbar): 0 Low-Cut, 1 Gate, 2 Entrauscher, 3 De-Esser, 4 EQ, 5 Kompressor, 6 Effekt, 7 Limiter.
     Standard = Broadcast-Reihenfolge. Ungültige Listen werden verworfen. */
  int ord[8] = {0, 1, 2, 3, 4, 5, 6, 7};
};
static int stripLatency(const StripCfg& c, bool rnnAvail) { if (!c.on) return 0; int L = 0; if (c.nr == 1) L += SpecNR::F; if (c.nr == 2 && rnnAvail) L += 480; if (c.fx >= 1 && c.fx <= 3) L += Pitch::WIN / 2; if (c.lim) L += 72; return L; }

/* ---------- Kanalzug ---------- */
struct Strip { StripCfg cfg; Biquad hpf, eqL, eqM, eqP, eqH, telLo, telHi, peqB[6]; Gate gate; SpecNR spec; RNN rnn; DeEss de; Comp comp; Pitch pitch; Reverb rev; Limiter lim; Delay comp_dl; double ringPh = 0;
  float grGate = 0, grDe = 0, grComp = 0, grLim = 0; double activity = 0; float duckGain = 1, duckCur = 1; int lat = 0; double lvlIn = 0, lvlOut = 0; std::string cfgKey;
  void prep() { const StripCfg& c = cfg; hpf.set(0, c.hpfHz, 0.707, 0); eqL.set(3, c.eqLowHz, 0.707, c.eqLow); eqM.set(2, c.eqMidHz, c.eqMidQ, c.eqMid); eqP.set(2, c.eqPresHz, 0.9, c.eqPres); eqH.set(4, c.eqHighHz, 0.707, c.eqHigh); de.prep(c.deessHz); telLo.set(0, 320, 0.8, 0); telHi.set(1, 3300, 0.8, 0);
    static const int T[5] = {0, 3, 2, 4, 1}; for (int k = 0; k < 6; k++) { const auto& B = c.pb[k]; int t = std::max(0, std::min(4, B.type)); double q = t == 0 || t == 4 ? std::max(0.3, std::min(2.0, B.q)) : std::max(0.1, std::min(18.0, B.q)); peqB[k].set(T[t], std::max(20.0, std::min(20000.0, B.f)), q, t == 0 || t == 4 ? 0 : std::max(-24.0, std::min(24.0, B.g))); } }
  void process(float* x, int N, int compTarget) { const StripCfg& c = cfg; double li = 0; for (int i = 0; i < N * 2; i++) li = std::max(li, (double)std::fabs(x[i])); lvlIn = li;
    grGate = grDe = grComp = grLim = 0;
    if (c.on) for (int step = 0; step < 8; step++) switch (c.ord[step]) {
      case 0: if (c.hpf) for (int i = 0; i < N; i++) for (int ch = 0; ch < 2; ch++) x[2 * i + ch] = hpf.run(ch, x[2 * i + ch]); break;
      case 1: if (c.gate) gate.run(x, N, c.gateThr, c.gateRange, grGate); break;
      case 2: if (c.nr == 1) spec.run(x, N, c.nrAmt); else if (c.nr == 2) rnn.run(x, N, std::min(1.0, c.nrAmt)); break;
      case 3: if (c.deess) de.run(x, N, c.deessThr, c.deessMax, grDe); break;
      case 4: if (c.peq) { for (int k = 0; k < 6; k++) if (c.pb[k].on) for (int i = 0; i < N; i++) for (int ch = 0; ch < 2; ch++) x[2 * i + ch] = peqB[k].run(ch, x[2 * i + ch]); }
      else if (c.eq) for (int i = 0; i < N; i++) for (int ch = 0; ch < 2; ch++) { float v = x[2 * i + ch]; v = eqL.run(ch, v); v = eqM.run(ch, v); v = eqP.run(ch, v); v = eqH.run(ch, v); x[2 * i + ch] = v; } break;
      case 5: if (c.comp) comp.run(x, N, c.cThr, c.cRatio, c.cAtk, c.cRel, c.cKnee, c.cMake, grComp); break;
      case 6: if (c.fx == 1) pitch.run(x, N, c.pitchSemi); else if (c.fx == 2) pitch.run(x, N, 6); else if (c.fx == 3) pitch.run(x, N, -6);
      else if (c.fx == 4) { for (int i = 0; i < N; i++) { double m = std::sin(ringPh); ringPh += 2 * PI * 55 / SR; for (int ch = 0; ch < 2; ch++) x[2 * i + ch] = (float)(x[2 * i + ch] * (1 - c.fxAmt) + x[2 * i + ch] * m * c.fxAmt * 1.6); } if (ringPh > 1e6) ringPh = std::fmod(ringPh, 2 * PI); }
      else if (c.fx == 5 || c.fx == 7) for (int i = 0; i < N; i++) for (int ch = 0; ch < 2; ch++) { float v = telHi.run(ch, telLo.run(ch, x[2 * i + ch])); if (c.fx == 7) v = (float)std::tanh(v * 3.0) * 0.6f; x[2 * i + ch] = v; }
      else if (c.fx == 6) rev.run(x, N, 0.5 + c.fxAmt * 0.4, c.fxAmt * 0.6); break;
      case 7: if (c.lim) lim.run(x, N, c.limCeil, 80, grLim); break;
    }
    // Laufzeitausgleich: auf die langsamste Spur auffüllen
    comp_dl.set(std::max(0, compTarget - lat)); for (int i = 0; i < N; i++) comp_dl.run(x[2 * i], x[2 * i + 1]);
    double lo = 0; for (int i = 0; i < N * 2; i++) lo = std::max(lo, (double)std::fabs(x[i])); lvlOut = lo;
    double a = coef(c.duckAtk > 0 ? 20 : 20); activity = std::max(lo, activity * 0.92); (void)a; } };

/* ---------- Lautheit nach ITU-R BS.1770 / EBU R128 (K-Bewertung, Momentan 400 ms, Kurzzeit 3 s, Integriert mit Gates) ---------- */
struct Loudness { Biquad k1, k2; std::vector<double> blocks; double acc = 0; int accN = 0; std::vector<double> ms100; double M = -70, S = -70, I = -70, tp = 0;
  Loudness() { k1.b0 = 1.53512485958697; k1.b1 = -2.69169618940638; k1.b2 = 1.19839281085285; k1.a1 = -1.69065929318241; k1.a2 = 0.73248077421585;   // 48 kHz Koeffizienten aus BS.1770
    k2.b0 = 1.0; k2.b1 = -2.0; k2.b2 = 1.0; k2.a1 = -1.99004745483398; k2.a2 = 0.99007225036621; }
  void reset() { blocks.clear(); ms100.clear(); I = -70; tp = 0; }
  void run(const float* x, int N) { for (int i = 0; i < N; i++) { double e = 0; for (int c = 0; c < 2; c++) { double v = k2.run(c, k1.run(c, x[2 * i + c])); e += v * v; tp = std::max(tp, (double)std::fabs(x[2 * i + c])); } acc += e; if (++accN == 4800) { ms100.push_back(acc / 4800); acc = 0; accN = 0;
        if (ms100.size() > 30) ms100.erase(ms100.begin()); auto ld = [](double z) { return z > 1e-12 ? -0.691 + 10 * std::log10(z) : -70.0; };
        auto mean = [&](size_t n) { n = std::min(n, ms100.size()); double s = 0; for (size_t k = ms100.size() - n; k < ms100.size(); k++) s += ms100[k]; return n ? s / n : 0.0; };
        M = ld(mean(4)); S = ld(mean(30)); if (ms100.size() >= 4) { double z = mean(4); if (ld(z) > -70) { blocks.push_back(z); if (blocks.size() > 36000 * 10) blocks.erase(blocks.begin(), blocks.begin() + 36000); }
          double s = 0; for (double b : blocks) s += b; double ab = blocks.empty() ? 0 : s / blocks.size(), rel = ld(ab) - 10, s2 = 0; size_t n2 = 0; for (double b : blocks) if (ld(b) > rel) { s2 += b; n2++; } I = n2 ? ld(s2 / n2) : -70; } } } } };

/* ---------- Summe ---------- */
struct MasterCfg { bool comp = false; double cThr = -18, cRatio = 2.5, cAtk = 20, cRel = 250, cMake = 3; bool agc = false; double target = -16, agcMax = 9; bool lim = true; double ceil = -1.0; bool latComp = false; };
struct Master { MasterCfg cfg; Comp comp; Limiter lim; Loudness loud; double agcG = 0; float grComp = 0, grLim = 0;
  int latency() const { return cfg.lim ? lim.latency() : 0; }
  void process(float* x, int N) {
    if (cfg.comp) comp.run(x, N, cfg.cThr, cfg.cRatio, cfg.cAtk, cfg.cRel, 6, cfg.cMake, grComp); else grComp = 0;
    if (cfg.agc && loud.S > -50) { double want = std::max(-cfg.agcMax, std::min(cfg.agcMax, agcG + (cfg.target - loud.S))); agcG += (want - agcG) * 0.004; }   // langsam, ohne Pumpen
    else if (!cfg.agc) agcG *= 0.99;
    if (std::fabs(agcG) > 0.01) { float g = db2g(agcG); for (int i = 0; i < N * 2; i++) x[i] *= g; }
    if (cfg.lim) lim.run(x, N, cfg.ceil, 120, grLim, true); else grLim = 0;
    loud.run(x, N); } };
}   // namespace fzdsp
