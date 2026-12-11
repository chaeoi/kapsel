#include "launcher_window.h"
#include "virtualization/boot_config.h"

#include <shellapi.h>
#include <cwchar>
#include <string_view>

#include <cstdint>
#include <cwctype>
#include <vector>

namespace {
bool write_stdout(const std::string& value)
{
    DWORD written = 0;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), value.data(),
                     static_cast<DWORD>(value.size()), &written, nullptr) && written == value.size();
}

int settings_command(const std::wstring& directory, int argc, wchar_t** argv)
{
    if (argc == 2 && std::wstring_view(argv[1]) == L"--settings-get") {
        const auto settings = read_settings(directory);
        const auto result = std::to_string(settings.cpus) + " " + std::to_string(settings.memory_mib) +
            " " + std::to_string(settings.whpx) + " " + std::to_string(settings.debug) + "\n";
        return write_stdout(result) ? 0 : 1;
    }
    if (argc != 6 || std::wstring_view(argv[1]) != L"--settings-set") return 2;
    unsigned values[4]{};
    for (unsigned i = 0; i < 4; ++i) {
        wchar_t* end = nullptr;
        const auto value = wcstoul(argv[i + 2], &end, 10);
        if (end == argv[i + 2] || *end) return 2;
        values[i] = value;
    }
    if (values[2] > 1 || values[3] > 1) return 2;
    return write_settings(directory, {values[0], values[1], values[2] != 0, values[3] != 0}) ? 0 : 1;
}

bool start_tabby(const std::wstring& directory)
{
    const auto tabby = directory + L"\\runtime\\tabby";
    const auto data = tabby + L"\\data";
    const auto config = data + L"\\config.yaml";
    if (!CreateDirectoryW(data.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    if (!CopyFileW((tabby + L"\\kapsel-defaults.yml").c_str(), config.c_str(), TRUE) &&
        GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;

    SetEnvironmentVariableW(L"TABBY_CONFIG_DIRECTORY", data.c_str());
    SetEnvironmentVariableW(L"TABBY_DEV", nullptr);
    SetEnvironmentVariableW(L"TABBY_PLUGINS", nullptr);
    SetEnvironmentVariableW(L"NODE_PATH", nullptr);
    const auto program = tabby + L"\\Tabby.exe";
    std::wstring arguments = L'"' + program + L'"';
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), arguments.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, directory.c_str(), &startup, &process))
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    std::vector<wchar_t> path(32768);
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return 1;
    std::wstring directory(path.data(), length);
    directory.resize(directory.find_last_of(L'\\'));

    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    const std::wstring_view command = argc > 1 ? argv[1] : L"";
    if (command == L"--settings-get" || command == L"--settings-set") {
        const int result = settings_command(directory, argc, argv);
        LocalFree(argv);
        return result;
    }
    std::wstring console;
    if (command == L"--console" && argc == 3 && wcslen(argv[2]) == 32 &&
        wcsspn(argv[2], L"0123456789abcdef") == 32)
        console = L"kapsel-console-" + std::wstring(argv[2]);
    LocalFree(argv);
    if (argc > 1 && console.empty()) return 2;

    if (console.empty()) {
        BootConfig boot;
        std::wstring error;
        if (read_boot_config(directory, boot, error) && boot.terminal && !boot.disk.empty()) {
            if (start_tabby(directory)) return 0;
            MessageBoxW(nullptr, L"无法启动 Tabby。请检查 runtime\\tabby 目录是否完整。",
                        L"Kapsel", MB_OK | MB_ICONERROR);
            return 1;
        }
    }

    uint64_t identity = 14695981039346656037ULL;
    for (const auto character : directory) {
        identity ^= std::towlower(character);
        identity *= 1099511628211ULL;
    }
    const auto name = L"Kapsel.Launcher." + std::to_wstring(identity);
    const HANDLE instance_lock = CreateMutexW(nullptr, FALSE, (L"Local\\" + name).c_str());
    if (!instance_lock) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!console.empty()) {
            CloseHandle(instance_lock);
            return 2;
        }
        for (int attempt = 0; attempt < 40; ++attempt) {
            if (HWND existing = FindWindowW(name.c_str(), nullptr)) {
                DWORD process = 0;
                GetWindowThreadProcessId(existing, &process);
                if (process) AllowSetForegroundWindow(process);
                PostMessageW(existing, ACTIVATE_SESSION, 0, 0);
                break;
            }
            Sleep(25);
        }
        CloseHandle(instance_lock);
        return 0;
    }

    LauncherWindow window(std::move(directory), std::move(console));
    int result = 1;
    if (window.create(instance, name.c_str())) {
        result = window.run();
    } else {
        MessageBoxW(nullptr, L"无法创建 Kapsel 的管理窗口。", L"Kapsel", MB_OK | MB_ICONERROR);
    }
    CloseHandle(instance_lock);
    return result;
}
