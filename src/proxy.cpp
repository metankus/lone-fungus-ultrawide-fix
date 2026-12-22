// winmm.dll proxy: forwards every export to the real system winmm.dll (stubs: tools\genproxy.js).
#include <windows.h>

#define STUB(i, fn, name, ord) + 1
static const int kCount = 0
#include "proxy_stubs.inc"
;
#undef STUB

#define STUB(i, fn, name, ord) { name, ord },
static const struct { const char* name; int ord; } kExports[kCount] = {
#include "proxy_stubs.inc"
};
#undef STUB

extern "C" FARPROC g_procs[kCount] = {};

void LoadRealDll() {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n > MAX_PATH - 20) return;
    lstrcatW(path, L"\\winmm.dll");
    HMODULE real = LoadLibraryW(path);
    if (!real) return;
    for (int i = 0; i < kCount; i++) g_procs[i] = GetProcAddress(real, kExports[i].name ? kExports[i].name : (LPCSTR)(uintptr_t)kExports[i].ord);
}

#define STUB(i, fn, name, ord) extern "C" __declspec(naked) void fn() { __asm { jmp dword ptr [g_procs + (i) * 4] } }
#include "proxy_stubs.inc"
