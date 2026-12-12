#pragma once

#include "app/settings.h"
#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class SettingsWindow {
public:
    enum class Page { Hardware = 0, Terminal = 1, Logs = 2 };

    struct Callbacks {
        std::function<void()> on_closed;
        std::function<void(const VmOptions&)> on_change;
        std::function<void()> on_open_config;
        std::function<void()> on_open_folder;
        std::function<void()> on_open_logs_folder;
        std::function<void()> on_start_iso;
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
    void set_state(const VmOptions& options, bool vm_running, bool iso_available,
                   const std::wstring& summary = {});

private:
    enum Ctrl {
        None = 0,
        BtnClose,
        NavHardware,
        NavTerminal,
        NavLogs,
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
        OpenConfig,
        OpenFolder,
        StartIso,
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
    void load_log_file();
    void copy_logs();
    void activate(Ctrl id);
    Ctrl hit_test(POINT pt) const;
    void paint();
    void paint_hardware(HDC dc, const RECT& pane);
    void paint_terminal(HDC dc, const RECT& pane);
    void paint_logs(HDC dc, const RECT& pane);

    HWND owner_{};
    HWND window_{};
    std::wstring log_folder_;
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HostHardware host_;
    VmOptions options_;
    bool vm_running_ = false;
    bool iso_available_ = false;
    bool saved_hint_ = false;
    bool copied_hint_ = false;
    std::wstring summary_;
    Page page_ = Page::Hardware;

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
