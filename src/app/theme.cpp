#include "theme.h"

#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>

namespace theme {

namespace {
ULONG_PTR gdiplus_token = 0;

Gdiplus::Color gp_color(COLORREF c, BYTE alpha = 255)
{
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void add_round_rect_path(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r)
{
    const float max_r = std::min(w, h) * 0.5f;
    r = std::clamp(r, 0.0f, max_r);
    if (r < 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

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

void init_graphics()
{
    if (!gdiplus_token) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&gdiplus_token, &input, nullptr);
    }
}

void shutdown_graphics()
{
    if (gdiplus_token) {
        Gdiplus::GdiplusShutdown(gdiplus_token);
        gdiplus_token = 0;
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

void draw_round_rect(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius, float border_w)
{
    const float w = static_cast<float>(rect.right - rect.left);
    const float h = static_cast<float>(rect.bottom - rect.top);
    if (w <= 0.0f || h <= 0.0f) return;

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    Gdiplus::GraphicsPath path;
    add_round_rect_path(path, static_cast<float>(rect.left) + 0.5f, static_cast<float>(rect.top) + 0.5f,
                        w - 1.0f, h - 1.0f, static_cast<float>(radius));
    Gdiplus::SolidBrush brush(gp_color(fill));
    g.FillPath(&brush, &path);
    if (border != fill && border_w > 0.0f) {
        Gdiplus::Pen pen(gp_color(border), border_w);
        g.DrawPath(&pen, &path);
    }
}

void draw_circle(HDC dc, float cx, float cy, float radius, COLORREF color)
{
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    Gdiplus::SolidBrush brush(gp_color(color));
    g.FillEllipse(&brush, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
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
    const float w = static_cast<float>(rect.right - rect.left);
    const float h = static_cast<float>(rect.bottom - rect.top);
    if (w <= 0.0f || h <= 0.0f) return;

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    const COLORREF track = checked ? (hovered ? accent_hover : accent)
                                   : (hovered ? active_bg : RGB(44, 48, 60));
    const COLORREF bd = checked ? track : border_strong;

    Gdiplus::GraphicsPath path;
    add_round_rect_path(path, static_cast<float>(rect.left) + 0.5f, static_cast<float>(rect.top) + 0.5f,
                        w - 1.0f, h - 1.0f, (h - 1.0f) * 0.5f);
    Gdiplus::SolidBrush tb(gp_color(track));
    g.FillPath(&tb, &path);
    if (!checked) {
        Gdiplus::Pen bp(gp_color(bd), 1.0f);
        g.DrawPath(&bp, &path);
    }

    const float pad = std::max(2.5f, static_cast<float>(scale(dpi, 3)));
    const float knob = std::max(6.0f, h - pad * 2.0f);
    const float kx = checked ? (static_cast<float>(rect.right) - pad - knob)
                             : (static_cast<float>(rect.left) + pad);
    const float ky = static_cast<float>(rect.top) + pad;
    Gdiplus::SolidBrush kb(gp_color(checked ? accent_ink : text_primary));
    g.FillEllipse(&kb, kx, ky, knob, knob);
}

void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi)
{
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float sc = static_cast<float>(dpi ? dpi : 96) / 96.0f;
    const auto s = [sc](float v) { return v * sc; };

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    const float stroke = std::max(1.25f, s(1.35f));
    Gdiplus::Pen pen(gp_color(color), stroke);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush brush(gp_color(color));

    switch (icon) {
    case Icon::Settings: {
        // Refined Lucide-style gear: smooth center ring + 8 subtle teeth around outer ring
        const float r_in = s(2.3f);
        const float r_mid = s(5.1f);
        const float r_out = s(6.9f);
        g.DrawEllipse(&pen, cx - r_in, cy - r_in, r_in * 2.0f, r_in * 2.0f);
        g.DrawEllipse(&pen, cx - r_mid, cy - r_mid, r_mid * 2.0f, r_mid * 2.0f);
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * 3.14159265f / 4.0f;
            const float ca = std::cos(a);
            const float sa = std::sin(a);
            g.DrawLine(&pen, cx + ca * r_mid, cy + sa * r_mid, cx + ca * r_out, cy + sa * r_out);
        }
        break;
    }
    case Icon::Power: {
        const float r = s(5.5f);
        // Open top arc from -52 deg to +232 deg (284 deg sweep)
        g.DrawArc(&pen, cx - r, cy - r + s(0.5f), r * 2.0f, r * 2.0f, -52.0f, 284.0f);
        g.DrawLine(&pen, cx, cy - s(6.5f), cx, cy - s(0.5f));
        break;
    }
    case Icon::Restart: {
        const float r = s(5.2f);
        g.DrawArc(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f, -45.0f, 295.0f);
        g.DrawLine(&pen, cx + s(4.2f), cy - s(5.2f), cx + s(4.6f), cy - s(1.8f));
        g.DrawLine(&pen, cx + s(4.6f), cy - s(1.8f), cx + s(1.2f), cy - s(2.2f));
        break;
    }
    case Icon::Cpu: {
        const float sz = s(8.6f);
        Gdiplus::GraphicsPath body;
        add_round_rect_path(body, cx - sz * 0.5f, cy - sz * 0.5f, sz, sz, s(1.6f));
        g.DrawPath(&pen, &body);
        const float core = s(3.2f);
        Gdiplus::GraphicsPath inner;
        add_round_rect_path(inner, cx - core * 0.5f, cy - core * 0.5f, core, core, s(0.6f));
        g.DrawPath(&pen, &inner);
        const float pin = s(2.0f);
        const float off = s(2.1f);
        const float h = sz * 0.5f;
        for (float d : {-off, off}) {
            g.DrawLine(&pen, cx + d, cy - h, cx + d, cy - h - pin);
            g.DrawLine(&pen, cx + d, cy + h, cx + d, cy + h + pin);
            g.DrawLine(&pen, cx - h, cy + d, cx - h - pin, cy + d);
            g.DrawLine(&pen, cx + h, cy + d, cx + h + pin, cy + d);
        }
        break;
    }
    case Icon::Terminal: {
        const float w = s(12.0f);
        const float h = s(9.6f);
        const float x0 = cx - w * 0.5f;
        const float y0 = cy - h * 0.5f;
        g.DrawRectangle(&pen, x0, y0, w, h);
        g.DrawLine(&pen, cx - s(3.2f), cy - s(2.0f), cx - s(0.8f), cy);
        g.DrawLine(&pen, cx - s(0.8f), cy, cx - s(3.2f), cy + s(2.0f));
        g.DrawLine(&pen, cx + s(0.8f), cy + s(2.0f), cx + s(3.4f), cy + s(2.0f));
        break;
    }
    case Icon::Logs: {
        const float w = s(10.4f);
        const float h = s(12.4f);
        Gdiplus::GraphicsPath p;
        add_round_rect_path(p, cx - w * 0.5f, cy - h * 0.5f, w, h, s(1.8f));
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, cx - s(2.6f), cy - s(2.4f), cx + s(2.6f), cy - s(2.4f));
        g.DrawLine(&pen, cx - s(2.6f), cy + s(0.2f), cx + s(2.6f), cy + s(0.2f));
        g.DrawLine(&pen, cx - s(2.6f), cy + s(2.8f), cx + s(1.2f), cy + s(2.8f));
        break;
    }
    case Icon::Play: {
        const Gdiplus::PointF pts[] = {
            {cx - s(3.2f), cy - s(4.8f)},
            {cx + s(4.8f), cy},
            {cx - s(3.2f), cy + s(4.8f)}
        };
        g.FillPolygon(&brush, pts, 3);
        break;
    }
    case Icon::Folder: {
        const float x0 = cx - s(6.2f);
        const float y0 = cy - s(4.8f);
        const float w = s(12.4f);
        const float h = s(9.6f);
        Gdiplus::GraphicsPath p;
        p.AddLine(x0, y0 + s(2.0f), x0, y0 + s(0.5f));
        p.AddLine(x0, y0 + s(0.5f), x0 + s(4.4f), y0 + s(0.5f));
        p.AddLine(x0 + s(4.4f), y0 + s(0.5f), x0 + s(6.0f), y0 + s(2.2f));
        p.AddLine(x0 + s(6.0f), y0 + s(2.2f), x0 + w, y0 + s(2.2f));
        p.AddLine(x0 + w, y0 + s(2.2f), x0 + w, y0 + h);
        p.AddLine(x0 + w, y0 + h, x0, y0 + h);
        p.CloseFigure();
        g.DrawPath(&pen, &p);
        break;
    }
    case Icon::File: {
        const float w = s(10.0f);
        const float h = s(12.2f);
        const float x0 = cx - w * 0.5f;
        const float y0 = cy - h * 0.5f;
        Gdiplus::GraphicsPath p;
        add_round_rect_path(p, x0, y0, w, h, s(1.8f));
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, cx - s(2.6f), cy - s(2.2f), cx + s(2.6f), cy - s(2.2f));
        g.DrawLine(&pen, cx - s(2.6f), cy + s(0.4f), cx + s(2.6f), cy + s(0.4f));
        g.DrawLine(&pen, cx - s(2.6f), cy + s(3.0f), cx + s(1.2f), cy + s(3.0f));
        break;
    }
    case Icon::Refresh: {
        const float r = s(5.2f);
        g.DrawArc(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f, -35.0f, 290.0f);
        g.DrawLine(&pen, cx + s(4.4f), cy - s(5.0f), cx + s(4.6f), cy - s(1.6f));
        g.DrawLine(&pen, cx + s(4.6f), cy - s(1.6f), cx + s(1.2f), cy - s(2.0f));
        break;
    }
    case Icon::Copy: {
        Gdiplus::GraphicsPath front;
        add_round_rect_path(front, cx - s(1.5f), cy - s(1.5f), s(7.2f), s(8.2f), s(1.4f));
        g.DrawPath(&pen, &front);
        const Gdiplus::PointF back[] = {
            {cx - s(1.5f), cy + s(4.4f)},
            {cx - s(4.8f), cy + s(4.4f)},
            {cx - s(4.8f), cy - s(5.2f)},
            {cx + s(2.4f), cy - s(5.2f)},
            {cx + s(2.4f), cy - s(1.5f)}
        };
        g.DrawLines(&pen, back, 5);
        break;
    }
    case Icon::Plus: {
        const float r = s(4.6f);
        g.DrawLine(&pen, cx - r, cy, cx + r, cy);
        g.DrawLine(&pen, cx, cy - r, cx, cy + r);
        break;
    }
    case Icon::Minus: {
        const float r = s(4.6f);
        g.DrawLine(&pen, cx - r, cy, cx + r, cy);
        break;
    }
    case Icon::Minimize: {
        Gdiplus::Pen thin(gp_color(color), std::max(1.0f, s(1.1f)));
        g.DrawLine(&thin, cx - s(4.8f), cy, cx + s(4.8f), cy);
        break;
    }
    case Icon::Maximize: {
        Gdiplus::Pen thin(gp_color(color), std::max(1.0f, s(1.1f)));
        const float sz = s(9.4f);
        Gdiplus::GraphicsPath p;
        add_round_rect_path(p, cx - sz * 0.5f, cy - sz * 0.5f, sz, sz, s(1.2f));
        g.DrawPath(&thin, &p);
        break;
    }
    case Icon::Restore: {
        Gdiplus::Pen thin(gp_color(color), std::max(1.0f, s(1.1f)));
        const float sz = s(7.8f);
        const float off = s(2.0f);
        const float x0 = cx - sz * 0.5f - off * 0.5f;
        const float y0 = cy - sz * 0.5f + off * 0.5f;
        Gdiplus::GraphicsPath front;
        add_round_rect_path(front, x0, y0, sz, sz, s(1.0f));
        g.DrawPath(&thin, &front);
        const Gdiplus::PointF back[] = {
            {x0 + off, y0},
            {x0 + off, y0 - off},
            {x0 + off + sz, y0 - off},
            {x0 + off + sz, y0 - off + sz},
            {x0 + sz, y0 - off + sz}
        };
        g.DrawLines(&thin, back, 5);
        break;
    }
    case Icon::Close: {
        Gdiplus::Pen thin(gp_color(color), std::max(1.15f, s(1.2f)));
        thin.SetStartCap(Gdiplus::LineCapRound);
        thin.SetEndCap(Gdiplus::LineCapRound);
        const float r = s(4.6f);
        g.DrawLine(&thin, cx - r, cy - r, cx + r, cy + r);
        g.DrawLine(&thin, cx + r, cy - r, cx - r, cy + r);
        break;
    }
    case Icon::Alert: {
        const float r = s(6.2f);
        g.DrawEllipse(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f);
        g.DrawLine(&pen, cx, cy - s(2.8f), cx, cy + s(0.6f));
        g.FillEllipse(&brush, cx - s(0.9f), cy + s(2.3f), s(1.8f), s(1.8f));
        break;
    }
    case Icon::Disc: {
        const float r_out = s(6.0f);
        const float r_in = s(2.0f);
        g.DrawEllipse(&pen, cx - r_out, cy - r_out, r_out * 2.0f, r_out * 2.0f);
        g.DrawEllipse(&pen, cx - r_in, cy - r_in, r_in * 2.0f, r_in * 2.0f);
        break;
    }
    }
}

} // namespace theme
