// [Debug] Debug=1: test commands. Scripts write ultrawide_cmd.txt next to the exe; a timer on the game's main thread
// reads it every 100 ms, deletes it and runs it line by line:
//   state                      room, scroll position, window sizes
//   room <n>                   jump to room n (the runtime's own "jump to frame"; the game's own data stays as it is)
//   restart                    restart the room
//   pos <x> <y>, move <dx> <dy>   the player
//   near <object name>         the player next to the first instance of that object
//   find <object name>         list the instances (position in the room and on the screen, size, flags)
//   pinned                     every screen-pinned object that is visible in the side strips (audit)
//   order                      the sprites of the next picture in drawing order (layer, name, rectangle)
//   val <n> <value>            alterable value n of the player (10 = HP)
//   live <0|1>                 wide view off/on, from the next room on (then: restart)
//   fps [0|1], fpstrace [n]    120 FPS build: numbers since the last call / extra pictures off, on / log the next n pictures
//   hud <center|between|edges>, loghud <0|1>, cost, mark <text>, crash
#include "ultrawide.h"
#include "interp.h"
#include "log.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static wchar_t g_cmdPath[MAX_PATH];
static int g_cmdN = 0;

template <class F> static void EachObject(F f) {
    uint8_t* rh = Rh();
    if (!rh) return;
    int left = At<int>(rh, 0x3c);
    uint8_t** e = At<uint8_t**>(rh, 0x1278);
    for (int guard = 0; e && left > 0 && guard < 60000; e += 2, guard++) if (*e) { left--; if (!f(*e)) return; }
}
static uint8_t* FindObj(const wchar_t* name) {
    uint8_t* r = nullptr;
    EachObject([&](uint8_t* o) { const wchar_t* n = ObjName(At<uint16_t>(o, 0x12)); if (n && wcscmp(n, name) == 0) { r = o; return false; } return true; });
    return r;
}
static void PrintObj(const char* tag, uint8_t* o) {
    uint8_t* rh = Rh();
    const wchar_t* n = ObjName(At<uint16_t>(o, 0x12));
    int x = At<int>(o, 0x4c), y = At<int>(o, 0x54), wx = At<int>(rh, 0xb0), wy = At<int>(rh, 0xb4);
    LogLine("%s %ls type %d pos %d,%d screen %d,%d size %dx%d hot %d,%d scale %.2f layer %d flags %X sprite %s draw %X", tag, n ? n : L"?", At<int16_t>(o, 0x18), x, y,
        x - wx, y - wy, At<int>(o, 0x60), At<int>(o, 0x64), At<int>(o, 0x58), At<int>(o, 0x5c), At<int16_t>(o, 0x18) == 2 ? At<float>(o, 0xe0) : 1.0f,
        At<int>(o, 0x84), At<unsigned>(o, 0x78), At<void*>(o, 0xd4) ? "yes" : "no",
        (unsigned)(At<uint8_t*>(o, 0x8c) - (uint8_t*)GetModuleHandleW(nullptr)));
}
static bool Jump(int room, const char* what) {
    uint8_t* rh = Rh();
    if (!rh) return false;
    if (room < 0) At<uint16_t>(rh, 0x30) = 101;                                    // restart the room
    else { At<int>(rh, 0x38) = room | 0x8000; At<uint16_t>(rh, 0x30) = 3; }       // jump to a room
    LogLine("cmd: %s", what);
    return true;
}
static void PrintState() {
    uint8_t* rh = Rh();
    if (!rh) { LogLine("cmd: state: no room"); return; }
    uint8_t* p = FindObj(L"PLAYER");
    RECT a = {}, b = {};
    HWND edit = At<HWND>(rh, 0xc), mainw = At<HWND>(rh, 0x10);
    GetClientRect(mainw, &a);
    GetWindowRect(edit, &b);
    MapWindowPoints(nullptr, mainw, (POINT*)&b, 2);
    LogLine("cmd: state room %d %dx%d view %dx%d (real %dx%d) margin %d hud %d scroll %d,%d player %d,%d window %ldx%ld picture %ld,%ld %ldx%ld objects %d", g_uw.room,
        g_uw.roomW, g_uw.roomH, g_uw.viewW, g_uw.viewH, At<int>(rh, 0x19c), At<int>(rh, 0x1a0), g_uw.margin, g_uw.hudShift, At<int>(rh, 0xb0), At<int>(rh, 0xb4),
        p ? At<int>(p, 0x4c) : -1, p ? At<int>(p, 0x54) : -1, a.right, a.bottom, b.left, b.top, b.right - b.left, b.bottom - b.top, At<int>(rh, 0x3c));
}
static void PrintCost() {
    static long long lastT = 0; static unsigned lastC = 0; static ULONGLONG last = GetTickCount64();
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    ULONGLONG now = GetTickCount64();
    double s = (now - last) / 1000.0;
    if (s > 0) LogLine("cost: %.4f ms of mod code per second, %.0f sprites handled per second", (g_modTicks - lastT) * 1000.0 / f.QuadPart / s, (g_drawCalls - lastC) / s);
    last = now; lastT = g_modTicks; lastC = g_drawCalls;
}

static void RunLine(char* p) {
    p[strcspn(p, "\r\n")] = 0;
    char c[32] = "", rest[256] = "";
    if (sscanf(p, "%31s %255[^\n]", c, rest) < 1) return;
    auto is = [&](const char* s) { return _stricmp(c, s) == 0; };
    wchar_t name[256];
    MultiByteToWideChar(CP_UTF8, 0, rest, -1, name, 256);
    int a = 0, b = 0;
    int nums = sscanf(rest, "%d %d", &a, &b);
    bool ok = true;
    if (is("state")) PrintState();
    else if (is("room")) ok = nums >= 1 && a >= 0 && a < 454 && Jump(a, p);
    else if (is("restart")) ok = Jump(-1, p);
    else if (is("pos") || is("move")) {
        uint8_t* o = FindObj(L"PLAYER");
        if (o && nums == 2) { bool mv = is("move"); At<int>(o, 0x4c) = mv ? At<int>(o, 0x4c) + a : a; At<int>(o, 0x54) = mv ? At<int>(o, 0x54) + b : b; PrintObj("cmd: player", o); }
        else ok = false;
    } else if (is("near")) {
        uint8_t *o = FindObj(L"PLAYER"), *t = FindObj(name);
        if (o && t) { At<int>(o, 0x4c) = At<int>(t, 0x4c) - 24; At<int>(o, 0x54) = At<int>(t, 0x54); PrintObj("cmd: near", t); }
        else ok = false;
    } else if (is("find")) {
        int n = 0;
        EachObject([&](uint8_t* o) { const wchar_t* w = ObjName(At<uint16_t>(o, 0x12)); if (w && wcscmp(w, name) == 0 && n++ < 20) PrintObj("cmd: find", o); return true; });
        ok = n > 0;
    } else if (is("pinned")) {
        int n = 0;
        EachObject([&](uint8_t* o) {
            if (!(At<unsigned>(o, 0x78) & 0x800) || !At<void*>(o, 0xd4)) return true;
            int l = At<int>(o, 0x4c) - At<int>(Rh(), 0xb0) - At<int>(o, 0x58), t = At<int>(o, 0x54) - At<int>(Rh(), 0xb4) - At<int>(o, 0x5c), r = l + At<int>(o, 0x60), d = t + At<int>(o, 0x64);
            bool side = (l < g_uw.margin && r > 0) || (r > g_uw.viewW - g_uw.margin && l < g_uw.viewW);
            if (side && d > 0 && t < g_uw.viewH && n++ < 60) PrintObj("side", o);
            return true;
        });
        LogLine("cmd: pinned %d in the side strips", n);
    } else if (is("live")) { g_live = a != 0; LogLine("cmd: live %d (from the next room)", g_live); }
    else if (is("hud")) { g_cfg.hudPos = !_stricmp(rest, "edges") ? 1 : !_stricmp(rest, "center") ? 0 : 0.5; HudRecalc(); LogLine("cmd: hud %s shift %d", HudModeName(), g_uw.hudShift); }
    else if (is("val")) {      // val <n> <value>: alterable value of the player (10 = HP)
        uint8_t* o = FindObj(L"PLAYER");
        int off = o ? At<int>(o, 0x80) : 0;
        uint8_t* v = off ? At<uint8_t*>(o, off) : nullptr;
        if (v && nums == 2 && a >= 0 && a < 26) { LogLine("cmd: player value %d: type %d, %d -> %d", a, At<int>(v, a * 16), At<int>(v, a * 16 + 8), b); At<int>(v, a * 16) = 0; At<int>(v, a * 16 + 8) = b; }
        else ok = false;
    }
    else if (is("order")) { g_dumpOrder = true; }
    else if (is("loghud")) g_cfg.logHud = a != 0;
    else if (is("cost")) PrintCost();
#ifdef LF_FPS
    else if (is("fps") || is("fpstrace")) InterpCommand(c, a, nums);
#endif
    else if (is("mark")) LogLine("mark: %s", rest);
    else if (is("crash")) { extern bool g_crashNow; LogLine("cmd: injected crash at the next scroll"); g_crashNow = true; Jump(-1, "restart"); }
    else ok = false;
    LogLine("CMD %d %s %s", ++g_cmdN, p, ok ? "OK" : "FAIL");
}

static void CALLBACK Tick(HWND, UINT, UINT_PTR, DWORD) {
    if (GetFileAttributesW(g_cmdPath) == INVALID_FILE_ATTRIBUTES) return;
    FILE* f = _wfopen(g_cmdPath, L"rb");
    if (!f) return;
    std::vector<std::string> lines;
    char buf[512];
    while (fgets(buf, sizeof buf, f)) lines.push_back(buf);
    fclose(f);
    DeleteFileW(g_cmdPath);
    for (auto& l : lines) RunLine(&l[0]);
}

void DebugStart() {
    static bool done = false;
    if (done) return;
    done = true;
    lstrcpyW(g_cmdPath, g_gameDir);
    lstrcatW(g_cmdPath, L"ultrawide_cmd.txt");
    DeleteFileW(g_cmdPath);
    LogLine("debug commands %s", SetTimer(nullptr, 0, 100, Tick) ? "on" : "FAILED (no timer)");
}
