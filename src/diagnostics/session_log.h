#pragma once

#include <windows.h>
#include <string>
#include <string_view>

enum class LogLevel { Debug, Info, Warning, Error };

class SessionLog {
public:
    SessionLog(const std::wstring& folder, bool debug);
    ~SessionLog();
    SessionLog(const SessionLog&) = delete;
    SessionLog& operator=(const SessionLog&) = delete;

    bool available() const;
    void write(LogLevel level, std::string_view message) const;
    void failure(std::string_view message, DWORD error) const;

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool debug_;
};
