#pragma once

#include <windows.h>
#include <vterm.h>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

class TerminalView {
public:
    struct Callbacks {
        std::function<void(const char*, size_t)> on_input;
        std::function<void(uint16_t, uint16_t)> on_resize;
        std::function<void(unsigned)> on_font_size;
        std::function<void(const std::wstring&)> on_title;
        std::function<void()> on_open_settings;
    };

    TerminalView(HWND parent, unsigned dpi, unsigned font_size, Callbacks callbacks);
    ~TerminalView();

    TerminalView(const TerminalView&) = delete;
    TerminalView& operator=(const TerminalView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void set_font_size(unsigned points);
    unsigned font_size() const { return font_size_; }
    uint16_t cols() const { return static_cast<uint16_t>(cols_); }
    uint16_t rows() const { return static_cast<uint16_t>(rows_); }

    void reset();
    void append(const char* bytes, size_t length);
    void set_placeholder(std::wstring text, int install_step = -1);
    void show_notice(std::wstring text);
    void clear_screen();
    void copy_selection();
    void paste_clipboard();
    void select_all();
    bool has_selection() const;

private:
    struct Pos {
        int line = 0; // absolute line: [0 .. history_.size() + rows_ - 1]
        int col = 0;
    };

    struct HistoryRow {
        std::vector<VTermScreenCell> cells;
        bool wrapped = false;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK menu_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);

    static int cb_damage(VTermRect area, void* ctx);
    static int cb_movecursor(VTermPos pos, VTermPos old_pos, int visible, void* ctx);
    static int cb_settermprop(VTermProp prop, VTermValue* val, void* ctx);
    static int cb_sb_pushline(int cols, const VTermScreenCell* cells, void* ctx);
    static int cb_sb_popline(int cols, VTermScreenCell* cells, void* ctx);
    static void cb_output(const char* bytes, size_t len, void* ctx);

    void rebuild_fonts();
    void update_grid_size();
    void reflow_terminal(int new_rows, int new_cols);
    void invalidate_cell(VTermPos pos);
    void paint();
    void paint_placeholder(HDC dc, const RECT& client);
    void paint_row(HDC dc, int view_row, int min_x, int max_x);
    void paint_scrollbar(HDC dc, const RECT& client);
    VTermScreenCell cell_at(int view_row, int col) const;
    bool cell_selected(int view_row, int col) const;
    void ordered_selection(Pos& start, Pos& end) const;
    Pos hit_test(int x, int y) const;
    void select_word_at(Pos pos);
    void select_line_at(int abs_line);
    void update_ime_position();
    void show_context_menu(POINT screen_pt);
    void close_context_menu();
    void execute_menu_item(int index);
    RECT scrollbar_thumb(const RECT& client) const;
    bool key_down(WPARAM vk, LPARAM lp);
    static VTermModifier modifiers();

    HWND window_{};
    HWND menu_window_{};
    int menu_hover_ = -1;
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    unsigned font_size_ = 11;

    HFONT font_regular_{};
    HFONT font_bold_{};
    HFONT font_italic_{};
    HFONT font_bold_italic_{};
    HFONT font_ui_{};
    HFONT font_status_{};
    int cell_w_ = 8;
    int cell_h_ = 16;
    int pad_x_ = 14;
    int pad_y_ = 10;
    int sb_w_ = 10;

    int cols_ = 80;
    int rows_ = 24;
    VTerm* terminal_{};
    VTermScreen* screen_{};
    std::deque<HistoryRow> history_;
    int scroll_ = 0;
    bool alt_screen_ = false;
    bool reflowing_ = false;
    bool received_data_ = false;
    std::wstring placeholder_;
    int install_step_ = -1;
    std::wstring notice_;
    std::string title_bytes_;
    std::string* paste_output_ = nullptr;

    VTermPos cursor_{};
    bool cursor_visible_ = true;
    bool cursor_blink_on_ = true;
    int cursor_shape_ = VTERM_PROP_CURSORSHAPE_BLOCK;
    unsigned short surrogate_ = 0;

    bool selecting_ = false;
    bool has_sel_ = false;
    Pos sel_anchor_{};
    Pos sel_end_{};
    DWORD last_dblclk_tick_ = 0;
    POINT last_dblclk_pt_{};

    bool dragging_sb_ = false;
    int sb_drag_offset_ = 0;
    bool sb_hover_ = false;
    bool show_hud_ = false;
    bool initialized_grid_ = false;
};
