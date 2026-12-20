#pragma once
#include "geometry.hpp"
#include <algorithm>
#include <atomic>

namespace mhw::dlss_sdk {
// DLSS's own exposure estimate (NVSDK_NGX_DLSS_Feature_Flags_AutoExposure),
// read when the feature is created. On by default; the ini's
// auto_exposure = off (0.31.1, diagnostic) creates DLSS without it, so a run
// can show its GPU cost. The evaluation passes exposure 1 and no exposure
// texture, and the game's colour there is before tone mapping, so the image
// may suffer: it is for timing, not for play.
inline std::atomic<bool> auto_exposure{true};
// The DLSS model preset for every mode (NVSDK_NGX_DLSS_Hint_Render_Preset_*:
// 0 NVIDIA's default, 5 E and 6 F the CNN model, 10 J and 11 K the
// transformer, 12 L and 13 M the second transformer), read when the feature
// is created. K by default; the ini's dlss_preset (0.31.1, diagnostic) picks
// another to time it.
inline std::atomic<unsigned> render_preset{11};
// The camera jitter while DLSS draws is the mod's own, over the whole render
// pixel (jitter.hpp). The ini's jitter_ab = on (0.31.1, diagnostic) alternates
// it every 10 s with the game's table, to compare in one launch.
inline std::atomic<bool> jitter_ab{false};
// Custom render scale percentage (50 to 100) used when dlss_mode = custom.
inline std::atomic<unsigned> custom_scale_percent{77};
// Active upscaler backend: 0 = NVIDIA DLSS, 1 = AMD FSR (FSR 4 / FSR 3.1.6).
enum class UpscalerBackend : unsigned { dlss = 0, fsr = 1 };
inline std::atomic<unsigned> upscaler_backend{0};
inline float effective_scale(ReconstructionMode m) noexcept {
    if (m == ReconstructionMode::custom)
        return static_cast<float>(std::clamp(custom_scale_percent.load(), 50U, 100U)) / 100.0F;
    return requested_scale(m);
}
} // namespace mhw::dlss_sdk
