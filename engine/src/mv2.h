// Multiview 2 (freigegebener Entwurf 22.12.): bis zu 4 Multiviews, je bis 16 frei belegbare Fenster.
// Aufteilung kommt fertig aus der Regie (Rechtecke), die Maschine setzt die Bilder auf der Grafikkarte zusammen
// und zeichnet darüber Beschriftung (helle Schrift mit Schatten statt Balken), Tally (Rahmen oder Punkt),
// Sonderfenster (Uhr, Redezeit, Als Nächstes, Pegel) sowie auf Wunsch Sicherheitsrahmen und Mittenkreuz.
// Quelle für Ausgänge: SRC_VIEW0 + MV2K[m] (Multiview 1 = 3007 wie bisher, 2–4 = 3009–3011).
#pragma once
static void viewThreadStart();
static const int MV2_N = 4, MV2_T = 16; static const int MV2K[MV2_N] = {7, 9, 10, 11};
static const int MVS_PGM = -1, MVS_PVW = -2, MVS_UHR = -10, MVS_RZ = -11, MVS_NX = -12, MVS_PG = -13, MVS_LEER = -20;
struct Mv2Cfg { int n = 0; float x[MV2_T] = {}, y[MV2_T] = {}, w[MV2_T] = {}, h[MV2_T] = {}; int src[MV2_T] = {}; std::wstring nm[MV2_T];
  int font = 0, size = 1, pos = 0, shadow = 0, tally = 0; bool old = false, safe = false, cross = false; int pv = -1; double dur = 0, el = 0, t0 = 0; bool run = false; std::wstring next; };
static Mv2Cfg gMv2[MV2_N];   // geschützt durch gView[MV2K[m]].m
static int mv2Of(int k) { for (int m = 0; m < MV2_N; m++) if (MV2K[m] == k) return m; return -1; }
static bool mv2Has(const Mv2Cfg& C, int s) { for (int i = 0; i < C.n; i++) if (C.src[i] == s) return true; return false; }

static std::string mv2Cmd(const JObj& o) {   // {"c":"mv2","m":0..3,"on":1,"t":[x,y,w,h,src,…] (Promille), "n0".."n15", Stil …}
  int m = (int)jnum(o, "m", 0); if (m < 0 || m >= MV2_N) return JW().b("ok", false).t("error", "Multiview gibt es nicht").done();
  const int k = MV2K[m]; View& V = gView[k]; Mv2Cfg& C = gMv2[m];
  { std::lock_guard<std::mutex> l(V.m); V.used = jnum(o, "on", 1) != 0; V.kind = 8;
    auto it = o.find("t"); if (it != o.end()) { const auto& a = it->second.a; C.n = std::min(MV2_T, (int)(a.size() / 5));
      for (int i = 0; i < C.n; i++) { C.x[i] = (float)std::max(0.0, std::min(1.0, a[i * 5] / 1000)); C.y[i] = (float)std::max(0.0, std::min(1.0, a[i * 5 + 1] / 1000)); C.w[i] = (float)std::max(0.0, std::min(1.0, a[i * 5 + 2] / 1000)); C.h[i] = (float)std::max(0.0, std::min(1.0, a[i * 5 + 3] / 1000)); C.src[i] = (int)a[i * 5 + 4]; } }
    for (int i = 0; i < MV2_T; i++) { std::string kk = "n" + std::to_string(i); if (o.count(kk)) C.nm[i] = w8(jstr(o, kk.c_str())); }
    auto gi = [&](const char* key, int& v, int lo, int hi) { if (o.count(key)) v = std::max(lo, std::min(hi, (int)jnum(o, key, v))); };
    gi("font", C.font, 0, 2); gi("size", C.size, 0, 2); gi("pos", C.pos, 0, 2); gi("shadow", C.shadow, 0, 1); gi("tally", C.tally, 0, 1);
    if (o.count("old")) C.old = jnum(o, "old", 0) != 0; if (o.count("safe")) C.safe = jnum(o, "safe", 0) != 0; if (o.count("cross")) C.cross = jnum(o, "cross", 0) != 0;
    if (o.count("pv")) C.pv = (int)jnum(o, "pv", -1); if (o.count("next")) C.next = w8(jstr(o, "next"));
    if (o.count("dur")) { C.dur = jnum(o, "dur", 0); C.el = jnum(o, "el", 0); C.run = jnum(o, "run", 0) != 0; C.t0 = qnow(); } V.ver++; }
  viewThreadStart(); return JW().b("ok", true).n("src", SRC_VIEW0 + k).n("n", C.n).done(); }

// Schrift mit Schatten: Rechtecke, in denen die Deckkraft aus der Schrift selbst kommt (weiß auf schwarz gezeichnet)
static void mv2Paint(View& V, int m, HDC dc, int W, int H, std::vector<RECT>& panels, std::vector<RECT>& glyphs) {
  const Mv2Cfg& C = gMv2[m]; const int pg = gPgm; const COLORREF RED = RGB(255, 59, 48), GRN = RGB(47, 224, 107), WH = RGB(250, 250, 250), MU = RGB(160, 160, 168);
  const wchar_t* face = C.font == 1 ? L"Bahnschrift SemiCondensed" : C.font == 2 ? L"Consolas" : L"Segoe UI";
  const int gap = std::max(2, H / 360);
  for (int i = 0; i < C.n; i++) {
    const int X = (int)(C.x[i] * W) + gap / 2, Y = (int)(C.y[i] * H) + gap / 2, Wd = (int)(C.w[i] * W) - gap, Hd = (int)(C.h[i] * H) - gap; if (Wd < 8 || Hd < 8) continue; const int s = C.src[i];
    const bool red = s == MVS_PGM || (s >= 0 && (s == pg || mvOnPip(s))), green = !red && (s == MVS_PVW || (s >= 0 && s == C.pv)); const COLORREF tc = red ? RED : green ? GRN : 0;
    // Sonderfenster: dunkle Fläche mit Inhalt (deckend)
    if (s <= MVS_UHR && s >= MVS_PG) { vFill(dc, X, Y, Wd, Hd, RGB(16, 16, 18)); panels.push_back({X, Y, X + Wd, Y + Hd});
      if (s == MVS_UHR) { SYSTEMTIME t; GetLocalTime(&t); wchar_t b[16]; swprintf(b, 16, L"%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond); vText(dc, b, X, Y, Wd, Hd, Hd * 38 / 100, FW_SEMIBOLD, WH, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); }
      else if (s == MVS_RZ) { std::wstring tm = L"--:--"; COLORREF col = WH; if (C.dur > 0) { const double e = C.el + (C.run ? qnow() - C.t0 : 0), rem = C.dur - e; tm = vFmt(rem); col = rem < 0 ? RED : rem < 120 ? RGB(242, 200, 40) : WH; }
        vText(dc, L"REDEZEIT", X, Y + Hd / 12, Wd, Hd / 6, Hd / 9, FW_BOLD, MU, DT_CENTER | DT_SINGLELINE, face); vText(dc, tm, X, Y + Hd / 4, Wd, Hd * 3 / 5, Hd * 40 / 100, FW_SEMIBOLD, col, DT_CENTER | DT_VCENTER | DT_SINGLELINE, L"Bahnschrift"); }
      else if (s == MVS_NX) { vText(dc, L"ALS NÄCHSTES", X + Wd / 20, Y + Hd / 10, Wd - Wd / 10, Hd / 6, Hd / 9, FW_BOLD, MU, DT_LEFT | DT_SINGLELINE, face);
        vText(dc, C.next.empty() ? L"–" : C.next, X + Wd / 20, Y + Hd * 3 / 10, Wd - Wd / 10, Hd * 6 / 10, Hd / 5, FW_SEMIBOLD, WH, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS, face); }
      else if (s == MVS_PG) {   // Pegel der Summe: zwei Balken, -60 … 0 dBFS
        auto dbf = [](float v) { return v > 1e-6f ? 20.f * std::log10(v) : -90.f; }; const float L = dbf(gMpkL), R = dbf(gMpkR); const int bw = Wd / 8, bh = Hd * 3 / 4, by = Y + Hd / 8;
        for (int c = 0; c < 2; c++) { const float d = c ? R : L; const int bx = X + Wd / 2 - bw - Wd / 30 + c * (bw + Wd / 15); vFill(dc, bx, by, bw, bh, RGB(36, 36, 40)); const float p = std::max(0.f, std::min(1.f, (d + 60.f) / 60.f)); const int fh = (int)(bh * p);
          vFill(dc, bx, by + bh - fh, bw, fh, d > -6 ? RED : d > -18 ? RGB(242, 200, 40) : GRN); } }
    }
    if (s == MVS_LEER) continue;
    // Tally: Rahmen (3 px) oder Punkt neben dem Namen; alter Stil: dünner grauer Rahmen
    const int b = std::max(3, H / 260);
    if (tc && C.tally == 0) { vFill(dc, X, Y, Wd, b, tc); vFill(dc, X, Y + Hd - b, Wd, b, tc); vFill(dc, X, Y, b, Hd, tc); vFill(dc, X + Wd - b, Y, b, Hd, tc);
      panels.push_back({X, Y, X + Wd, Y + b}); panels.push_back({X, Y + Hd - b, X + Wd, Y + Hd}); panels.push_back({X, Y, X + b, Y + Hd}); panels.push_back({X + Wd - b, Y, X + Wd, Y + Hd}); }
    else if (C.old) { const COLORREF g = RGB(60, 60, 66); vFill(dc, X, Y, Wd, 1, g); vFill(dc, X, Y + Hd - 1, Wd, 1, g); vFill(dc, X, Y, 1, Hd, g); vFill(dc, X + Wd - 1, Y, 1, Hd, g);
      panels.push_back({X, Y, X + Wd, Y + 1}); panels.push_back({X, Y + Hd - 1, X + Wd, Y + Hd}); panels.push_back({X, Y, X + 1, Y + Hd}); panels.push_back({X + Wd - 1, Y, X + Wd, Y + Hd}); }
    // Sicherheitsrahmen und Mittenkreuz (nur Programm/Vorschau)
    if ((s == MVS_PGM || s == MVS_PVW) && (C.safe || C.cross)) { const COLORREF lc = RGB(200, 200, 200);
      if (C.safe) { const int sx = X + Wd / 20, sy = Y + Hd / 20, sw = Wd * 9 / 10, sh = Hd * 9 / 10; vFill(dc, sx, sy, sw, 1, lc); vFill(dc, sx, sy + sh, sw, 1, lc); vFill(dc, sx, sy, 1, sh, lc); vFill(dc, sx + sw, sy, 1, sh + 1, lc);
        panels.push_back({sx, sy, sx + sw, sy + 1}); panels.push_back({sx, sy + sh, sx + sw, sy + sh + 1}); panels.push_back({sx, sy, sx + 1, sy + sh}); panels.push_back({sx + sw, sy, sx + sw + 1, sy + sh + 1}); }
      if (C.cross) { const int cx = X + Wd / 2, cy = Y + Hd / 2, r = std::max(6, Hd / 24); vFill(dc, cx - r, cy, 2 * r, 1, lc); vFill(dc, cx, cy - r, 1, 2 * r, lc); panels.push_back({cx - r, cy, cx + r, cy + 1}); panels.push_back({cx, cy - r, cx + 1, cy + r}); } }
    // Beschriftung
    const std::wstring t = C.nm[i]; if (t.empty() || (s <= MVS_UHR && s >= MVS_PG)) continue;
    const int fpx = std::max(12, (int)(H * (C.size == 0 ? 0.020 : C.size == 2 ? 0.034 : 0.026) * std::min(1.0, std::sqrt((double)Wd * Hd / (W * H * 0.0625)) * 1.15)));
    const int lh = fpx * 14 / 10, pad = std::max(6, H / 150), ly = C.pos == 2 ? Y + pad + b : Y + Hd - lh - pad - b; const int dot = C.tally == 1 && tc ? lh * 55 / 100 : 0;
    int lx = X + pad + b, lw = Wd - 2 * (pad + b);
    if (C.old) {   // alter Stil: Balken mit Text
      const int bw = std::min(lw, std::max(Wd / 3, (int)(t.size() * fpx * 0.62) + fpx)); const int bx = C.pos == 1 ? X + (Wd - bw) / 2 : lx; const COLORREF bg = tc && C.tally == 0 ? tc : RGB(12, 12, 14);
      vFill(dc, bx, ly, bw, lh, bg); vText(dc, t, bx + fpx / 3, ly, bw - fpx * 2 / 3, lh, fpx, FW_BOLD, WH, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, face); panels.push_back({bx, ly, bx + bw, ly + lh});
      if (dot) { vFill(dc, bx - dot - pad / 2, ly + (lh - dot) / 2, dot, dot, tc); panels.push_back({bx - dot - pad / 2, ly + (lh - dot) / 2, bx - pad / 2, ly + (lh - dot) / 2 + dot}); } continue; }
    if (dot) { const int dx = C.pos == 1 ? X + Wd / 2 - (int)(t.size() * fpx * 0.3) - dot - pad : lx, dy = ly + (lh - dot) / 2;
      HBRUSH br = CreateSolidBrush(tc); HGDIOBJ obr = SelectObject(dc, br); HGDIOBJ opn = SelectObject(dc, GetStockObject(NULL_PEN)); Ellipse(dc, dx, dy, dx + dot + 1, dy + dot + 1); SelectObject(dc, opn); SelectObject(dc, obr); DeleteObject(br);
      panels.push_back({dx, dy, dx + dot, dy + dot}); if (C.pos != 1) { lx += dot + pad / 2; lw -= dot + pad / 2; } }
    vText(dc, t, lx, ly, lw, lh, fpx, FW_SEMIBOLD, WH, (C.pos == 1 ? DT_CENTER : DT_LEFT) | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, face);
    const int sp = std::max(3, fpx / 3); glyphs.push_back({lx - sp, ly - sp, lx + lw + sp, ly + lh + sp}); }
}
// Deckkraft der Schrift-Flächen: Schrift selbst (weiß, vormultipliziert) + weicher Schatten darunter (schwarz)
static void mv2Alpha(uint8_t* p, int W, int H, const std::vector<RECT>& glyphs, int strong) {
  for (const RECT& g0 : glyphs) { RECT g = {std::max(0L, g0.left), std::max(0L, g0.top), std::min((LONG)W, g0.right), std::min((LONG)H, g0.bottom)}; const int gw = g.right - g.left, gh = g.bottom - g.top; if (gw <= 2 || gh <= 2) continue;
    std::vector<float> M((size_t)gw * gh), S((size_t)gw * gh), T((size_t)gw * gh);
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) { const uint8_t* q = p + ((size_t)(g.top + y) * W + g.left + x) * 4; M[(size_t)y * gw + x] = std::max(q[0], std::max(q[1], q[2])) / 255.f; }
    const int r = strong ? 3 : 2, oy = strong ? 2 : 1;   // Weichzeichnen (Kasten, zweimal) und leicht nach unten versetzen
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) { float a = 0; int n = 0; for (int d = -r; d <= r; d++) { int xx = x + d; if (xx < 0 || xx >= gw) continue; a += M[(size_t)y * gw + xx]; n++; } T[(size_t)y * gw + x] = a / n; }
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) { float a = 0; int n = 0; for (int d = -r; d <= r; d++) { int yy = y + d - oy; if (yy < 0 || yy >= gh) continue; a += T[(size_t)yy * gw + x]; n++; } S[(size_t)y * gw + x] = n ? a / n : 0; }
    const float k = strong ? 1.6f : 1.1f;
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) { uint8_t* q = p + ((size_t)(g.top + y) * W + g.left + x) * 4; if (q[3] == 255 && M[(size_t)y * gw + x] == 0) continue;   // Tally-Punkt o. Ä. bleibt deckend
      const float m = M[(size_t)y * gw + x], a = std::max(m, std::min(1.f, S[(size_t)y * gw + x] * k * 0.9f)); q[3] = (uint8_t)std::lround(a * 255); } } }
