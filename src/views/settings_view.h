#pragma once

#include "app/settings.h"
#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class SettingsView {
public:
    struct Callbacks {
        std::function<void()> on_back;
        std::function<void(const VmOptions&)> on_change;
        std::function<void()> on_open_config;
    };

    SettingsView(HWND parent, unsigned dpi, Callbacks callbacks);
    ~SettingsView();

    SettingsView(const SettingsView&) = delete;
    SettingsView& operator=(const SettingsView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void set_state(const VmOptions& options, bool vm_running);

private:
    enum ControlId {
        CtrlNone = 0,
        CtrlBack,
        CtrlCpuMinus,
        CtrlCpuPlus,
        CtrlMem512,
        CtrlMem1024,
        CtrlMem2048,
        CtrlMem4096,
        CtrlMemMinus,
        CtrlMemPlus,
        CtrlWhpxToggle,
        CtrlFontMinus,
        CtrlFontPlus,
        CtrlDebugToggle,
        CtrlOpenConfig,
    };

    struct HitBox {
        ControlId id;
        RECT rect;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void paint();
    void activate(ControlId id);
    ControlId hit_test(POINT pt) const;

    HWND window_{};
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HostHardware host_;
    VmOptions options_;
    bool vm_running_ = false;
    bool saved_hint_ = false;
    int scroll_y_ = 0;
    int content_h_ = 0;

    HFONT font_h1_{};
    HFONT font_sec_{};
    HFONT font_label_{};
    HFONT font_desc_{};
    HFONT font_val_{};

    std::vector<HitBox> boxes_;
    ControlId hover_ = CtrlNone;
    ControlId pressed_ = CtrlNone;
};
