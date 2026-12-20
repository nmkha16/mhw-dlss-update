# DLSS 5 (Neural Rendering) Integration

## Overview

This document describes the port of **DLSS 5 (DLSS Neural Rendering, `nvngx_dlssnr.dll`, NGX feature 18)** from `re3r-dlss-fsr4` into `mhw-dlss-update`.

DLSS 5 runs as a neural post-processing filter on MHW's HUD-free final scene image (`fg_final_scene`, linear `R11G11B10_FLOAT` after tone mapping and before UI), right before RCAS sharpening and Frame Generation's HUD-less capture. Because it runs before the UI and HUD-less capture, generated frames inherit the DLSS 5 look while the HUD remains untouched.

---

## Architecture (`src/neural_rendering/`)

### 1. Dynamic `nvngx_dlssnr.dll` Loader & Parameter ABI (`nr_params.hpp`, `dlss5.cpp`)
- `nvngx_dlssnr.dll` is supplied locally by the user (never committed to git) in:
  - `<mod_folder>\dlss5\nvngx_dlssnr.dll`, or
  - `<mod_folder>\nvngx_dlssnr.dll`.
- If the DLL is missing or fails to initialize, DLSS 5 fails closed and leaves DLSS, RCAS, Reflex, and Frame Generation unaffected.
- Calls `nvngx_dlssnr.dll`'s own NGX D3D12 exports (`NVSDK_NGX_D3D12_Init_Ext`, `CreateFeature`, `EvaluateFeature`, `ReleaseFeature`) with feature ID `18` and application ID `0x0876232C`.
- Patches only `nvngx_dlssnr.dll`'s IAT entry for `GetModuleFileNameW` so its caller-identity check sees `"nvngx.dll"` for our module handle.
- Uses a self-contained MSVC-compatible `NVSDK_NGX_Parameter` implementation (`NrParams` in `src/neural_rendering/nr_params.hpp`, reverse-order MSVC overload vtable layout).

### 2. Multi-Layer (1–5 Passes) & Filter Resolution Scale (50%–100%)
- **Encoding (SDR & HDR10):**
  - Linear `R11G11B10_FLOAT` final scene is encoded to display-referred `0..1` (`RGBA16F`) using sRGB (SDR) or BT.2020 PQ at the game's white level (HDR10).
  - When `dlss5_scale < 100%`, a fused bilinear downsample + encode compute shader writes `in` at `(round(W * scale), round(H * scale))` (minimum 64×64, rounded to multiples of 8).
- **Multi-Layer Evaluation (`dlss5_passes = 1..5`):**
  - Creates `N` independent NGX feature handles (`feat[0..N-1]`, each with its own temporal history).
  - Ping-pongs `in` → `ping` / `out` across `N` sequential `EvaluateFeature` calls, feeding MHW's render-resolution depth (`R32_FLOAT`, inverted) and motion vectors (`R16G16_FLOAT`, render-pixel scale `1.0`).
- **Delta-Preserving Apply (Boost, Color Strength, Exposure):**
  - Input linear color is scaled by `dlss5_exposure` before sRGB/PQ encoding and reversed by `1 / dlss5_exposure` on decode so overall scene brightness stays matched.
  - The encoded-space delta (`enc_out - enc_in`) is blended between luminance-only (`dlss5_color_strength = 0`) and full RGB (`dlss5_color_strength = 1`), then scaled by `dlss5_boost` (`1.0`–`3.0`).
  - At `100%` scale: applies the delta directly onto `scene`, keeping SDR > 1.0 and HDR highlights intact.
  - Below `100%` scale: stores the signed encoded delta at filter resolution (`RGBA16F`), then bilinearly upscales and adds it to the full-resolution `scene` (preserving native high-frequency detail without shadow-ratio blowup).
- **Binding Restoration & Resource Retirement:**
  - Wraps GPU recording in `temporal_present::RestoreBindings` (identical to `sharpen::record`) so MHW's graphics/compute state is untouched.
  - On live resolution/setting changes, old feature handles and textures are retired safely after GPU completion (via `reset()` at drained rebuild or frame-delayed trash queue).

---

## Configuration (`mhw_dlss.ini`)

- `dlss5 = off` — `on` or `off` (live toggle in ImGui).
- `dlss5_style = cinematic` — `default` (0), `natural` (1), or `cinematic` (2).
- `dlss5_preset = 0` — Model preset `0` to `4`.
- `dlss5_intensity = 1.0` — Overall strength `0.0` to `1.0`.
- `dlss5_local_tone = 1.0` — Broad light/color response `0.0` to `2.0`.
- `dlss5_local_structure = 1.0` — Fine detail `0.0` to `2.0`.
- `dlss5_skin = 1.0` — Skin detail `0.0` to `2.0`.
- `dlss5_passes = 1` — Multi-layer pass count `1` to `5`.
- `dlss5_scale = 100` — DLSS5 Resolution percentage `50` to `100` (50%–100%).
- `dlss5_boost = 1.0` — Neural delta amplification `1.0` to `3.0` (zero extra GPU cost).
- `dlss5_color_strength = 1.0` — Color grading blend `0.0` (game colors) to `1.0` (DLSS 5 colors).
- `dlss5_exposure = 1.0` — Input exposure multiplier `0.25` to `4.0` (reversed on output).
- `dlss5_auto_mask = off` — `on` or `off` (`DLSSNR.UseAutoMask`).

---

## Verification

1. Build `mhw_dlss` and `settings_config_tests` with `/W4 /WX` (zero warnings); verify `settings_config_tests` passes for all new `dlss5_*` config keys.
2. Deploy `nvngx_dlssnr.dll` to `mhw_dlss\dlss5\nvngx_dlssnr.dll`.
3. In-game offline test (DX12): toggle **DLSS 5** on in the `Insert` overlay → **DLSS 5** tab, verify multi-layer (1–5 passes), filter resolution slider (50%–100%), style/preset/intensity/tone/structure/skin controls, and coexistence with DLSS + RCAS + Frame Generation (2x–6x).
