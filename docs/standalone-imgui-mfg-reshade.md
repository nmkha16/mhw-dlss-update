# Standalone Loader, ImGui Overlay, MFG Unlocker & ReShade Support

## Overview

This document describes the design, implementation, configuration, and verification for:

1. **Streamline 2.14.16 & DLSS 310.9.16 SDK upgrade** (headers, runtime DLL SHA-256 pins, and packaging metadata).
2. **Dual-mode host architecture**:
   - **Standalone mode** (no Astera Loader required): runs directly when loaded via **Stracker's Loader** (`nativePC/plugins/mhw_dlss.dll`) or via one of our thin **system DLL proxies** (`dinput8.dll`, `version.dll`, `winhttp.dll`).
   - **Astera Loader mode**: preserves `al_plugin_info` / `al_plugin_init` exports so existing Astera Loader users keep full coexistence with other AL plugins.
3. **MFG Unlocker compatibility** (RTX 20 / 30 / 40 DLSS Frame Generation up to 6x).
4. **ReShade compatibility** (proxy detection and unwrapping for NGX/Streamline).
5. **Dear ImGui D3D12 overlay** replacing the CMFM in-game menu, with live settings control and `mhw_dlss.ini` persistence.

All MHW-specific rendering and input extraction modules (`continuous_dlaa/`, `render_resolution/`, `scaled_temporal/`, `temporal_present/`, `ngx_startup/`, `frame_generation/`, `reflex/`, `game_memory/`, `projection_binding/`) remain intact behind `mhw::astera`.

---

## Architecture

### 1. Dual-Mode Host (`src/standalone/`)

`mhw-dlss-update` routes all game-function hooks (`al.hooks`) and DXGI/D3D12 vtable detours (`al.d3d12`) through `src/astera/astera_hooks.hpp`.

- **Astera Loader mode:** When `al_plugin_init` is called by Astera Loader, `mhw_dlss.dll` registers hooks through AL's `al.hooks` and `al.d3d12` tables as before.
- **Standalone mode:** When `mhw_dlss.dll` is loaded outside Astera Loader (via Stracker's Loader `nativePC/plugins/` or a DLL proxy), `DllMain(DLL_PROCESS_ATTACH)` spawns a lightweight bootstrap thread (no heavy work under loader lock). If `al_plugin_init` is not invoked, the standalone host initializes:
  - **MinHook game-hook table (`al_hooks_t`):** Validates byte patterns (`al.scanner` hex syntax) and installs/enables/disables hooks via vendored MinHook (`third_party/minhook`).
  - **DXGI / D3D12 hook installer:** Hooks `D3D12CreateDevice` (from `d3d12.dll` / `D3D12Core.dll`). When the game creates its main D3D12 device:
    1. Detects and unwraps ReShade proxies if present (`IID_UnwrappedObject` / fence `GetDevice` fallback) so NGX and Streamline always receive the native `ID3D12Device` and `IDXGIFactory2`.
    2. Calls `mhw::plugin::attach_device(...)` (which initializes Streamline, checks capabilities, and installs `Presentation`).
    3. Installs all registered `al.d3d12` method detours (factory, device, command queue, command list, swap chain) via MinHook, wrapped with per-thread `begin_internal()` / `end_internal()` passthrough so Streamline's own internal DXGI/D3D12 calls bypass plugin detours.
    4. Invokes swapchain hook installation when the game creates its swap chain (`CreateSwapChain` / `CreateSwapChainForHwnd`).

### 2. Thin DLL Proxies (`src/proxy/`)

`MonsterHunterWorld.exe` imports `winmm.dll` at `t = 0.06s` (well before `D3D12CreateDevice`), while resolving `dxgi.dll`, `d3d12.dll`, and `version.dll` from `System32`. Our primary standalone entry point is therefore `winmm.dll` (forwarding all 180 `System32\winmm.dll` exports via MASM tail-jump stubs), which chain-loads in order:

1. `<game_dir>\d3d12.dll`, `<game_dir>\dxgi.dll`, or `<game_dir>\ReShade64.dll` (ReShade, if installed by the user; `d3d12.dll` is recommended for Streamline DLSS-G pacing)
2. **At most one** DLSS-G unlocker (`src/proxy/unlocker_select.hpp`):
   - `dlssg_for_sm86` in the dedicated container folder `<game_dir>\mhw_dlss\dlssg_sm86\` (`version.dll`, `dlssg_sm86.ini`, and `dlssg_sm86\backend\sm86_backend.dll` — also checked directly under `mhw_dlss\` or `<game_dir>\`), **or**
   - `<game_dir>\mhw_dlss\MFGUnlocker.dll`
   - Users should install **only one** unlocker at a time. As a safety fallback when both are present, `winmm.dll` queries `System32\dxgi.dll` to identify the NVIDIA GPU generation and loads only one: **RTX 20/30** prefers `dlssg_for_sm86`, **RTX 40** prefers `MFGUnlocker.dll`, and **RTX 50** skips both (native MFG).
3. `<game_dir>\mhw_dlss\mhw_dlss.dll`

### 2b. Startup Log Rotation (`src/common/log_path.hpp`, `src/plugin/worker.cpp`)

To prevent unbounded log accumulation across launches, `open_log()` rotates `<log_dir>` (default `mhw_dlss\logs`) into exactly two folders:
- `<log_dir>\current\` — the active session's JSONL log, crash log, NGX data, and Streamline `sdk-logs\`.
- `<log_dir>\prev\` — the immediately preceding session (previous `prev\` is deleted, previous `current\` is moved to `prev\` at startup).

This leaves `dinput8.dll` completely untouched for Stracker's Loader. Optional proxies (`dinput8.dll`, `version.dll`, `winhttp.dll`, `d3d12.dll`, `dxgi.dll`) are also built for other loader configurations.

### 3. MFG Unlocker, `dlssg_for_sm86` & ReShade Support (`src/common/known_wrappers.hpp`)

- **Detection:** Enumerates loaded process modules and checks unique exports (independent of DLL filename):
  - `MfgUnlockCoreLoaded` → **MFG Unlocker**
  - `DlssgMod_GetInfo` (from `sm86_backend.dll`, or its loaded `version.dll` proxy beside `dlssg_sm86\backend\sm86_backend.dll`) → **`dlssg_for_sm86`**
  - `ReShadeVersion` or `ReShadeRegisterAddon` → **ReShade**
- **Logging:** Emits a structured `known_wrappers` event at startup listing detected wrappers (module basename and version only; no user-identifying paths).
- **MFG Unlocker & `dlssg_for_sm86` compatibility:**
  - `describe_swap()` in `src/plugin/device.cpp` accepts swap-chain vtable methods belonging to `dxgi.dll` **or** a known wrapper module.
  - Streamline's runtime `slIsFeatureSupported(DLSS_G)` and `DLSSGState::numFramesToGenerateMax` are trusted directly (`src/settings/capabilities.hpp`), automatically unlocking 2x–6x (including 5x) on RTX 20 / 30 / 40 when either unlocker is active.
- **ReShade compatibility:**
  - Uses RE4R's single-device model: passes the game's `ID3D12Device*` directly to Streamline, NGX, DLSS, DLSS 5, and RCAS without unwrapping, so all D3D12 objects, hooks, and command lists share one consistent device identity.
  - Whitelists ReShade's module in `projection_binding/discovery.cpp` (`system_target()`), `plugin/device.cpp` (`describe_swap()`), `ngx_startup/startup.cpp`, and `reflex/live_frames.cpp`.
  - Recommended: install ReShade as `d3d12.dll` (instead of `dxgi.dll`) to avoid Streamline DLSS-G `window not focused` pacing stalls.

### 4. Dear ImGui D3D12 Overlay (`src/overlay/`)

- Replaces CMFM (`src/settings/menu.cpp`) with an in-process **Dear ImGui** overlay (`third_party/imgui/`, MIT License).
- **Rendering:** Hooks into `Presentation` right before the real `Present` / `Present1` call (on the native swap chain's current back buffer, using an owned D3D12 command allocator, command list, SRV descriptor heap, and per-buffer RTVs). Releases and recreates RTVs cleanly on `ResizeBuffers` and live FG swap-chain switches.
- **Input:** Subclasses the game window's `WndProc` (discovered from the swap chain's `HWND`):
  - Toggles visibility with a configurable hotkey (default: `Insert`, configurable via `overlay_key` in `mhw_dlss.ini`).
  - Captures mouse/keyboard messages while open and exposes cursor visibility.
  - Forwards NVIDIA Reflex's `latency_ping_message` window message to `mhw::reflex::request_latency_ping()` in standalone mode.
- **Reflex status:** The Status tab uses the runtime Reflex capability reported by device startup. It shows **Reflex: Unavailable** when Streamline is skipped or Reflex support is absent. The saved `reflex` preference in `mhw_dlss.ini` is used when Reflex is available.
- **Controls:** Live toggles for DLSS (Off / DLAA / Ultra Quality 77% / Quality 67% / Balanced 58% / Performance 50% / Custom 50%–100% slider), DLSS model (Transformer / CNN), Transformer preset (Recommended / J / K / L / M), RCAS Sharpness (0–100%, FidelityFX Robust Contrast Adaptive Sharpening in SDR sRGB and HDR10 PQ), Frame Generation (Off / 2x–6x / Dynamic + target FPS + Auto), Reflex (Off / On / Boost), plus a Status tab showing GPU, driver, detected wrappers (MFG Unlocker / ReShade), loader mode, and live FPS / FG / DLSS state. Saves changes back to `mhw_dlss.ini`.

---

## Configuration (`mhw_dlss.ini`)

New optional settings in `mhw_dlss.ini`:

- `dlss_mode` — now also supports `ultra_quality` (77%) and `custom` (uses `dlss_scale`).
- `dlss_scale = 77` — Custom DLSS render scale percentage (`50` to `100`, used when `dlss_mode = custom`).
- `overlay_key = insert` — Shortcut to toggle the ImGui overlay. Record a key or a Ctrl/Shift combination in **Tools → Overlay Shortcut**, or set `off` in the INI.

All existing keys (`dlss_mode`, `dlss_model`, `dlss_preset`, `sharpness`, `frame_generation`, `dynamic_target`, `frame_generation_auto`, `frame_generation_plugin`, `reflex`, `runtime_dir`, `log_dir`, etc.) remain fully backward-compatible.

---

## Verification

1. **Automated build & unit tests:**
   - Configure CMake with Streamline 2.14.16 (`MHW_STREAMLINE_SDK_ROOT`) and DLSS 310.9.16 (`MHW_NGX_SDK_ROOT`).
   - Build `mhw_dlss`, `dinput8`, `version`, `winhttp`, and all test targets with `/W4 /WX` (zero warnings).
   - Run `ctest --test-dir build -C Release` — all existing tests plus new unit tests for `known_wrappers`, `overlay_key` config parsing, and standalone host hooks pass.
2. **In-game offline verification (RTX 20/30 + MFG Unlocker + ReShade):**
   - Launch via Stracker's Loader (`nativePC/plugins/mhw_dlss.dll`) and via proxy (`dinput8.dll` / `version.dll` / `winhttp.dll`).
   - Verify startup log reports `known_wrappers` (MFG Unlocker / ReShade), `sdk: "2.14.16"`, `fg_support` = `eOk`, and `max_multiplier` up to 6x.
   - Toggle ImGui overlay with `Insert`, switch DLSS modes/presets live, toggle Frame Generation 2x–6x live, test window resize / Alt-Tab, and verify clean exit with no crash log.
3. **Core + AMD status:** Start with `reflex = boost` and no NVIDIA runtime DLLs. Confirm that the Status tab shows **Reflex: Unavailable** and the INI still has `reflex = boost`. With Streamline and Reflex available, confirm the Status tab shows **Reflex: Boost** for the same preference.

---

## Resolved Issues

- **Boot-time visual artifact (with or without ReShade):** On initial game boot into the 3D scene, MHW's screen-space sub-targets (volumetric fog / lighting tiles) could exhibit a square blocky grid artifact because `alpha_arm` installed the reduced render scale before the 3D title screen started. Fixed in `src/plugin/worker.cpp` by running a one-time `turn_off()` → `Sleep(150)` → `change_mode()` refresh once `evaluated_frames() >= 90` so MHW renders settled frames at native `1.0` scale before transitioning cleanly to the target scale (including when skipping the intro with Space). Verified in-game.
