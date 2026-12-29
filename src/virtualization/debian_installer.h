#pragma once

#include <windows.h>
#include <string>

enum class InstallPhase { Checking, Kernel, Initrd, Network, Partitioning, Base, Packages, Finishing };

DWORD prepare_installer(const std::wstring& directory, const std::wstring& staging,
                        HWND window, HANDLE cancel);
DWORD wait_for_installer(HANDLE process, HWND window, HANDLE cancel,
                         const std::wstring& log, const std::wstring& marker,
                         std::wstring* failure = nullptr);
