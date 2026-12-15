#include <windows.h>

#include <string>

#include "game.h"
#include "hooks.h"
#include "log.h"
#include "paths.h"
#include "state.h"

namespace {

constexpr wchar_t kVersion[] = L"0.1.0";

DWORD WINAPI InitThread(LPVOID);

void WatcherLoop() {
    for (;;) {
        g_state.WaitForChange(1000);
        game::CharSnapshot snap;
        if (game::GetCharacterSnapshot(snap)) {
            g_state.Sync(snap);
        }
        g_state.SaveIfDirty(false);
    }
}

DWORD WINAPI InitThread(LPVOID) {
    paths::Init();
    LogInit(paths::LogPath());

    LogInfo("ZeroSouls %ls starting (pid=%lu, exe=%ls)", kVersion, GetCurrentProcessId(),
            paths::ExePath().c_str());
    if (paths::DataDir().empty()) {
        LogError("no writable folder for state/log; kills will not persist between sessions");
    } else {
        LogInfo("data folder: %ls", paths::DataDir().c_str());
    }

    std::wstring version;
    if (!game::CheckVersion(version)) {
        LogError("unsupported game executable version '%ls' (need 1.15.2.0 or 1.15.2.1); hooks not installed",
                 version.c_str());
        return 0;
    }
    LogInfo("DarkSoulsIII.exe version %ls", version.c_str());

    if (!game::ResolveSymbols()) {
        LogError("failed to resolve game symbols; hooks not installed");
        return 0;
    }

    g_state.Init(paths::StatePath(), paths::StateTmpPath());

    if (!hooks::Install()) {
        LogError("failed to install hooks; mod is inactive");
        return 0;
    }

    LogInfo("initialization complete; watching for character changes");
    WatcherLoop();
    return 0;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, &InitThread, nullptr, 0, nullptr);
        if (thread != nullptr) {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
