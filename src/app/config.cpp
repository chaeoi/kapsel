#include "config.h"

#include <algorithm>
#include <filesystem>

namespace {
constexpr wchar_t sec_vm[] = L"vm";
constexpr wchar_t sec_hw[] = L"hardware";
constexpr wchar_t sec_ui[] = L"terminal";

std::wstring config_file_path(const std::wstring& directory)
{
    return directory + L"\\data\\config.ini";
}

std::wstring read_string(const std::wstring& path, const wchar_t* section,
                         const wchar_t* key, const wchar_t* fallback)
{
    wchar_t buf[2048]{};
    GetPrivateProfileStringW(section, key, fallback, buf, 2048, path.c_str());
    return buf;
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

std::wstring resolve_media_path(const std::wstring& directory, const std::wstring& value)
{
    if (value.empty()) return {};
    const std::filesystem::path path(value);
    if (!path.is_absolute() && (path.has_root_name() || path.has_root_directory()))
        return {};
    auto result = (std::filesystem::path(directory) / path).lexically_normal();
    return result.make_preferred().native();
}

std::wstring portable_display_path(const std::wstring& directory, const std::wstring& file)
{
    if (file.empty()) return {};
    const std::filesystem::path path(file);
    const auto relative = path.lexically_relative(directory);
    if (relative.empty() || *relative.begin() == L"..") return file;
    return relative.generic_wstring();
}

std::wstring next_install_disk_path(const std::wstring& data_folder)
{
    const auto candidate = data_folder + L"\\system.qcow2";
    if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES)
        return candidate;
    for (unsigned index = 2; index < 1000; ++index) {
        const auto numbered = data_folder + L"\\system-" + std::to_wstring(index) + L".qcow2";
        if (GetFileAttributesW(numbered.c_str()) == INVALID_FILE_ATTRIBUTES)
            return numbered;
    }
    return data_folder + L"\\system-new.qcow2";
}

AppConfig read_config(const std::wstring& directory)
{
    AppConfig cfg;
    const auto path = config_file_path(directory);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return cfg;

    auto name = read_string(path, sec_vm, L"name", cfg.name.c_str());
    if (!name.empty() && name.size() <= 160) cfg.name = std::move(name);
    cfg.disk = read_string(path, sec_vm, L"disk", cfg.disk.c_str());
    cfg.seed = read_string(path, sec_vm, L"seed", cfg.seed.c_str());
    cfg.iso  = read_string(path, sec_vm, L"iso", L"");
    const auto disp = read_string(path, sec_vm, L"display", L"terminal");
    cfg.terminal = (disp != L"screen");
    const unsigned gib = GetPrivateProfileIntW(sec_vm, L"disk_gib", cfg.disk_gib, path.c_str());
    if (gib >= 1 && gib <= 2048) cfg.disk_gib = gib;

    const unsigned cpus = GetPrivateProfileIntW(sec_hw, L"cpus", cfg.cpus, path.c_str());
    if (cpus >= 1 && cpus <= 64) cfg.cpus = cpus;
    const unsigned mem = GetPrivateProfileIntW(sec_hw, L"memory_mib", cfg.memory_mib, path.c_str());
    if (mem >= 256 && mem <= 262144) cfg.memory_mib = mem;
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

    const std::wstring disk_rel = portable_display_path(directory, resolve_media_path(directory, config.disk));
    const std::wstring seed_rel = portable_display_path(directory, resolve_media_path(directory, config.seed));
    const std::wstring iso_rel  = portable_display_path(directory, resolve_media_path(directory, config.iso));
    const auto gib  = std::to_wstring(std::clamp(config.disk_gib, 1u, 2048u));
    const auto cpus = std::to_wstring(std::clamp(config.cpus, 1u, 64u));
    const auto mem  = std::to_wstring(std::clamp(config.memory_mib, 256u, 262144u));
    const auto font = std::to_wstring(std::clamp(config.font_size, 8u, 24u));

    return WritePrivateProfileStringW(sec_vm, L"name", config.name.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_vm, L"disk", disk_rel.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_vm, L"seed", seed_rel.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_vm, L"iso", iso_rel.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_vm, L"display", config.terminal ? L"terminal" : L"screen", path.c_str()) &&
           WritePrivateProfileStringW(sec_vm, L"disk_gib", gib.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"cpus", cpus.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"memory_mib", mem.c_str(), path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"whpx", config.whpx ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(sec_hw, L"debug_log", config.debug ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(sec_ui, L"font_size", font.c_str(), path.c_str());
}

bool save_installed_disk(const std::wstring& directory, const std::wstring& disk_path)
{
    AppConfig cfg = read_config(directory);
    cfg.disk = portable_display_path(directory, disk_path);
    cfg.terminal = false;
    return write_config(directory, cfg);
}
