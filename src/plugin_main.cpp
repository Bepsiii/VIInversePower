#include <vise.hpp>
#include "inverse_power.hpp"
#include "ui_menu.hpp"
#include "external_overlay.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cmath>
#include <memory>
#include <string>

namespace {

HMODULE g_module = nullptr;

struct PluginState {
    const vise_host_api_v1*                       host = nullptr;
    std::unique_ptr<invpower::InversePowerEngine> engine;
    std::unique_ptr<invpower::UiMenu>             ui;
    std::unique_ptr<invpower::ExternalOverlay>    overlay;
    vise_handle_t                                 h_tick{};
    vise_handle_t                                 h_evt_reload{};
    vise_handle_t                                 h_evt_toggle{};
    vise_handle_t                                 h_evt_profile{};
    vise_handle_t                                 h_evt_menu{};
    uint64_t                                      tick_count = 0;
    bool                                          overlay_started = false;
};

PluginState* g_state = nullptr;

static std::string resolve_plugin_dir() {
    char path[MAX_PATH] = {};
    if (g_module && GetModuleFileNameA(g_module, path, MAX_PATH) > 0) {
        std::string full(path);
        size_t sep = full.find_last_of("\\/");
        if (sep != std::string::npos) {
            return full.substr(0, sep);
        }
    }
    return ".";
}

static void VISE_CALL cb_tick(void* user, double dt_seconds) {
    auto* st = static_cast<PluginState*>(user);
    if (!st || !st->engine || !st->ui) return;

    if (!std::isfinite(dt_seconds) || dt_seconds < 0.0) dt_seconds = 0.0;
    if (dt_seconds > 0.1) dt_seconds = 0.1;

    // 60-tick (~2s) boot-settle guard so GTA VI finishes spawning and VISE locks onto
    // its rich script-thread bridge before any vehicle natives or overlay threads start.
    ++st->tick_count;
    if (st->tick_count < 60) {
        return;
    }
    if (st->tick_count == 60) {
        if (st->host && st->host->log) {
            st->host->log(st->host->ctx, VISE_LOG_INFO,
                vise::view("[VIInversePower] World settled; v2.6 drift physics & Basic/Advanced Carbon Black overlay active"));
        }
        st->ui->start_pad_thread();
        if (st->overlay && !st->overlay_started) {
            st->overlay_started = true;
            st->overlay->start(st->host);
        }
    }

    st->engine->on_tick(dt_seconds);
    st->ui->tick_input(dt_seconds);
}

static void wake_ext_overlay_cb(void* ctx) {
    auto* ov = static_cast<invpower::ExternalOverlay*>(ctx);
    if (ov) ov->wake();
}

static void VISE_CALL cb_evt_reload(void* user, vise_str_view_t, vise_str_view_t) {
    auto* st = static_cast<PluginState*>(user);
    if (st && st->engine) st->engine->reload_config(true);
}

static void VISE_CALL cb_evt_toggle(void* user, vise_str_view_t, vise_str_view_t) {
    auto* st = static_cast<PluginState*>(user);
    if (st && st->engine) st->engine->toggle_enabled(true);
}

static void VISE_CALL cb_evt_profile(void* user, vise_str_view_t, vise_str_view_t) {
    auto* st = static_cast<PluginState*>(user);
    if (st && st->engine) st->engine->cycle_profile(true);
}

static void VISE_CALL cb_evt_menu(void* user, vise_str_view_t, vise_str_view_t) {
    auto* st = static_cast<PluginState*>(user);
    if (st && st->ui) st->ui->toggle_menu();
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info) return VISE_ERR_INVALID_ARG;
    if (host->abi_major != VISE_ABI_MAJOR || host->abi_minor < 1) {
        return VISE_ERR_ABI_MISMATCH;
    }

    info->size      = sizeof(vise_plugin_info_v1);
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = host->abi_minor;
    info->name      = vise::view("VIInversePower");
    info->version   = vise::view("2.6.0");
    info->author    = vise::view("Bepsi");

    auto* st = new PluginState();
    st->host    = host;
    st->engine  = std::make_unique<invpower::InversePowerEngine>();
    st->ui      = std::make_unique<invpower::UiMenu>(*st->engine);
    st->overlay = std::make_unique<invpower::ExternalOverlay>(*st->ui);

    st->engine->init(host, resolve_plugin_dir());
    st->ui->sync_from_engine();
    st->ui->set_wake_callback(&wake_ext_overlay_cb, st->overlay.get());

    // Frame-Gen-safe plugin: registers tick + events (ZERO register_hud / DX12 Present hooks;
    // keyboard input is handled cleanly by ExternalOverlay's multi-plugin WH_KEYBOARD_LL hook!)
    if (host->register_tick) {
        host->register_tick(host->ctx, &cb_tick, st, &st->h_tick);
    }
    if (host->abi_minor >= 3 && host->subscribe_event) {
        host->subscribe_event(host->ctx, vise::view("viinversepower:reload"),  &cb_evt_reload,  st, &st->h_evt_reload);
        host->subscribe_event(host->ctx, vise::view("viinversepower:toggle"),  &cb_evt_toggle,  st, &st->h_evt_toggle);
        host->subscribe_event(host->ctx, vise::view("viinversepower:profile"), &cb_evt_profile, st, &st->h_evt_profile);
        host->subscribe_event(host->ctx, vise::view("viinversepower:menu"),    &cb_evt_menu,    st, &st->h_evt_menu);
    }

    g_state = st;

    if (host->log) {
        std::string msg = "[VIInversePower] Loaded v2.6.0 by Bepsi (Basic/Advanced external Frame-Gen-safe overlay; DualSense HID/GameInput ready; inspired by InversePower, not affiliated with ikt) - " +
            invpower::format_hotkey(st->engine->menu_key()) + " (or " +
            invpower::format_pad_binding(st->engine->pad_menu_bind()) + ") open menu, " +
            invpower::format_hotkey(st->engine->toggle_key()) + " toggle";
        host->log(host->ctx, VISE_LOG_INFO, vise::view(msg));
    }
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    PluginState* st = g_state;
    g_state = nullptr;
    if (!st) return;

    if (host) {
        if (host->unregister_tick && vise_handle_valid(st->h_tick)) {
            host->unregister_tick(host->ctx, st->h_tick);
        }
        if (host->abi_minor >= 3 && host->unsubscribe_event) {
            if (vise_handle_valid(st->h_evt_reload))  host->unsubscribe_event(host->ctx, st->h_evt_reload);
            if (vise_handle_valid(st->h_evt_toggle))  host->unsubscribe_event(host->ctx, st->h_evt_toggle);
            if (vise_handle_valid(st->h_evt_profile)) host->unsubscribe_event(host->ctx, st->h_evt_profile);
            if (vise_handle_valid(st->h_evt_menu))    host->unsubscribe_event(host->ctx, st->h_evt_menu);
        }
    }

    if (st->ui)      st->ui->set_wake_callback(nullptr, nullptr);
    if (st->overlay) st->overlay->shutdown();
    if (st->ui)      st->ui->shutdown();
    if (st->engine)  st->engine->shutdown();
    delete st;
}
