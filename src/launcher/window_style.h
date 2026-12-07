#pragma once

#include <windows.h>

inline constexpr COLORREF glass_panel = RGB(17, 32, 37);
inline constexpr COLORREF glass_border = RGB(88, 113, 119);
inline constexpr COLORREF glass_text = RGB(228, 243, 241);

void fill_rect(HDC dc, const RECT& rect, COLORREF color);
void round_rect(HDC dc, const RECT& rect, COLORREF color, COLORREF border, int radius);
HFONT ui_font(unsigned dpi, int points, int weight, const wchar_t* face);
void draw_label(HDC dc, const wchar_t* text, RECT rect, HFONT type, COLORREF color, UINT align = DT_LEFT);
bool apply_acrylic(HWND window);
