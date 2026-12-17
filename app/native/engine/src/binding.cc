// Brücke Videomaschine ↔ JavaScript (N-API, ohne Zusatzbibliotheken)
#include <node_api.h>
#include <string>
#include <vector>
#include <cstring>
#include "engine.h"

namespace {
napi_value U(napi_env e) { napi_value v; napi_get_undefined(e, &v); return v; }
napi_value N(napi_env e, double d) { napi_value v; napi_create_double(e, d, &v); return v; }
napi_value S(napi_env e, const std::string& s) { napi_value v; napi_create_string_utf8(e, s.c_str(), s.size(), &v); return v; }
napi_value B(napi_env e, bool b) { napi_value v; napi_get_boolean(e, b, &v); return v; }
napi_value O(napi_env e) { napi_value v; napi_create_object(e, &v); return v; }
void set(napi_env e, napi_value o, const char* k, napi_value v) { napi_set_named_property(e, o, k, v); }
std::vector<napi_value> args(napi_env e, napi_callback_info i, size_t n) { std::vector<napi_value> a(n); size_t c = n; napi_get_cb_info(e, i, &c, a.data(), nullptr, nullptr); for (size_t k = c; k < n; k++) a[k] = U(e); return a; }
double num(napi_env e, napi_value v, double d) { napi_valuetype t; napi_typeof(e, v, &t); if (t != napi_number) return d; double r; napi_get_value_double(e, v, &r); return r; }
napi_value okErr(napi_env e, bool ok, const std::string& err) { napi_value o = O(e); set(e, o, "ok", B(e, ok)); if (!ok) set(e, o, "error", S(e, err)); return o; }

napi_value Start(napi_env e, napi_callback_info i) { auto a = args(e, i, 4); std::string err; bool ok = fz::start((int)num(e, a[0], 1920), (int)num(e, a[1], 1080), (int)num(e, a[2], 50), (int)num(e, a[3], 1), err); return okErr(e, ok, err); }
napi_value Stop(napi_env e, napi_callback_info) { fz::stop(); return U(e); }
napi_value Running(napi_env e, napi_callback_info) { return B(e, fz::running()); }
napi_value Inputs(napi_env e, napi_callback_info) { auto L = fz::inputs(); napi_value r; napi_create_array_with_length(e, L.size(), &r); for (size_t k = 0; k < L.size(); k++) { napi_value o = O(e); set(e, o, "i", N(e, L[k].index)); set(e, o, "name", S(e, L[k].name)); napi_set_element(e, r, (uint32_t)k, o); } return r; }
napi_value OpenInput(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); std::string err; bool ok = fz::openInput((int)num(e, a[0], -1), err); return okErr(e, ok, err); }
napi_value CloseInput(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::closeInput((int)num(e, a[0], -1)); return U(e); }
napi_value Status(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); auto s = fz::inputStatus((int)num(e, a[0], -1)); napi_value o = O(e);
  set(e, o, "status", S(e, s.status)); set(e, o, "mode", S(e, s.mode)); set(e, o, "width", N(e, s.width)); set(e, o, "height", N(e, s.height)); set(e, o, "fps", N(e, s.fps)); set(e, o, "rate", N(e, s.rate)); set(e, o, "frames", N(e, (double)s.frames)); if (!s.error.empty()) set(e, o, "error", S(e, s.error)); return o; }
napi_value SetPreview(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::setPreview((int)num(e, a[0], -1)); return U(e); }
napi_value Take(napi_env e, napi_callback_info i) { auto a = args(e, i, 2); fz::take((int)num(e, a[0], 0), num(e, a[1], 0)); return U(e); }
napi_value Cut(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::cut((int)num(e, a[0], -1)); return U(e); }
napi_value State(napi_env e, napi_callback_info) { napi_value o = O(e); set(e, o, "program", N(e, fz::programSrc())); set(e, o, "preview", N(e, fz::previewSrc())); return o; }
napi_value Monitors(napi_env e, napi_callback_info) { auto L = fz::monitors(); napi_value r; napi_create_array_with_length(e, L.size(), &r); for (size_t k = 0; k < L.size(); k++) { napi_value o = O(e); set(e, o, "i", N(e, L[k].index)); set(e, o, "name", S(e, L[k].name)); set(e, o, "x", N(e, L[k].x)); set(e, o, "y", N(e, L[k].y)); set(e, o, "w", N(e, L[k].w)); set(e, o, "h", N(e, L[k].h)); set(e, o, "primary", B(e, L[k].primary)); napi_set_element(e, r, (uint32_t)k, o); } return r; }
napi_value OpenWindow(napi_env e, napi_callback_info i) { auto a = args(e, i, 2); return N(e, fz::openWindow((int)num(e, a[0], 0), (int)num(e, a[1], 0))); }
napi_value CloseWindow(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::closeWindow((int)num(e, a[0], 0)); return U(e); }
napi_value Thumb(napi_env e, napi_callback_info i) { auto a = args(e, i, 3); std::vector<uint8_t> d; int w = 0, h = 0;
  if (!fz::thumb((int)num(e, a[0], -1), (int)num(e, a[1], 320), (int)num(e, a[2], 180), d, w, h)) { napi_value n; napi_get_null(e, &n); return n; }
  void* p = nullptr; napi_value ab; napi_create_arraybuffer(e, d.size(), &p, &ab); memcpy(p, d.data(), d.size()); napi_value ta; napi_create_typedarray(e, napi_uint8_clamped_array, d.size(), ab, 0, &ta);
  napi_value o = O(e); set(e, o, "w", N(e, w)); set(e, o, "h", N(e, h)); set(e, o, "data", ta); return o; }
napi_value Stats(napi_env e, napi_callback_info) { auto s = fz::stats(); napi_value o = O(e); set(e, o, "fps", N(e, s.fps)); set(e, o, "renderMs", N(e, s.renderMs)); set(e, o, "renderMsMax", N(e, s.renderMsMax)); set(e, o, "late", N(e, (double)s.late)); set(e, o, "ticks", N(e, (double)s.ticks)); set(e, o, "gpu", S(e, s.gpu)); set(e, o, "windows", N(e, s.windows)); set(e, o, "width", N(e, s.width)); set(e, o, "height", N(e, s.height)); return o; }
napi_value Err(napi_env e, napi_callback_info) { return S(e, fz::lastError()); }
napi_value Mode(napi_env e, const fz::DispMode& m) { napi_value o = O(e); set(e, o, "w", N(e, m.w)); set(e, o, "h", N(e, m.h)); set(e, o, "hz", N(e, m.hz)); set(e, o, "interlaced", B(e, m.interlaced)); return o; }
napi_value DModes(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); auto L = fz::displayModes((int)num(e, a[0], 0)); napi_value r; napi_create_array_with_length(e, L.size(), &r); for (size_t k = 0; k < L.size(); k++) napi_set_element(e, r, (uint32_t)k, Mode(e, L[k])); return r; }
napi_value DCur(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::DispMode m; if (!fz::displayCurrent((int)num(e, a[0], 0), m)) { napi_value n; napi_get_null(e, &n); return n; } return Mode(e, m); }
napi_value DSet(napi_env e, napi_callback_info i) { auto a = args(e, i, 4); std::string err; bool ok = fz::setDisplayMode((int)num(e, a[0], 0), (int)num(e, a[1], 0), (int)num(e, a[2], 0), (int)num(e, a[3], 0), err); return okErr(e, ok, err); }
napi_value DReset(napi_env e, napi_callback_info i) { auto a = args(e, i, 1); fz::resetDisplayMode((int)num(e, a[0], 0)); return U(e); }
napi_value DResetAll(napi_env e, napi_callback_info) { fz::resetAllDisplayModes(); return U(e); }

napi_value Init(napi_env e, napi_value exp) {
  struct F { const char* n; napi_callback f; } L[] = {{"start", Start}, {"stop", Stop}, {"running", Running}, {"inputs", Inputs}, {"openInput", OpenInput}, {"closeInput", CloseInput}, {"status", Status}, {"setPreview", SetPreview}, {"take", Take}, {"cut", Cut}, {"state", State}, {"monitors", Monitors}, {"openWindow", OpenWindow}, {"closeWindow", CloseWindow}, {"thumb", Thumb}, {"stats", Stats}, {"error", Err}, {"displayModes", DModes}, {"displayCurrent", DCur}, {"setDisplayMode", DSet}, {"resetDisplayMode", DReset}, {"resetAllDisplayModes", DResetAll}};
  for (auto& x : L) { napi_value fn; napi_create_function(e, x.n, NAPI_AUTO_LENGTH, x.f, nullptr, &fn); napi_set_named_property(e, exp, x.n, fn); }
  set(e, exp, "SRC_BARS", N(e, fz::SRC_BARS)); set(e, exp, "SRC_BLACK", N(e, fz::SRC_BLACK));
  return exp;
}
}  // namespace
NAPI_MODULE(NODE_GYP_MODULE_NAME, Init)
