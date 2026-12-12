#include "app_window.h"
#include "../../packaging/windows/resources.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

namespace {
struct PowerEntry {
    theme::Icon icon;
    const wchar_t* label;
    const wchar_t* hint;
    bool danger;
    bool separator_before;
};

constexpr PowerEntry power_items[] = {
    {theme::Icon::Power,   L"优雅关机",   L"ACPI",  false, false},
    {theme::Icon::Restart, L"重启虚拟机", L"Reset", false, false},
    {theme::Icon::Alert,   L"强制关闭",   L"Force", true,  true},
};
}

AppWindow::AppWindow(std::wstring directory)
    : directory_(std::move(directory)), options_(read_settings(directory_))
{
    reload_config();
}

AppWindow::~AppWindow()
{
    close_power_menu();
    if (title_icon_) DestroyIcon(title_icon_);
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_btn_) DeleteObject(font_btn_);
    if (font_banner_) DeleteObject(font_banner_);
}

void AppWindow::reload_config()
{
    BootConfig loaded;
    std::wstring err;
    if (read_boot_config(directory_, loaded, err)) {
        config_ = std::move(loaded);
        config_error_.clear();
    } else {
        config_error_ = std::move(err);
    }
}

bool AppWindow::has_banner() const
{
    return (state_ == VmState::StopTimeout && !timeout_banner_dismissed_) || !notice_banner_.empty();
}

bool AppWindow::iso_available() const
{
    if (config_.iso.empty()) return false;
    const DWORD attr = GetFileAttributesW(config_.iso.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

void AppWindow::rebuild_fonts()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_btn_) DeleteObject(font_btn_);
    if (font_banner_) DeleteObject(font_banner_);

    font_title_  = theme::make_ui_font(dpi_, 9, FW_SEMIBOLD);
    font_sub_    = theme::make_ui_font(dpi_, 8, FW_NORMAL);
    font_btn_    = theme::make_ui_font(dpi_, 8, FW_SEMIBOLD);
    font_banner_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void AppWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (terminal_) terminal_->set_dpi(dpi_);
    if (screen_) screen_->set_dpi(dpi_);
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
    cls.lpszClassName = window_class;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KAPSEL));
    cls.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_KAPSEL),
                                                IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!RegisterClassExW(&cls)) return false;

    static bool menu_registered = false;
    if (!menu_registered) {
        WNDCLASSEXW mcls{};
        mcls.cbSize = sizeof(mcls);
        mcls.style = CS_DROPSHADOW;
        mcls.lpfnWndProc = power_menu_proc;
        mcls.hInstance = instance;
        mcls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        mcls.lpszClassName = L"Kapsel.PowerMenu";
        RegisterClassExW(&mcls);
        menu_registered = true;
    }

    dpi_ = GetDpiForSystem();
    if (!dpi_) dpi_ = 96;

    const int width = px(980);
    const int height = px(640);
    const std::wstring title = L"Kapsel - " + config_.name;
    constexpr DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT work{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        x = work.left + std::max<LONG>(0, ((work.right - work.left) - width) / 2);
        y = work.top + std::max<LONG>(0, ((work.bottom - work.top) - height) / 2);
    }
    if (!CreateWindowExW(WS_EX_APPWINDOW, window_class, title.c_str(), style,
                         x, y, width, height, nullptr, nullptr, instance, this))
        return false;

    ShowWindow(window_, show_cmd ? show_cmd : SW_SHOWNORMAL);
    UpdateWindow(window_);
    start_vm(false);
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

void AppWindow::start_vm(bool recover)
{
    if (state_ != VmState::Stopped) return;
    close_power_menu();
    reload_config();
    error_text_.clear();
    guest_title_.clear();
    recovery_available_ = false;
    exit_after_stop_ = false;
    timeout_banner_dismissed_ = false;

    if (!config_error_.empty()) {
        error_text_ = config_error_;
        update_visible_view();
        refresh_views();
        return;
    }

    const bool install = recover || config_.disk.empty();
    running_terminal_ = !install && config_.terminal;
    if (running_terminal_) {
        terminal_->reset();
        terminal_->set_placeholder(L"正在启动 " + config_.name + L"…");
    } else {
        screen_->clear();
        screen_->set_placeholder(L"正在启动 " + config_.name + L"…");
    }

    if (session_->start(options_, terminal_->cols(), terminal_->rows(), recover)) {
        state_ = VmState::Starting;
    } else {
        error_text_ = L"无法启动虚拟机后台会话。";
    }
    update_visible_view();
    refresh_views();
}

void AppWindow::request_shutdown(bool force)
{
    close_power_menu();
    if (state_ == VmState::Stopped) return;
    if (force) {
        timeout_banner_dismissed_ = true;
        session_->shutdown(true);
    } else if (state_ == VmState::Running) {
        state_ = VmState::Stopping;
        session_->shutdown(false);
    } else if (state_ == VmState::Preparing || state_ == VmState::Starting) {
        session_->shutdown(true);
    }
    refresh_views();
}

void AppWindow::open_settings(SettingsWindow::Page page)
{
    close_power_menu();
    if (!settings_win_) return;
    const std::wstring disk_str = !config_.disk.empty()
        ? portable_display_path(directory_, config_.disk)
        : portable_display_path(directory_, config_.iso);
    const std::wstring summary = L"当前镜像：" + config_.name + L"  ·  " +
        (config_.terminal ? L"VirtIO 终端 (hvc0)" : L"图形屏 (VNC)") + L"  ·  " + disk_str;
    settings_win_->set_state(options_, state_ != VmState::Stopped, iso_available(), summary);
    settings_win_->show(page);
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::update_visible_view()
{
    const bool active = state_ != VmState::Stopped;
    const bool show_term = active && running_terminal_;
    const bool show_scr  = active && !running_terminal_;
    const bool show_empty = !active;

    if (terminal_) ShowWindow(terminal_->handle(), show_term ? SW_SHOW : SW_HIDE);
    if (screen_) ShowWindow(screen_->handle(), show_scr ? SW_SHOW : SW_HIDE);
    if (empty_view_) ShowWindow(empty_view_->handle(), show_empty ? SW_SHOW : SW_HIDE);

    layout_children();
    focus_active_view();
}

void AppWindow::focus_active_view()
{
    if (settings_win_ && GetActiveWindow() == settings_win_->handle()) return;
    if (state_ != VmState::Stopped) {
        if (running_terminal_ && terminal_) SetFocus(terminal_->handle());
        else if (!running_terminal_ && screen_) SetFocus(screen_->handle());
    } else if (empty_view_) {
        SetFocus(empty_view_->handle());
    }
}

void AppWindow::refresh_views()
{
    const std::wstring title = L"Kapsel - " + config_.name;
    SetWindowTextW(window_, title.c_str());
    if (empty_view_) {
        empty_view_->update(directory_, config_, options_, recovery_available_, error_text_);
    }
    if (settings_win_) {
        settings_win_->set_state(options_, state_ != VmState::Stopped, iso_available());
    }
    layout_children();
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::layout_children()
{
    RECT client{};
    GetClientRect(window_, &client);
    update_chrome_rects(client);

    const int side = IsZoomed(window_) ? 0 : 1;
    const int top = title_bar_height() + banner_height();
    const int bottom = std::max(top, static_cast<int>(client.bottom) - side);
    const int w = std::max(0, static_cast<int>(client.right - client.left) - side * 2);
    const int h = std::max(0, bottom - top);

    auto place = [&](HWND child) {
        if (child) MoveWindow(child, side, top, w, h, TRUE);
    };
    if (terminal_) place(terminal_->handle());
    if (screen_) place(screen_->handle());
    if (empty_view_) place(empty_view_->handle());
}

void AppWindow::update_chrome_rects(const RECT& client)
{
    const int bar_h = title_bar_height();
    const int cap_w = px(46);
    const int tool_w = px(38);

    // Right window controls
    rc_close_ = {client.right - cap_w, 0, client.right, bar_h};
    rc_max_   = {rc_close_.left - cap_w, 0, rc_close_.left, bar_h};
    rc_min_   = {rc_max_.left - cap_w, 0, rc_max_.left, bar_h};

    // Right toolbar: Settings + Power (when active) + optional Ctrl+Alt+Del (screen mode)
    int rx = rc_min_.left - px(8);
    rc_settings_ = {rx - tool_w, px(4), rx, bar_h - px(4)};
    rx = rc_settings_.left - px(4);

    if (state_ == VmState::Running || state_ == VmState::StopTimeout) {
        rc_power_ = {rx - tool_w, px(4), rx, bar_h - px(4)};
        rx = rc_power_.left - px(4);
    } else {
        rc_power_ = {};
    }

    if (state_ == VmState::Running && !running_terminal_) {
        const int cw = px(88);
        rc_cad_ = {rx - cw, px(6), rx, bar_h - px(6)};
    } else {
        rc_cad_ = {};
    }

    // Inline banner action buttons
    rc_banner_primary_ = {};
    rc_banner_secondary_ = {};
    if (has_banner()) {
        const int by0 = bar_h;
        const int by1 = bar_h + banner_height();
        const int btn_h = px(26);
        const int btn_y = by0 + (by1 - by0 - btn_h) / 2;
        if (state_ == VmState::StopTimeout && !timeout_banner_dismissed_) {
            const int bw1 = px(80);
            const int bw2 = px(80);
            rc_banner_primary_   = {client.right - px(14) - bw1, btn_y, client.right - px(14), btn_y + btn_h};
            rc_banner_secondary_ = {rc_banner_primary_.left - px(8) - bw2, btn_y,
                                    rc_banner_primary_.left - px(8), btn_y + btn_h};
        } else if (!notice_banner_.empty()) {
            const int bw = px(66);
            rc_banner_primary_ = {client.right - px(14) - bw, btn_y, client.right - px(14), btn_y + btn_h};
        }
    }
}

AppWindow::ChromeHit AppWindow::hit_test_chrome(POINT pt) const
{
    if (PtInRect(&rc_close_, pt)) return HitClose;
    if (PtInRect(&rc_max_, pt)) return HitMax;
    if (PtInRect(&rc_min_, pt)) return HitMin;
    if (PtInRect(&rc_settings_, pt)) return HitSettings;
    if (rc_power_.right > rc_power_.left && PtInRect(&rc_power_, pt)) return HitPower;
    if (rc_cad_.right > rc_cad_.left && PtInRect(&rc_cad_, pt)) return HitCad;
    if (rc_banner_primary_.right > rc_banner_primary_.left && PtInRect(&rc_banner_primary_, pt))
        return HitBannerPrimary;
    if (rc_banner_secondary_.right > rc_banner_secondary_.left && PtInRect(&rc_banner_secondary_, pt))
        return HitBannerSecondary;
    return HitNone;
}

void AppWindow::activate_chrome(ChromeHit hit)
{
    switch (hit) {
    case HitCad:
        if (session_) session_->send_ctrl_alt_del();
        break;
    case HitPower:
        if (state_ == VmState::Stopped) start_vm(recovery_available_);
        else show_power_menu();
        break;
    case HitSettings:
        if (settings_win_ && settings_win_->visible()) settings_win_->hide();
        else open_settings(SettingsWindow::Page::Hardware);
        break;
    case HitMin:
        ShowWindow(window_, SW_MINIMIZE);
        break;
    case HitMax:
        ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case HitClose:
        PostMessageW(window_, WM_CLOSE, 0, 0);
        break;
    case HitBannerPrimary:
        if (state_ == VmState::StopTimeout && !timeout_banner_dismissed_) {
            request_shutdown(true);
        } else {
            notice_banner_.clear();
            layout_children();
            InvalidateRect(window_, nullptr, FALSE);
        }
        break;
    case HitBannerSecondary:
        if (state_ == VmState::StopTimeout) {
            timeout_banner_dismissed_ = true;
            exit_after_stop_ = false;
            layout_children();
            InvalidateRect(window_, nullptr, FALSE);
        }
        break;
    default:
        break;
    }
}

void AppWindow::close_power_menu()
{
    HWND m = power_menu_;
    power_menu_ = nullptr;
    power_hover_ = -1;
    if (m && IsWindow(m)) DestroyWindow(m);
}

void AppWindow::execute_power_item(int index)
{
    close_power_menu();
    if (index == 0) request_shutdown(false);
    else if (index == 1 && session_) session_->reset_vm();
    else if (index == 2) request_shutdown(true);
    focus_active_view();
}

void AppWindow::show_power_menu()
{
    if (power_menu_ && IsWindow(power_menu_)) {
        close_power_menu();
        return;
    }
    const int item_h = px(32);
    const int sep_h = px(9);
    const int pad = px(6);
    const int w = px(176);
    int h = pad * 2;
    for (const auto& it : power_items)
        h += item_h + (it.separator_before ? sep_h : 0);

    POINT anchor{rc_power_.right, rc_power_.bottom + px(4)};
    ClientToScreen(window_, &anchor);
    int x = anchor.x - w;
    int y = anchor.y;

    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, static_cast<int>(mi.rcWork.left + 4), static_cast<int>(mi.rcWork.right - w - 4));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top + 4), static_cast<int>(mi.rcWork.bottom - h - 4));
    }

    power_hover_ = -1;
    power_menu_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Kapsel.PowerMenu", L"",
        WS_POPUP | WS_VISIBLE, x, y, w, h, window_, nullptr, GetModuleHandleW(nullptr), this);
    if (power_menu_) {
        const int r = px(9);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2);
        if (rgn) SetWindowRgn(power_menu_, rgn, TRUE);
        SetFocus(power_menu_);
    }
}

LRESULT CALLBACK AppWindow::power_menu_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wp, lp);

    const auto item_rect = [&](int idx) -> RECT {
        RECT rc{};
        GetClientRect(window, &rc);
        const int pad = self->px(6);
        const int ih = self->px(32);
        const int sh = self->px(9);
        int y = pad;
        for (int i = 0; i <= idx; ++i) {
            if (power_items[i].separator_before) y += sh;
            if (i < idx) y += ih;
        }
        return {pad, y, rc.right - pad, y + ih};
    };

    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC raw = BeginPaint(window, &ps);
        RECT rc{};
        GetClientRect(window, &rc);
        {
            theme::DoubleBuffer buf(raw, rc);
            HDC dc = buf;
            theme::fill_rect(dc, rc, theme::surface_bg);
            theme::draw_round_rect(dc, rc, theme::surface_bg, theme::border_strong, self->px(8));

            constexpr int count = static_cast<int>(sizeof(power_items) / sizeof(power_items[0]));
            const int sh = self->px(9);
            for (int i = 0; i < count; ++i) {
                const RECT r = item_rect(i);
                if (power_items[i].separator_before) {
                    theme::draw_hline(dc, r.left + self->px(8), r.right - self->px(8), r.top - sh / 2,
                                      theme::border_subtle);
                }
                const bool hov = self->power_hover_ == i;
                if (hov) {
                    const COLORREF bg = power_items[i].danger ? theme::danger_hover : theme::hover_bg;
                    theme::draw_round_rect(dc, r, bg, bg, self->px(6));
                }
                const COLORREF col = power_items[i].danger ? theme::danger_text : theme::text_primary;
                const COLORREF icol = power_items[i].danger ? theme::danger_text :
                                      (hov ? theme::accent : theme::text_secondary);
                theme::draw_icon(dc, power_items[i].icon,
                                 {r.left + self->px(8), r.top, r.left + self->px(26), r.bottom}, icol, self->dpi_);
                theme::draw_text(dc, power_items[i].label,
                                 {r.left + self->px(32), r.top, r.right - self->px(48), r.bottom},
                                 self->font_sub_, col);
                theme::draw_text(dc, power_items[i].hint,
                                 {r.left + self->px(32), r.top, r.right - self->px(10), r.bottom},
                                 self->font_sub_, theme::text_muted,
                                 DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            }
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = -1;
        constexpr int count = static_cast<int>(sizeof(power_items) / sizeof(power_items[0]));
        for (int i = 0; i < count; ++i) {
            const RECT r = item_rect(i);
            if (PtInRect(&r, pt)) { hit = i; break; }
        }
        if (hit != self->power_hover_) {
            self->power_hover_ = hit;
            InvalidateRect(window, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->power_hover_ = -1;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        constexpr int count = static_cast<int>(sizeof(power_items) / sizeof(power_items[0]));
        for (int i = 0; i < count; ++i) {
            const RECT r = item_rect(i);
            if (PtInRect(&r, pt)) {
                self->execute_power_item(i);
                return 0;
            }
        }
        self->close_power_menu();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            self->close_power_menu();
            self->focus_active_view();
        }
        return 0;
    case WM_KILLFOCUS:
    case WM_ACTIVATE:
        if ((message == WM_KILLFOCUS || LOWORD(wp) == WA_INACTIVE) && self->power_menu_ == window) {
            self->power_menu_ = nullptr;
            self->power_hover_ = -1;
            DestroyWindow(window);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

void AppWindow::on_vm_state(VmState next, LPARAM detail)
{
    state_ = next;
    switch (next) {
    case VmState::Preparing:
        if (running_terminal_) terminal_->set_placeholder(L"正在准备虚拟硬盘…");
        else screen_->set_placeholder(L"正在准备虚拟硬盘…");
        break;
    case VmState::Starting:
        if (running_terminal_) terminal_->set_placeholder(L"正在启动 " + config_.name + L"…");
        else screen_->set_placeholder(L"正在启动 " + config_.name + L"…");
        break;
    case VmState::Running:
        running_terminal_ = (detail != 0);
        update_visible_view();
        break;
    case VmState::Stopping:
        break;
    case VmState::StopTimeout:
        timeout_banner_dismissed_ = false;
        break;
    case VmState::Stopped: {
        close_power_menu();
        const DWORD err = static_cast<DWORD>(detail);
        screen_->clear();
        if (!err || err == ERROR_CANCELLED) {
            if (exit_after_stop_) {
                DestroyWindow(window_);
                return;
            }
            error_text_.clear();
            recovery_available_ = false;
        } else {
            exit_after_stop_ = false;
            recovery_available_ = session_->can_recover();
            error_text_ = session_->failure();
            if (recovery_available_)
                error_text_ += L"\n可点击下方「从 ISO 恢复安装」。";
        }
        update_visible_view();
        break;
    }
    }
    refresh_views();
}

void AppWindow::on_empty_action(EmptyView::Action action)
{
    switch (action) {
    case EmptyView::Action::StartVm:       start_vm(false); break;
    case EmptyView::Action::StartIso:      start_vm(true); break;
    case EmptyView::Action::OpenSettings:  open_settings(SettingsWindow::Page::Hardware); break;
    case EmptyView::Action::OpenLogs:      open_settings(SettingsWindow::Page::Logs); break;
    case EmptyView::Action::OpenFolder:    open_path(directory_); break;
    case EmptyView::Action::BackgroundClick: break;
    }
}

void AppWindow::open_path(const std::wstring& path) const
{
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

        // Top minimalist title bar
        theme::fill_rect(dc, {0, 0, client.right, bar_h}, theme::chrome_bg);
        theme::draw_hline(dc, 0, client.right, bar_h - 1, theme::border_subtle);

        // Left: Crisp 18x18 Kapsel Icon + VM Name + Live Status Dot + Subtle State/OSC Title
        int lx = px(13);
        const int ico_sz = px(18);
        if (title_icon_) {
            DrawIconEx(dc, lx, (bar_h - ico_sz) / 2, title_icon_, ico_sz, ico_sz, 0, nullptr, DI_NORMAL);
        }
        lx += ico_sz + px(10);

        const int right_bound = (rc_cad_.left > 0 ? rc_cad_.left :
                                 rc_power_.left > 0 ? rc_power_.left : rc_settings_.left) - px(16);

        // Measure VM Name width
        SIZE name_sz{};
        {
            HGDIOBJ prev = SelectObject(dc, font_title_);
            GetTextExtentPoint32W(dc, config_.name.c_str(), static_cast<int>(config_.name.size()), &name_sz);
            SelectObject(dc, prev);
        }
        const int name_w = std::min<int>(name_sz.cx + px(2), std::max(0, right_bound - lx - px(24)));
        if (name_w > 0) {
            theme::draw_text(dc, config_.name.c_str(), {lx, 0, lx + name_w, bar_h}, font_title_, theme::text_primary);
            lx += name_w + px(10);
        }

        // Live anti-aliased status dot
        const COLORREF dot =
            state_ == VmState::Running ? theme::status_ok :
            (state_ == VmState::Preparing || state_ == VmState::Starting ||
             state_ == VmState::Stopping || state_ == VmState::StopTimeout) ? theme::status_warn :
            !error_text_.empty() ? theme::status_err : theme::status_idle;
        if (lx + px(8) < right_bound) {
            theme::draw_circle(dc, static_cast<float>(lx + px(3)), static_cast<float>(bar_h) * 0.5f,
                               static_cast<float>(std::max(3, px(3))), dot);
            lx += px(13);
        }

        // Subtle secondary text (transition status OR guest OSC title)
        std::wstring sub;
        if (state_ == VmState::Preparing) sub = L"准备磁盘…";
        else if (state_ == VmState::Starting) sub = L"启动中…";
        else if (state_ == VmState::Stopping) sub = L"关机中…";
        else if (state_ == VmState::StopTimeout) sub = L"关机超时";
        else if (state_ == VmState::Stopped) sub = L"已停止";
        else if (!guest_title_.empty() && guest_title_ != config_.name) sub = guest_title_;

        if (!sub.empty() && lx < right_bound) {
            theme::draw_text(dc, sub.c_str(), {lx, 0, right_bound, bar_h}, font_sub_, theme::text_muted);
        }

        // Optional Ctrl+Alt+Del pill (screen mode only)
        if (rc_cad_.right > rc_cad_.left) {
            const bool hov = hover_ == HitCad;
            const bool prs = pressed_ == HitCad;
            theme::draw_round_rect(dc, rc_cad_,
                                   prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_alt,
                                   (hov || prs) ? theme::border_strong : theme::border_subtle, px(6));
            theme::draw_text(dc, L"Ctrl+Alt+Del", rc_cad_, font_sub_,
                             hov ? theme::text_primary : theme::text_secondary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        // Power icon button (shown when VM is active)
        if (rc_power_.right > rc_power_.left) {
            const bool hov = hover_ == HitPower;
            const bool prs = pressed_ == HitPower;
            const bool menu_open = power_menu_ && IsWindowVisible(power_menu_);
            if (hov || prs || menu_open) {
                theme::draw_round_rect(dc, rc_power_,
                                       (prs || menu_open) ? theme::active_bg : theme::hover_bg,
                                       (prs || menu_open) ? theme::border_subtle : theme::hover_bg, px(6));
            }
            const COLORREF col = state_ == VmState::StopTimeout ? theme::status_warn :
                                 (hov || menu_open) ? theme::text_primary : theme::text_secondary;
            theme::draw_icon(dc, theme::Icon::Power, rc_power_, col, dpi_);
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
            const COLORREF col = open ? theme::accent : hov ? theme::text_primary : theme::text_secondary;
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

        // Optional inline non-blocking banner (shutdown timeout / config notice)
        if (has_banner()) {
            const bool is_timeout = (state_ == VmState::StopTimeout && !timeout_banner_dismissed_);
            RECT brc{0, bar_h, client.right, bar_h + banner_height()};
            theme::fill_rect(dc, brc, is_timeout ? theme::banner_warn_bg : theme::banner_info_bg);
            theme::draw_hline(dc, 0, client.right, brc.bottom - 1,
                              is_timeout ? theme::banner_warn_border : theme::banner_info_border);

            const wchar_t* msg = is_timeout
                ? L"客户机超过 10 秒仍未退出，您可以继续等待或强制关闭（可能丢失未保存数据）。"
                : notice_banner_.c_str();
            const int msg_right = (rc_banner_secondary_.left > 0 ? rc_banner_secondary_.left : rc_banner_primary_.left) - px(12);
            theme::draw_text(dc, msg, {px(16), brc.top, std::max(px(16), msg_right), brc.bottom},
                             font_banner_, is_timeout ? theme::status_warn : theme::text_primary);

            if (is_timeout) {
                theme::draw_round_rect(dc, rc_banner_secondary_,
                                       hover_ == HitBannerSecondary ? theme::hover_bg : theme::surface_bg,
                                       theme::border_strong, px(6));
                theme::draw_text(dc, L"继续等待", rc_banner_secondary_, font_sub_, theme::text_primary,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                theme::draw_round_rect(dc, rc_banner_primary_,
                                       hover_ == HitBannerPrimary ? theme::danger_hover : theme::danger_bg,
                                       theme::danger_border, px(6));
                theme::draw_text(dc, L"强制关闭", rc_banner_primary_, font_sub_, theme::danger_text,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            } else {
                theme::draw_round_rect(dc, rc_banner_primary_,
                                       hover_ == HitBannerPrimary ? theme::hover_bg : theme::surface_bg,
                                       theme::border_strong, px(6));
                theme::draw_text(dc, L"知道了", rc_banner_primary_, font_sub_, theme::text_primary,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            }
        }

        // Subtle 1px outer frame border when restored
        if (!IsZoomed(window_)) {
            theme::draw_hline(dc, 0, client.right, 0, theme::border_subtle);
            theme::draw_hline(dc, 0, client.right, client.bottom - 1, theme::border_subtle);
            theme::draw_vline(dc, 0, 0, client.bottom, theme::border_subtle);
            theme::draw_vline(dc, client.right - 1, 0, client.bottom, theme::border_subtle);
        }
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
            if (session_) session_->send_console_input(data, len);
        };
        tcb.on_resize = [this](uint16_t cols, uint16_t rows) {
            if (session_) session_->resize_console(cols, rows);
        };
        tcb.on_font_size = [this](unsigned pt) {
            options_.font_size = pt;
            write_settings(directory_, options_);
            if (settings_win_) settings_win_->set_state(options_, state_ != VmState::Stopped, iso_available());
        };
        tcb.on_title = [this](const std::wstring& title) {
            guest_title_ = title;
            InvalidateRect(window_, nullptr, FALSE);
        };
        tcb.on_open_settings = [this] {
            open_settings(SettingsWindow::Page::Hardware);
        };
        terminal_ = std::make_unique<TerminalView>(window_, dpi_, options_.font_size, std::move(tcb));

        ScreenView::Callbacks scb{};
        scb.on_key = [this](bool down, uint32_t sym, uint32_t xt) {
            if (session_) session_->send_screen_key(down, sym, xt);
        };
        scb.on_pointer = [this](uint8_t mask, uint16_t x, uint16_t y) {
            if (session_) session_->send_screen_pointer(mask, x, y);
        };
        screen_ = std::make_unique<ScreenView>(window_, dpi_, std::move(scb));

        empty_view_ = std::make_unique<EmptyView>(window_, dpi_, [this](EmptyView::Action a) { on_empty_action(a); });

        SettingsWindow::Callbacks swcb{};
        swcb.on_closed = [this] {
            InvalidateRect(window_, nullptr, FALSE);
            SetForegroundWindow(window_);
            focus_active_view();
        };
        swcb.on_change = [this](const VmOptions& updated) {
            const bool font_changed = updated.font_size != options_.font_size;
            options_ = updated;
            write_settings(directory_, options_);
            if (font_changed && terminal_) terminal_->set_font_size(options_.font_size);
            refresh_views();
        };
        swcb.on_open_config = [this] { open_path(directory_ + L"\\kapsel.yml"); };
        swcb.on_open_folder = [this] { open_path(directory_); };
        swcb.on_open_logs_folder = [this] { open_path(session_->log_folder()); };
        swcb.on_start_iso = [this] { start_vm(true); };
        settings_win_ = std::make_unique<SettingsWindow>(window_, dpi_, session_->log_folder(), std::move(swcb));

        SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        layout_children();
        return 0;
    }

    case WM_NCCALCSIZE:
        return 0;

    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION) {
            ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        RECT wr{};
        GetWindowRect(window_, &wr);
        const int border = px(6);
        if (!IsZoomed(window_)) {
            const bool top    = pt.y < wr.top + border;
            const bool bottom = pt.y >= wr.bottom - border;
            const bool left   = pt.x < wr.left + border;
            const bool right  = pt.x >= wr.right - border;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
        }
        POINT client_pt = pt;
        ScreenToClient(window_, &client_pt);
        if (client_pt.y >= 0 && client_pt.y < title_bar_height()) {
            const ChromeHit hit = hit_test_chrome(client_pt);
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
        if (window_) {
            HMONITOR mon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (mon && GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
        }
        return 0;
    }

    case WM_SIZE:
        close_power_menu();
        layout_children();
        InvalidateRect(window_, nullptr, FALSE);
        return 0;

    case WM_MOVE:
        close_power_menu();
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
        if (session_ && session_->take_console_output(chunk) && terminal_) {
            terminal_->append(chunk.data(), chunk.size());
        }
        return 0;
    }

    case VM_SCREEN_FRAME: {
        std::vector<uint32_t> pixels;
        int w = 0, h = 0;
        if (session_ && session_->screen_snapshot(pixels, w, h) && screen_) {
            screen_->update_frame(std::move(pixels), w, h);
        }
        return 0;
    }

    case VM_CONFIG_NOTICE: {
        std::unique_ptr<std::wstring> msg(reinterpret_cast<std::wstring*>(lp));
        if (msg) {
            notice_banner_ = *msg;
            reload_config();
            refresh_views();
        }
        return 0;
    }

    case WM_CLOSE:
        close_power_menu();
        if (settings_win_) settings_win_->hide();
        if (state_ == VmState::Stopped) {
            DestroyWindow(window_);
        } else if (state_ == VmState::StopTimeout ||
                   state_ == VmState::Preparing || state_ == VmState::Starting) {
            exit_after_stop_ = true;
            request_shutdown(true);
        } else {
            exit_after_stop_ = true;
            request_shutdown(false);
        }
        return 0;

    case WM_DESTROY:
        close_power_menu();
        settings_win_.reset();
        session_.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
