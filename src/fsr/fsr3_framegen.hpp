#pragma once
// AMD FSR 3 / FSR 4 Frame Generation backend (FidelityFX SDK 2.4.0).
// Works on all DirectX 12 GPUs (AMD, Intel, and NVIDIA — enabling DLSS + FSR 3 FG
// on NVIDIA cards as well as FSR 4 + FSR 3/4 FG on Radeon cards).
#include "../sharpen/sharpen.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>
#include <filesystem>
#include <string>

namespace mhw::temporal_present {
struct Bindings;
}

namespace mhw::fsr3 {

struct PrepareInputs {
    ID3D12GraphicsCommandList *list{};
    ID3D12Resource *depth{};  // NON_PIXEL_SHADER_RESOURCE, inverted R32_FLOAT
    ID3D12Resource *motion{}; // NON_PIXEL_SHADER_RESOURCE, render-pixel R16G16_FLOAT
    unsigned render_w{};
    unsigned render_h{};
    float jitter_x{};
    float jitter_y{};
    float frame_ms{16.6667f};
    bool reset{};
};

// Startup: initialize SDK 2.4.0 Frame Generation provider (called before swapchain creation
// when fg_provider = fsr3, or auto on non-NVIDIA GPUs).
bool init(ID3D12Device *device, const std::filesystem::path &mod_dir) noexcept;
bool ready() noexcept;
bool routed() noexcept;
bool installed(const std::filesystem::path &mod_dir) noexcept;

// Live toggle (On = 2x, Off = 1x real frames only).
void set_enabled(bool on) noexcept;
bool enabled() noexcept;

// Swapchain creation called from Presentation::hwnd_routed when FSR 3 FG owns the swapchain.
HRESULT create_swapchain_for_hwnd(IDXGIFactory2 *factory, IUnknown *queue, HWND hwnd,
                                  const DXGI_SWAP_CHAIN_DESC1 *desc,
                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                  IDXGISwapChain1 **out) noexcept;
void release_swapchain() noexcept;

// Serialize the entire SDK swap-chain call with frame preparation and
// context destruction, including the callback invoked inside Present.
class SwapchainAccess {
public:
    explicit SwapchainAccess(bool fidelityfx) noexcept;
    ~SwapchainAccess();
    SwapchainAccess(const SwapchainAccess &) = delete;
    SwapchainAccess &operator=(const SwapchainAccess &) = delete;

private:
    bool locked_;
};

// Called from Presentation::present_hook / present1_hook / resize_hook.
bool before_present(UINT flags) noexcept;
void after_present(UINT flags) noexcept;
bool before_resize() noexcept;
void after_resize(unsigned width, unsigned height, DXGI_FORMAT format) noexcept;

// Per-frame inputs from continuous_dlaa (after upscaling and after DLSS 5 + RCAS).
void prepare(const PrepareInputs &in) noexcept;
void record_hudless(ID3D12GraphicsCommandList *list, const temporal_present::Bindings &roots, ID3D12Resource *scene,
                    D3D12_RESOURCE_STATES scene_state, mhw::sharpen::Hdr hdr) noexcept;

// Human-readable version ("FSR FG 4.0.2" / "FSR FG 3.1.6") and status for ImGui.
std::string provider_name();
std::string status_text();

} // namespace mhw::fsr3
