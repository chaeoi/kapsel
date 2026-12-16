#pragma once

#include <windows.h>
#include <string>

struct HostHardware {
    unsigned logical_cpus = 1;
    unsigned memory_mib = 2048;
};

struct AppConfig {
    unsigned cpus = 1;
    unsigned memory_mib = 512;
    bool whpx = false;
    bool debug = false;
    unsigned font_size = 11;
};

HostHardware detect_host_hardware();
AppConfig read_config(const std::wstring& directory);
bool write_config(const std::wstring& directory, const AppConfig& config);
std::string utf8(const std::wstring& value);
std::wstring utf16(const std::string& value);
