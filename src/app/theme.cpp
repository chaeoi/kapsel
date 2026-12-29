#include "theme.h"
#include "../../packaging/windows/resources.h"

#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <map>

namespace theme {

namespace {
ULONG_PTR gdiplus_token = 0;
HANDLE icon_resource = nullptr;
std::map<int, HFONT> icon_fonts;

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
    const HMODULE module = GetModuleHandleW(nullptr);
    if (HRSRC data = FindResourceW(module, MAKEINTRESOURCEW(IDR_ICONS), RT_RCDATA)) {
        DWORD count = 0;
        icon_resource = AddFontMemResourceEx(LockResource(LoadResource(module, data)),
                                             SizeofResource(module, data), nullptr, &count);
    }
    if (!gdiplus_token) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&gdiplus_token, &input, nullptr);
    }
}

void shutdown_graphics()
{
    for (auto& item : icon_fonts) DeleteObject(item.second);
    icon_fonts.clear();
    if (icon_resource) RemoveFontMemResourceEx(icon_resource);
    icon_resource = nullptr;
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

unsigned dialog_dpi(HMONITOR monitor, unsigned requested, int width, int height)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return requested;
    // Keep the confirmation buttons on screen on small, high-DPI displays.
    const RECT& work = info.rcWork;
    const int fit_x = (work.right - work.left - 16) * 96 / width;
    const int fit_y = (work.bottom - work.top - 16) * 96 / height;
    return std::min<unsigned>(requested, std::max(72, std::min(fit_x, fit_y)));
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

void draw_focus(HDC dc, RECT rect, unsigned dpi)
{
    InflateRect(&rect, scale(dpi, 3), scale(dpi, 3));
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    add_round_rect_path(path, rect.left + 0.5f, rect.top + 0.5f, rect.right - rect.left - 1.0f,
                        rect.bottom - rect.top - 1.0f, static_cast<float>(scale(dpi, 9)));
    Gdiplus::Pen pen(gp_color(accent), static_cast<float>(scale(dpi, 1)));
    g.DrawPath(&pen, &path);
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

void draw_icon(HDC dc, Icon icon, const RECT& rect, COLORREF color, unsigned dpi, int size)
{
    if (icon > Icon::Restore) {
        const int height = scale(dpi, size);
        HFONT& font = icon_fonts[height];
        if (!font) {
            font = CreateFontW(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                               DEFAULT_PITCH, L"Kapsel Icons");
        }
        const wchar_t glyph[] = {static_cast<wchar_t>(icon), 0};
        draw_text(dc, glyph, rect, font, color, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        return;
    }

    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float sc = static_cast<float>(dpi ? dpi : 96) / 96.0f;
    const auto s = [sc](float v) { return v * sc; };

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

    switch (icon) {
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
    default: break;
    }
}

void draw_setting_label(HDC dc, unsigned dpi, const RECT& row, Icon icon,
                        const wchar_t* label, HFONT label_font, const wchar_t* detail, HFONT detail_font)
{
    const auto s = [dpi](int v) { return scale(dpi, v); };
    const int cy = (row.top + row.bottom) / 2;
    draw_icon(dc, icon, {row.left, row.top, row.left + s(24), row.bottom}, text_secondary, dpi, 20);
    const int x = row.left + s(38);
    draw_text(dc, label, {x, cy - s(22), row.right, cy}, label_font, text_primary);
    draw_text(dc, detail, {x, cy + s(1), row.right, cy + s(22)}, detail_font, text_secondary);
}

Stepper draw_stepper(HDC dc, unsigned dpi, int right, int center, const wchar_t* value,
                     HFONT font, ButtonState minus, ButtonState plus)
{
    const auto s = [dpi](int v) { return scale(dpi, v); };
    const RECT box{right - s(164), center - s(17), right, center + s(17)};
    const Stepper buttons{{box.left, box.top, box.left + s(34), box.bottom},
                          {right - s(34), box.top, right, box.bottom}};
    draw_round_rect(dc, box, surface_alt, border_strong, s(8));
    const auto draw_button = [&](RECT rc, Icon icon, ButtonState state) {
        const bool hot = state == ButtonState::Hover || state == ButtonState::Pressed;
        if (hot) {
            InflateRect(&rc, -s(2), -s(2));
            const auto bg = state == ButtonState::Pressed ? active_bg : hover_bg;
            draw_round_rect(dc, rc, bg, bg, s(6));
        }
        draw_icon(dc, icon, rc, state == ButtonState::Disabled ? border_strong : hot ? accent : text_primary, dpi, 16);
    };
    draw_button(buttons.minus, Icon::Minus, minus);
    draw_button(buttons.plus, Icon::Plus, plus);
    for (const int x : {buttons.minus.right, buttons.plus.left})
        draw_vline(dc, x, center - s(9), center + s(9), border_strong);
    draw_text(dc, value, {buttons.minus.right, box.top, buttons.plus.left, box.bottom}, font, text_primary,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    return buttons;
}

} // namespace theme
