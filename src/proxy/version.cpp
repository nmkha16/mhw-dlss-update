// Thin version.dll proxy: forwards all 17 version.dll exports to
// System32\version.dll via MASM tail-jump stubs and loads mhw_dlss.dll.
#include "proxy_loader.hpp"

extern "C" {
void *g_version_procs[17]{};
}

namespace {
constexpr const char *kNames[17] = {
    "GetFileVersionInfoA",
    "GetFileVersionInfoByHandle",
    "GetFileVersionInfoExA",
    "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA",
    "GetFileVersionInfoSizeExA",
    "GetFileVersionInfoSizeExW",
    "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",
    "VerFindFileA",
    "VerFindFileW",
    "VerInstallFileA",
    "VerInstallFileW",
    "VerLanguageNameA",
    "VerLanguageNameW",
    "VerQueryValueA",
    "VerQueryValueW",
};

void init_exports() noexcept {
    HMODULE real = mhw::proxy::load_system_dll(L"version.dll");
    if (!real) return;
    for (int i = 0; i < 17; ++i) g_version_procs[i] = reinterpret_cast<void *>(GetProcAddress(real, kNames[i]));
}
} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        init_exports();
        mhw::proxy::start_mod_loader(instance);
    }
    return TRUE;
}
