#include "external_overlay.hpp"
#include "ui_menu.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace invpower {

namespace {

static inline vise_str_view_t sv(const char* s) {
    return vise_str_view_t{ s, s ? std::strlen(s) : 0 };
}

static inline uint64_t fnv1a_bytes(uint64_t h, const void* data, size_t len) noexcept {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

template <typename T>
static inline uint64_t fnv1a_pod(uint64_t h, const T& v) noexcept {
    return fnv1a_bytes(h, &v, sizeof(T));
}

struct DrawCmd {
    enum class Kind : uint8_t { Rect, Outline, Gradient, Text };
    Kind     kind{};
    float    x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    float    r0 = 0.0f, g0 = 0.0f, b0 = 0.0f, a0 = 0.0f;
    float    r1 = 0.0f, g1 = 0.0f, b1 = 0.0f, a1 = 0.0f;
    float    param1 = 0.0f;
    float    param2 = 0.0f;
    int32_t  iparam1 = 0;
    int32_t  iparam2 = 0;
    uint32_t text_off = 0;
    uint32_t text_len = 0;
};

struct CommandRecorder {
    std::vector<DrawCmd> cmds;
    std::string          text_arena;
    float                min_x =  1e9f;
    float                min_y =  1e9f;
    float                max_x = -1e9f;
    float                max_y = -1e9f;
    uint64_t             hash  = 14695981039346656037ull;

    void reset() {
        cmds.clear();
        text_arena.clear();
        min_x =  1e9f;
        min_y =  1e9f;
        max_x = -1e9f;
        max_y = -1e9f;
        hash  = 14695981039346656037ull;
    }

    void expand_bounds(float x0, float y0, float x1, float y1) {
        if (x0 < min_x) min_x = x0;
        if (y0 < min_y) min_y = y0;
        if (x1 > max_x) max_x = x1;
        if (y1 > max_y) max_y = y1;
    }
};

static void VISE_CALL rec_rect(
    void* ctx, float x, float y, float w, float h,
    float r, float g, float b, float a, float rounding)
{
    auto* rec = static_cast<CommandRecorder*>(ctx);
    DrawCmd c{};
    c.kind   = DrawCmd::Kind::Rect;
    c.x = x; c.y = y; c.w = w; c.h = h;
    c.r0 = r; c.g0 = g; c.b0 = b; c.a0 = a;
    c.param1 = rounding;
    rec->cmds.push_back(c);
    rec->expand_bounds(x, y, x + w, y + h);
    rec->hash = fnv1a_pod(rec->hash, c);
}

static void VISE_CALL rec_outline(
    void* ctx, float x, float y, float w, float h,
    float r, float g, float b, float a, float rounding, float thickness)
{
    auto* rec = static_cast<CommandRecorder*>(ctx);
    DrawCmd c{};
    c.kind   = DrawCmd::Kind::Outline;
    c.x = x; c.y = y; c.w = w; c.h = h;
    c.r0 = r; c.g0 = g; c.b0 = b; c.a0 = a;
    c.param1 = rounding;
    c.param2 = thickness;
    rec->cmds.push_back(c);
    rec->expand_bounds(x - thickness, y - thickness, x + w + thickness, y + h + thickness);
    rec->hash = fnv1a_pod(rec->hash, c);
}

static void VISE_CALL rec_gradient(
    void* ctx, float x, float y, float w, float h,
    float r0, float g0, float b0, float a0,
    float r1, float g1, float b1, float a1,
    int32_t direction)
{
    auto* rec = static_cast<CommandRecorder*>(ctx);
    DrawCmd c{};
    c.kind    = DrawCmd::Kind::Gradient;
    c.x = x; c.y = y; c.w = w; c.h = h;
    c.r0 = r0; c.g0 = g0; c.b0 = b0; c.a0 = a0;
    c.r1 = r1; c.g1 = g1; c.b1 = b1; c.a1 = a1;
    c.iparam1 = direction;
    rec->cmds.push_back(c);
    rec->expand_bounds(x, y, x + w, y + h);
    rec->hash = fnv1a_pod(rec->hash, c);
}

static void VISE_CALL rec_text_px(
    void* ctx, float x, float y, vise_str_view_t text,
    float px, int32_t weight,
    float r, float g, float b, float a, int32_t align)
{
    if (!text.data || text.len == 0) return;
    auto* rec = static_cast<CommandRecorder*>(ctx);
    DrawCmd c{};
    c.kind     = DrawCmd::Kind::Text;
    c.x = x; c.y = y;
    c.r0 = r; c.g0 = g; c.b0 = b; c.a0 = a;
    c.param1   = px;
    c.iparam1  = weight;
    c.iparam2  = align;
    c.text_off = static_cast<uint32_t>(rec->text_arena.size());
    c.text_len = static_cast<uint32_t>(text.len);
    rec->text_arena.append(text.data, text.len);
    rec->cmds.push_back(c);
    float est_w = static_cast<float>(text.len) * px * 0.62f;
    if (align == VISE_TEXT_ALIGN_CENTER) {
        rec->expand_bounds(x - est_w * 0.5f, y - 2.0f, x + est_w * 0.5f, y + px * 1.4f);
    } else if (align == VISE_TEXT_ALIGN_RIGHT) {
        rec->expand_bounds(x - est_w, y - 2.0f, x + 2.0f, y + px * 1.4f);
    } else {
        rec->expand_bounds(x - 2.0f, y - 2.0f, x + est_w, y + px * 1.4f);
    }
    rec->hash = fnv1a_pod(rec->hash, c);
    rec->hash = fnv1a_bytes(rec->hash, text.data, text.len);
}

static void VISE_CALL rec_text_legacy(
    void* ctx, float x, float y, vise_str_view_t text,
    float scale, float r, float g, float b, float a, int32_t align)
{
    rec_text_px(ctx, x, y, text, scale * 16.0f, VISE_TEXT_WEIGHT_REGULAR, r, g, b, a, align);
}

static void VISE_CALL rec_measure_px(
    void*, vise_str_view_t text, float px, int32_t, float* out_w, float* out_h)
{
    if (out_w) *out_w = static_cast<float>(text.len) * px * 0.55f;
    if (out_h) *out_h = px * 1.25f;
}

static void VISE_CALL rec_measure_legacy(
    void* ctx, vise_str_view_t text, float scale, float* out_w, float* out_h)
{
    rec_measure_px(ctx, text, scale * 16.0f, VISE_TEXT_WEIGHT_REGULAR, out_w, out_h);
}

using FnD2D1CreateFactory = HRESULT (WINAPI*)(
    D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
using FnDWriteCreateFactory = HRESULT (WINAPI*)(
    DWRITE_FACTORY_TYPE, REFIID, IUnknown**);

struct OverlayRuntime {
    UiMenu*  menu = nullptr;
    HWND     hwnd = nullptr;
    DWORD    self_pid = 0;

    HMODULE                    mod_d2d1   = nullptr;
    HMODULE                    mod_dwrite = nullptr;
    ID2D1Factory*              d2d_factory = nullptr;
    ID2D1DCRenderTarget*       d2d_rt      = nullptr;
    ID2D1SolidColorBrush*      d2d_brush   = nullptr;
    ID2D1LinearGradientBrush*  grad_brush  = nullptr;
    uint64_t                   grad_key    = 0;
    IDWriteFactory*            dw_factory  = nullptr;
    std::unordered_map<uint32_t, IDWriteTextFormat*> font_cache;

    HDC     mem_dc   = nullptr;
    HBITMAP dib_bmp  = nullptr;
    HGDIOBJ old_bmp  = nullptr;
    int     dib_w    = 0;
    int     dib_h    = 0;

    CommandRecorder rec;
    std::wstring    wbuf;
    bool            visible    = false;
    uint64_t        last_hash  = 0;
    int             last_sx    = 0;
    int             last_sy    = 0;
    int             last_w     = 0;
    int             last_h     = 0;

    bool init_d2d() {
        mod_d2d1   = LoadLibraryA("d2d1.dll");
        mod_dwrite = LoadLibraryA("dwrite.dll");
        if (!mod_d2d1 || !mod_dwrite) return false;

        auto fn_d2d = reinterpret_cast<FnD2D1CreateFactory>(GetProcAddress(mod_d2d1, "D2D1CreateFactory"));
        auto fn_dw  = reinterpret_cast<FnDWriteCreateFactory>(GetProcAddress(mod_dwrite, "DWriteCreateFactory"));
        if (!fn_d2d || !fn_dw) return false;

        D2D1_FACTORY_OPTIONS opts{};
        opts.debugLevel = D2D1_DEBUG_LEVEL_NONE;
        if (FAILED(fn_d2d(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                          reinterpret_cast<void**>(&d2d_factory))) || !d2d_factory) {
            return false;
        }
        if (FAILED(fn_dw(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         reinterpret_cast<IUnknown**>(&dw_factory))) || !dw_factory) {
            return false;
        }

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f,
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        if (FAILED(d2d_factory->CreateDCRenderTarget(&props, &d2d_rt)) || !d2d_rt) {
            return false;
        }
        d2d_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        d2d_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (FAILED(d2d_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &d2d_brush)) || !d2d_brush) {
            return false;
        }

        mem_dc = CreateCompatibleDC(nullptr);
        return mem_dc != nullptr;
    }

    ID2D1LinearGradientBrush* get_cached_gradient(const DrawCmd& c) {
        uint64_t k = 14695981039346656037ull;
        k = fnv1a_pod(k, c.x);  k = fnv1a_pod(k, c.y);
        k = fnv1a_pod(k, c.w);  k = fnv1a_pod(k, c.h);
        k = fnv1a_pod(k, c.r0); k = fnv1a_pod(k, c.g0); k = fnv1a_pod(k, c.b0); k = fnv1a_pod(k, c.a0);
        k = fnv1a_pod(k, c.r1); k = fnv1a_pod(k, c.g1); k = fnv1a_pod(k, c.b1); k = fnv1a_pod(k, c.a1);
        k = fnv1a_pod(k, c.iparam1);

        if (grad_brush && grad_key == k) return grad_brush;

        if (grad_brush) {
            grad_brush->Release();
            grad_brush = nullptr;
            grad_key = 0;
        }

        D2D1_GRADIENT_STOP stops[2];
        stops[0].position = 0.0f;
        stops[0].color    = D2D1::ColorF(c.r0, c.g0, c.b0, c.a0);
        stops[1].position = 1.0f;
        stops[1].color    = D2D1::ColorF(c.r1, c.g1, c.b1, c.a1);
        ID2D1GradientStopCollection* stop_col = nullptr;
        if (SUCCEEDED(d2d_rt->CreateGradientStopCollection(stops, 2, &stop_col)) && stop_col) {
            D2D1_POINT_2F p0 = D2D1::Point2F(c.x, c.y);
            D2D1_POINT_2F p1 = (c.iparam1 == VISE_GRADIENT_VERTICAL)
                ? D2D1::Point2F(c.x, c.y + c.h)
                : D2D1::Point2F(c.x + c.w, c.y);
            if (SUCCEEDED(d2d_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(p0, p1), stop_col, &grad_brush)) && grad_brush) {
                grad_key = k;
            }
            stop_col->Release();
        }
        return grad_brush;
    }

    void ensure_dib(int w, int h) {
        if (w <= 0 || h <= 0) return;
        if (dib_bmp && dib_w == w && dib_h == h) return;

        if (dib_bmp) {
            SelectObject(mem_dc, old_bmp);
            DeleteObject(dib_bmp);
            dib_bmp = nullptr;
            old_bmp = nullptr;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth       = w;
        bmi.bmiHeader.biHeight      = -h;
        bmi.bmiHeader.biPlanes      = 1;
        bmi.bmiHeader.biBitCount    = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        dib_bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib_bmp) {
            old_bmp = SelectObject(mem_dc, dib_bmp);
            dib_w = w;
            dib_h = h;
        } else {
            dib_w = dib_h = 0;
        }
    }

    IDWriteTextFormat* get_font(float px, int32_t weight, int32_t align) {
        int px_half = std::max(12, std::min(160, static_cast<int>(std::lround(px * 2.0f))));
        uint32_t w_bucket = (weight >= VISE_TEXT_WEIGHT_BOLD)     ? 2u :
                            (weight >= VISE_TEXT_WEIGHT_SEMIBOLD) ? 1u : 0u;
        uint32_t a_bucket = (align == VISE_TEXT_ALIGN_CENTER) ? 1u :
                            (align == VISE_TEXT_ALIGN_RIGHT)  ? 2u : 0u;
        uint32_t key = (static_cast<uint32_t>(px_half) << 4) | (w_bucket << 2) | a_bucket;

        auto it = font_cache.find(key);
        if (it != font_cache.end()) return it->second;

        DWRITE_FONT_WEIGHT dw_weight = (w_bucket == 2u) ? DWRITE_FONT_WEIGHT_BOLD :
                                       (w_bucket == 1u) ? DWRITE_FONT_WEIGHT_SEMI_BOLD :
                                                          DWRITE_FONT_WEIGHT_NORMAL;
        IDWriteTextFormat* fmt = nullptr;
        if (SUCCEEDED(dw_factory->CreateTextFormat(
                L"Segoe UI", nullptr, dw_weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(px_half) * 0.5f,
                L"en-us", &fmt)) && fmt) {
            DWRITE_TEXT_ALIGNMENT da = (a_bucket == 1u) ? DWRITE_TEXT_ALIGNMENT_CENTER :
                                       (a_bucket == 2u) ? DWRITE_TEXT_ALIGNMENT_TRAILING :
                                                          DWRITE_TEXT_ALIGNMENT_LEADING;
            fmt->SetTextAlignment(da);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            font_cache[key] = fmt;
        }
        return fmt;
    }

    HWND find_foreground_game_window() const {
        HWND fg = GetForegroundWindow();
        if (!fg || fg == hwnd || !IsWindowVisible(fg) || IsIconic(fg)) return nullptr;

        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        if (pid != self_pid) return nullptr;

        LONG_PTR ex = GetWindowLongPtrW(fg, GWL_EXSTYLE);
        if (ex & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return nullptr;

        RECT rc{};
        if (!GetClientRect(fg, &rc)) return nullptr;
        if ((rc.right - rc.left) < 320 || (rc.bottom - rc.top) < 200) return nullptr;
        return fg;
    }

    void hide_overlay() {
        if (visible && hwnd) {
            ShowWindow(hwnd, SW_HIDE);
            visible = false;
            last_hash = 0;
        }
    }

    void render_if_needed() {
        if (!hwnd || !d2d_rt || !d2d_brush || !dw_factory || !menu) return;

        // Lock-free idle fast-path: skip all Win32 foreground/client queries when closed & silent
        if (!menu->needs_render()) {
            hide_overlay();
            return;
        }

        HWND game_hwnd = find_foreground_game_window();
        if (!game_hwnd) {
            hide_overlay();
            return;
        }

        RECT crc{};
        if (!GetClientRect(game_hwnd, &crc)) {
            hide_overlay();
            return;
        }
        int cw = crc.right - crc.left;
        int ch = crc.bottom - crc.top;
        if (cw < 320 || ch < 200) {
            hide_overlay();
            return;
        }
        POINT origin{ 0, 0 };
        ClientToScreen(game_hwnd, &origin);

        rec.reset();
        vise_draw_api_v1 api{};
        api.size               = sizeof(api);
        api.ctx                = &rec;
        api.viewport_width     = static_cast<float>(cw);
        api.viewport_height    = static_cast<float>(ch);
        api.draw_rect          = &rec_rect;
        api.draw_rect_outline  = &rec_outline;
        api.draw_text          = &rec_text_legacy;
        api.measure_text       = &rec_measure_legacy;
        api.draw_text_px       = &rec_text_px;
        api.measure_text_px    = &rec_measure_px;
        api.draw_rect_gradient = &rec_gradient;

        menu->render(&api);

        if (rec.cmds.empty()) {
            hide_overlay();
            return;
        }

        int bx0 = std::max(0, static_cast<int>(std::floor(rec.min_x)) - 6);
        int by0 = std::max(0, static_cast<int>(std::floor(rec.min_y)) - 6);
        int bx1 = std::min(cw, static_cast<int>(std::ceil(rec.max_x)) + 8);
        int by1 = std::min(ch, static_cast<int>(std::ceil(rec.max_y)) + 8);
        int bw  = bx1 - bx0;
        int bh  = by1 - by0;
        if (bw <= 4 || bh <= 4) {
            hide_overlay();
            return;
        }

        int sx = origin.x + bx0;
        int sy = origin.y + by0;

        if (visible && rec.hash == last_hash && sx == last_sx && sy == last_sy && bw == last_w && bh == last_h) {
            return;
        }

        ensure_dib(bw, bh);
        if (!dib_bmp || dib_w != bw || dib_h != bh) return;

        RECT bind_rc{ 0, 0, bw, bh };
        if (FAILED(d2d_rt->BindDC(mem_dc, &bind_rc))) return;

        d2d_rt->BeginDraw();
        d2d_rt->SetTransform(D2D1::Matrix3x2F::Identity());
        d2d_rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        d2d_rt->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(-bx0), static_cast<float>(-by0)));

        for (const DrawCmd& c : rec.cmds) {
            if (c.kind == DrawCmd::Kind::Rect) {
                d2d_brush->SetColor(D2D1::ColorF(c.r0, c.g0, c.b0, c.a0));
                D2D1_RECT_F rc = D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h);
                if (c.param1 > 0.25f) {
                    d2d_rt->FillRoundedRectangle(D2D1::RoundedRect(rc, c.param1, c.param1), d2d_brush);
                } else {
                    d2d_rt->FillRectangle(rc, d2d_brush);
                }
            } else if (c.kind == DrawCmd::Kind::Outline) {
                d2d_brush->SetColor(D2D1::ColorF(c.r0, c.g0, c.b0, c.a0));
                D2D1_RECT_F rc = D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h);
                float thick = c.param2 > 0.2f ? c.param2 : 1.0f;
                if (c.param1 > 0.25f) {
                    d2d_rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, c.param1, c.param1), d2d_brush, thick);
                } else {
                    d2d_rt->DrawRectangle(rc, d2d_brush, thick);
                }
            } else if (c.kind == DrawCmd::Kind::Gradient) {
                if (ID2D1LinearGradientBrush* lgb = get_cached_gradient(c)) {
                    d2d_rt->FillRectangle(D2D1::RectF(c.x, c.y, c.x + c.w, c.y + c.h), lgb);
                }
            } else if (c.kind == DrawCmd::Kind::Text) {
                IDWriteTextFormat* fmt = get_font(c.param1, c.iparam1, c.iparam2);
                if (!fmt) continue;

                const char* utf8 = rec.text_arena.data() + c.text_off;
                int ulen = static_cast<int>(c.text_len);
                wchar_t stack_wbuf[256];
                const wchar_t* wptr = stack_wbuf;
                int wlen = 0;
                if (ulen < 248) {
                    wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, ulen, stack_wbuf, 256);
                }
                if (wlen <= 0) {
                    wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, ulen, nullptr, 0);
                    if (wlen <= 0) continue;
                    wbuf.resize(static_cast<size_t>(wlen));
                    MultiByteToWideChar(CP_UTF8, 0, utf8, ulen, wbuf.data(), wlen);
                    wptr = wbuf.data();
                }

                d2d_brush->SetColor(D2D1::ColorF(c.r0, c.g0, c.b0, c.a0));
                float ty = c.y - 1.5f;
                float th = c.param1 * 2.0f + 8.0f;
                D2D1_RECT_F trc{};
                if (c.iparam2 == VISE_TEXT_ALIGN_CENTER) {
                    trc = D2D1::RectF(c.x - 1000.0f, ty, c.x + 1000.0f, ty + th);
                } else if (c.iparam2 == VISE_TEXT_ALIGN_RIGHT) {
                    trc = D2D1::RectF(c.x - 2000.0f, ty, c.x, ty + th);
                } else {
                    trc = D2D1::RectF(c.x, ty, c.x + 2000.0f, ty + th);
                }
                d2d_rt->DrawText(wptr, static_cast<UINT32>(wlen), fmt, trc, d2d_brush);
            }
        }

        if (FAILED(d2d_rt->EndDraw())) return;

        POINT pt_dst{ sx, sy };
        SIZE  sz_wnd{ bw, bh };
        POINT pt_src{ 0, 0 };
        BLENDFUNCTION blend{};
        blend.BlendOp             = AC_SRC_OVER;
        blend.BlendFlags          = 0;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat         = AC_SRC_ALPHA;

        if (!visible) {
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            visible = true;
        }
        UpdateLayeredWindow(hwnd, nullptr, &pt_dst, &sz_wnd, mem_dc, &pt_src, 0, &blend, ULW_ALPHA);
        SetWindowPos(hwnd, HWND_TOPMOST, sx, sy, bw, bh, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);

        last_hash = rec.hash;
        last_sx   = sx;
        last_sy   = sy;
        last_w    = bw;
        last_h    = bh;
    }

    void cleanup() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        for (auto& kv : font_cache) {
            if (kv.second) kv.second->Release();
        }
        font_cache.clear();
        if (grad_brush)  { grad_brush->Release();  grad_brush  = nullptr; }
        if (d2d_brush)   { d2d_brush->Release();   d2d_brush   = nullptr; }
        if (d2d_rt)      { d2d_rt->Release();      d2d_rt      = nullptr; }
        if (dw_factory)  { dw_factory->Release();  dw_factory  = nullptr; }
        if (d2d_factory) { d2d_factory->Release(); d2d_factory = nullptr; }
        if (dib_bmp) {
            SelectObject(mem_dc, old_bmp);
            DeleteObject(dib_bmp);
            dib_bmp = nullptr;
            old_bmp = nullptr;
        }
        if (mem_dc) {
            DeleteDC(mem_dc);
            mem_dc = nullptr;
        }
        if (mod_dwrite) { FreeLibrary(mod_dwrite); mod_dwrite = nullptr; }
        if (mod_d2d1)   { FreeLibrary(mod_d2d1);   mod_d2d1   = nullptr; }
    }
};

constexpr UINT WM_OVERLAY_KEY = WM_APP + 1;

struct KeyHookState {
    std::atomic<HWND>  target_hwnd{ nullptr };
    std::atomic<DWORD> self_pid{ 0 };
    bool               key_down[256]{};
};

static KeyHookState g_key_hook{};

static LRESULT CALLBACK ll_keyboard_proc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam != 0) {
        bool is_down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        bool is_up   = (wParam == WM_KEYUP   || wParam == WM_SYSKEYUP);
        if (is_down || is_up) {
            const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
            uint32_t vk = kb->vkCode;
            if (vk < 256u) {
                bool was_down = g_key_hook.key_down[vk];
                g_key_hook.key_down[vk] = is_down;

                HWND  target = g_key_hook.target_hwnd.load(std::memory_order_relaxed);
                DWORD pid    = g_key_hook.self_pid.load(std::memory_order_relaxed);
                if (target && pid != 0) {
                    HWND  fg     = GetForegroundWindow();
                    DWORD fg_pid = 0;
                    if (fg) GetWindowThreadProcessId(fg, &fg_pid);
                    if (fg_pid == pid) {
                        uint32_t mods = 0;
                        if (g_key_hook.key_down[VK_LCONTROL] || g_key_hook.key_down[VK_RCONTROL] || g_key_hook.key_down[VK_CONTROL])
                            mods |= VISE_KEY_MOD_CTRL;
                        if (g_key_hook.key_down[VK_LSHIFT]   || g_key_hook.key_down[VK_RSHIFT]   || g_key_hook.key_down[VK_SHIFT])
                            mods |= VISE_KEY_MOD_SHIFT;
                        if (g_key_hook.key_down[VK_LMENU]    || g_key_hook.key_down[VK_RMENU]    || g_key_hook.key_down[VK_MENU])
                            mods |= VISE_KEY_MOD_ALT;
                        if (is_down && was_down)
                            mods |= VISE_KEY_MOD_REPEAT;

                        uint32_t norm_vk = vk;
                        if (vk == VK_LCONTROL || vk == VK_RCONTROL)    norm_vk = VK_CONTROL;
                        else if (vk == VK_LSHIFT || vk == VK_RSHIFT)   norm_vk = VK_SHIFT;
                        else if (vk == VK_LMENU  || vk == VK_RMENU)    norm_vk = VK_MENU;

                        LPARAM packed = static_cast<LPARAM>((is_down ? 1u : 0u) | (mods << 1));
                        PostMessageW(target, WM_OVERLAY_KEY, static_cast<WPARAM>(norm_vk), packed);
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

static LRESULT CALLBACK overlay_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == WM_OVERLAY_KEY) {
        auto* rt = reinterpret_cast<OverlayRuntime*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (rt && rt->menu) {
            uint32_t vk   = static_cast<uint32_t>(wp);
            int32_t  down = static_cast<int32_t>(lp & 1);
            uint32_t mods = static_cast<uint32_t>(static_cast<uintptr_t>(lp) >> 1);
            rt->menu->on_key(vk, down, mods);
        }
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

ExternalOverlay::ExternalOverlay(UiMenu& menu) : menu_(menu) {}

ExternalOverlay::~ExternalOverlay() {
    shutdown();
}

void ExternalOverlay::start(const vise_host_api_v1* host) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (running_.load(std::memory_order_relaxed) || stop_req_.load(std::memory_order_relaxed)) return;
    host_ = host;
    running_.store(true, std::memory_order_relaxed);
    thread_ = std::thread(&ExternalOverlay::thread_main, this);
}

void ExternalOverlay::wake() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (thread_id_ != 0) {
        PostThreadMessageW(thread_id_, WM_NULL, 0, 0);
    }
}

void ExternalOverlay::shutdown() {
    stop_req_.store(true, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (thread_id_ != 0) {
            PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
        }
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    running_.store(false, std::memory_order_relaxed);
}

void ExternalOverlay::thread_main() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        thread_id_ = GetCurrentThreadId();
    }

    OverlayRuntime rt{};
    rt.menu     = &menu_;
    rt.self_pid = GetCurrentProcessId();
    rt.rec.cmds.reserve(512);
    rt.rec.text_arena.reserve(8192);

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    wchar_t class_name[64];
    std::swprintf(class_name, 64, L"VIInversePowerOverlay_%lu", static_cast<unsigned long>(GetCurrentThreadId()));

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = &overlay_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = class_name;

    bool class_ok = (RegisterClassExW(&wc) != 0);
    bool d2d_ok   = class_ok && rt.init_d2d();

    if (d2d_ok) {
        constexpr DWORD kExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                                   WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        rt.hwnd = CreateWindowExW(
            kExStyle, class_name, L"VIInversePower", WS_POPUP,
            0, 0, 16, 16, nullptr, nullptr, hinst, &rt);
    }

    if (rt.hwnd) {
        std::memset(g_key_hook.key_down, 0, sizeof(g_key_hook.key_down));
        g_key_hook.self_pid.store(rt.self_pid, std::memory_order_relaxed);
        g_key_hook.target_hwnd.store(rt.hwnd, std::memory_order_relaxed);
        HHOOK kbd_hook = SetWindowsHookExW(WH_KEYBOARD_LL, &ll_keyboard_proc, hinst, 0);

        if (host_ && host_->log) {
            host_->log(host_->ctx, VISE_LOG_INFO,
                sv(kbd_hook
                    ? "[VIInversePower] External Direct2D overlay active (Frame-Generation Safe Mode; multi-plugin WH_KEYBOARD_LL input ready)"
                    : "[VIInversePower] External Direct2D overlay active (Frame-Generation Safe Mode; keyboard hook failed)"));
        }

        while (!stop_req_.load(std::memory_order_relaxed)) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    stop_req_.store(true, std::memory_order_relaxed);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (stop_req_.load(std::memory_order_relaxed)) break;

            rt.render_if_needed();

            // Adaptive ultra-low-CPU cadence: ~31 Hz when visible, ~6 Hz when idle (wakes in <1ms on key/pad/wake)
            DWORD wait_ms = rt.visible ? 32u : 160u;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, wait_ms, QS_ALLINPUT);
        }

        g_key_hook.target_hwnd.store(nullptr, std::memory_order_relaxed);
        if (kbd_hook) {
            UnhookWindowsHookEx(kbd_hook);
            kbd_hook = nullptr;
        }
    } else if (host_ && host_->log) {
        host_->log(host_->ctx, VISE_LOG_WARN,
            sv("[VIInversePower] External Direct2D overlay failed to initialize"));
    }

    rt.cleanup();
    if (class_ok) {
        UnregisterClassW(class_name, hinst);
    }
    running_.store(false, std::memory_order_relaxed);
}

} // namespace invpower
