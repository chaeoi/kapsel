#include "screen_view.h"
#include "app/theme.h"

#include <windowsx.h>
#include <algorithm>

namespace {
uint32_t vk_to_x11_keysym(WPARAM vk)
{
    switch (vk) {
    case VK_BACK:   return 0xff08;
    case VK_TAB:    return 0xff09;
    case VK_RETURN: return 0xff0d;
    case VK_ESCAPE: return 0xff1b;
    case VK_HOME:   return 0xff50;
    case VK_LEFT:   return 0xff51;
    case VK_UP:     return 0xff52;
    case VK_RIGHT:  return 0xff53;
    case VK_DOWN:   return 0xff54;
    case VK_PRIOR:  return 0xff55;
    case VK_NEXT:   return 0xff56;
    case VK_END:    return 0xff57;
    case VK_INSERT: return 0xff63;
    case VK_DELETE: return 0xffff;
    case VK_SHIFT:  return 0xffe1;
    case VK_CONTROL:return 0xffe3;
    case VK_MENU:   return 0xffe9;
    default:
        if (vk >= VK_F1 && vk <= VK_F12) return 0xffbe + static_cast<uint32_t>(vk - VK_F1);
        if (vk >= 'A' && vk <= 'Z') return static_cast<uint32_t>(vk + 32);
        if (vk >= '0' && vk <= '9') return static_cast<uint32_t>(vk);
        if (vk == VK_SPACE) return 0x20;
        return 0;
    }
}

uint32_t lparam_to_xt_keycode(WPARAM vk, LPARAM lp)
{
    uint32_t sc = static_cast<uint32_t>((lp >> 16) & 0x7f);
    const bool extended = ((lp >> 24) & 1) != 0;
    if (!sc) sc = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC) & 0x7f;
    if (!sc) return 0;
    return extended ? (0x80u | sc) : sc;
}
}

ScreenView::ScreenView(HWND parent, unsigned dpi, Callbacks callbacks)
    : callbacks_(std::move(callbacks)), dpi_(dpi ? dpi : 96)
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"Kapsel.ScreenView";
        RegisterClassExW(&cls);
        registered = true;
    }
    font_ui_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    window_ = CreateWindowExW(0, L"Kapsel.ScreenView", L"",
        WS_CHILD | WS_TABSTOP | WS_CLIPCHILDREN,
        0, 0, 0, 0, parent, nullptr, inst, this);
}

ScreenView::~ScreenView()
{
    if (font_ui_) DeleteObject(font_ui_);
}

void ScreenView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    if (font_ui_) DeleteObject(font_ui_);
    font_ui_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    InvalidateRect(window_, nullptr, FALSE);
}

void ScreenView::set_placeholder(std::wstring text)
{
    placeholder_ = std::move(text);
    InvalidateRect(window_, nullptr, FALSE);
}

void ScreenView::clear()
{
    pixels_.clear();
    fb_w_ = 0;
    fb_h_ = 0;
    buttons_ = 0;
    InvalidateRect(window_, nullptr, FALSE);
}

void ScreenView::update_frame(std::vector<uint32_t> pixels, int width, int height)
{
    const bool changed = (width != fb_w_ || height != fb_h_);
    pixels_ = std::move(pixels);
    fb_w_ = width;
    fb_h_ = height;
    if (changed && callbacks_.on_resolution)
        callbacks_.on_resolution(fb_w_, fb_h_);
    InvalidateRect(window_, nullptr, FALSE);
}

RECT ScreenView::fit_rect(const RECT& client) const
{
    if (fb_w_ <= 0 || fb_h_ <= 0) return client;
    const int cw = client.right - client.left;
    const int ch = client.bottom - client.top;
    if (cw <= 0 || ch <= 0) return client;
    const double sx = static_cast<double>(cw) / fb_w_;
    const double sy = static_cast<double>(ch) / fb_h_;
    const double s = std::min(sx, sy);
    const int w = std::max(1, static_cast<int>(fb_w_ * s));
    const int h = std::max(1, static_cast<int>(fb_h_ * s));
    const int x = (cw - w) / 2;
    const int y = (ch - h) / 2;
    return {x, y, x + w, y + h};
}

RECT ScreenView::cad_button_rect(const RECT& client) const
{
    const int w = theme::scale(dpi_, 102);
    const int h = theme::scale(dpi_, 26);
    const int margin = theme::scale(dpi_, 10);
    return {client.right - margin - w, margin, client.right - margin, margin + h};
}

void ScreenView::send_mouse(LPARAM lp, uint8_t extra_mask)
{
    if (fb_w_ <= 0 || fb_h_ <= 0 || !callbacks_.on_pointer) return;
    RECT client{};
    GetClientRect(window_, &client);
    const RECT dst = fit_rect(client);
    const int dw = std::max(1, static_cast<int>(dst.right - dst.left));
    const int dh = std::max(1, static_cast<int>(dst.bottom - dst.top));
    const int mx = std::clamp(GET_X_LPARAM(lp) - static_cast<int>(dst.left), 0, dw - 1);
    const int my = std::clamp(GET_Y_LPARAM(lp) - static_cast<int>(dst.top), 0, dh - 1);
    const uint16_t gx = static_cast<uint16_t>(mx * fb_w_ / dw);
    const uint16_t gy = static_cast<uint16_t>(my * fb_h_ / dh);
    callbacks_.on_pointer(static_cast<uint8_t>(buttons_ | extra_mask), gx, gy);
}

void ScreenView::paint()
{
    PAINTSTRUCT ps{};
    HDC raw = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    {
        theme::DoubleBuffer buf(raw, client);
        HDC dc = buf;
        theme::fill_rect(dc, client, theme::canvas_bg);

        if (fb_w_ > 0 && fb_h_ > 0 && !pixels_.empty()) {
            const RECT dst = fit_rect(client);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
            bmi.bmiHeader.biWidth = fb_w_;
            bmi.bmiHeader.biHeight = -fb_h_; // top-down
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchDIBits(dc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top,
                          0, 0, fb_w_, fb_h_, pixels_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);

            const RECT cad = cad_button_rect(client);
            theme::draw_round_rect(dc, cad,
                                   cad_hover_ ? theme::hover_bg : theme::surface_bg,
                                   theme::border_strong, theme::scale(dpi_, 6));
            theme::draw_text(dc, L"Ctrl+Alt+Del", cad, font_ui_,
                             cad_hover_ ? theme::text_primary : theme::text_secondary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        } else {
            const wchar_t* msg = placeholder_.empty() ? L"正在等待图形输出…" : placeholder_.c_str();
            theme::draw_text(dc, msg, client, font_ui_, theme::text_muted,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK ScreenView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<ScreenView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<ScreenView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT ScreenView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        RECT client{};
        GetClientRect(window_, &client);
        const RECT cad = cad_button_rect(client);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (fb_w_ > 0 && PtInRect(&cad, pt)) {
            if (callbacks_.on_ctrl_alt_del) callbacks_.on_ctrl_alt_del();
            return 0;
        }
        buttons_ |= 1;
        send_mouse(lp);
        return 0;
    }
    case WM_LBUTTONUP:    buttons_ &= ~1; send_mouse(lp); return 0;
    case WM_MBUTTONDOWN:  SetFocus(window_); buttons_ |= 2; send_mouse(lp); return 0;
    case WM_MBUTTONUP:    buttons_ &= ~2; send_mouse(lp); return 0;
    case WM_RBUTTONDOWN:  SetFocus(window_); buttons_ |= 4; send_mouse(lp); return 0;
    case WM_RBUTTONUP:    buttons_ &= ~4; send_mouse(lp); return 0;
    case WM_MOUSEMOVE: {
        RECT client{};
        GetClientRect(window_, &client);
        const RECT cad = cad_button_rect(client);
        const bool over = fb_w_ > 0 && PtInRect(&cad, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (over != cad_hover_) {
            cad_hover_ = over;
            InvalidateRect(window_, &cad, FALSE);
        }
        if (!over) send_mouse(lp);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        const uint8_t bit = delta > 0 ? 8 : 16;
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(window_, &pt);
        const LPARAM client_lp = MAKELPARAM(pt.x, pt.y);
        send_mouse(client_lp, bit);
        send_mouse(client_lp, 0);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (callbacks_.on_key)
            callbacks_.on_key(true, vk_to_x11_keysym(wp), lparam_to_xt_keycode(wp, lp));
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (callbacks_.on_key)
            callbacks_.on_key(false, vk_to_x11_keysym(wp), lparam_to_xt_keycode(wp, lp));
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
