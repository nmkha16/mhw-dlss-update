#include "host.hpp"
#include "../astera/astera_hooks.hpp"
#include "../common/known_wrappers.hpp"
#include "../continuous_dlaa/runtime.hpp"
#include "../plugin/plugin.hpp"
#include "../reflex/native_factory.hpp"
#include "../reflex/presentation.hpp"
#include "../scaled_temporal/stream_route.hpp"
#include "../temporal_present/observer.hpp"
#include "../../third_party/al/al_plugin.h"
#include <MinHook.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <vector>

namespace mhw::standalone {
namespace {
using Microsoft::WRL::ComPtr;

std::atomic<int> mode{0}; // 0 = undecided, 1 = astera, 2 = standalone
std::atomic<bool> bootstrap_started{};
int host_token{};
al_plugin_t *self_handle() noexcept {
    return reinterpret_cast<al_plugin_t *>(&host_token);
}

// --- al.hooks replacement (MinHook) -------------------------------------------
struct GameEntry {
    void *target{};
    al_hook_state_t state{AL_HOOK_FAILED};
};
std::mutex game_mutex;
std::vector<GameEntry> game_entries;

bool matches_pattern(const char *pattern, const unsigned char *at) noexcept {
    const auto nibble = [](char c) noexcept {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                      : -1;
    };
    unsigned n{};
    for (const char *p = pattern; *p;) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (p[0] == '?' && p[1] == '?') {
            p += 2;
            ++n;
            continue;
        }
        const int hi = nibble(p[0]), lo = hi < 0 ? -1 : nibble(p[1]);
        if (lo < 0 || at[n] != hi * 16 + lo) return false;
        p += 2;
        ++n;
    }
    return n >= 5;
}

std::uint32_t AL_CALL mh_game_hook(al_plugin_t *plugin, const al_hook_t *h) {
    if (plugin != self_handle() || !h || h->size < sizeof(al_hook_t) || !h->pattern || !h->address || !h->detour ||
        !h->next)
        return 0;
    if (!matches_pattern(h->pattern, static_cast<const unsigned char *>(h->address) - h->offset)) return 0;
    std::lock_guard lock(game_mutex);
    for (const auto &e : game_entries)
        if (e.target == h->address && e.state != AL_HOOK_FAILED) return 0;
    if (MH_CreateHook(h->address, h->detour, h->next) != MH_OK) return 0;
    if (MH_EnableHook(h->address) != MH_OK) {
        MH_RemoveHook(h->address);
        *h->next = nullptr;
        return 0;
    }
    game_entries.push_back({h->address, AL_HOOK_ACTIVE});
    return static_cast<std::uint32_t>(game_entries.size());
}

al_result_t AL_CALL mh_set_enabled(al_plugin_t *plugin, std::uint32_t handle, std::uint32_t enabled) {
    std::lock_guard lock(game_mutex);
    if (plugin != self_handle() || !handle || handle > game_entries.size() ||
        game_entries[handle - 1].state == AL_HOOK_FAILED)
        return AL_ERROR;
    auto &e = game_entries[handle - 1];
    const auto status = enabled ? MH_EnableHook(e.target) : MH_DisableHook(e.target);
    if (status != MH_OK && status != MH_ERROR_ENABLED && status != MH_ERROR_DISABLED) return AL_ERROR;
    e.state = enabled ? AL_HOOK_ACTIVE : AL_HOOK_DISABLED;
    return AL_OK;
}

al_hook_state_t AL_CALL mh_state(al_plugin_t *plugin, std::uint32_t handle) {
    std::lock_guard lock(game_mutex);
    return plugin == self_handle() && handle && handle <= game_entries.size() ? game_entries[handle - 1].state
                                                                              : AL_HOOK_FAILED;
}

const al_hooks_t standalone_game_hooks{sizeof(al_hooks_t), AL_HOOKS_VERSION, mh_game_hook, mh_set_enabled, mh_state};

void noop_begin(void *) {}
void noop_end(void *) {}

// --- al.d3d12 replacement (MinHook vtable chains) -----------------------------
std::mutex d3d12_mutex;
std::vector<mhw::astera::Hook> registered_hooks;
bool installed_family[6]{};

// Installs all registered detours for `family` on `object`'s vtable.
// Multiple detours on the same vtable slot are chained cleanly into a single
// MinHook patch: entry -> detour[0] -> detour[1] -> ... -> original.
bool install_family_hooks(mhw::astera::Family family, void *object) {
    const auto fam_idx = static_cast<std::uint32_t>(family);
    if (!object || fam_idx >= 6) return false;
    std::lock_guard lock(d3d12_mutex);
    if (installed_family[fam_idx]) return true;

    std::map<std::uint32_t, std::vector<mhw::astera::Hook>> by_slot;
    for (const auto &h : registered_hooks) {
        if ((h.method >> 16) == fam_idx) by_slot[h.method & 0xffffU].push_back(h);
    }
    auto *vtable = *static_cast<void ***>(object);
    if (!vtable) return false;

    bool all_ok = true;
    for (auto &[slot, chain] : by_slot) {
        if (chain.empty()) continue;
        void *target = vtable[slot];
        if (!target) {
            all_ok = false;
            continue;
        }
        // Wire internal chain links: chain[i].next -> chain[i+1].detour
        for (std::size_t i = 0; i + 1 < chain.size(); ++i) *chain[i].next = chain[i + 1].detour;
        // Hook target once: target -> chain[0].detour, original -> chain.back().next
        const auto cr = MH_CreateHook(target, chain[0].detour, chain.back().next);
        if (cr != MH_OK && cr != MH_ERROR_ALREADY_CREATED) {
            all_ok = false;
            continue;
        }
        const auto er = MH_EnableHook(target);
        if (er != MH_OK && er != MH_ERROR_ENABLED) all_ok = false;
    }
    installed_family[fam_idx] = all_ok;
    return all_ok;
}

using D3D12CreateDeviceFn = HRESULT(WINAPI *)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
D3D12CreateDeviceFn orig_D3D12CreateDevice{};
std::atomic<bool> device_hooked{};
std::atomic<bool> device_attached{};

void install_d3d12_vtables(ID3D12Device *device, IDXGIFactory2 *factory) {
    mhw::astera::Internal internal_scope;
    install_family_hooks(mhw::astera::device, device);
    if (factory) install_family_hooks(mhw::astera::factory, factory);

    // Temporary command queue + command list to discover their vtables.
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    if (SUCCEEDED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))) && queue) {
        install_family_hooks(mhw::astera::queue, queue.Get());

        ComPtr<ID3D12CommandAllocator> alloc;
        ComPtr<ID3D12GraphicsCommandList> list;
        if (SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))) &&
            SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr,
                                                IID_PPV_ARGS(&list))) &&
            list) {
            list->Close();
            install_family_hooks(mhw::astera::command_list, list.Get());
        }

        // Probe IDXGISwapChain3 vtable with a 1x1 composition swapchain.
        if (factory) {
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = 1;
            sd.Height = 1;
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = 2;
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ComPtr<IDXGISwapChain1> sc1;
            if (SUCCEEDED(factory->CreateSwapChainForComposition(queue.Get(), &sd, nullptr, &sc1)) && sc1) {
                ComPtr<IDXGISwapChain3> sc3;
                if (SUCCEEDED(sc1.As(&sc3)) && sc3) install_family_hooks(mhw::astera::swapchain, sc3.Get());
            }
        }
    }
}

void on_device_created_impl(IUnknown *adapter, D3D_FEATURE_LEVEL level, IUnknown *created_device) {
    if (!created_device || mhw::astera::internal_call()) return;
    if (device_attached.load(std::memory_order_acquire)) return;

    ComPtr<ID3D12Device> raw_device;
    if (FAILED(created_device->QueryInterface(IID_PPV_ARGS(&raw_device))) || !raw_device) return;
    if (device_attached.exchange(true)) return;

    // Wait for bootstrap_thread to create startup_ready and for worker() to
    // finish open_log() + accept_device() (hashing the 84 MB exe on disk).
    // Because D3D12CreateDevice has not returned yet, backend->device is null.
    for (int i = 0; i < 500 && !mhw::plugin::startup_ready; ++i) Sleep(5);
    if (mhw::plugin::startup_ready) WaitForSingleObject(mhw::plugin::startup_ready, 15000);

    ComPtr<IUnknown> native_dev_unk = mhw::wrappers::unwrap_reshade(raw_device.Get());
    ComPtr<ID3D12Device> native_dev;
    if (!native_dev_unk || FAILED(native_dev_unk.As(&native_dev))) native_dev = raw_device;

    ComPtr<IUnknown> native_adapter_unk = adapter ? mhw::wrappers::unwrap_reshade(adapter) : ComPtr<IUnknown>{};
    IUnknown *effective_adapter = native_adapter_unk ? native_adapter_unk.Get() : adapter;

    ComPtr<IDXGIFactory2> factory;
    try {
        factory = mhw::reflex::adapter_factory(effective_adapter);
    } catch (...) {}
    install_d3d12_vtables(native_dev.Get(), factory.Get());

    {
        mhw::plugin::Call call;
        if (mhw::plugin::accepting.load()) {
            std::lock_guard lock(mhw::plugin::sdk_mutex);
            if (mhw::plugin::accepting.load()) {
                try {
                    mhw::plugin::attach_device(effective_adapter, level, native_dev.Get());
                } catch (const std::exception &e) {
                    mhw::plugin::failed(e);
                }
            }
        }
    }
}

HRESULT WINAPI hk_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID riid, void **ppDevice) {
    const HRESULT hr = orig_D3D12CreateDevice(adapter, level, riid, ppDevice);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        on_device_created_impl(adapter, level, static_cast<IUnknown *>(*ppDevice));
    }
    return hr;
}

void hook_d3d12_create_device() {
    if (device_hooked.load()) return;
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12) d3d12 = LoadLibraryW(L"d3d12.dll");
    if (!d3d12) return;
    void *fn = reinterpret_cast<void *>(GetProcAddress(d3d12, "D3D12CreateDevice"));
    if (!fn) return;
    if (MH_CreateHook(fn, reinterpret_cast<void *>(&hk_D3D12CreateDevice),
                      reinterpret_cast<void **>(&orig_D3D12CreateDevice)) == MH_OK &&
        MH_EnableHook(fn) == MH_OK) {
        device_hooked.store(true);
    }
}

DWORD WINAPI bootstrap_thread(void *) noexcept {
    // Only wait for al_plugin_init() if an Astera Loader module is present in
    // the process; otherwise start standalone mode immediately so we hook
    // D3D12CreateDevice before the game creates its main device.
    const bool has_astera =
        GetModuleHandleW(L"AsteraLoader.dll") != nullptr || GetModuleHandleW(L"al_core.dll") != nullptr;
    if (has_astera) {
        for (int i = 0; i < 25; ++i) {
            if (mode.load(std::memory_order_acquire) == 1) return 0;
            Sleep(10);
        }
    }
    int expected = 0;
    if (!mode.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) return 0;

    // Standalone mode: initialize MinHook and wire mhw::astera.
    const auto mh = MH_Initialize();
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) return 1;

    mhw::astera::activate(noop_begin, noop_end, self_handle());
    mhw::astera::provide_game_hooks(&standalone_game_hooks, self_handle());

    registered_hooks.clear();
    mhw::reflex::presentation_astera_hooks(registered_hooks);
    mhw::temporal_present::observer::astera_hooks(registered_hooks);
    mhw::continuous_dlaa::astera_hooks(registered_hooks);
    mhw::scaled_temporal::stream_route::astera_hooks(registered_hooks);

    mhw::plugin::startup_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!mhw::plugin::startup_ready) return 1;

    hook_d3d12_create_device();

    const HANDLE wt = CreateThread(nullptr, 0, mhw::plugin::worker, nullptr, 0, nullptr);
    if (wt) CloseHandle(wt);
    WaitForSingleObject(mhw::plugin::startup_ready, 30000);
    return 0;
}
} // namespace

void start_bootstrap(HINSTANCE) noexcept {
    if (bootstrap_started.exchange(true)) return;
    const HANDLE t = CreateThread(nullptr, 0, bootstrap_thread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

void claim_astera_mode() noexcept {
    mode.store(1, std::memory_order_release);
}

bool is_standalone() noexcept {
    return mode.load(std::memory_order_acquire) == 2;
}

void wait_d3d12_hook() noexcept {
    for (int i = 0; i < 400 && !device_hooked.load(std::memory_order_acquire); ++i) Sleep(5);
}

} // namespace mhw::standalone

extern "C" __declspec(dllexport) void WINAPI mhw_standalone_device_created(IUnknown *adapter, D3D_FEATURE_LEVEL level,
                                                                           IUnknown *device) {
    mhw::standalone::on_device_created_impl(adapter, level, device);
}

extern "C" __declspec(dllexport) void WINAPI mhw_standalone_wait_d3d12_hook() {
    mhw::standalone::wait_d3d12_hook();
}
