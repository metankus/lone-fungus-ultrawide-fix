#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

#define UW_VERSION "1.1.1"

struct Config {
    bool enabled = true, log = true, debug = false, logHud = false;
    double hudPos = 0.5;      // 0 = center, 0.5 = between, 1 = edges
    double hudAspect = 0;     // 0 = the whole view
    int fps = 0;              // 120 = a second picture between two steps of the game (interp.cpp)
    std::string simulate;
};
extern Config g_cfg;
extern wchar_t g_gameDir[MAX_PATH];
bool SimHas(const char* what);
const char* HudModeName();
void ConfigPoll();
void CrashFilterRearm();

// What the mod does with an object, by its name in the game data.
enum ObjClass : uint8_t { OC_NONE = 0, OC_WIDE, OC_HUD_LEFT, OC_HUD_RIGHT, OC_PARKED, OC_FILL, OC_SHADE, OC_MIRROR };

struct State {
    bool active = false;      // this room is shown wider than 640
    int margin = 0;           // game pixels added on each side
    int viewW = 0, viewH = 0; // size of the room picture
    double scale = 1;         // viewW / original width
    int room = -1, roomW = 0, roomH = 0;
    int hudShift = 0;
    int strip = 0;            // black sides inside the picture (rooms narrower than the screen): the HUD keeps its place on them
};
extern State g_uw;
extern bool g_live;           // debug: wide view on/off from the next room on

template <class T> inline T& At(void* p, int off) { return *(T*)((uint8_t*)p + off); }
uint8_t* App();
uint8_t* Frame();
uint8_t* Rh();
const wchar_t* ObjName(int handle);
void HudRecalc();
bool InstallMod();            // false: nothing was changed

extern bool g_dumpOrder;      // debug: log the sprites of the next picture in drawing order
void DebugStart();            // timer for the command file (main thread)
extern bool g_timing;
extern long long g_modTicks;
extern unsigned g_drawCalls;
