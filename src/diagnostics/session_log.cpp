#include "session_log.h"

#include <cstdio>

SessionLog::SessionLog(const std::wstring& folder, bool debug) : debug_(debug)
{
    const auto path = folder + L"\\kapsel.log";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        (info.nFileSizeHigh || info.nFileSizeLow >= 1024 * 1024)) {
        const auto previous = folder + L"\\kapsel.previous.log";
        MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    file_ = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

SessionLog::~SessionLog()
{
    if (available()) CloseHandle(file_);
}

bool SessionLog::available() const
{
    return file_ != INVALID_HANDLE_VALUE;
}

void SessionLog::write(LogLevel level, std::string_view message) const
{
    if (!available() || (level == LogLevel::Debug && !debug_)) return;
    constexpr const char* levels[] = {"DEBUG", "INFO", "WARN", "ERROR"};
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    char prefix[80];
    std::snprintf(prefix, sizeof(prefix), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ [%s] ",
                  utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                  utc.wMilliseconds, levels[static_cast<unsigned>(level)]);
    std::string line(prefix);
    line.append(message);
    line += "\r\n";
    DWORD written;
    WriteFile(file_, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

void SessionLog::failure(std::string_view message, DWORD error) const
{
    write(LogLevel::Error, std::string(message) + " (code=" + std::to_string(error) + ")");
}
