#pragma once

#include "app/theme.h"
#include "virtualization/boot_config.h"
#include "virtualization/vm_session.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class EmptyView {
public:
    enum class Action {
        StartVm,
        StartIso,
        OpenSettings,
        OpenLogs,
        OpenFolder,
        BackgroundClick,
    };

    EmptyView(HWND parent, unsigned dpi, std::function<void(Action)> on_action);
    ~EmptyView();

    EmptyView(const EmptyView&) = delete;
    EmptyView& operator=(const EmptyView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void update(const std::wstring& directory, const BootConfig& config, const VmOptions& options,
                bool recovery_available, const std::wstring& error_text);

private:
    struct HitItem {
        Action action;
        RECT rect;
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void paint();
    int hit_test(POINT pt) const;

    HWND window_{};
    std::function<void(Action)> on_action_;
    unsigned dpi_ = 96;
    HICON mark_{};
    HFONT font_title_{};
    HFONT font_sub_{};
    HFONT font_btn_{};
    HFONT font_link_{};

    std::wstring directory_;
    BootConfig config_;
    VmOptions options_;
    bool recovery_available_ = false;
    std::wstring error_text_;

    std::vector<HitItem> items_;
    int hover_ = -1;
    int pressed_ = -1;
};
