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

## One-Click Drag-and-Drop Installer (`tools/Install_MHW_DLSS_FSR4.bat`)

Users can download `Install_MHW_DLSS_FSR4.bat` and drag `MHW_DLSS_FSR_Mod_v*.zip` onto it (or double-click it when placed in the same folder as the zip):

1. Auto-detects `Monster Hunter World` (`MonsterHunterWorld.exe`) via Steam App ID `582010` registry and `libraryfolders.vdf`, falling back to a Windows Folder Browser dialog.
2. Detects the active GPU via `Win32_VideoController`:
   - **RTX 50-series:** installs `1. Core Mod`, `2. NVIDIA DLSS & Frame Gen`, `3. AMD FSR 4 & FSR 3 FG`, and `5. DLSS 5` (skips `4. MFG Unlocker`).
   - **RTX 20 / 30 / 40-series:** installs all 5 folders including `4. MFG Unlocker`.
   - **AMD / Intel (non-NVIDIA):** installs only `1. Core Mod` and `3. AMD FSR 4 & FSR 3 FG`.
3. Preserves any existing `mhw_dlss\mhw_dlss.ini` on upgrade and backs up any pre-existing non-mod `winmm.dll` into `_mhw_dlss_backup\<timestamp>\`.

