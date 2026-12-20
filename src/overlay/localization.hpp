#pragma once
// UI localization helper for the Dear ImGui overlay (English / Simplified Chinese).
// Source files are compiled with /utf-8 so UTF-8 literals pass directly to ImGui.
#include "../settings/config.hpp"

namespace mhw::overlay {

inline const char *tr(mhw::settings::Language lang, const char *en, const char *zh) noexcept {
    return lang == mhw::settings::Language::zh ? zh : en;
}

} // namespace mhw::overlay
