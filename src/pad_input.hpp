#pragma once

// Unified 4-layer gamepad polling stack for GTA VI (VISE / VODKA / LMB):
//   1. XInput   (vise_xinput_get_raw_state / XInputGetState, 4 slots, 2.5s disconnected rescan)
//   2. SDL3     (SDL3.dll if loaded by runner, skipping VISE Virtual Controller)
//   3. Sony HID (Direct Windows HID reader for DualSense / DualSense Edge / DualShock 4 over USB & BT,
//                FILE_SHARE_READ | FILE_SHARE_WRITE + overlapped non-blocking I/O, zero extra threads)
//   4. GameInput (Target image PE IAT / larp_hal.dll fallback; safely skipped if native_input.dll loaded)
//
// Zero static DLL imports: hid.dll, setupapi.dll, ole32.dll, xinput*, and SDL3.dll are all resolved
// dynamically at runtime on the background pad polling thread.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <vector>

namespace pad_input {

// Normalized gamepad button bitmask (matches XInput / VIStancer / VIInversePower PadBit)
constexpr uint16_t kUp    = 0x0001u;
constexpr uint16_t kDown  = 0x0002u;
constexpr uint16_t kLeft  = 0x0004u;
constexpr uint16_t kRight = 0x0008u;
constexpr uint16_t kStart = 0x0010u;
constexpr uint16_t kBack  = 0x0020u;
constexpr uint16_t kL3    = 0x0040u;
constexpr uint16_t kR3    = 0x0080u;
constexpr uint16_t kLB    = 0x0100u;
constexpr uint16_t kRB    = 0x0200u;
constexpr uint16_t kA     = 0x1000u;
constexpr uint16_t kB     = 0x2000u;
constexpr uint16_t kX     = 0x4000u;
constexpr uint16_t kY     = 0x8000u;

struct PollResult {
    uint16_t buttons = 0;
    uint16_t stick_d = 0;
    bool     fine    = false;
    bool     coarse  = false;
    bool     any_pad = false;

    uint64_t pack() const noexcept {
        return static_cast<uint64_t>(buttons)
             | (static_cast<uint64_t>(stick_d) << 16)
             | (fine    ? (1ull << 32) : 0ull)
             | (coarse  ? (1ull << 33) : 0ull)
             | (any_pad ? (1ull << 34) : 0ull);
    }
};

namespace detail {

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

// Dynamic Hid / SetupAPI typedefs (zero static imports)
using FnHidD_GetHidGuid            = void    (__stdcall*)(LPGUID);
using FnHidD_GetAttributes         = BOOLEAN (__stdcall*)(HANDLE, PHIDD_ATTRIBUTES);
using FnHidD_GetPreparsedData      = BOOLEAN (__stdcall*)(HANDLE, PHIDP_PREPARSED_DATA*);
using FnHidD_FreePreparsedData     = BOOLEAN (__stdcall*)(PHIDP_PREPARSED_DATA);
using FnHidP_GetCaps               = NTSTATUS(__stdcall*)(PHIDP_PREPARSED_DATA, PHIDP_CAPS);
using FnSetupDiGetClassDevsW       = HDEVINFO(WINAPI*)(const GUID*, PCWSTR, HWND, DWORD);
using FnSetupDiEnumDeviceInterfaces= BOOL    (WINAPI*)(HDEVINFO, PSP_DEVINFO_DATA, const GUID*, DWORD, PSP_DEVICE_INTERFACE_DATA);
using FnSetupDiGetDeviceInterfaceDetailW = BOOL (WINAPI*)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_W, DWORD, PDWORD, PSP_DEVINFO_DATA);
using FnSetupDiDestroyDeviceInfoList     = BOOL (WINAPI*)(HDEVINFO);

// Dynamic OLE32 typedefs for GameInput COM initialization on worker thread
using FnCoInitializeEx = HRESULT (WINAPI*)(LPVOID, DWORD);
using FnCoUninitialize = void    (WINAPI*)();

// GameInput ABI (verified against VISE core/include/vise/game_input_pad.hpp)
constexpr uint32_t kGameInputKindGamepad = 0x00040000u;

struct RawGameInputGamepad {
    uint32_t buttons;
    float    left_trigger;
    float    right_trigger;
    float    left_x;
    float    left_y;
    float    right_x;
    float    right_y;
};
static_assert(sizeof(RawGameInputGamepad) == 28, "GameInputGamepadState size mismatch");

struct ComObject {
    void** vtable;
};

using FnGameInputCreate = HRESULT (__stdcall*)(ComObject** out_input);
using FnComRelease      = ULONG   (__stdcall*)(ComObject* self);
using FnGiGetCurrentReading = HRESULT (__stdcall*)(
    ComObject* self, uint32_t kind, ComObject* device, ComObject** out_reading);
using FnGiReadingGetDevice  = void (__stdcall*)(ComObject* self, ComObject** out_device);
using FnGiReadingGetGamepad = bool (__stdcall*)(ComObject* self, RawGameInputGamepad* out_state);

struct SonyReportLayout {
    uint8_t report_id;
    uint8_t sticks_off;
    uint8_t triggers_off;
    uint8_t buttons_off;
    uint8_t min_len;
};

static inline bool is_sony_pad_pid(uint16_t pid, bool& out_dualsense) noexcept {
    switch (pid) {
        case 0x0CE6u: // DualSense
        case 0x0DF2u: // DualSense Edge
            out_dualsense = true;
            return true;
        case 0x05C4u: // DualShock 4 v1
        case 0x09CCu: // DualShock 4 v2
        case 0x0BA0u: // DualShock 4 USB Wireless Adapter
            out_dualsense = false;
            return true;
        default:
            return false;
    }
}

static inline bool wcs_contains_ci(const wchar_t* hay, const wchar_t* needle) noexcept {
    if (!hay || !needle || !*needle) return false;
    for (const wchar_t* p = hay; *p; ++p) {
        const wchar_t* a = p;
        const wchar_t* b = needle;
        while (*a && *b && std::towlower(*a) == std::towlower(*b)) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}

static inline bool str_ieq(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a++);
        unsigned char cb = static_cast<unsigned char>(*b++);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == '\0' && *b == '\0';
}

static inline bool ptr_readable(const void* p) noexcept {
    uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000ull && v < 0x00007FFFFFFFFFFFull;
}

static inline void decode_sony_report(
    const uint8_t* buf, DWORD len, bool is_dualsense, bool is_usb,
    uint16_t& out_btns, uint16_t& out_stick, bool& out_fine, bool& out_coarse, bool& out_valid) noexcept
{
    if (!buf || len < 10) return;

    const uint8_t id = buf[0];
    SonyReportLayout lay{};
    bool matched = false;

    if (is_dualsense && is_usb && id == 0x01u) {
        lay = { 0x01u, 1u, 5u, 8u, 11u };
        matched = true;
    } else if (is_dualsense && !is_usb && id == 0x31u) {
        lay = { 0x31u, 2u, 6u, 9u, 12u };
        matched = true;
    } else if (!is_dualsense && is_usb && id == 0x01u) {
        lay = { 0x01u, 1u, 8u, 5u, 10u };
        matched = true;
    } else if (!is_dualsense && !is_usb && id == 0x11u) {
        lay = { 0x11u, 3u, 10u, 7u, 12u };
        matched = true;
    } else if (!is_usb && id == 0x01u) {
        // Bluetooth simple report (both DualSense and DS4 before full report mode)
        lay = { 0x01u, 1u, 8u, 5u, 10u };
        matched = true;
    }

    if (!matched || len < lay.min_len) return;

    const uint8_t b0 = buf[lay.buttons_off];
    const uint8_t b1 = buf[lay.buttons_off + 1];

    uint16_t btns = 0;
    switch (b0 & 0x0Fu) {
        case 0: btns |= kUp;            break;
        case 1: btns |= kUp | kRight;   break;
        case 2: btns |= kRight;         break;
        case 3: btns |= kDown | kRight; break;
        case 4: btns |= kDown;          break;
        case 5: btns |= kDown | kLeft;  break;
        case 6: btns |= kLeft;          break;
        case 7: btns |= kUp | kLeft;    break;
        default: break;
    }
    if (b0 & 0x10u) btns |= kX;     // Square
    if (b0 & 0x20u) btns |= kA;     // Cross
    if (b0 & 0x40u) btns |= kB;     // Circle
    if (b0 & 0x80u) btns |= kY;     // Triangle

    if (b1 & 0x01u) btns |= kLB;    // L1
    if (b1 & 0x02u) btns |= kRB;    // R1
    if (b1 & 0x10u) btns |= kBack;  // Create / Share
    if (b1 & 0x20u) btns |= kStart; // Options
    if (b1 & 0x40u) btns |= kL3;    // L3
    if (b1 & 0x80u) btns |= kR3;    // R3

    const uint8_t lt = buf[lay.triggers_off];
    const uint8_t rt = buf[lay.triggers_off + 1];
    const bool fine   = (lt > 110u) || ((b1 & 0x04u) != 0);
    const bool coarse = (rt > 110u) || ((b1 & 0x08u) != 0);

    const int lx = static_cast<int>(buf[lay.sticks_off]) * 257 - 32768;
    const int ly = 32767 - static_cast<int>(buf[lay.sticks_off + 1]) * 257;
    uint16_t sd = 0;
    if (lx < -19000) sd |= kLeft;
    if (lx >  19000) sd |= kRight;
    if (ly >  19000) sd |= kUp;
    if (ly < -19000) sd |= kDown;

    out_btns   = btns;
    out_stick  = sd;
    out_fine   = fine;
    out_coarse = coarse;
    out_valid  = true;
}

static inline bool addr_in_native_input(const void* fn_ptr) noexcept {
    if (!fn_ptr) return false;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(fn_ptr), &mod) || !mod) {
        return false;
    }
    wchar_t path[MAX_PATH] = {};
    if (GetModuleFileNameW(mod, path, MAX_PATH) == 0) return false;
    return wcs_contains_ci(path, L"native_input.dll");
}

static inline FnGameInputCreate find_gameinput_in_iat(uint64_t image_base) noexcept {
    if (!image_base) return nullptr;
    const uint8_t* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(image_base));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0 || dir.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR)) return nullptr;

    const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);

    auto inspect_desc = [&](const IMAGE_IMPORT_DESCRIPTOR* d) -> FnGameInputCreate {
        if (!d || d->Name == 0 || d->FirstThunk == 0) return nullptr;
        const char* dll = reinterpret_cast<const char*>(base + d->Name);
        bool is_gi   = str_ieq(dll, "GameInput.dll");
        bool is_larp = str_ieq(dll, "larp_hal.dll");
        if (!is_gi && !is_larp) return nullptr;

        const auto* orig = reinterpret_cast<const IMAGE_THUNK_DATA64*>(
            base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        const auto* iat  = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + d->FirstThunk);

        for (size_t i = 0; i < 4096 && orig[i].u1.AddressOfData != 0; ++i) {
            bool match = false;
            if (IMAGE_SNAP_BY_ORDINAL64(orig[i].u1.Ordinal)) {
                uint16_t ord = static_cast<uint16_t>(IMAGE_ORDINAL64(orig[i].u1.Ordinal));
                if (is_gi && ord == 1u) match = true;
            } else {
                const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                    base + orig[i].u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), "GameInputCreate") == 0) {
                    match = true;
                }
            }
            if (match && ptr_readable(reinterpret_cast<const void*>(iat[i].u1.Function))) {
                return reinterpret_cast<FnGameInputCreate>(iat[i].u1.Function);
            }
        }
        return nullptr;
    };

    // Normal PE import directory layout
    if (desc->Name != 0) {
        const size_t max_descs = dir.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
        for (size_t i = 0; i < max_descs && desc[i].Name != 0; ++i) {
            if (auto fn = inspect_desc(&desc[i])) return fn;
        }
        return nullptr;
    }

    // larp-loader layout: descriptor 0 may be zeroed; scan backward from end of directory
    const size_t total = dir.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
    for (size_t i = total; i > 0; --i) {
        const auto* d = &desc[i - 1];
        if (d->Name == 0 && d->FirstThunk == 0) continue;
        if (auto fn = inspect_desc(d)) return fn;
    }
    return nullptr;
}

} // namespace detail

class PadPoller {
public:
    explicit PadPoller(uint64_t target_image_base = 0) noexcept
        : target_image_base_(target_image_base) {}

    ~PadPoller() {
        shutdown();
    }

    PadPoller(const PadPoller&) = delete;
    PadPoller& operator=(const PadPoller&) = delete;

    void init() {
        resolve_xinput();
        resolve_sony_hid_api();
        last_xinput_rescan_ = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        last_sdl_probe_     = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        last_sony_probe_    = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        last_gi_probe_      = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    }

    void shutdown() {
        for (auto& s : sony_slots_) {
            close_sony_slot(s);
        }
        if (gi_input_) {
            if (detail::ptr_readable(gi_input_) && detail::ptr_readable(gi_input_->vtable) &&
                detail::ptr_readable(gi_input_->vtable[2])) {
                auto fn_rel = reinterpret_cast<detail::FnComRelease>(gi_input_->vtable[2]);
                fn_rel(gi_input_);
            }
            gi_input_  = nullptr;
            gi_device_ = nullptr;
        }
        if (com_inited_ && fn_co_uninit_) {
            fn_co_uninit_();
            com_inited_ = false;
        }
        if (mod_ole32_) {
            FreeLibrary(mod_ole32_);
            mod_ole32_    = nullptr;
            fn_co_init_   = nullptr;
            fn_co_uninit_ = nullptr;
        }
        if (mod_setupapi_) {
            FreeLibrary(mod_setupapi_);
            mod_setupapi_ = nullptr;
        }
        if (mod_hid_) {
            FreeLibrary(mod_hid_);
            mod_hid_ = nullptr;
        }
    }

    PollResult poll() {
        const auto now = std::chrono::steady_clock::now();
        PollResult out{};

        // Layer 1: XInput
        poll_xinput(now, out);

        // Layer 2: SDL3 (if already loaded by VODKA / runner)
        poll_sdl3(now, out);

        // Layer 3: Direct Windows HID Sony DualSense / DualSense Edge / DS4 (USB & BT)
        // Always merged alongside XInput/SDL3 so a real DualSense works even if a virtual XInput
        // device occupies slot 0 OR if running under a runner without SDL3 (e.g. LMB).
        const bool sony_active = poll_sony_hid(now, out);

        // Layer 4: GameInput IAT / larp_hal.dll fallback (only when no real pad responded via Layers 1-3,
        // or if GameInput already locked onto a device while Sony HID is inactive).
        if (!sony_active && (!out.any_pad || gi_device_ != nullptr)) {
            poll_gameinput(now, out);
        }

        return out;
    }

private:
    static constexpr int kMaxSonySlots = 4;

    struct SonySlot {
        HANDLE     dev          = INVALID_HANDLE_VALUE;
        HANDLE     ev           = nullptr;
        OVERLAPPED ov{};
        bool       read_pending = false;
        bool       is_dualsense = false;
        bool       is_usb       = false;
        uint16_t   report_len   = 0;
        uint16_t   buttons      = 0;
        uint16_t   stick_d      = 0;
        bool       fine         = false;
        bool       coarse       = false;
        bool       has_report   = false;
        wchar_t    path[260]{};
        uint8_t    buf[512]{};
    };

    void resolve_xinput() {
        if (HMODULE mod = GetModuleHandleA("xinput1_4.dll")) {
            xinput_fn_ = reinterpret_cast<void*>(GetProcAddress(mod, "vise_xinput_get_raw_state"));
            if (!xinput_fn_) {
                xinput_fn_ = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
            }
        }
        if (!xinput_fn_) {
            HMODULE mod = GetModuleHandleA("xinput9_1_0.dll");
            if (!mod) mod = LoadLibraryExW(L"xinput9_1_0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (mod) {
                xinput_fn_ = reinterpret_cast<void*>(GetProcAddress(mod, "XInputGetState"));
            }
        }
    }

    void resolve_sony_hid_api() {
        mod_hid_      = LoadLibraryExW(L"hid.dll",      nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        mod_setupapi_ = LoadLibraryExW(L"setupapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod_hid_ || !mod_setupapi_) return;

        fn_hid_guid_      = reinterpret_cast<detail::FnHidD_GetHidGuid>(GetProcAddress(mod_hid_, "HidD_GetHidGuid"));
        fn_hid_attrs_     = reinterpret_cast<detail::FnHidD_GetAttributes>(GetProcAddress(mod_hid_, "HidD_GetAttributes"));
        fn_hid_get_pp_    = reinterpret_cast<detail::FnHidD_GetPreparsedData>(GetProcAddress(mod_hid_, "HidD_GetPreparsedData"));
        fn_hid_free_pp_   = reinterpret_cast<detail::FnHidD_FreePreparsedData>(GetProcAddress(mod_hid_, "HidD_FreePreparsedData"));
        fn_hid_caps_      = reinterpret_cast<detail::FnHidP_GetCaps>(GetProcAddress(mod_hid_, "HidP_GetCaps"));
        fn_sd_class_devs_ = reinterpret_cast<detail::FnSetupDiGetClassDevsW>(GetProcAddress(mod_setupapi_, "SetupDiGetClassDevsW"));
        fn_sd_enum_if_    = reinterpret_cast<detail::FnSetupDiEnumDeviceInterfaces>(GetProcAddress(mod_setupapi_, "SetupDiEnumDeviceInterfaces"));
        fn_sd_detail_     = reinterpret_cast<detail::FnSetupDiGetDeviceInterfaceDetailW>(GetProcAddress(mod_setupapi_, "SetupDiGetDeviceInterfaceDetailW"));
        fn_sd_destroy_    = reinterpret_cast<detail::FnSetupDiDestroyDeviceInfoList>(GetProcAddress(mod_setupapi_, "SetupDiDestroyDeviceInfoList"));

        sony_api_ok_ = fn_hid_guid_ && fn_hid_attrs_ && fn_hid_get_pp_ && fn_hid_free_pp_ &&
                       fn_hid_caps_ && fn_sd_class_devs_ && fn_sd_enum_if_ && fn_sd_detail_ && fn_sd_destroy_;
    }

    void close_sony_slot(SonySlot& s) noexcept {
        if (s.dev != INVALID_HANDLE_VALUE) {
            if (s.read_pending) {
                CancelIoEx(s.dev, &s.ov);
                DWORD dummy = 0;
                GetOverlappedResult(s.dev, &s.ov, &dummy, TRUE);
                s.read_pending = false;
            }
            CloseHandle(s.dev);
            s.dev = INVALID_HANDLE_VALUE;
        }
        if (s.ev) {
            CloseHandle(s.ev);
            s.ev = nullptr;
        }
        s.is_dualsense = false;
        s.is_usb       = false;
        s.report_len   = 0;
        s.buttons      = 0;
        s.stick_d      = 0;
        s.fine         = false;
        s.coarse       = false;
        s.has_report   = false;
        s.path[0]      = L'\0';
    }

    bool path_already_open(const wchar_t* path) const noexcept {
        for (const auto& s : sony_slots_) {
            if (s.dev != INVALID_HANDLE_VALUE && _wcsicmp(s.path, path) == 0) {
                return true;
            }
        }
        return false;
    }

    void scan_sony_devices() {
        if (!sony_api_ok_) return;

        int free_slots = 0;
        for (const auto& s : sony_slots_) {
            if (s.dev == INVALID_HANDLE_VALUE) ++free_slots;
        }
        if (free_slots == 0) return;

        GUID hid_guid{};
        fn_hid_guid_(&hid_guid);
        HDEVINFO devs = fn_sd_class_devs_(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (devs == INVALID_HANDLE_VALUE) return;

        SP_DEVICE_INTERFACE_DATA if_data{};
        if_data.cbSize = sizeof(if_data);
        std::vector<uint8_t> detail_buf;

        for (DWORD idx = 0; fn_sd_enum_if_(devs, nullptr, &hid_guid, idx, &if_data); ++idx) {
            DWORD req_size = 0;
            fn_sd_detail_(devs, &if_data, nullptr, 0, &req_size, nullptr);
            if (req_size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || req_size > 4096) continue;

            if (detail_buf.size() < req_size) detail_buf.resize(req_size);
            auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detail_buf.data());
            det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

            if (!fn_sd_detail_(devs, &if_data, det, req_size, nullptr, nullptr)) continue;
            if (!detail::wcs_contains_ci(det->DevicePath, L"054c")) continue;
            if (path_already_open(det->DevicePath)) continue;

            HANDLE h = CreateFileW(
                det->DevicePath,
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;

            HIDD_ATTRIBUTES attrs{};
            attrs.Size = sizeof(attrs);
            bool is_dualsense = false;
            bool ok = fn_hid_attrs_(h, &attrs) &&
                      attrs.VendorID == 0x054Cu &&
                      detail::is_sony_pad_pid(attrs.ProductID, is_dualsense);

            uint16_t report_len = 0;
            if (ok) {
                PHIDP_PREPARSED_DATA pp = nullptr;
                if (fn_hid_get_pp_(h, &pp) && pp) {
                    HIDP_CAPS caps{};
                    if (fn_hid_caps_(pp, &caps) == HIDP_STATUS_SUCCESS &&
                        caps.UsagePage == 0x01u && caps.Usage == 0x05u &&
                        caps.InputReportByteLength >= 10u && caps.InputReportByteLength <= 512u) {
                        report_len = caps.InputReportByteLength;
                    } else {
                        ok = false;
                    }
                    fn_hid_free_pp_(pp);
                } else {
                    ok = false;
                }
            }

            if (!ok) {
                CloseHandle(h);
                continue;
            }

            // Place into first free slot
            bool stored = false;
            for (auto& s : sony_slots_) {
                if (s.dev == INVALID_HANDLE_VALUE) {
                    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    if (!ev) break;
                    s.dev          = h;
                    s.ev           = ev;
                    s.ov           = {};
                    s.ov.hEvent    = ev;
                    s.read_pending = false;
                    s.is_dualsense = is_dualsense;
                    s.is_usb       = (report_len <= 64u);
                    s.report_len   = report_len;
                    s.buttons      = 0;
                    s.stick_d      = 0;
                    s.fine         = false;
                    s.coarse       = false;
                    s.has_report   = false;
                    wcsncpy_s(s.path, det->DevicePath, _TRUNCATE);
                    stored = true;
                    break;
                }
            }
            if (!stored) {
                CloseHandle(h);
                break;
            }
        }

        fn_sd_destroy_(devs);
    }

    bool poll_sony_hid(std::chrono::steady_clock::time_point now, PollResult& out) {
        if (!sony_api_ok_) return false;

        int open_count = 0;
        for (const auto& s : sony_slots_) {
            if (s.dev != INVALID_HANDLE_VALUE) ++open_count;
        }

        const auto rescan_interval = (open_count == 0)
            ? std::chrono::milliseconds(1500)
            : std::chrono::milliseconds(4000);
        if ((now - last_sony_probe_) >= rescan_interval) {
            last_sony_probe_ = now;
            scan_sony_devices();
        }

        bool any_sony_report = false;
        for (auto& s : sony_slots_) {
            if (s.dev == INVALID_HANDLE_VALUE) continue;

            // Drain up to 32 queued packets without blocking so we always have the freshest input
            for (int iter = 0; iter < 32; ++iter) {
                if (!s.read_pending) {
                    ResetEvent(s.ev);
                    s.ov = {};
                    s.ov.hEvent = s.ev;
                    DWORD got = 0;
                    if (ReadFile(s.dev, s.buf, s.report_len, &got, &s.ov)) {
                        detail::decode_sony_report(
                            s.buf, got, s.is_dualsense, s.is_usb,
                            s.buttons, s.stick_d, s.fine, s.coarse, s.has_report);
                        continue;
                    }
                    DWORD err = GetLastError();
                    if (err == ERROR_IO_PENDING) {
                        s.read_pending = true;
                        break;
                    }
                    close_sony_slot(s);
                    break;
                } else {
                    DWORD got = 0;
                    if (GetOverlappedResult(s.dev, &s.ov, &got, FALSE)) {
                        s.read_pending = false;
                        detail::decode_sony_report(
                            s.buf, got, s.is_dualsense, s.is_usb,
                            s.buttons, s.stick_d, s.fine, s.coarse, s.has_report);
                        continue;
                    }
                    DWORD err = GetLastError();
                    if (err == ERROR_IO_INCOMPLETE) {
                        break;
                    }
                    close_sony_slot(s);
                    break;
                }
            }

            if (s.dev != INVALID_HANDLE_VALUE && s.has_report) {
                any_sony_report = true;
                out.any_pad     = true;
                out.buttons    |= s.buttons;
                out.stick_d    |= s.stick_d;
                if (s.fine)   out.fine   = true;
                if (s.coarse) out.coarse = true;
            }
        }
        return any_sony_report;
    }

    void poll_xinput(std::chrono::steady_clock::time_point now, PollResult& out) {
        if (!xinput_fn_) return;
        auto fn = reinterpret_cast<detail::FnXInputGetState>(xinput_fn_);
        bool rescan = (now - last_xinput_rescan_) >= std::chrono::milliseconds(2500);
        if (rescan) last_xinput_rescan_ = now;

        for (uint32_t slot = 0; slot < 4; ++slot) {
            uint8_t bit = static_cast<uint8_t>(1u << slot);
            if (!(connected_xinput_mask_ & bit) && !rescan) continue;
            detail::RawXInputState st{};
            if (fn(slot, &st) == 0) {
                connected_xinput_mask_ |= bit;
                out.any_pad = true;
                out.buttons |= st.Gamepad.wButtons;
                if (st.Gamepad.bLeftTrigger  > 110) out.fine   = true;
                if (st.Gamepad.bRightTrigger > 110) out.coarse = true;
                if (st.Gamepad.sThumbLX < -19000) out.stick_d |= kLeft;
                if (st.Gamepad.sThumbLX >  19000) out.stick_d |= kRight;
                if (st.Gamepad.sThumbLY >  19000) out.stick_d |= kUp;
                if (st.Gamepad.sThumbLY < -19000) out.stick_d |= kDown;
            } else {
                connected_xinput_mask_ &= static_cast<uint8_t>(~bit);
            }
        }
    }

    void poll_sdl3(std::chrono::steady_clock::time_point now, PollResult& out) {
        if (!sdl_tried_) {
            if (HMODULE sdl = GetModuleHandleA("SDL3.dll")) {
                sdl_tried_             = true;
                sdl_was_init_          = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_WasInit"));
                sdl_lock_joysticks_    = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_LockJoysticks"));
                sdl_unlock_joysticks_  = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_UnlockJoysticks"));
                sdl_get_gamepads_      = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepads"));
                sdl_get_from_id_       = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadFromID"));
                sdl_gamepad_connected_ = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GamepadConnected"));
                sdl_get_name_          = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadName"));
                sdl_get_button_        = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadButton"));
                sdl_get_axis_          = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_GetGamepadAxis"));
                sdl_free_              = reinterpret_cast<void*>(GetProcAddress(sdl, "SDL_free"));
            }
        }

        const bool should_poll = sdl_pad_present_ || ((now - last_sdl_probe_) >= std::chrono::milliseconds(1500));
        if (!should_poll || !sdl_get_gamepads_ || !sdl_get_from_id_ || !sdl_get_button_ || !sdl_get_axis_ || !sdl_free_) {
            return;
        }
        last_sdl_probe_ = now;

        using FnWasInit     = uint32_t    (__cdecl*)(uint32_t);
        using FnVoid        = void        (__cdecl*)();
        using FnGetGamepads = uint32_t*   (__cdecl*)(int*);
        using FnGetFromId   = void*       (__cdecl*)(uint32_t);
        using FnConnected   = uint8_t     (__cdecl*)(void*);
        using FnGetName     = const char* (__cdecl*)(void*);
        using FnGetButton   = uint8_t     (__cdecl*)(void*, int);
        using FnGetAxis     = int16_t     (__cdecl*)(void*, int);
        using FnFree        = void        (__cdecl*)(void*);

        constexpr uint32_t kSdlInitGamepad = 0x00002000u;
        bool sdl_ready = !sdl_was_init_ ||
            ((reinterpret_cast<FnWasInit>(sdl_was_init_)(kSdlInitGamepad) & kSdlInitGamepad) != 0);

        bool found_sdl = false;
        if (sdl_ready) {
            int count = 0;
            if (uint32_t* ids = reinterpret_cast<FnGetGamepads>(sdl_get_gamepads_)(&count)) {
                if (count > 0) {
                    if (sdl_lock_joysticks_) reinterpret_cast<FnVoid>(sdl_lock_joysticks_)();
                    auto fn_fromid = reinterpret_cast<FnGetFromId>(sdl_get_from_id_);
                    auto fn_conn   = reinterpret_cast<FnConnected>(sdl_gamepad_connected_);
                    auto fn_name   = reinterpret_cast<FnGetName>(sdl_get_name_);
                    auto fn_btn    = reinterpret_cast<FnGetButton>(sdl_get_button_);
                    auto fn_axis   = reinterpret_cast<FnGetAxis>(sdl_get_axis_);

                    for (int i = 0; i < count; ++i) {
                        void* gp = fn_fromid(ids[i]);
                        if (!gp) continue;
                        if (fn_conn && !fn_conn(gp)) continue;
                        if (fn_name) {
                            const char* nm = fn_name(gp);
                            if (nm && std::strstr(nm, "VISE Virtual Controller") != nullptr) {
                                continue;
                            }
                        }

                        found_sdl   = true;
                        out.any_pad = true;
                        if (fn_btn(gp, 0))  out.buttons |= kA;
                        if (fn_btn(gp, 1))  out.buttons |= kB;
                        if (fn_btn(gp, 2))  out.buttons |= kX;
                        if (fn_btn(gp, 3))  out.buttons |= kY;
                        if (fn_btn(gp, 4))  out.buttons |= kBack;
                        if (fn_btn(gp, 6))  out.buttons |= kStart;
                        if (fn_btn(gp, 7))  out.buttons |= kL3;
                        if (fn_btn(gp, 8))  out.buttons |= kR3;
                        if (fn_btn(gp, 9))  out.buttons |= kLB;
                        if (fn_btn(gp, 10)) out.buttons |= kRB;
                        if (fn_btn(gp, 11)) out.buttons |= kUp;
                        if (fn_btn(gp, 12)) out.buttons |= kDown;
                        if (fn_btn(gp, 13)) out.buttons |= kLeft;
                        if (fn_btn(gp, 14)) out.buttons |= kRight;

                        int16_t lx = fn_axis(gp, 0);
                        int16_t ly = fn_axis(gp, 1);
                        int16_t lt = fn_axis(gp, 4);
                        int16_t rt = fn_axis(gp, 5);
                        if (lt > 14000) out.fine   = true;
                        if (rt > 14000) out.coarse = true;
                        if (lx < -19000) out.stick_d |= kLeft;
                        if (lx >  19000) out.stick_d |= kRight;
                        if (ly < -19000) out.stick_d |= kUp;
                        if (ly >  19000) out.stick_d |= kDown;
                    }
                    if (sdl_unlock_joysticks_) reinterpret_cast<FnVoid>(sdl_unlock_joysticks_)();
                }
                reinterpret_cast<FnFree>(sdl_free_)(ids);
            }
        }
        sdl_pad_present_ = found_sdl;
    }

    void init_gameinput_once() {
        gi_tried_ = true;

        // Exact VISE safety rule: never touch GameInput when native_input.dll is loaded
        // (native_input.dll's DualSense shim crashes if a second GameInput client attaches).
        if (GetModuleHandleW(L"native_input.dll") != nullptr) {
            return;
        }

        detail::FnGameInputCreate fn_create = nullptr;
        if (target_image_base_ != 0) {
            fn_create = detail::find_gameinput_in_iat(target_image_base_);
        }
        if (!fn_create) {
            if (HMODULE larp = GetModuleHandleW(L"larp_hal.dll")) {
                fn_create = reinterpret_cast<detail::FnGameInputCreate>(
                    GetProcAddress(larp, "GameInputCreate"));
            }
        }
        if (!fn_create || detail::addr_in_native_input(reinterpret_cast<const void*>(fn_create))) {
            return;
        }

        // Initialize COM on this background thread via dynamically loaded ole32.dll
        if (!mod_ole32_) {
            mod_ole32_ = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (mod_ole32_) {
                fn_co_init_   = reinterpret_cast<detail::FnCoInitializeEx>(GetProcAddress(mod_ole32_, "CoInitializeEx"));
                fn_co_uninit_ = reinterpret_cast<detail::FnCoUninitialize>(GetProcAddress(mod_ole32_, "CoUninitialize"));
            }
        }
        if (fn_co_init_ && !com_inited_) {
            HRESULT hr_co = fn_co_init_(nullptr, 0x0u /* COINIT_MULTITHREADED */);
            if (SUCCEEDED(hr_co)) {
                com_inited_ = true;
            }
        }

        detail::ComObject* obj = nullptr;
        if (SUCCEEDED(fn_create(&obj)) && detail::ptr_readable(obj) && detail::ptr_readable(obj->vtable)) {
            gi_input_ = obj;
        }
    }

    void poll_gameinput(std::chrono::steady_clock::time_point now, PollResult& out) {
        if (!gi_tried_) {
            if ((now - last_gi_probe_) < std::chrono::milliseconds(1500)) return;
            last_gi_probe_ = now;
            init_gameinput_once();
        }
        if (!gi_input_ || !detail::ptr_readable(gi_input_->vtable)) return;
        if (GetModuleHandleW(L"native_input.dll") != nullptr) return;

        auto fn_get_reading = reinterpret_cast<detail::FnGiGetCurrentReading>(gi_input_->vtable[4]);
        if (!detail::ptr_readable(reinterpret_cast<const void*>(fn_get_reading))) return;

        detail::ComObject* reading = nullptr;
        HRESULT hr = fn_get_reading(gi_input_, detail::kGameInputKindGamepad, gi_device_, &reading);
        if (FAILED(hr) || !reading) {
            if (gi_device_) {
                gi_device_ = nullptr;
                hr = fn_get_reading(gi_input_, detail::kGameInputKindGamepad, nullptr, &reading);
            }
        }
        if (FAILED(hr) || !detail::ptr_readable(reading) || !detail::ptr_readable(reading->vtable)) {
            return;
        }

        auto fn_get_dev = reinterpret_cast<detail::FnGiReadingGetDevice>(reading->vtable[6]);
        auto fn_get_gp  = reinterpret_cast<detail::FnGiReadingGetGamepad>(reading->vtable[22]);
        auto fn_release = reinterpret_cast<detail::FnComRelease>(reading->vtable[2]);

        if (!gi_device_ && detail::ptr_readable(reinterpret_cast<const void*>(fn_get_dev))) {
            detail::ComObject* dev = nullptr;
            fn_get_dev(reading, &dev);
            if (detail::ptr_readable(dev)) gi_device_ = dev;
        }

        if (detail::ptr_readable(reinterpret_cast<const void*>(fn_get_gp))) {
            detail::RawGameInputGamepad gp{};
            if (fn_get_gp(reading, &gp)) {
                out.any_pad = true;
                const uint32_t b = gp.buttons;
                if (b & 0x0001u) out.buttons |= kStart;
                if (b & 0x0002u) out.buttons |= kBack;
                if (b & 0x0004u) out.buttons |= kA;
                if (b & 0x0008u) out.buttons |= kB;
                if (b & 0x0010u) out.buttons |= kX;
                if (b & 0x0020u) out.buttons |= kY;
                if (b & 0x0040u) out.buttons |= kUp;
                if (b & 0x0080u) out.buttons |= kDown;
                if (b & 0x0100u) out.buttons |= kLeft;
                if (b & 0x0200u) out.buttons |= kRight;
                if (b & 0x0400u) out.buttons |= kLB;
                if (b & 0x0800u) out.buttons |= kRB;
                if (b & 0x1000u) out.buttons |= kL3;
                if (b & 0x2000u) out.buttons |= kR3;

                if (gp.left_trigger  > 0.43f) out.fine   = true;
                if (gp.right_trigger > 0.43f) out.coarse = true;
                if (gp.left_x < -0.58f) out.stick_d |= kLeft;
                if (gp.left_x >  0.58f) out.stick_d |= kRight;
                if (gp.left_y >  0.58f) out.stick_d |= kUp;
                if (gp.left_y < -0.58f) out.stick_d |= kDown;
            }
        }

        if (detail::ptr_readable(reinterpret_cast<const void*>(fn_release))) {
            fn_release(reading);
        }
    }

    uint64_t target_image_base_ = 0;

    // Layer 1: XInput
    void*   xinput_fn_             = nullptr;
    uint8_t connected_xinput_mask_ = 0x0Fu;
    std::chrono::steady_clock::time_point last_xinput_rescan_{};

    // Layer 2: SDL3
    bool  sdl_tried_             = false;
    bool  sdl_pad_present_       = false;
    void* sdl_was_init_          = nullptr;
    void* sdl_lock_joysticks_    = nullptr;
    void* sdl_unlock_joysticks_  = nullptr;
    void* sdl_get_gamepads_      = nullptr;
    void* sdl_get_from_id_       = nullptr;
    void* sdl_gamepad_connected_ = nullptr;
    void* sdl_get_name_          = nullptr;
    void* sdl_get_button_        = nullptr;
    void* sdl_get_axis_          = nullptr;
    void* sdl_free_              = nullptr;
    std::chrono::steady_clock::time_point last_sdl_probe_{};

    // Layer 3: Direct Sony HID (DualSense / DualSense Edge / DS4 USB & BT)
    HMODULE mod_hid_      = nullptr;
    HMODULE mod_setupapi_ = nullptr;
    bool    sony_api_ok_  = false;
    detail::FnHidD_GetHidGuid                 fn_hid_guid_      = nullptr;
    detail::FnHidD_GetAttributes              fn_hid_attrs_     = nullptr;
    detail::FnHidD_GetPreparsedData           fn_hid_get_pp_    = nullptr;
    detail::FnHidD_FreePreparsedData          fn_hid_free_pp_   = nullptr;
    detail::FnHidP_GetCaps                    fn_hid_caps_      = nullptr;
    detail::FnSetupDiGetClassDevsW            fn_sd_class_devs_ = nullptr;
    detail::FnSetupDiEnumDeviceInterfaces     fn_sd_enum_if_    = nullptr;
    detail::FnSetupDiGetDeviceInterfaceDetailW fn_sd_detail_    = nullptr;
    detail::FnSetupDiDestroyDeviceInfoList    fn_sd_destroy_    = nullptr;
    SonySlot sony_slots_[kMaxSonySlots]{};
    std::chrono::steady_clock::time_point last_sony_probe_{};

    // Layer 4: GameInput IAT / larp_hal.dll
    HMODULE                   mod_ole32_    = nullptr;
    detail::FnCoInitializeEx  fn_co_init_   = nullptr;
    detail::FnCoUninitialize  fn_co_uninit_ = nullptr;
    bool                      com_inited_   = false;
    bool                      gi_tried_     = false;
    detail::ComObject*        gi_input_     = nullptr;
    detail::ComObject*        gi_device_    = nullptr;
    std::chrono::steady_clock::time_point last_gi_probe_{};
};

} // namespace pad_input
