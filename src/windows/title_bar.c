#include "title_bar.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <stdlib.h>
#include <windowsx.h>

/*
 * Tabby's thin-frame layout and window-control glyphs adapted from
 * appRoot.component.pug/.scss and windowControls.component.pug (v1.0.230).
 * Copyright (c) 2017 Tabby Developers. See third_party/tabby/LICENSE.
 */
enum { BarHeight = 36, ButtonWidth = 46, HitOpen = 100, HitMenu, HitSettings };

typedef struct {
    BOOL label;
    int hover;
    int pressed;
} TitleBar;

static int scaled(HWND window, int value)
{
    typedef UINT (WINAPI *WindowDpi)(HWND);
    const WindowDpi get_dpi = (WindowDpi)(void *)GetProcAddress(
        GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    const UINT dpi = get_dpi ? get_dpi(window) : 0;
    return MulDiv(value, dpi ? dpi : 96, 96);
}

static BOOL has_title_bar(HWND window)
{
    return !IsIconic(window) && !(GetWindowLongPtrW(window, GWL_STYLE) & WS_POPUP);
}

static RECT title_rect(HWND window)
{
    RECT client = {0};
    GetClientRect(window, &client);
    MapWindowPoints(window, NULL, (POINT *)&client, 2);
    return (RECT){client.left, client.top - scaled(window, BarHeight),
                  client.right, client.top};
}

static const int buttons[] = {HitOpen, HitMenu, HitSettings, HTMINBUTTON, HTMAXBUTTON, HTCLOSE};

static BOOL button_enabled(LONG_PTR style, int hit)
{
    return (hit != HTMAXBUTTON || (style & WS_MAXIMIZEBOX)) &&
           (hit != HTMINBUTTON || (style & WS_MINIMIZEBOX));
}

static RECT button_rect(HWND window, RECT bar, int hit)
{
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    const int width = scaled(window, ButtonWidth);
    int left = bar.left;
    if (hit == HitMenu) {
        left += width;
    } else if (hit == HitSettings) {
        left = bar.right - width * (2 + !!(style & WS_MINIMIZEBOX) + !!(style & WS_MAXIMIZEBOX));
    } else if (hit == HTMINBUTTON) {
        left = bar.right - width * (2 + !!(style & WS_MAXIMIZEBOX));
    } else if (hit == HTMAXBUTTON) {
        left = bar.right - width * 2;
    } else if (hit == HTCLOSE) {
        left = bar.right - width;
    }
    return (RECT){left, bar.top, left + width, bar.bottom};
}

static BOOL caption_button(int hit)
{
    return (hit >= HitOpen && hit <= HitSettings) ||
           hit == HTMINBUTTON || hit == HTMAXBUTTON || hit == HTCLOSE;
}

static int bar_hit(HWND window, POINT point)
{
    const RECT bar = title_rect(window);
    if (!PtInRect(&bar, point)) {
        return HTNOWHERE;
    }
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    for (unsigned i = 0; i < ARRAYSIZE(buttons); ++i) {
        const RECT button = button_rect(window, bar, buttons[i]);
        if (button_enabled(style, buttons[i]) && PtInRect(&button, point)) {
            return buttons[i];
        }
    }
    return HTCAPTION;
}

static void fill(HDC dc, const RECT *rect, COLORREF color)
{
    SetDCBrushColor(dc, color);
    FillRect(dc, rect, GetStockObject(DC_BRUSH));
}

static void draw_tool_icon(HWND window, HDC dc, RECT button, int hit)
{
    const int x = (button.left + button.right) / 2;
    const int y = (button.top + button.bottom) / 2;
    const int unit = scaled(window, 1);
    const int radius = scaled(window, 7);
    HPEN pen = CreatePen(PS_SOLID, unit, RGB(170, 170, 170));
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    if (hit == HitOpen) {
        MoveToEx(dc, x - radius, y, NULL);
        LineTo(dc, x + radius + unit, y);
        MoveToEx(dc, x, y - radius, NULL);
        LineTo(dc, x, y + radius + unit);
    } else if (hit == HitMenu) {
        const int offset = scaled(window, 2);
        RoundRect(dc, x - radius + offset, y - radius, x + radius + offset,
                  y + radius - unit, 3 * unit, 3 * unit);
        MoveToEx(dc, x - radius + offset, y - radius + 2 * offset, NULL);
        LineTo(dc, x + radius + offset - unit, y - radius + 2 * offset);
        const POINT back[] = {{x - radius - unit, y - radius + offset},
            {x - radius - unit, y + radius - unit}, {x - radius + unit, y + radius + unit},
            {x + radius - offset, y + radius + unit}};
        Polyline(dc, back, ARRAYSIZE(back));
    } else {
        const POINT cog[] = {{-2,-8},{2,-8},{3,-5},{5,-4},{7,-5},{9,-2},
            {7,0},{7,2},{8,4},{6,7},{3,6},{2,9},{-2,9},{-3,6},{-6,7},
            {-8,4},{-7,2},{-7,0},{-9,-2},{-7,-5},{-5,-4},{-3,-5}};
        POINT outline[ARRAYSIZE(cog)];
        for (unsigned i = 0; i < ARRAYSIZE(cog); ++i) {
            outline[i].x = x + scaled(window, cog[i].x);
            outline[i].y = y + scaled(window, cog[i].y);
        }
        Polygon(dc, outline, ARRAYSIZE(outline));
        const int inner = scaled(window, 3);
        Ellipse(dc, x - inner, y - inner, x + inner + unit, y + inner + unit);
    }
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

static void draw_caption_icon(HWND window, HDC dc, RECT button, int hit)
{
    const int size = scaled(window, 10);
    const int x = (button.left + button.right - size) / 2;
    const int y = (button.top + button.bottom - size) / 2;
    const COLORREF color = RGB(218, 218, 218);
    if (hit == HTMINBUTTON) {
        const RECT line = {x, y + scaled(window, 5), x + size, y + scaled(window, 6)};
        fill(dc, &line, color);
        return;
    }
    if (hit == HTCLOSE) {
        /* Coordinates of Tabby's close SVG, in tenths of a pixel. */
        const POINT path[] = {{0,0},{0,7},{43,50},{0,93},{0,100},{7,100},
            {50,57},{93,100},{100,100},{100,93},{57,50},{100,7},{100,0},
            {93,0},{50,43},{7,0}};
        POINT glyph[ARRAYSIZE(path)];
        for (unsigned i = 0; i < ARRAYSIZE(path); ++i) {
            glyph[i].x = x + MulDiv(path[i].x, size, 100);
            glyph[i].y = y + MulDiv(path[i].y, size, 100);
        }
        HGDIOBJ pen = SelectObject(dc, GetStockObject(NULL_PEN));
        HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, color);
        Polygon(dc, glyph, ARRAYSIZE(glyph));
        SelectObject(dc, brush);
        SelectObject(dc, pen);
        return;
    }
    const int unit = scaled(window, 1);
    HPEN pen = CreatePen(PS_SOLID, unit, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    if (IsZoomed(window)) {
        const int offset = scaled(window, 2);
        const POINT back[] = {{x + offset, y + offset}, {x + offset, y},
            {x + size, y}, {x + size, y + size - offset}, {x + size - offset, y + size - offset}};
        Polyline(dc, back, ARRAYSIZE(back));
        Rectangle(dc, x, y + offset, x + size - offset + unit, y + size + unit);
    } else {
        Rectangle(dc, x, y, x + size, y + size);
    }
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

static void paint_bar(HWND window, const TitleBar *state)
{
    if (!IsWindowVisible(window) || !has_title_bar(window)) {
        return;
    }
    RECT frame;
    GetWindowRect(window, &frame);
    RECT bar = title_rect(window);
    OffsetRect(&bar, -frame.left, -frame.top);
    HDC dc = GetWindowDC(window);
    if (!dc) {
        return;
    }
    RECT client;
    GetClientRect(window, &client);
    ExcludeClipRect(dc, bar.left, bar.bottom, bar.right, bar.bottom + client.bottom);
    const RECT bounds = {0, 0, frame.right - frame.left, frame.bottom - frame.top};
    fill(dc, &bounds, RGB(38, 38, 38));
    IntersectClipRect(dc, bar.left, bar.top, bar.right, bar.bottom);
    fill(dc, &bar, KAPSEL_TITLE_BG);
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    for (unsigned i = 0; i < ARRAYSIZE(buttons); ++i) {
        const int hit = buttons[i];
        if (!button_enabled(style, hit)) {
            continue;
        }
        const RECT button = button_rect(window, bar, hit);
        if (state->hover == hit) {
            const COLORREF color = hit == HTCLOSE ? RGB(196, 43, 28) : RGB(40, 40, 40);
            fill(dc, &button, state->pressed == hit ? RGB(62, 62, 62) : color);
        }
        if (hit >= HitOpen) {
            draw_tool_icon(window, dc, button, hit);
        } else {
            draw_caption_icon(window, dc, button, hit);
        }
    }
    if (state->label) {
        RECT label = bar;
        label.left += scaled(window, ButtonWidth * 2 + 8);
        label.right = button_rect(window, bar, HitSettings).left - scaled(window, 8);
        if (label.right > label.left) {
            WCHAR text[128];
            GetWindowTextW(window, text, ARRAYSIZE(text));
            HFONT font = CreateFontW(-scaled(window, 13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
            if (font) {
                HGDIOBJ old_font = SelectObject(dc, font);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(170, 170, 170));
                DrawTextW(dc, text, -1, &label, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
                SelectObject(dc, old_font);
                DeleteObject(font);
            }
        }
    }
    ReleaseDC(window, dc);
}

void kapsel_show_session_menu(HWND window)
{
    const HMENU system = GetSystemMenu(window, FALSE);
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    for (int i = 0; i < GetMenuItemCount(system); ++i) {
        const UINT id = GetMenuItemID(system, i);
        if (id >= KAPSEL_OPEN && id <= KAPSEL_FONT_RESET) {
            WCHAR text[96];
            GetMenuStringW(system, id, text, ARRAYSIZE(text), MF_BYCOMMAND);
            AppendMenuW(menu, MF_STRING | (GetMenuState(system, id, MF_BYCOMMAND) & MF_GRAYED), id, text);
        }
    }
    const RECT bar = title_rect(window);
    const RECT button = button_rect(window, bar, HitMenu);
    const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                       button.left, button.bottom, 0, window, NULL);
    DestroyMenu(menu);
    if (command) {
        PostMessageW(window, WM_SYSCOMMAND, command, 0);
    }
}

static void invoke_button(HWND window, int hit)
{
    UINT command;
    switch (hit) {
    case HitOpen: command = KAPSEL_OPEN; break;
    case HitMenu: command = KAPSEL_SESSION_MENU; break;
    case HitSettings: command = KAPSEL_SETTINGS; break;
    case HTMINBUTTON: command = SC_MINIMIZE; break;
    case HTMAXBUTTON: command = IsZoomed(window) ? SC_RESTORE : SC_MAXIMIZE; break;
    case HTCLOSE: command = SC_CLOSE; break;
    default: return;
    }
    PostMessageW(window, WM_SYSCOMMAND, command, 0);
}

static LRESULT CALLBACK title_proc(HWND window, UINT message, WPARAM wp, LPARAM lp,
                                   UINT_PTR subclass, DWORD_PTR context)
{
    TitleBar *state = (TitleBar *)context;
    switch (message) {
    case WM_STYLECHANGING:
        if ((int)wp == GWL_STYLE) {
            ((STYLESTRUCT *)lp)->styleNew &= ~WS_CAPTION;
        }
        break;

    case WM_NCCALCSIZE: {
        const LRESULT result = DefSubclassProc(window, message, wp, lp);
        if (!has_title_bar(window)) {
            return result;
        }
        RECT *client = wp ? &((NCCALCSIZE_PARAMS *)lp)->rgrc[0] : (RECT *)lp;
        client->top += scaled(window, BarHeight);
        return 0;
    }

    case WM_NCPAINT:
    case WM_NCACTIVATE:
    case WM_WINDOWPOSCHANGED:
    case WM_SETTEXT: {
        const LRESULT result = DefSubclassProc(window, message, wp, lp);
        paint_bar(window, state);
        return result;
    }

    case WM_NCHITTEST: {
        if (has_title_bar(window)) {
            POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int hit = bar_hit(window, point);
            if (hit) {
                return hit;
            }
        }
        break;
    }

    case WM_NCMOUSEMOVE: {
        const int hit = caption_button((int)wp) ? (int)wp : HTNOWHERE;
        if (hit != state->hover) {
            state->hover = hit;
            paint_bar(window, state);
        }
        if (hit) {
            TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_NONCLIENT | TME_LEAVE, window, 0};
            TrackMouseEvent(&tracking);
        }
        break;
    }

    case WM_NCMOUSELEAVE:
        state->hover = HTNOWHERE;
        paint_bar(window, state);
        break;

    case WM_NCLBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
        if (caption_button((int)wp)) {
            SetCapture(window);
            state->pressed = state->hover = (int)wp;
            paint_bar(window, state);
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        if (state->pressed) {
            POINT point = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(window, &point);
            const int hit = bar_hit(window, point);
            state->hover = caption_button(hit) ? hit : HTNOWHERE;
            if (message == WM_LBUTTONUP) {
                const int pressed = state->pressed;
                state->pressed = HTNOWHERE;
                ReleaseCapture();
                if (pressed == hit) {
                    invoke_button(window, hit);
                }
            }
            paint_bar(window, state);
            return 0;
        }
        break;

    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        if (state->pressed) {
            state->pressed = state->hover = HTNOWHERE;
            paint_bar(window, state);
        }
        break;

    case WM_NCDESTROY:
        RemoveWindowSubclass(window, title_proc, subclass);
        free(state);
        break;
    }
    return DefSubclassProc(window, message, wp, lp);
}

BOOL kapsel_install_title_bar(HWND window, BOOL label)
{
    TitleBar *state = calloc(1, sizeof(*state));
    if (!state) {
        return FALSE;
    }
    state->label = label;
    if (!SetWindowSubclass(window, title_proc, 1, (DWORD_PTR)state)) {
        free(state);
        return FALSE;
    }
    const BOOL dark = TRUE;
    const COLORREF border = RGB(53, 53, 53);
    DwmSetWindowAttribute(window, 20, &dark, sizeof(dark));
    DwmSetWindowAttribute(window, 34, &border, sizeof(border));
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    SetWindowLongPtrW(window, GWL_STYLE, style & ~WS_CAPTION);
    SetWindowPos(window, NULL, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    return TRUE;
}
