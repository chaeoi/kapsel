#pragma once

#include "settings.h"
#include "window_messages.h"

#include <array>
#include <memory>

class LauncherWindow {
public:
    LauncherWindow(std::wstring directory, std::wstring console);
    bool create(HINSTANCE instance, const wchar_t* window_class);
    int run();

private:
    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM param, LPARAM data);
    LRESULT handle(UINT message, WPARAM param, LPARAM data);
    void layout();
    void paint();
    bool draw_button(const DRAWITEMSTRUCT& button);
    void set_dpi(unsigned dpi);
    int px(int value) const;
    void refresh();
    void start(bool recover = false);
    void session_message(VmState state, LPARAM detail);
    void show_guest() const;
    void show_logs() const;

    std::wstring directory_;
    std::wstring console_;
    VmOptions settings_;
    HWND window_{};
    HWND guest_window_{};
    std::array<HWND, 4> buttons_{};
    HICON mark_{};
    HFONT label_{};
    HFONT title_{};
    HFONT wordmark_{};
    unsigned dpi_ = 96;
    std::unique_ptr<VmSession> session_;
    bool acrylic_ = false;
    VmState state_ = VmState::Stopped;
    bool dismissed_ = false;
    bool recovery_available_ = false;
    std::wstring status_ = L"已就绪";
};
