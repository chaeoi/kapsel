#pragma once

#include <windows.h>
#include <string>

enum class VmState { Preparing, Starting, Running, Stopping, StopTimeout, Stopped };

struct VmOptions {
    unsigned cpus = 1;
    unsigned memory_mib = 512;
    bool whpx = false;
    bool debug = false;
};

inline constexpr UINT VM_MESSAGE = WM_APP + 1;
inline constexpr UINT VM_CONFIG_NOTICE = WM_APP + 6;

class VmSession {
public:
    VmSession(HWND window, const std::wstring& directory);
    ~VmSession();
    bool start(VmOptions options, bool recover, const std::wstring& console);
    void shutdown(bool force);
    bool active() const;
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

    const HWND window_;
    const std::wstring directory_;
    mutable SRWLOCK failure_lock_ = SRWLOCK_INIT;
    std::wstring failure_;
    bool offer_iso_ = false;
    VmOptions options_;
    bool recover_ = false;
    std::wstring console_;
    HANDLE thread_ = nullptr;
    HANDLE command_ = nullptr;
    HANDLE abort_ = nullptr;
};
