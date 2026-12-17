// Mini-JSON für den Steuerkanal: flache Objekte mit Zahlen, Text, Wahr/Falsch und Zahlenlisten.
#pragma once
#include <string>
#include <map>
#include <vector>
#include <cstdio>
#include <cstdlib>

struct JV { int t = 0; double n = 0; std::string s; std::vector<double> a; };  // t: 0 nichts, 1 Zahl, 2 Text, 3 bool, 4 Liste
using JObj = std::map<std::string, JV>;

inline bool jparse(const std::string& in, JObj& o) {
  size_t i = 0, n = in.size();
  auto ws = [&] { while (i < n && (in[i] == ' ' || in[i] == '\t' || in[i] == '\r' || in[i] == '\n')) i++; };
  auto str = [&](std::string& out) -> bool { if (i >= n || in[i] != '"') return false; i++; out.clear();
    while (i < n && in[i] != '"') { if (in[i] == '\\' && i + 1 < n) { i++; char c = in[i]; out += c == 'n' ? '\n' : c == 't' ? '\t' : c; } else out += in[i]; i++; } i++; return true; };
  auto num = [&](double& d) -> bool { const char* p = in.c_str() + i; char* e = nullptr; d = strtod(p, &e); if (e == p) return false; i += (size_t)(e - p); return true; };
  ws(); if (i >= n || in[i] != '{') return false; i++;
  while (true) { ws(); if (i < n && in[i] == '}') return true; std::string k; if (!str(k)) return false; ws(); if (i >= n || in[i] != ':') return false; i++; ws();
    JV v; if (i < n && in[i] == '"') { v.t = 2; if (!str(v.s)) return false; }
    else if (in.compare(i, 4, "true") == 0) { v.t = 3; v.n = 1; i += 4; } else if (in.compare(i, 5, "false") == 0) { v.t = 3; v.n = 0; i += 5; }
    else if (in.compare(i, 4, "null") == 0) { i += 4; }
    else if (i < n && in[i] == '[') { v.t = 4; i++; ws(); while (i < n && in[i] != ']') { double d; if (!num(d)) return false; v.a.push_back(d); ws(); if (i < n && in[i] == ',') { i++; ws(); } } i++; }
    else { v.t = 1; if (!num(v.n)) return false; }
    o[k] = v; ws(); if (i < n && in[i] == ',') { i++; continue; } ws(); if (i < n && in[i] == '}') return true; return false; }
}
inline double jnum(const JObj& o, const char* k, double d = 0) { auto it = o.find(k); return it != o.end() && (it->second.t == 1 || it->second.t == 3) ? it->second.n : d; }
inline std::string jstr(const JObj& o, const char* k, const std::string& d = "") { auto it = o.find(k); return it != o.end() && it->second.t == 2 ? it->second.s : d; }
inline std::string jesc(const std::string& s) { std::string o = "\""; for (char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += c; } else if (c == '\n') o += "\\n"; else if ((unsigned char)c < 32) o += ' '; else o += c; } return o + "\""; }
inline std::string jn(double d) { char b[64]; if (d == (long long)d && d < 1e15 && d > -1e15) snprintf(b, sizeof b, "%lld", (long long)d); else snprintf(b, sizeof b, "%.4f", d); return b; }
// kleiner Baukasten für Antworten
struct JW { std::string s = "{"; bool first = true;
  JW& k(const char* key) { if (!first) s += ","; first = false; s += jesc(key) + ":"; return *this; }
  JW& n(const char* key, double v) { return k(key).raw(jn(v)); } JW& t(const char* key, const std::string& v) { return k(key).raw(jesc(v)); } JW& b(const char* key, bool v) { return k(key).raw(v ? "true" : "false"); }
  JW& raw(const std::string& r) { s += r; return *this; } std::string done() { return s + "}"; } };
