/* 2.8.5 (Fable N5) – Ton-Angleichung für frei laufende Eingänge (Kamera-Ton über SDI).
   Die Kamera läuft mit ihrem eigenen Quarz, die Maschine mit ihrem Takt. Damit der Ton nicht gegen das Bild wegläuft, hält dieser Baustein
   einen kleinen Vorrat (Standard: 3 Bilder) und gleicht die Abtastrate ganz langsam an.

   Regeln:
   - Solange der Vorrat im Band liegt (Soll ± 5 ms), wird 1:1 gelesen – ganzzahlig, ohne jede Rechnung am Ton.
   - Verlässt er das Band, wird die Rate sanft verstellt (höchstens 500 ppm, Änderung höchstens 2 ppm je Block) und mit einem
     24-Punkt-Filter (Fenster-Sinc) gelesen, bis der Vorrat wieder in der Mitte liegt.
   - Der Vorrat wird stetig gemessen: Proben im Puffer plus das, was die Quelle seit dem letzten Paket schon erzeugt haben muss.
     So springt die Messung nicht um ein ganzes Paket, nur weil ein Paket kurz vor oder nach dem Lesen ankommt.
   - Liegt der Vorrat um mehr als 4 Bilder daneben (z. B. nach einem Hänger), wird neu angesetzt – mit einer kurzen Überblendung (5 ms), ohne Knacken.
   - Läuft der Puffer leer (Quelle weg), blendet der Ton in 2 ms aus und beginnt mit einer Einblendung neu, sobald wieder genug da ist.
   - Beim Aufräumen des Puffers bleiben die letzten Proben vor der Lesestelle stehen (der Filter braucht sie).
   Der Baustein kennt weder Karten noch Mischer und läuft deshalb auch als Simulation im Test (Befehl „aresim“). */
#pragma once
#include <vector>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <algorithm>

struct AResync {
  static const int TAPS = 24, HALF = 12, PHASES = 512, XF = 240, HIST = 32;   /* HIST: Proben, die vor der Lesestelle stehen bleiben */
  std::vector<float> q; size_t rd = 0;        /* Puffer (Stereo, verschachtelt) und Lesestelle (in Einzelwerten) */
  double ph = 0, rate = 1, lp = 0; bool run = false, corr = false, lpInit = false, fadeIn = false;
  double tPush = -1; float lastL = 0, lastR = 0;
  uint64_t fill = 0, trim = 0, reseat = 0, corrN = 0; double minS = 1e18, maxS = -1e18;   /* Zähler und kleinster/größter Vorrat (Proben) seit dem Start */

  static const float* table() { static float* T = nullptr; if (T) return T; T = new float[(PHASES + 1) * TAPS];
    const double PI = 3.14159265358979323846, beta = 8.6;
    auto i0 = [](double x) { double s = 1, t = 1; for (int k = 1; k < 30; k++) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; } return s; };
    for (int p = 0; p <= PHASES; p++) { const double fr = (double)p / PHASES; double sum = 0; double h[TAPS];
      for (int k = 0; k < TAPS; k++) { const double x = (k - (HALF - 1)) - fr;   /* Abstand der Probe zur gesuchten Stelle */
        const double s = std::fabs(x) < 1e-9 ? 1.0 : std::sin(PI * x) / (PI * x); const double r = x / HALF; const double w = std::fabs(r) >= 1 ? 0.0 : i0(beta * std::sqrt(1 - r * r)) / i0(beta);
        h[k] = s * w; sum += h[k]; }
      for (int k = 0; k < TAPS; k++) T[p * TAPS + k] = (float)(h[k] / sum); }
    return T; }

  void reset() { q.clear(); rd = 0; ph = 0; rate = 1; lp = 0; run = corr = lpInit = fadeIn = false; tPush = -1; lastL = lastR = 0; }
  size_t avail() const { return (q.size() - rd) / 2; }

  /* Quelle liefert n Stereo-Proben (now = Zeit in Sekunden) */
  void push(const float* s, size_t n, double now) {
    if (rd > 48000) { const size_t keep = (size_t)HIST * 2, cut = rd > keep ? rd - keep : 0; q.erase(q.begin(), q.begin() + cut); rd -= cut; }   /* aufräumen, Proben vor der Lesestelle bleiben */
    q.insert(q.end(), s, s + n * 2); tPush = now;
    if (q.size() - rd > (size_t)48000 * 2) { rd = q.size() - (size_t)48000 * 2; ph = 0; trim++; run = false; }   /* mehr als 1 s Vorrat (niemand liest): Älteres verwerfen */
  }

  /* eine Probe an der Stelle (Lesestelle + pos) – mit Filter */
  inline void tap(double pos, float& L, float& R) const {
    const long i = (long)std::floor(pos); const double fr = pos - (double)i; const double fp = fr * PHASES; const int p = (int)fp; const float a = (float)(fp - p);
    const float* T = table(); const float* h0 = T + p * TAPS; const float* h1 = h0 + TAPS;
    const long base = (long)(rd / 2) + i - (HALF - 1), n = (long)(q.size() / 2); float l = 0, r = 0;
    for (int k = 0; k < TAPS; k++) { long j = base + k; if (j < 0) j = 0; else if (j >= n) j = n - 1; const float h = h0[k] + (h1[k] - h0[k]) * a; l += q[(size_t)j * 2] * h; r += q[(size_t)j * 2 + 1] * h; }
    L = l; R = r; }

  /* Maschine holt N Stereo-Proben; T = Sollvorrat in Proben. Rückgabe: false = Stille (läuft noch nicht / leer) */
  bool pull(float* out, int N, double T, double now) {
    const double A = (double)avail();
    double extra = tPush >= 0 ? (now - tPush) * 48000.0 : 0; if (extra < 0) extra = 0; if (extra > 2.0 * N) extra = 2.0 * N;   /* was die Quelle seit dem letzten Paket erzeugt hat */
    const double S = A + extra - ph;   /* stetig gemessener Vorrat */
    if (!run) { if (A < T) { silence(out, N); return false; }
      /* Start: so ansetzen, dass der stetig gemessene Vorrat (Puffer + unterwegs) genau auf dem Soll liegt */
      { double keep = T - extra; const double least = (double)N + HALF + 4; if (keep < least) keep = least; if (A > keep) rd = q.size() - (size_t)keep * 2; }
      ph = 0; rate = 1; corr = false; lp = T; lpInit = true; run = true; fadeIn = true; return pull(out, N, T, now); }
    if (!lpInit) { lp = S; lpInit = true; } else lp += (S - lp) * 0.02;   /* ruhige Messung (ca. 1 s) */
    const double err = lp - T, band = 240.0;   /* ± 5 ms */
    /* weit daneben (nach einem Hänger): neu ansetzen, mit Überblendung */
    if (A - T > 4.0 * N && A >= ph + N + HALF + 2) { std::vector<float> old((size_t)XF * 2); const int xf = std::min(XF, N); double pos = ph; for (int k = 0; k < xf; k++, pos += rate) tap(pos, old[(size_t)k * 2], old[(size_t)k * 2 + 1]);
      { double keep = T - extra; const double least = (double)N + HALF + 4; if (keep < least) keep = least; rd = q.size() - (size_t)keep * 2; } ph = 0; rate = 1; corr = false; lp = T; reseat++;
      copy1(out, N); for (int k = 0; k < xf; k++) { const float w = (float)(k + 1) / (float)(xf + 1); out[2 * k] = old[(size_t)k * 2] * (1 - w) + out[2 * k] * w; out[2 * k + 1] = old[(size_t)k * 2 + 1] * (1 - w) + out[2 * k + 1] * w; }
      finish(out, N, T); return true; }
    /* Regler: im Band 1:1, außerhalb sanft zur Mitte */
    if (!corr && std::fabs(err) > band) { corr = true; corrN++; }
    if (corr) { double want = err / (48000.0 * 20.0); want = std::max(-0.0005, std::min(0.0005, want)); const double cur = rate - 1, step = 2e-6; rate = 1 + cur + std::max(-step, std::min(step, want - cur));
      if (std::fabs(err) < 12.0 && std::fabs(rate - 1) < 2.5e-5) { const double f = ph - std::floor(ph); if (f < 3e-4 || f > 1 - 3e-4) { if (f > 0.5) ph = std::floor(ph) + 1; else ph = std::floor(ph); rate = 1; corr = false; } } }   /* zurück auf 1:1, sobald die Lesestelle auf einer ganzen Probe liegt */
    const double need = ph + N * rate + HALF + 2;
    if (A < need) { fadeOut(out, N); run = false; fill++; return false; }   /* leer gelaufen */
    if (!corr && rate == 1.0) { const size_t whole = (size_t)ph; if (whole) { rd += whole * 2; ph -= (double)whole; } copy1(out, N); }
    else { double pos = ph; for (int k = 0; k < N; k++, pos += rate) tap(pos, out[2 * k], out[2 * k + 1]); const size_t used = (size_t)pos; ph = pos - (double)used; rd += used * 2; }
    finish(out, N, T); return true; }

 private:
  void copy1(float* out, int N) { std::memcpy(out, q.data() + rd, (size_t)N * 2 * sizeof(float)); rd += (size_t)N * 2; }   /* 1:1, ganzzahlig */
  void silence(float* out, int N) { std::memset(out, 0, (size_t)N * 2 * sizeof(float)); lastL = lastR = 0; }
  void fadeOut(float* out, int N) { const int f = std::min(96, N); for (int k = 0; k < N; k++) { const float w = k < f ? 1.f - (float)(k + 1) / (float)f : 0.f; out[2 * k] = lastL * w; out[2 * k + 1] = lastR * w; } lastL = lastR = 0; }
  void finish(float* out, int N, double T) { if (fadeIn) { const int f = std::min(96, N); for (int k = 0; k < f; k++) { const float w = (float)(k + 1) / (float)f; out[2 * k] *= w; out[2 * k + 1] *= w; } fadeIn = false; }
    lastL = out[2 * (N - 1)]; lastR = out[2 * (N - 1) + 1]; (void)T; const double s = lp; if (lpInit) { if (s < minS) minS = s; if (s > maxS) maxS = s; } }
};

/* Simulation für den Test (Befehl „aresim“): Quelle mit ppm Abweichung liefert einen 1-kHz-Ton in Paketen, die Maschine liest im Bildtakt.
   Geprüft wird: keine Lücke (kein Sprung im Ton), nichts verworfen, Vorrat bleibt im Band. hangAt/hangSec: die Maschine liest so lange nicht. */
struct AResimOut { uint64_t fill = 0, trim = 0, reseat = 0, corr = 0, blocks = 0; double minMs = 0, maxMs = 0, maxStep = 0, maxStepAfter = 0, rateMin = 1, rateMax = 1, oneToOne = 0; };
static AResimOut aresim(double ppm, double seconds, int fps, double targetFrames, double hangAt, double hangSec) {
  AResync R; AResimOut O; const double PI = 3.14159265358979323846; const int N = 48000 / fps; const double T = targetFrames * N, per = 1.0 / fps;
  const double w = 2 * PI * 1000.0 / 48000.0;   /* 1 kHz, bezogen auf die Proben der Quelle */
  uint64_t srcN = 0; std::vector<float> pk, out((size_t)N * 2); uint32_t rnd = 12345; float prev = 0; bool havePrev = false; uint64_t one = 0; double tHangEnd = hangAt > 0 ? hangAt + hangSec : -1; bool afterHang = false; uint64_t settle = 0;
  auto jit = [&]() { rnd = rnd * 1664525u + 1013904223u; return ((double)(rnd >> 8) / 16777216.0 - 0.5) * 0.002; };   /* Pakete kommen ± 1 ms verstreut an */
  const double limit = 0.5 * w * 1.25;   /* größter erlaubter Schritt zwischen zwei Proben eines 1-kHz-Tons mit Pegel 0,5 (+25 %) */
  /* Die Quelle schickt je eigenem Bild ein Paket mit N Proben; ihr Bild ist um ppm kürzer oder länger als das der Maschine. Ankunft ± 1 ms verstreut. */
  const double srcPer = per / (1 + ppm * 1e-6); double tNom = 0.0037, tArr = tNom; pk.resize((size_t)N * 2);
  for (double t = 0; t < seconds; t += per) {
    while (tArr <= t) { for (int k = 0; k < N; k++) { const float v = 0.5f * (float)std::sin(w * (double)(srcN + k)); pk[(size_t)k * 2] = v; pk[(size_t)k * 2 + 1] = v; } srcN += N; R.push(pk.data(), (size_t)N, tArr); tNom += srcPer; tArr = tNom + jit(); }
    if (hangAt > 0 && t >= hangAt && t < tHangEnd) { havePrev = false; afterHang = true; settle = 0; continue; }   /* Maschine steht: niemand liest */
    const bool ok = R.pull(out.data(), N, T, t + 0.0005 + jit() * 0.5); O.blocks++; if (R.rate == 1.0 && !R.corr) one++;
    if (R.rate < O.rateMin) O.rateMin = R.rate;
    if (R.rate > O.rateMax) O.rateMax = R.rate;
    if (ok && t > 1.0) { for (int k = 0; k < N; k++) { const float v = out[2 * k]; if (havePrev) { const double d = std::fabs((double)v - (double)prev); if (afterHang && settle < 2) { if (d > O.maxStepAfter) O.maxStepAfter = d; } else if (d > O.maxStep) O.maxStep = d; } prev = v; havePrev = true; } if (afterHang) settle++; }
    else havePrev = false; }
  O.fill = R.fill; O.trim = R.trim; O.reseat = R.reseat; O.corr = R.corrN; O.minMs = (R.minS - T) / 48.0; O.maxMs = (R.maxS - T) / 48.0; O.oneToOne = O.blocks ? (double)one / (double)O.blocks : 0; (void)limit; return O; }
