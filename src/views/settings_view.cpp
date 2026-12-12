#include "settings_view.h"

#include <windowsx.h>
#include <algorithm>

SettingsView::SettingsView(HWND parent, unsigned dpi, Callbacks callbacks)
    : callbacks_(std::move(callbacks)), dpi_(dpi ? dpi : 96), host_(detect_host_hardware())
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"Kapsel.SettingsView";
        RegisterClassExW(&cls);
        registered = true;
    }
    rebuild_fonts();
    window_ = CreateWindowExW(0, L"Kapsel.SettingsView", L"",
        WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, inst, this);
}

SettingsView::~SettingsView()
{
    if (font_h1_) DeleteObject(font_h1_);
    if (font_sec_) DeleteObject(font_sec_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);
}

void SettingsView::rebuild_fonts()
{
    if (font_h1_) DeleteObject(font_h1_);
    if (font_sec_) DeleteObject(font_sec_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);

    font_h1_    = theme::make_ui_font(dpi_, 16, FW_SEMIBOLD);
    font_sec_   = theme::make_ui_font(dpi_, 9, FW_SEMIBOLD);
    font_label_ = theme::make_ui_font(dpi_, 10, FW_NORMAL);
    font_desc_  = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_val_   = theme::make_mono_font(dpi_, 10, FW_SEMIBOLD);
}

void SettingsView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    InvalidateRect(window_, nullptr, FALSE);
}

void SettingsView::set_state(const VmOptions& options, bool vm_running)
{
    options_ = options;
    vm_running_ = vm_running;
    InvalidateRect(window_, nullptr, FALSE);
}

SettingsView::ControlId SettingsView::hit_test(POINT pt) const
{
    for (const auto& box : boxes_) {
        if (PtInRect(&box.rect, pt)) return box.id;
    }
    return CtrlNone;
}

void SettingsView::activate(ControlId id)
{
    if (id == CtrlBack) {
        if (callbacks_.on_back) callbacks_.on_back();
        return;
    }
    if (id == CtrlOpenConfig) {
        if (callbacks_.on_open_config) callbacks_.on_open_config();
        return;
    }

    VmOptions next = options_;
    switch (id) {
    case CtrlCpuMinus:
        if (next.cpus > 1) --next.cpus;
        break;
    case CtrlCpuPlus:
        if (next.cpus < 64) ++next.cpus;
        break;
    case CtrlMem512:  next.memory_mib = 512; break;
    case CtrlMem1024: next.memory_mib = 1024; break;
    case CtrlMem2048: next.memory_mib = 2048; break;
    case CtrlMem4096: next.memory_mib = 4096; break;
    case CtrlMemMinus:
        next.memory_mib = next.memory_mib > 512 ? next.memory_mib - 256 : 256;
        break;
    case CtrlMemPlus:
        next.memory_mib = std::min(262144u, next.memory_mib + 256u);
        break;
    case CtrlWhpxToggle:
        next.whpx = !next.whpx;
        break;
    case CtrlFontMinus:
        if (next.font_size > 8) --next.font_size;
        break;
    case CtrlFontPlus:
        if (next.font_size < 24) ++next.font_size;
        break;
    case CtrlDebugToggle:
        next.debug = !next.debug;
        break;
    default:
        return;
    }

    if (next.cpus != options_.cpus || next.memory_mib != options_.memory_mib ||
        next.whpx != options_.whpx || next.debug != options_.debug ||
        next.font_size != options_.font_size) {
        options_ = next;
        saved_hint_ = true;
        if (callbacks_.on_change) callbacks_.on_change(options_);
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void SettingsView::paint()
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
        theme::fill_rect(dc, client, theme::canvas_bg);

        const int cw = client.right - client.left;
        const int ch = client.bottom - client.top;
        const int col_w = std::min(s(640), std::max(s(360), cw - s(56)));
        const int x0 = (cw - col_w) / 2;
        const int x1 = x0 + col_w;

        auto add_box = [&](ControlId id, const RECT& r) { boxes_.push_back({id, r}); };
        auto draw_btn = [&](ControlId id, const RECT& r, const wchar_t* label, bool active_pill = false) {
            add_box(id, r);
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            const COLORREF bg = active_pill ? theme::accent :
                                prs ? theme::active_bg :
                                hov ? theme::hover_bg : theme::surface_alt;
            const COLORREF bd = active_pill ? theme::accent :
                                (hov || prs) ? theme::border_strong : theme::border_subtle;
            const COLORREF fg = active_pill ? theme::accent_ink : theme::text_primary;
            theme::draw_round_rect(dc, r, bg, bd, s(6));
            theme::draw_text(dc, label, r, font_desc_, fg,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        auto draw_icon_btn = [&](ControlId id, const RECT& r, theme::Icon icon) {
            add_box(id, r);
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            const COLORREF bg = prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_alt;
            const COLORREF bd = (hov || prs) ? theme::border_strong : theme::border_subtle;
            theme::draw_round_rect(dc, r, bg, bd, s(6));
            theme::draw_icon(dc, icon, r, theme::text_primary, dpi_);
        };

        int y = s(16) - scroll_y_;

        // Top header: Back button + Title + Live hint
        RECT back_rc{x0, y, x0 + s(76), y + s(30)};
        add_box(CtrlBack, back_rc);
        theme::draw_round_rect(dc, back_rc,
                               pressed_ == CtrlBack ? theme::active_bg :
                               hover_ == CtrlBack ? theme::hover_bg : theme::surface_bg,
                               theme::border_subtle, s(7));
        theme::draw_icon(dc, theme::Icon::Back, {back_rc.left + s(6), back_rc.top, back_rc.left + s(28), back_rc.bottom},
                         theme::text_secondary, dpi_);
        theme::draw_text(dc, L"返回", {back_rc.left + s(28), back_rc.top, back_rc.right - s(6), back_rc.bottom},
                         font_desc_, theme::text_primary);

        theme::draw_text(dc, L"虚拟机设置", {x0 + s(90), y, x1 - s(160), y + s(30)},
                         font_h1_, theme::text_primary);

        const wchar_t* hint = vm_running_ ? L"硬件修改将在下次启动生效"
                                          : (saved_hint_ ? L"已保存至 settings.ini" : L"settings.ini");
        theme::draw_text(dc, hint, {x1 - s(220), y, x1, y + s(30)}, font_desc_,
                         vm_running_ ? theme::status_warn : theme::text_muted,
                         DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        y += s(40);

        // Section 1: Virtual Hardware
        theme::draw_text(dc, L"虚拟硬件", {x0 + s(4), y, x1, y + s(18)}, font_sec_, theme::text_muted);
        y += s(22);

        const int row_h = s(54);
        const int mem_row_h = s(68);
        const int card1_h = row_h + mem_row_h + row_h;
        RECT card1{x0, y, x1, y + card1_h};
        theme::draw_round_rect(dc, card1, theme::surface_bg, theme::border_subtle, s(10));

        // Row 1.1: vCPU
        {
            const int ry = y;
            theme::draw_text(dc, L"虚拟 CPU 核心数", {x0 + s(18), ry + s(8), x1 - s(160), ry + s(28)},
                             font_label_, theme::text_primary);
            const std::wstring desc = L"宿主机共 " + std::to_wstring(host_.logical_cpus) + L" 个逻辑核心（1 - 64）";
            theme::draw_text(dc, desc.c_str(), {x0 + s(18), ry + s(28), x1 - s(160), ry + s(46)},
                             font_desc_, theme::text_muted);

            const int cy = ry + (row_h - s(28)) / 2;
            const int btn_w = s(28);
            RECT plus_rc{x1 - s(18) - btn_w, cy, x1 - s(18), cy + s(28)};
            RECT val_rc{plus_rc.left - s(54), cy, plus_rc.left, cy + s(28)};
            RECT minus_rc{val_rc.left - btn_w, cy, val_rc.left, cy + s(28)};
            draw_icon_btn(CtrlCpuMinus, minus_rc, theme::Icon::Minus);
            theme::draw_text(dc, std::to_wstring(options_.cpus).c_str(), val_rc, font_val_, theme::text_primary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            draw_icon_btn(CtrlCpuPlus, plus_rc, theme::Icon::Plus);
        }
        theme::draw_hline(dc, x0 + s(16), x1 - s(16), y + row_h, theme::border_subtle);

        // Row 1.2: Memory
        {
            const int ry = y + row_h;
            theme::draw_text(dc, L"内存大小", {x0 + s(18), ry + s(10), x0 + s(240), ry + s(30)},
                             font_label_, theme::text_primary);
            const std::wstring desc = L"宿主机物理内存 " + std::to_wstring(host_.memory_mib) + L" MiB";
            theme::draw_text(dc, desc.c_str(), {x0 + s(18), ry + s(32), x0 + s(260), ry + s(52)},
                             font_desc_, theme::text_muted);

            const int top_ctrl = ry + s(8);
            const int btn_w = s(26);
            RECT plus_rc{x1 - s(18) - btn_w, top_ctrl, x1 - s(18), top_ctrl + s(24)};
            RECT val_rc{plus_rc.left - s(88), top_ctrl, plus_rc.left, top_ctrl + s(24)};
            RECT minus_rc{val_rc.left - btn_w, top_ctrl, val_rc.left, top_ctrl + s(24)};
            draw_icon_btn(CtrlMemMinus, minus_rc, theme::Icon::Minus);
            const std::wstring mem_txt = std::to_wstring(options_.memory_mib) + L" MiB";
            theme::draw_text(dc, mem_txt.c_str(), val_rc, font_val_, theme::text_primary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            draw_icon_btn(CtrlMemPlus, plus_rc, theme::Icon::Plus);

            const int pill_y = ry + s(38);
            const int pill_w = s(44);
            const int pill_gap = s(6);
            const struct { ControlId id; unsigned mib; const wchar_t* text; } presets[] = {
                {CtrlMem512, 512, L"512M"}, {CtrlMem1024, 1024, L"1G"},
                {CtrlMem2048, 2048, L"2G"}, {CtrlMem4096, 4096, L"4G"}
            };
            int px = x1 - s(18) - 4 * pill_w - 3 * pill_gap;
            for (const auto& p : presets) {
                draw_btn(p.id, {px, pill_y, px + pill_w, pill_y + s(22)}, p.text, options_.memory_mib == p.mib);
                px += pill_w + pill_gap;
            }
        }
        theme::draw_hline(dc, x0 + s(16), x1 - s(16), y + row_h + mem_row_h, theme::border_subtle);

        // Row 1.3: WHPX toggle
        {
            const int ry = y + row_h + mem_row_h;
            theme::draw_text(dc, L"优先使用 WHPX 硬件加速", {x0 + s(18), ry + s(8), x1 - s(90), ry + s(28)},
                             font_label_, theme::text_primary);
            theme::draw_text(dc, L"Windows Hypervisor Platform 不可用时自动回退至 TCG",
                             {x0 + s(18), ry + s(28), x1 - s(90), ry + s(46)},
                             font_desc_, theme::text_muted);
            const int tw = s(42);
            const int th = s(22);
            RECT tog{x1 - s(18) - tw, ry + (row_h - th) / 2, x1 - s(18), ry + (row_h + th) / 2};
            add_box(CtrlWhpxToggle, tog);
            theme::draw_toggle(dc, tog, options_.whpx, hover_ == CtrlWhpxToggle, dpi_);
        }
        y += card1_h + s(14);

        // Section 2: Terminal Appearance
        theme::draw_text(dc, L"终端外观", {x0 + s(4), y, x1, y + s(18)}, font_sec_, theme::text_muted);
        y += s(22);

        RECT card2{x0, y, x1, y + row_h};
        theme::draw_round_rect(dc, card2, theme::surface_bg, theme::border_subtle, s(10));
        {
            const int ry = y;
            theme::draw_text(dc, L"终端字体大小", {x0 + s(18), ry + s(8), x1 - s(170), ry + s(28)},
                             font_label_, theme::text_primary);
            theme::draw_text(dc, L"立即生效 · 也可用 Ctrl+= / Ctrl+- / Ctrl+0 快捷缩放",
                             {x0 + s(18), ry + s(28), x1 - s(170), ry + s(46)},
                             font_desc_, theme::text_muted);
            const int cy = ry + (row_h - s(28)) / 2;
            const int btn_w = s(28);
            RECT plus_rc{x1 - s(18) - btn_w, cy, x1 - s(18), cy + s(28)};
            RECT val_rc{plus_rc.left - s(60), cy, plus_rc.left, cy + s(28)};
            RECT minus_rc{val_rc.left - btn_w, cy, val_rc.left, cy + s(28)};
            draw_icon_btn(CtrlFontMinus, minus_rc, theme::Icon::Minus);
            const std::wstring ftxt = std::to_wstring(options_.font_size) + L" pt";
            theme::draw_text(dc, ftxt.c_str(), val_rc, font_val_, theme::text_primary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            draw_icon_btn(CtrlFontPlus, plus_rc, theme::Icon::Plus);
        }
        y += row_h + s(14);

        // Section 3: Diagnostics & Configuration
        theme::draw_text(dc, L"诊断与配置", {x0 + s(4), y, x1, y + s(18)}, font_sec_, theme::text_muted);
        y += s(22);

        const int card3_h = row_h * 2;
        RECT card3{x0, y, x1, y + card3_h};
        theme::draw_round_rect(dc, card3, theme::surface_bg, theme::border_subtle, s(10));
        {
            const int ry = y;
            theme::draw_text(dc, L"记录调试日志 (DEBUG)", {x0 + s(18), ry + s(8), x1 - s(90), ry + s(28)},
                             font_label_, theme::text_primary);
            theme::draw_text(dc, L"在 data/logs/kapsel.log 中记录详细的排障事件",
                             {x0 + s(18), ry + s(28), x1 - s(90), ry + s(46)},
                             font_desc_, theme::text_muted);
            const int tw = s(42);
            const int th = s(22);
            RECT tog{x1 - s(18) - tw, ry + (row_h - th) / 2, x1 - s(18), ry + (row_h + th) / 2};
            add_box(CtrlDebugToggle, tog);
            theme::draw_toggle(dc, tog, options_.debug, hover_ == CtrlDebugToggle, dpi_);
        }
        theme::draw_hline(dc, x0 + s(16), x1 - s(16), y + row_h, theme::border_subtle);
        {
            const int ry = y + row_h;
            theme::draw_text(dc, L"启动配置文件", {x0 + s(18), ry + s(8), x1 - s(140), ry + s(28)},
                             font_label_, theme::text_primary);
            theme::draw_text(dc, L"在外部编辑器中打开 kapsel.yml 以调整镜像、磁盘或显示模式",
                             {x0 + s(18), ry + s(28), x1 - s(140), ry + s(46)},
                             font_desc_, theme::text_muted);
            const int bw = s(108);
            const int bh = s(28);
            draw_btn(CtrlOpenConfig, {x1 - s(18) - bw, ry + (row_h - bh) / 2, x1 - s(18), ry + (row_h + bh) / 2},
                     L"打开 kapsel.yml");
        }
        y += card3_h + s(16);
        content_h_ = y + scroll_y_;

        // Clamp scroll if window grew
        const int max_scroll = std::max(0, content_h_ - ch);
        if (scroll_y_ > max_scroll) scroll_y_ = max_scroll;
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK SettingsView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<SettingsView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<SettingsView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT SettingsView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_MOUSEWHEEL: {
        RECT client{};
        GetClientRect(window_, &client);
        const int max_scroll = std::max(0, content_h_ - static_cast<int>(client.bottom - client.top));
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        scroll_y_ = std::clamp(scroll_y_ - (delta / WHEEL_DELTA) * theme::scale(dpi_, 36), 0, max_scroll);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const ControlId hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != hover_) {
            hover_ = hit;
            InvalidateRect(window_, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hover_ != CtrlNone) {
            hover_ = CtrlNone;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        const ControlId hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != CtrlNone) {
            pressed_ = hit;
            SetCapture(window_);
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (pressed_ != CtrlNone) {
            const ControlId orig = pressed_;
            pressed_ = CtrlNone;
            ReleaseCapture();
            const ControlId hit = hit_test({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            InvalidateRect(window_, nullptr, FALSE);
            if (hit == orig) activate(orig);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (pressed_ != CtrlNone) {
            pressed_ = CtrlNone;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && callbacks_.on_back) {
            callbacks_.on_back();
            return 0;
        }
        break;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
