#pragma once

#include "app/config.h"
#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class SettingsWindow {
public:
    enum class Page { Vm = 0, Hardware = 1, Terminal = 2, Logs = 3 };

    struct Callbacks {
        std::function<void()> on_closed;
        std::function<void(const AppConfig&)> on_change;
        std::function<void()> on_open_data_folder;
        std::function<void()> on_open_logs_folder;
        std::function<void()> on_start_iso;
        std::function<void()> on_reset_disk;
    };

    SettingsWindow(HWND owner, unsigned dpi, std::wstring directory, std::wstring log_folder, Callbacks callbacks);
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
        NavVm,
        NavHardware,
        NavTerminal,
        NavLogs,
        DispTerminal,
        DispScreen,
        PickDisk,
        ResetDisk,
        PickIso,
        ClearIso,
        GibMinus,
        GibPlus,
        StartIso,
        CpuMinus,
        CpuPlus,
        Mem512,
        Mem1024,
        Mem2048,
        Mem4096,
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
    void sync_name_edit();
    void position_name_edit();
    std::wstring browse_file(const wchar_t* filter, const wchar_t* title);
    void load_log_file();
    void copy_logs();
    void activate(Ctrl id);
    Ctrl hit_test(POINT pt) const;
    void paint();
    void paint_vm(HDC dc, const RECT& pane);
    void paint_hardware(HDC dc, const RECT& pane);
    void paint_terminal(HDC dc, const RECT& pane);
    void paint_logs(HDC dc, const RECT& pane);

    HWND owner_{};
    HWND window_{};
    HWND name_edit_{};
    HBRUSH edit_brush_{};
    bool updating_edit_ = false;
    std::wstring directory_;
    std::wstring log_folder_;
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HostHardware host_;
    AppConfig config_;
    bool vm_running_ = false;
    bool saved_hint_ = false;
    bool copied_hint_ = false;
    bool confirm_reset_ = false;
    Page page_ = Page::Vm;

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
