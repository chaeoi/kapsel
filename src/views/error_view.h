#pragma once

#include "app/theme.h"

#include <windows.h>
#include <functional>
#include <string>
#include <vector>

class ErrorView {
public:
    enum class Action {
        StartVm,
        OpenSettings,
        OpenLogs,
        OpenFolder,
    };

    ErrorView(HWND parent, unsigned dpi, std::function<void(Action)> on_action);
    ~ErrorView();

    ErrorView(const ErrorView&) = delete;
    ErrorView& operator=(const ErrorView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void update(const std::wstring& error_text, bool installing);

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
    HFONT font_title_{};
    HFONT font_sub_{};
    HFONT font_btn_{};
    HFONT font_link_{};

    std::wstring error_text_;
    bool installing_ = false;

    std::vector<HitItem> items_;
    int hover_ = -1;
    int pressed_ = -1;
};
