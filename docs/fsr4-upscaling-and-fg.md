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
  - If `nvngx_dlss.dll` is absent (e.g. AMD/Intel GPU), `ngx_startup` is bypassed when `upscaler == fsr`.

### 3. FSR 3 Frame Generation Integration (`fsr3_framegen.{hpp,cpp}`, `reflex/presentation.cpp`, `frame_generation/game_session_inputs.cpp`)
- When `fg_provider == fsr3` (or `auto` when DLSS-G is unavailable on AMD/Intel GPUs):
  - `Presentation` skips Streamline DLSS-G swap-chain wrapping and routes `CreateSwapChainForHwnd`, `Present`, `Present1`, and `ResizeBuffers` through `mhw::fsr3::*`.
  - On each frame, MHW's depth (`converted[0]`), motion vectors (`converted[1]`), HUD-less final scene (`HudlessPass`), and camera (`near`, `far`, `fov`, position, basis) are handed to `mhw::fsr3::prepare()` and `mhw::fsr3::set_hudless()`.
  - Dear ImGui overlay renders cleanly on the FSR 3 swap chain before present.

---

## Configuration (`mhw_dlss.ini`)

- `upscaler = dlss` — `dlss` or `fsr` (live-switchable in ImGui; defaults to `fsr` automatically on non-NVIDIA GPUs when FSR DLLs are present).
- `fg_provider = auto` — `auto`, `dlss`, or `fsr3` (`auto` picks DLSS-G on NVIDIA GPUs and FSR 3 / 4 FG otherwise; `fsr3` lets NVIDIA users run **DLSS Upscaling + FSR 3 Frame Generation**; switching provider takes effect on restart). The ImGui **Frame Generation** section always shows an **Active FG** line indicating which backend is currently running (`NVIDIA DLSS Frame Gen`, `AMD FSR 4 FG (<ver>)`, `AMD FSR 3 FG (<ver>)`, or `None (unavailable)`).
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
