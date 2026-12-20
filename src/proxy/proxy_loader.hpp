#pragma once
// Shared loader for the optional thin system DLL proxies (dinput8.dll,
// version.dll, winhttp.dll). Loads the real DLL from System32 and loads
// mhw_dlss.dll outside the loader lock.
#include <windows.h>
#include <atomic>
#include <cwchar>

namespace mhw::proxy {

inline HMODULE g_self{};
inline std::atomic<bool> g_mod_loaded{};

inline HMODULE load_system_dll(const wchar_t *name) noexcept {
    wchar_t sys[MAX_PATH]{};
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n + 2 + wcslen(name) >= MAX_PATH) return nullptr;
    wcscat_s(sys, L"\\");
    wcscat_s(sys, name);
    return LoadLibraryW(sys);
}

inline DWORD WINAPI load_mod_thread(void *) noexcept {
    if (g_mod_loaded.exchange(true)) return 0;
    wchar_t dir[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(g_self, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return 0;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash) return 0;
    slash[1] = L'\0';

    // Prefer <game_dir>\mhw_dlss\mhw_dlss.dll, then <game_dir>\mhw_dlss.dll.
    wchar_t candidate[MAX_PATH]{};
    swprintf_s(candidate, L"%smhw_dlss\\mhw_dlss.dll", dir);
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
        LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        return 0;
    }
    swprintf_s(candidate, L"%smhw_dlss.dll", dir);
    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
        LoadLibraryExW(candidate, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    return 0;
}

inline void start_mod_loader(HINSTANCE instance) noexcept {
    g_self = instance;
    const HANDLE t = CreateThread(nullptr, 0, load_mod_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

} // namespace mhw::proxy
