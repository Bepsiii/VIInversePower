#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace invpower {

namespace {

constexpr AccentRgb kAccents[] = {
    { 0.14f, 0.84f, 0.94f, "Electric Cyan", "cyan"    },
    { 0.96f, 0.25f, 0.56f, "Vice Magenta",  "magenta" },
    { 0.96f, 0.62f, 0.08f, "Sunset Amber",  "amber"   },
    { 0.92f, 0.94f, 0.98f, "Ice White",     "white"   },
    { 0.10f, 0.80f, 0.55f, "Emerald Mint",  "mint"    },
    { 0.94f, 0.26f, 0.26f, "Crimson Red",   "red"     },
    { 0.24f, 0.54f, 0.98f, "Cobalt Blue",   "blue"    },
    { 0.66f, 0.36f, 0.98f, "Royal Violet",  "violet"  },
};

static std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

static std::string to_lower(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

static std::string strip_inline_comment(const std::string& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '#' || s[i] == ';') {
            return trim(s.substr(0, i));
        }
    }
    return trim(s);
}

static bool parse_bool(const std::string& v, bool fallback) {
    std::string lo = to_lower(v);
    if (lo == "1" || lo == "true" || lo == "on" || lo == "yes")  return true;
    if (lo == "0" || lo == "false" || lo == "off" || lo == "no") return false;
    return fallback;
}

static float clampf(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool apply_tuning_kv(DriftTuning& t, const std::string& k, const std::string& v) {
    if      (k == "min_angle_deg")            t.min_angle_deg            = std::strtof(v.c_str(), nullptr);
    else if (k == "max_angle_deg")            t.max_angle_deg            = std::strtof(v.c_str(), nullptr);
    else if (k == "angle_exponent")           t.angle_exponent           = std::strtof(v.c_str(), nullptr);
    else if (k == "spinout_cutoff_deg")       t.spinout_cutoff_deg       = std::strtof(v.c_str(), nullptr);
    else if (k == "min_forward_speed_kmh")    t.min_forward_speed_kmh    = std::strtof(v.c_str(), nullptr);
    else if (k == "speed_full_kmh")           t.speed_full_kmh           = std::strtof(v.c_str(), nullptr);
    else if (k == "speed_zero_kmh")           t.speed_zero_kmh           = std::strtof(v.c_str(), nullptr);
    else if (k == "min_speed_factor")         t.min_speed_factor         = std::strtof(v.c_str(), nullptr);
    else if (k == "max_torque_mult")          t.max_torque_mult          = std::strtof(v.c_str(), nullptr);
    else if (k == "max_power_boost_pct")      t.max_power_boost_pct      = std::strtof(v.c_str(), nullptr);
    else if (k == "min_throttle")             t.min_throttle             = std::strtof(v.c_str(), nullptr);
    else if (k == "brake_cut_threshold")      t.brake_cut_threshold      = std::strtof(v.c_str(), nullptr);
    else if (k == "ramp_up_rate")             t.ramp_up_rate             = std::strtof(v.c_str(), nullptr);
    else if (k == "ramp_down_rate")           t.ramp_down_rate           = std::strtof(v.c_str(), nullptr);
    else if (k == "drift_friction_min")       t.drift_friction_min       = std::strtof(v.c_str(), nullptr);
    else if (k == "friction_start_angle_deg") t.friction_start_angle_deg = std::strtof(v.c_str(), nullptr);
    else if (k == "reduce_grip_angle_deg")    t.reduce_grip_angle_deg    = std::strtof(v.c_str(), nullptr);
    else if (k == "kick_torque_bonus")        t.kick_torque_bonus        = std::strtof(v.c_str(), nullptr);
    else if (k == "kick_friction_dip")        t.kick_friction_dip        = std::strtof(v.c_str(), nullptr);
    else if (k == "kick_duration_s")          t.kick_duration_s          = std::strtof(v.c_str(), nullptr);
    else if (k == "countersteer_bonus")       t.countersteer_bonus       = std::strtof(v.c_str(), nullptr);
    else if (k == "yaw_damping_start_rps")    t.yaw_damping_start_rps    = std::strtof(v.c_str(), nullptr);
    else if (k == "yaw_damping_max_rps")      t.yaw_damping_max_rps      = std::strtof(v.c_str(), nullptr);
    else if (k == "yaw_damping_strength")     t.yaw_damping_strength     = std::strtof(v.c_str(), nullptr);
    else if (k == "invert_steer_sign")        t.invert_steer_sign        = parse_bool(v, t.invert_steer_sign);
    else if (k == "auto_scale_by_top_speed")  t.auto_scale_by_top_speed  = parse_bool(v, t.auto_scale_by_top_speed);
    else if (k == "require_all_wheels")       t.require_all_wheels       = parse_bool(v, t.require_all_wheels);
    else if (k == "disable_on_handbrake")     t.disable_on_handbrake     = parse_bool(v, t.disable_on_handbrake);
    else if (k == "affect_motorcycles")       t.affect_motorcycles       = parse_bool(v, t.affect_motorcycles);
    else return false;
    return true;
}

static uint32_t parse_single_vk_token(const std::string& raw) {
    std::string t = to_lower(trim(raw));
    if (t.empty()) return 0;

    if (t.size() >= 2 && t[0] == 'f' && std::isdigit(static_cast<unsigned char>(t[1]))) {
        unsigned long n = std::strtoul(t.c_str() + 1, nullptr, 10);
        if (n >= 1 && n <= 24) return static_cast<uint32_t>(0x6F + n);
    }

    if (t == "insert" || t == "ins")      return 0x2D;
    if (t == "delete" || t == "del")      return 0x2E;
    if (t == "home")                      return 0x24;
    if (t == "end")                       return 0x23;
    if (t == "pageup" || t == "pgup")     return 0x21;
    if (t == "pagedown" || t == "pgdn")   return 0x22;
    if (t == "pause")                     return 0x13;
    if (t == "scrolllock")                return 0x91;
    if (t == "space")                     return 0x20;
    if (t == "tab")                       return 0x09;
    if (t == "num0" || t == "numpad0")    return 0x60;
    if (t == "num1" || t == "numpad1")    return 0x61;
    if (t == "num2" || t == "numpad2")    return 0x62;
    if (t == "num3" || t == "numpad3")    return 0x63;
    if (t == "num4" || t == "numpad4")    return 0x64;
    if (t == "num5" || t == "numpad5")    return 0x65;
    if (t == "num6" || t == "numpad6")    return 0x66;
    if (t == "num7" || t == "numpad7")    return 0x67;
    if (t == "num8" || t == "numpad8")    return 0x68;
    if (t == "num9" || t == "numpad9")    return 0x69;
    if (t == "[" || t == "lbracket" || t == "oem4") return 0xDB;
    if (t == "]" || t == "rbracket" || t == "oem6") return 0xDD;
    if (t == "-" || t == "minus")         return 0xBD;
    if (t == "=" || t == "equals")        return 0xBB;
    if (t == "`" || t == "grave" || t == "tilde") return 0xC0;
    if (t == "\\" || t == "backslash")    return 0xDC;
    if (t == ";" || t == "semicolon")     return 0xBA;
    if (t == "'" || t == "quote")         return 0xDE;
    if (t == "," || t == "comma")         return 0xBC;
    if (t == "." || t == "period")        return 0xBE;
    if (t == "/" || t == "slash")         return 0xBF;

    if (t.size() == 1 && std::isalnum(static_cast<unsigned char>(t[0]))) {
        return static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(t[0])));
    }

    char* endp = nullptr;
    unsigned long num = std::strtoul(t.c_str(), &endp, 0);
    if (endp && *endp == '\0' && num >= 0x08 && num <= 0xFE) {
        return static_cast<uint32_t>(num);
    }
    return 0;
}

static std::string format_vk_name(uint32_t vk) {
    if (vk >= 0x70 && vk <= 0x87) {
        return "F" + std::to_string(vk - 0x6F);
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= 0x60 && vk <= 0x69) {
        return "Num" + std::to_string(vk - 0x60);
    }
    switch (vk) {
        case 0x2D: return "Insert";
        case 0x2E: return "Delete";
        case 0x24: return "Home";
        case 0x23: return "End";
        case 0x21: return "PageUp";
        case 0x22: return "PageDown";
        case 0x13: return "Pause";
        case 0x91: return "ScrollLock";
        case 0xC0: return "`";
        case 0xBD: return "-";
        case 0xBB: return "=";
        case 0xDB: return "[";
        case 0xDD: return "]";
        case 0xDC: return "\\";
        case 0xBA: return ";";
        case 0xDE: return "'";
        case 0xBC: return ",";
        case 0xBE: return ".";
        case 0xBF: return "/";
        default: {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%02X", vk);
            return buf;
        }
    }
}

static const char* profile_ini_token(DriftProfile p) noexcept {
    switch (p) {
        case DriftProfile::Balanced: return "balanced";
        case DriftProfile::Street:   return "street";
        case DriftProfile::Drift:    return "drift";
        case DriftProfile::Heavy:    return "heavy";
        case DriftProfile::Tight:    return "tight";
        case DriftProfile::Custom:   return "custom";
        default:                     return "balanced";
    }
}

} // namespace

const AccentRgb& accent_info(AccentColor c) noexcept {
    uint8_t idx = static_cast<uint8_t>(c);
    if (idx >= static_cast<uint8_t>(AccentColor::Count)) idx = 0;
    return kAccents[idx];
}

AccentColor parse_accent_color(const std::string& s, AccentColor fallback) noexcept {
    std::string lo = to_lower(trim(s));
    for (uint8_t i = 0; i < static_cast<uint8_t>(AccentColor::Count); ++i) {
        if (lo == kAccents[i].token || lo == to_lower(kAccents[i].name) || lo == std::to_string(i)) {
            return static_cast<AccentColor>(i);
        }
    }
    return fallback;
}

void clamp_tuning_bounds(DriftTuning& t) noexcept {
    t.min_angle_deg            = clampf(t.min_angle_deg, 0.5f, 45.0f);
    t.max_angle_deg            = clampf(t.max_angle_deg, 10.0f, 85.0f);
    t.angle_exponent           = clampf(t.angle_exponent, 0.35f, 4.0f);
    t.spinout_cutoff_deg       = clampf(t.spinout_cutoff_deg, 45.0f, 90.0f);
    t.min_forward_speed_kmh    = clampf(t.min_forward_speed_kmh, 1.0f, 40.0f);
    t.speed_full_kmh           = clampf(t.speed_full_kmh, 10.0f, 200.0f);
    t.speed_zero_kmh           = clampf(t.speed_zero_kmh, 30.0f, 400.0f);
    t.min_speed_factor         = clampf(t.min_speed_factor, 0.0f, 1.0f);
    t.max_torque_mult          = clampf(t.max_torque_mult, 1.0f, 10.0f);
    t.max_power_boost_pct      = clampf(t.max_power_boost_pct, 0.0f, 150.0f);
    t.min_throttle             = clampf(t.min_throttle, 0.0f, 0.95f);
    t.brake_cut_threshold      = clampf(t.brake_cut_threshold, 0.05f, 1.0f);
    t.ramp_up_rate             = clampf(t.ramp_up_rate, 1.0f, 60.0f);
    t.ramp_down_rate           = clampf(t.ramp_down_rate, 1.0f, 60.0f);
    t.drift_friction_min       = clampf(t.drift_friction_min, 0.25f, 1.0f);
    t.friction_start_angle_deg = clampf(t.friction_start_angle_deg, 2.0f, 50.0f);
    t.reduce_grip_angle_deg    = clampf(t.reduce_grip_angle_deg, 0.0f, 75.0f);
    t.kick_torque_bonus        = clampf(t.kick_torque_bonus, 0.0f, 4.0f);
    t.kick_friction_dip        = clampf(t.kick_friction_dip, 0.0f, 0.45f);
    t.kick_duration_s          = clampf(t.kick_duration_s, 0.0f, 2.0f);
    t.countersteer_bonus       = clampf(t.countersteer_bonus, 0.0f, 1.5f);
    t.yaw_damping_start_rps    = clampf(t.yaw_damping_start_rps, 0.2f, 8.0f);
    t.yaw_damping_max_rps      = clampf(t.yaw_damping_max_rps, 0.5f, 12.0f);
    t.yaw_damping_strength     = clampf(t.yaw_damping_strength, 0.0f, 1.0f);

    if (t.max_angle_deg < t.min_angle_deg + 5.0f) {
        t.max_angle_deg = t.min_angle_deg + 5.0f;
    }
    if (t.spinout_cutoff_deg < t.max_angle_deg + 2.0f) {
        t.spinout_cutoff_deg = std::min(90.0f, t.max_angle_deg + 10.0f);
    }
    if (t.speed_zero_kmh < t.speed_full_kmh + 10.0f) {
        t.speed_zero_kmh = t.speed_full_kmh + 10.0f;
    }
    if (t.yaw_damping_max_rps < t.yaw_damping_start_rps + 0.3f) {
        t.yaw_damping_max_rps = t.yaw_damping_start_rps + 0.5f;
    }
}

const char* profile_name(DriftProfile p) noexcept {
    switch (p) {
        case DriftProfile::Balanced: return "Balanced";
        case DriftProfile::Street:   return "Street";
        case DriftProfile::Drift:    return "Drift";
        case DriftProfile::Heavy:    return "Heavy Sedan";
        case DriftProfile::Tight:    return "Tight / Lot";
        case DriftProfile::Custom:   return "Custom";
        default:                     return "Balanced";
    }
}

const char* profile_summary(DriftProfile p) noexcept {
    switch (p) {
        case DriftProfile::Balanced: return "3.20x trq | 0.78 grip | balanced";
        case DriftProfile::Street:   return "2.35x trq | stock grip | classic";
        case DriftProfile::Drift:    return "3.85x trq | 0.66 grip | deep angle";
        case DriftProfile::Heavy:    return "4.10x trq | 0.70 grip | sedan spec";
        case DriftProfile::Tight:    return "3.75x trq | 0.68 grip | tight lot";
        case DriftProfile::Custom:   return "Custom slider / INI values";
        default:                     return "";
    }
}

DriftProfile parse_profile_name(const std::string& s, DriftProfile fallback) noexcept {
    std::string lo = to_lower(trim(s));
    if (lo == "balanced" || lo == "default" || lo == "0")               return DriftProfile::Balanced;
    if (lo == "street" || lo == "grip" || lo == "classic" || lo == "1") return DriftProfile::Street;
    if (lo == "drift" || lo == "angle" || lo == "2")                    return DriftProfile::Drift;
    if (lo == "heavy" || lo == "sedan" || lo == "heavy_sedan" || lo == "heavy sedan" || lo == "muscle" || lo == "3")
                                                                        return DriftProfile::Heavy;
    if (lo == "tight" || lo == "lot" || lo == "gymkhana" || lo == "tight / lot" || lo == "4")
                                                                        return DriftProfile::Tight;
    if (lo == "custom" || lo == "ini" || lo == "5")                     return DriftProfile::Custom;
    return fallback;
}

DriftTuning preset_tuning(DriftProfile p, const DriftTuning& custom_base) noexcept {
    if (p == DriftProfile::Custom) {
        DriftTuning t = custom_base;
        clamp_tuning_bounds(t);
        return t;
    }

    DriftTuning t = custom_base;

    switch (p) {
        case DriftProfile::Balanced:
            t.min_angle_deg            = 4.0f;
            t.max_angle_deg            = 55.0f;
            t.angle_exponent           = 0.85f;
            t.spinout_cutoff_deg       = 78.0f;
            t.min_forward_speed_kmh    = 5.0f;
            t.speed_full_kmh           = 50.0f;
            t.speed_zero_kmh           = 185.0f;
            t.min_speed_factor         = 0.18f;
            t.max_torque_mult          = 3.20f;
            t.max_power_boost_pct      = 28.0f;
            t.min_throttle             = 0.08f;
            t.brake_cut_threshold      = 0.30f;
            t.ramp_up_rate             = 15.0f;
            t.ramp_down_rate           = 22.0f;
            t.drift_friction_min       = 0.78f;
            t.friction_start_angle_deg = 8.0f;
            t.reduce_grip_angle_deg    = 0.0f;
            t.kick_torque_bonus        = 0.85f;
            t.kick_friction_dip        = 0.10f;
            t.kick_duration_s          = 0.55f;
            t.countersteer_bonus       = 0.25f;
            t.yaw_damping_start_rps    = 1.35f;
            t.yaw_damping_max_rps      = 2.80f;
            t.yaw_damping_strength     = 0.75f;
            break;

        case DriftProfile::Street:
            t.min_angle_deg            = 5.0f;
            t.max_angle_deg            = 50.0f;
            t.angle_exponent           = 1.05f;
            t.spinout_cutoff_deg       = 78.0f;
            t.min_forward_speed_kmh    = 6.0f;
            t.speed_full_kmh           = 45.0f;
            t.speed_zero_kmh           = 170.0f;
            t.min_speed_factor         = 0.15f;
            t.max_torque_mult          = 2.35f;
            t.max_power_boost_pct      = 15.0f;
            t.min_throttle             = 0.10f;
            t.brake_cut_threshold      = 0.25f;
            t.ramp_up_rate             = 13.0f;
            t.ramp_down_rate           = 18.0f;
            t.drift_friction_min       = 1.00f;
            t.friction_start_angle_deg = 12.0f;
            t.reduce_grip_angle_deg    = 0.0f;
            t.kick_torque_bonus        = 0.45f;
            t.kick_friction_dip        = 0.0f;
            t.kick_duration_s          = 0.35f;
            t.countersteer_bonus       = 0.15f;
            t.yaw_damping_start_rps    = 1.50f;
            t.yaw_damping_max_rps      = 3.00f;
            t.yaw_damping_strength     = 0.55f;
            break;

        case DriftProfile::Drift:
            t.min_angle_deg            = 3.5f;
            t.max_angle_deg            = 66.0f;
            t.angle_exponent           = 0.75f;
            t.spinout_cutoff_deg       = 84.0f;
            t.min_forward_speed_kmh    = 4.0f;
            t.speed_full_kmh           = 55.0f;
            t.speed_zero_kmh           = 205.0f;
            t.min_speed_factor         = 0.22f;
            t.max_torque_mult          = 3.85f;
            t.max_power_boost_pct      = 38.0f;
            t.min_throttle             = 0.06f;
            t.brake_cut_threshold      = 0.35f;
            t.ramp_up_rate             = 18.0f;
            t.ramp_down_rate           = 24.0f;
            t.drift_friction_min       = 0.66f;
            t.friction_start_angle_deg = 6.0f;
            t.reduce_grip_angle_deg    = 0.0f;
            t.kick_torque_bonus        = 1.25f;
            t.kick_friction_dip        = 0.14f;
            t.kick_duration_s          = 0.65f;
            t.countersteer_bonus       = 0.35f;
            t.yaw_damping_start_rps    = 1.45f;
            t.yaw_damping_max_rps      = 2.90f;
            t.yaw_damping_strength     = 0.80f;
            break;

        case DriftProfile::Heavy:
            t.min_angle_deg            = 3.5f;
            t.max_angle_deg            = 58.0f;
            t.angle_exponent           = 0.78f;
            t.spinout_cutoff_deg       = 80.0f;
            t.min_forward_speed_kmh    = 4.0f;
            t.speed_full_kmh           = 45.0f;
            t.speed_zero_kmh           = 175.0f;
            t.min_speed_factor         = 0.20f;
            t.max_torque_mult          = 4.10f;
            t.max_power_boost_pct      = 35.0f;
            t.min_throttle             = 0.06f;
            t.brake_cut_threshold      = 0.30f;
            t.ramp_up_rate             = 17.0f;
            t.ramp_down_rate           = 24.0f;
            t.drift_friction_min       = 0.70f;
            t.friction_start_angle_deg = 6.5f;
            t.reduce_grip_angle_deg    = 0.0f;
            t.kick_torque_bonus        = 1.35f;
            t.kick_friction_dip        = 0.14f;
            t.kick_duration_s          = 0.65f;
            t.countersteer_bonus       = 0.35f;
            t.yaw_damping_start_rps    = 1.20f;
            t.yaw_damping_max_rps      = 2.50f;
            t.yaw_damping_strength     = 0.85f;
            break;

        case DriftProfile::Tight:
            t.min_angle_deg            = 3.0f;
            t.max_angle_deg            = 60.0f;
            t.angle_exponent           = 0.72f;
            t.spinout_cutoff_deg       = 82.0f;
            t.min_forward_speed_kmh    = 3.0f;
            t.speed_full_kmh           = 35.0f;
            t.speed_zero_kmh           = 135.0f;
            t.min_speed_factor         = 0.15f;
            t.max_torque_mult          = 3.75f;
            t.max_power_boost_pct      = 26.0f;
            t.min_throttle             = 0.05f;
            t.brake_cut_threshold      = 0.35f;
            t.ramp_up_rate             = 20.0f;
            t.ramp_down_rate           = 26.0f;
            t.drift_friction_min       = 0.68f;
            t.friction_start_angle_deg = 5.0f;
            t.reduce_grip_angle_deg    = 0.0f;
            t.kick_torque_bonus        = 1.40f;
            t.kick_friction_dip        = 0.16f;
            t.kick_duration_s          = 0.65f;
            t.countersteer_bonus       = 0.35f;
            t.yaw_damping_start_rps    = 1.30f;
            t.yaw_damping_max_rps      = 2.65f;
            t.yaw_damping_strength     = 0.82f;
            break;

        default:
            break;
    }

    clamp_tuning_bounds(t);
    return t;
}

HotkeyBinding parse_hotkey_string(const std::string& s, HotkeyBinding fallback) noexcept {
    std::string cleaned = trim(s);
    if (cleaned.empty()) return fallback;
    std::string lo = to_lower(cleaned);
    if (lo == "none" || lo == "off" || lo == "0" || lo == "0x00") {
        return { 0, MOD_NONE };
    }

    HotkeyBinding out{};
    size_t pos = 0;
    while (pos <= cleaned.size()) {
        size_t plus = cleaned.find('+', pos);
        std::string tok = trim(plus == std::string::npos ? cleaned.substr(pos) : cleaned.substr(pos, plus - pos));
        std::string tlo = to_lower(tok);

        if (tlo == "ctrl" || tlo == "control") {
            out.mods |= MOD_CTRL;
        } else if (tlo == "shift") {
            out.mods |= MOD_SHIFT;
        } else if (tlo == "alt") {
            out.mods |= MOD_ALT;
        } else if (!tok.empty()) {
            uint32_t vk = parse_single_vk_token(tok);
            if (vk != 0) out.vk = vk;
        }

        if (plus == std::string::npos) break;
        pos = plus + 1;
    }

    return out.vk != 0 ? out : fallback;
}

std::string format_hotkey(HotkeyBinding b) {
    if (!b.valid()) return "None";
    std::string s;
    if (b.mods & MOD_CTRL)  s += "Ctrl+";
    if (b.mods & MOD_SHIFT) s += "Shift+";
    if (b.mods & MOD_ALT)   s += "Alt+";
    s += format_vk_name(b.vk);
    return s;
}

std::string format_pad_binding(PadBinding b) {
    if (b.mask == 0) return "Disabled";
    struct Entry { uint16_t bit; const char* name; };
    static constexpr Entry kOrder[] = {
        { PAD_LB,    "LB"    },
        { PAD_RB,    "RB"    },
        { PAD_BACK,  "Back"  },
        { PAD_START, "Start" },
        { PAD_L3,    "L3"    },
        { PAD_R3,    "R3"    },
        { PAD_UP,    "Up"    },
        { PAD_DOWN,  "Down"  },
        { PAD_LEFT,  "Left"  },
        { PAD_RIGHT, "Right" },
        { PAD_A,     "A"     },
        { PAD_B,     "B"     },
        { PAD_X,     "X"     },
        { PAD_Y,     "Y"     },
    };
    std::string out;
    for (const auto& e : kOrder) {
        if (b.mask & e.bit) {
            if (!out.empty()) out += "+";
            out += e.name;
        }
    }
    return out.empty() ? "Disabled" : out;
}

PadBinding parse_pad_binding(const std::string& raw, PadBinding fallback) noexcept {
    std::string cleaned = to_lower(trim(raw));
    if (cleaned.empty()) return fallback;
    if (cleaned == "none" || cleaned == "off" || cleaned == "disabled" || cleaned == "0") {
        return PadBinding{ 0 };
    }

    uint16_t mask = 0;
    size_t pos = 0;
    while (pos <= cleaned.size()) {
        size_t plus = cleaned.find('+', pos);
        std::string tok = trim(plus == std::string::npos ? cleaned.substr(pos) : cleaned.substr(pos, plus - pos));
        if      (tok == "lb" || tok == "l1")                                    mask |= PAD_LB;
        else if (tok == "rb" || tok == "r1")                                    mask |= PAD_RB;
        else if (tok == "back" || tok == "view" || tok == "select" || tok == "share" || tok == "create") mask |= PAD_BACK;
        else if (tok == "start" || tok == "menu" || tok == "options")           mask |= PAD_START;
        else if (tok == "l3" || tok == "ls")                                    mask |= PAD_L3;
        else if (tok == "r3" || tok == "rs")                                    mask |= PAD_R3;
        else if (tok == "up" || tok == "dpadup" || tok == "dpad_up")            mask |= PAD_UP;
        else if (tok == "down" || tok == "dpaddown" || tok == "dpad_down")      mask |= PAD_DOWN;
        else if (tok == "left" || tok == "dpadleft" || tok == "dpad_left")      mask |= PAD_LEFT;
        else if (tok == "right" || tok == "dpadright" || tok == "dpad_right")   mask |= PAD_RIGHT;
        else if (tok == "a" || tok == "cross")                                  mask |= PAD_A;
        else if (tok == "b" || tok == "circle")                                 mask |= PAD_B;
        else if (tok == "x" || tok == "square")                                 mask |= PAD_X;
        else if (tok == "y" || tok == "triangle")                               mask |= PAD_Y;
        else if (!tok.empty()) {
            char* endp = nullptr;
            unsigned long num = std::strtoul(tok.c_str(), &endp, 0);
            if (endp && *endp == '\0' && num > 0 && num <= 0xFFFFul) {
                mask |= static_cast<uint16_t>(num & 0xF3FFu);
            }
        }
        if (plus == std::string::npos) break;
        pos = plus + 1;
    }
    return mask != 0 ? PadBinding{ mask } : fallback;
}

PadBinding cycle_pad_preset(PadBinding cur, int dir) noexcept {
    static constexpr uint16_t kPresets[] = {
        static_cast<uint16_t>(PAD_RB | PAD_DOWN),   // RB+Down (default)
        static_cast<uint16_t>(PAD_RB | PAD_UP),     // RB+Up
        static_cast<uint16_t>(PAD_RB | PAD_LEFT),   // RB+Left
        static_cast<uint16_t>(PAD_RB | PAD_RIGHT),  // RB+Right
        static_cast<uint16_t>(PAD_LB | PAD_DOWN),   // LB+Down
        static_cast<uint16_t>(PAD_LB | PAD_UP),     // LB+Up
        static_cast<uint16_t>(PAD_LB | PAD_LEFT),   // LB+Left
        static_cast<uint16_t>(PAD_LB | PAD_RIGHT),  // LB+Right
        static_cast<uint16_t>(PAD_LB | PAD_RB),     // LB+RB
        static_cast<uint16_t>(PAD_L3 | PAD_R3),     // L3+R3
        static_cast<uint16_t>(PAD_BACK | PAD_DOWN), // Back+Down
        0u                                          // Disabled
    };
    constexpr int n = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (kPresets[i] == cur.mask) { idx = i; break; }
    }
    if (idx < 0) idx = (dir >= 0) ? 0 : (n - 1);
    else idx = (idx + (dir >= 0 ? 1 : -1) + n) % n;
    return PadBinding{ kPresets[idx] };
}

bool write_config_ini(const std::string& path, const Config& c) {
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) return false;

    const DriftTuning& t = c.custom_tuning;

    out << "# VIInversePower v2.5.0 by Bepsi (GTA VI / VISE)\n";
    out << "# Independent GTA VI mod inspired by InversePower.\n";
    out << "# Not affiliated with or endorsed by ikt or the original InversePower team.\n";
    out << "#\n";
    out << "# Default hotkeys (all rebindable live inside the SETTINGS tab!):\n";
    out << "#   Ctrl + ] (or RB/R1 + D-Pad Down)  : Open / Close VIInversePower Menu\n";
    out << "#   Ctrl + Shift + ]                  : Quick Toggle ON / OFF\n";
    out << "#   Ctrl + Alt + ]                    : Hot-reload this INI live in-game\n\n";

    out << "[general]\n";
    out << "enabled = " << (c.enabled ? "true" : "false") << "\n";
    out << "# Menu mode: basic (Quick Drift) or advanced (all physics & telemetry tabs)\n";
    out << "ui_mode = " << (c.advanced_mode ? "advanced" : "basic") << "\n";
    out << "# Menu screen position: left (Top-Left) or right (Top-Right)\n";
    out << "menu_position = " << (c.menu_pos_right ? "right" : "left") << "\n";
    out << "# Last opened tab index (auto-saved across game restarts)\n";
    out << "last_tab = " << c.last_tab << "\n";
    out << "last_basic_tab = " << c.last_basic_tab << "\n";
    out << "# Built-in drift profile: balanced | street | drift | heavy | tight | custom\n";
    out << "profile = " << profile_ini_token(c.active_profile) << "\n";
    out << "# UI accent colour: cyan | magenta | amber | white | mint | red | blue | violet\n";
    out << "accent_color = " << accent_info(c.accent_color).token << "\n";
    out << "menu_key = " << format_hotkey(c.menu_key) << "\n";
    out << "toggle_key = " << format_hotkey(c.toggle_key) << "\n";
    out << "reload_key = " << format_hotkey(c.reload_key) << "\n";
    out << "pad_menu_bind = " << format_pad_binding(c.pad_menu_bind) << "\n";
    out << "lock_controls = " << (c.lock_controls ? "true" : "false") << "\n";
    out << "mini_hud = " << (c.mini_hud ? "true" : "false") << "\n";
    out << "show_hints = " << (c.show_hints ? "true" : "false") << "\n";
    out << "debug_log_telemetry = " << (c.debug_log_telemetry ? "true" : "false") << "\n\n";

    out << "[drift_curve]\n";
    out << "min_angle_deg = " << t.min_angle_deg << "\n";
    out << "max_angle_deg = " << t.max_angle_deg << "\n";
    out << "angle_exponent = " << t.angle_exponent << "\n";
    out << "spinout_cutoff_deg = " << t.spinout_cutoff_deg << "\n\n";

    out << "[speed_feedback]\n";
    out << "min_forward_speed_kmh = " << t.min_forward_speed_kmh << "\n";
    out << "speed_full_kmh = " << t.speed_full_kmh << "\n";
    out << "speed_zero_kmh = " << t.speed_zero_kmh << "\n";
    out << "min_speed_factor = " << t.min_speed_factor << "\n";
    out << "auto_scale_by_top_speed = " << (t.auto_scale_by_top_speed ? "true" : "false") << "\n\n";

    out << "[power]\n";
    out << "max_torque_mult = " << t.max_torque_mult << "\n";
    out << "max_power_boost_pct = " << t.max_power_boost_pct << "\n";
    out << "min_throttle = " << t.min_throttle << "\n";
    out << "brake_cut_threshold = " << t.brake_cut_threshold << "\n";
    out << "ramp_up_rate = " << t.ramp_up_rate << "\n";
    out << "ramp_down_rate = " << t.ramp_down_rate << "\n\n";

    out << "[grip]\n";
    out << "drift_friction_min = " << t.drift_friction_min << "\n";
    out << "friction_start_angle_deg = " << t.friction_start_angle_deg << "\n";
    out << "reduce_grip_angle_deg = " << t.reduce_grip_angle_deg << "\n\n";

    out << "[assist]\n";
    out << "kick_torque_bonus = " << t.kick_torque_bonus << "\n";
    out << "kick_friction_dip = " << t.kick_friction_dip << "\n";
    out << "kick_duration_s = " << t.kick_duration_s << "\n";
    out << "countersteer_bonus = " << t.countersteer_bonus << "\n";
    out << "yaw_damping_start_rps = " << t.yaw_damping_start_rps << "\n";
    out << "yaw_damping_max_rps = " << t.yaw_damping_max_rps << "\n";
    out << "yaw_damping_strength = " << t.yaw_damping_strength << "\n";
    out << "invert_steer_sign = " << (t.invert_steer_sign ? "true" : "false") << "\n\n";

    out << "[filters]\n";
    out << "require_all_wheels = " << (t.require_all_wheels ? "true" : "false") << "\n";
    out << "disable_on_handbrake = " << (t.disable_on_handbrake ? "true" : "false") << "\n";
    out << "affect_motorcycles = " << (t.affect_motorcycles ? "true" : "false") << "\n";

    if (!c.vehicle_overrides.empty()) {
        std::vector<uint64_t> keys;
        keys.reserve(c.vehicle_overrides.size());
        for (const auto& kv : c.vehicle_overrides) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end());

        for (uint64_t h : keys) {
            const auto& ov = c.vehicle_overrides.at(h);
            char hdr[48];
            std::snprintf(hdr, sizeof(hdr), "\n[vehicle:0x%08llX]\n",
                static_cast<unsigned long long>(h & 0xFFFFFFFFull));
            out << hdr;
            if (ov.has_profile) {
                out << "profile = " << profile_ini_token(ov.profile) << "\n";
            }
            if (ov.has_tuning) {
                const DriftTuning& vt = ov.tuning;
                out << "min_angle_deg = " << vt.min_angle_deg << "\n";
                out << "max_angle_deg = " << vt.max_angle_deg << "\n";
                out << "angle_exponent = " << vt.angle_exponent << "\n";
                out << "spinout_cutoff_deg = " << vt.spinout_cutoff_deg << "\n";
                out << "speed_full_kmh = " << vt.speed_full_kmh << "\n";
                out << "speed_zero_kmh = " << vt.speed_zero_kmh << "\n";
                out << "min_speed_factor = " << vt.min_speed_factor << "\n";
                out << "max_torque_mult = " << vt.max_torque_mult << "\n";
                out << "max_power_boost_pct = " << vt.max_power_boost_pct << "\n";
                out << "drift_friction_min = " << vt.drift_friction_min << "\n";
                out << "friction_start_angle_deg = " << vt.friction_start_angle_deg << "\n";
                out << "reduce_grip_angle_deg = " << vt.reduce_grip_angle_deg << "\n";
                out << "kick_torque_bonus = " << vt.kick_torque_bonus << "\n";
                out << "kick_friction_dip = " << vt.kick_friction_dip << "\n";
                out << "kick_duration_s = " << vt.kick_duration_s << "\n";
                out << "countersteer_bonus = " << vt.countersteer_bonus << "\n";
                out << "yaw_damping_start_rps = " << vt.yaw_damping_start_rps << "\n";
                out << "yaw_damping_max_rps = " << vt.yaw_damping_max_rps << "\n";
                out << "yaw_damping_strength = " << vt.yaw_damping_strength << "\n";
                out << "auto_scale_by_top_speed = " << (vt.auto_scale_by_top_speed ? "true" : "false") << "\n";
            }
        }
    }

    out.flush();
    return true;
}

bool load_config_ini(const std::string& path, Config& out_cfg) {
    Config cfg{};
    std::ifstream in(path);
    if (!in.is_open()) {
        write_config_ini(path, cfg);
        out_cfg = cfg;
        return false;
    }

    std::string section = "general";
    bool in_vehicle_section = false;
    uint64_t cur_veh_hash = 0;

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        if (line.front() == '[' && line.back() == ']') {
            section = to_lower(trim(line.substr(1, line.size() - 2)));
            in_vehicle_section = false;
            cur_veh_hash = 0;

            if (section.rfind("vehicle:", 0) == 0) {
                std::string hex = trim(section.substr(8));
                char* endp = nullptr;
                unsigned long long h = std::strtoull(hex.c_str(), &endp, 0);
                if (endp && *endp == '\0' && h != 0) {
                    in_vehicle_section = true;
                    cur_veh_hash = static_cast<uint64_t>(h);
                    auto& ov = cfg.vehicle_overrides[cur_veh_hash];
                    if (!ov.has_tuning) {
                        ov.tuning = cfg.custom_tuning;
                    }
                }
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string k = to_lower(trim(line.substr(0, eq)));
        std::string v = strip_inline_comment(line.substr(eq + 1));
        if (k.empty() || v.empty()) continue;

        if (in_vehicle_section) {
            auto& ov = cfg.vehicle_overrides[cur_veh_hash];
            if (k == "profile") {
                ov.has_profile = true;
                ov.profile = parse_profile_name(v, cfg.active_profile);
                if (!ov.has_tuning) {
                    ov.tuning = preset_tuning(ov.profile, cfg.custom_tuning);
                }
            } else if (apply_tuning_kv(ov.tuning, k, v)) {
                ov.has_tuning = true;
            }
            continue;
        }

        if      (k == "enabled")             cfg.enabled             = parse_bool(v, cfg.enabled);
        else if (k == "ui_mode") {
            std::string lo = to_lower(v);
            cfg.advanced_mode = (lo == "advanced" || lo == "1" || lo == "true");
        }
        else if (k == "menu_position") {
            std::string lo = to_lower(v);
            cfg.menu_pos_right = (lo == "right" || lo == "top_right" || lo == "1");
        }
        else if (k == "last_tab") {
            int lt = std::atoi(v.c_str());
            if (lt >= 0 && lt < 5) cfg.last_tab = lt;
        }
        else if (k == "last_basic_tab") {
            int bt = std::atoi(v.c_str());
            if (bt >= 0 && bt < 2) cfg.last_basic_tab = bt;
        }
        else if (k == "profile")             cfg.active_profile      = parse_profile_name(v, cfg.active_profile);
        else if (k == "accent_color")        cfg.accent_color        = parse_accent_color(v, cfg.accent_color);
        else if (k == "menu_key" || k == "profile_key")
                                             cfg.menu_key            = parse_hotkey_string(v, cfg.menu_key);
        else if (k == "toggle_key")          cfg.toggle_key          = parse_hotkey_string(v, cfg.toggle_key);
        else if (k == "reload_key")          cfg.reload_key          = parse_hotkey_string(v, cfg.reload_key);
        else if (k == "pad_menu_bind")       cfg.pad_menu_bind       = parse_pad_binding(v, cfg.pad_menu_bind);
        else if (k == "lock_controls")       cfg.lock_controls       = parse_bool(v, cfg.lock_controls);
        else if (k == "mini_hud")            cfg.mini_hud            = parse_bool(v, cfg.mini_hud);
        else if (k == "show_hints")          cfg.show_hints          = parse_bool(v, cfg.show_hints);
        else if (k == "debug_log_telemetry") cfg.debug_log_telemetry = parse_bool(v, cfg.debug_log_telemetry);
        else {
            apply_tuning_kv(cfg.custom_tuning, k, v);
        }
    }

    clamp_tuning_bounds(cfg.custom_tuning);
    for (auto& kv : cfg.vehicle_overrides) {
        clamp_tuning_bounds(kv.second.tuning);
    }

    out_cfg = std::move(cfg);
    return true;
}

} // namespace invpower
