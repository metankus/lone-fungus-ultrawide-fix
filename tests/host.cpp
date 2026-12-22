// Offline test: loads the game's exe as data+code (no imports, no entry point), installs the mod's hooks on it and calls the
// exe's own functions on fake runtime structures. The game is not started. Build + run: tests\host.bat
#include "../src/ultrawide.h"
#include "../src/log.h"
#include <cstdio>
#include <cmath>
Config g_cfg; wchar_t g_gameDir[MAX_PATH]; uint8_t* g_testBase;
bool SimHas(const char*) { return false; } const char* HudModeName() { return "?"; } void ConfigPoll() {} void CrashFilterRearm() {} void DebugStart() {}
bool TestArmFirstScroll(); void TestMask(bool);
static int fails = 0, checks = 0;
#define CHECK(n, got, want) do { double g_ = (double)(got), w_ = (double)(want); checks++; bool k = fabs(g_ - w_) < 0.0006; if (!k) fails++; printf("%s %-58s %g (want %g)\n", k ? "ok  " : "FAIL", n, g_, w_); } while (0)
static uint8_t* VA(uint32_t v) { return g_testBase + (v - 0x400000); }
struct Call187 { int n; int x, y; float sx, sy; } c187; struct Call82 { int n, l, t, r, b; } c82; static int n74, x74;
static int __stdcall F187(void*, void*, int x, int y, int, float sx, float sy, int, float, int) { c187 = { c187.n + 1, x, y, sx, sy }; return 0; }
static int __stdcall F82(void*, void*, int l, int t, int r, int b) { c82 = { c82.n + 1, l, t, r, b }; return 0; }
static void* __stdcall F74(void*, int x, int, int, int, int, int, int, void*) { n74++; x74 = x; return (void*)0x1234; }
static int __stdcall F83(void*, void*, int, int) { return 0; }
static int __stdcall F1(void*) { return 0; }
static void Unlock(void* p, int n) { DWORD o; VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &o); }
static uint8_t app[0x500], frame[0xa00], rh[0x1400], oi[0x30 * 4], obj[4][0x400], ocd[0x100], layers[0x60 * 2], expr[32]; static void* list[16]; static void* win = 0;
static HWND wnd;
static int StartFrame(int room, int w, int h, int cxW, int cyW, int* outW) {
    memset(frame, 0, sizeof frame); At<int>(frame, 0) = w; At<int>(frame, 4) = h; At<int>(app, 0x1ec) = room;
    At<int>(frame, 0x2c) = 2; At<void*>(frame, 0x30) = layers;
    int s = cxW < w ? cxW : w, d = cyW < h ? cyW : h; uint8_t* f = VA(0x4082e1); int resW, resH; uint8_t *a = app, *r = frame;
    __asm { push ebx
        push esi
        push edi
        mov ebx, a
        mov edx, r
        mov esi, s
        mov edi, d
        xor ecx, ecx
        mov eax, f
        call eax
        mov resW, esi
        mov resH, edi
        pop edi
        pop esi
        pop ebx }
    *outW = resW; memset(rh, 0, sizeof rh);
    At<void*>(rh, 0) = win; At<void*>(rh, 0x1c) = frame; At<int>(rh, 0xb0) = At<int>(frame, 0x1c); At<int>(rh, 0x19c) = resW; At<int>(rh, 0x1a0) = resH; At<int>(rh, 0xa8) = w; At<int>(rh, 0xac) = h;
    At<void*>(rh, 0x1278) = list; At<int>(rh, 0x3c) = 4; At<void*>(rh, 0x534) = expr; return resH;
}
static void Obj(int i, int type, int handle, int x, int y, unsigned fl, int layer) {
    uint8_t* o = obj[i]; memset(o, 0, sizeof obj[i]); At<void*>(o, 8) = rh; At<void*>(o, 0xc) = o; At<int16_t>(o, 0x18) = type; At<uint16_t>(o, 0x12) = handle; At<void*>(o, 0x44) = ocd; At<int>(o, 0x4c) = x; At<int>(o, 0x54) = y;
    At<int>(o, 0x60) = 640; At<int>(o, 0x64) = 360; At<unsigned>(o, 0x78) = fl; At<int>(o, 0x84) = layer; At<int>(o, 0xbc) = 0x130; At<float>(o, 0xe0) = At<float>(o, 0xe4) = 1; At<void*>(o, 0xd4) = (void*)0x1234;
    At<void*>(o, 0x8c) = At<void*>(o, 0x90) = VA(type == 2 ? 0x40e560 : 0x40e5f0); list[i * 2] = o;
}
static __declspec(noinline) void C(int x, int y, int layer, unsigned fl) {
    void* t = VA(0x43c640);
    __asm {
        push fl
        push layer
        mov ecx, x
        mov edx, y
        call t
        add esp, 8
    }
}
typedef void(__cdecl* TV)(); typedef int(__stdcall* TD)(void*); typedef void(__fastcall* TS)(int, int); typedef int(__fastcall* TN)(void*, int);
static LONG WINAPI Crash(EXCEPTION_POINTERS* e) { printf("CRASH %08lX at %p (exe va %X) read %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, (unsigned)((uint8_t*)e->ExceptionRecord->ExceptionAddress - g_testBase + 0x400000), (void*)e->ExceptionRecord->ExceptionInformation[1]); ExitProcess(3); }
int wmain(int c, wchar_t** v) {
    setvbuf(stdout, nullptr, _IONBF, 0); SetUnhandledExceptionFilter(Crash);
    g_testBase = (uint8_t*)LoadLibraryExW(v[1], nullptr, DONT_RESOLVE_DLL_REFERENCES); if (!g_testBase) { printf("load failed %lu\n", GetLastError()); return 2; }
    printf("exe loaded at %p\n", g_testBase); LogOpen(v[2]);
    CHECK("InstallMod", InstallMod(), 1);
    wnd = CreateWindowExW(0, L"STATIC", L"t", WS_POPUP, 0, 0, 3440, 1440, 0, 0, 0, 0); SetWindowPos(wnd, 0, 0, 0, 3440, 1440, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING);
    Unlock(VA(0x49d000), 0x2000);
    At<void*>(VA(0x49e5d4), 0) = app; At<void*>(VA(0x49e5d8), 0) = frame; At<void*>(VA(0x49e5dc), 0) = rh; At<HWND>(VA(0x49e5b0), 0) = wnd; At<int>(VA(0x49e5bc), 0) = 0;
    At<void*>(VA(0x49d5cc), 0) = (void*)F187; At<void*>(VA(0x49d5d0), 0) = (void*)F82;
    // imports used by "new sprite" (#74, #83) and "scroll" (#59): slot = operand of the call instructions in the exe
    auto slot = [&](uint32_t va) { uint8_t* p = VA(va); return p[0] == 0xff && p[1] == 0x15 ? *(void***)(p + 2) : nullptr; };
    uint8_t* z = VA(0x4082ed); Unlock(z, 8); z[0] = 0xC3;            // StartFrame returns right after the stored size
    const wchar_t* names[4] = { L"BlackSCREEN", L"player_mp_counter", L"Something", L"current_frame_number" };
    At<int>(app, 0x190) = 4; At<void*>(app, 0x400) = oi; for (int i = 0; i < 4; i++) { At<uint16_t>(oi + i * 0x30, 0) = 100 + i; At<int16_t>(oi + i * 0x30, 2) = i % 2 ? 7 : 2; At<const wchar_t*>(oi + i * 0x30, 0x10) = names[i]; }
    At<uint16_t>(app, 0x14) = 0xa498; At<int16_t>(app, 0x1c) = 640; At<int16_t>(app, 0x1e) = 360;
    *(unsigned*)(layers + 0x60 + 0x2c) = 3; *(float*)(layers + 0x60 + 0x30) = 0.5f; *(float*)(layers + 0x60 + 0x34) = 1;
    RECT rc; GetClientRect(wnd, &rc); CHECK("test window width", rc.right, 3440); CHECK("test window height", rc.bottom, 1440);
    int w, h;
    h = StartFrame(10, 2000, 800, 640, 360, &w); CHECK("big room: view width", w, 860); CHECK("view height", h, 360); CHECK("stored width", At<int>(frame, 0x958), 860);
    CHECK("start scroll", At<int>(frame, 0x1c), -110); CHECK("last scroll", At<int>(frame, 0x24), -110); CHECK("keep-aspect flag", At<uint16_t>(app, 0x14), 0xa49c); CHECK("margin", g_uw.margin, 110); CHECK("hud shift", g_uw.hudShift, 55);
    TV L = (TV)VA(0x43ddb0), R = (TV)VA(0x43ddf0); auto val = [&](TV f) { f(); return At<int>(expr, 8); };
    CHECK("left edge before the first scroll", val(L), 0); CHECK("right edge before the first scroll", val(R), 640);
    At<int>(rh, 0xb0) = 500; CHECK("left edge at 500", val(L), 610); CHECK("right edge at 500", val(R), 1250); At<uint8_t>(rh, 0x1a7) = 1; At<int>(rh, 0x190) = 1140; CHECK("left edge, pending scroll", val(L), 1250); CHECK("right edge, pending scroll", val(R), 1890); At<uint8_t>(rh, 0x1a7) = 0;
    // draw
    At<int>(rh, 0xb0) = 500; TD A = (TD)VA(0x40e560), O = (TD)VA(0x40e5f0);
    Obj(0, 2, 100, 610, 0, 0x4eb34, 0); A(obj[0]); CHECK("overlay x", c187.x, 0); CHECK("overlay scale x", c187.sx, 1.34375); CHECK("overlay scale y", c187.sy, 1); CHECK("overlay pos restored", At<int>(obj[0], 0x4c), 610); CHECK("overlay scale restored", At<float>(obj[0], 0xe0), 1);
    Obj(2, 2, 102, 700, 50, 0x4eb34, 0); A(obj[2]); CHECK("other object x", c187.x, 200); CHECK("other scale", c187.sx, 1);
    Obj(1, 7, 101, 626, 39, 0x5eb14, 0); void* t7 = At<void*>(VA(0x49d034), 28); At<void*>(VA(0x49d034), 28) = 0; O(obj[1]); CHECK("hud counter left", c82.l, 71); CHECK("hud counter right", c82.r, 711); CHECK("hud pos restored", At<int>(obj[1], 0x4c), 626);
    Obj(3, 7, 103, 1241, 352, 0x5eb14, 0); O(obj[3]); CHECK("right hud", c82.l, 631 + 110 + 55); At<void*>(VA(0x49d034), 28) = t7;
    // new sprite: vanilla creates at the object's place, the mod places it at once
    int found = 0; for (uint32_t a = 0x40ddd0; a < 0x40df3e; a++) if (void** s = slot(a)) { found++; if (found == 1) *s = (void*)F74; else *s = (void*)F83; }
    // the first call is #74 or #81 depending on the code order: check with the active object only
    printf("     calls in new sprite: %d\n", found); 
    // scroll
    for (uint32_t a = 0x427380; a < 0x427680; a++) if (void** s = slot(a)) *s = (void*)F1;
    auto scroll = [&](int room, int rw, int to) { StartFrame(room, rw, 800, 640, 360, &w); Obj(0, 2, 102, 300, 100, 0x4e334, 1); Obj(1, 7, 101, 16, 39, 0x5eb14, 0); Obj(2, 2, 102, 700, 50, 0x4e334, 0); Obj(3, 2, 102, 16, 39, 0x4eb34, 1);
        __try { TestArmFirstScroll(); } __except (1) {} ((TS)VA(0x427380))(to, 0); };
    scroll(10, 2000, 390); CHECK("parallax object on screen = x0 - coef*scroll", At<int>(obj[0], 0x4c) - 390, 300 - 195); CHECK("hud on screen", At<int>(obj[1], 0x4c) - 390, 126); CHECK("world object stays", At<int>(obj[2], 0x4c), 700); CHECK("pinned object on a parallax layer", At<int>(obj[3], 0x4c) - 390, 126);
    ((TS)VA(0x427380))(501, 0); CHECK("second scroll: parallax", At<int>(obj[0], 0x4c) - 501, 300 - 250); CHECK("second scroll: hud", At<int>(obj[1], 0x4c) - 501, 126);
    // other rooms and windows
    StartFrame(11, 700, 400, 640, 360, &w); CHECK("room 700: view", w, 700); CHECK("room 700: margin", g_uw.margin, 30);
    StartFrame(12, 640, 360, 640, 360, &w); CHECK("room 640: view", w, 640); CHECK("room 640: scroll", At<int>(frame, 0x1c), 0); CHECK("room 640 active", g_uw.active, 0);
    StartFrame(378, 1280, 360, 640, 360, &w); CHECK("final boss room: view", w, 640);
    // rooms narrower than the screen, with black sides inside the picture
    TestMask(true); 
    auto center = [&](int x, unsigned fl) { At<uint8_t>(rh, 0x28) = 4; At<uint8_t>(rh, 0x1a7) = 0; At<int>(rh, 0x190) = At<int>(rh, 0xb0); C(x, 180, -1, fl); return *(volatile int*)(rh + 0x190); };
    StartFrame(15, 800, 480, 640, 360, &w); CHECK("room 800: view", w, 860); CHECK("room 800: black sides", g_uw.strip, 30); CHECK("room 800: same HUD shift", g_uw.hudShift, 55); CHECK("room 800: camera left", center(50, 3), -30); CHECK("room 800: camera right", center(780, 3), -30);
    At<int>(rh, 0xb0) = -30; CHECK("room 800: camera stays", center(400, 3), -30); CHECK("room 800: no scroll asked", *(volatile uint8_t*)(rh + 0x1a7) & 1, 0); CHECK("room 800: left edge", val(L), 80); CHECK("room 800: right edge", val(R), 720);
    StartFrame(300, 640, 360, 640, 360, &w); CHECK("room 640: view", w, 860); CHECK("room 640: black sides", g_uw.strip, 110); CHECK("room 640: camera", center(320, 3), -110); CHECK("room 640: left edge", val(L), 0); CHECK("room 640: right edge", val(R), 640);
    StartFrame(378, 1280, 360, 640, 360, &w); CHECK("boss room: view", w, 860); CHECK("boss room: black sides", g_uw.strip, 110); CHECK("boss room: camera left", center(100, 3), -110); CHECK("boss room: camera middle", center(700, 3), 270); CHECK("boss room: camera right", center(1270, 3), 530); At<int>(rh, 0xb0) = 270; At<uint8_t>(rh, 0x1a7) = 0; CHECK("boss room: left edge", val(L), 380); CHECK("boss room: right edge", val(R), 1020);
    StartFrame(2, 640, 360, 640, 360, &w); CHECK("intro room: view", w, 640); StartFrame(381, 640, 3600, 640, 360, &w); CHECK("ending: view", w, 640); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("wide room: no black sides", g_uw.strip, 0); CHECK("wide room: camera right", center(1990, 3), 1140);
    TestMask(false);
    auto size = [&](int x, int y) { SetWindowPos(wnd, 0, 0, 0, x, y, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING); };
    size(1920, 1080); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("16:9 window: view", w, 640); CHECK("16:9 window: flag back", At<uint16_t>(app, 0x14), 0xa498); CHECK("16:9 left edge at 500", (At<int>(rh, 0xb0) = 500, val(L)), 500); CHECK("16:9 right edge", val(R), 1140);
    Obj(0, 2, 100, 500, 0, 0x4eb34, 0); A(obj[0]); CHECK("16:9 overlay x", c187.x, 0); CHECK("16:9 overlay scale", c187.sx, 1);
    size(1920, 1200); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("16:10 window: view", w, 640);
    size(2560, 1080); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("2560x1080: view", w, 854); size(3840, 1600); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("3840x1600: view", w, 864);
    size(3440, 1440); StartFrame(10, 2000, 800, 640, 360, &w); size(3440, 0); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("minimized window keeps the shape", w, 860);
    g_cfg.enabled = false; size(3440, 1440); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("Enabled=0: view", w, 640); CHECK("Enabled=0: flag", At<uint16_t>(app, 0x14), 0xa498); g_cfg.enabled = true;
    g_cfg.hudPos = 1; StartFrame(10, 2000, 800, 640, 360, &w); CHECK("Hud=edges", g_uw.hudShift, 110); g_cfg.hudAspect = 2.0; HudRecalc(); CHECK("Hud=edges, HudAspect 2.0", g_uw.hudShift, 40); g_cfg.hudPos = 0; HudRecalc(); CHECK("Hud=center", g_uw.hudShift, 0); g_cfg.hudPos = 0.5; g_cfg.hudAspect = 0;
    size(5120, 1440); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("5120x1440: view", w, 1280); size(4800, 100); StartFrame(10, 2000, 800, 640, 360, &w); CHECK("48:1: view = room", w, 2000);
    printf("%d checks, %d failed\n", checks, fails); return fails ? 1 : 0;
}
