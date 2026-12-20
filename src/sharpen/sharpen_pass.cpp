#include "sharpen_pass.hpp"
#include "../common/require.hpp"
#include <d3dcompiler.h>
#include <cstring>
#include <stdexcept>
#include <string>

namespace mhw::sharpen {
namespace {
using Microsoft::WRL::ComPtr;

// FidelityFX RCAS (Robust Contrast Adaptive Sharpening) compute shader on the
// HUD-free final scene target T (R11G11B10_FLOAT, linear):
// - SDR: IEC 61966-2-1 (sRGB) encode/decode.
// - HDR10 (RCAS_HDR_MODE == 2): BT.709 -> BT.2020 + ST.2084 PQ encode/decode.
// The store adds RCAS's decoded delta back to the original linear texel so
// unchanged pixels stay bit-exact and SDR values > 1.0 are preserved.
struct RcasParams {
    std::uint32_t width{};
    std::uint32_t height{};
    float sharpness{};
    float white{};
    float inv_white{};
};
constexpr unsigned rcas_constant_count = sizeof(RcasParams) / 4;
constexpr unsigned rcas_group_xy = 8;

constexpr char rcas_shader[] = R"(
cbuffer cb : register(b0) {
    uint kWidth;
    uint kHeight;
    float kSharpness;
    float kWhite;
    float kInvWhite;
};
Texture2D<float4> in_texture : register(t0);
RWTexture2D<float3> out_texture : register(u0);

#if RCAS_HDR_MODE == 2
static const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0, c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0,
                   c3 = 2392.0 / 128.0;
static const float3x3 to_2020 = {0.627404, 0.329282, 0.043314, 0.069097, 0.919540, 0.011361,
                                 0.016392, 0.088013, 0.895595};
static const float3x3 from_2020 = {1.660490360, -0.587639061, -0.072852475, -0.124549969, 1.132899890, -0.008347655,
                                   -0.018151890, -0.100578206, 1.118729895};
float3 mhw_encode(float3 t) {
    float3 p = pow(saturate(mul(to_2020, max(t, 0.0)) * (kWhite * 0.0001)), m1);
    return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}
float3 mhw_decode(float3 e) {
    float3 p = pow(saturate(e), 1.0 / m2);
    float3 n = pow(max(p - c1, 0.0) / max(c2 - c3 * p, 1e-6), 1.0 / m1);
    return max(mul(from_2020, n * (10000.0 * kInvWhite)), 0.0);
}
#else
float3 mhw_encode(float3 t) {
    float3 c = saturate(t);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
float3 mhw_decode(float3 e) {
    float3 c = saturate(e);
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
#endif

float3 load_encoded(int2 p) {
    int2 c = clamp(p, int2(0, 0), int2(int(kWidth) - 1, int(kHeight) - 1));
    return mhw_encode(in_texture.Load(int3(c, 0)).rgb);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kWidth || dtid.y >= kHeight) return;
    int2 pos = int2(dtid.xy);

    // 5-tap cross:
    //     b
    //   d e f
    //     h
    float3 raw_e = in_texture.Load(int3(pos, 0)).rgb;
    float3 e = mhw_encode(raw_e);
    float3 b = load_encoded(pos + int2(0, -1));
    float3 d = load_encoded(pos + int2(-1, 0));
    float3 f = load_encoded(pos + int2(1, 0));
    float3 h = load_encoded(pos + int2(0, 1));

    // Luma approximation (2*G + R + B) * 0.25
    float bL = b.g * 0.5 + (b.r + b.b) * 0.25;
    float dL = d.g * 0.5 + (d.r + d.b) * 0.25;
    float eL = e.g * 0.5 + (e.r + e.b) * 0.25;
    float fL = f.g * 0.5 + (f.r + f.b) * 0.25;
    float hL = h.g * 0.5 + (h.r + h.b) * 0.25;

    // Noise detection (suppress sharpening on noisy high-frequency pixels)
    float nz = 0.25 * (bL + dL + fL + hL) - eL;
    float rangeL = max(max(max(bL, dL), max(fL, hL)), eL) - min(min(min(bL, dL), min(fL, hL)), eL);
    nz = saturate(abs(nz) / max(rangeL, 1e-5));
    nz = -0.5 * nz + 1.0;

    // Min and max of ring per channel
    float3 mn4 = min(min(b, d), min(f, h));
    float3 mx4 = max(max(b, d), max(f, h));

    // Limiters to avoid clipping and haloing (FSR_RCAS_LIMIT = 0.1875)
    float3 hitMin = min(mn4, e) / max(4.0 * mx4, 1e-6);
    float3 hitMax = (1.0 - max(mx4, e)) / max(4.0 * (1.0 - mn4), 1e-6);
    float3 lobeRGB = max(-hitMin, -hitMax);
    float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * kSharpness * nz;

    float3 sharpened = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    float3 result = max(raw_e + (mhw_decode(sharpened) - mhw_decode(e)), 0.0);
    out_texture[dtid.xy] = result;
}
)";

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}
} // namespace

ComPtr<ID3DBlob> SharpenPass::compile(bool hdr) {
    const D3D_SHADER_MACRO macros[]{{"RCAS_HDR_MODE", hdr ? "2" : "0"}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> code, errors;
    const auto compiled = D3DCompile(rcas_shader, sizeof(rcas_shader) - 1, hdr ? "mhw_rcas_hdr" : "mhw_rcas", macros,
                                     nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(compiled))
        throw std::runtime_error(
            errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize())
                   : "rcas shader compile");
    return code;
}

SharpenPass::SharpenPass(ID3D12Device *device) : device_(device) {
    require(device, "sharpen device");
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
    hr(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)), "sharpen format query");
    require((support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) &&
                (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE),
            "sharpen typed store");

    D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
                                    {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, rcas_constant_count};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {2, ranges};
    const D3D12_ROOT_SIGNATURE_DESC desc{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> signature, errors;
    hr(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors), "sharpen root");
    hr(device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root_)),
       "sharpen root");
    for (unsigned hdr = 0; hdr < 2; ++hdr) {
        const auto code = compile(hdr != 0);
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root_.Get();
        pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        hr(device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pipelines_[hdr])), "sharpen pipeline");
    }
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * cached_scenes,
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    hr(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_)), "sharpen descriptors");
    heap_->SetName(L"mhw-sharpen-descriptors");
    step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

SharpenPass::Result SharpenPass::record(ID3D12GraphicsCommandList *list, ID3D12Resource *scene,
                                        D3D12_RESOURCE_STATES scene_state, const Constants &constants, bool hdr) {
    require(list && scene, "sharpen arguments");
    const auto s = scene->GetDesc();
    if (s.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || s.Format != format || s.MipLevels != 1 ||
        s.DepthOrArraySize != 1 || s.SampleDesc.Count != 1 || !s.Width || !s.Height || s.Width > 16384 ||
        s.Height > 16384 || (s.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
        constants.nis.kInputViewportWidth != s.Width || constants.nis.kInputViewportHeight != s.Height)
        return Result::layout;
    if (!scratch_) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = s.Width;
        desc.Height = s.Height;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        hr(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                            nullptr, IID_PPV_ARGS(&scratch_)),
           "sharpen scratch");
        scratch_->SetName(L"mhw-sharpen-scratch");
    }
    const auto c = scratch_->GetDesc();
    if (c.Width != s.Width || c.Height != s.Height) return Result::scratch;
    unsigned slot = cached_scenes;
    for (unsigned i = 0; i < cached_scenes && slot == cached_scenes; ++i)
        if (scenes_[i].Get() == scene) slot = i;
    if (slot == cached_scenes) {
        for (unsigned i = 0; i < cached_scenes && slot == cached_scenes; ++i)
            if (!scenes_[i]) slot = i;
        if (slot == cached_scenes) return Result::cache_full;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap_->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(2) * slot * step_;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(scene, &srv, cpu);
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = format;
        uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device_->CreateUnorderedAccessView(scratch_.Get(), nullptr, &uav, {cpu.ptr + step_});
        scenes_[slot] = scene;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = heap_->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += UINT64(2) * slot * step_;

    const RcasParams params{
        static_cast<std::uint32_t>(s.Width),
        s.Height,
        constants.rcas_sharpness,
        constants.nis.reserved0,
        constants.nis.reserved1,
    };

    constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    if (scene_state != read) {
        const auto in = transition(scene, scene_state, read);
        list->ResourceBarrier(1, &in);
    }
    ID3D12DescriptorHeap *heaps[]{heap_.Get()};
    list->SetDescriptorHeaps(1, heaps);
    list->SetComputeRootSignature(root_.Get());
    list->SetPipelineState(pipelines_[hdr ? 1 : 0].Get());
    list->SetComputeRoot32BitConstants(0, rcas_constant_count, &params, 0);
    list->SetComputeRootDescriptorTable(1, gpu);
    list->Dispatch(static_cast<UINT>((s.Width + rcas_group_xy - 1) / rcas_group_xy),
                   (s.Height + rcas_group_xy - 1) / rcas_group_xy, 1);
    D3D12_RESOURCE_BARRIER copy[2]{
        transition(scene, read, D3D12_RESOURCE_STATE_COPY_DEST),
        transition(scratch_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE)};
    list->ResourceBarrier(2, copy);
    list->CopyResource(scene, scratch_.Get());
    D3D12_RESOURCE_BARRIER after[2]{
        transition(scratch_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        transition(scene, D3D12_RESOURCE_STATE_COPY_DEST, scene_state)};
    list->ResourceBarrier(scene_state == D3D12_RESOURCE_STATE_COPY_DEST ? 1U : 2U, after);
    return Result::recorded;
}

void SharpenPass::reset() noexcept {
    scratch_.Reset();
    for (auto &s : scenes_) s.Reset();
}

} // namespace mhw::sharpen
