// Thin dinput8.dll proxy that forwards exports to System32\dinput8.dll and
// loads mhw_dlss.dll in standalone mode.
#include "proxy_loader.hpp"
#include <unknwn.h>

namespace {
HMODULE g_real{};
void ensure_real() noexcept {
    if (!g_real) g_real = mhw::proxy::load_system_dll(L"dinput8.dll");
}
template <class Fn> Fn resolve(const char *name) noexcept {
    ensure_real();
    return g_real ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(g_real, name))) : nullptr;
}
} // namespace

extern "C" {
HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID *ppvOut,
                                        LPUNKNOWN punkOuter) {
    using Fn = HRESULT(WINAPI *)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);
    const auto fn = resolve<Fn>("DirectInput8Create");
    return fn ? fn(hinst, dwVersion, riidltf, ppvOut, punkOuter) : E_FAIL;
}
HRESULT WINAPI Proxy_DllCanUnloadNow(void) {
    using Fn = HRESULT(WINAPI *)(void);
    const auto fn = resolve<Fn>("DllCanUnloadNow");
    return fn ? fn() : S_FALSE;
}
HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv) {
    using Fn = HRESULT(WINAPI *)(REFCLSID, REFIID, LPVOID *);
    const auto fn = resolve<Fn>("DllGetClassObject");
    return fn ? fn(rclsid, riid, ppv) : CLASS_E_CLASSNOTAVAILABLE;
}
HRESULT WINAPI Proxy_DllRegisterServer(void) {
    using Fn = HRESULT(WINAPI *)(void);
    const auto fn = resolve<Fn>("DllRegisterServer");
    return fn ? fn() : E_FAIL;
}
HRESULT WINAPI Proxy_DllUnregisterServer(void) {
    using Fn = HRESULT(WINAPI *)(void);
    const auto fn = resolve<Fn>("DllUnregisterServer");
    return fn ? fn() : E_FAIL;
}
const void *WINAPI Proxy_GetdfDIJoystick(void) {
    using Fn = const void *(WINAPI *)(void);
    const auto fn = resolve<Fn>("GetdfDIJoystick");
    return fn ? fn() : nullptr;
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        mhw::proxy::start_mod_loader(instance);
    }
    return TRUE;
}
