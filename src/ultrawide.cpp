// Lone Fungus (Clickteam Fusion 2.5, build 295, x86) - wide view.
// The runtime creates one 640x360 picture per room and stretches it into the "edit window". The mod
//   1. makes that picture as wide as the screen's aspect ratio when a room starts (never wider than the room),
//   2. starts the room's scroll position at -margin, so everything pinned to the screen (HUD, menus) sits in the
//      centered 640x360 area, and keeps the "left/right edge of the screen" expressions of the game's events on it,
//   3. draws full-screen effects over the full width and moves the HUD outwards (only while drawing: the positions
//      the game's events see never change),
//   4. shows rooms narrower than the screen in a picture of the full width too, with black sides drawn under the HUD,
//      so the HUD has the same place in every room,
//   5. lets the runtime keep the aspect ratio of the picture (its own option), so nothing is stretched.
#include "ultrawide.h"
#include "interp.h"
#include "log.h"
#include <cmath>
#include <cstring>
#include <vector>

#ifdef UW_HOST_TEST
extern uint8_t* g_testBase;
#endif
State g_uw;
bool g_live = true;
bool g_timing = false;
long long g_modTicks = 0;
unsigned g_drawCalls = 0;

static uint8_t* g_base = nullptr;           // exe image base; the addresses below are for the preferred base 0x400000
static inline uint8_t* VA(uint32_t va) { return g_base + (va - 0x400000); }
uint8_t* App() { return *(uint8_t**)VA(0x49e5d4); }
uint8_t* Frame() { return *(uint8_t**)VA(0x49e5d8); }
uint8_t* Rh() { return *(uint8_t**)VA(0x49e5dc); }
static HWND MainWnd() { return *(HWND*)VA(0x49e5b0); }

// ---- offsets in the runtime's structures
enum {
    APP_FLAGS = 0x14, APP_CX = 0x1c, APP_CY = 0x1e, APP_OICOUNT = 0x190, APP_PARENT = 0x1a8, APP_ROOM = 0x1ec, APP_OI = 0x400, OI_STRIDE = 0x30, OI_NAME = 0x10,
    FR_W = 0x00, FR_H = 0x04, FR_FLAGS = 0x0c, FR_X = 0x1c, FR_LASTX = 0x24, FR_LAYERS = 0x2c, FR_LAYER = 0x30, LAYER_STRIDE = 0x60, LY_FLAGS = 0x2c, LY_XCOEF = 0x30, RH_FLAGS = 0x28,
    RH_COUNT = 0x3c, RH_ROOMW = 0xa8, RH_WINX = 0xb0, RH_NEXTX = 0x190, RH_WINW = 0x19c, RH_SCROLL = 0x1a7, RH_EXPR = 0x52c, RH_RESULTS = 0x534, RH_OBJECTS = 0x1278,
    OB_RH = 0x08, OB_OI = 0x12, OB_X = 0x4c, OB_FLAGS = 0x78, OB_LAYER = 0x84, OB_DRAW = 0x8c, OB_SPRITE = 0xd4, OB_SCALEX = 0xe0,
};
static const uint16_t GA_KEEPASPECT = 4;
static const uint32_t OEF_SCREENPINNED = 0x800;

// ---- objects by name
struct NameRule { const wchar_t* name; ObjClass cls; };
static const NameRule kRules[] = {
    { L"BlackSCREEN", OC_WIDE }, { L"CRT_screen", OC_WIDE }, { L"FULLSCREENeffect", OC_WIDE }, { L"FULLSCREENeffect 2", OC_WIDE },
    { L"Svartrunt", OC_WIDE }, { L"shade", OC_WIDE }, { L"boss_fade", OC_WIDE }, { L"fx_boss_rush_effect", OC_WIDE },
    { L"flash_screen_white", OC_WIDE }, { L"saving_screen_effect", OC_WIDE }, { L"projection_layer", OC_WIDE },
    { L"player_mp_counter", OC_HUD_LEFT }, { L"player_MP_bar", OC_HUD_LEFT }, { L"Lives", OC_HUD_LEFT }, { L"BackgroundLives", OC_HUD_LEFT },
    { L"ShieldCap1", OC_HUD_LEFT }, { L"ShieldCap2", OC_HUD_LEFT }, { L"ShieldCap3", OC_HUD_LEFT }, { L"JumpCheck", OC_HUD_LEFT },
    { L"Manaslash", OC_HUD_LEFT }, { L"SHOWITEM", OC_HUD_LEFT },
    { L"spell_how_many_counter", OC_HUD_LEFT },
    { L"MENU", OC_FILL }, { L"MapBackdrop", OC_FILL }, { L"ASSIST Mode", OC_FILL }, { L"boss_title", OC_SHADE }, { L"Deathscreen", OC_SHADE }, { L"description_background", OC_SHADE },
    { L"statue_screen", OC_SHADE }, { L"dialogue_BOX_", OC_SHADE }, { L"SETTINGSMENU", OC_MIRROR },
    { L"UI_enemy_name_shower", OC_HUD_RIGHT }, { L"current_frame_number", OC_HUD_RIGHT },
    { L"difficulty_settings", OC_PARKED },   // only stores values; parked right of the original picture
};
static uint8_t g_cls[65536];
static bool g_clsDone = false;
static uint16_t g_hudHandle[8];             // "player_mp_counter" (several objects have this name): on the "gui" layer of every room with a HUD
static int g_hudHandles = 0;

const wchar_t* ObjName(int handle) {
    uint8_t* app = App();
    if (!app) return nullptr;
    int n = At<int>(app, APP_OICOUNT);
    uint8_t* e = At<uint8_t*>(app, APP_OI);
    if (!e) return nullptr;
    for (int i = 0; i < n; i++, e += OI_STRIDE)
        if (At<uint16_t>(e, 0) == handle) return At<const wchar_t*>(e, OI_NAME);
    return nullptr;
}

static void ClassifyObjects(uint8_t* app) {
    int n = At<int>(app, APP_OICOUNT), used = 0;
    unsigned long long seen = 0;
    uint8_t* e = At<uint8_t*>(app, APP_OI);
    if (!e || n <= 0 || n > 65535) { LogLine("NOT hooked: object list (count %d)", n); return; }
    for (int i = 0; i < n; i++, e += OI_STRIDE) {
        if (At<int16_t>(e, 2) < 2) continue;                // backdrops
        const wchar_t* name = At<const wchar_t*>(e, OI_NAME);
        if (!name) continue;
        for (unsigned k = 0; k < _countof(kRules); k++)
            if (wcscmp(name, kRules[k].name) == 0) { g_cls[At<uint16_t>(e, 0)] = kRules[k].cls; seen |= 1ull << k; used++; break; }
        if (g_hudHandles < 8 && wcscmp(name, L"player_mp_counter") == 0) g_hudHandle[g_hudHandles++] = At<uint16_t>(e, 0);
    }
    int names = 0;
    for (unsigned k = 0; k < _countof(kRules); k++) {
        if (seen & (1ull << k)) names++;
        else LogLine("object not found: %ls", kRules[k].name);
    }
    LogLine("SELFTEST objects: %d in the game, %d handled, %d/%u names found", n, used, names, (unsigned)_countof(kRules));
    g_clsDone = true;
}

// ---- rooms that stay 640 wide: the final boss's attacks come from the edges of the original picture
struct RoomRule { int index, w, h; };
static const RoomRule kNarrow[] = { { 378, 1280, 360 }, { 380, 1280, 360 } };
// Title, save slots, intro, endings and the "Game Over" room have no HUD: they stay as they are.
static bool HasHud(int room) { return room >= 4 && room <= 450 && room != 381 && room != 384; }

void HudRecalc() {
    double avail = g_uw.margin;
    if (g_cfg.hudAspect > 0) {
        avail = (g_uw.viewH * g_cfg.hudAspect - (g_uw.viewW - 2 * g_uw.margin)) / 2;
        if (avail < 0) avail = 0;
        if (avail > g_uw.margin) avail = g_uw.margin;
    }
    g_uw.hudShift = (int)floor(avail * g_cfg.hudPos + 0.5);
}

static bool g_firstScroll = false;          // the room has not scrolled yet
static bool g_maskOk = false;               // the black sides can be drawn (hooks in MMFS2.dll)
static bool g_setAspect = false;            // the keep-aspect option was turned on by the mod

// StartFrame, right before the picture size (esi x edi) is stored in the room (edx) and the picture is created.
static void CALLBACK Housekeeping(HWND, UINT, UINT_PTR, DWORD) { ConfigPoll(); CrashFilterRearm(); }
struct Regs { uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax; };
static void InstallFill();
static void InstallFps();
static void RoomStart(Regs* r) {
    uint8_t* app = (uint8_t*)r->ebx;
    uint8_t* fr = (uint8_t*)r->edx;
    if (!app || !fr || At<void*>(app, APP_PARENT)) return;  // sub-application
    if (!g_clsDone) ClassifyObjects(app);
    InstallFill();
    InstallFps();
    if (g_cfg.debug) DebugStart();
    static bool timer = false;      // the ini and the crash handler are looked after on the game's main thread
    if (!timer) timer = SetTimer(nullptr, 0, 2000, Housekeeping) != 0;
    Housekeeping(nullptr, 0, 0, 0);

    int baseW = (int)r->esi, h = (int)r->edi, roomW = At<int>(fr, FR_W);
    g_uw = State();
    g_uw.room = At<int>(app, APP_ROOM);
    g_uw.roomW = roomW; g_uw.roomH = At<int>(fr, FR_H);
    g_uw.viewW = baseW; g_uw.viewH = h;
    g_firstScroll = false;

    RECT rc = {};
    GetClientRect(MainWnd(), &rc);
    double cx = At<int16_t>(app, APP_CX), cy = At<int16_t>(app, APP_CY);
    static double lastAspect = 0;           // a minimized window has no size: keep the shape it had
    double aspect = rc.bottom > 0 && !IsIconic(MainWnd()) ? (double)rc.right / rc.bottom : lastAspect;
    lastAspect = aspect;
    const char* why = "";
    bool wide = g_cfg.enabled && g_live && cy > 0 && aspect > cx / cy + 0.02;
    if (!wide) why = "window not wider than the game";
    uint16_t& ga = At<uint16_t>(app, APP_FLAGS);
    if (wide && !(ga & GA_KEEPASPECT)) { ga |= GA_KEEPASPECT; g_setAspect = true; }
    if (!wide && g_setAspect) { ga &= ~GA_KEEPASPECT; g_setAspect = false; }

    if (wide) {
        int want = (int)(h * aspect / 2 + 0.5) * 2;       // even, so the margins are whole pixels
        int vis = want;                                   // part of the picture that shows the room
        if (vis > (roomW & ~1)) vis = roomW & ~1;
        for (auto& n : kNarrow) if (n.index == g_uw.room && n.w == roomW && n.h == g_uw.roomH) { vis = baseW; why = "kept at the original width"; }
        if (vis < want && vis >= baseW && g_maskOk && HasHud(g_uw.room)) g_uw.strip = (want - vis) / 2;
        else want = vis;
        if ((At<uint32_t>(fr, FR_FLAGS) & 0x100) || baseW != (roomW < (int)cx ? roomW : (int)cx)) { want = baseW; g_uw.strip = 0; why = "unusual room size mode"; }
        if (want > baseW) {
            g_uw.active = true;
            g_uw.viewW = want;
            g_uw.margin = (want - baseW) / 2;
            g_uw.scale = (double)want / baseW;
            r->esi = want;
            At<int>(fr, FR_X) = At<int>(fr, FR_LASTX) = -g_uw.margin;
        } else if (!*why) why = "room not wider than the original picture";
    }
    HudRecalc();
    InterpRoomStart(g_uw.viewW, g_uw.viewH, MainWnd());
    LogLine("room %d %dx%d: view %dx%d margin %d hud %d black sides %d, window %ldx%ld%s%s", g_uw.room, g_uw.roomW, g_uw.roomH, g_uw.viewW, g_uw.viewH,
        g_uw.margin, g_uw.hudShift, g_uw.strip, rc.right, rc.bottom, *why ? ", " : "", why);
}
static void __cdecl OnRoomStart(Regs* r) {
    uint32_t esi = r->esi;
    __try { RoomStart(r); }
    __except (EXCEPTION_EXECUTE_HANDLER) { r->esi = esi; g_uw = State(); LogLine("ERR room start failed, original view"); }
}
static uint8_t* g_roomStartBack = nullptr;
static __declspec(naked) void StubRoomStart() {
    __asm {
        pushfd
        pushad
        push esp
        call OnRoomStart
        add esp, 4
        popad
        popfd
        mov dword ptr [edx + 958h], esi     // the replaced instruction
        jmp dword ptr [g_roomStartBack]
    }
}

// The run header is created from the room's scroll position, at a room start and at "restart the room"
// (which zeroes the position again and does not go through StartFrame).
typedef int(__cdecl* TInitRun)();
static TInitRun o_InitRun;
static int __cdecl HkInitRun() {
    InterpReset();
    uint8_t* fr = Frame();
    if (fr && g_uw.active) {
        if (At<int>(fr, FR_X) == 0) At<int>(fr, FR_X) = At<int>(fr, FR_LASTX) = -g_uw.margin;
        g_firstScroll = true;
    }
    int rv = o_InitRun();
    // A room that is fully visible does not scroll sideways: without parallax its backdrops stay exactly on it.
    if (fr && g_uw.strip && g_uw.viewW - 2 * g_uw.strip >= (g_uw.roomW & ~1)) {
        uint8_t* ly = At<uint8_t*>(fr, FR_LAYER);
        for (int i = 0; ly && i < At<int>(fr, FR_LAYERS); i++) At<float>(ly + i * LAYER_STRIDE, LY_XCOEF) = 1.0f;
    }
    return rv;
}

// "Center the display at X, Y" and "set the scroll position" (one function). With black sides the runtime's limits
// (0 .. room - picture) are wrong: the limits of the visible part count.
// Compiler-made calling convention: x, y in ecx, edx, the rest on the stack, removed by the CALLER.
static void* o_Center;
static void CallCenter(int x, int y, int layer, unsigned flags) {
    __asm {
        push flags
        push layer
        mov ecx, x
        mov edx, y
        call o_Center
        add esp, 8
    }
}
static void __cdecl OnCenter(int x, int y, int layer, unsigned flags) {
    if (!g_uw.strip || !(flags & 1)) { CallCenter(x, y, layer, flags); return; }
    CallCenter(x, y, layer, flags & ~1u);
    uint8_t *rh = Rh(), *fr = Frame();
    int vis = g_uw.viewW - 2 * g_uw.strip, win = At<int>(rh, RH_WINX);
    float f = (float)(x - vis / 2);
    if (layer >= 0 && layer < At<int>(fr, FR_LAYERS)) {
        float c = At<float>(At<uint8_t*>(fr, FR_LAYER) + layer * LAYER_STRIDE, LY_XCOEF);
        if (c > 1.0f) f = (f - (win + g_uw.strip)) / c + (win + g_uw.strip);
    }
    int out = At<uint8_t>(rh, RH_FLAGS) & 4 ? 0 : 480;      // the room option "stay inside the room"
    int s = (int)f, hi = g_uw.roomW - vis + out;
    if (s > hi) s = hi;
    if (s < -out) s = -out;
    s -= g_uw.strip;
    if (s != win) { At<uint8_t>(rh, RH_SCROLL) |= 1; At<int>(rh, RH_NEXTX) = s; }
}
static __declspec(naked) void StubCenter() {
    __asm {
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        push edx
        push ecx
        call OnCenter
        add esp, 16
        ret
    }
}

// Scroll the room to (x, y). Objects move by the difference, backdrops are placed from the position itself. Coming
// from -margin instead of 0, objects on parallax layers would end up margin*(1-coef) right of their backdrops.
typedef void(__fastcall* TScroll)(int x, int y);
static TScroll o_Scroll;
static void FixParallax() {
    uint8_t *rh = Rh(), *fr = Frame();
    if (!rh || !fr || At<int>(rh, RH_WINX) != -g_uw.margin) return;
    int left = At<int>(rh, RH_COUNT), layers = At<int>(fr, FR_LAYERS), m = g_uw.margin;
    uint8_t** e = At<uint8_t**>(rh, RH_OBJECTS);
    uint8_t* ly = At<uint8_t*>(fr, FR_LAYER);
    for (; left > 0; e += 2) {
        uint8_t* o = *e;
        if (!o) continue;
        left--;
        if (At<uint32_t>(o, OB_FLAGS) & OEF_SCREENPINNED) continue;
        int k = At<int>(o, OB_LAYER);
        if (k < 0 || k >= layers) continue;
        uint8_t* l = ly + k * LAYER_STRIDE;
        if (At<uint32_t>(l, LY_FLAGS) & 1) At<int>(o, OB_X) -= m + (int)((float)-m * At<float>(l, LY_XCOEF));
    }
}
bool g_crashNow = false;                    // debug command "crash"; not in the timer, Windows swallows exceptions there
static void __fastcall HkScroll(int x, int y) {
    if (g_crashNow) *(volatile int*)nullptr = 1;
    if (g_firstScroll) {
        g_firstScroll = false;
        if (g_uw.active) FixParallax();
    }
    o_Scroll(x, y);
}

// "X left edge of the screen" / "X right edge" in the game's events: the original 640 wide picture in the middle.
static void ExprResult(uint8_t* rh, int v) {
    uint8_t* res = At<uint8_t*>(rh, RH_RESULTS + At<int>(rh, RH_EXPR) * 4);
    At<int>(res, 0) = 0;
    At<int>(res, 8) = v;
}
static int ScrollX(uint8_t* rh) { return At<uint8_t>(rh, RH_SCROLL) & 1 ? At<int>(rh, RH_NEXTX) : At<int>(rh, RH_WINX); }
static void __cdecl HkEdgeLeft() {
    uint8_t* rh = Rh();
    int v = ScrollX(rh) + g_uw.margin;
    ExprResult(rh, v < 0 ? 0 : v);
}
static void __cdecl HkEdgeRight() {
    uint8_t* rh = Rh();
    int v = ScrollX(rh) + At<int>(rh, RH_WINW) - g_uw.margin, w = At<int>(rh, RH_ROOMW);
    ExprResult(rh, v > w ? w : v);
}

// Position the sprite of an object. Active objects (scale) and counters/lives/texts (own drawing) have one routine each.
typedef int(__stdcall* TDraw)(uint8_t* o);
static TDraw o_DrawActive, o_DrawOther;
static long long Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static void LogHud(uint8_t* o, int cls, int x, int nx) {
    static uint8_t seen[65536];
    static int room = -1;
    if (room != g_uw.room) { room = g_uw.room; memset(seen, 0, sizeof seen); }
    int oi = At<uint16_t>(o, OB_OI);
    if (seen[oi] >= 2) return;
    seen[oi]++;
    const wchar_t* n = ObjName(oi);
    int wx = At<int>(At<uint8_t*>(o, OB_RH), RH_WINX);
    LogLine("hud: %ls class %d screen x %d -> %d", n ? n : L"?", cls, x - wx, nx - wx);
}
static int DrawAt(TDraw orig, uint8_t* o, bool canScale) {
    if (!g_uw.active) return orig(o);
    int cls = g_cls[At<uint16_t>(o, OB_OI)];
    if (cls == OC_NONE || cls >= OC_FILL) return orig(o);
    long long t0 = g_timing ? Qpc() : 0;
    int& x = At<int>(o, OB_X);
    float& sx = At<float>(o, OB_SCALEX);
    const int x0 = x;
    const float s0 = canScale ? sx : 1.0f;
    int nx = x0;
    switch (cls) {
    case OC_WIDE:
        if (!canScale) break;
        {
            int win = At<int>(At<uint8_t*>(o, OB_RH), RH_WINX);
            nx = win + (int)floor((x0 - win - g_uw.margin) * g_uw.scale + 0.5);
            sx = (float)(s0 * g_uw.scale);
        }
        break;
    case OC_HUD_LEFT: nx = x0 - g_uw.hudShift; break;
    case OC_HUD_RIGHT: nx = x0 + g_uw.hudShift; break;
    case OC_PARKED: nx = x0 + 16384; break;
    }
    if (g_cfg.logHud) LogHud(o, cls, x0, nx);
    x = nx;
    if (g_timing) { g_modTicks += Qpc() - t0; g_drawCalls++; }
    int rv = orig(o);
    x = x0;
    if (canScale) sx = s0;
    return rv;
}
static int __stdcall HkDrawActive(uint8_t* o) { return DrawAt(o_DrawActive, o, true); }
static int __stdcall HkDrawOther(uint8_t* o) { return DrawAt(o_DrawOther, o, false); }

// A new sprite starts at the object's own position: place it again right away.
typedef int(__fastcall* TNewSprite)(uint8_t* o, int behind);
static TNewSprite o_NewSprite;
static int __fastcall HkNewSprite(uint8_t* o, int behind) {
    int rv = o_NewSprite(o, behind);
    if (rv && g_uw.active && g_cls[At<uint16_t>(o, OB_OI)] && At<void*>(o, OB_SPRITE)) {
        TDraw d = At<TDraw>(o, OB_DRAW);
        if (d == (TDraw)VA(0x40e560) || d == (TDraw)VA(0x40e5f0)) d(o);
    }
    return rv;
}

// ---- pictures that cover the whole 640x360 picture and have text or frames on them (menus, "Game Over", boss names):
// they keep their size and place; the strips beside them are filled with their own outermost column (OC_FILL) or with
// their mirrored edge (OC_MIRROR). See-through pictures (OC_SHADE) darken the HUD on the black sides of a narrow room, but
// give these sides no colour. Done where MMFS2.dll draws an unscaled sprite, so order, fading and ink are the same.
typedef int(__fastcall* TBlit)(void* img, void*, void* dest, int x, int y, int sx, int sy, int w, int h, int mode, int op, int param, int flags);
typedef int(__fastcall* TBlitScaled)(void* img, void*, void* dest, float x, float y, float kx, float ky, int sx, int sy, int w, int h, POINT* hot, float angle, int mode, int op, int param, int flags);
static uint8_t* g_sprite = nullptr;
// 0x1000 = the runtime's colour filter, parameter ARGB; 1 = its half-transparency, 0 (solid) .. 128 (nothing); 0 = plain.
static void ToFilter(int& op, int& param) {
    unsigned a = op == 1 ? (param < 0 ? 255 : param > 127 ? 0 : 255 - param * 2) : 255;
    if (op == 0 || op == 1) { op = 0x1000; param = (int)(a << 24 | 0xffffff); }
}
static void DrawSides(void* img, void* vt, void* dest, int cls, int x, int y, int w, int h, int sy, int mode, int op, int param, int flags) {
    int right = g_uw.viewW - (x + w);
    if (cls < OC_FILL || w < 600 || x <= 0 || right <= 0 || x > g_uw.viewW / 2) return;
    void** v = *(void***)img;
    TBlitScaled scaled = (TBlitScaled)v[0x88 / 4];
    POINT hot = {};
    if (cls != OC_MIRROR) {
        int s = 0;
        if (cls == OC_SHADE && g_uw.strip && g_uw.strip <= x && g_uw.strip <= right) {
            int bop = op, bparam = param;
            ToFilter(bop, bparam);
            if (bop & 0x1000) bparam &= (int)0xff000000;
            s = g_uw.strip;
            scaled(img, vt, dest, 0.0f, (float)y, (float)s, 1.0f, 0, 0, 1, h, &hot, 0.0f, mode, bop, bparam, 0);
            scaled(img, vt, dest, (float)(g_uw.viewW - s), (float)y, (float)s, 1.0f, w - 1, 0, 1, h, &hot, 0.0f, mode, bop, bparam, 0);
        }
        if (x > s) scaled(img, vt, dest, (float)s, (float)y, (float)(x - s), 1.0f, 0, 0, 1, h, &hot, 0.0f, mode, op, param, 0);
        if (right > s) scaled(img, vt, dest, (float)(x + w), (float)y, (float)(right - s), 1.0f, w - 1, 0, 1, h, &hot, 0.0f, mode, op, param, 0);
    } else {
        // the scaled call draws nothing with a negative factor, so column by column (only while such a menu is open)
        TBlit blit = (TBlit)v[0x84 / 4];
        for (int i = 0; i < x && i < w; i++) blit(img, vt, dest, x - 1 - i, y, i, sy, 1, h, mode, op, param, flags);
        for (int i = 0; i < right && i < w; i++) blit(img, vt, dest, x + w + i, y, w - 1 - i, sy, 1, h, mode, op, param, flags);
    }
}
static int __fastcall HkSpriteBlit(void* img, void* vt, void* dest, int x, int y, int sx, int sy, int w, int h, int mode, int op, int param, int flags) {
    uint8_t* o = g_uw.active ? At<uint8_t*>(g_sprite, 0xb4) : nullptr;      // the sprite's owner object
    void** v = *(void***)img;
    int rv = ((TBlit)v[0x84 / 4])(img, vt, dest, x, y, sx, sy, w, h, mode, op, param, flags);
    if (o) DrawSides(img, vt, dest, g_cls[At<uint16_t>(o, OB_OI)], x, y, w, h, sy, mode, op, param, flags);
    return rv;
}
static __declspec(naked) void StubSpriteBlit() {
    __asm {
        mov g_sprite, esi
        jmp HkSpriteBlit
    }
}

// ---- black sides of narrow rooms: drawn once per picture, under the first sprite of the HUD layer
static uint8_t* g_spriteBack = nullptr;
static uint8_t* g_spriteSkip = nullptr;
static bool g_maskDrawn = false;
bool g_dumpOrder = false;
static int g_guiLayer = 0x7fff;             // looked up for every picture: during a room change the old objects are still there
static int FindGuiLayer() {
    uint8_t* rh = Rh();
    uint8_t** e = rh ? At<uint8_t**>(rh, RH_OBJECTS) : nullptr;
    for (int left = e ? At<int>(rh, RH_COUNT) : 0; left > 0; e += 2)
        if (*e) {
            left--;
            for (int i = 0; i < g_hudHandles; i++) if (At<uint16_t>(*e, OB_OI) == g_hudHandle[i]) return At<int>(*e, OB_LAYER);
        }
    return 0x7fff;
}
static void DrawMask(void* dest) {
    typedef int(__fastcall * TFill)(void*, void*, int x, int y, int w, int h, unsigned color);
    TFill fill = (TFill)(*(void***)dest)[0xb4 / 4];
    g_maskDrawn = true;
    if (g_dumpOrder) {
        int c[4] = {};
        ((void(__fastcall*)(void*, void*, int*, int*, int*, int*))(*(void***)dest)[0x64 / 4])(dest, nullptr, c, c + 1, c + 2, c + 3);
        LogLine("order: black sides, clip %d,%d %dx%d, surface %dx%d", c[0], c[1], c[2], c[3], At<int>(dest, 4), At<int>(dest, 8));
    }
    fill(dest, nullptr, 0, 0, g_uw.strip, g_uw.viewH, SimHas("mask") ? 0xff00ff : 0);
    fill(dest, nullptr, g_uw.viewW - g_uw.strip, 0, g_uw.strip, g_uw.viewH, 0);
}
// Debug: a big picture that ends at the border of the original 16:9 picture = something the mod should have widened.
static void AuditSprite(uint8_t* s, uint8_t* o, int layer) {
    static uint8_t seen[65536];
    static int room = -1;
    int h = o ? At<uint16_t>(o, OB_OI) : 0, l = At<int>(s, 0x44), t = At<int>(s, 0x48), r = At<int>(s, 0x4c), b = At<int>(s, 0x50), m = g_uw.margin;
    auto name = [&] { const wchar_t* n = o ? ObjName(h) : nullptr; return n ? n : L"?"; };
    if (g_dumpOrder) LogLine("order: layer %d %ls class %d rect %d,%d..%d,%d scale %.2f", layer, name(), g_cls[h], l, t, r, b, At<float>(s, 0x38));
    if (room != g_uw.room) { room = g_uw.room; memset(seen, 0, sizeof seen); }
    if (!g_uw.active || seen[h] || r - l < 300) return;
    bool edge = abs(l - m) <= 2 || abs(r - (g_uw.viewW - m)) <= 2, filled = (At<unsigned>(s, 0x14) & 0xa000) == 0xa000 || g_cls[h] >= OC_FILL && At<float>(s, 0x38) == 1.0f && At<float>(s, 0x3c) == 1.0f;
    if (edge && !filled) { seen[h] = 1; LogLine("ANOM? ends at 16:9: layer %d %ls class %d rect %d,%d..%d,%d", layer, name(), g_cls[h], l, t, r, b); }
}
// While an object fades in or out, the runtime draws it from a buffer of the object's own size (sprite flag 0x8000), so the
// full-width objects are faded here: the runtime's own drawing goes beside the picture, its timing stays.
typedef void*(__cdecl* TGetImage)(void* engine, unsigned image, unsigned flags);
static TGetImage g_getImage = nullptr;
static uint8_t* g_engine = nullptr;         // the sprite engine of the picture being drawn
static bool DrawFading(uint8_t* s, uint8_t* o, void* dest) {
    int cls = g_cls[At<uint16_t>(o, OB_OI)], l = At<int>(s, 0x44), t = At<int>(s, 0x48), w = At<int>(s, 0x4c) - l, h = At<int>(s, 0x50) - t;
    if ((cls != OC_WIDE && cls < OC_FILL) || w < 600 || At<int16_t>(o, 0x18) != 2 || !g_getImage) return false;
    uint8_t* oc = At<uint8_t*>(o, 0x44);
    int at = oc ? At<int>(oc, At<uint8_t>(o, 0x7c) & 0x10 ? 0x3a : 0x36) : 0;
    int ms = at ? At<int>(oc + at, 8) : 0;                  // the duration of this transition
    void* img = ms > 0 ? g_getImage(At<void*>(g_engine, 0), At<unsigned>(o, 0xdc), cls == OC_WIDE ? 2 : 0) : nullptr;
    int iw = img ? At<int>(img, 4) : 0, ih = img ? At<int>(img, 8) : 0;
    if (iw < 1 || ih < 1) return false;

    struct Fade { uint8_t* o; int out; DWORD start, last; };
    static Fade fades[8];
    DWORD now = GetTickCount();
    int out = At<uint8_t>(o, 0x7c) & 0x10;
    Fade* f = nullptr;
    for (auto& e : fades) if (e.o == o && e.out == out && now - e.last < 300) f = &e;
    if (!f) {
        f = &fades[0];
        for (auto& e : fades) if ((int)(e.last - f->last) < 0) f = &e;
        *f = { o, out, now, now };
        if (g_cfg.debug) { const wchar_t* n = ObjName(At<uint16_t>(o, OB_OI)); LogLine("fade %s %ls %d ms", out ? "out" : "in", n ? n : L"?", ms); }
    }
    f->last = now;
    double k = (double)(now - f->start) / ms;
    if (k > 1) k = 1;
    if (out) k = 1 - k;

    At<int>(s, 0x44) += 16384; At<int>(s, 0x4c) += 16384;
    (At<int(__stdcall*)(uint8_t*, int, int)>(s, 0x98))(s, 0, 0);
    At<int>(s, 0x44) = l; At<int>(s, 0x4c) = l + w;

    unsigned ink = At<unsigned>(o, 0x236);
    int op = ink & 0xffff, param = At<int>(o, 0x23a), mode = ink >> 28 & 1, flags = (ink >> 29 & 1) | 0x10;
    ToFilter(op, param);
    if (op & 0x1000) param = (param & 0xffffff) | (int)((unsigned)(((unsigned)param >> 24) * k + 0.5) << 24);
    void** v = *(void***)img;
    if (cls == OC_WIDE) {
        POINT hot = {};
        ((TBlitScaled)v[0x88 / 4])(img, nullptr, dest, (float)floor((l - g_uw.margin) * g_uw.scale + 0.5), (float)t, (float)(w * g_uw.scale / iw), (float)h / ih, 0, 0, iw, ih, &hot, 0.0f, mode, op, param, 0);
    } else {
        ((TBlit)v[0x84 / 4])(img, nullptr, dest, l, t, 0, 0, iw, ih, mode, op, param, flags);
        DrawSides(img, nullptr, dest, cls, l, t, iw, ih, 0, mode, op, param, flags);
    }
    return true;
}
// Before each visible sprite is drawn. Returns 1 = leave it out.
static int __cdecl OnSpriteWide(uint8_t* s, void* dest) {
    bool fading = g_uw.active && (At<unsigned>(s, 0x14) & 0xa000) == 0xa000;
    if (!g_uw.strip && !g_cfg.debug && !fading) return 0;
    uint8_t* o = At<uint8_t*>(s, 0xb4);
    int layer = At<uint16_t>(s, 0x18) >> 1;
    if (g_cfg.debug) AuditSprite(s, o, layer);
    if (g_uw.strip && layer >= g_guiLayer && !g_maskDrawn) DrawMask(dest);
    if (fading && o && DrawFading(s, o, dest)) return 1;
    if (!g_uw.strip || layer < g_guiLayer) return 0;
    // things of the room that wait beside it stay invisible
    return o && !g_cls[At<uint16_t>(o, OB_OI)] && !(At<uint32_t>(o, OB_FLAGS) & OEF_SCREENPINNED) && (At<int>(s, 0x4c) <= g_uw.strip || At<int>(s, 0x44) >= g_uw.viewW - g_uw.strip);
}
static int __cdecl OnSprite(uint8_t* s, void* dest) {
    InterpNone();
    int skip = OnSpriteWide(s, dest);
    if (!skip) InterpSprite(s);
    return skip;
}
static __declspec(naked) void StubSprite() {
    __asm {
        pushad
        push dword ptr [ebp - 1Ch]          // the surface
        push esi                            // the sprite
        call OnSprite
        add esp, 8
        test eax, eax
        popad
        jnz leave_out
        test dword ptr [esi + 14h], 2000h   // the replaced instruction
        jmp dword ptr [g_spriteBack]
    leave_out:
        jmp dword ptr [g_spriteSkip]
    }
}
typedef void(__cdecl* TDrawSprites)(uint8_t* engine);
static TDrawSprites o_DrawSprites;
static void __cdecl HkDrawSprites(uint8_t* engine) {
    g_maskDrawn = false;
    g_engine = engine;
    if (g_uw.strip) g_guiLayer = FindGuiLayer();
    InterpBegin(engine);
    o_DrawSprites(engine);
    InterpEnd();
    if (g_uw.strip && !g_maskDrawn && engine && At<void*>(engine, 0x32)) {     // a picture without any HUD
        if (g_dumpOrder) LogLine("order: no HUD layer found (%d)", g_guiLayer);
        DrawMask(At<void*>(engine, 0x32));
    }
    g_dumpOrder = false;
}

// ---- patching
static void WriteJump(uint8_t* at, const void* to);
bool SigOk(const uint8_t* p, const char* s);
// MMFS2.dll is loaded on demand, so this part goes in at the first room. Without it the strips beside menus stay
// open and narrow rooms get a narrower picture (the HUD moves with it).
static void InstallFill() {
    static bool done = false;
    if (done) return;
    uint8_t* d = (uint8_t*)GetModuleHandleW(L"mmfs2.dll");
    if (!d) return;
    done = true;
    auto* nt = (IMAGE_NT_HEADERS*)(d + ((IMAGE_DOS_HEADER*)d)->e_lfanew);
    uint8_t* at = d + 0x20c7a;
    DWORD old;
    if (nt->OptionalHeader.SizeOfImage < 0x30000 || SimHas("fill")
        || !SigOk(d + 0x20c59, "57 FF 75 C0 8B 12 8B C8 FF 75 CC FF 75 B4 FF 71 08 FF 71 04 6A 00 6A 00 FF 76 48 FF 76 44 FF 75 E4 FF 92 84 00 00 00")
        || !SigOk(d + 0x208e0, "55 8B EC 6A FF 68") || !SigOk(d + 0x20b61, "F7 46 14 00 20 00 00 8B BE A0 00 00 00") || !SigOk(d + 0x20d0d, "81 66 14 BF EF FF FF 8B 7D C8 8B 4D C4 8B 76 10")
        || !SigOk(d + 0x20c30, "02 00 00 00 50 FF B6 98 00 00 00 FF 75 E0 E8") || *(int32_t*)(d + 0x20c3f) != 0x27230 - 0x20c43
        || !SigOk(d + 0x20d04, "FF 75 E4") || !SigOk(d + 0x213b7, "89 86 B4 00 00 00") || !VirtualProtect(d + 0x208e0, 0x3a0, PAGE_EXECUTE_READWRITE, &old)) { LogLine("NOT hooked: sides of menus (MMFS2.dll differs)"); return; }
    at[0] = 0xE8;
    *(int32_t*)(at + 1) = (int32_t)((uint8_t*)StubSpriteBlit - (at + 5));
    at[5] = 0x90;
    uint8_t *f = d + 0x208e0, *p = d + 0x20b61, *t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (t) {
        memcpy(t, f, 5);
        WriteJump(t + 5, f + 5);
        o_DrawSprites = (TDrawSprites)t;
        g_spriteBack = p + 7;
        g_spriteSkip = d + 0x20d0d;
        WriteJump(p, StubSprite);
        p[5] = p[6] = 0x90;
        WriteJump(f, HkDrawSprites);
        g_maskOk = true;
        g_getImage = (TGetImage)(d + 0x27230);
    }
    VirtualProtect(f, 0x3a0, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 0x3a0);
    LogLine("active: sides of menus%s", t ? ", black sides under the HUD" : "");
}
// 120 FPS needs the sprite hooks above and the graphics module, which is loaded later than the exe too.
static void InstallFps() {
#ifdef LF_FPS
    static bool done = false;
    uint8_t* d = (uint8_t*)GetModuleHandleW(L"mmfs2.dll");
    if (done || !d) return;
    done = true;
    if (g_maskOk) InterpInstall(g_base, d);
    else LogLine("NOT hooked: 120 FPS (needs the sprite hooks)");
#endif
}
struct Hook { const char* name; uint32_t va; int len; const char* sig; void* to; void** orig; };
// sig: bytes expected at the address, ?? = an absolute address (moves with the exe)
static const Hook kHooks[] = {
    { "room start", 0x4082e1, 6, "89 B2 58 09 00 00 89 BA 5C 09 00 00 F7 C1 00 08 00 00", (void*)StubRoomStart, nullptr },
    { "run init", 0x42cb20, 6, "55 8B EC 83 EC 14 53 8B 1D ?? ?? ?? ?? B9 00 30", (void*)HkInitRun, (void**)&o_InitRun },
    { "scroll", 0x427380, 6, "55 8B EC 83 EC 30 53 8B 1D ?? ?? ?? ?? 8B C1 89", (void*)HkScroll, (void**)&o_Scroll },
    { "center display", 0x43c640, 6, "55 8B EC 53 56 57 8B 3D ?? ?? ?? ?? 8B F2 8B 87 9C 01 00 00 8B 9F A0 01 00 00", (void*)StubCenter, &o_Center },
    { "left edge", 0x43ddb0, 5, "8B 0D ?? ?? ?? ?? F6 81 A7 01 00 00 01 8B 91 B0 00 00 00 74 06 8B 91 90 01 00 00 8B 81 2C 05 00 00 8B 8C 81 34 05 00 00", (void*)HkEdgeLeft, nullptr },
    { "right edge", 0x43ddf0, 5, "56 8B 35 ?? ?? ?? ?? F6 86 A7 01 00 00 01 8B 8E B0 00 00 00 74 06 8B 8E 90 01 00 00 8B 86 2C 05 00 00 8B 96 9C 01 00 00", (void*)HkEdgeRight, nullptr },
    { "draw active", 0x40e560, 7, "55 8B EC 56 8B 75 08 83 BE D4 00 00 00 00 74 6E 0F B7 8E 3E 02 00 00 F3 0F 10 86 E8", (void*)HkDrawActive, (void**)&o_DrawActive },
    { "draw other", 0x40e5f0, 7, "55 8B EC 56 8B 75 08 57 0F B7 46 18 8B 7E 08 0F BF C8 66 83 F8 20", (void*)HkDrawOther, (void**)&o_DrawOther },
    { "new sprite", 0x40ddd0, 6, "55 8B EC 83 EC 0C 53 8B D9 89 55 F8 56 57 8B B3 BC 00 00 00", (void*)HkNewSprite, (void**)&o_NewSprite },
};
// Reads used without a hook: each global must be the one its code uses (operand of an instruction in a checked function).
struct Ref { const char* name; uint32_t at, global; };
static const Ref kRefs[] = {
    { "run header", 0x43ddb2, 0x49e5dc }, { "room pointer", 0x42cb29, 0x49e5d8 }, { "app pointer", 0x42cb35, 0x49e5d4 }, { "main window", 0, 0x49e5b0 },
};

bool SigOk(const uint8_t* p, const char* s) {
    for (; *s; p++) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (s[0] == '?') { s += 2; continue; }
        if (*p != (uint8_t)strtoul(std::string(s, 2).c_str(), nullptr, 16)) return false;
        s += 2;
    }
    return true;
}
static void WriteJump(uint8_t* at, const void* to) {
    at[0] = 0xE9;
    *(int32_t*)(at + 1) = (int32_t)((const uint8_t*)to - (at + 5));
}

bool InstallMod() {
    g_base = (uint8_t*)GetModuleHandleW(nullptr);
#ifdef UW_HOST_TEST

    g_base = g_testBase;
#endif
    auto* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < 0x9f000) { LogLine("NOT active: unknown exe (image size %X)", (unsigned)nt->OptionalHeader.SizeOfImage); return false; }
    // The parts depend on each other (a wide picture without the HUD part would be broken): all or nothing.
    int ok = 0, n = _countof(kHooks) + _countof(kRefs);
    for (auto& h : kHooks) {
        if (SigOk(VA(h.va), h.sig) && !SimHas("bytes")) ok++;
        else LogLine("NOT hooked: %s (bytes at %X differ)", h.name, h.va);
    }
    for (auto& f : kRefs) {
        // main window: "push/mov [0x49e5b0]" is checked through the run header init, which copies it (A1/8B.. operand found below)
        bool good = false;
        if (f.at) good = *(uint32_t*)VA(f.at) == (uint32_t)(uintptr_t)VA(f.global);
        else for (uint8_t *p = VA(0x42cb20), *e = p + 0x500; p < e && !good; p++) good = *(uint32_t*)p == (uint32_t)(uintptr_t)VA(f.global);
        if (good) ok++;
        else LogLine("NOT hooked: %s", f.name);
    }
    LogLine("SELFTEST %d/%d", ok, n);
    if (ok != n) { LogLine("NOT active: this game version is not supported, the game runs unchanged"); return false; }

    uint8_t* tramp = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) { LogLine("NOT active: no memory for the hooks"); return false; }
    std::vector<DWORD> prot(_countof(kHooks));
    for (unsigned i = 0; i < _countof(kHooks); i++)
        if (!VirtualProtect(VA(kHooks[i].va), kHooks[i].len, PAGE_EXECUTE_READWRITE, &prot[i])) { LogLine("NOT active: %s can't be patched", kHooks[i].name); return false; }
    for (unsigned i = 0; i < _countof(kHooks); i++) {
        auto& h = kHooks[i];
        uint8_t* at = VA(h.va);
        if (h.orig) {
            memcpy(tramp, at, h.len);
            WriteJump(tramp + h.len, at + h.len);
            *h.orig = tramp;
            tramp += 32;
        }
        if (h.to == (void*)StubRoomStart) g_roomStartBack = at + h.len;
        WriteJump(at, h.to);
        for (int k = 5; k < h.len; k++) at[k] = 0x90;
    }
    // Two hooks can share a memory page, so the protection goes back only after the last write, in reverse order.
    for (unsigned i = _countof(kHooks); i-- > 0;) {
        DWORD d;
        VirtualProtect(VA(kHooks[i].va), kHooks[i].len, prot[i], &d);
        FlushInstructionCache(GetCurrentProcess(), VA(kHooks[i].va), kHooks[i].len);
    }
    LogLine("active: %u hooks", (unsigned)_countof(kHooks));
    return true;
}

#ifdef UW_HOST_TEST
void TestMask(bool on) { g_maskOk = on; }
void TestInstallFill() { InstallFill(); }
bool TestArmFirstScroll() { return g_firstScroll = g_uw.active; }   // what HkInitRun does
#endif
