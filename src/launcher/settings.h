#pragma once

#include "virtualization/vm_session.h"

VmOptions read_settings(const std::wstring& directory);
bool write_settings(const std::wstring& directory, const VmOptions& settings);
bool edit_settings(HWND owner, const std::wstring& directory, VmOptions& settings);
