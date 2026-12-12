#pragma once

#include "app/settings.h"
#include "app/theme.h"
#include "views/empty_view.h"
#include "views/screen_view.h"
#include "views/settings_window.h"
#include "views/terminal_view.h"
#include "virtualization/boot_config.h"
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
        HitCad,
        HitPower,
        HitSettings,
        HitMin,
        HitMax,
        HitClose,
        HitBannerPrimary,
        HitBannerSecondary,
    };

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK power_menu_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);

    void rebuild_fonts();
    void set_dpi(unsigned dpi);
    int px(int v) const { return theme::scale(dpi_, v); }
    int title_bar_height() const { return px(38); }
    int banner_height() const { return has_banner() ? px(38) : 0; }
    bool has_banner() const;
    bool iso_available() const;

    void reload_config();
    void start_vm(bool recover = false);
    void request_shutdown(bool force);
    void show_power_menu();
    void close_power_menu();
    void execute_power_item(int index);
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
    BootConfig config_;
    std::wstring config_error_;
    VmOptions options_;
    unsigned dpi_ = 96;

    HWND window_{};
    HWND power_menu_{};
    int power_hover_ = -1;
    HICON title_icon_{};
    HFONT font_title_{};
    HFONT font_sub_{};
    HFONT font_btn_{};
    HFONT font_banner_{};

    std::unique_ptr<VmSession> session_;
    std::unique_ptr<TerminalView> terminal_;
    std::unique_ptr<ScreenView> screen_;
    std::unique_ptr<EmptyView> empty_view_;
    std::unique_ptr<SettingsWindow> settings_win_;

    VmState state_ = VmState::Stopped;
    bool running_terminal_ = true;
    bool recovery_available_ = false;
    bool exit_after_stop_ = false;
    bool timeout_banner_dismissed_ = false;
    std::wstring error_text_;
    std::wstring notice_banner_;
    std::wstring guest_title_;

    RECT rc_cad_{};
    RECT rc_power_{};
    RECT rc_settings_{};
    RECT rc_min_{};
    RECT rc_max_{};
    RECT rc_close_{};
    RECT rc_banner_primary_{};
    RECT rc_banner_secondary_{};

    ChromeHit hover_ = HitNone;
    ChromeHit pressed_ = HitNone;
};
