#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

HANDLE connect_vm_pipe(const std::wstring& name, HANDLE process, HANDLE cancel);
bool write_vm_pipe(HANDLE pipe, HANDLE cancel, const char* bytes, DWORD length);
bool initialize_qmp(HANDLE pipe, HANDLE cancel);
bool request_powerdown(HANDLE pipe, HANDLE cancel);
bool request_reset(HANDLE pipe, HANDLE cancel);
bool resize_console(HANDLE pipe, HANDLE cancel, uint32_t size);
bool send_ctrl_alt_del(HANDLE pipe, HANDLE cancel);
