#pragma once

#include <windows.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class ScreenView {
public:
    struct Callbacks {
        std::function<void(bool, uint32_t, uint32_t)> on_key;
        std::function<void(uint8_t, uint16_t, uint16_t)> on_pointer;
        std::function<void()> on_ctrl_alt_del;
        std::function<void(int, int)> on_resolution;
    };

    ScreenView(HWND parent, unsigned dpi, Callbacks callbacks);
    ~ScreenView();

    ScreenView(const ScreenView&) = delete;
    ScreenView& operator=(const ScreenView&) = delete;

    HWND handle() const { return window_; }
    void set_dpi(unsigned dpi);
    void set_placeholder(std::wstring text);
    void update_frame(std::vector<uint32_t> pixels, int width, int height);
    void clear();
    int fb_width() const { return fb_w_; }
    int fb_height() const { return fb_h_; }

private:
    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT message, WPARAM wp, LPARAM lp);
    RECT fit_rect(const RECT& client) const;
    RECT cad_button_rect(const RECT& client) const;
    void send_mouse(LPARAM lp, uint8_t extra_mask = 0);
    void paint();

    HWND window_{};
    Callbacks callbacks_;
    unsigned dpi_ = 96;
    HFONT font_ui_{};

    std::vector<uint32_t> pixels_;
    int fb_w_ = 0;
    int fb_h_ = 0;
    uint8_t buttons_ = 0;
    bool cad_hover_ = false;
    std::wstring placeholder_;
};
