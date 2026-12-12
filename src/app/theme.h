#pragma once

#include <windows.h>

namespace theme {

constexpr COLORREF chrome_bg     = RGB(17, 18, 23);
constexpr COLORREF canvas_bg     = RGB(12, 13, 17);
constexpr COLORREF drawer_bg     = RGB(20, 22, 29);
constexpr COLORREF surface_bg    = RGB(26, 29, 37);
constexpr COLORREF surface_alt   = RGB(18, 20, 26);
constexpr COLORREF hover_bg      = RGB(36, 40, 51);
constexpr COLORREF active_bg     = RGB(46, 51, 65);
constexpr COLORREF border_subtle = RGB(38, 42, 53);
constexpr COLORREF border_strong = RGB(58, 64, 80);

constexpr COLORREF accent        = RGB(108, 196, 242);
constexpr COLORREF accent_hover  = RGB(136, 210, 248);
constexpr COLORREF accent_press  = RGB(86, 172, 220);
constexpr COLORREF accent_ink    = RGB(12, 18, 24);

constexpr COLORREF text_primary  = RGB(232, 236, 243);
constexpr COLORREF text_secondary= RGB(152, 160, 176);
constexpr COLORREF text_muted    = RGB(102, 110, 126);

constexpr COLORREF status_ok     = RGB(66, 214, 140);
constexpr COLORREF status_warn   = RGB(245, 183, 89);
constexpr COLORREF status_err    = RGB(240, 100, 100);
constexpr COLORREF status_idle   = RGB(106, 114, 130);

constexpr COLORREF danger_bg     = RGB(64, 28, 32);
constexpr COLORREF danger_hover  = RGB(88, 36, 40);
constexpr COLORREF danger_border = RGB(138, 56, 62);
constexpr COLORREF danger_text   = RGB(255, 188, 188);
constexpr COLORREF close_hover   = RGB(196, 43, 28);
constexpr COLORREF close_press   = RGB(162, 34, 22);

constexpr COLORREF banner_warn_bg     = RGB(46, 36, 20);
constexpr COLORREF banner_warn_border = RGB(112, 84, 38);
constexpr COLORREF banner_info_bg     = RGB(20, 36, 48);
constexpr COLORREF banner_info_border = RGB(50, 92, 118);

enum class Icon {
    Settings,
    Cpu,
    Terminal,
    Logs,
    Play,
    Power,
    Restart,
    Folder,
    File,
    Refresh,
    Copy,
    Plus,
    Minus,
    Minimize,
    Maximize,
    Restore,
    Close,
    Alert,
    Disc,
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

void init_graphics();
void shutdown_graphics();

int scale(unsigned dpi, int value);
unsigned window_dpi(HWND window);
HFONT make_ui_font(unsigned dpi, int points, int weight = FW_NORMAL);
HFONT make_mono_font(unsigned dpi, int points, int weight = FW_NORMAL, bool italic = false, bool underline = false);
const wchar_t* preferred_mono_face();

void fill_rect(HDC dc, const RECT& rect, COLORREF color);
void draw_hline(HDC dc, int x0, int x1, int y, COLORREF color);
void draw_vline(HDC dc, int x, int y0, int y1, COLORREF color);
void draw_round_rect(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius, float border_w = 1.0f);
void draw_circle(HDC dc, float cx, float cy, float radius, COLORREF color);
void draw_text(HDC dc, const wchar_t* text, RECT rect, HFONT font, COLORREF color,
               UINT flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
void draw_toggle(HDC dc, const RECT& rect, bool checked, bool hovered, unsigned dpi);
void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi);

} // namespace theme
