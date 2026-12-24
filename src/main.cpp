#include "log.h"
#include "ultrawide.h"
#include <windows.h>
#include <dbghelp.h>
#include <string>

#define GAME_EXE L"Lone Fungus.exe"
#define MOD_DIR L"LoneFungusUltrawide"

void LoadRealDll();

Config g_cfg;
wchar_t g_gameDir[MAX_PATH];
static wchar_t g_iniPath[MAX_PATH];
static FILETIME g_iniTime;

static FILETIME IniWriteTime() {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &fa)) return fa.ftLastWriteTime;
    return FILETIME{};
}

const char* HudModeName() { return g_cfg.hudPos >= 1 ? "edges" : g_cfg.hudPos > 0 ? "between" : "center"; }

// Hud and HudAspect, the settings that may change while the game runs.
void ReadHudConfig() {
    wchar_t buf[64];
    GetPrivateProfileStringW(L"Ultrawide", L"Hud", L"between", buf, 64, g_iniPath);
    if (_wcsicmp(buf, L"center") == 0 || _wcsicmp(buf, L"centre") == 0 || wcscmp(buf, L"0") == 0) g_cfg.hudPos = 0;
    else if (_wcsicmp(buf, L"edges") == 0 || _wcsicmp(buf, L"edge") == 0 || wcscmp(buf, L"1") == 0) g_cfg.hudPos = 1;
    else g_cfg.hudPos = 0.5;
    // HudAspect: "21:9", "2.39" or empty/0 for the whole screen width.
    GetPrivateProfileStringW(L"Ultrawide", L"HudAspect", L"0", buf, 64, g_iniPath);
    double a = 0, b = 0;
    if (swscanf(buf, L"%lf:%lf", &a, &b) == 2 && b > 0) g_cfg.hudAspect = a / b;
    else if (swscanf(buf, L"%lf", &a) == 1 && a > 0) g_cfg.hudAspect = a;
    else g_cfg.hudAspect = 0;
}

static bool DebugFlag(const wchar_t* key) { return g_cfg.debug && GetPrivateProfileIntW(L"Debug", key, 0, g_iniPath) != 0; }

static void ReadConfig() {
    lstrcpyW(g_iniPath, g_gameDir);
    lstrcatW(g_iniPath, L"ultrawide.ini");
    g_iniTime = IniWriteTime();
    g_cfg.enabled = GetPrivateProfileIntW(L"Ultrawide", L"Enabled", 1, g_iniPath) != 0;
    g_cfg.log = GetPrivateProfileIntW(L"Debug", L"Log", 1, g_iniPath) != 0;
    g_cfg.debug = GetPrivateProfileIntW(L"Debug", L"Debug", 0, g_iniPath) != 0;
    g_cfg.logHud = DebugFlag(L"LogHud");
    if (g_cfg.debug) {
        wchar_t buf[256];
        GetPrivateProfileStringW(L"Debug", L"Simulate", L"", buf, 256, g_iniPath);
        for (const wchar_t* p = buf; *p; p++) g_cfg.simulate += (char)*p;
    }
#ifdef LF_FPS
    g_cfg.fps = (int)GetPrivateProfileIntW(L"Ultrawide", L"Fps", 120, g_iniPath);
#endif
    ReadHudConfig();
}

// [Debug] Simulate=a,b: fault injection for the fallback paths (readonly, bytes).
bool SimHas(const char* what) { return ("," + g_cfg.simulate + ",").find("," + std::string(what) + ",") != std::string::npos; }

void ConfigPoll() {
    static DWORD next = 0;
    DWORD now = GetTickCount();
    if ((int)(now - next) < 0) return;
    next = now + 2000;
    FILETIME t = IniWriteTime();
    if (CompareFileTime(&t, &g_iniTime) == 0) return;
    g_iniTime = t;
    ReadHudConfig();
    HudRecalc();
    LogLine("ultrawide.ini reloaded: hud %s (aspect %g)", HudModeName(), g_cfg.hudAspect);
}

// Only inside the game exe, and only once per process.
static bool HostOk() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* n = wcsrchr(exe, L'\\');
    n = n ? n + 1 : exe;
    if (_wcsicmp(n, GAME_EXE) != 0) return false;
    wchar_t name[64];
    wsprintfW(name, L"Local\\" MOD_DIR L"_%lu", GetCurrentProcessId());
    HANDLE m = CreateMutexW(nullptr, FALSE, name);
    return !(m && GetLastError() == ERROR_ALREADY_EXISTS);
}

// Log and crash dump go to the game folder, or to %LOCALAPPDATA%\LoneFungusUltrawide when that is not writable.
static wchar_t g_outDir[MAX_PATH];
static bool g_outFallback = false;
static void UseFallbackDir() {
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", g_outDir, MAX_PATH - 60);
    if (!n || n >= MAX_PATH - 60) { g_outDir[0] = 0; return; }
    lstrcatW(g_outDir, L"\\" MOD_DIR);
    CreateDirectoryW(g_outDir, nullptr);
    lstrcatW(g_outDir, L"\\");
    g_outFallback = true;
}

// Any crash of the game process leaves ultrawide_crash.dmp and a log line, then the previous handling continues.
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1) == 0) {
        void* addr = ep->ExceptionRecord->ExceptionAddress;
        HMODULE m = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &m);
        wchar_t mod[MAX_PATH] = L"?";
        if (m) GetModuleFileNameW(m, mod, MAX_PATH);
        const wchar_t* mn = wcsrchr(mod, L'\\');
        LogLine("[crash] exception %08X at %p (%ls+%X), writing ultrawide_crash.dmp", ep->ExceptionRecord->ExceptionCode, addr,
            mn ? mn + 1 : mod, (unsigned)((uintptr_t)addr - (uintptr_t)m));
        typedef BOOL(WINAPI* TDump)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
            PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
        HMODULE dh = LoadLibraryW(L"dbghelp.dll");
        TDump dump = dh ? (TDump)GetProcAddress(dh, "MiniDumpWriteDump") : nullptr;
        wchar_t path[MAX_PATH];
        lstrcpyW(path, g_outDir);
        lstrcatW(path, L"ultrawide_crash.dmp");
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (dump && f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei = { GetCurrentThreadId(), ep, FALSE };
            BOOL ok = dump(GetCurrentProcess(), GetCurrentProcessId(), f, MiniDumpNormal, &mei, nullptr, nullptr);
            LogLine("[crash] dump %s", ok ? "written" : "failed");
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    return g_prevFilter ? g_prevFilter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

void CrashFilterRearm() {
    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(CrashFilter);
    if (prev != CrashFilter) {
        g_prevFilter = prev;
        static int n = 0;
        if (n++ < 4) LogLine("crash handler re-armed (replaced %p)", (void*)prev);
    }
}

static void Init() {
    GetModuleFileNameW(nullptr, g_gameDir, MAX_PATH);
    wchar_t* slash = wcsrchr(g_gameDir, L'\\');
    if (slash) slash[1] = 0;
    ReadConfig();
    lstrcpyW(g_outDir, g_gameDir);
    if (g_cfg.log) {
        bool simReadOnly = SimHas("readonly");
        wchar_t logPath[MAX_PATH], prevPath[MAX_PATH];
        lstrcpyW(logPath, g_gameDir); lstrcatW(logPath, L"ultrawide_log.txt");
        lstrcpyW(prevPath, g_gameDir); lstrcatW(prevPath, L"ultrawide_log_prev.txt");
        if (!simReadOnly) MoveFileExW(logPath, prevPath, MOVEFILE_REPLACE_EXISTING);
        if (simReadOnly || !LogOpen(logPath)) {
            UseFallbackDir();
            lstrcpyW(logPath, g_outDir);
            lstrcatW(logPath, L"ultrawide_log.txt");
            LogOpen(logPath);
        }
    }
    LogLine("Lone Fungus ultrawide fix v" UW_VERSION ", enabled=%d debug=%d hud=%s fps=%d", g_cfg.enabled, g_cfg.debug, HudModeName(), g_cfg.fps);
    auto* dos = (IMAGE_DOS_HEADER*)GetModuleHandleW(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)((BYTE*)dos + dos->e_lfanew);
    LogLine("host %ls pid %lu, exe timestamp %08X, screen %dx%d%s", GAME_EXE, GetCurrentProcessId(), nt->FileHeader.TimeDateStamp,
        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), g_outFallback ? ", log in %LOCALAPPDATA%\\LoneFungusUltrawide" : "");
    g_prevFilter = SetUnhandledExceptionFilter(CrashFilter);
    if (!g_cfg.enabled && !g_cfg.debug) return;     // off: the game is not touched
    InstallMod();
    g_timing = g_cfg.debug;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        LoadRealDll();
        if (HostOk()) Init();
    } else if (reason == DLL_PROCESS_DETACH) {
        LogClose();
    }
    return TRUE;
}
