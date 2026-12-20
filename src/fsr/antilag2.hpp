#pragma once
// AMD Anti-Lag 2 DX12 low-latency backend (header-only SDK via amdxc64.dll).
// Initializes only on AMD GPUs (or in unit tests with a mock amdxc64.dll);
// fails closed on NVIDIA/Intel. Tags the FSR 3/4 Frame Generation swapchain
// with IID_IFfxAntiLag2Data so FidelityFX SDK 2.4.0 automatically calls
// SetFrameGenFrameType(&ctx, interpolated) for every real vs generated frame.
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>
#include <string>

namespace mhw::antilag2 {

// GUID shared with FidelityFX SDK 2.4.0 FSR Frame Generation swapchain
// (IID_IFfxAntiLag2Data: 5083ae5b-8070-4fca-8ee5-3582dd367d13).
inline constexpr GUID kSwapchainDataGuid = {
    0x5083ae5b, 0x8070, 0x4fca, {0x8e, 0xe5, 0x35, 0x82, 0xdd, 0x36, 0x7d, 0x13}};

// Initialize once after ID3D12Device creation (AMD GPUs / mock driver).
bool init(ID3D12Device *device) noexcept;
void shutdown() noexcept;

bool available() noexcept;
void configure(bool enabled, unsigned max_fps) noexcept;
bool enabled() noexcept;
unsigned max_fps() noexcept;

// Per-frame pacing wait (called once per frame, right after Present / before next simulation).
void update() noexcept;

// Called in FSR Frame Generation before_present(): signals end-of-frame rendering
// and attaches {&ctx, enabled} to the FSR swapchain via SetPrivateData so the SDK
// tags real vs generated frames via SetFrameGenFrameType.
void mark_end_of_frame(IDXGISwapChain *swapchain) noexcept;

// Human-readable status for ImGui and diagnostics.
std::string status_text();

} // namespace mhw::antilag2
