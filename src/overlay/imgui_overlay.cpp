#include "imgui_overlay.hpp"
#include "localization.hpp"
#include "../astera/astera_hooks.hpp"
#include "../common/known_wrappers.hpp"
#include "../continuous_dlaa/runtime.hpp"
#include "../dlss_sdk/options.hpp"
#include "../frame_generation/game_session.hpp"
#include "../plugin/plugin.hpp"
#include "../reflex/frame_session.hpp"
#include "../settings/capabilities.hpp"
#include "../settings/config.hpp"
#include "../settings/status.hpp"
#include "../settings/version.hpp"
#include "../sharpen/sharpen.hpp"
#include "../neural_rendering/dlss5.hpp"
#include "../fsr/fsr_upscaler.hpp"
#include "../fsr/antilag2.hpp"
#include "../fsr/fsr3_framegen.hpp"
#include "../ngx_startup/startup.hpp"
#include "../standalone/host.hpp"

#include <imgui.h>
#include <backends/imgui_impl_dx12.h>
#include <backends/imgui_impl_win32.h>
#include <MinHook.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace mhw::overlay {
namespace {
using Microsoft::WRL::ComPtr;
namespace caps_ns = mhw::settings::capabilities;
namespace fg = mhw::frame_generation::game;

constexpr unsigned kMaxBuffers = 8;

struct FrameCtx {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Resource> backbuffer;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    std::uint64_t fence_value{};
};

struct OverlayState {
    std::mutex mutex;
    bool imgui_init{};
    bool dx12_init{};
    bool buffers_ready{};
    HWND hwnd{};
    WNDPROC orig_wndproc{};
    ID3D12Device *device{};
    IDXGISwapChain3 *swapchain{};
    DXGI_FORMAT format{DXGI_FORMAT_R8G8B8A8_UNORM};
    unsigned buffer_count{};

    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    ComPtr<ID3D12DescriptorHeap> srv_heap;
    ComPtr<ID3D12GraphicsCommandList> cmd_list;
    ComPtr<ID3D12Fence> fence;
    HANDLE fence_event{};
    std::uint64_t next_fence{1};
    std::array<FrameCtx, kMaxBuffers> frames{};

    std::atomic<bool> open{false};
    std::atomic<bool> listening_hotkey{false};
    std::atomic<unsigned> active_hotkey{0};
    std::atomic<unsigned> recorded_hotkey{0};
    bool wrappers_scanned{};
    std::vector<mhw::wrappers::Detected> wrappers;
};

OverlayState g_state;

// --- Win32 input blocking hooks while ImGui is open ---------------------------
using ClipCursorFn = BOOL(WINAPI *)(const RECT *);
using SetCursorPosFn = BOOL(WINAPI *)(int, int);
using GetRawInputDataFn = UINT(WINAPI *)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI *)(PRAWINPUT, PUINT, UINT);
using GetAsyncKeyStateFn = SHORT(WINAPI *)(int);
using GetKeyStateFn = SHORT(WINAPI *)(int);

ClipCursorFn orig_ClipCursor{};
SetCursorPosFn orig_SetCursorPos{};
GetRawInputDataFn orig_GetRawInputData{};
GetRawInputBufferFn orig_GetRawInputBuffer{};
GetAsyncKeyStateFn orig_GetAsyncKeyState{};
GetKeyStateFn orig_GetKeyState{};
std::atomic<bool> input_hooks_installed{};
thread_local bool in_imgui_input{};

BOOL WINAPI hk_ClipCursor(const RECT *lpRect) {
    if (g_state.open.load(std::memory_order_relaxed) && lpRect != nullptr) return TRUE;
    return orig_ClipCursor(lpRect);
}
BOOL WINAPI hk_SetCursorPos(int X, int Y) {
    if (g_state.open.load(std::memory_order_relaxed)) return TRUE;
    return orig_SetCursorPos(X, Y);
}
UINT WINAPI hk_GetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData, PUINT pcbSize, UINT cbSizeHeader) {
    if (g_state.open.load(std::memory_order_relaxed)) {
        if (pcbSize) *pcbSize = 0;
        return 0;
    }
    return orig_GetRawInputData(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader);
}
UINT WINAPI hk_GetRawInputBuffer(PRAWINPUT pData, PUINT pcbSize, UINT cbSizeHeader) {
    if (g_state.open.load(std::memory_order_relaxed)) {
        if (pcbSize) *pcbSize = 0;
        return 0;
    }
    return orig_GetRawInputBuffer(pData, pcbSize, cbSizeHeader);
}
SHORT WINAPI hk_GetAsyncKeyState(int vKey) {
    const unsigned vk = mhw::plugin::config.overlay_key & mhw::settings::overlay_vk_mask;
    if (g_state.open.load(std::memory_order_relaxed) && !in_imgui_input && static_cast<unsigned>(vKey) != vk) return 0;
    return orig_GetAsyncKeyState(vKey);
}
SHORT WINAPI hk_GetKeyState(int nVirtKey) {
    const unsigned vk = mhw::plugin::config.overlay_key & mhw::settings::overlay_vk_mask;
    if (g_state.open.load(std::memory_order_relaxed) && !in_imgui_input && static_cast<unsigned>(nVirtKey) != vk)
        return 0;
    return orig_GetKeyState(nVirtKey);
}
bool real_key_down(int vk) noexcept {
    const SHORT as = orig_GetAsyncKeyState ? orig_GetAsyncKeyState(vk) : GetAsyncKeyState(vk);
    if ((as & 0x8000) != 0) return true;
    const SHORT ks = orig_GetKeyState ? orig_GetKeyState(vk) : GetKeyState(vk);
    return (ks & 0x8000) != 0;
}

void install_input_hooks() noexcept {
    if (input_hooks_installed.exchange(true)) return;
    MH_Initialize();
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return;
    auto hook_api = [&](const char *name, void *detour, void **orig) {
        if (void *fn = reinterpret_cast<void *>(GetProcAddress(user32, name))) {
            if (MH_CreateHook(fn, detour, orig) == MH_OK) MH_EnableHook(fn);
        }
    };
    hook_api("ClipCursor", reinterpret_cast<void *>(&hk_ClipCursor), reinterpret_cast<void **>(&orig_ClipCursor));
    hook_api("SetCursorPos", reinterpret_cast<void *>(&hk_SetCursorPos), reinterpret_cast<void **>(&orig_SetCursorPos));
    hook_api("GetRawInputData", reinterpret_cast<void *>(&hk_GetRawInputData),
             reinterpret_cast<void **>(&orig_GetRawInputData));
    hook_api("GetRawInputBuffer", reinterpret_cast<void *>(&hk_GetRawInputBuffer),
             reinterpret_cast<void **>(&orig_GetRawInputBuffer));
    hook_api("GetAsyncKeyState", reinterpret_cast<void *>(&hk_GetAsyncKeyState),
             reinterpret_cast<void **>(&orig_GetAsyncKeyState));
    hook_api("GetKeyState", reinterpret_cast<void *>(&hk_GetKeyState), reinterpret_cast<void **>(&orig_GetKeyState));
}

void wait_gpu(OverlayState &s, std::uint64_t value) noexcept {
    if (!s.fence || !value || s.fence->GetCompletedValue() >= value) return;
    if (s.fence_event && SUCCEEDED(s.fence->SetEventOnCompletion(value, s.fence_event))) {
        WaitForSingleObject(s.fence_event, 2000);
    }
}

void release_buffers(OverlayState &s) noexcept {
    if (s.fence && s.next_fence > 1) wait_gpu(s, s.next_fence - 1);
    for (auto &f : s.frames) f.backbuffer.Reset();
    s.buffers_ready = false;
    s.buffer_count = 0;
}

void save_ini_key(const char *key, const std::string &value) {
    try {
        const auto ini_path = mhw::plugin::config_folder / L"mhw_dlss.ini";
        std::string text;
        if (std::ifstream in(ini_path, std::ios::binary); in) {
            text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }
        const std::string updated = mhw::settings::with_value(text, key, value);
        if (std::ofstream out(ini_path, std::ios::binary | std::ios::trunc); out) {
            out.write(updated.data(), static_cast<std::streamsize>(updated.size()));
        }
    } catch (...) {}
}

LRESULT CALLBACK overlay_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // Forward NVIDIA Reflex PC Latency ping messages in standalone mode.
    const auto ping = mhw::plugin::latency_ping_message.load(std::memory_order_relaxed);
    if (ping && msg == ping) {
        mhw::reflex::request_latency_ping();
        mhw::plugin::latency_pings_seen.fetch_add(1, std::memory_order_relaxed);
    }

    if (g_state.listening_hotkey.load(std::memory_order_acquire)) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
            if (lp & (1LL << 30)) return 0; // ignore auto-repeat
            const unsigned vk = static_cast<unsigned>(wp) & 0xFFU;
            if (mhw::settings::overlay_vk_is_modifier(vk)) return 0;
            if (vk == VK_ESCAPE) {
                g_state.listening_hotkey.store(false, std::memory_order_release);
                return 0;
            }
            unsigned mods = 0;
            if (real_key_down(VK_CONTROL) || real_key_down(VK_LCONTROL) || real_key_down(VK_RCONTROL))
                mods |= mhw::settings::overlay_mod_ctrl;
            if (real_key_down(VK_SHIFT) || real_key_down(VK_LSHIFT) || real_key_down(VK_RSHIFT))
                mods |= mhw::settings::overlay_mod_shift;
            const unsigned combo = mods | vk;
            g_state.active_hotkey.store(combo, std::memory_order_release);
            g_state.recorded_hotkey.store(combo, std::memory_order_release);
            g_state.listening_hotkey.store(false, std::memory_order_release);
            return 0;
        }
        if (msg == WM_KEYUP || msg == WM_SYSKEYUP || msg == WM_CHAR) return 0;
    }

    unsigned toggle_hk = g_state.active_hotkey.load(std::memory_order_acquire);
    if (!toggle_hk) toggle_hk = mhw::plugin::config.overlay_key;
    const unsigned toggle_vk = toggle_hk & mhw::settings::overlay_vk_mask;
    if (toggle_vk && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && (static_cast<unsigned>(wp) & 0xFFU) == toggle_vk &&
        !(lp & (1LL << 30))) {
        const bool want_ctrl = (toggle_hk & mhw::settings::overlay_mod_ctrl) != 0;
        const bool want_shift = (toggle_hk & mhw::settings::overlay_mod_shift) != 0;
        const bool ctrl_down = real_key_down(VK_CONTROL) || real_key_down(VK_LCONTROL) || real_key_down(VK_RCONTROL);
        const bool shift_down = real_key_down(VK_SHIFT) || real_key_down(VK_LSHIFT) || real_key_down(VK_RSHIFT);
        if (ctrl_down == want_ctrl && shift_down == want_shift) {
            const bool now = !g_state.open.load(std::memory_order_relaxed);
            g_state.open.store(now, std::memory_order_relaxed);
            if (!now) g_state.listening_hotkey.store(false, std::memory_order_release);
            if (now && orig_ClipCursor) orig_ClipCursor(nullptr);
            return 0;
        }
    }

    if (g_state.open.load(std::memory_order_relaxed)) {
        if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        in_imgui_input = true;
        const LRESULT handled = ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp);
        in_imgui_input = false;
        if (handled) return 1;
        switch (msg) {
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_CHAR:
        case WM_INPUT: return 0;
        default: break;
        }
    }
    return CallWindowProcW(g_state.orig_wndproc, hwnd, msg, wp, lp);
}

bool ensure_initialized(OverlayState &s, ID3D12Device *device, IDXGISwapChain3 *swapchain) {
    if (!mhw::plugin::config.overlay_key) return false;

    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapchain->GetDesc(&desc)) || !desc.OutputWindow || !desc.BufferCount) return false;
    const unsigned count = (std::min)(static_cast<unsigned>(desc.BufferCount), kMaxBuffers);

    if (!s.wrappers_scanned) {
        s.wrappers = mhw::wrappers::scan_loaded_wrappers();
        s.wrappers_scanned = true;
    }

    if (!s.hwnd) {
        s.hwnd = desc.OutputWindow;
        install_input_hooks();
        s.orig_wndproc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(s.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&overlay_wndproc)));
    }

    if (!s.imgui_init) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        // Load a Windows built-in CJK font (Microsoft YaHei / SimHei) so Simplified
        // Chinese renders crisply alongside Latin text with zero bundled font assets.
        {
            const char *font_candidates[] = {
                "C:\\Windows\\Fonts\\msyh.ttc",
                "C:\\Windows\\Fonts\\msyh.ttf",
                "C:\\Windows\\Fonts\\simhei.ttf",
            };
            for (const char *path : font_candidates) {
                if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
                    if (io.Fonts->AddFontFromFileTTF(path, 16.0f, nullptr,
                                                     io.Fonts->GetGlyphRangesChineseSimplifiedCommon()))
                        break;
                }
            }
        }
        ImGui::StyleColorsDark();
        ImGuiStyle &style = ImGui::GetStyle();
        style.WindowRounding = 6.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.WindowBorderSize = 1.0f;
        ImGui_ImplWin32_Init(s.hwnd);
        s.imgui_init = true;
    }

    const bool format_changed = s.dx12_init && s.format != desc.BufferDesc.Format;
    if (!s.dx12_init || s.device != device || format_changed) {
        if (s.dx12_init) {
            release_buffers(s);
            ImGui_ImplDX12_Shutdown();
            s.dx12_init = false;
        }
        s.device = device;
        s.format = desc.BufferDesc.Format;

        if (!s.rtv_heap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            hd.NumDescriptors = kMaxBuffers;
            if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.rtv_heap)))) return false;
        }
        if (!s.srv_heap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = 1;
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.srv_heap)))) return false;
        }
        for (unsigned i = 0; i < kMaxBuffers; ++i) {
            if (!s.frames[i].allocator &&
                FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                      IID_PPV_ARGS(&s.frames[i].allocator))))
                return false;
        }
        if (!s.cmd_list) {
            if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.frames[0].allocator.Get(),
                                                 nullptr, IID_PPV_ARGS(&s.cmd_list))))
                return false;
            s.cmd_list->Close();
        }
        if (!s.fence) {
            if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)))) return false;
            s.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }

        if (!ImGui_ImplDX12_Init(device, static_cast<int>(count), s.format, s.srv_heap.Get(),
                                 s.srv_heap->GetCPUDescriptorHandleForHeapStart(),
                                 s.srv_heap->GetGPUDescriptorHandleForHeapStart())) {
            return false;
        }
        s.dx12_init = true;
    }

    if (!s.buffers_ready || s.swapchain != swapchain || s.buffer_count != count) {
        release_buffers(s);
        s.swapchain = swapchain;
        s.buffer_count = count;
        const UINT rtv_inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = s.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        for (unsigned i = 0; i < count; ++i) {
            if (FAILED(swapchain->GetBuffer(i, IID_PPV_ARGS(&s.frames[i].backbuffer)))) {
                release_buffers(s);
                return false;
            }
            device->CreateRenderTargetView(s.frames[i].backbuffer.Get(), nullptr, rtv);
            s.frames[i].rtv = rtv;
            rtv.ptr += rtv_inc;
        }
        s.buffers_ready = true;
    }
    return true;
}

void draw_panel(OverlayState &s) {
    ImGui::SetNextWindowSize(ImVec2(430.0f, 520.0f), ImGuiCond_FirstUseEver);
    bool open = s.open.load(std::memory_order_relaxed);
    if (!ImGui::Begin("MHW DLSS / Frame Generation (" MHW_VERSION ")", &open)) {
        ImGui::End();
        s.open.store(open, std::memory_order_relaxed);
        return;
    }
    s.open.store(open, std::memory_order_relaxed);

    const auto st = mhw::settings::status::snapshot();
    auto caps = st.caps;
    const auto fg_st = fg::status();
    if (!caps.max_multiplier && fg_st.maximum) caps.max_multiplier = fg_st.maximum + 1;
    if (caps.dynamic == caps_ns::Support::unknown && fg_st.dynamic_support)
        caps.dynamic = fg_st.dynamic_support == 2 ? caps_ns::Support::yes : caps_ns::Support::no;

    auto &cfg = mhw::plugin::config;
    if (const unsigned rec = s.recorded_hotkey.exchange(0, std::memory_order_acq_rel); rec != 0) {
        cfg.overlay_key = rec;
        save_ini_key("overlay_key", mhw::settings::overlay_key_value(cfg.overlay_key));
    }
    if (s.active_hotkey.load(std::memory_order_relaxed) == 0 && cfg.overlay_key != 0) {
        s.active_hotkey.store(cfg.overlay_key, std::memory_order_release);
    }
    const auto L = [&](const char *en, const char *zh) noexcept { return mhw::overlay::tr(cfg.language, en, zh); };
    const auto tip = [&](const char *en, const char *zh) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
            ImGui::TextUnformatted(L(en, zh));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    };

    if (ImGui::BeginTabBar("MainTabs")) {
        if (ImGui::BeginTabItem(L("Settings###SettingsTab", "设置###SettingsTab"))) {
            // --- Super Resolution (DLSS / AMD FSR) ---
            ImGui::SeparatorText(L("Super Resolution", "超分辨率"));
            const bool dlss_backend_ok = mhw::ngx_startup::borrowed_initialization() != nullptr;
            const bool fsr_backend_ok = mhw::fsr::upscaler_installed(mhw::plugin::runtime);
            const char *upscaler_labels[] = {
                dlss_backend_ok ? "NVIDIA DLSS" : L("NVIDIA DLSS (Unavailable)", "NVIDIA DLSS (不可用)"),
                fsr_backend_ok ? "AMD FSR (4 / 3.1.6)" : L("AMD FSR (Unavailable)", "AMD FSR (不可用)"),
            };
            int up_idx = cfg.upscaler == mhw::settings::Upscaler::fsr ? 1 : 0;
            if (ImGui::Combo(L("Upscaler", "超分引擎"), &up_idx, upscaler_labels, IM_ARRAYSIZE(upscaler_labels))) {
                const bool want_fsr = (up_idx == 1);
                if ((want_fsr && fsr_backend_ok) || (!want_fsr && dlss_backend_ok)) {
                    cfg.upscaler = want_fsr ? mhw::settings::Upscaler::fsr : mhw::settings::Upscaler::dlss;
                    mhw::dlss_sdk::upscaler_backend = static_cast<unsigned>(cfg.upscaler);
                    if (cfg.dlss) mhw::continuous_dlaa::request_mode(cfg.dlss_mode);
                    save_ini_key("upscaler", mhw::settings::upscaler_value(cfg.upscaler));
                }
            }
            tip("Switch live between NVIDIA DLSS and AMD FSR (auto-selects FSR 4 on supported Radeon GPUs, FSR 3.1.6 otherwise).",
                "实时切换 NVIDIA DLSS 或 AMD FSR（支持 FSR 4 的 Radeon 显卡自动使用 FSR 4，其余显卡使用 FSR 3.1.6）。");
            if (!dlss_backend_ok) {
                ImGui::TextDisabled("%s", L("NVIDIA DLSS unavailable (NVIDIA DLLs not installed).",
                                            "NVIDIA DLSS 不可用（未安装 NVIDIA DLL 文件）。"));
            } else if (!fsr_backend_ok) {
                ImGui::TextDisabled("%s", L("AMD FSR unavailable (FSR DLLs not installed).",
                                            "AMD FSR 不可用（未安装 FSR DLL 文件）。"));
            }
            const bool is_fsr = cfg.upscaler == mhw::settings::Upscaler::fsr;
            if (is_fsr) ImGui::TextDisabled("%s: %s", L("FSR Status", "FSR 状态"), mhw::fsr::upscaler_status().c_str());

            std::string why;
            const bool dlss_ok = is_fsr || caps_ns::available(caps, caps_ns::Option::dlss, 0, why);
            ImGui::BeginDisabled(!dlss_ok);
            const char *dlss_modes[] = {
                L("Off", "关闭"),
                L("DLAA (100%)", "DLAA (100%)"),
                L("Ultra Quality (77%)", "超高质量 (77%)"),
                L("Quality (67%)", "质量 (67%)"),
                L("Balanced (58%)", "平衡 (58%)"),
                L("Performance (50%)", "性能 (50%)"),
                L("Custom", "自定义"),
            };
            int dlss_idx = !cfg.dlss                                                         ? 0
                           : cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::dlaa          ? 1
                           : cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::ultra_quality ? 2
                           : cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::quality       ? 3
                           : cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::balanced      ? 4
                           : cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::performance   ? 5
                                                                                               : 6;
            if (ImGui::Combo(is_fsr ? L("FSR Mode", "FSR 模式") : L("DLSS Mode", "DLSS 模式"), &dlss_idx, dlss_modes,
                             IM_ARRAYSIZE(dlss_modes))) {
                if (dlss_idx == 0) {
                    cfg.dlss = false;
                } else {
                    cfg.dlss = true;
                    cfg.dlss_mode = dlss_idx == 1   ? mhw::dlss_sdk::ReconstructionMode::dlaa
                                    : dlss_idx == 2 ? mhw::dlss_sdk::ReconstructionMode::ultra_quality
                                    : dlss_idx == 3 ? mhw::dlss_sdk::ReconstructionMode::quality
                                    : dlss_idx == 4 ? mhw::dlss_sdk::ReconstructionMode::balanced
                                    : dlss_idx == 5 ? mhw::dlss_sdk::ReconstructionMode::performance
                                                    : mhw::dlss_sdk::ReconstructionMode::custom;
                }
                mhw::dlss_sdk::render_preset = mhw::settings::ngx_preset(cfg.dlss_cnn, cfg.dlss_preset);
                mhw::dlss_sdk::custom_scale_percent = cfg.dlss_scale;
                mhw::dlss_sdk::upscaler_backend = static_cast<unsigned>(cfg.upscaler);
                if (cfg.dlss)
                    mhw::continuous_dlaa::request_mode(cfg.dlss_mode);
                else
                    mhw::continuous_dlaa::request_off();
                save_ini_key("dlss_mode", mhw::settings::dlss_setting_value(cfg.dlss, cfg.dlss_mode));
            }

            if (cfg.dlss && cfg.dlss_mode == mhw::dlss_sdk::ReconstructionMode::custom) {
                int scale_pct = static_cast<int>(cfg.dlss_scale);
                if (ImGui::SliderInt(L("Render Scale", "渲染比例"), &scale_pct, 50, 100, "%d%%")) {
                    cfg.dlss_scale = static_cast<unsigned>(std::clamp(scale_pct, 50, 100));
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    mhw::dlss_sdk::custom_scale_percent = cfg.dlss_scale;
                    mhw::continuous_dlaa::request_mode(cfg.dlss_mode);
                    save_ini_key("dlss_scale", std::to_string(cfg.dlss_scale));
                }
            }

            if (!is_fsr) {
                const char *models[] = {L("Transformer (DLSS 4)", "Transformer (DLSS 4)"),
                                        L("CNN (Legacy)", "CNN (传统模型)")};
                int model_idx = cfg.dlss_cnn ? 1 : 0;
                if (ImGui::Combo(L("DLSS Model", "DLSS 模型"), &model_idx, models, IM_ARRAYSIZE(models))) {
                    cfg.dlss_cnn = model_idx == 1;
                    mhw::dlss_sdk::render_preset = mhw::settings::ngx_preset(cfg.dlss_cnn, cfg.dlss_preset);
                    if (cfg.dlss) mhw::continuous_dlaa::request_mode(cfg.dlss_mode);
                    save_ini_key("dlss_model", mhw::settings::dlss_model_value(cfg.dlss_cnn));
                }
                tip("Transformer (DLSS 4): sharper image and less ghosting. CNN (Legacy): lighter on older GPUs, slightly softer.",
                    "Transformer (DLSS 4)：画质更清晰、鬼影更少。CNN (传统模型)：老显卡开销更低，画面略柔和。");

                if (!cfg.dlss_cnn) {
                    const char *presets[] = {L("Recommended", "推荐"), "J", "K", "L", "M"};
                    constexpr unsigned preset_vals[] = {0, 10, 11, 12, 13};
                    int p_idx = 2;
                    for (int i = 0; i < 5; ++i)
                        if (preset_vals[i] == cfg.dlss_preset) p_idx = i;
                    if (ImGui::Combo(L("Transformer Preset", "Transformer 预设"), &p_idx, presets,
                                     IM_ARRAYSIZE(presets))) {
                        cfg.dlss_preset = preset_vals[p_idx];
                        mhw::dlss_sdk::render_preset = mhw::settings::ngx_preset(cfg.dlss_cnn, cfg.dlss_preset);
                        if (cfg.dlss) mhw::continuous_dlaa::request_mode(cfg.dlss_mode);
                        save_ini_key("dlss_preset", mhw::settings::dlss_preset_value(cfg.dlss_preset));
                    }
                    tip("DLSS Transformer preset. K is the recommended balanced preset; J/L/M are alternative tunings.",
                        "DLSS Transformer 预设。推荐使用 K（画质与稳定性均衡）；J/L/M 为不同风格的微调预设。");
                }
            }

            int sharp = static_cast<int>(cfg.sharpness);
            if (ImGui::SliderInt(L("RCAS Sharpness", "RCAS 锐化"), &sharp, 0, 100, "%d%%")) {
                cfg.sharpness = static_cast<unsigned>(sharp);
                mhw::sharpen::percent(cfg.sharpness);
                save_ini_key("sharpness", std::to_string(cfg.sharpness));
            }
            tip("FidelityFX RCAS sharpening applied to the HUD-free final image (0% = off, 50% = balanced).",
                "在无 HUD 最终画面上应用 FidelityFX RCAS 对比度自适应锐化（0% = 关闭，50% = 适中）。");
            ImGui::EndDisabled();
            if (!dlss_ok) ImGui::TextWrapped("%s", why.c_str());

            // --- Frame Generation ---
            ImGui::SeparatorText(L("Frame Generation", "帧生成"));
            static const mhw::settings::FgProvider boot_fg_provider = cfg.fg_provider;
            const char *fg_providers[] = {
                L("Auto (DLSS-G / FSR FG)", "自动 (DLSS-G / FSR 帧生成)"),
                L("DLSS Frame Gen", "NVIDIA DLSS 帧生成"),
                L("AMD FSR 3 / 4 FG (2x)", "AMD FSR 3 / 4 帧生成 (2x)"),
            };
            int fgp_idx = cfg.fg_provider == mhw::settings::FgProvider::dlss   ? 1
                          : cfg.fg_provider == mhw::settings::FgProvider::fsr3 ? 2
                                                                               : 0;
            if (ImGui::Combo(L("FG Provider", "帧生成引擎"), &fgp_idx, fg_providers, IM_ARRAYSIZE(fg_providers))) {
                cfg.fg_provider = fgp_idx == 1   ? mhw::settings::FgProvider::dlss
                                  : fgp_idx == 2 ? mhw::settings::FgProvider::fsr3
                                                 : mhw::settings::FgProvider::auto_pick;
                save_ini_key("fg_provider", mhw::settings::fg_provider_value(cfg.fg_provider));
            }
            tip("Auto picks DLSS Frame Gen on NVIDIA GPUs and AMD FSR 3/4 FG on AMD/Intel. NVIDIA users can also choose FSR 3 FG to pair with DLSS upscaling. Restart required to apply.",
                "自动模式在 NVIDIA 显卡上使用 DLSS 帧生成，在 AMD/Intel 显卡上使用 FSR 3/4 帧生成。NVIDIA 用户也可选择 FSR 3 帧生成搭配 DLSS 超分。切换后需重启游戏生效。");
            std::string fg_why;
            const bool fg_ok = caps_ns::available(caps, caps_ns::Option::frame_generation, 0, fg_why);
            if (mhw::fsr3::routed()) {
                ImGui::TextColored(ImVec4(0.55f, 0.90f, 0.55f, 1.0f), "%s: %s", L("Active FG", "当前运行帧生成"),
                                   mhw::fsr3::provider_name().c_str());
            } else if (fg_ok) {
                ImGui::TextColored(ImVec4(0.55f, 0.90f, 0.55f, 1.0f), "%s: %s", L("Active FG", "当前运行帧生成"),
                                   L("NVIDIA DLSS Frame Gen", "NVIDIA DLSS 帧生成"));
            } else {
                ImGui::TextDisabled("%s: %s", L("Active FG", "当前运行帧生成"), L("None (unavailable)", "无 (不可用)"));
            }
            const bool fg_restart_needed =
                (cfg.fg_provider == mhw::settings::FgProvider::fsr3 && !mhw::fsr3::routed()) ||
                (cfg.fg_provider == mhw::settings::FgProvider::dlss && mhw::fsr3::routed()) ||
                (cfg.fg_provider == mhw::settings::FgProvider::auto_pick &&
                 boot_fg_provider != mhw::settings::FgProvider::auto_pick);
            if (fg_restart_needed) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f), "%s",
                                   L("Restart MHW required to switch FG Provider.", "切换帧生成引擎需要重启游戏生效。"));
            }

            if (mhw::fsr3::routed()) {
                ImGui::BeginDisabled(!cfg.dlss);
                bool fsr_fg_on = mhw::fsr3::enabled();
                if (ImGui::Checkbox(L("Enable FSR Frame Generation (2x)", "启用 FSR 帧生成 (2x)"), &fsr_fg_on)) {
                    cfg.frame_generation = fsr_fg_on;
                    mhw::fsr3::set_enabled(fsr_fg_on);
                    save_ini_key("frame_generation",
                                 mhw::settings::frame_generation_value(cfg.frame_generation, 2, false));
                }
                ImGui::EndDisabled();
                ImGui::TextDisabled("%s: %s", L("Status", "状态"), mhw::fsr3::status_text().c_str());
                if (!cfg.dlss)
                    ImGui::TextDisabled("%s", L("Turn Upscaling (DLSS or FSR) on to enable Frame Generation.",
                                                "请先开启超分辨率 (DLSS 或 FSR) 以启用帧生成。"));
            } else {
                ImGui::BeginDisabled(!fg_ok || !cfg.dlss);
                bool fg_on = cfg.frame_generation;
                if (ImGui::Checkbox(L("Enable Frame Generation", "启用帧生成"), &fg_on)) {
                    cfg.frame_generation = fg_on;
                    fg::enable(fg_on);
                    if (fg_on && mhw::plugin::reflex_requested.load() == 0) {
                        mhw::plugin::reflex_requested.store(1);
                        cfg.reflex = mhw::settings::ReflexMode::on;
                        save_ini_key("reflex", "on");
                    }
                    save_ini_key("frame_generation",
                                 mhw::settings::frame_generation_value(cfg.frame_generation, cfg.multiplier,
                                                                       cfg.dynamic));
                }

                if (cfg.frame_generation) {
                    const unsigned max_m = caps.max_multiplier ? caps.max_multiplier : 6;
                    const char *mult_labels[] = {"2x", "3x", "4x", "5x", "6x", L("Dynamic", "动态")};
                    constexpr unsigned mult_vals[] = {2, 3, 4, 5, 6, 0};
                    int m_idx = cfg.dynamic         ? 5
                                : cfg.multiplier == 3 ? 1
                                : cfg.multiplier == 4 ? 2
                                : cfg.multiplier == 5 ? 3
                                : cfg.multiplier == 6 ? 4
                                                      : 0;
                    if (ImGui::Combo(L("Multiplier", "倍率"), &m_idx, mult_labels, IM_ARRAYSIZE(mult_labels))) {
                        if (m_idx == 5) {
                            cfg.dynamic = true;
                            fg::mode(fg::Mode::dynamic, cfg.dynamic_target);
                        } else {
                            const unsigned chosen = mult_vals[m_idx];
                            if (chosen <= max_m) {
                                cfg.dynamic = false;
                                cfg.multiplier = chosen;
                                fg::multiplier(chosen);
                                fg::mode(fg::Mode::fixed, 0);
                            }
                        }
                        save_ini_key("frame_generation",
                                     mhw::settings::frame_generation_value(cfg.frame_generation, cfg.multiplier,
                                                                           cfg.dynamic));
                    }
                    if (cfg.dynamic) {
                        int target = static_cast<int>(cfg.dynamic_target);
                        if (ImGui::InputInt(L("Dynamic Target FPS (0 = Display)", "动态目标帧率 (0 = 显示器刷新率)"),
                                            &target, 10, 30)) {
                            target = std::clamp(target, 0, 1000);
                            if (target > 0 && target < 30) target = 30;
                            cfg.dynamic_target = static_cast<unsigned>(target);
                            fg::mode(fg::Mode::dynamic, cfg.dynamic_target);
                            save_ini_key("dynamic_target", mhw::settings::dynamic_target_value(cfg.dynamic_target));
                        }
                    }
                }
                ImGui::EndDisabled();
                if (!fg_ok)
                    ImGui::TextWrapped("%s", fg_why.c_str());
                else if (!cfg.dlss)
                    ImGui::TextDisabled("%s", L("Turn Upscaling (DLSS or FSR) on to enable Frame Generation.",
                                                "请先开启超分辨率 (DLSS 或 FSR) 以启用帧生成。"));
            }

            // --- NVIDIA Reflex ---
            if (caps.reflex == caps_ns::Support::yes) {
                ImGui::SeparatorText(L("NVIDIA Reflex", "NVIDIA Reflex 低延迟"));
                const char *reflex_labels[] = {L("Off", "关闭"), L("On", "开启"), L("On + Boost", "开启 + 增强")};
                int r_idx = static_cast<int>(mhw::plugin::reflex_requested.load());
                if (r_idx < 0 || r_idx > 2) r_idx = 1;
                if (ImGui::Combo(L("Reflex Mode", "Reflex 模式"), &r_idx, reflex_labels,
                                 IM_ARRAYSIZE(reflex_labels))) {
                    if (r_idx == 0 && cfg.frame_generation) r_idx = 1;
                    mhw::plugin::reflex_requested.store(static_cast<unsigned>(r_idx));
                    cfg.reflex = r_idx == 0   ? mhw::settings::ReflexMode::off
                                 : r_idx == 2 ? mhw::settings::ReflexMode::boost
                                              : mhw::settings::ReflexMode::on;
                    save_ini_key("reflex", mhw::settings::reflex_value(cfg.reflex));
                }
            }

            if (mhw::antilag2::available()) {
                ImGui::SeparatorText(L("AMD Anti-Lag 2", "AMD Anti-Lag 2 低延迟"));
                bool al2_on = cfg.antilag2;
                if (ImGui::Checkbox(L("Enable AMD Anti-Lag 2", "启用 AMD Anti-Lag 2"), &al2_on)) {
                    cfg.antilag2 = al2_on;
                    mhw::antilag2::configure(cfg.antilag2, cfg.antilag2_max_fps);
                    save_ini_key("antilag2", cfg.antilag2 ? "on" : "off");
                }
                int al2_fps = static_cast<int>(cfg.antilag2_max_fps);
                if (ImGui::InputInt(L("Anti-Lag 2 Max FPS (0 = Off)", "Anti-Lag 2 帧率上限 (0 = 不限)"), &al2_fps, 10,
                                    30)) {
                    al2_fps = std::clamp(al2_fps, 0, 1000);
                    cfg.antilag2_max_fps = static_cast<unsigned>(al2_fps);
                    mhw::antilag2::configure(cfg.antilag2, cfg.antilag2_max_fps);
                    save_ini_key("antilag2_max_fps", std::to_string(cfg.antilag2_max_fps));
                }
                ImGui::TextDisabled("%s: %s", L("Status", "状态"), mhw::antilag2::status_text().c_str());
            }

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(L("DLSS 5###DLSS5Tab", "DLSS 5###DLSS5Tab"))) {
            ImGui::SeparatorText(L("DLSS 5 Neural Rendering", "DLSS 5 神经渲染"));
            auto sync_dlss5 = [&]() {
                mhw::neural::configure({cfg.dlss5, cfg.dlss5_style, cfg.dlss5_preset, cfg.dlss5_intensity,
                                        cfg.dlss5_local_tone, cfg.dlss5_local_struct, cfg.dlss5_skin, cfg.dlss5_passes,
                                        cfg.dlss5_scale, cfg.dlss5_boost, cfg.dlss5_color_strength, cfg.dlss5_exposure,
                                        cfg.dlss5_auto_mask});
            };
            bool d5_on = cfg.dlss5;
            if (ImGui::Checkbox(L("Enable DLSS 5", "启用 DLSS 5"), &d5_on)) {
                cfg.dlss5 = d5_on;
                sync_dlss5();
                save_ini_key("dlss5", d5_on ? "on" : "off");
            }
            tip("Enables NVIDIA DLSS 5 Neural Rendering on the HUD-free final scene (requires mhw_dlss\\dlss5\\nvngx_dlssnr.dll).",
                "在无 HUD 最终画面上启用 NVIDIA DLSS 5 神经渲染（需要 mhw_dlss\\dlss5\\nvngx_dlssnr.dll）。");
            ImGui::TextDisabled("%s: %s", L("Status", "状态"), mhw::neural::status_text().c_str());
            if (!cfg.dlss)
                ImGui::TextDisabled("%s", L("Requires DLSS On (runs on the HUD-free final scene).",
                                            "需要开启超分辨率 (在无 HUD 最终场景上运行)。"));

            ImGui::BeginDisabled(!cfg.dlss5);
            const char *styles[] = {L("Default", "默认"), L("Natural", "自然"), L("Cinematic", "电影")};
            if (ImGui::Combo(L("Style", "风格"), &cfg.dlss5_style, styles, IM_ARRAYSIZE(styles))) {
                sync_dlss5();
                save_ini_key("dlss5_style", cfg.dlss5_style == 0 ? "default" : cfg.dlss5_style == 1 ? "natural" : "cinematic");
            }
            tip("Base neural look profile: Default (balanced), Natural (subtle and lifelike), or Cinematic (richer contrast and filmic lighting).",
                "基础神经渲染风格：默认（均衡）、自然（柔和真实）、电影（更强对比度与电影光影感）。");

            if (ImGui::SliderInt(L("Model Preset", "模型预设"), &cfg.dlss5_preset, 0, 4)) {
                sync_dlss5();
                save_ini_key("dlss5_preset", std::to_string(cfg.dlss5_preset));
            }
            tip("Selects the internal DLSS 5 neural network preset (0 = standard, 1-4 = alternate model weights/look).",
                "选择内部 DLSS 5 神经网络预设（0 = 标准，1-4 = 不同权重与画风）。");

            if (ImGui::SliderInt(L("Multi-Layer Passes", "多层叠加次数"), &cfg.dlss5_passes, 1, 5, "%dx")) {
                sync_dlss5();
                save_ini_key("dlss5_passes", std::to_string(cfg.dlss5_passes));
            }
            tip("Runs DLSS 5 multiple times in sequence for a stronger stylized neural effect. Higher values cost more GPU performance.",
                "连续多次叠加运行 DLSS 5 以获得更强的神经风格化效果，次数越高 GPU 开销越大。");

            int d5_scale = static_cast<int>(cfg.dlss5_scale);
            if (ImGui::SliderInt(L("DLSS5 Resolution", "DLSS5 分辨率"), &d5_scale, 50, 100, "%d%%")) {
                cfg.dlss5_scale = static_cast<unsigned>(std::clamp(d5_scale, 50, 100));
            }
            tip("Internal resolution of the DLSS 5 neural pass (50%-100%). Lowering to 70%-85% improves FPS with minimal visual loss.",
                "DLSS 5 神经渲染通道的内部分辨率（50%-100%）。降至 70%-85% 可显著提升帧率且画质损失极小。");
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                sync_dlss5();
                save_ini_key("dlss5_scale", std::to_string(cfg.dlss5_scale));
            }

            ImGui::SeparatorText(L("Tuning", "参数微调"));
            auto float_str = [](float v) {
                char buf[32]{};
                snprintf(buf, sizeof(buf), "%.2f", v);
                return std::string(buf);
            };
            if (ImGui::SliderFloat(L("Intensity", "强度"), &cfg.dlss5_intensity, 0.0f, 1.0f, "%.2f")) sync_dlss5();
            tip("Overall blend strength of DLSS 5 (0.00 = original image, 1.00 = full neural effect).",
                "DLSS 5 整体混合强度（0.00 = 原始画面，1.00 = 完整神经渲染效果）。");
            if (ImGui::IsItemDeactivatedAfterEdit()) save_ini_key("dlss5_intensity", float_str(cfg.dlss5_intensity));

            if (ImGui::SliderFloat(L("Local Tone", "局部色调"), &cfg.dlss5_local_tone, 0.0f, 2.0f, "%.2f"))
                sync_dlss5();
            tip("Local contrast and shadow/highlight micro-tonemapping strength (1.00 = default; higher = punchier lighting contrast).",
                "局部对比度与明暗微调强度（1.00 = 默认；越高光影层次越突出）。");
            if (ImGui::IsItemDeactivatedAfterEdit()) save_ini_key("dlss5_local_tone", float_str(cfg.dlss5_local_tone));

            if (ImGui::SliderFloat(L("Local Structure", "局部细节"), &cfg.dlss5_local_struct, 0.0f, 2.0f, "%.2f"))
                sync_dlss5();
            tip("Enhances fine surface textures, armor edges, and micro-detail (1.00 = default; higher = crisper materials).",
                "增强表面纹理、装备边缘与微细节（1.00 = 默认；越高材质越锐利）。");
            if (ImGui::IsItemDeactivatedAfterEdit())
                save_ini_key("dlss5_local_structure", float_str(cfg.dlss5_local_struct));

            if (ImGui::SliderFloat(L("Skin Detail", "肤色细节"), &cfg.dlss5_skin, 0.0f, 2.0f, "%.2f")) sync_dlss5();
            tip("Controls neural detail applied to character faces and skin (1.00 = natural default; lower = smoother skin, higher = sharper detail).",
                "控制角色面部与皮肤的神经细节强度（1.00 = 自然默认；越低越柔和，越高细节越明显）。");
            if (ImGui::IsItemDeactivatedAfterEdit()) save_ini_key("dlss5_skin", float_str(cfg.dlss5_skin));

            if (ImGui::SliderFloat(L("Boost", "增益"), &cfg.dlss5_boost, 1.0f, 3.0f, "%.2fx")) sync_dlss5();
            tip("Amplifies the neural enhancement delta beyond standard intensity (1.00x = normal; higher = stronger stylization).",
                "在标准强度之上放大神经增强幅度（1.00x = 正常；越高风格化越强烈）。");
            if (ImGui::IsItemDeactivatedAfterEdit()) save_ini_key("dlss5_boost", float_str(cfg.dlss5_boost));

            if (ImGui::SliderFloat(L("Color Strength", "色彩强度"), &cfg.dlss5_color_strength, 0.0f, 1.0f, "%.2f"))
                sync_dlss5();
            tip("Controls how much DLSS 5 alters color grading and saturation (0.00 = keep original game colors, 1.00 = full neural color).",
                "控制 DLSS 5 对色彩分级与饱和度的影响（0.00 = 保留游戏原色，1.00 = 完整神经色彩）。");
            if (ImGui::IsItemDeactivatedAfterEdit())
                save_ini_key("dlss5_color_strength", float_str(cfg.dlss5_color_strength));

            if (ImGui::SliderFloat(L("Exposure", "曝光"), &cfg.dlss5_exposure, 0.25f, 4.0f, "%.2f")) sync_dlss5();
            tip("Exposure multiplier fed into DLSS 5 (1.00 = neutral, <1.00 = darker, >1.00 = brighter).",
                "输入给 DLSS 5 的曝光倍率（1.00 = 中性，小于 1.00 更暗，大于 1.00 更亮）。");
            if (ImGui::IsItemDeactivatedAfterEdit()) save_ini_key("dlss5_exposure", float_str(cfg.dlss5_exposure));

            if (ImGui::Checkbox(L("Auto Mask", "自动遮罩"), &cfg.dlss5_auto_mask)) {
                sync_dlss5();
                save_ini_key("dlss5_auto_mask", cfg.dlss5_auto_mask ? "on" : "off");
            }
            tip("Automatically masks out sky and flat background regions so DLSS 5 focuses on characters and foreground geometry.",
                "自动遮罩天空与平坦背景区域，让 DLSS 5 专注于角色与前景几何细节。");

            ImGui::Spacing();
            if (ImGui::Button(L("Reset Defaults", "恢复默认"))) {
                cfg.dlss5_style = 2;
                cfg.dlss5_preset = 0;
                cfg.dlss5_passes = 1;
                cfg.dlss5_scale = 100;
                cfg.dlss5_intensity = 1.0f;
                cfg.dlss5_local_tone = 1.0f;
                cfg.dlss5_local_struct = 1.0f;
                cfg.dlss5_skin = 1.0f;
                cfg.dlss5_boost = 1.0f;
                cfg.dlss5_color_strength = 1.0f;
                cfg.dlss5_exposure = 1.0f;
                cfg.dlss5_auto_mask = false;
                sync_dlss5();
                save_ini_key("dlss5_style", "cinematic");
                save_ini_key("dlss5_preset", "0");
                save_ini_key("dlss5_passes", "1");
                save_ini_key("dlss5_scale", "100");
                save_ini_key("dlss5_intensity", "1.00");
                save_ini_key("dlss5_local_tone", "1.00");
                save_ini_key("dlss5_local_structure", "1.00");
                save_ini_key("dlss5_skin", "1.00");
                save_ini_key("dlss5_boost", "1.00");
                save_ini_key("dlss5_color_strength", "1.00");
                save_ini_key("dlss5_exposure", "1.00");
                save_ini_key("dlss5_auto_mask", "off");
            }
            ImGui::EndDisabled();

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(L("Status###StatusTab", "状态###StatusTab"))) {
            ImGui::SeparatorText(L("Runtime", "运行状态"));
            ImGui::Text("%s: %s", L("Loader", "加载方式"), L("Standalone (winmm.dll)", "独立模式 (winmm.dll)"));
            ImGui::Text("Streamline SDK: 2.14.16");
            ImGui::Text("%s: %s", L("Overlay Key", "菜单快捷键"),
                        mhw::settings::overlay_key_label(cfg.overlay_key).c_str());
            ImGui::Text("DLSS / FSR: %s (%s)", cfg.dlss ? mhw::settings::dlss_mode_name(cfg.dlss_mode) : L("Off", "关闭"),
                        cfg.upscaler == mhw::settings::Upscaler::fsr ? "FSR"
                                                                     : mhw::settings::dlss_model_value(cfg.dlss_cnn));
            ImGui::Text("%s: %s (%ux)", L("Frame Gen", "帧生成"),
                        mhw::fsr3::routed() ? (mhw::fsr3::enabled() ? L("FSR Active", "FSR 运行中") : L("Off", "关闭"))
                        : fg_st.on          ? L("Active", "运行中")
                        : fg_st.enabled     ? L("Armed", "已就绪")
                                            : L("Off", "关闭"),
                        mhw::fsr3::routed() ? (mhw::fsr3::enabled() ? 2U : 1U)
                                            : (fg_st.presented_now ? fg_st.presented_now : 1U));
            ImGui::Text("Reflex: %s", caps.reflex == caps_ns::Support::yes ? mhw::settings::reflex_name(cfg.reflex)
                                                                           : L("Unavailable", "不可用"));

            ImGui::SeparatorText(L("Graphics Card", "显卡信息"));
            ImGui::Text("GPU: %s", caps_ns::card_name_line(caps).c_str());
            ImGui::Text("VRAM: %s", caps_ns::memory_line(caps).c_str());
            ImGui::Text("%s: %s", L("Driver", "驱动版本"), caps_ns::driver_line(caps).c_str());
            ImGui::Text("%s: %s", L("FG Support", "帧生成支持"), caps_ns::generation_support_line(caps).c_str());

            ImGui::SeparatorText(L("Detected Wrappers", "检测到的插件/注入"));
            if (s.wrappers.empty()) {
                ImGui::TextDisabled("%s", L("None (no MFG Unlocker or ReShade detected)", "无 (未检测到 MFG Unlocker 或 ReShade)"));
            } else {
                for (const auto &w : s.wrappers) {
                    ImGui::Text("%s: %s (%s)", mhw::wrappers::kind_name(w.kind), w.filename.c_str(),
                                w.version.empty() ? "unknown" : w.version.c_str());
                }
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(L("Tools###ToolsTab", "工具###ToolsTab"))) {
            ImGui::SeparatorText(L("Overlay Shortcut", "菜单快捷键"));
            const bool listening = s.listening_hotkey.load(std::memory_order_acquire);
            const std::string btn_text =
                listening ? std::string(L("Press any key (Ctrl/Shift supported, Esc to cancel)...###HotkeyBtn",
                                          "请按下新快捷键 (支持 Ctrl/Shift，按 Esc 取消)...###HotkeyBtn"))
                          : (std::string(L("Shortcut: ", "当前快捷键: ")) +
                             mhw::settings::overlay_key_label(cfg.overlay_key) + "###HotkeyBtn");
            if (ImGui::Button(btn_text.c_str())) {
                s.listening_hotkey.store(!listening, std::memory_order_release);
            }
            tip("Click to record a new key to open/close the overlay. Supports single keys as well as Ctrl+<Key>, Shift+<Key>, or Ctrl+Shift+<Key>. Press Esc to cancel.",
                "点击后进入按键录制模式以修改菜单开关键。支持单键或 Ctrl+任意键、Shift+任意键、Ctrl+Shift+任意键。按 Esc 取消。");
            ImGui::SameLine();
            if (ImGui::Button(L("Reset (Insert)", "重置 (Insert)"))) {
                s.listening_hotkey.store(false, std::memory_order_release);
                cfg.overlay_key = 0x2DU;
                s.active_hotkey.store(cfg.overlay_key, std::memory_order_release);
                save_ini_key("overlay_key", "insert");
            }
            ImGui::Spacing();

            ImGui::SeparatorText(L("Diagnostics", "诊断工具"));
            bool dbg = cfg.debug_log;
            if (ImGui::Checkbox(L("Debug Log (20s Heartbeat)", "调试日志 (每20秒心跳)"), &dbg)) {
                cfg.debug_log = dbg;
                mhw::plugin::debug_log_enabled.store(dbg, std::memory_order_relaxed);
                save_ini_key("debug_log", dbg ? "on" : "off");
            }
            ImGui::TextWrapped("%s",
                               L("Keep Off during normal gameplay to avoid periodic telemetry logging. Turn On when "
                                 "reproducing a bug so full 20-second diagnostics are captured. Startup, mode changes, "
                                 "faults, and exit are always logged.",
                                 "正常游玩建议保持关闭，以避免周期性遥测日志写入。遇到问题需要反馈时再开启以记录完整"
                                 "的每20秒诊断信息。启动、模式切换、错误和退出事件始终会自动记录。"));
            ImGui::Spacing();
            ImGui::TextDisabled("%s: %s", L("Log Folder", "日志目录"), mhw::plugin::output.string().c_str());
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(L("Languages###LanguagesTab", "语言###LanguagesTab"))) {
            ImGui::SeparatorText(L("Display Language", "界面语言"));
            const char *lang_labels[] = {"English", "简体中文 (Simplified Chinese)"};
            int lang_idx = cfg.language == mhw::settings::Language::zh ? 1 : 0;
            if (ImGui::Combo(L("Language", "语言"), &lang_idx, lang_labels, IM_ARRAYSIZE(lang_labels))) {
                cfg.language = lang_idx == 1 ? mhw::settings::Language::zh : mhw::settings::Language::en;
                save_ini_key("language", mhw::settings::language_value(cfg.language));
            }
            ImGui::TextDisabled("%s", L("Changes take effect immediately.", "切换语言后立即生效。"));
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void on_before_present(void *, ID3D12Device *device, ID3D12CommandQueue *queue, IDXGISwapChain3 *swapchain) noexcept {
    if (!device || !queue || !swapchain) return;
    if (!g_state.open.load(std::memory_order_relaxed)) {
        // Still initialize WndProc hook on the first Present so the hotkey works!
        if (!g_state.hwnd && mhw::plugin::config.overlay_key) {
            std::lock_guard lock(g_state.mutex);
            DXGI_SWAP_CHAIN_DESC desc{};
            if (!g_state.hwnd && SUCCEEDED(swapchain->GetDesc(&desc)) && desc.OutputWindow) {
                g_state.hwnd = desc.OutputWindow;
                install_input_hooks();
                g_state.orig_wndproc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrW(g_state.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&overlay_wndproc)));
            }
        }
        return;
    }

    try {
        std::lock_guard lock(g_state.mutex);
        mhw::astera::Internal internal_scope;
        if (!ensure_initialized(g_state, device, swapchain)) return;

        const UINT idx = swapchain->GetCurrentBackBufferIndex();
        if (idx >= g_state.buffer_count) return;
        auto &f = g_state.frames[idx];
        wait_gpu(g_state, f.fence_value);

        ImGui_ImplDX12_NewFrame();
        in_imgui_input = true;
        ImGui_ImplWin32_NewFrame();
        in_imgui_input = false;
        ImGui::NewFrame();
        ImGui::GetIO().MouseDrawCursor = true;
        draw_panel(g_state);
        ImGui::Render();

        if (FAILED(f.allocator->Reset())) return;
        if (FAILED(g_state.cmd_list->Reset(f.allocator.Get(), nullptr))) return;

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = f.backbuffer.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        g_state.cmd_list->ResourceBarrier(1, &barrier);

        g_state.cmd_list->OMSetRenderTargets(1, &f.rtv, FALSE, nullptr);
        ID3D12DescriptorHeap *heaps[] = {g_state.srv_heap.Get()};
        g_state.cmd_list->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_state.cmd_list.Get());

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        g_state.cmd_list->ResourceBarrier(1, &barrier);

        if (SUCCEEDED(g_state.cmd_list->Close())) {
            ID3D12CommandList *lists[] = {g_state.cmd_list.Get()};
            queue->ExecuteCommandLists(1, lists);
            const std::uint64_t sig = g_state.next_fence++;
            if (SUCCEEDED(queue->Signal(g_state.fence.Get(), sig))) f.fence_value = sig;
        }
    } catch (...) {}
}

void on_before_resize(void *) noexcept {
    try {
        std::lock_guard lock(g_state.mutex);
        release_buffers(g_state);
    } catch (...) {}
}

} // namespace

mhw::reflex::OverlayListener listener() noexcept {
    return {&g_state, on_before_present, on_before_resize};
}

bool visible() noexcept {
    return g_state.open.load(std::memory_order_relaxed);
}

} // namespace mhw::overlay
