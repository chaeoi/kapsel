#pragma once

#include <windows.h>

void fill_rect(HDC dc, const RECT& rect, COLORREF color);
void round_rect(HDC dc, const RECT& rect, COLORREF color, COLORREF border, int radius);
HFONT ui_font(unsigned dpi, int points, int weight, const wchar_t* face);
void draw_label(HDC dc, const wchar_t* text, RECT rect, HFONT type, COLORREF color, UINT align = DT_LEFT);
