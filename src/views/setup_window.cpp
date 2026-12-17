#include "setup_window.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>

SetupWindow::SetupWindow(HWND owner, unsigned dpi, Callbacks callbacks)
    : owner_(owner), callbacks_(std::move(callbacks)), dpi_(dpi ? dpi : 96),
      host_(detect_host_hardware())
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hbrBackground = CreateSolidBrush(theme::drawer_bg);
        cls.lpszClassName = L"Kapsel.SetupWindow";
        RegisterClassExW(&cls);
        registered = true;
    }
    rebuild_fonts();

    const int w = theme::scale(dpi_, 576);
    const int h = theme::scale(dpi_, 552);
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"Kapsel.SetupWindow", L"Kapsel 安装配置",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, w, h, owner_, nullptr, inst, this);
    if (window_) {
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window_, 20, &dark, sizeof(dark));
        DwmSetWindowAttribute(window_, 19, &dark, sizeof(dark));
        const DWORD corners = 2; // DWMWCP_ROUND
        DwmSetWindowAttribute(window_, 33, &corners, sizeof(corners));
        const COLORREF border = theme::border_strong;
        DwmSetWindowAttribute(window_, 34, &border, sizeof(border));
        const MARGINS margins{0, 0, 1, 0};
        DwmExtendFrameIntoClientArea(window_, &margins);
    }
}

SetupWindow::~SetupWindow()
{
    if (window_ && IsWindow(window_)) DestroyWindow(window_);
    if (font_title_) DeleteObject(font_title_);
    if (font_h2_) DeleteObject(font_h2_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);
}

void SetupWindow::rebuild_fonts()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_h2_) DeleteObject(font_h2_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);

    font_title_ = theme::make_ui_font(dpi_, 10, FW_SEMIBOLD);
    font_h2_    = theme::make_ui_font(dpi_, 13, FW_SEMIBOLD);
    font_label_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_desc_  = theme::make_ui_font(dpi_, 8, FW_NORMAL);
    font_val_   = theme::make_mono_font(dpi_, 9, FW_SEMIBOLD);
}

void SetupWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (window_) {
        SetWindowPos(window_, nullptr, 0, 0, theme::scale(dpi_, 576), theme::scale(dpi_, 552),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void SetupWindow::center_over_owner()
{
    if (!window_) return;
    RECT area{};
    if (owner_ && IsWindowVisible(owner_)) {
        GetWindowRect(owner_, &area);
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    }
    RECT dlg{};
    GetWindowRect(window_, &dlg);
    const int dw = dlg.right - dlg.left;
    const int dh = dlg.bottom - dlg.top;
    int x = area.left + ((area.right - area.left) - dw) / 2;
    int y = area.top + ((area.bottom - area.top) - dh) / 2;

    HMONITOR mon = MonitorFromWindow(owner_ ? owner_ : window_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, static_cast<int>(mi.rcWork.left + 8),
                       std::max(static_cast<int>(mi.rcWork.left + 8),
                                static_cast<int>(mi.rcWork.right - dw - 8)));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top + 8),
                       std::max(static_cast<int>(mi.rcWork.top + 8),
                                static_cast<int>(mi.rcWork.bottom - dh - 8)));
    }
    SetWindowPos(window_, HWND_TOP, x, y, 0, 0, SWP_NOSIZE);
}

void SetupWindow::show(Mode mode)
{
    if (!window_) return;
    mode_ = mode;
    config_ = AppConfig{};
    hover_ = pressed_ = None;
    SetWindowTextW(window_, mode == Mode::Initial ? L"Kapsel 安装配置" : L"Kapsel 重装 Debian");
    center_over_owner();
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(window_);
    InvalidateRect(window_, nullptr, FALSE);
}

void SetupWindow::hide()
{
    if (!window_ || !IsWindowVisible(window_)) return;
    ShowWindow(window_, SW_HIDE);
}

void SetupWindow::request_cancel()
{
    hide();
    if (callbacks_.on_cancel) callbacks_.on_cancel();
}

void SetupWindow::request_confirm()
{
    const AppConfig chosen = config_;
    hide();
    if (callbacks_.on_confirm) callbacks_.on_confirm(chosen);
}

SetupWindow::Ctrl SetupWindow::hit_test(POINT pt) const
{
    for (const auto& b : boxes_) {
        if (PtInRect(&b.rect, pt)) return b.id;
    }
    return None;
}

void SetupWindow::activate(Ctrl id)
{
    switch (id) {
    case BtnClose:
    case Cancel:
        request_cancel();
        return;
    case Confirm:
        request_confirm();
        return;
    case CpuMinus:
        if (config_.cpus > 1) --config_.cpus;
        break;
    case CpuPlus:
        if (config_.cpus < 64) ++config_.cpus;
        break;
    case MemMinus:
        config_.memory_mib = config_.memory_mib > 256 ? config_.memory_mib - 256 : 256;
        break;
    case MemPlus:
        config_.memory_mib = std::min(262144u, config_.memory_mib + 256u);
        break;
    case DiskMinus:
        config_.disk_gib = config_.disk_gib > kMinDiskGib + kDiskStepGib
            ? config_.disk_gib - kDiskStepGib : kMinDiskGib;
        break;
    case DiskPlus:
        config_.disk_gib = std::min(kMaxDiskGib, config_.disk_gib + kDiskStepGib);
        break;
    case WhpxToggle:
        config_.whpx = !config_.whpx;
        break;
    default:
        return;
    }
    InvalidateRect(window_, nullptr, FALSE);
}

void SetupWindow::paint()
{
    PAINTSTRUCT ps{};
    HDC raw = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    boxes_.clear();

    {
        theme::DoubleBuffer buf(raw, client);
        HDC dc = buf;
        const auto s = [&](int v) { return theme::scale(dpi_, v); };
        const bool danger = mode_ == Mode::Reinstall;

        const int hdr_h = s(40);
        const int x0 = s(28);
        const int x1 = client.right - s(28);

        theme::fill_rect(dc, client, theme::drawer_bg);
        theme::fill_rect(dc, {0, 0, client.right, hdr_h}, theme::chrome_bg);
        theme::draw_hline(dc, 0, client.right, hdr_h - 1, theme::border_subtle);

        theme::draw_text(dc, danger ? L"重装 Debian" : L"安装 Debian 13",
                         {s(18), 0, client.right - s(56), hdr_h}, font_title_, theme::text_primary);

        RECT close_rc{client.right - s(44), 0, client.right, hdr_h - 1};
        boxes_.push_back({BtnClose, close_rc});
        if (hover_ == BtnClose || pressed_ == BtnClose) {
            theme::fill_rect(dc, close_rc, pressed_ == BtnClose ? theme::close_press : theme::close_hover);
        }
        theme::draw_icon(dc, theme::Icon::Close, close_rc,
                         (hover_ == BtnClose || pressed_ == BtnClose) ? RGB(255, 255, 255)
                                                                     : theme::text_secondary,
                         dpi_);

        int y = hdr_h + s(22);
        theme::draw_text(dc, L"虚拟硬件配置", {x0, y, x1, y + s(26)}, font_h2_, theme::text_primary);
        y += s(32);
        theme::draw_text(dc,
                         danger ? L"重新选择配置，确认后将删除旧系统盘并从头安装。"
                                : L"确认后将从 Debian 官方源联网下载并安装系统。",
                         {x0, y, x1, y + s(20)}, font_desc_, theme::text_secondary);
        y += s(28);

        auto draw_icon_btn = [&](Ctrl id, const RECT& r, theme::Icon icon) {
            boxes_.push_back({id, r});
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            theme::draw_round_rect(dc, r,
                                   prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_bg,
                                   (hov || prs) ? theme::border_strong : theme::border_subtle, s(6));
            theme::draw_icon(dc, icon, r, theme::text_primary, dpi_);
        };
        auto draw_stepper = [&](Ctrl minus_id, Ctrl plus_id, const std::wstring& value,
                                int value_w, int row_y) {
            const int bw = s(28);
            const int cy = row_y + (s(60) - bw) / 2;
            RECT plus{x1 - bw, cy, x1, cy + bw};
            RECT val{plus.left - value_w, cy, plus.left, cy + bw};
            RECT minus{val.left - bw, cy, val.left, cy + bw};
            draw_icon_btn(minus_id, minus, theme::Icon::Minus);
            theme::draw_text(dc, value.c_str(), val, font_val_, theme::text_primary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            draw_icon_btn(plus_id, plus, theme::Icon::Plus);
        };

        // CPU
        theme::draw_text(dc, L"虚拟 CPU 核心数", {x0, y + s(6), x1 - s(160), y + s(26)},
                         font_label_, theme::text_primary);
        const std::wstring cpu_sub = L"宿主机共有 " + std::to_wstring(host_.logical_cpus) + L" 个逻辑核心";
        theme::draw_text(dc, cpu_sub.c_str(), {x0, y + s(28), x1 - s(160), y + s(46)},
                         font_desc_, theme::text_muted);
        draw_stepper(CpuMinus, CpuPlus, std::to_wstring(config_.cpus), s(52), y);
        y += s(60);
        theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
        y += s(10);

        // Memory
        theme::draw_text(dc, L"内存大小", {x0, y + s(6), x1 - s(160), y + s(26)},
                         font_label_, theme::text_primary);
        const std::wstring mem_sub = L"宿主机物理内存 " + std::to_wstring(host_.memory_mib) + L" MiB";
        theme::draw_text(dc, mem_sub.c_str(), {x0, y + s(28), x1 - s(160), y + s(46)},
                         font_desc_, theme::text_muted);
        draw_stepper(MemMinus, MemPlus, std::to_wstring(config_.memory_mib) + L" MiB", s(96), y);
        y += s(60);
        theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
        y += s(10);

        // Disk
        theme::draw_text(dc, L"虚拟硬盘容量", {x0, y + s(6), x1 - s(160), y + s(26)},
                         font_label_, theme::text_primary);
        theme::draw_text(dc, L"按实际写入量占用宿主机空间", {x0, y + s(28), x1 - s(160), y + s(46)},
                         font_desc_, theme::text_muted);
        draw_stepper(DiskMinus, DiskPlus, std::to_wstring(config_.disk_gib) + L" GiB", s(84), y);
        y += s(60);
        theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
        y += s(10);

        // WHPX
        theme::draw_text(dc, L"优先使用 WHPX 硬件加速", {x0, y + s(6), x1 - s(64), y + s(26)},
                         font_label_, theme::text_primary);
        theme::draw_text(dc, L"Windows Hypervisor Platform 不可用时自动回退至 TCG",
                         {x0, y + s(28), x1 - s(64), y + s(46)}, font_desc_, theme::text_muted);
        {
            const int tw = s(42);
            const int th = s(23);
            RECT tog{x1 - tw, y + (s(60) - th) / 2, x1, y + (s(60) + th) / 2};
            boxes_.push_back({WhpxToggle, tog});
            theme::draw_toggle(dc, tog, config_.whpx, hover_ == WhpxToggle, dpi_);
        }
        y += s(64);

        // Notice
        RECT notice{x0, y, x1, y + s(62)};
        theme::draw_round_rect(dc, notice,
                               danger ? theme::danger_bg : theme::surface_alt,
                               danger ? theme::danger_border : theme::border_subtle, s(9));
        theme::draw_icon(dc, theme::Icon::Alert,
                         {notice.left + s(14), notice.top, notice.left + s(34), notice.bottom},
                         danger ? theme::danger_text : theme::text_muted, dpi_);
        theme::draw_text(dc,
                         danger ? L"将删除旧系统盘和旧设置，且无法恢复。"
                                : L"安装需要联网，耗时取决于网络和虚拟化性能。",
                         {notice.left + s(42), notice.top + s(10), notice.right - s(14), notice.top + s(32)},
                         font_label_, danger ? theme::danger_text : theme::text_primary);
        theme::draw_text(dc, L"中断后再次打开会重新开始安装。",
                         {notice.left + s(42), notice.top + s(32), notice.right - s(14), notice.bottom - s(8)},
                         font_desc_, danger ? theme::danger_text : theme::text_muted);

        // Buttons
        const int btn_h = s(34);
        const int btn_y = client.bottom - s(18) - btn_h;
        const int confirm_w = s(128);
        const int cancel_w = s(96);
        RECT confirm{x1 - confirm_w, btn_y, x1, btn_y + btn_h};
        RECT cancel{confirm.left - s(10) - cancel_w, btn_y, confirm.left - s(10), btn_y + btn_h};
        boxes_.push_back({Cancel, cancel});
        boxes_.push_back({Confirm, confirm});

        const bool cancel_hov = hover_ == Cancel;
        const bool cancel_prs = pressed_ == Cancel;
        theme::draw_round_rect(dc, cancel,
                               cancel_prs ? theme::active_bg : cancel_hov ? theme::hover_bg : theme::surface_bg,
                               (cancel_hov || cancel_prs) ? theme::border_strong : theme::border_subtle, s(7));
        theme::draw_text(dc, danger ? L"取消" : L"退出", cancel, font_label_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        const bool confirm_hov = hover_ == Confirm;
        const bool confirm_prs = pressed_ == Confirm;
        const COLORREF confirm_bg = danger
            ? (confirm_prs ? theme::danger_border : confirm_hov ? theme::danger_hover : theme::danger_bg)
            : (confirm_prs ? theme::accent_press : confirm_hov ? theme::accent_hover : theme::accent);
        theme::draw_round_rect(dc, confirm, confirm_bg,
                               danger ? theme::danger_border : confirm_bg, s(7));
        theme::draw_text(dc, danger ? L"删除并重装" : L"开始安装", confirm, font_label_,
                         danger ? theme::danger_text : theme::accent_ink,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        theme::draw_hline(dc, 0, client.right, 0, theme::border_strong);
        theme::draw_hline(dc, 0, client.right, client.bottom - 1, theme::border_strong);
        theme::draw_vline(dc, 0, 0, client.bottom, theme::border_strong);
        theme::draw_vline(dc, client.right - 1, 0, client.bottom, theme::border_strong);
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK SetupWindow::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<SetupWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<SetupWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT SetupWindow::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_NCCALCSIZE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(window_, &pt);
        if (pt.y >= 0 && pt.y < theme::scale(dpi_, 40)) {
            return hit_test(pt) == BtnClose ? HTCLIENT : HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_DPICHANGED: {
        set_dpi(HIWORD(wp));
        const auto& r = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(window_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const Ctrl hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != hover_) {
            hover_ = hit;
            InvalidateRect(window_, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover_ != None) {
            hover_ = None;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        const Ctrl hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != None) {
            pressed_ = hit;
            SetCapture(window_);
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (pressed_ != None) {
            const Ctrl orig = pressed_;
            pressed_ = None;
            ReleaseCapture();
            const Ctrl hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            InvalidateRect(window_, nullptr, FALSE);
            if (hit == orig) activate(orig);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (pressed_ != None) {
            pressed_ = None;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { request_cancel(); return 0; }
        if (wp == VK_RETURN) { request_confirm(); return 0; }
        break;
    case WM_CLOSE:
        request_cancel();
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
