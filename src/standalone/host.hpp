#pragma once
// Dual-mode standalone host (no Astera Loader required):
// - If Astera Loader calls al_plugin_init(), call claim_astera_mode() so the
//   standalone bootstrap exits cleanly.
// - Otherwise (Stracker's Loader nativePC/plugins/ or a thin DLL proxy),
//   start_bootstrap() launches a background thread that installs MinHook
//   backends for al.hooks + al.d3d12, hooks D3D12CreateDevice, unwraps
//   ReShade proxies, and feeds mhw::plugin::attach_device().
#include <windows.h>

namespace mhw::standalone {

// Called from DllMain(DLL_PROCESS_ATTACH). Spawns a lightweight bootstrap
// thread (never runs MinHook or D3D12 work under the loader lock).
void start_bootstrap(HINSTANCE instance) noexcept;

// Called at the start of al_plugin_init(). Marks Astera Loader as active so
// standalone bootstrap steps aside.
void claim_astera_mode() noexcept;

// True when running in standalone mode (without Astera Loader).
bool is_standalone() noexcept;

} // namespace mhw::standalone
