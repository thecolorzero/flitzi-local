// Flitzi Videomaschine – Kern (Windows, Direct3D 11)
// DeckLink-Eingänge direkt auf die Grafikkarte, Mischer auf der GPU, Ausgabe-Fenster auf Monitoren.
// Ein Render-Faden besitzt alles, was mit D3D und Fenstern zu tun hat; JavaScript schickt nur Befehle.
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace fz {

struct InputInfo { int index; std::string name; };
struct InputStatus { std::string status; std::string mode; int width = 0, height = 0; double fps = 0, rate = 0; uint64_t frames = 0; std::string error; };
struct MonitorInfo { int index; std::string name; int x, y, w, h; bool primary; };
struct Stats { double fps = 0, renderMs = 0, renderMsMax = 0; uint64_t ticks = 0, late = 0; int width = 0, height = 0; std::string gpu; int windows = 0; };

// Quellen: 0..N-1 = DeckLink-Eingang, SRC_BARS = Farbbalken (Test ohne Karte), SRC_BLACK = schwarz
const int SRC_BLACK = -1;
const int SRC_BARS = 1000;

enum Trans { CUT = 0, MIX = 1, WIPE = 2 };
enum Which { PROGRAM = 0, PREVIEW = 1, MULTI = 2 };

bool start(int w, int h, int fpsNum, int fpsDen, std::string& err);
void stop();
bool running();
std::vector<InputInfo> inputs();
bool openInput(int i, std::string& err);
void closeInput(int i);
InputStatus inputStatus(int i);
void setPreview(int src);
void take(int trans, double sec);          // Vorschau → Programm
void cut(int src);                         // direkt aufs Programm
int programSrc();
int previewSrc();
std::vector<MonitorInfo> monitors();
int openWindow(int monitor, int which);    // Vollbild auf Monitor, liefert id
void closeWindow(int id);
// kleines Vorschaubild (RGBA), which: -1 Programm, -2 Vorschau, >=0 Quelle
bool thumb(int which, int w, int h, std::vector<uint8_t>& out, int& ow, int& oh);
Stats stats();
std::string lastError();

// Monitor-Format (Auflösung + Bildrate) direkt aus Flitzi – vorübergehend, beim Beenden zurück
struct DispMode { int w = 0, h = 0, hz = 0; bool interlaced = false; };
std::vector<DispMode> displayModes(int monitor);
bool displayCurrent(int monitor, DispMode& out);
bool setDisplayMode(int monitor, int w, int h, int hz, std::string& err);
void resetDisplayMode(int monitor);
void resetAllDisplayModes();

}  // namespace fz
