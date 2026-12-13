#include "vm_session.h"
#include "qmp_client.h"
#include "diagnostics/session_log.h"

#include <bcrypt.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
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
                   const std::vector<std::wstring>& arguments, HANDLE output, HANDLE input,
                   const wchar_t* working_directory = nullptr)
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
                        nullptr, working_directory ? working_directory : directory.c_str(), &info, &process))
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

std::wstring qemu_value(const std::wstring& value)
{
    std::wstring escaped;
    for (wchar_t character : value) {
        escaped += character;
        if (character == L',') escaped += character;
    }
    return escaped;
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
                if (line.find("Booting from DVD/CD...") != line.npos) booting_disk_ = false;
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

DWORD prepare_disk(const std::wstring& disk_path, const std::wstring& seed_path, unsigned disk_gib,
                   const std::wstring& directory, const std::wstring& temporary_name,
                   HANDLE log, HANDLE input, HANDLE cancel, bool install)
{
    const auto parent = std::filesystem::path(disk_path).parent_path();
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    if (error) return static_cast<DWORD>(error.value());
    const auto temporary = (parent / temporary_name).native();
    DWORD result = ERROR_SUCCESS;
    if (!install) {
        if (!CopyFileExW(seed_path.c_str(), temporary.c_str(), copy_progress, cancel,
                         nullptr, COPY_FILE_FAIL_IF_EXISTS))
            result = GetLastError();
    } else {
        Handle tool(run_process(directory, L"runtime\\qemu-img.exe",
                    {L"create", L"-f", L"qcow2", temporary_name, std::to_wstring(disk_gib) + L"G"},
                    log, input, parent.c_str()));
        if (!tool.valid()) return GetLastError();
        const HANDLE waits[] = {tool, cancel};
        const DWORD event = WaitForMultipleObjects(2, waits, FALSE, 15000);
        if (event != WAIT_OBJECT_0) {
            result = event == WAIT_TIMEOUT ? ERROR_TIMEOUT :
                     event == WAIT_OBJECT_0 + 1 ? ERROR_CANCELLED : GetLastError();
            TerminateProcess(tool, 1);
            WaitForSingleObject(tool, 3000);
        } else {
            DWORD exit_code = 1;
            if (!GetExitCodeProcess(tool, &exit_code) || exit_code) result = ERROR_GEN_FAILURE;
        }
    }
    if (result == ERROR_SUCCESS && !MoveFileW(temporary.c_str(), disk_path.c_str()))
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
        if (abort_) SetEvent(abort_);
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
    }
    vnc_.close();
    if (command_) CloseHandle(command_);
    if (resize_event_) CloseHandle(resize_event_);
    if (input_event_) CloseHandle(input_event_);
    if (abort_) CloseHandle(abort_);
}

bool VmSession::active() const
{
    return thread_ && WaitForSingleObject(thread_, 0) == WAIT_TIMEOUT;
}

bool VmSession::start(AppConfig config, uint16_t cols, uint16_t rows, bool recover)
{
    if (thread_) {
        // Avoid startup race right after VmState::Stopped was posted.
        if (WaitForSingleObject(thread_, 2000) == WAIT_TIMEOUT)
            return false;
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (!command_) command_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!resize_event_) resize_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!input_event_) input_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!abort_) abort_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!command_ || !resize_event_ || !input_event_ || !abort_) return false;

    ResetEvent(command_);
    ResetEvent(resize_event_);
    ResetEvent(input_event_);
    ResetEvent(abort_);
    cad_pending_ = false;
    reset_pending_ = false;
    screen_notified_ = false;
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
    offer_iso_ = false;
    ReleaseSRWLockExclusive(&failure_lock_);

    config_ = std::move(config);
    recover_ = recover;
    thread_ = CreateThread(nullptr, 0, worker_entry, this, 0, nullptr);
    return thread_ != nullptr;
}

void VmSession::shutdown(bool force)
{
    if (force && abort_) SetEvent(abort_);
    else if (!force && command_) SetEvent(command_);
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

void VmSession::send_screen_key(bool down, uint32_t keysym, uint32_t xt_keycode)
{
    vnc_.send_key(down, keysym, xt_keycode);
}

void VmSession::send_screen_pointer(uint8_t button_mask, uint16_t x, uint16_t y)
{
    vnc_.send_pointer(button_mask, x, y);
}

void VmSession::send_ctrl_alt_del()
{
    cad_pending_ = true;
    if (resize_event_) SetEvent(resize_event_);
}

void VmSession::reset_vm()
{
    reset_pending_ = true;
    if (resize_event_) SetEvent(resize_event_);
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

void VmSession::notify_screen_frame()
{
    if (!screen_notified_.exchange(true) && IsWindow(window_))
        PostMessageW(window_, VM_SCREEN_FRAME, 0, 0);
}

bool VmSession::screen_snapshot(std::vector<uint32_t>& pixels, int& width, int& height) const
{
    const_cast<VmSession*>(this)->screen_notified_ = false;
    return vnc_.snapshot(pixels, width, height);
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

bool VmSession::can_recover() const
{
    AcquireSRWLockShared(&failure_lock_);
    const bool offer_iso = offer_iso_;
    ReleaseSRWLockShared(&failure_lock_);
    return offer_iso;
}

void VmSession::report_failure(std::wstring message, DWORD error, bool offer_iso)
{
    AcquireSRWLockExclusive(&failure_lock_);
    failure_ = std::move(message);
    offer_iso_ = offer_iso;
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
    constexpr ULONGLONG shutdown_timeout_ms = 10000;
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
    std::wstring disk_path = resolve_media_path(directory_, config_.disk);
    const std::wstring seed_path = resolve_media_path(directory_, config_.seed);
    const std::wstring iso_path  = resolve_media_path(directory_, config_.iso);
    std::wstring error;
    if (disk_path.empty() && iso_path.empty()) {
        error = L"请在设置中选择工作磁盘或安装 ISO 镜像。";
        diagnostics.write(LogLevel::Error, utf8(error));
        report_failure(std::move(error), ERROR_INVALID_DATA);
        return 0;
    }
    const bool install = recover_ || disk_path.empty();
    const bool terminal = !install && config_.terminal;
    terminal_ = terminal;
    bool disk_problem = false;
    diagnostics.write(LogLevel::Info, "Starting " + utf8(config_.name) +
                      (terminal ? " (terminal)" : " (screen)"));
    diagnostics.write(LogLevel::Debug, "vCPUs=" + std::to_string(config_.cpus) +
                      ", memory_mib=" + std::to_string(config_.memory_mib) +
                      (config_.whpx ? ", acceleration=WHPX with TCG fallback" : ", acceleration=TCG"));

    const auto execute = [&]() -> DWORD {
        const auto qemu_log = logs + L"\\qemu.log";
        MoveFileExW(qemu_log.c_str(), (logs + L"\\qemu.previous.log").c_str(), MOVEFILE_REPLACE_EXISTING);
        Handle log(CreateFileW(qemu_log.c_str(), GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!log.valid()) return GetLastError();
        Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!input.valid()) return GetLastError();

        if (install && !file_exists(iso_path)) {
            error = L"找不到指定的安装 ISO 镜像，请在设置中重新选择。\n" + iso_path;
            return ERROR_FILE_NOT_FOUND;
        }
        const std::wstring pipe = pipe_prefix();
        if (pipe.empty()) return ERROR_GEN_FAILURE;
        if (install) disk_path = next_install_disk_path(folder);
        if (!file_exists(disk_path)) {
            if (!install && !file_exists(seed_path)) {
                disk_problem = true;
                error = L"找不到工作磁盘，也没有可用的初始镜像。\n" + disk_path;
                return ERROR_FILE_NOT_FOUND;
            }
            state(VmState::Preparing);
            diagnostics.write(LogLevel::Info, install ? "Creating the installation disk" : "Copying the seed disk");
            const DWORD result = prepare_disk(disk_path, seed_path, config_.disk_gib, directory_,
                                              pipe + L".partial", log, input, abort_, install);
            if (result != ERROR_SUCCESS) {
                disk_problem = !install;
                error = L"无法准备工作磁盘。\n" + disk_path;
                return result;
            }
        }
        if (!install && !qcow2_header(disk_path)) {
            disk_problem = true;
            error = L"无法读取磁盘，或磁盘不是有效的 QCOW2 文件。\n" + disk_path;
            return ERROR_BAD_FORMAT;
        }
        if (WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0) return ERROR_CANCELLED;

        uint16_t vnc_port = 0;
        if (!terminal) {
            vnc_port = vnc_.listen_loopback();
            if (!vnc_port) {
                error = L"无法初始化图形显示通道。";
                return ERROR_GEN_FAILURE;
            }
        }

        const std::wstring qmp_name = pipe + L"-qmp";
        const std::wstring console_name = pipe + L"-console";
        const auto firmware_log = logs + L"\\firmware.log";
        DeleteFileW(firmware_log.c_str());
        diagnostics.write(LogLevel::Info, std::string(install ? "Boot from ISO: " : "Boot from disk: ") +
                          utf8(install ? iso_path : disk_path));

        const auto qemu_disk = portable_display_path(directory_, disk_path);
        const auto qemu_iso = portable_display_path(directory_, iso_path);
        std::vector<std::wstring> args = {L"-L", L"runtime\\firmware", L"-machine", L"q35",
            L"-smp", std::to_wstring(config_.cpus), L"-m", std::to_wstring(config_.memory_mib),
            L"-no-user-config", L"-nodefaults", L"-monitor", L"none", L"-serial", L"none",
            L"-netdev", L"user,id=nat",
            L"-device", L"virtio-net-pci,netdev=nat,addr=0x3,romfile=",
            L"-blockdev", L"driver=qcow2,node-name=system-disk,file.driver=file,file.filename=" + qemu_value(qemu_disk),
            L"-device", L"virtio-blk-pci,drive=system-disk",
            L"-chardev", L"file,id=firmware,path=data/logs/firmware.log",
            L"-device", L"isa-debugcon,iobase=0x402,chardev=firmware",
            L"-chardev", L"pipe,id=management,path=" + qmp_name,
            L"-object", L"monitor-qmp,id=qmp,chardev=management"};

        if (config_.whpx)
            args.insert(args.end(), {L"-accel", L"whpx"});
        args.insert(args.end(), {L"-accel", L"tcg"});

        if (terminal) {
            args.insert(args.end(), {L"-display", L"none", L"-vga", L"none",
                L"-chardev", L"pipe,id=kapsel-shell,path=" + console_name,
                L"-device", L"virtio-serial-pci,id=consolebus",
                L"-device", L"virtconsole,bus=consolebus.0,chardev=kapsel-shell"});
        } else {
            args.insert(args.end(), {L"-display", L"vnc=127.0.0.1:" + std::to_wstring(vnc_port) + L",reverse=on",
                L"-vga", L"std"});
        }
        if (install)
            args.insert(args.end(), {L"-blockdev",
                L"driver=raw,node-name=installer-media,read-only=on,file.driver=file,file.filename=" + qemu_value(qemu_iso),
                L"-device", L"ide-cd,bus=ide.1,drive=installer-media"});
        args.insert(args.end(), {L"-boot", install ? L"order=c,once=d" : L"order=c",
            L"-name", L"guest=" + qemu_value(config_.name)});

        state(VmState::Starting);
        Handle process(run_process(directory_, L"runtime\\qemu-system-x86_64.exe", args, log, input));
        if (!process.valid()) {
            vnc_.close();
            error = L"无法启动 QEMU。请检查便携包的 runtime 目录是否完整。";
            return GetLastError();
        }
        const auto finish_process = [&](DWORD code) -> DWORD {
            vnc_.close();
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
        if (!qmp.valid()) {
            disk_problem = !install && WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
            diagnostics.write(LogLevel::Error, "QEMU control pipe connection failed");
            error = disk_problem
                ? L"QEMU 启动时退出。请在设置中的运行日志查看磁盘或运行环境错误。\n" + disk_path
                : L"QEMU 未能建立控制连接。请在设置中的运行日志查看详细原因。";
            return finish_process(WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0 ?
                                  ERROR_CANCELLED : ERROR_CONNECTION_ABORTED);
        }

        Handle console_pipe(terminal ? connect_vm_pipe(console_name, process, abort_) : nullptr);
        if (terminal && !console_pipe.valid()) {
            diagnostics.write(LogLevel::Error, "QEMU console pipe connection failed");
            error = L"QEMU 未能建立终端通道。详细原因见 data/logs/qemu.log。";
            return finish_process(WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0 ?
                                  ERROR_CANCELLED : ERROR_CONNECTION_ABORTED);
        }

        if (!terminal && !vnc_.accept_and_start(process, abort_, [this] { notify_screen_frame(); })) {
            diagnostics.write(LogLevel::Error, "QEMU VNC display handshake failed");
            error = L"QEMU 未能建立图形显示连接。详细原因见 data/logs/qemu.log。";
            return finish_process(WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0 ?
                                  ERROR_CANCELLED : ERROR_CONNECTION_ABORTED);
        }

        if (!initialize_qmp(qmp, abort_)) {
            disk_problem = !install && WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
            diagnostics.write(LogLevel::Error, "QEMU control handshake failed");
            error = disk_problem
                ? L"QEMU 启动时退出。请在设置中的运行日志查看磁盘或运行环境错误。\n" + disk_path
                : L"QEMU 未能建立控制连接。请在设置中的运行日志查看详细原因。";
            return finish_process(WaitForSingleObject(abort_, 0) == WAIT_OBJECT_0 ?
                                  ERROR_CANCELLED : ERROR_CONNECTION_ABORTED);
        }

        uint32_t sent_console_size = 0;
        if (terminal) {
            sent_console_size = console_size_.load();
            ::resize_console(qmp, abort_, sent_console_size);
        }

        Handle pump_stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        ConsolePumpContext pump_ctx{
            console_pipe, pump_stop, input_event_, &input_lock_, &input_buffer_,
            [this](const char* data, size_t n) { enqueue_console_output(data, n); }
        };
        Handle pump_thread(terminal ? CreateThread(nullptr, 0, console_pump_entry, &pump_ctx, 0, nullptr) : nullptr);
        const auto stop_pump = [&] {
            if (pump_stop.valid()) SetEvent(pump_stop);
            if (pump_thread.valid()) WaitForSingleObject(pump_thread, 3000);
        };

        state(VmState::Running, terminal ? 1 : 0);
        diagnostics.write(LogLevel::Info, "QEMU ready (pid=" + std::to_string(GetProcessId(process)) + ")");

        Handle read_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!read_event.valid()) {
            stop_pump();
            return finish_process(GetLastError());
        }
        OVERLAPPED reader{};
        reader.hEvent = read_event;
        char packet[4096];
        std::string pending;
        bool reading = false;
        bool management_open = true;
        bool stopping = false;
        FirmwareBoot firmware;
        bool watch_boot = true;
        const auto boot_deadline = GetTickCount64() + 15000;
        ULONGLONG stop_deadline = 0;
        const auto begin_shutdown = [&] {
            if (stopping) return;
            stopping = true;
            stop_deadline = GetTickCount64() + shutdown_timeout_ms;
            state(VmState::Stopping);
        };
        const auto consume = [&](DWORD count) {
            pending.append(packet, count);
            size_t end;
            while ((end = pending.find('\n')) != std::string::npos) {
                const std::string_view line(pending.data(), end);
                if (line.find("\"event\"") != std::string_view::npos) {
                    if (line.find("\"POWERDOWN\"") != std::string_view::npos) {
                        diagnostics.write(LogLevel::Info, "QEMU signaled the guest power button");
                        begin_shutdown();
                    } else if (line.find("\"SHUTDOWN\"") != std::string_view::npos) {
                        diagnostics.write(LogLevel::Info, "Guest shutdown event received");
                    }
                } else if (line.find("\"error\"") != std::string_view::npos &&
                           line.find("\"id\": 2") != std::string_view::npos) {
                    diagnostics.write(LogLevel::Warning, "QEMU rejected the shutdown request");
                    stop_deadline = GetTickCount64();
                } else if (line.find("\"error\"") != std::string_view::npos &&
                           line.find("\"id\":2") != std::string_view::npos) {
                    diagnostics.write(LogLevel::Warning, "QEMU rejected the shutdown request");
                    stop_deadline = GetTickCount64();
                }
                pending.erase(0, end + 1);
            }
            if (pending.size() > 16384) pending.clear();
        };

        const HANDLE waits[] = {process, abort_, command_, resize_event_, read_event};
        while (true) {
            if (watch_boot) {
                switch (firmware.read(firmware_log)) {
                case BootResult::Disk:
                    watch_boot = false;
                    if (install && !save_installed_disk(directory_, disk_path)) {
                        diagnostics.write(LogLevel::Error, "Could not save installed disk: " + utf8(disk_path));
                        auto* message = new std::wstring(L"新磁盘已启动，但未能自动保存配置：" +
                                                         portable_display_path(directory_, disk_path));
                        if (!PostMessageW(window_, VM_CONFIG_NOTICE, 0, reinterpret_cast<LPARAM>(message)))
                            delete message;
                    } else if (install) {
                        diagnostics.write(LogLevel::Info, "Saved boot disk to config: " + utf8(disk_path));
                        auto* message = new std::wstring(L"已从新磁盘启动，并自动更新虚拟机配置：" +
                                                         portable_display_path(directory_, disk_path));
                        if (!PostMessageW(window_, VM_CONFIG_NOTICE, 0, reinterpret_cast<LPARAM>(message)))
                            delete message;
                    }
                    break;
                case BootResult::Failed:
                    disk_problem = !install;
                    error = install ? L"固件无法从安装镜像或新磁盘启动。" :
                                      L"固件无法从当前工作磁盘启动。";
                    watch_boot = false;
                    break;
                case BootResult::Pending:
                    if (!install && GetTickCount64() >= boot_deadline) watch_boot = false;
                    break;
                }
                if (!error.empty()) {
                    if (reading) {
                        CancelIoEx(qmp, &reader);
                        DWORD discarded = 0;
                        GetOverlappedResult(qmp, &reader, &discarded, TRUE);
                    }
                    stop_pump();
                    return finish_process(ERROR_BAD_FORMAT);
                }
            }
            if (management_open && !reading) {
                ResetEvent(read_event);
                DWORD count = 0;
                if (ReadFile(qmp, packet, sizeof(packet), &count, &reader)) {
                    if (count) {
                        consume(count);
                        continue;
                    }
                    management_open = false;
                } else {
                    reading = GetLastError() == ERROR_IO_PENDING;
                    management_open = reading;
                }
                if (!management_open) {
                    ResetEvent(read_event);
                    diagnostics.write(LogLevel::Debug, "QEMU control pipe closed");
                }
            }
            const auto now = GetTickCount64();
            DWORD timeout = !stop_deadline ? INFINITE :
                static_cast<DWORD>(stop_deadline > now ? stop_deadline - now : 0);
            if (watch_boot) timeout = std::min<DWORD>(timeout, install ? 500 : 80);
            const DWORD event = WaitForMultipleObjects(reading ? 5 : 4, waits, FALSE, timeout);
            if (event == WAIT_OBJECT_0 + 4) {
                DWORD count = 0;
                reading = false;
                if (GetOverlappedResult(qmp, &reader, &count, FALSE) && count) {
                    consume(count);
                } else {
                    management_open = false;
                    diagnostics.write(LogLevel::Debug, "QEMU control pipe closed");
                }
                continue;
            }
            if (event == WAIT_OBJECT_0 + 3) {
                if (management_open && terminal) {
                    const uint32_t current = console_size_.load();
                    if (current != sent_console_size) {
                        if (::resize_console(qmp, abort_, current))
                            sent_console_size = current;
                    }
                }
                if (management_open && cad_pending_.exchange(false)) {
                    ::send_ctrl_alt_del(qmp, abort_);
                }
                if (management_open && reset_pending_.exchange(false)) {
                    diagnostics.write(LogLevel::Info, "Reset requested from Kapsel");
                    ::request_reset(qmp, abort_);
                }
                continue;
            }
            if (event == WAIT_OBJECT_0 + 2) {
                if (!stopping) {
                    diagnostics.write(LogLevel::Info, "Shutdown requested from Kapsel");
                    begin_shutdown();
                    if (!management_open || !request_powerdown(qmp, abort_)) {
                        diagnostics.write(LogLevel::Warning, "Could not send the shutdown request");
                        stop_deadline = GetTickCount64();
                    }
                }
                continue;
            }
            if (event == WAIT_TIMEOUT) {
                if (!stop_deadline || GetTickCount64() < stop_deadline) continue;
                diagnostics.write(LogLevel::Warning, "Guest still running after the shutdown deadline");
                state(VmState::StopTimeout);
                stop_deadline = 0;
                stopping = false;
                continue;
            }

            const DWORD wait_error = event == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
            if (reading) {
                CancelIoEx(qmp, &reader);
                DWORD discarded = 0;
                GetOverlappedResult(qmp, &reader, &discarded, TRUE);
            }
            stop_pump();
            if (event == WAIT_OBJECT_0 + 1) {
                diagnostics.write(LogLevel::Warning, "User confirmed force-close");
                return finish_process(ERROR_CANCELLED);
            }
            if (event == WAIT_FAILED) return finish_process(wait_error);
            vnc_.close();
            DWORD code = 1;
            GetExitCodeProcess(process, &code);
            if (code) diagnostics.failure("QEMU process exited", code);
            return code ? ERROR_GEN_FAILURE : ERROR_SUCCESS;
        }
    };
    const DWORD result = execute();
    if (result == ERROR_SUCCESS) diagnostics.write(LogLevel::Info, "VM stopped");
    else if (result == ERROR_CANCELLED) diagnostics.write(LogLevel::Info, "Session ended after cancellation");
    else diagnostics.failure("Session failed", result);
    if (result == ERROR_SUCCESS || result == ERROR_CANCELLED) {
        state(VmState::Stopped, result);
    } else {
        if (error.empty()) error = L"虚拟机异常退出。详细原因见 data/logs/。";
        report_failure(std::move(error), result, disk_problem && file_exists(iso_path));
    }
    return 0;
}
