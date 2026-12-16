#include "app_window.h"
#include "../../packaging/windows/resources.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace {
constexpr wchar_t debian[] = L"Debian 13";

int frame_metric(int metric, unsigned dpi)
{
    using MetricForDpiFn = int (WINAPI*)(int, UINT);
    static const auto fn = reinterpret_cast<MetricForDpiFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi")));
    const int val = fn ? fn(metric, dpi) : GetSystemMetrics(metric);
    return val > 0 ? val : GetSystemMetrics(metric);
}
}

AppWindow::AppWindow(std::wstring directory)
    : directory_(std::move(directory)), config_(read_config(directory_)) {}

AppWindow::~AppWindow()
{
    if (title_icon_) DestroyIcon(title_icon_);
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);
}

void AppWindow::rebuild_fonts()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);

    font_title_  = theme::make_ui_font(dpi_, 9, FW_SEMIBOLD);
    font_sub_    = theme::make_ui_font(dpi_, 8, FW_NORMAL);
}

void AppWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (terminal_) terminal_->set_dpi(dpi_);
    if (empty_view_) empty_view_->set_dpi(dpi_);
    if (settings_win_) settings_win_->set_dpi(dpi_);
}

bool AppWindow::create(HINSTANCE instance, const wchar_t* window_class, int show_cmd)
{
    WNDCLASSEXW cls{};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = dispatch;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = CreateSolidBrush(theme::canvas_bg);
    cls.lpszClassName = window_class;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KAPSEL));
    cls.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_KAPSEL),
                                                IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!RegisterClassExW(&cls)) return false;

    dpi_ = GetDpiForSystem();
    if (!dpi_) dpi_ = 96;

    const int width = px(1000);
    const int height = px(650);
    constexpr DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT work{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        x = work.left + std::max<LONG>(0, ((work.right - work.left) - width) / 2);
        y = work.top + std::max<LONG>(0, ((work.bottom - work.top) - height) / 2);
    }
    if (!CreateWindowExW(WS_EX_APPWINDOW, window_class, L"Kapsel - Debian 13", style,
                         x, y, width, height, nullptr, nullptr, instance, this))
        return false;

    ShowWindow(window_, show_cmd ? show_cmd : SW_SHOWNORMAL);
    UpdateWindow(window_);
    start_vm();
    return true;
}

int AppWindow::run()
{
    MSG msg{};
    BOOL res;
    while ((res = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return res < 0 ? 1 : static_cast<int>(msg.wParam);
}

LRESULT CALLBACK AppWindow::dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<AppWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

void AppWindow::start_vm(bool reinstall)
{
    if (state_ != VmState::Stopped) return;
    error_text_.clear();
    guest_title_.clear();
    terminal_->reset();
    terminal_->set_placeholder(reinstall ? L"正在重装 Debian 13…" : L"正在启动 Debian 13…");
    if (session_->start(config_, terminal_->cols(), terminal_->rows(), reinstall)) {
        state_ = reinstall ? VmState::Reinstalling : VmState::Starting;
    } else {
        error_text_ = L"无法启动 Debian 后台会话。";
    }
    update_visible_view();
    refresh_views();
}

void AppWindow::reinstall_debian()
{
    if (state_ == VmState::Reinstalling) return;
    if (state_ == VmState::Stopped) {
        start_vm(true);
        return;
    }
    // Wait for the worker to release the disk lock without blocking the window.
    reinstall_pending_ = true;
    state_ = VmState::Reinstalling;
    session_->stop();
    terminal_->reset();
    terminal_->set_placeholder(L"正在重装 Debian 13…");
    refresh_views();
}

void AppWindow::open_settings(SettingsWindow::Page page)
{
    if (!settings_win_ || state_ == VmState::Reinstalling) return;
    settings_win_->set_state(config_, state_ != VmState::Stopped);
    settings_win_->show(page);
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::update_visible_view()
{
    const bool active = state_ != VmState::Stopped;
    ShowWindow(terminal_->handle(), active ? SW_SHOW : SW_HIDE);
    ShowWindow(empty_view_->handle(), active ? SW_HIDE : SW_SHOW);
    focus_active_view();
}

void AppWindow::focus_active_view()
{
    if (settings_win_ && GetActiveWindow() == settings_win_->handle()) return;
    if (state_ != VmState::Stopped && terminal_) SetFocus(terminal_->handle());
    else if (empty_view_) SetFocus(empty_view_->handle());
}

void AppWindow::refresh_views()
{
    if (empty_view_) empty_view_->update(config_, error_text_);
    if (settings_win_) settings_win_->set_state(config_, state_ != VmState::Stopped);
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::layout_children()
{
    RECT client{};
    GetClientRect(window_, &client);
    update_chrome_rects(client);

    const int top = title_bar_height();
    const int w = std::max(0, static_cast<int>(client.right - client.left));
    const int h = std::max(0, static_cast<int>(client.bottom - top));

    auto place = [&](HWND child) {
        if (child) MoveWindow(child, 0, top, w, h, TRUE);
    };
    if (terminal_) place(terminal_->handle());
    if (empty_view_) place(empty_view_->handle());
}

void AppWindow::update_chrome_rects(const RECT& client)
{
    const int bar_h = title_bar_height();
    const int cap_w = px(46);
    const int tool_w = px(38);

    rc_close_ = {client.right - cap_w, 0, client.right, bar_h};
    rc_max_   = {rc_close_.left - cap_w, 0, rc_close_.left, bar_h};
    rc_min_   = {rc_max_.left - cap_w, 0, rc_max_.left, bar_h};

    const int rx = rc_min_.left - px(8);
    rc_settings_ = {rx - tool_w, px(4), rx, bar_h - px(4)};
}

AppWindow::ChromeHit AppWindow::hit_test_chrome(POINT pt) const
{
    if (PtInRect(&rc_close_, pt)) return HitClose;
    if (PtInRect(&rc_max_, pt)) return HitMax;
    if (PtInRect(&rc_min_, pt)) return HitMin;
    if (state_ != VmState::Reinstalling && PtInRect(&rc_settings_, pt)) return HitSettings;
    return HitNone;
}

void AppWindow::activate_chrome(ChromeHit hit)
{
    switch (hit) {
    case HitSettings:
        if (settings_win_ && settings_win_->visible()) settings_win_->hide();
        else open_settings(SettingsWindow::Page::General);
        break;
    case HitMin:
        ShowWindow(window_, SW_MINIMIZE);
        break;
    case HitMax:
        ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case HitClose:
        SendMessageW(window_, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

void AppWindow::on_vm_state(VmState next, LPARAM detail)
{
    if (reinstall_pending_) {
        if (next == VmState::Stopped) {
            reinstall_pending_ = false;
            state_ = VmState::Stopped;
            start_vm(true);
        }
        return;
    }

    if (state_ == VmState::Reinstalling && next == VmState::Starting) {
        config_ = AppConfig{};
        terminal_->set_font_size(config_.font_size);
    }
    state_ = next;
    switch (next) {
    case VmState::Preparing:
        terminal_->set_placeholder(L"正在初始化 Debian 13…");
        break;
    case VmState::Starting:
        terminal_->set_placeholder(L"正在启动 Debian 13…");
        break;
    case VmState::Stopped:
        if (detail && detail != ERROR_CANCELLED) error_text_ = session_->failure();
        update_visible_view();
        break;
    default:
        break;
    }
    refresh_views();
}

void AppWindow::on_empty_action(EmptyView::Action action)
{
    switch (action) {
    case EmptyView::Action::StartVm:       start_vm(); break;
    case EmptyView::Action::OpenSettings:  open_settings(SettingsWindow::Page::General); break;
    case EmptyView::Action::OpenLogs:      open_settings(SettingsWindow::Page::Logs); break;
    case EmptyView::Action::OpenFolder:    open_path(directory_ + L"\\data"); break;
    }
}

void AppWindow::open_path(const std::wstring& path) const
{
    CreateDirectoryW(path.c_str(), nullptr);
    ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void AppWindow::paint_chrome()
{
    PAINTSTRUCT ps{};
    HDC raw = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    update_chrome_rects(client);

    {
        theme::DoubleBuffer buf(raw, client);
        HDC dc = buf;
        const int bar_h = title_bar_height();

        // Always paint full client background dark so no white pixels ever bleed through
        theme::fill_rect(dc, client, theme::canvas_bg);

        // Top minimalist title bar
        theme::fill_rect(dc, {0, 0, client.right, bar_h}, theme::chrome_bg);
        theme::draw_hline(dc, 0, client.right, bar_h - 1, theme::border_subtle);

        int lx = px(13);
        const int ico_sz = px(18);
        if (title_icon_) {
            DrawIconEx(dc, lx, (bar_h - ico_sz) / 2, title_icon_, ico_sz, ico_sz, 0, nullptr, DI_NORMAL);
        }
        lx += ico_sz + px(10);

        const int right_bound = rc_settings_.left - px(16);
        SIZE name_sz{};
        {
            HGDIOBJ prev = SelectObject(dc, font_title_);
            GetTextExtentPoint32W(dc, debian, ARRAYSIZE(debian) - 1, &name_sz);
            SelectObject(dc, prev);
        }
        const int name_w = std::min<int>(name_sz.cx + px(2), std::max(0, right_bound - lx - px(24)));
        if (name_w > 0) {
            theme::draw_text(dc, debian, {lx, 0, lx + name_w, bar_h}, font_title_, theme::text_primary);
            lx += name_w + px(10);
        }

        const COLORREF dot =
            state_ == VmState::Running ? theme::status_ok :
            (state_ == VmState::Preparing || state_ == VmState::Starting ||
             state_ == VmState::Reinstalling) ? theme::status_warn :
            !error_text_.empty() ? theme::status_err : theme::status_idle;
        if (lx + px(8) < right_bound) {
            theme::draw_circle(dc, static_cast<float>(lx + px(3)), static_cast<float>(bar_h) * 0.5f,
                               static_cast<float>(std::max(3, px(3))), dot);
            lx += px(13);
        }

        std::wstring sub;
        if (state_ == VmState::Preparing) sub = L"准备磁盘…";
        else if (state_ == VmState::Starting) sub = L"启动中…";
        else if (state_ == VmState::Reinstalling) sub = L"重装中…";
        else if (state_ == VmState::Stopped) sub = error_text_.empty() ? L"已停止" : L"启动失败";
        else if (!guest_title_.empty() && guest_title_ != debian) sub = guest_title_;

        if (!sub.empty() && lx < right_bound) {
            theme::draw_text(dc, sub.c_str(), {lx, 0, right_bound, bar_h}, font_sub_, theme::text_muted);
        }

        // Settings gear icon button
        {
            const bool hov = hover_ == HitSettings;
            const bool prs = pressed_ == HitSettings;
            const bool open = settings_win_ && settings_win_->visible();
            if (hov || prs || open) {
                theme::draw_round_rect(dc, rc_settings_,
                                       (prs || open) ? theme::active_bg : theme::hover_bg,
                                       open ? theme::border_strong : theme::hover_bg, px(6));
            }
            const COLORREF col = state_ == VmState::Reinstalling ? theme::text_muted :
                                 open ? theme::accent : hov ? theme::text_primary : theme::text_secondary;
            theme::draw_icon(dc, theme::Icon::Settings, rc_settings_, col, dpi_);
        }

        // Subtle separator + native caption controls
        theme::draw_vline(dc, rc_min_.left - px(2), px(10), bar_h - px(10), theme::border_subtle);
        auto draw_cap = [&](ChromeHit id, const RECT& r, theme::Icon icon, bool is_close = false) {
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            if (is_close && (hov || prs)) {
                theme::fill_rect(dc, r, prs ? theme::close_press : theme::close_hover);
            } else if (prs) {
                theme::fill_rect(dc, r, theme::active_bg);
            } else if (hov) {
                theme::fill_rect(dc, r, theme::hover_bg);
            }
            const COLORREF col = (is_close && (hov || prs)) ? RGB(255, 255, 255) :
                                 hov ? theme::text_primary : theme::text_secondary;
            theme::draw_icon(dc, icon, r, col, dpi_);
        };
        draw_cap(HitMin, rc_min_, theme::Icon::Minimize);
        draw_cap(HitMax, rc_max_, IsZoomed(window_) ? theme::Icon::Restore : theme::Icon::Maximize);
        draw_cap(HitClose, rc_close_, theme::Icon::Close, true);
    }
    EndPaint(window_, &ps);
}

LRESULT AppWindow::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_CREATE: {
        dpi_ = theme::window_dpi(window_);
        rebuild_fonts();
        title_icon_ = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
            MAKEINTRESOURCEW(IDI_KAPSEL), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));

        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window_, 20, &dark, sizeof(dark));
        DwmSetWindowAttribute(window_, 19, &dark, sizeof(dark));
        const DWORD corners = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(window_, 33, &corners, sizeof(corners));
        const COLORREF border = theme::border_subtle;
        DwmSetWindowAttribute(window_, 34, &border, sizeof(border));
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(window_, &margins);

        session_ = std::make_unique<VmSession>(window_, directory_);

        TerminalView::Callbacks tcb{};
        tcb.on_input = [this](const char* data, size_t len) {
            if (session_ && state_ == VmState::Running) session_->send_console_input(data, len);
        };
        tcb.on_resize = [this](uint16_t cols, uint16_t rows) {
            if (session_) session_->resize_console(cols, rows);
        };
        tcb.on_font_size = [this](unsigned pt) {
            if (state_ == VmState::Reinstalling || config_.font_size == pt) return;
            config_.font_size = pt;
            write_config(directory_, config_);
            if (settings_win_) settings_win_->set_state(config_, state_ != VmState::Stopped);
        };
        tcb.on_title = [this](const std::wstring& title) {
            guest_title_ = title;
            InvalidateRect(window_, nullptr, FALSE);
        };
        tcb.on_open_settings = [this] {
            open_settings(SettingsWindow::Page::General);
        };
        terminal_ = std::make_unique<TerminalView>(window_, dpi_, config_.font_size, std::move(tcb));

        empty_view_ = std::make_unique<EmptyView>(window_, dpi_, [this](EmptyView::Action a) { on_empty_action(a); });

        SettingsWindow::Callbacks swcb{};
        swcb.on_closed = [this] {
            InvalidateRect(window_, nullptr, FALSE);
            SetForegroundWindow(window_);
            focus_active_view();
        };
        swcb.on_change = [this](const AppConfig& updated) {
            const bool font_changed = updated.font_size != config_.font_size;
            config_ = updated;
            const bool saved = write_config(directory_, config_);
            if (font_changed && terminal_) terminal_->set_font_size(config_.font_size);
            refresh_views();
            return saved;
        };
        swcb.on_open_data_folder = [this] { open_path(directory_ + L"\\data"); };
        swcb.on_open_logs_folder = [this] { open_path(session_->log_folder()); };
        swcb.on_reinstall = [this] { reinstall_debian(); };
        settings_win_ = std::make_unique<SettingsWindow>(window_, dpi_, session_->log_folder(), std::move(swcb));

        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        layout_children();
        return 0;
    }

    case WM_NCCALCSIZE:
        if (wp == TRUE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
            const LONG orig_top = params->rgrc[0].top;
            const LRESULT def = DefWindowProcW(window_, message, wp, lp);
            if (def != 0) return def;
            params->rgrc[0].top = orig_top;
            if (IsZoomed(window_)) {
                const int fy = frame_metric(SM_CYFRAME, dpi_) + frame_metric(SM_CXPADDEDBORDER, dpi_);
                params->rgrc[0].top += fy;
            }
            return 0;
        }
        return 0;

    case WM_NCHITTEST: {
        // Delegate left/right/bottom/corner sizing frames natively to Windows DWM!
        const LRESULT def_hit = DefWindowProcW(window_, message, wp, lp);
        if (def_hit != HTCLIENT) return def_hit;

        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(window_, &pt);
        RECT rc{};
        GetClientRect(window_, &rc);
        if (!IsZoomed(window_) && pt.y >= 0 && pt.y < px(5)) {
            if (pt.x < px(10)) return HTTOPLEFT;
            if (pt.x >= rc.right - px(10)) return HTTOPRIGHT;
            return HTTOP;
        }
        if (pt.y >= 0 && pt.y < title_bar_height()) {
            const ChromeHit hit = hit_test_chrome(pt);
            return hit != HitNone ? HTCLIENT : HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_NCRBUTTONUP:
        if (wp == HTCAPTION) {
            HMENU sys = GetSystemMenu(window_, FALSE);
            if (sys) {
                const UINT cmd = TrackPopupMenu(sys, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0, window_, nullptr);
                if (cmd) PostMessageW(window_, WM_SYSCOMMAND, cmd, 0);
            }
            return 0;
        }
        break;

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = px(600);
        mmi->ptMinTrackSize.y = px(400);
        return 0;
    }

    case WM_SIZE:
        layout_children();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        set_dpi(HIWORD(wp));
        const auto& suggested = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(window_, nullptr, suggested.left, suggested.top,
                     suggested.right - suggested.left, suggested.bottom - suggested.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout_children();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        paint_chrome();
        return 0;

    case WM_MOUSEMOVE: {
        const ChromeHit hit = hit_test_chrome({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != hover_) {
            hover_ = hit;
            InvalidateRect(window_, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }

    case WM_MOUSELEAVE:
        if (hover_ != HitNone) {
            hover_ = HitNone;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const ChromeHit hit = hit_test_chrome({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != HitNone) {
            pressed_ = hit;
            SetCapture(window_);
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP:
        if (pressed_ != HitNone) {
            const ChromeHit orig = pressed_;
            pressed_ = HitNone;
            ReleaseCapture();
            const ChromeHit hit = hit_test_chrome({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            InvalidateRect(window_, nullptr, FALSE);
            if (hit == orig) activate_chrome(orig);
        }
        return 0;

    case WM_CAPTURECHANGED:
        if (pressed_ != HitNone) {
            pressed_ = HitNone;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) focus_active_view();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;

    case KAPSEL_ACTIVATE_WINDOW:
        if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
        focus_active_view();
        return 0;

    case VM_STATE_MESSAGE:
        on_vm_state(static_cast<VmState>(wp), lp);
        return 0;

    case VM_CONSOLE_OUTPUT: {
        std::string chunk;
        if (session_ && session_->take_console_output(chunk) && !reinstall_pending_) {
            terminal_->append(chunk.data(), chunk.size());
        }
        return 0;
    }

    case WM_CLOSE:
        ShowWindow(window_, SW_HIDE);
        session_->stop();
        DestroyWindow(window_);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
