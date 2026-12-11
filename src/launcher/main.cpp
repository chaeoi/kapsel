#include "launcher_window.h"

#include <cstdint>
#include <cwctype>
#include <vector>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    std::vector<wchar_t> path(32768);
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return 1;
    std::wstring directory(path.data(), length);
    directory.resize(directory.find_last_of(L'\\'));

    uint64_t identity = 14695981039346656037ULL;
    for (const auto character : directory) {
        identity ^= std::towlower(character);
        identity *= 1099511628211ULL;
    }
    const auto name = L"Kapsel.Launcher." + std::to_wstring(identity);
    const HANDLE instance_lock = CreateMutexW(nullptr, FALSE, (L"Local\\" + name).c_str());
    if (!instance_lock) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (HWND existing = FindWindowW(name.c_str(), nullptr)) {
                DWORD process = 0;
                GetWindowThreadProcessId(existing, &process);
                if (process) AllowSetForegroundWindow(process);
                PostMessageW(existing, KAPSEL_ACTIVATE_SESSION, 0, 0);
                break;
            }
            Sleep(25);
        }
        CloseHandle(instance_lock);
        return 0;
    }

    LauncherWindow window(std::move(directory));
    int result = 1;
    if (window.create(instance, name.c_str())) {
        result = window.run();
    } else {
        MessageBoxW(nullptr, L"无法创建 Kapsel 的管理窗口。", L"Kapsel", MB_OK | MB_ICONERROR);
    }
    CloseHandle(instance_lock);
    return result;
}
