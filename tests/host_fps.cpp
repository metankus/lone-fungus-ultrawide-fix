// Offline test of the 120 FPS part on the game's real runtime libraries (mmfs2.dll, mmf2d3d11.dll) and a real Direct3D 11 device,
// in a hidden window. The game is not started: its exe is only mapped as data + code. Build + run: tests\host_fps.bat
#include "../src/ultrawide.h"
#include "../src/log.h"
#include "../src/interp.cpp"
#include <cstdio>
#include <vector>
Config g_cfg; wchar_t g_gameDir[MAX_PATH]; uint8_t* g_testBase; static const char* g_fault = "";
bool SimHas(const char* s) { return !strcmp(s, g_fault); } const char* HudModeName() { return "?"; } void ConfigPoll() {} void CrashFilterRearm() {} void DebugStart() {}
void TestInstallFill();
static int fails = 0, checks = 0;
#define CHECK(n, got, want) do { double g_ = (double)(got), w_ = (double)(want); checks++; bool k = fabs(g_ - w_) < 0.0006; if (!k) fails++; printf("%s %-66s %g (want %g)\n", k ? "ok  " : "FAIL", n, g_, w_); } while (0)
static LONG WINAPI Crash(EXCEPTION_POINTERS* e) {
    auto* a = (uint8_t*)e->ExceptionRecord->ExceptionAddress;
    printf("CRASH %08lX at %p (exe %X, mmfs2 %X, d3d11 %X) access %p\n", e->ExceptionRecord->ExceptionCode, a, (unsigned)(a - g_testBase + 0x400000), (unsigned)(a - g_fs + 0x10000000), (unsigned)(a - g_gfx + 0x10000000), (void*)e->ExceptionRecord->ExceptionInformation[1]);
    ExitProcess(3);
}
static HMODULE fs;
template <class T> static T Ord(int n) { auto p = (T)GetProcAddress(fs, MAKEINTRESOURCEA(n)); if (!p) { printf("ordinal %d missing\n", n); ExitProcess(4); } return p; }
struct Surf { uint8_t* impl; int a, b, err; };
static Surf* NewSurf() { return Ord<Surf * (__cdecl*)()>(173)(); }
static void* Proto(int depth, int type, int driver) { void* p = nullptr; Ord<int(__stdcall*)(void**, int, int, int)>(172)(&p, depth, type, driver); return p; }
static void Create(Surf* s, int w, int h, void* proto) { Ord<void(__thiscall*)(Surf*, int, int, void*)>(372)(s, w, h, proto); }
template <class T> static T Vt(void* impl, int off) { return *(T*)(*(uint8_t**)impl + off); }
static void Begin(Surf* s, int clear, unsigned c) { Vt<void(__thiscall*)(void*, int, unsigned)>(s->impl, 0x130)(s->impl, clear, c); }
static bool verbose = false;
static void End(Surf* s) { int a = At<int>(s->impl, 0x70); Vt<void(__thiscall*)(void*)>(s->impl, 0x134)(s->impl); if (verbose) printf("     end %p: count %d -> %d\n", s->impl, a, At<int>(s->impl, 0x70)); }
static void Fill(void* d, int x, int y, int w, int h, unsigned c) { Vt<void(__thiscall*)(void*, int, int, int, int, unsigned, int, unsigned)>(d, 0x1b0)(d, x, y, w, h, c, 0, 0xffffffff); }
static void Line(void* d, int x1, int y1, int x2, int y2, unsigned c) { HkLine(At<uint8_t*>(At<uint8_t*>(d, 0x60), 0x58), nullptr, x1, y1, x2, y2, 0, c); }
static void Blit(void* s, void* d, int x, int y, int w, int h) { Vt<void(__thiscall*)(void*, void*, int, int, int, int, int, int, int, int, int, int)>(s, 0x84)(s, d, x, y, 0, 0, w, h, 1, 0, 0, 0x10); }
static void BlitEx(void* s, void* d, float x, float y, float sx, float sy, int w, int h, float angle, int flags = 0) {
    int hot[2] = { 0, 0 };
    Vt<void(__thiscall*)(void*, void*, float, float, float, float, int, int, int, int, void*, float, int, int, int, int)>(s, 0x88)(s, d, x, y, sx, sy, 0, 0, w, h, hot, angle, 1, 0, 0, flags);
}
static ID3D11Device* dev; static ID3D11DeviceContext* ctx;
struct Img { int w = 0, h = 0; std::vector<uint32_t> p; uint32_t at(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0xdeadbeef : p[y * w + x] & 0xffffff; } };
static Img Read(void* impl) {       // the real pixels of a render target
    Img m; auto* t = At<ID3D11Texture2D*>(impl, 0x64); if (!t) return m;
    D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.MiscFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* s = nullptr; if (FAILED(dev->CreateTexture2D(&d, nullptr, &s))) return m; ctx->CopyResource(s, t);
    D3D11_MAPPED_SUBRESOURCE r; if (SUCCEEDED(ctx->Map(s, 0, D3D11_MAP_READ, 0, &r))) { m.w = d.Width; m.h = d.Height; m.p.resize(m.w * m.h); for (int y = 0; y < m.h; y++) memcpy(&m.p[y * m.w], (uint8_t*)r.pData + y * r.RowPitch, m.w * 4); ctx->Unmap(s, 0); }
    s->Release(); return m;
}
static int Diff(const Img& big, const Img& one, int n) { int bad = 0; for (int y = 0; y < big.h; y++) for (int x = 0; x < big.w; x++) if (big.at(x, y) != one.at(x / n, y / n)) bad++; return bad; }
static void Where(const Img& a, const Img& b, int n) { int k = 0; for (int y = 0; y < a.h; y += n) for (int x = 0; x < a.w; x += n) { bool bad = false; for (int j = 0; j < n * n; j++) bad |= a.at(x + j % n, y + j / n) != b.at(x / n, y / n); if (bad && k++ < 100 && (k < 6 || k % 20 == 0)) printf("     differs at %d,%d: %06X, want %06X\n", x / n, y / n, a.at(x, y), b.at(x / n, y / n)); } }
static Surf *screen, *pic;
static void Smooth(void* d) {
    // objects with smoothing on (flag 1): at their own size they are as sharp as without it
    BlitEx(pic->impl, d, 500, 100, 1, 1, 32, 16, 0, 1); BlitEx(pic->impl, d, 600, 100, -1, 1, 32, 16, 0, 1); BlitEx(pic->impl, d, 650, 100, 1, -1, 32, 16, 0, 1);
    BlitEx(pic->impl, d, 700, 100, 1, 1, 32, 16, 180, 1); BlitEx(pic->impl, d, 500, 200, 3, 2, 32, 16, 0, 0x21);
}
static void Scene(void* d) {
    Fill(d, 0, 0, 860, 360, 0x302010); Fill(d, 10, 20, 30, 40, 0x0000ff); Fill(d, 859, 359, 1, 1, 0x00ff00);
    Blit(pic->impl, d, 100, 50, 32, 16); Blit(pic->impl, d, 845, 350, 32, 16); BlitEx(pic->impl, d, 200, 100, 2, 3, 32, 16, 0);
    Smooth(d);
    Line(d, 300, 100, 340, 100, 0xffffff); Line(d, 300, 110, 300, 150, 0xffff00); Line(d, 440, 200, 400, 200, 0x0000ff); Line(d, 400, 260, 400, 210, 0x00ff00);
}
static uint8_t app[0x500], frame[0xa00], rh[0x1400], engine[0x200], elist[0x40], layersE[0x30 * 4], globals[0x2000];
static uint8_t spr[8][0x100], own[8][0x400]; static int drawn[8];
static unsigned colors[8] = { 0x0000ff, 0x00ff00, 0xff0000, 0x00ffff, 0xffff00, 0xff00ff, 0xffffff, 0x808080 };
static int __stdcall DrawOwn(uint8_t* s, void*, void*) { int i = (int)((s - spr[0]) / 0x100); drawn[i]++; Fill(At<void*>(engine, 0x32), At<int>(s, 0x44), At<int>(s, 0x48), At<int>(s, 0x4c) - At<int>(s, 0x44), At<int>(s, 0x50) - At<int>(s, 0x48), colors[i]); return 0; }
static void Spr(int i, int x, int y, int w, int h, int layer, bool object, unsigned fl = 0) {
    uint8_t* s = spr[i]; memset(s, 0, 0x100); At<void*>(s, 0x10) = i < 7 ? spr[i + 1] : nullptr; At<unsigned>(s, 0x14) = 0x2000; At<uint16_t>(s, 0x18) = (uint16_t)(layer * 2);
    At<int>(s, 0x20) = x; At<int>(s, 0x24) = y; At<int>(s, 0x44) = x; At<int>(s, 0x48) = y; At<int>(s, 0x4c) = x + w; At<int>(s, 0x50) = y + h; At<void*>(s, 0x98) = (void*)DrawOwn;
    memset(own[i], 0, 0x400); if (object) { At<void*>(own[i], 8) = rh; At<unsigned>(own[i], 0x78) = fl; } At<void*>(s, 0xb4) = own[i];
}
static Img Draw(Surf* rt, bool half) {     // like the runtime's "draw all sprites" in the picture of a step
    memset(drawn, 0, sizeof drawn); At<void*>(engine, 0x32) = rt->impl; g_natural = true; g_half = half; g_any = false;
    Begin(rt, 1, 0xff000000); ((void(__stdcall*)(void*))GetProcAddress(fs, MAKEINTRESOURCEA(60)))(engine); End(rt); g_half = g_natural = false; if (getenv("V")) printf("     drawn %d %d %d, count %d, stack %d, sprites %u\n", drawn[0], drawn[5], drawn[7], At<int>(rt->impl, 0x70), At<int>(g_screen, 0xe0), g_st.sprites); return Read(rt->impl);
}
static void Box(const char* name, const Img& m, unsigned rgb, int x, int y, int w, int h) {   // bounding box of a colour (B8G8R8A8: rgb = 0xRRGGBB)
    int l = 1 << 20, t = l, r = -1, b = -1; for (int j = 0; j < m.h; j++) for (int i = 0; i < m.w; i++) if (m.at(i, j) == rgb) { if (i < l) l = i; if (i > r) r = i; if (j < t) t = j; if (j > b) b = j; }
    char n[128]; sprintf(n, "%s: left", name); CHECK(n, l, x); sprintf(n, "%s: top", name); CHECK(n, t, y); sprintf(n, "%s: width", name); CHECK(n, r - l + 1, w); sprintf(n, "%s: height", name); CHECK(n, b - t + 1, h);
}
// the exe is mapped without its imports: fill them in (normal and delay-loaded), the runtime library by its ordinals
static int Imports() {
    uint8_t* b = g_testBase; auto* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew); int n = 0; DWORD o;
    auto fill = [&](const char* dll, DWORD* names, void** slots) { HMODULE m = _stricmp(dll, "mmfs2.dll") ? LoadLibraryA(dll) : fs; if (!m) return;
        for (; *names; names++, slots++) { void* p = (void*)GetProcAddress(m, *names & 0x80000000 ? (LPCSTR)(*names & 0xffff) : (LPCSTR)(b + *names + 2)); if (p && VirtualProtect(slots, 4, PAGE_READWRITE, &o)) { *slots = p; n++; } } };
    for (auto* d = (IMAGE_IMPORT_DESCRIPTOR*)(b + nt->OptionalHeader.DataDirectory[1].VirtualAddress); d->Name; d++) fill((char*)b + d->Name, (DWORD*)(b + d->OriginalFirstThunk), (void**)(b + d->FirstThunk));
    if (nt->OptionalHeader.DataDirectory[13].Size) for (auto* d = (DWORD*)(b + nt->OptionalHeader.DataDirectory[13].VirtualAddress); d[1]; d += 8) fill((char*)b + d[1], (DWORD*)(b + d[4]), (void**)(b + d[3]));
    return n;
}
static __declspec(naked) void Kept() { __asm { cmp eax, 1234h
        sete al
        movzx eax, al
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret } }
static __declspec(naked) void Dropped() { __asm { xor eax, eax
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret } }
static __declspec(naked) int __cdecl EdgeA(int l, int t, int r, int b, int* lim) { __asm { push ebp
        push ebx
        push esi
        push edi
        mov edi, [esp + 20]
        mov esi, [esp + 24]
        mov edx, [esp + 28]
        mov ebx, [esp + 32]
        mov ebp, [esp + 36]
        add ebp, 0A8h
        mov eax, 1234h
        jmp StubEdgeA } }
static __declspec(naked) void KeptB() { __asm { cmp ecx, 1234h
        sete al
        movzx eax, al
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret } }
static __declspec(naked) int __cdecl EdgeB(int l, int t, int r, int b, int* lim) { __asm { push ebp
        push ebx
        push esi
        push edi
        mov eax, [esp + 20]
        mov edi, [esp + 24]
        mov edx, [esp + 28]
        mov esi, [esp + 32]
        mov ebp, [esp + 36]
        sub ebp, 0Ch
        mov ecx, 1234h
        jmp StubEdgeB } }
static long long g_tick; static int g_spin = 0;
static void __cdecl FakeLimiter() { g_tick += Freq() / 60; while (Now() < g_tick) YieldProcessor(); }
int wmain(int c, wchar_t** v) {
    verbose = getenv("V") != nullptr; setvbuf(stdout, nullptr, _IONBF, 0); SetUnhandledExceptionFilter(Crash);
    LogOpen(v[3]); g_testBase = (uint8_t*)LoadLibraryExW(v[1], nullptr, DONT_RESOLVE_DLL_REFERENCES); fs = LoadLibraryExW(v[2], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_testBase || !fs) { printf("load failed %lu\n", GetLastError()); return 2; }
    g_fs = (uint8_t*)fs; g_cfg.fps = 120; g_cfg.enabled = true;
    HWND wnd = CreateWindowExW(0, L"STATIC", L"t", WS_POPUP, 0, 0, 3440, 1440, 0, 0, 0, 0); SetWindowPos(wnd, 0, 0, 0, 3440, 1440, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING);
    DWORD o; VirtualProtect(g_testBase + 0x9d000, 0x2000, PAGE_EXECUTE_READWRITE, &o);
    CHECK("InstallMod", InstallMod(), 1);
    At<void*>(g_testBase, 0x9e5d4) = app; At<void*>(g_testBase, 0x9e5d8) = frame; At<void*>(g_testBase, 0x9e5dc) = rh; At<HWND>(g_testBase, 0x9e5b0) = wnd;
    void* pScreen = Proto(24, 4, 7); void* pRT = Proto(24, 5, 7); void* pTex = Proto(24, 6, 7);
    printf("prototypes %p %p %p, d3d11 module %p\n", pScreen, pRT, pTex, GetModuleHandleW(L"mmf2d3d11.dll"));
    screen = NewSurf(); Create(screen, 3440, 1440, pScreen); g_gfx = (uint8_t*)GetModuleHandleW(L"mmf2d3d11.dll");
    CHECK("screen class", (uint8_t*)*(void**)screen->impl == DVA(0x1007ab48), 1);
    Ord<void(__thiscall*)(Surf*, HWND)>(340)(screen, wnd);
    uint8_t* d = At<uint8_t*>(screen->impl, 0x60); dev = At<ID3D11Device*>(d, 4); ctx = At<ID3D11DeviceContext*>(d, 8); printf("device %p context %p screen %p/%p\n", dev, ctx, At<void*>(d, 0x58), screen->impl);
    Surf* one = NewSurf(); Create(one, 860, 360, pRT); CHECK("render target class", (uint8_t*)*(void**)one->impl == DVA(0x1007a3d8), 1);
    Begin(screen, 1, 0xff000000);       // the runtime too draws its targets while the window is "open"
    pic = NewSurf(); Create(pic, 32, 16, Proto(24, 0, 0)); { Vt<void*(__thiscall*)(void*)>(pic->impl, 0x50)(pic->impl); uint8_t* px = At<uint8_t*>(pic->impl, 0x38); int pitch = At<int>(pic->impl, 0x40);
      for (int y = 0; y < 16; y++) for (int x = 0; x < 32; x++) { uint8_t* q = px + y * pitch + x * 3; q[0] = (uint8_t)(x * 7 + 20); q[1] = (uint8_t)(y * 14 + 20); q[2] = (x ^ y) & 1 ? 250 : 40; } Vt<void(__thiscall*)(void*)>(pic->impl, 0x54)(pic->impl); }
    auto get = (void*(__stdcall*)(int))GetProcAddress((HMODULE)g_gfx, "SEGetSIPrototype"); void* pMos = get(8); auto newSheet = [&] { return Vt<void*(__thiscall*)(void*, int, int)>(pMos, 8)(pMos, 2048, 2048); };
    auto part = [&](void* sheet, Surf* from) { int box[4] = {}; auto* p = Vt<uint8_t*(__thiscall*)(void*, void*, int*)>(sheet, 0x1a4)(sheet, from->impl, box); printf("     part %p at %d,%d %d,%d\n", p, box[0], box[1], box[2], box[3]); return p; };
    Surf* picRT = pic; Surf partS = {}, partL = {}; partS.impl = part(newSheet(), picRT); pic = &partS; CHECK("a part of a sheet", *(uint8_t**)partS.impl == DVA(0x1007a048), 1);
    // before the patches: the picture as the game draws it
    o_Line = (TLine)DVA(0x1000b530); Begin(one, 1, 0xff000000); Vt<void(__thiscall*)(void*, int, int, int, int, int, unsigned)>(screen->impl, 0x160)(screen->impl, 5, 5, 9, 5, 0, 0xffffff); End(one);
    Begin(one, 1, 0xff000000); { void* s = screen->impl; auto L = Vt<void(__thiscall*)(void*, int, int, int, int, int, unsigned)>(s, 0x160); void* t = one->impl; Fill(t, 0, 0, 860, 360, 0x302010); Fill(t, 10, 20, 30, 40, 0x0000ff); Fill(t, 859, 359, 1, 1, 0x00ff00); Blit(pic->impl, t, 100, 50, 32, 16); Blit(pic->impl, t, 845, 350, 32, 16); BlitEx(pic->impl, t, 200, 100, 2, 3, 32, 16, 0); Smooth(t); L(s, 300, 100, 340, 100, 0, 0xffffff); L(s, 300, 110, 300, 150, 0, 0xffff00); L(s, 440, 200, 400, 200, 0, 0x0000ff); L(s, 400, 260, 400, 210, 0, 0x00ff00); } End(one);
    Img base = Read(one->impl); CHECK("unpatched picture: width", base.w, 860); printf("     pixels: bg %06X box %06X pic %06X line %06X\n", base.at(0, 0), base.at(12, 22), base.at(101, 50), base.at(310, 100));
    CHECK("unpatched: background", base.at(0, 0), 0x102030); CHECK("unpatched: rectangle", base.at(12, 22), 0xff0000);
    TestInstallFill(); g_fault = "fps"; CHECK("a signature that differs = not installed", InterpInstall(g_testBase, g_fs), 0); g_fault = "";
    CHECK("InterpInstall", InterpInstall(g_testBase, g_fs), 1); g_screen = At<uint8_t*>(d, 0x58);
    At<int>(app, 0x78) = 60;
    InterpRoomStart(860, 360, wnd); printf("     N = %d, on = %d\n", g_n, g_on); CHECK("N at 3440x1440", g_n, g_rateOk ? 2 : 1); g_rateOk = true; Update(); g_n = 4;
    // N = 1 targets of before still work, then the same scene at N = 4
    Begin(one, 1, 0xff000000); Scene(one->impl); End(one); Img again = Read(one->impl); CHECK("patched, old target: pixels that differ", Diff(again, base, 1), 0);
    Surf* big = NewSurf(); Create(big, 860, 360, pRT); Begin(big, 1, 0xff000000); Scene(big->impl); End(big); Img b4 = Read(big->impl); Where(b4, base, 4); CHECK("N=4 picture: width", b4.w, 3440); CHECK("N=4 picture: height", b4.h, 1440); CHECK("N=4 vs original: pixels that differ", Diff(b4, base, 4), 0);
    // a large target as source of another one (layer effects) and nested targets (viewport back)
    Surf* big2 = NewSurf(); Create(big2, 860, 360, pRT); Begin(big2, 1, 0xff000000); Fill(big2->impl, 0, 0, 5, 5, 0xffffff); Begin(big, 0, 0); Fill(big->impl, 10, 20, 30, 40, 0x0000ff); End(big); Blit(big->impl, big2->impl, 0, 0, 860, 360); End(big2);
    CHECK("copy of an enlarged target, nested: pixels that differ", Diff(Read(big2->impl), base, 4), 0);
    // the picture on the window
    Blit(big->impl, screen->impl, 0, 0, 860, 360); End(screen); Begin(screen, 1, 0xff000000);
    // read back in game pixels
    { void* pMem = Proto(24, 0, 0); Surf *m1 = NewSurf(), *m4 = NewSurf(); Create(m1, 860, 360, pMem); Create(m4, 860, 360, pMem); Blit(one->impl, m1->impl, 0, 0, 860, 360); Blit(big->impl, m4->impl, 0, 0, 860, 360);
      auto lock = [](Surf* s) { return Vt<uint8_t*(__thiscall*)(void*)>(s->impl, 0x50)(s->impl); }; uint8_t *a = lock(m1), *b = lock(m4); int pitch = At<int>(m1->impl, 0x40), bad = 0, some = 0; if (!a) a = At<uint8_t*>(m1->impl, 0x38); if (!b) b = At<uint8_t*>(m4->impl, 0x38);
      if (a && b) { a = At<uint8_t*>(m1->impl, 0x38); b = At<uint8_t*>(m4->impl, 0x38); for (int y = 0; y < 360; y++) for (int x = 0; x < 860 * 3; x++) { bad += a[y * pitch + x] != b[y * pitch + x]; some += a[y * pitch + x] != 0; } } printf("     read back: pitch %d, %d bytes set\n", pitch, some); CHECK("read back: something is there", some > 900000, 1); CHECK("read back in game pixels: bytes that differ", bad, 0); }
    // the background copy for shaders: at its place, and taken from the shifted place for a shifted sprite
    { auto grab = [&](Surf* t, float ox, float oy) { Begin(t, 0, 0); g_offRT = Top(); g_ox = ox; g_oy = oy; void* k = HkCapture(g_screen, nullptr, 100, 50, 32, 16); g_ox = g_oy = 0; End(t); return k ? Read(k) : Img(); };
      Img k4 = grab(big, 0, 0); CHECK("background copy: width", k4.w, 128); int bad = 0; for (int y = 0; y < k4.h; y++) for (int x = 0; x < k4.w; x++) bad += k4.at(x, y) != b4.at(400 + x, 200 + y); CHECK("background copy: pixels that differ", bad, 0);
      k4 = grab(big, -1.5f, 0.5f); bad = 0; for (int y = 0; y < k4.h; y++) for (int x = 0; x < k4.w; x++) bad += k4.at(x, y) != b4.at(400 - 6 + x, 200 + 2 + y); CHECK("background copy of a shifted sprite: pixels that differ", bad, 0); }
    // pictures shifted by half a pixel
    { Surf* t = NewSurf(); Create(t, 860, 360, pRT); auto at = [&](float ox, bool ex) { Begin(t, 1, 0xff000000); g_offRT = Top(); g_ox = ox; if (ex) BlitEx(pic->impl, t->impl, 200, 100, 2, 3, 32, 16, 0); else Blit(pic->impl, t->impl, 100, 50, 32, 16); g_ox = 0; End(t); return Read(t->impl); };
      for (int ex = 0; ex < 2; ex++) { Img a = at(0, ex), b = at(0.5f, ex); int bad = 0, set = 0; for (int y = 0; y < a.h; y++) for (int x = 2; x < a.w; x++) { bad += b.at(x, y) != a.at(x - 2, y); set += a.at(x, y) != 0; } CHECK(ex ? "scaled picture +0.5 px = 2 screen pixels: differ" : "picture +0.5 px = 2 screen pixels: differ", bad, 0); CHECK("   it was drawn", set > 7000, 1); } }
    // sprites: real drawing loop with a halfway picture
    At<void*>(engine, 0) = globals; At<void*>(engine, 0xc2) = elist; At<void*>(elist, 8) = spr[0]; At<int>(engine, 0xca) = 0; At<void*>(engine, 0xce) = layersE; At<void*>(rh, 0) = engine; g_uw.viewW = 860; g_uw.viewH = 360;
    auto set = [&](int f) { Spr(0, 100 + 3 * f, 50, 10, 10, 1, true); Spr(1, 200 - 1 * f, 80 + f, 10, 10, 1, true); Spr(2, 300 + 200 * f, 100, 10, 10, 1, true); Spr(3, 400 - 2 * f, 200, 16, 16, 1, false); Spr(4, 500 - 2 * f, 200, 16, 16, 1, false); Spr(5, 16, 39, 20, 8, 2, true, 0x800); Spr(6, 850 + 10 * (f ? 1 : 0), 300, 10, 10, 1, true); Spr(7, 700, 10 + 2 * f, 7, 7, 1, true); };
    set(0); InterpReset(); Img s0 = Draw(big, true); Box("first picture of a room: as it is", s0, 0xff0000, 400, 200, 40, 40); CHECK("first picture: nothing moved", g_any, 0);
    set(1); Img s1 = Draw(big, true); CHECK("second: something moved", g_any, 1);
    Box("3 px to the right = 1.5 px back", s1, 0xff0000, 412 - 6, 200, 40, 40); Box("diagonal 1 px = half a pixel", s1, 0x00ff00, 796 + 2, 324 - 2, 40, 40);
    Box("teleport: only the layer's movement (2 left)", s1, 0x0000ff, 2000 + 4, 400, 40, 40); Box("backdrop", s1, 0xffff00, 1592 + 4, 800, 64, 64); Box("pinned HUD stays", s1, 0xff00ff, 64, 156, 80, 32);
    Box("sprite that just left the picture is drawn halfway in", s1, 0xffffff, 3420, 1200, 20, 40);
    set(1); Img s2 = Draw(big, true); CHECK("nothing moves: no second picture", g_any, 0); Box("standing still = exact", s2, 0xff0000, 412, 200, 40, 40);
    set(2); Img s3 = Draw(big, false); Box("exact picture", s3, 0xff0000, 424, 200, 40, 40); set(3); Img s4 = Draw(one, true); Box("N=1 target: whole pixels", s4, 0xff0000, 109 - 1, 50, 10, 10);
    At<int>(rh, 0xb0) = 500; set(4); Draw(big, true); CHECK("camera cut: nothing halfway", g_any, 0);
    // backdrops at the edge of the picture
    { int lim[2] = { 859, 359 }, bad = 0, wrong = 0; void* k[4] = { g_keepA, g_dropA, g_keepB, g_dropB }; g_keepA = (void*)Kept; g_dropA = (void*)Dropped; g_keepB = (void*)KeptB; g_dropB = (void*)Dropped;
      for (int e = 0; e <= 16; e += 16) { g_edge = e; for (int l = 830; l < 890; l++) for (int t = 340; t < 390; t += 7) { bool want = l <= 859 + e && t <= 359 + e; bad += EdgeA(l, t, l + 16, t + 16, lim) != (int)want; wrong += EdgeB(l, t, l + 16, t + 16, lim) != (int)want; }
        for (int x = -40; x < 10; x++) for (int y = -40; y < 10; y += 7) { bool want = x >= -e && y >= -e; bad += EdgeA(x - 16, y - 16, x, y, lim) != (int)want; wrong += EdgeB(x - 16, y - 16, x, y, lim) != (int)want; } }
      CHECK("edge of backdrops: wrong answers", bad, 0); CHECK("edge of added backdrops: wrong answers", wrong, 0); g_keepA = k[0]; g_dropA = k[1]; g_keepB = k[2]; g_dropB = k[3]; g_edge = 16; }
    // the exe's own drawing sequence at 60 steps per second, with the second picture in its wait
    { int n = Imports(); printf("     %d imports filled in\n", n); static uint8_t subs[0x40]; At<void*>(frame, 0x18) = screen; At<void*>(frame, 0x980) = big; At<void*>(frame, 0x984) = subs; At<HWND>(g_testBase, 0x9e5b4) = wnd; At<int>(g_testBase, 0x9e5bc) |= 0x50; At<int>(frame, 0xc) = 0;
      At<void*>(engine, 0x32) = screen->impl; At<void*>(engine, 0x2e) = screen; At<HWND>(engine, 4) = wnd; End(screen); o_Limiter = FakeLimiter; memset(&g_st, 0, sizeof g_st); g_lastShown = 0; g_tick = Now();
      auto run = [&](int from, int to, int speed) { for (int f = from; f < to; f++) { set(0); for (int i = 0; i < 8; i++) { int d = i == 5 ? 0 : (f % 40) * speed; for (int k : { 0x20, 0x44, 0x4c }) At<int>(spr[i], k) += d; } HkDraw(); if (f == to - 2) printf("     half picture: %u shifted of %u\n", g_st.shifted, g_st.sprites); HkLimiter(); } };
      At<int>(rh, 0xb0) = 500; At<uint8_t>(rh, 0x4c8) = 0; run(0, 121, 1); Stats st = g_st; InterpCommand("fps", 0, 0);
      CHECK("121 steps: second pictures", st.seconds >= 117 && st.seconds <= 120, 1); double gap = st.gapSum / st.gaps; CHECK("one picture every 8.33 ms (average within 0.1)", gap > 8.2 && gap < 8.5, 1);
      auto step = [&](int f) { set(0); for (int i = 0; i < 8; i++) for (int k : { 0x20, 0x44, 0x4c }) At<int>(spr[i], k) += i == 5 ? 0 : f; HkDraw(); };
      step(10); HkLimiter(); step(13); Box("natural picture of a step: halfway", Read(big->impl), 0xff0000, (100 + 13) * 4 - 6, 200, 40, 40); unsigned late = g_st.late; HkLimiter(); CHECK("reading the picture took too long: second one skipped as late", g_st.late - late, 1); step(10); HkLimiter(); step(13); HkLimiter(); Box("second picture: exact", Read(big->impl), 0xff0000, (100 + 13) * 4, 200, 40, 40);
      step(13); CHECK("standing still: no second picture asked", g_second, 0); HkLimiter();
      At<int16_t>(rh, 0x30) = 1; step(15); CHECK("leaving the room: exact picture only", g_second, 0); Box("leaving the room", Read(big->impl), 0xff0000, 115 * 4, 200, 40, 40); HkLimiter(); At<int16_t>(rh, 0x30) = 0;
      step(16); At<void*>(g_testBase, 0x9e5dc) = nullptr; HkLimiter(); At<void*>(g_testBase, 0x9e5dc) = rh; CHECK("room gone during the wait: nothing drawn, no crash", 1, 1);
      At<int>(rh, 0x4d8) = 1; step(18); CHECK("a step is owed: no second picture", g_second, 0); At<int>(rh, 0x4d8) = 0;
      // a scrolling room: +0x1a7 set in every step, +0x4c8 never (found in the first game run, 2026-12-24)
      At<uint8_t>(rh, 0x4c8) = 0; step(20); CHECK("first picture of a room, not shown: no second picture", g_second, 0); HkLimiter();
      { static TVoid real = o_Draw; o_Draw = [] { At<uint8_t>(Rh(), 0x1a7) = 0; real(); At<uint8_t>(Rh(), 0x4c8) = 0; };
        unsigned n0 = g_st.seconds; for (int k = 0; k < 20; k++) { At<uint8_t>(rh, 0x4c8) = 0; At<uint8_t>(rh, 0x1a7) = 4; step(22 + k); HkLimiter(); }
        CHECK("scrolling room: a second picture in every step", g_st.seconds - n0 >= 18, 1); o_Draw = real; At<uint8_t>(rh, 0x4c8) = 1; }
      // cost with a very full room
      static uint8_t many[6000][0xc0]; for (int i = 0; i < 6000; i++) { memset(many[i], 0, 0xc0); At<void*>(many[i], 0x10) = i < 5999 ? many[i + 1] : nullptr; At<unsigned>(many[i], 0x14) = 0x80; At<void*>(many[i], 0xb4) = own[3]; At<int>(many[i], 0x20) = i; } At<void*>(elist, 8) = many[0];
      long long t0 = Now(); for (int k = 0; k < 100; k++) { for (int i = 0; i < 6000; i++) At<int>(many[i], 0x20)++; BuildOffsets(engine); } double ms = Ms(Now() - t0) / 100; printf("     positions of 6000 sprites: %.3f ms per step\n", ms); CHECK("6000 sprites under 0.5 ms", ms < 0.5, 1); At<void*>(elist, 8) = spr[0];
    }
    // other window sizes; sheets of images keep their size
    auto size = [&](int x, int y) { SetWindowPos(wnd, 0, 0, 0, x, y, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING); };
    size(1920, 1080); InterpRoomStart(640, 360, wnd); CHECK("N at 1920x1080", g_n, g_rateOk ? 3 : 1); size(2560, 1080); InterpRoomStart(854, 360, wnd); CHECK("N at 2560x1080", g_n, g_rateOk ? 3 : 1); size(1280, 720); InterpRoomStart(640, 360, wnd); g_rateOk = true; g_n = 2;
    { void* m = newSheet(); CHECK("sheet class", *(uint8_t**)m == DVA(0x1007a214), 1); partL.impl = part(m, picRT); D3D11_TEXTURE2D_DESC td = {}; if (At<ID3D11Texture2D*>(m, 0x64)) At<ID3D11Texture2D*>(m, 0x64)->GetDesc(&td); CHECK("sheet of images at N=2 keeps its size", td.Width, 2048);
      pic = &partL; Surf* two = NewSurf(); Create(two, 860, 360, pRT); Begin(two, 1, 0xff000000); Scene(two->impl); End(two); Img b2 = Read(two->impl); CHECK("N=2 picture: width", b2.w, 1720); Where(b2, base, 2); CHECK("N=2 vs original: pixels that differ", Diff(b2, base, 2), 0); }
    g_cfg.enabled = false; Update(); CHECK("Enabled=0: off", g_on || g_n != 1 || g_edge, 0); g_cfg.enabled = true;
    g_want = false; Update(); Surf* off = NewSurf(); Create(off, 860, 360, pRT); Begin(off, 1, 0xff000000); Scene(off->impl); End(off); CHECK("switched off: width", Read(off->impl).w, 860); CHECK("switched off: pixels that differ", Diff(Read(off->impl), base, 1), 0);
    printf("%d checks, %d failed\n", checks, fails); fflush(stdout); TerminateProcess(GetCurrentProcess(), fails ? 1 : 0); return 0;
}
