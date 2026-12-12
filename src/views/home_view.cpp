#include "home_view.h"
#include "../../packaging/windows/resources.h"

#include <windowsx.h>
#include <algorithm>

namespace {
bool file_present(const std::wstring& path)
{
    if (path.empty()) return false;
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}
}

HomeView::HomeView(HWND parent, unsigned dpi, std::function<void(Action)> on_action)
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
        cls.lpszClassName = L"Kapsel.HomeView";
        RegisterClassExW(&cls);
        registered = true;
    }
    mark_ = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_KAPSEL), IMAGE_ICON,
                                          64, 64, LR_DEFAULTCOLOR));
    rebuild_fonts();
    window_ = CreateWindowExW(0, L"Kapsel.HomeView", L"",
        WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, inst, this);
    rebuild_rows();
}

HomeView::~HomeView()
{
    if (mark_) DestroyIcon(mark_);
    if (font_brand_) DeleteObject(font_brand_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_row_) DeleteObject(font_row_);
    if (font_small_) DeleteObject(font_small_);
}

void HomeView::rebuild_fonts()
{
    if (font_brand_) DeleteObject(font_brand_);
    if (font_sub_) DeleteObject(font_sub_);
    if (font_row_) DeleteObject(font_row_);
    if (font_small_) DeleteObject(font_small_);

    font_brand_ = theme::make_ui_font(dpi_, 22, FW_SEMIBOLD);
    font_sub_   = theme::make_ui_font(dpi_, 10, FW_NORMAL);
    font_row_   = theme::make_ui_font(dpi_, 10, FW_NORMAL);
    font_small_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
}

void HomeView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    InvalidateRect(window_, nullptr, FALSE);
}

void HomeView::update(const std::wstring& directory, const BootConfig& config, const VmOptions& options,
                      VmState state, bool recovery_available, const std::wstring& error_text)
{
    directory_ = directory;
    config_ = config;
    options_ = options;
    state_ = state;
    recovery_available_ = recovery_available;
    error_text_ = error_text;
    rebuild_rows();
    InvalidateRect(window_, nullptr, FALSE);
}

void HomeView::rebuild_rows()
{
    rows_.clear();
    const bool iso_ready = file_present(config_.iso);
    const std::wstring mode_label = config_.terminal ? L"终端" : L"屏幕";

    switch (state_) {
    case VmState::Running:
        rows_.push_back({Action::OpenSession, config_.terminal ? theme::Icon::Terminal : theme::Icon::Screen,
                         L"返回虚拟机" + mode_label, config_.name, true, false, true, {}});
        rows_.push_back({Action::ShutdownVm, theme::Icon::Power,
                         L"关机", L"发送 ACPI 关机信号", false, false, true, {}});
        break;
    case VmState::Preparing:
    case VmState::Starting:
        rows_.push_back({Action::OpenSession, config_.terminal ? theme::Icon::Terminal : theme::Icon::Screen,
                         state_ == VmState::Preparing ? L"正在准备虚拟硬盘…" : L"正在启动虚拟机…",
                         L"查看进度", true, false, true, {}});
        break;
    case VmState::Stopping:
        rows_.push_back({Action::OpenSession, theme::Icon::Power,
                         L"等待客户机关机…", L"最多等待 10 秒", false, false, false, {}});
        break;
    case VmState::StopTimeout:
        rows_.push_back({Action::OpenSession, config_.terminal ? theme::Icon::Terminal : theme::Icon::Screen,
                         L"返回虚拟机" + mode_label, L"继续等待", true, false, true, {}});
        rows_.push_back({Action::ForceStopVm, theme::Icon::Power,
                         L"强制关闭虚拟机", L"可能丢失未保存数据", false, true, true, {}});
        break;
    case VmState::Stopped:
        if (recovery_available_) {
            rows_.push_back({Action::StartIso, theme::Icon::Play,
                             L"从 ISO 恢复安装", portable_display_path(directory_, config_.iso),
                             true, false, true, {}});
            rows_.push_back({Action::StartVm, theme::Icon::Terminal,
                             L"重试启动磁盘", portable_display_path(directory_, config_.disk),
                             false, false, true, {}});
        } else {
            rows_.push_back({Action::StartVm, theme::Icon::Play,
                             L"启动虚拟机", config_.name, true, false, true, {}});
            if (iso_ready && !config_.disk.empty()) {
                rows_.push_back({Action::StartIso, theme::Icon::Screen,
                                 L"从 ISO 安装新系统", portable_display_path(directory_, config_.iso),
                                 false, false, true, {}});
            }
        }
        break;
    }

    rows_.push_back({Action::OpenSettings, theme::Icon::Settings,
                     L"虚拟机设置",
                     std::to_wstring(options_.cpus) + L" vCPU · " + std::to_wstring(options_.memory_mib) + L" MiB",
                     false, false, true, {}});
    rows_.push_back({Action::OpenLogs, theme::Icon::Logs,
                     L"查看会话日志", L"kapsel.log / qemu.log", false, false, true, {}});
    rows_.push_back({Action::OpenFolder, theme::Icon::Folder,
                     L"打开便携包目录", L"kapsel.yml", false, false, true, {}});
}

void HomeView::compute_layout(const RECT& client)
{
    const auto s = [&](int v) { return theme::scale(dpi_, v); };
    const int cw = client.right - client.left;
    const int ch = client.bottom - client.top;

    const int card_w = std::min(s(410), std::max(s(280), cw - s(48)));
    const int row_h = s(44);
    const int card_pad = s(8);
    const int card_h = card_pad * 2 + static_cast<int>(rows_.size()) * row_h;

    const int header_h = s(124);
    const int err_h = error_text_.empty() ? 0 : s(68);
    const int err_gap = error_text_.empty() ? 0 : s(14);
    const int total_h = header_h + err_h + err_gap + card_h;

    const int top_y = std::max(s(20), (ch - total_h) / 2 - s(8));
    const int left_x = (cw - card_w) / 2;

    if (!error_text_.empty()) {
        error_rect_ = {left_x, top_y + header_h, left_x + card_w, top_y + header_h + err_h};
    } else {
        error_rect_ = {};
    }

    const int card_top = top_y + header_h + err_h + err_gap;
    card_rect_ = {left_x, card_top, left_x + card_w, card_top + card_h};

    for (size_t i = 0; i < rows_.size(); ++i) {
        const int ry = card_rect_.top + card_pad + static_cast<int>(i) * row_h;
        rows_[i].bounds = {card_rect_.left + card_pad, ry,
                           card_rect_.right - card_pad, ry + row_h};
    }
}

void HomeView::paint()
{
    PAINTSTRUCT ps{};
    HDC raw = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    compute_layout(client);
    {
        theme::DoubleBuffer buf(raw, client);
        HDC dc = buf;
        const auto s = [&](int v) { return theme::scale(dpi_, v); };
        theme::fill_rect(dc, client, theme::canvas_bg);

        const int cw = client.right - client.left;
        const int header_top = (error_text_.empty() ? card_rect_.top : error_rect_.top) - s(124);

        // Centered Kapsel icon
        const int icon_sz = s(52);
        if (mark_) {
            DrawIconEx(dc, (cw - icon_sz) / 2, header_top, mark_, icon_sz, icon_sz, 0, nullptr, DI_NORMAL);
        }

        // Brand + VM name
        RECT title_rc{s(24), header_top + s(58), cw - s(24), header_top + s(92)};
        theme::draw_text(dc, config_.name.empty() ? L"Kapsel" : config_.name.c_str(),
                         title_rc, font_brand_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

        // Live metadata subtitle
        const std::wstring disk_label = !config_.disk.empty()
            ? portable_display_path(directory_, config_.disk)
            : portable_display_path(directory_, config_.iso);
        const std::wstring sub = (config_.terminal ? L"VirtIO 终端 (hvc0)" : L"图形屏幕") +
            std::wstring(L"  ·  ") + disk_label + L"  ·  " +
            (options_.whpx ? L"WHPX" : L"TCG");
        RECT sub_rc{s(24), header_top + s(92), cw - s(24), header_top + s(116)};
        theme::draw_text(dc, sub.c_str(), sub_rc, font_small_, theme::text_muted,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

        // Error box (when session failed)
        if (!error_text_.empty()) {
            theme::draw_round_rect(dc, error_rect_, theme::danger_bg, theme::danger_border, s(10));
            RECT icon_rc{error_rect_.left + s(14), error_rect_.top, error_rect_.left + s(34), error_rect_.bottom};
            theme::draw_icon(dc, theme::Icon::Alert, icon_rc, theme::danger_text, dpi_);
            RECT msg_rc{error_rect_.left + s(40), error_rect_.top + s(8),
                        error_rect_.right - s(14), error_rect_.bottom - s(8)};
            theme::draw_text(dc, error_text_.c_str(), msg_rc, font_small_, theme::danger_text,
                             DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        // Centered elevated dark action card
        theme::draw_round_rect(dc, card_rect_, theme::surface_bg, theme::border_subtle, s(12));

        for (size_t i = 0; i < rows_.size(); ++i) {
            const auto& row = rows_[i];
            const bool hovered = row.enabled && static_cast<int>(i) == hover_row_;
            const bool pressed = row.enabled && static_cast<int>(i) == pressed_row_;

            if (hovered || pressed) {
                const COLORREF bg = row.danger ? (pressed ? theme::danger_border : theme::danger_hover)
                                               : (pressed ? theme::active_bg : theme::hover_bg);
                theme::draw_round_rect(dc, row.bounds, bg, bg, s(8));
            }

            const COLORREF icon_col = !row.enabled ? theme::text_muted :
                                      row.danger   ? theme::danger_text :
                                      row.accent   ? theme::accent : theme::text_secondary;
            const COLORREF text_col = !row.enabled ? theme::text_muted :
                                      row.danger   ? theme::danger_text : theme::text_primary;

            RECT icon_rc{row.bounds.left + s(12), row.bounds.top,
                         row.bounds.left + s(34), row.bounds.bottom};
            theme::draw_icon(dc, row.icon, icon_rc, icon_col, dpi_);

            RECT label_rc{row.bounds.left + s(42), row.bounds.top,
                          row.bounds.right - s(140), row.bounds.bottom};
            theme::draw_text(dc, row.label.c_str(), label_rc, font_row_, text_col);

            if (!row.detail.empty()) {
                RECT detail_rc{row.bounds.left + s(160), row.bounds.top,
                               row.bounds.right - s(14), row.bounds.bottom};
                theme::draw_text(dc, row.detail.c_str(), detail_rc, font_small_, theme::text_muted,
                                 DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK HomeView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<HomeView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<HomeView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT HomeView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = -1;
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].enabled && PtInRect(&rows_[i].bounds, pt)) {
                hit = static_cast<int>(i);
                break;
            }
        }
        if (hit != hover_row_) {
            hover_row_ = hit;
            InvalidateRect(window_, &card_rect_, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover_row_ != -1) {
            hover_row_ = -1;
            InvalidateRect(window_, &card_rect_, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].enabled && PtInRect(&rows_[i].bounds, pt)) {
                pressed_row_ = static_cast<int>(i);
                SetCapture(window_);
                InvalidateRect(window_, &card_rect_, FALSE);
                break;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (pressed_row_ >= 0) {
            const int idx = pressed_row_;
            pressed_row_ = -1;
            ReleaseCapture();
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            InvalidateRect(window_, &card_rect_, FALSE);
            if (idx < static_cast<int>(rows_.size()) && PtInRect(&rows_[idx].bounds, pt)) {
                if (on_action_) on_action_(rows_[idx].action);
            }
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (pressed_row_ != -1) {
            pressed_row_ = -1;
            InvalidateRect(window_, &card_rect_, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
