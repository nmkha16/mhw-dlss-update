#include "antilag2.hpp"
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4201 4458)
#endif
#include "ffx_antilag2_dx12.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include <algorithm>
#include <atomic>
#include <mutex>

namespace mhw::antilag2 {
namespace {

struct AntiLag2SwapchainData {
    AMD::AntiLag2DX12::Context *context;
    bool enabled;
};

struct State {
    std::mutex mutex;
    AMD::AntiLag2DX12::Context ctx{};
    bool initialized{};
    std::atomic<bool> avail{false};
    std::atomic<bool> wanted{true};
    std::atomic<unsigned> cap_fps{0};
    std::uint64_t updates{};
    std::uint64_t eof_marks{};
    std::string status{"Anti-Lag 2: Unavailable"};
};

State g_al2;

} // namespace

bool init(ID3D12Device *device) noexcept {
    try {
        std::lock_guard lock(g_al2.mutex);
        if (g_al2.initialized) return true;
        if (!device) {
            g_al2.status = "Anti-Lag 2: No device";
            return false;
        }
        g_al2.ctx = {};
        const HRESULT hr = AMD::AntiLag2DX12::Initialize(&g_al2.ctx, device);
        if (FAILED(hr)) {
            g_al2.status = hr == E_HANDLE ? "Anti-Lag 2: Unavailable (non-AMD / no amdxc64.dll)"
                                          : "Anti-Lag 2: Unavailable (driver too old or unsupported GPU)";
            return false;
        }
        g_al2.initialized = true;
        g_al2.avail.store(true, std::memory_order_release);
        g_al2.status = g_al2.wanted.load(std::memory_order_acquire) ? "Anti-Lag 2: Active" : "Anti-Lag 2: Off";
        return true;
    } catch (...) {
        return false;
    }
}

void shutdown() noexcept {
    try {
        std::lock_guard lock(g_al2.mutex);
        if (!g_al2.initialized) return;
        g_al2.avail.store(false, std::memory_order_release);
        AMD::AntiLag2DX12::DeInitialize(&g_al2.ctx);
        g_al2.ctx = {};
        g_al2.initialized = false;
        g_al2.status = "Anti-Lag 2: Stopped";
    } catch (...) {}
}

bool available() noexcept {
    return g_al2.avail.load(std::memory_order_acquire);
}

void configure(bool on, unsigned fps) noexcept {
    const unsigned clamped = (std::min)(fps, 1000u);
    g_al2.wanted.store(on, std::memory_order_release);
    g_al2.cap_fps.store(clamped, std::memory_order_release);
    try {
        std::lock_guard lock(g_al2.mutex);
        if (!g_al2.initialized) return;
        if (!on) {
            g_al2.status = "Anti-Lag 2: Off";
        } else if (clamped > 0) {
            g_al2.status = "Anti-Lag 2: Active (Cap " + std::to_string(clamped) + " FPS)";
        } else {
            g_al2.status = "Anti-Lag 2: Active";
        }
    } catch (...) {}
}

bool enabled() noexcept {
    return g_al2.wanted.load(std::memory_order_acquire);
}

unsigned max_fps() noexcept {
    return g_al2.cap_fps.load(std::memory_order_acquire);
}

void update() noexcept {
    if (!g_al2.avail.load(std::memory_order_acquire)) return;
    try {
        std::lock_guard lock(g_al2.mutex);
        if (!g_al2.initialized) return;
        const bool on = g_al2.wanted.load(std::memory_order_acquire);
        const unsigned fps = g_al2.cap_fps.load(std::memory_order_acquire);
        if (AMD::AntiLag2DX12::Update(&g_al2.ctx, on, fps) == S_OK) ++g_al2.updates;
    } catch (...) {}
}

void mark_end_of_frame(IDXGISwapChain *swapchain) noexcept {
    if (!g_al2.avail.load(std::memory_order_acquire)) return;
    try {
        std::lock_guard lock(g_al2.mutex);
        if (!g_al2.initialized) return;
        const bool on = g_al2.wanted.load(std::memory_order_acquire);
        if (on && AMD::AntiLag2DX12::MarkEndOfFrameRendering(&g_al2.ctx) == S_OK) ++g_al2.eof_marks;
        if (swapchain) {
            AntiLag2SwapchainData data{&g_al2.ctx, on};
            swapchain->SetPrivateData(kSwapchainDataGuid, sizeof(data), &data);
        }
    } catch (...) {}
}

std::string status_text() {
    try {
        std::lock_guard lock(g_al2.mutex);
        return g_al2.status;
    } catch (...) {
        return "Anti-Lag 2: Unavailable";
    }
}

} // namespace mhw::antilag2
