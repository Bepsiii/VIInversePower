#include "ui_menu.hpp"
#include "pad_input.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace invpower {

namespace {

constexpr uint16_t kPadUp    = PAD_UP;
constexpr uint16_t kPadDown  = PAD_DOWN;
constexpr uint16_t kPadLeft  = PAD_LEFT;
constexpr uint16_t kPadRight = PAD_RIGHT;
constexpr uint16_t kPadStart = PAD_START;
constexpr uint16_t kPadBack  = PAD_BACK;
constexpr uint16_t kPadL3    = PAD_L3;
constexpr uint16_t kPadR3    = PAD_R3;
constexpr uint16_t kPadLB    = PAD_LB;
constexpr uint16_t kPadRB    = PAD_RB;
constexpr uint16_t kPadA     = PAD_A;
constexpr uint16_t kPadB     = PAD_B;
constexpr uint16_t kPadX     = PAD_X;
constexpr uint16_t kPadY     = PAD_Y;

static inline vise_str_view_t sv(const char* s) {
    return vise_str_view_t{ s, s ? std::strlen(s) : 0 };
}
static inline float clampf(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool is_modifier_vk(uint32_t vk) noexcept {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
}

static uint8_t vise_mods_to_mask(uint32_t mods) noexcept {
    uint8_t m = MOD_NONE;
    if (mods & VISE_KEY_MOD_CTRL)  m |= MOD_CTRL;
    if (mods & VISE_KEY_MOD_SHIFT) m |= MOD_SHIFT;
    if (mods & VISE_KEY_MOD_ALT)   m |= MOD_ALT;
    return m;
}

static bool matches_hotkey(HotkeyBinding b, uint32_t vk, uint32_t mods) noexcept {
    if (!b.valid()) return false;
    return (vk == b.vk) && (vise_mods_to_mask(mods) == b.mods);
}

enum class RowId : uint16_t {
    None = 0,
    OpenSubmenu,

    // Master & Profiles
    MasterEnabled,
    ActiveProfile,
    PresetProfile,
    SaveCarOverride,
    ClearCarOverride,
    SaveAllIni,

    // Torque
    MaxTorque,
    MaxPowerPct,
    AutoScaleTopSpeed,
    MinAngle,
    MaxAngle,
    AngleExponent,
    SpinoutCutoff,
    SpeedFull,
    SpeedZero,
    MinSpeedFactor,

    // Grip & Assist
    DriftFrictionMin,
    FrictionStartAngle,
    ReduceGripAngle,
    KickTorqueBonus,
    KickFrictionDip,
    KickDuration,
    CountersteerBonus,
    YawDampStrength,
    YawDampStart,
    RequireAllWheels,
    DisableOnHandbrake,
    AffectMotorcycles,

    // Settings
    UiMode,
    MenuPosition,
    AccentColor,
    MenuHotkey,
    ToggleHotkey,
    ReloadHotkey,
    PadMenuBind,
    MiniHud,
    LockControls,
    DebugTelemetry,
    ResetAllBinds,
    ReloadIni,
};

struct RowDef {
    enum class Kind : uint8_t { Header, Submenu, Slider, Toggle, Action, Cycle, Hotkey };
    Kind        kind;
    RowId       id;
    int         arg;
    const char* label;
    const char* desc;
    float       val;
    float       lo;
    float       hi;
    float       def_val;
    char        val_text[48];
    bool        toggle_val;
    bool        capturing;
};

static RowDef make_header(const char* title) {
    RowDef r{};
    r.kind  = RowDef::Kind::Header;
    r.id    = RowId::None;
    r.label = title;
    r.desc  = "";
    return r;
}

static RowDef make_submenu(int sub_id, const char* label, const char* desc, const char* preview) {
    RowDef r{};
    r.kind  = RowDef::Kind::Submenu;
    r.id    = RowId::OpenSubmenu;
    r.arg   = sub_id;
    r.label = label;
    r.desc  = desc;
    if (preview && *preview) {
        std::snprintf(r.val_text, sizeof(r.val_text), "%s  >", preview);
    } else {
        std::snprintf(r.val_text, sizeof(r.val_text), ">");
    }
    return r;
}

static RowDef make_row(
    RowDef::Kind kind, RowId id, const char* label, const char* desc,
    float val, float lo, float hi, float def_val,
    const char* val_text, bool toggle_val, bool capturing = false, int arg = 0)
{
    RowDef r{};
    r.kind       = kind;
    r.id         = id;
    r.arg        = arg;
    r.label      = label;
    r.desc       = desc;
    r.val        = val;
    r.lo         = lo;
    r.hi         = hi;
    r.def_val    = def_val;
    r.toggle_val = toggle_val;
    r.capturing  = capturing;
    if (val_text) std::snprintf(r.val_text, sizeof(r.val_text), "%s", val_text);
    return r;
}

struct RowList {
    RowDef items[24]{};
    int    count = 0;
    void clear() noexcept { count = 0; }
    void push_back(const RowDef& r) noexcept { if (count < 24) items[count++] = r; }
    int size() const noexcept { return count; }
    const RowDef& operator[](int i) const noexcept { return items[i]; }
};

static bool has_px_text(const vise_draw_api_v1* d) {
    return d && d->size >= offsetof(vise_draw_api_v1, measure_text_px) + sizeof(void*) && d->draw_text_px != nullptr;
}

static void draw_txt(
    const vise_draw_api_v1* d, float x, float y, const char* text,
    float px, int32_t weight, float r, float g, float b, float a,
    int32_t align = VISE_TEXT_ALIGN_LEFT)
{
    if (!text || !*text) return;
    vise_str_view_t s = sv(text);
    if (has_px_text(d)) {
        d->draw_text_px(d->ctx, x + 0.7f, y + 0.8f, s, px, weight, 0.0f, 0.0f, 0.0f, a * 0.28f, align);
        d->draw_text_px(d->ctx, x, y, s, px, weight, r, g, b, a, align);
    } else if (d && d->draw_text) {
        d->draw_text(d->ctx, x + 0.7f, y + 0.8f, s, px / 16.0f, 0.0f, 0.0f, 0.0f, a * 0.28f, align);
        d->draw_text(d->ctx, x, y, s, px / 16.0f, r, g, b, a, align);
    }
}

static const char* fmt_x(char (&b)[48], float v)   { std::snprintf(b, sizeof(b), "%.2fx", v); return b; }
static const char* fmt_px(char (&b)[48], float v)  { std::snprintf(b, sizeof(b), "+%.2fx", v); return b; }
static const char* fmt_pct(char (&b)[48], float v) { std::snprintf(b, sizeof(b), "+%.0f%%", v); return b; }
static const char* fmt_p0(char (&b)[48], float v)  { std::snprintf(b, sizeof(b), "%.0f%%", v * 100.0f); return b; }
static const char* fmt_deg(char (&b)[48], float v) { std::snprintf(b, sizeof(b), "%.1f deg", v); return b; }
static const char* fmt_kmh(char (&b)[48], float v) { std::snprintf(b, sizeof(b), "%.0f km/h", v); return b; }
static const char* fmt_f2(char (&b)[48], float v)  { std::snprintf(b, sizeof(b), "%.2f", v); return b; }
static const char* fmt_sec(char (&b)[48], float v) { std::snprintf(b, sizeof(b), "%.2fs", v); return b; }
static const char* fmt_rps(char (&b)[48], float v) { std::snprintf(b, sizeof(b), "%.2f r/s", v); return b; }

static bool is_settings_submenu(uint8_t sub) noexcept {
    return sub == 11 || sub == 12 || sub == 13;
}

static const char* submenu_breadcrumb_name(uint8_t sub) noexcept {
    switch (sub) {
    case 1:  return "QUICK DRIFT  /  Drift Tuning";
    case 2:  return "PROFILES  /  Built-in Drift Profiles";
    case 3:  return "PROFILES  /  Car Override (This Model)";
    case 4:  return "TORQUE  /  Power & Torque Output";
    case 5:  return "TORQUE  /  Slip Angle Curve";
    case 6:  return "TORQUE  /  Speed Taper Feedback";
    case 7:  return "GRIP  /  Progressive Drift Friction";
    case 8:  return "GRIP  /  Handbrake / Clutch Kick";
    case 9:  return "GRIP  /  Stability & Spinout Assist";
    case 10: return "GRIP  /  Safety & Vehicle Filters";
    case 11: return "SETTINGS  /  Appearance & Layout";
    case 12: return "SETTINGS  /  Keybinds & Controller";
    case 13: return "SETTINGS  /  HUD, Controls & Config";
    default: return "";
    }
}

static void build_settings_view(uint8_t sub, const UiTelemetrySnapshot& snap, int capture_id, RowList& rows) {
    rows.clear();
    if (sub == 0) {
        char look_prev[48];
        std::snprintf(look_prev, sizeof(look_prev), "%s | %s",
            snap.advanced_mode ? "Adv" : "Basic", accent_info(snap.accent_color).name);
        std::string bind_prev = format_hotkey(snap.menu_key);
        rows.push_back(make_submenu(11, "Appearance & Layout", "Switch Basic/Advanced UI mode, corner position & accent colour", look_prev));
        rows.push_back(make_submenu(12, "Keybinds & Controller", "Rebind menu, toggle, reload hotkeys & controller combo (DualSense / Xbox / HID)", bind_prev.c_str()));
        rows.push_back(make_submenu(13, "HUD, Controls & Config", "Mini Drift HUD, control locking, debug logging & INI reload",
            snap.lock_controls ? "Locked" : "Unlocked"));
        return;
    }

    if (sub == 11) { // Appearance & Layout
        char mode_val[48];
        std::snprintf(mode_val, sizeof(mode_val), "< %s >", snap.advanced_mode ? "Advanced" : "Basic");
        char pos_val[48];
        std::snprintf(pos_val, sizeof(pos_val), "< %s >", snap.menu_pos_right ? "Top-Right" : "Top-Left");
        char acc_val[48];
        std::snprintf(acc_val, sizeof(acc_val), "< %s >", accent_info(snap.accent_color).name);
        rows.push_back(make_row(RowDef::Kind::Cycle, RowId::UiMode, "UI Mode", "Switch between Basic (Quick Drift) and Advanced (full physics & telemetry)", 0, 0, 1, 0, mode_val, false));
        rows.push_back(make_row(RowDef::Kind::Cycle, RowId::MenuPosition, "Menu Position", "Dock menu on Top-Left or Top-Right corner of the screen (auto-saved)", 0, 0, 1, 0, pos_val, false));
        rows.push_back(make_row(RowDef::Kind::Cycle, RowId::AccentColor, "UI Accent Colour", "Left/Right or Enter to switch accent colour (auto-saved)", 0, 0, 7, 0, acc_val, false));
    } else if (sub == 12) { // Keybinds & Controller
        std::string mk = (capture_id == 1) ? "PRESS ANY KEY..."   : format_hotkey(snap.menu_key);
        std::string tk = (capture_id == 2) ? "PRESS ANY KEY..."   : format_hotkey(snap.toggle_key);
        std::string rk = (capture_id == 3) ? "PRESS ANY KEY..."   : format_hotkey(snap.reload_key);
        std::string pb = (capture_id == 4) ? "PRESS PAD COMBO..." : format_pad_binding(snap.pad_menu_bind);
        rows.push_back(make_row(RowDef::Kind::Hotkey, RowId::MenuHotkey, "Menu Hotkey", "Enter then press ANY key or Ctrl/Shift/Alt combo (Esc cancels)", 0, 0, 0, 0, mk.c_str(), false, capture_id == 1));
        rows.push_back(make_row(RowDef::Kind::Hotkey, RowId::ToggleHotkey, "Quick Toggle Hotkey", "Enter then press ANY key or modifier combo (Esc cancels)", 0, 0, 0, 0, tk.c_str(), false, capture_id == 2));
        rows.push_back(make_row(RowDef::Kind::Hotkey, RowId::ReloadHotkey, "Reload INI Hotkey", "Enter then press ANY key or modifier combo (Esc cancels)", 0, 0, 0, 0, rk.c_str(), false, capture_id == 3));
        rows.push_back(make_row(RowDef::Kind::Hotkey, RowId::PadMenuBind, "Controller Menu Bind", "Left/Right to cycle presets, or Enter/A to press any pad combo (Esc cancels)", 0, 0, 0, 0, pb.c_str(), false, capture_id == 4));
        rows.push_back(make_row(RowDef::Kind::Action, RowId::ResetAllBinds, "Reset All Binds to Defaults", "Restore Ctrl+], Ctrl+Shift+], Ctrl+Alt+] & RB+Down controller bind", 0, 0, 0, 0, "RESET", false));
    } else if (sub == 13) { // HUD, Controls & Config
        rows.push_back(make_row(RowDef::Kind::Toggle, RowId::MiniHud, "Mini Drift HUD (While Sliding)", "Show compact bottom-center angle/torque pill only while sliding", 0, 0, 1, 0, snap.mini_hud ? "ON" : "OFF", snap.mini_hud));
        rows.push_back(make_row(RowDef::Kind::Toggle, RowId::LockControls, "Lock Controls While Open", "Block driving/menus while open (keeps camera orbit 100% free)", 0, 0, 1, 1, snap.lock_controls ? "ON" : "OFF", snap.lock_controls));
        rows.push_back(make_row(RowDef::Kind::Toggle, RowId::DebugTelemetry, "Debug Telemetry in vise.log", "Log live angle, yaw, torque & friction every 0.5s while drifting", 0, 0, 1, 0, snap.debug_log_telemetry ? "ON" : "OFF", snap.debug_log_telemetry));
        rows.push_back(make_row(RowDef::Kind::Action, RowId::ReloadIni, "Reload VIInversePower.ini", "Reload all settings & vehicle overrides from disk", 0, 0, 0, 0, "RELOAD", false));
    }
}

static void build_current_rows(
    bool adv,
    int tab_idx,
    int basic_tab,
    uint8_t sub,
    const UiTelemetrySnapshot& snap,
    int capture_id,
    RowList& rows)
{
    rows.clear();
    const DriftTuning& t = snap.tuning;
    char b[48];
    char prev[48];

    // Shared Settings tab (Basic tab 1 or Advanced tab 4)
    if ((!adv && basic_tab == 1) || (adv && tab_idx == 4)) {
        build_settings_view(sub, snap, capture_id, rows);
        return;
    }

    // ==================== BASIC MODE (QUICK DRIFT) ====================
    if (!adv) {
        if (sub == 0) {
            char prof_val[48];
            std::snprintf(prof_val, sizeof(prof_val), "< %s >", profile_name(snap.active_profile));
            if (t.drift_friction_min >= 0.995f) {
                std::snprintf(prev, sizeof(prev), "%.2fx | Stock", t.max_torque_mult);
            } else {
                std::snprintf(prev, sizeof(prev), "%.2fx | %.2f", t.max_torque_mult, t.drift_friction_min);
            }
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::MasterEnabled, "InversePower Master", "Enable or disable dynamic drift torque compensation", 0, 0, 1, 1, snap.enabled ? "ON" : "OFF", snap.enabled));
            rows.push_back(make_row(RowDef::Kind::Cycle, RowId::ActiveProfile, "Drift Profile", profile_summary(snap.active_profile), 0, 0, 5, 0, prof_val, false));
            rows.push_back(make_submenu(1, "Drift Tuning", "Fine-tune max torque power, rear grip friction & handbrake kick boost", prev));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::MiniHud, "Mini Drift HUD (While Sliding)", "Show compact live angle & torque readout only while drifting", 0, 0, 1, 0, snap.mini_hud ? "ON" : "OFF", snap.mini_hud));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::SaveCarOverride, "Save Car Override (This Model)", "Persist current drift setup specifically for this vehicle model", 0, 0, 0, 0, snap.has_car_override ? "SAVED" : "SAVE", false));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::SaveAllIni, "Save All Settings to INI", "Save active profile, sliders, accent & hotkeys to disk", 0, 0, 0, 0, "SAVE", false));
            rows.push_back(make_row(RowDef::Kind::Cycle, RowId::UiMode, "Switch to Advanced Mode", "Unlock all 5 tabs (Torque, Grip, Telemetry & Settings) or press F / Y", 0, 0, 1, 0, "< Basic >", false));
        } else if (sub == 1) { // Basic Drift Tuning
            char fric_txt[48];
            if (t.drift_friction_min >= 0.995f) std::snprintf(fric_txt, sizeof(fric_txt), "1.00 (STOCK)");
            else std::snprintf(fric_txt, sizeof(fric_txt), "%.2f", t.drift_friction_min);
            rows.push_back(make_header("QUICK DRIFT TUNING"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MaxTorque, "Drift Power (Max Torque)", "Peak wheel torque multiplier while sliding (1.00x = stock)", t.max_torque_mult, 1.0f, 8.0f, 3.20f, fmt_x(b, t.max_torque_mult), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::DriftFrictionMin, "Rear Grip (Min Friction)", "Progressive slip in deep drift (1.00 = stock, lower = looser)", t.drift_friction_min, 0.40f, 1.00f, 0.78f, fric_txt, false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::KickTorqueBonus, "Handbrake Kick Boost", "Extra torque surge right after tapping handbrake", t.kick_torque_bonus, 0.0f, 3.0f, 0.85f, fmt_px(b, t.kick_torque_bonus), false));
        }
        return;
    }

    // ==================== ADVANCED MODE ====================
    if (tab_idx == 0) { // PROFILES
        if (sub == 0) {
            char prof_val[48];
            std::snprintf(prof_val, sizeof(prof_val), "< %s >", profile_name(snap.active_profile));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::MasterEnabled, "VIInversePower Enabled", "Master switch for drift torque & grip physics", 0, 0, 1, 1, snap.enabled ? "ON" : "OFF", snap.enabled));
            rows.push_back(make_row(RowDef::Kind::Cycle, RowId::ActiveProfile, "Active Drift Profile", "Left/Right or Enter to switch drift preset immediately", 0, 0, 5, 0, prof_val, false));
            rows.push_back(make_submenu(2, "Built-in Drift Profiles", "Balanced, Street/Classic, Drift/Deep Angle, Heavy Sedan & Tight/Lot", profile_name(snap.active_profile)));
            rows.push_back(make_submenu(3, "Car Override (This Model)", "Save or clear a custom drift setup tied to this vehicle model", snap.has_car_override ? "SAVED" : "None"));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::SaveAllIni, "Save All Settings to INI", "Save active profile, sliders, accent & hotkeys to disk", 0, 0, 0, 0, "SAVE", false));
        } else if (sub == 2) { // Built-in Drift Profiles
            rows.push_back(make_row(RowDef::Kind::Action, RowId::PresetProfile, "Balanced (Default)", "Smooth all-rounder: 3.20x torque, 0.78 grip, yaw assist", 0, 0, 0, 0, snap.active_profile == DriftProfile::Balanced ? "ACTIVE" : "APPLY", false, false, static_cast<int>(DriftProfile::Balanced)));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::PresetProfile, "Street / Classic", "Pure classic InversePower: stock grip, 2.35x torque", 0, 0, 0, 0, snap.active_profile == DriftProfile::Street ? "ACTIVE" : "APPLY", false, false, static_cast<int>(DriftProfile::Street)));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::PresetProfile, "Drift / Deep Angle", "Deep angle drift spec: 3.85x torque, 0.66 grip, strong kick", 0, 0, 0, 0, snap.active_profile == DriftProfile::Drift ? "ACTIVE" : "APPLY", false, false, static_cast<int>(DriftProfile::Drift)));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::PresetProfile, "Heavy Sedan (Intruder)", "Heavy 4-door / muscle spec: 4.10x torque, 0.70 grip, stability", 0, 0, 0, 0, snap.active_profile == DriftProfile::Heavy ? "ACTIVE" : "APPLY", false, false, static_cast<int>(DriftProfile::Heavy)));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::PresetProfile, "Tight / Lot (Gymkhana)", "Low-speed lot & figure-8 drifting: 3.75x torque, 0.68 grip", 0, 0, 0, 0, snap.active_profile == DriftProfile::Tight ? "ACTIVE" : "APPLY", false, false, static_cast<int>(DriftProfile::Tight)));
        } else if (sub == 3) { // Car Override
            rows.push_back(make_row(RowDef::Kind::Action, RowId::SaveCarOverride, "Save Car Override (This Model)", "Persist current drift setup specifically for this vehicle model", 0, 0, 0, 0, snap.has_car_override ? "OVERWRITE" : "SAVE", false));
            rows.push_back(make_row(RowDef::Kind::Action, RowId::ClearCarOverride, "Clear Car Override", "Remove saved per-vehicle override for this model", 0, 0, 0, 0, snap.has_car_override ? "CLEAR" : "NONE", false));
        }
    } else if (tab_idx == 1) { // TORQUE
        if (sub == 0) {
            std::snprintf(prev, sizeof(prev), "%.2fx | +%.0f%%", t.max_torque_mult, t.max_power_boost_pct);
            std::string pwr_prev(prev);
            std::snprintf(prev, sizeof(prev), "%.0f - %.0f deg", t.min_angle_deg, t.max_angle_deg);
            std::string ang_prev(prev);
            std::snprintf(prev, sizeof(prev), "%.0f - %.0f km/h", t.speed_full_kmh, t.speed_zero_kmh);
            std::string spd_prev(prev);

            rows.push_back(make_submenu(4, "Power & Torque Output", "Max torque multiplier, engine power boost & auto top-speed scaling", pwr_prev.c_str()));
            rows.push_back(make_submenu(5, "Slip Angle Curve", "Deadzone angle, full boost angle, curve exponent & spinout cutoff", ang_prev.c_str()));
            rows.push_back(make_submenu(6, "Speed Taper Feedback", "Full boost speed, high-speed negative feedback taper & min factor", spd_prev.c_str()));
        } else if (sub == 4) { // Power & Torque Output
            rows.push_back(make_header("TORQUE & ENGINE BOOST"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MaxTorque, "Max Torque Multiplier", "Peak wheel torque compensation (1.00x = stock)", t.max_torque_mult, 1.0f, 8.0f, 3.20f, fmt_x(b, t.max_torque_mult), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MaxPowerPct, "Max Power Boost %", "Extra top-speed engine power during drift (0% = torque only)", t.max_power_boost_pct, 0.0f, 100.0f, 28.0f, fmt_pct(b, t.max_power_boost_pct), false));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::AutoScaleTopSpeed, "Auto-Scale By Top Speed", "Give slower/heavier sedans slightly more torque than supercars", 0, 0, 1, 1, t.auto_scale_by_top_speed ? "ON" : "OFF", t.auto_scale_by_top_speed));
        } else if (sub == 5) { // Slip Angle Curve
            rows.push_back(make_header("DRIFT ANGLE RESPONSE"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MinAngle, "Deadzone Angle", "Minimum slide angle before compensation engages", t.min_angle_deg, 1.0f, 25.0f, 4.0f, fmt_deg(b, t.min_angle_deg), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MaxAngle, "Full Boost Angle", "Slide angle reaching 100% torque compensation", t.max_angle_deg, 20.0f, 80.0f, 55.0f, fmt_deg(b, t.max_angle_deg), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::AngleExponent, "Entry Curve Exponent", "<1.0 = snappier entry, 1.0 = linear, >1.0 = gentler entry", t.angle_exponent, 0.45f, 2.50f, 0.85f, fmt_f2(b, t.angle_exponent), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::SpinoutCutoff, "Spinout Cutoff Angle", "Tapers torque off smoothly past this angle", t.spinout_cutoff_deg, 55.0f, 90.0f, 78.0f, fmt_deg(b, t.spinout_cutoff_deg), false));
        } else if (sub == 6) { // Speed Taper Feedback
            rows.push_back(make_header("SPEED FEEDBACK TAPER"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::SpeedFull, "Full Boost Speed", "Speed receiving 100% of configured torque boost", t.speed_full_kmh, 20.0f, 120.0f, 50.0f, fmt_kmh(b, t.speed_full_kmh), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::SpeedZero, "High-Speed Taper", "High speed where negative feedback tapers boost down", t.speed_zero_kmh, 80.0f, 300.0f, 185.0f, fmt_kmh(b, t.speed_zero_kmh), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::MinSpeedFactor, "Min Speed Factor", "Residual boost kept at/above High-Speed Taper", t.min_speed_factor, 0.0f, 1.0f, 0.18f, fmt_p0(b, t.min_speed_factor), false));
        }
    } else if (tab_idx == 2) { // GRIP
        if (sub == 0) {
            if (t.drift_friction_min >= 0.995f) std::snprintf(prev, sizeof(prev), "Stock");
            else std::snprintf(prev, sizeof(prev), "%.2f grip", t.drift_friction_min);
            std::string fric_prev(prev);

            std::snprintf(prev, sizeof(prev), "+%.2fx | %.2fs", t.kick_torque_bonus, t.kick_duration_s);
            std::string kick_prev(prev);

            std::snprintf(prev, sizeof(prev), "CS %.0f%% | %.0f%%", t.countersteer_bonus * 100.0f, t.yaw_damping_strength * 100.0f);
            std::string stab_prev(prev);

            rows.push_back(make_submenu(7, "Progressive Drift Friction", "Drift friction minimum, start angle & optional hard reduce-grip", fric_prev.c_str()));
            rows.push_back(make_submenu(8, "Handbrake / Clutch Kick", "Initiation torque surge, brief grip dip & decay duration", kick_prev.c_str()));
            rows.push_back(make_submenu(9, "Stability & Spinout Assist", "Counter-steer stability bonus & yaw-rate spinout damping", stab_prev.c_str()));
            rows.push_back(make_submenu(10, "Safety & Vehicle Filters", "All-wheels check, handbrake pause & motorcycle toggle",
                t.require_all_wheels ? "4W Check" : "Custom"));
        } else if (sub == 7) { // Progressive Drift Friction
            char fric_txt[48];
            if (t.drift_friction_min >= 0.995f) std::snprintf(fric_txt, sizeof(fric_txt), "1.00 (STOCK)");
            else std::snprintf(fric_txt, sizeof(fric_txt), "%.2f", t.drift_friction_min);
            char red_txt[48];
            if (t.reduce_grip_angle_deg < 0.5f) std::snprintf(red_txt, sizeof(red_txt), "OFF");
            else std::snprintf(red_txt, sizeof(red_txt), "%.0f deg", t.reduce_grip_angle_deg);

            rows.push_back(make_header("PROGRESSIVE GRIP MODULATION"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::DriftFrictionMin, "Drift Friction Min", "Progressive slip during drifts (1.00 = stock, lower = looser)", t.drift_friction_min, 0.40f, 1.00f, 0.78f, fric_txt, false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::FrictionStartAngle, "Friction Start Angle", "Slip angle where progressive grip softening begins", t.friction_start_angle_deg, 2.0f, 35.0f, 8.0f, fmt_deg(b, t.friction_start_angle_deg), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::ReduceGripAngle, "Hard Reduce-Grip Angle", "Optional binary low-grip assist above this angle (0 = OFF)", t.reduce_grip_angle_deg, 0.0f, 65.0f, 0.0f, red_txt, false));
        } else if (sub == 8) { // Handbrake / Clutch Kick
            rows.push_back(make_header("HANDBRAKE INITIATION SURGE"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::KickTorqueBonus, "Handbrake Kick Bonus", "Extra torque burst right after releasing handbrake", t.kick_torque_bonus, 0.0f, 3.0f, 0.85f, fmt_px(b, t.kick_torque_bonus), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::KickFrictionDip, "Handbrake Kick Grip Dip", "Brief extra friction softening right after handbrake tap", t.kick_friction_dip, 0.0f, 0.35f, 0.10f, fmt_f2(b, t.kick_friction_dip), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::KickDuration, "Handbrake Kick Duration", "Decay length of the handbrake initiation surge", t.kick_duration_s, 0.0f, 1.50f, 0.55f, fmt_sec(b, t.kick_duration_s), false));
        } else if (sub == 9) { // Stability & Spinout Assist
            rows.push_back(make_header("COUNTER-STEER & YAW PROTECTION"));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::CountersteerBonus, "Counter-Steer Bonus", "Extra torque stability while counter-steering into a slide", t.countersteer_bonus, 0.0f, 1.0f, 0.25f, fmt_p0(b, t.countersteer_bonus), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::YawDampStrength, "Yaw Spinout Damping", "Cuts torque & restores grip if rear whips too fast", t.yaw_damping_strength, 0.0f, 1.0f, 0.75f, fmt_p0(b, t.yaw_damping_strength), false));
            rows.push_back(make_row(RowDef::Kind::Slider, RowId::YawDampStart, "Yaw Damping Start", "Yaw angular speed where spinout protection kicks in", t.yaw_damping_start_rps, 0.5f, 4.0f, 1.35f, fmt_rps(b, t.yaw_damping_start_rps), false));
        } else if (sub == 10) { // Safety & Vehicle Filters
            rows.push_back(make_header("ACTIVATION FILTERS"));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::RequireAllWheels, "Require All Wheels", "Never boost while airborne", 0, 0, 1, 1, t.require_all_wheels ? "ON" : "OFF", t.require_all_wheels));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::DisableOnHandbrake, "Disable On Handbrake", "Pause torque boost while holding handbrake", 0, 0, 1, 0, t.disable_on_handbrake ? "ON" : "OFF", t.disable_on_handbrake));
            rows.push_back(make_row(RowDef::Kind::Toggle, RowId::AffectMotorcycles, "Affect Motorcycles", "Apply drift compensation to bikes too", 0, 0, 1, 0, t.affect_motorcycles ? "ON" : "OFF", t.affect_motorcycles));
        }
    }
}

static int first_interactive_row(const RowList& rows) noexcept {
    for (int i = 0; i < rows.size(); ++i) {
        if (rows[i].kind != RowDef::Kind::Header) return i;
    }
    return 0;
}

static int step_interactive_row(const RowList& rows, int cur, int dir) noexcept {
    const int n = rows.size();
    if (n <= 0) return 0;
    for (int tries = 0; tries < n; ++tries) {
        cur = (cur + dir + n) % n;
        if (rows[cur].kind != RowDef::Kind::Header) return cur;
    }
    return 0;
}

} // namespace

UiMenu::UiMenu(InversePowerEngine& engine) : engine_(engine) {}

UiMenu::~UiMenu() {
    shutdown();
}

void UiMenu::start_pad_thread() {
    std::lock_guard<std::mutex> lk(pad_stop_mtx_);
    if (pad_started_) return;
    pad_stop_    = false;
    pad_started_ = true;
    pad_thread_  = std::thread(&UiMenu::pad_thread_main, this);
}

void UiMenu::shutdown() {
    {
        std::lock_guard<std::mutex> lk(pad_stop_mtx_);
        pad_stop_ = true;
    }
    pad_cv_.notify_all();
    if (pad_thread_.joinable()) {
        pad_thread_.join();
    }
    pad_started_ = false;
    open_atomic_.store(false, std::memory_order_relaxed);
    engine_.set_ui_open_hint(false);
    engine_.set_game_controls_locked(false);
}

void UiMenu::sync_from_engine() {
    std::lock_guard<std::mutex> lk(mtx_);
    int lt = engine_.last_tab();
    if (lt >= 0 && lt < static_cast<int>(Tab::Count)) {
        tab_ = static_cast<Tab>(lt);
    }
    int bt = engine_.last_basic_tab();
    if (bt >= 0 && bt < 2) {
        basic_tab_ = bt;
    }
    submenu_      = Submenu::None;
    parent_row_   = 0;
    selected_row_ = 0;
}

void UiMenu::toggle_menu() {
    std::lock_guard<std::mutex> lk(mtx_);
    open_ = !open_;
    capture_target_    = CaptureTarget::None;
    pad_capture_armed_ = false;
    pad_capture_peak_  = 0;
    open_atomic_.store(open_, std::memory_order_relaxed);
    engine_.set_ui_open_hint(open_);
    if (!open_) {
        held_left_ = held_right_ = held_up_ = held_down_ = false;
    }
    wake_overlay();
}

void UiMenu::clamp_selection_to_interactive() {
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (rows.size() <= 0) {
        selected_row_ = 0;
        return;
    }
    if (selected_row_ < 0 || selected_row_ >= rows.size() || rows[selected_row_].kind == RowDef::Kind::Header) {
        selected_row_ = first_interactive_row(rows);
    }
}

void UiMenu::enter_submenu(Submenu sub) {
    parent_row_   = selected_row_;
    submenu_      = sub;
    selected_row_ = 0;
    clamp_selection_to_interactive();
}

void UiMenu::exit_submenu() {
    submenu_      = Submenu::None;
    selected_row_ = parent_row_;
    clamp_selection_to_interactive();
}

void UiMenu::handle_action_back() {
    if (capture_target_ != CaptureTarget::None) {
        bool was_pad = (capture_target_ == CaptureTarget::PadMenu);
        capture_target_    = CaptureTarget::None;
        pad_capture_armed_ = false;
        pad_capture_peak_  = 0;
        engine_.push_toast(was_pad ? "Controller bind capture cancelled" : "Hotkey capture cancelled", 1.8);
        return;
    }
    if (submenu_ != Submenu::None) {
        exit_submenu();
        return;
    }
    open_ = false;
    open_atomic_.store(false, std::memory_order_relaxed);
    engine_.set_ui_open_hint(false);
    held_left_ = held_right_ = held_up_ = held_down_ = false;
}

void UiMenu::handle_toggle_ui_mode() {
    capture_target_    = CaptureTarget::None;
    pad_capture_armed_ = false;
    pad_capture_peak_  = 0;
    bool next_adv = !engine_.advanced_mode();
    engine_.set_advanced_mode(next_adv);

    const bool stay_in_settings_sub = is_settings_submenu(static_cast<uint8_t>(submenu_));
    if (next_adv) {
        tab_ = (basic_tab_ == 1 || stay_in_settings_sub) ? Tab::Settings : Tab::Profiles;
    } else {
        basic_tab_ = (tab_ == Tab::Settings || stay_in_settings_sub) ? 1 : 0;
    }
    engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
    if (!stay_in_settings_sub) {
        submenu_      = Submenu::None;
        parent_row_   = 0;
        selected_row_ = 0;
    }
    clamp_selection_to_interactive();
}

void UiMenu::handle_action_up() {
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (rows.size() <= 0) return;
    selected_row_ = step_interactive_row(rows, selected_row_, -1);
}

void UiMenu::handle_action_down() {
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (rows.size() <= 0) return;
    selected_row_ = step_interactive_row(rows, selected_row_, +1);
}

void UiMenu::handle_tab_delta(int delta) {
    capture_target_    = CaptureTarget::None;
    pad_capture_armed_ = false;
    pad_capture_peak_  = 0;
    submenu_           = Submenu::None;
    parent_row_        = 0;
    if (!engine_.advanced_mode()) {
        basic_tab_ = (basic_tab_ + delta + 2) % 2;
        engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
        selected_row_ = 0;
        return;
    }
    int t = (static_cast<int>(tab_) + delta + static_cast<int>(Tab::Count)) % static_cast<int>(Tab::Count);
    tab_ = static_cast<Tab>(t);
    engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
    selected_row_ = 0;
}

void UiMenu::handle_action_adjust(int dir, bool fine, bool coarse) {
    if (dir == 0) return;
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (selected_row_ < 0 || selected_row_ >= rows.size()) return;
    const RowDef& r = rows[selected_row_];

    if (r.kind == RowDef::Kind::Submenu) {
        if (dir > 0) enter_submenu(static_cast<Submenu>(r.arg));
        return;
    }

    float mult = fine ? 0.25f : (coarse ? 3.0f : 1.0f);

    switch (r.id) {
    case RowId::MasterEnabled:   engine_.toggle_enabled(false); return;
    case RowId::ActiveProfile: {
        int n = static_cast<int>(DriftProfile::Count);
        int next = (static_cast<int>(snap.active_profile) + dir + n) % n;
        engine_.set_profile(static_cast<DriftProfile>(next), false);
        return;
    }
    case RowId::UiMode:          handle_toggle_ui_mode(); return;
    case RowId::MenuPosition:    engine_.toggle_menu_pos(); return;
    case RowId::AccentColor:     engine_.cycle_accent_color(dir); return;
    case RowId::PadMenuBind:     engine_.cycle_pad_menu_bind(dir); return;
    case RowId::MiniHud:
        engine_.set_mini_hud(!snap.mini_hud);
        engine_.save_config_to_ini(false);
        return;
    case RowId::LockControls:
        engine_.set_lock_controls(!engine_.lock_controls());
        engine_.save_config_to_ini(false);
        return;
    case RowId::DebugTelemetry:
        engine_.set_debug_telemetry(!snap.debug_log_telemetry);
        engine_.save_config_to_ini(false);
        return;

    case RowId::MaxTorque:          engine_.edit_active_tuning([&](DriftTuning& t) { t.max_torque_mult          += dir * 0.10f * mult; }); return;
    case RowId::MaxPowerPct:        engine_.edit_active_tuning([&](DriftTuning& t) { t.max_power_boost_pct      += dir * 2.0f  * mult; }); return;
    case RowId::AutoScaleTopSpeed:  engine_.edit_active_tuning([&](DriftTuning& t) { t.auto_scale_by_top_speed   = !t.auto_scale_by_top_speed; }); return;
    case RowId::MinAngle:           engine_.edit_active_tuning([&](DriftTuning& t) { t.min_angle_deg            += dir * 0.5f  * mult; }); return;
    case RowId::MaxAngle:           engine_.edit_active_tuning([&](DriftTuning& t) { t.max_angle_deg            += dir * 2.0f  * mult; }); return;
    case RowId::AngleExponent:      engine_.edit_active_tuning([&](DriftTuning& t) { t.angle_exponent           += dir * 0.05f * mult; }); return;
    case RowId::SpinoutCutoff:      engine_.edit_active_tuning([&](DriftTuning& t) { t.spinout_cutoff_deg       += dir * 2.0f  * mult; }); return;
    case RowId::SpeedFull:          engine_.edit_active_tuning([&](DriftTuning& t) { t.speed_full_kmh           += dir * 5.0f  * mult; }); return;
    case RowId::SpeedZero:          engine_.edit_active_tuning([&](DriftTuning& t) { t.speed_zero_kmh           += dir * 10.0f * mult; }); return;
    case RowId::MinSpeedFactor:     engine_.edit_active_tuning([&](DriftTuning& t) { t.min_speed_factor         += dir * 0.05f * mult; }); return;

    case RowId::DriftFrictionMin:   engine_.edit_active_tuning([&](DriftTuning& t) { t.drift_friction_min       += dir * 0.02f * mult; }); return;
    case RowId::FrictionStartAngle: engine_.edit_active_tuning([&](DriftTuning& t) { t.friction_start_angle_deg += dir * 1.0f  * mult; }); return;
    case RowId::ReduceGripAngle:    engine_.edit_active_tuning([&](DriftTuning& t) { t.reduce_grip_angle_deg    += dir * 5.0f  * mult; }); return;
    case RowId::KickTorqueBonus:    engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_torque_bonus        += dir * 0.10f * mult; }); return;
    case RowId::KickFrictionDip:    engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_friction_dip        += dir * 0.02f * mult; }); return;
    case RowId::KickDuration:       engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_duration_s          += dir * 0.05f * mult; }); return;
    case RowId::CountersteerBonus:  engine_.edit_active_tuning([&](DriftTuning& t) { t.countersteer_bonus       += dir * 0.05f * mult; }); return;
    case RowId::YawDampStrength:    engine_.edit_active_tuning([&](DriftTuning& t) { t.yaw_damping_strength     += dir * 0.05f * mult; }); return;
    case RowId::YawDampStart:       engine_.edit_active_tuning([&](DriftTuning& t) { t.yaw_damping_start_rps    += dir * 0.10f * mult; }); return;
    case RowId::RequireAllWheels:   engine_.edit_active_tuning([&](DriftTuning& t) { t.require_all_wheels        = !t.require_all_wheels; }); return;
    case RowId::DisableOnHandbrake: engine_.edit_active_tuning([&](DriftTuning& t) { t.disable_on_handbrake      = !t.disable_on_handbrake; }); return;
    case RowId::AffectMotorcycles:  engine_.edit_active_tuning([&](DriftTuning& t) { t.affect_motorcycles        = !t.affect_motorcycles; }); return;
    default: return;
    }
}

void UiMenu::handle_action_accept() {
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (selected_row_ < 0 || selected_row_ >= rows.size()) return;
    const RowDef& r = rows[selected_row_];

    if (r.kind == RowDef::Kind::Submenu) {
        enter_submenu(static_cast<Submenu>(r.arg));
        return;
    }

    switch (r.id) {
    case RowId::MasterEnabled:     engine_.toggle_enabled(false); break;
    case RowId::ActiveProfile:     engine_.cycle_profile(false); break;
    case RowId::PresetProfile:     engine_.set_profile(static_cast<DriftProfile>(r.arg), true); break;
    case RowId::SaveCarOverride:   engine_.save_vehicle_override(true); break;
    case RowId::ClearCarOverride:  engine_.clear_vehicle_override(true); break;
    case RowId::SaveAllIni:        engine_.save_config_to_ini(true); break;

    case RowId::AutoScaleTopSpeed:
    case RowId::RequireAllWheels:
    case RowId::DisableOnHandbrake:
    case RowId::AffectMotorcycles:
    case RowId::MiniHud:
    case RowId::LockControls:
    case RowId::DebugTelemetry:
        handle_action_adjust(+1, false, false);
        break;

    case RowId::UiMode:        handle_toggle_ui_mode(); break;
    case RowId::MenuPosition:  engine_.toggle_menu_pos(); break;
    case RowId::AccentColor:   engine_.cycle_accent_color(+1); break;
    case RowId::MenuHotkey:    capture_target_ = CaptureTarget::Menu; break;
    case RowId::ToggleHotkey:  capture_target_ = CaptureTarget::Toggle; break;
    case RowId::ReloadHotkey:  capture_target_ = CaptureTarget::Reload; break;
    case RowId::PadMenuBind:
        capture_target_    = CaptureTarget::PadMenu;
        pad_capture_armed_ = false;
        pad_capture_peak_  = 0;
        break;
    case RowId::ResetAllBinds:
        engine_.set_menu_key({ 0xDD, MOD_CTRL });
        engine_.set_toggle_key({ 0xDD, MOD_CTRL | MOD_SHIFT });
        engine_.set_reload_key({ 0xDD, MOD_CTRL | MOD_ALT });
        engine_.set_pad_menu_bind({ static_cast<uint16_t>(PAD_RB | PAD_DOWN) });
        engine_.push_toast("Reset binds to Ctrl+] / Shift / Alt & RB+Down", 2.6);
        break;
    case RowId::ReloadIni:
        engine_.reload_config(true);
        break;
    default:
        break;
    }
}

void UiMenu::handle_action_reset_item() {
    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    RowList rows;
    build_current_rows(snap.advanced_mode, static_cast<int>(tab_), basic_tab_,
        static_cast<uint8_t>(submenu_), snap, static_cast<int>(capture_target_), rows);
    if (selected_row_ < 0 || selected_row_ >= rows.size()) return;
    const RowDef& r = rows[selected_row_];

    DriftTuning def{};
    switch (r.id) {
    case RowId::MenuPosition: engine_.set_menu_pos_right(false); return;
    case RowId::MenuHotkey:   engine_.set_menu_key({ 0xDD, MOD_CTRL }); return;
    case RowId::ToggleHotkey: engine_.set_toggle_key({ 0xDD, MOD_CTRL | MOD_SHIFT }); return;
    case RowId::ReloadHotkey: engine_.set_reload_key({ 0xDD, MOD_CTRL | MOD_ALT }); return;
    case RowId::PadMenuBind:  engine_.set_pad_menu_bind({ static_cast<uint16_t>(PAD_RB | PAD_DOWN) }); return;

    case RowId::MaxTorque:          engine_.edit_active_tuning([&](DriftTuning& t) { t.max_torque_mult          = def.max_torque_mult; }); break;
    case RowId::MaxPowerPct:        engine_.edit_active_tuning([&](DriftTuning& t) { t.max_power_boost_pct      = def.max_power_boost_pct; }); break;
    case RowId::AutoScaleTopSpeed:  engine_.edit_active_tuning([&](DriftTuning& t) { t.auto_scale_by_top_speed  = def.auto_scale_by_top_speed; }); break;
    case RowId::MinAngle:           engine_.edit_active_tuning([&](DriftTuning& t) { t.min_angle_deg            = def.min_angle_deg; }); break;
    case RowId::MaxAngle:           engine_.edit_active_tuning([&](DriftTuning& t) { t.max_angle_deg            = def.max_angle_deg; }); break;
    case RowId::AngleExponent:      engine_.edit_active_tuning([&](DriftTuning& t) { t.angle_exponent           = def.angle_exponent; }); break;
    case RowId::SpinoutCutoff:      engine_.edit_active_tuning([&](DriftTuning& t) { t.spinout_cutoff_deg       = def.spinout_cutoff_deg; }); break;
    case RowId::SpeedFull:          engine_.edit_active_tuning([&](DriftTuning& t) { t.speed_full_kmh           = def.speed_full_kmh; }); break;
    case RowId::SpeedZero:          engine_.edit_active_tuning([&](DriftTuning& t) { t.speed_zero_kmh           = def.speed_zero_kmh; }); break;
    case RowId::MinSpeedFactor:     engine_.edit_active_tuning([&](DriftTuning& t) { t.min_speed_factor         = def.min_speed_factor; }); break;
    case RowId::DriftFrictionMin:   engine_.edit_active_tuning([&](DriftTuning& t) { t.drift_friction_min       = def.drift_friction_min; }); break;
    case RowId::FrictionStartAngle: engine_.edit_active_tuning([&](DriftTuning& t) { t.friction_start_angle_deg = def.friction_start_angle_deg; }); break;
    case RowId::ReduceGripAngle:    engine_.edit_active_tuning([&](DriftTuning& t) { t.reduce_grip_angle_deg    = def.reduce_grip_angle_deg; }); break;
    case RowId::KickTorqueBonus:    engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_torque_bonus        = def.kick_torque_bonus; }); break;
    case RowId::KickFrictionDip:    engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_friction_dip        = def.kick_friction_dip; }); break;
    case RowId::KickDuration:       engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_duration_s          = def.kick_duration_s; }); break;
    case RowId::CountersteerBonus:  engine_.edit_active_tuning([&](DriftTuning& t) { t.countersteer_bonus       = def.countersteer_bonus; }); break;
    case RowId::YawDampStrength:    engine_.edit_active_tuning([&](DriftTuning& t) { t.yaw_damping_strength     = def.yaw_damping_strength; }); break;
    case RowId::YawDampStart:       engine_.edit_active_tuning([&](DriftTuning& t) { t.yaw_damping_start_rps    = def.yaw_damping_start_rps; }); break;
    case RowId::RequireAllWheels:   engine_.edit_active_tuning([&](DriftTuning& t) { t.require_all_wheels       = def.require_all_wheels; }); break;
    case RowId::DisableOnHandbrake: engine_.edit_active_tuning([&](DriftTuning& t) { t.disable_on_handbrake     = def.disable_on_handbrake; }); break;
    case RowId::AffectMotorcycles:  engine_.edit_active_tuning([&](DriftTuning& t) { t.affect_motorcycles       = def.affect_motorcycles; }); break;
    default: return;
    }
    engine_.push_toast("Reset parameter to default", 1.4);
}

void UiMenu::on_key(uint32_t vk_code, int32_t down, uint32_t modifiers) {
    bool is_down   = (down != 0);
    bool is_repeat = (modifiers & VISE_KEY_MOD_REPEAT) != 0;
    bool shift     = (modifiers & VISE_KEY_MOD_SHIFT) != 0;
    bool ctrl      = (modifiers & VISE_KEY_MOD_CTRL) != 0;

    // Live hotkey rebinding capture mode (swallows next non-modifier key/combo cleanly!)
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (open_ && capture_target_ != CaptureTarget::None) {
            if (capture_target_ == CaptureTarget::PadMenu) {
                if (is_down && !is_repeat && vk_code == VK_ESCAPE) {
                    capture_target_    = CaptureTarget::None;
                    pad_capture_armed_ = false;
                    pad_capture_peak_  = 0;
                    engine_.push_toast("Controller bind capture cancelled", 1.8);
                }
                return;
            }
            if (!is_down || is_repeat || is_modifier_vk(vk_code)) {
                return;
            }
            CaptureTarget target = capture_target_;
            capture_target_ = CaptureTarget::None;

            uint8_t mod_mask = vise_mods_to_mask(modifiers);
            if (vk_code == VK_ESCAPE && mod_mask == MOD_NONE) {
                engine_.push_toast("Hotkey capture cancelled", 1.8);
                return;
            }
            HotkeyBinding b{ vk_code, mod_mask };
            if (target == CaptureTarget::Menu)        engine_.set_menu_key(b);
            else if (target == CaptureTarget::Toggle) engine_.set_toggle_key(b);
            else if (target == CaptureTarget::Reload) engine_.set_reload_key(b);
            return;
        }
    }

    if (is_down && !is_repeat) {
        if (matches_hotkey(engine_.menu_key(), vk_code, modifiers)) {
            if (!open_atomic_.load(std::memory_order_relaxed) && engine_.is_other_vise_menu_open()) {
                return;
            }
            toggle_menu();
            return;
        }
        if (matches_hotkey(engine_.toggle_key(), vk_code, modifiers)) {
            engine_.toggle_enabled(true);
            return;
        }
        if (matches_hotkey(engine_.reload_key(), vk_code, modifiers)) {
            engine_.reload_config(true);
            return;
        }
    }

    std::lock_guard<std::mutex> lk(mtx_);
    mod_shift_ = shift;
    mod_ctrl_  = ctrl;

    if (!open_) {
        held_left_ = held_right_ = held_up_ = held_down_ = false;
        return;
    }

    if (vk_code == VK_LEFT || vk_code == VK_NUMPAD4) {
        held_left_ = is_down;
        if (is_down && !is_repeat) {
            repeat_delay_ = 0.28;
            repeat_timer_ = 0.0;
            handle_action_adjust(-1, shift, ctrl);
        }
    } else if (vk_code == VK_RIGHT || vk_code == VK_NUMPAD6) {
        held_right_ = is_down;
        if (is_down && !is_repeat) {
            repeat_delay_ = 0.28;
            repeat_timer_ = 0.0;
            handle_action_adjust(+1, shift, ctrl);
        }
    } else if (vk_code == VK_UP || vk_code == VK_NUMPAD8) {
        held_up_ = is_down;
        if (is_down && !is_repeat) {
            repeat_delay_ = 0.28;
            repeat_timer_ = 0.0;
            handle_action_up();
        }
    } else if (vk_code == VK_DOWN || vk_code == VK_NUMPAD2) {
        held_down_ = is_down;
        if (is_down && !is_repeat) {
            repeat_delay_ = 0.28;
            repeat_timer_ = 0.0;
            handle_action_down();
        }
    } else if (is_down && !is_repeat) {
        if (vk_code == VK_RETURN || vk_code == VK_NUMPAD5 || vk_code == VK_SPACE) {
            handle_action_accept();
        } else if (vk_code == VK_BACK || vk_code == VK_ESCAPE || vk_code == VK_NUMPAD0) {
            handle_action_back();
        } else if (vk_code == 'Q' || (vk_code == VK_TAB && shift)) {
            handle_tab_delta(-1);
        } else if (vk_code == 'E' || (vk_code == VK_TAB && !shift)) {
            handle_tab_delta(+1);
        } else if (vk_code == 'R') {
            handle_action_reset_item();
        } else if (vk_code == 'F') {
            handle_toggle_ui_mode();
        }
    }
}

void UiMenu::pad_thread_main() {
    pad_input::PadPoller poller(engine_.target_image_base());
    poller.init();

    for (;;) {
        const auto res = poller.poll();
        pad_atomic_state_.store(res.pack(), std::memory_order_relaxed);

        auto sleep_ms = open_atomic_.load(std::memory_order_relaxed) ? 16 : 30;
        std::unique_lock<std::mutex> lk(pad_stop_mtx_);
        if (pad_cv_.wait_for(lk, std::chrono::milliseconds(sleep_ms), [this] { return pad_stop_; })) {
            break;
        }
    }

    poller.shutdown();
}

void UiMenu::process_gamepad_state(double dt_seconds, uint64_t packed) {
    bool any_pad = (packed & (1ull << 34)) != 0;
    if (!any_pad) {
        prev_pad_btns_ = 0;
        prev_nav_dirs_ = 0;
        return;
    }

    uint16_t cur      = static_cast<uint16_t>(packed & 0xFFFFu) & 0xF3FFu;
    uint16_t stick_d  = static_cast<uint16_t>((packed >> 16) & 0xFFFFu);
    bool     fine     = (packed & (1ull << 32)) != 0;
    bool     coarse   = (packed & (1ull << 33)) != 0;

    uint16_t prev     = prev_pad_btns_;
    uint16_t edge     = static_cast<uint16_t>(cur & ~prev);
    uint16_t released = static_cast<uint16_t>(prev & ~cur);
    prev_pad_btns_ = cur;

    // Live controller bind capture mode (waits for clean release first, then commits peak button/combo on release!)
    if (open_ && capture_target_ == CaptureTarget::PadMenu) {
        if (!pad_capture_armed_) {
            if (cur == 0) {
                pad_capture_armed_ = true;
            }
            return;
        }
        if (cur != 0) {
            pad_capture_peak_ |= cur;
        }
        if (pad_capture_peak_ != 0 && released != 0) {
            uint16_t bound = pad_capture_peak_;
            capture_target_    = CaptureTarget::None;
            pad_capture_armed_ = false;
            pad_capture_peak_  = 0;
            prev_nav_dirs_ = static_cast<uint16_t>((cur | stick_d) & (kPadUp | kPadDown | kPadLeft | kPadRight));
            engine_.set_pad_menu_bind(PadBinding{ bound });
        }
        return;
    }

    uint16_t bind_mask = engine_.pad_menu_bind_mask();
    if (bind_mask != 0 && ((cur & bind_mask) == bind_mask) && ((edge & bind_mask) != 0)) {
        if (!open_ && engine_.is_other_vise_menu_open()) {
            return;
        }
        open_ = !open_;
        capture_target_    = CaptureTarget::None;
        pad_capture_armed_ = false;
        pad_capture_peak_  = 0;
        open_atomic_.store(open_, std::memory_order_relaxed);
        engine_.set_ui_open_hint(open_);
        prev_nav_dirs_ = static_cast<uint16_t>((cur | stick_d) & (kPadUp | kPadDown | kPadLeft | kPadRight));
        pad_repeat_t_ = 0.0;
        wake_overlay();
        return;
    }
    if (!open_) {
        prev_nav_dirs_ = 0;
        return;
    }

    uint16_t nav_dirs = static_cast<uint16_t>((cur | stick_d) & (kPadUp | kPadDown | kPadLeft | kPadRight));
    uint16_t nav_edge = static_cast<uint16_t>(nav_dirs & ~prev_nav_dirs_);
    prev_nav_dirs_ = nav_dirs;

    if (edge & kPadB) {
        handle_action_back();
        wake_overlay();
        return;
    }
    if (capture_target_ != CaptureTarget::None) return;

    bool did_action = false;
    if (edge & kPadLB)        { handle_tab_delta(-1); did_action = true; }
    if (edge & kPadRB)        { handle_tab_delta(+1); did_action = true; }
    if (nav_edge & kPadUp)    { handle_action_up(); pad_repeat_t_ = -0.25; did_action = true; }
    if (nav_edge & kPadDown)  { handle_action_down(); pad_repeat_t_ = -0.25; did_action = true; }
    if (nav_edge & kPadLeft)  { handle_action_adjust(-1, fine, coarse); pad_repeat_t_ = -0.25; did_action = true; }
    if (nav_edge & kPadRight) { handle_action_adjust(+1, fine, coarse); pad_repeat_t_ = -0.25; did_action = true; }
    if (edge & kPadA)         { handle_action_accept(); did_action = true; }
    if (edge & kPadX)         { handle_action_reset_item(); did_action = true; }
    if (edge & kPadY)         { handle_toggle_ui_mode(); did_action = true; }

    if (nav_dirs != 0) {
        pad_repeat_t_ += dt_seconds;
        if (pad_repeat_t_ >= 0.055) {
            pad_repeat_t_ = 0.0;
            if (nav_dirs & kPadLeft)  { handle_action_adjust(-1, fine, coarse); did_action = true; }
            if (nav_dirs & kPadRight) { handle_action_adjust(+1, fine, coarse); did_action = true; }
            if (nav_dirs & kPadUp)    { handle_action_up(); did_action = true; }
            if (nav_dirs & kPadDown)  { handle_action_down(); did_action = true; }
        }
    } else {
        pad_repeat_t_ = 0.0;
    }
    if (did_action) wake_overlay();
}

void UiMenu::tick_input(double dt_seconds) {
    uint64_t packed = pad_atomic_state_.load(std::memory_order_relaxed);
    bool is_open_now = open_atomic_.load(std::memory_order_relaxed);

    uint16_t bind_mask = engine_.pad_menu_bind_mask();
    bool pad_hit_bind = ((packed & (1ull << 34)) != 0) && (bind_mask != 0) &&
                        ((static_cast<uint16_t>(packed & 0xFFFFu) & bind_mask) != 0);
    if (is_open_now || pad_hit_bind || prev_pad_btns_ != 0) {
        std::lock_guard<std::mutex> lk(mtx_);
        process_gamepad_state(dt_seconds, packed);
        is_open_now = open_;

        if (open_ && capture_target_ == CaptureTarget::None && (held_left_ || held_right_ || held_up_ || held_down_)) {
            if (repeat_delay_ > 0.0) {
                repeat_delay_ -= dt_seconds;
            } else {
                repeat_timer_ += dt_seconds;
                if (repeat_timer_ >= 0.045) {
                    repeat_timer_ = 0.0;
                    if (held_left_)  handle_action_adjust(-1, mod_shift_, mod_ctrl_);
                    if (held_right_) handle_action_adjust(+1, mod_shift_, mod_ctrl_);
                    if (held_up_)    handle_action_up();
                    if (held_down_)  handle_action_down();
                }
            }
        }
    }

    bool want_lock = false;
    if (engine_.lock_controls()) {
        if (is_open_now) {
            lock_release_cooldown_s_ = 0.18;
            want_lock = true;
        } else if (lock_release_cooldown_s_ > 0.0) {
            lock_release_cooldown_s_ -= dt_seconds;
            if (lock_release_cooldown_s_ < 0.0) lock_release_cooldown_s_ = 0.0;
            want_lock = (lock_release_cooldown_s_ > 0.0);
        }
    } else {
        lock_release_cooldown_s_ = 0.0;
    }
    engine_.set_game_controls_locked(want_lock);
}

void UiMenu::render(const vise_draw_api_v1* d) {
    if (!d || !d->draw_rect) return;

    const bool open_fast  = open_atomic_.load(std::memory_order_relaxed);
    const bool toast_fast = engine_.has_active_toast();
    const bool mini_fast  = !open_fast && engine_.has_active_mini_hud();
    if (!open_fast && !toast_fast && !mini_fast) {
        return;
    }

    bool    is_open_local   = false;
    Tab     tab_local       = Tab::Profiles;
    int     basic_tab_local = 0;
    uint8_t sub_local       = 0;
    int     sel_local       = 0;
    int     cap_local       = 0;
    if (open_fast) {
        std::lock_guard<std::mutex> lk(mtx_);
        is_open_local   = open_;
        tab_local       = tab_;
        basic_tab_local = basic_tab_;
        sub_local       = static_cast<uint8_t>(submenu_);
        sel_local       = selected_row_;
        cap_local       = static_cast<int>(capture_target_);
    }

    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    const AccentRgb& ac = accent_info(snap.accent_color);
    const float vw = d->viewport_width  > 100.0f ? d->viewport_width  : 1920.0f;
    const float vh = d->viewport_height > 100.0f ? d->viewport_height : 1080.0f;
    const float sc = clampf(vh / 1080.0f, 0.85f, 1.85f);

    // Carbon Black Theme Constants (matches VIStancer 1:1)
    constexpr float kCarbR = 0.038f, kCarbG = 0.041f, kCarbB = 0.050f;
    constexpr float kHeadR = 0.055f, kHeadG = 0.059f, kHeadB = 0.070f;
    constexpr float kDeepR = 0.026f, kDeepG = 0.029f, kDeepB = 0.036f;

    // 1. Toast Banner (compact)
    if (snap.toast_timer_s > 0.0 && snap.toast_text[0] != '\0') {
        float alpha = clampf(static_cast<float>(snap.toast_timer_s * 2.0), 0.0f, 1.0f);
        float tw = 420.0f * sc;
        float th = 31.0f * sc;
        float tx = (vw - tw) * 0.5f;
        float ty = 22.0f * sc;
        d->draw_rect(d->ctx, tx, ty, tw, th, kCarbR, kCarbG, kCarbB, 0.86f * alpha, 6.0f * sc);
        d->draw_rect(d->ctx, tx, ty, 3.0f * sc, th, ac.r, ac.g, ac.b, 0.96f * alpha, 1.5f * sc);
        if (d->draw_rect_outline) {
            d->draw_rect_outline(d->ctx, tx, ty, tw, th, 1.0f, 1.0f, 1.0f, 0.12f * alpha, 6.0f * sc, 1.0f * sc);
        }
        char toast_buf[192];
        std::snprintf(toast_buf, sizeof(toast_buf), "VIInversePower  |  %s", snap.toast_text);
        draw_txt(d, tx + 14.0f * sc, ty + 7.5f * sc, toast_buf, 12.2f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, alpha);
    }

    // 2. Optional Mini Drift HUD (compact)
    if (!is_open_local && snap.mini_hud && mini_fast) {
        float mw = 376.0f * sc;
        float mh = 38.0f * sc;
        float mx = (vw - mw) * 0.5f;
        float my = vh - 66.0f * sc;

        d->draw_rect(d->ctx, mx, my, mw, mh, kCarbR, kCarbG, kCarbB, 0.84f, 6.0f * sc);
        d->draw_rect(d->ctx, mx, my, 3.0f * sc, mh, ac.r, ac.g, ac.b, 0.96f, 1.5f * sc);
        if (d->draw_rect_outline) {
            d->draw_rect_outline(d->ctx, mx, my, mw, mh, 1.0f, 1.0f, 1.0f, 0.12f, 6.0f * sc, 1.0f * sc);
        }

        char left_txt[48];
        std::snprintf(left_txt, sizeof(left_txt), "%s%s",
            profile_name(snap.active_profile),
            snap.kick_factor > 0.08f ? " [KICK]" : "");
        draw_txt(d, mx + 13.0f * sc, my + 6.0f * sc, left_txt, 11.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, ac.r, ac.g, ac.b, 1.0f);

        char right_txt[96];
        std::snprintf(right_txt, sizeof(right_txt), "%.1f deg  |  %.2fx  |  %.2f grip",
            snap.slip_angle_deg, snap.cur_torque, snap.cur_friction);
        draw_txt(d, mx + mw - 12.0f * sc, my + 6.0f * sc, right_txt, 11.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 1.0f, 1.0f, 1.0f, 0.96f, VISE_TEXT_ALIGN_RIGHT);

        float bx = mx + 13.0f * sc, by = my + 25.0f * sc, bw = mw - 26.0f * sc, bh = 5.0f * sc;
        d->draw_rect(d->ctx, bx, by, bw, bh, 1.0f, 1.0f, 1.0f, 0.12f, 2.5f * sc);
        float fill = clampf(snap.slip_angle_deg / 65.0f, 0.0f, 1.0f);
        if (fill > 0.01f) {
            d->draw_rect(d->ctx, bx, by, bw * fill, bh, ac.r, ac.g, ac.b, 0.94f, 2.5f * sc);
        }
        return;
    }

    if (!is_open_local) return;

    // 3. Sleek Compact Carbon Black Panel (460px wide, dockable Top-Left or Top-Right)
    const float panel_w = 460.0f * sc;
    const float panel_x = snap.menu_pos_right ? (vw - panel_w - 28.0f * sc) : (28.0f * sc);
    const float panel_y = 42.0f * sc;
    const float hdr_h   = 58.0f * sc;
    const float tab_h   = 30.0f * sc;
    const float row_h   = 31.0f * sc;
    const float sec_h   = 21.0f * sc;
    const float ftr_h   = 48.0f * sc;
    const int   max_vis = 12;

    const bool adv_local    = snap.advanced_mode;
    const bool is_live_info = (adv_local && tab_local == Tab::LiveInfo);
    const bool has_crumb    = (!is_live_info && sub_local != 0);
    const float crumb_h     = has_crumb ? (24.0f * sc) : 0.0f;

    RowList rows;
    if (!is_live_info) {
        build_current_rows(adv_local, static_cast<int>(tab_local), basic_tab_local, sub_local, snap, cap_local, rows);
    }
    int total_rows = rows.size();

    if (!is_live_info && total_rows > 0) {
        if (sel_local < 0 || sel_local >= total_rows || rows[sel_local].kind == RowDef::Kind::Header) {
            sel_local = first_interactive_row(rows);
        }
    }

    int scroll = 0;
    int vis_rows = std::min(total_rows, max_vis);
    if (total_rows > max_vis) {
        scroll = std::max(0, std::min(sel_local - max_vis / 2, total_rows - max_vis));
    }

    float body_h = 0.0f;
    if (is_live_info) {
        body_h = 330.0f * sc;
    } else {
        float acc_h = 0.0f;
        for (int vi = 0; vi < vis_rows; ++vi) {
            int idx = scroll + vi;
            if (idx >= total_rows) break;
            acc_h += (rows[idx].kind == RowDef::Kind::Header) ? sec_h : row_h;
        }
        body_h = acc_h + 14.0f * sc;
    }
    const float panel_h = hdr_h + tab_h + crumb_h + body_h + ftr_h;

    // Main panel body (Carbon Black @ 85% mild transparency)
    d->draw_rect(d->ctx, panel_x, panel_y, panel_w, panel_h, kCarbR, kCarbG, kCarbB, 0.85f, 8.0f * sc);
    if (d->draw_rect_outline) {
        d->draw_rect_outline(d->ctx, panel_x, panel_y, panel_w, panel_h, 1.0f, 1.0f, 1.0f, 0.12f, 8.0f * sc, 1.0f * sc);
    }

    // Header (Smoked Carbon + sleek 2.5px accent top bar)
    d->draw_rect(d->ctx, panel_x, panel_y, panel_w, hdr_h, kHeadR, kHeadG, kHeadB, 0.89f, 0.0f);
    d->draw_rect(d->ctx, panel_x, panel_y, panel_w, 2.5f * sc, ac.r, ac.g, ac.b, 0.96f, 0.0f);
    d->draw_rect(d->ctx, panel_x, panel_y + hdr_h - 1.0f * sc, panel_w, 1.0f * sc, 1.0f, 1.0f, 1.0f, 0.09f, 0.0f);

    draw_txt(d, panel_x + 14.0f * sc, panel_y + 10.0f * sc, "VIINVERSEPOWER", 17.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.98f);
    float vpx = panel_x + 174.0f * sc;
    float vpy = panel_y + 12.0f * sc;
    d->draw_rect(d->ctx, vpx, vpy, 36.0f * sc, 17.0f * sc, ac.r, ac.g, ac.b, 0.20f, 4.0f * sc);
    if (d->draw_rect_outline) {
        d->draw_rect_outline(d->ctx, vpx, vpy, 36.0f * sc, 17.0f * sc, ac.r, ac.g, ac.b, 0.60f, 4.0f * sc, 1.0f * sc);
    }
    draw_txt(d, vpx + 18.0f * sc, vpy + 1.5f * sc, "v2.6", 10.2f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.96f, VISE_TEXT_ALIGN_CENTER);

    float mpx = vpx + 41.0f * sc;
    float mpw = adv_local ? 66.0f * sc : 46.0f * sc;
    d->draw_rect(d->ctx, mpx, vpy, mpw, 17.0f * sc, 1.0f, 1.0f, 1.0f, 0.07f, 4.0f * sc);
    if (d->draw_rect_outline) {
        d->draw_rect_outline(d->ctx, mpx, vpy, mpw, 17.0f * sc, ac.r, ac.g, ac.b, 0.45f, 4.0f * sc, 1.0f * sc);
    }
    draw_txt(d, mpx + mpw * 0.5f, vpy + 1.5f * sc, adv_local ? "ADVANCED" : "BASIC", 9.6f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, ac.r, ac.g, ac.b, 0.96f, VISE_TEXT_ALIGN_CENTER);
    draw_txt(d, mpx + mpw + 7.0f * sc, panel_y + 13.5f * sc, "by Bepsi", 10.6f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);

    char badge[128];
    if (snap.in_vehicle) {
        std::snprintf(badge, sizeof(badge), "0x%08X%s  |  %s  |  %s",
            snap.model_hash, snap.has_car_override ? " [CAR]" : "",
            profile_name(snap.active_profile),
            snap.enabled ? "ON" : "OFF");
    } else {
        std::snprintf(badge, sizeof(badge), "ON FOOT  |  %s  |  %s",
            profile_name(snap.active_profile), snap.enabled ? "ON" : "OFF");
    }
    draw_txt(d, panel_x + 14.0f * sc, panel_y + 36.0f * sc, badge, 11.2f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.82f, 0.86f, 0.92f, 0.94f);

    // Top-right status pill
    float spw = 86.0f * sc;
    float sph = 20.0f * sc;
    float spx = panel_x + panel_w - spw - 14.0f * sc;
    float spy = panel_y + 12.0f * sc;
    d->draw_rect(d->ctx, spx, spy, spw, sph, 1.0f, 1.0f, 1.0f, 0.06f, 5.0f * sc);
    if (d->draw_rect_outline) {
        d->draw_rect_outline(d->ctx, spx, spy, spw, sph, ac.r, ac.g, ac.b, 0.50f, 5.0f * sc, 1.0f * sc);
    }
    draw_txt(d, spx + spw * 0.5f, spy + 3.0f * sc,
        snap.controls_locked ? "CTRL LOCKED" : "LIVE MODE",
        10.2f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.95f, VISE_TEXT_ALIGN_CENTER);

    // Tab bar (2 clean tabs in Basic Mode, 5 full tabs in Advanced Mode)
    const float tab_y = panel_y + hdr_h;
    d->draw_rect(d->ctx, panel_x, tab_y, panel_w, tab_h, kDeepR, kDeepG, kDeepB, 0.88f, 0.0f);
    if (adv_local) {
        static const char* kTabNames[5] = { "PROFILES", "TORQUE", "GRIP", "TELEMETRY", "SETTINGS" };
        const float single_tw = panel_w / 5.0f;
        for (int i = 0; i < 5; ++i) {
            bool active = (i == static_cast<int>(tab_local));
            float tx = panel_x + i * single_tw;
            if (active) {
                d->draw_rect(d->ctx, tx + 2.5f * sc, tab_y + 2.5f * sc, single_tw - 5.0f * sc, tab_h - 5.0f * sc, ac.r, ac.g, ac.b, 0.14f, 4.0f * sc);
                d->draw_rect(d->ctx, tx + 8.0f * sc, tab_y + tab_h - 2.0f * sc, single_tw - 16.0f * sc, 2.0f * sc, ac.r, ac.g, ac.b, 0.98f, 1.0f * sc);
            }
            draw_txt(d, tx + single_tw * 0.5f, tab_y + 7.5f * sc, kTabNames[i], 10.8f * sc,
                active ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                1.0f, 1.0f, 1.0f, active ? 0.98f : 0.62f, VISE_TEXT_ALIGN_CENTER);
        }
    } else {
        static const char* kBasicTabNames[2] = { "QUICK DRIFT", "SETTINGS" };
        const float single_tw = panel_w * 0.5f;
        for (int i = 0; i < 2; ++i) {
            bool active = (i == basic_tab_local);
            float tx = panel_x + i * single_tw;
            if (active) {
                d->draw_rect(d->ctx, tx + 4.0f * sc, tab_y + 2.5f * sc, single_tw - 8.0f * sc, tab_h - 5.0f * sc, ac.r, ac.g, ac.b, 0.14f, 4.0f * sc);
                d->draw_rect(d->ctx, tx + 14.0f * sc, tab_y + tab_h - 2.0f * sc, single_tw - 28.0f * sc, 2.0f * sc, ac.r, ac.g, ac.b, 0.98f, 1.0f * sc);
            }
            draw_txt(d, tx + single_tw * 0.5f, tab_y + 7.5f * sc, kBasicTabNames[i], 10.8f * sc,
                active ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                1.0f, 1.0f, 1.0f, active ? 0.98f : 0.62f, VISE_TEXT_ALIGN_CENTER);
        }
    }

    // Subcategory breadcrumb bar (matches VIStancer 1:1)
    if (has_crumb) {
        const float cy = tab_y + tab_h;
        d->draw_rect(d->ctx, panel_x, cy, panel_w, crumb_h, ac.r, ac.g, ac.b, 0.08f, 0.0f);
        d->draw_rect(d->ctx, panel_x, cy, 3.0f * sc, crumb_h, ac.r, ac.g, ac.b, 0.92f, 0.0f);
        d->draw_rect(d->ctx, panel_x, cy + crumb_h - 1.0f * sc, panel_w, 1.0f * sc, 1.0f, 1.0f, 1.0f, 0.08f, 0.0f);
        char crumb_txt[96];
        std::snprintf(crumb_txt, sizeof(crumb_txt), "<  %s", submenu_breadcrumb_name(sub_local));
        draw_txt(d, panel_x + 14.0f * sc, cy + 5.0f * sc, crumb_txt, 10.6f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, ac.r, ac.g, ac.b, 0.98f);
        draw_txt(d, panel_x + panel_w - 14.0f * sc, cy + 5.5f * sc, "Back / B: Return", 9.8f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.72f, 0.76f, 0.84f, 0.88f, VISE_TEXT_ALIGN_RIGHT);
    }

    const float body_y = tab_y + tab_h + crumb_h + 7.0f * sc;

    if (is_live_info) {
        auto draw_meter = [&](float y, const char* label, const char* val_str, float norm) {
            float rx = panel_x + 12.0f * sc;
            float rw = panel_w - 24.0f * sc;
            d->draw_rect(d->ctx, rx, y, rw, 42.0f * sc, 1.0f, 1.0f, 1.0f, 0.04f, 5.0f * sc);
            if (d->draw_rect_outline) {
                d->draw_rect_outline(d->ctx, rx, y, rw, 42.0f * sc, 1.0f, 1.0f, 1.0f, 0.07f, 5.0f * sc, 1.0f * sc);
            }
            draw_txt(d, rx + 11.0f * sc, y + 6.0f * sc, label, 11.2f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.80f, 0.84f, 0.90f, 0.96f);
            draw_txt(d, rx + rw - 11.0f * sc, y + 6.0f * sc, val_str, 11.2f * sc, VISE_TEXT_WEIGHT_REGULAR, 1.0f, 1.0f, 1.0f, 0.96f, VISE_TEXT_ALIGN_RIGHT);
            float bx = rx + 11.0f * sc, by = y + 28.0f * sc, bw = rw - 22.0f * sc, bh = 5.5f * sc;
            d->draw_rect(d->ctx, bx, by, bw, bh, 1.0f, 1.0f, 1.0f, 0.12f, 2.5f * sc);
            float fill = clampf(norm, 0.0f, 1.0f);
            if (fill > 0.01f) {
                d->draw_rect(d->ctx, bx, by, bw * fill, bh, ac.r, ac.g, ac.b, 0.94f, 2.5f * sc);
            }
        };

        char v1[80], v2[80], v3[80], v4[96];
        std::snprintf(v1, sizeof(v1), "%.1f deg  |  %.0f km/h  |  Thr %.0f%%",
            snap.slip_angle_deg, snap.speed_kmh, snap.throttle * 100.0f);
        draw_meter(body_y, "SLIP ANGLE", v1, snap.slip_angle_deg / 70.0f);

        std::snprintf(v2, sizeof(v2), "%.2fx  |  +%.0f%% Pwr  |  Auto %.2fx",
            snap.cur_torque, snap.cur_power_pct, snap.auto_speed_scale);
        draw_meter(body_y + 49.0f * sc, "TORQUE", v2, (snap.cur_torque - 1.0f) / 4.0f);

        std::snprintf(v3, sizeof(v3), "%.2f  %s",
            snap.cur_friction, snap.cur_friction >= 0.992f ? "(STOCK)" : "(DRIFT SLIP)");
        draw_meter(body_y + 98.0f * sc, "FRICTION", v3, (1.0f - snap.cur_friction) / 0.55f);

        std::snprintf(v4, sizeof(v4), "Yaw %+.2f  |  Damp %.0f%%  |  CS %.2fx  |  Kick %.0f%%",
            snap.yaw_rate_rps, (1.0f - snap.yaw_damping_factor) * 100.0f, snap.countersteer_factor, snap.kick_factor * 100.0f);
        draw_meter(body_y + 147.0f * sc, "STABILITY", v4, std::fabs(snap.yaw_rate_rps) / 3.0f);

        // 2-Line Vehicle & Hotkeys Info Card
        const float info_y = body_y + 200.0f * sc;
        d->draw_rect(d->ctx, panel_x + 12.0f * sc, info_y, panel_w - 24.0f * sc, 50.0f * sc, 1.0f, 1.0f, 1.0f, 0.035f, 5.0f * sc);
        char line1[128], line2[128];
        std::snprintf(line1, sizeof(line1), "Vehicle: 0x%08X  |  Class %d  |  Est. Top %.0f km/h",
            snap.model_hash, snap.veh_class, snap.est_top_kmh);
        std::snprintf(line2, sizeof(line2), "Menu: %s (%s)  |  Toggle: %s  |  Reload: %s",
            format_hotkey(snap.menu_key).c_str(),
            format_pad_binding(snap.pad_menu_bind).c_str(),
            format_hotkey(snap.toggle_key).c_str(),
            format_hotkey(snap.reload_key).c_str());
        draw_txt(d, panel_x + 22.0f * sc, info_y + 8.0f * sc, line1, 10.8f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 0.94f, 0.96f, 1.0f, 0.95f);
        draw_txt(d, panel_x + 22.0f * sc, info_y + 27.0f * sc, line2, 10.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);

        // Credits & Disclaimer Card
        const float cred_y = panel_y + panel_h - ftr_h - 62.0f * sc;
        d->draw_rect(d->ctx, panel_x + 12.0f * sc, cred_y, panel_w - 24.0f * sc, 54.0f * sc, 1.0f, 1.0f, 1.0f, 0.04f, 5.0f * sc);
        d->draw_rect(d->ctx, panel_x + 12.0f * sc, cred_y, 3.0f * sc, 54.0f * sc, ac.r, ac.g, ac.b, 0.96f, 1.5f * sc);
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 6.0f * sc, "VIInversePower v2.6.0  -  Created by Bepsi", 11.6f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.98f);
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 22.5f * sc, "Independent GTA VI mod inspired by InversePower (Frame-Gen Safe).", 10.3f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 36.5f * sc, "Not affiliated with or endorsed by ikt or the original InversePower team.", 10.1f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);
    } else {
        const char* active_desc = "";
        float ry = body_y;
        float rx = panel_x + 10.0f * sc;
        float rw = panel_w - 20.0f * sc;
        int   alt_idx = 0;

        for (int vi = 0; vi < vis_rows; ++vi) {
            int idx = scroll + vi;
            if (idx >= total_rows) break;
            const RowDef& r = rows[idx];

            if (r.kind == RowDef::Kind::Header) {
                draw_txt(d, rx + 10.0f * sc, ry + 4.5f * sc, r.label,
                    9.8f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, ac.r, ac.g, ac.b, 0.90f);
                d->draw_rect(d->ctx, rx + 10.0f * sc, ry + sec_h - 2.5f * sc, rw - 20.0f * sc, 1.0f * sc, 1.0f, 1.0f, 1.0f, 0.08f, 0.0f);
                ry += sec_h;
                alt_idx = 0;
                continue;
            }

            bool selected = (idx == sel_local);
            if (selected) active_desc = r.desc;

            if (selected) {
                d->draw_rect(d->ctx, rx, ry, rw, row_h - 3.0f * sc, ac.r, ac.g, ac.b, 0.15f, 5.0f * sc);
                d->draw_rect(d->ctx, rx, ry + 3.0f * sc, 3.0f * sc, row_h - 9.0f * sc, ac.r, ac.g, ac.b, 0.98f, 1.5f * sc);
            } else if ((alt_idx % 2) == 1) {
                d->draw_rect(d->ctx, rx, ry, rw, row_h - 3.0f * sc, 1.0f, 1.0f, 1.0f, 0.028f, 4.0f * sc);
            }
            ++alt_idx;

            draw_txt(d, rx + 12.0f * sc, ry + 6.5f * sc, r.label,
                selected ? 12.6f * sc : 12.2f * sc,
                selected ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                1.0f, 1.0f, 1.0f, selected ? 0.99f : 0.88f);

            if (r.kind == RowDef::Kind::Submenu) {
                draw_txt(d, rx + rw - 10.0f * sc, ry + 7.0f * sc, r.val_text, 11.4f * sc,
                    selected ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                    selected ? ac.r : 0.82f, selected ? ac.g : 0.86f, selected ? ac.b : 0.92f,
                    selected ? 0.98f : 0.78f, VISE_TEXT_ALIGN_RIGHT);
            } else if (r.kind == RowDef::Kind::Slider) {
                float bar_w = 104.0f * sc;
                float bar_h = 4.5f * sc;
                float bar_x = rx + rw - bar_w - 94.0f * sc;
                float bar_y = ry + (row_h - 3.0f * sc - bar_h) * 0.5f;
                d->draw_rect(d->ctx, bar_x, bar_y, bar_w, bar_h, 1.0f, 1.0f, 1.0f, 0.14f, 2.5f * sc);

                float norm = (r.hi > r.lo) ? clampf((r.val - r.lo) / (r.hi - r.lo), 0.0f, 1.0f) : 0.0f;
                if (norm > 0.01f) {
                    d->draw_rect(d->ctx, bar_x, bar_y, norm * bar_w, bar_h, ac.r, ac.g, ac.b, selected ? 0.96f : 0.74f, 2.5f * sc);
                }
                float kx = bar_x + norm * bar_w - 2.5f * sc;
                d->draw_rect(d->ctx, kx, bar_y - 2.5f * sc, 5.0f * sc, bar_h + 5.0f * sc, 1.0f, 1.0f, 1.0f, 0.98f, 2.0f * sc);

                draw_txt(d, rx + rw - 10.0f * sc, ry + 7.0f * sc, r.val_text, 11.8f * sc,
                    selected ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                    1.0f, 1.0f, 1.0f, selected ? 0.98f : 0.82f, VISE_TEXT_ALIGN_RIGHT);
            } else if (r.kind == RowDef::Kind::Toggle) {
                float pill_w = 46.0f * sc;
                float pill_h = 18.0f * sc;
                float px = rx + rw - pill_w - 10.0f * sc;
                float py = ry + (row_h - 3.0f * sc - pill_h) * 0.5f;
                if (r.toggle_val) {
                    d->draw_rect(d->ctx, px, py, pill_w, pill_h, ac.r, ac.g, ac.b, 0.86f, 9.0f * sc);
                    bool light_accent = (ac.r * 0.3f + ac.g * 0.6f + ac.b * 0.1f) > 0.82f;
                    draw_txt(d, px + pill_w * 0.5f, py + 2.5f * sc, "ON", 10.5f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                        light_accent ? 0.08f : 1.0f, light_accent ? 0.09f : 1.0f, light_accent ? 0.12f : 1.0f, 1.0f,
                        VISE_TEXT_ALIGN_CENTER);
                } else {
                    d->draw_rect(d->ctx, px, py, pill_w, pill_h, 1.0f, 1.0f, 1.0f, 0.10f, 9.0f * sc);
                    draw_txt(d, px + pill_w * 0.5f, py + 2.5f * sc, "OFF", 10.5f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.80f, 0.84f, 0.90f, 0.90f, VISE_TEXT_ALIGN_CENTER);
                }
            } else if (r.kind == RowDef::Kind::Hotkey) {
                float bw = 128.0f * sc;
                float bh = 20.0f * sc;
                float bx = rx + rw - bw - 10.0f * sc;
                float by = ry + (row_h - 3.0f * sc - bh) * 0.5f;
                d->draw_rect(d->ctx, bx, by, bw, bh, ac.r, ac.g, ac.b, r.capturing ? 0.32f : 0.12f, 5.0f * sc);
                if (d->draw_rect_outline) {
                    d->draw_rect_outline(d->ctx, bx, by, bw, bh, ac.r, ac.g, ac.b, r.capturing ? 0.96f : 0.42f, 5.0f * sc, 1.0f * sc);
                }
                draw_txt(d, bx + bw * 0.5f, by + 3.0f * sc, r.val_text, 10.8f * sc, VISE_TEXT_WEIGHT_SEMIBOLD,
                    1.0f, 1.0f, 1.0f, 0.98f, VISE_TEXT_ALIGN_CENTER);
            } else if (r.kind == RowDef::Kind::Cycle) {
                if (r.id == RowId::AccentColor) {
                    float sw = 11.0f * sc;
                    d->draw_rect(d->ctx, rx + rw - 142.0f * sc, ry + 9.0f * sc, sw, sw, ac.r, ac.g, ac.b, 0.98f, 3.0f * sc);
                }
                draw_txt(d, rx + rw - 10.0f * sc, ry + 7.0f * sc, r.val_text, 11.8f * sc,
                    selected ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                    selected ? ac.r : 1.0f, selected ? ac.g : 1.0f, selected ? ac.b : 1.0f, 0.96f,
                    VISE_TEXT_ALIGN_RIGHT);
            } else {
                bool is_active_tag = (std::strcmp(r.val_text, "ACTIVE") == 0 || std::strcmp(r.val_text, "SAVED") == 0);
                draw_txt(d, rx + rw - 10.0f * sc, ry + 7.0f * sc, r.val_text, 11.4f * sc,
                    (is_active_tag || selected) ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                    is_active_tag ? ac.r : 1.0f,
                    is_active_tag ? ac.g : 1.0f,
                    is_active_tag ? ac.b : 1.0f,
                    (is_active_tag || selected) ? 0.98f : 0.66f, VISE_TEXT_ALIGN_RIGHT);
            }

            ry += row_h;
        }

        if (total_rows > max_vis) {
            float track_x = panel_x + panel_w - 6.0f * sc;
            float track_y = body_y + 2.0f * sc;
            float track_h = body_h - 16.0f * sc;
            float thumb_h = std::max(24.0f * sc, track_h * (static_cast<float>(vis_rows) / static_cast<float>(total_rows)));
            float thumb_y = track_y + (track_h - thumb_h) * (static_cast<float>(scroll) / static_cast<float>(total_rows - vis_rows));
            d->draw_rect(d->ctx, track_x, track_y, 2.5f * sc, track_h, 1.0f, 1.0f, 1.0f, 0.10f, 1.5f * sc);
            d->draw_rect(d->ctx, track_x, thumb_y, 2.5f * sc, thumb_h, ac.r, ac.g, ac.b, 0.88f, 1.5f * sc);
        }

        const float ftr_y = panel_y + panel_h - ftr_h;
        d->draw_rect(d->ctx, panel_x, ftr_y, panel_w, ftr_h, kDeepR, kDeepG, kDeepB, 0.88f, 0.0f);
        d->draw_rect(d->ctx, panel_x, ftr_y, panel_w, 1.0f * sc, 1.0f, 1.0f, 1.0f, 0.09f, 0.0f);
        const char* footer_msg = active_desc;
        if (cap_local == 4)      footer_msg = "Hold desired controller button or combo then release (Esc to cancel)...";
        else if (cap_local != 0) footer_msg = "Press ANY keyboard key or modifier combo to bind (Esc to cancel)...";
        draw_txt(d, panel_x + 14.0f * sc, ftr_y + 7.0f * sc,
            footer_msg,
            11.0f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.94f, 0.96f, 1.0f, 0.94f);
        char hint_line[160];
        if (has_crumb) {
            std::snprintf(hint_line, sizeof(hint_line),
                "Arrows Edit  |  R Reset  |  Back/B Return  |  %s Close",
                format_hotkey(snap.menu_key).c_str());
        } else {
            std::snprintf(hint_line, sizeof(hint_line),
                "Q/E Tabs  |  Enter/Right Open  |  F/Y Mode  |  %s Close",
                format_hotkey(snap.menu_key).c_str());
        }
        draw_txt(d, panel_x + 14.0f * sc, ftr_y + 26.0f * sc, hint_line, 10.2f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.70f, 0.75f, 0.82f, 0.90f);
        return;
    }

    const float ftr_y = panel_y + panel_h - ftr_h;
    d->draw_rect(d->ctx, panel_x, ftr_y, panel_w, ftr_h, kDeepR, kDeepG, kDeepB, 0.88f, 0.0f);
    d->draw_rect(d->ctx, panel_x, ftr_y, panel_w, 1.0f * sc, 1.0f, 1.0f, 1.0f, 0.09f, 0.0f);
    draw_txt(d, panel_x + 14.0f * sc, ftr_y + 7.0f * sc, "Turn Lock Controls OFF in Settings to watch live bars while driving", 10.8f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.94f, 0.96f, 1.0f, 0.94f);
    char info_hint[160];
    std::snprintf(info_hint, sizeof(info_hint),
        "Q/E Tabs  |  %s Toggle ON/OFF  |  %s / Esc Close",
        format_hotkey(snap.toggle_key).c_str(), format_hotkey(snap.menu_key).c_str());
    draw_txt(d, panel_x + 14.0f * sc, ftr_y + 26.0f * sc, info_hint, 10.2f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.70f, 0.75f, 0.82f, 0.90f);
}

} // namespace invpower
