#pragma once

#include "virtualization/vm_session.h"

struct HostHardware {
    unsigned logical_cpus = 1;
    unsigned memory_mib = 2048;
};

HostHardware detect_host_hardware();
VmOptions read_settings(const std::wstring& directory);
bool write_settings(const std::wstring& directory, const VmOptions& settings);
