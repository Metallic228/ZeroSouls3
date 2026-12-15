// dinput8.dll proxy: the game imports DirectInput8Create from dinput8.dll, so the Windows loader
// loads this DLL (which sits next to DarkSoulsIII.exe) instead of the system one. Every export is
// forwarded lazily to the real System32\dinput8.dll.

#include <windows.h>

#include <objbase.h>
#include <unknwn.h>

#include <string>

namespace {

INIT_ONCE g_realOnce = INIT_ONCE_STATIC_INIT;
HMODULE g_realDinput = nullptr;
FARPROC g_realProcs[6] = {};

const char* const kProcNames[6] = {
    "DirectInput8Create",
    "GetdfDIJoystick",
    "DllCanUnloadNow",
    "DllGetClassObject",
    "DllRegisterServer",
    "DllUnregisterServer",
};

BOOL CALLBACK LoadRealDinput(PINIT_ONCE initOnce, PVOID parameter, PVOID* context) {
    (void)initOnce;
    (void)parameter;
    (void)context;

    wchar_t systemDir[MAX_PATH];
    const UINT length = GetSystemDirectoryW(systemDir, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return FALSE;
    }
    std::wstring path(systemDir, length);
    path += L"\\dinput8.dll";

    g_realDinput = LoadLibraryW(path.c_str());
    if (g_realDinput == nullptr) {
        return FALSE;
    }
    for (int i = 0; i < 6; ++i) {
        g_realProcs[i] = GetProcAddress(g_realDinput, kProcNames[i]);
    }
    return TRUE;
}

FARPROC RealProc(int index) {
    InitOnceExecuteOnce(&g_realOnce, &LoadRealDinput, nullptr, nullptr);
    return g_realProcs[index];
}

}  // namespace

extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID riid,
                                             LPVOID* out, LPUNKNOWN outer) {
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    const auto fn = reinterpret_cast<Fn>(RealProc(0));
    if (fn == nullptr) {
        return E_FAIL;
    }
    return fn(instance, version, riid, out, outer);
}

extern "C" void* WINAPI GetdfDIJoystick(void) {
    using Fn = void*(WINAPI*)(void);
    const auto fn = reinterpret_cast<Fn>(RealProc(1));
    return fn != nullptr ? fn() : nullptr;
}

extern "C" HRESULT WINAPI DllCanUnloadNow(void) {
    using Fn = HRESULT(WINAPI*)(void);
    const auto fn = reinterpret_cast<Fn>(RealProc(2));
    return fn != nullptr ? fn() : S_FALSE;
}

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* out) {
    using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    const auto fn = reinterpret_cast<Fn>(RealProc(3));
    return fn != nullptr ? fn(clsid, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" HRESULT WINAPI DllRegisterServer(void) {
    using Fn = HRESULT(WINAPI*)(void);
    const auto fn = reinterpret_cast<Fn>(RealProc(4));
    return fn != nullptr ? fn() : E_FAIL;
}

extern "C" HRESULT WINAPI DllUnregisterServer(void) {
    using Fn = HRESULT(WINAPI*)(void);
    const auto fn = reinterpret_cast<Fn>(RealProc(5));
    return fn != nullptr ? fn() : E_FAIL;
}
