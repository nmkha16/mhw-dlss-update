#pragma once
// AMD FidelityFX SDK 2.4.0 dynamic runtime loader (FSR 4 / FSR 3.1.6 upscaling
// and FSR 3 / FSR 4 frame generation). Signed AMD DLLs live under <mod_dir>\fsr\:
//   amd_fidelityfx_loader_dx12.dll
//   amd_fidelityfx_upscaler_dx12.dll
//   amd_fidelityfx_framegeneration_dx12.dll
#include <windows.h>
#include <filesystem>
#include <mutex>
#include <string>

#include "ffx_api.h"
#include "ffx_upscale.h"
#include "ffx_framegeneration.h"
#include "dx12/ffx_api_dx12.h"
#include "dx12/ffx_api_framegeneration_dx12.h"

namespace mhw::fsr {

constexpr std::uint32_t make_version(std::uint32_t major, std::uint32_t minor, std::uint32_t patch) noexcept {
    return (major << 22) | (minor << 12) | patch;
}

// FidelityFX SDK 2.4.0 API versions (matching the bundled signed DLLs).
constexpr std::uint32_t kUpscalerApiVersion = make_version(4, 1, 2);
constexpr std::uint32_t kFrameGenApiVersion = make_version(4, 0, 2);
constexpr std::uint32_t kSwapChainApiVersion = make_version(4, 0, 0);

struct Sdk2 {
    bool ok{};
    std::string error{"not loaded"};
    std::filesystem::path dir;
    PfnFfxCreateContext create{};
    PfnFfxDestroyContext destroy{};
    PfnFfxConfigure configure{};
    PfnFfxDispatch dispatch{};
    PfnFfxQuery query{};
};

inline std::filesystem::path sdk2_dir(const std::filesystem::path &mod_dir) {
    return mod_dir / L"fsr";
}

inline bool sdk2_present(const std::filesystem::path &mod_dir,
                         const wchar_t *provider = L"amd_fidelityfx_upscaler_dx12.dll") {
    std::error_code ec;
    const auto d = sdk2_dir(mod_dir);
    return std::filesystem::is_regular_file(d / L"amd_fidelityfx_loader_dx12.dll", ec) &&
           std::filesystem::is_regular_file(d / provider, ec);
}

inline const Sdk2 &sdk2(const std::filesystem::path &mod_dir) {
    static Sdk2 rt;
    static std::once_flag once;
    std::call_once(once, [&] {
        rt.dir = sdk2_dir(mod_dir);
        constexpr DWORD flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
        // Pre-load providers by full path so the loader's name lookups resolve our copies.
        for (const wchar_t *p : {L"amd_fidelityfx_upscaler_dx12.dll", L"amd_fidelityfx_framegeneration_dx12.dll"}) {
            const auto path = rt.dir / p;
            std::error_code ec;
            if (std::filesystem::is_regular_file(path, ec)) LoadLibraryExW(path.c_str(), nullptr, flags);
        }
        const auto loader_path = rt.dir / L"amd_fidelityfx_loader_dx12.dll";
        HMODULE lib = LoadLibraryExW(loader_path.c_str(), nullptr, flags);
        if (!lib) {
            rt.error = "FSR SDK 2.4.0 loader missing (mhw_dlss\\fsr\\amd_fidelityfx_loader_dx12.dll)";
            return;
        }
#pragma warning(push)
#pragma warning(disable : 4191)
        rt.create = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(lib, "ffxCreateContext"));
        rt.destroy = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(lib, "ffxDestroyContext"));
        rt.configure = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(lib, "ffxConfigure"));
        rt.dispatch = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(lib, "ffxDispatch"));
        rt.query = reinterpret_cast<PfnFfxQuery>(GetProcAddress(lib, "ffxQuery"));
#pragma warning(pop)
        if (!rt.create || !rt.destroy || !rt.configure || !rt.dispatch || !rt.query) {
            rt.error = "FSR SDK 2.4.0 loader exports incomplete";
            return;
        }
        rt.ok = true;
        rt.error.clear();
    });
    return rt;
}

inline const char *return_code_name(ffxReturnCode_t r) noexcept {
    switch (r) {
    case FFX_API_RETURN_OK: return "ok";
    case FFX_API_RETURN_ERROR: return "error";
    case FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE: return "unknown description type";
    case FFX_API_RETURN_ERROR_RUNTIME_ERROR: return "runtime error";
    case FFX_API_RETURN_NO_PROVIDER: return "no provider";
    case FFX_API_RETURN_ERROR_MEMORY: return "out of memory";
    case FFX_API_RETURN_ERROR_PARAMETER: return "bad parameter";
    default: return "other error";
    }
}

} // namespace mhw::fsr
