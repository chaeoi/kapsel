#include "virtualization/debian_installer.h"
#include "app_window.h"
#include "../../packaging/windows/resources.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace {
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

    font_title_  = theme::make_ui_font(dpi_, 10, FW_SEMIBOLD);
    font_sub_    = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void AppWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (terminal_) terminal_->set_dpi(dpi_);
    if (error_view_) error_view_->set_dpi(dpi_);
    if (settings_win_) settings_win_->set_dpi(dpi_);
    if (setup_win_) setup_win_->set_dpi(dpi_);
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

    int width = px(1000);
    int height = px(650);
    constexpr DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT work{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        width = std::min<int>(width, work.right - work.left);
        height = std::min<int>(height, work.bottom - work.top);
        x = work.left + std::max<LONG>(0, ((work.right - work.left) - width) / 2);
        y = work.top + std::max<LONG>(0, ((work.bottom - work.top) - height) / 2);
    }
    if (!CreateWindowExW(WS_EX_APPWINDOW, window_class, L"Kapsel", style,
                         x, y, width, height, nullptr, nullptr, instance, this))
        return false;

    ShowWindow(window_, show_cmd ? show_cmd : SW_SHOWNORMAL);
    UpdateWindow(window_);
    if (disk_installed()) {
        start_vm();
    } else {
        terminal_->reset();
        terminal_->set_placeholder(L"请完成配置以安装 Debian 13");
        open_setup(SetupWindow::Mode::Initial);
    }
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
    install_failed_ = false;
    guest_title_.clear();
    terminal_->reset();
    terminal_->set_placeholder(reinstall ? L"正在重装 Debian 13…" : L"正在启动 Debian 13…");
    if (session_->start(reinstall ? install_config_ : config_, terminal_->cols(), terminal_->rows(), reinstall)) {
        state_ = reinstall ? VmState::Reinstalling : VmState::Starting;
    } else {
        error_text_ = L"无法启动 Debian 后台会话。";
    }
    update_visible_view();
    refresh_views();
}

void AppWindow::restart_vm(AfterStop action)
{
    if (after_stop_ != AfterStop::None || state_ == VmState::Reinstalling) return;
    const bool reinstall = action == AfterStop::Reinstall;
    if (state_ == VmState::Stopped) {
        start_vm(reinstall);
        return;
    }
    // Wait for the worker to release the disk lock without blocking the window.
    after_stop_ = action;
    state_ = reinstall ? VmState::Reinstalling : VmState::Starting;
    session_->stop();
    terminal_->reset();
    terminal_->set_placeholder(reinstall ? L"正在重装 Debian 13…" : L"正在重启 Debian 13…");
    refresh_views();
}

void AppWindow::open_settings(SettingsWindow::Page page)
{
    if (!settings_win_ || state_ == VmState::Reinstalling) return;
    if (setup_win_ && setup_win_->visible()) return;
    settings_win_->set_state(config_, state_ != VmState::Stopped);
    settings_win_->show(page);
    InvalidateRect(window_, nullptr, FALSE);
}

bool AppWindow::disk_installed() const
{
    const std::wstring path = directory_ + L"\\data\\system.qcow2";
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

void AppWindow::open_setup(SetupWindow::Mode mode)
{
    if (!setup_win_ || state_ == VmState::Reinstalling || after_stop_ != AfterStop::None) return;
    setup_mode_ = mode;
    if (settings_win_ && settings_win_->visible()) settings_win_->hide();
    setup_win_->show(mode, mode == SetupWindow::Mode::Initial ? config_ : AppConfig{});
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::on_setup_confirm(const AppConfig& config)
{
    InvalidateRect(window_, nullptr, FALSE);
    if (setup_mode_ == SetupWindow::Mode::Initial) {
        if (state_ != VmState::Stopped) return;
        config_ = config;
        start_vm(false);
    } else {
        install_config_ = config;
        restart_vm(AfterStop::Reinstall);
    }
}

void AppWindow::on_setup_cancel()
{
    if (setup_mode_ == SetupWindow::Mode::Initial && state_ == VmState::Stopped) {
        SendMessageW(window_, WM_CLOSE, 0, 0);
        return;
    }
    InvalidateRect(window_, nullptr, FALSE);
    focus_active_view();
}

void AppWindow::update_visible_view()
{
    const bool active = state_ != VmState::Stopped;
    ShowWindow(terminal_->handle(), active ? SW_SHOW : SW_HIDE);
    ShowWindow(error_view_->handle(), active ? SW_HIDE : SW_SHOW);
    focus_active_view();
}

void AppWindow::focus_active_view()
{
    if (settings_win_ && GetActiveWindow() == settings_win_->handle()) return;
    if (setup_win_ && GetActiveWindow() == setup_win_->handle()) return;
    if (state_ != VmState::Stopped && terminal_) SetFocus(terminal_->handle());
    else if (error_view_) SetFocus(error_view_->handle());
}

void AppWindow::refresh_views()
{
    if (error_view_) error_view_->update(error_text_, install_failed_);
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
    if (error_view_) place(error_view_->handle());
}

void AppWindow::update_chrome_rects(const RECT& client)
{
    const int bar_h = title_bar_height();
    const int cap_w = px(46);
    const int tool_w = px(32);
    const int tool_h = px(30);
    const int gap = px(4);

    rc_close_ = {client.right - cap_w, 0, client.right, bar_h};
    rc_max_   = {rc_close_.left - cap_w, 0, rc_close_.left, bar_h};
    rc_min_   = {rc_max_.left - cap_w, 0, rc_max_.left, bar_h};

    const int cy = (bar_h - tool_h) / 2;
    const int rx = rc_min_.left - px(10);
    rc_settings_ = {rx - tool_w, cy, rx, cy + tool_h};
    rc_restart_ = {rc_settings_.left - gap - tool_w, cy, rc_settings_.left - gap, cy + tool_h};
}

AppWindow::ChromeHit AppWindow::hit_test_chrome(POINT pt) const
{
    if (PtInRect(&rc_close_, pt)) return HitClose;
    if (PtInRect(&rc_max_, pt)) return HitMax;
    if (PtInRect(&rc_min_, pt)) return HitMin;
    if (setup_win_ && setup_win_->visible()) return HitNone;
    if (state_ == VmState::Running && PtInRect(&rc_restart_, pt)) return HitRestart;
    if (state_ != VmState::Reinstalling && PtInRect(&rc_settings_, pt)) return HitSettings;
    return HitNone;
}

void AppWindow::activate_chrome(ChromeHit hit)
{
    switch (hit) {
    case HitRestart:
        if (settings_win_->visible()) settings_win_->hide();
        restart_vm(AfterStop::Restart);
        break;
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
    if (after_stop_ != AfterStop::None) {
        if (next == VmState::Stopped) {
            const bool reinstall = after_stop_ == AfterStop::Reinstall;
            after_stop_ = AfterStop::None;
            state_ = VmState::Stopped;
            start_vm(reinstall);
        }
        return;
    }

    if (state_ == VmState::Reinstalling && next == VmState::Preparing) {
        config_ = install_config_;
        terminal_->set_font_size(config_.font_size);
    }
    install_failed_ = next == VmState::Stopped && (state_ == VmState::Preparing || state_ == VmState::Reinstalling);
    state_ = next;
    switch (next) {
    case VmState::Preparing:
        terminal_->set_placeholder(L"正在准备 Debian 网络安装…");
        break;
    case VmState::Starting:
        terminal_->set_placeholder(L"正在启动 Debian 13…");
        break;
    case VmState::Stopped:
        if (!detail || detail == ERROR_CANCELLED) {
            DestroyWindow(window_);
            return;
        }
        error_text_ = session_->failure();
        update_visible_view();
        break;
    default:
        break;
    }
    refresh_views();
}

void AppWindow::on_error_action(ErrorView::Action action)
{
    switch (action) {
    case ErrorView::Action::StartVm:       start_vm(); break;
    case ErrorView::Action::OpenSettings:  open_settings(SettingsWindow::Page::General); break;
    case ErrorView::Action::OpenLogs:      open_settings(SettingsWindow::Page::Logs); break;
    case ErrorView::Action::OpenFolder:    open_path(directory_ + L"\\data"); break;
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
        lx += ico_sz + px(8);
        theme::draw_text(dc, L"Kapsel", {lx, 0, lx + px(58), bar_h}, font_title_, theme::text_primary);
        lx += px(61);
        theme::draw_vline(dc, lx, px(12), bar_h - px(12), theme::border_strong);
        lx += px(15);

        const int right_bound = rc_restart_.left - px(12);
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
        if (state_ == VmState::Preparing) sub = L"安装中…";
        else if (after_stop_ == AfterStop::Restart) sub = L"重启中…";
        else if (state_ == VmState::Starting) sub = L"启动中…";
        else if (state_ == VmState::Reinstalling) sub = L"重装中…";
        else if (state_ == VmState::Running) sub = guest_title_.empty() ? L"Debian 13" : guest_title_;
        else sub = error_text_.empty() ? L"等待配置" : L"已停止";

        if (!sub.empty() && lx < right_bound) {
            theme::draw_text(dc, sub.c_str(), {lx, 0, right_bound, bar_h}, font_sub_, theme::text_secondary);
        }

        if (state_ == VmState::Running) {
            const bool hov = hover_ == HitRestart;
            const bool prs = pressed_ == HitRestart;
            if (hov || prs) {
                theme::draw_round_rect(dc, rc_restart_,
                                       prs ? theme::active_bg : theme::hover_bg,
                                       prs ? theme::border_strong : theme::border_subtle, px(7));
            }
            theme::draw_icon(dc, theme::Icon::Refresh, rc_restart_,
                             hov || prs ? theme::text_primary : theme::text_secondary, dpi_);
        }

        // Settings gear icon button
        {
            const bool hov = hover_ == HitSettings;
            const bool prs = pressed_ == HitSettings;
            const bool open = settings_win_ && settings_win_->visible();
            if (hov || prs || open) {
                theme::draw_round_rect(dc, rc_settings_,
                                       (prs || open) ? theme::active_bg : theme::hover_bg,
                                       (prs || open) ? theme::border_strong : theme::border_subtle, px(7));
            }
            const COLORREF col = (state_ == VmState::Reinstalling || setup_win_->visible()) ? theme::text_muted :
                                 open ? theme::accent : hov ? theme::text_primary : theme::text_secondary;
            theme::draw_icon(dc, theme::Icon::Settings, rc_settings_, col, dpi_, 20);
        }

        // Subtle separator + native caption controls
        theme::draw_vline(dc, rc_min_.left - px(4), px(10), bar_h - px(10), theme::border_subtle);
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
            if (session_ && state_ == VmState::Running && !session_->send_console_input(data, len))
                terminal_->show_notice(L"输入队列已满，本次输入未发送，请稍后重试");
        };
        tcb.on_resize = [this](uint16_t cols, uint16_t rows) {
            if (session_) session_->resize_console(cols, rows);
        };
        tcb.on_font_size = [this](unsigned pt) {
            if (state_ == VmState::Reinstalling || config_.font_size == pt) return;
            config_.font_size = pt;
            if (!write_config(directory_, config_)) terminal_->show_notice(L"字号仅在本次会话生效，无法保存配置");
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

        error_view_ = std::make_unique<ErrorView>(window_, dpi_, [this](ErrorView::Action a) { on_error_action(a); });

        SettingsWindow::Callbacks swcb{};
        swcb.on_closed = [this] {
            InvalidateRect(window_, nullptr, FALSE);
            SetForegroundWindow(window_);
            focus_active_view();
        };
        swcb.on_change = [this](const AppConfig& updated) {
            const bool font_changed = updated.font_size != config_.font_size;
            if (!write_config(directory_, updated)) {
                refresh_views();
                return false;
            }
            config_ = updated;
            if (font_changed && terminal_) terminal_->set_font_size(config_.font_size);
            refresh_views();
            return true;
        };
        swcb.on_open_data_folder = [this] { open_path(directory_ + L"\\data"); };
        swcb.on_open_logs_folder = [this] { open_path(session_->log_folder()); };
        swcb.on_reinstall = [this] { open_setup(SetupWindow::Mode::Reinstall); };
        settings_win_ = std::make_unique<SettingsWindow>(window_, dpi_, session_->log_folder(), std::move(swcb));

        SetupWindow::Callbacks suwcb{};
        suwcb.on_confirm = [this](const AppConfig& config) { on_setup_confirm(config); };
        suwcb.on_cancel = [this] { on_setup_cancel(); };
        setup_win_ = std::make_unique<SetupWindow>(window_, dpi_, std::move(suwcb));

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

    case VM_INSTALL_PROGRESS: {
        if (after_stop_ != AfterStop::None || state_ != VmState::Preparing) return 0;
        std::wstring label;
        const auto phase = static_cast<InstallPhase>(wp);
        switch (phase) {
        case InstallPhase::Checking: label = L"正在获取 Debian 官方校验清单…"; break;
        case InstallPhase::Kernel: label = L"正在下载 Debian 内核…"; break;
        case InstallPhase::Initrd: label = L"正在下载 Debian 安装程序…"; break;
        case InstallPhase::Network: label = L"正在配置网络并下载组件…"; break;
        case InstallPhase::Partitioning: label = L"正在初始化新系统盘…"; break;
        case InstallPhase::Base: label = L"正在安装 Debian 基础系统…"; break;
        case InstallPhase::Packages: label = L"正在配置软件包…"; break;
        case InstallPhase::Finishing: label = L"正在完成系统配置…"; break;
        }
        if (phase >= InstallPhase::Network) {
            label += L"  " + std::to_wstring(lp / 60) + (lp % 60 < 10 ? L":0" : L":") +
                     std::to_wstring(lp % 60);
        } else if (lp) {
            label += L"  " + std::to_wstring(lp) + L" MiB";
        }
        const int step = phase < InstallPhase::Network ? 0 : phase < InstallPhase::Base ? 1 :
                         phase < InstallPhase::Finishing ? 2 : 3;
        terminal_->set_placeholder(std::move(label), step);
        return 0;
    }

    case VM_CONSOLE_OUTPUT: {
        std::string chunk;
        if (session_ && session_->take_console_output(chunk) && after_stop_ == AfterStop::None) {
            terminal_->append(chunk.data(), chunk.size());
        }
        return 0;
    }

    case WM_CLOSE:
        ShowWindow(window_, SW_HIDE);
        if (setup_win_) setup_win_->hide();
        session_->stop();
        DestroyWindow(window_);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
