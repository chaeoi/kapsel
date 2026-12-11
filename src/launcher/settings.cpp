#include "settings.h"

#include "../../packaging/windows/resources.h"
#include <cwchar>

namespace {
const wchar_t section[] = L"virtualization";
struct Field {
    int control;
    const wchar_t* key;
    unsigned minimum;
    unsigned maximum;
    unsigned VmOptions::*member;
};
const Field fields[] = {
    {IDC_CPUS, L"cpus", 1, 64, &VmOptions::cpus},
    {IDC_MEMORY, L"memory_mib", 256, 262144, &VmOptions::memory_mib},
};

INT_PTR CALLBACK settings_dialog(HWND dialog, UINT message, WPARAM command, LPARAM context)
{
    if (message == WM_INITDIALOG) {
        auto* settings = reinterpret_cast<VmOptions*>(context);
        SetWindowLongPtrW(dialog, DWLP_USER, context);
        for (const auto& field : fields)
            SetDlgItemInt(dialog, field.control, settings->*field.member, FALSE);
        CheckDlgButton(dialog, IDC_WHPX, settings->whpx ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dialog, IDC_DEBUG_LOG, settings->debug ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(command) == IDOK) {
        auto* settings = reinterpret_cast<VmOptions*>(GetWindowLongPtrW(dialog, DWLP_USER));
        VmOptions options = *settings;
        for (const auto& field : fields) {
            wchar_t value[12]{};
            GetDlgItemTextW(dialog, field.control, value, 12);
            wchar_t* end = nullptr;
            const auto number = wcstoul(value, &end, 10);
            if (!value[0] || *end || number < field.minimum || number > field.maximum) {
                const auto text = L"请输入 " + std::to_wstring(field.minimum) +
                                  L" 至 " + std::to_wstring(field.maximum) + L" 之间的整数。";
                MessageBoxW(dialog, text.c_str(), L"虚拟机设置", MB_ICONWARNING | MB_OK);
                SetFocus(GetDlgItem(dialog, field.control));
                return TRUE;
            }
            options.*field.member = number;
        }
        *settings = options;
        settings->whpx = IsDlgButtonChecked(dialog, IDC_WHPX) == BST_CHECKED;
        settings->debug = IsDlgButtonChecked(dialog, IDC_DEBUG_LOG) == BST_CHECKED;
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(command) == IDCANCEL)) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
}

VmOptions read_settings(const std::wstring& directory)
{
    VmOptions settings;
    const auto path = directory + L"\\settings.ini";
    for (const auto& field : fields) {
        const auto number = GetPrivateProfileIntW(section, field.key,
            settings.*field.member, path.c_str());
        if (number >= field.minimum && number <= field.maximum)
            settings.*field.member = number;
    }
    settings.whpx = GetPrivateProfileIntW(section, L"whpx", 0, path.c_str()) == 1;
    settings.debug = GetPrivateProfileIntW(section, L"debug_log", 0, path.c_str()) == 1;
    return settings;
}

bool write_settings(const std::wstring& directory, const VmOptions& settings)
{
    const auto path = directory + L"\\settings.ini";
    for (const auto& field : fields) {
        const auto number = settings.*field.member;
        if (number < field.minimum || number > field.maximum) return false;
    }
    for (const auto& field : fields) {
        const auto value = std::to_wstring(settings.*field.member);
        if (!WritePrivateProfileStringW(section, field.key, value.c_str(), path.c_str()))
            return false;
    }
    return WritePrivateProfileStringW(section, L"whpx", settings.whpx ? L"1" : L"0", path.c_str()) &&
           WritePrivateProfileStringW(section, L"debug_log", settings.debug ? L"1" : L"0", path.c_str());
}

bool edit_settings(HWND owner, const std::wstring& directory, VmOptions& settings)
{
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SETTINGS), owner,
                          settings_dialog, reinterpret_cast<LPARAM>(&settings)) == IDOK &&
           write_settings(directory, settings);
}
