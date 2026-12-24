#pragma once

#include <vise.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace invpower {

class UiMenu;

// Self-contained, Frame-Generation-safe transparent Direct2D + DirectWrite overlay.
//
// Draws VIInversePower's UiMenu::render() output via a layered WS_EX_TOPMOST |
// WS_EX_TRANSPARENT | WS_EX_NOACTIVATE window (UpdateLayeredWindow + ID2D1DCRenderTarget),
// creating ZERO D3D11/D3D12/DXGI devices and registering ZERO in-process Present hooks.
//
// Keeps VISE in "Frame generation safe mode" (FSR / DLSS-G / XeSS-FG / HDR10 untouched).
// Keyboard hotkeys & navigation use Win32 Raw Input (WM_INPUT / RIDEV_INPUTSINK) only
// while the host game window is foreground.
class ExternalOverlay {
public:
    explicit ExternalOverlay(UiMenu& menu);
    ~ExternalOverlay();

    void start(const vise_host_api_v1* host);
    void wake();
    void shutdown();

    bool is_running() const noexcept { return running_.load(std::memory_order_relaxed); }

private:
    void thread_main();

    UiMenu&                 menu_;
    const vise_host_api_v1* host_ = nullptr;

    std::mutex        mtx_;
    std::thread       thread_;
    std::atomic<bool> running_{ false };
    std::atomic<bool> stop_req_{ false };
    uint32_t          thread_id_ = 0;
};

} // namespace invpower
