#pragma once

#include "app/config.h"
#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class SettingsWindow {
public:
    enum class Page { General, Hardware, Logs, Reinstall };

    struct Callbacks {
        std::function<void()> on_closed;
        std::function<bool(const AppConfig&)> on_change;
        std::function<void()> on_open_data_folder;
        std::function<void()> on_open_logs_folder;
        std::function<void(AppConfig)> on_reinstall;
    };

    SettingsWindow(HWND owner, unsigned dpi, std::wstring log_folder, Callbacks callbacks);
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    void show(Page page);
    void hide();
    HWND handle() const { return window_; }
    bool visible() const { return window_ && IsWindowVisible(window_); }
    void set_dpi(unsigned dpi);
    void set_state(const AppConfig& config, bool vm_running);

private:
    enum Ctrl {
        None = 0,
        BtnClose,
        NavGeneral,
        NavHardware,
        NavLogs,
        Reinstall,
        ConfirmReinstall,
        CancelReinstall,
        CpuMinus,
        CpuPlus,
        MemMinus,
        MemPlus,
        WhpxToggle,
        FontMinus,
        FontPlus,
        DebugToggle,
        OpenDataDir,
        LogFile0,
        LogFile1,
        LogFile2,
        LogFile3,
        LogRefresh,
        LogCopy,
        LogOpenDir,
    };

    struct HitBox {
        Ctrl id;
        RECT rect;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void center_over_owner();
    void load_log_file();
    void copy_logs();
    void activate(Ctrl id);
    void draw_button(HDC dc, Ctrl id, int right, int top, const wchar_t* text, bool danger);
    Ctrl hit_test(POINT pt) const;
    void paint();
    void paint_hardware(HDC dc, const RECT& pane);
    void paint_general(HDC dc, const RECT& pane);
    void paint_logs(HDC dc, const RECT& pane);

    HWND owner_{};
    HWND window_{};
    std::wstring log_folder_;
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HostHardware host_;
    AppConfig config_;
    bool vm_running_ = false;
    bool saved_hint_ = false;
    bool save_failed_ = false;
    bool copied_hint_ = false;
    AppConfig install_config_;
    Page page_ = Page::General;

    HFONT font_title_{};
    HFONT font_nav_{};
    HFONT font_h2_{};
    HFONT font_label_{};
    HFONT font_desc_{};
    HFONT font_val_{};
    HFONT font_mono_{};

    int log_file_ = 0;
    int log_scroll_ = 0;
    int log_line_h_ = 18;
    std::vector<std::wstring> log_lines_;
    std::wstring log_raw_;

    std::vector<HitBox> boxes_;
    Ctrl hover_ = None;
    Ctrl pressed_ = None;
};
