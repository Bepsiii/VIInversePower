#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace invpower {

enum class DriftProfile : uint8_t {
    Balanced = 0, // Smooth all-rounder with gentle progressive grip assist & yaw damping
    Street   = 1, // Classic pure InversePower feel (stock grip, subtle torque compensation)
    Drift    = 2, // Deep angle drift spec (lower friction, higher torque, strong kick)
    Heavy    = 3, // Heavy sedan / muscle spec (e.g. Intruder: punchy entry, extra stability)
    Tight    = 4, // Low-speed parking lot / technical gymkhana drifting
    Custom   = 5, // Uses raw INI / menu tuning directly without preset overrides
    Count    = 6
};

enum class AccentColor : uint8_t {
    Cyan    = 0, // Electric Cyan (default)
    Magenta = 1, // Vice Magenta
    Amber   = 2, // Sunset Amber
    White   = 3, // Ice White (OEM monochrome)
    Mint    = 4, // Emerald Mint
    Red     = 5, // Crimson Red
    Blue    = 6, // Cobalt Blue
    Violet  = 7, // Royal Violet
    Count   = 8
};

struct AccentRgb {
    float r, g, b;
    const char* name;
    const char* token;
};

enum ModMask : uint8_t {
    MOD_NONE  = 0,
    MOD_CTRL  = 1 << 0,
    MOD_SHIFT = 1 << 1,
    MOD_ALT   = 1 << 2,
};

struct HotkeyBinding {
    uint32_t vk   = 0;
    uint8_t  mods = MOD_NONE;

    bool valid() const noexcept { return vk != 0; }
};

enum PadBit : uint16_t {
    PAD_UP    = 0x0001u,
    PAD_DOWN  = 0x0002u,
    PAD_LEFT  = 0x0004u,
    PAD_RIGHT = 0x0008u,
    PAD_START = 0x0010u,
    PAD_BACK  = 0x0020u,
    PAD_L3    = 0x0040u,
    PAD_R3    = 0x0080u,
    PAD_LB    = 0x0100u,
    PAD_RB    = 0x0200u,
    PAD_A     = 0x1000u,
    PAD_B     = 0x2000u,
    PAD_X     = 0x4000u,
    PAD_Y     = 0x8000u,
};

struct PadBinding {
    uint16_t mask = static_cast<uint16_t>(PAD_RB | PAD_DOWN); // Default: RB + Down (R1 + D-Pad Down)

    bool enabled() const noexcept { return mask != 0; }
};

struct DriftTuning {
    float min_angle_deg            = 4.0f;
    float max_angle_deg            = 55.0f;
    float angle_exponent           = 0.85f;
    float spinout_cutoff_deg       = 78.0f;

    float min_forward_speed_kmh    = 5.0f;
    float speed_full_kmh           = 50.0f;
    float speed_zero_kmh           = 185.0f;
    float min_speed_factor         = 0.18f;

    float max_torque_mult          = 3.20f;
    float max_power_boost_pct      = 28.0f;
    float min_throttle             = 0.08f;
    float brake_cut_threshold      = 0.30f;

    float ramp_up_rate             = 15.0f;
    float ramp_down_rate           = 22.0f;

    float drift_friction_min       = 0.78f;
    float friction_start_angle_deg = 8.0f;
    float reduce_grip_angle_deg    = 0.0f;

    float kick_torque_bonus        = 0.85f;
    float kick_friction_dip        = 0.10f;
    float kick_duration_s          = 0.55f;

    float countersteer_bonus       = 0.25f;
    float yaw_damping_start_rps    = 1.35f;
    float yaw_damping_max_rps      = 2.80f;
    float yaw_damping_strength     = 0.75f;
    bool  invert_steer_sign        = false;

    bool  auto_scale_by_top_speed  = true;

    bool  require_all_wheels       = true;
    bool  disable_on_handbrake     = false;
    bool  affect_motorcycles       = false;
};

struct VehicleOverride {
    bool         has_profile = false;
    DriftProfile profile     = DriftProfile::Balanced;
    bool         has_tuning  = false;
    DriftTuning  tuning{};
};

struct Config {
    bool          enabled             = true;
    bool          advanced_mode       = false;
    bool          menu_pos_right      = false;
    int           last_tab            = 0;
    int           last_basic_tab      = 0;
    DriftProfile  active_profile      = DriftProfile::Balanced;
    AccentColor   accent_color        = AccentColor::Cyan;

    // Default bracket Ctrl hotkeys & controller bind (all live-rebindable in-menu!)
    HotkeyBinding menu_key            = { 0xDD, MOD_CTRL };             // Ctrl + ] (open / close menu)
    HotkeyBinding toggle_key          = { 0xDD, MOD_CTRL | MOD_SHIFT }; // Ctrl + Shift + ] (quick toggle ON/OFF)
    HotkeyBinding reload_key          = { 0xDD, MOD_CTRL | MOD_ALT };   // Ctrl + Alt + ] (hot-reload INI)
    PadBinding    pad_menu_bind       = { static_cast<uint16_t>(PAD_RB | PAD_DOWN) }; // RB + Down (R1 + D-Pad Down)

    bool          lock_controls       = true;
    bool          mini_hud            = false;
    bool          show_hints          = true;
    bool          debug_log_telemetry = false;

    DriftTuning   custom_tuning{};

    std::unordered_map<uint64_t, VehicleOverride> vehicle_overrides;
};

const AccentRgb& accent_info(AccentColor c) noexcept;
AccentColor      parse_accent_color(const std::string& s, AccentColor fallback) noexcept;

const char*   profile_name(DriftProfile p) noexcept;
const char*   profile_summary(DriftProfile p) noexcept;
DriftProfile  parse_profile_name(const std::string& s, DriftProfile fallback) noexcept;
DriftTuning   preset_tuning(DriftProfile p, const DriftTuning& custom_base) noexcept;
void          clamp_tuning_bounds(DriftTuning& t) noexcept;

HotkeyBinding parse_hotkey_string(const std::string& s, HotkeyBinding fallback) noexcept;
std::string   format_hotkey(HotkeyBinding b);
PadBinding    parse_pad_binding(const std::string& s, PadBinding fallback) noexcept;
std::string   format_pad_binding(PadBinding b);
PadBinding    cycle_pad_preset(PadBinding cur, int dir) noexcept;

bool load_config_ini(const std::string& path, Config& out_cfg);
bool write_config_ini(const std::string& path, const Config& cfg);

} // namespace invpower
