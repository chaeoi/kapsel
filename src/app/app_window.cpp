#include "app_window.h"
#include "../../packaging/windows/resources.h"
#include "version.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <utility>

AppWindow::AppWindow(std::wstring directory)
    : directory_(std::move(directory)), options_(read_settings(directory_))
{
    reload_config();
}

AppWindow::~AppWindow()
{
    if (font_tab_) DeleteObject(font_tab_);
    if (font_status_) DeleteObject(font_status_);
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

void AppWindow::rebuild_fonts()
{
    if (font_tab_) DeleteObject(font_tab_);
    if (font_status_) DeleteObject(font_status_);
    if (font_banner_) DeleteObject(font_banner_);
    font_tab_    = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_status_ = theme::make_ui_font(dpi_, 8, FW_NORMAL);
    font_banner_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void AppWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (terminal_) terminal_->set_dpi(dpi_);
    if (screen_) screen_->set_dpi(dpi_);
    if (home_) home_->set_dpi(dpi_);
    if (settings_view_) settings_view_->set_dpi(dpi_);
    if (logs_view_) logs_view_->set_dpi(dpi_);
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
    cls.hIconSm = cls.hIcon;
    if (!RegisterClassExW(&cls)) return false;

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
                         x, y, width, height,
                         nullptr, nullptr, instance, this))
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
    reload_config();
    error_text_.clear();
    guest_title_.clear();
    recovery_available_ = false;
    exit_after_stop_ = false;
    timeout_banner_dismissed_ = false;

    if (!config_error_.empty()) {
        error_text_ = config_error_;
        set_page(ActivePage::Home);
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
        set_page(ActivePage::Session);
    } else {
        error_text_ = L"无法启动虚拟机后台会话。";
        set_page(ActivePage::Home);
    }
    refresh_views();
}

void AppWindow::request_shutdown(bool force)
{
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

void AppWindow::set_page(ActivePage page)
{
    page_ = page;
    if (page_ == ActivePage::Logs && logs_view_) logs_view_->reload();
    if (page_ == ActivePage::Home) reload_config();

    const bool show_term = (page_ == ActivePage::Session) && running_terminal_ && state_ != VmState::Stopped;
    const bool show_scr  = (page_ == ActivePage::Session) && !running_terminal_ && state_ != VmState::Stopped;
    const bool show_home = (page_ == ActivePage::Home) ||
                           (page_ == ActivePage::Session && state_ == VmState::Stopped);
    const bool show_set  = (page_ == ActivePage::Settings);
    const bool show_logs = (page_ == ActivePage::Logs);

    if (terminal_) ShowWindow(terminal_->handle(), show_term ? SW_SHOW : SW_HIDE);
    if (screen_) ShowWindow(screen_->handle(), show_scr ? SW_SHOW : SW_HIDE);
    if (home_) ShowWindow(home_->handle(), show_home ? SW_SHOW : SW_HIDE);
    if (settings_view_) ShowWindow(settings_view_->handle(), show_set ? SW_SHOW : SW_HIDE);
    if (logs_view_) ShowWindow(logs_view_->handle(), show_logs ? SW_SHOW : SW_HIDE);

    layout_children();
    focus_active_view();
    InvalidateRect(window_, nullptr, FALSE);
}

void AppWindow::focus_active_view()
{
    if (page_ == ActivePage::Session && state_ != VmState::Stopped) {
        if (running_terminal_ && terminal_) SetFocus(terminal_->handle());
        else if (!running_terminal_ && screen_) SetFocus(screen_->handle());
    } else if (page_ == ActivePage::Settings && settings_view_) {
        SetFocus(settings_view_->handle());
    } else if (page_ == ActivePage::Logs && logs_view_) {
        SetFocus(logs_view_->handle());
    } else if (home_) {
        SetFocus(home_->handle());
    }
}

void AppWindow::refresh_views()
{
    const std::wstring title = L"Kapsel - " + config_.name;
    SetWindowTextW(window_, title.c_str());
    if (home_) {
        home_->update(directory_, config_, options_, state_, recovery_available_, error_text_);
    }
    if (settings_view_) {
        settings_view_->set_state(options_, state_ != VmState::Stopped);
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
    const int bottom = std::max(top, static_cast<int>(client.bottom) - status_bar_height());
    const int w = std::max(0, static_cast<int>(client.right - client.left) - side * 2);
    const int h = std::max(0, bottom - top);

    auto place = [&](HWND child) {
        if (child) MoveWindow(child, side, top, w, h, TRUE);
    };
    if (terminal_) place(terminal_->handle());
    if (screen_) place(screen_->handle());
    if (home_) place(home_->handle());
    if (settings_view_) place(settings_view_->handle());
    if (logs_view_) place(logs_view_->handle());
}

void AppWindow::update_chrome_rects(const RECT& client)
{
    const int bar_h = title_bar_height();
    const int cap_w = px(46);
    const int tool_w = px(40);

    // Right caption controls
    rc_close_ = {client.right - cap_w, 0, client.right, bar_h};
    rc_max_   = {rc_close_.left - cap_w, 0, rc_close_.left, bar_h};
    rc_min_   = {rc_max_.left - cap_w, 0, rc_max_.left, bar_h};

    // Right toolbar icons (Settings, Logs)
    rc_settings_ = {rc_min_.left - tool_w - px(4), 0, rc_min_.left - px(4), bar_h};
    rc_logs_     = {rc_settings_.left - tool_w, 0, rc_settings_.left, bar_h};

    // Left controls (Home button + Active VM tab)
    rc_home_ = {0, 0, px(44), bar_h};
    const int tab_left = rc_home_.right + px(4);
    const int max_tab_right = std::max(tab_left, static_cast<int>(rc_logs_.left) - px(16));
    const int tab_w = std::min(px(230), max_tab_right - tab_left);
    rc_tab_ = {tab_left, px(5), tab_left + std::max(0, tab_w), bar_h};

    // Inline banner action buttons
    rc_banner_primary_ = {};
    rc_banner_secondary_ = {};
    if (has_banner()) {
        const int by0 = bar_h;
        const int by1 = bar_h + banner_height();
        const int btn_h = px(26);
        const int btn_y = by0 + (by1 - by0 - btn_h) / 2;
        if (state_ == VmState::StopTimeout && !timeout_banner_dismissed_) {
            const int bw1 = px(82);
            const int bw2 = px(82);
            rc_banner_primary_   = {client.right - px(14) - bw1, btn_y, client.right - px(14), btn_y + btn_h};
            rc_banner_secondary_ = {rc_banner_primary_.left - px(8) - bw2, btn_y,
                                    rc_banner_primary_.left - px(8), btn_y + btn_h};
        } else if (!notice_banner_.empty()) {
            const int bw = px(68);
            rc_banner_primary_ = {client.right - px(14) - bw, btn_y, client.right - px(14), btn_y + btn_h};
        }
    }

    // Status bar clickable hardware pill
    const int sb_top = client.bottom - status_bar_height();
    rc_status_settings_ = {client.right - px(300), sb_top, client.right - px(110), client.bottom};
}

AppWindow::ChromeHit AppWindow::hit_test_chrome(POINT pt) const
{
    if (PtInRect(&rc_close_, pt)) return HitClose;
    if (PtInRect(&rc_max_, pt)) return HitMax;
    if (PtInRect(&rc_min_, pt)) return HitMin;
    if (PtInRect(&rc_settings_, pt)) return HitSettings;
    if (PtInRect(&rc_logs_, pt)) return HitLogs;
    if (PtInRect(&rc_home_, pt)) return HitHome;
    if (rc_tab_.right > rc_tab_.left && PtInRect(&rc_tab_, pt)) return HitSessionTab;
    if (rc_banner_primary_.right > rc_banner_primary_.left && PtInRect(&rc_banner_primary_, pt))
        return HitBannerPrimary;
    if (rc_banner_secondary_.right > rc_banner_secondary_.left && PtInRect(&rc_banner_secondary_, pt))
        return HitBannerSecondary;
    if (PtInRect(&rc_status_settings_, pt)) return HitStatusSettings;
    return HitNone;
}

void AppWindow::activate_chrome(ChromeHit hit)
{
    switch (hit) {
    case HitHome:
        set_page(page_ == ActivePage::Home && state_ != VmState::Stopped ? ActivePage::Session : ActivePage::Home);
        break;
    case HitSessionTab:
        if (state_ == VmState::Stopped) start_vm(recovery_available_);
        else set_page(ActivePage::Session);
        break;
    case HitLogs:
        set_page(page_ == ActivePage::Logs ? ActivePage::Session : ActivePage::Logs);
        break;
    case HitSettings:
    case HitStatusSettings:
        set_page(page_ == ActivePage::Settings ? ActivePage::Session : ActivePage::Settings);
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
        if (page_ == ActivePage::Session) set_page(ActivePage::Session);
        break;
    case VmState::Stopping:
        break;
    case VmState::StopTimeout:
        timeout_banner_dismissed_ = false;
        break;
    case VmState::Stopped: {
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
        set_page(ActivePage::Home);
        break;
    }
    }
    refresh_views();
}

void AppWindow::on_home_action(HomeView::Action action)
{
    switch (action) {
    case HomeView::Action::OpenSession:
        set_page(ActivePage::Session);
        break;
    case HomeView::Action::StartVm:
        start_vm(false);
        break;
    case HomeView::Action::StartIso:
        start_vm(true);
        break;
    case HomeView::Action::ShutdownVm:
        request_shutdown(false);
        break;
    case HomeView::Action::ForceStopVm:
        request_shutdown(true);
        break;
    case HomeView::Action::OpenSettings:
        set_page(ActivePage::Settings);
        break;
    case HomeView::Action::OpenLogs:
        set_page(ActivePage::Logs);
        break;
    case HomeView::Action::OpenFolder:
        open_path(directory_);
        break;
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
        const int sb_h = status_bar_height();

        // Top integrated Title/Tab Bar
        RECT bar_rc{0, 0, client.right, bar_h};
        theme::fill_rect(dc, bar_rc, theme::chrome_bg);
        theme::draw_hline(dc, 0, client.right, bar_h - 1, theme::border_subtle);

        auto draw_bar_icon = [&](ChromeHit id, const RECT& r, theme::Icon icon, bool active = false, bool is_close = false) {
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            if (is_close && (hov || prs)) {
                theme::fill_rect(dc, r, prs ? theme::close_press : theme::close_hover);
            } else if (prs) {
                theme::fill_rect(dc, r, theme::active_bg);
            } else if (hov) {
                theme::fill_rect(dc, r, theme::hover_bg);
            } else if (active) {
                theme::fill_rect(dc, r, theme::surface_bg);
            }
            const COLORREF col = (is_close && (hov || prs)) ? RGB(255, 255, 255) :
                                 active ? theme::accent :
                                 hov ? theme::text_primary : theme::text_secondary;
            theme::draw_icon(dc, icon, r, col, dpi_);
            if (active) {
                RECT bar{r.left + px(8), r.bottom - px(2), r.right - px(8), r.bottom};
                theme::fill_rect(dc, bar, theme::accent);
            }
        };

        // Home button
        draw_bar_icon(HitHome, rc_home_, theme::Icon::Home, page_ == ActivePage::Home);

        // Active VM Session Tab
        if (rc_tab_.right > rc_tab_.left + px(40)) {
            const bool tab_active = (page_ == ActivePage::Session && state_ != VmState::Stopped);
            const bool tab_hov = hover_ == HitSessionTab;
            const COLORREF tab_bg = tab_active ? theme::canvas_bg :
                                    tab_hov ? theme::hover_bg : theme::surface_alt;
            RECT tab_body = rc_tab_;
            theme::draw_round_rect(dc, {tab_body.left, tab_body.top, tab_body.right, tab_body.bottom + px(6)},
                                   tab_bg, tab_active ? theme::border_subtle : tab_bg, px(8));
            if (tab_active) {
                // Blend tab smoothly into the canvas below
                theme::fill_rect(dc, {tab_body.left + 1, bar_h - px(3), tab_body.right - 1, bar_h}, theme::canvas_bg);
                RECT top_accent{tab_body.left + px(10), tab_body.top, tab_body.right - px(10), tab_body.top + px(2)};
                theme::fill_rect(dc, top_accent, theme::accent);
            }

            const COLORREF dot =
                state_ == VmState::Running ? theme::status_ok :
                (state_ == VmState::Preparing || state_ == VmState::Starting ||
                 state_ == VmState::Stopping || state_ == VmState::StopTimeout) ? theme::status_warn :
                !error_text_.empty() ? theme::status_err : theme::status_idle;
            const int dot_r = std::max(3, px(3));
            theme::draw_circle(dc, tab_body.left + px(14), (tab_body.top + tab_body.bottom) / 2, dot_r, dot);

            const std::wstring tab_label = !guest_title_.empty() ? guest_title_ : config_.name;
            RECT txt_rc{tab_body.left + px(26), tab_body.top, tab_body.right - px(10), tab_body.bottom};
            theme::draw_text(dc, tab_label.c_str(), txt_rc, font_tab_,
                             tab_active ? theme::text_primary : theme::text_secondary);
        }

        // Right toolbar + window caption icons
        draw_bar_icon(HitLogs, rc_logs_, theme::Icon::Logs, page_ == ActivePage::Logs);
        draw_bar_icon(HitSettings, rc_settings_, theme::Icon::Settings, page_ == ActivePage::Settings);
        theme::draw_vline(dc, rc_min_.left - 1, px(10), bar_h - px(10), theme::border_subtle);
        draw_bar_icon(HitMin, rc_min_, theme::Icon::Minimize);
        draw_bar_icon(HitMax, rc_max_, IsZoomed(window_) ? theme::Icon::Restore : theme::Icon::Maximize);
        draw_bar_icon(HitClose, rc_close_, theme::Icon::Close, false, true);

        // Optional non-blocking inline notification banner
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
                theme::draw_text(dc, L"继续等待", rc_banner_secondary_, font_banner_, theme::text_primary,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                theme::draw_round_rect(dc, rc_banner_primary_,
                                       hover_ == HitBannerPrimary ? theme::danger_hover : theme::danger_bg,
                                       theme::danger_border, px(6));
                theme::draw_text(dc, L"强制关闭", rc_banner_primary_, font_banner_, theme::danger_text,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            } else {
                theme::draw_round_rect(dc, rc_banner_primary_,
                                       hover_ == HitBannerPrimary ? theme::hover_bg : theme::surface_bg,
                                       theme::border_strong, px(6));
                theme::draw_text(dc, L"知道了", rc_banner_primary_, font_banner_, theme::text_primary,
                                 DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            }
        }

        // Bottom sleek status bar
        RECT sb{0, client.bottom - sb_h, client.right, client.bottom};
        theme::fill_rect(dc, sb, theme::chrome_bg);
        theme::draw_hline(dc, 0, client.right, sb.top, theme::border_subtle);

        const COLORREF sdot =
            state_ == VmState::Running ? theme::status_ok :
            (state_ == VmState::Preparing || state_ == VmState::Starting ||
             state_ == VmState::Stopping || state_ == VmState::StopTimeout) ? theme::status_warn :
            !error_text_.empty() ? theme::status_err : theme::status_idle;
        theme::draw_circle(dc, px(14), (sb.top + sb.bottom) / 2, std::max(3, px(3)), sdot);

        const wchar_t* state_str =
            state_ == VmState::Preparing ? L"正在准备磁盘" :
            state_ == VmState::Starting ? L"正在启动" :
            state_ == VmState::Running ? L"运行中" :
            state_ == VmState::Stopping ? L"正在关机…" :
            state_ == VmState::StopTimeout ? L"关机超时" : L"已停止";

        std::wstring left_info = state_str;
        if (state_ == VmState::Running) {
            if (running_terminal_ && terminal_) {
                left_info += L"   ·   " + std::to_wstring(terminal_->cols()) + L"×" +
                             std::to_wstring(terminal_->rows()) + L"   ·   " +
                             std::to_wstring(terminal_->font_size()) + L" pt";
            } else if (screen_w_ > 0 && screen_h_ > 0) {
                left_info += L"   ·   " + std::to_wstring(screen_w_) + L"×" + std::to_wstring(screen_h_);
            }
        }
        theme::draw_text(dc, left_info.c_str(), {px(24), sb.top, rc_status_settings_.left - px(8), sb.bottom},
                         font_status_, theme::text_secondary);

        const std::wstring hw_info = std::to_wstring(options_.cpus) + L" vCPU · " +
                                     std::to_wstring(options_.memory_mib) + L" MiB · " +
                                     (options_.whpx ? L"WHPX" : L"TCG");
        theme::draw_text(dc, hw_info.c_str(), rc_status_settings_, font_status_,
                         hover_ == HitStatusSettings ? theme::accent : theme::text_muted,
                         DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        const std::wstring ver = L"Kapsel " + utf16(KAPSEL_VERSION);
        theme::draw_text(dc, ver.c_str(), {client.right - px(106), sb.top, client.right - px(12), sb.bottom},
                         font_status_, theme::text_muted,
                         DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        // Subtle 1px outer frame edge when restored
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

        // Native Windows 10/11 dark mode, rounded corners, border color, and DWM drop shadow.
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
            InvalidateRect(window_, nullptr, FALSE);
        };
        tcb.on_font_size = [this](unsigned pt) {
            options_.font_size = pt;
            write_settings(directory_, options_);
            if (settings_view_) settings_view_->set_state(options_, state_ != VmState::Stopped);
            InvalidateRect(window_, nullptr, FALSE);
        };
        tcb.on_title = [this](const std::wstring& title) {
            guest_title_ = title;
            InvalidateRect(window_, nullptr, FALSE);
        };
        terminal_ = std::make_unique<TerminalView>(window_, dpi_, options_.font_size, std::move(tcb));

        ScreenView::Callbacks scb{};
        scb.on_key = [this](bool down, uint32_t sym, uint32_t xt) {
            if (session_) session_->send_screen_key(down, sym, xt);
        };
        scb.on_pointer = [this](uint8_t mask, uint16_t x, uint16_t y) {
            if (session_) session_->send_screen_pointer(mask, x, y);
        };
        scb.on_ctrl_alt_del = [this] {
            if (session_) session_->send_ctrl_alt_del();
        };
        scb.on_resolution = [this](int w, int h) {
            screen_w_ = w;
            screen_h_ = h;
            InvalidateRect(window_, nullptr, FALSE);
        };
        screen_ = std::make_unique<ScreenView>(window_, dpi_, std::move(scb));

        home_ = std::make_unique<HomeView>(window_, dpi_, [this](HomeView::Action a) { on_home_action(a); });

        SettingsView::Callbacks setcb{};
        setcb.on_back = [this] { set_page(ActivePage::Session); };
        setcb.on_change = [this](const VmOptions& updated) {
            const bool font_changed = updated.font_size != options_.font_size;
            options_ = updated;
            write_settings(directory_, options_);
            if (font_changed && terminal_) terminal_->set_font_size(options_.font_size);
            refresh_views();
        };
        setcb.on_open_config = [this] { open_path(directory_ + L"\\kapsel.yml"); };
        settings_view_ = std::make_unique<SettingsView>(window_, dpi_, std::move(setcb));

        LogsView::Callbacks logcb{};
        logcb.on_back = [this] { set_page(ActivePage::Session); };
        logcb.on_open_folder = [this] { open_path(session_->log_folder()); };
        logs_view_ = std::make_unique<LogsView>(window_, dpi_, session_->log_folder(), std::move(logcb));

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
        mmi->ptMinTrackSize.x = px(640);
        mmi->ptMinTrackSize.y = px(420);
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
        if (state_ == VmState::Stopped) {
            DestroyWindow(window_);
        } else if (state_ == VmState::StopTimeout) {
            exit_after_stop_ = true;
            request_shutdown(true);
        } else if (state_ == VmState::Preparing || state_ == VmState::Starting) {
            exit_after_stop_ = true;
            request_shutdown(true);
        } else {
            exit_after_stop_ = true;
            request_shutdown(false);
        }
        return 0;

    case WM_DESTROY:
        session_.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
