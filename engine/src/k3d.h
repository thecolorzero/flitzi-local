// ===== 3D-Kulisse in der Maschine: Text und Logos als echtes 3D, direkt auf der Grafikkarte gerechnet =====
// Die Szene (Formen, Materialien, Texturen, Licht, Kamerafahrt) kommt fertig aus dem 3D-Werkzeug der Oberfläche als Datei (FZK3).
// Die Maschine rechnet daraus jedes Bild selbst: physikalische Materialien (GGX, Metall, Klarlack, Texturen mit Relief),
// Studio-Umgebung als Spiegelung, weiche Schatten, 4-fache Kantenglättung, Tonwerte wie im Werkzeug (Neutral).
//
// Quellen-Nummern: Kulisse k = SRC_K30 + k (k = 0 … K3_N-1). Sie gehen überall, wo Quellen gehen (Program, Preview, Übergang,
// Bild-im-Bild, Ebenen). „Als Video rechnen“ läuft in einem eigenen Faden mit eigener Befehlsliste – das Live-Bild bleibt im Takt.
//
// Eingebunden in engine.cpp (eine Übersetzungseinheit), nutzt dessen Grafik-Helfer.
#pragma once

static const int SRC_K30 = 6000, K3_N = 4, K3_TEX = 12, K3_LMAX = 8, K3_SHD = 2048, K3_MS = 4;
static const int SRV_K30 = 320, K3_SB = 64, SRV_K3OFF = SRV_K30 + K3_N * K3_SB, K3_RV = 10;   // je Kulisse 64 Plätze (2 × 15 Tabelle, Ausgang, 13 Paare für Nachbearbeitung), danach 48 für „Als Video rechnen“; 10 Render-Ziele je Kulisse
static const int K3_CB = 1024;   // Bytes je Konstanten-Satz

static const char* K3HLSL = R"(
cbuffer F : register(b0) { float4x4 VP; float4x4 M; float4x4 NM; float4x4 SVP; float4 camPos; float4 envP; float4 shP; float4 bgC; float4 SH[9]; float4 LI[32]; float4 wallP; float4 bg2C; float4 vpS; };
cbuffer Mt : register(b1) { float4 mA; float4 mB; float4 mC; float4 mD; float4 mE; float4 mF; float4 mG; };
Texture2D TX[12] : register(t0);
Texture2D ENV : register(t12);
Texture2D<float> SHD : register(t13);
Texture2D<float4> HDR : register(t14);   // aufgelöstes HDR-Bild (Kantenglättung schon gemittelt)
SamplerState S0 : register(s0); SamplerState S1 : register(s1); SamplerComparisonState S2 : register(s2); SamplerState S3 : register(s3);
Texture2D SRC : register(t15); Texture2D SRC2 : register(t16);
struct PO { float4 c : SV_Target0; float z : SV_Target1; };
static const float PI = 3.14159265;
struct VI { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float3 c : COLOR0; };
struct VO { float4 pos : SV_Position; float3 wp : TEXCOORD0; float3 wn : TEXCOORD1; float2 uv : TEXCOORD2; float3 c : TEXCOORD3; };
VO vs_k3(VI i) { VO o; float4 w = mul(M, float4(i.p, 1)); o.wp = w.xyz; o.wn = mul((float3x3)NM, i.n); o.uv = i.uv * mD.xy + mD.zw; o.c = i.c; o.pos = mul(VP, w); return o; }
float4 vs_shd(VI i) : SV_Position { return mul(SVP, mul(M, float4(i.p, 1))); }
// Schatten-Wand: unsichtbare Fläche hinter dem Logo, nur der Schatten bleibt (wie ShadowMaterial)
struct WO { float4 pos : SV_Position; float3 wp : TEXCOORD0; };
WO vs_wall(uint id : SV_VertexID) { float2 q = float2(id & 1, id >> 1) * 2 - 1; WO o; o.wp = wallP.xyz + float3(q.x * 20, q.y * 20, 0); o.pos = mul(VP, float4(o.wp, 1)); return o; }
float4 vs_full(uint id : SV_VertexID) : SV_Position { float2 q = float2((id << 1) & 2, id & 2); return float4(q * float2(2, -2) + float2(-1, 1), 0, 1); }

float3 envDir(float3 d) { float c = cos(envP.y), s = sin(envP.y); return float3(c * d.x + s * d.z, d.y, -s * d.x + c * d.z); }
float3 envAt(float3 d, float lod) { d = envDir(d); float2 uv = float2(atan2(d.z, d.x) / (2 * PI) + 0.5, asin(clamp(d.y, -1, 1)) / PI + 0.5); return ENV.SampleLevel(S1, uv, lod).rgb; }
float3 shAt(float3 n) { n = envDir(n); float x = n.x, y = n.y, z = n.z;
  float3 r = SH[0].rgb * 0.282095 + SH[1].rgb * 0.488603 * y + SH[2].rgb * 0.488603 * z + SH[3].rgb * 0.488603 * x + SH[4].rgb * 1.092548 * x * y + SH[5].rgb * 1.092548 * y * z
    + SH[6].rgb * 0.315392 * (3 * z * z - 1) + SH[7].rgb * 1.092548 * x * z + SH[8].rgb * 0.546274 * (x * x - y * y); return max(r, 0); }
float lodOf(float al) { return clamp(log2(max(al, 1e-4) * 244.0), 0, envP.z); }
float D_GGX(float a, float NoH) { float a2 = a * a; float d = NoH * NoH * (a2 - 1) + 1; return a2 / (PI * d * d); }
float V_Smith(float a, float NoV, float NoL) { float a2 = a * a; float gv = NoL * sqrt(NoV * NoV * (1 - a2) + a2), gl = NoV * sqrt(NoL * NoL * (1 - a2) + a2); return 0.5 / max(gv + gl, 1e-5); }
float3 F_Sch(float3 f0, float VoH) { return f0 + (1 - f0) * pow(saturate(1 - VoH), 5); }
float2 DFG(float NoV, float r) { const float4 c0 = float4(-1, -0.0275, -0.572, 0.022), c1 = float4(1, 0.0425, 1.04, -0.04); float4 q = r * c0 + c1; float a = min(q.x * q.x, exp2(-9.28 * NoV)) * q.x + q.y; return float2(-1.04, 1.04) * a + q.zw; }
float3 perturb(float3 N, float3 p, float2 uv, float3 tn) { float3 dp1 = ddx(p), dp2 = ddy(p); float2 du1 = ddx(uv), du2 = ddy(uv); float3 a = cross(dp2, N), b = cross(N, dp1);
  float3 T = a * du1.x + b * du2.x, B = a * du1.y + b * du2.y; float s = rsqrt(max(1e-12, max(dot(T, T), dot(B, B)))); return normalize(T * s * tn.x + B * s * tn.y + N * tn.z); }
static const float2 PD[12] = { float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621), float2(0.962, -0.195), float2(0.473, -0.480),
  float2(0.519, 0.767), float2(0.185, -0.893), float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598) };
float shadowAt(float3 wp) { if (envP.w < 0.5) return 1; float4 s = mul(SVP, float4(wp, 1)); s.xyz /= s.w; float2 uv = float2(s.x * 0.5 + 0.5, 0.5 - s.y * 0.5);
  if (uv.x < 0 || uv.x > 1 || uv.y < 0 || uv.y > 1 || s.z > 1 || s.z < 0) return 1; float r = shP.y * shP.x, z = s.z - shP.z, k = 0;
  [unroll] for (int i = 0; i < 12; i++) k += SHD.SampleCmpLevelZero(S2, uv + PD[i] * r, z); return k / 12; }
float3 tex3(float idx, float2 uv, float3 d) { int i = (int)idx; return i >= 0 ? TX[i].Sample(S0, uv).rgb : d; }

float4 shade(VO i, bool ff) {
  float3 N = normalize(i.wn); if (!ff) N = -N; float2 uv = i.uv;
  float3 base = mA.rgb; if (mE.x >= 0) base *= TX[(int)mE.x].Sample(S0, uv).rgb; if (mF.y > 0.5) base *= i.c;
  float rough = mA.w, metal = mB.x; if (mE.z >= 0) rough *= TX[(int)mE.z].Sample(S0, uv).g; if (mE.w >= 0) metal *= TX[(int)mE.w].Sample(S0, uv).b;
  if (mE.y >= 0) { float3 nt = TX[(int)mE.y].Sample(S0, uv).xyz * 2 - 1; nt.xy *= mF.x; N = perturb(N, i.wp, uv, normalize(nt)); }
  rough = clamp(rough, 0.03, 1); float al = rough * rough;
  float3 V = normalize(camPos.xyz - i.wp); float NoV = clamp(dot(N, V), 1e-4, 1);
  float3 dif = base * (1 - metal), f0 = lerp(float3(0.04, 0.04, 0.04), base, metal);
  float cc = mB.z, ca = max(mB.w, 0.03); ca *= ca; float Fcv = 0.04 + 0.96 * pow(saturate(1 - NoV), 5);
  float3 col = 0; float sh = shadowAt(i.wp); int nl = (int)shP.w;
  for (int k = 0; k < nl; k++) { float4 a = LI[k * 4], b = LI[k * 4 + 1], c = LI[k * 4 + 2], e = LI[k * 4 + 3]; int ty = (int)a.x; if (ty <= 0) continue;
    float3 L; float3 rad = c.rgb; float d = 1;
    if (ty == 3) { L = -b.xyz; } else { float3 Lv = a.yzw - i.wp; d = length(Lv); L = Lv / max(d, 1e-4); rad /= max(d * d, 1e-4);
      if (ty == 1) rad *= smoothstep(b.w, c.w, dot(-L, b.xyz)); else if (ty == 2) rad *= saturate(dot(-L, b.xyz)); else if (ty == 4) { float q = saturate(1 - pow(saturate(d / max(e.z, 1e-3)), 4)); rad *= q * q; } }
    if (e.y > 0.5) rad *= sh;
    float NoL = saturate(dot(N, L)); if (NoL <= 0) continue; float3 H = normalize(L + V); float NoH = saturate(dot(N, H)), VoH = saturate(dot(V, H));
    float aL = saturate(al + e.x / (2 * max(d, 1e-3))), nrm = (al * al) / max(aL * aL, 1e-6);   // Flächenlicht: Glanzpunkt so groß wie die Softbox
    float3 spec = D_GGX(aL, NoH) * nrm * V_Smith(aL, NoV, NoL) * F_Sch(f0, VoH);
    float3 lc = (dif / PI + spec) * rad * NoL;
    if (cc > 0) { float aC = saturate(ca + e.x / (2 * max(d, 1e-3))), nC = (ca * ca) / max(aC * aC, 1e-6); float Fc = 0.04 + 0.96 * pow(saturate(1 - VoH), 5);
      lc = lc * (1 - cc * Fc) + cc * D_GGX(aC, NoH) * nC * V_Smith(aC, NoV, NoL) * Fc * rad * NoL; }
    col += lc; }
  float3 R = reflect(-V, N); float2 dfg = DFG(NoV, rough); float ei = envP.x * mB.y;
  float3 ibl = (dif * shAt(N) + envAt(R, lodOf(al)) * (f0 * dfg.x + dfg.y)) * ei;
  if (cc > 0) ibl = ibl * (1 - cc * Fcv) + cc * envAt(R, lodOf(ca)) * Fcv * ei;
  col += ibl;
  float3 em = mC.rgb * mC.w; if (mG.x >= 0) em *= TX[(int)mG.x].Sample(S0, uv).rgb; col += em;
  return float4(col, 1); }
PO ps_k3(VO i, bool ff : SV_IsFrontFace) { PO o; o.c = shade(i, ff); o.z = length(camPos.xyz - i.wp); return o; }   // Farbe + Abstand (für Tiefenschärfe)
PO ps_wall(WO i) { PO o; float s = shadowAt(i.wp); o.c = float4(0, 0, 0, wallP.w * (1 - s)); o.z = 0; return o; }   // vormultipliziert: nur Abdunkeln

float3 neutral(float3 c) { const float sc = 0.76, ds = 0.15; float x = min(c.r, min(c.g, c.b)); float off = lerp(0.04, x - 6.25 * x * x, step(x, 0.08)); c = c - off;   // Khronos PBR Neutral (wie im Werkzeug)
  float pk = max(max(c.r, max(c.g, c.b)), 1e-6); float d = 1 - sc; float np = 1 - d * d / (pk + d - sc); float3 cm = c * (np / pk); float g = 1 - 1 / (ds * (pk - np) + 1); float3 hi = lerp(cm, float3(np, np, np), g);
  return lerp(hi, c, step(pk, sc)); }
float3 toS(float3 c) { c = saturate(c); float3 lo = c * 12.92, hi = 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055; return lerp(hi, lo, step(c, 0.0031308)); }
float4 ps_tm(float4 p : SV_Position) : SV_Target {   // Tonwerte (Neutral) + Leuchten, über den Hintergrund
  float4 h = SRC.Load(int3((int)p.x, (int)p.y, 0)); float3 bl = float3(0, 0, 0); if (mA.x > 0) bl = SRC2.SampleLevel(S3, p.xy / max(vpS.xy, 1), 0).rgb * mA.x;
  float3 Pm = h.rgb * camPos.w + bl; float A = saturate(h.a + dot(bl, float3(0.2126, 0.7152, 0.0722))); float3 C = toS(neutral(max(Pm / max(A, 1e-5), 0)));
  float2 u = p.xy / max(vpS.xy, 1); float3 bc = lerp(bgC.rgb, lerp(bgC.rgb, bg2C.rgb, saturate(u.x * 0.35 + u.y * 0.65)), step(0.5, bg2C.w));
  float oa = A + bgC.a * (1 - A); float3 o = (C * A + bc * bgC.a * (1 - A)) / max(oa, 1e-5); return float4(o, oa); }
float coc(float d) { return saturate(abs(d - mA.z) / max(mA.z, 1e-3) * mA.w) * mB.x; }
float4 ps_dof(float4 p : SV_Position) : SV_Target {   // Tiefenschärfe wie ein Objektiv: Unschärfe wächst mit dem Abstand zur Schärfe-Ebene
  float2 ts = mA.xy, uv = p.xy * ts; float r0 = coc(SRC2.SampleLevel(S3, uv, 0).r); float4 acc = SRC.SampleLevel(S3, uv, 0); float ws = 1;
  [unroll] for (int k = 0; k < 12; k++) { float2 q = uv + PD[k] * r0 * ts; float rk = coc(SRC2.SampleLevel(S3, q, 0).r); float w = saturate(rk / max(r0, 0.5)) * step(0.5, r0); acc += SRC.SampleLevel(S3, q, 0) * w; ws += w; }
  return acc / ws; }
float4 ps_bpre(float4 p : SV_Position) : SV_Target {   // Leuchten: nur helle Stellen (weiche Schwelle)
  float2 uv = p.xy * mA.zw, ts = mA.xy; float4 c = (SRC.SampleLevel(S3, uv + float2(-1, -1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(1, -1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(-1, 1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(1, 1) * ts, 0)) * 0.25;
  float3 col = max(c.rgb, 0) * camPos.w; float br = max(col.r, max(col.g, col.b)); float thr = mB.x, knee = thr * 0.5 + 1e-4; float sft = clamp(br - thr + knee, 0, 2 * knee); sft = sft * sft / (4 * knee);
  return float4(col * (max(sft, br - thr) / max(br, 1e-4)), 0); }
float4 ps_bdown(float4 p : SV_Position) : SV_Target { float2 uv = p.xy * mA.zw, ts = mA.xy;
  float4 c = SRC.SampleLevel(S3, uv, 0) * 0.5 + (SRC.SampleLevel(S3, uv + float2(-1, -1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(1, -1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(-1, 1) * ts, 0) + SRC.SampleLevel(S3, uv + float2(1, 1) * ts, 0)) * 0.125; return c; }
float4 ps_bup(float4 p : SV_Position) : SV_Target { float2 uv = p.xy * mA.zw, ts = mA.xy * mB.y; float4 c = SRC.SampleLevel(S3, uv, 0) * 4;
  c += (SRC.SampleLevel(S3, uv + float2(-ts.x, 0), 0) + SRC.SampleLevel(S3, uv + float2(ts.x, 0), 0) + SRC.SampleLevel(S3, uv + float2(0, -ts.y), 0) + SRC.SampleLevel(S3, uv + float2(0, ts.y), 0)) * 2;
  c += SRC.SampleLevel(S3, uv - ts, 0) + SRC.SampleLevel(S3, uv + ts, 0) + SRC.SampleLevel(S3, uv + float2(-ts.x, ts.y), 0) + SRC.SampleLevel(S3, uv + float2(ts.x, -ts.y), 0); return c / 16; }
)";

// ---------- kleine Mathe (Spalten-Matrizen wie three.js) ----------
struct M4 { float m[16]; };
static M4 m4Id() { M4 r = {}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
static M4 m4Mul(const M4& a, const M4& b) { M4 r; for (int c = 0; c < 4; c++) for (int rr = 0; rr < 4; rr++) { float s = 0; for (int k = 0; k < 4; k++) s += a.m[k * 4 + rr] * b.m[c * 4 + k]; r.m[c * 4 + rr] = s; } return r; }
static M4 m4RigidInv(const M4& a) {   // Kamera: Drehung + Verschiebung (Maßstab 1)
  M4 r = m4Id(); for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) r.m[j * 4 + i] = a.m[i * 4 + j];
  for (int i = 0; i < 3; i++) r.m[12 + i] = -(r.m[i] * a.m[12] + r.m[4 + i] * a.m[13] + r.m[8 + i] * a.m[14]); return r; }
static M4 m4Normal(const M4& a) {   // inverse Transponierte des 3×3-Teils
  const float* m = a.m; float a00 = m[0], a01 = m[4], a02 = m[8], a10 = m[1], a11 = m[5], a12 = m[9], a20 = m[2], a21 = m[6], a22 = m[10];
  float c00 = a11 * a22 - a12 * a21, c01 = a12 * a20 - a10 * a22, c02 = a10 * a21 - a11 * a20; float det = a00 * c00 + a01 * c01 + a02 * c02; float id = fabsf(det) > 1e-12f ? 1 / det : 0;
  float c10 = a02 * a21 - a01 * a22, c11 = a00 * a22 - a02 * a20, c12 = a01 * a20 - a00 * a21, c20 = a01 * a12 - a02 * a11, c21 = a02 * a10 - a00 * a12, c22 = a00 * a11 - a01 * a10;
  M4 r = m4Id(); // (A^-1)^T = Kofaktoren / det
  r.m[0] = c00 * id; r.m[4] = c01 * id; r.m[8] = c02 * id; r.m[1] = c10 * id; r.m[5] = c11 * id; r.m[9] = c12 * id; r.m[2] = c20 * id; r.m[6] = c21 * id; r.m[10] = c22 * id; return r; }
static M4 m4PerspRevInf(float fovY, float asp, float n) {   // umgekehrte Tiefe, unendlich weit: genaue Tiefe auch bei großen Abständen
  float f = 1 / tanf(fovY / 2); M4 r = {}; r.m[0] = f / asp; r.m[5] = f; r.m[11] = -1; r.m[14] = n; return r; }
static M4 m4Persp(float fovY, float asp, float n, float fa) { float f = 1 / tanf(fovY / 2); M4 r = {}; r.m[0] = f / asp; r.m[5] = f; r.m[10] = fa / (n - fa); r.m[11] = -1; r.m[14] = n * fa / (n - fa); return r; }
static M4 m4Ortho(float hw, float n, float fa) { M4 r = m4Id(); r.m[0] = 1 / hw; r.m[5] = 1 / hw; r.m[10] = 1 / (n - fa); r.m[14] = n / (n - fa); return r; }
static M4 m4LookAt(const float* e, const float* t) {   // Ansicht von e auf t
  float f[3] = {t[0] - e[0], t[1] - e[1], t[2] - e[2]}; float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]); if (l < 1e-6f) l = 1; for (float& v : f) v /= l;
  float up[3] = {0, 1, 0}; if (fabsf(f[1]) > 0.99f) { up[1] = 0; up[2] = 1; }
  float s[3] = {f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]}; l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]); for (float& v : s) v /= l;
  float u[3] = {s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0]};
  M4 r = m4Id(); r.m[0] = s[0]; r.m[4] = s[1]; r.m[8] = s[2]; r.m[1] = u[0]; r.m[5] = u[1]; r.m[9] = u[2]; r.m[2] = -f[0]; r.m[6] = -f[1]; r.m[10] = -f[2];
  r.m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]); r.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]); r.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2]; return r; }
static uint16_t k3Half(float f) { uint32_t x; memcpy(&x, &f, 4); uint32_t s = (x >> 16) & 0x8000; int e = (int)((x >> 23) & 0xff) - 127 + 15; uint32_t m = x & 0x7fffff;
  if (e <= 0) return (uint16_t)s; if (e >= 31) return (uint16_t)(s | 0x7c00); return (uint16_t)(s | (e << 10) | ((m + 0x1000) >> 13)); }

// ---------- Szene (unveränderlich nach dem Laden) ----------
struct K3Part { ID3D12Resource *vb = nullptr, *ib = nullptr; UINT nV = 0, nI = 0; float p0[3] = {0, 0, 0}; struct G { UINT start, count, mat; }; std::vector<G> groups; };
struct K3Img { ID3D12Resource* r = nullptr; bool srgb = false; int mips = 1; };
struct K3Data {
  float bloomI = 0, bloomT = 1, dofA = 0, dofF = 1; int nLight = 0, nSamp = 0, sf = 0; float fps = 50, dur = 0; int loop = 1; float bg[4] = {0, 0, 0, 0}; float envRot = 0; float bg2[4] = {0, 0, 0, 0};
  std::vector<std::array<float, 28>> mats; std::vector<K3Part> parts; std::vector<K3Img> tex; ID3D12Resource* env = nullptr; int envMips = 1; float sh[9][4] = {};
  std::vector<float> samp; std::string name;
  ~K3Data() { for (auto& p : parts) { rel(p.vb); rel(p.ib); } for (auto& t : tex) rel(t.r); rel(env); }
};
// Zeichenziele (je Kulisse eins, eins für „Als Video rechnen“)
struct K3Rt { int pair = 0; ID3D12Resource *zr = nullptr, *zres = nullptr, *dof = nullptr, *bl[5] = {}; D3D12_RESOURCE_STATES zrSt = D3D12_RESOURCE_STATE_RENDER_TARGET, zresSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, dofSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, blSt[5] = {}; int bw[5] = {}, bh[5] = {};
  int w = 0, h = 0; ID3D12Resource *res = nullptr; D3D12_RESOURCE_STATES resSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; ID3D12Resource *hdr = nullptr, *dep = nullptr, *shd = nullptr, *cb = nullptr; uint8_t* cbp = nullptr; Tex out; int slot = 0;
  D3D12_RESOURCE_STATES hdrSt = D3D12_RESOURCE_STATE_RENDER_TARGET, shdSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; int blk[2] = {0, 0}; int cur = 0; int cbN = 0; };
struct K3Scene { std::shared_ptr<K3Data> D, pend; K3Rt rt; int64_t swapT = -100; double ph = 0; int state = 0; bool autoPlay = true, wasOn = false, loopOv = false; int loop = -1; std::string err, file; std::atomic<int> loading{0}; uint64_t drawn = 0; bool dirty = true; };
static K3Scene gK3[K3_N];
static ID3D12PipelineState *k3PsoDof = nullptr, *k3PsoBPre = nullptr, *k3PsoBDown = nullptr, *k3PsoBUp = nullptr;
static ID3D12RootSignature* k3Root = nullptr; static ID3D12PipelineState *k3Pso = nullptr, *k3PsoWall = nullptr, *k3PsoShd = nullptr, *k3PsoTm = nullptr;
static ID3D12DescriptorHeap *k3Rtv = nullptr, *k3Dsv = nullptr; static UINT k3RtvInc = 0, k3DsvInc = 0; static std::string k3Err; static int k3Ok = -1;
static std::mutex gK3GcM; static std::vector<std::pair<int64_t, std::function<void()>>> gK3Gc; static int64_t gK3Tick = 0;
static void k3Bar(ID3D12GraphicsCommandList* c, ID3D12Resource* r, D3D12_RESOURCE_STATES& cur, D3D12_RESOURCE_STATES to) {   // wie barrier(), aber auf der angegebenen Befehlsliste (Rechnen-Faden!)
  if (cur == to) return; D3D12_RESOURCE_BARRIER b = {}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; b.Transition.StateBefore = cur; b.Transition.StateAfter = to; c->ResourceBarrier(1, &b); cur = to; }
static void k3Later(std::function<void()> f) { std::lock_guard<std::mutex> l(gK3GcM); gK3Gc.push_back({gK3Tick + FRAMES + 3, std::move(f)}); }   // freigeben, wenn die GPU sicher fertig ist

static bool k3Init() {   // Pipeline einmal bauen (beim ersten Laden)
  if (k3Ok >= 0) return k3Ok == 1; k3Ok = 0;
  auto cmp = [&](const char* e, const char* p, ID3DBlob** o) { ID3DBlob* er = nullptr; HRESULT hr = compileCached(K3HLSL, strlen(K3HLSL), "k3", e, p, o, &er);
    if (FAILED(hr)) { k3Err = std::string("3D-Shader: ") + (er ? (const char*)er->GetBufferPointer() : "?"); logf("%s", k3Err.c_str()); rel(er); return false; } rel(er); return true; };
  D3D12_DESCRIPTOR_RANGE rg = {}; rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 15;
  D3D12_DESCRIPTOR_RANGE rg2 = {}; rg2.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg2.NumDescriptors = 2; rg2.BaseShaderRegister = 15;
  D3D12_ROOT_PARAMETER rp[4] = {}; rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; rp[0].Descriptor.ShaderRegister = 0; rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; rp[1].Constants.ShaderRegister = 1; rp[1].Constants.Num32BitValues = 28; rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[2].DescriptorTable.NumDescriptorRanges = 1; rp[2].DescriptorTable.pDescriptorRanges = &rg; rp[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; rp[3].DescriptorTable.NumDescriptorRanges = 1; rp[3].DescriptorTable.pDescriptorRanges = &rg2; rp[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  D3D12_STATIC_SAMPLER_DESC ss[4] = {};
  ss[0].Filter = D3D12_FILTER_ANISOTROPIC; ss[0].MaxAnisotropy = 8; ss[0].AddressU = ss[0].AddressV = ss[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP; ss[0].MaxLOD = D3D12_FLOAT32_MAX; ss[0].ShaderRegister = 0;
  ss[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; ss[1].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP; ss[1].AddressV = ss[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; ss[1].MaxLOD = D3D12_FLOAT32_MAX; ss[1].ShaderRegister = 1;
  ss[2].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT; ss[2].AddressU = ss[2].AddressV = ss[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER; ss[2].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
  ss[2].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL; ss[2].MaxLOD = D3D12_FLOAT32_MAX; ss[2].ShaderRegister = 2;
  ss[3].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; ss[3].AddressU = ss[3].AddressV = ss[3].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP; ss[3].MaxLOD = D3D12_FLOAT32_MAX; ss[3].ShaderRegister = 3;
  for (auto& s : ss) { s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL; if (!s.ComparisonFunc) s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER; }
  D3D12_ROOT_SIGNATURE_DESC rs = {}; rs.NumParameters = 4; rs.pParameters = rp; rs.NumStaticSamplers = 4; rs.pStaticSamplers = ss; rs.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
  ID3DBlob *sig = nullptr, *se = nullptr; if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &se))) { k3Err = "3D: Wurzel-Signatur"; rel(se); return false; }
  dev->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), __uuidof(ID3D12RootSignature), (void**)&k3Root); rel(sig); rel(se); if (!k3Root) { k3Err = "3D: Wurzel-Signatur"; return false; }
  ID3DBlob *vs = nullptr, *ps = nullptr, *vw = nullptr, *pw = nullptr, *vsh = nullptr, *vf = nullptr, *pt = nullptr, *pd = nullptr, *pp = nullptr, *pn = nullptr, *pu = nullptr;
  bool ok = cmp("vs_k3", "vs_5_1", &vs) && cmp("ps_k3", "ps_5_1", &ps) && cmp("vs_wall", "vs_5_1", &vw) && cmp("ps_wall", "ps_5_1", &pw) && cmp("vs_shd", "vs_5_1", &vsh) && cmp("vs_full", "vs_5_1", &vf) && cmp("ps_tm", "ps_5_1", &pt) && cmp("ps_dof", "ps_5_1", &pd) && cmp("ps_bpre", "ps_5_1", &pp) && cmp("ps_bdown", "ps_5_1", &pn) && cmp("ps_bup", "ps_5_1", &pu);
  if (ok) {
    D3D12_INPUT_ELEMENT_DESC il[4] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}, {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
      {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}, {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    auto base = [&]() { D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {}; d.pRootSignature = k3Root; d.SampleMask = 0xffffffff; d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.FrontCounterClockwise = TRUE; d.RasterizerState.DepthClipEnable = TRUE; d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE; d.SampleDesc.Count = 1;
      for (auto& b : d.BlendState.RenderTarget) { b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL; b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD; b.LogicOp = D3D12_LOGIC_OP_NOOP; }   // gültige Werte auch ohne Mischen (WARP gibt sonst auf)
      auto& ds = d.DepthStencilState; ds.DepthFunc = D3D12_COMPARISON_FUNC_LESS; ds.StencilReadMask = ds.StencilWriteMask = 0xff; for (auto* f : {&ds.FrontFace, &ds.BackFace}) { f->StencilFailOp = f->StencilDepthFailOp = f->StencilPassOp = D3D12_STENCIL_OP_KEEP; f->StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS; }
      d.RasterizerState.DepthBiasClamp = 0; d.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF; return d; };
    { auto d = base(); d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}; d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()}; d.InputLayout = {il, 4}; d.NumRenderTargets = 2; d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R16_FLOAT;
      d.DSVFormat = DXGI_FORMAT_D32_FLOAT; d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL; d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
      d.SampleDesc.Count = K3_MS; d.RasterizerState.MultisampleEnable = TRUE; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3Pso); }
    { auto d = base(); d.VS = {vw->GetBufferPointer(), vw->GetBufferSize()}; d.PS = {pw->GetBufferPointer(), pw->GetBufferSize()}; d.NumRenderTargets = 2; d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R16_FLOAT; d.BlendState.IndependentBlendEnable = TRUE; d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0; d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.DSVFormat = DXGI_FORMAT_D32_FLOAT; d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO; d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
      auto& b = d.BlendState.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOp = D3D12_BLEND_OP_ADD; b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      d.SampleDesc.Count = K3_MS; d.RasterizerState.MultisampleEnable = TRUE; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoWall); }
    { auto d = base(); d.VS = {vsh->GetBufferPointer(), vsh->GetBufferSize()}; d.InputLayout = {il, 4}; d.NumRenderTargets = 0; d.DSVFormat = DXGI_FORMAT_D32_FLOAT; d.DepthStencilState.DepthEnable = TRUE;
      d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL; d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL; d.RasterizerState.DepthBias = 600; d.RasterizerState.SlopeScaledDepthBias = 2.0f;
      dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoShd); }
    { auto d = base(); d.VS = {vf->GetBufferPointer(), vf->GetBufferSize()}; d.PS = {pt->GetBufferPointer(), pt->GetBufferSize()}; d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoTm);
      d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
      d.PS = {pd->GetBufferPointer(), pd->GetBufferSize()}; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoDof);
      d.PS = {pp->GetBufferPointer(), pp->GetBufferSize()}; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoBPre);
      d.PS = {pn->GetBufferPointer(), pn->GetBufferSize()}; dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoBDown);
      d.PS = {pu->GetBufferPointer(), pu->GetBufferSize()}; { auto& b = d.BlendState.RenderTarget[0]; b.BlendEnable = TRUE; b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE; }   // aufaddieren
      dev->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void**)&k3PsoBUp); }
  }
  rel(vs); rel(ps); rel(vw); rel(pw); rel(vsh); rel(vf); rel(pt); rel(pd); rel(pp); rel(pn); rel(pu);
  if (!ok) return false; if (!k3Pso || !k3PsoWall || !k3PsoShd || !k3PsoTm || !k3PsoDof || !k3PsoBPre || !k3PsoBDown || !k3PsoBUp) { k3Err = "3D: Pipeline ließ sich nicht bauen"; logf("%s", k3Err.c_str()); return false; }
  D3D12_DESCRIPTOR_HEAP_DESC hd = {}; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = (K3_N + 1) * K3_RV; dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&k3Rtv); hd.NumDescriptors = (K3_N + 1) * 2;
  hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; dev->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void**)&k3Dsv);
  k3RtvInc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV); k3DsvInc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
  for (int k = 0; k < K3_N; k++) { gK3[k].rt.slot = k; gK3[k].rt.blk[0] = SRV_K30 + k * K3_SB; gK3[k].rt.blk[1] = SRV_K30 + k * K3_SB + 16; gK3[k].rt.out.srv = SRV_K30 + k * K3_SB + 31; gK3[k].rt.pair = SRV_K30 + k * K3_SB + 32; }
  logf("3D-Kulisse: Pipeline bereit"); k3Ok = 1; return true;
}
static D3D12_CPU_DESCRIPTOR_HANDLE k3RtvH(int i) { auto h = k3Rtv->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * k3RtvInc; return h; }
static D3D12_CPU_DESCRIPTOR_HANDLE k3DsvH(int i) { auto h = k3Dsv->GetCPUDescriptorHandleForHeapStart(); h.ptr += (SIZE_T)i * k3DsvInc; return h; }

static ID3D12Resource* k3Res(D3D12_RESOURCE_DESC d, D3D12_HEAP_TYPE ht, D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE* cv) {
  D3D12_HEAP_PROPERTIES hp = {}; hp.Type = ht; ID3D12Resource* r = nullptr; if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, st, cv, __uuidof(ID3D12Resource), (void**)&r))) return nullptr; return r; }
static D3D12_RESOURCE_DESC k3Tex2D(int w, int h, DXGI_FORMAT f, int ms, D3D12_RESOURCE_FLAGS fl, int mips = 1) {
  D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = (UINT16)mips; d.Format = f; d.SampleDesc.Count = ms; d.Flags = fl; return d; }
static D3D12_RESOURCE_DESC k3Buf(UINT64 n) { D3D12_RESOURCE_DESC d = {}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = n; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; return d; }

static void k3RtFree(K3Rt& R, bool now) {
  std::vector<ID3D12Resource*> X = {R.zr, R.zres, R.dof, R.bl[0], R.bl[1], R.bl[2], R.bl[3], R.bl[4]}; R.zr = R.zres = R.dof = nullptr; for (auto*& q : R.bl) q = nullptr;
  ID3D12Resource *a = R.hdr, *b = R.dep, *c = R.shd, *d = R.cb, *e = R.out.r, *g = R.res; R.hdr = R.dep = R.shd = R.cb = R.res = nullptr; R.out.r = nullptr; R.cbp = nullptr; R.w = R.h = 0;
  auto f = [=]() mutable { rel(a); rel(b); rel(c); rel(d); rel(e); rel(g); for (auto* q : X) if (q) q->Release(); }; if (now) f(); else k3Later(f); }
static void k3RtSrvs(K3Rt& R, int blk, K3Data* D) {   // Tabelle: 0–11 Texturen, 12 Umgebung, 13 Schatten, 14 HDR-Bild
  for (int i = 0; i < 15; i++) { D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    ID3D12Resource* r = nullptr;
    if (i < K3_TEX) { if (D && i < (int)D->tex.size()) { r = D->tex[i].r; sd.Format = D->tex[i].srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM; sd.Texture2D.MipLevels = D->tex[i].mips; } }
    else if (i == 12) { sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; if (D && D->env) { r = D->env; sd.Texture2D.MipLevels = D->envMips; } }
    else if (i == 13) { sd.Format = DXGI_FORMAT_R32_FLOAT; r = R.shd; }
    else { sd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; r = R.res; }
    dev->CreateShaderResourceView(r, &sd, srvCpu(blk + i)); } }
static bool k3RtMake(K3Rt& R, int w, int h, bool withOut) {
  R.w = w; R.h = h;
  D3D12_CLEAR_VALUE c0 = {}; c0.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
  R.hdr = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, K3_MS, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &c0); R.hdrSt = D3D12_RESOURCE_STATE_RENDER_TARGET;
  R.res = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr); R.resSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  D3D12_CLEAR_VALUE c1 = {}; c1.Format = DXGI_FORMAT_D32_FLOAT; c1.DepthStencil.Depth = 0;
  R.dep = k3Res(k3Tex2D(w, h, DXGI_FORMAT_D32_FLOAT, K3_MS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &c1);
  D3D12_CLEAR_VALUE c2 = {}; c2.Format = DXGI_FORMAT_D32_FLOAT; c2.DepthStencil.Depth = 1;
  R.shd = k3Res(k3Tex2D(K3_SHD, K3_SHD, DXGI_FORMAT_R32_TYPELESS, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &c2); R.shdSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  { D3D12_CLEAR_VALUE cz = {}; cz.Format = DXGI_FORMAT_R16_FLOAT; cz.Color[0] = 1e4f; R.zr = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R16_FLOAT, K3_MS, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cz); R.zrSt = D3D12_RESOURCE_STATE_RENDER_TARGET;
    R.zres = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R16_FLOAT, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr); R.zresSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_CLEAR_VALUE ch = {}; ch.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; R.dof = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &ch); R.dofSt = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    for (int i = 0; i < 5; i++) { R.bw[i] = std::max(1, w >> (i + 1)); R.bh[i] = std::max(1, h >> (i + 1)); R.bl[i] = k3Res(k3Tex2D(R.bw[i], R.bh[i], DXGI_FORMAT_R16G16B16A16_FLOAT, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &ch); R.blSt[i] = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; } }
  R.cbN = FRAMES + 1; R.cb = k3Res(k3Buf((UINT64)K3_CB * R.cbN), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr);
  if (withOut) { D3D12_CLEAR_VALUE c3 = {}; c3.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    R.out.r = k3Res(k3Tex2D(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &c3);
    R.out.w = w; R.out.h = h; R.out.st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; R.out.rtv = -1; }
  if (!R.zr || !R.zres || !R.dof || !R.bl[0] || !R.bl[1] || !R.bl[2] || !R.bl[3] || !R.bl[4] || !R.hdr || !R.res || !R.dep || !R.shd || !R.cb || (withOut && !R.out.r)) { k3RtFree(R, true); return false; }
  { D3D12_RANGE nr = {0, 0}; R.cb->Map(0, &nr, (void**)&R.cbp); }
  const int rv = R.slot * K3_RV; dev->CreateRenderTargetView(R.hdr, nullptr, k3RtvH(rv)); if (withOut) dev->CreateRenderTargetView(R.out.r, nullptr, k3RtvH(rv + 1));
  dev->CreateRenderTargetView(R.zr, nullptr, k3RtvH(rv + 2)); dev->CreateRenderTargetView(R.dof, nullptr, k3RtvH(rv + 3)); for (int i = 0; i < 5; i++) dev->CreateRenderTargetView(R.bl[i], nullptr, k3RtvH(rv + 4 + i));
  { auto sv = [&](int slot, ID3D12Resource* r, DXGI_FORMAT f) { D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1; sd.Format = f; dev->CreateShaderResourceView(r, &sd, srvCpu(slot)); };
    auto pr = [&](int n, ID3D12Resource* a, ID3D12Resource* b, bool bz) { sv(R.pair + 2 * n, a, DXGI_FORMAT_R16G16B16A16_FLOAT); sv(R.pair + 2 * n + 1, b, bz ? DXGI_FORMAT_R16_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT); };   // Paare für die Nachbearbeitung
    pr(0, R.res, R.zres, true); pr(1, R.res, nullptr, false); pr(2, R.dof, nullptr, false); for (int i = 1; i < 5; i++) pr(2 + i, R.bl[i - 1], nullptr, false); for (int i = 3; i >= 0; i--) pr(7 + (3 - i), R.bl[i + 1], nullptr, false);
    pr(11, R.res, R.bl[0], false); pr(12, R.dof, R.bl[0], false); }
  dev->CreateDepthStencilView(R.dep, nullptr, k3DsvH(R.slot * 2));
  { D3D12_DEPTH_STENCIL_VIEW_DESC dv = {}; dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D; dev->CreateDepthStencilView(R.shd, &dv, k3DsvH(R.slot * 2 + 1)); }
  if (withOut && R.out.srv >= 0) dev->CreateShaderResourceView(R.out.r, nullptr, srvCpu(R.out.srv));
  return true;
}

// ---------- Datei lesen und auf die Grafikkarte bringen (eigener Faden, eigene Befehlsliste) ----------
/* Hintergrund-Warteschlange (normale Priorität) für Laden und Rendern – die Sendung hat ihre eigene mit höchster Priorität */
static ID3D12CommandQueue* k3BgQueue() { static ID3D12CommandQueue* q = nullptr; static std::once_flag once; std::call_once(once, [] {
    D3D12_COMMAND_QUEUE_DESC d = {}; d.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; d.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL; if (FAILED(dev->CreateCommandQueue(&d, __uuidof(ID3D12CommandQueue), (void**)&q))) q = nullptr; });
  return q ? q : queue; }
struct K3Up { ID3D12CommandAllocator* al = nullptr; ID3D12GraphicsCommandList* l = nullptr; ID3D12Fence* f = nullptr; HANDLE ev = nullptr; UINT64 v = 0; std::vector<ID3D12Resource*> tmp;
  bool init() { if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&al))) return false;
    if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&l))) return false;
    dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&f); ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); return f && ev; }
  void run() { l->Close(); ID3D12CommandList* ls[] = {l}; ID3D12CommandQueue* q = k3BgQueue(); q->ExecuteCommandLists(1, ls); q->Signal(f, ++v); if (f->GetCompletedValue() < v) { f->SetEventOnCompletion(v, ev); WaitForSingleObject(ev, 30000); }
    for (auto* r : tmp) r->Release(); tmp.clear(); al->Reset(); l->Reset(al, nullptr); }
  ~K3Up() { if (l) l->Close(); for (auto* r : tmp) r->Release(); rel(l); rel(al); rel(f); if (ev) CloseHandle(ev); }
  ID3D12Resource* buffer(const void* p, size_t n, D3D12_RESOURCE_STATES fin) {
    ID3D12Resource* d = k3Res(k3Buf(n), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, nullptr), *u = k3Res(k3Buf(n), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr);
    if (!d || !u) { rel(d); rel(u); return nullptr; } void* m = nullptr; D3D12_RANGE nr = {0, 0}; u->Map(0, &nr, &m); memcpy(m, p, n); u->Unmap(0, nullptr); tmp.push_back(u);
    l->CopyBufferRegion(d, 0, u, 0, n); D3D12_RESOURCE_BARRIER b = {}; b.Transition.pResource = d; b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b.Transition.StateAfter = fin; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; l->ResourceBarrier(1, &b); return d; }
  // Textur mit allen Stufen (levels[i] = Daten von Stufe i, bpp Bytes je Bildpunkt)
  ID3D12Resource* texture(int w, int h, DXGI_FORMAT f, int bpp, const std::vector<std::vector<uint8_t>>& lv) {
    int n = (int)lv.size(); ID3D12Resource* d = k3Res(k3Tex2D(w, h, f, 1, D3D12_RESOURCE_FLAG_NONE, n), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, nullptr); if (!d) return nullptr;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(n); std::vector<UINT> rows(n); std::vector<UINT64> rs(n); UINT64 tot = 0; D3D12_RESOURCE_DESC dd = d->GetDesc(); dev->GetCopyableFootprints(&dd, 0, n, 0, fp.data(), rows.data(), rs.data(), &tot);
    ID3D12Resource* u = k3Res(k3Buf(tot), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr); if (!u) { rel(d); return nullptr; }
    uint8_t* m = nullptr; D3D12_RANGE nr = {0, 0}; u->Map(0, &nr, (void**)&m);
    for (int i = 0; i < n; i++) { int lw = std::max(1, w >> i); for (UINT y = 0; y < rows[i]; y++) memcpy(m + fp[i].Offset + (UINT64)y * fp[i].Footprint.RowPitch, lv[i].data() + (size_t)y * lw * bpp, (size_t)lw * bpp); }
    u->Unmap(0, nullptr); tmp.push_back(u);
    for (int i = 0; i < n; i++) { D3D12_TEXTURE_COPY_LOCATION s = {}, t = {}; s.pResource = u; s.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; s.PlacedFootprint = fp[i]; t.pResource = d; t.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; t.SubresourceIndex = i; l->CopyTextureRegion(&t, 0, 0, 0, &s, nullptr); }
    D3D12_RESOURCE_BARRIER b = {}; b.Transition.pResource = d; b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; l->ResourceBarrier(1, &b);
    return d; }
};
// Datei-Leser mit Grenzprüfung (Datei kommt aus der Oberfläche – trotzdem nie über das Ende lesen)
struct K3Rd { const uint8_t* p; size_t n, o = 0; bool bad = false;
  template <class T> T get() { T v{}; if (o + sizeof(T) > n) { bad = true; return v; } memcpy(&v, p + o, sizeof(T)); o += sizeof(T); return v; }
  const uint8_t* take(size_t k) { if (k > n - std::min(n, o) || o + k > n) { bad = true; return nullptr; } const uint8_t* r = p + o; o += k; return r; } };
static void k3MipsRgba8(int w, int h, std::vector<std::vector<uint8_t>>& lv) {   // Stufen für Texturen (Kasten-Filter, in Farbe linear genug für Relief/Glanz)
  while (w > 1 || h > 1) { int nw = std::max(1, w / 2), nh = std::max(1, h / 2); const auto& a = lv.back(); std::vector<uint8_t> b((size_t)nw * nh * 4);
    for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) for (int c = 0; c < 4; c++) { int s = 0, k = 0; for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) { int xx = std::min(w - 1, x * 2 + dx), yy = std::min(h - 1, y * 2 + dy); s += a[((size_t)yy * w + xx) * 4 + c]; k++; } b[((size_t)y * nw + x) * 4 + c] = (uint8_t)((s + k / 2) / k); }
    lv.push_back(std::move(b)); w = nw; h = nh; if (lv.size() > 13) break; } }
static std::string k3Load(const std::string& file, std::shared_ptr<K3Data>& out) {
  HANDLE fh = CreateFileW(wideOf(file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (fh == INVALID_HANDLE_VALUE) return "Datei nicht gefunden";
  LARGE_INTEGER sz; GetFileSizeEx(fh, &sz); if (sz.QuadPart < 64 || sz.QuadPart > (1LL << 31)) { CloseHandle(fh); return "Datei hat eine falsche Größe"; }
  std::vector<uint8_t> buf((size_t)sz.QuadPart); DWORD rd = 0; size_t off = 0; while (off < buf.size()) { DWORD want = (DWORD)std::min<size_t>(buf.size() - off, 1 << 26); if (!ReadFile(fh, buf.data() + off, want, &rd, nullptr) || !rd) break; off += rd; } CloseHandle(fh);
  if (off != buf.size()) return "Datei ließ sich nicht lesen";
  K3Rd R{buf.data(), buf.size()}; if (R.get<uint32_t>() != 0x334b5a46u) return "keine 3D-Kulisse (FZK3)"; uint32_t ver = R.get<uint32_t>(); if (ver != 1 && ver != 2) return "Version der Kulisse passt nicht – App aktualisieren";
  auto D = std::make_shared<K3Data>(); uint32_t nMat = R.get<uint32_t>(), nPart = R.get<uint32_t>(), nLight = R.get<uint32_t>(), nSamp = R.get<uint32_t>(), envW = R.get<uint32_t>(), envH = R.get<uint32_t>(), nTex = R.get<uint32_t>();
  D->fps = R.get<float>(); D->dur = R.get<float>(); D->loop = (int)R.get<float>(); for (float& v : D->bg) v = R.get<float>(); D->envRot = R.get<float>(); for (float& v : D->bg2) v = R.get<float>(); if (ver >= 2) { D->bloomI = R.get<float>(); D->bloomT = R.get<float>(); D->dofA = R.get<float>(); D->dofF = R.get<float>(); }
  if (R.bad || nMat > 256 || nPart > 256 || nLight > K3_LMAX || nSamp < 1 || nSamp > 200000 || nTex > K3_TEX || envW > 4096 || envH > 2048 || !(D->fps > 0 && D->fps <= 240)) return "Kulisse ist beschädigt (Kopf)";
  D->nLight = (int)nLight; D->nSamp = (int)nSamp; D->sf = 52 + 16 * (int)nLight;
  K3Up U; if (!U.init()) return "Grafikkarte: Hochladen ging nicht";
  for (uint32_t i = 0; i < nTex; i++) { uint32_t w = R.get<uint32_t>(), h = R.get<uint32_t>(), fl = R.get<uint32_t>(); if (R.bad || !w || !h || w > 8192 || h > 8192) return "Kulisse ist beschädigt (Textur)";
    const uint8_t* px = R.take((size_t)w * h * 4); if (!px) return "Kulisse ist beschädigt (Textur)";
    std::vector<std::vector<uint8_t>> lv(1); lv[0].assign(px, px + (size_t)w * h * 4); k3MipsRgba8((int)w, (int)h, lv);
    K3Img T; T.srgb = (fl & 1) != 0; T.mips = (int)lv.size(); T.r = U.texture((int)w, (int)h, T.srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM, 4, lv); if (!T.r) return "Grafikkarte: Textur zu groß";
    D->tex.push_back(T); U.run(); }
  for (uint32_t i = 0; i < nMat; i++) { std::array<float, 28> m; for (float& v : m) v = R.get<float>(); for (int k : {16, 17, 18, 19, 24}) if (m[k] >= (float)nTex) m[k] = -1; D->mats.push_back(m); }
  if (R.bad) return "Kulisse ist beschädigt (Material)";
  for (uint32_t i = 0; i < nPart; i++) { K3Part P; P.nV = R.get<uint32_t>(); P.nI = R.get<uint32_t>(); uint32_t nG = R.get<uint32_t>(); if (R.bad || P.nV > 20000000 || P.nI > 60000000 || nG > 64) return "Kulisse ist beschädigt (Form)";
    for (uint32_t g = 0; g < nG; g++) { K3Part::G G; G.start = R.get<uint32_t>(); G.count = R.get<uint32_t>(); G.mat = R.get<uint32_t>(); if (G.mat >= nMat || (uint64_t)G.start + G.count > P.nI) return "Kulisse ist beschädigt (Gruppe)"; P.groups.push_back(G); }
    const uint8_t* vv = R.take((size_t)P.nV * 44); const uint8_t* ii = R.take((size_t)P.nI * 4); if (!vv || !ii) return "Kulisse ist beschädigt (Daten)";
    for (uint32_t k = 0; k < P.nI; k++) { uint32_t x; memcpy(&x, ii + (size_t)k * 4, 4); if (x >= P.nV) return "Kulisse ist beschädigt (Index)"; }
    if (P.nV) memcpy(P.p0, vv, 12);
    if (P.nV && P.nI) { P.vb = U.buffer(vv, (size_t)P.nV * 44, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER); P.ib = U.buffer(ii, (size_t)P.nI * 4, D3D12_RESOURCE_STATE_INDEX_BUFFER); if (!P.vb || !P.ib) return "Grafikkarte: Form zu groß"; }
    D->parts.push_back(std::move(P)); U.run(); }
  if (envW && envH) {
    const uint8_t* e = R.take((size_t)envW * envH * 16); if (!e) return "Kulisse ist beschädigt (Umgebung)";
    std::vector<float> L0((size_t)envW * envH * 4); memcpy(L0.data(), e, L0.size() * 4);
    // Stufen mit weichem 4er-Filter (1 3 3 1) – raue Spiegelungen ohne Kästchen; daraus Licht von allen Seiten (SH9)
    std::vector<std::vector<float>> F; F.push_back(L0); int w = (int)envW, h = (int)envH;
    while (w > 4 && h > 2 && F.size() < 12) { int nw = w / 2, nh = h / 2; const auto& a = F.back(); std::vector<float> b((size_t)nw * nh * 4); const float k[4] = {1, 3, 3, 1};
      for (int y = 0; y < nh; y++) for (int x = 0; x < nw; x++) { float s[4] = {0, 0, 0, 0}, ws = 0;
        for (int dy = 0; dy < 4; dy++) { int yy = std::min(h - 1, std::max(0, y * 2 - 1 + dy)); for (int dx = 0; dx < 4; dx++) { int xx = ((x * 2 - 1 + dx) % w + w) % w; float wt = k[dx] * k[dy]; const float* q = &a[((size_t)yy * w + xx) * 4]; for (int c = 0; c < 4; c++) s[c] += q[c] * wt; ws += wt; } }
        for (int c = 0; c < 4; c++) b[((size_t)y * nw + x) * 4 + c] = s[c] / ws; }
      F.push_back(std::move(b)); w = nw; h = nh; }
    { // SH9 aus einer kleinen Stufe (≥ 64 breit)
      int li = 0, lw = (int)envW, lh = (int)envH; while (li + 1 < (int)F.size() && lw / 2 >= 64) { li++; lw /= 2; lh /= 2; } const auto& a = F[li]; double S[9][3] = {};
      for (int y = 0; y < lh; y++) { double el = ((y + 0.5) / lh - 0.5) * 3.14159265358979, ce = cos(el); double dw = (2 * 3.14159265358979 / lw) * (3.14159265358979 / lh) * ce;
        for (int x = 0; x < lw; x++) { double ph = ((x + 0.5) / lw - 0.5) * 2 * 3.14159265358979; double X = ce * cos(ph), Y = sin(el), Z = ce * sin(ph);
          double b[9] = {0.282095, 0.488603 * Y, 0.488603 * Z, 0.488603 * X, 1.092548 * X * Y, 1.092548 * Y * Z, 0.315392 * (3 * Z * Z - 1), 1.092548 * X * Z, 0.546274 * (X * X - Y * Y)};
          const float* q = &a[((size_t)y * lw + x) * 4]; for (int i = 0; i < 9; i++) for (int c = 0; c < 3; c++) S[i][c] += q[c] * b[i] * dw; } }
      const double A[9] = {1, 2.0 / 3, 2.0 / 3, 2.0 / 3, 0.25, 0.25, 0.25, 0.25, 0.25};   // Faltung mit dem Kosinus (π, 2π/3, π/4) geteilt durch π
      for (int i = 0; i < 9; i++) { for (int c = 0; c < 3; c++) D->sh[i][c] = (float)(S[i][c] * A[i]); D->sh[i][3] = 0; } }
    std::vector<std::vector<uint8_t>> lv; for (auto& f : F) { std::vector<uint8_t> b(f.size() * 2); for (size_t i = 0; i < f.size(); i++) { uint16_t hv = k3Half(std::min(f[i], 60000.f)); memcpy(&b[i * 2], &hv, 2); } lv.push_back(std::move(b)); }
    D->envMips = (int)lv.size(); D->env = U.texture((int)envW, (int)envH, DXGI_FORMAT_R16G16B16A16_FLOAT, 8, lv); if (!D->env) return "Grafikkarte: Umgebung zu groß"; U.run(); }
  { const uint8_t* s = R.take((size_t)nSamp * D->sf * 4); if (!s) return "Kulisse ist beschädigt (Bewegung)"; D->samp.resize((size_t)nSamp * D->sf); memcpy(D->samp.data(), s, D->samp.size() * 4); }
  D->dur = std::max(D->dur, 0.04f); out = D; return "";
}

// ---------- ein Bild zeichnen ----------
struct K3F { M4 cam, model; float fov, expo, envI, wall[4]; float shd[12]; float L[K3_LMAX * 16]; };
static void k3At(const K3Data& D, double t, K3F& f, int loopOv) {
  double T = t; if (loopOv >= 0 ? loopOv != 0 : D.loop != 0) { T = fmod(t, (double)D.dur); if (T < 0) T += D.dur; } else T = std::max(0.0, std::min((double)D.dur, t));
  double x = T * D.fps; int i0 = std::max(0, std::min(D.nSamp - 1, (int)floor(x))), i1 = std::min(D.nSamp - 1, i0 + 1); float a = (float)(x - floor(x)); if (i0 == i1) a = 0;
  const float* A = &D.samp[(size_t)i0 * D.sf]; const float* B = &D.samp[(size_t)i1 * D.sf]; if (B[0] > 0.5f) a = 0;   // Schnitt: kein Überblenden der Kamera
  auto L = [&](int k) { return A[k] + (B[k] - A[k]) * a; };
  for (int k = 0; k < 16; k++) { f.cam.m[k] = L(1 + k); f.model.m[k] = L(20 + k); }
  { float* m = f.cam.m; for (int c = 0; c < 3; c++) { float l = sqrtf(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] + m[c * 4 + 2] * m[c * 4 + 2]); if (l > 1e-6f) for (int r = 0; r < 3; r++) m[c * 4 + r] /= l; } }
  f.fov = L(17); f.expo = L(18); f.envI = L(19); for (int k = 0; k < 4; k++) f.wall[k] = L(36 + k); for (int k = 0; k < 12; k++) f.shd[k] = L(40 + k); f.shd[0] = A[40];
  for (int l = 0; l < D.nLight; l++) for (int k = 0; k < 16; k++) f.L[l * 16 + k] = k == 0 ? A[52 + l * 16] : L(52 + l * 16 + k);
}
static int gK3Diag = 3; static std::atomic<int> gK3Dbg{0}; static std::atomic<int> gK3Peek{0}; static ID3D12Resource* gK3PeekB = nullptr; static int64_t gK3PeekT = 0;
static void k3Record(ID3D12GraphicsCommandList* c, const K3Data& D, K3Rt& R, double t, int cbI, int blk, bool tonemapOut, int loopOv) {
  K3F f; k3At(D, t, f, loopOv);
  struct CBd { M4 VP, M, NM, SVP; float camPos[4], envP[4], shP[4], bgC[4], SH[9][4], LI[32][4], wallP[4], bg2C[4], vpS[4]; } cb = {};
  float asp = (float)R.w / std::max(1, R.h); M4 P = m4PerspRevInf(std::max(0.01f, f.fov), asp, 0.01f), V = m4RigidInv(f.cam); cb.VP = m4Mul(P, V); cb.M = f.model; cb.NM = m4Normal(f.model);
  cb.camPos[0] = f.cam.m[12]; cb.camPos[1] = f.cam.m[13]; cb.camPos[2] = f.cam.m[14]; cb.camPos[3] = f.expo;
  const int dbg = gK3Dbg.load(); bool sh = f.shd[0] > 0.5f && f.shd[0] < 2.5f && !(dbg & 4);
  if (sh) { M4 SV = m4LookAt(&f.shd[1], &f.shd[4]); M4 SP = f.shd[0] > 1.5f ? m4Ortho(std::max(0.1f, f.shd[7]), std::max(0.01f, f.shd[8]), std::max(f.shd[8] + 0.1f, f.shd[9])) : m4Persp(std::max(0.05f, std::min(3.0f, f.shd[7])), 1, std::max(0.01f, f.shd[8]), std::max(f.shd[8] + 0.1f, f.shd[9])); cb.SVP = m4Mul(SP, SV); }
  cb.envP[0] = D.env ? f.envI : 0; cb.envP[1] = D.envRot; cb.envP[2] = (float)std::max(0, D.envMips - 1); cb.envP[3] = sh ? 1.f : 0.f;
  cb.shP[0] = 1.0f / K3_SHD; cb.shP[1] = std::max(1.0f, f.shd[10]); cb.shP[2] = f.shd[11] > 0 ? f.shd[11] : 0.0005f; cb.shP[3] = (float)D.nLight;
  for (int k = 0; k < 4; k++) cb.bgC[k] = D.bg[k];
  for (int i = 0; i < 9; i++) for (int k = 0; k < 4; k++) cb.SH[i][k] = D.sh[i][k];
  for (int l = 0; l < D.nLight; l++) { const float* q = &f.L[l * 16];   // Typ, Ort, Richtung, Farbe·Stärke, Kegel, Weichheit, Schatten, Reichweite
    float v[16] = {q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[10], q[7], q[8], q[9], q[11], q[12], q[13], q[14], q[15]}; memcpy(cb.LI[l * 4], v, sizeof v); }
  for (int k = 0; k < 4; k++) { cb.wallP[k] = f.wall[k]; cb.bg2C[k] = D.bg2[k]; } cb.vpS[0] = (float)R.w; cb.vpS[1] = (float)R.h; cb.vpS[2] = (float)(gK3Dbg.load() & 3);
  static_assert(sizeof(CBd) <= K3_CB, "Konstanten zu groß");
  if (gK3Diag > 0 && !D.parts.empty()) { gK3Diag--; const float* p = D.parts[0].p0; float w4[4], cl4[4]; for (int r = 0; r < 4; r++) { w4[r] = cb.M.m[r] * p[0] + cb.M.m[4 + r] * p[1] + cb.M.m[8 + r] * p[2] + cb.M.m[12 + r]; }
    for (int r = 0; r < 4; r++) cl4[r] = cb.VP.m[r] * w4[0] + cb.VP.m[4 + r] * w4[1] + cb.VP.m[8 + r] * w4[2] + cb.VP.m[12 + r] * w4[3];
    logf("3D-Diagnose: t=%.2f Kamera (%.2f %.2f %.2f) fov %.3f Belichtung %.2f, Punkt0 Welt (%.2f %.2f %.2f) → NDC (%.3f %.3f %.4f) w %.3f, Teile %zu, Licht %d, Schatten %d", t, cb.camPos[0], cb.camPos[1], cb.camPos[2], f.fov, f.expo, w4[0], w4[1], w4[2], cl4[0] / cl4[3], cl4[1] / cl4[3], cl4[2] / cl4[3], cl4[3], D.parts.size(), D.nLight, sh ? 1 : 0); }
  memcpy(R.cbp + (size_t)cbI * K3_CB, &cb, std::min(sizeof cb, (size_t)K3_CB)); D3D12_GPU_VIRTUAL_ADDRESS cba = R.cb->GetGPUVirtualAddress() + (UINT64)cbI * K3_CB;
  if (dbg & (32 | 64 | 128 | 256 | 512)) for (int i = 0; i < 15; i++) { bool z = (dbg & 32) || ((dbg & 64) && i < 12) || ((dbg & 128) && i == 12) || ((dbg & 256) && i == 13) || ((dbg & 512) && i == 14); if (!z) continue;   // Fehlersuche: Plätze leeren
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {}; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sd.Format = i == 13 ? DXGI_FORMAT_R32_FLOAT : i >= 12 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1; dev->CreateShaderResourceView(nullptr, &sd, srvCpu(blk + i)); }
  c->SetGraphicsRootSignature(k3Root); c->SetGraphicsRootConstantBufferView(0, cba); c->SetGraphicsRootDescriptorTable(2, srvGpu(blk));
  c->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  auto parts = [&](bool mats) { for (auto& p : D.parts) { if (!p.vb) continue; D3D12_VERTEX_BUFFER_VIEW vb = {p.vb->GetGPUVirtualAddress(), p.nV * 44, 44}; D3D12_INDEX_BUFFER_VIEW ib = {p.ib->GetGPUVirtualAddress(), p.nI * 4, DXGI_FORMAT_R32_UINT};
      c->IASetVertexBuffers(0, 1, &vb); c->IASetIndexBuffer(&ib); for (auto& g : p.groups) { if (!g.count) continue; if (mats) c->SetGraphicsRoot32BitConstants(1, 28, D.mats[g.mat].data(), 0); c->DrawIndexedInstanced(g.count, 1, g.start, 0, 0); } } };
  if (sh) { k3Bar(c, R.shd, R.shdSt, D3D12_RESOURCE_STATE_DEPTH_WRITE); auto dh = k3DsvH(R.slot * 2 + 1); c->ClearDepthStencilView(dh, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
    D3D12_VIEWPORT vp = {0, 0, (float)K3_SHD, (float)K3_SHD, 0, 1}; D3D12_RECT sc = {0, 0, K3_SHD, K3_SHD}; c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->OMSetRenderTargets(0, nullptr, FALSE, &dh);
    c->SetPipelineState(k3PsoShd); parts(false); }
  k3Bar(c, R.shd, R.shdSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  const int rv = R.slot * K3_RV;
  k3Bar(c, R.hdr, R.hdrSt, D3D12_RESOURCE_STATE_RENDER_TARGET); k3Bar(c, R.zr, R.zrSt, D3D12_RESOURCE_STATE_RENDER_TARGET);
  { D3D12_CPU_DESCRIPTOR_HANDLE rh[2] = {k3RtvH(rv), k3RtvH(rv + 2)}; auto dh = k3DsvH(R.slot * 2); const float z[4] = {0, 0, 0, 0}, far4[4] = {1e4f, 0, 0, 0};
    c->ClearRenderTargetView(rh[0], z, 0, nullptr); c->ClearRenderTargetView(rh[1], far4, 0, nullptr); c->ClearDepthStencilView(dh, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
    D3D12_VIEWPORT vp = {0, 0, (float)R.w, (float)R.h, 0, 1}; D3D12_RECT sc = {0, 0, R.w, R.h}; c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc); c->OMSetRenderTargets(2, rh, FALSE, &dh);
    c->SetPipelineState(k3Pso); if (!(dbg & 8)) parts(true);
    if (f.wall[3] > 0.001f && sh) { c->SetPipelineState(k3PsoWall); c->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->DrawInstanced(4, 1, 0, 0); } }
  k3Bar(c, R.hdr, R.hdrSt, D3D12_RESOURCE_STATE_RESOLVE_SOURCE); k3Bar(c, R.res, R.resSt, D3D12_RESOURCE_STATE_RESOLVE_DEST);
  c->ResolveSubresource(R.res, 0, R.hdr, 0, DXGI_FORMAT_R16G16B16A16_FLOAT); k3Bar(c, R.res, R.resSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  // ---- Nachbearbeitung: Tiefenschärfe, Leuchten (alles in HDR, vor den Tonwerten – wie in der Kamera) ----
  c->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  auto pass = [&](ID3D12Resource* dr, D3D12_RESOURCE_STATES& dst, int rvi, int w, int h, ID3D12PipelineState* pso, int pr, const float* k) {
    k3Bar(c, dr, dst, D3D12_RESOURCE_STATE_RENDER_TARGET); auto t = k3RtvH(rv + rvi); c->OMSetRenderTargets(1, &t, FALSE, nullptr);
    D3D12_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1}; D3D12_RECT sc = {0, 0, w, h}; c->RSSetViewports(1, &vp); c->RSSetScissorRects(1, &sc);
    c->SetPipelineState(pso); c->SetGraphicsRootDescriptorTable(3, srvGpu(R.pair + 2 * pr)); c->SetGraphicsRoot32BitConstants(1, 8, k, 0); c->DrawInstanced(3, 1, 0, 0); k3Bar(c, dr, dst, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); };
  const bool useDof = D.dofA > 0.001f, useBloom = D.bloomI > 0.001f;
  if (useDof) { k3Bar(c, R.zr, R.zrSt, D3D12_RESOURCE_STATE_RESOLVE_SOURCE); k3Bar(c, R.zres, R.zresSt, D3D12_RESOURCE_STATE_RESOLVE_DEST); c->ResolveSubresource(R.zres, 0, R.zr, 0, DXGI_FORMAT_R16_FLOAT); k3Bar(c, R.zres, R.zresSt, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    float mx = f.model.m[12] - cb.camPos[0], my = f.model.m[13] - cb.camPos[1], mz = f.model.m[14] - cb.camPos[2]; float foc = std::max(0.05f, sqrtf(mx * mx + my * my + mz * mz) * D.dofF);
    const float k[8] = {1.0f / R.w, 1.0f / R.h, foc, D.dofA * 4.0f, 26.0f * R.h / 1080.0f * std::min(1.0f, D.dofA * 1.5f), 0, 0, 0}; pass(R.dof, R.dofSt, 3, R.w, R.h, k3PsoDof, 0, k); }
  if (useBloom) {
    { const float k[8] = {1.0f / R.w, 1.0f / R.h, 1.0f / R.bw[0], 1.0f / R.bh[0], std::max(0.05f, D.bloomT), 0, 0, 0}; pass(R.bl[0], R.blSt[0], 4, R.bw[0], R.bh[0], k3PsoBPre, useDof ? 2 : 1, k); }
    for (int i = 1; i < 5; i++) { const float k[8] = {1.0f / R.bw[i - 1], 1.0f / R.bh[i - 1], 1.0f / R.bw[i], 1.0f / R.bh[i], 0, 0, 0, 0}; pass(R.bl[i], R.blSt[i], 4 + i, R.bw[i], R.bh[i], k3PsoBDown, 2 + i, k); }
    for (int i = 3; i >= 0; i--) { const float k[8] = {1.0f / R.bw[i + 1], 1.0f / R.bh[i + 1], 1.0f / R.bw[i], 1.0f / R.bh[i], 0, 1.0f, 0, 0}; pass(R.bl[i], R.blSt[i], 4 + i, R.bw[i], R.bh[i], k3PsoBUp, 7 + (3 - i), k); } }
  if (tonemapOut) { const float k[8] = {useBloom ? D.bloomI * 0.35f : 0.0f, 0, 0, 0, 0, 0, 0, 0}; pass(R.out.r, R.out.st, 1, R.w, R.h, k3PsoTm, useDof ? 12 : 11, k); }
}

// ---------- im Takt: Kulissen rechnen, die gerade gebraucht werden ----------
static Tex* k3Tex(int src) { int k = src - SRC_K30; if (k < 0 || k >= K3_N) return nullptr; K3Scene& S = gK3[k]; return S.D && S.rt.out.r && S.drawn ? &S.rt.out : nullptr; }
static bool isK3(int src) { return src >= SRC_K30 && src < SRC_K30 + K3_N; }
static void k3Tick() {
  gK3Tick++;
  { std::vector<std::function<void()>> run; { std::lock_guard<std::mutex> l(gK3GcM); for (size_t i = 0; i < gK3Gc.size();) { if (gK3Gc[i].first <= gK3Tick) { run.push_back(std::move(gK3Gc[i].second)); gK3Gc.erase(gK3Gc.begin() + i); } else i++; } } for (auto& f : run) f(); }
  if (k3Ok != 1) return; const double per = (double)gFpsD / gFpsN; bool any = false;
  for (int k = 0; k < K3_N; k++) { K3Scene& S = gK3[k];
    if (S.pend && gK3Tick - S.swapT > FRAMES + 1) { S.swapT = gK3Tick; std::shared_ptr<K3Data> old = S.D; S.D = S.pend; S.pend.reset(); if (old) k3Later([old] {}); S.rt.cur ^= 1; if (S.rt.hdr) k3RtSrvs(S.rt, S.rt.blk[S.rt.cur], S.D.get()); S.ph = 0; S.dirty = true; S.drawn = 0; if (S.state == 0) S.state = 1; }
    if (!S.D) continue;
    if (S.rt.w != gW || S.rt.h != gH || !S.rt.hdr) { logf("3D-Kulisse %d: Zeichenziele %dx%d", k, gW, gH); if (S.rt.hdr) k3RtFree(S.rt, false); if (!k3RtMake(S.rt, gW, gH, true)) { S.err = "Grafikkarte: zu wenig Speicher für die Kulisse"; S.D.reset(); continue; }
      k3RtSrvs(S.rt, S.rt.blk[S.rt.cur], S.D.get()); S.dirty = true; S.drawn = 0; }
    int src = SRC_K30 + k; bool on = plVis(src) > 0; bool shown = on; for (auto& kv : gWins) if (kv.second->which == src) shown = true; for (auto& kv : gDl) if (kv.second->src == src) shown = true; for (auto& kv : gEnc) if (kv.second->src == src) shown = true;
    if (on && !S.wasOn && S.autoPlay) { S.ph = 0; S.state = 2; }   // auf Sendung → läuft von vorne (wie Auto-Start bei Clips)
    S.wasOn = on;
    if (S.state == 2) { S.ph += per; bool lp = S.loop >= 0 ? S.loop != 0 : S.D->loop != 0; if (!lp && S.ph >= S.D->dur) { S.ph = S.D->dur; S.state = 1; } }
    bool need = shown || gPvw.load() == src || (gRb.pending && gRb.which == src) || S.dirty || !S.drawn || (gK3Tick % 25) == 0;   // nur zeichnen, wenn sichtbar (Programm, Vorschau, Ebene, Vorschaubild) – läuft trotzdem weiter (Zeit zählt), kostet aber nichts
    if (!need) continue;
    any = true;
    if (S.drawn < 2) logf("3D-Kulisse %d: zeichne (Bild %d, %dx%d, Block %d)", k, (int)S.drawn, S.rt.w, S.rt.h, S.rt.blk[S.rt.cur]);
    k3Record(cl, *S.D, S.rt, S.ph, fi % S.rt.cbN, S.rt.blk[S.rt.cur], true, S.loop); S.drawn++; S.dirty = false; if (S.drawn <= 2) logf("3D-Kulisse %d: aufgezeichnet", k); }
  if (any) { cl->SetGraphicsRootSignature(rootSig); }
  // Fehlersuche: Mitte des Ausgangsbilds von Kulisse 0 direkt lesen (ohne Umweg über die Mischung)
  if (gK3PeekB && gK3PeekT && gK3Tick - gK3PeekT > FRAMES + 1) { uint8_t* m = nullptr; D3D12_RANGE rr = {0, 256}; if (SUCCEEDED(gK3PeekB->Map(0, &rr, (void**)&m)) && m) { logf("3D-Prüfung: Ausgang Mitte RGBA %d %d %d %d", m[0], m[1], m[2], m[3]); D3D12_RANGE nr = {0, 0}; gK3PeekB->Unmap(0, &nr); } else logf("3D-Prüfung: Lesen ging nicht"); gK3PeekT = 0; }
  if (gK3Peek.exchange(0) && gK3[0].rt.out.r) { K3Rt& R = gK3[0].rt; if (!gK3PeekB) gK3PeekB = k3Res(k3Buf(256), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, nullptr);
    if (gK3PeekB) { k3Bar(cl, R.out.r, R.out.st, D3D12_RESOURCE_STATE_COPY_SOURCE); D3D12_TEXTURE_COPY_LOCATION s0 = {}, d0 = {}; s0.pResource = R.out.r; s0.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d0.pResource = gK3PeekB; d0.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      d0.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d0.PlacedFootprint.Footprint.Width = 1; d0.PlacedFootprint.Footprint.Height = 1; d0.PlacedFootprint.Footprint.Depth = 1; d0.PlacedFootprint.Footprint.RowPitch = 256;
      D3D12_BOX bx = {(UINT)R.w / 2, (UINT)R.h / 2, 0, (UINT)R.w / 2 + 1, (UINT)R.h / 2 + 1, 1}; cl->CopyTextureRegion(&d0, 0, 0, 0, &s0, &bx); k3Bar(cl, R.out.r, R.out.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); gK3PeekT = gK3Tick;
      logf("3D-Prüfung: Kulisse 0 gezeichnet %d mal, Ausgang %dx%d, SRV %d", (int)gK3[0].drawn, R.out.w, R.out.h, R.out.srv); } }   // die übrige Maschine zeichnet mit ihrer eigenen Wurzel-Signatur weiter
}

// ---------- „Als Video rechnen“: eigener Faden, so schnell die Grafikkarte kann, Bilder (RGBA) in eine Pipe für ffmpeg ----------
struct K3Off { std::atomic<int> state{0}; std::atomic<int> done{0}, total{0}; std::atomic<bool> stop{false}; std::string err, pipe; std::mutex m; K3Rt rt; double t0 = 0; };
static K3Off gK3Off;
static void k3OffRun(std::shared_ptr<K3Data> D, int w, int h, double fps, double from, double to, std::wstring pname, int loopOv) {
  /* Rendern wie Media Encoder: 3 Puffer im Wechsel – die Grafikkarte rechnet das nächste Bild, während das vorige an ffmpeg geht.
     Eigene Warteschlange mit normaler Priorität; die Sendung behält ihre höchste. Gerendert wird nur in der Vorbereitung (App-Kern sperrt Live/Show). */
  const int NB = 3; K3Rt& R = gK3Off.rt; int fin = 3;
  { ID3D12CommandAllocator* al[NB] = {}; ID3D12GraphicsCommandList* L = nullptr; ID3D12Fence* F = nullptr; HANDLE fev = CreateEventW(nullptr, FALSE, FALSE, nullptr); UINT64 fv[NB] = {}, v = 0; ID3D12Resource* rb[NB] = {};
  HANDLE p = INVALID_HANDLE_VALUE; ID3D12CommandQueue* Q = k3BgQueue();
  auto fail = [&](const std::string& e) { std::lock_guard<std::mutex> l(gK3Off.m); gK3Off.err = e; fin = 4; logf("3D-Rendern: %s", e.c_str()); };
  auto waitV = [&](UINT64 x) { if (x && F->GetCompletedValue() < x) { F->SetEventOnCompletion(x, fev); WaitForSingleObject(fev, 30000); } };
  do {
    bool ok = !!fev && SUCCEEDED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), (void**)&F));
    for (int i = 0; ok && i < NB; i++) ok = SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void**)&al[i]));
    if (ok) ok = SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al[0], nullptr, __uuidof(ID3D12GraphicsCommandList), (void**)&L)); if (ok) L->Close();
    if (!ok) { fail("Grafikkarte: Befehlsliste ging nicht"); break; }
    R.slot = K3_N; R.blk[0] = SRV_K3OFF; R.pair = SRV_K3OFF + 16; R.out.srv = -1; if (!k3RtMake(R, w, h, true)) { fail("Grafikkarte: zu wenig Speicher für dieses Format"); break; }
    k3RtSrvs(R, R.blk[0], D.get());
    UINT pitch = ((UINT)w * 4 + 255) & ~255u; for (int i = 0; ok && i < NB; i++) ok = !!(rb[i] = k3Res(k3Buf((UINT64)pitch * h), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, nullptr));
    if (!ok) { fail("Grafikkarte: Lese-Puffer ging nicht"); break; }
    p = CreateNamedPipeW(pname.c_str(), PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 23, 0, 0, nullptr);
    if (p == INVALID_HANDLE_VALUE) { fail("Pipe ging nicht"); break; }
    OVERLAPPED ov = {}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr); ConnectNamedPipe(p, &ov); bool con = GetLastError() == ERROR_PIPE_CONNECTED;
    if (!con && GetLastError() == ERROR_IO_PENDING) { for (int i = 0; i < 300 && !gK3Off.stop; i++) if (WaitForSingleObject(ov.hEvent, 100) == WAIT_OBJECT_0) { con = true; break; } }
    if (!con) { CancelIo(p); CloseHandle(ov.hEvent); fail(gK3Off.stop ? "abgebrochen" : "ffmpeg hat sich nicht verbunden"); break; }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    gK3Off.state = 2; int N = gK3Off.total; std::vector<uint8_t> row(pitch == (UINT)w * 4 ? 0 : (size_t)w * 4 * h);
    auto put = [&](const uint8_t* src, size_t len) { size_t off = 0; while (off < len) { DWORD wr = 0; ResetEvent(ov.hEvent); BOOL r = WriteFile(p, src + off, (DWORD)std::min<size_t>(len - off, 1 << 22), &wr, &ov);
        if (!r && GetLastError() == ERROR_IO_PENDING) { while (!gK3Off.stop && WaitForSingleObject(ov.hEvent, 200) == WAIT_TIMEOUT) {} if (gK3Off.stop) { CancelIoEx(p, &ov); GetOverlappedResult(p, &ov, &wr, TRUE); return false; } r = GetOverlappedResult(p, &ov, &wr, FALSE); }
        if (!r || !wr) return false; off += wr; } return true; };
    for (int f = 0; f < N + NB - 1 && ok && !gK3Off.stop; f++) {
      if (f < N) {   // Bild f in Puffer f%3 rechnen und abschicken (ohne zu warten)
        int k = f % NB; waitV(fv[k]); al[k]->Reset(); L->Reset(al[k], nullptr);
        double t = from + f / fps; if (t > to) t = to;
        ID3D12DescriptorHeap* hs[] = {srvHeap}; L->SetDescriptorHeaps(1, hs);
        k3Record(L, *D, R, t, 0, R.blk[0], true, loopOv);
        k3Bar(L, R.out.r, R.out.st, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION s = {}, d = {}; s.pResource = R.out.r; s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; d.pResource = rb[k]; d.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        d.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.PlacedFootprint.Footprint.Width = w; d.PlacedFootprint.Footprint.Height = h; d.PlacedFootprint.Footprint.Depth = 1; d.PlacedFootprint.Footprint.RowPitch = pitch;
        L->CopyTextureRegion(&d, 0, 0, 0, &s, nullptr); k3Bar(L, R.out.r, R.out.st, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        L->Close(); ID3D12CommandList* ls[] = {L}; Q->ExecuteCommandLists(1, ls); Q->Signal(F, ++v); fv[k] = v; }
      int g = f - (NB - 1); if (g < 0 || g >= N) continue;   // Bild g ist zwei Runden alt: fertig lesen und an ffmpeg
      int k = g % NB; waitV(fv[k]); uint8_t* m = nullptr; D3D12_RANGE rr = {0, (SIZE_T)pitch * h}; if (FAILED(rb[k]->Map(0, &rr, (void**)&m))) { fail("Lesen ging nicht"); ok = false; break; }
      bool wok; if (row.empty()) wok = put(m, (size_t)pitch * h); else { for (int y = 0; y < h; y++) memcpy(&row[(size_t)y * w * 4], m + (size_t)y * pitch, (size_t)w * 4); wok = put(row.data(), row.size()); }
      D3D12_RANGE nr = {0, 0}; rb[k]->Unmap(0, &nr);
      if (!wok) { if (!gK3Off.stop) fail("ffmpeg hat die Verbindung beendet"); ok = false; break; }
      gK3Off.done = g + 1; }
    waitV(v); FlushFileBuffers(p); CloseHandle(ov.hEvent);
    if (fin == 3 && gK3Off.stop) fin = 5;
  } while (false);
  if (F && v) waitV(v);
  if (p != INVALID_HANDLE_VALUE) { DisconnectNamedPipe(p); CloseHandle(p); }
  for (auto& b : rb) rel(b); for (auto& a : al) rel(a); rel(L); rel(F); if (fev) CloseHandle(fev); k3RtFree(R, true); }
  logf("3D-Rendern: fertig (%d Bilder, Zustand %d)", (int)gK3Off.done, fin); gK3Off.state = fin;   // erst ganz am Ende: dann ist alles freigegeben
}

// ---------- Befehle ----------
static std::string k3Handle(const std::string& c, const JObj& o, std::function<void(std::string)> reply) {
  JW r; r.b("ok", true); int k = (int)jnum(o, "k", jnum(o, "out", 0)); if (k < 0 || k >= K3_N) return JW().b("ok", false).t("error", "Kulisse 0–3").done();   K3Scene& S = gK3[k];   // „k“ (nicht „id“: das ist die Anfrage-Nummer) K3Scene& S = gK3[k];
  if (c == "k3load") {   // { id, file } – lädt im Hintergrund, Antwort wenn fertig
    std::string file = jstr(o, "file"); if (file.empty()) return JW().b("ok", false).t("error", "Datei fehlt").done();
    { std::mutex mm; std::condition_variable cv; bool d = false, ok = false; post([&] { ok = k3Init(); std::lock_guard<std::mutex> l(mm); d = true; cv.notify_one(); }); std::unique_lock<std::mutex> l(mm); while (!cv.wait_for(l, std::chrono::seconds(20), [&] { return d; })) logf("Steuerkanal wartet auf die Takt-Schleife …") /* 2.8.3 (Fable B6): nie vor dem Ende zurückkehren – der Auftrag nutzt Werte auf diesem Stapel */;
      if (!ok) return JW().b("ok", false).t("error", k3Err.empty() ? "3D läuft auf dieser Grafikkarte nicht" : k3Err).done(); }
    S.loading++; std::thread([k, file, reply] { K3Scene& S = gK3[k]; std::shared_ptr<K3Data> D; double t0 = qnow(); std::string e = k3Load(file, D); S.loading--;
      if (!e.empty()) { S.err = e; reply(JW().b("ok", false).t("error", e).done()); return; }
      double ms = (qnow() - t0) * 1000; size_t tri = 0; for (auto& p : D->parts) tri += p.nI / 3; logf("3D-Kulisse %d geladen: %zu Dreiecke, %zu Texturen, %.0f ms", k, tri, D->tex.size(), ms);
      float dur = D->dur; int ns = D->nSamp; post([k, D, file] { K3Scene& S = gK3[k]; S.pend = D; S.file = file; S.err.clear(); });
      reply(JW().b("ok", true).n("src", SRC_K30 + k).n("dur", dur).n("samples", ns).n("tris", (double)tri).n("ms", ms).done()); }).detach();
    return ""; }
  if (c == "k3ctl") {   // { id, play, seek, loop, auto }
    if (o.count("dbg")) { gK3Dbg = (int)jnum(o, "dbg", 0); post([k] { gK3[k].dirty = true; }); }
    if (o.count("peek")) gK3Peek = 1;
    bool hasP = o.count("play") > 0, play = jnum(o, "play", 0) > 0; double seek = jnum(o, "seek", -1);
    int loop = o.count("loop") ? (int)jnum(o, "loop", -1) : -2; int au = o.count("auto") ? (jnum(o, "auto", 1) > 0 ? 1 : 0) : -1;
    post([k, hasP, play, seek, loop, au] { K3Scene& S = gK3[k]; if (seek >= 0) { S.ph = seek; S.dirty = true; } if (hasP && S.D) S.state = play ? 2 : 1; if (loop != -2) S.loop = loop; if (au >= 0) S.autoPlay = au != 0; });
    return r.done(); }
  if (c == "k3close") { post([k] { K3Scene& S = gK3[k]; std::shared_ptr<K3Data> old = S.D; S.D.reset(); S.pend.reset(); S.state = 0; S.drawn = 0; if (old) k3Later([old] {}); if (S.rt.hdr) k3RtFree(S.rt, false); }); return r.done(); }
  if (c == "k3stat") { std::shared_ptr<K3Data> D = S.D; r.n("src", SRC_K30 + k).b("loaded", !!D).b("loading", S.loading > 0).n("t", S.ph).n("dur", D ? D->dur : 0).b("playing", S.state == 2).t("error", S.err).t("file", S.file);
    r.n("rstate", gK3Off.state).n("rdone", gK3Off.done).n("rtotal", gK3Off.total); { std::lock_guard<std::mutex> l(gK3Off.m); r.t("rerror", gK3Off.err); } return r.done(); }
  if (c == "k3render") {   // { id, w, h, fps, from, to } → Pipe, aus der ffmpeg die Bilder liest (RGBA, gerades Alpha)
    std::shared_ptr<K3Data> D = S.D; if (!D) return JW().b("ok", false).t("error", "Keine Kulisse geladen").done();
    int st = gK3Off.state; if (st == 1 || st == 2) return JW().b("ok", false).t("error", "Es wird schon eine Kulisse gerechnet").done();
    int w = (int)jnum(o, "w", gW), h = (int)jnum(o, "h", gH); w = std::max(64, std::min(7680, w)) & ~1; h = std::max(64, std::min(4320, h)) & ~1; double fps = std::max(1.0, std::min(240.0, jnum(o, "fps", (double)gFpsN / gFpsD)));
    double from = std::max(0.0, jnum(o, "from", 0)), to = jnum(o, "to", D->dur); if (to <= from) to = D->dur; int N = std::max(1, (int)floor((to - from) * fps + 0.5));
    static int seq = 0; std::wstring pn = gPipeName + L"-k3r" + std::to_wstring(++seq);
    gK3Off.stop = false; gK3Off.done = 0; gK3Off.total = N; gK3Off.state = 1; { std::lock_guard<std::mutex> l(gK3Off.m); gK3Off.err.clear(); gK3Off.pipe = narrow(pn.c_str()); }
    int lo = S.loop; std::thread(k3OffRun, D, w, h, fps, from, to, pn, lo).detach();
    return r.t("pipe", narrow(pn.c_str())).n("w", w).n("h", h).n("fps", fps).n("frames", N).done(); }
  if (c == "k3cancel") { gK3Off.stop = true; return r.done(); }
  return JW().b("ok", false).t("error", "unbekannt: " + c).done();
}
static void k3Shutdown() { gK3Off.stop = true; }
