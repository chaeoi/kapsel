#pragma once

#include <windows.h>
#include <array>

inline constexpr UINT SHOW_LAUNCHER = WM_APP + 2;
inline constexpr UINT GUEST_COMMAND = WM_APP + 3;
inline constexpr UINT GUEST_WINDOW_CHANGED = WM_APP + 4;
inline constexpr UINT ACTIVATE_SESSION = WM_APP + 5;

class SessionDock {
public:
    ~SessionDock();
    void attach(HWND launcher, HWND guest, const RECT& origin);
    void detach();
    void refresh();
    bool is_dialog_message(MSG& message) const;

private:
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    static void CALLBACK window_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT handle(UINT message, WPARAM param, LPARAM detail);
    void sync();
    RECT position() const;
    void place(RECT rect);
    void layout();
    void draw_button(const DRAWITEMSTRUCT& button) const;

    static SessionDock* dock_;
    HWND window_{};
    HWND launcher_{};
    HWND guest_{};
    std::array<HWND, 6> buttons_{};
    HWINEVENTHOOK foreground_hook_{};
    HFONT font_{};
    unsigned dpi_ = 96;
    RECT origin_{};
    ULONGLONG transition_start_ = 0;
    bool horizontal_ = false;
    bool acrylic_ = false;
};
