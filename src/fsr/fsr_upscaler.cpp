#include "fsr_upscaler.hpp"
#include "ffx_sdk2.hpp"
#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace mhw::fsr {
namespace {

struct RetiredCtx {
    ffxContext ctx{};
    std::uint64_t retire_frame{};
};

struct State {
    std::mutex mutex;
    const Sdk2 *rt{};
    ID3D12Device *device{};
    bool tried{};
    bool ready{};
    bool is_fsr4{};
    ffxContext ctx{};
    unsigned max_rw{}, max_rh{}, out_w{}, out_h{};
    std::uint64_t frame{};
    std::vector<RetiredCtx> retired;
    std::string name{"FSR"};
    std::string status{"FSR: not started"};
};

State g_sr;

void collect_retired(State &s, bool force) noexcept {
    if (!s.rt || !s.rt->destroy) return;
    for (std::size_t i = 0; i < s.retired.size();) {
        if (force || s.frame >= s.retired[i].retire_frame) {
            s.rt->destroy(&s.retired[i].ctx, nullptr);
            s.retired.erase(s.retired.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void retire_active(State &s, bool immediate) noexcept {
    if (s.ctx) {
        s.retired.push_back({s.ctx, immediate ? 0 : s.frame + 8});
        s.ctx = nullptr;
    }
    s.max_rw = s.max_rh = s.out_w = s.out_h = 0;
    if (immediate) collect_retired(s, true);
}

bool create_context(State &s, unsigned rw, unsigned rh, unsigned ow, unsigned oh) {
    retire_active(s, false);
    const unsigned mw = (std::max)(rw, ow);
    const unsigned mh = (std::max)(rh, oh);

    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED |
                 FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    desc.maxRenderSize = {mw, mh};
    desc.maxUpscaleSize = {ow, oh};

    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = s.device;
    desc.header.pNext = &backend.header;

    ffxCreateContextDescUpscaleVersion version{};
    version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    version.version = kUpscalerApiVersion;
    backend.header.pNext = &version.header;

    const ffxReturnCode_t r = s.rt->create(&s.ctx, &desc.header, nullptr);
    if (r != FFX_API_RETURN_OK || !s.ctx) {
        s.ctx = nullptr;
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "FSR: context creation failed (%s) %ux%u -> %ux%u", return_code_name(r), rw, rh,
                      ow, oh);
        s.status = buf;
        return false;
    }
    s.max_rw = mw;
    s.max_rh = mh;
    s.out_w = ow;
    s.out_h = oh;

    ffxQueryGetProviderVersion pv{};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (s.rt->query(&s.ctx, &pv.header) == FFX_API_RETURN_OK && pv.versionName) {
        s.name = pv.versionName;
        if (s.name.rfind("FSR", 0) != 0) s.name = "FSR " + s.name;
        s.is_fsr4 = pv.versionName[0] == '4';
    }
    return true;
}

} // namespace

bool upscaler_installed(const std::filesystem::path &mod_dir) noexcept {
    try {
        return sdk2_present(mod_dir, L"amd_fidelityfx_upscaler_dx12.dll");
    } catch (...) {
        return false;
    }
}

bool init_upscaler(ID3D12Device *device, const std::filesystem::path &mod_dir) noexcept {
    try {
        std::lock_guard lock(g_sr.mutex);
        if (g_sr.tried) return g_sr.ready;
        if (!device) return false;
        g_sr.tried = true;
        g_sr.device = device;
        g_sr.rt = &sdk2(mod_dir);
        if (!g_sr.rt->ok) {
            g_sr.status = "FSR: " + g_sr.rt->error;
            return false;
        }
        std::uint64_t count = 0;
        ffxQueryDescGetVersions v{};
        v.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        v.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        v.device = g_sr.device;
        v.outputCount = &count;
        ffxReturnCode_t r = g_sr.rt->query(nullptr, &v.header);
        std::vector<std::uint64_t> ids(count ? count : 1);
        std::vector<const char *> names(count ? count : 1);
        if (r == FFX_API_RETURN_OK && count && count < 64) {
            v.versionIds = ids.data();
            v.versionNames = names.data();
            r = g_sr.rt->query(nullptr, &v.header);
        }
        if (r != FFX_API_RETURN_OK || !count || count >= 64) {
            g_sr.status = std::string("FSR: no upscaler offered (") + return_code_name(r) + ")";
            return false;
        }
        g_sr.is_fsr4 = names[0] && names[0][0] == '4';
        if (names[0]) g_sr.name = std::string("FSR ") + names[0];
        g_sr.ready = true;
        g_sr.status = g_sr.name + ": ready";
        return true;
    } catch (...) {
        return false;
    }
}

bool upscaler_ready() noexcept {
    std::lock_guard lock(g_sr.mutex);
    return g_sr.ready;
}

bool evaluate_upscaler(const UpscaleInputs &in) noexcept {
    try {
        std::lock_guard lock(g_sr.mutex);
        if (!g_sr.ready || !in.list || !in.color || !in.depth || !in.motion || !in.output || !in.render_w ||
            !in.render_h || !in.output_w || !in.output_h)
            return false;

        ++g_sr.frame;
        collect_retired(g_sr, false);

        const bool fresh = !g_sr.ctx || in.render_w > g_sr.max_rw || in.render_h > g_sr.max_rh ||
                           in.output_w != g_sr.out_w || in.output_h != g_sr.out_h;
        if (fresh && !create_context(g_sr, in.render_w, in.render_h, in.output_w, in.output_h)) return false;

        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = in.list;
        d.color = ffxApiGetResourceDX12(in.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.depth = ffxApiGetResourceDX12(in.depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.motionVectors = ffxApiGetResourceDX12(in.motion, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.exposure = ffxApiGetResourceDX12(nullptr, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.reactive = ffxApiGetResourceDX12(nullptr, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.transparencyAndComposition = ffxApiGetResourceDX12(nullptr, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.output = ffxApiGetResourceDX12(in.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = {in.jitter_x, in.jitter_y};
        d.motionVectorScale = {1.0f, 1.0f};
        d.renderSize = {in.render_w, in.render_h};
        d.upscaleSize = {in.output_w, in.output_h};
        d.enableSharpening = false; // RCAS sharpens afterwards
        d.sharpness = 0.0f;
        d.frameTimeDelta = (in.frame_ms > 0.5f && in.frame_ms < 200.0f) ? in.frame_ms : 16.6667f;
        d.preExposure = 1.0f;
        d.reset = in.reset || fresh;
        // Reversed-Z convention (FSR 4 / FSR 3.1): cameraNear = far plane, cameraFar = near plane.
        // MHW scene coordinates are in centimeters (near ~16 cm, far ~300000 cm).
        d.cameraNear = 3000.0f;
        d.cameraFar = 0.16f;
        d.cameraFovAngleVertical = 1.0f;
        d.viewSpaceToMetersFactor = 1.0f;
        d.flags = 0;

        const ffxReturnCode_t r = g_sr.rt->dispatch(&g_sr.ctx, &d.header);
        if (r != FFX_API_RETURN_OK) {
            char buf[128]{};
            std::snprintf(buf, sizeof(buf), "FSR: dispatch failed (%s)", return_code_name(r));
            g_sr.status = buf;
            return false;
        }
        char buf[160]{};
        std::snprintf(buf, sizeof(buf), "%s: %ux%u -> %ux%u", g_sr.name.c_str(), in.render_w, in.render_h, in.output_w,
                      in.output_h);
        g_sr.status = buf;
        return true;
    } catch (...) {
        return false;
    }
}

void reset_upscaler() noexcept {
    std::lock_guard lock(g_sr.mutex);
    retire_active(g_sr, true);
}

std::string upscaler_name() {
    std::lock_guard lock(g_sr.mutex);
    return g_sr.name;
}

std::string upscaler_status() {
    std::lock_guard lock(g_sr.mutex);
    return g_sr.status;
}

bool upscaler_is_fsr4() noexcept {
    std::lock_guard lock(g_sr.mutex);
    return g_sr.is_fsr4;
}

} // namespace mhw::fsr
