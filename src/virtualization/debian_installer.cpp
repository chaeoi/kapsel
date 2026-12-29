#include "debian_installer.h"
#include "vm_session.h"

#include <bcrypt.h>
#include <winhttp.h>
#include <memory>
#include <vector>

namespace {
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
using File = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr wchar_t base[] = L"/debian/dists/trixie/main/installer-amd64/current/images/";

void progress(HWND window, InstallPhase phase, DWORD detail = 0)
{
    PostMessageW(window, VM_INSTALL_PROGRESS, static_cast<WPARAM>(phase), detail);
}

DWORD download(HINTERNET connection, const std::wstring& path, size_t limit,
               std::vector<unsigned char>& bytes, HWND window, HANDLE cancel, InstallPhase phase)
{
    progress(window, phase);
    Internet request(WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, nullptr,
                                        nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    if (!request) return GetLastError();
    if (!WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return GetLastError();
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             nullptr, &status, &size, nullptr)) return GetLastError();
    if (status != 200) return ERROR_WINHTTP_INVALID_SERVER_RESPONSE;

    unsigned char buffer[64 * 1024];
    while (WaitForSingleObject(cancel, 0) == WAIT_TIMEOUT) {
        DWORD count = 0;
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &count)) return GetLastError();
        if (!count) return bytes.empty() ? ERROR_HANDLE_EOF : ERROR_SUCCESS;
        if (bytes.size() + count > limit) return ERROR_BAD_LENGTH;
        const auto previous = bytes.size() >> 20;
        bytes.insert(bytes.end(), buffer, buffer + count);
        if (previous != bytes.size() >> 20) progress(window, phase, static_cast<DWORD>(previous + 1));
    }
    return ERROR_CANCELLED;
}

bool verified(std::vector<unsigned char>& bytes, const std::string& sums, const std::string& name)
{
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    unsigned char hash[32];
    BCRYPT_HASH_HANDLE handle{};
    const bool success = BCryptCreateHash(alg, &handle, nullptr, 0, nullptr, 0, 0) >= 0 &&
        BCryptHashData(handle, bytes.data(), static_cast<ULONG>(bytes.size()), 0) >= 0 &&
        BCryptFinishHash(handle, hash, sizeof(hash), 0) >= 0;
    if (handle) BCryptDestroyHash(handle);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!success) return false;
    const char hex[] = "0123456789abcdef";
    std::string digest;
    for (auto byte : hash) {
        digest += hex[byte >> 4];
        digest += hex[byte & 15];
    }
    return sums.find("\n" + digest + "  ./" + name + "\n") != std::string::npos;
}

DWORD append_setup(const std::wstring& directory, std::vector<unsigned char>& bytes)
{
    File setup(CreateFileW((directory + L"\\runtime\\setup.cpio").c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr), CloseHandle);
    if (setup.get() == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD length = GetFileSize(setup.get(), nullptr);
    if (!length || length > 1024 * 1024) return ERROR_BAD_FORMAT;
    // Linux expects the following uncompressed newc archive on a four-byte boundary.
    const size_t start = (bytes.size() + 3) & ~size_t(3);
    bytes.resize(start + length, 0);
    DWORD read = 0;
    if (!ReadFile(setup.get(), bytes.data() + start, length, &read, nullptr)) return GetLastError();
    return read == length ? ERROR_SUCCESS : ERROR_HANDLE_EOF;
}

std::string tail(const std::wstring& path)
{
    File file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr), CloseHandle);
    if (file.get() == INVALID_HANDLE_VALUE) return {};
    char buffer[8192];
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file.get(), &size) && size.QuadPart > static_cast<LONGLONG>(sizeof(buffer))) {
        size.QuadPart -= sizeof(buffer);
        SetFilePointerEx(file.get(), size, nullptr, FILE_BEGIN);
    }
    DWORD read = 0;
    if (!ReadFile(file.get(), buffer, sizeof(buffer), &read, nullptr)) return {};
    return {buffer, read};
}
}

DWORD prepare_installer(const std::wstring& directory, const std::wstring& staging,
                        HWND window, HANDLE cancel)
{
    Internet session(WinHttpOpen(L"Kapsel", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session) return GetLastError();
    WinHttpSetTimeouts(session.get(), 6000, 10000, 10000, 30000);
    Internet connection(WinHttpConnect(session.get(), L"deb.debian.org", INTERNET_DEFAULT_HTTPS_PORT, 0),
                        WinHttpCloseHandle);
    if (!connection) return GetLastError();
    std::vector<unsigned char> manifest;
    DWORD result = download(connection.get(), std::wstring(base) + L"SHA256SUMS", 2 * 1024 * 1024,
                            manifest, window, cancel, InstallPhase::Checking);
    if (result) return result;
    const std::string sums = "\n" + std::string(manifest.begin(), manifest.end()) + "\n";
    for (const auto phase : {InstallPhase::Kernel, InstallPhase::Initrd}) {
        const bool ramdisk = phase == InstallPhase::Initrd;
        const auto name = std::string("netboot/debian-installer/amd64/") + (ramdisk ? "initrd.gz" : "linux");
        std::vector<unsigned char> data;
        result = download(connection.get(), base + std::wstring(name.begin(), name.end()),
                          128 * 1024 * 1024, data, window, cancel, phase);
        if (result) return result;
        if (!verified(data, sums, name)) return ERROR_CRC;
        if (ramdisk && (result = append_setup(directory, data))) return result;
        const auto path = staging + (ramdisk ? L".initrd" : L".linux");
        File file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr), CloseHandle);
        if (file.get() == INVALID_HANDLE_VALUE) return GetLastError();
        DWORD written = 0;
        if (!WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &written, nullptr))
            return GetLastError();
        if (written != data.size()) return ERROR_WRITE_FAULT;
    }
    return ERROR_SUCCESS;
}

DWORD wait_for_installer(HANDLE process, HWND window, HANDLE cancel,
                         const std::wstring& log, const std::wstring& marker,
                         std::wstring* failure)
{
    const HANDLE handles[] = {cancel, process};
    const auto start = GetTickCount64();
    auto phase = InstallPhase::Network;
    progress(window, phase);
    for (;;) {
        const auto event = WaitForMultipleObjects(2, handles, FALSE, 1000);
        if (event == WAIT_OBJECT_0) return ERROR_CANCELLED;
        if (event == WAIT_FAILED) return GetLastError();
        if (event == WAIT_OBJECT_0 + 1) {
            DWORD code = 1;
            return GetExitCodeProcess(process, &code) && !code &&
                   tail(marker).find("KAPSEL_INSTALL_OK") != std::string::npos
                ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
        }
        const auto text = tail(log);
        // The serial port is output-only. No one can answer these prompts.
        if (text.find("Prompt: '?' for help") != text.npos ||
            text.find("[Press enter to continue]") != text.npos ||
            text.find("Root password:") != text.npos) {
            if (failure) {
                if (text.find("Network autoconfiguration failed") != text.npos)
                    *failure = L"未能自动获取网络配置。请检查 DHCP 和网络连接后重试。";
                else if (text.find("Name server addresses:") != text.npos)
                    *failure = L"未能获取 DNS 服务器地址。请检查网络设置后重试。";
                else
                    *failure = L"安装程序正在等待手动输入。请查看 install.log，排除问题后重试。";
            }
            return ERROR_INSTALL_FAILURE;
        }
        if (text.find("Kernel panic") != text.npos) return ERROR_INSTALL_FAILURE;
        auto next = phase;
        if (text.find("Starting up the partitioner") != text.npos) next = InstallPhase::Partitioning;
        if (text.find("Installing the base system") != text.npos) next = InstallPhase::Base;
        if (text.find("Configuring apt") != text.npos || text.find("Select and install software") != text.npos)
            next = InstallPhase::Packages;
        if (text.find("GRUB") != text.npos || text.find("Finishing the installation") != text.npos)
            next = InstallPhase::Finishing;
        if (next > phase) phase = next;
        progress(window, phase, static_cast<DWORD>((GetTickCount64() - start) / 1000));
    }
}
