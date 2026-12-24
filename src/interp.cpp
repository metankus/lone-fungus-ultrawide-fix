// 120 pictures per second for a game whose logic runs in whole steps, 60 per second (Clickteam Fusion 2.5, build 295, D3D11).
// The logic, the timers and the input are not touched. After each step the runtime draws one picture; the mod turns that into two:
//   1. the runtime's own picture shows every sprite halfway between its last and its new position,
//   2. half a step later, while the runtime waits for the next step, the same sprites are drawn at their real position.
// Positions are whole game pixels (4 screen pixels at 1440p), too coarse for a half step. So the render targets are made
// N times larger with an N times larger viewport; the runtime keeps calculating in game pixels, textures are drawn N times larger.
#ifdef LF_FPS
#include "ultrawide.h"
#include "interp.h"
#include "log.h"
#include <d3d11.h>
#include <cmath>
#include <cstring>

bool SigOk(const uint8_t* p, const char* s);

static uint8_t *g_exe = nullptr, *g_fs = nullptr, *g_gfx = nullptr;     // exe, mmfs2.dll, mmf2d3d11.dll
static inline uint8_t* EVA(uint32_t va) { return g_exe + (va - 0x400000); }
static inline uint8_t* SVA(uint32_t va) { return g_fs + (va - 0x10000000); }
static inline uint8_t* DVA(uint32_t va) { return g_gfx + (va - 0x10000000); }

static bool g_installed = false, g_want = true, g_rateOk = false, g_on = false;    // g_on = wanted and possible in this room
static int g_n = 1;                         // size factor for new render targets
static int g_edge = 0;                      // backdrops are kept this many pixels past the edge of the picture
static int g_clipPad = 0;                   // the same for the sprites of a halfway picture
static bool g_natural = false;              // the runtime draws the picture of a step
static bool g_half = false;                 // ... and shows the sprites halfway
static bool g_second = false;               // the second picture is still to be drawn
static bool g_any = false;                  // something visible moved
static float g_ox = 0, g_oy = 0;            // shift of the sprite being drawn, in game pixels
static void* g_offRT = nullptr;             // the render target it applies to
static int g_cap = 0;                       // a shader's copy of the background is made: 1 = for a shifted sprite, 2 = for another one
static uint8_t* g_screen = nullptr;         // the graphics module's screen object

static long long Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static long long Freq() { static long long f = 0; if (!f) { LARGE_INTEGER q; QueryPerformanceFrequency(&q); f = q.QuadPart; } return f; }
static double Ms(long long t) { return t * 1000.0 / Freq(); }

static struct Stats {
    unsigned steps, seconds, still, late, blocked, sprites, shifted, rtBig, rtPlain;
    double cost, costMax, build, buildMax, gapMin, gapMax, gapSum; unsigned gaps;
} g_st;
static int g_trace = 0;
static long long g_lastShown = 0;
static void Shown(const char* kind) {
    long long t = Now();
    if (g_lastShown) {
        double gap = Ms(t - g_lastShown);
        if (gap < 200) {
            if (!g_st.gaps || gap < g_st.gapMin) g_st.gapMin = gap;
            if (gap > g_st.gapMax) g_st.gapMax = gap;
            g_st.gapSum += gap; g_st.gaps++;
        }
        if (g_trace > 0) { g_trace--; LogLine("fps: %s +%.2f ms, %u of %u sprites shifted", kind, gap, g_st.shifted, g_st.sprites); }
    }
    g_lastShown = t;
}

// ---- render targets
// N is stored in the texture itself, so targets made before a change of N, or left at 1, are drawn correctly too.
static const GUID kScaleId = { 0x7d0f3a52, 0x5a1c, 0x4c0e, { 0x9b, 0x41, 0x2e, 0x6a, 0x90, 0x17, 0xc3, 0x5d } };
static int TexN(ID3D11DeviceChild* tex) {
    UINT size = sizeof(int);
    int n = 1;
    if (!tex || FAILED(tex->GetPrivateData(kScaleId, &size, &n)) || size != sizeof(int) || n < 1 || n > 8) return 1;
    return n;
}
static int RtN(void* rt) {
    if (!rt || *(uint8_t**)rt != DVA(0x1007a3d8)) return 1;     // only plain render targets
    return TexN(At<ID3D11Texture2D*>(rt, 0x64));
}
// The render target in use (null = the window)
static void* Top() {
    int n = g_screen ? At<int>(g_screen, 0xe0) : 0;
    return n > 0 && n <= 6 ? At<void*>(g_screen, 0xe0 + n * 4) : nullptr;
}
// Which N a texture has that is about to be drawn. Remembered only for the time of one render target.
static struct { void* srv; unsigned gen; int n; } g_srvs[256];
static unsigned g_srvGen = 1;
static int SrvN(void* srv) {
    if (!srv) return 1;
    auto& c = g_srvs[((uintptr_t)srv >> 4) * 2654435761u >> 24];
    if (c.srv == srv && c.gen == g_srvGen) return c.n;
    ID3D11Resource* r = nullptr;
    ((ID3D11ShaderResourceView*)srv)->GetResource(&r);
    int n = TexN(r);
    if (r) r->Release();
    c = { srv, g_srvGen, n };
    return n;
}

// CreateTexture2D of a render target. The 2048x2048 sheets the runtime collects its images in are made here too: they keep their size.
static HRESULT __stdcall HkCreateRT(uint8_t* rt, ID3D11Device* dev, const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** tex) {
    g_srvGen++;
    unsigned n = g_installed && *(uint8_t**)rt == DVA(0x1007a3d8) ? g_n : 1, w = desc->Width, h = desc->Height;
    if (n > 1 && w > 0 && h > 0 && w * n <= 16384 && h * n <= 16384 && (unsigned long long)w * n * h * n <= 24000000ull) {
        D3D11_TEXTURE2D_DESC d = *desc;
        d.Width = w * n; d.Height = h * n;
        HRESULT hr = dev->CreateTexture2D(&d, init, tex);
        if (SUCCEEDED(hr) && *tex) {
            int v = (int)n;
            if (SUCCEEDED((*tex)->SetPrivateData(kScaleId, sizeof v, &v))) {
                if (g_st.rtBig++ < 6) LogLine("fps: render target %ux%u is %ux%u", w, h, d.Width, d.Height);
                return hr;
            }
            (*tex)->Release();
            *tex = nullptr;
        }
        static bool once = false;
        if (!once) { once = true; LogLine("fps: render target %ux%u could not be enlarged (%08lX)", w, h, hr); }
    }
    g_st.rtPlain++;
    return dev->CreateTexture2D(desc, init, tex);
}
static __declspec(naked) void StubCreateRT() {      // replaces: mov eax,[ebx] / push ecx / push ebx / call [eax+14h]; esi = the surface
    __asm {
        pop eax
        push ecx
        push ebx
        push esi
        push eax
        jmp HkCreateRT
    }
}

// RSSetViewports when a render target is put in use; the runtime's sprite batch gets the size in game pixels after this
static void __stdcall HkSetViewport(void* rt, ID3D11DeviceContext* ctx, UINT count, const D3D11_VIEWPORT* vp) {
    g_srvGen++;
    D3D11_VIEWPORT v = *vp;
    int n = RtN(rt);
    v.Width *= n; v.Height *= n;
    ctx->RSSetViewports(count, &v);
}
static __declspec(naked) void StubSetViewport() {   // replaces: call [eax+0B0h], edi = the render target
    __asm {
        pop eax
        push edi
        push eax
        jmp HkSetViewport
    }
}

// Back to the outer target: the saved viewport is in its real pixels, the sprite batch and the projection need game pixels
static void* o_SetBatchViewport = nullptr;
static void __cdecl FixViewport(uint8_t* rt) {
    g_srvGen++;
    uint8_t* screen = At<uint8_t*>(rt, 0x74);
    int c = screen ? At<int>(screen, 0xe0) : 0;
    int n = c > 0 && c <= 6 ? RtN(At<void*>(screen, 0xe0 + c * 4)) : 1;
    if (n > 1) { At<float>(rt, 0x84) /= n; At<float>(rt, 0x88) /= n; }
}
static __declspec(naked) void StubRestoreViewport() {
    __asm {
        pushad
        push edi
        call FixViewport
        add esp, 4
        popad
        jmp dword ptr [o_SetBatchViewport]
    }
}

// ---- drawing
static inline bool Shifted() { return !g_cap && (g_ox != 0 || g_oy != 0) && Top() == g_offRT; }
static inline float Snap(float v, int n) { return floorf(v * n + 0.5f) / n; }      // to whole pixels of the render target

// SpriteBatch::Draw(texture, position*, source rectangle*, colour, rotation, origin*, scale*, depth)
static void* o_BatchDraw = nullptr;
static void __cdecl PrepDraw(void* srv, void** a) {
    int n = SrvN(srv);
    bool move = Shifted(), cap = g_cap == 1;
    if (n == 1 && !move && !cap) return;
    static float pos[2], org[2], scl[2];
    static LONG src[4];
    const float *p = (float*)a[0], *o = (float*)a[2], *s = (float*)a[3];
    const LONG* r = (LONG*)a[1];
    float dx = 0, dy = 0;
    if (move) { int t = RtN(g_offRT); dx = Snap(g_ox, t); dy = Snap(g_oy, t); }
    pos[0] = p[0] + dx; pos[1] = p[1] + dy;
    org[0] = o[0] * n; org[1] = o[1] * n;
    scl[0] = s[0] / n; scl[1] = s[1] / n;
    // the background under a shifted sprite: the source moves instead, the copy stays in its place
    int cx = cap ? (int)floorf(g_ox * n + 0.5f) : 0, cy = cap ? (int)floorf(g_oy * n + 0.5f) : 0;
    src[0] = r[0] * n + cx; src[1] = r[1] * n + cy; src[2] = r[2] * n + cx; src[3] = r[3] * n + cy;
    a[0] = pos; a[1] = src; a[2] = org; a[3] = scl;
}
static __declspec(naked) void StubBatchDraw() {     // ecx = batch, edx = texture, xmm0-2 = colour, rotation, depth
    __asm {
        push ecx
        push edx
        sub esp, 48
        movups [esp], xmm0
        movups [esp + 16], xmm1
        movups [esp + 32], xmm2
        lea eax, [esp + 60]                 // the arguments: 48 + two registers + the return address
        push eax
        push edx
        call PrepDraw
        add esp, 8
        movups xmm0, [esp]
        movups xmm1, [esp + 16]
        movups xmm2, [esp + 32]
        add esp, 48
        pop edx
        pop ecx
        jmp dword ptr [o_BatchDraw]
    }
}

// ---- filters. At its own size a picture looks the same with the linear filter as without it in the game's own targets (one texture
// pixel per pixel), but in an enlarged target the linear filter blurs every edge. Three places ask for it: objects with smoothing on,
// shaders with a filter of their own (Bloom30: life points, logo) and all texts (NanoVG). Scaled and turned sprites keep it.
static int __cdecl BlursOnly(void* srv, float sx, float sy, float angle) {
    return fabsf(sx) == 1 && fabsf(sy) == 1 && fmodf(angle, 90.0f) == 0 && SrvN(srv) == 1 && RtN(Top()) > 1;
}
static __declspec(naked) void StubSmooth() {        // replaces: and edx, 3 / mov [ebp+34h], edx; a jump on the zero flag follows
    __asm {
        and edx, 3
        mov [ebp + 34h], edx
        jz done
        push eax
        push ecx
        push dword ptr [ebp + 24h]          // angle
        push dword ptr [esp + 0ach]         // scale y: [esp+9ch] of the function, + return address, 3 pushes
        push dword ptr [esp + 0ach]         // scale x: [esp+98h], + return address, 4 pushes
        push dword ptr [ebp + 0ch]          // texture
        call BlursOnly
        add esp, 16
        test eax, eax
        pop ecx
        pop eax
        jz keep
        mov dword ptr [ebp + 34h], 0
    keep:
        cmp dword ptr [ebp + 34h], 0
    done:
        ret
    }
}

static __declspec(naked) void StubFxFilter() {      // replaces: cmp edx, -1 / cmovne eax, edx; edx = the shader's own filter, eax = the object's
    __asm {
        cmp edx, -1
        cmovne eax, edx
        test eax, eax
        jz done
        push eax
        push ecx
        sub esp, 128
        movups [esp], xmm0
        movups [esp + 16], xmm1
        movups [esp + 32], xmm2
        movups [esp + 48], xmm3
        movups [esp + 64], xmm4
        movups [esp + 80], xmm5
        movups [esp + 96], xmm6
        movups [esp + 112], xmm7
        push dword ptr [ebp + 24h]          // angle
        push dword ptr [esp + 12ch]         // scale y: [esp+9ch] of the function, + 128, + return address, 3 pushes
        push dword ptr [esp + 12ch]         // scale x
        push dword ptr [ebp + 0ch]          // texture
        call BlursOnly
        add esp, 16
        movups xmm0, [esp]
        movups xmm1, [esp + 16]
        movups xmm2, [esp + 32]
        movups xmm3, [esp + 48]
        movups xmm4, [esp + 64]
        movups xmm5, [esp + 80]
        movups xmm6, [esp + 96]
        movups xmm7, [esp + 112]
        add esp, 128
        test eax, eax
        pop ecx
        pop eax
        jz done
        xor eax, eax                        // D3D11_FILTER_MIN_MAG_MIP_POINT
    done:
        ret
    }
}
// PSSetSamplers of the text renderer. call = its draw call (+4 texture number), nvg +50h textures (28 bytes: +0 number, +14h type), +5Ch count
static void __cdecl TextFilter(uint8_t* nvg, uint8_t* call, ID3D11DeviceContext* ctx, UINT slot, UINT count, ID3D11SamplerState** s) {
    static ID3D11SamplerState* point = nullptr;
    static bool tried = false;
    if (RtN(Top()) > 1) {
        uint8_t* t = At<uint8_t*>(nvg, 0x50);
        for (int i = 0, c = At<int>(nvg, 0x5c); i < c; i++, t += 28) {
            if (At<int>(t, 0) != At<int>(call, 4)) continue;
            if (At<int>(t, 0x14) != 1) break;       // 1 = one byte per pixel = the characters
            if (!tried) {
                tried = true;
                ID3D11Device* dev = nullptr;
                ctx->GetDevice(&dev);
                D3D11_SAMPLER_DESC d = {};
                d.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                d.AddressU = d.AddressV = d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                d.MaxAnisotropy = 1; d.ComparisonFunc = D3D11_COMPARISON_NEVER; d.MaxLOD = D3D11_FLOAT32_MAX;
                if (!dev || FAILED(dev->CreateSamplerState(&d, &point))) { point = nullptr; LogLine("fps: no filter for texts, they stay smooth"); }
                if (dev) dev->Release();
            }
            if (point) s = &point;
            break;
        }
    }
    ctx->PSSetSamplers(slot, count, s);
}
static __declspec(naked) void StubTextFilter() {    // replaces: call [esi+28h] / mov esi, [ebp-8]; ebx = the renderer, 4 arguments to clean up
    __asm {
        pop esi
        push dword ptr [ebp - 8]
        push ebx
        call TextFilter
        add esp, 24
        push esi
        mov esi, [ebp - 8]
        ret
    }
}

// Coloured rectangles: four corners { x, y, z, r, g, b, a }, all locals of the caller
typedef void(__fastcall* TQuad)(void* batch, void*, float*, float*, float*, float*);
static TQuad o_Quad = nullptr;
static void __fastcall HkQuad(void* batch, void* edx, float* a, float* b, float* c, float* d) {
    if (Shifted()) {
        int t = RtN(g_offRT);
        float dx = Snap(g_ox, t), dy = Snap(g_oy, t);
        for (float* v : { a, b, c, d }) { v[0] += dx; v[1] += dy; }
    }
    o_Quad(batch, edx, a, b, c, d);
}

// A line is a few screen pixels wide at most: in an enlarged target it has to be a rectangle (or a slanted one)
typedef int(__fastcall* TLine)(uint8_t* screen, void*, int x1, int y1, int x2, int y2, int unused, unsigned color);
static TLine o_Line = nullptr;
static int __fastcall HkLine(uint8_t* screen, void* edx, int x1, int y1, int x2, int y2, int unused, unsigned color) {
    if (RtN(Top()) == 1) return o_Line(screen, edx, x1, y1, x2, y2, unused, color);
    ((void(__fastcall*)(void*, void*, int))DVA(0x10008e20))(screen, nullptr, 0);
    float r = (color & 255) / 255.0f, g = (color >> 8 & 255) / 255.0f, b = (color >> 16 & 255) / 255.0f;
    bool flat = abs(x2 - x1) >= abs(y2 - y1);
    if (flat ? x1 > x2 : y1 > y2) { int t = x1; x1 = x2; x2 = t; t = y1; y1 = y2; y2 = t; }
    float ax = (float)x1, ay = (float)y1, bx = (float)x2, by = (float)y2, wx = flat ? 0.0f : 1.0f, wy = flat ? 1.0f : 0.0f;
    // the game's lines cover the pixels on both sides (its graphics state makes them 1.4 pixels wide; measured, tests\host_fps.cpp)
    float v[4][7] = { { ax - wx, ay - wy, 0, r, g, b, 1 }, { bx - wx, by - wy, 0, r, g, b, 1 }, { bx + wx, by + wy, 0, r, g, b, 1 }, { ax + wx, ay + wy, 0, r, g, b, 1 } };
    HkQuad(At<void*>(screen, 0xa4), nullptr, v[0], v[1], v[2], v[3]);
    if (At<uint8_t>(screen, 0xcf)) {
        ((void(__cdecl*)(void*))DVA(0x10020730))(At<void*>(screen, 0xa4));
        At<uint8_t>(screen, 0xcf) = 0;
    }
    return 1;
}

// A shader that reads the background gets a copy of the picture under its sprite
typedef void*(__fastcall* TCapture)(uint8_t* screen, void*, int x, int y, int w, int h);
static TCapture o_Capture = nullptr;
static void* __fastcall HkCapture(uint8_t* screen, void* edx, int x, int y, int w, int h) {
    int was = g_cap;
    g_cap = Shifted() ? 1 : 2;
    void* r = o_Capture(screen, edx, x, y, w, h);
    g_cap = was;
    return r;
}

// Reading a render target back into memory: the caller expects the size in game pixels
static void* o_Staging = nullptr;
static HRESULT __cdecl FixStaging(ID3D11DeviceContext* ctx, ID3D11Resource* tex, HRESULT hr, D3D11_TEXTURE2D_DESC* desc, ID3D11Texture2D** out) {
    int n = FAILED(hr) || !out || !*out ? 1 : TexN(tex);
    if (n == 1) return hr;
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) return E_FAIL;
    D3D11_TEXTURE2D_DESC d;
    (*out)->GetDesc(&d);
    d.Width /= n; d.Height /= n;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
    ID3D11Texture2D* t = nullptr;
    HRESULT rv = dev->CreateTexture2D(&d, nullptr, &t);
    dev->Release();
    if (FAILED(rv)) return rv;
    D3D11_MAPPED_SUBRESOURCE a, b;
    if (SUCCEEDED(rv = ctx->Map(*out, 0, D3D11_MAP_READ, 0, &a))) {
        if (SUCCEEDED(rv = ctx->Map(t, 0, D3D11_MAP_READ_WRITE, 0, &b))) {
            for (unsigned y = 0; y < d.Height; y++) {
                const uint32_t* s = (const uint32_t*)((uint8_t*)a.pData + (y * n + n / 2) * a.RowPitch) + n / 2;
                uint32_t* q = (uint32_t*)((uint8_t*)b.pData + y * b.RowPitch);
                for (unsigned x = 0; x < d.Width; x++, s += n) q[x] = *s;
            }
            ctx->Unmap(t, 0);
        }
        ctx->Unmap(*out, 0);
    }
    if (FAILED(rv)) { t->Release(); return rv; }
    (*out)->Release();
    *out = t;
    desc->Width = d.Width; desc->Height = d.Height;
    return hr;
}
static __declspec(naked) void StubStaging() {       // ecx = context, edx = texture, stack: description*, result**; the caller cleans up
    __asm {
        push edx
        push ecx
        push dword ptr [esp + 10h]
        push dword ptr [esp + 10h]
        call dword ptr [o_Staging]
        add esp, 8
        push dword ptr [esp + 10h]
        push dword ptr [esp + 10h]
        push eax
        push dword ptr [esp + 10h]
        push dword ptr [esp + 10h]
        call FixStaging
        add esp, 20
        pop ecx
        pop edx
        ret
    }
}

// ---- how far each sprite moved in the last step
struct Slot { uint8_t* s; void* owner; unsigned gen; int x, y, w, h; float ox, oy; int dx, dy; uint8_t layer, kind; };
enum { CAP = 16384, MAXSPRITES = 10000, FAR_JUMP = 48, CUT = 64 };
enum { K_KNOWN, K_BACKDROP, K_LAYER, K_STILL };
static Slot g_tab[2][CAP];
static Slot* g_list[MAXSPRITES];
static unsigned g_gen[2] = { 0, 0 }, g_genNext = 1;
static int g_cur = 0, g_lastWinX = 0, g_lastWinY = 0;
static bool g_prevOk = false;

static Slot* Find(int t, uint8_t* s, bool add) {
    unsigned i = ((uintptr_t)s >> 3) * 2654435761u >> 18;
    for (;; i = (i + 1) & (CAP - 1)) {
        Slot& e = g_tab[t][i];
        if (e.gen != g_gen[t]) { if (!add) return nullptr; e.gen = g_gen[t]; e.s = s; return &e; }
        if (e.s == s) return &e;
    }
}
void InterpReset() { g_prevOk = false; g_second = false; }

static void BuildOffsets(uint8_t* engine) {
    uint8_t* rh = Rh();
    int prev = g_cur;
    g_cur ^= 1;
    g_gen[g_cur] = g_genNext++;
    int wx = At<int>(rh, 0xb0), wy = At<int>(rh, 0xb4);
    bool valid = g_prevOk && abs(wx - g_lastWinX) <= CUT && abs(wy - g_lastWinY) <= CUT;
    g_lastWinX = wx; g_lastWinY = wy;
    g_prevOk = true;
    struct Vote { int dx, dy, n; } votes[64] = {};
    int count = 0;
    uint8_t* list = At<uint8_t*>(engine, 0xc2);
    for (uint8_t* s = list ? At<uint8_t*>(list, 8) : nullptr; s && count < MAXSPRITES; s = At<uint8_t*>(s, 0x10)) {
        Slot* c = Find(g_cur, s, true);
        g_list[count++] = c;
        c->owner = At<void*>(s, 0xb4);
        c->x = At<int>(s, 0x20); c->y = At<int>(s, 0x24);
        c->w = At<int>(s, 0x4c) - At<int>(s, 0x44); c->h = At<int>(s, 0x50) - At<int>(s, 0x48);
        c->layer = (uint8_t)(At<uint16_t>(s, 0x18) >> 1 & 63);
        c->ox = c->oy = 0; c->dx = c->dy = 0;
        if (!valid) { c->kind = K_STILL; continue; }
        Slot* p = Find(prev, s, false);
        bool known = p && p->owner == c->owner && p->layer == c->layer;
        if (known) { c->dx = p->x - c->x; c->dy = p->y - c->y; known = abs(c->dx) <= FAR_JUMP && abs(c->dy) <= FAR_JUMP; }
        // an owner is an object (it points to the run header) or a piece of a backdrop layer; those of one layer move as one
        if ((uintptr_t)c->owner < 0x10000 || At<uint8_t*>(c->owner, 8) != rh) {
            c->kind = K_BACKDROP;
            if (known) {
                Vote& v = votes[c->layer];
                if (!v.n) v = { c->dx, c->dy, 1 };
                else if (v.dx == c->dx && v.dy == c->dy) v.n++;
                else v.n--;
            }
        } else if (known) {
            // texts and counters: a new width is a new text, not a movement
            c->kind = (At<unsigned>(s, 0x14) & 0x2000) && (p->w != c->w || p->h != c->h) ? K_STILL : K_KNOWN;
        } else c->kind = At<unsigned>(c->owner, 0x78) & 0x800 ? K_STILL : K_LAYER;       // new or teleported: only the camera moved
    }
    unsigned moved = 0;
    int vw = g_uw.viewW > 0 ? g_uw.viewW : 4096, vh = g_uw.viewH > 0 ? g_uw.viewH : 4096;
    for (int i = 0; i < count; i++) {
        Slot* c = g_list[i];
        int dx = c->dx, dy = c->dy;
        if (c->kind == K_STILL) continue;
        if (c->kind != K_KNOWN) { dx = votes[c->layer].dx; dy = votes[c->layer].dy; }
        if (!dx && !dy) continue;
        c->ox = dx * 0.5f; c->oy = dy * 0.5f;
        uint8_t* s = c->s;
        if (!(At<unsigned>(s, 0x14) & 0x80) && At<int>(s, 0x44) < vw + CUT && At<int>(s, 0x4c) > -CUT && At<int>(s, 0x48) < vh + CUT && At<int>(s, 0x50) > -CUT) moved++;
    }
    g_st.sprites = count; g_st.shifted = moved;
    g_any = moved != 0;
}

void InterpBegin(uint8_t* engine) {
    g_srvGen++;
    g_ox = g_oy = 0;
    g_clipPad = 0;
    if (!g_on || !engine) return;
    uint8_t* dest = At<uint8_t*>(engine, 0x32);
    uint8_t* vt = dest ? At<uint8_t*>(dest, 0) : nullptr;
    uint8_t* dev = vt >= g_gfx && vt < g_gfx + 0x86000 ? At<uint8_t*>(dest, 0x60) : nullptr;
    g_screen = dev ? At<uint8_t*>(dev, 0x58) : nullptr;
    if (!g_screen) { g_half = false; return; }
    if (!g_natural) return;
    g_natural = false;                      // once per step
    long long t = Now();
    BuildOffsets(engine);
    double ms = Ms(Now() - t);
    g_st.build += ms;
    if (ms > g_st.buildMax) g_st.buildMax = ms;
    if (g_half) g_clipPad = CUT;
}
void InterpEnd() { g_ox = g_oy = 0; g_clipPad = 0; }
void InterpNone() { g_ox = g_oy = 0; }
void InterpSprite(uint8_t* s) {
    if (!g_half) return;
    Slot* c = Find(g_cur, s, false);
    if (!c || (c->ox == 0 && c->oy == 0)) return;
    g_ox = c->ox; g_oy = c->oy;
    g_offRT = Top();
}

// The sprite loop leaves out what is outside the picture; with the halfway positions a little more is visible
static void* g_clipBack = nullptr;
static __declspec(naked) void StubClip() {
    __asm {
        mov eax, g_clipPad
        sub dword ptr [ebp - 44h], eax
        sub dword ptr [ebp - 48h], eax
        add eax, eax
        add dword ptr [ebp - 50h], eax
        add dword ptr [ebp - 54h], eax
        mov eax, dword ptr [ebp - 44h]      // the replaced instructions
        add eax, dword ptr [ebp - 50h]
        jmp dword ptr [g_clipBack]
    }
}
// Backdrops are deleted as soon as they are outside: too early for the halfway picture
static void *g_keepA = nullptr, *g_dropA = nullptr, *g_keepB = nullptr, *g_dropB = nullptr;
static __declspec(naked) void StubEdgeA() {         // edi, esi = left, top; edx, ebx = right, bottom
    __asm {
        push eax
        mov eax, dword ptr [ebp - 0A8h]
        add eax, g_edge
        cmp edi, eax
        jg drop
        mov eax, dword ptr [ebp - 0A4h]
        add eax, g_edge
        cmp esi, eax
        jg drop
        mov eax, edx
        add eax, g_edge
        js drop
        mov eax, ebx
        add eax, g_edge
        js drop
        pop eax
        jmp dword ptr [g_keepA]
    drop:
        pop eax
        jmp dword ptr [g_dropA]
    }
}
static __declspec(naked) void StubEdgeB() {         // backdrops added while the game runs: eax, edi = left, top; edx, esi = right, bottom
    __asm {
        push eax
        push ecx
        mov ecx, dword ptr [ebp + 0Ch]
        add ecx, g_edge
        cmp eax, ecx
        jg drop
        mov ecx, dword ptr [ebp + 10h]
        add ecx, g_edge
        cmp edi, ecx
        jg drop
        mov ecx, edx
        add ecx, g_edge
        js drop
        mov ecx, esi
        add ecx, g_edge
        js drop
        pop ecx
        pop eax
        jmp dword ptr [g_keepB]
    drop:
        pop ecx
        pop eax
        jmp dword ptr [g_dropB]
    }
}

// ---- timing
typedef void(__cdecl* TVoid)();
typedef void(__fastcall* TBegin)(int clear);
typedef void(__stdcall* TEngine)(void* engine);
static TVoid o_Draw = nullptr, o_Limiter = nullptr;
static long long g_shownAt = 0;             // the runtime's picture of this step
static long long g_pauseUntil = 0;          // no extra pictures until then (they made the steps late)
static uint8_t* g_shownRh = nullptr;
static int g_lateRow = 0;

static double StepMs() { int f = At<int>(App(), 0x78); return f > 0 ? 1000.0 / f : 0; }
static bool CanDraw() {
    uint8_t *app = App(), *rh = Rh();
    return app && rh && Frame() && !At<void*>(app, 0x1a8) && !At<int>(app, 0x1fc) && !At<int16_t>(rh, 0x30) && !At<int>(rh, 0x178) && At<int>(app, 0x78) >= 30 && At<int>(app, 0x78) <= 70;
}
// 0x427150 shows the picture it draws, except the first one of a room drawn without a camera move (+0x4c8 still 0). A camera move
// (+0x1a7) goes through 0x450490, which always shows and never sets +0x4c8: in a scrolling room that byte stays 0 for good.
static bool WillShow() { return At<uint8_t>(Rh(), 0x4c8) || At<uint8_t>(Rh(), 0x1a7); }
static void __cdecl HkDraw() {
    g_second = false;
    g_natural = g_on;
    g_half = g_on && CanDraw() && At<int>(Rh(), 0x4d8) < 1 && WillShow() && Now() >= g_pauseUntil;
    g_any = false;
    o_Draw();
    bool half = g_half;
    g_half = g_natural = false;
    InterpEnd();
    if (!g_on) return;
    g_st.steps++;
    g_shownAt = Now();
    g_shownRh = Rh();
    g_second = half && g_any;
    if (half && !g_any) g_st.still++;
    Shown(half ? "halfway" : "step");
}
static void WaitUntil(long long target) {
    static HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
    for (;;) {
        double left = Ms(target - Now());
        if (left <= 0.02 || left > 100) return;
        if (left > 0.8 && timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(long long)((left - 0.6) * 10000);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(timer, 50); continue; }
        }
        if (left > 2.5 && !timer) Sleep(1); else YieldProcessor();
    }
}
static void SecondPicture() {
    if (!g_on || !CanDraw() || Rh() != g_shownRh) return;
    double step = StepMs();
    long long target = g_shownAt + (long long)(step / 2 * Freq() / 1000);
    if (Ms(Now() - target) > step * 0.2) { g_st.late++; return; }
    WaitUntil(target);
    void* engine = At<void*>(Rh(), 0);
    long long t = Now();
    ((TBegin)EVA(0x4094c0))(1);
    (*(TEngine*)EVA(0x49d678))(engine);     // draw all sprites
    ((TVoid)EVA(0x4095a0))();
    (*(TEngine*)EVA(0x49d49c))(engine);     // show
    Shown("exact");
    double ms = Ms(Now() - t);
    g_st.seconds++;
    g_st.cost += ms;
    if (ms > g_st.costMax) g_st.costMax = ms;
    // A picture that waits for the monitor (vsync) can cost the game its speed: then the game keeps its own pictures for a while
    if (Ms(Now() - g_shownAt) > step - 0.5) { g_st.blocked++; g_lateRow += 2; } else if (g_lateRow > 0) g_lateRow--;
    if (g_lateRow >= 40) {
        g_lateRow = 0;
        g_pauseUntil = Now() + 10 * Freq();
        static int n = 0;
        if (n++ < 5) LogLine("fps: the extra pictures take too long (%.1f ms), off for 10 seconds", ms);
    }
}
static void __cdecl HkLimiter() {
    if (g_second) { g_second = false; SecondPicture(); }
    o_Limiter();
}

static void Update() {
    g_on = g_installed && g_want && g_rateOk && g_cfg.enabled;     // Enabled=0 = the game as it was
    g_edge = g_on ? 16 : 0;
    if (!g_on) { g_n = 1; g_second = false; }
}
void InterpRoomStart(int viewW, int viewH, HWND wnd) {
    if (!g_installed) return;
    InterpReset();
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof mi;
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    int hz = 0;
    if (GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) hz = (int)dm.dmDisplayFrequency;
    g_rateOk = hz >= 100 || hz <= 1;        // 0 and 1 = "default", unknown
    RECT rc = {};
    GetClientRect(wnd, &rc);
    int n = g_n;
    if (viewW > 0 && viewH > 0 && rc.right > 0 && rc.bottom > 0 && !IsIconic(wnd)) {
        double kx = (double)rc.right / viewW, ky = (double)rc.bottom / viewH;
        n = (int)ceil((kx < ky ? kx : ky) - 0.02);
        n = n < 1 ? 1 : n > 8 ? 8 : n;
        // Halfway positions are whole or half game pixels: twice the size holds them exactly, and an even window scale enlarges it
        // evenly. Same picture as N = 4 at 1440p for a quarter of the pixels (GPU load 63 % -> 31 %, 2026-12-24)
        if (n % 2 == 0) n = 2;
    }
    int hadN = g_n; bool had = g_on;
    g_n = n;
    Update();
    static bool first = true;
    if (first || had != g_on || hadN != g_n) LogLine("fps: %s, display %d Hz, render targets x%d", g_on ? "120 pictures per second" : "extra pictures off", hz, g_n);
    first = false;
}

void InterpCommand(const char* what, int a, int nums) {
    if (!strcmp(what, "fpstrace")) { g_trace = nums > 0 ? a : 60; return; }
    if (nums > 0) { g_want = a != 0; Update(); LogLine("cmd: fps %s (render targets change with the next room)", g_on ? "on" : "off"); return; }
    Stats& s = g_st;
    LogLine("fps: steps %u, second pictures %u, nothing moved %u, skipped late %u, too slow %u; gap avg %.2f min %.2f max %.2f ms; second picture avg %.3f max %.3f ms; positions avg %.4f max %.4f ms; "
        "sprites %u (%u shifted); targets %u enlarged %u plain", s.steps, s.seconds, s.still, s.late, s.blocked, s.gaps ? s.gapSum / s.gaps : 0, s.gapMin, s.gapMax, s.seconds ? s.cost / s.seconds : 0, s.costMax,
        s.steps ? s.build / s.steps : 0, s.buildMax, s.sprites, s.shifted, s.rtBig, s.rtPlain);
    unsigned b = s.rtBig, p = s.rtPlain;
    s = Stats();
    s.rtBig = b; s.rtPlain = p;
    g_lastShown = 0;
}

// ---- patching
enum PatchKind { P_CALL, P_JUMP };
struct Patch { const char* name; int module; uint32_t at; int len; const char* sig; uint32_t target; PatchKind kind; const void* to; };
// module: 0 exe, 1 mmfs2.dll, 2 mmf2d3d11.dll. target: where the replaced call has to lead (0 = not a relative call)
static const Patch kPatches[] = {
    { "picture of a step", 0, 0x425a46, 5, "E8 ?? ?? ?? ?? 0F B7 4F 30 66 85 C9", 0x427150, P_CALL, (void*)HkDraw },
    { "wait for the next step", 0, 0x42d832, 5, "E8 ?? ?? ?? ?? 0F BF 73 30 85 F6 74 5E", 0x401680, P_CALL, (void*)HkLimiter },
    { "edge of backdrops", 0, 0x45115b, 40, "3B BD 58 FF FF FF 0F 8F 32 F9 FF FF 3B B5 5C FF FF FF 0F 8F 26 F9 FF FF 85 D2 0F 88 1E F9 FF FF 85 DB 0F 88 16 F9 FF FF 8B 4D B4", 0, P_JUMP, (void*)StubEdgeA },
    { "edge of added backdrops", 0, 0x45032e, 34, "3B 45 0C 0F 8F D2 00 00 00 3B 7D 10 0F 8F C9 00 00 00 85 D2 0F 88 C1 00 00 00 85 F6 0F 88 B9 00 00 00 85 C9", 0, P_JUMP, (void*)StubEdgeB },
    { "visible sprites", 1, 0x1002098a, 6, "8B 45 BC 03 45 B0 8B 4D AC 03 4D B8", 0, P_JUMP, (void*)StubClip },
    { "new render target", 2, 0x1000e504, 7, "8B 03 51 53 FF 50 14 85 C0 78 66", 0, P_CALL, (void*)StubCreateRT },
    { "viewport", 2, 0x1000e7a5, 6, "FF 90 B0 00 00 00 8D 84 24 90 00 00 00 50 8B 47 74 FF B0 A0 00 00 00 E8", 0, P_CALL, (void*)StubSetViewport },
    { "viewport back", 2, 0x1000ea85, 5, "E8 ?? ?? ?? ?? 8B 47 60 83 C4 08", 0x1001feb0, P_CALL, (void*)StubRestoreViewport },
    { "smoothing", 2, 0x1000bc0c, 6, "83 E2 03 89 55 34 50 74 07 E8 ?? ?? ?? ?? EB 05 E8", 0, P_CALL, (void*)StubSmooth },
    { "smoothing of shaders", 2, 0x1000c0b7, 6, "83 FA FF 0F 45 C2 8D 54 24 70 89 84 24 B8 00 00 00", 0, P_CALL, (void*)StubFxFilter },
    { "smoothing of texts", 2, 0x10002b05, 6, "FF 56 28 8B 75 F8 8B 4D E0 8B 06 83 F8 01", 0, P_CALL, (void*)StubTextFilter },
    { "tiled draw", 2, 0x1000c5f8, 5, "E8 ?? ?? ?? ?? 66 0F 6E 4C 24 40", 0x1001f300, P_CALL, (void*)StubBatchDraw },
    { "draw", 2, 0x1000c6a1, 5, "E8 ?? ?? ?? ?? 83 7C 24 20 00", 0x1001f300, P_CALL, (void*)StubBatchDraw },
    { "rectangle", 2, 0x1000ae05, 5, "E8 ?? ?? ?? ?? 80 BF CF 00 00 00 00", 0x1000fe40, P_CALL, (void*)HkQuad },
    { "gradient", 2, 0x1000b4f1, 5, "E8 ?? ?? ?? ?? 80 BE CF 00 00 00 00", 0x1000fe40, P_CALL, (void*)HkQuad },
    { "line", 2, 0x1000b530, 6, "55 8B EC 83 EC 5C A1 ?? ?? ?? ?? 33 C5 89 45 FC", 0, P_JUMP, (void*)HkLine },
    { "background copy", 2, 0x1000bdc2, 5, "E8 ?? ?? ?? ?? 89 44 24 54", 0x10009270, P_CALL, (void*)HkCapture },
    { "read back", 2, 0x1000990c, 5, "E8 ?? ?? ?? ?? 83 C4 08", 0x10009450, P_CALL, (void*)StubStaging },
};
// Code the mod calls or relies on without changing it
struct Check { const char* name; int module; uint32_t at; const char* sig; };
static const Check kChecks[] = {
    { "begin", 0, 0x4094c0, "55 8B EC 83 EC 08 F6 05 ?? ?? ?? ?? 10 A1" },
    { "end", 0, 0x4095a0, "55 8B EC 83 EC 44 A1 ?? ?? ?? ?? 33 C5 89 45 FC F6 05 ?? ?? ?? ?? 10" },
    { "draw sequence", 0, 0x427169, "B9 01 00 00 00 E8 ?? ?? ?? ?? FF 36 FF 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? FF 36 FF 15 ?? ?? ?? ?? FF 36 FF 15 ?? ?? ?? ?? E8 ?? ?? ?? ?? 80 BE C8 04 00 00 00 74 0F FF 36 FF 15" },
    { "draw all sprites", 1, 0x10026230, "55 8B EC 56 8B 75 08 85 F6 74 0F 56 E8 ?? ?? ?? ?? 56 E8 ?? ?? ?? ?? 83 C4 08" },
    { "rectangle batch", 2, 0x10008e20, "55 8B EC 83 EC 0C 57 8B F9 80 BF CE 00 00 00 00" },
    { "rectangle flush", 2, 0x10020730, "55 8B EC 8B 45 08 83 EC 0C 56 8B 70" },
    { "target object", 2, 0x1000e484, "83 7E 6C 00 57 8D 7E 6C" },
    { "target stack", 2, 0x1000e919, "8B 88 E0 00 00 00 83 F9 06 7D 0D 89 BC 88 E4 00 00 00" },
};
bool InterpInstall(uint8_t* exeBase, uint8_t* mmfs2) {
    g_exe = exeBase; g_fs = mmfs2;
    g_want = g_cfg.fps >= 100;
    if (!g_want) { LogLine("fps: off in the ini"); return false; }
    g_gfx = (uint8_t*)GetModuleHandleW(L"mmf2d3d11.dll");
    if (!g_gfx) { LogLine("NOT hooked: 120 FPS (the game does not use Direct3D 11)"); return false; }
    const uint32_t base[3] = { 0x400000, 0x10000000, 0x10000000 }, least[3] = { 0x9f000, 0x30000, 0x86000 };
    uint8_t* mod[3] = { g_exe, g_fs, g_gfx };
    int bad = 0;
    for (int m = 0; m < 3; m++) if (((IMAGE_NT_HEADERS*)(mod[m] + ((IMAGE_DOS_HEADER*)mod[m])->e_lfanew))->OptionalHeader.SizeOfImage < least[m]) { LogLine("NOT hooked: 120 FPS (unknown module %d)", m); return false; }
    for (auto& p : kPatches) {
        uint8_t* at = mod[p.module] + (p.at - base[p.module]);
        bool ok = SigOk(at, p.sig) && (!p.target || at + 5 + *(int32_t*)(at + 1) == mod[p.module] + (p.target - base[p.module])) && !SimHas("fps");
        if (!ok) { bad++; LogLine("NOT hooked: %s (bytes at %X differ)", p.name, p.at); }
    }
    for (auto& c : kChecks) if (!SigOk(mod[c.module] + (c.at - base[c.module]), c.sig)) { bad++; LogLine("NOT as expected: %s (%X)", c.name, c.at); }
    if (*(uint8_t**)(DVA(0x1007a3d8) + 0x130) != DVA(0x1000e620) || *(uint8_t**)(DVA(0x1007a3d8) + 0x134) != DVA(0x1000e970)) { bad++; LogLine("NOT as expected: class of the render targets"); }
    if (*(uint32_t*)EVA(0x42718c) != (uint32_t)(uintptr_t)EVA(0x49d678) || *(uint32_t*)EVA(0x4271a2) != (uint32_t)(uintptr_t)EVA(0x49d49c)) { bad++; LogLine("NOT as expected: imports of the draw sequence"); }
    LogLine("SELFTEST fps %d/%d", (int)(_countof(kPatches) + _countof(kChecks) + 2 - bad), (int)(_countof(kPatches) + _countof(kChecks) + 2));
    if (bad) { LogLine("fps: this game version is not supported, 60 pictures per second as before"); return false; }

    uint8_t* tramp = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!tramp) return false;
    memcpy(tramp, DVA(0x1000b530), 6);
    tramp[6] = 0xE9;
    *(int32_t*)(tramp + 7) = (int32_t)(DVA(0x1000b536) - (tramp + 11));
    o_Line = (TLine)tramp;
    o_Draw = (TVoid)EVA(0x427150); o_Limiter = (TVoid)EVA(0x401680);
    g_keepA = EVA(0x451183); g_dropA = EVA(0x450a99);
    g_keepB = EVA(0x450350); g_dropB = EVA(0x450409);
    g_clipBack = SVA(0x10020990);
    o_SetBatchViewport = DVA(0x1001feb0); o_BatchDraw = DVA(0x1001f300);
    o_Quad = (TQuad)DVA(0x1000fe40); o_Capture = (TCapture)DVA(0x10009270); o_Staging = DVA(0x10009450);

    DWORD prot[_countof(kPatches)];
    for (unsigned i = 0; i < _countof(kPatches); i++) {
        auto& p = kPatches[i];
        if (VirtualProtect(mod[p.module] + (p.at - base[p.module]), p.len, PAGE_EXECUTE_READWRITE, &prot[i])) continue;
        LogLine("NOT hooked: %s can't be patched", p.name);
        while (i-- > 0) { DWORD d; VirtualProtect(mod[kPatches[i].module] + (kPatches[i].at - base[kPatches[i].module]), kPatches[i].len, prot[i], &d); }
        return false;
    }
    for (auto& p : kPatches) {
        uint8_t* at = mod[p.module] + (p.at - base[p.module]);
        at[0] = p.kind == P_CALL ? 0xE8 : 0xE9;
        *(int32_t*)(at + 1) = (int32_t)((const uint8_t*)p.to - (at + 5));
        for (int k = 5; k < p.len; k++) at[k] = 0x90;
    }
    for (unsigned i = _countof(kPatches); i-- > 0;) {   // two patches can share a page: the protection goes back in reverse order
        auto& p = kPatches[i];
        DWORD d;
        VirtualProtect(mod[p.module] + (p.at - base[p.module]), p.len, prot[i], &d);
        FlushInstructionCache(GetCurrentProcess(), mod[p.module] + (p.at - base[p.module]), p.len);
    }
    g_installed = true;
    LogLine("active: 120 FPS, %u patches", (unsigned)_countof(kPatches));
    return true;
}
#endif
