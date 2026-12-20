#include "dlss5.hpp"
#include "nr_params.hpp"
#include "../sharpen/sharpen_config.hpp"
#include "../common/require.hpp"
#include "../temporal_present/bindings.hpp"
#include "../temporal_present/observer.hpp"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace mhw::neural {
namespace {
using Microsoft::WRL::ComPtr;

constexpr unsigned long long kNrAppId = 0x0876232CULL;
constexpr int kNrFeature = 18;
constexpr int kNgxOk = 1;
constexpr DXGI_FORMAT kSceneFormat = DXGI_FORMAT_R11G11B10_FLOAT;
constexpr DXGI_FORMAT kFilterFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr unsigned kMaxPasses = 5;
constexpr unsigned kRingSets = 32;
constexpr unsigned kDescriptorsPerSet = 8;

using NgxHandle = void;
using PfnInitExt = int(__cdecl *)(unsigned long long, const wchar_t *, ID3D12Device *, int, const void *);
using PfnCreate = int(__cdecl *)(ID3D12GraphicsCommandList *, int, void *, NgxHandle **);
using PfnEvaluate = int(__cdecl *)(ID3D12GraphicsCommandList *, const NgxHandle *, const void *, void *);
using PfnRelease = int(__cdecl *)(NgxHandle *);
using PfnGetModuleFileNameW = DWORD(WINAPI *)(HMODULE, LPWSTR, DWORD);

std::atomic<HMODULE> g_self_module{};
std::atomic<PfnGetModuleFileNameW> g_orig_gmfn{};

DWORD WINAPI nr_get_module_filename_w(HMODULE m, LPWSTR out, DWORD size) {
    if (m && m == g_self_module.load(std::memory_order_acquire)) {
        static constexpr wchar_t kName[] = L"nvngx.dll";
        constexpr DWORD len = static_cast<DWORD>(std::size(kName) - 1);
        if (!out || !size) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        if (size <= len) {
            std::memcpy(out, kName, (size - 1) * sizeof(wchar_t));
            out[size - 1] = L'\0';
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return size;
        }
        std::memcpy(out, kName, sizeof(kName));
        return len;
    }
    if (const auto orig = g_orig_gmfn.load(std::memory_order_acquire)) return orig(m, out, size);
    SetLastError(ERROR_INVALID_FUNCTION);
    return 0;
}

void **find_import_slot(HMODULE mod, const char *fn) noexcept {
    auto *base = reinterpret_cast<std::uint8_t *>(mod);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return nullptr;
    const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const DWORD img = nt->OptionalHeader.SizeOfImage;
    if (!dir.VirtualAddress || dir.VirtualAddress >= img) return nullptr;
    for (auto *d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); d->Name; ++d) {
        if (d->Name >= img || !d->FirstThunk || !d->OriginalFirstThunk) continue;
        const char *lib = reinterpret_cast<const char *>(base + d->Name);
        if (_stricmp(lib, "KERNEL32.dll") && _strnicmp(lib, "api-ms-win-core-libraryloader-", 30)) continue;
        auto *names = reinterpret_cast<IMAGE_THUNK_DATA64 *>(base + d->OriginalFirstThunk);
        auto *addrs = reinterpret_cast<IMAGE_THUNK_DATA64 *>(base + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++addrs) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal) || names->u1.AddressOfData >= img) continue;
            const auto *imp = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
            if (!std::strcmp(imp->Name, fn)) return reinterpret_cast<void **>(&addrs->u1.Function);
        }
    }
    return nullptr;
}

// Compute shaders for DLSS 5: encode (100% or bilinear downsampled), full-res
// delta apply, and scaled delta + bilinear upscale apply (SDR sRGB & HDR10 PQ).
struct ShaderCB {
    std::uint32_t out_w{};
    std::uint32_t out_h{};
    std::uint32_t src_w{};
    std::uint32_t src_h{};
    float white{};
    float inv_white{};
    float boost{};
    float color_strength{};
    float exposure{};
    float inv_exposure{};
};
constexpr unsigned kCbDwords = sizeof(ShaderCB) / 4;

constexpr char kNrShader[] = R"(
cbuffer cb : register(b0) {
    uint kOutW;
    uint kOutH;
    uint kSrcW;
    uint kSrcH;
    float kWhite;
    float kInvWhite;
    float kBoost;
    float kColorStrength;
    float kExposure;
    float kInvExposure;
};
SamplerState sampLinear : register(s0);
Texture2D<float4> tex0 : register(t0);
Texture2D<float4> tex1 : register(t1);
Texture2D<float4> tex2 : register(t2);
RWTexture2D<float4> uav0 : register(u0);

#if NR_HDR_MODE == 2
static const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0, c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0,
                   c3 = 2392.0 / 128.0;
static const float3x3 to_2020 = {0.627404, 0.329282, 0.043314, 0.069097, 0.919540, 0.011361,
                                 0.016392, 0.088013, 0.895595};
static const float3x3 from_2020 = {1.660490360, -0.587639061, -0.072852475, -0.124549969, 1.132899890, -0.008347655,
                                   -0.018151890, -0.100578206, 1.118729895};
float3 encode_rgb(float3 t) {
    float3 p = pow(saturate(mul(to_2020, max(t, 0.0)) * (kWhite * 0.0001)), m1);
    return pow((c1 + c2 * p) / (1.0 + c3 * p), m2);
}
float3 decode_rgb(float3 e) {
    float3 p = pow(saturate(e), 1.0 / m2);
    float3 n = pow(max(p - c1, 0.0) / max(c2 - c3 * p, 1e-6), 1.0 / m1);
    return max(mul(from_2020, n * (10000.0 * kInvWhite)), 0.0);
}
#else
float3 encode_rgb(float3 t) {
    float3 c = saturate(t);
    return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
float3 decode_rgb(float3 e) {
    float3 c = saturate(e);
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
#endif

float3 delta_change(float3 enc_out, float3 enc_in) {
    float3 d = enc_out - enc_in;
    float dl = dot(d, float3(0.2126, 0.7152, 0.0722));
    d = lerp(float3(dl, dl, dl), d, saturate(kColorStrength)) * kBoost;
    return all(d == d) ? clamp(d, -1.0, 1.0) : float3(0, 0, 0);
}

// 1) Encode (with fused bilinear downsample when kOutW != kSrcW)
[numthreads(8, 8, 1)]
void encode_main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kOutW || dtid.y >= kOutH) return;
    float3 raw;
    if (kOutW == kSrcW && kOutH == kSrcH) {
        raw = tex0.Load(int3(dtid.xy, 0)).rgb;
    } else {
        float2 uv = (float2(dtid.xy) + 0.5) / float2(kOutW, kOutH);
        raw = tex0.SampleLevel(sampLinear, uv, 0).rgb;
    }
    uav0[dtid.xy] = float4(encode_rgb(max(raw * kExposure, 0.0)), 1.0);
}

// 2) Full-resolution delta apply (100% filter scale):
//    tex0 = original linear scene, tex1 = encoded input, tex2 = DLSS 5 output
[numthreads(8, 8, 1)]
void apply_full_main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kOutW || dtid.y >= kOutH) return;
    float3 raw = tex0.Load(int3(dtid.xy, 0)).rgb;
    float3 enc_in = tex1.Load(int3(dtid.xy, 0)).rgb;
    float3 enc_out = tex2.Load(int3(dtid.xy, 0)).rgb;
    float3 mod = saturate(enc_in + delta_change(enc_out, enc_in));
    float3 res = max(raw + (decode_rgb(mod) - decode_rgb(enc_in)) * kInvExposure, 0.0);
    uav0[dtid.xy] = float4(res, 1.0);
}

// 3) Per-pixel encoded delta at filter resolution (scale < 100%):
//    tex0 = encoded input, tex1 = DLSS 5 output -> uav0 = signed delta
[numthreads(8, 8, 1)]
void ratio_main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kOutW || dtid.y >= kOutH) return;
    float3 enc_in = tex0.Load(int3(dtid.xy, 0)).rgb;
    float3 enc_out = tex1.Load(int3(dtid.xy, 0)).rgb;
    uav0[dtid.xy] = float4(delta_change(enc_out, enc_in), 1.0);
}

// 4) Upscaled delta apply at full resolution (scale < 100%):
//    tex0 = original linear scene, tex1 = signed delta -> uav0 = filtered scene
[numthreads(8, 8, 1)]
void apply_scaled_main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kOutW || dtid.y >= kOutH) return;
    float3 raw = tex0.Load(int3(dtid.xy, 0)).rgb;
    float2 uv = (float2(dtid.xy) + 0.5) / float2(kOutW, kOutH);
    float3 d = tex1.SampleLevel(sampLinear, uv, 0).rgb;
    d = all(d == d) ? d : float3(0, 0, 0);
    float3 enc = encode_rgb(max(raw * kExposure, 0.0));
    float3 mod = saturate(enc + d);
    float3 res = max(raw + (decode_rgb(mod) - decode_rgb(enc)) * kInvExposure, 0.0);
    uav0[dtid.xy] = float4(res, 1.0);
}
)";

enum PsoKind { kPsoEncode = 0, kPsoApplyFull, kPsoRatio, kPsoApplyScaled, kPsoCount };
constexpr const char *kPsoEntries[kPsoCount] = {"encode_main", "apply_full_main", "ratio_main", "apply_scaled_main"};

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return b;
}

struct TrashItem {
    ComPtr<ID3D12Resource> res;
    NgxHandle *feat{};
    NrParams *params{};
    std::uint64_t retire_frame{};
};

struct Runtime {
    std::mutex mutex;
    Settings cfg;
    ID3D12Device *device{};
    std::filesystem::path mod_folder;

    // DLL
    bool dll_tried{};
    bool dll_ready{};
    HMODULE dll{};
    PfnInitExt init_ext{};
    PfnCreate create_feat{};
    PfnEvaluate eval_feat{};
    PfnRelease release_feat{};

    // GPU pipelines
    bool gpu_tried{};
    bool gpu_ready{};
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso[2][kPsoCount]; // [hdr][kind]
    ComPtr<ID3D12DescriptorHeap> heap;
    UINT step{};
    unsigned ring_next{};

    // Textures
    unsigned full_w{}, full_h{};
    unsigned filter_w{}, filter_h{};
    ComPtr<ID3D12Resource> tex_in;
    ComPtr<ID3D12Resource> tex_out;
    ComPtr<ID3D12Resource> tex_ping;
    ComPtr<ID3D12Resource> tex_ratio;
    ComPtr<ID3D12Resource> tex_scratch; // full_w x full_h R11G11B10_FLOAT

    // Features (multi-layer 1..5)
    std::array<NgxHandle *, kMaxPasses> feats{};
    std::array<NrParams *, kMaxPasses> params{};
    Settings active_cfg{};
    int active_passes{};
    std::uint64_t eval_count{};
    std::uint64_t last_frame{};

    std::vector<TrashItem> trash;
    std::string status{"Off"};
};

Runtime g_rt;

void set_status(Runtime &rt, std::string msg) {
    rt.status = std::move(msg);
}

ComPtr<ID3D12Resource> make_tex(ID3D12Device *dev, unsigned w, unsigned h, DXGI_FORMAT fmt,
                                D3D12_RESOURCE_STATES initial) {
    D3D12_HEAP_PROPERTIES hp{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = fmt;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> r;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initial, nullptr, IID_PPV_ARGS(&r))))
        return {};
    return r;
}

void collect_trash(Runtime &rt, std::uint64_t frame, bool force) {
    auto it = rt.trash.begin();
    while (it != rt.trash.end()) {
        if (force || frame >= it->retire_frame) {
            if (it->feat && rt.release_feat) rt.release_feat(it->feat);
            delete it->params;
            it = rt.trash.erase(it);
        } else {
            ++it;
        }
    }
}

void drop_features(Runtime &rt, std::uint64_t frame, bool immediate) {
    for (unsigned i = 0; i < kMaxPasses; ++i) {
        if (rt.feats[i] || rt.params[i]) {
            rt.trash.push_back({{}, rt.feats[i], rt.params[i], immediate ? 0 : frame + 8});
            rt.feats[i] = nullptr;
            rt.params[i] = nullptr;
        }
    }
    rt.active_passes = 0;
    if (immediate) collect_trash(rt, frame, true);
}

void drop_textures(Runtime &rt, std::uint64_t frame, bool immediate) {
    drop_features(rt, frame, immediate);
    auto retire = [&](ComPtr<ID3D12Resource> &r) {
        if (r) {
            rt.trash.push_back({std::move(r), nullptr, nullptr, immediate ? 0 : frame + 8});
            r.Reset();
        }
    };
    retire(rt.tex_in);
    retire(rt.tex_out);
    retire(rt.tex_ping);
    retire(rt.tex_ratio);
    retire(rt.tex_scratch);
    rt.full_w = rt.full_h = rt.filter_w = rt.filter_h = 0;
    if (immediate) collect_trash(rt, frame, true);
}

bool load_dll(Runtime &rt) {
    if (rt.dll_ready) return true;
    if (rt.dll_tried || !rt.device) return false;
    rt.dll_tried = true;

    std::filesystem::path found;
    for (const auto &candidate : {rt.mod_folder / L"dlss5" / L"nvngx_dlssnr.dll", rt.mod_folder / L"nvngx_dlssnr.dll"}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            found = candidate;
            break;
        }
    }
    if (found.empty()) {
        set_status(rt, "nvngx_dlssnr.dll missing (put in mhw_dlss\\dlss5\\)");
        return false;
    }

    rt.dll = LoadLibraryExW(found.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!rt.dll) {
        set_status(rt, "Failed to load nvngx_dlssnr.dll");
        return false;
    }
#pragma warning(push)
#pragma warning(disable : 4191)
    rt.init_ext = reinterpret_cast<PfnInitExt>(GetProcAddress(rt.dll, "NVSDK_NGX_D3D12_Init_Ext"));
    rt.create_feat = reinterpret_cast<PfnCreate>(GetProcAddress(rt.dll, "NVSDK_NGX_D3D12_CreateFeature"));
    rt.eval_feat = reinterpret_cast<PfnEvaluate>(GetProcAddress(rt.dll, "NVSDK_NGX_D3D12_EvaluateFeature"));
    rt.release_feat = reinterpret_cast<PfnRelease>(GetProcAddress(rt.dll, "NVSDK_NGX_D3D12_ReleaseFeature"));
#pragma warning(pop)
    if (!rt.init_ext || !rt.create_feat || !rt.eval_feat || !rt.release_feat) {
        set_status(rt, "Invalid nvngx_dlssnr.dll exports");
        return false;
    }

    HMODULE self{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&nr_get_module_filename_w), &self);
    void **slot = find_import_slot(rt.dll, "GetModuleFileNameW");
    if (!self || !slot) {
        set_status(rt, "nvngx_dlssnr.dll IAT patch unavailable");
        return false;
    }
    g_self_module.store(self, std::memory_order_release);
    DWORD old{};
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) {
        set_status(rt, "nvngx_dlssnr.dll IAT protect failed");
        return false;
    }
    g_orig_gmfn.store(reinterpret_cast<PfnGetModuleFileNameW>(*slot), std::memory_order_release);
    *slot = reinterpret_cast<void *>(&nr_get_module_filename_w);
    VirtualProtect(slot, sizeof(void *), old, &old);

    const std::wstring dir = found.parent_path().wstring();
    const int res = rt.init_ext(kNrAppId, dir.c_str(), rt.device, 0x15, nullptr);
    if (res != kNgxOk) {
        set_status(rt, "nvngx_dlssnr Init_Ext failed (" + std::to_string(res) + ")");
        return false;
    }
    rt.dll_ready = true;
    set_status(rt, "Ready");
    return true;
}

bool ensure_gpu(Runtime &rt) {
    if (rt.gpu_ready) return true;
    if (rt.gpu_tried || !rt.device) return false;
    rt.gpu_tried = true;

    D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0},
                                    {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 3}};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = {0, 0, kCbDwords};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {2, ranges};
    D3D12_STATIC_SAMPLER_DESC samp{};
    samp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samp.MaxLOD = D3D12_FLOAT32_MAX;
    const D3D12_ROOT_SIGNATURE_DESC rsd{2, params, 1, &samp, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> sig, err;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(rt.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rt.root)))) {
        set_status(rt, "DLSS 5 root signature failed");
        return false;
    }

    for (unsigned hdr = 0; hdr < 2; ++hdr) {
        const D3D_SHADER_MACRO macros[]{{"NR_HDR_MODE", hdr ? "2" : "0"}, {nullptr, nullptr}};
        for (unsigned k = 0; k < kPsoCount; ++k) {
            ComPtr<ID3DBlob> code, cerr;
            if (FAILED(D3DCompile(kNrShader, sizeof(kNrShader) - 1, "mhw_dlss5", macros, nullptr, kPsoEntries[k],
                                  "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &cerr))) {
                set_status(rt, "DLSS 5 shader compile failed");
                return false;
            }
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = rt.root.Get();
            pd.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            if (FAILED(rt.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&rt.pso[hdr][k])))) {
                set_status(rt, "DLSS 5 PSO creation failed");
                return false;
            }
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kRingSets * kDescriptorsPerSet,
                                  D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    if (FAILED(rt.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rt.heap)))) {
        set_status(rt, "DLSS 5 descriptor heap failed");
        return false;
    }
    rt.step = rt.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rt.gpu_ready = true;
    return true;
}

template <class P> void write_tuning(P *p, const Settings &s) {
    p->set_i("DLSSNR.Enabled", 1);
    p->set_i("DLSSNR.Style", std::clamp(s.style, 0, 2));
    p->set_f("DLSSNR.Intensity", std::clamp(s.intensity, 0.0f, 1.0f));
    p->set_f("DLSSNR.LocalToneStrength", std::clamp(s.local_tone, 0.0f, 2.0f));
    p->set_f("DLSSNR.LocalStructureStrength", std::clamp(s.local_struct, 0.0f, 2.0f));
    p->set_f("DLSSNR.SkinStructureStrength", std::clamp(s.skin, 0.0f, 2.0f));
    p->set_i("DLSSNR.UseAutoMask", s.auto_mask ? 1 : 0);
    p->set_i("DLSSNR.UICorrection", 0);
}

bool settings_match(const Settings &a, const Settings &b) noexcept {
    return a.style == b.style && a.preset == b.preset && a.passes == b.passes && a.scale == b.scale &&
           a.auto_mask == b.auto_mask && std::fabs(a.intensity - b.intensity) < 1e-4f &&
           std::fabs(a.local_tone - b.local_tone) < 1e-4f && std::fabs(a.local_struct - b.local_struct) < 1e-4f &&
           std::fabs(a.skin - b.skin) < 1e-4f;
}

bool ensure_resources_and_features(Runtime &rt, ID3D12GraphicsCommandList *list, unsigned fw, unsigned fh,
                                   const Settings &s, std::uint64_t frame) {
    const unsigned pct = std::clamp(s.scale, 50U, 100U);
    unsigned w = pct == 100 ? fw : ((fw * pct / 100U + 4U) & ~7U);
    unsigned h = pct == 100 ? fh : ((fh * pct / 100U + 4U) & ~7U);
    w = std::clamp(w, 64U, fw);
    h = std::clamp(h, 64U, fh);
    const bool scaled = (w != fw || h != fh);
    const int passes = std::clamp(s.passes, 1, static_cast<int>(kMaxPasses));

    if (rt.full_w != fw || rt.full_h != fh || rt.filter_w != w || rt.filter_h != h) {
        drop_textures(rt, frame, false);
        rt.tex_in = make_tex(rt.device, w, h, kFilterFormat, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        rt.tex_out = make_tex(rt.device, w, h, kFilterFormat, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        rt.tex_scratch = make_tex(rt.device, fw, fh, kSceneFormat, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (scaled) rt.tex_ratio = make_tex(rt.device, w, h, kFilterFormat, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (!rt.tex_in || !rt.tex_out || !rt.tex_scratch || (scaled && !rt.tex_ratio)) {
            drop_textures(rt, frame, false);
            set_status(rt, "DLSS 5 texture allocation failed");
            return false;
        }
        rt.full_w = fw;
        rt.full_h = fh;
        rt.filter_w = w;
        rt.filter_h = h;
    }

    if (passes > 1 && !rt.tex_ping) {
        rt.tex_ping = make_tex(rt.device, w, h, kFilterFormat, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (!rt.tex_ping) {
            set_status(rt, "DLSS 5 ping texture allocation failed");
            return false;
        }
    }

    if (rt.active_passes == passes && rt.feats[0] && settings_match(rt.active_cfg, s)) return true;

    drop_features(rt, frame, false);
    for (int i = 0; i < passes; ++i) {
        NrParams *p = new_nr_params();
        p->set_ui("DLSSNR.Width", w);
        p->set_ui("DLSSNR.Height", h);
        p->set_f("DLSSNR.ScalingRatio", 1.0f);
        p->set_i("DLSSNR.Hint.Render.Preset", std::clamp(s.preset, 0, 4));
        p->set_ui("Width", w);
        p->set_ui("Height", h);
        p->set_i("PerfQualityValue", 2);
        p->set_ui("CreationNodeMask", 1);
        p->set_ui("VisibilityNodeMask", 1);
        write_tuning(p, s);
        NgxHandle *hfeat{};
        const int r = rt.create_feat(list, kNrFeature, p, &hfeat);
        if (r != kNgxOk || !hfeat) {
            delete p;
            drop_features(rt, frame, false);
            set_status(rt, "DLSS 5 CreateFeature pass " + std::to_string(i + 1) + "/" + std::to_string(passes) +
                               " failed (" + std::to_string(r) + ")");
            return false;
        }
        rt.feats[static_cast<std::size_t>(i)] = hfeat;
        rt.params[static_cast<std::size_t>(i)] = p;
    }
    rt.active_cfg = s;
    rt.active_passes = passes;
    set_status(rt, "Active (" + std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(passes) + "x pass)");
    return true;
}

D3D12_GPU_DESCRIPTOR_HANDLE bind_set(Runtime &rt, ID3D12Resource *s0, DXGI_FORMAT f0, ID3D12Resource *s1,
                                     DXGI_FORMAT f1, ID3D12Resource *s2, DXGI_FORMAT f2, ID3D12Resource *u0,
                                     DXGI_FORMAT fu) {
    const unsigned base = (rt.ring_next++ % kRingSets) * kDescriptorsPerSet;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = rt.heap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(base) * rt.step;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = rt.heap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += static_cast<UINT64>(base) * rt.step;

    auto mk_srv = [&](unsigned idx, ID3D12Resource *r, DXGI_FORMAT fmt) {
        if (!r) return;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = fmt;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        rt.device->CreateShaderResourceView(r, &sd, {cpu.ptr + static_cast<SIZE_T>(idx) * rt.step});
    };
    mk_srv(0, s0, f0);
    mk_srv(1, s1, f1);
    mk_srv(2, s2, f2);
    if (u0) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = fu;
        ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        rt.device->CreateUnorderedAccessView(u0, nullptr, &ud, {cpu.ptr + static_cast<SIZE_T>(3) * rt.step});
    }
    return gpu;
}

} // namespace

void configure(const Settings &s) noexcept {
    std::lock_guard lock(g_rt.mutex);
    g_rt.cfg = s;
    if (!s.enabled && g_rt.dll_ready) g_rt.status = "Off";
}

Settings current_settings() noexcept {
    std::lock_guard lock(g_rt.mutex);
    return g_rt.cfg;
}

bool enabled() noexcept {
    std::lock_guard lock(g_rt.mutex);
    return g_rt.cfg.enabled;
}

void prepare(ID3D12Device *device, const std::filesystem::path &mod_folder) noexcept {
    std::lock_guard lock(g_rt.mutex);
    g_rt.device = device;
    g_rt.mod_folder = mod_folder;
}

void reset() noexcept {
    std::lock_guard lock(g_rt.mutex);
    drop_textures(g_rt, g_rt.last_frame, true);
}

std::string status_text() {
    std::lock_guard lock(g_rt.mutex);
    return g_rt.status;
}

void record(ID3D12GraphicsCommandList *list, const temporal_present::Bindings &roots, ID3D12Resource *scene,
            D3D12_RESOURCE_STATES scene_state, ID3D12Resource *depth, ID3D12Resource *motion, unsigned render_w,
            unsigned render_h, mhw::sharpen::Hdr hdr, std::uint64_t frame) noexcept {
    if (!list || !scene || !depth || !motion || !render_w || !render_h) return;
    try {
        std::lock_guard lock(g_rt.mutex);
        if (!g_rt.cfg.enabled) return;
        if (!hdr.known) return;
        if (hdr.on && !mhw::sharpen::white_plausible(hdr.white)) return;

        g_rt.last_frame = frame;
        collect_trash(g_rt, frame, false);

        if (!load_dll(g_rt) || !ensure_gpu(g_rt)) return;

        const auto sd = scene->GetDesc();
        if (sd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || sd.Format != kSceneFormat || !sd.Width ||
            !sd.Height || sd.Width > 16384 || sd.Height > 16384)
            return;

        const unsigned fw = static_cast<unsigned>(sd.Width);
        const unsigned fh = sd.Height;
        const Settings s = g_rt.cfg;

        std::unique_ptr<temporal_present::RestoreBindings> restore;
        try {
            restore = std::make_unique<temporal_present::RestoreBindings>(list, roots, true, true);
        } catch (...) {
            return;
        }
        const auto restore_all = [&] {
            restore->apply();
            if (!roots.pipeline) temporal_present::observer::unset_injected_pipeline(list, roots);
        };

        if (!ensure_resources_and_features(g_rt, list, fw, fh, s, frame)) {
            restore_all();
            return;
        }

        const unsigned w = g_rt.filter_w;
        const unsigned h = g_rt.filter_h;
        const bool scaled = (w != fw || h != fh);
        const unsigned hdr_idx = hdr.on ? 1U : 0U;
        const float white = hdr.on ? hdr.white : 1.0f;
        const float inv_white = hdr.on ? 1.0f / hdr.white : 1.0f;
        const float boost = std::clamp(s.boost, 1.0f, 3.0f);
        const float color_strength = std::clamp(s.color_strength, 0.0f, 1.0f);
        const float exposure = std::clamp(s.exposure, 0.25f, 4.0f);
        const float inv_exposure = 1.0f / exposure;

        constexpr auto kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto kUav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

        // 1) Encode scene -> tex_in (with bilinear downsample when scaled)
        if (scene_state != kRead) {
            const auto b = transition(scene, scene_state, kRead);
            list->ResourceBarrier(1, &b);
        }
        ID3D12DescriptorHeap *heaps[]{g_rt.heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(g_rt.root.Get());
        list->SetPipelineState(g_rt.pso[hdr_idx][kPsoEncode].Get());
        ShaderCB cb{w, h, fw, fh, white, inv_white, boost, color_strength, exposure, inv_exposure};
        list->SetComputeRoot32BitConstants(0, kCbDwords, &cb, 0);
        list->SetComputeRootDescriptorTable(
            1, bind_set(g_rt, scene, kSceneFormat, nullptr, DXGI_FORMAT_UNKNOWN, nullptr, DXGI_FORMAT_UNKNOWN,
                        g_rt.tex_in.Get(), kFilterFormat));
        list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);

        {
            const auto b = transition(g_rt.tex_in.Get(), kUav, kRead);
            list->ResourceBarrier(1, &b);
        }

        // 2) Multi-layer DLSS 5 evaluation (1..5 passes, ping-ponging tex_ping / tex_out)
        const int passes = g_rt.active_passes;
        ID3D12Resource *pass_src = g_rt.tex_in.Get();
        int eval_res = kNgxOk;
        const bool is_reset = (g_rt.eval_count == 0);
        static constexpr const char *kRectKeys[4][4] = {
            {"DLSSNR.ColorSubrectBaseX", "DLSSNR.ColorSubrectBaseY", "DLSSNR.ColorSubrectWidth",
             "DLSSNR.ColorSubrectHeight"},
            {"DLSSNR.OutputSubrectBaseX", "DLSSNR.OutputSubrectBaseY", "DLSSNR.OutputSubrectWidth",
             "DLSSNR.OutputSubrectHeight"},
            {"DLSSNR.MVecSubrectBaseX", "DLSSNR.MVecSubrectBaseY", "DLSSNR.MVecSubrectWidth",
             "DLSSNR.MVecSubrectHeight"},
            {"DLSSNR.DepthSubrectBaseX", "DLSSNR.DepthSubrectBaseY", "DLSSNR.DepthSubrectWidth",
             "DLSSNR.DepthSubrectHeight"},
        };

        for (int k = 0; k < passes && eval_res == kNgxOk; ++k) {
            ID3D12Resource *pass_dst = ((passes - 1 - k) & 1) ? g_rt.tex_ping.Get() : g_rt.tex_out.Get();
            NrParams *p = g_rt.params[static_cast<std::size_t>(k)];
            NgxHandle *feat = g_rt.feats[static_cast<std::size_t>(k)];
            {
                auto batch = p->batch();
                batch.set_res("DLSSNR.Color", pass_src);
                batch.set_res("DLSSNR.Output", pass_dst);
                batch.set_res("DLSSNR.MVec", motion);
                batch.set_res("DLSSNR.Depth", depth);
                for (int r = 0; r < 4; ++r) {
                    const unsigned sw = r < 2 ? w : render_w;
                    const unsigned sh = r < 2 ? h : render_h;
                    batch.set_ui(kRectKeys[r][0], 0);
                    batch.set_ui(kRectKeys[r][1], 0);
                    batch.set_ui(kRectKeys[r][2], sw);
                    batch.set_ui(kRectKeys[r][3], sh);
                }
                batch.set_f("DLSSNR.MVecScaleX", 1.0f);
                batch.set_f("DLSSNR.MVecScaleY", 1.0f);
                batch.set_i("DLSSNR.DepthInverted", 1);
                batch.set_i("DLSSNR.Reset", is_reset ? 1 : 0);
                batch.set_i("DLSS.Indicator.Invert.X.Axis", 0);
                batch.set_i("DLSS.Indicator.Invert.Y.Axis", 0);
                write_tuning(&batch, s);
            }
            eval_res = g_rt.eval_feat(list, feat, p, nullptr);
            if (k + 1 < passes && eval_res == kNgxOk) {
                D3D12_RESOURCE_BARRIER bb[2]{};
                UINT bn = 0;
                bb[bn++] = transition(pass_dst, kUav, kRead);
                if (pass_src != g_rt.tex_in.Get()) bb[bn++] = transition(pass_src, kRead, kUav);
                list->ResourceBarrier(bn, bb);
                pass_src = pass_dst;
            }
        }

        if (pass_src != g_rt.tex_in.Get()) {
            const auto b = transition(pass_src, kRead, kUav);
            list->ResourceBarrier(1, &b);
        }

        // 3) Apply DLSS 5 result back to full-resolution scene via scratch + CopyResource
        if (eval_res == kNgxOk) {
            ++g_rt.eval_count;
            const auto b_out = transition(g_rt.tex_out.Get(), kUav, kRead);
            list->ResourceBarrier(1, &b_out);

            list->SetDescriptorHeaps(1, heaps);
            list->SetComputeRootSignature(g_rt.root.Get());

            if (!scaled) {
                list->SetPipelineState(g_rt.pso[hdr_idx][kPsoApplyFull].Get());
                ShaderCB acb{fw, fh, fw, fh, white, inv_white, boost, color_strength, exposure, inv_exposure};
                list->SetComputeRoot32BitConstants(0, kCbDwords, &acb, 0);
                list->SetComputeRootDescriptorTable(
                    1, bind_set(g_rt, scene, kSceneFormat, g_rt.tex_in.Get(), kFilterFormat, g_rt.tex_out.Get(),
                                kFilterFormat, g_rt.tex_scratch.Get(), kSceneFormat));
                list->Dispatch((fw + 7) / 8, (fh + 7) / 8, 1);
            } else {
                list->SetPipelineState(g_rt.pso[hdr_idx][kPsoRatio].Get());
                ShaderCB rcb{w, h, w, h, white, inv_white, boost, color_strength, exposure, inv_exposure};
                list->SetComputeRoot32BitConstants(0, kCbDwords, &rcb, 0);
                list->SetComputeRootDescriptorTable(
                    1, bind_set(g_rt, g_rt.tex_in.Get(), kFilterFormat, g_rt.tex_out.Get(), kFilterFormat, nullptr,
                                DXGI_FORMAT_UNKNOWN, g_rt.tex_ratio.Get(), kFilterFormat));
                list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);

                const auto b_rat = transition(g_rt.tex_ratio.Get(), kUav, kRead);
                list->ResourceBarrier(1, &b_rat);

                list->SetPipelineState(g_rt.pso[hdr_idx][kPsoApplyScaled].Get());
                ShaderCB acb{fw, fh, w, h, white, inv_white, boost, color_strength, exposure, inv_exposure};
                list->SetComputeRoot32BitConstants(0, kCbDwords, &acb, 0);
                list->SetComputeRootDescriptorTable(
                    1, bind_set(g_rt, scene, kSceneFormat, g_rt.tex_ratio.Get(), kFilterFormat, nullptr,
                                DXGI_FORMAT_UNKNOWN, g_rt.tex_scratch.Get(), kSceneFormat));
                list->Dispatch((fw + 7) / 8, (fh + 7) / 8, 1);

                const auto b_rat_back = transition(g_rt.tex_ratio.Get(), kRead, kUav);
                list->ResourceBarrier(1, &b_rat_back);
            }

            D3D12_RESOURCE_BARRIER copy_b[2]{
                transition(scene, kRead, D3D12_RESOURCE_STATE_COPY_DEST),
                transition(g_rt.tex_scratch.Get(), kUav, D3D12_RESOURCE_STATE_COPY_SOURCE)};
            list->ResourceBarrier(2, copy_b);
            list->CopyResource(scene, g_rt.tex_scratch.Get());

            D3D12_RESOURCE_BARRIER end_b[4]{};
            UINT en = 0;
            end_b[en++] = transition(g_rt.tex_scratch.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, kUav);
            end_b[en++] = transition(g_rt.tex_in.Get(), kRead, kUav);
            end_b[en++] = transition(g_rt.tex_out.Get(), kRead, kUav);
            if (scene_state != D3D12_RESOURCE_STATE_COPY_DEST)
                end_b[en++] = transition(scene, D3D12_RESOURCE_STATE_COPY_DEST, scene_state);
            list->ResourceBarrier(en, end_b);
        } else {
            set_status(g_rt, "DLSS 5 Evaluate failed (" + std::to_string(eval_res) + ")");
            D3D12_RESOURCE_BARRIER end_b[2]{};
            UINT en = 0;
            end_b[en++] = transition(g_rt.tex_in.Get(), kRead, kUav);
            if (scene_state != kRead) end_b[en++] = transition(scene, kRead, scene_state);
            list->ResourceBarrier(en, end_b);
        }

        restore_all();
    } catch (...) {}
}

} // namespace mhw::neural
