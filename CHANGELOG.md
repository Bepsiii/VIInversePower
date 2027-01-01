# Changelog

All notable changes to **VIInversePower** (by **Bepsi**) are documented in this file.

> Disclaimer: Independent GTA VI mod by Bepsi, inspired by InversePower. Not affiliated with or endorsed by ikt or the original InversePower team.

## [2.6.0] - 2027-01-01

### Added
- **Unified Subcategory Menu Layout (Matching VIStancer v1.5.0):**
  - Reorganized every tab in both Basic (`QUICK DRIFT`) and Advanced (`PROFILES`, `TORQUE`, `GRIP`, `SETTINGS`) modes into tidy drill-down subcategories (`>` folders with live value previews, `< TAB / Subcategory` breadcrumb bar, and inline section headers) — zero scrolling on every view, with **`Enter / Right / A`** to enter and **`Backspace / Esc / B`** to return.
- **Native DualSense / DualSense Edge / DualShock 4 & Multi-Runner Controller Stack:**
  - Upgraded the background gamepad poller to a 4-layer stack: **XInput** + **SDL3** (skipping `"VISE Virtual Controller"`) + **Direct Windows HID Sony Reader** (DualSense `0x0CE6`, DualSense Edge `0x0DF2`, DualShock 4 `0x05C4`/`0x09CC`/`0x0BA0` over both USB & Bluetooth, shared non-exclusive handle, zero static DLL imports) + **`GameInput` PE IAT / `larp_hal.dll` fallback** (safely skipped when `native_input.dll` is loaded).

## [2.5.0] - 2026-12-26

### Added
- **Basic & Advanced UI Modes (`F` Key / `Y` / `Triangle` / `SETTINGS`):**
  - **Basic Mode (`QUICK DRIFT` | `SETTINGS`):** Clean single-screen tuner featuring Master ON/OFF, Drift Profile, Drift Power (Max Torque), Rear Grip (Min Friction), Handbrake Kick Boost, Mini Drift HUD, Save Car Override, Save INI, and **Switch to Advanced Mode**.
  - **Advanced Mode (`PROFILES` | `TORQUE` | `GRIP` | `TELEMETRY` | `SETTINGS`):** Unlocks every torque curve, speed taper, grip modulation, stability assist, and real-time 4-bar drift telemetry tab.
  - Instant one-tap switching via **`F`** (keyboard), **`Y` / `Triangle`** (controller), or `SETTINGS`, with a live `BASIC` / `ADVANCED` header badge.
- **Menu Position Toggle (`Top-Left` | `Top-Right`):** Dock VIInversePower to either top corner of the screen live inside `SETTINGS` (`menu_position = left | right`).
- **Full Last-Settings Persistence Across Restarts:** Automatically remembers and immediately flushes your last `ui_mode` (Basic/Advanced), `menu_position`, active tab, Master ON/OFF state, active drift profile, accent colour, Mini Drift HUD, Lock Controls, hotkeys, and controller bind in `VIInversePower.ini`.
- **VISE `1.0+` One-Folder Package Support (`vise.mod.json`):** Release ZIPs now include a `vise.mod.v1` manifest at the archive root for drag-and-drop VISE Manager installation while remaining 100% compatible with `Install-VIInversePower.cmd` and manual `plugins\` installs.

### Improved & Fixed
- **Ultra-Low Idle Overlay CPU & Instant Gamepad Wake:** Added lock-free `needs_render()` fast-path in `ExternalOverlay` (skips all Win32 window queries and sleeps 160 ms when closed and Mini HUD is inactive), stack UTF-16 buffers for text drawing, and `<1 ms` gamepad wake callbacks.
- **Fixed Accent Colour Swatch:** Fixed the `SETTINGS` accent colour preview swatch position for both Basic and Advanced modes.

## [2.4.1] - 2026-12-26

### Fixed
- **DualSense / PlayStation SDL3 Controller Support Alongside XInput:** Removed the `if (!any_xi)` gate in the gamepad polling thread so DualSense / DualShock / Switch controllers over SDL3 are polled cleanly even when a virtual XInput device or VODKA/Steam XInput slot 0 is active.
- **Other VISE Overlay Guard:** VIInversePower now checks `host->is_menu_open` before opening so it won't pop open on top of another active VISE overlay menu.

## [2.4.0] - 2026-12-24

### Added
- **Customizable Controller Menu Bind (`SETTINGS` tab & `VIInversePower.ini`):**
  - Rebind the controller open/close trigger live in-game — press **Left / Right** to cycle 12 built-in combos (`RB+Down`, `RB+Up`, `RB+Left`, `RB+Right`, `LB+Down`, `LB+Up`, `LB+Left`, `LB+Right`, `LB+RB`, `L3+R3`, `Back+Down`, or `Disabled`), **or press Enter / A** to hold and bind **any single button or multi-button combo** on Xbox (XInput) or PlayStation / Switch (SDL3).
  - Auto-saved to `VIInversePower.ini` as `pad_menu_bind = RB+Down` and displayed dynamically in the `TELEMETRY` info card.
- **Full 14-Button SDL3 Gamepad Support:** Added `Y`/`Triangle`, `Back`/`View`/`Share`, `Start`/`Options`, `L3`, and `R3` decoding to SDL3 polling alongside XInput.

## [2.3.0] - 2026-12-24

### Added
- **Overhauled Carbon Black UI:** Sleek compact `460px` smoked carbon black glass (`85%` mild transparency) with crisp white text, refined Regular/Semibold typography, and **8 live-switchable accent colours** (`Electric Cyan`, `Vice Magenta`, `Sunset Amber`, `Ice White`, `Emerald Mint`, `Crimson Red`, `Cobalt Blue`, `Royal Violet`), persisted to `VIInversePower.ini`.
- **Dedicated `SETTINGS` Tab with Live Press-Any-Key Hotkey Rebinding:** Press `Enter` on `Menu`, `Quick Toggle`, or `Reload INI` hotkey rows and press any key or `Ctrl`/`Shift`/`Alt` combo live in-game (`Esc` cancels), auto-saved to `VIInversePower.ini`.
- **Toast-Only Notifications:** Replaced GTA VI's native hint banner with clean top-center Carbon Black toast popups (matching VIStancer), including a toast when entering a car with a saved `[vehicle:0x...]` drift setup.

### Changed & Fixed
- **Default Bracket Hotkeys:** Switched defaults to **`Ctrl + ]`** (Open / Close Menu), **`Ctrl + Shift + ]`** (Quick Toggle ON/OFF), and **`Ctrl + Alt + ]`** (Reload INI) — pairing cleanly with VIStancer's **`Ctrl + [`** and rebindable live in **SETTINGS**.
- **Multi-Plugin Keyboard Input (`WH_KEYBOARD_LL`):** Switched external overlay input to a lock-free `WH_KEYBOARD_LL` hook chained via `CallNextHookEx` so VIInversePower and VIStancer work reliably side-by-side in Frame-Generation Safe Mode.

## [2.2.0] - 2026-12-24

### Added & Improved
- Optional `Mini Drift HUD`, `Tight / Lot (Gymkhana)` preset, spacious `576px` overlap-free telemetry cards, lock-free script-tick fast paths, straight-line/on-foot native short-circuits, and cached Direct2D gradient brushes.

## [2.1.0] - 2026-12-24

### Added
- Frame-Generation-safe Direct2D + DirectWrite interactive menu, Win32 Raw Input, async gamepad thread, per-car INI saving, camera-safe control lock, and GTA VI top-speed calibration (`66 m/s`).

## [2.0.0] - 2026-12-24

### Added
- Progressive drift grip, handbrake kick initiation, counter-steer bonus, yaw-rate spinout damping, drift profiles, and per-vehicle INI overrides.

## [1.0.0] - 2026-12-24

### Added
- Initial pure-native GTA VI / VISE port of dynamic InversePower drift torque compensation.
