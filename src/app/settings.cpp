#include "settings.h"

#include <algorithm>

namespace {
constexpr wchar_t section[] = L"virtualization";
constexpr wchar_t terminal_section[] = L"terminal";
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

VmOptions read_settings(const std::wstring& directory)
{
    VmOptions settings;
    const auto path = directory + L"\\settings.ini";
    const unsigned cpus = GetPrivateProfileIntW(section, L"cpus", settings.cpus, path.c_str());
    if (cpus >= 1 && cpus <= 64) settings.cpus = cpus;
    const unsigned mem = GetPrivateProfileIntW(section, L"memory_mib", settings.memory_mib, path.c_str());
    if (mem >= 256 && mem <= 262144) settings.memory_mib = mem;
    settings.whpx = GetPrivateProfileIntW(section, L"whpx", 0, path.c_str()) == 1;
    settings.debug = GetPrivateProfileIntW(section, L"debug_log", 0, path.c_str()) == 1;
    const unsigned font = GetPrivateProfileIntW(terminal_section, L"font_size", settings.font_size, path.c_str());
    if (font >= 8 && font <= 24) settings.font_size = font;
    return settings;
}

bool write_settings(const std::wstring& directory, const VmOptions& settings)
{
    const auto path = directory + L"\\settings.ini";
    const auto cpus = std::to_wstring(std::clamp(settings.cpus, 1u, 64u));
    const auto mem = std::to_wstring(std::clamp(settings.memory_mib, 256u, 262144u));
    const auto font = std::to_wstring(std::clamp(settings.font_size, 8u, 24u));
    return WritePrivateProfileStringW(section, L"cpus", cpus.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(section, L"memory_mib", mem.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(section, L"whpx", settings.whpx ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(section, L"debug_log", settings.debug ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(terminal_section, L"font_size", font.c_str(), path.c_str());
}
