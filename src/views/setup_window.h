#pragma once

#include "app/config.h"
#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class SetupWindow {
public:
    enum class Mode { Initial, Reinstall };

    struct Callbacks {
        std::function<void(const AppConfig&)> on_confirm;
        std::function<void()> on_cancel;
    };

    SetupWindow(HWND owner, unsigned dpi, Callbacks callbacks);
    ~SetupWindow();

    SetupWindow(const SetupWindow&) = delete;
    SetupWindow& operator=(const SetupWindow&) = delete;

    void show(Mode mode, const AppConfig& config);
    void hide();
    HWND handle() const { return window_; }
    bool visible() const { return window_ && IsWindowVisible(window_); }
    void set_dpi(unsigned dpi);

private:
    enum Ctrl {
        None = 0,
        BtnClose,
        CpuMinus,
        CpuPlus,
        MemMinus,
        MemPlus,
        DiskMinus,
        DiskPlus,
        WhpxToggle,
        Cancel,
        Confirm,
    };

    struct HitBox {
        Ctrl id;
        RECT rect;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void center_over_owner();
    void request_cancel();
    void request_confirm();
    void activate(Ctrl id);
    Ctrl hit_test(POINT pt) const;
    void paint();

    HWND owner_{};
    HWND window_{};
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HostHardware host_;
    Mode mode_ = Mode::Initial;
    AppConfig config_;

    HFONT font_title_{};
    HFONT font_h2_{};
    HFONT font_label_{};
    HFONT font_desc_{};
    HFONT font_val_{};

    std::vector<HitBox> boxes_;
    Ctrl hover_ = None;
    Ctrl pressed_ = None;
    Ctrl focus_ = None;
    bool keyboard_focus_ = false;
};
