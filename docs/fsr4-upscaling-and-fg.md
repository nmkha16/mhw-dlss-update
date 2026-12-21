# AMD FSR 4 / FSR 3.1.6 Upscaling & FSR 3/4 Frame Generation

## Overview

This document describes the integration of **AMD FidelityFX SDK 2.4.0** into `mhw-dlss-update`, adding:

1. **AMD FSR 4 / FSR 3.1.6 Upscaling (`src/fsr/fsr_upscaler.{hpp,cpp}`):**
   - Uses `amd_fidelityfx_loader_dx12.dll` + `amd_fidelityfx_upscaler_dx12.dll` (SDK 2.4.0, API version `4.1.2`).
   - Automatically selects **FSR 4.1** on supported AMD GPUs (Radeon RX 9000 / RX 7000 / RX 6000 with supported Adrenalin drivers) and **FSR 3.1.6** on all other DirectX 12 GPUs (NVIDIA, Intel, older AMD).
   - Feeds MHW's existing render-resolution color (`R11G11B10_FLOAT`), inverted depth (`R32_FLOAT`), render-pixel motion vectors (`R16G16_FLOAT`), jitter, and camera matrices through the exact same `InlineFrame` slot as DLSS — preserving Ultra Quality (77%), Custom render scale (50%–100%), RCAS sharpening, DLSS 5, Frame Generation HUD-less capture, and ReShade compatibility.
   - Live-switchable between **DLSS** and **FSR** in the ImGui overlay.
   - Works on non-NVIDIA GPUs without requiring `nvngx_dlss.dll`.

2. **AMD FSR 3 / FSR 4 Frame Generation (`src/fsr/fsr3_framegen.{hpp,cpp}`):**
   - Uses `amd_fidelityfx_loader_dx12.dll` + `amd_fidelityfx_framegeneration_dx12.dll` (SDK 2.4.0, swapchain API version `4.0.0`, frame generation API version `4.0.2`, `ffxDispatchDescFrameGenerationPrepareV2`).
   - Works on **all** DX12 GPUs, including **NVIDIA + DLSS Upscaling + FSR 3 Frame Generation** (as well as FSR + FSR 3 FG, DLSS + DLSS-G, and FSR + DLSS-G).
   - Controlled via `fg_provider = auto | dlss | fsr3` (switching between DLSS-G and FSR 3 FG requires a game restart because each owns its own DXGI swap-chain wrapper; toggling FSR 3 FG On/Off is live).

---

## Architecture (`src/fsr/`)

### 1. Dynamic SDK 2.4.0 Loader (`ffx_sdk2.hpp`)
- Loads signed AMD DLLs from `<mod_folder>\fsr\`:
  - `amd_fidelityfx_upscaler_dx12.dll`
  - `amd_fidelityfx_framegeneration_dx12.dll`
  - `amd_fidelityfx_loader_dx12.dll`
- Providers are loaded by full path first so the loader's name lookups resolve our copies cleanly without modifying the game's DLL search path.
- All AMD runtime binaries are kept outside git (MIT-licensed FidelityFX SDK 2.4.0; headers staged under `local/sdks/ffx-2.4.0/` or vendored minimal C ABI structs).

### 2. Upscaler Integration (`fsr_upscaler.{hpp,cpp}`, `dlss_sdk/inline.cpp`)
- `mhw::dlss_sdk::UpscalerBackend` (`dlss` or `fsr`) is selected live via `mhw_dlss.ini` (`upscaler = dlss | fsr`) or the ImGui **Upscaling** tab.
- In `InlineFrame` (`src/dlss_sdk/inline.cpp`):
  - When `upscaler == fsr`, `InlineFrame` skips NGX `CreateFeature` / `EvaluateFeature` and calls `mhw::fsr::evaluate(...)` using `p.raw[0]` (color), `converted[0]` (inverted depth), `converted[1]` (motion vectors), and `native` (output UAV).
  - Auto-exposure, HDR, and inverted-depth flags are enabled; camera near/far/FOV are forwarded from MHW's projection matrices.
  - The configuration worker selects FSR when the FidelityFX upscaler and loader are installed and the mod's `nvngx_dlss.dll` is absent. This takes effect before the device callback or NGX preparation, even with the shared package's `upscaler = dlss` default. Temporal preparation logs `ngx_skipped` for this installation. An NGX startup error is reported when arming the DLSS backend after presentation has attached.

### 3. FSR 3 Frame Generation Integration (`fsr3_framegen.{hpp,cpp}`, `reflex/presentation.cpp`, `frame_generation/game_session_inputs.cpp`)
- When `fg_provider == fsr3` (or `auto` when DLSS-G is unavailable on AMD/Intel GPUs):
  - `Presentation` skips Streamline DLSS-G swap-chain wrapping and routes `CreateSwapChainForHwnd`, `Present`, `Present1`, and `ResizeBuffers` through `mhw::fsr3::*`.
  - Each frame passes the converted depth and motion vectors to `mhw::fsr3::prepare()` and captures the final scene without UI through `mhw::fsr3::record_hudless()`.
   - Without Streamline, presentation tracks the game's real D3D12 queue and registers the swap chain with that queue. The standalone host hooks the actual DXGI swap chain on creation. A separate set of continuations covers the FidelityFX wrapper's `Present`, `Present1`, `GetBuffer`, `GetCurrentBackBufferIndex`, `ResizeBuffers` and `ResizeBuffers1` methods. The chains run on the Windows x64 COM ABI. Presentation holds the overlay queue and swap chain references through rendering and resize, releases its FFX context when retiring the chain, and uses the wrapper's own Present result. If the FFX chain or its hooks fail to initialize, it tries the original DXGI creation path.
   - ImGui uses the game queue on both routes and installs the hotkey on the first non-test Present. The overlay releases its back-buffer references before resize. The separate continuations let FidelityFX present internally from its own worker thread without routing those native calls as game frames.

### Frame generation lifetime during menu and resolution transitions

An offline game run with ReShade and FSR Frame Generation lost its device with `DXGI_ERROR_INVALID_CALL` following the startup Quality → Off → Quality refresh. Repeating the run with `fg_provider = dlss` and Streamline absent completed the same refresh and several subsequent FSR quality changes. This isolates the FidelityFX frame-generation path in that setup. The game log does not identify the first invalid GPU command.

- FidelityFX context preparation, swap-chain Present (including its interpolation callback), resize, and destruction use the same mutex. Scene recording skips frame-generation work when that mutex is busy so a recording thread can release the temporal renderer's lock without waiting on an SDK Present. [AMD Frame Generation API](https://gpuopen.com/manuals/fsr_sdk/techniques/frame-interpolation-api/)
- An interpolation context allocates for the display extent. A render-scale change resets history on the same context. The backend recreates it when the output dimensions or format change.
- The mod configures each frame before recording Prepare, then dispatches interpolation through the Present callback using the same frame ID. The context declares a HUD-less input format and its enabled configuration supplies a matching texture. Present disables interpolation when the current frame has no capture. In a standalone RTX 3060 fixture with the bundled analytical provider, enabling this context without supplying a HUD-less texture caused device removal with `DXGI_ERROR_INVALID_CALL` on the first frame. [AMD SDK 2.4 integration notes](https://gpuopen.com/learn/amd-fsr-sdk-2-4-rx-6000-ryzen-apus/)
- The HUD-less capture has eight descriptor pairs. Each pair retains its scene and is written only once per context. If a new scene exhausts that cache, the game presents a real frame. Resources survive until the SDK presentations and the graphics queue fence drain.
- Swap-chain resize checks the drain result before proceeding. A fence returning `UINT64_MAX` denotes device loss and cannot authorize resource release.
- Successful swap-chain retirement explicitly releases its GPU objects and fence event. The state is process-lived so DLL detach does not release ReShade-owned COM objects under the loader lock.

The corrected Release build passed a native D3D12 run and three separate runs with ReShade 6.8.0 on the RTX 3060. Each ReShade run covered 96 game Presents, including 76 with interpolation enabled, deliberately missing captures, render-scale changes, two swap-chain resizes and clean teardown. CTest passed 78 of 93 tests. The same 15 tests stopped at the missing D3D12 debug interface. An offline Monster Hunter: World run with the updated DLL and FSR Frame Generation enabled remains the end-to-end check.

---

## Configuration (`mhw_dlss.ini`)

- `upscaler = dlss` — `dlss` or `fsr` (live-switchable in ImGui; defaults to `fsr` automatically on non-NVIDIA GPUs when FSR DLLs are present).
- `fg_provider = auto` — `auto`, `dlss`, or `fsr3`. With `auto`, the mod selects DLSS-G on NVIDIA when the Streamline interposer is installed and tries FSR 3 / 4 FG otherwise. Use `fsr3` to pair DLSS Upscaling with FSR Frame Generation. Changing the provider takes effect on restart. The ImGui **Frame Generation** section shows the active provider.
- `antilag2 = on` — `on` or `off` (AMD Anti-Lag 2 on Radeon RX 5000+ with Adrenalin 24.7.1+, header-only via `third_party/amd-antilag2/ffx_antilag2_dx12.h`; automatically unavailable on NVIDIA/Intel).
- `antilag2_max_fps = 0` — optional AMD driver FPS cap when Anti-Lag 2 is active (`0` = unlimited, `0..1000`).

### AMD Anti-Lag 2 & Frame Generation Tagging
- Initialized once on AMD GPUs (`vendor == 0x1002`) via `AMD::AntiLag2DX12::Initialize(&ctx, device)` (`src/fsr/antilag2.cpp`).
- Calls `AMD::AntiLag2DX12::Update(&ctx, enabled, max_fps)` once per frame after `Present`.
- When FSR 3 / 4 Frame Generation is active, `before_present()` calls `AMD::AntiLag2DX12::MarkEndOfFrameRendering(&ctx)` and attaches `{&ctx, enabled}` to the FSR swapchain via `SetPrivateData(IID_IFfxAntiLag2Data, ...)` (`{5083ae5b-8070-4fca-8ee5-3582dd367d13}`) every frame so FidelityFX SDK 2.4.0 automatically calls `SetFrameGenFrameType(&ctx, interpolated)` before presenting each real vs generated frame.

---

## Verification

1. Build `mhw_dlss` and `settings_config_tests` with `/W4 /WX` (zero warnings); verify `settings_config_tests` passes for `upscaler` and `fg_provider`.
2. Deploy the 3 signed AMD FidelityFX SDK 2.4.0 DLLs to `D:\SteamLibrary\steamapps\common\Monster Hunter World\mhw_dlss\fsr\`.
3. In-game offline test (RTX 3060, DX12):
   - Switch **Upscaler** live between `DLSS` and `FSR` (`FSR 3.1.6`) and confirm upscaling, Ultra Quality / Custom %, RCAS, and DLSS 5 work.
   - Set **FG Provider** = `FSR 3 FG`, restart MHW, and verify **DLSS + FSR 3 Frame Generation** and **FSR + FSR 3 Frame Generation** both generate frames smoothly with HUD-less capture and ImGui overlay.
4. In a clean DX12 installation with folders 1 and 3, leave `upscaler = dlss` in the shared INI and start with `fg_provider = auto`. Check for `sdk_skipped`, `ngx_skipped` and a routed swap chain in the logs. Open the overlay with Insert, switch FSR quality, toggle FSR FG, and check resize, alt-tab and exit. Repeat with `fg_provider = dlss` to exercise the native swap chain without FidelityFX FG. The automated `reflex_present_result` test checks HRESULT propagation and single-Present behavior for direct DXGI and FidelityFX chains.

The Windows Release build and the presentation-result regression test passed. A standalone D3D12 smoke test on an RTX 3060 used the packaged AMD files to dispatch FSR 3.1.6 from 320×180 to 640×360. It verified the overlay callbacks on both native DXGI and FidelityFX swap chains across Present, ResizeBuffers and Present1. The full CTest run passed 78 of 93 tests. The other 15 require the D3D12 debug interface, which returned `0x887a002d` on the test machine. In-game overlay input, generated frames and Radeon FSR 4 remain to be tested.

## Stability fixes (FSR-only & non-ReShade)

- **Swapchain `GetDesc()` AB-BA deadlock without ReShade:** `mhw::fsr3::prepare()` runs on MHW's command-recording thread while holding `continuous_dlaa`'s lock. Calling `g_fg.swapchain->GetDesc(&desc)` there entered `FrameInterpolationSwapChain::GetDesc()` -> `dxgi.dll!CDXGISwapChain::GetDesc()`, which contended on DXGI's internal swapchain lock held by FidelityFX's background `presentThread`, deadlocking against MHW's Present/submission thread waiting on `continuous_dlaa`'s lock (ReShade previously masked this by returning a cached description). `mhw::fsr3` now caches swapchain width, height, and format once in `create_swapchain_for_hwnd()` and updates them via `after_resize()` from `Presentation`'s `resize_hook` / `resize1_hook`, so `prepare()` never calls into DXGI/FidelityFX swapchain methods.
- **Swapchain configuration & pacing:** `configure_fg(g_fg, true)` runs exclusively on the Present thread in `before_present()`, `Presentation::publish()` sets `PresentationContract::sdk_paced` for FidelityFX swapchains, and `change_dlss_mode()` pauses/restores `mhw::fsr3::set_enabled()` across live upscaler mode changes.
- **FSR-only upscaler availability guard:** Switching the upscaler dropdown to `NVIDIA DLSS` when Streamline/NGX DLLs are absent previously failed `ngx_startup::borrowed_initialization()` and stopped upscaling (`fault 47`). `runtime_modes.cpp` now refuses the switch pre-flight without stopping the active backend, and `imgui_overlay.cpp` marks unavailable backends as `(Unavailable)` in the dropdown.
- **Verified in-game:** Confirmed running cleanly on MHW DX12 in FSR-only mode (no NVIDIA DLLs, no ReShade) with FSR 3.1.6 upscaling + FSR 3 Frame Generation (2x) active through startup, boot refresh, main menu, and gameplay.
