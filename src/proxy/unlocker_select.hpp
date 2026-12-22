#pragma once
// GPU-aware mutual-exclusion selector for DLSS Frame Generation unlockers
// (dlssg_for_sm86 vs MFG Unlocker). Pure classification/selection logic is
// unit-tested in tests/common_tests.cpp; DXGI adapter probing is only invoked
// at runtime when both unlockers are installed simultaneously.
#include <windows.h>
#include <dxgi1_4.h>
#include <cwctype>
#include <string>
#include <string_view>

namespace mhw::proxy {

enum class NvidiaGen : unsigned {
    unknown = 0,
    non_nvidia = 1,
    other_nvidia = 2,
    rtx20 = 3,
    rtx30 = 4,
    rtx40 = 5,
    rtx50 = 6,
};

enum class UnlockerChoice : unsigned {
    none = 0,
    sm86 = 1,
    mfg_unlocker = 2,
};

inline std::wstring to_lower_ascii(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        out.push_back(c);
    }
    return out;
}

inline bool has_rtx_series(std::wstring_view lower, wchar_t series_digit) noexcept {
    // Matches "rtx 20xx", "rtx20xx", "rtx 30xx", "rtx 40xx", "rtx 50xx".
    std::size_t pos = 0;
    while ((pos = lower.find(L"rtx", pos)) != std::wstring_view::npos) {
        std::size_t i = pos + 3;
        while (i < lower.size() && lower[i] == L' ') ++i;
        // Skip optional "pro " or similar only if not needed; consumer cards are "rtx 2060", "rtx 3080", etc.
        if (i + 3 < lower.size() && lower[i] == series_digit && lower[i + 1] == L'0' &&
            lower[i + 2] >= L'0' && lower[i + 2] <= L'9' && lower[i + 3] >= L'0' && lower[i + 3] <= L'9') {
            // Ensure it's a 4-digit model number (not 5 digits).
            if (i + 4 == lower.size() || lower[i + 4] < L'0' || lower[i + 4] > L'9') return true;
        }
        pos += 3;
    }
    return false;
}

// Classifies an NVIDIA adapter description into a GeForce RTX generation.
inline NvidiaGen classify_nvidia_gpu(unsigned vendor_id, std::wstring_view description) {
    if (vendor_id != 0 && vendor_id != 0x10DEU) return NvidiaGen::non_nvidia;
    const std::wstring low = to_lower_ascii(description);
    if (vendor_id == 0) {
        if (low.find(L"nvidia") == std::wstring::npos && low.find(L"geforce") == std::wstring::npos &&
            low.find(L"rtx") == std::wstring::npos && low.find(L"gtx") == std::wstring::npos &&
            low.find(L"quadro") == std::wstring::npos && low.find(L"titan") == std::wstring::npos) {
            return NvidiaGen::non_nvidia;
        }
    }
    if (has_rtx_series(low, L'5')) return NvidiaGen::rtx50;
    if (has_rtx_series(low, L'4')) return NvidiaGen::rtx40;
    if (has_rtx_series(low, L'3')) return NvidiaGen::rtx30;
    if (has_rtx_series(low, L'2')) return NvidiaGen::rtx20;
    // Workstation Ada / Ampere / Turing naming fallbacks
    if (low.find(L"ada") != std::wstring::npos || low.find(L" l40") != std::wstring::npos) return NvidiaGen::rtx40;
    if (low.find(L"rtx a") != std::wstring::npos) return NvidiaGen::rtx30;
    if (low.find(L"quadro rtx") != std::wstring::npos || low.find(L"titan rtx") != std::wstring::npos)
        return NvidiaGen::rtx20;
    return NvidiaGen::other_nvidia;
}

// Selects at most one DLSS-G unlocker to load:
// - If only one is installed, load that one (never break single-unlocker installs).
// - If both dlssg_for_sm86 and MFG Unlocker are installed:
//     * RTX 20 / 30 (and unknown/other NVIDIA): prefer dlssg_for_sm86
//     * RTX 40: prefer MFG Unlocker (fallback)
//     * RTX 50 / non-NVIDIA: load neither (RTX 50 uses native MFG)
inline UnlockerChoice choose_unlocker(bool has_sm86, bool has_mfg_unlocker, NvidiaGen gen) noexcept {
    if (!has_sm86 && !has_mfg_unlocker) return UnlockerChoice::none;
    if (has_sm86 && !has_mfg_unlocker) return UnlockerChoice::sm86;
    if (!has_sm86 && has_mfg_unlocker) return UnlockerChoice::mfg_unlocker;
    switch (gen) {
    case NvidiaGen::rtx40: return UnlockerChoice::mfg_unlocker;
    case NvidiaGen::rtx50:
    case NvidiaGen::non_nvidia: return UnlockerChoice::none;
    case NvidiaGen::rtx20:
    case NvidiaGen::rtx30:
    case NvidiaGen::other_nvidia:
    case NvidiaGen::unknown: return UnlockerChoice::sm86;
    }
    return UnlockerChoice::sm86;
}

// Queries System32\dxgi.dll directly (bypassing any local dxgi.dll wrapper)
// to identify the primary NVIDIA GPU generation. Called only when both
// unlockers are present on disk.
inline NvidiaGen detect_nvidia_gpu_via_system_dxgi() noexcept {
    wchar_t sys[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n + 10 >= MAX_PATH) return NvidiaGen::unknown;
    wchar_t path[MAX_PATH]{};
    swprintf_s(path, L"%s\\dxgi.dll", sys);
    HMODULE dxgi = LoadLibraryW(path);
    if (!dxgi) return NvidiaGen::unknown;
    using CreateFactory1Fn = HRESULT(WINAPI *)(REFIID, void **);
    const auto create_factory =
        reinterpret_cast<CreateFactory1Fn>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")));
    if (!create_factory) return NvidiaGen::unknown;
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(create_factory(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) || !factory)
        return NvidiaGen::unknown;
    NvidiaGen result = NvidiaGen::non_nvidia;
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1 *adapter = nullptr;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        if (!adapter) continue;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            if (desc.VendorId == 0x10DEU) {
                result = classify_nvidia_gpu(desc.VendorId, desc.Description);
                adapter->Release();
                break;
            }
        }
        adapter->Release();
    }
    factory->Release();
    return result;
}

} // namespace mhw::proxy
