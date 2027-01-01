#pragma once

#include <vise.hpp>
#include "config.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace invpower {

struct DriftEvalInput {
    float local_vx_mps          = 0.0f;  // lateral velocity in vehicle space (m/s)
    float local_vy_mps          = 0.0f;  // forward velocity in vehicle space (m/s)
    float yaw_rate_rps          = 0.0f;  // z angular velocity (rad/s)
    float steer_angle_rad       = 0.0f;  // front wheel steering angle (rad)
    float throttle              = 0.0f;  // 0.0..1.0
    float brake                 = 0.0f;  // 0.0..1.0
    float kick_factor           = 0.0f;  // 0.0..1.0 decaying handbrake/clutch-kick initiation window
    float vehicle_max_speed_mps = 66.0f; // GTA VI GET_VEHICLE_ESTIMATED_MAX_SPEED (~64-66 m/s for sedans)
    bool  on_all_wheels         = true;
    bool  handbrake_on          = false;
};

struct DriftEvalOutput {
    float slip_angle_deg         = 0.0f;
    float speed_kmh              = 0.0f;
    float angle_factor           = 0.0f;
    float speed_factor           = 0.0f;
    float yaw_damping_factor     = 1.0f;
    float countersteer_factor    = 1.0f;
    float auto_speed_scale       = 1.0f;
    float combined_factor        = 0.0f;
    float target_torque          = 1.0f;
    float target_power_pct       = 0.0f;
    float target_friction        = 1.0f; // 1.0 = stock, <1.0 = active SET_VEHICLE_FRICTION_OVERRIDE
    bool  want_friction_override = false;
    bool  want_reduce_grip       = false;
};

// Zero-allocation snapshot copied once per frame for the Direct2D menu & telemetry bars
struct UiTelemetrySnapshot {
    bool          enabled               = true;
    bool          advanced_mode         = false;
    bool          menu_pos_right        = false;
    DriftProfile  active_profile        = DriftProfile::Balanced;
    AccentColor   accent_color          = AccentColor::Cyan;
    bool          lock_controls         = true;
    bool          controls_locked       = false;
    bool          mini_hud              = false;
    bool          show_hints            = true;
    bool          debug_log_telemetry   = false;
    HotkeyBinding menu_key              = { 0xDD, MOD_CTRL };
    HotkeyBinding toggle_key            = { 0xDD, MOD_CTRL | MOD_SHIFT };
    HotkeyBinding reload_key            = { 0xDD, MOD_CTRL | MOD_ALT };
    PadBinding    pad_menu_bind         = { static_cast<uint16_t>(PAD_RB | PAD_DOWN) };

    bool          in_vehicle            = false;
    uint32_t      model_hash            = 0;
    int32_t       veh_class             = -1;
    float         est_top_kmh           = 0.0f;
    bool          has_car_override      = false;

    DriftTuning   tuning{};

    // Live physics telemetry
    float         slip_angle_deg        = 0.0f;
    float         speed_kmh             = 0.0f;
    float         yaw_rate_rps          = 0.0f;
    float         steer_angle_deg       = 0.0f;
    float         throttle              = 0.0f;
    float         kick_factor           = 0.0f;
    float         cur_torque            = 1.0f;
    float         cur_power_pct         = 0.0f;
    float         cur_friction          = 1.0f;
    float         yaw_damping_factor    = 1.0f;
    float         countersteer_factor   = 1.0f;
    float         auto_speed_scale      = 1.0f;

    char          toast_text[128]{};
    double        toast_timer_s         = 0.0;
};

// Pure deterministic v2.2 InversePower physics kernel
DriftEvalOutput evaluate_inverse_power(const DriftTuning& tuning, bool enabled, const DriftEvalInput& in) noexcept;

class InversePowerEngine {
public:
    InversePowerEngine() = default;

    bool init(const vise_host_api_v1* host, const std::string& plugin_dir);
    void shutdown();

    void on_tick(double dt_seconds);

    // Config / profile / menu mutations (thread-safe)
    void reload_config(bool notify);
    void toggle_enabled(bool notify);
    void set_enabled(bool enabled, bool notify);
    void set_profile(DriftProfile profile, bool notify);
    void cycle_profile(bool notify);
    void edit_active_tuning(const std::function<void(DriftTuning&)>& fn);
    void save_config_to_ini(bool notify);
    void save_vehicle_override(bool notify);
    void clear_vehicle_override(bool notify);
    void set_lock_controls(bool lock);
    void set_mini_hud(bool enabled);
    void set_show_hints(bool show);
    void set_debug_telemetry(bool dbg);
    void set_accent_color(AccentColor c);
    void cycle_accent_color(int dir);
    bool advanced_mode() const noexcept { return advanced_mode_atomic_.load(std::memory_order_relaxed); }
    void set_advanced_mode(bool adv);
    void toggle_advanced_mode();
    bool menu_pos_right() const noexcept { return menu_pos_right_atomic_.load(std::memory_order_relaxed); }
    void set_menu_pos_right(bool right);
    void toggle_menu_pos();
    int  last_tab() const noexcept { return last_tab_atomic_.load(std::memory_order_relaxed); }
    int  last_basic_tab() const noexcept { return last_basic_tab_atomic_.load(std::memory_order_relaxed); }
    void set_last_tabs(int adv_tab, int basic_tab);
    void set_menu_key(HotkeyBinding b);
    void set_toggle_key(HotkeyBinding b);
    void set_reload_key(HotkeyBinding b);
    void set_pad_menu_bind(PadBinding b);
    void cycle_pad_menu_bind(int dir);
    void push_toast(const std::string& text, double duration_s = 2.4);

    // Lock-free fast-path readers for UI, overlay & tick threads
    uint64_t      target_image_base() const noexcept   { return target_image_base_; }
    bool          has_active_toast() const noexcept    { return toast_active_.load(std::memory_order_relaxed); }
    bool          has_active_mini_hud() const noexcept { return mini_hud_visible_.load(std::memory_order_relaxed); }
    bool          lock_controls() const noexcept       { return lock_controls_atomic_.load(std::memory_order_relaxed); }
    bool          is_other_vise_menu_open() const;
    void          set_ui_open_hint(bool open) noexcept { ui_open_atomic_.store(open, std::memory_order_relaxed); }
    uint16_t      pad_menu_bind_mask() const noexcept  { return pad_bind_atomic_.load(std::memory_order_relaxed); }
    HotkeyBinding menu_key() const;
    HotkeyBinding toggle_key() const;
    HotkeyBinding reload_key() const;
    PadBinding    pad_menu_bind() const;

    UiTelemetrySnapshot snapshot_for_ui() const;

    // Called from script tick thread to lock/unlock non-camera gameplay controls while menu is open
    void set_game_controls_locked(bool locked);

private:
    void        resolve_natives();
    void        resolve_input_lock_exports();
    void        block_game_controls_frame();
    DriftTuning resolve_active_tuning_locked() const;
    void        reset_active_vehicle_to_stock();
    void        show_hint(const char* title, const char* body, float seconds = 2.6f);
    void        log(vise_log_level_t lvl, const std::string& msg) const;

    // Native wrappers
    bool     nat_player_ped(vise::NativeHandle& out);
    bool     nat_vehicle_using(vise::NativeHandle ped, vise::NativeHandle& out);
    bool     nat_entity_exists(vise::NativeHandle h);
    bool     nat_is_vehicle(vise::NativeHandle h);
    uint64_t nat_entity_model(vise::NativeHandle h);
    bool     nat_ped_in_seat(vise::NativeHandle veh, int32_t seat, vise::NativeHandle& out);
    bool     nat_engine_running(vise::NativeHandle veh);
    bool     nat_on_all_wheels(vise::NativeHandle veh);
    int32_t  nat_vehicle_class(vise::NativeHandle veh);
    float    nat_estimated_max_speed(vise::NativeHandle veh);
    bool     nat_handbrake_on(vise::NativeHandle veh);
    float    nat_steering_angle(vise::NativeHandle veh);
    bool     nat_speed_vector_local(vise::NativeHandle veh, vise::Vec3& out);
    bool     nat_rotation_velocity(vise::NativeHandle veh, vise::Vec3& out);
    float    nat_control_normal(int32_t group, uint32_t hash);
    bool     nat_control_pressed(int32_t group, uint32_t hash);
    void     nat_disable_control(int32_t group, uint32_t hash);
    void     nat_set_torque_mult(vise::NativeHandle veh, float mult);
    void     nat_set_top_speed_pct(vise::NativeHandle veh, float pct);
    void     nat_set_friction_override(vise::NativeHandle veh, float friction);
    void     nat_set_reduce_grip(vise::NativeHandle veh, bool enabled);

    const vise_host_api_v1* host_ = nullptr;
    uint64_t                target_image_base_ = 0;
    std::string             config_path_;

    mutable std::mutex mtx_;
    Config             cfg_{};

    // Lock-free atomics so normal cruising ticks take ZERO mutex locks!
    std::atomic<uint32_t> cfg_gen_{ 1 };
    std::atomic<bool>     cfg_enabled_atomic_{ true };
    std::atomic<bool>     advanced_mode_atomic_{ false };
    std::atomic<bool>     menu_pos_right_atomic_{ false };
    std::atomic<int>      last_tab_atomic_{ 0 };
    std::atomic<int>      last_basic_tab_atomic_{ 0 };
    std::atomic<bool>     lock_controls_atomic_{ true };
    std::atomic<bool>     mini_hud_atomic_{ false };
    std::atomic<bool>     mini_hud_visible_{ false };
    std::atomic<bool>     debug_log_atomic_{ false };
    std::atomic<bool>     ui_open_atomic_{ false };
    std::atomic<bool>     controls_locked_{ false };
    std::atomic<bool>     toast_active_{ false };
    std::atomic<bool>     pending_hint_atomic_{ false };
    std::atomic<uint16_t> pad_bind_atomic_{ static_cast<uint16_t>(PAD_RB | PAD_DOWN) };

    // Script-tick local cached tuning (refreshed only when cfg_gen_ or vehicle changes)
    uint32_t     tick_cached_gen_     = 0;
    DriftProfile tick_cached_profile_ = DriftProfile::Balanced;
    DriftTuning  tick_cached_tuning_{};
    uint32_t     seat_verify_counter_ = 0;

    // Resolved GTA VI native hashes
    uint64_t h_player_ped_id_      = 0;
    uint64_t h_get_veh_using_      = 0;
    uint64_t h_does_entity_exist_  = 0;
    uint64_t h_is_entity_vehicle_  = 0;
    uint64_t h_get_entity_model_   = 0;
    uint64_t h_get_ped_in_seat_    = 0;
    uint64_t h_engine_running_     = 0;
    uint64_t h_on_all_wheels_      = 0;
    uint64_t h_veh_class_          = 0;
    uint64_t h_est_max_speed_      = 0;
    uint64_t h_handbrake_on_       = 0;
    uint64_t h_steering_angle_     = 0;
    uint64_t h_speed_vector_       = 0;
    uint64_t h_rot_velocity_       = 0;
    uint64_t h_control_normal_     = 0;
    uint64_t h_control_pressed_    = 0;
    uint64_t h_disable_control_    = 0;
    uint64_t h_set_cheat_power_    = 0;
    uint64_t h_modify_top_speed_   = 0;
    uint64_t h_set_friction_       = 0;
    uint64_t h_set_reduce_grip_    = 0;
    uint64_t h_show_hint_          = 0;
    bool     natives_resolved_     = false;

    // Dynamically resolved input-lock exports
    bool     input_lock_resolved_    = false;
    void*    fn_vise_set_menu_open_  = nullptr;
    void*    fn_vise_set_capture_    = nullptr;
    void*    fn_xinput_set_suppress_ = nullptr;
    void*    fn_xinput_get_suppress_ = nullptr;
    void*    fn_vh_block_input_      = nullptr;
    bool     we_set_menu_open_       = false;
    bool     we_set_input_capture_   = false;
    bool     we_set_xinput_suppress_ = false;

    // Active smoothed vehicle state (script tick thread)
    vise::NativeHandle active_veh_{};
    uint64_t           active_veh_model_     = 0;
    int32_t            active_veh_class_     = -1;
    float              active_veh_max_mps_   = 66.0f;
    bool               boost_applied_        = false;
    bool               friction_applied_     = false;
    bool               grip_reduced_         = false;
    float              cur_torque_           = 1.0f;
    float              cur_power_pct_        = 0.0f;
    float              cur_friction_         = 1.0f;
    float              last_sent_power_      = -999.0f;
    float              last_sent_friction_   = -999.0f;

    // Pending hint / toast (protected by mtx_)
    char               pending_hint_body_[144]{};
    char               toast_text_[128]{};
    double             toast_timer_s_        = 0.0;

    // Live telemetry cache for UI (updated only when UI or Mini HUD needs it)
    float              live_slip_deg_        = 0.0f;
    float              live_speed_kmh_       = 0.0f;
    float              live_yaw_rps_         = 0.0f;
    float              live_steer_deg_       = 0.0f;
    float              live_throttle_        = 0.0f;
    float              live_kick_            = 0.0f;
    float              live_yaw_damp_        = 1.0f;
    float              live_cs_factor_       = 1.0f;
    float              live_auto_scale_      = 1.0f;

    // Handbrake / clutch-kick initiation state
    bool               prev_handbrake_on_    = false;
    bool               handbrake_armed_      = false;
    float              kick_timer_s_         = 0.0f;

    double             debug_log_accum_s_    = 0.0;
};

} // namespace invpower
