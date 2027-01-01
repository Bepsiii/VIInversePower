#include "inverse_power.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace invpower {

namespace {

constexpr float kRadToDeg = 57.295779513082320876f;

constexpr uint32_t kInputVehAccelerate    = 0x5B9FD4E2u; // INPUT_VEH_ACCELERATE
constexpr uint32_t kInputVehCarAccelerate = 0xB9F544B0u; // INPUT_VEH_CAR_ACCELERATE
constexpr uint32_t kInputVehBrake         = 0x6E1F639Bu; // INPUT_VEH_BRAKE
constexpr uint32_t kInputVehCarBrake      = 0xD1887B3Fu; // INPUT_VEH_CAR_BRAKE
constexpr uint32_t kInputVehHandbrake     = 0x65D24C98u; // INPUT_VEH_HANDBRAKE

static inline float clampf(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) return lo;
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline bool is_excluded_vehicle_class(int32_t vclass, bool affect_motorcycles) noexcept {
    if (vclass == 13 || vclass == 14 || vclass == 15 || vclass == 16 || vclass == 21) return true;
    if (vclass == 8 && !affect_motorcycles) return true;
    return false;
}

} // namespace

DriftEvalOutput evaluate_inverse_power(const DriftTuning& t, bool enabled, const DriftEvalInput& in) noexcept {
    DriftEvalOutput out{};
    if (!enabled) return out;

    const float vx = std::isfinite(in.local_vx_mps) ? in.local_vx_mps : 0.0f;
    const float vy = std::isfinite(in.local_vy_mps) ? in.local_vy_mps : 0.0f;
    const float planar_mps = std::sqrt(vx * vx + vy * vy);
    out.speed_kmh = planar_mps * 3.6f;

    const float min_fwd_mps = t.min_forward_speed_kmh / 3.6f;
    if (vy < min_fwd_mps) {
        return out;
    }

    const float lat = std::fabs(vx);
    out.slip_angle_deg = std::atan2(lat, vy) * kRadToDeg;

    if (t.require_all_wheels && !in.on_all_wheels) return out;
    if (t.disable_on_handbrake && in.handbrake_on) return out;

    const float throttle = clampf(in.throttle, 0.0f, 1.0f);
    const float brake    = clampf(in.brake, 0.0f, 1.0f);
    if (throttle < t.min_throttle || brake > t.brake_cut_threshold) {
        return out;
    }

    const float kick = clampf(in.kick_factor, 0.0f, 1.0f);
    const bool kick_active = (kick > 0.01f) && (t.kick_torque_bonus > 0.01f || t.kick_friction_dip > 0.005f)
                             && (out.slip_angle_deg >= 1.5f);

    if (out.slip_angle_deg <= t.min_angle_deg && !kick_active) {
        return out;
    }

    // 1. Angle factor
    float angle_f = 0.0f;
    if (out.slip_angle_deg > t.min_angle_deg) {
        float angle_norm = clampf(
            (out.slip_angle_deg - t.min_angle_deg) / std::max(1.0f, t.max_angle_deg - t.min_angle_deg),
            0.0f, 1.0f);
        angle_f = std::pow(angle_norm, t.angle_exponent);

        if (out.slip_angle_deg > t.spinout_cutoff_deg) {
            float over = (out.slip_angle_deg - t.spinout_cutoff_deg) / std::max(1.0f, 90.0f - t.spinout_cutoff_deg);
            angle_f *= (1.0f - clampf(over, 0.0f, 1.0f));
        }
    }
    out.angle_factor = clampf(angle_f, 0.0f, 1.0f);

    // 2. Negative speed feedback
    float speed_f = 1.0f;
    if (out.speed_kmh > t.speed_full_kmh) {
        float u = clampf(
            (out.speed_kmh - t.speed_full_kmh) / std::max(1.0f, t.speed_zero_kmh - t.speed_full_kmh),
            0.0f, 1.0f);
        float smooth_u = u * u * (3.0f - 2.0f * u);
        speed_f = 1.0f - smooth_u * (1.0f - t.min_speed_factor);
    }
    out.speed_factor = clampf(speed_f, t.min_speed_factor, 1.0f);

    // 3. Auto power scaling calibrated to GTA VI GET_VEHICLE_ESTIMATED_MAX_SPEED (~66 m/s sedan ref)
    float auto_scale = 1.0f;
    if (t.auto_scale_by_top_speed && std::isfinite(in.vehicle_max_speed_mps) && in.vehicle_max_speed_mps > 15.0f) {
        float clamped_max = clampf(in.vehicle_max_speed_mps, 35.0f, 110.0f);
        auto_scale = clampf(66.0f / clamped_max, 0.82f, 1.30f);
    }
    out.auto_speed_scale = auto_scale;

    // 4. Counter-steer bonus
    float cs_factor = 1.0f;
    if (t.countersteer_bonus > 0.001f && out.slip_angle_deg > t.min_angle_deg) {
        float steer = clampf(in.steer_angle_rad, -1.5f, 1.5f);
        if (t.invert_steer_sign) steer = -steer;
        float slide_sign = (vx >= 0.0f) ? 1.0f : -1.0f;
        float cs_align = clampf(-(slide_sign * steer) / 0.35f, 0.0f, 1.0f);
        cs_factor = 1.0f + t.countersteer_bonus * cs_align;
    }
    out.countersteer_factor = cs_factor;

    // 5. Yaw-rate spinout protection
    float yaw_damp = 1.0f;
    if (t.yaw_damping_strength > 0.001f && out.slip_angle_deg > 20.0f) {
        float abs_yaw = std::fabs(clampf(in.yaw_rate_rps, -12.0f, 12.0f));
        if (abs_yaw > t.yaw_damping_start_rps) {
            float yaw_u = clampf(
                (abs_yaw - t.yaw_damping_start_rps) / std::max(0.25f, t.yaw_damping_max_rps - t.yaw_damping_start_rps),
                0.0f, 1.0f);
            float deep_u = clampf((out.slip_angle_deg - 20.0f) / 25.0f, 0.0f, 1.0f);
            yaw_damp = 1.0f - (yaw_u * deep_u * t.yaw_damping_strength);
        }
    }
    out.yaw_damping_factor = clampf(yaw_damp, 0.10f, 1.0f);

    // 6. Throttle scaling
    float thr_norm = clampf(
        (throttle - t.min_throttle) / std::max(0.05f, 1.0f - t.min_throttle),
        0.0f, 1.0f);

    out.combined_factor = clampf(out.angle_factor * out.speed_factor * thr_norm * out.yaw_damping_factor, 0.0f, 1.0f);

    float base_delta = (t.max_torque_mult - 1.0f) * out.combined_factor * out.countersteer_factor * out.auto_speed_scale;
    float kick_delta = kick_active ? (t.kick_torque_bonus * kick * thr_norm * out.speed_factor * out.yaw_damping_factor) : 0.0f;

    out.target_torque    = clampf(1.0f + base_delta + kick_delta, 1.0f, 10.0f);
    out.target_power_pct = clampf(t.max_power_boost_pct * out.combined_factor * out.auto_speed_scale, 0.0f, 150.0f);

    // 7. Progressive grip modulation (SET_VEHICLE_FRICTION_OVERRIDE)
    if (t.drift_friction_min < 0.995f || (kick_active && t.kick_friction_dip > 0.005f)) {
        float fric_angle = 0.0f;
        if (out.slip_angle_deg > t.friction_start_angle_deg) {
            fric_angle = clampf(
                (out.slip_angle_deg - t.friction_start_angle_deg) /
                    std::max(1.0f, t.max_angle_deg - t.friction_start_angle_deg),
                0.0f, 1.0f);
            fric_angle = std::pow(fric_angle, 0.90f);
        }

        float fric_drop = (1.0f - t.drift_friction_min) * fric_angle * thr_norm * out.speed_factor * out.yaw_damping_factor;
        if (kick_active) {
            fric_drop += t.kick_friction_dip * kick * thr_norm * out.speed_factor * out.yaw_damping_factor;
        }
        float target_f = clampf(1.0f - fric_drop, 0.35f, 1.0f);
        if (target_f < 0.992f) {
            out.target_friction        = target_f;
            out.want_friction_override = true;
        }
    }

    out.want_reduce_grip = (t.reduce_grip_angle_deg > 0.5f) && (out.slip_angle_deg >= t.reduce_grip_angle_deg);
    return out;
}

void InversePowerEngine::log(vise_log_level_t lvl, const std::string& msg) const {
    if (host_ && host_->log) {
        std::string full = "[VIInversePower] " + msg;
        host_->log(host_->ctx, lvl, vise::view(full));
    }
}

bool InversePowerEngine::init(const vise_host_api_v1* host, const std::string& plugin_dir) {
    host_        = host;
    config_path_ = plugin_dir + "\\VIInversePower.ini";

    if (host_ && host_->abi_minor >= 2 && host_->target_image) {
        vise_target_image_info_v1 img{};
        img.size = sizeof(img);
        if (host_->target_image(host_->ctx, &img) == VISE_OK && img.base_address != 0) {
            target_image_base_ = img.base_address;
        }
    }
    if (target_image_base_ == 0) {
        target_image_base_ = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
    }

    bool loaded = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        loaded = load_config_ini(config_path_, cfg_);
        cfg_enabled_atomic_.store(cfg_.enabled, std::memory_order_relaxed);
        advanced_mode_atomic_.store(cfg_.advanced_mode, std::memory_order_relaxed);
        menu_pos_right_atomic_.store(cfg_.menu_pos_right, std::memory_order_relaxed);
        last_tab_atomic_.store(cfg_.last_tab, std::memory_order_relaxed);
        last_basic_tab_atomic_.store(cfg_.last_basic_tab, std::memory_order_relaxed);
        lock_controls_atomic_.store(cfg_.lock_controls, std::memory_order_relaxed);
        mini_hud_atomic_.store(cfg_.mini_hud, std::memory_order_relaxed);
        debug_log_atomic_.store(cfg_.debug_log_telemetry, std::memory_order_relaxed);
        pad_bind_atomic_.store(cfg_.pad_menu_bind.mask, std::memory_order_relaxed);
        cfg_gen_.fetch_add(1, std::memory_order_release);
    }

    if (loaded) {
        std::lock_guard<std::mutex> lk(mtx_);
        char buf[220];
        std::snprintf(buf, sizeof(buf),
            "Loaded VIInversePower.ini (profile=%s, menu=%s, pad=%s, toggle=%s, reload=%s)",
            profile_name(cfg_.active_profile),
            format_hotkey(cfg_.menu_key).c_str(),
            format_pad_binding(cfg_.pad_menu_bind).c_str(),
            format_hotkey(cfg_.toggle_key).c_str(),
            format_hotkey(cfg_.reload_key).c_str());
        log(VISE_LOG_INFO, buf);
    } else {
        log(VISE_LOG_INFO, "Created default VIInversePower.ini (v2.6.0)");
    }

    resolve_natives();
    return true;
}

void InversePowerEngine::shutdown() {
    set_game_controls_locked(false);
    reset_active_vehicle_to_stock();
    active_veh_ = {};
    mini_hud_visible_.store(false, std::memory_order_relaxed);
}

void InversePowerEngine::resolve_natives() {
    if (!host_ || !host_->resolve_native_name) return;

    auto resolve = [&](const char* name, uint64_t& out) {
        uint64_t h = 0;
        if (host_->resolve_native_name(host_->ctx, vise::view(name), &h) == VISE_OK && h != 0) {
            out = h;
        }
    };

    resolve("PLAYER::PLAYER_PED_ID",                     h_player_ped_id_);
    resolve("PED::GET_VEHICLE_PED_IS_USING",             h_get_veh_using_);
    resolve("ENTITY::DOES_ENTITY_EXIST",                 h_does_entity_exist_);
    resolve("ENTITY::IS_ENTITY_A_VEHICLE",               h_is_entity_vehicle_);
    resolve("ENTITY::GET_ENTITY_MODEL",                  h_get_entity_model_);
    resolve("VEHICLE::GET_PED_IN_VEHICLE_SEAT",          h_get_ped_in_seat_);
    resolve("VEHICLE::GET_IS_VEHICLE_ENGINE_RUNNING",    h_engine_running_);
    resolve("VEHICLE::IS_VEHICLE_ON_ALL_WHEELS",         h_on_all_wheels_);
    resolve("VEHICLE::GET_VEHICLE_CLASS",                h_veh_class_);
    resolve("VEHICLE::GET_VEHICLE_ESTIMATED_MAX_SPEED",  h_est_max_speed_);
    resolve("VEHICLE::_IS_VEHICLE_HANDBRAKE_ON",         h_handbrake_on_);
    resolve("VEHICLE::_GET_VEHICLE_STEERING_ANGLE",      h_steering_angle_);
    resolve("ENTITY::GET_ENTITY_SPEED_VECTOR",           h_speed_vector_);
    resolve("ENTITY::GET_ENTITY_ROTATION_VELOCITY",      h_rot_velocity_);
    resolve("PAD::GET_CONTROL_NORMAL",                   h_control_normal_);
    resolve("PAD::IS_CONTROL_PRESSED",                   h_control_pressed_);
    resolve("PAD::DISABLE_CONTROL_ACTION",               h_disable_control_);
    resolve("VEHICLE::SET_VEHICLE_CHEAT_POWER_INCREASE", h_set_cheat_power_);
    resolve("VEHICLE::MODIFY_VEHICLE_TOP_SPEED",         h_modify_top_speed_);
    resolve("VEHICLE::SET_VEHICLE_FRICTION_OVERRIDE",    h_set_friction_);
    resolve("VEHICLE::SET_VEHICLE_REDUCE_GRIP",          h_set_reduce_grip_);
    resolve("VISE::_SHOW_HINT",                          h_show_hint_);

    natives_resolved_ = (h_player_ped_id_ != 0 && h_get_veh_using_ != 0 &&
                         h_speed_vector_ != 0 && h_set_cheat_power_ != 0);
    if (natives_resolved_) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "Resolved GTA VI physics natives cleanly (friction=%s, steer=%s, yaw=%s, top_speed=%s)",
            h_set_friction_ ? "yes" : "no",
            h_steering_angle_ ? "yes" : "no",
            h_rot_velocity_ ? "yes" : "no",
            h_est_max_speed_ ? "yes" : "no");
        log(VISE_LOG_INFO, buf);
    }
}

void InversePowerEngine::resolve_input_lock_exports() {
    if (input_lock_resolved_) return;
    input_lock_resolved_ = true;

    if (HMODULE core = GetModuleHandleA("vise_core.dll")) {
        fn_vise_set_menu_open_ = reinterpret_cast<void*>(GetProcAddress(core, "vise_core_set_menu_open"));
        fn_vise_set_capture_   = reinterpret_cast<void*>(GetProcAddress(core, "vise_core_set_input_capture"));
    }
    if (HMODULE xinp = GetModuleHandleA("xinput1_4.dll")) {
        fn_xinput_set_suppress_ = reinterpret_cast<void*>(GetProcAddress(xinp, "vise_xinput_set_suppress_mask"));
        fn_xinput_get_suppress_ = reinterpret_cast<void*>(GetProcAddress(xinp, "vise_xinput_get_suppress_mask"));
    }
    if (HMODULE vh = GetModuleHandleA("ViceHook.dll")) {
        fn_vh_block_input_ = reinterpret_cast<void*>(GetProcAddress(vh, "blockGameInput"));
    }
}

void InversePowerEngine::block_game_controls_frame() {
    if (!natives_resolved_ || h_disable_control_ == 0) return;

    static constexpr uint32_t kBlockedShared[] = {
        0x7F8D09B8u, 0x620A6C5Eu, 0x9959A6F0u,
        0x4CF871D0u, 0x0F39B3D4u, 0xCF0B11DEu, 0x972F8D1Eu,
        0xE8342FF2u, 0x580C4473u, 0xAC4BD4F1u, 0xE31C6A41u,
        0xCF8A4ECAu, 0xD82E0BD2u, 0x4A903C11u,
    };
    static constexpr uint32_t kBlockedVehicle[] = {
        0x5B9FD4E2u, 0x6E1F639Bu, 0xB9F544B0u, 0xD1887B3Fu, 0x31CBD5FDu,
        0xF1E2852Cu, 0x8A81C00Cu, 0x9DF54706u, 0x97A8FD98u, 0xDEBD7EF6u, 0x16D73E1Du,
        0x65D24C98u, 0x63A0D258u, 0xFEFAB9B4u, 0xF1301666u, 0x22E0F7E7u, 0x9785CE13u,
        0x889A626Fu,
    };
    static constexpr uint32_t kBlockedOnFoot[] = {
        0x4D8FB4C1u, 0xFDA83190u, 0xD9D0E1C0u, 0x8FFC75D6u, 0xCEFD9220u,
        0x07CE1E61u, 0xF84FA74Fu, 0xB2F377E8u, 0xE30CD707u, 0xDE794E3Eu,
        0xDB096B85u, 0x06052D11u, 0x9469BE68u, 0xCEE12B50u, 0xD0842EDFu, 0xF78D7337u,
    };

    for (uint32_t h : kBlockedShared) nat_disable_control(0, h);
    if (active_veh_.valid()) {
        for (uint32_t h : kBlockedVehicle) nat_disable_control(0, h);
    } else {
        for (uint32_t h : kBlockedOnFoot) nat_disable_control(0, h);
    }
}

bool InversePowerEngine::is_other_vise_menu_open() const {
    if (!host_ || !host_->is_menu_open) return false;
    int32_t mopen = 0;
    if (host_->is_menu_open(host_->ctx, &mopen) != VISE_OK) return false;
    return (mopen != 0) && !we_set_menu_open_ && !controls_locked_.load(std::memory_order_relaxed);
}

void InversePowerEngine::set_game_controls_locked(bool locked) {
    using FnSetInt     = void (__cdecl*)(int32_t);
    using FnSetMask    = void (__cdecl*)(uint16_t);
    using FnGetMask    = uint16_t (__cdecl*)();
    using FnBlockInput = void (__cdecl*)(uint32_t);

    static constexpr uint16_t kSuppressButtonsOnly = 0xF3FFu;

    resolve_input_lock_exports();

    auto fn_menu    = reinterpret_cast<FnSetInt>(fn_vise_set_menu_open_);
    auto fn_capture = reinterpret_cast<FnSetInt>(fn_vise_set_capture_);
    auto fn_set_xi  = reinterpret_cast<FnSetMask>(fn_xinput_set_suppress_);
    auto fn_get_xi  = reinterpret_cast<FnGetMask>(fn_xinput_get_suppress_);
    auto fn_vh_blk  = reinterpret_cast<FnBlockInput>(fn_vh_block_input_);

    if (locked) {
        if (!controls_locked_.load(std::memory_order_relaxed)) {
            if (fn_menu) {
                int32_t already_open = 0;
                if (host_ && host_->is_menu_open) {
                    host_->is_menu_open(host_->ctx, &already_open);
                }
                if (!already_open) {
                    fn_menu(1);
                    we_set_menu_open_ = true;
                }
            }
            if (fn_capture) {
                fn_capture(1);
                we_set_input_capture_ = true;
            }
            if (fn_set_xi) {
                uint16_t existing = fn_get_xi ? fn_get_xi() : 0;
                if (existing == 0) {
                    fn_set_xi(kSuppressButtonsOnly);
                    we_set_xinput_suppress_ = true;
                }
            }
            controls_locked_.store(true, std::memory_order_relaxed);
        } else if (we_set_xinput_suppress_ && fn_set_xi && fn_get_xi && fn_get_xi() == 0) {
            fn_set_xi(kSuppressButtonsOnly);
        }
        if (fn_vh_blk) {
            fn_vh_blk(1u);
        }
        block_game_controls_frame();
    } else if (controls_locked_.load(std::memory_order_relaxed)) {
        if (we_set_xinput_suppress_ && fn_set_xi) {
            fn_set_xi(0);
            we_set_xinput_suppress_ = false;
        }
        if (we_set_input_capture_ && fn_capture) {
            fn_capture(0);
            we_set_input_capture_ = false;
        }
        if (we_set_menu_open_ && fn_menu) {
            fn_menu(0);
            we_set_menu_open_ = false;
        }
        controls_locked_.store(false, std::memory_order_relaxed);
    }
}

DriftTuning InversePowerEngine::resolve_active_tuning_locked() const {
    if (active_veh_model_ != 0 && !cfg_.vehicle_overrides.empty()) {
        auto it = cfg_.vehicle_overrides.find(active_veh_model_);
        if (it == cfg_.vehicle_overrides.end()) {
            it = cfg_.vehicle_overrides.find(active_veh_model_ & 0xFFFFFFFFull);
        }
        if (it != cfg_.vehicle_overrides.end()) {
            const VehicleOverride& ov = it->second;
            if (ov.has_tuning)  return ov.tuning;
            if (ov.has_profile) return preset_tuning(ov.profile, cfg_.custom_tuning);
        }
    }
    return preset_tuning(cfg_.active_profile, cfg_.custom_tuning);
}

void InversePowerEngine::push_toast(const std::string& text, double duration_s) {
    std::lock_guard<std::mutex> lk(mtx_);
    std::snprintf(toast_text_, sizeof(toast_text_), "%s", text.c_str());
    toast_timer_s_ = duration_s;
    toast_active_.store(true, std::memory_order_relaxed);
}

void InversePowerEngine::reload_config(bool notify) {
    Config fresh{};
    bool ok = load_config_ini(config_path_, fresh);
    DriftTuning t{};
    bool enabled_now = true;
    DriftProfile prof = DriftProfile::Balanced;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_ = std::move(fresh);
        cfg_enabled_atomic_.store(cfg_.enabled, std::memory_order_relaxed);
        advanced_mode_atomic_.store(cfg_.advanced_mode, std::memory_order_relaxed);
        menu_pos_right_atomic_.store(cfg_.menu_pos_right, std::memory_order_relaxed);
        last_tab_atomic_.store(cfg_.last_tab, std::memory_order_relaxed);
        last_basic_tab_atomic_.store(cfg_.last_basic_tab, std::memory_order_relaxed);
        lock_controls_atomic_.store(cfg_.lock_controls, std::memory_order_relaxed);
        mini_hud_atomic_.store(cfg_.mini_hud, std::memory_order_relaxed);
        debug_log_atomic_.store(cfg_.debug_log_telemetry, std::memory_order_relaxed);
        pad_bind_atomic_.store(cfg_.pad_menu_bind.mask, std::memory_order_relaxed);
        cfg_gen_.fetch_add(1, std::memory_order_release);

        t = resolve_active_tuning_locked();
        enabled_now = cfg_.enabled;
        prof = cfg_.active_profile;
        if (notify) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Reloaded INI | %s (%s)",
                enabled_now ? "ON" : "OFF", profile_name(prof));
            std::snprintf(toast_text_, sizeof(toast_text_), "%s", msg);
            toast_timer_s_ = 2.4;
            toast_active_.store(true, std::memory_order_relaxed);
        }
    }

    char buf[192];
    std::snprintf(buf, sizeof(buf),
        "%s VIInversePower.ini (enabled=%s, profile=%s, torque=%.2fx, fric=%.2f)",
        ok ? "Reloaded" : "Recreated default",
        enabled_now ? "on" : "off", profile_name(prof),
        t.max_torque_mult, t.drift_friction_min);
    log(VISE_LOG_INFO, buf);
}

void InversePowerEngine::set_enabled(bool enabled, bool notify) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.enabled = enabled;
        cfg_enabled_atomic_.store(enabled, std::memory_order_relaxed);
        cfg_gen_.fetch_add(1, std::memory_order_release);
        if (notify) {
            char msg[128];
            if (enabled) {
                std::snprintf(msg, sizeof(msg), "ENABLED  |  Profile: %s", profile_name(cfg_.active_profile));
            } else {
                std::snprintf(msg, sizeof(msg), "DISABLED (stock handling restored)");
            }
            std::snprintf(toast_text_, sizeof(toast_text_), "%s", msg);
            toast_timer_s_ = 2.2;
            toast_active_.store(true, std::memory_order_relaxed);
        }
    }
    save_config_to_ini(false);
    log(VISE_LOG_INFO, enabled ? "Enabled" : "Disabled");
}

void InversePowerEngine::toggle_enabled(bool notify) {
    set_enabled(!cfg_enabled_atomic_.load(std::memory_order_relaxed), notify);
}

void InversePowerEngine::set_profile(DriftProfile profile, bool notify) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.active_profile = profile;
        if (active_veh_model_ != 0) {
            auto it = cfg_.vehicle_overrides.find(active_veh_model_ & 0xFFFFFFFFull);
            if (it != cfg_.vehicle_overrides.end()) {
                it->second.has_profile = true;
                it->second.profile = profile;
                it->second.has_tuning = false;
            }
        }
        cfg_gen_.fetch_add(1, std::memory_order_release);
        if (notify) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Profile: %s (%s)",
                profile_name(profile), profile_summary(profile));
            std::snprintf(toast_text_, sizeof(toast_text_), "%s", msg);
            toast_timer_s_ = 2.5;
            toast_active_.store(true, std::memory_order_relaxed);
        }
    }

    save_config_to_ini(false);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Switched drift profile -> %s (%s)",
        profile_name(profile), profile_summary(profile));
    log(VISE_LOG_INFO, buf);
}

void InversePowerEngine::cycle_profile(bool notify) {
    DriftProfile next = DriftProfile::Balanced;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        uint8_t idx = (static_cast<uint8_t>(cfg_.active_profile) + 1u) % static_cast<uint8_t>(DriftProfile::Count);
        next = static_cast<DriftProfile>(idx);
    }
    set_profile(next, notify);
}

void InversePowerEngine::edit_active_tuning(const std::function<void(DriftTuning&)>& fn) {
    std::lock_guard<std::mutex> lk(mtx_);
    DriftTuning cur = resolve_active_tuning_locked();
    fn(cur);
    clamp_tuning_bounds(cur);

    uint64_t key32 = active_veh_model_ & 0xFFFFFFFFull;
    if (key32 != 0 && cfg_.vehicle_overrides.count(key32) > 0) {
        auto& ov = cfg_.vehicle_overrides[key32];
        ov.has_tuning = true;
        ov.tuning = cur;
    } else {
        cfg_.custom_tuning = cur;
        cfg_.active_profile = DriftProfile::Custom;
    }
    cfg_gen_.fetch_add(1, std::memory_order_release);
}

void InversePowerEngine::save_config_to_ini(bool notify) {
    Config copy{};
    {
        std::lock_guard<std::mutex> lk(mtx_);
        copy = cfg_;
    }
    bool ok = write_config_ini(config_path_, copy);
    if (notify) {
        push_toast(ok ? "Saved settings to VIInversePower.ini" : "Failed to write VIInversePower.ini", 2.4);
    }
    log(VISE_LOG_INFO, ok ? "Saved VIInversePower.ini" : "Failed to save VIInversePower.ini");
}

void InversePowerEngine::save_vehicle_override(bool notify) {
    uint64_t key32 = 0;
    Config copy{};
    {
        std::lock_guard<std::mutex> lk(mtx_);
        key32 = active_veh_model_ & 0xFFFFFFFFull;
        if (key32 == 0) {
            if (notify) {
                std::snprintf(toast_text_, sizeof(toast_text_), "Get into a vehicle first to save a car override");
                toast_timer_s_ = 2.4;
                toast_active_.store(true, std::memory_order_relaxed);
            }
            return;
        }
        DriftTuning cur = resolve_active_tuning_locked();
        VehicleOverride ov{};
        ov.has_profile = true;
        ov.profile     = cfg_.active_profile;
        ov.has_tuning  = true;
        ov.tuning      = cur;
        cfg_.vehicle_overrides[key32] = ov;
        cfg_gen_.fetch_add(1, std::memory_order_release);
        copy = cfg_;
    }

    bool ok = write_config_ini(config_path_, copy);
    char msg[128];
    std::snprintf(msg, sizeof(msg), ok ? "Saved car override for 0x%08llX" : "Failed saving override",
        static_cast<unsigned long long>(key32));
    if (notify) push_toast(msg, 2.5);
    log(VISE_LOG_INFO, msg);
}

void InversePowerEngine::clear_vehicle_override(bool notify) {
    uint64_t key32 = 0;
    bool removed = false;
    Config copy{};
    {
        std::lock_guard<std::mutex> lk(mtx_);
        key32 = active_veh_model_ & 0xFFFFFFFFull;
        if (key32 != 0) {
            removed = (cfg_.vehicle_overrides.erase(key32) > 0) ||
                      (cfg_.vehicle_overrides.erase(active_veh_model_) > 0);
        }
        if (removed) cfg_gen_.fetch_add(1, std::memory_order_release);
        copy = cfg_;
    }

    if (removed) {
        write_config_ini(config_path_, copy);
        char msg[128];
        std::snprintf(msg, sizeof(msg), "Cleared car override for 0x%08llX", static_cast<unsigned long long>(key32));
        if (notify) push_toast(msg, 2.4);
        log(VISE_LOG_INFO, msg);
    } else if (notify) {
        push_toast("No saved override for this vehicle", 2.2);
    }
}

void InversePowerEngine::set_lock_controls(bool lock) {
    std::lock_guard<std::mutex> lk(mtx_);
    cfg_.lock_controls = lock;
    lock_controls_atomic_.store(lock, std::memory_order_relaxed);
}

void InversePowerEngine::set_mini_hud(bool enabled) {
    std::lock_guard<std::mutex> lk(mtx_);
    cfg_.mini_hud = enabled;
    mini_hud_atomic_.store(enabled, std::memory_order_relaxed);
    if (!enabled) mini_hud_visible_.store(false, std::memory_order_relaxed);
}

void InversePowerEngine::set_show_hints(bool show) {
    std::lock_guard<std::mutex> lk(mtx_);
    cfg_.show_hints = show;
}

void InversePowerEngine::set_debug_telemetry(bool dbg) {
    std::lock_guard<std::mutex> lk(mtx_);
    cfg_.debug_log_telemetry = dbg;
    debug_log_atomic_.store(dbg, std::memory_order_relaxed);
}

void InversePowerEngine::set_accent_color(AccentColor c) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.accent_color = c;
    }
    save_config_to_ini(false);
}

void InversePowerEngine::cycle_accent_color(int dir) {
    AccentColor next = AccentColor::Cyan;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        int n = static_cast<int>(AccentColor::Count);
        next = static_cast<AccentColor>((static_cast<int>(cfg_.accent_color) + dir + n) % n);
        cfg_.accent_color = next;
    }
    save_config_to_ini(false);
    push_toast(std::string("Accent: ") + accent_info(next).name, 1.8);
}

void InversePowerEngine::set_advanced_mode(bool adv) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.advanced_mode = adv;
        advanced_mode_atomic_.store(adv, std::memory_order_relaxed);
    }
    save_config_to_ini(false);
    push_toast(adv ? "UI Mode: Advanced (all physics & telemetry tabs)" : "UI Mode: Basic (Quick Drift)", 2.0);
}

void InversePowerEngine::toggle_advanced_mode() {
    set_advanced_mode(!advanced_mode());
}

void InversePowerEngine::set_menu_pos_right(bool right) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.menu_pos_right = right;
        menu_pos_right_atomic_.store(right, std::memory_order_relaxed);
    }
    save_config_to_ini(false);
    push_toast(right ? "Menu Position: Top-Right" : "Menu Position: Top-Left", 1.8);
}

void InversePowerEngine::toggle_menu_pos() {
    set_menu_pos_right(!menu_pos_right());
}

void InversePowerEngine::set_last_tabs(int adv_tab, int basic_tab) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (adv_tab >= 0 && adv_tab < 5 && adv_tab != cfg_.last_tab) {
            cfg_.last_tab = adv_tab;
            last_tab_atomic_.store(adv_tab, std::memory_order_relaxed);
            changed = true;
        }
        if (basic_tab >= 0 && basic_tab < 2 && basic_tab != cfg_.last_basic_tab) {
            cfg_.last_basic_tab = basic_tab;
            last_basic_tab_atomic_.store(basic_tab, std::memory_order_relaxed);
            changed = true;
        }
    }
    if (changed) {
        save_config_to_ini(false);
    }
}

void InversePowerEngine::set_menu_key(HotkeyBinding b) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.menu_key = b;
    }
    save_config_to_ini(false);
    push_toast("Menu Hotkey: " + format_hotkey(b), 2.4);
}

void InversePowerEngine::set_toggle_key(HotkeyBinding b) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.toggle_key = b;
    }
    save_config_to_ini(false);
    push_toast("Toggle Hotkey: " + format_hotkey(b), 2.4);
}

void InversePowerEngine::set_reload_key(HotkeyBinding b) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.reload_key = b;
    }
    save_config_to_ini(false);
    push_toast("Reload Hotkey: " + format_hotkey(b), 2.4);
}

void InversePowerEngine::set_pad_menu_bind(PadBinding b) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_.pad_menu_bind = b;
        pad_bind_atomic_.store(b.mask, std::memory_order_relaxed);
    }
    save_config_to_ini(false);
    push_toast("Controller Bind: " + format_pad_binding(b), 2.4);
}

void InversePowerEngine::cycle_pad_menu_bind(int dir) {
    PadBinding next{};
    {
        std::lock_guard<std::mutex> lk(mtx_);
        next = cycle_pad_preset(cfg_.pad_menu_bind, dir);
        cfg_.pad_menu_bind = next;
        pad_bind_atomic_.store(next.mask, std::memory_order_relaxed);
    }
    save_config_to_ini(false);
    push_toast("Controller Bind: " + format_pad_binding(next), 2.0);
}

HotkeyBinding InversePowerEngine::menu_key() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return cfg_.menu_key;
}
HotkeyBinding InversePowerEngine::toggle_key() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return cfg_.toggle_key;
}
HotkeyBinding InversePowerEngine::reload_key() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return cfg_.reload_key;
}
PadBinding InversePowerEngine::pad_menu_bind() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return cfg_.pad_menu_bind;
}

UiTelemetrySnapshot InversePowerEngine::snapshot_for_ui() const {
    std::lock_guard<std::mutex> lk(mtx_);
    UiTelemetrySnapshot s{};
    s.enabled             = cfg_.enabled;
    s.advanced_mode       = cfg_.advanced_mode;
    s.menu_pos_right      = cfg_.menu_pos_right;
    s.active_profile      = cfg_.active_profile;
    s.accent_color        = cfg_.accent_color;
    s.lock_controls       = cfg_.lock_controls;
    s.controls_locked     = controls_locked_.load(std::memory_order_relaxed);
    s.mini_hud            = cfg_.mini_hud;
    s.show_hints          = cfg_.show_hints;
    s.debug_log_telemetry = cfg_.debug_log_telemetry;
    s.menu_key            = cfg_.menu_key;
    s.toggle_key          = cfg_.toggle_key;
    s.reload_key          = cfg_.reload_key;
    s.pad_menu_bind       = cfg_.pad_menu_bind;

    s.in_vehicle          = active_veh_.valid();
    s.model_hash          = static_cast<uint32_t>(active_veh_model_ & 0xFFFFFFFFull);
    s.veh_class           = active_veh_class_;
    s.est_top_kmh         = active_veh_max_mps_ * 3.6f;
    s.has_car_override    = (active_veh_model_ != 0) &&
                            (cfg_.vehicle_overrides.count(active_veh_model_) > 0 ||
                             cfg_.vehicle_overrides.count(active_veh_model_ & 0xFFFFFFFFull) > 0);

    s.tuning              = resolve_active_tuning_locked();

    s.slip_angle_deg      = live_slip_deg_;
    s.speed_kmh           = live_speed_kmh_;
    s.yaw_rate_rps        = live_yaw_rps_;
    s.steer_angle_deg     = live_steer_deg_;
    s.throttle            = live_throttle_;
    s.kick_factor         = live_kick_;
    s.cur_torque          = cur_torque_;
    s.cur_power_pct       = cur_power_pct_;
    s.cur_friction        = cur_friction_;
    s.yaw_damping_factor  = live_yaw_damp_;
    s.countersteer_factor = live_cs_factor_;
    s.auto_speed_scale    = live_auto_scale_;

    std::memcpy(s.toast_text, toast_text_, sizeof(s.toast_text));
    s.toast_timer_s = toast_timer_s_;
    return s;
}

void InversePowerEngine::show_hint(const char* title, const char* body, float seconds) {
    if (!host_ || !host_->invoke_native || h_show_hint_ == 0 || !title || !body) return;
    vise::NativeCall call{};
    call.push_u64(reinterpret_cast<uint64_t>(title));
    call.push_u64(reinterpret_cast<uint64_t>(body));
    call.push_f32(seconds);
    call.push_u32(0u);
    call.push_u32(0u);
    call.push_u32(0u);
    call.push_u32(0u);
    host_->invoke_native(host_->ctx, h_show_hint_, &call.ctx);
}

bool InversePowerEngine::nat_player_ped(vise::NativeHandle& out) {
    if (!host_ || !host_->invoke_native || h_player_ped_id_ == 0) return false;
    vise::NativeCall call{};
    if (host_->invoke_native(host_->ctx, h_player_ped_id_, &call.ctx) != VISE_OK) return false;
    out = call.return_handle();
    return out.valid();
}

bool InversePowerEngine::nat_vehicle_using(vise::NativeHandle ped, vise::NativeHandle& out) {
    if (!host_ || !host_->invoke_native || h_get_veh_using_ == 0) return false;
    vise::NativeCall call{};
    call.push_handle(ped);
    call.push_bool(false);
    if (host_->invoke_native(host_->ctx, h_get_veh_using_, &call.ctx) != VISE_OK) return false;
    out = call.return_handle();
    return out.valid();
}

bool InversePowerEngine::nat_entity_exists(vise::NativeHandle h) {
    if (!host_ || !host_->invoke_native || h_does_entity_exist_ == 0) return false;
    vise::NativeCall call{};
    call.push_handle(h);
    if (host_->invoke_native(host_->ctx, h_does_entity_exist_, &call.ctx) != VISE_OK) return false;
    return call.return_bool();
}

bool InversePowerEngine::nat_is_vehicle(vise::NativeHandle h) {
    if (!host_ || !host_->invoke_native || h_is_entity_vehicle_ == 0) return true;
    vise::NativeCall call{};
    call.push_handle(h);
    if (host_->invoke_native(host_->ctx, h_is_entity_vehicle_, &call.ctx) != VISE_OK) return false;
    return call.return_bool();
}

uint64_t InversePowerEngine::nat_entity_model(vise::NativeHandle h) {
    if (!host_ || !host_->invoke_native || h_get_entity_model_ == 0) return 0;
    vise::NativeCall call{};
    call.push_handle(h);
    if (host_->invoke_native(host_->ctx, h_get_entity_model_, &call.ctx) != VISE_OK) return 0;
    return call.return_u64();
}

bool InversePowerEngine::nat_ped_in_seat(vise::NativeHandle veh, int32_t seat, vise::NativeHandle& out) {
    if (!host_ || !host_->invoke_native || h_get_ped_in_seat_ == 0) return false;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_i32(seat);
    if (host_->invoke_native(host_->ctx, h_get_ped_in_seat_, &call.ctx) != VISE_OK) return false;
    out = call.return_handle();
    return out.valid();
}

bool InversePowerEngine::nat_engine_running(vise::NativeHandle veh) {
    if (!host_ || !host_->invoke_native || h_engine_running_ == 0) return true;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_engine_running_, &call.ctx) != VISE_OK) return true;
    return call.return_bool();
}

bool InversePowerEngine::nat_on_all_wheels(vise::NativeHandle veh) {
    if (!host_ || !host_->invoke_native || h_on_all_wheels_ == 0) return true;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_on_all_wheels_, &call.ctx) != VISE_OK) return true;
    return call.return_bool();
}

int32_t InversePowerEngine::nat_vehicle_class(vise::NativeHandle veh) {
    if (!host_ || !host_->invoke_native || h_veh_class_ == 0) return -1;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_veh_class_, &call.ctx) != VISE_OK) return -1;
    return call.return_i32();
}

float InversePowerEngine::nat_estimated_max_speed(vise::NativeHandle veh) {
    if (!host_ || !host_->invoke_native || h_est_max_speed_ == 0) return 66.0f;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_est_max_speed_, &call.ctx) != VISE_OK) return 66.0f;
    float v = call.return_f32();
    return (std::isfinite(v) && v > 15.0f && v < 150.0f) ? v : 66.0f;
}

bool InversePowerEngine::nat_handbrake_on(vise::NativeHandle veh) {
    bool hb = false;
    if (host_ && host_->invoke_native && h_handbrake_on_ != 0) {
        vise::NativeCall call{};
        call.push_handle(veh);
        if (host_->invoke_native(host_->ctx, h_handbrake_on_, &call.ctx) == VISE_OK) {
            hb = call.return_bool();
        }
    }
    if (!hb && nat_control_pressed(0, kInputVehHandbrake)) {
        hb = true;
    }
    return hb;
}

float InversePowerEngine::nat_steering_angle(vise::NativeHandle veh) {
    if (!host_ || !host_->invoke_native || h_steering_angle_ == 0) return 0.0f;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_steering_angle_, &call.ctx) != VISE_OK) return 0.0f;
    float v = call.return_f32();
    return (std::isfinite(v) && std::fabs(v) < 3.2f) ? v : 0.0f;
}

bool InversePowerEngine::nat_speed_vector_local(vise::NativeHandle veh, vise::Vec3& out) {
    if (!host_ || !host_->invoke_native || h_speed_vector_ == 0) return false;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_bool(true);
    if (host_->invoke_native(host_->ctx, h_speed_vector_, &call.ctx) != VISE_OK) return false;
    out = call.return_vec3();
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

bool InversePowerEngine::nat_rotation_velocity(vise::NativeHandle veh, vise::Vec3& out) {
    if (!host_ || !host_->invoke_native || h_rot_velocity_ == 0) return false;
    vise::NativeCall call{};
    call.push_handle(veh);
    if (host_->invoke_native(host_->ctx, h_rot_velocity_, &call.ctx) != VISE_OK) return false;
    out = call.return_vec3();
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

float InversePowerEngine::nat_control_normal(int32_t group, uint32_t hash) {
    if (!host_ || !host_->invoke_native || h_control_normal_ == 0) return 0.0f;
    vise::NativeCall call{};
    call.push_i32(group);
    call.push_u32(hash);
    if (host_->invoke_native(host_->ctx, h_control_normal_, &call.ctx) != VISE_OK) return 0.0f;
    float v = call.return_f32();
    return std::isfinite(v) ? v : 0.0f;
}

bool InversePowerEngine::nat_control_pressed(int32_t group, uint32_t hash) {
    if (!host_ || !host_->invoke_native || h_control_pressed_ == 0) return false;
    vise::NativeCall call{};
    call.push_i32(group);
    call.push_u32(hash);
    if (host_->invoke_native(host_->ctx, h_control_pressed_, &call.ctx) != VISE_OK) return false;
    return call.return_bool();
}

void InversePowerEngine::nat_disable_control(int32_t group, uint32_t hash) {
    if (!host_ || !host_->invoke_native || h_disable_control_ == 0) return;
    vise::NativeCall call{};
    call.push_i32(group);
    call.push_u32(hash);
    call.push_bool(true);
    host_->invoke_native(host_->ctx, h_disable_control_, &call.ctx);
}

void InversePowerEngine::nat_set_torque_mult(vise::NativeHandle veh, float mult) {
    if (!host_ || !host_->invoke_native || h_set_cheat_power_ == 0) return;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_f32(mult);
    host_->invoke_native(host_->ctx, h_set_cheat_power_, &call.ctx);
}

void InversePowerEngine::nat_set_top_speed_pct(vise::NativeHandle veh, float pct) {
    if (!host_ || !host_->invoke_native || h_modify_top_speed_ == 0) return;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_f32(pct);
    host_->invoke_native(host_->ctx, h_modify_top_speed_, &call.ctx);
}

void InversePowerEngine::nat_set_friction_override(vise::NativeHandle veh, float friction) {
    if (!host_ || !host_->invoke_native || h_set_friction_ == 0) return;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_f32(friction);
    host_->invoke_native(host_->ctx, h_set_friction_, &call.ctx);
}

void InversePowerEngine::nat_set_reduce_grip(vise::NativeHandle veh, bool enabled) {
    if (!host_ || !host_->invoke_native || h_set_reduce_grip_ == 0) return;
    vise::NativeCall call{};
    call.push_handle(veh);
    call.push_bool(enabled);
    host_->invoke_native(host_->ctx, h_set_reduce_grip_, &call.ctx);
}

void InversePowerEngine::reset_active_vehicle_to_stock() {
    if (active_veh_.valid() && (boost_applied_ || friction_applied_ || grip_reduced_)) {
        if (nat_entity_exists(active_veh_)) {
            if (boost_applied_) {
                nat_set_torque_mult(active_veh_, 1.0f);
                nat_set_top_speed_pct(active_veh_, 0.0f);
            }
            if (friction_applied_) {
                nat_set_friction_override(active_veh_, -1.0f);
            }
            if (grip_reduced_) {
                nat_set_reduce_grip(active_veh_, false);
            }
        }
    }
    boost_applied_      = false;
    friction_applied_   = false;
    grip_reduced_       = false;
    cur_torque_         = 1.0f;
    cur_power_pct_      = 0.0f;
    cur_friction_       = 1.0f;
    last_sent_power_    = -999.0f;
    last_sent_friction_ = -999.0f;
    prev_handbrake_on_  = false;
    handbrake_armed_    = false;
    kick_timer_s_       = 0.0f;
    mini_hud_visible_.store(false, std::memory_order_relaxed);
}

void InversePowerEngine::on_tick(double dt_seconds) {
    if (!natives_resolved_) {
        resolve_natives();
        if (!natives_resolved_) return;
    }

    // Lock-free fast checks: only touch mtx_ when toast, pending hint, or config generation changed!
    if (toast_active_.load(std::memory_order_relaxed) || pending_hint_atomic_.load(std::memory_order_acquire)) {
        char hint_to_show[144]{};
        bool has_hint = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (toast_timer_s_ > 0.0) {
                toast_timer_s_ -= dt_seconds;
                if (toast_timer_s_ <= 0.0) {
                    toast_timer_s_ = 0.0;
                    toast_text_[0] = '\0';
                    toast_active_.store(false, std::memory_order_relaxed);
                }
            }
            if (pending_hint_atomic_.exchange(false, std::memory_order_acq_rel)) {
                std::memcpy(hint_to_show, pending_hint_body_, sizeof(hint_to_show));
                has_hint = true;
            }
        }
        if (has_hint) {
            show_hint("VIInversePower", hint_to_show);
        }
    }

    uint32_t gen = cfg_gen_.load(std::memory_order_acquire);
    if (gen != tick_cached_gen_) {
        std::lock_guard<std::mutex> lk(mtx_);
        tick_cached_tuning_  = resolve_active_tuning_locked();
        tick_cached_profile_ = cfg_.active_profile;
        tick_cached_gen_     = gen;
    }

    const bool enabled_now = cfg_enabled_atomic_.load(std::memory_order_relaxed);
    const bool ui_open     = ui_open_atomic_.load(std::memory_order_relaxed);
    const bool mini_hud    = mini_hud_atomic_.load(std::memory_order_relaxed);

    // 1. On-foot fast path (2 natives total when not in any vehicle!)
    vise::NativeHandle ped{};
    vise::NativeHandle veh{};
    bool valid_driver_veh = false;

    if (nat_player_ped(ped) && nat_vehicle_using(ped, veh)) {
        bool same_veh = (veh == active_veh_);
        if (same_veh && (++seat_verify_counter_ < 30u)) {
            valid_driver_veh = nat_entity_exists(veh);
        } else {
            seat_verify_counter_ = 0;
            if (nat_entity_exists(veh) && nat_is_vehicle(veh)) {
                vise::NativeHandle driver{};
                if (h_get_ped_in_seat_ == 0 || (nat_ped_in_seat(veh, -1, driver) && driver == ped)) {
                    valid_driver_veh = true;
                }
            }
        }
    }

    if (!valid_driver_veh) {
        if (active_veh_.valid()) {
            reset_active_vehicle_to_stock();
            std::lock_guard<std::mutex> lk(mtx_);
            active_veh_       = {};
            active_veh_model_ = 0;
            active_veh_class_ = -1;
            live_slip_deg_    = 0.0f;
            live_speed_kmh_   = 0.0f;
            live_yaw_rps_     = 0.0f;
            live_steer_deg_   = 0.0f;
            live_throttle_    = 0.0f;
            live_kick_        = 0.0f;
        }
        return;
    }

    // Switched vehicles -> cleanly restore previous vehicle first and cache new metadata
    if (!(veh == active_veh_)) {
        reset_active_vehicle_to_stock();
        uint64_t mdl  = nat_entity_model(veh);
        int32_t  vcls = nat_vehicle_class(veh);
        float    vmax = nat_estimated_max_speed(veh);
        bool     has_ov = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            active_veh_          = veh;
            active_veh_model_    = mdl;
            active_veh_class_    = vcls;
            active_veh_max_mps_  = vmax;
            tick_cached_tuning_  = resolve_active_tuning_locked();
            tick_cached_profile_ = cfg_.active_profile;
            tick_cached_gen_     = cfg_gen_.load(std::memory_order_acquire);
            has_ov = (mdl != 0) &&
                     (cfg_.vehicle_overrides.count(mdl) > 0 ||
                      cfg_.vehicle_overrides.count(mdl & 0xFFFFFFFFull) > 0);
        }
        if (mdl != 0) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "Active vehicle model=0x%08llX class=%d est_top=%.0fkm/h (override=%s)",
                static_cast<unsigned long long>(mdl & 0xFFFFFFFFull),
                vcls, vmax * 3.6f, has_ov ? "yes" : "no");
            log(VISE_LOG_INFO, buf);
            if (has_ov) {
                char tmsg[96];
                std::snprintf(tmsg, sizeof(tmsg), "Loaded saved drift setup for 0x%08llX",
                    static_cast<unsigned long long>(mdl & 0xFFFFFFFFull));
                push_toast(tmsg, 2.4);
            }
        }
    }

    const DriftTuning& tuning = tick_cached_tuning_;

    if (!enabled_now || is_excluded_vehicle_class(active_veh_class_, tuning.affect_motorcycles)) {
        if (boost_applied_ || friction_applied_ || grip_reduced_) {
            reset_active_vehicle_to_stock();
        }
        return;
    }

    // 2. Read local speed vector FIRST so straight-line / parked ticks skip 10+ unneeded natives!
    vise::Vec3 local_vel{};
    if (!nat_speed_vector_local(veh, local_vel)) {
        return;
    }

    const float dt = static_cast<float>(dt_seconds);
    const float min_fwd_mps = tuning.min_forward_speed_kmh / 3.6f;

    // Handbrake tracking (cheap 1-2 native check)
    const bool hb_now = (local_vel.y >= min_fwd_mps || prev_handbrake_on_) ? nat_handbrake_on(veh) : false;
    if (hb_now && local_vel.y >= min_fwd_mps) {
        handbrake_armed_ = true;
    }
    if (!hb_now && prev_handbrake_on_ && handbrake_armed_) {
        if (tuning.kick_duration_s > 0.02f) {
            kick_timer_s_ = tuning.kick_duration_s;
        }
        handbrake_armed_ = false;
    } else if (!hb_now && local_vel.y < min_fwd_mps) {
        handbrake_armed_ = false;
    }
    prev_handbrake_on_ = hb_now;

    if (kick_timer_s_ > 0.0f) {
        kick_timer_s_ = std::max(0.0f, kick_timer_s_ - dt);
    }
    const float kick_factor = (tuning.kick_duration_s > 0.02f)
        ? clampf(kick_timer_s_ / tuning.kick_duration_s, 0.0f, 1.0f)
        : 0.0f;

    // Straight-line / parked short-circuit (~65-70% fewer native calls during normal driving!)
    const bool straight_idle = (local_vel.y < min_fwd_mps || std::fabs(local_vel.x) < 0.28f)
                               && !boost_applied_ && !friction_applied_ && !grip_reduced_
                               && (kick_factor <= 0.01f) && !ui_open;
    if (straight_idle) {
        mini_hud_visible_.store(false, std::memory_order_relaxed);
        return;
    }

    if (!nat_engine_running(veh)) {
        if (boost_applied_ || friction_applied_ || grip_reduced_) {
            reset_active_vehicle_to_stock();
        }
        return;
    }

    // 3. Full physics sampling (only when sliding, kicking, ramping down, or live UI open)
    vise::Vec3 rot_vel{};
    nat_rotation_velocity(veh, rot_vel);

    DriftEvalInput in{};
    in.local_vx_mps          = local_vel.x;
    in.local_vy_mps          = local_vel.y;
    in.yaw_rate_rps          = rot_vel.z;
    in.steer_angle_rad       = nat_steering_angle(veh);
    in.kick_factor           = kick_factor;
    in.vehicle_max_speed_mps = active_veh_max_mps_;
    in.on_all_wheels         = tuning.require_all_wheels ? nat_on_all_wheels(veh) : true;
    in.handbrake_on          = hb_now;

    float t1 = nat_control_normal(0, kInputVehAccelerate);
    float t2 = nat_control_normal(0, kInputVehCarAccelerate);
    in.throttle = std::max(t1, t2);

    float b1 = nat_control_normal(0, kInputVehBrake);
    float b2 = nat_control_normal(0, kInputVehCarBrake);
    in.brake = std::max(b1, b2);

    DriftEvalOutput ev = evaluate_inverse_power(tuning, true, in);

    // 4. Frame-rate-independent exponential smoothing
    const float rate_t = (ev.target_torque >= cur_torque_) ? tuning.ramp_up_rate : tuning.ramp_down_rate;
    cur_torque_ += (ev.target_torque - cur_torque_) * (1.0f - std::exp(-rate_t * dt));

    const float rate_p = (ev.target_power_pct >= cur_power_pct_) ? tuning.ramp_up_rate : tuning.ramp_down_rate;
    cur_power_pct_ += (ev.target_power_pct - cur_power_pct_) * (1.0f - std::exp(-rate_p * dt));

    const float rate_f = (ev.target_friction < cur_friction_) ? (tuning.ramp_up_rate * 0.9f) : (tuning.ramp_down_rate * 1.15f);
    cur_friction_ += (ev.target_friction - cur_friction_) * (1.0f - std::exp(-rate_f * dt));

    if (cur_torque_ < 1.005f && ev.target_torque <= 1.001f) cur_torque_ = 1.0f;
    if (cur_power_pct_ < 0.25f && ev.target_power_pct <= 0.1f) cur_power_pct_ = 0.0f;
    if (cur_friction_ > 0.992f && ev.target_friction >= 0.995f) cur_friction_ = 1.0f;

    // Apply torque (RAGE resets cheat power each frame, so apply while active) & delta-filtered power/friction
    const bool active_now = (cur_torque_ > 1.001f) || (cur_power_pct_ > 0.1f);
    if (active_now) {
        nat_set_torque_mult(veh, cur_torque_);
        if (tuning.max_power_boost_pct > 0.01f && std::fabs(cur_power_pct_ - last_sent_power_) > 0.25f) {
            nat_set_top_speed_pct(veh, cur_power_pct_);
            last_sent_power_ = cur_power_pct_;
        }
        boost_applied_ = true;
    } else if (boost_applied_) {
        nat_set_torque_mult(veh, 1.0f);
        if (last_sent_power_ > 0.01f) {
            nat_set_top_speed_pct(veh, 0.0f);
            last_sent_power_ = 0.0f;
        }
        boost_applied_ = false;
    }

    if (cur_friction_ < 0.992f) {
        if (!friction_applied_ || std::fabs(cur_friction_ - last_sent_friction_) > 0.004f) {
            nat_set_friction_override(veh, cur_friction_);
            last_sent_friction_ = cur_friction_;
        }
        friction_applied_ = true;
    } else if (friction_applied_) {
        nat_set_friction_override(veh, -1.0f);
        last_sent_friction_ = -1.0f;
        friction_applied_   = false;
    }

    if (ev.want_reduce_grip != grip_reduced_) {
        nat_set_reduce_grip(veh, ev.want_reduce_grip);
        grip_reduced_ = ev.want_reduce_grip;
    }

    // Only lock mtx_ to publish live telemetry when the menu or active Mini Drift HUD actually displays it!
    const bool show_mini_now = mini_hud && !ui_open && (ev.slip_angle_deg >= 3.0f || active_now || kick_factor > 0.05f);
    mini_hud_visible_.store(show_mini_now, std::memory_order_relaxed);

    if (ui_open || show_mini_now) {
        std::lock_guard<std::mutex> lk(mtx_);
        live_slip_deg_   = ev.slip_angle_deg;
        live_speed_kmh_  = ev.speed_kmh;
        live_yaw_rps_    = in.yaw_rate_rps;
        live_steer_deg_  = in.steer_angle_rad * kRadToDeg;
        live_throttle_   = in.throttle;
        live_kick_       = kick_factor;
        live_yaw_damp_   = ev.yaw_damping_factor;
        live_cs_factor_  = ev.countersteer_factor;
        live_auto_scale_ = ev.auto_speed_scale;
    }

    if (debug_log_atomic_.load(std::memory_order_relaxed) && (active_now || friction_applied_)) {
        debug_log_accum_s_ += dt_seconds;
        if (debug_log_accum_s_ >= 0.50) {
            debug_log_accum_s_ = 0.0;
            char buf[220];
            std::snprintf(buf, sizeof(buf),
                "[%s] ang=%.1fdeg spd=%.0fkm/h yaw=%.2frps str=%.1fdeg thr=%.2f kick=%.2f -> trq=%.2fx pwr=+%.0f%% fric=%.2f (yd=%.2f cs=%.2f)",
                profile_name(tick_cached_profile_),
                ev.slip_angle_deg, ev.speed_kmh, in.yaw_rate_rps, in.steer_angle_rad * kRadToDeg,
                in.throttle, kick_factor, cur_torque_, cur_power_pct_, cur_friction_,
                ev.yaw_damping_factor, ev.countersteer_factor);
            log(VISE_LOG_INFO, buf);
        }
    }
}

} // namespace invpower
