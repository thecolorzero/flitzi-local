// views.h – Teil der Videomaschine (wird in engine.cpp eingebunden)
//
// 1) Ansichten: Bühne (Redezeit groß), Folien + Redezeit, Programm + Redezeit, Moderation.
//    Die Maschine rechnet sie selbst (GDI → Textur → eigenes Bild in Projektgröße) und gibt sie auf jeden
//    Ausgang (Monitor, SDI) wie ein Sendesignal. Die Regie schickt nur Daten (Texte, Redezeit mit Startpunkt,
//    Folienbild beim Wechsel); die Redezeit zählt die Maschine selbst weiter, auch wenn die Regie hängt.
//    Quelle für Ausgänge: SRC_VIEW0 + Nummer (1 Redezeit, 2 Folien, 3 Programm + Redezeit, 4 Moderation).
//
// 2) Vorschaubilder für die Regie: kleine JPEGs von Programm, Vorschau und Eingängen, mit fester Bildrate
//    (Programm/Vorschau bis 25 Bilder/s, Kacheln 5 Bilder/s). Eigene Lesepuffer je Quelle (kein Warten
//    auf einen gemeinsamen Puffer), JPEG im eigenen Faden – der Bildtakt wartet nie darauf.
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")

static const int VIEW_N = 12, RTV_VIEW0 = 384, PV_N = 24, RTV_PV0 = 400;

static std::wstring w8(const std::string& s) { if (s.empty()) return L""; int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0); std::wstring w(n > 0 ? n : 0, 0); if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n); return w; }

/* ---------- WIC: JPEG lesen und schreiben ---------- */
static IWICImagingFactory* wicFac() { static thread_local IWICImagingFactory* f = nullptr; if (!f) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)); } return f; }
static bool wicDecode(const std::vector<uint8_t>& in, std::vector<uint8_t>& bgra, int& w, int& h) {   // beliebiges Bild (PNG/JPEG) → BGRA
  IWICImagingFactory* F = wicFac(); if (!F || in.empty()) return false; IWICStream* st = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr; bool ok = false;
  if (SUCCEEDED(F->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE*)in.data(), (DWORD)in.size())) && SUCCEEDED(F->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(F->CreateFormatConverter(&cv))
      && SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
    UINT W = 0, H = 0; cv->GetSize(&W, &H); if (W > 0 && H > 0 && W <= 8192 && H <= 8192) { bgra.resize((size_t)W * H * 4); ok = SUCCEEDED(cv->CopyPixels(nullptr, W * 4, (UINT)bgra.size(), bgra.data())); w = (int)W; h = (int)H; } }
  if (cv) cv->Release(); if (fr) fr->Release(); if (dec) dec->Release(); if (st) st->Release(); return ok; }
static bool wicJpeg(const uint8_t* rgba, int w, int h, float q, std::vector<uint8_t>& out) {   // RGBA → JPEG
  IWICImagingFactory* F = wicFac(); if (!F) return false; IStream* ms = nullptr; if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &ms))) return false;
  IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* pb = nullptr; bool ok = false;
  std::vector<uint8_t> bgr((size_t)w * h * 3); for (size_t i = 0, n = (size_t)w * h; i < n; i++) { bgr[i * 3] = rgba[i * 4 + 2]; bgr[i * 3 + 1] = rgba[i * 4 + 1]; bgr[i * 3 + 2] = rgba[i * 4]; }
  if (SUCCEEDED(F->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &enc)) && SUCCEEDED(enc->Initialize(ms, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, &pb))) {
    PROPBAG2 opt = {}; opt.pstrName = (LPOLESTR)L"ImageQuality"; VARIANT v; VariantInit(&v); v.vt = VT_R4; v.fltVal = q; pb->Write(1, &opt, &v);
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(fr->Initialize(pb)) && SUCCEEDED(fr->SetSize(w, h)) && SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat24bppBGR)
        && SUCCEEDED(fr->WritePixels(h, w * 3, (UINT)bgr.size(), bgr.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit())) {
      HGLOBAL hg = nullptr; if (SUCCEEDED(GetHGlobalFromStream(ms, &hg))) { STATSTG ss = {}; ms->Stat(&ss, STATFLAG_NONAME); void* p = GlobalLock(hg); if (p) { out.assign((uint8_t*)p, (uint8_t*)p + (size_t)ss.cbSize.QuadPart); GlobalUnlock(hg); ok = true; } } } }
  if (pb) pb->Release(); if (fr) fr->Release(); if (enc) enc->Release(); ms->Release(); return ok; }
static bool unb64(const std::string& s, std::vector<uint8_t>& o) {
  static int T[256]; static bool init = false; if (!init) { for (int i = 0; i < 256; i++) T[i] = -1; const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; for (int i = 0; i < 64; i++) T[(uint8_t)A[i]] = i; init = true; }
  size_t st = s.find(','); st = (s.rfind("data:", 0) == 0 && st != std::string::npos) ? st + 1 : 0;   // auch „data:image/jpeg;base64,…“
  o.clear(); o.reserve(s.size() * 3 / 4); int v = 0, b = -8; for (size_t i = st; i < s.size(); i++) { int c = T[(uint8_t)s[i]]; if (c < 0) continue; v = (v << 6) | c; b += 6; if (b >= 0) { o.push_back((uint8_t)((v >> b) & 0xFF)); b -= 8; } } return !o.empty(); }

/* ---------- Ansichten ---------- */
struct View {
  std::mutex m; bool used = false; int kind = 0, ver = 0, drawnVer = -1, lastKey = INT_MIN, lastState = 0; double flashAt = -10, msgAt = -10;
  std::wstring title, spk, next, msg, note, lbl = L"Redezeit", slideNo; bool light = false, tmVis = true; double dur = 0, el = 0, at = 0; bool run = false; int warn = 120;
  std::vector<uint8_t> slide; int sw = 0, sh = 0; std::wstring lastMsg;
  int lay = 2, zT = 100, zN = 100, zS = 70; bool jd = true, clk = true;
  std::vector<uint8_t> nslide; int nsw = 0, nsh = 0; bool nx = false, subOn = false; std::wstring pr, sub;   // nächste Folie, Prompter-Text, Untertitel-Zeile
  double prPos = 0, prSpd = 0, prAt = 0; bool prRun = false, prMir = false, prMark = true; int prMk = 33;   // Prompter: Position in Zeilen, Tempo Zeilen/s, Spiegeln, Lesemarke (% von oben)   // Redner-Ansicht (5/6): Aufbau 1 Zähler groß · 2 Folie + Zähler · 3 Notizen groß · 4 Folie + Notizen + Zähler; Größen in %
  std::vector<uint8_t> cpu; int w = 0, h = 0; bool dirty = false, has = false;   // fertiges Bild (BGRA, vormultipliziert)
  Tex tex, out; UINT pitch = 0; ID3D12Resource* up[FRAMES] = {}; int texSrv = -1, outSrv = -1;
};
static View gView[VIEW_N + 1];
/* Multiview (Ansicht 7 = Quelle 3007), Aufbau wie an Bildmischern: oben Vorschau | Programm, darunter 2 × 4 Quellen.
   Bilder setzt die Grafikkarte direkt zusammen (volle Bildrate), Beschriftung, Rahmen und Tally (rot = Programm, grün = Vorschau) kommen als Ebene darüber. */
struct MvCfg { int src[8] = {}; std::wstring nm[8]; int n = 0; int lay = 0, look = 0; bool hdr = true; int pv = -1; double dur = 0, el = 0, t0 = 0; bool run = false; std::wstring now; } gMvC;   // geschützt durch gView[7].m
static const int MV_K = 7;
/* Aufteilungen wie an Bildmischern. lay 0: Vorschau | Programm oben, 2 × 4 Quellen · 1: Vorschau | Programm, 2 × 2 große Quellen · 2: Programm groß, Vorschau + 6 Quellen
   i: 0 Vorschau, 1 Programm, 2.. Quellen. Rückgabe false = Feld gibt es in dieser Aufteilung nicht */
static int mvSlots(int lay) { return lay == 1 ? 4 : lay == 2 ? 6 : 8; }
static bool mvRect(int i, float& x, float& y, float& w, float& h) { const float g = 0.003f; const int lay = gMvC.lay;
  auto set = [&](float X, float Y, float W, float H) { x = X + g; y = Y + g; w = W - 2 * g; h = H - 2 * g; return true; };
  if (lay == 2) { if (i == 1) return set(0, 0, .75f, .75f); if (i == 0) return set(.75f, 0, .25f, .25f); const int k = i - 2; if (k < 0 || k >= 6) return false;
    static const float P[6][2] = {{.75f, .25f}, {.75f, .5f}, {0, .75f}, {.25f, .75f}, {.5f, .75f}, {.75f, .75f}}; return set(P[k][0], P[k][1], .25f, .25f); }
  if (i < 2) return set(i * 0.5f, 0, 0.5f, 0.5f); const int k = i - 2;
  if (lay == 1) { if (k >= 4) return false; return set((k % 2) * 0.5f, 0.5f + (k / 2) * 0.25f, 0.5f, 0.25f); }
  if (k >= 8) return false; return set((k % 4) * 0.25f, 0.5f + (k / 4) * 0.25f, 0.25f, 0.25f); }
static bool mvOnPip(int s) { std::lock_guard<std::mutex> l(gPipM); for (auto& P : gPip) if (P.src == s && P.want > 0) return true; return false; }   // Quelle steckt in einem Bild-im-Bild-Fenster im Programm
static std::atomic<bool> gViewThread{false};

static void vFill(HDC dc, int x, int y, int w, int h, COLORREF c) { RECT r = {x, y, x + w, y + h}; HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }
static void vText(HDC dc, const std::wstring& t, int x, int y, int w, int h, int px, int weight, COLORREF c, UINT fl, const wchar_t* face = L"Segoe UI") {
  if (t.empty() || px < 4 || w <= 0 || h <= 0) return; SetTextColor(dc, c); SetBkMode(dc, TRANSPARENT);
  // Einpassen statt abschneiden: zu breit (einzeilig) bzw. zu hoch (mehrzeilig) → Schrift kleiner, bis es passt (höchstens auf 40 %)
  const bool wrap = (fl & DT_WORDBREAK) != 0; const int minPx = std::max(4, px * 2 / 5); HFONT f = nullptr; HGDIOBJ of = nullptr; int th = 0;
  for (int p = px;;) { if (f) { SelectObject(dc, of); DeleteObject(f); } f = CreateFontW(-p, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face); of = SelectObject(dc, f);
    RECT m = {0, 0, wrap ? w : 1000000, 0}; DrawTextW(dc, t.c_str(), -1, &m, (fl & ~(DT_VCENTER | DT_BOTTOM | DT_END_ELLIPSIS | DT_WORD_ELLIPSIS)) | DT_CALCRECT | DT_NOPREFIX);
    int mw = m.right - m.left, mh = m.bottom - m.top; th = mh; bool fits = mw <= w && (!wrap || mh <= h);
    if (fits || p <= minPx) break;
    int np = wrap ? p * 9 / 10 : (int)(p * (double)w / std::max(1, mw) * 0.97); if (np >= p) np = p - 1; p = std::max(minPx, np); }
  RECT r = {x, y, x + w, y + h}; if (wrap && (fl & DT_VCENTER) && th < h) r.top = y + (h - th) / 2;   // mehrzeilig senkrecht mittig
  DrawTextW(dc, t.c_str(), -1, &r, fl | DT_NOPREFIX); SelectObject(dc, of); DeleteObject(f); }
static std::wstring vClock() { SYSTEMTIME t; GetLocalTime(&t); wchar_t b[16]; swprintf(b, 16, L"%02d:%02d", t.wHour, t.wMinute); return b; }
static std::wstring vFmt(double s) { bool neg = s < 0; long long v = (long long)std::floor(std::fabs(s) + (neg ? 0.0 : 0.999)); wchar_t b[32]; if (v >= 3600) swprintf(b, 32, L"%s%lld:%02lld:%02lld", neg ? L"+" : L"", v / 3600, (v / 60) % 60, v % 60); else swprintf(b, 32, L"%s%02lld:%02lld", neg ? L"+" : L"", v / 60, v % 60); return b; }

#include "mv2.h"
// Bild einer Ansicht rechnen (im eigenen Faden). Rückgabe: true, wenn sich etwas geändert hat.
static bool viewPaint(View& V, int W, int H, double now) {
  std::lock_guard<std::mutex> l(V.m); if (!V.used || W < 64 || H < 36) return false;
  const double elp = V.el + (V.run ? now - V.at : 0), left = V.dur - elp; const int state = !V.tmVis || V.dur <= 0 ? 0 : left < 0 ? 2 : left <= V.warn ? 1 : 0;
  if (state != V.lastState) { if (state > V.lastState) V.flashAt = now; V.lastState = state; }
  if (V.msg != V.lastMsg) { if (!V.msg.empty()) V.msgAt = now; V.lastMsg = V.msg; }
  const bool fl = now - V.flashAt < 3.0 && (int)((now - V.flashAt) * 2) % 2 == 0, mfl = now - V.msgAt < 3.0 && (int)((now - V.msgAt) * 2) % 2 == 0;
  SYSTEMTIME st; GetLocalTime(&st); const int mvm = V.kind == 8 ? mv2Of((int)(&V - gView)) : -1; const bool pegel = mvm >= 0 && mv2Has(gMv2[mvm], MVS_PG);
  const int key = V.kind == 8 ? (int)(gPgm * 7919 + gMv2[std::max(0, mvm)].pv * 104729 + st.wSecond + st.wMinute * 60 + (pegel ? (int)((gMpkL + gMpkR) * 40) * 977 + (int)(now * 12) : 0)) : V.kind == 7 ? (int)(gPgm * 7919 + gPvw * 104729 + st.wSecond + st.wMinute * 60) : (int)std::floor(elp) * 8 + (fl ? 1 : 0) + (mfl ? 2 : 0) + (V.run ? 4 : 0) + st.wMinute * 100000;
  const double prP = V.prPos + (V.prRun && V.prSpd > 0 ? (now - V.prAt) * V.prSpd : 0); const int key2 = V.lay == 6 && V.kind == 5 ? key * 31 + (int)std::floor(prP * 48) : key;
  if (V.drawnVer == V.ver && key2 == V.lastKey && V.w == W && V.h == H) return false; V.drawnVer = V.ver; V.lastKey = key2;
  HDC dc = CreateCompatibleDC(nullptr); BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
  void* px = nullptr; HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &px, nullptr, 0); if (!bm || !px) { DeleteDC(dc); return false; } HGDIOBJ ob = SelectObject(dc, bm);
  const COLORREF BG = V.light ? RGB(244, 244, 246) : RGB(11, 11, 13), TX = V.light ? RGB(20, 20, 24) : RGB(244, 244, 245), MU = V.light ? RGB(96, 96, 104) : RGB(150, 150, 160);
  const COLORREF TC = state == 2 ? RGB(255, 80, 72) : state == 1 ? RGB(242, 201, 76) : TX, TCF = fl ? (state == 2 ? RGB(255, 255, 255) : RGB(20, 20, 20)) : TC;
  const std::wstring T = V.tmVis && V.dur > 0 ? vFmt(left) : vClock(), now2 = V.title + (V.spk.empty() ? L"" : (V.title.empty() ? L"" : L" · ") + V.spk);
  std::vector<RECT> panels;   // bei „Programm + Redezeit“: nur diese Flächen sind sichtbar
  auto bar = [&](int x, int y, int w, int h) { double p = V.dur > 0 ? std::max(0.0, std::min(1.0, elp / V.dur)) : 0; vFill(dc, x, y, w, h, V.light ? RGB(215, 215, 220) : RGB(40, 40, 46)); vFill(dc, x, y, (int)(w * p), h, TC); };
  auto msgBox = [&](int x, int y, int w, int h) { if (V.msg.empty()) return; vFill(dc, x, y, w, h, mfl ? RGB(20, 20, 20) : RGB(242, 155, 56)); vText(dc, V.msg, x + h / 4, y, w - h / 2, h, (int)(h * 0.52), FW_BOLD, mfl ? RGB(242, 155, 56) : RGB(26, 18, 6), DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS); panels.push_back({x, y, x + w, y + h}); };
  std::vector<RECT> glyphs;   // Multiview 2: Schrift mit Schatten
  if (V.kind == 3 || V.kind == 7 || V.kind == 8) { RECT a = {0, 0, W, H}; HBRUSH b = CreateSolidBrush(RGB(0, 0, 0)); FillRect(dc, &a, b); DeleteObject(b); }
  else vFill(dc, 0, 0, W, H, BG);
  if (V.kind == 1) {   // Bühne: Redezeit groß
    vText(dc, now2.empty() ? L"" : L"JETZT", W / 30, H / 30, W / 4, H / 20, H / 32, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE);
    vText(dc, now2, W / 30, H / 30 + H / 22, W * 2 / 3, H / 14, H / 20, FW_SEMIBOLD, TX, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    vText(dc, vClock(), W * 2 / 3, H / 30, W - W * 2 / 3 - W / 30, H / 10, H / 16, FW_SEMIBOLD, MU, DT_RIGHT | DT_SINGLELINE, L"Bahnschrift");
    if (V.tmVis && V.dur > 0) vText(dc, V.lbl, 0, H * 22 / 100, W, H / 16, H / 30, FW_BOLD, MU, DT_CENTER | DT_SINGLELINE);
    vText(dc, T, 0, H * 26 / 100, W, H * 44 / 100, H * 40 / 100, FW_SEMIBOLD, TCF, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
    if (V.tmVis && V.dur > 0) bar(W * 15 / 100, H * 73 / 100, W * 70 / 100, H / 80);
    if (!V.msg.empty()) msgBox(0, H * 80 / 100, W, H * 16 / 100);   // Nachricht unten statt „Danach“ – Jetzt-Zeile und Zeit bleiben frei
    else if (!V.next.empty()) { vText(dc, L"DANACH", W / 30, H * 84 / 100, W / 4, H / 20, H / 32, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, V.next, W / 30, H * 84 / 100 + H / 22, W * 9 / 10, H / 14, H / 22, FW_SEMIBOLD, TX, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS); } }
  else if (V.kind == 2) {   // Folien + Redezeit
    const int sx = W / 40, sy = H / 22, sW = W * 74 / 100, sH = H - 2 * sy;
    vFill(dc, sx, sy, sW, sH, RGB(0, 0, 0));
    if (!V.slide.empty() && V.sw > 0) { double k = std::min((double)sW / V.sw, (double)sH / V.sh); int dw = (int)(V.sw * k), dh = (int)(V.sh * k);
      BITMAPINFO sb = {}; sb.bmiHeader.biSize = sizeof(sb.bmiHeader); sb.bmiHeader.biWidth = V.sw; sb.bmiHeader.biHeight = -V.sh; sb.bmiHeader.biPlanes = 1; sb.bmiHeader.biBitCount = 32;
      SetStretchBltMode(dc, HALFTONE); SetBrushOrgEx(dc, 0, 0, nullptr); StretchDIBits(dc, sx + (sW - dw) / 2, sy + (sH - dh) / 2, dw, dh, 0, 0, V.sw, V.sh, V.slide.data(), &sb, DIB_RGB_COLORS, SRCCOPY); }
    else vText(dc, L"Keine Folie", sx, sy, sW, sH, H / 24, FW_SEMIBOLD, MU, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    const int rx = sx + sW + W / 50, rw = W - rx - W / 40;
    vText(dc, vClock(), rx, sy, rw, H / 12, H / 18, FW_SEMIBOLD, MU, DT_RIGHT | DT_SINGLELINE, L"Bahnschrift");
    if (V.tmVis && V.dur > 0) { vText(dc, V.lbl, rx, sy + H / 8, rw, H / 22, H / 34, FW_BOLD, MU, DT_CENTER | DT_SINGLELINE); vText(dc, T, rx, sy + H / 6, rw, H / 5, H * 15 / 100, FW_SEMIBOLD, TCF, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); bar(rx + rw / 10, sy + H * 38 / 100, rw * 8 / 10, H / 90); }
    if (!V.slideNo.empty()) vText(dc, V.slideNo, rx, sy + H * 42 / 100, rw, H / 18, H / 30, FW_SEMIBOLD, MU, DT_CENTER | DT_SINGLELINE);
    if (!V.next.empty()) { vText(dc, L"DANACH", rx, H * 70 / 100, rw, H / 22, H / 36, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, V.next, rx, H * 70 / 100 + H / 24, rw, H / 8, H / 34, FW_SEMIBOLD, TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); }
    if (!V.msg.empty()) msgBox(rx - W / 100, H * 50 / 100, rw + W / 50, H / 9); }
  else if (V.kind == 3) {   // Programm + Redezeit: kleine Tafel unten rechts, Nachricht oben
    if (V.tmVis && V.dur > 0) { const int bw = W * 22 / 100, bh = H * 15 / 100, bx = W - bw - W / 40, by = H - bh - H / 20; vFill(dc, bx, by, bw, bh, RGB(12, 12, 14));
      vText(dc, V.lbl, bx, by + bh / 14, bw, bh / 4, bh / 6, FW_BOLD, RGB(150, 150, 160), DT_CENTER | DT_SINGLELINE); vText(dc, T, bx, by + bh / 4, bw, bh * 3 / 5, bh * 52 / 100, FW_SEMIBOLD, TCF, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
      double p = V.dur > 0 ? std::max(0.0, std::min(1.0, elp / V.dur)) : 0; vFill(dc, bx, by + bh - bh / 14, bw, bh / 14, RGB(40, 40, 46)); vFill(dc, bx, by + bh - bh / 14, (int)(bw * p), bh / 14, TC); panels.push_back({bx, by, bx + bw, by + bh}); }
    msgBox(W / 10, H / 20, W * 8 / 10, H / 9); }
  else if (V.kind == 8) { if (mvm >= 0) mv2Paint(V, mvm, dc, W, H, panels, glyphs); }
  else if (V.kind == 7) {   // Multiview: Rahmen, Namen, Tally, Kopfzeile – die Bilder setzt die Grafikkarte darunter
    const int pg = gPgm, pv = gMvC.pv; const COLORREF RED = RGB(230, 40, 34), GRN = RGB(46, 190, 90), OFF = RGB(60, 60, 66);
    const COLORREF labBg = gMvC.look == 1 ? RGB(255, 107, 44) : RGB(12, 12, 14), labTx = gMvC.look == 1 ? RGB(17, 17, 17) : RGB(250, 250, 250); const wchar_t* face = gMvC.look == 2 ? L"Arial" : L"Segoe UI";
    auto lab = [&](int i, const std::wstring& t, COLORREF tally) { float x, y, w, h; if (!mvRect(i, x, y, w, h)) return; const int X = (int)(x * W), Y = (int)(y * H), Wd = (int)(w * W), Hd = (int)(h * H);
      const int b = tally != OFF ? std::max(3, H / 180) : std::max(1, H / 540); vFill(dc, X, Y, Wd, b, tally); vFill(dc, X, Y + Hd - b, Wd, b, tally); vFill(dc, X, Y, b, Hd, tally); vFill(dc, X + Wd - b, Y, b, Hd, tally);
      panels.push_back({X, Y, X + Wd, Y + b}); panels.push_back({X, Y + Hd - b, X + Wd, Y + Hd}); panels.push_back({X, Y, X + b, Y + Hd}); panels.push_back({X + Wd - b, Y, X + Wd, Y + Hd});
      const int lh = std::max(14, std::min(H / 24, Hd / 8)), lw = std::min(Wd - 2 * b, std::max(Wd / 3, (int)(t.size() * lh * 0.62) + lh)); const int lx = X + (Wd - lw) / 2, ly = Y + Hd - b - lh - Hd / 40;
      vFill(dc, lx, ly, lw, lh, tally != OFF && gMvC.look != 1 ? tally : labBg); vText(dc, t, lx + lh / 4, ly, lw - lh / 2, lh, lh * 70 / 100, FW_BOLD, tally != OFF && gMvC.look != 1 ? RGB(250, 250, 250) : labTx, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, face); panels.push_back({lx, ly, lx + lw, ly + lh}); };
    lab(0, L"VORSCHAU", GRN); lab(1, L"PROGRAMM", RED);
    for (int i = 0; i < gMvC.n && i < mvSlots(gMvC.lay); i++) { const int s = gMvC.src[i]; lab(2 + i, gMvC.nm[i].empty() ? L"Quelle" : gMvC.nm[i], (s == pg || mvOnPip(s)) ? RED : s == pv ? GRN : OFF); }
    if (gMvC.hdr) {   // Kopfzeile in der Mitte: Uhr · Redezeit · Jetzt
      SYSTEMTIME t2; GetLocalTime(&t2); wchar_t cb[16]; swprintf(cb, 16, L"%02d:%02d:%02d", t2.wHour, t2.wMinute, t2.wSecond);
      std::wstring tm; COLORREF tc = RGB(240, 240, 240); if (gMvC.dur > 0) { double e = gMvC.el + (gMvC.run ? qnow() - gMvC.t0 : 0), rem = gMvC.dur - e; int sgn = rem < 0; int r2 = (int)std::ceil(std::fabs(rem)); wchar_t tb[24];
        if (r2 >= 3600) swprintf(tb, 24, L"%s%d:%02d:%02d", sgn ? L"+" : L"", r2 / 3600, (r2 / 60) % 60, r2 % 60); else swprintf(tb, 24, L"%s%02d:%02d", sgn ? L"+" : L"", r2 / 60, r2 % 60); tm = tb; tc = sgn ? RED : rem < 120 ? RGB(242, 200, 40) : RGB(240, 240, 240); }
      float px0, py0, pw0, ph0; mvRect(gMvC.lay == 2 ? 1 : 0, px0, py0, pw0, ph0); const int ch = H / 22, cy = gMvC.lay == 2 ? (int)((py0 + ph0) * H) - ch - H / 120 : H / 2 - ch - H / 120;
      const int cw = W * (tm.empty() ? 11 : 20) / 100, cx = gMvC.lay == 2 ? (int)((px0 + pw0) * W) - cw - W / 120 : W / 2 - cw / 2;
      vFill(dc, cx, cy, cw, ch, RGB(12, 12, 14)); panels.push_back({cx, cy, cx + cw, cy + ch});
      if (tm.empty()) vText(dc, cb, cx, cy, cw, ch, ch * 80 / 100, FW_SEMIBOLD, RGB(240, 240, 240), DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
      else { vText(dc, cb, cx + ch / 3, cy, cw / 2 - ch / 3, ch, ch * 78 / 100, FW_SEMIBOLD, RGB(200, 200, 206), DT_LEFT | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); vText(dc, tm, cx + cw / 2, cy, cw / 2 - ch / 3, ch, ch * 85 / 100, FW_BOLD, tc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); }
      if (!gMvC.now.empty()) { const int nh = ch * 3 / 4, nw = cw; vFill(dc, cx, cy - nh, nw, nh, RGB(12, 12, 14)); vText(dc, L"JETZT  " + gMvC.now, cx + ch / 3, cy - nh, nw - ch * 2 / 3, nh, nh * 70 / 100, FW_SEMIBOLD, RGB(220, 220, 226), DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, face); panels.push_back({cx, cy - nh, cx + nw, cy}); } } }
  else if (V.kind == 5) {   // Redner-Ansicht, vom Nutzer eingestellt
    const double kT = V.zT / 100.0, kN = V.zN / 100.0; const int m = W / 40, top = H / 22;
    auto slideIn = [&](int x, int y, int w, int h) { vFill(dc, x, y, w, h, RGB(0, 0, 0));
      if (!V.slide.empty() && V.sw > 0) { double k = std::min((double)w / V.sw, (double)h / V.sh); int dw = (int)(V.sw * k), dh = (int)(V.sh * k);
        BITMAPINFO sb = {}; sb.bmiHeader.biSize = sizeof(sb.bmiHeader); sb.bmiHeader.biWidth = V.sw; sb.bmiHeader.biHeight = -V.sh; sb.bmiHeader.biPlanes = 1; sb.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, HALFTONE); SetBrushOrgEx(dc, 0, 0, nullptr); StretchDIBits(dc, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh, 0, 0, V.sw, V.sh, V.slide.data(), &sb, DIB_RGB_COLORS, SRCCOPY); }
      else vText(dc, L"Keine Folie", x, y, w, h, H / 24, FW_SEMIBOLD, MU, DT_CENTER | DT_VCENTER | DT_SINGLELINE); };
    auto notes = [&](int x, int y, int w, int h, int basePx) { vFill(dc, x, y, w, h, V.light ? RGB(232, 232, 236) : RGB(22, 22, 26));
      vText(dc, V.note.empty() ? L"Keine Notiz." : V.note, x + W / 80, y + H / 60, w - W / 40, h - H / 30, (int)(basePx * kN), FW_NORMAL, V.note.empty() ? MU : TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); };
    auto timer = [&](int x, int y, int w, int h, int basePx) { if (!(V.tmVis && V.dur > 0)) { if (V.clk) vText(dc, vClock(), x, y, w, h, (int)(basePx * kT), FW_SEMIBOLD, MU, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); return; }
      const int lh = std::max(H / 30, h / 9); vText(dc, V.lbl, x, y, w, lh, lh * 2 / 3, FW_BOLD, MU, DT_CENTER | DT_SINGLELINE);
      vText(dc, T, x, y + lh, w, h - lh * 2, (int)(basePx * kT), FW_SEMIBOLD, TCF, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); bar(x + w / 10, y + h - lh / 2, w * 8 / 10, std::max(3, H / 120)); };
    auto head = [&](int x, int w) { if (V.jd && !now2.empty()) { vText(dc, L"JETZT", x, top, w / 4, H / 24, H / 36, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, now2, x, top + H / 26, w * 3 / 4, H / 16, H / 22, FW_SEMIBOLD, TX, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS); }
      if (V.clk) vText(dc, vClock(), x + w * 3 / 4, top, w / 4, H / 12, H / 20, FW_SEMIBOLD, MU, DT_RIGHT | DT_SINGLELINE, L"Bahnschrift"); };
    auto nextLine = [&](int x, int y, int w, int h) { if (!V.jd || V.next.empty()) return; vText(dc, L"DANACH", x, y, w, h / 3, h / 4, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, V.next, x, y + h / 3, w, h * 2 / 3, h / 3, FW_SEMIBOLD, TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); };
    const int hdr = (V.jd || V.clk) ? H * 13 / 100 : top;   // Kopfzeile Jetzt / Uhr
    /* Referentenansicht. Aufbau: 1 Nur Zeit · 2 Folie groß · 3 Notizen groß · 4 Folie + Notizen · 5 Notizen + kleine Folie · 6 Prompter.
       Schrift der Notizen passt sich an (so groß wie möglich, zN verschiebt nur). Leere Notiz → Folie groß.
       Passt eine Notiz in ihrem Feld nicht mehr lesbar hinein → „Ultra groß“: volle Breite, Folie fällt weg, kein Mitscrollen. */
    auto fitsAt = [&](const std::wstring& t, int w, int h, int px) { HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); HGDIOBJ of = SelectObject(dc, f);
      RECT r = {0, 0, w, 0}; DrawTextW(dc, t.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX); SelectObject(dc, of); DeleteObject(f); return (r.bottom - r.top) <= h && (r.right - r.left) <= w; };
    auto bigNotes = [&](int x, int y, int w, int h) { vFill(dc, x, y, w, h, V.light ? RGB(232, 232, 236) : RGB(22, 22, 26));   // so groß wie möglich (vText verkleinert bis es passt)
      const int tw = w - W / 40, th = h - H / 30; int lo = std::max(8, H / 40), hi = std::max(lo, (int)(H / 6 * kN));   // größte Schrift, bei der alles passt (A+/A− verschiebt nur die Obergrenze) – nie abschneiden
      if (!fitsAt(V.note, tw, th, lo)) hi = lo; else while (hi - lo > 1) { const int mid = (lo + hi) / 2; if (fitsAt(V.note, tw, th, mid)) lo = mid; else hi = mid; }
      const int px = fitsAt(V.note, tw, th, hi) ? hi : lo; vText(dc, V.note, x + W / 80, y + H / 60, tw, th, px, FW_NORMAL, TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); };
    auto nextIn = [&](int x, int y, int w, int h) { if (!V.nx || V.nslide.empty() || V.nsw <= 0) return false; vFill(dc, x, y, w, h, RGB(0, 0, 0));
      double k = std::min((double)w / V.nsw, (double)(h - H / 26) / V.nsh); int dw = (int)(V.nsw * k), dh = (int)(V.nsh * k);
      BITMAPINFO sb = {}; sb.bmiHeader.biSize = sizeof(sb.bmiHeader); sb.bmiHeader.biWidth = V.nsw; sb.bmiHeader.biHeight = -V.nsh; sb.bmiHeader.biPlanes = 1; sb.bmiHeader.biBitCount = 32;
      SetStretchBltMode(dc, HALFTONE); SetBrushOrgEx(dc, 0, 0, nullptr); vText(dc, L"NÄCHSTE FOLIE", x, y, w, H / 26, H / 40, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE);
      StretchDIBits(dc, x + (w - dw) / 2, y + H / 26, dw, dh, 0, 0, V.nsw, V.nsh, V.nslide.data(), &sb, DIB_RGB_COLORS, SRCCOPY); return true; };
    const int subH = V.subOn && !V.sub.empty() ? H * 11 / 100 : 0, HB = H - subH;   // Untertitel-Zeile unten
    int lay = V.lay; const bool hasNote = !V.note.empty();
    if ((lay == 3 || lay == 4 || lay == 5) && !hasNote) lay = 2;
    bool ultra = false;
    if (hasNote && (lay == 3 || lay == 4 || lay == 5)) {   // passt die Notiz lesbar (mind. H/22) in ihr Feld?
      const int sW = W * std::max(15, std::min(85, V.zS)) / 100;
      int nw = W - 2 * m, nh = HB - hdr - top; if (lay == 4) { nw = sW; nh = (HB - 2 * top) * 42 / 100; } else if (lay == 5) { nw = W - sW - 3 * m; nh = HB - hdr - top; } else { nw = W - 2 * m; nh = HB - hdr - H / 8 - top; }
      ultra = !fitsAt(V.note, nw - W / 40, nh - H / 30, (int)(H / 22 * kN)); }
    if (ultra) {   // Ultra groß: Notiz über die volle Breite, oben nur Folien-Nr. und Zeit
      const int bh = H / 11; if (!V.slideNo.empty()) vText(dc, V.slideNo + L" · Notiz", m, top / 2, W / 2, bh, bh / 2, FW_SEMIBOLD, MU, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      if (V.tmVis && V.dur > 0) vText(dc, T, W / 2, top / 2, W / 2 - m, bh, bh * 80 / 100, FW_SEMIBOLD, TCF, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
      else if (V.clk) vText(dc, vClock(), W / 2, top / 2, W / 2 - m, bh, bh * 70 / 100, FW_SEMIBOLD, MU, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
      const int ny = top / 2 + bh + H / 80, nb = !V.msg.empty() ? HB * 86 / 100 : HB - top / 2; bigNotes(m / 2, ny, W - m, nb - ny);
      if (!V.msg.empty()) msgBox(m, HB * 87 / 100, W - 2 * m, HB * 11 / 100); }
    else if (lay == 1) { head(m, W - 2 * m); timer(0, hdr, W, HB * 62 / 100, HB * 40 / 100);
      if (!V.msg.empty()) msgBox(0, HB * 80 / 100, W, HB * 16 / 100); else nextLine(m, HB * 82 / 100, W - 2 * m, HB * 15 / 100); }
    else if (lay == 6) {   // Prompter: feste große Schrift, weiches Laufen (Position in Zeilen), gelesene Zeilen grau, Lesemarke, auf Wunsch gespiegelt
      const int bh = H / 13; if (V.tmVis && V.dur > 0) vText(dc, T, W / 2, top / 3, W / 2 - m, bh, bh * 80 / 100, FW_SEMIBOLD, TCF, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift");
      if (!now2.empty()) vText(dc, now2, m, top / 3, W / 2, bh, bh / 2, FW_SEMIBOLD, MU, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
      const int ay = top / 3 + bh, ab = !V.msg.empty() ? HB * 86 / 100 : HB, ah = ab - ay, px = std::max(H / 30, (int)(H / 11 * kN));
      HFONT f = CreateFontW(-px, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); HGDIOBJ of = SelectObject(dc, f); TEXTMETRICW tm; GetTextMetricsW(dc, &tm); const int lh = std::max(1, (int)tm.tmHeight);
      const std::wstring& tx = V.pr.empty() ? std::wstring(L"Kein Prompter-Text.") : V.pr; const int mk = ay + ah * std::max(10, std::min(80, V.prMk)) / 100, y0 = mk - (int)std::lround(prP * lh);
      RECT full = {m, y0, W - m, y0 + 100000}; SetBkMode(dc, TRANSPARENT);
      for (int pass = 0; pass < 2; pass++) { SaveDC(dc); IntersectClipRect(dc, m, pass ? mk : ay, W - m, pass ? ab : mk); SetTextColor(dc, pass ? TX : MU); RECT r = full; DrawTextW(dc, tx.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX); RestoreDC(dc, -1); }
      SelectObject(dc, of); DeleteObject(f);
      if (V.prMark) { vFill(dc, 0, mk - 2, W / 60, 4 + lh, RGB(255, 107, 44)); vFill(dc, W - W / 60, mk - 2, W / 60, 4 + lh, RGB(255, 107, 44)); }
      if (!V.msg.empty()) msgBox(m, HB * 87 / 100, W - 2 * m, HB * 11 / 100); }
    else if (lay == 3) { const int cw = W * 30 / 100; head(m, W - cw - 3 * m); timer(W - cw - m, top, cw, hdr + H / 8, H * 12 / 100);
      const int ny = hdr + H / 8 + H / 40, nb = !V.msg.empty() ? HB * 84 / 100 : HB - top; bigNotes(m, ny, W - 2 * m, nb - ny);
      if (!V.msg.empty()) msgBox(m, HB * 86 / 100, W - 2 * m, HB * 11 / 100); }
    else if (lay == 5) {   // Notizen + kleine Folie: Notizen links groß, Folie klein oben rechts, darunter Zeit
      const int sW = W * std::max(15, std::min(60, V.zS)) / 100, rx = W - sW - m, nx0 = m, nw = rx - 2 * m;
      head(nx0, nw); const int ny = hdr, nb = !V.msg.empty() ? HB * 84 / 100 : HB - top; bigNotes(nx0, ny, nw, nb - ny);
      const int sh = sW * 9 / 16; slideIn(rx, top, sW, sh); int ry = top + sh + H / 60;
      if (!V.slideNo.empty()) { vText(dc, V.slideNo, rx, ry, sW, H / 20, H / 32, FW_SEMIBOLD, MU, DT_CENTER | DT_SINGLELINE); ry += H / 20; }
      timer(rx, ry, sW, H * 26 / 100, std::min(H * 13 / 100, sW * 30 / 100)); ry += H * 27 / 100;
      if (nextIn(rx, ry, sW, std::min(sW * 9 / 16 + H / 26, HB - ry - top))) {} else if (V.clk) vText(dc, vClock(), rx, ry, sW, H / 12, H / 20, FW_SEMIBOLD, MU, DT_CENTER | DT_SINGLELINE, L"Bahnschrift");
      if (!V.msg.empty()) msgBox(m, HB * 86 / 100, W - 2 * m, HB * 11 / 100); }
    else { const int sW0 = std::max(W * 15 / 100, std::min(W * 85 / 100, W * V.zS / 100));
      /* großer Zähler (über 100 %) braucht Breite: die Folie gibt bei „Folie groß“ Platz ab */
      const int sW = lay == 2 && kT > 1.0 ? std::max(W * 34 / 100, sW0 - (int)((kT - 1.0) * W * 0.2)) : sW0, rx = m + sW + m, rw = W - rx - m;
      if (lay == 2) { slideIn(m, top, sW, HB - 2 * top); }
      else { const int sh = (HB - 2 * top) * 58 / 100; slideIn(m, top, sW, sh); bigNotes(m, top + sh + H / 60, sW, HB - 2 * top - sh - H / 60); }
      if (V.clk) vText(dc, vClock(), rx, top, rw, H / 12, H / 20, FW_SEMIBOLD, MU, DT_RIGHT | DT_SINGLELINE, L"Bahnschrift");
      timer(rx, top + H / 10, rw, H * 32 / 100, std::min(H * 15 / 100, rw * 30 / 100));
      if (!V.slideNo.empty()) vText(dc, V.slideNo, rx, top + H * 43 / 100, rw, H / 18, H / 30, FW_SEMIBOLD, MU, DT_CENTER | DT_SINGLELINE);
      if (!V.msg.empty()) msgBox(rx - W / 100, H * 52 / 100, rw + W / 50, H / 8);
      if (nextIn(rx, H * 66 / 100, rw, std::min(rw * 9 / 16 + H / 26, HB - H * 66 / 100 - top))) {}
      else { if (V.jd && !now2.empty()) { vText(dc, L"JETZT", rx, H * 67 / 100, rw, H / 24, H / 36, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, now2, rx, H * 67 / 100 + H / 26, rw, H / 12, H / 30, FW_SEMIBOLD, TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); }
        nextLine(rx, H * 80 / 100, rw, std::min(H * 15 / 100, HB - H * 80 / 100)); } }
    if (subH) { vFill(dc, 0, HB, W, subH, RGB(0, 0, 0)); vText(dc, V.sub, m, HB, W - 2 * m, subH, subH * 42 / 100, FW_SEMIBOLD, RGB(250, 250, 250), DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_END_ELLIPSIS); } }
  else {   // 4: Moderation
    const int lx = W / 30, lw = W * 58 / 100, rx = lx + lw + W / 30, rw = W - rx - W / 30;
    vText(dc, L"JETZT", lx, H / 20, lw, H / 22, H / 32, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE);
    vText(dc, V.title.empty() ? V.spk : V.title, lx, H / 20 + H / 22, lw, H / 9, H / 14, FW_BOLD, TX, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!V.spk.empty() && !V.title.empty()) vText(dc, V.spk, lx, H / 20 + H / 22 + H / 9, lw, H / 16, H / 26, FW_SEMIBOLD, MU, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    const int ny = H * 30 / 100, nh = H * 62 / 100; vFill(dc, lx, ny, lw, nh, V.light ? RGB(232, 232, 236) : RGB(22, 22, 26));
    vText(dc, V.note.empty() ? L"Keine Notiz zu diesem Programmpunkt." : V.note, lx + W / 60, ny + H / 50, lw - W / 30, nh - H / 25, H / 26, FW_NORMAL, V.note.empty() ? MU : TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
    vText(dc, vClock(), rx, H / 20, rw, H / 12, H / 18, FW_SEMIBOLD, MU, DT_RIGHT | DT_SINGLELINE, L"Bahnschrift");
    if (V.tmVis && V.dur > 0) { vText(dc, V.lbl, rx, H * 17 / 100, rw, H / 22, H / 34, FW_BOLD, MU, DT_CENTER | DT_SINGLELINE); vText(dc, T, rx, H * 21 / 100, rw, H / 4, H * 19 / 100, FW_SEMIBOLD, TCF, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); bar(rx + rw / 10, H * 48 / 100, rw * 8 / 10, H / 90); }
    if (!V.next.empty()) { vText(dc, L"DANACH", rx, H * 70 / 100, rw, H / 22, H / 34, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE); vText(dc, V.next, rx, H * 70 / 100 + H / 22, rw, H / 6, H / 28, FW_SEMIBOLD, TX, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS); }
    if (!V.msg.empty()) msgBox(rx, H * 53 / 100, rw, H / 9); }
  GdiFlush();
  if (V.kind == 5 && V.lay == 6 && V.prMir) { uint32_t* q = (uint32_t*)px; for (int y = 0; y < H; y++) std::reverse(q + (size_t)y * W, q + (size_t)y * W + W); }   // Spiegeln für Prompter-Glas
  uint8_t* p = (uint8_t*)px; const size_t n = (size_t)W * H;   // Deckkraft: GDI schreibt kein Alpha
  if (V.kind == 3 || V.kind == 7 || V.kind == 8) { for (size_t i = 0; i < n; i++) p[i * 4 + 3] = 0; for (const RECT& r : panels) for (int y = std::max(0, (int)r.top); y < std::min(H, (int)r.bottom); y++) for (int x = std::max(0, (int)r.left); x < std::min(W, (int)r.right); x++) p[((size_t)y * W + x) * 4 + 3] = 255;
    if (V.kind == 8 && mvm >= 0) mv2Alpha(p, W, H, glyphs, gMv2[mvm].shadow);
    for (size_t i = 0; i < n; i++) if (!p[i * 4 + 3]) { p[i * 4] = p[i * 4 + 1] = p[i * 4 + 2] = 0; } }
  else for (size_t i = 0; i < n; i++) p[i * 4 + 3] = 255;
  V.cpu.assign(p, p + n * 4); V.w = W; V.h = H; V.dirty = true;
  SelectObject(dc, ob); DeleteObject(bm); DeleteDC(dc); return true; }

static void viewThreadStart() {
  if (gViewThread.exchange(true)) return;
  std::thread([] { while (gRun) { const int W = gW, H = gH; const double now = qnow(); bool any = false; for (int i = 1; i <= VIEW_N; i++) { if (gView[i].used) { any = true; viewPaint(gView[i], W, H, now); } } bool fast = false; for (int i = 1; i <= VIEW_N; i++) if (gView[i].used && gView[i].lay == 6 && gView[i].prRun && gView[i].prSpd > 0) fast = true; Sleep(fast ? 15 : any ? 40 : 200); } }).detach(); }

static std::string viewCmd(const JObj& o) {   // {"c":"view","k":1..4, Texte, Redezeit, "img": Folie als base64}
  int k = (int)jnum(o, "k", 0); if (k < 1 || k > 8 || k == 7 || mv2Of(k) >= 0) return JW().b("ok", false).t("error", "Ansicht gibt es nicht").done();
  View& V = gView[k]; if (jnum(o, "off", 0) != 0) { std::lock_guard<std::mutex> l(V.m); V.used = false; return JW().b("ok", true).n("src", SRC_VIEW0 + k).b("off", true).done(); }   // von keinem Ausgang gezeigt: nicht mehr rechnen
  std::vector<uint8_t> img; int iw = 0, ih = 0; bool hasImg = o.count("img") > 0, imgOk = false;
  if (hasImg) { std::vector<uint8_t> raw; std::string s = jstr(o, "img"); if (s.empty()) imgOk = true; else if (unb64(s, raw)) imgOk = wicDecode(raw, img, iw, ih); }
  std::vector<uint8_t> img2; int iw2 = 0, ih2 = 0; const bool hasImg2 = o.count("img2") > 0; bool img2Ok = false;   // nächste Folie
  if (hasImg2) { std::vector<uint8_t> raw; std::string s = jstr(o, "img2"); if (s.empty()) img2Ok = true; else if (unb64(s, raw)) img2Ok = wicDecode(raw, img2, iw2, ih2); }
  { std::lock_guard<std::mutex> l(V.m); V.used = true; V.kind = k >= 5 ? 5 : k;
    if (o.count("lay")) V.lay = std::max(1, std::min(6, (int)jnum(o, "lay", 2))); if (o.count("zT")) V.zT = std::max(40, std::min(250, (int)jnum(o, "zT", 100)));
    if (o.count("zN")) V.zN = std::max(50, std::min(250, (int)jnum(o, "zN", 100))); if (o.count("zS")) V.zS = std::max(15, std::min(85, (int)jnum(o, "zS", 70)));
    if (k == 8) V.lay = 6;   // Ansicht 8 = Prompter (Quelle 3008)
    { const double nw = qnow(); const double cur = V.prPos + (V.prRun && V.prSpd > 0 ? (nw - V.prAt) * V.prSpd : 0);
      if (o.count("pp")) V.prPos = std::max(0.0, jnum(o, "pp", 0)); else V.prPos = cur; V.prAt = nw;
      if (o.count("ps")) V.prSpd = std::max(0.0, std::min(20.0, jnum(o, "ps", 0))); if (o.count("prun")) V.prRun = jnum(o, "prun", 0) != 0;
      if (o.count("mir")) V.prMir = jnum(o, "mir", 0) != 0; if (o.count("mark")) V.prMark = jnum(o, "mark", 1) != 0; if (o.count("mk")) V.prMk = (int)jnum(o, "mk", 33); }
    if (o.count("nx")) V.nx = jnum(o, "nx", 0) != 0; if (o.count("subOn")) V.subOn = jnum(o, "subOn", 0) != 0; if (o.count("pr")) V.pr = w8(jstr(o, "pr")); if (o.count("sub")) V.sub = w8(jstr(o, "sub"));
    if (o.count("jd")) V.jd = jnum(o, "jd", 1) != 0; if (o.count("clk")) V.clk = jnum(o, "clk", 1) != 0;
    if (o.count("title")) V.title = w8(jstr(o, "title")); if (o.count("spk")) V.spk = w8(jstr(o, "spk")); if (o.count("next")) V.next = w8(jstr(o, "next"));
    if (o.count("msg")) V.msg = w8(jstr(o, "msg")); if (o.count("note")) V.note = w8(jstr(o, "note")); if (o.count("lbl")) V.lbl = w8(jstr(o, "lbl"));
    if (o.count("slideNo")) V.slideNo = w8(jstr(o, "slideNo")); if (o.count("light")) V.light = jnum(o, "light", 0) != 0;
    if (o.count("dur")) { V.dur = jnum(o, "dur", 0); V.el = jnum(o, "el", 0); V.run = jnum(o, "run", 0) != 0; V.at = qnow(); V.tmVis = jnum(o, "vis", 1) != 0; V.warn = (int)jnum(o, "warn", 120); }
    if (hasImg && imgOk) { V.slide.swap(img); V.sw = iw; V.sh = ih; }
    if (hasImg2 && img2Ok) { V.nslide.swap(img2); V.nsw = iw2; V.nsh = ih2; }
    V.ver++; }
  viewThreadStart(); return JW().b("ok", true).n("src", SRC_VIEW0 + k).b("img", !hasImg || imgOk).done(); }

static std::string mvCmd(const JObj& o) {   // {"c":"mv","on":1,"l":[Quelle, …bis 8],"n0":"Kamera 1",…}
  View& V = gView[MV_K]; { std::lock_guard<std::mutex> l(V.m); V.used = jnum(o, "on", 1) != 0; V.kind = 7;
    auto it = o.find("l"); if (it != o.end()) { gMvC.n = std::min(8, (int)it->second.a.size()); for (int i = 0; i < gMvC.n; i++) gMvC.src[i] = (int)it->second.a[i]; }
    for (int i = 0; i < 8; i++) { std::string kk = "n" + std::to_string(i); if (o.count(kk)) gMvC.nm[i] = w8(jstr(o, kk.c_str())); }
    if (o.count("lay")) gMvC.lay = std::max(0, std::min(2, (int)jnum(o, "lay", 0))); if (o.count("look")) gMvC.look = std::max(0, std::min(2, (int)jnum(o, "look", 0))); if (o.count("hdr")) gMvC.hdr = jnum(o, "hdr", 1) != 0;
    if (o.count("pv")) gMvC.pv = (int)jnum(o, "pv", -1); if (o.count("now")) gMvC.now = w8(jstr(o, "now"));
    if (o.count("dur")) { gMvC.dur = jnum(o, "dur", 0); gMvC.el = jnum(o, "el", 0); gMvC.run = jnum(o, "run", 0) != 0; gMvC.t0 = qnow(); } V.ver++; }
  viewThreadStart(); return JW().b("ok", true).n("src", SRC_VIEW0 + MV_K).n("n", gMvC.n).done(); }

static Tex* viewTex(int src) { int k = src - SRC_VIEW0; if (k < 1 || k > VIEW_N) return nullptr; View& V = gView[k]; return V.used && V.has && V.out.r ? &V.out : nullptr; }

static void viewsRecord() {   // im Bildtakt: neues Bild hochladen, dann in Projektgröße zusammensetzen (bei 3 über das Programm)
  const float black[4] = {0, 0, 0, 1};
  for (int k = 1; k <= VIEW_N; k++) { View& V = gView[k]; if (!V.used) continue;
    { std::lock_guard<std::mutex> l(V.m); if (V.dirty && V.w == pgm.w && V.h == pgm.h) {
        if (V.tex.w != V.w || V.tex.h != V.h || !V.up[0]) { if (V.texSrv < 0) V.texSrv = srvAlloc(); if (V.texSrv < 0) { V.dirty = false; continue; }
          mkTex(V.tex, V.w, V.h, V.texSrv, -1, D3D12_RESOURCE_STATE_COPY_DEST); V.pitch = ((UINT)V.w * 4 + 255) & ~255u;
          for (int f = 0; f < FRAMES; f++) { relLater(V.up[f]); V.up[f] = nullptr; D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_UPLOAD; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)V.pitch * V.h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, __uuidof(ID3D12Resource), (void**)&V.up[f]); } }
        uint8_t* m = nullptr; D3D12_RANGE none = {0, 0}; if (V.up[fi] && SUCCEEDED(V.up[fi]->Map(0, &none, (void**)&m))) { for (int y = 0; y < V.h; y++) memcpy(m + (size_t)y * V.pitch, V.cpu.data() + (size_t)y * V.w * 4, (size_t)V.w * 4); D3D12_RANGE wr = {0, (SIZE_T)V.pitch * V.h}; V.up[fi]->Unmap(0, &wr);
          barrier(V.tex.r, V.tex.st, D3D12_RESOURCE_STATE_COPY_DEST);
          D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = V.tex.r; dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
          D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = V.up[fi]; src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)V.w, (UINT)V.h, 1, V.pitch};
          cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); barrier(V.tex.r, V.tex.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); V.dirty = false; V.has = true; } } }
    if (!V.has || !V.tex.r) continue;
    if (V.out.w != pgm.w || V.out.h != pgm.h || !V.out.r) { if (V.outSrv < 0) V.outSrv = srvAlloc(); if (V.outSrv < 0) continue; if (!mkTex(V.out, pgm.w, pgm.h, V.outSrv, RTV_VIEW0 + k - 1, D3D12_RESOURCE_STATE_RENDER_TARGET)) continue; }
    barrier(V.out.r, V.out.st, D3D12_RESOURCE_STATE_RENDER_TARGET); cl->ClearRenderTargetView(rtv(RTV_VIEW0 + k - 1), black, 0, nullptr);
    if (V.kind == 3) draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, pgm.srv, psoTexNoBlend, 0, 0, 1, 1, 1, -1, 0);
    if (V.kind == 8) { const int m = mv2Of(k); Mv2Cfg C; if (m >= 0) { std::lock_guard<std::mutex> l(V.m); C = gMv2[m]; }
      const float gp = 1.0f / 720;   // kleiner Abstand zwischen den Fenstern
      for (int i = 0; m >= 0 && i < C.n; i++) { const int s0 = C.src[i]; const float x = C.x[i] + gp / 2, y = C.y[i] + gp / 2, w = C.w[i] - gp, h = C.h[i] - gp; if (w <= 0 || h <= 0) continue;
        if (s0 <= MVS_UHR) continue; if (s0 == SRC_BARS) { draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, -1, psoBars, x, y, w, h, 1, -1, 0); continue; }
        const int s = s0 == MVS_PVW ? C.pv : s0; Tex* T = s0 == MVS_PGM ? &pgm : (s0 == MVS_PVW && C.pv < 0) ? &pvw : (s > SRC_VIEW0 && s <= SRC_VIEW0 + VIEW_N && !(gView[s - SRC_VIEW0].kind == 8 || s - SRC_VIEW0 == MV_K)) ? viewTex(s) : (s >= 0 && plIsSrc(s)) ? plTex(s) : nullptr;
        if (!T && s >= 0 && s < (int)gIn.size()) { In* I = gIn[s]; if (I->open && I->hasImg) T = I->delay > 0 ? (I->dout.ok ? &I->dout.t : nullptr) : &I->rgb; }
        if (!T || T->w <= 0 || !T->r) continue; float fx, fy, fw, fh; fit(T->w, T->h, (int)(w * V.out.w), (int)(h * V.out.h), fx, fy, fw, fh);
        draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, T->srv, psoTexNoBlend, x + fx * w, y + fy * h, fw * w, fh * h, 1, -1, 0);
        if (s0 == MVS_PVW && gPG.has && gPG.tex.r) draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, gPG.tex.srv, psoGfx, x + fx * w, y + fy * h, fw * w, fh * h, 1, -1, 0); } }   // vorbereitete Grafik über der Vorschau-Kachel
    if (V.kind == 7) { int S[10]; int nS = 2; { std::lock_guard<std::mutex> l(V.m); S[0] = gMvC.pv; S[1] = -1; for (int i = 0; i < gMvC.n && i < mvSlots(gMvC.lay); i++) S[nS++] = gMvC.src[i]; }
      for (int i = 0; i < nS; i++) { float x, y, w, h; if (!mvRect(i, x, y, w, h)) continue; const int s = S[i];   // Feld 0 = Vorschau-Quelle der Regie (leer = schwarz), Feld 1 = fertiges Programm
        if (s == SRC_BARS) { draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, -1, psoBars, x, y, w, h, 1, -1, 0); continue; }
        Tex* T = s == -1 && i == 1 ? &pgm : s == -1 && i == 0 ? &pvw : (s > SRC_VIEW0 && s <= SRC_VIEW0 + VIEW_N && s != SRC_VIEW0 + MV_K && gView[s - SRC_VIEW0].kind != 8) ? viewTex(s) : (s >= 0 && plIsSrc(s)) ? plTex(s) : nullptr;
        if (!T && s >= 0 && s < (int)gIn.size()) { In* I = gIn[s]; if (I->open && I->hasImg) T = I->delay > 0 ? (I->dout.ok ? &I->dout.t : nullptr) : &I->rgb; }
        if (!T || T->w <= 0 || !T->r) continue; float fx, fy, fw, fh; fit(T->w, T->h, (int)(w * V.out.w), (int)(h * V.out.h), fx, fy, fw, fh);
        draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, T->srv, psoTexNoBlend, x + fx * w, y + fy * h, fw * w, fh * h, 1, -1, 0);
        if (i == 0 && gPG.has && gPG.tex.r) draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, gPG.tex.srv, psoGfx, x + fx * w, y + fy * h, fw * w, fh * h, 1, -1, 0); } }   // alter Multiview: Feld 0 = Vorschau
    draw(rtv(RTV_VIEW0 + k - 1), V.out.w, V.out.h, V.tex.srv, psoGfx, 0, 0, 1, 1, 1, -1, 0);
    barrier(V.out.r, V.out.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); }
}

/* ---------- Vorschaubilder für die Regie (JPEG) ---------- */
struct PvSlot { int which = -1, w = 0, h = 0, div = 2, phase = 0; Tex tex; int srv = -1; ID3D12Resource* rb[FRAMES] = {}; UINT64 fv[FRAMES] = {}; UINT pitch = 0; bool on = false; };
static PvSlot gPv[PV_N]; static uint64_t gPvFrame = 0;
struct PvJob { int which, w, h; uint64_t sq = 0; std::vector<uint8_t> px; int slot = -1; };
/* 2.8.6 (Fable R11-3): Zähler je bestelltem Vorschaubild (Platz in der pvset-Liste), nur steigend, bei jeder neuen Bestellung auf 0:
   Rec = im Bildtakt abgegriffen · NoBuf = kein freier Lesepuffer · Enc = als JPEG fertig · DropQ = vor dem JPEG durch ein neueres ersetzt ·
   Sent = an die App geschrieben · DropP = vor dem Schreiben verworfen (App nimmt nichts ab). gPvBlock…: längste Zeit, die ein Schreiben
   in die Bild-Pipe gedauert hat (Now = seit der letzten stats-Abfrage). */
static std::atomic<uint64_t> gPvCRec[PV_N], gPvCNoBuf[PV_N], gPvCEnc[PV_N], gPvCDropQ[PV_N], gPvCSent[PV_N], gPvCDropP[PV_N]; static double gPvWant[PV_N] = {};
static std::atomic<int64_t> gPvBlockNow{0}, gPvBlockMax{0}; static std::atomic<uint64_t> gPvBlockN{0}, gPvPipeDrop{0};
struct PvOut { int slot = -1, which = 0, w = 0; std::vector<uint8_t> b; };   // sq: Reihenfolge – ein älteres Bild geht nie nach einem neueren raus
static std::mutex gPvM; static std::condition_variable gPvCv; static std::deque<PvJob> gPvQ;
/* Regie-Monitore über eine eigene Bild-Pipe (Architektur B): JPEG binär, ohne Base64 und ohne den Steuerkanal zu belegen.
   Kopf 16 Byte: "FZP1", Quelle (int32), laufende Nummer (uint32), Länge (uint32), danach das JPEG. */
static std::mutex gPvPM; static std::condition_variable gPvPCv; static std::deque<PvOut> gPvPQ; static std::atomic<bool> gPvPipeConn{false}; static std::atomic<bool> gPvJsonWanted{false}; static uint32_t gPvPSeq = 0;
static std::map<int64_t, uint64_t> gPvLastSq;   // je Quelle und Größe: zuletzt verschicktes Bild (drei JPEG-Fäden dürfen nicht überholen)
static void pvPipePush(int which, const std::vector<uint8_t>& jpg, int slot = -1, int pw = 0) { if (!gPvPipeConn) return; PvOut o; o.slot = slot; o.which = which; o.w = pw; std::vector<uint8_t>& b = o.b; b.resize(16 + jpg.size()); memcpy(b.data(), "FZP1", 4); int32_t w = which; uint32_t n = (uint32_t)jpg.size();
  memcpy(b.data() + 4, &w, 4); memcpy(b.data() + 12, &n, 4); memcpy(b.data() + 16, jpg.data(), jpg.size());
  std::lock_guard<std::mutex> l(gPvPM); { uint32_t sq = ++gPvPSeq; memcpy(b.data() + 8, &sq, 4); }
  /* 2.8.6 (Fable R11-3): Wartet von dieser Quelle noch ein Bild (App nimmt gerade nichts ab), wird es durch das neue ersetzt. Vorher lief nach
     einer Blockade erst der ganze Stau alter Bilder durch – die Vorschau hing sichtbar nach. */
  for (auto& q : gPvPQ) if (q.which == which && q.w == pw) { if (q.slot >= 0 && q.slot < PV_N) gPvCDropP[q.slot]++; gPvPipeDrop++; q = std::move(o); gPvPCv.notify_one(); return; }
  while (gPvPQ.size() > 32) { const int s = gPvPQ.front().slot; if (s >= 0 && s < PV_N) gPvCDropP[s]++; gPvPipeDrop++; gPvPQ.pop_front(); } gPvPQ.push_back(std::move(o)); gPvPCv.notify_one(); }
static void pvPipe(std::wstring name) {
  while (gRun) {
    HANDLE p = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 21, 1 << 12, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { Sleep(200); continue; }
    if (!ConnectNamedPipe(p, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) { CloseHandle(p); Sleep(100); continue; }
    { std::lock_guard<std::mutex> l(gPvPM); gPvPQ.clear(); } gPvPipeConn = true; gPvJsonWanted = false; logf("Bild-Pipe der Regie-Monitore verbunden");
    while (gRun) { PvOut o; { std::unique_lock<std::mutex> l(gPvPM); gPvPCv.wait_for(l, std::chrono::milliseconds(200), [] { return !gPvPQ.empty() || !gRun; }); if (gPvPQ.empty()) continue; o = std::move(gPvPQ.front()); gPvPQ.pop_front(); }
      const double t0 = qnow(); const uint64_t d0 = gPvPipeDrop.load(); DWORD wr = 0; if (!WriteFile(p, o.b.data(), (DWORD)o.b.size(), &wr, nullptr)) break; if (o.slot >= 0 && o.slot < PV_N) gPvCSent[o.slot]++;
      /* R11-3: Blockade messen – schreibt die Maschine länger als 100 ms an einem Bild, nimmt die App gerade nichts ab (ihr Hauptprozess ist beschäftigt) */
      const int64_t us = (int64_t)((qnow() - t0) * 1e6); { int64_t m = gPvBlockNow.load(); while (us > m && !gPvBlockNow.compare_exchange_weak(m, us)) {} m = gPvBlockMax.load(); while (us > m && !gPvBlockMax.compare_exchange_weak(m, us)) {} }
      if (us > 100000) { gPvBlockN++; static double lastL = 0; if (qnow() - lastL > 2) { lastL = qnow(); logf("Regie-Vorschau: die App hat %.0f ms kein Vorschaubild abgenommen (Bild-Pipe voll, ihr Hauptprozess war beschäftigt) – dabei %llu ältere Bilder durch neuere ersetzt", us / 1000.0, (unsigned long long)(gPvPipeDrop.load() - d0)); } } }
    gPvPipeConn = false; logf("Bild-Pipe der Regie-Monitore getrennt"); DisconnectNamedPipe(p); CloseHandle(p); } }
struct PvPic { uint64_t seq = 0; std::string b64; }; static std::map<int, PvPic> gPvOut; static std::mutex gPvOutM; static uint64_t gPvSeq = 0; static std::atomic<bool> gPvThread{false};

/* 2.8.1: Regie-Monitore flüssiger – drei JPEG-Fäden statt einem, je Quelle immer nur das neueste Bild in der Schlange (keine Quelle verhungert,
   kein Stau). Zähler für die Systemlast: fertige Bilder, ausgelassene Bilder, Zeit je Bild. */
static std::atomic<uint64_t> gPvEnc{0}, gPvDrop{0}, gPvEncUs{0};
static void pvThreadStart() {
  if (gPvThread.exchange(true)) return;
  for (int t = 0; t < 3; t++) std::thread([] { CoInitializeEx(nullptr, COINIT_MULTITHREADED); while (gRun) { PvJob J; { std::unique_lock<std::mutex> l(gPvM); gPvCv.wait_for(l, std::chrono::milliseconds(200), [] { return !gPvQ.empty() || !gRun; }); if (gPvQ.empty()) continue; J = std::move(gPvQ.front()); gPvQ.pop_front(); }
      const double t0 = qnow(); std::vector<uint8_t> jpg; if (!wicJpeg(J.px.data(), J.w, J.h, 0.82f, jpg)) continue; gPvEnc++; gPvEncUs = (uint64_t)((qnow() - t0) * 1e6); if (J.slot >= 0 && J.slot < PV_N) gPvCEnc[J.slot]++;
      { std::lock_guard<std::mutex> l(gPvM); uint64_t& L = gPvLastSq[(int64_t)J.which * 8192 + J.w]; if (J.sq <= L) { gPvDrop++; if (J.slot >= 0 && J.slot < PV_N) gPvCDropQ[J.slot]++; continue; } L = J.sq; pvPipePush(J.which, jpg, J.slot, J.w); }   /* 2.8.3 (Fable B14): prüfen und einreihen unter derselben Sperre */
      if (gPvPipeConn && !gPvJsonWanted) continue;   // eigene Bild-Pipe: kein Base64 über den Steuerkanal
      std::string s; b64(jpg.data(), jpg.size(), s);
      std::lock_guard<std::mutex> l(gPvOutM); PvPic& P = gPvOut[J.which]; P.seq = ++gPvSeq; P.b64.swap(s); } }).detach(); }

static std::string pvSet(const JObj& o) {   // {"c":"pvset","l":[which, Bilder/s, groß(0/1), …]} – ersetzt die Liste
  auto it = o.find("l"); std::vector<double> L = it != o.end() ? it->second.a : std::vector<double>();
  post([L] { for (auto& S : gPv) S.on = false; int n = 0; for (int k = 0; k < PV_N; k++) { gPvCRec[k] = 0; gPvCNoBuf[k] = 0; gPvCEnc[k] = 0; gPvCDropQ[k] = 0; gPvCSent[k] = 0; gPvCDropP[k] = 0; gPvWant[k] = 0; }
    for (size_t i = 0; i + 2 < L.size() && n < PV_N; i += 3, n++) { PvSlot& S = gPv[n]; int w = L[i + 2] != 0 ? 640 : 320, h = w * 9 / 16; double fps = std::max(1.0, std::min(25.0, L[i + 1]));
      S.which = (int)L[i]; S.div = std::max(1, (int)std::lround((double)gFpsN / gFpsD / fps)); S.phase = n % S.div; S.on = true; gPvWant[n] = (double)gFpsN / gFpsD / S.div;
      if (S.w != w || S.h != h || !S.tex.r) { for (int f = 0; f < FRAMES; f++) { if (S.fv[f]) waitFence(fenceVal); relLater(S.rb[f]); S.rb[f] = nullptr; S.fv[f] = 0; } if (S.srv < 0) S.srv = srvAlloc(); if (S.srv < 0) { S.on = false; continue; }
        S.w = w; S.h = h; if (!mkTex(S.tex, w, h, S.srv, RTV_PV0 + n, D3D12_RESOURCE_STATE_RENDER_TARGET)) { S.on = false; continue; } S.pitch = ((UINT)w * 4 + 255) & ~255u;
        for (int f = 0; f < FRAMES; f++) { D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK; D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (UINT64)S.pitch * h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
          dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), (void**)&S.rb[f]); } } } });
  pvThreadStart(); return JW().b("ok", true).done(); }

static std::string pvGet(const JObj& o) {   // {"c":"pv","since":Nummer} → alle Bilder, die neuer sind
  gPvJsonWanted = true;
  uint64_t since = (uint64_t)jnum(o, "since", 0); std::string a = "["; bool f = true; uint64_t top = since;
  { std::lock_guard<std::mutex> l(gPvOutM); for (auto& kv : gPvOut) { if (kv.second.seq <= since) continue; if (!f) a += ","; f = false; a += "{\"w\":" + std::to_string(kv.first) + ",\"s\":" + std::to_string(kv.second.seq) + ",\"j\":\"" + kv.second.b64 + "\"}"; top = std::max(top, kv.second.seq); } }
  return JW().b("ok", true).n("seq", (double)top).k("list").raw(a + "]").done(); }

static void pvRecord() {   // im Bildtakt: fällige Quellen klein zeichnen und in einen freien Lesepuffer kopieren
  gPvFrame++; const float black[4] = {0, 0, 0, 1};
  for (int n = 0; n < PV_N; n++) { PvSlot& S = gPv[n]; if (!S.on || !S.tex.r || (gPvFrame % S.div) != (uint64_t)S.phase) continue;
    int k = -1; for (int f = 0; f < FRAMES; f++) if (!S.fv[f] && S.rb[f]) { k = f; break; } if (k < 0) { gPvCNoBuf[n]++; continue; } gPvCRec[n]++;
    barrier(S.tex.r, S.tex.st, D3D12_RESOURCE_STATE_RENDER_TARGET); cl->ClearRenderTargetView(rtv(RTV_PV0 + n), black, 0, nullptr);
    if (S.which == -1 || S.which == -2) draw(rtv(RTV_PV0 + n), S.w, S.h, (S.which == -2 ? pvw : pgm).srv, psoTexNoBlend, 0, 0, 1, 1, 1, -1, 0); else drawSrc(S.tex, S.which, 1, -1);
    barrier(S.tex.r, S.tex.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION src = {}; src.pResource = S.tex.r; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION dst = {}; dst.pResource = S.rb[k]; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, (UINT)S.w, (UINT)S.h, 1, S.pitch};
    cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr); S.fv[k] = UINT64_MAX; }
}
static void pvAfterSignal(UINT64 v) { for (auto& S : gPv) for (int f = 0; f < FRAMES; f++) if (S.fv[f] == UINT64_MAX) S.fv[f] = v; }
static void pvCheck() {   // fertige Lesepuffer an den JPEG-Faden geben
  const UINT64 done = fence->GetCompletedValue();
  for (int sn = 0; sn < PV_N; sn++) { PvSlot& S = gPv[sn]; for (int f = 0; f < FRAMES; f++) { if (!S.fv[f] || S.fv[f] == UINT64_MAX || S.fv[f] > done || !S.rb[f]) continue; S.fv[f] = 0; if (!S.on) continue;
    uint8_t* p = nullptr; D3D12_RANGE r = {0, (SIZE_T)S.pitch * S.h}; if (FAILED(S.rb[f]->Map(0, &r, (void**)&p)) || !p) continue;
    static uint64_t pvJobSq = 0; PvJob J; J.which = S.which; J.w = S.w; J.h = S.h; J.slot = sn; J.sq = ++pvJobSq; J.px.resize((size_t)S.w * S.h * 4); for (int y = 0; y < S.h; y++) memcpy(&J.px[(size_t)y * S.w * 4], p + (size_t)y * S.pitch, (size_t)S.w * 4);
    D3D12_RANGE none = {0, 0}; S.rb[f]->Unmap(0, &none);
    { std::lock_guard<std::mutex> l(gPvM); bool rp = false; for (auto& q : gPvQ) if (q.which == J.which && q.w == J.w && q.h == J.h) { if (q.slot >= 0 && q.slot < PV_N) gPvCDropQ[q.slot]++; q = std::move(J); rp = true; gPvDrop++; break; }   // gleiche Quelle wartet noch: durch das neue Bild ersetzen
      if (!rp) { while (gPvQ.size() > 24) { gPvQ.pop_front(); gPvDrop++; } gPvQ.push_back(std::move(J)); } } gPvCv.notify_one(); } }
}
/* R11-3: stats – je bestelltem Vorschaubild Soll und Zähler */
static std::string pvStatJson() { std::string a = "["; bool f = true; for (int n = 0; n < PV_N; n++) { const PvSlot& S = gPv[n]; if (!S.on) continue; if (!f) a += ","; f = false;
    a += JW().n("src", S.which).n("w", S.w).n("soll", gPvWant[n]).n("rec", (double)gPvCRec[n].load()).n("noBuf", (double)gPvCNoBuf[n].load()).n("enc", (double)gPvCEnc[n].load()).n("dropQ", (double)gPvCDropQ[n].load()).n("sent", (double)gPvCSent[n].load()).n("dropP", (double)gPvCDropP[n].load()).done(); } return a + "]"; }
