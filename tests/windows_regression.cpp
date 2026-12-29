#include "app/theme.h"
#include "views/terminal_view.h"
#include "views/setup_window.h"
#include "virtualization/debian_installer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static unsigned failures = 0;

static void check(bool pass, const char* name) {
    std::printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    failures += !pass;
}

static void require(bool ok, const char* action) {
    if (!ok) {
        std::fprintf(stderr, "Cannot run %s (error %lu)\n", action, GetLastError());
        std::exit(2);
    }
}

static void prompt(const char* line, const char* name) {
    wchar_t temp[MAX_PATH]{}, path[MAX_PATH]{};
    require(GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"kap", 0, path), "installer log path");
    HANDLE log = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD count = 0;
    require(log != INVALID_HANDLE_VALUE && WriteFile(log, line, static_cast<DWORD>(std::strlen(line)), &count, nullptr),
            "write installer log");
    CloseHandle(log);
    HANDLE cancel = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    HANDLE running = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    LARGE_INTEGER due{};
    due.QuadPart = -25000000LL;
    require(cancel && running && SetWaitableTimer(cancel, &due, 0, nullptr, nullptr, FALSE),
            "installer timer");
    std::wstring message;
    DWORD result = wait_for_installer(running, nullptr, cancel, path, L"", &message);
    DeleteFileW(path);
    check(result == ERROR_INSTALL_FAILURE && !message.empty(), name);
    CloseHandle(running);
    CloseHandle(cancel);
}

static void set_clipboard(HWND window, const std::wstring& text) {
    require(OpenClipboard(window) && EmptyClipboard(), "open test clipboard");
    size_t size = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
    void* ptr = GlobalLock(mem);
    require(ptr != nullptr, "allocate clipboard buffer");
    std::memcpy(ptr, text.c_str(), size);
    GlobalUnlock(mem);
    require(SetClipboardData(CF_UNICODETEXT, mem) != nullptr, "write clipboard");
    CloseClipboard();
}

static std::wstring get_clipboard(HWND window) {
    require(OpenClipboard(window), "read test clipboard");
    HANDLE mem = GetClipboardData(CF_UNICODETEXT);
    const auto* ptr = static_cast<const wchar_t*>(GlobalLock(mem));
    require(ptr != nullptr, "get clipboard data");
    std::wstring result(ptr);
    GlobalUnlock(mem);
    CloseClipboard();
    return result;
}

static DWORD WINAPI watch_resize(void* event) {
    if (WaitForSingleObject(static_cast<HANDLE>(event), 5000) == WAIT_TIMEOUT) {
        std::puts("[FAIL] terminal resize still blocked after 5 seconds");
        std::fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    return 0;
}

static void terminal_tests(HWND parent) {
    std::string sent;
    std::wstring title;
    TerminalView::Callbacks callbacks{};
    unsigned inputs = 0;
    callbacks.on_input = [&](const char* s, size_t n) { sent.append(s, n); ++inputs; };
    callbacks.on_title = [&](const std::wstring& t) { title = t; };
    TerminalView view(parent, 96, 11, callbacks);
    require(view.handle() != nullptr, "create terminal");
    auto append = [&](const std::string& s) { view.append(s.data(),s.size()); };
    auto resize = [&](int width, int height) {
        require(MoveWindow(view.handle(), 0, 0, width, height, TRUE), "resize terminal");
    };
    resize(460, 240);
    int cols = view.cols();
    int rows = view.rows();
    auto copy_all = [&] {
        view.select_all();
        view.copy_selection();
        return get_clipboard(view.handle());
    };
    const std::string prefix(cols - 1, 'a');
    const std::wstring expected(cols - 1, L'a');
    append(prefix + " word\r\nnext");
    auto wanted = expected + L" word\r\nnext";
    check(copy_all().find(wanted) == 0, "soft wrap retains space and explicit newline");
    for (int i = 0; i < rows; ++i) append("\r\nlog");
    check(copy_all().find(wanted) == 0, "soft wrap survives scrolling into history");
    resize(540, 240);
    check(copy_all().find(wanted) == 0, "copy keeps logical lines after resize");
    resize(460, 240);
    view.reset();
    append(prefix + u8"中文\r\nnext");
    wanted = expected + L"中文\r\nnext";
    check(copy_all().find(wanted) == 0, "wide glyph wraps without a padding space");
    resize(540, 240);
    check(copy_all().find(wanted) == 0, "wide glyph wrap after resize");
    resize(460, 240);
    check(copy_all().find(wanted) == 0, "wide glyph wraps again without a synthetic space");
    view.reset();
    append("\033]2;first\xe4");
    check(title.empty(), "partial title is not published");
    append("\xb8\xadsecond\a");
    check(title == L"first中second", "title split inside a UTF-8 character");
    append("\033]2;\a");
    check(title.empty(), "empty title clears previous value");
    append("\033[?2004h");
    sent.clear();
    inputs = 0;
    set_clipboard(view.handle(), std::wstring(70000, L'x') + L"\r\n中\U0001F680");
    view.paste_clipboard();
    check(inputs == 1 && sent == "\033[200~" + std::string(70000, 'x') + u8"\r中\U0001F680\033[201~",
          "long bracketed paste is one complete operation");
    sent.clear();
    set_clipboard(view.handle(), std::wstring(1024 * 1024 + 1, L'x'));
    view.paste_clipboard();
    check(sent.empty(), "oversize paste sends no data or markers");
    view.reset();
    for (int i = 0; i < rows + 15; ++i) append(i % 2 ? u8"short中\r\n" : "\r\n");
    resize(540, 240);
    require(view.cols() > cols, "trigger normal screen reflow");
    append("\033[?1049h");
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE watcher = CreateThread(nullptr, 0, watch_resize, done, 0, nullptr);
    require(done && watcher, "resize watchdog");
    for (int i = 0; i < 3; ++i) {
        resize(540, 390);
        append("\033[?1049l");
        resize(540, 240);
        append("\033[?1049h");
    }
    resize(540, 390);
    SetEvent(done);
    WaitForSingleObject(watcher, INFINITE);
    CloseHandle(watcher);
    CloseHandle(done);
    check(view.rows() > rows, "increase height on alternate screen after reflow");
}

static void setup_tests(HWND parent) {
    int accepted = 0, cancelled = 0;
    SetupWindow dialog(parent, 96, {[&](const AppConfig&) { ++accepted; }, [&] { ++cancelled; }});
    require(dialog.handle() != nullptr, "create setup window");
    auto press = [&](WPARAM key) { SendMessageW(dialog.handle(), WM_KEYDOWN, key, 1); };
    dialog.show(SetupWindow::Mode::Reinstall, {});
    press(VK_RETURN);
    check(!accepted && cancelled == 1, "reinstall defaults to cancel");
    dialog.show(SetupWindow::Mode::Reinstall, {});
    press(VK_TAB);
    press(VK_RETURN);
    check(accepted == 1 && cancelled == 1, "Tab focuses the explicit reinstall action");
    dialog.show(SetupWindow::Mode::Initial, {});
    press(VK_RETURN);
    check(accepted == 2, "Enter still starts initial installation");
}

int wmain() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    prompt("Prompt: '?' for help> ", "control prompt");
    prompt("Network autoconfiguration failed\r\n[Press enter to continue] ",
           "DHCP failure exits instead of waiting for a key");
    prompt("Name server addresses:\r\nPrompt: '?' for help, default=> ",
           "DNS prompt with default exits instead of waiting for a key");
    theme::init_graphics();
    HWND parent = CreateWindowW(L"STATIC", L"Terminal test", WS_OVERLAPPEDWINDOW,
                                0, 0, 900, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    require(parent != nullptr, "create parent window");
    terminal_tests(parent);
    setup_tests(parent);
    DestroyWindow(parent);
    theme::shutdown_graphics();
    return failures ? 1 : 0;
}
