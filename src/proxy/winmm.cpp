// Thin winmm.dll proxy: forwards all 180 System32\winmm.dll exports via MASM
// tail-jump stubs and loads mhw_dlss\mhw_dlss.dll (and one DLSS-G unlocker:
// dlssg_for_sm86 or mhw_dlss\MFGUnlocker.dll if present) at early process
// startup (t = 0.06 s, well before D3D12CreateDevice).
#include "proxy_loader.hpp"
#include "unlocker_select.hpp"

extern "C" {
void *g_winmm_procs[180]{};
}

namespace {
constexpr const char *kNames[180] = {
    "mciExecute",
    "CloseDriver",
    "DefDriverProc",
    "DriverCallback",
    "DrvGetModuleHandle",
    "GetDriverModuleHandle",
    "OpenDriver",
    "PlaySound",
    "PlaySoundA",
    "PlaySoundW",
    "SendDriverMessage",
    "WOWAppExit",
    "auxGetDevCapsA",
    "auxGetDevCapsW",
    "auxGetNumDevs",
    "auxGetVolume",
    "auxOutMessage",
    "auxSetVolume",
    "joyConfigChanged",
    "joyGetDevCapsA",
    "joyGetDevCapsW",
    "joyGetNumDevs",
    "joyGetPos",
    "joyGetPosEx",
    "joyGetThreshold",
    "joyReleaseCapture",
    "joySetCapture",
    "joySetThreshold",
    "mciDriverNotify",
    "mciDriverYield",
    "mciFreeCommandResource",
    "mciGetCreatorTask",
    "mciGetDeviceIDA",
    "mciGetDeviceIDFromElementIDA",
    "mciGetDeviceIDFromElementIDW",
    "mciGetDeviceIDW",
    "mciGetDriverData",
    "mciGetErrorStringA",
    "mciGetErrorStringW",
    "mciGetYieldProc",
    "mciLoadCommandResource",
    "mciSendCommandA",
    "mciSendCommandW",
    "mciSendStringA",
    "mciSendStringW",
    "mciSetDriverData",
    "mciSetYieldProc",
    "midiConnect",
    "midiDisconnect",
    "midiInAddBuffer",
    "midiInClose",
    "midiInGetDevCapsA",
    "midiInGetDevCapsW",
    "midiInGetErrorTextA",
    "midiInGetErrorTextW",
    "midiInGetID",
    "midiInGetNumDevs",
    "midiInMessage",
    "midiInOpen",
    "midiInPrepareHeader",
    "midiInReset",
    "midiInStart",
    "midiInStop",
    "midiInUnprepareHeader",
    "midiOutCacheDrumPatches",
    "midiOutCachePatches",
    "midiOutClose",
    "midiOutGetDevCapsA",
    "midiOutGetDevCapsW",
    "midiOutGetErrorTextA",
    "midiOutGetErrorTextW",
    "midiOutGetID",
    "midiOutGetNumDevs",
    "midiOutGetVolume",
    "midiOutLongMsg",
    "midiOutMessage",
    "midiOutOpen",
    "midiOutPrepareHeader",
    "midiOutReset",
    "midiOutSetVolume",
    "midiOutShortMsg",
    "midiOutUnprepareHeader",
    "midiStreamClose",
    "midiStreamOpen",
    "midiStreamOut",
    "midiStreamPause",
    "midiStreamPosition",
    "midiStreamProperty",
    "midiStreamRestart",
    "midiStreamStop",
    "mixerClose",
    "mixerGetControlDetailsA",
    "mixerGetControlDetailsW",
    "mixerGetDevCapsA",
    "mixerGetDevCapsW",
    "mixerGetID",
    "mixerGetLineControlsA",
    "mixerGetLineControlsW",
    "mixerGetLineInfoA",
    "mixerGetLineInfoW",
    "mixerGetNumDevs",
    "mixerMessage",
    "mixerOpen",
    "mixerSetControlDetails",
    "mmDrvInstall",
    "mmGetCurrentTask",
    "mmTaskBlock",
    "mmTaskCreate",
    "mmTaskSignal",
    "mmTaskYield",
    "mmioAdvance",
    "mmioAscend",
    "mmioClose",
    "mmioCreateChunk",
    "mmioDescend",
    "mmioFlush",
    "mmioGetInfo",
    "mmioInstallIOProcA",
    "mmioInstallIOProcW",
    "mmioOpenA",
    "mmioOpenW",
    "mmioRead",
    "mmioRenameA",
    "mmioRenameW",
    "mmioSeek",
    "mmioSendMessage",
    "mmioSetBuffer",
    "mmioSetInfo",
    "mmioStringToFOURCCA",
    "mmioStringToFOURCCW",
    "mmioWrite",
    "mmsystemGetVersion",
    "sndPlaySoundA",
    "sndPlaySoundW",
    "timeBeginPeriod",
    "timeEndPeriod",
    "timeGetDevCaps",
    "timeGetSystemTime",
    "timeGetTime",
    "timeKillEvent",
    "timeSetEvent",
    "waveInAddBuffer",
    "waveInClose",
    "waveInGetDevCapsA",
    "waveInGetDevCapsW",
    "waveInGetErrorTextA",
    "waveInGetErrorTextW",
    "waveInGetID",
    "waveInGetNumDevs",
    "waveInGetPosition",
    "waveInMessage",
    "waveInOpen",
    "waveInPrepareHeader",
    "waveInReset",
    "waveInStart",
    "waveInStop",
    "waveInUnprepareHeader",
    "waveOutBreakLoop",
    "waveOutClose",
    "waveOutGetDevCapsA",
    "waveOutGetDevCapsW",
    "waveOutGetErrorTextA",
    "waveOutGetErrorTextW",
    "waveOutGetID",
    "waveOutGetNumDevs",
    "waveOutGetPitch",
    "waveOutGetPlaybackRate",
    "waveOutGetPosition",
    "waveOutGetVolume",
    "waveOutMessage",
    "waveOutOpen",
    "waveOutPause",
    "waveOutPrepareHeader",
    "waveOutReset",
    "waveOutRestart",
    "waveOutSetPitch",
    "waveOutSetPlaybackRate",
    "waveOutSetVolume",
    "waveOutUnprepareHeader",
    "waveOutWrite",
};
void init_exports() noexcept {
    HMODULE real = mhw::proxy::load_system_dll(L"winmm.dll");
    if (!real) return;
    for (int i = 0; i < 180; ++i) g_winmm_procs[i] = reinterpret_cast<void *>(GetProcAddress(real, kNames[i]));
}
DWORD WINAPI chain_loader(void *) noexcept {
    wchar_t dir[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(mhw::proxy::g_self, dir, MAX_PATH);
    if (len && len < MAX_PATH) {
        if (wchar_t *slash = wcsrchr(dir, L'\\')) {
            slash[1] = L'\0';
            // Chain-load ReShade (d3d12.dll, dxgi.dll, or ReShade64.dll) in the game
            // folder if present, since MHW resolves d3d12.dll/dxgi.dll from System32.
            // Prefer d3d12.dll (recommended for Streamline DLSS-G focus/pacing).
            static constexpr const wchar_t *kReShadeNames[] = {L"d3d12.dll", L"dxgi.dll", L"ReShade64.dll"};
            for (const wchar_t *rs_name : kReShadeNames) {
                wchar_t rs[MAX_PATH]{};
                swprintf_s(rs, L"%s%s", dir, rs_name);
                if (GetFileAttributesW(rs) != INVALID_FILE_ATTRIBUTES) {
                    if (LoadLibraryW(rs) && _wcsicmp(rs_name, L"d3d12.dll") != 0) LoadLibraryW(L"d3d12.dll");
                    break;
                }
            }
            // Detect dlssg_for_sm86 (version.dll + dlssg_sm86\backend\sm86_backend.dll)
            // in the dedicated mhw_dlss\dlssg_sm86\ folder (recommended), inside
            // mhw_dlss\, or in the game root.
            wchar_t sm86_dll[MAX_PATH]{};
            bool has_sm86 = false;
            static constexpr const wchar_t *kSm86Roots[] = {L"mhw_dlss\\dlssg_sm86\\", L"mhw_dlss\\", L""};
            for (const wchar_t *sub : kSm86Roots) {
                wchar_t probe_dll[MAX_PATH]{};
                wchar_t probe_backend[MAX_PATH]{};
                swprintf_s(probe_dll, L"%s%sversion.dll", dir, sub);
                swprintf_s(probe_backend, L"%s%sdlssg_sm86\\backend\\sm86_backend.dll", dir, sub);
                if (GetFileAttributesW(probe_dll) != INVALID_FILE_ATTRIBUTES &&
                    GetFileAttributesW(probe_backend) != INVALID_FILE_ATTRIBUTES) {
                    wcscpy_s(sm86_dll, probe_dll);
                    has_sm86 = true;
                    break;
                }
            }

            wchar_t mfg[MAX_PATH]{};
            swprintf_s(mfg, L"%smhw_dlss\\MFGUnlocker.dll", dir);
            const bool has_mfg = GetFileAttributesW(mfg) != INVALID_FILE_ATTRIBUTES;

            // Load at most one DLSS-G unlocker. When both are installed,
            // prefer dlssg_for_sm86 on RTX 20/30 and MFG Unlocker on RTX 40.
            const auto gen = (has_sm86 && has_mfg) ? mhw::proxy::detect_nvidia_gpu_via_system_dxgi()
                                                   : mhw::proxy::NvidiaGen::unknown;
            const auto choice = mhw::proxy::choose_unlocker(has_sm86, has_mfg, gen);
            if (choice == mhw::proxy::UnlockerChoice::sm86)
                LoadLibraryExW(sm86_dll, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            else if (choice == mhw::proxy::UnlockerChoice::mfg_unlocker)
                LoadLibraryExW(mfg, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }
    }
    return mhw::proxy::load_mod_thread(nullptr);
}
} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        init_exports();
        mhw::proxy::g_self = instance;
        const HANDLE t = CreateThread(nullptr, 0, chain_loader, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
