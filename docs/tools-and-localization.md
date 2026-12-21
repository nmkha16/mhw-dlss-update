# Tools Page (Debug Log) & UI Localization

## Overview

Adds two new tabs to the Dear ImGui overlay (`Insert` by default):

1. **Tools (`debug_log = off` default, customizable overlay shortcut):**
   - **Overlay Shortcut:** Click the shortcut button to enter listen mode and press any key (including `Ctrl+<Key>`, `Shift+<Key>`, or `Ctrl+Shift+<Key>`; press `Esc` to cancel, or **Reset (Insert)** to restore default). Saved immediately to `overlay_key` in `mhw_dlss.ini`.
   - **Debug Log:** Controls verbose 20-second diagnostic heartbeat logging (`inputs-*.jsonl`, `fg_status`, `dlss_summary`, `frame_stats`, `latency`, `frame_heartbeat`).
   - Off by default during normal gameplay to avoid unnecessary periodic disk writes and render/present lock contention. Startup, mode changes, faults, and clean exit events are always logged.
   - When turned on (live toggle, persisted to `mhw_dlss.ini`), heartbeat JSON is buffered into memory (`std::ostringstream`) before flushing to disk so render/present locks are never held across file I/O.
2. **Languages (`language = en` default):**
   - Dropdown to switch the ImGui overlay live between **English** (`en`) and **简体中文 (Simplified Chinese)** (`zh`), persisted to `mhw_dlss.ini`.
   - Loads Windows' built-in CJK font (`C:\Windows\Fonts\msyh.ttc`, `msyh.ttf`, or `simhei.ttf`) with `GetGlyphRangesChineseSimplifiedCommon()` during ImGui initialization so Simplified Chinese renders crisply with zero bundled font assets.

## Configuration (`mhw_dlss.ini`)

- `debug_log = off` — `on` or `off` (default `off`).
- `language = en` — `en` (`english`) or `zh` (`zh_cn` / `chinese`, default `en`).

## Implementation

- [config.hpp](file:///c:/Applications/mhw-dlss-update/src/settings/config.hpp): `Language` enum, `debug_log` and `language` fields and parsers.
- [plugin.hpp](file:///c:/Applications/mhw-dlss-update/src/plugin/plugin.hpp) & [worker.cpp](file:///c:/Applications/mhw-dlss-update/src/plugin/worker.cpp): `debug_log_enabled` atomic gating the 20s heartbeat, with in-memory `std::ostringstream` buffering before flushing to `log`.
- [localization.hpp](file:///c:/Applications/mhw-dlss-update/src/overlay/localization.hpp): English / Simplified Chinese string helper (`tr(en, zh)`).
- [imgui_overlay.cpp](file:///c:/Applications/mhw-dlss-update/src/overlay/imgui_overlay.cpp): CJK font loading, localized labels across all tabs, plus new **Tools** and **Languages** tabs.

## Verification

1. Unit tests in [settings_config_tests.cpp](file:///c:/Applications/mhw-dlss-update/tests/settings_config_tests.cpp) verify `debug_log` and `language` parsing, shortcut combinations and round trips, and default fallbacks.
2. In-game verification (after next build): confirm `Debug Log` defaults to `Off`, toggling `Debug Log` live starts/stops 20s heartbeats, and switching **Languages** between `English` and `简体中文` updates all tabs cleanly with crisp Chinese glyphs.
3. Record a shortcut with Ctrl and Shift, close and reopen the overlay with it, then restart and repeat. Verify that Esc cancels a recording and **Reset (Insert)** restores the default.
