#include "launcher_window.h"
#include "window_style.h"

#include "../../packaging/windows/resources.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <utility>

namespace {
constexpr COLORREF surface = KAPSEL_TITLE_BG;
constexpr COLORREF panel = RGB(25, 25, 25);
constexpr COLORREF accent = RGB(172, 210, 230);
constexpr COLORREF muted = RGB(171, 171, 171);
constexpr COLORREF ink = RGB(21, 26, 29);
constexpr int client_width = 500;
constexpr int client_height = 295;
enum Button : unsigned { primary, settings, logs, stop };
constexpr UINT_PTR startup_timer = 1;
constexpr COLORREF text_color = RGB(222, 222, 222);

bool exists(const std::wstring& path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}
}

LauncherWindow::LauncherWindow(std::wstring directory) : directory_(std::move(directory)),
    settings_(read_settings(directory_)) {}

bool LauncherWindow::create(HINSTANCE instance, const wchar_t* window_class)
{
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = dispatch;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = window_class;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KAPSEL));
    cls.hIconSm = cls.hIcon;
    if (!RegisterClassExW(&cls)) return false;
    dpi_ = GetDpiForSystem();
    if (!dpi_) dpi_ = 96;
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT size{0, 0, px(client_width), px(client_height)};
    AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi_);
    if (!CreateWindowExW(0, window_class, L"Kapsel", style, CW_USEDEFAULT, CW_USEDEFAULT,
                         size.right - size.left, size.bottom - size.top,
                         nullptr, nullptr, instance, this)) return false;
    if (kapsel_install_title_bar(window_, FALSE)) {
        RECT client{};
        RECT frame{};
        GetClientRect(window_, &client);
        GetWindowRect(window_, &frame);
        SetWindowPos(window_, nullptr, 0, 0, frame.right - frame.left,
            frame.bottom - frame.top + px(client_height) - client.bottom,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    start();
    return true;
}

int LauncherWindow::run()
{
    MSG message{};
    BOOL result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (window_ && IsWindowVisible(window_) && IsDialogMessageW(window_, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}

LRESULT CALLBACK LauncherWindow::dispatch(HWND window, UINT message, WPARAM param, LPARAM data)
{
    if (message == WM_NCCREATE) {
        auto* launcher = static_cast<LauncherWindow*>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams);
        launcher->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(launcher));
    }
    auto* launcher = reinterpret_cast<LauncherWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return launcher ? launcher->handle(message, param, data) : DefWindowProcW(window, message, param, data);
}

int LauncherWindow::px(int value) const { return MulDiv(value, dpi_, 96); }

void LauncherWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    if (label_) DeleteObject(label_);
    if (title_) DeleteObject(title_);
    if (wordmark_) DeleteObject(wordmark_);
    label_ = ui_font(dpi_, 10, FW_NORMAL, L"Microsoft YaHei UI");
    title_ = ui_font(dpi_, 27, FW_SEMIBOLD, L"Microsoft YaHei UI");
    wordmark_ = ui_font(dpi_, 15, FW_SEMIBOLD, L"Segoe UI");
}

void LauncherWindow::layout()
{
    MoveWindow(buttons_[primary], px(47), px(171), px(168), px(43), TRUE);
    MoveWindow(buttons_[settings], px(386), px(18), px(88), px(36), TRUE);
    MoveWindow(buttons_[logs], px(397), px(245), px(77), px(32), TRUE);
    MoveWindow(buttons_[stop], px(283), px(245), px(104), px(32), TRUE);
}

void LauncherWindow::paint()
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(window_, &ps);
    fill_rect(dc, ps.rcPaint, surface);
    DrawIconEx(dc, px(25), px(19), mark_, px(35), px(35), 0, nullptr, DI_NORMAL);
    draw_label(dc, L"Kapsel", {px(68), px(18), px(215), px(56)}, wordmark_, text_color);

    round_rect(dc, {px(25), px(70), px(474), px(230)}, panel, RGB(48, 48, 48), px(22));
    draw_label(dc, L"虚拟机", {px(47), px(89), px(450), px(139)}, title_, text_color);
    draw_label(dc, L"kapsel.yml", {px(49), px(140), px(450), px(165)}, label_, muted);

    const COLORREF dot = state_ == VmState::StopTimeout ? RGB(247, 176, 92) :
                         state_ == VmState::Stopped ? RGB(115, 115, 115) : accent;
    round_rect(dc, {px(27), px(255), px(36), px(264)}, dot, dot, px(9));
    draw_label(dc, status_.c_str(), {px(45), px(244), px(278), px(276)}, label_, muted);
    EndPaint(window_, &ps);
}

bool LauncherWindow::draw_button(const DRAWITEMSTRUCT& button)
{
    if (button.CtlType != ODT_BUTTON) return false;
    const unsigned action = button.CtlID - 200;
    if (action >= buttons_.size()) return false;
    const bool pressed = (button.itemState & ODS_SELECTED) != 0;
    const bool disabled = (button.itemState & ODS_DISABLED) != 0;
    const bool main = action == primary;
    const bool destructive = action == stop && state_ == VmState::StopTimeout;
    const auto dc = button.hDC;
    RECT rect = button.rcItem;
    fill_rect(dc, rect, main ? panel : surface);
    const auto base = main ? (disabled ? RGB(134, 143, 148) : pressed ? RGB(147, 181, 199) : accent) :
                     destructive ? RGB(89, 51, 44) : pressed ? RGB(43, 43, 43) : panel;
    if (pressed) InflateRect(&rect, -px(1), -px(1));
    round_rect(dc, rect, base, main ? base : RGB(48, 48, 48), px(main ? 18 : 14));
    wchar_t text[48]{};
    GetWindowTextW(button.hwndItem, text, 48);
    draw_label(dc, text, rect, label_, main ? ink : destructive ? RGB(251, 195, 177) :
               disabled ? muted : text_color, DT_CENTER);
    if (button.itemState & ODS_FOCUS) {
        InflateRect(&rect, -px(4), -px(4));
        DrawFocusRect(dc, &rect);
    }
    return true;
}

void LauncherWindow::refresh()
{
    const bool idle = state_ == VmState::Stopped;
    const bool can_open = state_ == VmState::Running || state_ == VmState::Stopping ||
                          state_ == VmState::StopTimeout;
    SetWindowTextW(buttons_[primary], idle ? (recovery_available_ ? L"从 ISO 启动" : L"启动虚拟机") :
                   can_open ? L"打开虚拟机窗口" : L"正在启动…");
    EnableWindow(buttons_[primary], idle || can_open);
    SetWindowTextW(buttons_[stop], state_ == VmState::StopTimeout ? L"强制关闭…" :
                   state_ == VmState::Stopping ? L"正在关机…" : L"关机");
    const bool can_stop = state_ == VmState::Running || state_ == VmState::StopTimeout;
    EnableWindow(buttons_[stop], can_stop);
    const HMENU menu = GetSystemMenu(window_, FALSE);
    EnableMenuItem(menu, KAPSEL_OPEN, MF_BYCOMMAND | (idle || can_open ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, KAPSEL_SHUTDOWN, MF_BYCOMMAND | (can_stop ? MF_ENABLED : MF_GRAYED));
    InvalidateRect(window_, nullptr, FALSE);
}

void LauncherWindow::start(bool recover)
{
    if (state_ != VmState::Stopped || session_->active()) return;
    guest_window_ = nullptr;
    dismissed_ = false;
    recovery_available_ = false;
    if (session_->start(settings_, recover)) {
        state_ = VmState::Starting;
        status_ = L"正在启动虚拟机…";
        SetTimer(window_, startup_timer, 1200, nullptr);
    } else {
        status_ = L"无法启动后台会话";
        ShowWindow(window_, SW_RESTORE);
        MessageBoxW(window_, status_.c_str(), L"Kapsel 启动失败", MB_OK | MB_ICONERROR);
    }
    refresh();
}

void LauncherWindow::show_guest() const
{
    if (!IsWindow(guest_window_)) return;
    if (IsIconic(guest_window_) || !IsWindowVisible(guest_window_))
        ShowWindowAsync(guest_window_, SW_RESTORE);
    SetForegroundWindow(guest_window_);
}

void LauncherWindow::session_message(VmState state, LPARAM detail)
{
    state_ = state;
    switch (state) {
    case VmState::Preparing: status_ = L"正在准备虚拟硬盘…"; break;
    case VmState::Starting: status_ = L"正在启动虚拟机…"; break;
    case VmState::Running: {
        KillTimer(window_, startup_timer);
        guest_window_ = reinterpret_cast<HWND>(detail);
        status_ = L"虚拟机运行中";
        ShowWindow(window_, SW_HIDE);
        show_guest();
        break;
    }
    case VmState::Stopping:
        status_ = L"等待客户机关机…";
        break;
    case VmState::StopTimeout:
        status_ = L"客户机仍在运行，可以继续等待";
        if (!dismissed_) ShowWindow(window_, SW_RESTORE);
        break;
    case VmState::Stopped:
        KillTimer(window_, startup_timer);
        guest_window_ = nullptr;
        if (!detail || detail == ERROR_CANCELLED) {
            if (dismissed_ || !IsWindowVisible(window_)) {
                DestroyWindow(window_);
                return;
            }
            status_ = L"虚拟机已关闭";
        } else {
            recovery_available_ = session_->can_recover();
            status_ = L"虚拟机启动或运行失败";
            ShowWindow(window_, SW_RESTORE);
            refresh();
            auto error = session_->failure();
            if (recovery_available_) error += L"\n\n可点击「从 ISO 启动」，在新磁盘上安装系统。";
            MessageBoxW(window_, error.c_str(), L"Kapsel 会话错误", MB_OK | MB_ICONERROR);
        }
        if (dismissed_ && !IsWindowVisible(window_)) {
            DestroyWindow(window_);
            return;
        }
        SetFocus(buttons_[primary]);
        break;
    }
    refresh();
}

void LauncherWindow::show_logs(HWND owner) const
{
    const auto folder = session_->log_folder();
    if (!exists(folder)) {
        MessageBoxW(owner, L"启动虚拟机后可以在这里查看日志。", L"日志", MB_OK | MB_ICONINFORMATION);
        return;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"查看启动器日志");
    AppendMenuW(menu, MF_STRING, 2, L"查看 QEMU 输出");
    AppendMenuW(menu, MF_STRING, 3, L"打开日志目录");
    RECT anchor{};
    GetWindowRect(buttons_[logs], &anchor);
    POINT cursor{anchor.right, anchor.top};
    if (owner != window_) GetCursorPos(&cursor);
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_BOTTOMALIGN,
                                      cursor.x, cursor.y, 0, owner, nullptr);
    DestroyMenu(menu);
    if (!choice) return;
    const auto path = choice == 1 ? folder + L"\\kapsel.log" : choice == 2 ? folder + L"\\qemu.log" : folder;
    ShellExecuteW(owner, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void LauncherWindow::open_settings(HWND owner)
{
    auto edited = settings_;
    if (edit_settings(owner, directory_, edited)) {
        settings_ = std::move(edited);
        if (state_ == VmState::Stopped) status_ = L"设置已保存";
        refresh();
    }
}

LRESULT LauncherWindow::handle(UINT message, WPARAM param, LPARAM data)
{
    switch (message) {
    case WM_CREATE: {
        set_dpi(GetDpiForWindow(window_));
        const auto instance = GetModuleHandleW(nullptr);
        mark_ = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KAPSEL));
        session_ = std::make_unique<VmSession>(window_, directory_);
        const auto controller = std::to_wstring(reinterpret_cast<UINT_PTR>(window_));
        SetEnvironmentVariableW(L"KAPSEL_CONTROL_WINDOW", controller.c_str());
        const wchar_t* names[] = {L"启动虚拟机", L"设置", L"日志", L"关机"};
        for (size_t index = 0; index < buttons_.size(); ++index) {
            buttons_[index] = CreateWindowW(L"BUTTON", names[index],
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0, window_,
                reinterpret_cast<HMENU>(200 + index), instance, nullptr);
            if (!buttons_[index]) return -1;
        }
        const HMENU menu = GetSystemMenu(window_, FALSE);
        InsertMenuW(menu, 0, MF_BYPOSITION | MF_STRING, KAPSEL_OPEN, L"打开虚拟机");
        InsertMenuW(menu, 1, MF_BYPOSITION | MF_STRING, KAPSEL_SETTINGS, L"设置");
        InsertMenuW(menu, 2, MF_BYPOSITION | MF_STRING, KAPSEL_LOGS, L"日志");
        InsertMenuW(menu, 3, MF_BYPOSITION | MF_STRING, KAPSEL_SHUTDOWN, L"关机");
        InsertMenuW(menu, 4, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
        layout();
        refresh();
        return 0;
    }
    case KAPSEL_SHOW_LAUNCHER:
        dismissed_ = false;
        ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
        return 0;
    case KAPSEL_ACTIVATE_SESSION:
        if (state_ == VmState::Stopped && !IsWindowVisible(window_)) start();
        else if (IsWindow(guest_window_)) show_guest();
        else handle(KAPSEL_SHOW_LAUNCHER, 0, 0);
        return 0;
    case WM_TIMER:
        if (param == startup_timer) {
            KillTimer(window_, startup_timer);
            if (!dismissed_ && (state_ == VmState::Starting || state_ == VmState::Preparing))
                ShowWindow(window_, SW_SHOWNOACTIVATE);
            return 0;
        }
        break;
    case KAPSEL_GUEST_COMMAND:
        if (reinterpret_cast<HWND>(data) != guest_window_ || !IsWindow(guest_window_))
            return 0;
        switch (param) {
        case KAPSEL_OPEN: return handle(KAPSEL_SHOW_LAUNCHER, 0, 0);
        case KAPSEL_SETTINGS: open_settings(guest_window_); return 0;
        case KAPSEL_LOGS: show_logs(guest_window_); return 0;
        case KAPSEL_SHUTDOWN: break;
        default: return 0;
        }
        dismissed_ = false;
        return handle(WM_COMMAND, 200 + stop, 0);
    case WM_SYSCOMMAND:
        switch (param) {
        case KAPSEL_OPEN: return handle(WM_COMMAND, 200 + primary, 0);
        case KAPSEL_SETTINGS: open_settings(window_); return 0;
        case KAPSEL_LOGS: show_logs(window_); return 0;
        case KAPSEL_SHUTDOWN: return handle(WM_COMMAND, 200 + stop, 0);
        case KAPSEL_SESSION_MENU: kapsel_show_session_menu(window_); return 0;
        }
        break;
    case VM_MESSAGE:
        session_message(static_cast<VmState>(param - 1), data);
        return 0;
    case VM_CONFIG_NOTICE: {
        const std::unique_ptr<std::wstring> message(reinterpret_cast<std::wstring*>(data));
        MessageBoxW(IsWindow(guest_window_) ? guest_window_ : window_, message->c_str(),
                    L"Kapsel", MB_OK | MB_ICONWARNING);
        return 0;
    }
    case WM_DPICHANGED: {
        set_dpi(HIWORD(param));
        const auto& rect = *reinterpret_cast<RECT*>(data);
        SetWindowPos(window_, nullptr, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_DRAWITEM: return draw_button(*reinterpret_cast<DRAWITEMSTRUCT*>(data));
    case WM_COMMAND:
        switch (static_cast<unsigned>(LOWORD(param)) - 200) {
        case primary:
            if (state_ == VmState::Stopped) start(recovery_available_);
            else show_guest();
            return 0;
        case settings: open_settings(window_); return 0;
        case logs: show_logs(window_); return 0;
        case stop:
            if (state_ == VmState::Running) {
                session_->shutdown(false);
                state_ = VmState::Stopping;
                status_ = L"等待客户机关机…";
                refresh();
            } else if (state_ == VmState::StopTimeout &&
                       MessageBoxW(window_, L"强制关闭可能丢失客户机中未保存的内容。",
                                   L"强制关闭虚拟机", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK) {
                if (state_ == VmState::StopTimeout) session_->shutdown(true);
            }
            return 0;
        }
        break;
    case WM_CLOSE:
        if (state_ != VmState::Stopped) {
            dismissed_ = true;
            ShowWindow(window_, SW_HIDE);
        } else {
            DestroyWindow(window_);
        }
        return 0;
    case WM_DESTROY:
        if (label_) DeleteObject(label_);
        if (title_) DeleteObject(title_);
        if (wordmark_) DeleteObject(wordmark_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, param, data);
}
