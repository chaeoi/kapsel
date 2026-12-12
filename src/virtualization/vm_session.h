#pragma once

#include "vnc_client.h"

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

enum class VmState { Preparing, Starting, Running, Stopping, StopTimeout, Stopped };

struct VmOptions {
    unsigned cpus = 1;
    unsigned memory_mib = 512;
    bool whpx = false;
    bool debug = false;
    unsigned font_size = 11;
};

inline constexpr UINT VM_STATE_MESSAGE = WM_APP + 1;
inline constexpr UINT VM_CONSOLE_OUTPUT = WM_APP + 2;
inline constexpr UINT VM_SCREEN_FRAME = WM_APP + 3;
inline constexpr UINT VM_CONFIG_NOTICE = WM_APP + 4;
inline constexpr UINT KAPSEL_ACTIVATE_WINDOW = WM_APP + 5;

class VmSession {
public:
    VmSession(HWND window, const std::wstring& directory);
    ~VmSession();

    bool start(VmOptions options, uint16_t cols, uint16_t rows, bool recover = false);
    void shutdown(bool force);
    void reset_vm();
    void send_console_input(const char* bytes, size_t length);
    void resize_console(uint16_t cols, uint16_t rows);
    void send_screen_key(bool down, uint32_t keysym, uint32_t xt_keycode);
    void send_screen_pointer(uint8_t button_mask, uint16_t x, uint16_t y);
    void send_ctrl_alt_del();

    bool take_console_output(std::string& out);
    bool screen_snapshot(std::vector<uint32_t>& pixels, int& width, int& height) const;

    bool active() const;
    bool is_terminal() const { return terminal_.load(); }
    std::wstring log_folder() const;
    std::wstring failure() const;
    bool can_recover() const;

    VmSession(const VmSession&) = delete;
    VmSession& operator=(const VmSession&) = delete;

private:
    static DWORD WINAPI worker_entry(void* context);
    DWORD worker();
    void state(VmState value, LPARAM detail = 0);
    void report_failure(std::wstring message, DWORD error, bool offer_iso = false);
    void enqueue_console_output(const char* bytes, size_t length);
    void notify_screen_frame();

    const HWND window_;
    const std::wstring directory_;
    mutable SRWLOCK failure_lock_ = SRWLOCK_INIT;
    std::wstring failure_;
    bool offer_iso_ = false;

    mutable SRWLOCK output_lock_ = SRWLOCK_INIT;
    std::string output_buffer_;
    bool output_notified_ = false;

    mutable SRWLOCK input_lock_ = SRWLOCK_INIT;
    std::string input_buffer_;

    std::atomic<bool> screen_notified_{false};
    std::atomic<bool> terminal_{true};
    std::atomic<uint32_t> console_size_{(80u << 16) | 24u};
    std::atomic<bool> cad_pending_{false};
    std::atomic<bool> reset_pending_{false};

    VmOptions options_;
    bool recover_ = false;
    HANDLE thread_ = nullptr;
    HANDLE command_ = nullptr;
    HANDLE resize_event_ = nullptr;
    HANDLE input_event_ = nullptr;
    HANDLE abort_ = nullptr;
    VncClient vnc_;
};
