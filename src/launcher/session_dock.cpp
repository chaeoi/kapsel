#include "session_dock.h"
#include "window_style.h"

#include <dwmapi.h>
#include <algorithm>

namespace {
constexpr wchar_t dock_class[] = L"Kapsel.SessionDock";
constexpr ULONGLONG transition_duration = 180;
constexpr auto button_labels = std::array{L"主页", L"A+", L"A−", L"设置", L"日志", L"关机"};
constexpr int button_width = 52;
constexpr int button_height = 34;
constexpr int gap = 5;
constexpr int inset = 5;
constexpr UINT sync_message = WM_APP + 1;

int scaled(int value, unsigned dpi) { return MulDiv(value, dpi, 96); }
}

SessionDock* SessionDock::dock_ = nullptr;

SessionDock::~SessionDock() { detach(); }

void SessionDock::attach(HWND launcher, HWND guest, const RECT& origin)
{
    detach();
    if (!IsWindow(guest)) return;

    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.hInstance = instance;
    cls.lpfnWndProc = dispatch;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = dock_class;
    if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;

    launcher_ = launcher;
    guest_ = guest;
    origin_ = origin;
    dpi_ = GetDpiForWindow(guest);
    if (!dpi_) dpi_ = 96;
    if (!CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, dock_class, L"Kapsel 会话控制",
                         WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, nullptr, nullptr, instance, this))
        return;
    dock_ = this;
    foreground_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                       nullptr, window_event, 0, 0, WINEVENT_OUTOFCONTEXT);

    BOOL motion = FALSE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0) && motion &&
        origin.right > origin.left && origin.bottom > origin.top) {
        transition_start_ = GetTickCount64();
        SetTimer(window_, 1, 15, nullptr);
    }
    sync();
}

void SessionDock::detach()
{
    if (foreground_hook_) UnhookWinEvent(foreground_hook_);
    foreground_hook_ = nullptr;
    if (window_) DestroyWindow(window_);
    window_ = nullptr;
    guest_ = nullptr;
    transition_start_ = 0;
    if (dock_ == this) dock_ = nullptr;
}

bool SessionDock::is_dialog_message(MSG& message) const
{
    return window_ && IsWindowVisible(window_) && IsDialogMessageW(window_, &message);
}

void SessionDock::refresh()
{
    if (window_) sync();
}

void CALLBACK SessionDock::window_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
{
    if (dock_ && dock_->window_) PostMessageW(dock_->window_, sync_message, 0, 0);
}

RECT SessionDock::position() const
{
    RECT guest{};
    GetWindowRect(guest_, &guest);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(guest_, MONITOR_DEFAULTTONEAREST), &monitor)) {
        monitor.rcWork = guest;
    }
    const auto px = [this](int value) { return scaled(value, dpi_); };
    const auto& work = monitor.rcWork;
    const int rail_width = px(button_width + inset * 2);
    const int rail_height = px(button_height * static_cast<int>(buttons_.size()) +
                               gap * (static_cast<int>(buttons_.size()) - 1) + inset * 2);
    const int spacing = px(7);
    const int vertical_y = std::clamp<int>(guest.top + px(46), work.top,
                                          std::max<int>(work.top, work.bottom - rail_height));
    if (!IsZoomed(guest_) && guest.right + spacing + rail_width <= work.right &&
        guest.right >= work.left) {
        const LONG x = guest.right + spacing;
        return {x, vertical_y, x + rail_width, vertical_y + rail_height};
    }
    if (!IsZoomed(guest_) && guest.left - spacing - rail_width >= work.left &&
        guest.left <= work.right) {
        const LONG x = guest.left - spacing - rail_width;
        return {x, vertical_y, x + rail_width, vertical_y + rail_height};
    }

    const int width = px(button_width * static_cast<int>(buttons_.size()) +
                         gap * (static_cast<int>(buttons_.size()) - 1) + inset * 2);
    const int height = px(button_height + inset * 2);
    const int title_controls = px(146);
    const int x = std::clamp<int>(guest.right - title_controls - width, work.left,
                                  std::max<int>(work.left, work.right - width));
    const int y = std::clamp<int>(guest.top + px(3), work.top,
                                  std::max<int>(work.top, work.bottom - height));
    return {x, y, x + width, y + height};
}

void SessionDock::place(RECT rect)
{
    RECT previous{};
    GetWindowRect(window_, &previous);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (previous.right - previous.left != width || previous.bottom - previous.top != height) {
        const auto region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                                scaled(23, dpi_), scaled(23, dpi_));
        if (region && !SetWindowRgn(window_, region, TRUE)) DeleteObject(region);
    }
    if (!EqualRect(&previous, &rect) || !IsWindowVisible(window_)) {
        SetWindowPos(window_, HWND_TOP, rect.left, rect.top, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        layout();
    }
}

void SessionDock::sync()
{
    if (transition_start_ && GetTickCount64() - transition_start_ >= transition_duration) {
        transition_start_ = 0;
        KillTimer(window_, 1);
    }
    if (!IsWindow(guest_) || !IsWindowVisible(guest_) || IsIconic(guest_) ||
        IsWindowVisible(launcher_)) {
        ShowWindow(window_, SW_HIDE);
        return;
    }

    const HWND foreground = GetForegroundWindow();
    if (foreground && foreground != guest_ && foreground != window_ &&
        !IsChild(window_, foreground)) {
        ShowWindow(window_, SW_HIDE);
        return;
    }

    const unsigned dpi = GetDpiForWindow(guest_);
    if (dpi && dpi != dpi_) {
        dpi_ = dpi;
        DeleteObject(font_);
        font_ = ui_font(dpi_, 10, FW_SEMIBOLD, L"Microsoft YaHei UI");
    }

    const RECT target = position();
    horizontal_ = (target.right - target.left) > (target.bottom - target.top);
    RECT frame = target;
    if (transition_start_) {
        const auto elapsed = GetTickCount64() - transition_start_;
        const double time = std::min(1.0, static_cast<double>(elapsed) / transition_duration);
        const double progress = 1 - (1 - time) * (1 - time);
        const auto interpolate = [progress](LONG from, LONG to) {
            return from + static_cast<LONG>((to - from) * progress);
        };
        frame = {interpolate(origin_.left, target.left), interpolate(origin_.top, target.top),
                 interpolate(origin_.right, target.right), interpolate(origin_.bottom, target.bottom)};
    }
    place(frame);
}

void SessionDock::layout()
{
    const auto px = [this](int value) { return scaled(value, dpi_); };
    for (unsigned i = 0; i < buttons_.size(); ++i) {
        const int along = inset + static_cast<int>(i) * ((horizontal_ ? button_width : button_height) + gap);
        MoveWindow(buttons_[i], px(horizontal_ ? along : inset), px(horizontal_ ? inset : along),
                   px(button_width), px(button_height), TRUE);
    }
    InvalidateRect(window_, nullptr, FALSE);
}

void SessionDock::draw_button(const DRAWITEMSTRUCT& button) const
{
    const auto action = button.CtlID - 1;
    if (action >= buttons_.size()) return;
    const bool pressed = (button.itemState & ODS_SELECTED) != 0;
    auto rect = button.rcItem;
    const COLORREF base = pressed ? RGB(39, 68, 70) : RGB(30, 51, 56);
    fill_rect(button.hDC, rect, acrylic_ ? RGB(0, 0, 0) : glass_panel);
    if (pressed) InflateRect(&rect, -scaled(1, dpi_), -scaled(1, dpi_));
    round_rect(button.hDC, rect, base, glass_border, scaled(15, dpi_));
    draw_label(button.hDC, button_labels[action], rect, font_,
               action == buttons_.size() - 1 ? RGB(251, 195, 177) : glass_text, DT_CENTER);
    if (button.itemState & ODS_FOCUS) {
        InflateRect(&rect, -scaled(4, dpi_), -scaled(4, dpi_));
        DrawFocusRect(button.hDC, &rect);
    }
}

LRESULT CALLBACK SessionDock::dispatch(HWND window, UINT message, WPARAM param, LPARAM detail)
{
    if (message == WM_NCCREATE) {
        const auto self = static_cast<SessionDock*>(reinterpret_cast<CREATESTRUCTW*>(detail)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    const auto self = reinterpret_cast<SessionDock*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, param, detail) : DefWindowProcW(window, message, param, detail);
}

LRESULT SessionDock::handle(UINT message, WPARAM param, LPARAM detail)
{
    switch (message) {
    case WM_CREATE: {
        acrylic_ = apply_acrylic(window_);
        font_ = ui_font(dpi_, 10, FW_SEMIBOLD, L"Microsoft YaHei UI");
        const auto instance = GetModuleHandleW(nullptr);
        for (size_t i = 0; i < buttons_.size(); ++i) {
            buttons_[i] = CreateWindowW(L"BUTTON", button_labels[i],
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, window_,
                reinterpret_cast<HMENU>(i + 1), instance, nullptr);
            if (!buttons_[i]) return -1;
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc = BeginPaint(window_, &ps);
        RECT rect{};
        GetClientRect(window_, &rect);
        fill_rect(dc, ps.rcPaint, acrylic_ ? RGB(0, 0, 0) : glass_panel);
        const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
        const auto brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetDCPenColor(dc, glass_border);
        RoundRect(dc, 0, 0, rect.right, rect.bottom, scaled(23, dpi_), scaled(23, dpi_));
        SelectObject(dc, brush);
        SelectObject(dc, pen);
        EndPaint(window_, &ps);
        return 0;
    }
    case WM_DRAWITEM: draw_button(*reinterpret_cast<DRAWITEMSTRUCT*>(detail)); return TRUE;
    case WM_TIMER:
    case sync_message:
        sync();
        return 0;
    case WM_COMMAND: {
        constexpr WPARAM commands[] = {1, 0x140, 0x150, 2, 3, 4};
        const unsigned action = LOWORD(param) - 1;
        if (action < buttons_.size()) {
            const auto command = commands[action];
            if (command >= 0x100) {
                PostMessageW(guest_, WM_SYSCOMMAND, command, 0);
            } else {
                PostMessageW(launcher_, GUEST_COMMAND, command, 0);
            }
        }
        return 0;
    }
    case WM_DESTROY:
        if (font_) DeleteObject(font_);
        font_ = nullptr;
        return 0;
    }
    return DefWindowProcW(window_, message, param, detail);
}
