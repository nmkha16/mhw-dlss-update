// Thin dxgi.dll proxy: forwards DXGI exports to ReShade64.dll (if present in
// the game folder) or System32\dxgi.dll, and synchronously loads mhw_dlss.dll
// before CreateDXGIFactory* returns — guaranteed to run before
// D3D12CreateDevice while leaving winmm.dll free for MFG Unlocker.
#include "proxy_loader.hpp"
#include <dxgi1_6.h>
#include <mutex>

namespace {
HMODULE g_real{};
HMODULE g_mod{};
std::mutex g_init_mutex;

void ensure_real() noexcept {
    if (g_real) return;
    // If ReShade64.dll sits beside this proxy, chain to it; otherwise load System32\dxgi.dll.
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mhw::proxy::g_self, dir, MAX_PATH);
    if (n && n < MAX_PATH) {
        if (wchar_t *slash = wcsrchr(dir, L'\\')) {
            slash[1] = L'\0';
            wchar_t reshade[MAX_PATH]{};
            swprintf_s(reshade, L"%sReShade64.dll", dir);
            if (GetFileAttributesW(reshade) != INVALID_FILE_ATTRIBUTES) g_real = LoadLibraryW(reshade);
        }
    }
    if (!g_real) g_real = mhw::proxy::load_system_dll(L"dxgi.dll");
}

void ensure_mod() noexcept {
    std::lock_guard lock(g_init_mutex);
    if (g_mod) return;
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mhw::proxy::g_self, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash) return;
    slash[1] = L'\0';

    wchar_t candidate[MAX_PATH]{};
    swprintf_s(candidate, L"%smhw_dlss\\mhw_dlss.dll", dir);
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
        g_mod = LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    } else {
        swprintf_s(candidate, L"%smhw_dlss.dll", dir);
        if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
            g_mod =
                LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }
    }
    // Wait briefly for bootstrap_thread to hook D3D12CreateDevice before
    // CreateDXGIFactory* returns to MHW.
    if (g_mod) {
        using WaitFn = void(WINAPI *)();
        const auto wait_hook = reinterpret_cast<WaitFn>(
            reinterpret_cast<void *>(GetProcAddress(g_mod, "mhw_standalone_wait_d3d12_hook")));
        if (wait_hook) wait_hook();
    }
}

template <class Fn> Fn resolve(const char *name) noexcept {
    ensure_real();
    return g_real ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(g_real, name))) : nullptr;
}
} // namespace

extern "C" {
HRESULT WINAPI Proxy_CreateDXGIFactory(REFIID riid, void **ppFactory) {
    ensure_mod();
    using Fn = HRESULT(WINAPI *)(REFIID, void **);
    const auto fn = resolve<Fn>("CreateDXGIFactory");
    return fn ? fn(riid, ppFactory) : E_FAIL;
}
HRESULT WINAPI Proxy_CreateDXGIFactory1(REFIID riid, void **ppFactory) {
    ensure_mod();
    using Fn = HRESULT(WINAPI *)(REFIID, void **);
    const auto fn = resolve<Fn>("CreateDXGIFactory1");
    return fn ? fn(riid, ppFactory) : E_FAIL;
}
HRESULT WINAPI Proxy_CreateDXGIFactory2(UINT Flags, REFIID riid, void **ppFactory) {
    ensure_mod();
    using Fn = HRESULT(WINAPI *)(UINT, REFIID, void **);
    const auto fn = resolve<Fn>("CreateDXGIFactory2");
    return fn ? fn(Flags, riid, ppFactory) : E_FAIL;
}
HRESULT WINAPI Proxy_DXGIGetDebugInterface1(UINT Flags, REFIID riid, void **pDebug) {
    using Fn = HRESULT(WINAPI *)(UINT, REFIID, void **);
    const auto fn = resolve<Fn>("DXGIGetDebugInterface1");
    return fn ? fn(Flags, riid, pDebug) : E_NOINTERFACE;
}
HRESULT WINAPI Proxy_DXGIDeclareAdapterRemovalSupport(void) {
    using Fn = HRESULT(WINAPI *)(void);
    const auto fn = resolve<Fn>("DXGIDeclareAdapterRemovalSupport");
    return fn ? fn() : S_OK;
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        mhw::proxy::g_self = instance;
    }
    return TRUE;
}
