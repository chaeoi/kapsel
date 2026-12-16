#pragma once

#include "app/config.h"
#include "app/theme.h"
#include "views/empty_view.h"
#include "views/settings_window.h"
#include "views/terminal_view.h"
#include "virtualization/vm_session.h"

#include <windows.h>
#include <memory>
#include <string>

class AppWindow {
public:
    explicit AppWindow(std::wstring directory);
    ~AppWindow();

    bool create(HINSTANCE instance, const wchar_t* window_class, int show_cmd);
    int run();

private:
    enum ChromeHit {
        HitNone = 0,
        HitSettings,
        HitMin,
        HitMax,
        HitClose,
    };

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);

    void rebuild_fonts();
    void set_dpi(unsigned dpi);
    int px(int v) const { return theme::scale(dpi_, v); }
    int title_bar_height() const { return px(38); }

    void start_vm(bool reinstall = false);
    void reinstall_debian();
    void open_settings(SettingsWindow::Page page);
    void update_visible_view();
    void focus_active_view();
    void layout_children();
    void update_chrome_rects(const RECT& client);
    ChromeHit hit_test_chrome(POINT client_pt) const;
    void activate_chrome(ChromeHit hit);
    void paint_chrome();
    void on_vm_state(VmState next, LPARAM detail);
    void on_empty_action(EmptyView::Action action);
    void open_path(const std::wstring& path) const;
    void refresh_views();

    std::wstring directory_;
    AppConfig config_;
    unsigned dpi_ = 96;

    HWND window_{};
    HICON title_icon_{};
    HFONT font_title_{};
    HFONT font_sub_{};

    std::unique_ptr<VmSession> session_;
    std::unique_ptr<TerminalView> terminal_;
    std::unique_ptr<EmptyView> empty_view_;
    std::unique_ptr<SettingsWindow> settings_win_;

    VmState state_ = VmState::Stopped;
    bool reinstall_pending_ = false;
    std::wstring error_text_;
    std::wstring guest_title_;

    RECT rc_settings_{};
    RECT rc_min_{};
    RECT rc_max_{};
    RECT rc_close_{};

    ChromeHit hover_ = HitNone;
    ChromeHit pressed_ = HitNone;
};
