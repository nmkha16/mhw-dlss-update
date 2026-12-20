// Thin d3d12.dll proxy: forwards all D3D12 exports to System32\d3d12.dll and
// synchronously loads mhw_dlss.dll + notifies it inside D3D12CreateDevice,
// completely eliminating startup timing races while keeping dxgi.dll free for
// ReShade and winmm.dll free for MFG Unlocker.
#include "proxy_loader.hpp"
#include <d3d12.h>
#include <mutex>

namespace {
HMODULE g_real{};
HMODULE g_mod{};
std::mutex g_init_mutex;

void ensure_real() noexcept {
    if (!g_real) g_real = mhw::proxy::load_system_dll(L"d3d12.dll");
}

HMODULE ensure_mod() noexcept {
    std::lock_guard lock(g_init_mutex);
    if (g_mod) return g_mod;
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mhw::proxy::g_self, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return nullptr;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash) return nullptr;
    slash[1] = L'\0';

    wchar_t candidate[MAX_PATH]{};
    swprintf_s(candidate, L"%smhw_dlss\\mhw_dlss.dll", dir);
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
        g_mod = LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        return g_mod;
    }
    swprintf_s(candidate, L"%smhw_dlss.dll", dir);
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
        g_mod = LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    return g_mod;
}

template <class Fn> Fn resolve(const char *name) noexcept {
    ensure_real();
    return g_real ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(g_real, name))) : nullptr;
}
} // namespace

extern "C" {
HRESULT WINAPI Proxy_D3D12CreateDevice(IUnknown *pAdapter, D3D_FEATURE_LEVEL MinimumFeatureLevel, REFIID riid,
                                       void **ppDevice) {
    // Load mhw_dlss.dll synchronously before D3D12CreateDevice returns (safe:
    // outside loader lock).
    HMODULE mod = ensure_mod();

    using Fn = HRESULT(WINAPI *)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
    const auto fn = resolve<Fn>("D3D12CreateDevice");
    if (!fn) return E_FAIL;
    const HRESULT hr = fn(pAdapter, MinimumFeatureLevel, riid, ppDevice);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice && mod) {
        using NotifyFn = void(WINAPI *)(IUnknown *, D3D_FEATURE_LEVEL, IUnknown *);
        const auto notify = reinterpret_cast<NotifyFn>(
            reinterpret_cast<void *>(GetProcAddress(mod, "mhw_standalone_device_created")));
        if (notify) notify(pAdapter, MinimumFeatureLevel, static_cast<IUnknown *>(*ppDevice));
    }
    return hr;
}

HRESULT WINAPI Proxy_D3D12GetDebugInterface(REFIID riid, void **ppvDebug) {
    using Fn = HRESULT(WINAPI *)(REFIID, void **);
    const auto fn = resolve<Fn>("D3D12GetDebugInterface");
    return fn ? fn(riid, ppvDebug) : E_NOINTERFACE;
}

HRESULT WINAPI Proxy_D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC *pRootSignature,
                                                 D3D_ROOT_SIGNATURE_VERSION Version, ID3DBlob **ppBlob,
                                                 ID3DBlob **ppErrorBlob) {
    using Fn = HRESULT(WINAPI *)(const D3D12_ROOT_SIGNATURE_DESC *, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **,
                                 ID3DBlob **);
    const auto fn = resolve<Fn>("D3D12SerializeRootSignature");
    return fn ? fn(pRootSignature, Version, ppBlob, ppErrorBlob) : E_FAIL;
}

HRESULT WINAPI Proxy_D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *pRootSignature,
                                                          ID3DBlob **ppBlob, ID3DBlob **ppErrorBlob) {
    using Fn = HRESULT(WINAPI *)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *, ID3DBlob **, ID3DBlob **);
    const auto fn = resolve<Fn>("D3D12SerializeVersionedRootSignature");
    return fn ? fn(pRootSignature, ppBlob, ppErrorBlob) : E_FAIL;
}

HRESULT WINAPI Proxy_D3D12CreateRootSignatureDeserializer(LPCVOID pSrcData, SIZE_T SrcDataSizeInBytes,
                                                         REFIID pRootSignatureDeserializerInterface,
                                                         void **ppRootSignatureDeserializer) {
    using Fn = HRESULT(WINAPI *)(LPCVOID, SIZE_T, REFIID, void **);
    const auto fn = resolve<Fn>("D3D12CreateRootSignatureDeserializer");
    return fn ? fn(pSrcData, SrcDataSizeInBytes, pRootSignatureDeserializerInterface, ppRootSignatureDeserializer)
              : E_FAIL;
}

HRESULT WINAPI Proxy_D3D12CreateVersionedRootSignatureDeserializer(LPCVOID pSrcData, SIZE_T SrcDataSizeInBytes,
                                                                   REFIID pRootSignatureDeserializerInterface,
                                                                   void **ppRootSignatureDeserializer) {
    using Fn = HRESULT(WINAPI *)(LPCVOID, SIZE_T, REFIID, void **);
    const auto fn = resolve<Fn>("D3D12CreateVersionedRootSignatureDeserializer");
    return fn ? fn(pSrcData, SrcDataSizeInBytes, pRootSignatureDeserializerInterface, ppRootSignatureDeserializer)
              : E_FAIL;
}

HRESULT WINAPI Proxy_D3D12EnableExperimentalFeatures(UINT NumFeatures, const IID *pIIDs, void *pConfigurationStructs,
                                                     UINT *pConfigurationStructSizes) {
    using Fn = HRESULT(WINAPI *)(UINT, const IID *, void *, UINT *);
    const auto fn = resolve<Fn>("D3D12EnableExperimentalFeatures");
    return fn ? fn(NumFeatures, pIIDs, pConfigurationStructs, pConfigurationStructSizes) : E_NOINTERFACE;
}

HRESULT WINAPI Proxy_D3D12GetInterface(REFCLSID rclsid, REFIID riid, void **ppvDebug) {
    using Fn = HRESULT(WINAPI *)(REFCLSID, REFIID, void **);
    const auto fn = resolve<Fn>("D3D12GetInterface");
    return fn ? fn(rclsid, riid, ppvDebug) : E_NOINTERFACE;
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        mhw::proxy::g_self = instance;
    }
    return TRUE;
}
