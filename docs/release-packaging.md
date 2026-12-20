# Modular Release Packaging

## Overview

[package_modular_release.ps1](file:///c:/Applications/mhw-dlss-update/tools/package_modular_release.ps1) builds a modular release `.zip` under `local\release\` (gitignored) where each numbered folder mirrors the `Monster Hunter World\` game directory:

1. `1. Core Mod (Required)/` — `winmm.dll`, `mhw_dlss\mhw_dlss.dll`, default `mhw_dlss\mhw_dlss.ini`, and open-source licenses.
2. `2. NVIDIA DLSS & Frame Gen (NVIDIA GPUs)/` — Streamline 2.14.16 + DLSS 310.9.16 DLLs and NVIDIA license files.
3. `3. AMD FSR 4 & FSR 3 FG (AMD, Intel, or NVIDIA + FSR3 FG)/` — FidelityFX SDK 2.4.0 DX12 DLLs (`mhw_dlss\fsr\*.dll`) and MIT license.
4. `4. Optional - MFG Unlocker for RTX 20-30-40/` — `mhw_dlss\MFGUnlocker.dll` (when `-MfgUnlockerDll` is supplied).
5. `5. Optional - DLSS 5 Neural Rendering (NVIDIA)/` — `mhw_dlss\dlss5\nvngx_dlssnr.dll` (when `-Dlss5Dll` is supplied).
6. `README.txt` — Quick install/uninstall instructions and vendor attribution ("uses NVIDIA DLSS, Streamline and Reflex").

## Modular / Fragmented File Safety

- **AMD / Intel without NVIDIA DLLs:** [device.cpp](file:///c:/Applications/mhw-dlss-update/src/plugin/device.cpp), [presentation.cpp](file:///c:/Applications/mhw-dlss-update/src/reflex/presentation.cpp), and [worker.cpp](file:///c:/Applications/mhw-dlss-update/src/plugin/worker.cpp) check `sdk_active` (`vendor == NVIDIA && sl.interposer.dll present`). When absent, Streamline/Reflex is skipped cleanly and the mod runs FSR 4 / 3.1.6 + FSR 3/4 FG + AMD Anti-Lag 2 + RCAS + ImGui directly on the native device/factory.
- **NVIDIA without DLSS 5, MFG Unlocker, or FSR DLLs:** Each optional backend fails closed with a clear ImGui status line and leaves the active path untouched.

## Usage

```powershell
powershell -ExecutionPolicy Bypass -File tools\package_modular_release.ps1 `
  -Version 0.41.0 `
  -MfgUnlockerDll "D:\SteamLibrary\steamapps\common\Monster Hunter World\mhw_dlss\MFGUnlocker.dll" `
  -Dlss5Dll "D:\SteamLibrary\steamapps\common\Monster Hunter World\mhw_dlss\dlss5\nvngx_dlssnr.dll"
```
