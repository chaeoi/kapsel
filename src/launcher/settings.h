#pragma once

#include "virtualization/vm_session.h"

VmOptions read_settings(const std::wstring& directory);
bool edit_settings(HWND owner, const std::wstring& directory, VmOptions& settings);
