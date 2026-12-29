#include "terminal_view.h"
#include "app/theme.h"

#include <imm.h>
#include <windowsx.h>
#include <algorithm>
#include <cstring>
#include <cwctype>

namespace {
constexpr size_t history_limit = 5000;
constexpr UINT_PTR blink_timer_id = 1;
constexpr UINT_PTR hud_timer_id = 2;
constexpr COLORREF term_bg = theme::canvas_bg;
constexpr COLORREF term_fg = theme::text_primary;
constexpr COLORREF sel_bg  = RGB(46, 76, 112);

// Modern refined 16-color ANSI palette (crisp contrast on #0D0E12)
constexpr COLORREF ansi_palette[16] = {
    RGB(32, 35, 44),    // 0  black
    RGB(232, 102, 113), // 1  red
    RGB(122, 208, 134), // 2  green
    RGB(235, 194, 117), // 3  yellow
    RGB(115, 179, 240), // 4  blue
    RGB(198, 134, 232), // 5  magenta
    RGB(102, 206, 212), // 6  cyan
    RGB(205, 212, 224), // 7  white
    RGB(96, 104, 120),  // 8  bright black
    RGB(244, 132, 142), // 9  bright red
    RGB(152, 228, 162), // 10 bright green
    RGB(246, 214, 144), // 11 bright yellow
    RGB(145, 201, 252), // 12 bright blue
    RGB(218, 162, 246), // 13 bright magenta
    RGB(134, 226, 232), // 14 bright cyan
    RGB(242, 245, 250), // 15 bright white
};

struct MenuEntry {
    const wchar_t* label;
    const wchar_t* shortcut;
    bool separator_after;
};

constexpr MenuEntry context_items[] = {
    {L"复制",     L"Ctrl+Shift+C", false},
    {L"粘贴",     L"Ctrl+Shift+V", true},
    {L"全选",     L"",             false},
    {L"清空屏幕", L"",             true},
    {L"放大字号", L"Ctrl+=",       false},
    {L"缩小字号", L"Ctrl+-",       false},
    {L"重置字号", L"Ctrl+0",       false},
};

void append_utf8(std::string& out, uint32_t cp)
{
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool cell_is_blank(const VTermScreenCell& c)
{
    if (c.chars[0] == UINT32_MAX) return false;
    if (c.chars[0] && c.chars[0] != ' ') return false;
    if (c.attrs.reverse || c.attrs.underline || c.attrs.strike) return false;
    return VTERM_COLOR_IS_DEFAULT_BG(&c.bg);
}

bool same_style(const VTermScreenCell& a, const VTermScreenCell& b)
{
    return a.attrs.bold == b.attrs.bold &&
           a.attrs.italic == b.attrs.italic &&
           a.attrs.underline == b.attrs.underline &&
           a.attrs.reverse == b.attrs.reverse &&
           a.attrs.strike == b.attrs.strike &&
           a.attrs.conceal == b.attrs.conceal &&
           vterm_color_is_equal(&a.fg, &b.fg) &&
           vterm_color_is_equal(&a.bg, &b.bg);
}

void emit_sgr(std::string& out, VTermScreen* screen, const VTermScreenCell& c)
{
    out += "\x1b[0";
    if (c.attrs.bold) out += ";1";
    if (c.attrs.italic) out += ";3";
    if (c.attrs.underline) out += ";4";
    if (c.attrs.reverse) out += ";7";
    if (c.attrs.conceal) out += ";8";
    if (c.attrs.strike) out += ";9";
    if (!VTERM_COLOR_IS_DEFAULT_FG(&c.fg)) {
        if (VTERM_COLOR_IS_INDEXED(&c.fg)) {
            out += ";38;5;" + std::to_string(c.fg.indexed.idx);
        } else {
            VTermColor rgb = c.fg;
            vterm_screen_convert_color_to_rgb(screen, &rgb);
            out += ";38;2;" + std::to_string(rgb.rgb.red) + ";" +
                   std::to_string(rgb.rgb.green) + ";" + std::to_string(rgb.rgb.blue);
        }
    }
    if (!VTERM_COLOR_IS_DEFAULT_BG(&c.bg)) {
        if (VTERM_COLOR_IS_INDEXED(&c.bg)) {
            out += ";48;5;" + std::to_string(c.bg.indexed.idx);
        } else {
            VTermColor rgb = c.bg;
            vterm_screen_convert_color_to_rgb(screen, &rgb);
            out += ";48;2;" + std::to_string(rgb.rgb.red) + ";" +
                   std::to_string(rgb.rgb.green) + ";" + std::to_string(rgb.rgb.blue);
        }
    }
    out.push_back('m');
}

void append_utf16(std::wstring& out, uint32_t cp)
{
    if (cp <= 0xFFFF) {
        out.push_back(static_cast<wchar_t>(cp));
    } else if (cp <= 0x10FFFF) {
        const auto off = cp - 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (off >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (off & 0x3FF)));
    }
}

bool is_word_char(uint32_t cp)
{
    if (cp > 127) return true;
    return std::iswalnum(static_cast<wint_t>(cp)) || cp == '_' || cp == '-' || cp == '.' || cp == '/' || cp == ':';
}

COLORREF to_colorref(VTermScreen* screen, VTermColor color, COLORREF fallback, bool is_fg, bool dim)
{
    if ((is_fg && VTERM_COLOR_IS_DEFAULT_FG(&color)) ||
        (!is_fg && VTERM_COLOR_IS_DEFAULT_BG(&color))) {
        if (!dim) return fallback;
        return RGB(GetRValue(fallback) * 2 / 3, GetGValue(fallback) * 2 / 3, GetBValue(fallback) * 2 / 3);
    }
    if (VTERM_COLOR_IS_INDEXED(&color) && color.indexed.idx < 16) {
        const COLORREF c = ansi_palette[color.indexed.idx];
        if (!dim) return c;
        return RGB(GetRValue(c) * 2 / 3, GetGValue(c) * 2 / 3, GetBValue(c) * 2 / 3);
    }
    vterm_screen_convert_color_to_rgb(screen, &color);
    if (!dim) return RGB(color.rgb.red, color.rgb.green, color.rgb.blue);
    return RGB(color.rgb.red * 2 / 3, color.rgb.green * 2 / 3, color.rgb.blue * 2 / 3);
}
}

TerminalView::TerminalView(HWND parent, unsigned dpi, unsigned font_size, Callbacks callbacks)
    : callbacks_(std::move(callbacks)), dpi_(dpi ? dpi : 96),
      font_size_(std::clamp(font_size, 8u, 24u))
{
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.style = CS_DBLCLKS;
        cls.lpfnWndProc = window_proc;
        cls.hInstance = inst;
        cls.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
        cls.lpszClassName = L"Kapsel.TerminalView";
        RegisterClassExW(&cls);

        WNDCLASSEXW mcls{};
        mcls.cbSize = sizeof(mcls);
        mcls.style = CS_DROPSHADOW;
        mcls.lpfnWndProc = menu_proc;
        mcls.hInstance = inst;
        mcls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        mcls.lpszClassName = L"Kapsel.DarkMenu";
        RegisterClassExW(&mcls);
        registered = true;
    }

    window_ = CreateWindowExW(0, L"Kapsel.TerminalView", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN,
        0, 0, 0, 0, parent, nullptr, inst, this);
    rebuild_fonts();
    reset();
}

TerminalView::~TerminalView()
{
    close_context_menu();
    if (window_) {
        KillTimer(window_, blink_timer_id);
        KillTimer(window_, hud_timer_id);
    }
    if (terminal_) vterm_free(terminal_);
    if (font_regular_) DeleteObject(font_regular_);
    if (font_bold_) DeleteObject(font_bold_);
    if (font_italic_) DeleteObject(font_italic_);
    if (font_bold_italic_) DeleteObject(font_bold_italic_);
    if (font_ui_) DeleteObject(font_ui_);
    if (font_status_) DeleteObject(font_status_);
}

void TerminalView::rebuild_fonts()
{
    if (font_regular_) DeleteObject(font_regular_);
    if (font_bold_) DeleteObject(font_bold_);
    if (font_italic_) DeleteObject(font_italic_);
    if (font_bold_italic_) DeleteObject(font_bold_italic_);
    if (font_ui_) DeleteObject(font_ui_);
    if (font_status_) DeleteObject(font_status_);

    const int pt = static_cast<int>(font_size_);
    font_regular_     = theme::make_mono_font(dpi_, pt, FW_NORMAL, false, false);
    font_bold_        = theme::make_mono_font(dpi_, pt, FW_BOLD, false, false);
    font_italic_      = theme::make_mono_font(dpi_, pt, FW_NORMAL, true, false);
    font_bold_italic_ = theme::make_mono_font(dpi_, pt, FW_BOLD, true, false);
    font_ui_          = theme::make_ui_font(dpi_, 9, FW_NORMAL);
    font_status_      = theme::make_ui_font(dpi_, 13, FW_SEMIBOLD);

    pad_x_ = theme::scale(dpi_, 14);
    pad_y_ = theme::scale(dpi_, 10);
    sb_w_  = theme::scale(dpi_, 10);

    HDC dc = GetDC(window_);
    if (dc) {
        HGDIOBJ prev = SelectObject(dc, font_regular_);
        SIZE sz{};
        TEXTMETRICW tm{};
        GetTextExtentPoint32W(dc, L"M", 1, &sz);
        GetTextMetricsW(dc, &tm);
        cell_w_ = std::max(1, static_cast<int>(sz.cx));
        cell_h_ = std::max(1, static_cast<int>(tm.tmHeight)) + theme::scale(dpi_, 3);
        SelectObject(dc, prev);
        ReleaseDC(window_, dc);
    }
}

void TerminalView::set_dpi(unsigned dpi)
{
    dpi_ = dpi ? dpi : 96;
    rebuild_fonts();
    update_grid_size();
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::set_font_size(unsigned points)
{
    const unsigned clamped = std::clamp(points, 8u, 24u);
    if (clamped == font_size_) return;
    font_size_ = clamped;
    rebuild_fonts();
    update_grid_size();
    if (received_data_) {
        show_hud_ = true;
        SetTimer(window_, hud_timer_id, 1200, nullptr);
    }
    if (callbacks_.on_font_size) callbacks_.on_font_size(font_size_);
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::set_placeholder(std::wstring text, int install_step)
{
    install_step_ = install_step;
    placeholder_ = std::move(text);
    if (!received_data_) InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::show_notice(std::wstring text)
{
    notice_ = std::move(text);
    SetTimer(window_, hud_timer_id, 3500, nullptr);
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::reset()
{
    title_bytes_.clear();
    notice_.clear();
    show_hud_ = false;
    if (terminal_) vterm_free(terminal_);
    terminal_ = vterm_new(rows_, cols_);
    if (!terminal_) {
        screen_ = nullptr;
        return;
    }
    vterm_set_utf8(terminal_, 1);
    vterm_output_set_callback(terminal_, cb_output, this);
    screen_ = vterm_obtain_screen(terminal_);

    VTermState* st = vterm_obtain_state(terminal_);
    VTermColor fg{}, bg{};
    vterm_color_rgb(&fg, GetRValue(term_fg), GetGValue(term_fg), GetBValue(term_fg));
    vterm_color_rgb(&bg, GetRValue(term_bg), GetGValue(term_bg), GetBValue(term_bg));
    vterm_state_set_default_colors(st, &fg, &bg);
    for (int i = 0; i < 16; ++i) {
        VTermColor c{};
        vterm_color_rgb(&c, GetRValue(ansi_palette[i]), GetGValue(ansi_palette[i]), GetBValue(ansi_palette[i]));
        vterm_state_set_palette_color(st, i, &c);
    }

    static const VTermScreenCallbacks cbs = [] {
        VTermScreenCallbacks r{};
        r.damage = cb_damage;
        r.movecursor = cb_movecursor;
        r.settermprop = cb_settermprop;
        r.sb_pushline = cb_sb_pushline;
        r.sb_popline = cb_sb_popline;
        return r;
    }();
    vterm_screen_set_callbacks(screen_, &cbs, this);
    vterm_screen_enable_altscreen(screen_, 1);
    vterm_screen_set_damage_merge(screen_, VTERM_DAMAGE_ROW);

    history_.clear();
    scroll_ = 0;
    alt_screen_ = false;
    received_data_ = false;
    cursor_ = {};
    cursor_visible_ = true;
    cursor_blink_on_ = true;
    cursor_shape_ = VTERM_PROP_CURSORSHAPE_BLOCK;
    surrogate_ = 0;
    selecting_ = false;
    has_sel_ = false;
    vterm_screen_reset(screen_, 1);
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::clear_screen()
{
    history_.clear();
    scroll_ = 0;
    has_sel_ = false;
    if (callbacks_.on_input) callbacks_.on_input("\x0c", 1); // Ctrl+L to redraw prompt
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::append(const char* bytes, size_t length)
{
    if (!terminal_ || !bytes || !length) return;
    if (!received_data_) {
        received_data_ = true;
        InvalidateRect(window_, nullptr, FALSE);
    }
    vterm_input_write(terminal_, bytes, length);
    vterm_screen_flush_damage(screen_);
}

void TerminalView::reflow_terminal(int new_rows, int new_cols)
{
    if (!terminal_ || !screen_) return;
    VTermState* st = vterm_obtain_state(terminal_);

    // 1. Collect existing history + active screen rows up to max(cursor_.row, last non-blank row)
    int last_screen_row = cursor_.row;
    for (int r = rows_ - 1; r > last_screen_row; --r) {
        bool non_blank = false;
        for (int c = 0; c < cols_; ++c) {
            VTermScreenCell cell{};
            vterm_screen_get_cell(screen_, {r, c}, &cell);
            if (!cell_is_blank(cell)) { non_blank = true; break; }
        }
        if (non_blank) { last_screen_row = r; break; }
    }
    last_screen_row = std::clamp(last_screen_row, 0, rows_ - 1);

    struct RawRow {
        std::vector<VTermScreenCell> cells;
        bool continuation = false;
    };
    std::vector<RawRow> raw;
    raw.reserve(history_.size() + static_cast<size_t>(last_screen_row + 1));

    for (size_t i = 0; i < history_.size(); ++i) {
        const bool cont = (i > 0) && history_[i - 1].wrapped;
        raw.push_back({history_[i].cells, cont});
    }
    const int hist_count = static_cast<int>(history_.size());
    for (int r = 0; r <= last_screen_row; ++r) {
        RawRow rr{};
        rr.cells.resize(static_cast<size_t>(cols_));
        for (int c = 0; c < cols_; ++c)
            vterm_screen_get_cell(screen_, {r, c}, &rr.cells[static_cast<size_t>(c)]);
        const auto* info = vterm_state_get_lineinfo(st, r);
        if (r == 0) {
            rr.continuation = (info && info->continuation) || (!history_.empty() && history_.back().wrapped);
        } else {
            rr.continuation = (info && info->continuation);
        }
        raw.push_back(std::move(rr));
    }

    const int abs_cur_row = hist_count + std::clamp(cursor_.row, 0, last_screen_row);
    const int abs_cur_col = std::clamp(cursor_.col, 0, cols_);

    // 2. Join soft-wrapped continuation rows into logical lines, tracking cursor position
    struct LogicalLine {
        std::vector<VTermScreenCell> cells;
    };
    std::vector<LogicalLine> logical;
    int cur_ll = 0;
    int cur_lc = 0;

    for (int i = 0; i < static_cast<int>(raw.size()); ++i) {
        if (i == 0 || !raw[static_cast<size_t>(i)].continuation) {
            logical.emplace_back();
        }
        auto& line = logical.back().cells;
        // A wide glyph wraps early. Drop only the unused cell, never a typed space.
        if (i > 0 && raw[i].continuation && !raw[i].cells.empty() && raw[i].cells.front().width == 2 &&
            !line.empty() && !line.back().chars[0])
            line.pop_back();
        const int base = static_cast<int>(line.size());
        if (i == abs_cur_row) {
            cur_ll = static_cast<int>(logical.size()) - 1;
            cur_lc = base + abs_cur_col;
        }
        const auto& src = raw[static_cast<size_t>(i)].cells;
        line.insert(line.end(), src.begin(), src.end());
    }

    // Trim trailing blank cells on each logical line (preserving up to cursor on cursor's line)
    for (int li = 0; li < static_cast<int>(logical.size()); ++li) {
        auto& cells = logical[static_cast<size_t>(li)].cells;
        const int min_len = (li == cur_ll) ? cur_lc : 0;
        while (static_cast<int>(cells.size()) > min_len && cell_is_blank(cells.back()))
            cells.pop_back();
    }

    // 3. Re-wrap every logical line into new_cols visual rows
    std::vector<HistoryRow> wrapped_rows;
    int new_cur_row = 0;
    int new_cur_col = 0;

    for (int li = 0; li < static_cast<int>(logical.size()); ++li) {
        const auto& cells = logical[static_cast<size_t>(li)].cells;
        HistoryRow cur_row{};
        int col = 0;
        bool cur_placed = false;

        for (int ci = 0; ci < static_cast<int>(cells.size()); ++ci) {
            const auto& cell = cells[static_cast<size_t>(ci)];
            if (cell.chars[0] == UINT32_MAX) continue;
            const int w = std::clamp(static_cast<int>(cell.width), 1, 2);
            if (col + w > new_cols && col > 0) {
                cur_row.wrapped = true;
                wrapped_rows.push_back(std::move(cur_row));
                cur_row = HistoryRow{};
                col = 0;
            }
            if (li == cur_ll && !cur_placed && ci >= cur_lc) {
                new_cur_row = static_cast<int>(wrapped_rows.size());
                new_cur_col = col;
                cur_placed = true;
            }
            cur_row.cells.push_back(cell);
            ++col;
            if (w == 2) {
                VTermScreenCell trail{};
                trail.chars[0] = UINT32_MAX;
                cur_row.cells.push_back(trail);
                ++col;
            }
        }
        if (li == cur_ll && !cur_placed) {
            if (col >= new_cols) {
                cur_row.wrapped = true;
                wrapped_rows.push_back(std::move(cur_row));
                cur_row = HistoryRow{};
                col = 0;
            }
            new_cur_row = static_cast<int>(wrapped_rows.size());
            new_cur_col = std::clamp(col, 0, new_cols - 1);
        }
        cur_row.wrapped = false;
        wrapped_rows.push_back(std::move(cur_row));
    }

    if (wrapped_rows.empty()) wrapped_rows.emplace_back();

    // 4. Split into scrollback history + visible screen rows
    const int total = static_cast<int>(wrapped_rows.size());
    int split = std::max(0, total - new_rows);
    if (new_cur_row < split) split = new_cur_row;
    const int vis_count = std::min(new_rows, total - split);

    history_.clear();
    const int hist_start = std::max(0, split - static_cast<int>(history_limit));
    for (int i = hist_start; i < split; ++i)
        history_.push_back(std::move(wrapped_rows[static_cast<size_t>(i)]));

    // 5. Resize libvterm and replay visible rows preserving colors, attributes & continuation flags
    reflowing_ = true;
    cols_ = new_cols;
    rows_ = new_rows;
    vterm_set_size(terminal_, rows_, cols_);

    std::string replay = "\x1b[0m\x1b[2J\x1b[H";
    VTermScreenCell prev_style{};
    vterm_color_rgb(&prev_style.fg, 0, 0, 0);
    prev_style.fg.type = VTERM_COLOR_DEFAULT_FG;
    prev_style.bg.type = VTERM_COLOR_DEFAULT_BG;
    bool style_active = false;

    for (int vr = 0; vr < vis_count; ++vr) {
        const auto& row = wrapped_rows[static_cast<size_t>(split + vr)];
        for (const auto& cell : row.cells) {
            if (cell.chars[0] == UINT32_MAX) continue;
            if (!style_active || !same_style(prev_style, cell)) {
                emit_sgr(replay, screen_, cell);
                prev_style = cell;
                style_active = true;
            }
            if (!cell.chars[0]) {
                replay.push_back(' ');
            } else {
                for (uint32_t cp : cell.chars) {
                    if (!cp || cp == UINT32_MAX) break;
                    if (cp < 0x20) replay.push_back(' ');
                    else append_utf8(replay, cp);
                }
            }
        }
        // Let libvterm wrap the next glyph itself, including wide characters.
        if (vr + 1 < vis_count && !row.wrapped) {
            if (style_active) { replay += "\x1b[0m"; style_active = false; }
            replay += "\r\n";
        }
    }

    const int cur_sr = std::clamp(new_cur_row - split, 0, new_rows - 1);
    const int cur_sc = std::clamp(new_cur_col, 0, new_cols - 1);
    replay += "\x1b[0m\x1b[" + std::to_string(cur_sr + 1) + ";" + std::to_string(cur_sc + 1) + "H";
    vterm_input_write(terminal_, replay.data(), replay.size());
    vterm_screen_flush_damage(screen_);
    cursor_ = {cur_sr, cur_sc};
    reflowing_ = false;
}

void TerminalView::update_grid_size()
{
    RECT rc{};
    GetClientRect(window_, &rc);
    const int avail_w = (rc.right - rc.left) - pad_x_ * 2 - sb_w_;
    const int avail_h = (rc.bottom - rc.top) - pad_y_ * 2;
    if (avail_w <= 0 || avail_h <= 0) return;

    const int new_cols = std::clamp(avail_w / cell_w_, 20, 320);
    const int new_rows = std::clamp(avail_h / cell_h_, 6, 120);
    if (new_cols == cols_ && new_rows == rows_) return;

    has_sel_ = false;
    if (terminal_ && screen_ && received_data_ && !alt_screen_) {
        reflow_terminal(new_rows, new_cols);
    } else {
        cols_ = new_cols;
        rows_ = new_rows;
        if (terminal_) {
            vterm_set_size(terminal_, rows_, cols_);
            vterm_screen_flush_damage(screen_);
        }
    }
    scroll_ = std::clamp(scroll_, 0, static_cast<int>(history_.size()));
    if (initialized_grid_ && received_data_) {
        show_hud_ = true;
        SetTimer(window_, hud_timer_id, 1200, nullptr);
    }
    initialized_grid_ = true;
    if (callbacks_.on_resize)
        callbacks_.on_resize(static_cast<uint16_t>(cols_), static_cast<uint16_t>(rows_));
    InvalidateRect(window_, nullptr, FALSE);
}

int TerminalView::cb_damage(VTermRect area, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    if (self.scroll_ != 0) {
        InvalidateRect(self.window_, nullptr, FALSE);
    } else {
        RECT r{
            self.pad_x_ + area.start_col * self.cell_w_,
            self.pad_y_ + area.start_row * self.cell_h_,
            self.pad_x_ + area.end_col * self.cell_w_,
            self.pad_y_ + area.end_row * self.cell_h_
        };
        InvalidateRect(self.window_, &r, FALSE);
    }
    return 1;
}

void TerminalView::invalidate_cell(VTermPos pos)
{
    cb_damage({pos.row, pos.row + 1, pos.col, pos.col + 1}, this);
}

int TerminalView::cb_movecursor(VTermPos pos, VTermPos old_pos, int visible, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    self.cursor_ = pos;
    self.cursor_visible_ = visible != 0;
    self.cursor_blink_on_ = true;
    self.invalidate_cell(old_pos);
    self.invalidate_cell(pos);
    return 1;
}

int TerminalView::cb_settermprop(VTermProp prop, VTermValue* val, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        self.cursor_visible_ = val->boolean != 0;
        self.invalidate_cell(self.cursor_);
        return 1;
    case VTERM_PROP_CURSORSHAPE:
        self.cursor_shape_ = val->number;
        self.invalidate_cell(self.cursor_);
        return 1;
    case VTERM_PROP_ALTSCREEN:
        self.alt_screen_ = val->boolean != 0;
        if (self.alt_screen_) self.scroll_ = 0;
        self.has_sel_ = false;
        InvalidateRect(self.window_, nullptr, FALSE);
        return 1;
    case VTERM_PROP_TITLE: {
        if (!self.callbacks_.on_title) return 1;
        const auto& fragment = val->string;
        auto& raw = self.title_bytes_;
        if (fragment.initial) raw.clear();
        constexpr size_t limit = 4096;
        if (fragment.str && fragment.len && raw.size() <= limit)
            raw.append(fragment.str, std::min<size_t>(fragment.len, limit + 1 - raw.size()));
        if (fragment.final && raw.size() <= limit) {
            // A fragment boundary can split a UTF-8 code point.
            std::wstring title(raw.size(), L'\0');
            if (!raw.empty())
                title.resize(MultiByteToWideChar(CP_UTF8, 0, raw.data(), static_cast<int>(raw.size()),
                                                 title.data(), static_cast<int>(title.size())));
            self.callbacks_.on_title(title);
        }
        return 1;
    }
    default:
        return 0;
    }
}

int TerminalView::cb_sb_pushline(int cols, const VTermScreenCell* cells, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    if (self.reflowing_) return 1;
    if (self.history_.size() >= history_limit) {
        self.history_.pop_front();
        if (self.has_sel_) {
            self.sel_anchor_.line = std::max(0, self.sel_anchor_.line - 1);
            self.sel_end_.line = std::max(0, self.sel_end_.line - 1);
        }
    }
    HistoryRow row{};
    row.cells.assign(cells, cells + cols);
    if (self.terminal_) {
        const auto* info = vterm_state_get_lineinfo(vterm_obtain_state(self.terminal_), 0);
        row.wrapped = info && info->continuation != 0;
    }
    self.history_.push_back(std::move(row));
    if (self.scroll_ > 0)
        self.scroll_ = std::min(self.scroll_ + 1, static_cast<int>(self.history_.size()));
    return 1;
}

int TerminalView::cb_sb_popline(int cols, VTermScreenCell* cells, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    if (self.reflowing_ || self.history_.empty()) return 0;
    const auto& line = self.history_.back().cells;
    // libvterm advances by cell.width, including in the padding of reflowed rows.
    VTermScreenCell blank{};
    blank.width = 1;
    vterm_state_get_default_colors(vterm_obtain_state(self.terminal_), &blank.fg, &blank.bg);
    for (int c = 0; c < cols; ++c) {
        cells[c] = c < static_cast<int>(line.size()) ? line[static_cast<size_t>(c)] : blank;
        if (cells[c].width < 1) cells[c].width = 1;
    }
    self.history_.pop_back();
    self.scroll_ = std::min(self.scroll_, static_cast<int>(self.history_.size()));
    return 1;
}

void TerminalView::cb_output(const char* bytes, size_t len, void* ctx)
{
    auto& self = *static_cast<TerminalView*>(ctx);
    if (self.paste_output_) self.paste_output_->append(bytes, len);
    else if (self.callbacks_.on_input) self.callbacks_.on_input(bytes, len);
}

VTermScreenCell TerminalView::cell_at(int view_row, int col) const
{
    VTermScreenCell cell{};
    const int source = view_row - scroll_;
    if (source < 0) {
        const int idx = static_cast<int>(history_.size()) + source;
        if (idx >= 0 && idx < static_cast<int>(history_.size())) {
            const auto& line = history_[static_cast<size_t>(idx)].cells;
            if (col >= 0 && col < static_cast<int>(line.size()))
                cell = line[static_cast<size_t>(col)];
        }
    } else if (screen_ && source < rows_ && col >= 0 && col < cols_) {
        vterm_screen_get_cell(screen_, {source, col}, &cell);
    }
    return cell;
}

bool TerminalView::has_selection() const
{
    return has_sel_ && (sel_anchor_.line != sel_end_.line || sel_anchor_.col != sel_end_.col);
}

void TerminalView::ordered_selection(Pos& start, Pos& end) const
{
    if (sel_anchor_.line < sel_end_.line ||
        (sel_anchor_.line == sel_end_.line && sel_anchor_.col <= sel_end_.col)) {
        start = sel_anchor_;
        end = sel_end_;
    } else {
        start = sel_end_;
        end = sel_anchor_;
    }
}

bool TerminalView::cell_selected(int view_row, int col) const
{
    if (!has_selection()) return false;
    Pos a{}, b{};
    ordered_selection(a, b);
    const int abs_line = static_cast<int>(history_.size()) + view_row - scroll_;
    if (abs_line < a.line || abs_line > b.line) return false;
    if (a.line == b.line) return col >= a.col && col < b.col;
    if (abs_line == a.line) return col >= a.col;
    if (abs_line == b.line) return col < b.col;
    return true;
}

TerminalView::Pos TerminalView::hit_test(int x, int y) const
{
    const int col = std::clamp((x - pad_x_) / cell_w_, 0, cols_);
    const int row = std::clamp((y - pad_y_) / cell_h_, 0, rows_ - 1);
    const int abs_line = static_cast<int>(history_.size()) + row - scroll_;
    return {std::max(0, abs_line), col};
}

void TerminalView::select_word_at(Pos pos)
{
    const int view_row = pos.line - static_cast<int>(history_.size()) + scroll_;
    if (view_row < 0 || view_row >= rows_) return;
    int col = std::clamp(pos.col, 0, cols_ - 1);
    const auto center = cell_at(view_row, col);
    if (!center.chars[0] || !is_word_char(center.chars[0])) {
        sel_anchor_ = {pos.line, col};
        sel_end_ = {pos.line, std::min(cols_, col + 1)};
        has_sel_ = true;
        InvalidateRect(window_, nullptr, FALSE);
        return;
    }
    int left = col;
    while (left > 0) {
        const auto c = cell_at(view_row, left - 1);
        if (!c.chars[0] || !is_word_char(c.chars[0])) break;
        --left;
    }
    int right = col + 1;
    while (right < cols_) {
        const auto c = cell_at(view_row, right);
        if (!c.chars[0] || !is_word_char(c.chars[0])) break;
        ++right;
    }
    sel_anchor_ = {pos.line, left};
    sel_end_ = {pos.line, right};
    has_sel_ = true;
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::select_line_at(int abs_line)
{
    sel_anchor_ = {abs_line, 0};
    sel_end_ = {abs_line, cols_};
    has_sel_ = true;
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::select_all()
{
    sel_anchor_ = {0, 0};
    sel_end_ = {static_cast<int>(history_.size()) + rows_ - 1, cols_};
    has_sel_ = true;
    InvalidateRect(window_, nullptr, FALSE);
}

void TerminalView::copy_selection()
{
    if (!has_selection()) return;
    Pos a{}, b{};
    ordered_selection(a, b);

    std::wstring text;
    const int hist_n = static_cast<int>(history_.size());
    for (int abs_line = a.line; abs_line <= b.line; ++abs_line) {
        const int c0 = (abs_line == a.line) ? a.col : 0;
        const int c1 = (abs_line == b.line) ? b.col : cols_;
        bool wrapped = false;
        if (abs_line < b.line) {
            if (abs_line < hist_n) {
                wrapped = history_[static_cast<size_t>(abs_line)].wrapped;
            } else if (terminal_ && abs_line - hist_n + 1 < rows_) {
                const auto* next = vterm_state_get_lineinfo(vterm_obtain_state(terminal_), abs_line - hist_n + 1);
                wrapped = next && next->continuation;
            }
        }
        const size_t line_start = text.size();
        for (int col = c0; col < c1; ++col) {
            VTermScreenCell cell{};
            if (abs_line < hist_n) {
                const auto& line = history_[static_cast<size_t>(abs_line)].cells;
                if (col < static_cast<int>(line.size())) cell = line[static_cast<size_t>(col)];
            } else if (screen_) {
                const int sr = abs_line - hist_n;
                if (sr >= 0 && sr < rows_ && col < cols_)
                    vterm_screen_get_cell(screen_, {sr, col}, &cell);
            }
            if (cell.chars[0] == UINT32_MAX) continue;
            if (!cell.chars[0]) {
                // A double-width character may wrap before the final empty column.
                if (wrapped && col == cols_ - 1) continue;
                text.push_back(L' ');
            } else {
                for (uint32_t cp : cell.chars) {
                    if (!cp || cp == UINT32_MAX) break;
                    append_utf16(text, cp);
                }
            }
        }
        if (wrapped) continue;
        while (text.size() > line_start && text.back() == L' ') text.pop_back();
        if (abs_line < b.line) text += L"\r\n";
    }
    if (text.empty() || !OpenClipboard(window_)) return;
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        if (void* ptr = GlobalLock(mem)) {
            std::memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(mem);
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, mem)) mem = nullptr;
        }
        if (mem) GlobalFree(mem);
    }
    CloseClipboard();
}

void TerminalView::paste_clipboard()
{
    if (!terminal_ || !OpenClipboard(window_)) return;
    constexpr size_t limit = 1024 * 1024;
    std::wstring text;
    if (HANDLE mem = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* data = static_cast<const wchar_t*>(GlobalLock(mem))) {
            const size_t count = std::min<size_t>(GlobalSize(mem) / sizeof(wchar_t), limit + 1);
            text.assign(data, std::find(data, data + count, L'\0'));
            GlobalUnlock(mem);
        }
    }
    CloseClipboard();
    if (text.empty()) return;
    if (text.size() > limit) {
        show_notice(L"粘贴内容过长，未发送。请分段粘贴");
        return;
    }
    // Queue the bracketed paste markers and payload as a single input operation.
    std::string bytes;
    bytes.reserve(text.size());
    paste_output_ = &bytes;
    vterm_keyboard_start_paste(terminal_);
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t cp = text[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < text.size() &&
            text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (text[++i] - 0xDC00);
        }
        if (cp == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        if (cp == L'\n') cp = L'\r';
        if (cp >= L' ' || cp == L'\r' || cp == L'\t')
            vterm_keyboard_unichar(terminal_, cp, VTERM_MOD_NONE);
    }
    vterm_keyboard_end_paste(terminal_);
    paste_output_ = nullptr;
    scroll_ = 0;
    if (callbacks_.on_input && !bytes.empty()) callbacks_.on_input(bytes.data(), bytes.size());
}

void TerminalView::paint_row(HDC dc, int view_row, int min_x, int max_x)
{
    if (!screen_) return;
    const int y = pad_y_ + view_row * cell_h_;
    const int first = std::max(0, (min_x - pad_x_) / cell_w_ - 1);
    const int last = std::min(cols_, (max_x - pad_x_ + cell_w_ - 1) / cell_w_ + 1);

    for (int col = first; col < last; ++col) {
        const auto cell = cell_at(view_row, col);
        if (cell.chars[0] == UINT32_MAX) continue; // trailing half of a wide glyph

        const bool selected = cell_selected(view_row, col);
        const int span = std::max(1, static_cast<int>(cell.width));
        const bool empty = !cell.chars[0];
        if (empty && !selected && !cell.attrs.reverse && VTERM_COLOR_IS_DEFAULT_BG(&cell.bg))
            continue;

        const bool rev = cell.attrs.reverse != 0;
        const bool bold = cell.attrs.bold != 0;
        const bool italic = cell.attrs.italic != 0;
        const bool conceal = cell.attrs.conceal != 0;

        VTermColor fg_raw = rev ? cell.bg : cell.fg;
        VTermColor bg_raw = rev ? cell.fg : cell.bg;
        if (bold && !rev && VTERM_COLOR_IS_INDEXED(&fg_raw) && fg_raw.indexed.idx < 8)
            fg_raw.indexed.idx = static_cast<uint8_t>(fg_raw.indexed.idx + 8);

        COLORREF bg = selected ? sel_bg : to_colorref(screen_, bg_raw, rev ? term_fg : term_bg, rev, false);
        COLORREF fg = to_colorref(screen_, fg_raw, rev ? term_bg : term_fg, !rev, false);

        const int x = pad_x_ + col * cell_w_;
        RECT bounds{x, y, x + span * cell_w_, y + cell_h_};

        if (empty || conceal) {
            theme::fill_rect(dc, bounds, bg);
        } else {
            wchar_t glyph[VTERM_MAX_CHARS_PER_CELL * 2];
            unsigned count = 0;
            for (uint32_t cp : cell.chars) {
                if (!cp || cp == UINT32_MAX) break;
                if (cp <= 0xFFFF) {
                    glyph[count++] = static_cast<wchar_t>(cp);
                } else if (cp <= 0x10FFFF) {
                    const auto off = cp - 0x10000;
                    glyph[count++] = static_cast<wchar_t>(0xD800 + (off >> 10));
                    glyph[count++] = static_cast<wchar_t>(0xDC00 + (off & 0x3FF));
                }
            }
            HFONT f = (bold && italic) ? font_bold_italic_ :
                      bold ? font_bold_ :
                      italic ? font_italic_ : font_regular_;
            SelectObject(dc, f);
            SetBkColor(dc, bg);
            SetTextColor(dc, fg);
            ExtTextOutW(dc, x, y + theme::scale(dpi_, 1), ETO_OPAQUE | ETO_CLIPPED,
                        &bounds, glyph, count, nullptr);
        }

        if (cell.attrs.underline) {
            RECT ul{bounds.left, bounds.bottom - theme::scale(dpi_, 2), bounds.right, bounds.bottom - theme::scale(dpi_, 1)};
            theme::fill_rect(dc, ul, fg);
        }
        if (cell.attrs.strike) {
            const int mid = (bounds.top + bounds.bottom) / 2;
            RECT st{bounds.left, mid, bounds.right, mid + std::max(1, theme::scale(dpi_, 1))};
            theme::fill_rect(dc, st, fg);
        }
    }

    if (scroll_ == 0 && cursor_visible_ && cursor_.row == view_row) {
        const bool focused = GetFocus() == window_;
        const int cx = pad_x_ + cursor_.col * cell_w_;
        const int cy = y;
        if (!focused) {
            HGDIOBJ old_p = SelectObject(dc, GetStockObject(DC_PEN));
            HGDIOBJ old_b = SelectObject(dc, GetStockObject(NULL_BRUSH));
            SetDCPenColor(dc, theme::accent);
            Rectangle(dc, cx, cy, cx + cell_w_, cy + cell_h_);
            SelectObject(dc, old_b);
            SelectObject(dc, old_p);
        } else if (cursor_blink_on_) {
            if (cursor_shape_ == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
                RECT bar{cx, cy + 1, cx + std::max(2, theme::scale(dpi_, 2)), cy + cell_h_ - 1};
                theme::fill_rect(dc, bar, theme::accent);
            } else if (cursor_shape_ == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
                RECT ul{cx, cy + cell_h_ - std::max(2, theme::scale(dpi_, 2)), cx + cell_w_, cy + cell_h_};
                theme::fill_rect(dc, ul, theme::accent);
            } else {
                // Solid block cursor with inverted character
                const auto cell = cell_at(view_row, cursor_.col);
                RECT block{cx, cy, cx + std::max(1, static_cast<int>(cell.width)) * cell_w_, cy + cell_h_};
                if (cell.chars[0] && cell.chars[0] != UINT32_MAX) {
                    wchar_t ch[2]{};
                    unsigned n = 0;
                    if (cell.chars[0] <= 0xFFFF) ch[n++] = static_cast<wchar_t>(cell.chars[0]);
                    SelectObject(dc, font_regular_);
                    SetBkColor(dc, theme::accent);
                    SetTextColor(dc, theme::accent_ink);
                    ExtTextOutW(dc, cx, cy + theme::scale(dpi_, 1), ETO_OPAQUE | ETO_CLIPPED,
                                &block, ch, n, nullptr);
                } else {
                    theme::fill_rect(dc, block, theme::accent);
                }
            }
        }
    }
}

RECT TerminalView::scrollbar_thumb(const RECT& client) const
{
    if (history_.empty() || alt_screen_) return {};
    const int track_top = theme::scale(dpi_, 6);
    const int track_bottom = (client.bottom - client.top) - theme::scale(dpi_, 6);
    const int track_h = track_bottom - track_top;
    if (track_h <= 20) return {};

    const int total = static_cast<int>(history_.size()) + rows_;
    const int thumb_h = std::clamp(track_h * rows_ / total, theme::scale(dpi_, 24), track_h);
    const int max_scroll = static_cast<int>(history_.size());
    const int travel = track_h - thumb_h;
    const int thumb_top = track_top + (max_scroll > 0 ? travel * (max_scroll - scroll_) / max_scroll : travel);
    const int w = theme::scale(dpi_, (sb_hover_ || dragging_sb_) ? 6 : 4);
    const int right = client.right - theme::scale(dpi_, 3);
    return {right - w, thumb_top, right, thumb_top + thumb_h};
}

void TerminalView::paint_scrollbar(HDC dc, const RECT& client)
{
    const RECT thumb = scrollbar_thumb(client);
    if (thumb.bottom <= thumb.top) return;
    const COLORREF col = dragging_sb_ ? theme::text_secondary :
                         sb_hover_    ? theme::border_strong : theme::border_subtle;
    theme::draw_round_rect(dc, thumb, col, col, thumb.right - thumb.left);
}

void TerminalView::paint_placeholder(HDC dc, const RECT& client)
{
    const auto s = [&](int v) { return theme::scale(dpi_, v); };
    const int cx = client.right / 2;
    const int cy = client.bottom / 2;
    const UINT centered = DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
    const bool installing = install_step_ >= 0;
    const int top = cy - s(installing ? 104 : 52);
    const RECT badge{cx - s(26), top, cx + s(26), top + s(52)};
    theme::draw_round_rect(dc, badge, theme::accent_bg, theme::accent_bg, s(16));
    theme::draw_icon(dc, installing ? theme::Icon::Download : theme::Icon::Terminal,
                     badge, theme::accent, dpi_, 26);
    theme::draw_text(dc, placeholder_.c_str(), {0, top + s(68), client.right, top + s(100)},
                     font_status_, theme::text_primary, centered);
    if (!installing) return;

    // These represent observed installer stages, not estimated percentages.
    const wchar_t* labels[] = {L"下载安装程序", L"准备系统盘", L"安装系统", L"完成配置"};
    const int stride = s(112);
    for (int i = 0; i < 4; ++i) {
        const int x = cx + (i - 2) * stride;
        const auto bar = i <= install_step_ ? theme::accent : theme::border_strong;
        theme::draw_round_rect(dc, {x + s(3), cy + s(22), x + stride - s(3), cy + s(26)}, bar, bar, s(2));
        const auto color = i == install_step_ ? theme::accent : i < install_step_ ? theme::text_secondary : theme::text_muted;
        theme::draw_text(dc, labels[i], {x, cy + s(34), x + stride, cy + s(58)}, font_ui_, color, centered);
    }
    theme::draw_text(dc, L"可在「设置 → 运行日志」中查看 install.log。关闭窗口将中断安装。",
                     {0, cy + s(86), client.right, cy + s(110)}, font_ui_, theme::text_muted, centered);
}

void TerminalView::paint()
{
    PAINTSTRUCT ps{};
    HDC raw_dc = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
    {
        theme::DoubleBuffer buf(raw_dc, ps.rcPaint);
        HDC dc = buf;
        theme::fill_rect(dc, ps.rcPaint, term_bg);

        if (!received_data_ && !placeholder_.empty()) {
            paint_placeholder(dc, client);
        } else {
            HGDIOBJ prev_font = SelectObject(dc, font_regular_);
            const int first = std::max(0L, (ps.rcPaint.top - pad_y_) / cell_h_);
            const int last = std::min(static_cast<long>(rows_),
                                      (ps.rcPaint.bottom - pad_y_ + cell_h_ - 1) / cell_h_);
            for (int r = first; r < last; ++r)
                paint_row(dc, r, ps.rcPaint.left, ps.rcPaint.right);
            SelectObject(dc, prev_font);
            paint_scrollbar(dc, client);
        }
        if (!notice_.empty()) {
            const int pad = theme::scale(dpi_, 14);
            const int width = std::min<int>(client.right - 2 * pad, theme::scale(dpi_, 348));
            RECT rc{client.right - width - pad, client.bottom - pad - theme::scale(dpi_, 36),
                    client.right - pad, client.bottom - pad};
            theme::draw_round_rect(dc, rc, theme::banner_warn_bg, theme::banner_warn_border, pad / 2);
            theme::draw_text(dc, notice_.c_str(), rc, font_ui_, theme::status_warn,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        } else if (show_hud_) {
            const auto s = [&](int v) { return theme::scale(dpi_, v); };
            const std::wstring hud = std::to_wstring(cols_) + L" × " +
                std::to_wstring(rows_) + L"  ·  " + std::to_wstring(font_size_) + L" pt";
            const int hw = s(126);
            const int hh = s(26);
            const int pad = s(14);
            RECT hrc{client.right - pad - hw, client.bottom - pad - hh,
                     client.right - pad, client.bottom - pad};
            theme::draw_round_rect(dc, hrc, theme::surface_bg, theme::border_strong, hh / 2);
            theme::draw_text(dc, hud.c_str(), hrc, font_ui_, theme::text_secondary,
                             DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
    }
    EndPaint(window_, &ps);
}

void TerminalView::update_ime_position()
{
    HIMC imc = ImmGetContext(window_);
    if (!imc) return;
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = pad_x_ + cursor_.col * cell_w_;
    cf.ptCurrentPos.y = pad_y_ + cursor_.row * cell_h_;
    ImmSetCompositionWindow(imc, &cf);
    LOGFONTW lf{};
    if (GetObjectW(font_regular_, sizeof(lf), &lf))
        ImmSetCompositionFontW(imc, &lf);
    ImmReleaseContext(window_, imc);
}

VTermModifier TerminalView::modifiers()
{
    return static_cast<VTermModifier>(
        ((GetKeyState(VK_SHIFT) & 0x8000) ? VTERM_MOD_SHIFT : 0) |
        ((GetKeyState(VK_CONTROL) & 0x8000) ? VTERM_MOD_CTRL : 0) |
        ((GetKeyState(VK_MENU) & 0x8000) ? VTERM_MOD_ALT : 0));
}

bool TerminalView::key_down(WPARAM vk, LPARAM)
{
    if (!terminal_) return false;
    const auto mod = modifiers();
    const bool ctrl = (mod & VTERM_MOD_CTRL) != 0;
    const bool shift = (mod & VTERM_MOD_SHIFT) != 0;
    const bool alt = (mod & VTERM_MOD_ALT) != 0;

    if (ctrl && shift && !alt) {
        if (vk == 'C') { copy_selection(); return true; }
        if (vk == 'V') { paste_clipboard(); return true; }
    }
    if (ctrl && !alt && !shift && vk == VK_INSERT) { copy_selection(); return true; }
    if (shift && !ctrl && !alt && vk == VK_INSERT) { paste_clipboard(); return true; }
    if (ctrl && !alt) {
        if (vk == VK_OEM_COMMA) {
            if (callbacks_.on_open_settings) callbacks_.on_open_settings();
            return true;
        }
        if (vk == VK_OEM_PLUS || vk == VK_ADD) { set_font_size(font_size_ + 1); return true; }
        if (vk == VK_OEM_MINUS || vk == VK_SUBTRACT) { set_font_size(font_size_ - 1); return true; }
        if (vk == '0' || vk == VK_NUMPAD0) { set_font_size(11); return true; }
    }
    if (shift && !ctrl && !alt && !alt_screen_) {
        if (vk == VK_PRIOR) {
            scroll_ = std::min(scroll_ + std::max(1, rows_ / 2), static_cast<int>(history_.size()));
            InvalidateRect(window_, nullptr, FALSE);
            return true;
        }
        if (vk == VK_NEXT) {
            scroll_ = std::max(0, scroll_ - std::max(1, rows_ / 2));
            InvalidateRect(window_, nullptr, FALSE);
            return true;
        }
    }

    VTermKey translated = VTERM_KEY_NONE;
    switch (vk) {
    case VK_UP:     translated = VTERM_KEY_UP; break;
    case VK_DOWN:   translated = VTERM_KEY_DOWN; break;
    case VK_LEFT:   translated = VTERM_KEY_LEFT; break;
    case VK_RIGHT:  translated = VTERM_KEY_RIGHT; break;
    case VK_HOME:   translated = VTERM_KEY_HOME; break;
    case VK_END:    translated = VTERM_KEY_END; break;
    case VK_PRIOR:  translated = VTERM_KEY_PAGEUP; break;
    case VK_NEXT:   translated = VTERM_KEY_PAGEDOWN; break;
    case VK_INSERT: translated = VTERM_KEY_INS; break;
    case VK_DELETE: translated = VTERM_KEY_DEL; break;
    case VK_BACK:   translated = VTERM_KEY_BACKSPACE; break;
    case VK_TAB:    translated = VTERM_KEY_TAB; break;
    case VK_ESCAPE: translated = VTERM_KEY_ESCAPE; break;
    case VK_RETURN: translated = VTERM_KEY_ENTER; break;
    default:
        if (vk >= VK_F1 && vk <= VK_F12)
            translated = static_cast<VTermKey>(VTERM_KEY_FUNCTION(static_cast<int>(vk - VK_F1 + 1)));
        break;
    }
    if (translated != VTERM_KEY_NONE) {
        scroll_ = 0;
        has_sel_ = false;
        vterm_keyboard_key(terminal_, translated, mod);
        return true;
    }
    return false;
}

void TerminalView::close_context_menu()
{
    HWND m = menu_window_;
    menu_window_ = nullptr;
    menu_hover_ = -1;
    if (m && IsWindow(m)) {
        DestroyWindow(m);
    }
}

void TerminalView::execute_menu_item(int index)
{
    close_context_menu();
    switch (index) {
    case 0: copy_selection(); break;
    case 1: paste_clipboard(); break;
    case 2: select_all(); break;
    case 3: clear_screen(); break;
    case 4: set_font_size(font_size_ + 1); break;
    case 5: set_font_size(font_size_ - 1); break;
    case 6: set_font_size(11); break;
    default: break;
    }
    SetFocus(window_);
}

void TerminalView::show_context_menu(POINT pt)
{
    close_context_menu();
    const int item_h = theme::scale(dpi_, 30);
    const int sep_h = theme::scale(dpi_, 9);
    const int pad = theme::scale(dpi_, 6);
    const int w = theme::scale(dpi_, 196);
    int h = pad * 2;
    for (const auto& item : context_items)
        h += item_h + (item.separator_after ? sep_h : 0);

    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (pt.x + w > mi.rcWork.right) pt.x = std::max(mi.rcWork.left, mi.rcWork.right - w);
        if (pt.y + h > mi.rcWork.bottom) pt.y = std::max(mi.rcWork.top, mi.rcWork.bottom - h);
    }

    menu_hover_ = -1;
    menu_window_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"Kapsel.DarkMenu", L"",
        WS_POPUP | WS_VISIBLE, pt.x, pt.y, w, h, window_, nullptr, GetModuleHandleW(nullptr), this);
    if (menu_window_) {
        const int r = theme::scale(dpi_, 9);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, r * 2, r * 2);
        if (rgn) SetWindowRgn(menu_window_, rgn, TRUE);
        SetFocus(menu_window_);
    }
}

LRESULT CALLBACK TerminalView::menu_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        return TRUE;
    }
    auto* self = reinterpret_cast<TerminalView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wp, lp);

    const auto item_rect = [&](int idx) -> RECT {
        RECT rc{};
        GetClientRect(window, &rc);
        const int pad = theme::scale(self->dpi_, 6);
        const int item_h = theme::scale(self->dpi_, 30);
        const int sep_h = theme::scale(self->dpi_, 9);
        int y = pad;
        for (int i = 0; i < idx; ++i)
            y += item_h + (context_items[i].separator_after ? sep_h : 0);
        return {pad, y, rc.right - pad, y + item_h};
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
            theme::draw_round_rect(dc, rc, theme::surface_bg, theme::border_strong, theme::scale(self->dpi_, 8));
            constexpr int count = static_cast<int>(sizeof(context_items) / sizeof(context_items[0]));
            const int sep_h = theme::scale(self->dpi_, 9);
            const int pad_x = theme::scale(self->dpi_, 10);
            for (int i = 0; i < count; ++i) {
                const RECT r = item_rect(i);
                const bool disabled = (i == 0 && !self->has_selection());
                if (!disabled && self->menu_hover_ == i) {
                    theme::draw_round_rect(dc, r, theme::hover_bg, theme::hover_bg, theme::scale(self->dpi_, 6));
                }
                RECT text_rc{r.left + pad_x, r.top, r.right - pad_x, r.bottom};
                theme::draw_text(dc, context_items[i].label, text_rc, self->font_ui_,
                                 disabled ? theme::text_muted : theme::text_primary);
                if (context_items[i].shortcut[0]) {
                    theme::draw_text(dc, context_items[i].shortcut, text_rc, self->font_ui_,
                                     theme::text_muted,
                                     DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                }
                if (context_items[i].separator_after) {
                    theme::draw_hline(dc, r.left + pad_x, r.right - pad_x, r.bottom + sep_h / 2,
                                      theme::border_subtle);
                }
            }
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int hit = -1;
        constexpr int count = static_cast<int>(sizeof(context_items) / sizeof(context_items[0]));
        for (int i = 0; i < count; ++i) {
            const RECT r = item_rect(i);
            if (PtInRect(&r, pt)) { hit = i; break; }
        }
        if (hit != self->menu_hover_) {
            self->menu_hover_ = hit;
            InvalidateRect(window, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window, 0};
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->menu_hover_ = -1;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        constexpr int count = static_cast<int>(sizeof(context_items) / sizeof(context_items[0]));
        for (int i = 0; i < count; ++i) {
            const RECT r = item_rect(i);
            if (PtInRect(&r, pt)) {
                if (i == 0 && !self->has_selection()) break;
                self->execute_menu_item(i);
                return 0;
            }
        }
        self->close_context_menu();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            self->close_context_menu();
            SetFocus(self->window_);
        }
        return 0;
    case WM_KILLFOCUS:
    case WM_ACTIVATE:
        if ((message == WM_KILLFOCUS || LOWORD(wp) == WA_INACTIVE) && self->menu_window_ == window) {
            self->menu_window_ = nullptr;
            self->menu_hover_ = -1;
            DestroyWindow(window);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

LRESULT CALLBACK TerminalView::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* self = static_cast<TerminalView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<TerminalView*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return self ? self->handle(message, wp, lp) : DefWindowProcW(window, message, wp, lp);
}

LRESULT TerminalView::handle(UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_SIZE:
        update_grid_size();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint();
        return 0;
    case WM_SETFOCUS:
        cursor_blink_on_ = true;
        SetTimer(window_, blink_timer_id, 560, nullptr);
        invalidate_cell(cursor_);
        return 0;
    case WM_KILLFOCUS:
        KillTimer(window_, blink_timer_id);
        cursor_blink_on_ = true;
        invalidate_cell(cursor_);
        return 0;
    case WM_TIMER:
        if (wp == blink_timer_id) {
            cursor_blink_on_ = !cursor_blink_on_;
            invalidate_cell(cursor_);
            return 0;
        }
        if (wp == hud_timer_id) {
            KillTimer(window_, hud_timer_id);
            show_hud_ = false;
            notice_.clear();
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_IME_STARTCOMPOSITION:
        update_ime_position();
        break;
    case WM_LBUTTONDOWN: {
        SetFocus(window_);
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        RECT rc{};
        GetClientRect(window_, &rc);
        const RECT thumb = scrollbar_thumb(rc);
        if (thumb.bottom > thumb.top && x >= rc.right - sb_w_ - theme::scale(dpi_, 4)) {
            dragging_sb_ = true;
            sb_drag_offset_ = PtInRect(&thumb, {x, y}) ? (y - thumb.top) : (thumb.bottom - thumb.top) / 2;
            SetCapture(window_);
            return 0;
        }
        const DWORD now = GetTickCount();
        if (last_dblclk_tick_ && (now - last_dblclk_tick_) <= GetDoubleClickTime() &&
            std::abs(x - last_dblclk_pt_.x) <= theme::scale(dpi_, 6) &&
            std::abs(y - last_dblclk_pt_.y) <= theme::scale(dpi_, 6)) {
            last_dblclk_tick_ = 0;
            select_line_at(hit_test(x, y).line);
            return 0;
        }
        sel_anchor_ = hit_test(x, y);
        sel_end_ = sel_anchor_;
        selecting_ = true;
        has_sel_ = false;
        SetCapture(window_);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        SetFocus(window_);
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        last_dblclk_tick_ = GetTickCount();
        last_dblclk_pt_ = {x, y};
        select_word_at(hit_test(x, y));
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lp);
        const int y = GET_Y_LPARAM(lp);
        RECT rc{};
        GetClientRect(window_, &rc);
        if (dragging_sb_ && !history_.empty()) {
            const int track_top = theme::scale(dpi_, 6);
            const int track_bottom = (rc.bottom - rc.top) - theme::scale(dpi_, 6);
            const RECT thumb = scrollbar_thumb(rc);
            const int travel = std::max<int>(1, (track_bottom - track_top) - static_cast<int>(thumb.bottom - thumb.top));
            const int target_top = std::clamp(y - sb_drag_offset_ - track_top, 0, travel);
            const int max_s = static_cast<int>(history_.size());
            scroll_ = max_s - MulDiv(target_top, max_s, travel);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        if (selecting_) {
            const Pos next = hit_test(x, y);
            if (next.line != sel_end_.line || next.col != sel_end_.col) {
                sel_end_ = next;
                has_sel_ = true;
                InvalidateRect(window_, nullptr, FALSE);
            }
            return 0;
        }
        const bool over_sb = !history_.empty() && !alt_screen_ &&
                             x >= rc.right - sb_w_ - theme::scale(dpi_, 4);
        if (over_sb != sb_hover_) {
            sb_hover_ = over_sb;
            InvalidateRect(window_, nullptr, FALSE);
        }
        if (over_sb) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (sb_hover_) {
            sb_hover_ = false;
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_sb_ || selecting_) {
            dragging_sb_ = false;
            selecting_ = false;
            ReleaseCapture();
            InvalidateRect(window_, nullptr, FALSE);
        }
        return 0;
    case WM_RBUTTONUP: {
        SetFocus(window_);
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(window_, &pt);
        show_context_menu(pt);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (GetKeyState(VK_CONTROL) & 0x8000) {
            set_font_size(delta > 0 ? font_size_ + 1 : font_size_ - 1);
            return 0;
        }
        if (!alt_screen_) {
            const int lines = (delta / WHEEL_DELTA) * 3;
            scroll_ = std::clamp(scroll_ + lines, 0, static_cast<int>(history_.size()));
            InvalidateRect(window_, nullptr, FALSE);
        } else if (terminal_) {
            vterm_keyboard_key(terminal_, delta > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
        }
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (wp == VK_F4 && (lp & (1L << 29))) {
            PostMessageW(GetParent(window_), WM_CLOSE, 0, 0);
            return 0;
        }
        [[fallthrough]];
    case WM_KEYDOWN:
        if (key_down(wp, lp)) return 0;
        break;
    case WM_CHAR:
    case WM_SYSCHAR:
        if (terminal_) {
            const unsigned code = static_cast<unsigned>(wp);
            const auto mod = modifiers();
            const bool ctrl = (mod & VTERM_MOD_CTRL) != 0;
            const bool shift = (mod & VTERM_MOD_SHIFT) != 0;
            const bool alt = (mod & VTERM_MOD_ALT) != 0;
            if (ctrl && shift && (code == 3 || code == 22)) return 0; // Ctrl+Shift+C/V
            if (code == L'\b' || code == L'\r' || code == L'\t' || code == 27) return 0; // handled in WM_KEYDOWN
            if (code >= 0xD800 && code <= 0xDBFF) {
                surrogate_ = static_cast<unsigned short>(code);
                return 0;
            }
            uint32_t cp = code;
            if (code >= 0xDC00 && code <= 0xDFFF && surrogate_)
                cp = 0x10000 + ((surrogate_ - 0xD800) << 10) + (code - 0xDC00);
            surrogate_ = 0;

            scroll_ = 0;
            has_sel_ = false;
            if (ctrl && !alt && cp < 32) {
                const char raw = static_cast<char>(cp);
                if (callbacks_.on_input) callbacks_.on_input(&raw, 1);
            } else {
                vterm_keyboard_unichar(terminal_, cp, alt ? VTERM_MOD_ALT : VTERM_MOD_NONE);
            }
            return 0;
        }
        break;
    }
    return DefWindowProcW(window_, message, wp, lp);
}
