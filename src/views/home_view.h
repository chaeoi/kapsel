#pragma once

#include "app/theme.h"
#include "virtualization/boot_config.h"
#include "virtualization/vm_session.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class HomeView {
public:
    enum class Action {
        OpenSession,
        StartVm,
        StartIso,
        ShutdownVm,
        ForceStopVm,
        OpenSettings,
        OpenLogs,
        OpenFolder,
    };

    HomeView(HWND parent, unsigned dpi, std::function<void(Action)> on_action);
    ~HomeView();

    HomeView(const HomeView&) = delete;
    HomeView& operator=(const HomeView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void update(const std::wstring& directory, const BootConfig& config, const VmOptions& options,
                VmState state, bool recovery_available, const std::wstring& error_text);

private:
    struct MenuRow {
        Action action;
        theme::Icon icon;
        std::wstring label;
        std::wstring detail;
        bool accent = false;
        bool danger = false;
        bool enabled = true;
        RECT bounds{};
    };

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    void rebuild_fonts();
    void rebuild_rows();
    void compute_layout(const RECT& client);
    void paint();

    HWND window_{};
    std::function<void(Action)> on_action_;
    unsigned dpi_ = 96;
    HICON mark_{};
    HFONT font_brand_{};
    HFONT font_sub_{};
    HFONT font_row_{};
    HFONT font_small_{};

    std::wstring directory_;
    BootConfig config_;
    VmOptions options_;
    VmState state_ = VmState::Stopped;
    bool recovery_available_ = false;
    std::wstring error_text_;

    std::vector<MenuRow> rows_;
    RECT card_rect_{};
    RECT error_rect_{};
    int hover_row_ = -1;
    int pressed_row_ = -1;
};
