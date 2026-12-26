// The ModLoader mod "Trackmania Bingo Plugin" (Nations/United Forever). It holds no game code of its own: it hands
// the plugin next to it (plugin\bingo\) to the Horizon Client, which the ModLoader loads first because the mod depends
// on it. So Bingo has its own tick and its own updates there, and the game still has only one overlay.
#include <windows.h>

#include <string>

namespace {
HMODULE g_me = nullptr;

DWORD WINAPI hand(LPVOID) {
    wchar_t self[1024];
    const DWORD n = GetModuleFileNameW(g_me, self, 1024);
    if (!n || n >= 1024) return 0;
    std::wstring folder(self, n);
    folder.resize(folder.find_last_of(L'\\') + 1);
    folder += L"plugin\\bingo\\";
    using AddFn = void(__cdecl*)(const wchar_t*);
    // the order in which the ModLoader loads its mods is up to it
    for (int i = 0; i < 300; i++, Sleep(100)) {
        const HMODULE host = GetModuleHandleW(L"HorizonHost.dll");
        if (!host) continue;
        const auto add = reinterpret_cast<AddFn>(reinterpret_cast<void*>(GetProcAddress(host, "HorizonHost_AddPlugin")));
        if (add) add(folder.c_str());
        else OutputDebugStringW(L"Trackmania Bingo Plugin: this Horizon Client is too old, 0.4.7 or newer is needed\n");
        return 0;
    }
    OutputDebugStringW(L"Trackmania Bingo Plugin: no Horizon Client in the game\n");
    return 0;
}
} // namespace

// The ModLoader calls DllMain through its export, as it does for every mod.
extern "C" __declspec(dllexport) BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH && !g_me) {
        g_me = module;
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, &hand, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
