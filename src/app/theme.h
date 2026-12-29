#pragma once

#include <windows.h>

namespace theme {

constexpr COLORREF chrome_bg     = RGB(17, 21, 29);
constexpr COLORREF canvas_bg     = RGB(12, 15, 21);
constexpr COLORREF drawer_bg     = RGB(24, 29, 39);
constexpr COLORREF surface_bg    = RGB(34, 41, 54);
constexpr COLORREF surface_alt   = RGB(18, 23, 32);
constexpr COLORREF hover_bg      = RGB(43, 53, 69);
constexpr COLORREF active_bg     = RGB(51, 63, 82);
constexpr COLORREF border_subtle = RGB(43, 52, 67);
constexpr COLORREF border_strong = RGB(63, 76, 94);

constexpr COLORREF accent_bg     = RGB(28, 53, 74);
constexpr COLORREF accent        = RGB(114, 202, 255);
constexpr COLORREF accent_hover  = RGB(136, 210, 248);
constexpr COLORREF accent_press  = RGB(86, 172, 220);
constexpr COLORREF accent_ink    = RGB(12, 18, 24);

constexpr COLORREF text_primary  = RGB(232, 236, 243);
constexpr COLORREF text_secondary= RGB(173, 186, 205);
constexpr COLORREF text_muted    = RGB(137, 152, 175);

constexpr COLORREF status_ok     = RGB(66, 214, 140);
constexpr COLORREF status_warn   = RGB(245, 183, 89);
constexpr COLORREF status_err    = RGB(255, 131, 133);
constexpr COLORREF status_idle   = RGB(106, 114, 130);

constexpr COLORREF danger_bg     = RGB(57, 32, 41);
constexpr COLORREF danger_hover  = RGB(88, 36, 40);
constexpr COLORREF danger_border = RGB(122, 57, 70);
constexpr COLORREF danger_text   = RGB(255, 166, 170);
constexpr COLORREF close_hover   = RGB(196, 43, 28);
constexpr COLORREF close_press   = RGB(162, 34, 22);

constexpr COLORREF banner_warn_bg     = RGB(46, 36, 20);
constexpr COLORREF banner_warn_border = RGB(112, 84, 38);

// Code points in the embedded Lucide subset.
enum class Icon : wchar_t {
    Minimize, Maximize, Restore,
    Settings = 0xE157,
    General = 0xE299,
    Cpu = 0xE0AD,
    Memory = 0xE449,
    Disk = 0xE0F0,
    Acceleration = 0xE1B3,
    Type = 0xE197,
    Debug = 0xE20B,
    Terminal = 0xE209,
    Logs = 0xE0D0,
    Folder = 0xE246,
    Refresh = 0xE14C,
    Copy = 0xE0A2,
    Plus = 0xE140,
    Minus = 0xE11F,
    Close = 0xE1B1,
    Alert = 0xE192,
    Info = 0xE0FE,
    Download = 0xE0B6,
    Trash = 0xE18D,
    Check = 0xE070,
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
unsigned dialog_dpi(HMONITOR monitor, unsigned requested, int width, int height);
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
void draw_focus(HDC dc, RECT rect, unsigned dpi);
void draw_toggle(HDC dc, const RECT& rect, bool checked, bool hovered, unsigned dpi);
void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi, int size = 18);
void draw_setting_label(HDC dc, unsigned dpi, const RECT& row, Icon icon,
                        const wchar_t* label, HFONT label_font, const wchar_t* detail, HFONT detail_font);

enum class ButtonState { Normal, Hover, Pressed, Disabled };
struct Stepper { RECT minus, plus; };
Stepper draw_stepper(HDC dc, unsigned dpi, int right, int center, const wchar_t* value,
                     HFONT font, ButtonState minus, ButtonState plus);

} // namespace theme
