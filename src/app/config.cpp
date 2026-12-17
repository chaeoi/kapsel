#include "config.h"

#include <algorithm>

namespace {
constexpr wchar_t sec_hw[] = L"hardware";
constexpr wchar_t sec_ui[] = L"terminal";

std::wstring config_file_path(const std::wstring& directory)
{
    return directory + L"\\data\\config.ini";
}

}

HostHardware detect_host_hardware()
{
    HostHardware hw{};
    SYSTEM_INFO sys{};
    GetSystemInfo(&sys);
    hw.logical_cpus = std::clamp<unsigned>(sys.dwNumberOfProcessors, 1, 64);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const auto mib = mem.ullTotalPhys / (1024ULL * 1024ULL);
        hw.memory_mib = static_cast<unsigned>(std::clamp<unsigned long long>(mib, 512, 262144));
    }
    return hw;
}

std::string utf8(const std::wstring& value)
{
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                        static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring utf16(const std::string& value)
{
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (!size) return {};
    std::wstring result(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(),
                        static_cast<int>(value.size()), result.data(), size);
    return result;
}

AppConfig read_config(const std::wstring& directory)
{
    AppConfig cfg;
    const auto path = config_file_path(directory);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return cfg;

    const unsigned cpus = GetPrivateProfileIntW(sec_hw, L"cpus", cfg.cpus, path.c_str());
    if (cpus >= 1 && cpus <= 64) cfg.cpus = cpus;
    const unsigned mem = GetPrivateProfileIntW(sec_hw, L"memory_mib", cfg.memory_mib, path.c_str());
    if (mem >= 256 && mem <= 262144) cfg.memory_mib = mem;
    const unsigned disk = GetPrivateProfileIntW(sec_hw, L"disk_gib", cfg.disk_gib, path.c_str());
    if (disk >= kMinDiskGib && disk <= kMaxDiskGib) cfg.disk_gib = disk;
    cfg.whpx = GetPrivateProfileIntW(sec_hw, L"whpx", 0, path.c_str()) == 1;
    cfg.debug = GetPrivateProfileIntW(sec_hw, L"debug_log", 0, path.c_str()) == 1;

    const unsigned font = GetPrivateProfileIntW(sec_ui, L"font_size", cfg.font_size, path.c_str());
    if (font >= 8 && font <= 24) cfg.font_size = font;
    return cfg;
}

bool write_config(const std::wstring& directory, const AppConfig& config)
{
    const auto data_dir = directory + L"\\data";
    CreateDirectoryW(data_dir.c_str(), nullptr);
    const auto path = config_file_path(directory);

    const auto cpus = std::to_wstring(std::clamp(config.cpus, 1u, 64u));
    const auto mem  = std::to_wstring(std::clamp(config.memory_mib, 256u, 262144u));
    const auto disk = std::to_wstring(std::clamp(config.disk_gib, kMinDiskGib, kMaxDiskGib));
    const auto font = std::to_wstring(std::clamp(config.font_size, 8u, 24u));

    return WritePrivateProfileStringW(sec_hw, L"cpus", cpus.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"memory_mib", mem.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"disk_gib", disk.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"whpx", config.whpx ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"debug_log", config.debug ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(sec_ui, L"font_size", font.c_str(), path.c_str());
}
