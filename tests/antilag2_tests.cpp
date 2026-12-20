#include "../src/fsr/antilag2.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool cond, const char *what) {
    if (!cond) throw std::runtime_error(what);
}
} // namespace

int main() {
    try {
        // Verify GUID matches FidelityFX SDK 2.4.0 IID_IFfxAntiLag2Data:
        // {5083ae5b-8070-4fca-8ee5-3582dd367d13}
        check(mhw::antilag2::kSwapchainDataGuid.Data1 == 0x5083ae5bu &&
                  mhw::antilag2::kSwapchainDataGuid.Data2 == 0x8070u &&
                  mhw::antilag2::kSwapchainDataGuid.Data3 == 0x4fcau &&
                  mhw::antilag2::kSwapchainDataGuid.Data4[0] == 0x8eu &&
                  mhw::antilag2::kSwapchainDataGuid.Data4[7] == 0x13u,
              "Anti-Lag 2 swapchain private-data GUID must match IID_IFfxAntiLag2Data");

        // Configure and clamp max_fps safely before init.
        mhw::antilag2::configure(true, 144);
        check(mhw::antilag2::enabled() && mhw::antilag2::max_fps() == 144, "configure stores enabled and max_fps");
        mhw::antilag2::configure(false, 9999);
        check(!mhw::antilag2::enabled() && mhw::antilag2::max_fps() == 1000, "configure clamps max_fps to 1000");

        // Null device fails closed cleanly and leaves update/mark_end_of_frame safe.
        check(!mhw::antilag2::init(nullptr), "init(nullptr) must fail closed");
        check(!mhw::antilag2::available(), "available() must be false after failed init");
        mhw::antilag2::update();
        mhw::antilag2::mark_end_of_frame(nullptr);
        mhw::antilag2::shutdown();

        std::cout << "antilag2 tests passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
