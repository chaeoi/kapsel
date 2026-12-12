#pragma once

#include <windows.h>

namespace theme {

constexpr COLORREF chrome_bg     = RGB(17, 18, 22);
constexpr COLORREF canvas_bg     = RGB(13, 14, 18);
constexpr COLORREF surface_bg    = RGB(24, 26, 32);
constexpr COLORREF surface_alt   = RGB(20, 22, 28);
constexpr COLORREF hover_bg      = RGB(34, 37, 46);
constexpr COLORREF active_bg     = RGB(44, 48, 60);
constexpr COLORREF border_subtle = RGB(40, 43, 52);
constexpr COLORREF border_strong = RGB(58, 63, 76);

constexpr COLORREF accent        = RGB(124, 196, 232);
constexpr COLORREF accent_hover  = RGB(148, 211, 242);
constexpr COLORREF accent_press  = RGB(100, 172, 209);
constexpr COLORREF accent_ink    = RGB(14, 20, 25);

constexpr COLORREF text_primary  = RGB(230, 234, 240);
constexpr COLORREF text_secondary= RGB(148, 156, 170);
constexpr COLORREF text_muted    = RGB(104, 112, 126);

constexpr COLORREF status_ok     = RGB(74, 222, 128);
constexpr COLORREF status_warn   = RGB(245, 183, 89);
constexpr COLORREF status_err    = RGB(235, 92, 92);
constexpr COLORREF status_idle   = RGB(110, 118, 132);

constexpr COLORREF danger_bg     = RGB(78, 34, 34);
constexpr COLORREF danger_hover  = RGB(104, 42, 42);
constexpr COLORREF danger_border = RGB(148, 58, 58);
constexpr COLORREF danger_text   = RGB(255, 196, 196);
constexpr COLORREF close_hover   = RGB(196, 43, 28);
constexpr COLORREF close_press   = RGB(162, 34, 22);

constexpr COLORREF banner_warn_bg     = RGB(48, 38, 22);
constexpr COLORREF banner_warn_border = RGB(112, 84, 38);
constexpr COLORREF banner_info_bg     = RGB(22, 38, 48);
constexpr COLORREF banner_info_border = RGB(52, 92, 116);

enum class Icon {
    Home,
    Terminal,
    Screen,
    Settings,
    Logs,
    Play,
    Power,
    Folder,
    Refresh,
    Copy,
    Back,
    Plus,
    Minus,
    Minimize,
    Maximize,
    Restore,
    Close,
    Alert,
};

struct DoubleBuffer {
    HDC target = nullptr;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    RECT bounds{};

    DoubleBuffer(HDC target_dc, const RECT& rect);
    ~DoubleBuffer();
    DoubleBuffer(const DoubleBuffer&) = delete;
    DoubleBuffer& operator=(const DoubleBuffer&) = delete;
    operator HDC() const { return dc ? dc : target; }
};

int scale(unsigned dpi, int value);
unsigned window_dpi(HWND window);
HFONT make_ui_font(unsigned dpi, int points, int weight = FW_NORMAL);
HFONT make_mono_font(unsigned dpi, int points, int weight = FW_NORMAL, bool italic = false, bool underline = false);
const wchar_t* preferred_mono_face();

void fill_rect(HDC dc, const RECT& rect, COLORREF color);
void draw_hline(HDC dc, int x0, int x1, int y, COLORREF color);
void draw_vline(HDC dc, int x, int y0, int y1, COLORREF color);
void draw_round_rect(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius);
void draw_circle(HDC dc, int cx, int cy, int radius, COLORREF color);
void draw_text(HDC dc, const wchar_t* text, RECT rect, HFONT font, COLORREF color,
               UINT flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
void draw_toggle(HDC dc, const RECT& rect, bool checked, bool hovered, unsigned dpi);
void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi);

} // namespace theme
