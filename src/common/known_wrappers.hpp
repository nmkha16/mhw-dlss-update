#pragma once
// Detection and unwrapping for known graphics wrappers (MFG Unlocker, ReShade).
// Pure module/export inspection without hardcoding filenames, matching the
// pattern proven in re3r-dlss-fsr4.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

namespace mhw::wrappers {

enum class Kind : unsigned { none = 0, mfg_unlocker = 1, reshade = 2, fsr_fg = 3, dlssg_sm86 = 4 };

struct Detected {
    Kind kind{Kind::none};
    HMODULE module{};
    std::string filename; // basename only (no user-identifying path)
    std::string version;
};

inline const char *kind_name(Kind k) noexcept {
    switch (k) {
    case Kind::mfg_unlocker: return "MFG Unlocker";
    case Kind::reshade: return "ReShade";
    case Kind::fsr_fg: return "AMD FSR 3 FG";
    case Kind::dlssg_sm86: return "dlssg_for_sm86";
    case Kind::none: break;
    }
    return "none";
}

// Identifies a loaded module by unique exports, regardless of its DLL filename
// (e.g. winmm.dll for MFG Unlocker, dxgi.dll or reshade.asi for ReShade).
inline Kind classify_module(HMODULE mod) noexcept {
    if (!mod) return Kind::none;
    if (GetProcAddress(mod, "MfgUnlockCoreLoaded") != nullptr) return Kind::mfg_unlocker;
    if (GetProcAddress(mod, "DlssgMod_GetInfo") != nullptr) return Kind::dlssg_sm86;
    if (GetProcAddress(mod, "ReShadeVersion") != nullptr || GetProcAddress(mod, "ReShadeRegisterAddon") != nullptr)
        return Kind::reshade;
    if (GetProcAddress(mod, "ffxGetProviderDX12") != nullptr || GetProcAddress(mod, "ffxCreateContext") != nullptr)
        return Kind::fsr_fg;
    return Kind::none;
}

inline bool is_allowed_dxgi_module(HMODULE mod) noexcept {
    if (!mod) return false;
    if (mod == GetModuleHandleW(L"dxgi.dll")) return true;
    return classify_module(mod) != Kind::none;
}

inline std::string module_basename(HMODULE mod) {
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return {};
    const wchar_t *base = path;
    for (const wchar_t *p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/') base = p + 1;
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, base, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return {};
    std::string out(static_cast<std::size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, base, -1, out.data(), bytes, nullptr, nullptr);
    return out;
}

inline std::string module_version_string(HMODULE mod) {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(mod, path, MAX_PATH)) return {};
    DWORD ignored{};
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (!size) return {};
    std::vector<unsigned char> data(size);
    VS_FIXEDFILEINFO *fixed{};
    UINT len{};
    if (!GetFileVersionInfoW(path, 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&fixed), &len) || !fixed || len < sizeof(*fixed))
        return {};
    return std::to_string(HIWORD(fixed->dwFileVersionMS)) + "." + std::to_string(LOWORD(fixed->dwFileVersionMS)) + "." +
           std::to_string(HIWORD(fixed->dwFileVersionLS)) + "." + std::to_string(LOWORD(fixed->dwFileVersionLS));
}

// Returns true if `mod` is dlssg_for_sm86's proxy DLL (e.g. version.dll loaded
// beside dlssg_sm86\backend\sm86_backend.dll), before sm86_backend.dll loads.
inline bool is_sm86_proxy_module(HMODULE mod) noexcept {
    if (!mod) return false;
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mod, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    wchar_t *slash = nullptr;
    for (wchar_t *p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/') slash = p;
    if (!slash) return false;
    const wchar_t *base = slash + 1;
    if (_wcsicmp(base, L"version.dll") != 0 && _wcsicmp(base, L"dbghelp.dll") != 0 &&
        _wcsicmp(base, L"dinput8.dll") != 0 && _wcsicmp(base, L"dxgi.dll") != 0 && _wcsicmp(base, L"d3d12.dll") != 0)
        return false;
    slash[1] = L'\0';
    wchar_t backend[MAX_PATH]{};
    if (swprintf_s(backend, L"%sdlssg_sm86\\backend\\sm86_backend.dll", path) < 0) return false;
    return GetFileAttributesW(backend) != INVALID_FILE_ATTRIBUTES;
}

// Scans currently loaded process modules for known wrappers.
inline std::vector<Detected> scan_loaded_wrappers() {
    std::vector<Detected> found;
    using EnumFn = BOOL(WINAPI *)(HANDLE, HMODULE *, DWORD, LPDWORD);
    const auto enum_mods = reinterpret_cast<EnumFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32EnumProcessModules")));
    if (!enum_mods) return found;
    HMODULE mods[1024]{};
    DWORD needed{};
    if (!enum_mods(GetCurrentProcess(), mods, sizeof(mods), &needed)) return found;
    const DWORD count = (needed / sizeof(HMODULE)) < 1024 ? (needed / sizeof(HMODULE)) : 1024;
    bool has_sm86 = false;
    HMODULE sm86_proxy{};
    for (DWORD i = 0; i < count; ++i) {
        const Kind k = classify_module(mods[i]);
        if (k == Kind::none) {
            if (!sm86_proxy && is_sm86_proxy_module(mods[i])) sm86_proxy = mods[i];
            continue;
        }
        if (k == Kind::dlssg_sm86) has_sm86 = true;
        found.push_back({k, mods[i], module_basename(mods[i]), module_version_string(mods[i])});
    }
    if (!has_sm86 && sm86_proxy) {
        found.push_back(
            {Kind::dlssg_sm86, sm86_proxy, module_basename(sm86_proxy), module_version_string(sm86_proxy)});
    }
    return found;
}

// ReShade's IID_UnwrappedObject: {7F2C9A11-3B4E-4D6A-812F-5E9CD37A1B42}
// (docs/handoff-al-20261019-reshade.md). Returns the native COM object AddRef'd
// if `obj` is a ReShade proxy, otherwise returns `obj` AddRef'd.
inline Microsoft::WRL::ComPtr<IUnknown> unwrap_reshade(IUnknown *obj) noexcept {
    if (!obj) return {};
    static constexpr GUID iid_unwrapped{0x7f2c9a11, 0x3b4e, 0x4d6a, {0x81, 0x2f, 0x5e, 0x9c, 0xd3, 0x7a, 0x1b, 0x42}};
    Microsoft::WRL::ComPtr<IUnknown> unwrapped;
    if (SUCCEEDED(obj->QueryInterface(iid_unwrapped, reinterpret_cast<void **>(unwrapped.GetAddressOf()))) &&
        unwrapped) {
        return unwrapped;
    }
    // Fallback for older ReShade releases on ID3D12Device: create a fence
    // through the proxy and read GetDevice() on the native fence.
    Microsoft::WRL::ComPtr<ID3D12Device> dev;
    if (SUCCEEDED(obj->QueryInterface(IID_PPV_ARGS(&dev))) && dev) {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        if (SUCCEEDED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) && fence) {
            Microsoft::WRL::ComPtr<ID3D12Device> native_dev;
            if (SUCCEEDED(fence->GetDevice(IID_PPV_ARGS(&native_dev))) && native_dev) {
                Microsoft::WRL::ComPtr<IUnknown> unk;
                if (SUCCEEDED(native_dev.As(&unk))) return unk;
            }
        }
    }
    return obj;
}

// Fast-path COM identity check for two D3D12 devices, unwrapping ReShade proxies
// only when the raw pointers differ (e.g. fence->GetDevice() vs ReShade::D3D12Device).
inline bool same_d3d12_device(IUnknown *a, IUnknown *b) noexcept {
    if (!a || !b) return false;
    if (a == b) return true;
    const auto ua = unwrap_reshade(a);
    const auto ub = unwrap_reshade(b);
    if (!ua || !ub) return false;
    if (ua.Get() == ub.Get()) return true;
    Microsoft::WRL::ComPtr<IUnknown> ia, ib;
    return SUCCEEDED(ua->QueryInterface(IID_PPV_ARGS(&ia))) && SUCCEEDED(ub->QueryInterface(IID_PPV_ARGS(&ib))) &&
           ia == ib;
}

} // namespace mhw::wrappers
