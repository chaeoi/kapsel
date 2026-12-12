#include "logs_view.h"
#include "virtualization/boot_config.h"

#include <windowsx.h>
#include <algorithm>
#include <cstring>
#include <fstream>

namespace {
constexpr const wchar_t* tab_files[3] = {L"kapsel.log", L"qemu.log", L"firmware.log"};
}

LogsView::LogsView(HWND parent, unsigned dpi, std::wstring log_folder, Callbacks callbacks)
    : log_folder_(std::move(log_folder)), callbacks_(std::move(callbacks)), dpi_(dpi ? dpi : 96)
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = L"Kapsel.LogsView";
        RegisterClassExW(&cls);
        registered = true;
    }
    rebuild_fonts();
    window_ = CreateWindowExW(0, L"Kapsel.LogsView", L"",
        WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr, inst, this);
}

LogsView::~LogsView()
{
    if (font_ui_) DeleteObject(font_ui_);
    if (font_mono_) DeleteObject(font_mono_);
}

void LogsView::rebuild_fonts()
{
    if (font_ui_) DeleteObject(font_ui_);
    if (font_mono_) DeleteObject(font_mono_);
    font_ui_ = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_mono_ = theme::make_mono_font(dpi_, 9, FW_NORMAL);
    line_h_ = theme::scale(dpi_, 19);
}

void LogsView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    InvalidateRect(window_, nullptr, FALSE);
}

void LogsView::reload()
{
    load_active_file();
    InvalidateRect(window_, nullptr, FALSE);
}

void LogsView::load_active_file()
{
    lines_.clear();
    raw_text_.clear();
    scroll_line_ = 0;

    const std::wstring path = log_folder_ + L"\\" + tab_files[active_tab_];
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        lines_.push_back(L"暂无日志文件：" + std::wstring(tab_files[active_tab_]));
        return;
    }
    LARGE_INTEGER file_size{};
    GetFileSizeEx(file, &file_size);
    constexpr LONGLONG max_bytes = 256 * 1024;
    if (file_size.QuadPart > max_bytes) {
        LARGE_INTEGER offset{};
        offset.QuadPart = file_size.QuadPart - max_bytes;
        SetFilePointerEx(file, offset, nullptr, FILE_BEGIN);
    }
    const DWORD to_read = static_cast<DWORD>(std::min<LONGLONG>(file_size.QuadPart, max_bytes));
    std::string bytes(to_read, '\0');
    DWORD read = 0;
    if (to_read && ReadFile(file, bytes.data(), to_read, &read, nullptr)) {
        bytes.resize(read);
    } else {
        bytes.clear();
    }
    CloseHandle(file);

    if (bytes.empty()) {
        lines_.push_back(L"日志文件为空。");
        return;
    }
    raw_text_ = utf16(bytes);
    size_t start = 0;
    while (start <= raw_text_.size()) {
        size_t end = raw_text_.find(L'\n', start);
        if (end == std::wstring::npos) end = raw_text_.size();
        std::wstring line = raw_text_.substr(start, end - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        lines_.push_back(std::move(line));
        if (end == raw_text_.size()) break;
        start = end + 1;
    }
    // Start scrolled to the latest lines
    RECT client{};
    GetClientRect(window_, &client);
    const int content_h = std::max(1, static_cast<int>(client.bottom - client.top) - theme::scale(dpi_, 76));
    const int visible = std::max(1, content_h / line_h_);
    scroll_line_ = std::max(0, static_cast<int>(lines_.size()) - visible);
}

void LogsView::copy_all()
{
    if (raw_text_.empty() || !OpenClipboard(window_)) return;
    const SIZE_T bytes = (raw_text_.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, raw_text_.c_str(), bytes);
            GlobalUnlock(mem);
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, mem)) mem = nullptr;
        }
        if (mem) GlobalFree(mem);
    }
    CloseClipboard();
}

LogsView::Ctrl LogsView::hit_test(POINT pt) const
{
    for (const auto& box : boxes_) {
        if (PtInRect(&box.rect, pt)) return box.id;
    }
    return None;
}

void LogsView::activate(Ctrl id)
{
    switch (id) {
    case Back:
        if (callbacks_.on_back) callbacks_.on_back();
        break;
    case TabKapsel:
        active_tab_ = 0; reload(); break;
    case TabQemu:
        active_tab_ = 1; reload(); break;
    case TabFirmware:
        active_tab_ = 2; reload(); break;
    case Refresh:
        reload(); break;
    case Copy:
        copy_all(); break;
    case OpenFolder:
        if (callbacks_.on_open_folder) callbacks_.on_open_folder();
        break;
    default: break;
    }
}

void LogsView::paint()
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

        const int pad = s(18);
        const int top_y = s(14);
        const int bar_h = s(32);

        auto add_box = [&](Ctrl id, const RECT& r) { boxes_.push_back({id, r}); };
        auto draw_btn = [&](Ctrl id, const RECT& r, const wchar_t* text, bool active = false) {
            add_box(id, r);
            const bool hov = hover_ == id;
            const bool prs = pressed_ == id;
            const COLORREF bg = active ? theme::active_bg :
                                prs ? theme::active_bg :
                                hov ? theme::hover_bg : theme::surface_bg;
            const COLORREF bd = active ? theme::accent :
                                (hov || prs) ? theme::border_strong : theme::border_subtle;
            const COLORREF fg = active ? theme::accent : theme::text_primary;
            theme::draw_round_rect(dc, r, bg, bd, s(7));
            theme::draw_text(dc, text, r, font_ui_, fg,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };

        // Back button
        RECT back_rc{pad, top_y, pad + s(72), top_y + bar_h};
        add_box(Back, back_rc);
        theme::draw_round_rect(dc, back_rc,
                               pressed_ == Back ? theme::active_bg :
                               hover_ == Back ? theme::hover_bg : theme::surface_bg,
                               theme::border_subtle, s(7));
        theme::draw_icon(dc, theme::Icon::Back, {back_rc.left + s(6), back_rc.top, back_rc.left + s(26), back_rc.bottom},
                         theme::text_secondary, dpi_);
        theme::draw_text(dc, L"返回", {back_rc.left + s(26), back_rc.top, back_rc.right - s(6), back_rc.bottom},
                         font_ui_, theme::text_primary);

        // Log file tabs
        int tx = back_rc.right + s(12);
        const Ctrl tab_ids[3] = {TabKapsel, TabQemu, TabFirmware};
        const int tab_ws[3] = {s(92), s(80), s(102)};
        for (int i = 0; i < 3; ++i) {
            draw_btn(tab_ids[i], {tx, top_y, tx + tab_ws[i], top_y + bar_h}, tab_files[i], active_tab_ == i);
            tx += tab_ws[i] + s(6);
        }

        // Right toolbar actions
        int rx = client.right - pad;
        const int open_w = s(84);
        draw_btn(OpenFolder, {rx - open_w, top_y, rx, top_y + bar_h}, L"打开目录");
        rx -= open_w + s(6);
        const int copy_w = s(64);
        draw_btn(Copy, {rx - copy_w, top_y, rx, top_y + bar_h}, L"复制");
        rx -= copy_w + s(6);
        const int ref_w = s(64);
        draw_btn(Refresh, {rx - ref_w, top_y, rx, top_y + bar_h}, L"刷新");

        // Log body card
        RECT box{pad, top_y + bar_h + s(12), client.right - pad, client.bottom - s(16)};
        theme::draw_round_rect(dc, box, theme::surface_alt, theme::border_subtle, s(10));

        const int inner_top = box.top + s(10);
        const int inner_bottom = box.bottom - s(10);
        const int visible = std::max(1, static_cast<int>(inner_bottom - inner_top) / line_h_);
        const int max_scroll = std::max(0, static_cast<int>(lines_.size()) - visible);
        scroll_line_ = std::clamp(scroll_line_, 0, max_scroll);

        HRGN clip = CreateRectRgn(box.left + s(12), inner_top, box.right - s(16), inner_bottom);
        SelectClipRgn(dc, clip);
        for (int i = 0; i < visible && scroll_line_ + i < static_cast<int>(lines_.size()); ++i) {
            const auto& line = lines_[static_cast<size_t>(scroll_line_ + i)];
            COLORREF col = theme::text_secondary;
            if (line.find(L"[ERROR]") != std::wstring::npos) col = theme::status_err;
            else if (line.find(L"[WARN]") != std::wstring::npos) col = theme::status_warn;
            else if (line.find(L"[INFO]") != std::wstring::npos) col = theme::text_primary;
            else if (line.find(L"[DEBUG]") != std::wstring::npos) col = theme::text_muted;

            RECT lr{box.left + s(14), inner_top + i * line_h_, box.right - s(18), inner_top + (i + 1) * line_h_};
            theme::draw_text(dc, line.c_str(), lr, font_mono_, col,
                             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        SelectClipRgn(dc, nullptr);
        DeleteObject(clip);

        // Slim scrollbar indicator
        if (max_scroll > 0) {
            const int track_h = inner_bottom - inner_top;
            const int thumb_h = std::max(s(24), track_h * visible / static_cast<int>(lines_.size()));
            const int travel = track_h - thumb_h;
            const int ty = inner_top + travel * scroll_line_ / max_scroll;
            RECT thumb{box.right - s(8), ty, box.right - s(4), ty + thumb_h};
            theme::draw_round_rect(dc, thumb, theme::border_strong, theme::border_strong, s(4));
        }
    }
    EndPaint(window_, &ps);
}

LRESULT CALLBACK LogsView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<LogsView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<LogsView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT LogsView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        scroll_line_ -= (delta / WHEEL_DELTA) * 4;
        if (scroll_line_ < 0) scroll_line_ = 0;
        InvalidateRect(window_, nullptr, FALSE);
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
        if (wp == VK_ESCAPE && callbacks_.on_back) {
            callbacks_.on_back();
            return 0;
        }
        if (wp == VK_F5) { reload(); return 0; }
        if (wp == VK_PRIOR) { scroll_line_ = std::max(0, scroll_line_ - 15); InvalidateRect(window_, nullptr, FALSE); return 0; }
        if (wp == VK_NEXT) { scroll_line_ += 15; InvalidateRect(window_, nullptr, FALSE); return 0; }
        if (wp == VK_HOME) { scroll_line_ = 0; InvalidateRect(window_, nullptr, FALSE); return 0; }
        if (wp == VK_END) { scroll_line_ = static_cast<int>(lines_.size()); InvalidateRect(window_, nullptr, FALSE); return 0; }
        break;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
