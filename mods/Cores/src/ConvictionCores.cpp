// ConvictionCores - lets the game use every CPU core.
//
// The game limits itself to one core when it starts and to four later on.
// This puts the limit back to what Windows allows whenever the game has narrowed it. No game code
// is changed. Affects only this PC, so co-op players don't both need it.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "scc.h"

using scc::Log;

namespace {
DWORD WINAPI Watch(void*) {
    // Checked for as long as the game runs: it isn't known whether it only sets the limit once.
    for (int fixes = 0;; Sleep(1000)) {
        DWORD_PTR mine = 0, all = 0;
        if (!GetProcessAffinityMask(GetCurrentProcess(), &mine, &all) || !all || mine == all) continue;
        BOOL ok = SetProcessAffinityMask(GetCurrentProcess(), all);
        if (++fixes <= 5) Log("CPU cores %08lX -> %08lX: %s", (DWORD)mine, (DWORD)all, ok ? "ok" : "failed");
    }
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH || !scc::IsGameProcess()) return TRUE;
    char dir[MAX_PATH];
    GetModuleFileNameA(module, dir, MAX_PATH);
    if (char* s = strrchr(dir, '\\')) *s = 0;
    scc::g_log = scc::OpenLog(dir, "ConvictionCores");
    Log("ConvictionCores 1 loaded");
    HMODULE pin;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCSTR>(&Watch), &pin);
    if (HANDLE t = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(t);
    return TRUE;
}
