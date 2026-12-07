#include "window_style.h"

#include <dwmapi.h>

void fill_rect(HDC dc, const RECT& rect, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void round_rect(HDC dc, const RECT& rect, COLORREF color, COLORREF border, int radius)
{
    const auto old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto old_pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, border);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
}

HFONT ui_font(unsigned dpi, int points, int weight, const wchar_t* face)
{
    return CreateFontW(-MulDiv(points, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

void draw_label(HDC dc, const wchar_t* text, RECT rect, HFONT type, COLORREF color, UINT align)
{
    const auto old_font = SelectObject(dc, type);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rect, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old_font);
}

bool apply_acrylic(HWND window)
{
    constexpr DWORD immersive_dark_mode = 20;
    constexpr DWORD corner_preference = 33;
    constexpr DWORD system_backdrop = 38;
    const BOOL dark = TRUE;
    const int rounded = 2;
    const int acrylic = 3;
    DwmSetWindowAttribute(window, immersive_dark_mode, &dark, sizeof(dark));
    DwmSetWindowAttribute(window, corner_preference, &rounded, sizeof(rounded));
    if (FAILED(DwmSetWindowAttribute(window, system_backdrop, &acrylic, sizeof(acrylic)))) return false;
    const MARGINS full_client{-1, -1, -1, -1};
    return SUCCEEDED(DwmExtendFrameIntoClientArea(window, &full_client));
}
