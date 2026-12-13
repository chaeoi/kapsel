#pragma once

#include <windows.h>
#include <string>

struct HostHardware {
    unsigned logical_cpus = 1;
    unsigned memory_mib = 2048;
};

struct AppConfig {
    std::wstring name = L"Debian 13";
    std::wstring disk = L"data/system.qcow2";
    std::wstring seed = L"images/debian.qcow2";
    std::wstring iso;
    unsigned disk_gib = 16;
    bool terminal = true;

    unsigned cpus = 1;
    unsigned memory_mib = 512;
    bool whpx = false;
    bool debug = false;
    unsigned font_size = 11;
};

HostHardware detect_host_hardware();
AppConfig read_config(const std::wstring& directory);
bool write_config(const std::wstring& directory, const AppConfig& config);
bool save_installed_disk(const std::wstring& directory, const std::wstring& disk_path);

std::wstring resolve_media_path(const std::wstring& directory, const std::wstring& value);
std::wstring portable_display_path(const std::wstring& directory, const std::wstring& file);
std::wstring next_install_disk_path(const std::wstring& data_folder);
std::string utf8(const std::wstring& value);
std::wstring utf16(const std::string& value);
