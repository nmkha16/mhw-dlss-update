// Pure standalone entry (loaded via winmm.dll proxy).
// No Astera Loader plugin exports are exposed so there is zero conflict if a
// user also has Astera Loader installed.
#include "plugin.hpp"
#include "../standalone/host.hpp"

namespace mhw::plugin {
void loader_log(al_log_level_t, const std::string &) noexcept {}
} // namespace mhw::plugin

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        mhw::plugin::module = instance;
        DisableThreadLibraryCalls(instance);
        mhw::standalone::start_bootstrap(instance);
    }
    return TRUE;
}
