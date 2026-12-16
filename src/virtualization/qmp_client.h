#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

HANDLE connect_vm_pipe(const std::wstring& name, HANDLE process, HANDLE cancel);
bool initialize_qmp(HANDLE pipe, HANDLE cancel);
bool quit_qemu(HANDLE pipe, HANDLE process);
bool resize_console(HANDLE pipe, HANDLE cancel, uint32_t size);
