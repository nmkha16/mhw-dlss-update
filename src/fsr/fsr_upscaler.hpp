#pragma once
// AMD FSR 4 / FSR 3.1.6 upscaling backend (FidelityFX SDK 2.4.0).
// Automatically runs FSR 4.1 on supported AMD GPUs (RX 9000 / 7000 / 6000) and
// FSR 3.1.6 on all other DX12 GPUs (NVIDIA, Intel, older AMD).
#include <d3d12.h>
#include <cstdint>
#include <filesystem>
#include <string>

namespace mhw::fsr {

struct UpscaleInputs {
    ID3D12GraphicsCommandList *list{};
    ID3D12Resource *color{};  // NON_PIXEL_SHADER_RESOURCE, linear R11G11B10_FLOAT
    ID3D12Resource *depth{};  // NON_PIXEL_SHADER_RESOURCE, inverted R32_FLOAT
    ID3D12Resource *motion{}; // NON_PIXEL_SHADER_RESOURCE, render-pixel R16G16_FLOAT
    ID3D12Resource *output{}; // UNORDERED_ACCESS, R11G11B10_FLOAT
    unsigned render_w{};
    unsigned render_h{};
    unsigned output_w{};
    unsigned output_h{};
    float jitter_x{};
    float jitter_y{};
    float frame_ms{16.6667f};
    bool reset{};
};

// Loads SDK 2.4.0 and queries available upscaler versions (FSR 4 / FSR 3.1.6).
bool init_upscaler(ID3D12Device *device, const std::filesystem::path &mod_dir) noexcept;
bool upscaler_ready() noexcept;
bool upscaler_installed(const std::filesystem::path &mod_dir) noexcept;

// Dispatches FSR 4 / FSR 3.1.6 onto `in.list`. Restoring D3D12 bindings is
// handled by the caller (InlineFrame::RestoreBindings).
bool evaluate_upscaler(const UpscaleInputs &in) noexcept;

// Safely retires the current FSR context (called on mode/resolution rebuilds).
void reset_upscaler() noexcept;

// Human-readable name ("FSR 4.1.2" / "FSR 3.1.6") and status for ImGui.
std::string upscaler_name();
std::string upscaler_status();
bool upscaler_is_fsr4() noexcept;

} // namespace mhw::fsr
