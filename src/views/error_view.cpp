#include "error_view.h"

#include <windowsx.h>
#include <algorithm>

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

    font_title_ = theme::make_ui_font(dpi_, 17, FW_SEMIBOLD);
    font_sub_   = theme::make_ui_font(dpi_, 10, FW_NORMAL);
    font_btn_   = theme::make_ui_font(dpi_, 10, FW_SEMIBOLD);
    font_link_  = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void ErrorView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    InvalidateRect(window_, nullptr, FALSE);
}

void ErrorView::update(const std::wstring& error_text, bool installing)
{
    installing_ = installing;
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

        const int cx = cw / 2;
        const int top = std::max(s(12), (ch - s(258)) / 2);
        const UINT centered = DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
        const RECT badge{cx - s(26), top, cx + s(26), top + s(52)};
        theme::draw_round_rect(dc, badge, theme::danger_bg, theme::danger_bg, s(16));
        theme::draw_icon(dc, theme::Icon::Alert, badge, theme::status_err, dpi_, 26);
        theme::draw_text(dc, installing_ ? L"Debian 安装未完成" : L"无法运行 Debian",
                         {0, top + s(66), cw, top + s(100)}, font_title_, theme::text_primary, centered);

        const int width = std::min(s(520), cw - s(48));
        RECT detail{cx - width / 2, top + s(110), cx + width / 2, top + s(160)};
        theme::draw_text(dc, error_text_.c_str(), detail, font_sub_, theme::text_secondary,
                         DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        const RECT retry{cx - s(66), top + s(169), cx + s(66), top + s(207)};
        items_.push_back({Action::StartVm, retry});
        const auto bg = pressed_ == 0 ? theme::accent_press : hover_ == 0 ? theme::accent_hover : theme::accent;
        theme::draw_round_rect(dc, retry, bg, bg, s(9));
        theme::draw_icon(dc, theme::Icon::Refresh, {cx - s(26), retry.top, cx - s(8), retry.bottom},
                         theme::accent_ink, dpi_, 16);
        theme::draw_text(dc, L"重试", {cx, retry.top, retry.right, retry.bottom}, font_btn_, theme::accent_ink);

        const struct { Action action; theme::Icon icon; const wchar_t* label; int width; } links[] = {
            {Action::OpenLogs,     theme::Icon::Logs,     L"查看日志",     s(96)},
            {Action::OpenSettings, theme::Icon::Settings, L"设置",         s(72)},
            {Action::OpenFolder,   theme::Icon::Folder,   L"打开数据目录", s(120)},
        };
        int x = cx - (links[0].width + links[1].width + links[2].width + s(16)) / 2;
        for (const auto& link : links) {
            const RECT r{x, top + s(224), x + link.width, top + s(256)};
            const int idx = static_cast<int>(items_.size());
            items_.push_back({link.action, r});
            const bool hot = hover_ == idx || pressed_ == idx;
            if (hot) theme::draw_round_rect(dc, r, theme::surface_bg, theme::surface_bg, s(7));
            const auto color = hot ? theme::accent : theme::text_secondary;
            theme::draw_icon(dc, link.icon, {x + s(10), r.top, x + s(28), r.bottom}, color, dpi_, 16);
            theme::draw_text(dc, link.label, {x + s(34), r.top, r.right, r.bottom}, font_link_, color);
            x = r.right + s(8);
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
