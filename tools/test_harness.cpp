#include <vise.hpp>
#include <windows.h>

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static vise_tick_fn  g_tick = nullptr; void* g_tick_u = nullptr;
static vise_event_fn g_evt_reload  = nullptr; void* g_evt_reload_u  = nullptr;
static vise_event_fn g_evt_toggle  = nullptr; void* g_evt_toggle_u  = nullptr;
static vise_event_fn g_evt_profile = nullptr; void* g_evt_profile_u = nullptr;
static vise_event_fn g_evt_menu    = nullptr; void* g_evt_menu_u    = nullptr;

// Mock vehicle physics state driven by test scenarios
static float g_vx = 0.0f, g_vy = 15.0f, g_vz = 0.0f;
static float g_yaw_rate = 0.0f;
static float g_steer_rad = 0.0f;
static float g_throttle = 1.0f, g_brake = 0.0f;
static bool  g_handbrake = false;
static float g_est_max_mps = 64.5f; // Real GTA VI sedan est_top (~232 km/h from vise.log!)

static float g_last_torque   = 1.0f;
static float g_last_power    = 0.0f;
static float g_last_friction = -1.0f;
static bool  g_last_grip     = false;
static int   g_torque_calls  = 0;

enum : uint64_t {
    H_PLAYER_PED = 1,
    H_VEH_USING,
    H_EXISTS,
    H_IS_VEH,
    H_MODEL,
    H_PED_IN_SEAT,
    H_ENG_RUN,
    H_ALL_WHEELS,
    H_VEH_CLASS,
    H_EST_MAX_SPD,
    H_HANDBRAKE,
    H_STEER_ANG,
    H_SPEED_VEC,
    H_ROT_VEL,
    H_CTRL_NORM,
    H_CTRL_PRESSED,
    H_DISABLE_CTRL,
    H_SET_POWER,
    H_MOD_TOP_SPD,
    H_SET_FRICTION,
    H_RED_GRIP,
    H_SHOW_HINT,
};

static void VISE_CALL mock_log(void*, vise_log_level_t lvl, vise_str_view_t msg) {
    std::printf("  [LOG lvl=%d] %.*s\n", (int)lvl, (int)msg.len, msg.data);
}
static vise_status_t VISE_CALL mock_reg_tick(void*, vise_tick_fn fn, void* u, vise_handle_t* h) {
    g_tick = fn; g_tick_u = u; h->id = 1; h->generation = 1; return VISE_OK;
}
static vise_status_t VISE_CALL mock_unreg(void*, vise_handle_t) { return VISE_OK; }
static vise_status_t VISE_CALL mock_sub_evt(void*, vise_str_view_t name, vise_event_fn fn, void* u, vise_handle_t* h) {
    std::string n(name.data, name.len);
    if (n == "viinversepower:reload")  { g_evt_reload  = fn; g_evt_reload_u  = u; }
    if (n == "viinversepower:toggle")  { g_evt_toggle  = fn; g_evt_toggle_u  = u; }
    if (n == "viinversepower:profile") { g_evt_profile = fn; g_evt_profile_u = u; }
    if (n == "viinversepower:menu")    { g_evt_menu    = fn; g_evt_menu_u    = u; }
    h->id = 2; h->generation = 1; return VISE_OK;
}
static vise_status_t VISE_CALL mock_resolve(void*, vise_str_view_t name, uint64_t* out) {
    std::string n(name.data, name.len);
    if      (n == "PLAYER::PLAYER_PED_ID")                     *out = H_PLAYER_PED;
    else if (n == "PED::GET_VEHICLE_PED_IS_USING")             *out = H_VEH_USING;
    else if (n == "ENTITY::DOES_ENTITY_EXIST")                 *out = H_EXISTS;
    else if (n == "ENTITY::IS_ENTITY_A_VEHICLE")               *out = H_IS_VEH;
    else if (n == "ENTITY::GET_ENTITY_MODEL")                  *out = H_MODEL;
    else if (n == "VEHICLE::GET_PED_IN_VEHICLE_SEAT")          *out = H_PED_IN_SEAT;
    else if (n == "VEHICLE::GET_IS_VEHICLE_ENGINE_RUNNING")    *out = H_ENG_RUN;
    else if (n == "VEHICLE::IS_VEHICLE_ON_ALL_WHEELS")         *out = H_ALL_WHEELS;
    else if (n == "VEHICLE::GET_VEHICLE_CLASS")                *out = H_VEH_CLASS;
    else if (n == "VEHICLE::GET_VEHICLE_ESTIMATED_MAX_SPEED")  *out = H_EST_MAX_SPD;
    else if (n == "VEHICLE::_IS_VEHICLE_HANDBRAKE_ON")         *out = H_HANDBRAKE;
    else if (n == "VEHICLE::_GET_VEHICLE_STEERING_ANGLE")      *out = H_STEER_ANG;
    else if (n == "ENTITY::GET_ENTITY_SPEED_VECTOR")           *out = H_SPEED_VEC;
    else if (n == "ENTITY::GET_ENTITY_ROTATION_VELOCITY")      *out = H_ROT_VEL;
    else if (n == "PAD::GET_CONTROL_NORMAL")                   *out = H_CTRL_NORM;
    else if (n == "PAD::IS_CONTROL_PRESSED")                   *out = H_CTRL_PRESSED;
    else if (n == "PAD::DISABLE_CONTROL_ACTION")               *out = H_DISABLE_CTRL;
    else if (n == "VEHICLE::SET_VEHICLE_CHEAT_POWER_INCREASE") *out = H_SET_POWER;
    else if (n == "VEHICLE::MODIFY_VEHICLE_TOP_SPEED")         *out = H_MOD_TOP_SPD;
    else if (n == "VEHICLE::SET_VEHICLE_FRICTION_OVERRIDE")    *out = H_SET_FRICTION;
    else if (n == "VEHICLE::SET_VEHICLE_REDUCE_GRIP")          *out = H_RED_GRIP;
    else if (n == "VISE::_SHOW_HINT")                          *out = H_SHOW_HINT;
    else { *out = 0; return VISE_ERR_NOT_FOUND; }
    return VISE_OK;
}
static vise_status_t VISE_CALL mock_invoke(void*, uint64_t h, vise_native_ctx_v1* ctx) {
    ctx->return_count = 0;
    auto ret_h   = [&](uint64_t lo, uint64_t hi) { ctx->returns[0] = lo; ctx->returns[1] = hi; ctx->return_count = 2; };
    auto ret_b   = [&](bool b) { ctx->returns[0] = b ? 1 : 0; ctx->return_count = 1; };
    auto ret_f   = [&](float f) { ctx->returns[0] = std::bit_cast<uint32_t>(f); ctx->return_count = 1; };
    auto ret_v3  = [&](float x, float y, float z) {
        ctx->returns[0] = static_cast<uint64_t>(std::bit_cast<uint32_t>(x)) |
                          (static_cast<uint64_t>(std::bit_cast<uint32_t>(y)) << 32);
        ctx->returns[1] = static_cast<uint64_t>(std::bit_cast<uint32_t>(z));
        ctx->return_count = 2;
    };
    auto arg_f   = [&](int i) { return std::bit_cast<float>(static_cast<uint32_t>(ctx->args[i] & 0xFFFFFFFFu)); };

    switch (h) {
    case H_PLAYER_PED:  ret_h(0x1111, 0x2222); break;
    case H_VEH_USING:   ret_h(0x3333, 0x4444); break;
    case H_EXISTS:      ret_b(true); break;
    case H_IS_VEH:      ret_b(true); break;
    case H_MODEL:       ctx->returns[0] = 0x5D528CAEull; ctx->return_count = 1; break;
    case H_PED_IN_SEAT: ret_h(0x1111, 0x2222); break;
    case H_ENG_RUN:     ret_b(true); break;
    case H_ALL_WHEELS:  ret_b(true); break;
    case H_VEH_CLASS:   ctx->returns[0] = 1; ctx->return_count = 1; break;
    case H_EST_MAX_SPD: ret_f(g_est_max_mps); break;
    case H_HANDBRAKE:   ret_b(g_handbrake); break;
    case H_STEER_ANG:   ret_f(g_steer_rad); break;
    case H_SPEED_VEC:   ret_v3(g_vx, g_vy, g_vz); break;
    case H_ROT_VEL:     ret_v3(0.0f, 0.0f, g_yaw_rate); break;
    case H_CTRL_NORM: {
        uint32_t act = static_cast<uint32_t>(ctx->args[1] & 0xFFFFFFFFu);
        if (act == 0x5B9FD4E2u || act == 0xB9F544B0u) ret_f(g_throttle);
        else ret_f(g_brake);
        break;
    }
    case H_CTRL_PRESSED: ret_b(g_handbrake); break;
    case H_DISABLE_CTRL: break;
    case H_SET_POWER:    g_last_torque   = arg_f(2); ++g_torque_calls; break;
    case H_MOD_TOP_SPD:  g_last_power    = arg_f(2); break;
    case H_SET_FRICTION: g_last_friction = arg_f(2); break;
    case H_RED_GRIP:     g_last_grip     = (ctx->args[2] != 0); break;
    case H_SHOW_HINT:    ctx->returns[0] = 1; ctx->return_count = 1; break;
    }
    return VISE_OK;
}

static void step_ticks(int n) {
    for (int i = 0; i < n; ++i) g_tick(g_tick_u, 1.0 / 30.0);
}

int main(int argc, char** argv) {
    const char* asi_path = (argc > 1) ? argv[1] : "build\\VIInversePower.asi";
    HMODULE mod = LoadLibraryA(asi_path);
    if (!mod) { std::printf("FAIL: LoadLibraryA err=%lu\n", GetLastError()); return 1; }

    auto p_init = reinterpret_cast<vise_plugin_entry_fn>(GetProcAddress(mod, "vise_plugin_init"));
    auto p_shut = reinterpret_cast<vise_plugin_shutdown_fn>(GetProcAddress(mod, "vise_plugin_shutdown"));
    if (!p_init || !p_shut) { std::printf("FAIL: missing exports\n"); return 2; }

    vise_host_api_v1 host{};
    host.size                = sizeof(host);
    host.abi_major           = VISE_ABI_MAJOR;
    host.abi_minor           = VISE_ABI_MINOR;
    host.log                 = &mock_log;
    host.register_tick       = &mock_reg_tick;
    host.unregister_tick     = &mock_unreg;
    host.subscribe_event     = &mock_sub_evt;
    host.unsubscribe_event   = &mock_unreg;
    host.resolve_native_name = &mock_resolve;
    host.invoke_native       = &mock_invoke;

    vise_plugin_info_v1 info{};
    info.size = sizeof(info);
    if (p_init(&host, &info) != VISE_OK) { std::printf("FAIL: init failed\n"); return 3; }
    std::printf("OK: init name='%.*s' ver='%.*s' author='%.*s'\n",
        (int)info.name.len, info.name.data, (int)info.version.len, info.version.data, (int)info.author.len, info.author.data);

    // 1. Pass 60-tick boot settle (straight line: must stay 1.00x and stock friction -1.0)
    g_vx = 0.0f; g_vy = 15.0f; g_throttle = 1.0f; g_yaw_rate = 0.0f; g_steer_rad = 0.0f;
    step_ticks(75);
    std::printf("Scenario 1 (straight 54 km/h):           torque=%.2fx power=+%.1f%% fric=%.2f\n",
        g_last_torque, g_last_power, g_last_friction);
    if (std::fabs(g_last_torque - 1.0f) > 0.01f || g_last_friction > 0.0f) {
        std::printf("FAIL: straight line altered physics!\n"); return 4;
    }

    // 2. Low-speed 35 deg drift w/ counter-steer on 232 km/h GTA VI sedan -> strong torque + progressive grip softening
    g_vy = 10.2f; g_vx = 7.14f; g_throttle = 1.0f; g_steer_rad = -0.35f; g_yaw_rate = 0.5f;
    step_ticks(30);
    float drift_torque = g_last_torque;
    float drift_fric   = g_last_friction;
    std::printf("Scenario 2 (35deg drift + countersteer): torque=%.2fx power=+%.1f%% fric=%.2f\n",
        drift_torque, g_last_power, drift_fric);
    if (drift_torque < 2.60f || drift_fric <= 0.40f || drift_fric >= 0.98f) {
        std::printf("FAIL: drift torque or progressive friction out of range!\n"); return 5;
    }

    // 3. Spinout protection: 42deg drift whipping fast (2.6 rad/s)
    g_vy = 9.0f; g_vx = 8.1f; g_yaw_rate = 2.6f;
    step_ticks(30);
    float spin_torque = g_last_torque;
    float spin_fric   = g_last_friction;
    std::printf("Scenario 3 (42deg spinout 2.6 rad/s):    torque=%.2fx power=+%.1f%% fric=%.2f\n",
        spin_torque, g_last_power, spin_fric);
    if (spin_torque >= drift_torque * 0.85f || spin_fric <= drift_fric) {
        std::printf("FAIL: yaw-rate spinout damping did not catch over-rotation!\n"); return 6;
    }

    // 4. High-speed 35 deg slide (~185 km/h) -> negative speed feedback tapers down
    g_vy = 42.0f; g_vx = 29.4f; g_yaw_rate = 0.3f;
    step_ticks(30);
    float hi_spd_torque = g_last_torque;
    std::printf("Scenario 4 (35deg slide @ 185 km/h):     torque=%.2fx power=+%.1f%% fric=%.2f\n",
        hi_spd_torque, g_last_power, g_last_friction);
    if (hi_spd_torque >= drift_torque * 0.80f) {
        std::printf("FAIL: negative speed feedback did not taper!\n"); return 7;
    }

    // 5. Handbrake / clutch-kick initiation at 10 deg entry
    g_vy = 12.0f; g_vx = 2.1f; g_yaw_rate = 0.2f; g_steer_rad = 0.0f; g_throttle = 1.0f;
    g_handbrake = true;
    step_ticks(3);
    g_handbrake = false;
    step_ticks(4);
    float kick_torque = g_last_torque;
    std::printf("Scenario 5 (handbrake kick @ 10deg):     torque=%.2fx power=+%.1f%% fric=%.2f\n",
        kick_torque, g_last_power, g_last_friction);
    if (kick_torque < 1.55f) {
        std::printf("FAIL: handbrake initiation kick did not boost entry!\n"); return 8;
    }

    // 6. Lift off throttle -> must restore 1.00x torque AND reset friction to -1.0
    g_throttle = 0.0f;
    step_ticks(40);
    std::printf("Scenario 6 (lifted off throttle):        torque=%.2fx power=+%.1f%% fric=%.2f\n",
        g_last_torque, g_last_power, g_last_friction);
    if (std::fabs(g_last_torque - 1.0f) > 0.02f || g_last_friction > -0.5f) {
        std::printf("FAIL: did not restore stock torque (1.0) & friction (-1.0) on lift!\n"); return 9;
    }

    // 7. Cycle profiles to Heavy Sedan, open & close menu via event, reload, toggle, clean shutdown
    if (g_evt_menu) {
        g_evt_menu(g_evt_menu_u, vise::view("viinversepower:menu"), {});
        step_ticks(5);
        g_evt_menu(g_evt_menu_u, vise::view("viinversepower:menu"), {});
        step_ticks(8);
    }
    if (g_evt_profile) {
        g_evt_profile(g_evt_profile_u, vise::view("viinversepower:profile"), {}); // Street
        g_evt_profile(g_evt_profile_u, vise::view("viinversepower:profile"), {}); // Drift
        g_evt_profile(g_evt_profile_u, vise::view("viinversepower:profile"), {}); // Heavy Sedan
    }
    g_vy = 10.2f; g_vx = 7.14f; g_throttle = 1.0f; g_steer_rad = -0.35f; g_yaw_rate = 0.4f;
    step_ticks(30);
    std::printf("Scenario 7 (Heavy Sedan profile 35deg):  torque=%.2fx power=+%.1f%% fric=%.2f\n",
        g_last_torque, g_last_power, g_last_friction);
    if (g_last_torque <= drift_torque) {
        std::printf("FAIL: Heavy Sedan profile should provide stronger torque than Balanced!\n"); return 10;
    }

    if (g_evt_reload) g_evt_reload(g_evt_reload_u, vise::view("viinversepower:reload"), {});
    if (g_evt_toggle) g_evt_toggle(g_evt_toggle_u, vise::view("viinversepower:toggle"), {});
    step_ticks(5);
    p_shut(&host);
    FreeLibrary(mod);
    std::printf("OK: all 7 v2.1 drift physics + menu lifecycle tests passed (torque_calls=%d)\n", g_torque_calls);
    return 0;
}
