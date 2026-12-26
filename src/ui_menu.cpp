#include "ui_menu.hpp"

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

struct RawXInputGamepad {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
};
struct RawXInputState {
    uint32_t         dwPacketNumber;
    RawXInputGamepad Gamepad;
};
using FnXInputGetState = uint32_t (WINAPI*)(uint32_t dwUserIndex, RawXInputState* pState);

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

struct RowDef {
    enum class Kind { Slider, Toggle, Action, Cycle, Hotkey };
    Kind        kind;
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

static RowDef make_row(
    RowDef::Kind kind, const char* label, const char* desc,
    float val, float lo, float hi, float def_val,
    const char* val_text, bool toggle_val, bool capturing = false)
{
    RowDef r{};
    r.kind       = kind;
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
    RowDef items[20]{};
    int    count = 0;
    void clear() noexcept { count = 0; }
    void push_back(const RowDef& r) noexcept { if (count < 20) items[count++] = r; }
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

static void build_rows(int tab_idx, const UiTelemetrySnapshot& snap, int capture_id, RowList& rows) {
    rows.clear();
    const DriftTuning& t = snap.tuning;
    char b[48];

    if (tab_idx == 0) { // PROFILES
        char prof_val[48];
        std::snprintf(prof_val, sizeof(prof_val), "< %s >", profile_name(snap.active_profile));
        rows.push_back(make_row(RowDef::Kind::Toggle, "VIInversePower Enabled", "Master switch for drift torque & grip physics", 0, 0, 1, 1, snap.enabled ? "ON" : "OFF", snap.enabled));
        rows.push_back(make_row(RowDef::Kind::Cycle,  "Active Drift Profile", "Left/Right or Enter to switch drift preset immediately", 0, 0, 5, 0, prof_val, false));
        rows.push_back(make_row(RowDef::Kind::Action, "Balanced (Default)", "Smooth all-rounder: 3.20x torque, 0.78 grip, yaw assist", 0, 0, 0, 0, snap.active_profile == DriftProfile::Balanced ? "ACTIVE" : "APPLY", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Street / Classic", "Pure classic InversePower: stock grip, 2.35x torque", 0, 0, 0, 0, snap.active_profile == DriftProfile::Street ? "ACTIVE" : "APPLY", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Drift / Deep Angle", "Deep angle drift spec: 3.85x torque, 0.66 grip, strong kick", 0, 0, 0, 0, snap.active_profile == DriftProfile::Drift ? "ACTIVE" : "APPLY", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Heavy Sedan (Intruder)", "Heavy 4-door / muscle spec: 4.10x torque, 0.70 grip, stability", 0, 0, 0, 0, snap.active_profile == DriftProfile::Heavy ? "ACTIVE" : "APPLY", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Tight / Lot (Gymkhana)", "Low-speed lot & figure-8 drifting: 3.75x torque, 0.68 grip", 0, 0, 0, 0, snap.active_profile == DriftProfile::Tight ? "ACTIVE" : "APPLY", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Save Car Override (This Model)", "Persist current drift setup specifically for this vehicle model", 0, 0, 0, 0, snap.has_car_override ? "SAVED" : "SAVE", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Clear Car Override", "Remove saved per-vehicle override for this model", 0, 0, 0, 0, "CLEAR", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Save All Settings to INI", "Save active profile, sliders, accent & hotkeys to disk", 0, 0, 0, 0, "SAVE", false));
    } else if (tab_idx == 1) { // TORQUE
        rows.push_back(make_row(RowDef::Kind::Slider, "Max Torque Multiplier", "Peak wheel torque compensation (1.00x = stock)", t.max_torque_mult, 1.0f, 8.0f, 3.20f, fmt_x(b, t.max_torque_mult), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Max Power Boost %", "Extra top-speed engine power during drift (0% = torque only)", t.max_power_boost_pct, 0.0f, 100.0f, 28.0f, fmt_pct(b, t.max_power_boost_pct), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Deadzone Angle", "Minimum slide angle before compensation engages", t.min_angle_deg, 1.0f, 25.0f, 4.0f, fmt_deg(b, t.min_angle_deg), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Full Boost Angle", "Slide angle reaching 100% torque compensation", t.max_angle_deg, 20.0f, 80.0f, 55.0f, fmt_deg(b, t.max_angle_deg), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Entry Curve Exponent", "<1.0 = snappier entry, 1.0 = linear, >1.0 = gentler entry", t.angle_exponent, 0.45f, 2.50f, 0.85f, fmt_f2(b, t.angle_exponent), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Spinout Cutoff Angle", "Tapers torque off smoothly past this angle", t.spinout_cutoff_deg, 55.0f, 90.0f, 78.0f, fmt_deg(b, t.spinout_cutoff_deg), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Full Boost Speed", "Speed receiving 100% of configured torque boost", t.speed_full_kmh, 20.0f, 120.0f, 50.0f, fmt_kmh(b, t.speed_full_kmh), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "High-Speed Taper", "High speed where negative feedback tapers boost down", t.speed_zero_kmh, 80.0f, 300.0f, 185.0f, fmt_kmh(b, t.speed_zero_kmh), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Min Speed Factor", "Residual boost kept at/above High-Speed Taper", t.min_speed_factor, 0.0f, 1.0f, 0.18f, fmt_p0(b, t.min_speed_factor), false));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Auto-Scale By Top Speed", "Give slower/heavier sedans slightly more torque than supercars", 0, 0, 1, 1, t.auto_scale_by_top_speed ? "ON" : "OFF", t.auto_scale_by_top_speed));
    } else if (tab_idx == 2) { // GRIP
        char fric_txt[48];
        if (t.drift_friction_min >= 0.995f) std::snprintf(fric_txt, sizeof(fric_txt), "1.00 (STOCK)");
        else std::snprintf(fric_txt, sizeof(fric_txt), "%.2f", t.drift_friction_min);
        char red_txt[48];
        if (t.reduce_grip_angle_deg < 0.5f) std::snprintf(red_txt, sizeof(red_txt), "OFF");
        else std::snprintf(red_txt, sizeof(red_txt), "%.0f deg", t.reduce_grip_angle_deg);

        rows.push_back(make_row(RowDef::Kind::Slider, "Drift Friction Min", "Progressive slip during drifts (1.00 = stock, lower = looser)", t.drift_friction_min, 0.40f, 1.00f, 0.78f, fric_txt, false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Friction Start Angle", "Slip angle where progressive grip softening begins", t.friction_start_angle_deg, 2.0f, 35.0f, 8.0f, fmt_deg(b, t.friction_start_angle_deg), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Handbrake Kick Bonus", "Extra torque burst right after releasing handbrake", t.kick_torque_bonus, 0.0f, 3.0f, 0.85f, fmt_px(b, t.kick_torque_bonus), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Handbrake Kick Grip Dip", "Brief extra friction softening right after handbrake tap", t.kick_friction_dip, 0.0f, 0.35f, 0.10f, fmt_f2(b, t.kick_friction_dip), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Handbrake Kick Duration", "Decay length of the handbrake initiation surge", t.kick_duration_s, 0.0f, 1.50f, 0.55f, fmt_sec(b, t.kick_duration_s), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Counter-Steer Bonus", "Extra torque stability while counter-steering into a slide", t.countersteer_bonus, 0.0f, 1.0f, 0.25f, fmt_p0(b, t.countersteer_bonus), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Yaw Spinout Damping", "Cuts torque & restores grip if rear whips too fast", t.yaw_damping_strength, 0.0f, 1.0f, 0.75f, fmt_p0(b, t.yaw_damping_strength), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Yaw Damping Start", "Yaw angular speed where spinout protection kicks in", t.yaw_damping_start_rps, 0.5f, 4.0f, 1.35f, fmt_rps(b, t.yaw_damping_start_rps), false));
        rows.push_back(make_row(RowDef::Kind::Slider, "Hard Reduce-Grip Angle", "Optional binary low-grip assist above this angle (0 = OFF)", t.reduce_grip_angle_deg, 0.0f, 65.0f, 0.0f, red_txt, false));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Require All Wheels", "Never boost while airborne", 0, 0, 1, 1, t.require_all_wheels ? "ON" : "OFF", t.require_all_wheels));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Disable On Handbrake", "Pause torque boost while holding handbrake", 0, 0, 1, 0, t.disable_on_handbrake ? "ON" : "OFF", t.disable_on_handbrake));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Affect Motorcycles", "Apply drift compensation to bikes too", 0, 0, 1, 0, t.affect_motorcycles ? "ON" : "OFF", t.affect_motorcycles));
    } else if (tab_idx == 4) { // SETTINGS
        char mode_val[48];
        std::snprintf(mode_val, sizeof(mode_val), "< %s >", snap.advanced_mode ? "Advanced" : "Basic");
        char pos_val[48];
        std::snprintf(pos_val, sizeof(pos_val), "< %s >", snap.menu_pos_right ? "Top-Right" : "Top-Left");
        char acc_val[48];
        std::snprintf(acc_val, sizeof(acc_val), "< %s >", accent_info(snap.accent_color).name);
        std::string mk = (capture_id == 1) ? "PRESS ANY KEY..."   : format_hotkey(snap.menu_key);
        std::string tk = (capture_id == 2) ? "PRESS ANY KEY..."   : format_hotkey(snap.toggle_key);
        std::string rk = (capture_id == 3) ? "PRESS ANY KEY..."   : format_hotkey(snap.reload_key);
        std::string pb = (capture_id == 4) ? "PRESS PAD COMBO..." : format_pad_binding(snap.pad_menu_bind);

        rows.push_back(make_row(RowDef::Kind::Cycle,  "UI Mode", "Switch between Basic (Quick Drift) and Advanced (full physics & telemetry)", 0, 0, 1, 0, mode_val, false));
        rows.push_back(make_row(RowDef::Kind::Cycle,  "Menu Position", "Dock menu on Top-Left or Top-Right corner of the screen (auto-saved)", 0, 0, 1, 0, pos_val, false));
        rows.push_back(make_row(RowDef::Kind::Cycle,  "UI Accent Colour", "Left/Right or Enter to change accent colour (auto-saved)", 0, 0, 7, 0, acc_val, false));
        rows.push_back(make_row(RowDef::Kind::Hotkey, "Keyboard Menu Hotkey", "Enter then press ANY key or Ctrl/Shift/Alt combo (Esc cancels)", 0, 0, 0, 0, mk.c_str(), false, capture_id == 1));
        rows.push_back(make_row(RowDef::Kind::Hotkey, "Quick Toggle ON / OFF Hotkey", "Enter then press ANY key or modifier combo (Esc cancels)", 0, 0, 0, 0, tk.c_str(), false, capture_id == 2));
        rows.push_back(make_row(RowDef::Kind::Hotkey, "Reload INI Hotkey", "Enter then press ANY key or modifier combo (Esc cancels)", 0, 0, 0, 0, rk.c_str(), false, capture_id == 3));
        rows.push_back(make_row(RowDef::Kind::Hotkey, "Controller Menu Bind", "Left/Right to cycle presets, or Enter/A to press any pad combo (Esc cancels)", 0, 0, 0, 0, pb.c_str(), false, capture_id == 4));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Mini Drift HUD (While Sliding)", "Show compact bottom-center angle/torque pill only while sliding", 0, 0, 1, 0, snap.mini_hud ? "ON" : "OFF", snap.mini_hud));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Lock Controls While Open", "Block driving/menus while open (keeps camera orbit 100% free)", 0, 0, 1, 1, snap.lock_controls ? "ON" : "OFF", snap.lock_controls));
        rows.push_back(make_row(RowDef::Kind::Toggle, "Debug Telemetry in vise.log", "Log live angle, yaw, torque & friction every 0.5s while drifting", 0, 0, 1, 0, snap.debug_log_telemetry ? "ON" : "OFF", snap.debug_log_telemetry));
        rows.push_back(make_row(RowDef::Kind::Action, "Reset All Binds to Defaults", "Restore Ctrl+], Ctrl+Shift+], Ctrl+Alt+] & RB+Down controller bind", 0, 0, 0, 0, "RESET", false));
        rows.push_back(make_row(RowDef::Kind::Action, "Reload VIInversePower.ini", "Reload all settings & vehicle overrides from disk", 0, 0, 0, 0, "RELOAD", false));
    }
}

static void build_basic_rows(int basic_tab, const UiTelemetrySnapshot& snap, int capture_id, RowList& rows) {
    if (basic_tab == 1) {
        build_rows(4, snap, capture_id, rows);
        return;
    }
    rows.clear();
    const DriftTuning& t = snap.tuning;
    char b[48];
    char prof_val[48];
    std::snprintf(prof_val, sizeof(prof_val), "< %s >", profile_name(snap.active_profile));
    char fric_txt[48];
    if (t.drift_friction_min >= 0.995f) std::snprintf(fric_txt, sizeof(fric_txt), "1.00 (STOCK)");
    else std::snprintf(fric_txt, sizeof(fric_txt), "%.2f", t.drift_friction_min);

    rows.push_back(make_row(RowDef::Kind::Toggle, "InversePower Master", "Enable or disable dynamic drift torque compensation", 0, 0, 1, 1, snap.enabled ? "ON" : "OFF", snap.enabled));
    rows.push_back(make_row(RowDef::Kind::Cycle,  "Drift Profile", profile_summary(snap.active_profile), 0, 0, 5, 0, prof_val, false));
    rows.push_back(make_row(RowDef::Kind::Slider, "Drift Power (Max Torque)", "Peak wheel torque multiplier while sliding (1.00x = stock)", t.max_torque_mult, 1.0f, 8.0f, 3.20f, fmt_x(b, t.max_torque_mult), false));
    rows.push_back(make_row(RowDef::Kind::Slider, "Rear Grip (Min Friction)", "Progressive slip in deep drift (1.00 = stock, lower = looser)", t.drift_friction_min, 0.40f, 1.00f, 0.78f, fric_txt, false));
    rows.push_back(make_row(RowDef::Kind::Slider, "Handbrake Kick Boost", "Extra torque surge right after tapping handbrake", t.kick_torque_bonus, 0.0f, 3.0f, 0.85f, fmt_px(b, t.kick_torque_bonus), false));
    rows.push_back(make_row(RowDef::Kind::Toggle, "Mini Drift HUD (While Sliding)", "Show compact live angle & torque readout only while drifting", 0, 0, 1, 0, snap.mini_hud ? "ON" : "OFF", snap.mini_hud));
    rows.push_back(make_row(RowDef::Kind::Action, "Save Car Override (This Model)", "Persist current drift setup specifically for this vehicle model", 0, 0, 0, 0, snap.has_car_override ? "SAVED" : "SAVE", false));
    rows.push_back(make_row(RowDef::Kind::Action, "Save All Settings to INI", "Save active profile, sliders, accent & hotkeys to disk", 0, 0, 0, 0, "SAVE", false));
    rows.push_back(make_row(RowDef::Kind::Cycle,  "Switch to Advanced Mode", "Unlock all 5 tabs (Torque, Grip, Telemetry & Settings) or press F / Y", 0, 0, 1, 0, "< Basic >", false));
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

int UiMenu::current_tab_item_count() const {
    if (!engine_.advanced_mode()) {
        return (basic_tab_ == 0) ? 9 : 12;
    }
    switch (tab_) {
        case Tab::Profiles: return 10;
        case Tab::Torque:   return 10;
        case Tab::Grip:     return 12;
        case Tab::LiveInfo: return 0;
        case Tab::Settings: return 12;
        default:            return 0;
    }
}

void UiMenu::handle_toggle_ui_mode() {
    capture_target_    = CaptureTarget::None;
    pad_capture_armed_ = false;
    pad_capture_peak_  = 0;
    bool next_adv = !engine_.advanced_mode();
    engine_.set_advanced_mode(next_adv);
    if (next_adv) {
        tab_ = (basic_tab_ == 1) ? Tab::Settings : Tab::Profiles;
    } else {
        basic_tab_ = (tab_ == Tab::Settings) ? 1 : 0;
    }
    engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
    selected_row_ = 0;
}

void UiMenu::handle_action_up() {
    int n = current_tab_item_count();
    if (n <= 0) return;
    selected_row_ = (selected_row_ - 1 + n) % n;
}

void UiMenu::handle_action_down() {
    int n = current_tab_item_count();
    if (n <= 0) return;
    selected_row_ = (selected_row_ + 1) % n;
}

void UiMenu::handle_tab_delta(int delta) {
    capture_target_    = CaptureTarget::None;
    pad_capture_armed_ = false;
    pad_capture_peak_  = 0;
    if (!engine_.advanced_mode()) {
        basic_tab_ = (basic_tab_ + delta + 2) % 2;
        engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
        selected_row_ = 0;
        return;
    }
    int t = (static_cast<int>(tab_) + delta + static_cast<int>(Tab::Count)) % static_cast<int>(Tab::Count);
    tab_ = static_cast<Tab>(t);
    engine_.set_last_tabs(static_cast<int>(tab_), basic_tab_);
    int n = current_tab_item_count();
    if (n <= 0) selected_row_ = 0;
    else if (selected_row_ >= n) selected_row_ = n - 1;
}

void UiMenu::handle_action_adjust(int dir, bool fine, bool coarse) {
    float mult = fine ? 0.25f : (coarse ? 3.0f : 1.0f);
    int row = selected_row_;
    const bool adv = engine_.advanced_mode();
    const bool on_settings = adv ? (tab_ == Tab::Settings) : (basic_tab_ == 1);

    if (on_settings) {
        if (row == 0) {
            handle_toggle_ui_mode();
        } else if (row == 1) {
            engine_.toggle_menu_pos();
        } else if (row == 2) {
            engine_.cycle_accent_color(dir);
        } else if (row == 6) {
            engine_.cycle_pad_menu_bind(dir);
        } else if (row == 7) {
            auto snap = engine_.snapshot_for_ui();
            engine_.set_mini_hud(!snap.mini_hud);
            engine_.save_config_to_ini(false);
        } else if (row == 8) {
            engine_.set_lock_controls(!engine_.lock_controls());
            engine_.save_config_to_ini(false);
        } else if (row == 9) {
            auto snap = engine_.snapshot_for_ui();
            engine_.set_debug_telemetry(!snap.debug_log_telemetry);
            engine_.save_config_to_ini(false);
        }
        return;
    }

    if (!adv) { // BASIC QUICK DRIFT
        switch (row) {
            case 0: engine_.toggle_enabled(false); break;
            case 1: {
                auto snap = engine_.snapshot_for_ui();
                int n = static_cast<int>(DriftProfile::Count);
                int next = (static_cast<int>(snap.active_profile) + dir + n) % n;
                engine_.set_profile(static_cast<DriftProfile>(next), false);
                break;
            }
            case 2: engine_.edit_active_tuning([&](DriftTuning& t) { t.max_torque_mult    += dir * 0.10f * mult; }); break;
            case 3: engine_.edit_active_tuning([&](DriftTuning& t) { t.drift_friction_min += dir * 0.02f * mult; }); break;
            case 4: engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_torque_bonus  += dir * 0.10f * mult; }); break;
            case 5: {
                auto snap = engine_.snapshot_for_ui();
                engine_.set_mini_hud(!snap.mini_hud);
                engine_.save_config_to_ini(false);
                break;
            }
            case 8: handle_toggle_ui_mode(); break;
            default: break;
        }
        return;
    }

    if (tab_ == Tab::Profiles) {
        if (row == 0) {
            engine_.toggle_enabled(false);
        } else if (row == 1) {
            auto snap = engine_.snapshot_for_ui();
            int n = static_cast<int>(DriftProfile::Count);
            int next = (static_cast<int>(snap.active_profile) + dir + n) % n;
            engine_.set_profile(static_cast<DriftProfile>(next), false);
        }
        return;
    }

    if (tab_ == Tab::Torque) {
        engine_.edit_active_tuning([&](DriftTuning& t) {
            switch (row) {
                case 0: t.max_torque_mult         += dir * 0.10f * mult; break;
                case 1: t.max_power_boost_pct     += dir * 2.0f  * mult; break;
                case 2: t.min_angle_deg           += dir * 0.5f  * mult; break;
                case 3: t.max_angle_deg           += dir * 2.0f  * mult; break;
                case 4: t.angle_exponent          += dir * 0.05f * mult; break;
                case 5: t.spinout_cutoff_deg      += dir * 2.0f  * mult; break;
                case 6: t.speed_full_kmh          += dir * 5.0f  * mult; break;
                case 7: t.speed_zero_kmh          += dir * 10.0f * mult; break;
                case 8: t.min_speed_factor        += dir * 0.05f * mult; break;
                case 9: t.auto_scale_by_top_speed = !t.auto_scale_by_top_speed; break;
                default: break;
            }
        });
        return;
    }

    if (tab_ == Tab::Grip) {
        engine_.edit_active_tuning([&](DriftTuning& t) {
            switch (row) {
                case 0:  t.drift_friction_min       += dir * 0.02f * mult; break;
                case 1:  t.friction_start_angle_deg += dir * 1.0f  * mult; break;
                case 2:  t.kick_torque_bonus        += dir * 0.10f * mult; break;
                case 3:  t.kick_friction_dip        += dir * 0.02f * mult; break;
                case 4:  t.kick_duration_s          += dir * 0.05f * mult; break;
                case 5:  t.countersteer_bonus       += dir * 0.05f * mult; break;
                case 6:  t.yaw_damping_strength     += dir * 0.05f * mult; break;
                case 7:  t.yaw_damping_start_rps    += dir * 0.10f * mult; break;
                case 8:  t.reduce_grip_angle_deg    += dir * 5.0f  * mult; break;
                case 9:  t.require_all_wheels       = !t.require_all_wheels; break;
                case 10: t.disable_on_handbrake     = !t.disable_on_handbrake; break;
                case 11: t.affect_motorcycles       = !t.affect_motorcycles; break;
                default: break;
            }
        });
    }
}

void UiMenu::handle_action_accept() {
    int row = selected_row_;
    const bool adv = engine_.advanced_mode();
    const bool on_settings = adv ? (tab_ == Tab::Settings) : (basic_tab_ == 1);

    if (on_settings) {
        switch (row) {
            case 0: handle_toggle_ui_mode(); break;
            case 1: engine_.toggle_menu_pos(); break;
            case 2: engine_.cycle_accent_color(+1); break;
            case 3: capture_target_ = CaptureTarget::Menu; break;
            case 4: capture_target_ = CaptureTarget::Toggle; break;
            case 5: capture_target_ = CaptureTarget::Reload; break;
            case 6:
                capture_target_    = CaptureTarget::PadMenu;
                pad_capture_armed_ = false;
                pad_capture_peak_  = 0;
                break;
            case 7: case 8: case 9:
                handle_action_adjust(+1, false, false);
                break;
            case 10:
                engine_.set_menu_key({ 0xDD, MOD_CTRL });
                engine_.set_toggle_key({ 0xDD, MOD_CTRL | MOD_SHIFT });
                engine_.set_reload_key({ 0xDD, MOD_CTRL | MOD_ALT });
                engine_.set_pad_menu_bind({ static_cast<uint16_t>(PAD_RB | PAD_DOWN) });
                engine_.push_toast("Reset binds to Ctrl+] / Shift / Alt & RB+Down", 2.6);
                break;
            case 11:
                engine_.reload_config(true);
                break;
            default: break;
        }
        return;
    }

    if (!adv) {
        switch (row) {
            case 0: engine_.toggle_enabled(false); break;
            case 1: engine_.cycle_profile(false); break;
            case 5: handle_action_adjust(+1, false, false); break;
            case 6: engine_.save_vehicle_override(true); break;
            case 7: engine_.save_config_to_ini(true); break;
            case 8: handle_toggle_ui_mode(); break;
            default: break;
        }
        return;
    }

    if (tab_ == Tab::Profiles) {
        switch (row) {
            case 0: engine_.toggle_enabled(false); break;
            case 1: engine_.cycle_profile(false); break;
            case 2: engine_.set_profile(DriftProfile::Balanced, true); break;
            case 3: engine_.set_profile(DriftProfile::Street, true); break;
            case 4: engine_.set_profile(DriftProfile::Drift, true); break;
            case 5: engine_.set_profile(DriftProfile::Heavy, true); break;
            case 6: engine_.set_profile(DriftProfile::Tight, true); break;
            case 7: engine_.save_vehicle_override(true); break;
            case 8: engine_.clear_vehicle_override(true); break;
            case 9: engine_.save_config_to_ini(true); break;
            default: break;
        }
        return;
    }
    if (tab_ == Tab::Torque && row == 9) {
        engine_.edit_active_tuning([](DriftTuning& t) { t.auto_scale_by_top_speed = !t.auto_scale_by_top_speed; });
    } else if (tab_ == Tab::Grip && (row >= 9 && row <= 11)) {
        handle_action_adjust(+1, false, false);
    }
}

void UiMenu::handle_action_reset_item() {
    DriftTuning def{};
    int row = selected_row_;
    const bool adv = engine_.advanced_mode();
    const bool on_settings = adv ? (tab_ == Tab::Settings) : (basic_tab_ == 1);

    if (on_settings) {
        if (row == 1)      engine_.set_menu_pos_right(false);
        else if (row == 3) engine_.set_menu_key({ 0xDD, MOD_CTRL });
        else if (row == 4) engine_.set_toggle_key({ 0xDD, MOD_CTRL | MOD_SHIFT });
        else if (row == 5) engine_.set_reload_key({ 0xDD, MOD_CTRL | MOD_ALT });
        else if (row == 6) engine_.set_pad_menu_bind({ static_cast<uint16_t>(PAD_RB | PAD_DOWN) });
        return;
    }
    if (!adv) {
        if (row == 2)      engine_.edit_active_tuning([&](DriftTuning& t) { t.max_torque_mult    = def.max_torque_mult; });
        else if (row == 3) engine_.edit_active_tuning([&](DriftTuning& t) { t.drift_friction_min = def.drift_friction_min; });
        else if (row == 4) engine_.edit_active_tuning([&](DriftTuning& t) { t.kick_torque_bonus  = def.kick_torque_bonus; });
        return;
    }

    if (tab_ == Tab::Torque) {
        engine_.edit_active_tuning([&](DriftTuning& t) {
            switch (row) {
                case 0: t.max_torque_mult         = def.max_torque_mult; break;
                case 1: t.max_power_boost_pct     = def.max_power_boost_pct; break;
                case 2: t.min_angle_deg           = def.min_angle_deg; break;
                case 3: t.max_angle_deg           = def.max_angle_deg; break;
                case 4: t.angle_exponent          = def.angle_exponent; break;
                case 5: t.spinout_cutoff_deg      = def.spinout_cutoff_deg; break;
                case 6: t.speed_full_kmh          = def.speed_full_kmh; break;
                case 7: t.speed_zero_kmh          = def.speed_zero_kmh; break;
                case 8: t.min_speed_factor        = def.min_speed_factor; break;
                case 9: t.auto_scale_by_top_speed = def.auto_scale_by_top_speed; break;
                default: break;
            }
        });
    } else if (tab_ == Tab::Grip) {
        engine_.edit_active_tuning([&](DriftTuning& t) {
            switch (row) {
                case 0:  t.drift_friction_min       = def.drift_friction_min; break;
                case 1:  t.friction_start_angle_deg = def.friction_start_angle_deg; break;
                case 2:  t.kick_torque_bonus        = def.kick_torque_bonus; break;
                case 3:  t.kick_friction_dip        = def.kick_friction_dip; break;
                case 4:  t.kick_duration_s          = def.kick_duration_s; break;
                case 5:  t.countersteer_bonus       = def.countersteer_bonus; break;
                case 6:  t.yaw_damping_strength     = def.yaw_damping_strength; break;
                case 7:  t.yaw_damping_start_rps    = def.yaw_damping_start_rps; break;
                case 8:  t.reduce_grip_angle_deg    = def.reduce_grip_angle_deg; break;
                case 9:  t.require_all_wheels       = def.require_all_wheels; break;
                case 10: t.disable_on_handbrake     = def.disable_on_handbrake; break;
                case 11: t.affect_motorcycles       = def.affect_motorcycles; break;
                default: break;
            }
        });
    }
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
            open_ = false;
            open_atomic_.store(false, std::memory_order_relaxed);
            engine_.set_ui_open_hint(false);
            held_left_ = held_right_ = held_up_ = held_down_ = false;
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
    void* xinput_fn = nullptr;
    if (HMODULE mod = GetModuleHandleA("xinput1_4.dll")) {
        xinput_fn = reinterpret_cast<void*>(GetProcAddress(mod, "vise_xinput_get_raw_state"));
        if (!xinput_fn) xinput_fn = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
    }
    if (!xinput_fn) {
        HMODULE mod = GetModuleHandleA("xinput9_1_0.dll");
        if (!mod) mod = LoadLibraryA("xinput9_1_0.dll");
        if (mod) xinput_fn = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
    }

    bool  sdl_tried = false;
    void* sdl_was_init = nullptr;
    void* sdl_lock_joysticks = nullptr;
    void* sdl_unlock_joysticks = nullptr;
    void* sdl_get_gamepads = nullptr;
    void* sdl_get_from_id = nullptr;
    void* sdl_gamepad_connected = nullptr;
    void* sdl_get_button = nullptr;
    void* sdl_get_axis = nullptr;
    void* sdl_free = nullptr;

    uint8_t connected_xinput_mask = 0x0Fu;
    auto last_xinput_rescan = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    auto last_sdl_probe     = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    bool sdl_pad_present    = false;

    for (;;) {
        auto now = std::chrono::steady_clock::now();
        uint16_t cur = 0, stick_d = 0;
        bool fine = false, coarse = false, any_pad = false;

        if (xinput_fn) {
            auto fn = reinterpret_cast<FnXInputGetState>(xinput_fn);
            bool rescan = (now - last_xinput_rescan) >= std::chrono::milliseconds(2500);
            if (rescan) last_xinput_rescan = now;
            for (uint32_t slot = 0; slot < 4; ++slot) {
                uint8_t bit = static_cast<uint8_t>(1u << slot);
                if (!(connected_xinput_mask & bit) && !rescan) continue;
                RawXInputState st{};
                if (fn(slot, &st) == 0) {
                    connected_xinput_mask |= bit;
                    any_pad = true;
                    cur |= st.Gamepad.wButtons;
                    if (st.Gamepad.bLeftTrigger  > 110) fine   = true;
                    if (st.Gamepad.bRightTrigger > 110) coarse = true;
                    if (st.Gamepad.sThumbLX < -19000) stick_d |= kPadLeft;
                    if (st.Gamepad.sThumbLX >  19000) stick_d |= kPadRight;
                    if (st.Gamepad.sThumbLY >  19000) stick_d |= kPadUp;
                    if (st.Gamepad.sThumbLY < -19000) stick_d |= kPadDown;
                } else {
                    connected_xinput_mask &= static_cast<uint8_t>(~bit);
                }
            }
        }

        // Poll SDL3 (DualSense / DualShock / Switch Pro) alongside XInput so DualSense still
        // works even when VODKA / Steam / a virtual XInput device occupies XInput slot 0.
        if (!sdl_tried) {
            if (HMODULE sdl = GetModuleHandleA("SDL3.dll")) {
                sdl_tried             = true;
                sdl_was_init          = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_WasInit"));
                sdl_lock_joysticks    = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_LockJoysticks"));
                sdl_unlock_joysticks  = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_UnlockJoysticks"));
                sdl_get_gamepads      = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepads"));
                sdl_get_from_id       = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadFromID"));
                sdl_gamepad_connected = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GamepadConnected"));
                sdl_get_button        = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadButton"));
                sdl_get_axis          = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadAxis"));
                sdl_free              = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_free"));
            }
        }

        bool should_poll_sdl = sdl_pad_present || ((now - last_sdl_probe) >= std::chrono::milliseconds(1500));
        if (should_poll_sdl && sdl_get_gamepads && sdl_get_from_id && sdl_get_button && sdl_get_axis && sdl_free) {
            last_sdl_probe = now;
            using FnWasInit     = uint32_t  (__cdecl*)(uint32_t);
            using FnVoid        = void      (__cdecl*)();
            using FnGetGamepads = uint32_t* (__cdecl*)(int*);
            using FnGetFromId   = void*     (__cdecl*)(uint32_t);
            using FnConnected   = uint8_t   (__cdecl*)(void*);
            using FnGetButton   = uint8_t   (__cdecl*)(void*, int);
            using FnGetAxis     = int16_t   (__cdecl*)(void*, int);
            using FnFree        = void      (__cdecl*)(void*);

            constexpr uint32_t kSdlInitGamepad = 0x00002000u;
            bool sdl_ready = !sdl_was_init ||
                ((reinterpret_cast<FnWasInit>(sdl_was_init)(kSdlInitGamepad) & kSdlInitGamepad) != 0);

            bool found_sdl = false;
            if (sdl_ready) {
                int count = 0;
                if (uint32_t* ids = reinterpret_cast<FnGetGamepads>(sdl_get_gamepads)(&count)) {
                    if (count > 0) {
                        if (sdl_lock_joysticks) reinterpret_cast<FnVoid>(sdl_lock_joysticks)();
                        for (int i = 0; i < count; ++i) {
                            void* gp = reinterpret_cast<FnGetFromId>(sdl_get_from_id)(ids[i]);
                            if (!gp) continue;
                            if (sdl_gamepad_connected && !reinterpret_cast<FnConnected>(sdl_gamepad_connected)(gp)) continue;
                            found_sdl = any_pad = true;
                            auto fn_btn  = reinterpret_cast<FnGetButton>(sdl_get_button);
                            auto fn_axis = reinterpret_cast<FnGetAxis>(sdl_get_axis);
                            if (fn_btn(gp, 0))  cur |= kPadA;
                            if (fn_btn(gp, 1))  cur |= kPadB;
                            if (fn_btn(gp, 2))  cur |= kPadX;
                            if (fn_btn(gp, 3))  cur |= kPadY;
                            if (fn_btn(gp, 4))  cur |= kPadBack;
                            if (fn_btn(gp, 6))  cur |= kPadStart;
                            if (fn_btn(gp, 7))  cur |= kPadL3;
                            if (fn_btn(gp, 8))  cur |= kPadR3;
                            if (fn_btn(gp, 9))  cur |= kPadLB;
                            if (fn_btn(gp, 10)) cur |= kPadRB;
                            if (fn_btn(gp, 11)) cur |= kPadUp;
                            if (fn_btn(gp, 12)) cur |= kPadDown;
                            if (fn_btn(gp, 13)) cur |= kPadLeft;
                            if (fn_btn(gp, 14)) cur |= kPadRight;

                            int16_t lx = fn_axis(gp, 0), ly = fn_axis(gp, 1);
                            int16_t lt = fn_axis(gp, 4), rt = fn_axis(gp, 5);
                            if (lt > 14000) fine   = true;
                            if (rt > 14000) coarse = true;
                            if (lx < -19000) stick_d |= kPadLeft;
                            if (lx >  19000) stick_d |= kPadRight;
                            if (ly < -19000) stick_d |= kPadUp;
                            if (ly >  19000) stick_d |= kPadDown;
                        }
                        if (sdl_unlock_joysticks) reinterpret_cast<FnVoid>(sdl_unlock_joysticks)();
                    }
                    reinterpret_cast<FnFree>(sdl_free)(ids);
                }
            }
            sdl_pad_present = found_sdl;
        }

        uint64_t packed = static_cast<uint64_t>(cur)
                        | (static_cast<uint64_t>(stick_d) << 16)
                        | (fine    ? (1ull << 32) : 0ull)
                        | (coarse  ? (1ull << 33) : 0ull)
                        | (any_pad ? (1ull << 34) : 0ull);
        pad_atomic_state_.store(packed, std::memory_order_relaxed);

        auto sleep_ms = open_atomic_.load(std::memory_order_relaxed) ? 16 : 36;
        std::unique_lock<std::mutex> lk(pad_stop_mtx_);
        if (pad_cv_.wait_for(lk, std::chrono::milliseconds(sleep_ms), [this] { return pad_stop_; })) {
            break;
        }
    }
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
        if (capture_target_ != CaptureTarget::None) {
            capture_target_ = CaptureTarget::None;
            wake_overlay();
            return;
        }
        open_ = false;
        open_atomic_.store(false, std::memory_order_relaxed);
        engine_.set_ui_open_hint(false);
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

    bool is_open_local = false;
    Tab  tab_local = Tab::Profiles;
    int  basic_tab_local = 0;
    int  sel_local = 0;
    int  cap_local = 0;
    if (open_fast) {
        std::lock_guard<std::mutex> lk(mtx_);
        is_open_local   = open_;
        tab_local       = tab_;
        basic_tab_local = basic_tab_;
        sel_local       = selected_row_;
        cap_local       = static_cast<int>(capture_target_);
    }

    UiTelemetrySnapshot snap = engine_.snapshot_for_ui();
    const AccentRgb& ac = accent_info(snap.accent_color);
    const float vw = d->viewport_width  > 100.0f ? d->viewport_width  : 1920.0f;
    const float vh = d->viewport_height > 100.0f ? d->viewport_height : 1080.0f;
    const float sc = clampf(vh / 1080.0f, 0.85f, 1.85f);

    // Carbon Black Theme Constants (mild transparency smoked glass + pure white text + custom accent)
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
    const float ftr_h   = 48.0f * sc;
    const int   max_vis = 12;

    const bool adv_local = snap.advanced_mode;
    RowList rows;
    if (adv_local) {
        build_rows(static_cast<int>(tab_local), snap, cap_local, rows);
    } else {
        build_basic_rows(basic_tab_local, snap, cap_local, rows);
    }
    int total_rows = rows.size();

    float body_h = 0.0f;
    int vis_rows = 0;
    if (adv_local && tab_local == Tab::LiveInfo) {
        body_h = 330.0f * sc;
    } else {
        vis_rows = std::min(total_rows, max_vis);
        body_h = (vis_rows * row_h) + 14.0f * sc;
    }
    const float panel_h = hdr_h + tab_h + body_h + ftr_h;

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
    draw_txt(d, vpx + 18.0f * sc, vpy + 1.5f * sc, "v2.5", 10.2f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.96f, VISE_TEXT_ALIGN_CENTER);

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

    const float body_y = tab_y + tab_h + 8.0f * sc;

    if (adv_local && tab_local == Tab::LiveInfo) {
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
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 6.0f * sc, "VIInversePower v2.5.0  -  Created by Bepsi", 11.6f * sc, VISE_TEXT_WEIGHT_SEMIBOLD, 1.0f, 1.0f, 1.0f, 0.98f);
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 22.5f * sc, "Independent GTA VI mod inspired by InversePower (Frame-Gen Safe).", 10.3f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);
        draw_txt(d, panel_x + 24.0f * sc, cred_y + 36.5f * sc, "Not affiliated with or endorsed by ikt or the original InversePower team.", 10.1f * sc, VISE_TEXT_WEIGHT_REGULAR, 0.78f, 0.82f, 0.88f, 0.92f);
    } else {
        int scroll = 0;
        if (total_rows > max_vis) {
            scroll = std::max(0, std::min(sel_local - max_vis / 2, total_rows - max_vis));
        }

        const char* active_desc = "";
        for (int vi = 0; vi < vis_rows; ++vi) {
            int idx = scroll + vi;
            if (idx >= total_rows) break;
            const RowDef& r = rows[idx];
            bool selected = (idx == sel_local);
            if (selected) active_desc = r.desc;

            float ry = body_y + vi * row_h;
            float rx = panel_x + 10.0f * sc;
            float rw = panel_w - 20.0f * sc;

            if (selected) {
                d->draw_rect(d->ctx, rx, ry, rw, row_h - 3.0f * sc, ac.r, ac.g, ac.b, 0.15f, 5.0f * sc);
                d->draw_rect(d->ctx, rx, ry + 3.0f * sc, 3.0f * sc, row_h - 9.0f * sc, ac.r, ac.g, ac.b, 0.98f, 1.5f * sc);
            } else if ((vi % 2) == 1) {
                d->draw_rect(d->ctx, rx, ry, rw, row_h - 3.0f * sc, 1.0f, 1.0f, 1.0f, 0.028f, 4.0f * sc);
            }

            draw_txt(d, rx + 12.0f * sc, ry + 6.5f * sc, r.label,
                selected ? 12.6f * sc : 12.2f * sc,
                selected ? VISE_TEXT_WEIGHT_SEMIBOLD : VISE_TEXT_WEIGHT_REGULAR,
                1.0f, 1.0f, 1.0f, selected ? 0.99f : 0.86f);

            if (r.kind == RowDef::Kind::Slider) {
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
                const bool on_settings_view = adv_local ? (tab_local == Tab::Settings) : (basic_tab_local == 1);
                if (on_settings_view && idx == 2) {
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
        }

        if (total_rows > max_vis) {
            float track_x = panel_x + panel_w - 6.0f * sc;
            float track_y = body_y + 2.0f * sc;
            float track_h = (vis_rows * row_h) - 6.0f * sc;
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
        std::snprintf(hint_line, sizeof(hint_line),
            "Q/E Tabs  |  Arrows Edit  |  F/Y Mode  |  R Reset  |  %s / Esc Close",
            format_hotkey(snap.menu_key).c_str());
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
