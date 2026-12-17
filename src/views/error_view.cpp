#include "error_view.h"

#include <windowsx.h>
#include <algorithm>
#include <cwchar>

ErrorView::ErrorView(HWND parent, unsigned dpi, std::function<void(Action)> on_action)
    : on_action_(std::move(on_action)), dpi_(dpi ? dpi : 96)
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"Kapsel.ErrorView";
        RegisterClassExW(&cls);
        registered = true;
    }
    rebuild_fonts();
    window_ = CreateWindowExW(0, L"Kapsel.ErrorView", L"",
        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, inst, this);
}

ErrorView::~ErrorView()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_btn_) DeleteObject(font_btn_);
    if (font_link_) DeleteObject(font_link_);
}

void ErrorView::rebuild_fonts()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_btn_) DeleteObject(font_btn_);
    if (font_link_) DeleteObject(font_link_);

    font_title_ = theme::make_ui_font(dpi_, 20, FW_SEMIBOLD);
    font_sub_   = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_btn_   = theme::make_ui_font(dpi_, 10, FW_SEMIBOLD);
    font_link_  = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void ErrorView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    InvalidateRect(window_, nullptr, FALSE);
}

void ErrorView::update(const std::wstring& error_text)
{
    error_text_ = error_text;
    InvalidateRect(window_, nullptr, FALSE);
}

int ErrorView::hit_test(POINT pt) const
{
    for (size_t i = 0; i < items_.size(); ++i) {
        if (PtInRect(&items_[i].rect, pt)) return static_cast<int>(i);
    }
    return -1;
}

void ErrorView::paint()
{
    PAINTSTRUCT ps{};
    HDC raw = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    items_.clear();

    {
        theme::DoubleBuffer buf(raw, client);
        HDC dc = buf;
        const auto s = [&](int v) { return theme::scale(dpi_, v); };
        theme::fill_rect(dc, client, theme::canvas_bg);

        const int cw = client.right - client.left;
        const int ch = client.bottom - client.top;

        const int ew = std::min(s(460), cw - s(48));
        int y = std::max(s(16), (ch - s(226)) / 2);
        theme::draw_text(dc, L"虚拟机运行失败",
                         {s(24), y, cw - s(24), y + s(36)}, font_title_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        y += s(52);
        RECT erc{(cw - ew) / 2, y, (cw + ew) / 2, y + s(72)};
        theme::draw_round_rect(dc, erc, theme::danger_bg, theme::danger_border, s(10));
        theme::draw_icon(dc, theme::Icon::Alert, {erc.left + s(14), erc.top, erc.left + s(34), erc.bottom},
                         theme::danger_text, dpi_);
        theme::draw_text(dc, error_text_.c_str(),
                         {erc.left + s(40), erc.top + s(10), erc.right - s(14), erc.bottom - s(10)},
                         font_sub_, theme::danger_text, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
        y = erc.bottom + s(20);
        const int btn_h = s(40);
        auto draw_primary_pill = [&](const RECT& r, int idx, const wchar_t* label) {
            const COLORREF bg = pressed_ == idx ? theme::accent_press :
                                hover_ == idx ? theme::accent_hover : theme::accent;
            theme::draw_round_rect(dc, r, bg, bg, btn_h / 2);
            SIZE tsz{};
            HGDIOBJ prev = SelectObject(dc, font_btn_);
            GetTextExtentPoint32W(dc, label, static_cast<int>(wcslen(label)), &tsz);
            SelectObject(dc, prev);
            const int icon_w = s(14);
            const int gap_x = s(7);
            const int group_w = icon_w + gap_x + static_cast<int>(tsz.cx);
            const int gx = r.left + ((r.right - r.left) - group_w) / 2;
            theme::draw_icon(dc, theme::Icon::Play, {gx, r.top, gx + icon_w, r.bottom}, theme::accent_ink, dpi_);
            theme::draw_text(dc, label, {gx + icon_w + gap_x, r.top, r.right - s(8), r.bottom},
                             font_btn_, theme::accent_ink);
        };

        const int bw = s(156);
        RECT button{(cw - bw) / 2, y, (cw + bw) / 2, y + btn_h};
        items_.push_back({Action::StartVm, button});
        draw_primary_pill(button, 0, L"重试");
        y += btn_h + s(18);

        const struct { Action action; const wchar_t* label; int w; } links[] = {
            {Action::OpenSettings, L"设置", s(44)},
            {Action::OpenLogs,     L"查看日志",   s(66)},
            {Action::OpenFolder,   L"打开数据目录", s(82)},
        };
        const int sep_w = s(16);
        int total_lw = links[0].w + links[1].w + links[2].w + sep_w * 2;
        int lx = (cw - total_lw) / 2;
        for (int i = 0; i < 3; ++i) {
            RECT lr{lx, y, lx + links[i].w, y + s(24)};
            const int idx = static_cast<int>(items_.size());
            items_.push_back({links[i].action, lr});
            theme::draw_text(dc, links[i].label, lr, font_link_,
                             hover_ == idx ? theme::accent : theme::text_muted,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            lx += links[i].w;
            if (i < 2) {
                theme::draw_text(dc, L"·", {lx, y, lx + sep_w, y + s(24)}, font_link_, theme::border_strong,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                lx += sep_w;
            }
        }
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK ErrorView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<ErrorView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<ErrorView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT ErrorView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_KEYDOWN:
        if (wp == VK_RETURN && on_action_) { on_action_(Action::StartVm); return 0; }
        if (wp == VK_OEM_COMMA && (GetKeyState(VK_CONTROL) & 0x8000) && on_action_) {
            on_action_(Action::OpenSettings);
            return 0;
        }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_MOUSEMOVE: {
        const int hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != hover_) {
            hover_ = hit;
            InvalidateRect(window_, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover_ != -1) {
            hover_ = -1;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        const int hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit >= 0) {
            pressed_ = hit;
            SetCapture(window_);
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (pressed_ >= 0) {
            const int orig = pressed_;
            pressed_ = -1;
            ReleaseCapture();
            const int hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            InvalidateRect(window_, nullptr, FALSE);
            if (hit == orig && orig < static_cast<int>(items_.size()) && on_action_)
                on_action_(items_[static_cast<size_t>(orig)].action);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (pressed_ != -1) {
            pressed_ = -1;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
