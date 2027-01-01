#pragma once

#include <vise.h>
#include "inverse_power.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace invpower {

class UiMenu {
public:
    explicit UiMenu(InversePowerEngine& engine);
    ~UiMenu();

    void start_pad_thread();
    void shutdown();

    void sync_from_engine();
    void set_wake_callback(void (*fn)(void*), void* ctx) noexcept {
        wake_fn_  = fn;
        wake_ctx_ = ctx;
    }

    void toggle_menu();
    bool is_open() const noexcept { return open_atomic_.load(std::memory_order_relaxed); }
    bool needs_render() const noexcept {
        return open_atomic_.load(std::memory_order_relaxed) ||
               engine_.has_active_toast() ||
               engine_.has_active_mini_hud();
    }

    void on_key(uint32_t vk_code, int32_t down, uint32_t modifiers);
    void tick_input(double dt_seconds);
    void render(const vise_draw_api_v1* draw);

private:
    enum class Tab : int {
        Profiles  = 0,
        Torque    = 1,
        Grip      = 2,
        LiveInfo  = 3,
        Settings  = 4,
        Count     = 5
    };

    enum class CaptureTarget : uint8_t {
        None    = 0,
        Menu    = 1,
        Toggle  = 2,
        Reload  = 3,
        PadMenu = 4
    };

    enum class Submenu : uint8_t {
        None            = 0,
        BasicDrift      = 1,
        AdvProfBuilt    = 2,
        AdvProfCar      = 3,
        AdvTorquePower  = 4,
        AdvTorqueAngle  = 5,
        AdvTorqueSpeed  = 6,
        AdvGripFric     = 7,
        AdvGripKick     = 8,
        AdvGripStab     = 9,
        AdvGripFilters  = 10,
        SettingsLook    = 11,
        SettingsBinds   = 12,
        SettingsBehav   = 13
    };

    void handle_action_up();
    void handle_action_down();
    void handle_action_adjust(int dir, bool fine, bool coarse);
    void handle_action_accept();
    void handle_action_back();
    void handle_action_reset_item();
    void handle_tab_delta(int delta);
    void handle_toggle_ui_mode();
    void enter_submenu(Submenu sub);
    void exit_submenu();
    void clamp_selection_to_interactive();

    void pad_thread_main();
    void process_gamepad_state(double dt_seconds, uint64_t packed);
    void wake_overlay() const noexcept {
        if (wake_fn_) wake_fn_(wake_ctx_);
    }

    InversePowerEngine& engine_;
    void (*wake_fn_)(void*) = nullptr;
    void*  wake_ctx_        = nullptr;
    mutable std::mutex  mtx_;

    bool              open_           = false;
    std::atomic<bool> open_atomic_{ false };
    Tab               tab_            = Tab::Profiles;
    int               basic_tab_      = 0; // 0 = Quick Drift, 1 = Settings
    Submenu           submenu_        = Submenu::None;
    int               parent_row_     = 0;
    int               selected_row_      = 0;
    CaptureTarget     capture_target_    = CaptureTarget::None;
    bool              pad_capture_armed_ = false;
    uint16_t          pad_capture_peak_  = 0;

    bool   held_left_    = false;
    bool   held_right_   = false;
    bool   held_up_      = false;
    bool   held_down_    = false;
    bool   mod_shift_    = false;
    bool   mod_ctrl_     = false;
    double repeat_timer_ = 0.0;
    double repeat_delay_ = 0.0;

    uint16_t prev_pad_btns_           = 0;
    uint16_t prev_nav_dirs_           = 0;
    double   pad_repeat_t_            = 0.0;
    double   lock_release_cooldown_s_ = 0.0;

    std::atomic<uint64_t>   pad_atomic_state_{ 0 };
    std::mutex              pad_stop_mtx_;
    std::condition_variable pad_cv_;
    bool                    pad_stop_    = false;
    bool                    pad_started_ = false;
    std::thread             pad_thread_;
};

} // namespace invpower
