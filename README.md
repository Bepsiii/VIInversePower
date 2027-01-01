# VIInversePower

Dynamic drift torque compensation, progressive grip modulation, spinout stability, and a clean Carbon Black Frame-Gen-safe tuning menu for **Grand Theft Auto VI** via **VI Script Extender (VISE)**.

> **Credits & Disclaimer:** Created by **Bepsi** ([GitHub](https://github.com/Bepsiii) | [LibertyCity](https://libertycity.net/user/Bepsi/)) as an independent clean-room GTA VI plugin inspired by *InversePower*. Not affiliated with, sponsored by, or endorsed by `ikt`, the original InversePower team, or Rockstar Games.

---

## Controls

All keyboard hotkeys **and the controller open/close bind** can be rebound live inside the **`SETTINGS`** tab (`Enter`/`A` → press any key or controller combo, `Left`/`Right` to cycle controller presets, `Esc` cancels):

| Default Input | Action |
|---|---|
| **`Ctrl + ]`** or **`RB / R1 + D-Pad Down`** | Open / Close VIInversePower Menu |
| **`Ctrl + Shift + ]`** | Quick Toggle VIInversePower ON / OFF |
| **`Ctrl + Alt + ]`** | Hot-reload `VIInversePower.ini` from disk |
| **`F`** or **`Y` / `Triangle`** *(in menu)* | Switch between Basic (`QUICK DRIFT`) & Advanced Mode |

---

## Features (v2.6.0)

- **Basic & Advanced UI Modes + Tidy Subcategories (`F` Key / `Y` / `Triangle` / `SETTINGS`):**
  - **Shared Design Language with VIStancer:** Clean drill-down subcategories (`>` folders with live value previews, breadcrumb bar, and inline section headers) — zero scrolling on every view (`Enter / Right / A` opens, `Backspace / Esc / B` returns).
  - **Basic Mode (`QUICK DRIFT` | `SETTINGS`):** Master ON/OFF, Drift Profile, **`Drift Tuning >`** *(Max Torque, Rear Grip, Handbrake Kick)*, Mini Drift HUD, Save Car Override, Save INI, and **Switch to Advanced Mode**.
  - **Advanced Mode (`PROFILES` | `TORQUE` | `GRIP` | `TELEMETRY` | `SETTINGS`):** Organized folders for Power & Torque Output, Slip Angle Curve, Speed Taper Feedback, Progressive Drift Friction, Handbrake / Clutch Kick, Stability & Spinout Assist, Safety Filters, live 4-bar telemetry, and full settings.
  - **4-Layer Controller Support (Xbox, DualSense, DualSense Edge, DualShock 4 & Multi-Runner):** XInput + SDL3 + direct Windows HID Sony DualSense/DS4 (USB & Bluetooth) + `GameInput` IAT / `larp_hal.dll` fallback — dynamically loaded on a background thread with zero extra DLL imports.
  - **Full Last-Settings Persistence:** Automatically remembers your last UI mode (`Basic` / `Advanced`), menu position (`Top-Left` / `Top-Right`), last active tab, Master ON/OFF state, active drift profile, accent colour, hotkeys, and controller bind across game restarts.

- **Overhauled Carbon Black UI (Mild Transparency + White Text + 8 Accent Colours):**
  - Sleek compact `460px` smoked carbon glass (`85%` opacity) with crisp white text, refined Regular/Semibold typography, and **8 live-switchable accent colours** (`Electric Cyan`, `Vice Magenta`, `Sunset Amber`, `Ice White`, `Emerald Mint`, `Crimson Red`, `Cobalt Blue`, `Royal Violet`) saved to `VIInversePower.ini`.
  - **5 Clean Tabs:** `PROFILES`, `TORQUE`, `GRIP`, `TELEMETRY`, and `SETTINGS`.
  - **Toast-Only Popups:** Clean top-center Carbon Black status popups (toggle ON/OFF, profile switches, INI reload, and entering a car with a saved drift override) instead of GTA VI's bulky native hint banner.
  - **Live Keyboard & Controller Rebinding:** Rebind Menu, Quick Toggle, Reload hotkeys, and **Controller Menu Bind** (12 built-in combos, live press-any-button/combo capture on Xbox XInput & PlayStation/Switch SDL3, or `Disabled`) directly in-game without editing INI files.
  - **Frame-Generation Safe & Multi-Plugin Safe:** External Direct2D + DirectWrite overlay with cached brushes, lock-free `WH_KEYBOARD_LL` keyboard input, and zero DX12 `Present` / `register_hud` hooks.
  - Optional **Mini Drift HUD** (`SETTINGS` tab) shows a sleek bottom-center drift pill only while actively sliding.
- **6 Drift Modes + Per-Car Saving:**
  - `Balanced`, `Street / Classic`, `Drift / Deep Angle`, `Heavy Sedan (Intruder)`, `Tight / Lot (Gymkhana)`, and `Custom`, plus one-click `[vehicle:0xMODELHASH]` saving.
- **Optimized Pure-Native Physics Engine:**
  - Lock-free script-tick fast paths, on-foot & straight-line native short-circuits, progressive grip modulation (`SET_VEHICLE_FRICTION_OVERRIDE` cleanly reset via `-1.0`), handbrake kick surge, counter-steer stability, yaw-rate spinout damping, and GTA VI-calibrated top-speed scaling.

---

## Requirements & Installation

- **Grand Theft Auto VI** (`1.0.2.1`) with **VI Script Extender (VISE `0.9.8+`)** installed (works with **VODKA** or any runner with VISE).
- **Automatic:** Run `Install-VIInversePower.cmd`, or drag-and-drop the ZIP into **VISE `1.0+` Manager** (`vise.mod.json` included).
- **Manual:** Copy `VIInversePower.asi` and `VIInversePower.ini` into `<RunnerDir>\plugins\`.

---

## Official Downloads

- Official releases are hosted exclusively on **GitHub**, **GTA6-Mods**, and **LibertyCity** ([Bepsi's Profile](https://libertycity.net/user/Bepsi/)). Unauthorized reuploads or mirrors on third-party websites are not permitted.
