#include "app_window.h"
#include "theme.h"

#include <cstdint>
#include <cwctype>
#include <vector>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_cmd)
{
    std::vector<wchar_t> path(32768);
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return 1;
    std::wstring directory(path.data(), length);
    const size_t sep = directory.find_last_of(L'\\');
    if (sep == std::wstring::npos) return 1;
    directory.resize(sep);

    uint64_t identity = 14695981039346656037ULL;
    for (const auto character : directory) {
        identity ^= std::towlower(character);
        identity *= 1099511628211ULL;
    }
    const auto window_class = L"Kapsel.Window." + std::to_wstring(identity);
    const HANDLE instance_lock = CreateMutexW(nullptr, FALSE, (L"Local\\" + window_class).c_str());
    if (!instance_lock) return 1;

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (HWND existing = FindWindowW(window_class.c_str(), nullptr)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(existing, &pid);
                if (pid) AllowSetForegroundWindow(pid);
                PostMessageW(existing, KAPSEL_ACTIVATE_WINDOW, 0, 0);
                break;
            }
            Sleep(25);
        }
        CloseHandle(instance_lock);
        return 0;
    }

    theme::init_graphics();
    int result = 1;
    {
        AppWindow window(std::move(directory));
        if (window.create(instance, window_class.c_str(), show_cmd)) {
            result = window.run();
        } else {
            MessageBoxW(nullptr, L"无法创建 Kapsel 主窗口。", L"Kapsel", MB_OK | MB_ICONERROR);
        }
    }
    theme::shutdown_graphics();
    CloseHandle(instance_lock);
    return result;
}
