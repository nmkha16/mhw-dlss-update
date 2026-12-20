#pragma once
// DLSS 5 (Neural Rendering, nvngx_dlssnr.dll, NGX feature 18) on MHW's
// HUD-free final scene target (before RCAS sharpening, UI, and FG HUD-less).
#include "../sharpen/sharpen.hpp"
#include <d3d12.h>
#include <cstdint>
#include <filesystem>
#include <string>

namespace mhw::temporal_present {
struct Bindings;
}

namespace mhw::neural {

struct Settings {
    bool enabled{};
    int style{2};            // 0 = Default, 1 = Natural, 2 = Cinematic
    int preset{0};           // 0..4
    float intensity{1.0f};   // 0.0..1.0
    float local_tone{1.0f};  // 0.0..2.0
    float local_struct{1.0f};// 0.0..2.0
    float skin{1.0f};          // 0.0..2.0
    int passes{1};             // 1..5 (multi-layer DLSS 5)
    unsigned scale{100};       // 50..100 % (DLSS5 resolution)
    float boost{1.0f};         // 1.0..3.0 (amplifies neural delta)
    float color_strength{1.0f};// 0.0..1.0 (0 = game colors, 1 = DLSS 5 colors)
    float exposure{1.0f};      // 0.25..4.0 (exposure into DLSS 5, reversed on output)
    bool auto_mask{false};     // DLSSNR.UseAutoMask
};

// Any thread: configure DLSS 5 live settings.
void configure(const Settings &s) noexcept;
Settings current_settings() noexcept;
bool enabled() noexcept;

// Worker, at runtime install: records device + mod folder for on-demand
// nvngx_dlssnr.dll loading (never blocks startup if DLSS 5 is off).
void prepare(ID3D12Device *device, const std::filesystem::path &mod_folder) noexcept;

// Drained rebuild: releases GPU textures and NGX features safely.
void reset() noexcept;

// Final-scene observer: runs DLSS 5 (1..5 passes, 50..100% scale) on `scene`
// in place and restores D3D12 bindings + `scene_state`.
void record(ID3D12GraphicsCommandList *list, const temporal_present::Bindings &roots, ID3D12Resource *scene,
            D3D12_RESOURCE_STATES scene_state, ID3D12Resource *depth, ID3D12Resource *motion, unsigned render_w,
            unsigned render_h, mhw::sharpen::Hdr hdr, std::uint64_t frame) noexcept;

// Human-readable status for the ImGui Status/DLSS 5 tab.
std::string status_text();

} // namespace mhw::neural
