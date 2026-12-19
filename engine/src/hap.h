/* ===== HAP direkt auf die Grafikkarte (wie MadMapper, Resolume, disguise) =====
   Die Datei wird NICHT umgewandelt: Ein HAP-Bild ist schon eine komprimierte GPU-Textur (DXT1/DXT5/BC7).
   Hier wird nur die Snappy-Verpackung geöffnet, danach geht der Block 1:1 als Textur hoch – kein Farbrechnen auf dem Prozessor.
   Varianten: HAP (DXT1), HAP Alpha (DXT5), HAP Q (YCoCg in DXT5, Rückwandlung im Shader), HAP R (BC7).
   HAP Q Alpha (zwei Texturen) dekodiert FFmpeg auf dem Prozessor – das ist eine Eigenschaft der Datei, kein Umschalten im Betrieb. */
#pragma once
#include <cstdint>
#include <vector>

static bool snappyDecode(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t at) {   // hängt an out ab Stelle 'at' an
  size_t i = 0; uint64_t len = 0; int sh = 0; while (i < n) { uint8_t b = in[i++]; len |= (uint64_t)(b & 0x7f) << sh; if (!(b & 0x80)) break; sh += 7; if (sh > 35) return false; }
  if (len > (1u << 30)) return false; out.resize(at + (size_t)len); uint8_t* o = out.data() + at; size_t op = 0;
  while (i < n) { uint8_t t = in[i++]; int ty = t & 3;
    if (ty == 0) { size_t l = t >> 2; if (l >= 60) { int nb = (int)l - 59; if (i + nb > n) return false; l = 0; for (int k = 0; k < nb; k++) l |= (size_t)in[i + k] << (8 * k); i += nb; } l += 1;
      if (i + l > n || op + l > len) return false; memcpy(o + op, in + i, l); i += l; op += l; continue; }
    size_t l, off;
    if (ty == 1) { if (i >= n) return false; l = ((t >> 2) & 7) + 4; off = ((size_t)(t >> 5) << 8) | in[i++]; }
    else if (ty == 2) { if (i + 2 > n) return false; l = (t >> 2) + 1; off = in[i] | (size_t)in[i + 1] << 8; i += 2; }
    else { if (i + 4 > n) return false; l = (t >> 2) + 1; off = in[i] | (size_t)in[i + 1] << 8 | (size_t)in[i + 2] << 16 | (size_t)in[i + 3] << 24; i += 4; }
    if (off == 0 || off > op || op + l > len) return false; for (size_t k = 0; k < l; k++, op++) o[op] = o[op - off]; }
  return op == len; }

static bool hapSec(const uint8_t* p, size_t n, size_t& hdr, uint32_t& sz, uint8_t& ty) {
  if (n < 4) return false; sz = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; ty = p[3]; hdr = 4;
  if (sz == 0) { if (n < 8) return false; sz = p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24; hdr = 8; } return hdr + (size_t)sz <= n; }

// fmt: 4 = BC1 (HAP), 5 = BC3 (HAP Alpha), 6 = BC3 YCoCg (HAP Q), 7 = BC7 (HAP R); false = Variante hier nicht (FFmpeg übernimmt)
static bool hapDecode(const uint8_t* p, size_t n, int& fmt, std::vector<uint8_t>& out) {
  size_t hdr; uint32_t sz; uint8_t ty; if (!hapSec(p, n, hdr, sz, ty)) return false;
  int tex = ty & 0x0f, comp = ty >> 4;
  fmt = tex == 0x0b ? 4 : tex == 0x0e ? 5 : tex == 0x0f ? 6 : tex == 0x0c ? 7 : 0; if (!fmt) return false;
  const uint8_t* d = p + hdr; size_t dn = sz; out.clear();
  if (comp == 0x0a) { out.assign(d, d + dn); return true; }
  if (comp == 0x0b) return snappyDecode(d, dn, out, 0);
  if (comp != 0x0c) return false;
  // Aufgeteilt in Stücke: Anleitung (Kompressor-, Größen-, Versatz-Tabelle), danach die Stücke
  size_t ih; uint32_t isz; uint8_t ity; if (!hapSec(d, dn, ih, isz, ity) || ity != 0x01) return false;
  const uint8_t* q = d + ih; size_t qn = isz, pos = 0; const uint8_t *cmp = nullptr, *szs = nullptr, *ofs = nullptr; size_t nc = 0;
  while (pos < qn) { size_t sh; uint32_t ss; uint8_t st; if (!hapSec(q + pos, qn - pos, sh, ss, st)) return false; const uint8_t* b = q + pos + sh;
    if (st == 0x02) { cmp = b; nc = ss; } else if (st == 0x03) szs = b; else if (st == 0x04) ofs = b; pos += sh + ss; }
  if (!cmp || !szs || !nc) return false;
  const uint8_t* data = d + ih + isz; size_t datan = dn - ih - isz, cur = 0;
  for (size_t c = 0; c < nc; c++) { uint32_t cs = szs[c * 4] | (uint32_t)szs[c * 4 + 1] << 8 | (uint32_t)szs[c * 4 + 2] << 16 | (uint32_t)szs[c * 4 + 3] << 24;
    size_t off = ofs ? (ofs[c * 4] | (uint32_t)ofs[c * 4 + 1] << 8 | (uint32_t)ofs[c * 4 + 2] << 16 | (uint32_t)ofs[c * 4 + 3] << 24) : cur; cur = off + cs;
    if (off + cs > datan) return false;
    if (cmp[c] == 0x0a) { size_t at = out.size(); out.resize(at + cs); memcpy(out.data() + at, data + off, cs); }
    else if (cmp[c] == 0x0b) { if (!snappyDecode(data + off, cs, out, out.size())) return false; }
    else return false; }
  return true; }
static int hapBlockBytes(int fmt) { return fmt == 4 ? 8 : 16; }
