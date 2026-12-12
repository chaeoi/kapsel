#include "theme.h"

#include <algorithm>
#include <cmath>

namespace theme {

namespace {
int CALLBACK font_enum_cb(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found)
{
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

bool font_installed(const wchar_t* face)
{
    HDC dc = GetDC(nullptr);
    if (!dc) return false;
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
    bool found = false;
    EnumFontFamiliesExW(dc, &lf, font_enum_cb, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}
}

DoubleBuffer::DoubleBuffer(HDC target_dc, const RECT& rect)
    : target(target_dc), bounds(rect)
{
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return;
    dc = CreateCompatibleDC(target_dc);
    if (!dc) return;
    bitmap = CreateCompatibleBitmap(target_dc, width, height);
    if (!bitmap) {
        DeleteDC(dc);
        dc = nullptr;
        return;
    }
    previous = SelectObject(dc, bitmap);
    SetViewportOrgEx(dc, -rect.left, -rect.top, nullptr);
}

DoubleBuffer::~DoubleBuffer()
{
    if (!dc) return;
    SetViewportOrgEx(dc, 0, 0, nullptr);
    BitBlt(target, bounds.left, bounds.top,
           bounds.right - bounds.left, bounds.bottom - bounds.top,
           dc, 0, 0, SRCCOPY);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

int scale(unsigned dpi, int value)
{
    return MulDiv(value, static_cast<int>(dpi ? dpi : 96), 96);
}

unsigned window_dpi(HWND window)
{
    using GetDpiFn = UINT (WINAPI*)(HWND);
    static const auto get_dpi = reinterpret_cast<GetDpiFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    const UINT dpi = (window && get_dpi) ? get_dpi(window) : 0;
    return dpi ? dpi : 96;
}

const wchar_t* preferred_mono_face()
{
    static const wchar_t* face = []() -> const wchar_t* {
        if (font_installed(L"Cascadia Mono")) return L"Cascadia Mono";
        if (font_installed(L"Consolas")) return L"Consolas";
        return L"Lucida Console";
    }();
    return face;
}

HFONT make_ui_font(unsigned dpi, int points, int weight)
{
    return CreateFontW(-MulDiv(points, static_cast<int>(dpi ? dpi : 96), 72), 0, 0, 0,
                       weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

HFONT make_mono_font(unsigned dpi, int points, int weight, bool italic, bool underline)
{
    return CreateFontW(-MulDiv(points, static_cast<int>(dpi ? dpi : 96), 72), 0, 0, 0,
                       weight, italic ? TRUE : FALSE, underline ? TRUE : FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, preferred_mono_face());
}

void fill_rect(HDC dc, const RECT& rect, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void draw_hline(HDC dc, int x0, int x1, int y, COLORREF color)
{
    RECT line{x0, y, x1, y + 1};
    fill_rect(dc, line, color);
}

void draw_vline(HDC dc, int x, int y0, int y1, COLORREF color)
{
    RECT line{x, y0, x + 1, y1};
    fill_rect(dc, line, color);
}

void draw_round_rect(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius)
{
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, border);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
}

void draw_circle(HDC dc, int cx, int cy, int radius, COLORREF color)
{
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ old_pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, color);
    Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
}

void draw_text(HDC dc, const wchar_t* text, RECT rect, HFONT font, COLORREF color, UINT flags)
{
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rect, flags);
    SelectObject(dc, old_font);
}

void draw_toggle(HDC dc, const RECT& rect, bool checked, bool hovered, unsigned dpi)
{
    const int h = rect.bottom - rect.top;
    const COLORREF track = checked ? (hovered ? accent_hover : accent)
                                   : (hovered ? active_bg : RGB(46, 50, 62));
    const COLORREF border = checked ? track : border_strong;
    draw_round_rect(dc, rect, track, border, h);

    const int pad = std::max(2, scale(dpi, 3));
    const int knob = std::max(4, h - 2 * pad);
    const int kx = checked ? (rect.right - pad - knob) : (rect.left + pad);
    const int ky = rect.top + pad;
    const COLORREF knob_color = checked ? accent_ink : text_primary;
    draw_round_rect(dc, {kx, ky, kx + knob, ky + knob}, knob_color, knob_color, knob);
}

void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi)
{
    const int cx = (rect.left + rect.right) / 2;
    const int cy = (rect.top + rect.bottom) / 2;
    const int stroke = std::max(1, scale(dpi, 1));
    const auto s = [dpi](int v) { return scale(dpi, v); };

    HPEN pen = CreatePen(PS_SOLID, stroke, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    switch (icon) {
    case Icon::Home: {
        // Minimal 2x2 grid (overview/workspace icon)
        const int sz = s(5);
        const int gap = s(2);
        const int x0 = cx - sz - gap / 2;
        const int y0 = cy - sz - gap / 2;
        const int x1 = x0 + sz + gap;
        const int y1 = y0 + sz + gap;
        const int r = s(2);
        RoundRect(dc, x0, y0, x0 + sz, y0 + sz, r, r);
        RoundRect(dc, x1, y0, x1 + sz, y0 + sz, r, r);
        RoundRect(dc, x0, y1, x0 + sz, y1 + sz, r, r);
        RoundRect(dc, x1, y1, x1 + sz, y1 + sz, r, r);
        break;
    }
    case Icon::Terminal: {
        const int w = s(13);
        const int h = s(11);
        RoundRect(dc, cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2, s(3), s(3));
        const POINT chevron[] = {
            {cx - s(3), cy - s(2)}, {cx - s(1), cy}, {cx - s(3), cy + s(2)}
        };
        Polyline(dc, chevron, 3);
        MoveToEx(dc, cx + s(1), cy + s(2), nullptr);
        LineTo(dc, cx + s(4), cy + s(2));
        break;
    }
    case Icon::Screen: {
        const int w = s(14);
        const int h = s(10);
        RoundRect(dc, cx - w / 2, cy - h / 2 - s(1), cx + w / 2, cy + h / 2 - s(1), s(2), s(2));
        MoveToEx(dc, cx, cy + h / 2 - s(1), nullptr);
        LineTo(dc, cx, cy + h / 2 + s(2));
        MoveToEx(dc, cx - s(3), cy + h / 2 + s(2), nullptr);
        LineTo(dc, cx + s(4), cy + h / 2 + s(2));
        break;
    }
    case Icon::Settings: {
        // Clean geometric gear: outer ring with 8 crisp spokes + inner ring
        const int r_in = s(2);
        const int r_mid = s(5);
        const int r_out = s(7);
        Ellipse(dc, cx - r_mid, cy - r_mid, cx + r_mid + stroke, cy + r_mid + stroke);
        Ellipse(dc, cx - r_in, cy - r_in, cx + r_in + stroke, cy + r_in + stroke);
        for (int i = 0; i < 8; ++i) {
            const double angle = i * 3.14159265358979323846 / 4.0;
            const int x0 = cx + static_cast<int>(std::lround(std::cos(angle) * r_mid));
            const int y0 = cy + static_cast<int>(std::lround(std::sin(angle) * r_mid));
            const int x1 = cx + static_cast<int>(std::lround(std::cos(angle) * r_out));
            const int y1 = cy + static_cast<int>(std::lround(std::sin(angle) * r_out));
            MoveToEx(dc, x0, y0, nullptr);
            LineTo(dc, x1, y1);
        }
        break;
    }
    case Icon::Logs: {
        const int w = s(11);
        const int h = s(13);
        RoundRect(dc, cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2, s(2), s(2));
        for (int row = -1; row <= 1; ++row) {
            const int ly = cy + row * s(3);
            MoveToEx(dc, cx - s(3), ly, nullptr);
            LineTo(dc, cx + (row == 1 ? s(2) : s(3)), ly);
        }
        break;
    }
    case Icon::Play: {
        const POINT tri[] = {
            {cx - s(3), cy - s(5)}, {cx + s(5), cy}, {cx - s(3), cy + s(5)}
        };
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, color);
        Polygon(dc, tri, 3);
        break;
    }
    case Icon::Power: {
        const int r = s(5);
        Arc(dc, cx - r, cy - r, cx + r + stroke, cy + r + stroke,
            cx - s(2), cy - r, cx + s(2), cy - r);
        MoveToEx(dc, cx, cy - s(6), nullptr);
        LineTo(dc, cx, cy);
        break;
    }
    case Icon::Folder: {
        const int x0 = cx - s(6);
        const int y0 = cy - s(5);
        const int x1 = cx + s(6);
        const int y1 = cy + s(5);
        const POINT outline[] = {
            {x0, y0 + s(2)}, {x0, y0}, {x0 + s(4), y0}, {x0 + s(6), y0 + s(2)},
            {x1, y0 + s(2)}, {x1, y1}, {x0, y1}, {x0, y0 + s(2)}
        };
        Polyline(dc, outline, 8);
        break;
    }
    case Icon::Refresh: {
        const int r = s(5);
        Arc(dc, cx - r, cy - r, cx + r + stroke, cy + r + stroke,
            cx + s(3), cy - s(3), cx + r, cy);
        MoveToEx(dc, cx + s(3), cy - s(5), nullptr);
        LineTo(dc, cx + s(3), cy - s(2));
        LineTo(dc, cx, cy - s(2));
        break;
    }
    case Icon::Copy: {
        const int w = s(8);
        const int h = s(9);
        Rectangle(dc, cx - s(2), cy - s(2), cx - s(2) + w, cy - s(2) + h);
        const POINT back[] = {
            {cx - s(2), cy - s(2) + h - s(2)},
            {cx - s(5), cy - s(2) + h - s(2)},
            {cx - s(5), cy - s(5)},
            {cx - s(5) + w, cy - s(5)},
            {cx - s(5) + w, cy - s(2)}
        };
        Polyline(dc, back, 5);
        break;
    }
    case Icon::Back: {
        MoveToEx(dc, cx + s(5), cy, nullptr);
        LineTo(dc, cx - s(4), cy);
        const POINT head[] = {
            {cx, cy - s(4)}, {cx - s(4), cy}, {cx, cy + s(4)}
        };
        Polyline(dc, head, 3);
        break;
    }
    case Icon::Plus: {
        const int r = s(5);
        MoveToEx(dc, cx - r, cy, nullptr);
        LineTo(dc, cx + r + stroke, cy);
        MoveToEx(dc, cx, cy - r, nullptr);
        LineTo(dc, cx, cy + r + stroke);
        break;
    }
    case Icon::Minus: {
        const int r = s(5);
        MoveToEx(dc, cx - r, cy, nullptr);
        LineTo(dc, cx + r + stroke, cy);
        break;
    }
    case Icon::Minimize: {
        const int half = s(5);
        RECT line{cx - half, cy, cx + half, cy + stroke};
        fill_rect(dc, line, color);
        break;
    }
    case Icon::Maximize: {
        const int sz = s(10);
        Rectangle(dc, cx - sz / 2, cy - sz / 2, cx - sz / 2 + sz, cy - sz / 2 + sz);
        break;
    }
    case Icon::Restore: {
        const int sz = s(8);
        const int off = s(2);
        const int x0 = cx - sz / 2 - off / 2;
        const int y0 = cy - sz / 2 + off / 2;
        const POINT back[] = {
            {x0 + off, y0}, {x0 + off, y0 - off}, {x0 + off + sz, y0 - off},
            {x0 + off + sz, y0 - off + sz}, {x0 + sz, y0 - off + sz}
        };
        Polyline(dc, back, 5);
        Rectangle(dc, x0, y0, x0 + sz + stroke, y0 + sz + stroke);
        break;
    }
    case Icon::Close: {
        const int half = s(5);
        MoveToEx(dc, cx - half, cy - half, nullptr);
        LineTo(dc, cx + half + stroke, cy + half + stroke);
        MoveToEx(dc, cx + half, cy - half, nullptr);
        LineTo(dc, cx - half - stroke, cy + half + stroke);
        break;
    }
    case Icon::Alert: {
        const int r = s(6);
        Ellipse(dc, cx - r, cy - r, cx + r + stroke, cy + r + stroke);
        MoveToEx(dc, cx, cy - s(3), nullptr);
        LineTo(dc, cx, cy + s(1));
        RECT dot{cx, cy + s(2), cx + stroke, cy + s(3) + stroke};
        fill_rect(dc, dot, color);
        break;
    }
    }

    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

} // namespace theme
