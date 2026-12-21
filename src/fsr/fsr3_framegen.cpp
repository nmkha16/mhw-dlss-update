#include "fsr3_framegen.hpp"
#include "antilag2.hpp"
#include "ffx_sdk2.hpp"
#include "../sharpen/sharpen_config.hpp"
#include "../temporal_present/bindings.hpp"
#include "../temporal_present/observer.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace mhw::fsr3 {
namespace {
using Microsoft::WRL::ComPtr;

constexpr DXGI_FORMAT kSceneFormat = DXGI_FORMAT_R11G11B10_FLOAT;
constexpr unsigned hud_scene_slots = 8;

// Lightweight compute shader to encode MHW's linear R11G11B10_FLOAT final scene
// into FSR 3 FG's HUD-less texture (sRGB R8G8B8A8_UNORM for SDR, BT.2020 PQ
// R10G10B10A2_UNORM for HDR10).
struct HudlessCB {
    std::uint32_t width{};
    std::uint32_t height{};
    float white{};
    float reserved{};
};

constexpr char kHudlessShader[] = R"(
cbuffer cb : register(b0) {
    uint kWidth;
    uint kHeight;
    float kWhite;
    float kReserved;
};
Texture2D<float4> src : register(t0);
RWTexture2D<float4> dst : register(u0);

#if FSR_HUDLESS_HDR == 1
static const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0, c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0,
                   c3 = 2392.0 / 128.0;
static const float3x3 to_2020 = {0.627404, 0.329282, 0.043314, 0.069097, 0.919540, 0.011361,
                                 0.016392, 0.088013, 0.895595};
float3 encode_rgb(float3 t) {
    float3 p = pow(saturate(mul(to_2020, max(t, 0.0)) * (kWhite * 0.0001)), m1);
    return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}
#else
float3 encode_rgb(float3 t) {
    float3 c = saturate(t);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kWidth || dtid.y >= kHeight) return;
    float3 raw = src.Load(int3(dtid.xy, 0)).rgb;
    dst[dtid.xy] = float4(encode_rgb(raw), 1.0);
}
)";

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}

bool is_sdr_format(DXGI_FORMAT f) noexcept {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM ||
           f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

bool is_hdr_format(DXGI_FORMAT f) noexcept {
    return f == DXGI_FORMAT_R10G10B10A2_UNORM || f == DXGI_FORMAT_R16G16B16A16_FLOAT;
}

struct State {
    std::recursive_mutex mutex;
    const mhw::fsr::Sdk2 *rt{};
    ID3D12Device *device{};
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain4> swap_owner;
    IDXGISwapChain4 *swapchain{}; // output of the FidelityFX create descriptor
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event{};
    UINT64 fence_value{};

    bool tried{};
    bool ready{};
    std::atomic<bool> routed{false};
    std::atomic<bool> enabled{false};
    std::atomic<bool> failed{};
    bool reset{true};
    bool prepare_v2{true};
    bool presents_pending{};
    bool configured_enabled{};

    ffxContext swap_context{};
    ffxContext fg_context{};
    std::uint64_t frame_id{1};
    std::uint64_t prepared_frame{};
    std::uint64_t hudless_frame{};

    unsigned rw{}, rh{}, dw{}, dh{};
    unsigned chain_w{}, chain_h{};
    DXGI_FORMAT chain_fmt{DXGI_FORMAT_UNKNOWN};
    bool ctx_hdr{};
    DXGI_FORMAT ctx_hudless_fmt{DXGI_FORMAT_R8G8B8A8_UNORM};
    FfxApiRect2D scene_rect{};

    // Persistent descriptors required by FFX API creation.
    ffxCreateBackendDX12Desc backend_desc{};
    ffxCreateContextDescFrameGeneration fg_desc{};
    ffxCreateContextDescFrameGenerationHudless hud_desc{};
    ffxCreateContextDescFrameGenerationVersion fg_ver_desc{};
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 hwnd_desc{};
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 chain_ver_desc{};
    DXGI_SWAP_CHAIN_DESC1 saved_desc{};
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC saved_full{};

    // HUD-less encoding shader + target texture
    bool gpu_tried{};
    bool gpu_ready{};
    ComPtr<ID3D12RootSignature> hud_root;
    ComPtr<ID3D12PipelineState> hud_pso[2]; // 0 = SDR, 1 = HDR10
    ComPtr<ID3D12DescriptorHeap> hud_heap;
    std::array<ComPtr<ID3D12Resource>, hud_scene_slots> hud_scenes;
    UINT hud_step{};
    ComPtr<ID3D12Resource> hud_tex;

    std::string version_name{"FSR FG"};
    std::string status{"FSR 3 FG: Off"};
};

// As with Presentation's dispatch state, release COM objects during explicit
// retirement. Process detach can run after ReShade has torn down its device.
State &g_fg = *new State;

ffxReturnCode_t fg_generate_callback(ffxDispatchDescFrameGeneration *desc, void *) {
    if (!g_fg.rt || !g_fg.rt->dispatch || !g_fg.fg_context) return FFX_API_RETURN_ERROR;
    desc->reset = desc->reset || g_fg.reset;
    g_fg.reset = false;
    return g_fg.rt->dispatch(&g_fg.fg_context, &desc->header);
}

bool drain_gpu(State &s) noexcept {
    if (s.swap_context && s.presents_pending && s.rt && s.rt->dispatch) {
        ffxDispatchDescFrameGenerationSwapChainWaitForPresentsDX12 wait{};
        wait.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_WAIT_FOR_PRESENTS_DX12;
        if (s.rt->dispatch(&s.swap_context, &wait.header) != FFX_API_RETURN_OK) return false;
        s.presents_pending = false;
    }
    if (!s.queue || !s.device) return true;
    if (!s.fence && FAILED(s.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)))) return false;
    if (!s.fence_event) s.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!s.fence_event || FAILED(s.queue->Signal(s.fence.Get(), ++s.fence_value))) return false;
    const auto completed = s.fence->GetCompletedValue();
    if (completed == UINT64_MAX) return false;
    if (completed < s.fence_value) {
        if (FAILED(s.fence->SetEventOnCompletion(s.fence_value, s.fence_event)) ||
            WaitForSingleObject(s.fence_event, 10000) != WAIT_OBJECT_0)
            return false;
    }
    const auto drained = s.fence->GetCompletedValue();
    return drained != UINT64_MAX && drained >= s.fence_value;
}

bool configure_fg(State &s, bool enabled) noexcept {
    if (!s.fg_context) return true;
    ffxConfigureDescFrameGeneration cfg{};
    cfg.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    cfg.swapChain = s.swapchain;
    cfg.frameGenerationEnabled = enabled;
    cfg.frameGenerationCallback = enabled ? &fg_generate_callback : nullptr;
    cfg.frameID = s.frame_id;
    cfg.generationRect = s.scene_rect;
    if (enabled) {
        if (!s.hud_tex) return false;
        cfg.HUDLessColor = ffxApiGetResourceDX12(s.hud_tex.Get(), FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    }
    if (s.rt->configure(&s.fg_context, &cfg.header) != FFX_API_RETURN_OK) return false;
    s.configured_enabled = enabled;
    if (!enabled) s.reset = true;
    return true;
}

bool release_fg_context(State &s) noexcept {
    if (!configure_fg(s, false) || !drain_gpu(s)) {
        s.failed = true;
        s.status = "FSR 3 FG: GPU drain failed";
        return false;
    }
    if (s.fg_context && s.rt && s.rt->destroy) {
        const auto rc = s.rt->destroy(&s.fg_context, nullptr);
        if (rc != FFX_API_RETURN_OK) {
            s.failed = true;
            s.status = "FSR 3 FG: context destroy failed";
            return false;
        }
        s.fg_context = nullptr;
    }
    for (auto &scene : s.hud_scenes) scene.Reset();
    s.hud_tex.Reset();
    s.prepared_frame = 0;
    s.hudless_frame = 0;
    s.rw = s.rh = s.dw = s.dh = 0;
    return true;
}

bool ensure_hudless_gpu(State &s) {
    if (s.gpu_ready) return true;
    if (s.gpu_tried || !s.device) return false;
    s.gpu_tried = true;

    D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
                                    {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, sizeof(HudlessCB) / 4};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {2, ranges};
    const D3D12_ROOT_SIGNATURE_DESC rsd{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(s.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                             IID_PPV_ARGS(&s.hud_root))))
        return false;

    for (unsigned hdr = 0; hdr < 2; ++hdr) {
        const D3D_SHADER_MACRO macros[]{{"FSR_HUDLESS_HDR", hdr ? "1" : "0"}, {nullptr, nullptr}};
        ComPtr<ID3DBlob> code, cerr;
        if (FAILED(D3DCompile(kHudlessShader, sizeof(kHudlessShader) - 1, "mhw_fsr_hudless", macros, nullptr, "main",
                              "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &cerr)))
            return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = s.hud_root.Get();
        pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        if (FAILED(s.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&s.hud_pso[hdr])))) return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * hud_scene_slots,
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    if (FAILED(s.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.hud_heap)))) return false;
    s.hud_step = s.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    s.gpu_ready = true;
    return true;
}

bool ensure_hudless_target(State &s) noexcept {
    if (s.hud_tex) return true;
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = s.dw;
    desc.Height = s.dh;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = s.ctx_hudless_fmt;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    return SUCCEEDED(
        s.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, read, nullptr, IID_PPV_ARGS(&s.hud_tex)));
}

} // namespace

bool installed(const std::filesystem::path &mod_dir) noexcept {
    try {
        return mhw::fsr::sdk2_present(mod_dir, L"amd_fidelityfx_framegeneration_dx12.dll");
    } catch (...) {
        return false;
    }
}

bool init(ID3D12Device *device, const std::filesystem::path &mod_dir) noexcept {
    try {
        std::lock_guard lock(g_fg.mutex);
        if (g_fg.tried) return g_fg.ready;
        if (!device) return false;
        g_fg.tried = true;
        g_fg.device = device;
        if (!installed(mod_dir)) {
            g_fg.status = "FSR 3 FG: DLL missing (mhw_dlss\\fsr\\amd_fidelityfx_framegeneration_dx12.dll)";
            return false;
        }
        g_fg.rt = &mhw::fsr::sdk2(mod_dir);
        if (!g_fg.rt->ok) {
            g_fg.status = "FSR 3 FG: " + g_fg.rt->error;
            return false;
        }
        std::uint64_t count = 0;
        ffxQueryDescGetVersions v{};
        v.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        v.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
        v.device = g_fg.device;
        v.outputCount = &count;
        ffxReturnCode_t r = g_fg.rt->query(nullptr, &v.header);
        std::vector<std::uint64_t> ids(count ? count : 1);
        std::vector<const char *> names(count ? count : 1);
        if (r == FFX_API_RETURN_OK && count && count < 64) {
            v.versionIds = ids.data();
            v.versionNames = names.data();
            r = g_fg.rt->query(nullptr, &v.header);
        }
        if (r != FFX_API_RETURN_OK || !count || count >= 64) {
            g_fg.status = std::string("FSR 3 FG: no provider (") + mhw::fsr::return_code_name(r) + ")";
            return false;
        }
        if (names[0]) {
            const std::string ver(names[0]);
            g_fg.version_name =
                (!ver.empty() && ver[0] == '4') ? ("AMD FSR 4 FG (" + ver + ")") : ("AMD FSR 3 FG (" + ver + ")");
        }
        g_fg.ready = true;
        g_fg.status = g_fg.version_name + ": ready (waiting for swapchain)";
        return true;
    } catch (...) {
        return false;
    }
}

bool ready() noexcept {
    std::lock_guard lock(g_fg.mutex);
    return g_fg.ready && !g_fg.failed;
}

bool routed() noexcept {
    return g_fg.routed.load(std::memory_order_acquire) && !g_fg.failed;
}

void set_enabled(bool on) noexcept {
    g_fg.enabled.store(on, std::memory_order_release);
    if (!on) {
        std::lock_guard lock(g_fg.mutex);
        g_fg.reset = true;
    }
}

bool enabled() noexcept {
    return g_fg.enabled.load(std::memory_order_acquire);
}

HRESULT create_swapchain_for_hwnd(IDXGIFactory2 *factory, IUnknown *queue, HWND hwnd,
                                  const DXGI_SWAP_CHAIN_DESC1 *desc,
                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                  IDXGISwapChain1 **out) noexcept {
    try {
        std::lock_guard lock(g_fg.mutex);
        if (!g_fg.ready || g_fg.failed || g_fg.swap_context || !factory || !queue || !desc || !out) return E_FAIL;
        ComPtr<ID3D12CommandQueue> q;
        if (FAILED(queue->QueryInterface(IID_PPV_ARGS(&q))) || !q) return E_NOINTERFACE;

        g_fg.saved_desc = *desc;
        if (fullscreen) g_fg.saved_full = *fullscreen;

        g_fg.hwnd_desc = {};
        g_fg.hwnd_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
        g_fg.hwnd_desc.swapchain = &g_fg.swapchain;
        g_fg.hwnd_desc.hwnd = hwnd;
        g_fg.hwnd_desc.desc = &g_fg.saved_desc;
        g_fg.hwnd_desc.fullscreenDesc = fullscreen ? &g_fg.saved_full : nullptr;
        g_fg.hwnd_desc.dxgiFactory = factory;
        g_fg.hwnd_desc.gameQueue = q.Get();

        g_fg.chain_ver_desc = {};
        g_fg.chain_ver_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
        g_fg.chain_ver_desc.version = mhw::fsr::kSwapChainApiVersion;
        g_fg.hwnd_desc.header.pNext = &g_fg.chain_ver_desc.header;

        g_fg.swapchain = nullptr;
        const ffxReturnCode_t rc = g_fg.rt->create(&g_fg.swap_context, &g_fg.hwnd_desc.header, nullptr);
        g_fg.swap_owner.Attach(g_fg.swapchain);
        if (rc != FFX_API_RETURN_OK || !g_fg.swapchain) {
            g_fg.status = std::string("FSR 3 FG: swapchain creation failed (") + mhw::fsr::return_code_name(rc) + ")";
            return E_FAIL;
        }
        g_fg.factory = factory;
        g_fg.queue = q;
        DXGI_SWAP_CHAIN_DESC sc_desc{};
        if (SUCCEEDED(g_fg.swapchain->GetDesc(&sc_desc))) {
            g_fg.chain_w = sc_desc.BufferDesc.Width;
            g_fg.chain_h = sc_desc.BufferDesc.Height;
            g_fg.chain_fmt = sc_desc.BufferDesc.Format;
        } else {
            g_fg.chain_w = desc->Width;
            g_fg.chain_h = desc->Height;
            g_fg.chain_fmt = desc->Format;
        }
        const HRESULT hr = g_fg.swapchain->QueryInterface(IID_PPV_ARGS(out));
        if (FAILED(hr)) return hr;
        g_fg.routed.store(true, std::memory_order_release);
        g_fg.status = g_fg.version_name + ": Armed (2x)";
        return hr;
    } catch (...) {
        return E_FAIL;
    }
}

void release_swapchain() noexcept {
    std::lock_guard lock(g_fg.mutex);
    g_fg.routed.store(false, std::memory_order_release);
    if (g_fg.swap_context && !release_fg_context(g_fg)) return;
    if (g_fg.swap_context && g_fg.rt->destroy(&g_fg.swap_context, nullptr) != FFX_API_RETURN_OK) {
        g_fg.failed = true;
        g_fg.status = "FSR FG: swapchain context destroy failed";
        return;
    }
    g_fg.swap_context = nullptr;
    g_fg.swapchain = nullptr;
    g_fg.chain_w = 0;
    g_fg.chain_h = 0;
    g_fg.chain_fmt = DXGI_FORMAT_UNKNOWN;
    g_fg.swap_owner.Reset();
    g_fg.queue.Reset();
    g_fg.factory.Reset();
    g_fg.hud_root.Reset();
    for (auto &pipeline : g_fg.hud_pso) pipeline.Reset();
    g_fg.hud_heap.Reset();
    g_fg.gpu_tried = g_fg.gpu_ready = false;
    g_fg.fence.Reset();
    if (g_fg.fence_event) CloseHandle(g_fg.fence_event);
    g_fg.fence_event = nullptr;
    g_fg.fence_value = 0;
    g_fg.presents_pending = false;
}

void prepare(const PrepareInputs &in) noexcept {
    try {
        // A recording callback can hold the game's temporal lock. Skip this
        // frame if an SDK Present or resize owns the FidelityFX contexts.
        std::unique_lock lock(g_fg.mutex, std::try_to_lock);
        if (!lock.owns_lock()) return;
        if (!routed() || !g_fg.enabled.load(std::memory_order_acquire) || !g_fg.swapchain || !in.list || !in.depth ||
            !in.motion || !in.render_w || !in.render_h)
            return;
        if (g_fg.prepared_frame == g_fg.frame_id) return;

        // Never call swapchain->GetDesc() on the command-recording thread:
        // FrameInterpolationSwapChain::GetDesc() enters dxgi.dll's internal
        // swapchain lock, which deadlocks against FidelityFX's background
        // presentThread while the recording thread holds continuous_dlaa's lock.
        const unsigned cw = g_fg.chain_w;
        const unsigned ch = g_fg.chain_h;
        const DXGI_FORMAT bb = g_fg.chain_fmt;
        if (!cw || !ch || (!is_sdr_format(bb) && !is_hdr_format(bb))) return;
        const bool hdr = is_hdr_format(bb);
        const DXGI_FORMAT hudless_fmt = hdr ? bb : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (in.render_w > cw || in.render_h > ch) return;

        if (g_fg.fg_context &&
            (g_fg.dw != cw || g_fg.dh != ch || g_fg.ctx_hdr != hdr ||
             g_fg.fg_desc.backBufferFormat != ffxApiGetSurfaceFormatDX12(bb))) {
            if (!release_fg_context(g_fg)) return;
        }

        if (!g_fg.fg_context) {
            g_fg.backend_desc = {};
            g_fg.backend_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
            g_fg.backend_desc.device = g_fg.device;

            g_fg.hud_desc = {};
            g_fg.hud_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
            g_fg.hud_desc.hudlessBackBufferFormat = ffxApiGetSurfaceFormatDX12(hudless_fmt);
            g_fg.backend_desc.header.pNext = &g_fg.hud_desc.header;

            g_fg.fg_ver_desc = {};
            g_fg.fg_ver_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
            g_fg.fg_ver_desc.version = mhw::fsr::kFrameGenApiVersion;
            g_fg.hud_desc.header.pNext = &g_fg.fg_ver_desc.header;

            g_fg.fg_desc = {};
            g_fg.fg_desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
            g_fg.fg_desc.header.pNext = &g_fg.backend_desc.header;
            g_fg.fg_desc.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED |
                                 (hdr ? FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE : 0U);
            g_fg.fg_desc.displaySize = {cw, ch};
            // Start with room for every supported render scale on this display.
            g_fg.fg_desc.maxRenderSize = g_fg.fg_desc.displaySize;
            g_fg.fg_desc.backBufferFormat = ffxApiGetSurfaceFormatDX12(bb);

            const ffxReturnCode_t rc = g_fg.rt->create(&g_fg.fg_context, &g_fg.fg_desc.header, nullptr);
            if (rc != FFX_API_RETURN_OK || !g_fg.fg_context) {
                g_fg.fg_context = nullptr;
                g_fg.status = std::string("FSR 3 FG: context failed (") + mhw::fsr::return_code_name(rc) + ")";
                return;
            }
            g_fg.dw = cw;
            g_fg.dh = ch;
            g_fg.ctx_hdr = hdr;
            g_fg.ctx_hudless_fmt = hudless_fmt;
            g_fg.scene_rect = {0, 0, static_cast<std::int32_t>(g_fg.dw), static_cast<std::int32_t>(g_fg.dh)};
        }

        if (g_fg.prepared_frame + 1 != g_fg.frame_id || g_fg.rw != in.render_w || g_fg.rh != in.render_h || in.reset)
            g_fg.reset = true;
        // This context declares a HUD-less input format. Allocate the texture
        // here; swapchain configuration runs only on the Present thread in
        // before_present() once both prepare and HUD-less recording are done.
        if (!ensure_hudless_target(g_fg)) {
            g_fg.status = "FSR FG: HUD-less target unavailable";
            return;
        }
        const float dt = (in.frame_ms > 0.5f && in.frame_ms < 200.0f) ? in.frame_ms : 16.6667f;

        ffxReturnCode_t rc = FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE;
        if (g_fg.prepare_v2) {
            ffxDispatchDescFrameGenerationPrepareV2 v2{};
            v2.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
            v2.frameID = g_fg.frame_id;
            v2.commandList = in.list;
            v2.renderSize = {in.render_w, in.render_h};
            v2.jitterOffset = {in.jitter_x, in.jitter_y};
            v2.motionVectorScale = {1.0f, 1.0f};
            v2.frameTimeDelta = dt;
            v2.reset = g_fg.reset;
            v2.cameraNear = 3000.0f;
            v2.cameraFar = 0.16f;
            v2.cameraFovAngleVertical = 1.0f;
            v2.viewSpaceToMetersFactor = 1.0f;
            v2.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            v2.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            v2.cameraUp[1] = 1.0f;
            v2.cameraRight[0] = 1.0f;
            v2.cameraForward[2] = 1.0f;
            rc = g_fg.rt->dispatch(&g_fg.fg_context, &v2.header);
            if (rc == FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE || rc == 7u) g_fg.prepare_v2 = false;
        }
        if (!g_fg.prepare_v2) {
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
            ffxDispatchDescFrameGenerationPrepare prep{};
            prep.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
            prep.frameID = g_fg.frame_id;
            prep.commandList = in.list;
            prep.renderSize = {in.render_w, in.render_h};
            prep.jitterOffset = {in.jitter_x, in.jitter_y};
            prep.motionVectorScale = {1.0f, 1.0f};
            prep.frameTimeDelta = dt;
            prep.cameraNear = 3000.0f;
            prep.cameraFar = 0.16f;
            prep.cameraFovAngleVertical = 1.0f;
            prep.viewSpaceToMetersFactor = 1.0f;
            prep.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            prep.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
            rc = g_fg.rt->dispatch(&g_fg.fg_context, &prep.header);
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
        }
        if (rc != FFX_API_RETURN_OK) {
            g_fg.failed = true;
            configure_fg(g_fg, false);
            g_fg.status = std::string("FSR 3 FG: prepare failed (") + mhw::fsr::return_code_name(rc) + ")";
            return;
        }
        g_fg.prepared_frame = g_fg.frame_id;
        g_fg.rw = in.render_w;
        g_fg.rh = in.render_h;
    } catch (...) {}
}

void record_hudless(ID3D12GraphicsCommandList *list, const temporal_present::Bindings &roots, ID3D12Resource *scene,
                    D3D12_RESOURCE_STATES scene_state, mhw::sharpen::Hdr hdr) noexcept {
    if (!list || !scene || !routed() || !g_fg.enabled.load(std::memory_order_acquire)) return;
    try {
        std::unique_lock lock(g_fg.mutex, std::try_to_lock);
        if (!lock.owns_lock()) return;
        if (!g_fg.fg_context || !g_fg.hud_tex || g_fg.prepared_frame != g_fg.frame_id) return;
        if (!hdr.known) return;
        if (hdr.on && !mhw::sharpen::white_plausible(hdr.white)) return;

        const auto sd = scene->GetDesc();
        if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || sd.Format != kSceneFormat ||
            sd.Width != g_fg.dw || sd.Height != g_fg.dh)
            return;
        if (!ensure_hudless_gpu(g_fg)) return;

        const DXGI_FORMAT target_fmt = g_fg.ctx_hudless_fmt;
        constexpr auto kRead =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        std::unique_ptr<temporal_present::RestoreBindings> restore;
        try {
            restore = std::make_unique<temporal_present::RestoreBindings>(list, roots, true, true);
        } catch (...) {
            return;
        }

        unsigned slot = 0;
        while (slot < hud_scene_slots && g_fg.hud_scenes[slot] && g_fg.hud_scenes[slot].Get() != scene) ++slot;
        if (slot == hud_scene_slots) return;
        const auto offset = 2ULL * slot * g_fg.hud_step;
        if (!g_fg.hud_scenes[slot]) {
            // Shader-visible descriptors must stay intact while previous
            // command lists can still read them. Keep the scene alive too.
            D3D12_CPU_DESCRIPTOR_HANDLE cpu{g_fg.hud_heap->GetCPUDescriptorHandleForHeapStart().ptr + offset};
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = kSceneFormat;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            g_fg.device->CreateShaderResourceView(scene, &srv, cpu);
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = target_fmt;
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            g_fg.device->CreateUnorderedAccessView(g_fg.hud_tex.Get(), nullptr, &uav, {cpu.ptr + g_fg.hud_step});
            g_fg.hud_scenes[slot] = scene;
        }

        D3D12_RESOURCE_BARRIER before[2]{};
        UINT bn = 0;
        if (scene_state != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
            before[bn++] = transition(scene, scene_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        before[bn++] = transition(g_fg.hud_tex.Get(), kRead, kUav);
        list->ResourceBarrier(bn, before);

        ID3D12DescriptorHeap *heaps[]{g_fg.hud_heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(g_fg.hud_root.Get());
        list->SetPipelineState(g_fg.hud_pso[hdr.on ? 1 : 0].Get());
        HudlessCB cb{g_fg.dw, g_fg.dh, hdr.on ? hdr.white : 1.0f, 0.0f};
        list->SetComputeRoot32BitConstants(0, sizeof(HudlessCB) / 4, &cb, 0);
        list->SetComputeRootDescriptorTable(1, {g_fg.hud_heap->GetGPUDescriptorHandleForHeapStart().ptr + offset});
        list->Dispatch((g_fg.dw + 7) / 8, (g_fg.dh + 7) / 8, 1);

        D3D12_RESOURCE_BARRIER after[2]{};
        UINT an = 0;
        if (scene_state != D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)
            after[an++] = transition(scene, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, scene_state);
        after[an++] = transition(g_fg.hud_tex.Get(), kUav, kRead);
        list->ResourceBarrier(an, after);

        restore->apply();
        if (!roots.pipeline) temporal_present::observer::unset_injected_pipeline(list, roots);
        g_fg.hudless_frame = g_fg.frame_id;
    } catch (...) {}
}

bool before_present(UINT flags) noexcept {
    if (flags & DXGI_PRESENT_TEST) return true;
    try {
        std::lock_guard lock(g_fg.mutex);
        if (!g_fg.fg_context) return true;
        const bool enabled = g_fg.enabled.load(std::memory_order_acquire);
        const bool valid =
            routed() && enabled && g_fg.prepared_frame == g_fg.frame_id && g_fg.hudless_frame == g_fg.frame_id;

        // AMD Anti-Lag 2: mark end of frame rendering and attach IID_IFfxAntiLag2Data
        // private data on the FSR swapchain so SDK 2.4.0 tags real vs generated frames.
        mhw::antilag2::mark_end_of_frame(g_fg.swapchain);

        if (valid) {
            if (!configure_fg(g_fg, true)) {
                g_fg.failed = true;
                configure_fg(g_fg, false);
                g_fg.status = "FSR FG: configure failed before Present";
                return false;
            }
            g_fg.status = g_fg.version_name + ": Active (2x, HUD-less)";
        } else if (g_fg.configured_enabled && !configure_fg(g_fg, false)) {
            g_fg.failed = true;
            g_fg.status = "FSR FG: disable failed before Present";
            return false;
        } else if (!g_fg.failed) {
            g_fg.reset = true;
            g_fg.status = g_fg.version_name + (enabled ? ": Waiting for scene" : ": Off");
        }
        return true;
    } catch (...) {
        return false;
    }
}

void after_present(UINT flags) noexcept {
    if (flags & DXGI_PRESENT_TEST) return;
    std::lock_guard lock(g_fg.mutex);
    if (!g_fg.routed.load(std::memory_order_acquire)) return;
    g_fg.presents_pending = true;
    ++g_fg.frame_id;
}

SwapchainAccess::SwapchainAccess(bool fidelityfx) noexcept : locked_(fidelityfx) {
    if (locked_) g_fg.mutex.lock();
}

SwapchainAccess::~SwapchainAccess() {
    if (locked_) g_fg.mutex.unlock();
}

bool before_resize() noexcept {
    std::lock_guard lock(g_fg.mutex);
    return !g_fg.routed.load(std::memory_order_acquire) || release_fg_context(g_fg);
}

void after_resize(unsigned width, unsigned height, DXGI_FORMAT format) noexcept {
    std::lock_guard lock(g_fg.mutex);
    if (!g_fg.routed.load(std::memory_order_acquire)) return;
    g_fg.chain_w = width;
    g_fg.chain_h = height;
    g_fg.chain_fmt = format;
}

std::string provider_name() {
    std::lock_guard lock(g_fg.mutex);
    return g_fg.version_name;
}

std::string status_text() {
    std::lock_guard lock(g_fg.mutex);
    return g_fg.status;
}

} // namespace mhw::fsr3
