#pragma once

#include <string>

struct BootConfig {
    std::wstring name = L"虚拟机";
    std::wstring disk;
    std::wstring seed;
    std::wstring iso;
    std::string source;
    unsigned disk_gib = 16;
    bool terminal = false;
};

bool read_boot_config(const std::wstring& directory, BootConfig& config, std::wstring& error);
bool save_installed_disk(const std::wstring& directory, const BootConfig& config,
                         const std::wstring& temporary_name);
std::wstring next_install_disk_path(const std::wstring& data_folder);
std::wstring portable_display_path(const std::wstring& directory, const std::wstring& file);
std::string utf8(const std::wstring& value);
std::wstring utf16(const std::string& value);
