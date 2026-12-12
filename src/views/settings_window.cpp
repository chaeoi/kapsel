#include "settings_window.h"
#include "virtualization/boot_config.h"
#include "version.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cstring>

namespace {
constexpr const wchar_t* log_files[3] = {L"kapsel.log", L"qemu.log", L"firmware.log"};
}

SettingsWindow::SettingsWindow(HWND owner, unsigned dpi, std::wstring log_folder, Callbacks callbacks)
    : owner_(owner), log_folder_(std::move(log_folder)), callbacks_(std::move(callbacks)),
      dpi_(dpi ? dpi : 96), host_(detect_host_hardware())
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"Kapsel.SettingsWindow";
        RegisterClassExW(&cls);
        registered = true;
    }
    rebuild_fonts();
    const int w = theme::scale(dpi_, 684);
    const int h = theme::scale(dpi_, 456);
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"Kapsel.SettingsWindow", L"Kapsel 设置",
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

SettingsWindow::~SettingsWindow()
{
    if (window_ && IsWindow(window_)) DestroyWindow(window_);
    if (font_title_) DeleteObject(font_title_);
    if (font_nav_) DeleteObject(font_nav_);
    if (font_h2_) DeleteObject(font_h2_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);
    if (font_mono_) DeleteObject(font_mono_);
}

void SettingsWindow::rebuild_fonts()
{
    if (font_title_) DeleteObject(font_title_);
    if (font_nav_) DeleteObject(font_nav_);
    if (font_h2_) DeleteObject(font_h2_);
    if (font_label_) DeleteObject(font_label_);
    if (font_desc_) DeleteObject(font_desc_);
    if (font_val_) DeleteObject(font_val_);
    if (font_mono_) DeleteObject(font_mono_);

    font_title_ = theme::make_ui_font(dpi_, 10, FW_SEMIBOLD);
    font_nav_   = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_h2_    = theme::make_ui_font(dpi_, 13, FW_SEMIBOLD);
    font_label_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_desc_  = theme::make_ui_font(dpi_, 8, FW_NORMAL);
    font_val_   = theme::make_mono_font(dpi_, 9, FW_SEMIBOLD);
    font_mono_  = theme::make_mono_font(dpi_, 8, FW_NORMAL);
    log_line_h_ = theme::scale(dpi_, 18);
}

void SettingsWindow::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    if (window_) {
        SetWindowPos(window_, nullptr, 0, 0, theme::scale(dpi_, 684), theme::scale(dpi_, 456),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window_, nullptr, FALSE);
    }
}

void SettingsWindow::set_state(const VmOptions& options, bool vm_running, bool iso_available,
                               const std::wstring& summary)
{
    options_ = options;
    vm_running_ = vm_running;
    iso_available_ = iso_available;
    if (!summary.empty()) summary_ = summary;
    if (window_ && IsWindowVisible(window_))
        InvalidateRect(window_, nullptr, FALSE);
}

void SettingsWindow::center_over_owner()
{
    if (!window_ || !owner_) return;
    RECT own{}, dlg{};
    GetWindowRect(owner_, &own);
    GetWindowRect(window_, &dlg);
    const int dw = dlg.right - dlg.left;
    const int dh = dlg.bottom - dlg.top;
    int x = own.left + ((own.right - own.left) - dw) / 2;
    int y = own.top + ((own.bottom - own.top) - dh) / 2;

    HMONITOR mon = MonitorFromWindow(owner_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        x = std::clamp(x, static_cast<int>(mi.rcWork.left + 8),
                       std::max(static_cast<int>(mi.rcWork.left + 8), static_cast<int>(mi.rcWork.right - dw - 8)));
        y = std::clamp(y, static_cast<int>(mi.rcWork.top + 8),
                       std::max(static_cast<int>(mi.rcWork.top + 8), static_cast<int>(mi.rcWork.bottom - dh - 8)));
    }
    SetWindowPos(window_, HWND_TOP, x, y, 0, 0, SWP_NOSIZE);
}

void SettingsWindow::show(Page page)
{
    if (!window_) return;
    const bool was_visible = IsWindowVisible(window_) != 0;
    page_ = page;
    copied_hint_ = false;
    if (page_ == Page::Logs) load_log_file();
    if (!was_visible) center_over_owner();
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(window_);
    InvalidateRect(window_, nullptr, FALSE);
}

void SettingsWindow::hide()
{
    if (!window_ || !IsWindowVisible(window_)) return;
    ShowWindow(window_, SW_HIDE);
    if (callbacks_.on_closed) callbacks_.on_closed();
}

void SettingsWindow::load_log_file()
{
    log_lines_.clear();
    log_raw_.clear();
    log_scroll_ = 0;

    const std::wstring path = log_folder_ + L"\\" + log_files[log_file_];
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        log_lines_.push_back(L"暂无日志文件：" + std::wstring(log_files[log_file_]));
        return;
    }
    LARGE_INTEGER size{};
    GetFileSizeEx(file, &size);
    constexpr LONGLONG max_bytes = 256 * 1024;
    if (size.QuadPart > max_bytes) {
        LARGE_INTEGER off{};
        off.QuadPart = size.QuadPart - max_bytes;
        SetFilePointerEx(file, off, nullptr, FILE_BEGIN);
    }
    const DWORD want = static_cast<DWORD>(std::min<LONGLONG>(size.QuadPart, max_bytes));
    std::string bytes(want, '\0');
    DWORD got = 0;
    if (want && ReadFile(file, bytes.data(), want, &got, nullptr)) bytes.resize(got);
    else bytes.clear();
    CloseHandle(file);

    if (bytes.empty()) {
        log_lines_.push_back(L"日志文件为空。");
        return;
    }
    log_raw_ = utf16(bytes);
    size_t start = 0;
    while (start <= log_raw_.size()) {
        size_t end = log_raw_.find(L'\n', start);
        if (end == std::wstring::npos) end = log_raw_.size();
        std::wstring line = log_raw_.substr(start, end - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        log_lines_.push_back(std::move(line));
        if (end == log_raw_.size()) break;
        start = end + 1;
    }
    const int vis = std::max(1, theme::scale(dpi_, 290) / log_line_h_);
    log_scroll_ = std::max(0, static_cast<int>(log_lines_.size()) - vis);
}

void SettingsWindow::copy_logs()
{
    if (log_raw_.empty() || !OpenClipboard(window_)) return;
    const SIZE_T bytes = (log_raw_.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, log_raw_.c_str(), bytes);
            GlobalUnlock(mem);
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, mem)) {
                mem = nullptr;
                copied_hint_ = true;
            }
        }
        if (mem) GlobalFree(mem);
    }
    CloseClipboard();
    InvalidateRect(window_, nullptr, FALSE);
}

SettingsWindow::Ctrl SettingsWindow::hit_test(POINT pt) const
{
    for (const auto& b : boxes_) {
        if (PtInRect(&b.rect, pt)) return b.id;
    }
    return None;
}

void SettingsWindow::activate(Ctrl id)
{
    copied_hint_ = false;
    switch (id) {
    case BtnClose:     hide(); return;
    case NavHardware:  page_ = Page::Hardware; InvalidateRect(window_, nullptr, FALSE); return;
    case NavTerminal:  page_ = Page::Terminal; InvalidateRect(window_, nullptr, FALSE); return;
    case NavLogs:      page_ = Page::Logs; load_log_file(); InvalidateRect(window_, nullptr, FALSE); return;
    case OpenConfig:   if (callbacks_.on_open_config) callbacks_.on_open_config(); return;
    case OpenFolder:   if (callbacks_.on_open_folder) callbacks_.on_open_folder(); return;
    case StartIso:
        hide();
        if (callbacks_.on_start_iso) callbacks_.on_start_iso();
        return;
    case LogFile0:     log_file_ = 0; load_log_file(); InvalidateRect(window_, nullptr, FALSE); return;
    case LogFile1:     log_file_ = 1; load_log_file(); InvalidateRect(window_, nullptr, FALSE); return;
    case LogFile2:     log_file_ = 2; load_log_file(); InvalidateRect(window_, nullptr, FALSE); return;
    case LogRefresh:   load_log_file(); InvalidateRect(window_, nullptr, FALSE); return;
    case LogCopy:      copy_logs(); return;
    case LogOpenDir:   if (callbacks_.on_open_logs_folder) callbacks_.on_open_logs_folder(); return;
    default: break;
    }

    VmOptions next = options_;
    switch (id) {
    case CpuMinus:    if (next.cpus > 1) --next.cpus; break;
    case CpuPlus:     if (next.cpus < 64) ++next.cpus; break;
    case Mem512:      next.memory_mib = 512; break;
    case Mem1024:     next.memory_mib = 1024; break;
    case Mem2048:     next.memory_mib = 2048; break;
    case Mem4096:     next.memory_mib = 4096; break;
    case MemMinus:    next.memory_mib = next.memory_mib > 512 ? next.memory_mib - 256 : 256; break;
    case MemPlus:     next.memory_mib = std::min(262144u, next.memory_mib + 256u); break;
    case WhpxToggle:  next.whpx = !next.whpx; break;
    case FontMinus:   if (next.font_size > 8) --next.font_size; break;
    case FontPlus:    if (next.font_size < 24) ++next.font_size; break;
    case DebugToggle: next.debug = !next.debug; break;
    default: return;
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

void SettingsWindow::paint_hardware(HDC dc, const RECT& pane)
{
    const auto s = [&](int v) { return theme::scale(dpi_, v); };
    const int x0 = pane.left + s(26);
    const int x1 = pane.right - s(26);
    int y = pane.top + s(22);

    auto draw_icon_btn = [&](Ctrl id, const RECT& r, theme::Icon icon) {
        boxes_.push_back({id, r});
        const bool hov = hover_ == id;
        const bool prs = pressed_ == id;
        theme::draw_round_rect(dc, r,
                               prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_bg,
                               (hov || prs) ? theme::border_strong : theme::border_subtle, s(6));
        theme::draw_icon(dc, icon, r, theme::text_primary, dpi_);
    };

    theme::draw_text(dc, L"虚拟硬件", {x0, y, x0 + s(160), y + s(24)}, font_h2_, theme::text_primary);
    if (vm_running_) {
        RECT pill{x1 - s(112), y + s(1), x1, y + s(23)};
        theme::draw_round_rect(dc, pill, theme::banner_warn_bg, theme::banner_warn_border, s(11));
        theme::draw_text(dc, L"下次启动生效", pill, font_desc_, theme::status_warn,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    y += s(40);

    // Row 1: vCPU
    {
        const int rh = s(56);
        theme::draw_text(dc, L"虚拟 CPU 核心数", {x0, y + s(6), x1 - s(140), y + s(26)}, font_label_, theme::text_primary);
        const std::wstring sub = L"宿主机共 " + std::to_wstring(host_.logical_cpus) + L" 个逻辑核心（可选 1 - 64）";
        theme::draw_text(dc, sub.c_str(), {x0, y + s(28), x1 - s(140), y + s(46)}, font_desc_, theme::text_muted);

        const int bw = s(28);
        const int cy = y + (rh - bw) / 2;
        RECT plus{x1 - bw, cy, x1, cy + bw};
        RECT val{plus.left - s(48), cy, plus.left, cy + bw};
        RECT minus{val.left - bw, cy, val.left, cy + bw};
        draw_icon_btn(CpuMinus, minus, theme::Icon::Minus);
        theme::draw_text(dc, std::to_wstring(options_.cpus).c_str(), val, font_val_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        draw_icon_btn(CpuPlus, plus, theme::Icon::Plus);
        y += rh;
    }
    theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
    y += s(10);

    // Row 2: Memory
    {
        theme::draw_text(dc, L"内存大小", {x0, y + s(6), x0 + s(180), y + s(26)}, font_label_, theme::text_primary);
        const std::wstring sub = L"宿主机物理内存 " + std::to_wstring(host_.memory_mib) + L" MiB";
        theme::draw_text(dc, sub.c_str(), {x0, y + s(28), x0 + s(220), y + s(46)}, font_desc_, theme::text_muted);

        const int bw = s(28);
        const int cy = y + s(8);
        RECT plus{x1 - bw, cy, x1, cy + bw};
        RECT val{plus.left - s(84), cy, plus.left, cy + bw};
        RECT minus{val.left - bw, cy, val.left, cy + bw};
        draw_icon_btn(MemMinus, minus, theme::Icon::Minus);
        const std::wstring mtxt = std::to_wstring(options_.memory_mib) + L" MiB";
        theme::draw_text(dc, mtxt.c_str(), val, font_val_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        draw_icon_btn(MemPlus, plus, theme::Icon::Plus);

        // Quick preset segmented strip
        const int py = y + s(54);
        const int gap = s(8);
        const int pw = (x1 - x0 - gap * 3) / 4;
        const struct { Ctrl id; unsigned mib; const wchar_t* label; } presets[] = {
            {Mem512, 512, L"512 MiB"}, {Mem1024, 1024, L"1 GiB"},
            {Mem2048, 2048, L"2 GiB"}, {Mem4096, 4096, L"4 GiB"},
        };
        for (int i = 0; i < 4; ++i) {
            const int px = x0 + i * (pw + gap);
            const int pr = (i == 3) ? x1 : (px + pw);
            RECT r{px, py, pr, py + s(28)};
            boxes_.push_back({presets[i].id, r});
            const bool act = options_.memory_mib == presets[i].mib;
            const bool hov = hover_ == presets[i].id;
            theme::draw_round_rect(dc, r,
                                   act ? theme::accent : hov ? theme::hover_bg : theme::surface_bg,
                                   act ? theme::accent : hov ? theme::border_strong : theme::border_subtle, s(7));
            theme::draw_text(dc, presets[i].label, r, font_desc_,
                             act ? theme::accent_ink : theme::text_primary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
        y += s(96);
    }
    theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
    y += s(10);

    // Row 3: WHPX
    {
        const int rh = s(56);
        theme::draw_text(dc, L"优先使用 WHPX 硬件加速", {x0, y + s(6), x1 - s(64), y + s(26)},
                         font_label_, theme::text_primary);
        theme::draw_text(dc, L"Windows Hypervisor Platform 不可用时自动回退至 TCG",
                         {x0, y + s(28), x1 - s(64), y + s(46)}, font_desc_, theme::text_muted);
        const int tw = s(42);
        const int th = s(23);
        RECT tog{x1 - tw, y + (rh - th) / 2, x1, y + (rh + th) / 2};
        boxes_.push_back({WhpxToggle, tog});
        theme::draw_toggle(dc, tog, options_.whpx, hover_ == WhpxToggle, dpi_);
        y += rh;
    }

    // Subtle grounded current-config summary strip at bottom of pane
    if (!summary_.empty()) {
        RECT card{x0, pane.bottom - s(56), x1, pane.bottom - s(20)};
        theme::draw_round_rect(dc, card, theme::surface_alt, theme::border_subtle, s(8));
        theme::draw_text(dc, summary_.c_str(), {card.left + s(14), card.top, card.right - s(14), card.bottom},
                         font_desc_, theme::text_muted);
    }
}

void SettingsWindow::paint_terminal(HDC dc, const RECT& pane)
{
    const auto s = [&](int v) { return theme::scale(dpi_, v); };
    const int x0 = pane.left + s(26);
    const int x1 = pane.right - s(26);
    int y = pane.top + s(22);

    auto draw_icon_btn = [&](Ctrl id, const RECT& r, theme::Icon icon) {
        boxes_.push_back({id, r});
        const bool hov = hover_ == id;
        const bool prs = pressed_ == id;
        theme::draw_round_rect(dc, r,
                               prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_bg,
                               (hov || prs) ? theme::border_strong : theme::border_subtle, s(6));
        theme::draw_icon(dc, icon, r, theme::text_primary, dpi_);
    };

    theme::draw_text(dc, L"终端与配置", {x0, y, x1, y + s(24)}, font_h2_, theme::text_primary);
    y += s(40);

    // Row 1: Terminal font size
    {
        const int rh = s(56);
        theme::draw_text(dc, L"终端字体大小", {x0, y + s(6), x1 - s(150), y + s(26)}, font_label_, theme::text_primary);
        theme::draw_text(dc, L"实时生效 · 支持 Ctrl+= / Ctrl+- / Ctrl+0 与 Ctrl+滚轮",
                         {x0, y + s(28), x1 - s(150), y + s(46)}, font_desc_, theme::text_muted);
        const int bw = s(28);
        const int cy = y + (rh - bw) / 2;
        RECT plus{x1 - bw, cy, x1, cy + bw};
        RECT val{plus.left - s(56), cy, plus.left, cy + bw};
        RECT minus{val.left - bw, cy, val.left, cy + bw};
        draw_icon_btn(FontMinus, minus, theme::Icon::Minus);
        const std::wstring ftxt = std::to_wstring(options_.font_size) + L" pt";
        theme::draw_text(dc, ftxt.c_str(), val, font_val_, theme::text_primary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        draw_icon_btn(FontPlus, plus, theme::Icon::Plus);
        y += rh;
    }
    theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
    y += s(10);

    // Row 2: Debug logging
    {
        const int rh = s(56);
        theme::draw_text(dc, L"记录调试日志 (DEBUG)", {x0, y + s(6), x1 - s(64), y + s(26)},
                         font_label_, theme::text_primary);
        theme::draw_text(dc, L"在 data/logs/kapsel.log 中记录虚拟硬件与加速模式排障信息",
                         {x0, y + s(28), x1 - s(64), y + s(46)}, font_desc_, theme::text_muted);
        const int tw = s(42);
        const int th = s(23);
        RECT tog{x1 - tw, y + (rh - th) / 2, x1, y + (rh + th) / 2};
        boxes_.push_back({DebugToggle, tog});
        theme::draw_toggle(dc, tog, options_.debug, hover_ == DebugToggle, dpi_);
        y += rh;
    }
    theme::draw_hline(dc, x0, x1, y, theme::border_subtle);
    y += s(18);

    // Row 3: Config & directory tools
    theme::draw_text(dc, L"配置与镜像维护", {x0, y, x1, y + s(20)}, font_label_, theme::text_primary);
    y += s(28);

    const int gap = s(10);
    const int bw = (x1 - x0 - gap) / 2;
    const int bh = s(36);
    auto draw_util = [&](Ctrl id, const RECT& r, theme::Icon icon, const wchar_t* label, bool acc = false) {
        boxes_.push_back({id, r});
        const bool hov = hover_ == id;
        const bool prs = pressed_ == id;
        theme::draw_round_rect(dc, r,
                               prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_bg,
                               (hov || prs) ? theme::border_strong : theme::border_subtle, s(8));
        theme::draw_icon(dc, icon, {r.left + s(12), r.top, r.left + s(32), r.bottom},
                         acc ? theme::accent : (hov ? theme::text_primary : theme::text_secondary), dpi_);
        theme::draw_text(dc, label, {r.left + s(38), r.top, r.right - s(10), r.bottom},
                         font_desc_, theme::text_primary);
    };

    draw_util(OpenConfig, {x0, y, x0 + bw, y + bh}, theme::Icon::File, L"编辑 kapsel.yml");
    draw_util(OpenFolder, {x0 + bw + gap, y, x1, y + bh}, theme::Icon::Folder, L"打开便携包目录");
    y += bh + s(10);

    if (iso_available_ && !vm_running_) {
        draw_util(StartIso, {x0, y, x1, y + bh}, theme::Icon::Disc, L"从 kapsel.yml 指定的 ISO 安装 / 恢复系统", true);
    }
}

void SettingsWindow::paint_logs(HDC dc, const RECT& pane)
{
    const auto s = [&](int v) { return theme::scale(dpi_, v); };
    const int x0 = pane.left + s(20);
    const int x1 = pane.right - s(20);
    int y = pane.top + s(18);

    const int tab_h = s(28);
    const Ctrl fids[3] = {LogFile0, LogFile1, LogFile2};
    const int fws[3] = {s(82), s(74), s(94)};
    int tx = x0;
    for (int i = 0; i < 3; ++i) {
        RECT r{tx, y, tx + fws[i], y + tab_h};
        boxes_.push_back({fids[i], r});
        const bool act = log_file_ == i;
        const bool hov = hover_ == fids[i];
        theme::draw_round_rect(dc, r,
                               act ? theme::active_bg : hov ? theme::hover_bg : theme::surface_alt,
                               act ? theme::accent : theme::border_subtle, s(7));
        theme::draw_text(dc, log_files[i], r, font_desc_, act ? theme::accent : theme::text_secondary,
                         DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        tx += fws[i] + s(6);
    }

    // Right toolbar icons
    const int ibw = s(28);
    const struct { Ctrl id; theme::Icon icon; } acts[] = {
        {LogOpenDir, theme::Icon::Folder},
        {LogCopy,    theme::Icon::Copy},
        {LogRefresh, theme::Icon::Refresh},
    };
    int rx = x1;
    for (const auto& a : acts) {
        RECT r{rx - ibw, y, rx, y + tab_h};
        boxes_.push_back({a.id, r});
        const bool hov = hover_ == a.id;
        const bool prs = pressed_ == a.id;
        theme::draw_round_rect(dc, r,
                               prs ? theme::active_bg : hov ? theme::hover_bg : theme::surface_alt,
                               (hov || prs) ? theme::border_strong : theme::border_subtle, s(7));
        theme::draw_icon(dc, a.icon, r, hov ? theme::text_primary : theme::text_secondary, dpi_);
        rx -= ibw + s(5);
    }
    y += tab_h + s(12);

    // Wide monospace log area
    RECT box{x0, y, x1, pane.bottom - s(18)};
    theme::draw_round_rect(dc, box, theme::canvas_bg, theme::border_subtle, s(8));

    const int top_in = box.top + s(10);
    const int bot_in = box.bottom - s(10);
    const int vis = std::max(1, static_cast<int>(bot_in - top_in) / log_line_h_);
    const int max_s = std::max(0, static_cast<int>(log_lines_.size()) - vis);
    log_scroll_ = std::clamp(log_scroll_, 0, max_s);

    HRGN clip = CreateRectRgn(box.left + s(10), top_in, box.right - s(12), bot_in);
    SelectClipRgn(dc, clip);
    for (int i = 0; i < vis && log_scroll_ + i < static_cast<int>(log_lines_.size()); ++i) {
        const auto& line = log_lines_[static_cast<size_t>(log_scroll_ + i)];
        COLORREF col = theme::text_secondary;
        if (line.find(L"[ERROR]") != std::wstring::npos) col = theme::status_err;
        else if (line.find(L"[WARN]") != std::wstring::npos) col = theme::status_warn;
        else if (line.find(L"[INFO]") != std::wstring::npos) col = theme::text_primary;
        else if (line.find(L"[DEBUG]") != std::wstring::npos) col = theme::text_muted;

        RECT lr{box.left + s(12), top_in + i * log_line_h_, box.right - s(14), top_in + (i + 1) * log_line_h_};
        theme::draw_text(dc, line.c_str(), lr, font_mono_, col,
                         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);

    if (max_s > 0) {
        const int th = bot_in - top_in;
        const int thumb_h = std::max(s(24), th * vis / static_cast<int>(log_lines_.size()));
        const int ty = top_in + (th - thumb_h) * log_scroll_ / max_s;
        theme::draw_round_rect(dc, {box.right - s(8), ty, box.right - s(4), ty + thumb_h},
                               theme::border_strong, theme::border_strong, s(4));
    }
}

void SettingsWindow::paint()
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

        const int hdr_h = s(40);
        const int side_w = s(144);

        // Background fills
        theme::fill_rect(dc, {0, 0, client.right, hdr_h}, theme::chrome_bg);
        theme::fill_rect(dc, {0, hdr_h, side_w, client.bottom}, theme::surface_alt);
        theme::fill_rect(dc, {side_w, hdr_h, client.right, client.bottom}, theme::drawer_bg);
        theme::draw_hline(dc, 0, client.right, hdr_h - 1, theme::border_subtle);
        theme::draw_vline(dc, side_w, hdr_h, client.bottom, theme::border_subtle);

        // Header title & subtle saved indicator
        theme::draw_text(dc, L"设置", {s(18), 0, s(120), hdr_h}, font_title_, theme::text_primary);
        if (copied_hint_) {
            theme::draw_text(dc, L"已复制到剪贴板", {s(120), 0, client.right - s(56), hdr_h},
                             font_desc_, theme::status_ok,
                             DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        } else if (saved_hint_) {
            theme::draw_text(dc, L"已自动保存", {s(120), 0, client.right - s(56), hdr_h},
                             font_desc_, theme::text_muted,
                             DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        // Header close button
        RECT close_rc{client.right - s(44), 0, client.right, hdr_h - 1};
        boxes_.push_back({BtnClose, close_rc});
        if (hover_ == BtnClose || pressed_ == BtnClose) {
            theme::fill_rect(dc, close_rc, pressed_ == BtnClose ? theme::close_press : theme::close_hover);
        }
        theme::draw_icon(dc, theme::Icon::Close, close_rc,
                         (hover_ == BtnClose || pressed_ == BtnClose) ? RGB(255, 255, 255) : theme::text_secondary, dpi_);

        // Left Sidebar Nav
        const struct { Ctrl id; Page p; theme::Icon icon; const wchar_t* label; } navs[] = {
            {NavHardware, Page::Hardware, theme::Icon::Cpu,      L"虚拟硬件"},
            {NavTerminal, Page::Terminal, theme::Icon::Terminal, L"终端与配置"},
            {NavLogs,     Page::Logs,     theme::Icon::Logs,     L"运行日志"},
        };
        int ny = hdr_h + s(14);
        for (const auto& n : navs) {
            RECT r{s(10), ny, side_w - s(10), ny + s(34)};
            boxes_.push_back({n.id, r});
            const bool act = page_ == n.p;
            const bool hov = hover_ == n.id;
            if (act || hov) {
                theme::draw_round_rect(dc, r, act ? theme::active_bg : theme::hover_bg,
                                       act ? theme::active_bg : theme::hover_bg, s(7));
            }
            theme::draw_icon(dc, n.icon, {r.left + s(10), r.top, r.left + s(30), r.bottom},
                             act ? theme::accent : (hov ? theme::text_primary : theme::text_secondary), dpi_);
            theme::draw_text(dc, n.label, {r.left + s(36), r.top, r.right - s(8), r.bottom}, font_nav_,
                             act ? theme::text_primary : (hov ? theme::text_primary : theme::text_secondary));
            ny += s(40);
        }

        // Quiet version footer in sidebar
        const std::wstring ver = L"Kapsel " + utf16(KAPSEL_VERSION);
        theme::draw_text(dc, ver.c_str(), {s(18), client.bottom - s(32), side_w - s(10), client.bottom - s(10)},
                         font_desc_, theme::text_muted);

        // Active Right Pane
        RECT pane{side_w + 1, hdr_h, client.right, client.bottom};
        if (page_ == Page::Hardware) paint_hardware(dc, pane);
        else if (page_ == Page::Terminal) paint_terminal(dc, pane);
        else paint_logs(dc, pane);

        // Clean 1px outer border
        theme::draw_hline(dc, 0, client.right, 0, theme::border_strong);
        theme::draw_hline(dc, 0, client.right, client.bottom - 1, theme::border_strong);
        theme::draw_vline(dc, 0, 0, client.bottom, theme::border_strong);
        theme::draw_vline(dc, client.right - 1, 0, client.bottom, theme::border_strong);
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK SettingsWindow::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<SettingsWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT SettingsWindow::handle(UINT message, WPARAM wp, LPARAM lp)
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
    case WM_MOUSEWHEEL:
        if (page_ == Page::Logs) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            log_scroll_ = std::max(0, log_scroll_ - (delta / WHEEL_DELTA) * 4);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        break;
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
        if (wp == VK_ESCAPE) { hide(); return 0; }
        if (page_ == Page::Logs) {
            if (wp == VK_F5) { load_log_file(); InvalidateRect(window_, nullptr, FALSE); return 0; }
            if (wp == VK_PRIOR) { log_scroll_ = std::max(0, log_scroll_ - 12); InvalidateRect(window_, nullptr, FALSE); return 0; }
            if (wp == VK_NEXT) { log_scroll_ += 12; InvalidateRect(window_, nullptr, FALSE); return 0; }
        }
        break;
    case WM_CLOSE:
        hide();
        return 0;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
