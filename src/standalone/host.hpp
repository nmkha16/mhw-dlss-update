#pragma once
// Pure standalone MinHook host for mhw_dlss.dll (loaded via winmm.dll proxy).
#include <windows.h>
struct IDXGISwapChain3;

namespace mhw::standalone {

// Called from DllMain(DLL_PROCESS_ATTACH). Spawns a lightweight bootstrap
// thread (never runs MinHook/SDK calls under the loader lock).
void start_bootstrap(HINSTANCE self) noexcept;

// True once standalone mode is active.
bool is_standalone() noexcept;

// Blocks briefly until D3D12CreateDevice has been hooked (or times out).
void wait_d3d12_hook() noexcept;
bool ensure_swapchain_hooks(IDXGISwapChain3 *);

} // namespace mhw::standalone
