#pragma once

#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class LogsView {
public:
    struct Callbacks {
        std::function<void()> on_back;
        std::function<void()> on_open_folder;
    };

    LogsView(HWND parent, unsigned dpi, std::wstring log_folder, Callbacks callbacks);
    ~LogsView();

    LogsView(const LogsView&) = delete;
    LogsView& operator=(const LogsView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void reload();

private:
    enum Ctrl {
        None = 0,
        Back,
        TabKapsel,
        TabQemu,
        TabFirmware,
        Refresh,
        Copy,
        OpenFolder,
    };

    struct HitBox {
        Ctrl id;
        RECT rect;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void load_active_file();
    void copy_all();
    void activate(Ctrl id);
    Ctrl hit_test(POINT pt) const;
    void paint();

    HWND window_{};
    std::wstring log_folder_;
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    int active_tab_ = 0; // 0=kapsel.log, 1=qemu.log, 2=firmware.log

    HFONT font_ui_{};
    HFONT font_mono_{};
    int line_h_ = 18;
    int scroll_line_ = 0;
    std::vector<std::wstring> lines_;
    std::wstring raw_text_;

    std::vector<HitBox> boxes_;
    Ctrl hover_ = None;
    Ctrl pressed_ = None;
};
