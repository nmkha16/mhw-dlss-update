# MHW DLSS 4 + FSR 4 + Frame Generation + DLSS 5

An open-source standalone mod bringing modern upscaling, Frame Generation, low-latency, and neural rendering to **Monster Hunter: World** (PC, DirectX 12).

This project is a standalone fork of [wowo-dot/mhw-dlss-update](https://github.com/wowo-dot/mhw-dlss-update) ([Nexus Mods #8857](https://www.nexusmods.com/monsterhunterworld/mods/8857)) by [**wowodot**](https://next.nexusmods.com/profile/wowodot), building on its core DirectX 12 temporal extraction, jitter, motion vector, and HUD-less rendering pipeline.

**Download:** [GitHub Releases](https://github.com/nmkha16/mhw-dlss-update/releases)

## Features

- **Pure Standalone (`winmm.dll`):** No Astera Loader or external mod loader required. Works alongside **Stracker's Loader** (`dinput8.dll`) and **ReShade** (`d3d12.dll` / `dxgi.dll`, automatically chain-loaded).
- **Upscaling (live-switchable, SDR & HDR10):**
  - **NVIDIA DLSS 4 / DLAA** (`nvngx_dlss.dll` 310.9.16): Transformer (presets Recommended, J, K, L, M) and CNN models.
  - **AMD FSR 4 / FSR 3.1.6** (FidelityFX SDK 2.4.0): auto-selects FSR 4 on supported Radeon GPUs and FSR 3.1.6 on other DX12 GPUs (AMD, Intel, NVIDIA).
  - Modes: **DLAA (100%)**, **Ultra Quality (77%)**, **Quality (67%)**, **Balanced (58%)**, **Performance (50%)**, and **Custom (50%–100%)**.
  - Automatic texture mip-bias matching and **FidelityFX RCAS** sharpening (0%–100%, SDR & HDR10) on the HUD-free scene.
- **Frame Generation (HUD-less, SDR & HDR10):**
  - **NVIDIA DLSS Frame Generation** (Streamline 2.14.16): 2x–6x and Dynamic; supports RTX 20 / 30 via optional **[dlssg_for_sm86](https://github.com/sdli1995/dlssg_for_sm86)** (extract into `mhw_dlss\dlssg_sm86\`, automatically chain-loaded by `winmm.dll`) or RTX 20 / 30 / 40 via **MFG Unlocker** (install only one; if both are present, RTX 20/30 falls back to `dlssg_for_sm86` and RTX 40 falls back to MFG Unlocker).
  - **AMD FSR 3 / 4 Frame Generation (2x):** works on AMD, Intel, and NVIDIA GPUs — NVIDIA users can also pair **DLSS Upscaling + FSR 3 Frame Generation**.
- **Low Latency:**
  - **NVIDIA Reflex** (Off / On / On + Boost).
  - **AMD Anti-Lag 2** (Radeon RX 5000+, Adrenalin 24.7.1+) with automatic FSR Frame Generation real/generated frame tagging.
- **DLSS 5 Neural Rendering (Optional, NVIDIA):** multi-layer passes (1x–5x), resolution scaling (50%–100%), style/preset selection, and full tuning sliders.
- **Built-in Dear ImGui Overlay (`Insert`):**
  - Live controls, active FG provider indicator, and hover tooltips on all controls.
  - **Languages** tab: live switching between **English** and **Simplified Chinese (简体中文)**.
  - **Tools** tab: **Debug Log** toggle (`Off` by default to avoid periodic 20-second telemetry writes during normal play).
- **Modular / Fragmented File Safety:** AMD and Intel users do not need any NVIDIA DLLs (`sl.*.dll`, `nvngx_*.dll`). Every optional component fails closed if its DLL is absent.

## Requirements

- **Monster Hunter: World** on Steam with **DirectX 12 API** enabled (`Options > Display`; DirectX 11 is not supported). Tested on Steam build 15.23 (`MonsterHunterWorld.exe`).
- Windows 10/11 64-bit with **Hardware-accelerated GPU scheduling** enabled for DLSS Frame Generation (`Settings > System > Display > Graphics`).
- Microsoft Visual C++ 2015–2022 Redistributable (x64).

## Installation

### Automatic Install (Recommended)

1. Download both **`MHW_DLSS_FSR_Mod_v*.zip`** and **`Install_MHW_DLSS_FSR4.bat`** from [Releases](https://github.com/nmkha16/mhw-dlss-update/releases).
2. Drag **`MHW_DLSS_FSR_Mod_v*.zip`** directly onto **`Install_MHW_DLSS_FSR4.bat`** (or place both in the same folder and double-click `Install_MHW_DLSS_FSR4.bat`).
   - Auto-detects your `Monster Hunter World` folder via Steam (or opens a folder picker if not found).
   - Auto-detects your GPU and installs the right components:
     - **NVIDIA RTX 50-series:** Core + NVIDIA DLSS/FG + AMD FSR + DLSS 5 (uses native MFG, skips unlockers).
     - **NVIDIA RTX 40-series:** Core + NVIDIA DLSS/FG + AMD FSR + **MFG Unlocker** + DLSS 5.
     - **NVIDIA RTX 20 / 30-series:** Core + NVIDIA DLSS/FG + AMD FSR + **`dlssg_for_sm86`** + DLSS 5.
     - **AMD / Intel:** Core + AMD FSR only (zero NVIDIA files).
3. Launch Monster Hunter: World with **DirectX 12 API** enabled and press **`Insert`** to open the mod menu.

### Manual Install

Each numbered folder in `MHW_DLSS_FSR_Mod_v*.zip` mirrors the `Monster Hunter World` game folder:
1. **`1. Core Mod (Required)`** — extract `winmm.dll` and `mhw_dlss\` into the game folder.
2. **NVIDIA users:** extract **`2. NVIDIA DLSS & Frame Gen (NVIDIA GPUs)`** (plus optionally **`3. AMD FSR 4 & FSR 3 FG`**, **`4. Optional - dlssg_for_sm86 for RTX 20-30`** *or* **`5. Optional - MFG Unlocker for RTX 40`** — install only one, and **`6. Optional - DLSS 5 Neural Rendering (NVIDIA)`**).
3. **AMD / Intel users:** extract only **`3. AMD FSR 4 & FSR 3 FG (AMD, Intel, or NVIDIA + FSR3 FG)`**.

### Uninstall

Delete `winmm.dll` and the `mhw_dlss\` folder from your `Monster Hunter World` directory.

### Compatibility

- **Stracker's Loader:** works alongside `dinput8.dll`.
- **ReShade:** install ReShade for DirectX 12 as `d3d12.dll` (recommended) or `dxgi.dll`; `winmm.dll` chain-loads it automatically.
- Remove **OptiScaler** or other TAA/upscaler replacement mods before installing.

## Building

Requirements:
- Visual Studio 2022 (C++20 x64 toolset) and CMake 3.24+
- [NVIDIA DLSS SDK](https://github.com/NVIDIA/DLSS) 310.9.16 (`MHW_NGX_SDK_ROOT`)
- [NVIDIA Streamline SDK](https://github.com/NVIDIA-RTX/Streamline) 2.14.16 (`MHW_STREAMLINE_SDK_ROOT`)
- [AMD FidelityFX SDK](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) 2.4.0 signed DX12 runtime DLLs (headers are vendored under `third_party/ffx_api/` and `third_party/amd-antilag2/`)

```powershell
cmake -S . -B build -A x64 -DMHW_NGX_SDK_ROOT=<dlss sdk> -DMHW_STREAMLINE_SDK_ROOT=<streamline sdk>
cmake --build build --config Release --target mhw_dlss winmm settings_config_tests antilag2_tests
```

Packaging a modular release archive (into gitignored `local\release\`):

```powershell
powershell -ExecutionPolicy Bypass -File tools\package_modular_release.ps1 -Version 0.41.0
```

See [`docs/standalone-imgui-mfg-reshade.md`](docs/standalone-imgui-mfg-reshade.md), [`docs/fsr4-upscaling-and-fg.md`](docs/fsr4-upscaling-and-fg.md), [`docs/tools-and-localization.md`](docs/tools-and-localization.md), and [`docs/release-packaging.md`](docs/release-packaging.md) for architecture and implementation details.

## Credits and Licenses

- [**wowodot**](https://next.nexusmods.com/profile/wowodot) — original [mhw-dlss-update](https://github.com/wowo-dot/mhw-dlss-update) ([Nexus Mods #8857](https://www.nexusmods.com/monsterhunterworld/mods/8857)).
- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut (MIT).
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-Clause).
- **NVIDIA DLSS, Streamline, and Reflex:** this mod uses NVIDIA DLSS, Streamline and Reflex. It is not affiliated with, sponsored, or endorsed by NVIDIA. Unmodified NVIDIA runtime DLLs in release packages are governed by NVIDIA's licenses shipped in `mhw_dlss\licenses\`.
- **AMD FidelityFX SDK 2.4.0 & Anti-Lag 2 SDK** (MIT).
- **MFG Unlocker** (optional RTX 20/30/40 Multi-Frame Generation support).

Monster Hunter: World is a trademark of CAPCOM CO., LTD. Not affiliated with Capcom, NVIDIA, or AMD.

The mod's source code is released under the **MIT License** ([`LICENSE`](LICENSE)). Third-party notices are listed in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
