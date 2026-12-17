#pragma once

#include "app/config.h"

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <string>

enum class VmState { Preparing, Reinstalling, Starting, Running, Stopped };

inline constexpr UINT VM_STATE_MESSAGE = WM_APP + 1;
inline constexpr UINT VM_CONSOLE_OUTPUT = WM_APP + 2;
inline constexpr UINT VM_INSTALL_PROGRESS = WM_APP + 3;
inline constexpr UINT KAPSEL_ACTIVATE_WINDOW = WM_APP + 5;

class VmSession {
public:
    VmSession(HWND window, const std::wstring& directory);
    ~VmSession();

    bool start(AppConfig config, uint16_t cols, uint16_t rows, bool reinstall);
    void stop();
    void send_console_input(const char* bytes, size_t length);
    void resize_console(uint16_t cols, uint16_t rows);
    bool take_console_output(std::string& out);

    std::wstring log_folder() const;
    std::wstring failure() const;

    VmSession(const VmSession&) = delete;
    VmSession& operator=(const VmSession&) = delete;

private:
    static DWORD WINAPI worker_entry(void* context);
    DWORD worker();
    void state(VmState value, LPARAM detail = 0);
    void report_failure(std::wstring message, DWORD error);
    void enqueue_console_output(const char* bytes, size_t length);

    const HWND window_;
    const std::wstring directory_;
    mutable SRWLOCK failure_lock_ = SRWLOCK_INIT;
    std::wstring failure_;

    SRWLOCK output_lock_ = SRWLOCK_INIT;
    std::string output_buffer_;
    bool output_notified_ = false;

    SRWLOCK input_lock_ = SRWLOCK_INIT;
    std::string input_buffer_;
    std::atomic<uint32_t> console_size_{(80u << 16) | 24u};

    AppConfig config_;
    bool reinstall_ = false;
    HANDLE thread_ = nullptr;
    HANDLE resize_event_ = nullptr;
    HANDLE input_event_ = nullptr;
    HANDLE abort_ = nullptr;
};
