#include "vm_session.h"
#include "qmp_client.h"
#include "diagnostics/session_log.h"
#include "version.h"

#include <bcrypt.h>
#include <algorithm>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace {
class Handle {
public:
    Handle(HANDLE handle = nullptr) : handle_(handle) {}
    ~Handle() { if (valid()) CloseHandle(handle_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const { return handle_ && handle_ != INVALID_HANDLE_VALUE; }
    operator HANDLE() const { return handle_; }
private:
    HANDLE handle_;
};

std::wstring quote(const std::wstring& argument)
{
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        result.append(character == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result.push_back(character);
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    return result + L'"';
}

HANDLE run_process(const std::wstring& directory, const std::wstring& executable,
                   const std::vector<std::wstring>& arguments, HANDLE output, HANDLE input)
{
    std::wstring command = quote(executable);
    for (const auto& argument : arguments)
        command += L' ' + quote(argument);

    STARTUPINFOW info{};
    info.cb = sizeof(info);
    info.dwFlags = STARTF_USESTDHANDLES;
    info.hStdInput = input;
    info.hStdOutput = output;
    info.hStdError = output;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW((directory + L'\\' + executable).c_str(), command.data(),
                        nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, directory.c_str(), &info, &process))
        return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

bool file_exists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool qcow2_header(const std::wstring& path)
{
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    unsigned char header[4]{};
    DWORD read = 0;
    return file.valid() && ReadFile(file, header, sizeof(header), &read, nullptr) &&
           read == sizeof(header) && header[0] == 'Q' && header[1] == 'F' &&
           header[2] == 'I' && header[3] == 0xfb;
}

DWORD CALLBACK copy_progress(LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
                             DWORD, DWORD, HANDLE, HANDLE, LPVOID cancel)
{
    return WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0 ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

std::wstring pipe_prefix()
{
    unsigned char entropy[16];
    if (BCryptGenRandom(nullptr, entropy, sizeof(entropy), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return {};
    const wchar_t hex[] = L"0123456789abcdef";
    std::wstring prefix = L"kapsel-";
    for (unsigned char byte : entropy) {
        prefix += hex[byte >> 4];
        prefix += hex[byte & 15];
    }
    return prefix;
}

enum class BootResult { Pending, Disk, Failed };

class FirmwareBoot {
public:
    BootResult read(const std::wstring& path)
    {
        if (file_handle_ == INVALID_HANDLE_VALUE) {
            file_handle_ = CreateFileW(path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file_handle_ == INVALID_HANDLE_VALUE) return BootResult::Pending;
        }
        char block[4096];
        DWORD count = 0;
        while (ReadFile(file_handle_, block, sizeof(block), &count, nullptr) && count) {
            text_.append(block, count);
            size_t end;
            while ((end = text_.find('\n')) != std::string::npos) {
                const std::string_view line(text_.data(), end);
                if (line.find("Booting from Hard Disk...") != line.npos) booting_disk_ = true;
                if (line.find("No bootable device.") != line.npos) return BootResult::Failed;
                if (booting_disk_ && line.find("Booting from 0000:7c00") != line.npos)
                    return BootResult::Disk;
                text_.erase(0, end + 1);
            }
            if (text_.size() > sizeof(block)) text_.clear();
        }
        return BootResult::Pending;
    }

    ~FirmwareBoot() { if (file_handle_ != INVALID_HANDLE_VALUE) CloseHandle(file_handle_); }

private:
    HANDLE file_handle_ = INVALID_HANDLE_VALUE;
    std::string text_;
    bool booting_disk_ = false;
};

DWORD verify_debian_disk(const std::wstring& path, HANDLE cancel)
{
    if (!qcow2_header(path)) return ERROR_BAD_FORMAT;
    constexpr std::string_view expected = KAPSEL_DEBIAN_SHA256;
    if (expected.empty()) return ERROR_SUCCESS; // Standalone builds have no packaged image.

    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file.valid()) return GetLastError();

    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return ERROR_GEN_FAILURE;
    DWORD result = ERROR_GEN_FAILURE;
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
        std::vector<unsigned char> buffer(256 * 1024);
        for (;;) {
            if (WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) {
                result = ERROR_CANCELLED;
                break;
            }
            DWORD count = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr)) {
                result = GetLastError();
                break;
            }
            if (!count) {
                unsigned char digest[32];
                if (BCryptFinishHash(hash, digest, sizeof(digest), 0) < 0) break;
                constexpr char hex[] = "0123456789abcdef";
                std::string actual;
                for (auto byte : digest) {
                    actual += hex[byte >> 4];
                    actual += hex[byte & 15];
                }
                result = actual == expected ? ERROR_SUCCESS : ERROR_CRC;
                break;
            }
            if (BCryptHashData(hash, buffer.data(), count, 0) < 0) break;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return result;
}

DWORD prepare_disk(const std::wstring& seed, const std::wstring& disk,
                   const std::wstring& temporary, HANDLE cancel, bool reinstall)
{
    if (!CopyFileExW(seed.c_str(), temporary.c_str(), copy_progress, cancel,
                     nullptr, COPY_FILE_FAIL_IF_EXISTS)) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
            DeleteFileW(temporary.c_str());
        return error;
    }

    // Only the final same-directory rename may replace a user's working disk.
    DWORD result = ERROR_SUCCESS;
    if (!SetFileAttributesW(temporary.c_str(), FILE_ATTRIBUTE_NORMAL))
        result = GetLastError();
    else
        result = verify_debian_disk(temporary, cancel);
    if (WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) result = ERROR_CANCELLED;
    const DWORD flags = MOVEFILE_WRITE_THROUGH | (reinstall ? MOVEFILE_REPLACE_EXISTING : 0);
    if (result == ERROR_SUCCESS && !MoveFileExW(temporary.c_str(), disk.c_str(), flags))
        result = GetLastError();
    if (result != ERROR_SUCCESS) DeleteFileW(temporary.c_str());
    return result;
}

struct ConsolePumpContext {
    HANDLE pipe;
    HANDLE stop;
    HANDLE input_event;
    SRWLOCK* input_lock;
    std::string* input_buffer;
    std::function<void(const char*, size_t)> on_output;
};

DWORD WINAPI console_pump_entry(void* context)
{
    auto* ctx = static_cast<ConsolePumpContext*>(context);
    Handle read_ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle write_ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!read_ev.valid() || !write_ev.valid()) return 0;

    OVERLAPPED read_io{};
    read_io.hEvent = read_ev;
    OVERLAPPED write_io{};
    write_io.hEvent = write_ev;

    char read_buf[8192];
    std::string outgoing;
    size_t write_offset = 0;
    bool reading = false;
    bool writing = false;

    while (WaitForSingleObject(ctx->stop, 0) != WAIT_OBJECT_0) {
        if (!reading) {
            ResetEvent(read_ev);
            DWORD count = 0;
            if (ReadFile(ctx->pipe, read_buf, sizeof(read_buf), &count, &read_io)) {
                if (count) {
                    ctx->on_output(read_buf, count);
                    continue;
                }
                break;
            }
            if (GetLastError() == ERROR_IO_PENDING) {
                reading = true;
            } else {
                break;
            }
        }
        if (!writing) {
            if (write_offset >= outgoing.size()) {
                outgoing.clear();
                write_offset = 0;
                AcquireSRWLockExclusive(ctx->input_lock);
                outgoing.swap(*ctx->input_buffer);
                ReleaseSRWLockExclusive(ctx->input_lock);
            }
            if (!outgoing.empty()) {
                ResetEvent(write_ev);
                DWORD written = 0;
                const DWORD chunk = static_cast<DWORD>(
                    std::min<size_t>(outgoing.size() - write_offset, 4096));
                if (WriteFile(ctx->pipe, outgoing.data() + write_offset, chunk, &written, &write_io)) {
                    write_offset += written;
                    continue;
                }
                if (GetLastError() == ERROR_IO_PENDING) {
                    writing = true;
                } else {
                    break;
                }
            }
        }

        HANDLE waits[4];
        DWORD count = 0;
        waits[count++] = ctx->stop;
        const DWORD read_idx = reading ? count++ : 99;
        if (reading) waits[read_idx] = read_ev;
        const DWORD write_idx = writing ? count++ : 99;
        if (writing) waits[write_idx] = write_ev;
        const DWORD input_idx = !writing ? count++ : 99;
        if (!writing) waits[input_idx] = ctx->input_event;

        const DWORD signaled = WaitForMultipleObjects(count, waits, FALSE, INFINITE);
        if (signaled == WAIT_OBJECT_0 || signaled == WAIT_FAILED) break;
        const DWORD idx = signaled - WAIT_OBJECT_0;
        if (idx == read_idx) {
            reading = false;
            DWORD n = 0;
            if (GetOverlappedResult(ctx->pipe, &read_io, &n, FALSE) && n > 0) {
                ctx->on_output(read_buf, n);
            } else {
                break;
            }
        } else if (idx == write_idx) {
            writing = false;
            DWORD n = 0;
            if (GetOverlappedResult(ctx->pipe, &write_io, &n, FALSE)) {
                write_offset += n;
            } else {
                break;
            }
        }
    }

    if (reading || writing) {
        CancelIoEx(ctx->pipe, nullptr);
        DWORD discarded = 0;
        if (reading) GetOverlappedResult(ctx->pipe, &read_io, &discarded, TRUE);
        if (writing) GetOverlappedResult(ctx->pipe, &write_io, &discarded, TRUE);
    }
    return 0;
}
}

VmSession::VmSession(HWND window, const std::wstring& directory)
    : window_(window), directory_(directory) {}

VmSession::~VmSession()
{
    if (thread_) {
        stop();
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
    }
    if (resize_event_) CloseHandle(resize_event_);
    if (input_event_) CloseHandle(input_event_);
    if (abort_) CloseHandle(abort_);
}

bool VmSession::start(AppConfig config, uint16_t cols, uint16_t rows, bool reinstall)
{
    if (thread_) {
        // Avoid startup race right after VmState::Stopped was posted.
        if (WaitForSingleObject(thread_, 2000) == WAIT_TIMEOUT)
            return false;
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (!resize_event_) resize_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!input_event_) input_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!abort_) abort_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!resize_event_ || !input_event_ || !abort_) return false;

    ResetEvent(resize_event_);
    ResetEvent(input_event_);
    ResetEvent(abort_);
    console_size_ = (static_cast<uint32_t>(std::clamp<uint16_t>(cols, 20, 320)) << 16) |
                    std::clamp<uint16_t>(rows, 6, 120);

    AcquireSRWLockExclusive(&output_lock_);
    output_buffer_.clear();
    output_notified_ = false;
    ReleaseSRWLockExclusive(&output_lock_);

    AcquireSRWLockExclusive(&input_lock_);
    input_buffer_.clear();
    ReleaseSRWLockExclusive(&input_lock_);

    AcquireSRWLockExclusive(&failure_lock_);
    failure_.clear();
    ReleaseSRWLockExclusive(&failure_lock_);

    config_ = reinstall ? AppConfig{} : config;
    reinstall_ = reinstall;
    thread_ = CreateThread(nullptr, 0, worker_entry, this, 0, nullptr);
    return thread_ != nullptr;
}

void VmSession::stop()
{
    if (abort_) SetEvent(abort_);
}

void VmSession::send_console_input(const char* bytes, size_t length)
{
    if (!bytes || !length || !input_event_) return;
    AcquireSRWLockExclusive(&input_lock_);
    if (input_buffer_.size() < 65536)
        input_buffer_.append(bytes, length);
    ReleaseSRWLockExclusive(&input_lock_);
    SetEvent(input_event_);
}

void VmSession::resize_console(uint16_t cols, uint16_t rows)
{
    const uint32_t packed = (static_cast<uint32_t>(std::clamp<uint16_t>(cols, 20, 320)) << 16) |
                            std::clamp<uint16_t>(rows, 6, 120);
    if (console_size_.exchange(packed) != packed && resize_event_)
        SetEvent(resize_event_);
}

void VmSession::enqueue_console_output(const char* bytes, size_t length)
{
    bool should_notify = false;
    AcquireSRWLockExclusive(&output_lock_);
    output_buffer_.append(bytes, length);
    if (!output_notified_) {
        output_notified_ = true;
        should_notify = true;
    }
    ReleaseSRWLockExclusive(&output_lock_);
    if (should_notify && IsWindow(window_))
        PostMessageW(window_, VM_CONSOLE_OUTPUT, 0, 0);
}

bool VmSession::take_console_output(std::string& out)
{
    AcquireSRWLockExclusive(&output_lock_);
    out.swap(output_buffer_);
    output_buffer_.clear();
    output_notified_ = false;
    ReleaseSRWLockExclusive(&output_lock_);
    return !out.empty();
}

std::wstring VmSession::log_folder() const
{
    return directory_ + L"\\data\\logs";
}

std::wstring VmSession::failure() const
{
    AcquireSRWLockShared(&failure_lock_);
    const auto message = failure_;
    ReleaseSRWLockShared(&failure_lock_);
    return message;
}

void VmSession::report_failure(std::wstring message, DWORD error)
{
    AcquireSRWLockExclusive(&failure_lock_);
    failure_ = std::move(message);
    ReleaseSRWLockExclusive(&failure_lock_);
    state(VmState::Stopped, error);
}

void VmSession::state(VmState value, LPARAM detail)
{
    if (IsWindow(window_))
        PostMessageW(window_, VM_STATE_MESSAGE, static_cast<WPARAM>(value), detail);
}

DWORD WINAPI VmSession::worker_entry(void* context)
{
    return static_cast<VmSession*>(context)->worker();
}

DWORD VmSession::worker()
{
    const std::wstring folder = directory_ + L"\\data";
    const auto logs = log_folder();
    for (const auto& path : {folder, logs}) {
        if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            report_failure(L"无法创建数据或日志目录。请检查便携包目录的写入权限。", GetLastError());
            return 0;
        }
    }
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    Handle lock(CreateFileW((folder + L"\\session.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                            0, &inherit, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
    if (!lock.valid()) {
        report_failure(L"无法锁定虚拟机目录。请检查是否已有会话在使用该目录。", GetLastError());
        return 0;
    }
    SessionLog diagnostics(logs, config_.debug);
    if (!diagnostics.available()) {
        report_failure(L"无法写入 data/logs/kapsel.log。", ERROR_ACCESS_DENIED);
        return 0;
    }
    const auto disk_path = folder + L"\\system.qcow2";
    const auto seed_path = directory_ + L"\\images\\debian.qcow2";
    std::wstring error;
    diagnostics.write(LogLevel::Info, reinstall_ ? "Reinstalling Debian 13" : "Starting Debian 13");
    diagnostics.write(LogLevel::Debug, "vCPUs=" + std::to_string(config_.cpus) +
                      ", memory_mib=" + std::to_string(config_.memory_mib) +
                      (config_.whpx ? ", acceleration=WHPX with TCG fallback" : ", acceleration=TCG"));

    const auto execute = [&]() -> DWORD {
        if (WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0) return ERROR_CANCELLED;
        const auto qemu_log = logs + L"\\qemu.log";
        MoveFileExW(qemu_log.c_str(), (logs + L"\\qemu.previous.log").c_str(), MOVEFILE_REPLACE_EXISTING);
        Handle log(CreateFileW(qemu_log.c_str(), GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!log.valid()) return GetLastError();
        Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!input.valid()) return GetLastError();

        const std::wstring pipe = pipe_prefix();
        if (pipe.empty()) return ERROR_GEN_FAILURE;
        if (reinstall_ || !file_exists(disk_path)) {
            if (!file_exists(seed_path)) {
                error = L"找不到 images/debian.qcow2。请从便携包中重新解压该文件。";
                return ERROR_FILE_NOT_FOUND;
            }
            // Check that settings can be reset before replacing the disk.
            const auto config_path = folder + L"\\config.ini";
            Handle settings(reinstall_ ? CreateFileW(config_path.c_str(), DELETE, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr) : nullptr);
            if (reinstall_ && !settings.valid() && GetLastError() != ERROR_FILE_NOT_FOUND) {
                const DWORD code = GetLastError();
                error = L"无法重装。请检查 data/config.ini 的写入权限及文件占用情况。";
                return code;
            }
            if (!reinstall_) state(VmState::Preparing);
            diagnostics.write(LogLevel::Info, "Copying and verifying the bundled Debian disk");
            const DWORD result = prepare_disk(seed_path, disk_path, folder + L"\\" + pipe + L".partial",
                                              abort_, reinstall_);
            if (result != ERROR_SUCCESS) {
                if (result == ERROR_BAD_FORMAT || result == ERROR_CRC)
                    error = L"内置 Debian 文件校验失败。请重新解压原版便携包。";
                else if (result == ERROR_DISK_FULL)
                    error = L"磁盘空间不足，无法创建 Debian 系统盘。请清理空间后重试。";
                else
                    error = L"无法创建 Debian 系统盘。请检查 data 目录的写入权限及文件占用情况。";
                return result;
            }
            if (reinstall_) {
                FILE_DISPOSITION_INFO remove{TRUE};
                if (settings.valid() && !SetFileInformationByHandle(settings, FileDispositionInfo,
                                                                     &remove, sizeof(remove))) {
                    const DWORD code = GetLastError();
                    error = L"Debian 已重装，但无法恢复默认设置。请检查 data/config.ini 的写入权限。";
                    return code;
                }
                diagnostics.write(LogLevel::Info, "Debian reinstalled with default settings");
            }
        } else if (!qcow2_header(disk_path)) {
            error = L"无法读取 data/system.qcow2。请检查系统盘，或在设置中重装 Debian。";
            return ERROR_BAD_FORMAT;
        }
        if (WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0) return ERROR_CANCELLED;

        const std::wstring qmp_name = pipe + L"-qmp";
        const std::wstring console_name = pipe + L"-console";
        const auto firmware_log = logs + L"\\firmware.log";
        DeleteFileW(firmware_log.c_str());
        diagnostics.write(LogLevel::Info, "Boot from disk: data/system.qcow2");

        std::vector<std::wstring> args = {L"-L", L"runtime\\firmware", L"-machine", L"q35",
            L"-smp", std::to_wstring(config_.cpus), L"-m", std::to_wstring(config_.memory_mib),
            L"-no-user-config", L"-nodefaults", L"-monitor", L"none", L"-serial", L"none",
            L"-netdev", L"user,id=nat",
            L"-device", L"virtio-net-pci,netdev=nat,addr=0x3,romfile=",
            L"-blockdev", L"driver=qcow2,node-name=system-disk,file.driver=file,file.filename=data/system.qcow2",
            L"-device", L"virtio-blk-pci,drive=system-disk",
            L"-chardev", L"file,id=firmware,path=data/logs/firmware.log",
            L"-device", L"isa-debugcon,iobase=0x402,chardev=firmware",
            L"-chardev", L"pipe,id=management,path=" + qmp_name,
            L"-object", L"monitor-qmp,id=qmp,chardev=management",
            L"-display", L"none", L"-vga", L"none", L"-boot", L"order=c",
            L"-chardev", L"pipe,id=kapsel-shell,path=" + console_name,
            L"-device", L"virtio-serial-pci,id=consolebus",
            L"-device", L"virtconsole,bus=consolebus.0,chardev=kapsel-shell"};

        if (config_.whpx)
            args.insert(args.end(), {L"-accel", L"whpx"});
        args.insert(args.end(), {L"-accel", L"tcg"});

        state(VmState::Starting);
        Handle process(run_process(directory_, L"runtime\\qemu-system-x86_64.exe", args, log, input));
        if (!process.valid()) {
            error = L"无法启动 QEMU。请检查便携包的 runtime 目录是否完整。";
            return GetLastError();
        }
        const auto finish_process = [&](DWORD code) -> DWORD {
            if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                if (!TerminateProcess(process, 1) &&
                    WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
                    return GetLastError();
                const DWORD completed = WaitForSingleObject(process, 3000);
                if (completed == WAIT_TIMEOUT) return ERROR_TIMEOUT;
                if (completed == WAIT_FAILED) return GetLastError();
            }
            return code;
        };

        // Connect pipes in the exact order QEMU creates chardevs so ConnectNamedPipe never deadlocks.
        Handle qmp(connect_vm_pipe(qmp_name, process, abort_));
        Handle console_pipe(qmp.valid() ? connect_vm_pipe(console_name, process, abort_) : nullptr);
        if (!console_pipe.valid() || !initialize_qmp(qmp, abort_)) {
            if (WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0)
                return finish_process(ERROR_CANCELLED);
            error = L"无法连接 Debian 终端。请在运行日志中查看 qemu.log。";
            return finish_process(ERROR_CONNECTION_ABORTED);
        }

        uint32_t sent_console_size = console_size_.load();
        ::resize_console(qmp, abort_, sent_console_size);
        Handle pump_stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!pump_stop.valid()) return finish_process(GetLastError());
        ConsolePumpContext pump_ctx{
            console_pipe, pump_stop, input_event_, &input_lock_, &input_buffer_,
            [this](const char* data, size_t n) { enqueue_console_output(data, n); }
        };
        Handle pump_thread(CreateThread(nullptr, 0, console_pump_entry, &pump_ctx, 0, nullptr));
        if (!pump_thread.valid()) return finish_process(GetLastError());

        state(VmState::Running);
        diagnostics.write(LogLevel::Info, "QEMU ready (pid=" + std::to_string(GetProcessId(process)) + ")");

        FirmwareBoot firmware;
        bool watch_boot = true;
        const auto boot_deadline = GetTickCount64() + 15000;
        const HANDLE waits[] = {process, abort_, resize_event_};
        DWORD result = ERROR_SUCCESS;
        while (true) {
            if (watch_boot) {
                const auto boot = firmware.read(firmware_log);
                if (boot == BootResult::Failed) {
                    error = L"无法从系统盘启动 Debian。请检查运行日志，或在设置中重装 Debian。";
                    result = ERROR_BAD_FORMAT;
                    break;
                }
                watch_boot = boot == BootResult::Pending && GetTickCount64() < boot_deadline;
            }
            const DWORD event = WaitForMultipleObjects(3, waits, FALSE, watch_boot ? 80 : INFINITE);
            if (event == WAIT_TIMEOUT) continue;
            if (event == WAIT_OBJECT_0 + 2) {
                const uint32_t current = console_size_.load();
                if (current != sent_console_size && ::resize_console(qmp, abort_, current))
                    sent_console_size = current;
                continue;
            }
            if (event == WAIT_OBJECT_0 + 1) {
                result = ERROR_CANCELLED;
            } else if (event == WAIT_FAILED) {
                result = GetLastError();
            } else {
                DWORD code = 1;
                GetExitCodeProcess(process, &code);
                if (code) {
                    diagnostics.failure("QEMU process exited", code);
                    result = ERROR_GEN_FAILURE;
                }
            }
            break;
        }
        // QMP quit cuts guest power immediately but lets QEMU flush QCOW2 metadata.
        if (result == ERROR_CANCELLED &&
            (!quit_qemu(qmp, process) || WaitForSingleObject(process, 500) != WAIT_OBJECT_0))
            diagnostics.write(LogLevel::Warning, "QEMU did not exit promptly, terminating process");
        SetEvent(pump_stop);
        result = finish_process(result);
        WaitForSingleObject(pump_thread, INFINITE);
        return result;
    };
    DWORD result = execute();
    if (WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0) result = ERROR_CANCELLED;
    if (result == ERROR_SUCCESS) diagnostics.write(LogLevel::Info, "VM stopped");
    else if (result == ERROR_CANCELLED) diagnostics.write(LogLevel::Info, "Session closed");
    else diagnostics.failure("Session failed", result);
    if (result == ERROR_SUCCESS || result == ERROR_CANCELLED) {
        state(VmState::Stopped, result);
    } else {
        if (error.empty()) error = L"虚拟机异常退出。详细原因见 data/logs/。";
        report_failure(std::move(error), result);
    }
    return 0;
}
