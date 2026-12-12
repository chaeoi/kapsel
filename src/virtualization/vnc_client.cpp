#include "vnc_client.h"

#include <ws2tcpip.h>
#include <algorithm>
#include <cstring>

namespace {
struct WinsockInit {
    WinsockInit()
    {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockInit() { WSACleanup(); }
};

void ensure_winsock()
{
    static WinsockInit instance;
    (void)instance;
}

uint16_t read_be16(const uint8_t* p)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t read_be32(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void write_be16(uint8_t* p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xff);
}

void write_be32(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xff);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xff);
    p[3] = static_cast<uint8_t>(v & 0xff);
}
}

VncClient::VncClient()
{
    ensure_winsock();
}

VncClient::~VncClient()
{
    close();
}

uint16_t VncClient::listen_loopback()
{
    close();
    stop_ = false;
    listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener_ == INVALID_SOCKET) return 0;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(listener_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listener_, 1) != 0) {
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
        return 0;
    }
    int len = sizeof(addr);
    if (getsockname(listener_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
        return 0;
    }
    return ntohs(addr.sin_port);
}

bool VncClient::accept_and_start(HANDLE process, HANDLE cancel, std::function<void()> on_frame)
{
    if (listener_ == INVALID_SOCKET) return false;
    const HANDLE waits[] = {process, cancel};
    const auto deadline = GetTickCount64() + 12000;
    while (GetTickCount64() < deadline) {
        fd_set read_set{};
        FD_ZERO(&read_set);
        FD_SET(listener_, &read_set);
        timeval tv{0, 30000};
        const int ready = select(0, &read_set, nullptr, nullptr, &tv);
        if (ready > 0 && FD_ISSET(listener_, &read_set)) {
            sockaddr_in peer{};
            int peer_len = sizeof(peer);
            SOCKET client = accept(listener_, reinterpret_cast<sockaddr*>(&peer), &peer_len);
            if (client != INVALID_SOCKET) {
                if (peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                    socket_ = client;
                    break;
                }
                closesocket(client);
            }
        }
        if (WaitForMultipleObjects(2, waits, FALSE, 0) != WAIT_TIMEOUT) break;
    }
    closesocket(listener_);
    listener_ = INVALID_SOCKET;
    if (socket_ == INVALID_SOCKET) return false;

    const BOOL nodelay = TRUE;
    setsockopt(socket_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
    const DWORD timeout_ms = 5000;
    setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    char version[12]{};
    if (!recv_exact(version, sizeof(version)) || std::memcmp(version, "RFB ", 4) != 0) {
        close_sockets();
        return false;
    }
    const char client_ver[] = "RFB 003.008\n";
    if (!send_all(client_ver, 12)) {
        close_sockets();
        return false;
    }
    uint8_t num_sec = 0;
    if (!recv_exact(&num_sec, 1) || num_sec == 0) {
        close_sockets();
        return false;
    }
    std::vector<uint8_t> sec_types(num_sec);
    if (!recv_exact(sec_types.data(), num_sec)) {
        close_sockets();
        return false;
    }
    if (std::find(sec_types.begin(), sec_types.end(), uint8_t{1}) == sec_types.end()) {
        close_sockets();
        return false;
    }
    const uint8_t sec_none = 1;
    uint8_t sec_result[4]{};
    if (!send_all(&sec_none, 1) || !recv_exact(sec_result, 4) || read_be32(sec_result) != 0) {
        close_sockets();
        return false;
    }
    const uint8_t shared_flag = 0;
    uint8_t server_init[24]{};
    if (!send_all(&shared_flag, 1) || !recv_exact(server_init, sizeof(server_init))) {
        close_sockets();
        return false;
    }
    const int init_w = read_be16(server_init);
    const int init_h = read_be16(server_init + 2);
    const uint32_t name_len = read_be32(server_init + 20);
    if (name_len > 4096 || init_w <= 0 || init_h <= 0 || init_w > 4096 || init_h > 4096) {
        close_sockets();
        return false;
    }
    if (name_len > 0) {
        std::vector<char> skip(name_len);
        if (!recv_exact(skip.data(), name_len)) {
            close_sockets();
            return false;
        }
    }

    // Request 32-bit BGRA little-endian (matches Windows BI_RGB 32-bit DIB directly).
    uint8_t set_pf[20]{};
    set_pf[0] = 0; // SetPixelFormat
    set_pf[4] = 32; // bits-per-pixel
    set_pf[5] = 24; // depth
    set_pf[6] = 0;  // little-endian
    set_pf[7] = 1;  // true-color
    write_be16(set_pf + 8, 255);  // red-max
    write_be16(set_pf + 10, 255); // green-max
    write_be16(set_pf + 12, 255); // blue-max
    set_pf[14] = 16; // red-shift
    set_pf[15] = 8;  // green-shift
    set_pf[16] = 0;  // blue-shift
    if (!send_all(set_pf, sizeof(set_pf))) {
        close_sockets();
        return false;
    }

    // SetEncodings: Raw (0), CopyRect (1), DesktopSize (-223), QEMU ExtendedKeyEvent (-258).
    const int32_t encodings[] = {0, 1, -223, -258};
    uint8_t set_enc[4 + sizeof(encodings)]{};
    set_enc[0] = 2;
    write_be16(set_enc + 2, static_cast<uint16_t>(sizeof(encodings) / sizeof(encodings[0])));
    for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); ++i)
        write_be32(set_enc + 4 + i * 4, static_cast<uint32_t>(encodings[i]));
    if (!send_all(set_enc, sizeof(set_enc))) {
        close_sockets();
        return false;
    }

    const DWORD no_timeout = 0;
    setsockopt(socket_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&no_timeout), sizeof(no_timeout));

    AcquireSRWLockExclusive(&fb_lock_);
    width_ = init_w;
    height_ = init_h;
    pixels_.assign(static_cast<size_t>(init_w) * init_h, 0xff000000u);
    ReleaseSRWLockExclusive(&fb_lock_);

    on_frame_ = std::move(on_frame);
    connected_ = true;
    thread_ = CreateThread(nullptr, 0, reader_entry, this, 0, nullptr);
    if (!thread_) {
        connected_ = false;
        close_sockets();
        return false;
    }
    return true;
}

void VncClient::close_sockets()
{
    if (listener_ != INVALID_SOCKET) {
        closesocket(listener_);
        listener_ = INVALID_SOCKET;
    }
    if (socket_ != INVALID_SOCKET) {
        shutdown(socket_, SD_BOTH);
        closesocket(socket_);
        socket_ = INVALID_SOCKET;
    }
}

void VncClient::close()
{
    stop_ = true;
    connected_ = false;
    close_sockets();
    if (thread_) {
        WaitForSingleObject(thread_, 3000);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    on_frame_ = nullptr;
}

bool VncClient::snapshot(std::vector<uint32_t>& out_pixels, int& out_width, int& out_height) const
{
    AcquireSRWLockShared(&fb_lock_);
    const bool ok = width_ > 0 && height_ > 0 && !pixels_.empty();
    if (ok) {
        out_width = width_;
        out_height = height_;
        out_pixels = pixels_;
    }
    ReleaseSRWLockShared(&fb_lock_);
    return ok;
}

bool VncClient::recv_exact(void* buffer, size_t length)
{
    auto* bytes = static_cast<char*>(buffer);
    size_t offset = 0;
    while (offset < length && !stop_) {
        const int received = recv(socket_, bytes + offset,
                                  static_cast<int>(std::min<size_t>(length - offset, 65536)), 0);
        if (received <= 0) return false;
        offset += static_cast<size_t>(received);
    }
    return offset == length;
}

bool VncClient::send_all(const void* buffer, size_t length)
{
    AcquireSRWLockExclusive(&send_lock_);
    const auto* bytes = static_cast<const char*>(buffer);
    size_t offset = 0;
    bool ok = socket_ != INVALID_SOCKET && !stop_;
    while (ok && offset < length) {
        const int sent = send(socket_, bytes + offset,
                              static_cast<int>(std::min<size_t>(length - offset, 65536)), 0);
        if (sent <= 0) ok = false;
        else offset += static_cast<size_t>(sent);
    }
    ReleaseSRWLockExclusive(&send_lock_);
    return ok;
}

bool VncClient::send_update_request(bool incremental)
{
    AcquireSRWLockShared(&fb_lock_);
    const uint16_t w = static_cast<uint16_t>(width_);
    const uint16_t h = static_cast<uint16_t>(height_);
    ReleaseSRWLockShared(&fb_lock_);
    uint8_t msg[10]{};
    msg[0] = 3; // FramebufferUpdateRequest
    msg[1] = incremental ? 1 : 0;
    write_be16(msg + 6, w);
    write_be16(msg + 8, h);
    return send_all(msg, sizeof(msg));
}

void VncClient::send_key(bool down, uint32_t keysym, uint32_t xt_keycode)
{
    if (!connected_) return;
    if (ext_key_supported_ && xt_keycode) {
        uint8_t msg[12]{};
        msg[0] = 255; // QEMU Client Message
        msg[1] = 0;   // ExtendedKeyEvent
        write_be16(msg + 2, down ? 1 : 0);
        write_be32(msg + 4, keysym);
        write_be32(msg + 8, xt_keycode);
        send_all(msg, sizeof(msg));
    } else if (keysym) {
        uint8_t msg[8]{};
        msg[0] = 4; // Standard KeyEvent
        msg[1] = down ? 1 : 0;
        write_be32(msg + 4, keysym);
        send_all(msg, sizeof(msg));
    }
}

void VncClient::send_pointer(uint8_t button_mask, uint16_t x, uint16_t y)
{
    if (!connected_) return;
    uint8_t msg[6]{};
    msg[0] = 5; // PointerEvent
    msg[1] = button_mask;
    write_be16(msg + 2, x);
    write_be16(msg + 4, y);
    send_all(msg, sizeof(msg));
}

DWORD WINAPI VncClient::reader_entry(void* context)
{
    return static_cast<VncClient*>(context)->reader_loop();
}

DWORD VncClient::reader_loop()
{
    if (!send_update_request(false)) {
        connected_ = false;
        return 0;
    }
    std::vector<uint32_t> scratch;
    while (!stop_) {
        uint8_t msg_type = 0;
        if (!recv_exact(&msg_type, 1)) break;
        if (msg_type == 0) { // FramebufferUpdate
            uint8_t header[3]{};
            if (!recv_exact(header, 3)) break;
            const uint16_t rect_count = read_be16(header + 1);
            bool resized = false;
            bool dirty = false;
            for (uint16_t r = 0; r < rect_count; ++r) {
                uint8_t rect_hdr[12]{};
                if (!recv_exact(rect_hdr, sizeof(rect_hdr))) {
                    stop_ = true;
                    break;
                }
                const int rx = read_be16(rect_hdr);
                const int ry = read_be16(rect_hdr + 2);
                const int rw = read_be16(rect_hdr + 4);
                const int rh = read_be16(rect_hdr + 6);
                const int32_t encoding = static_cast<int32_t>(read_be32(rect_hdr + 8));

                if (encoding == -258) { // QEMU ExtendedKeyEvent supported
                    ext_key_supported_ = true;
                } else if (encoding == -223) { // DesktopSize
                    if (rw > 0 && rh > 0 && rw <= 4096 && rh <= 4096) {
                        AcquireSRWLockExclusive(&fb_lock_);
                        width_ = rw;
                        height_ = rh;
                        pixels_.assign(static_cast<size_t>(rw) * rh, 0xff000000u);
                        ReleaseSRWLockExclusive(&fb_lock_);
                        resized = true;
                        dirty = true;
                    }
                } else if (encoding == 0) { // Raw
                    const size_t count = static_cast<size_t>(rw) * rh;
                    if (count > 4096u * 4096u) {
                        stop_ = true;
                        break;
                    }
                    scratch.resize(count);
                    if (count && !recv_exact(scratch.data(), count * 4)) {
                        stop_ = true;
                        break;
                    }
                    AcquireSRWLockExclusive(&fb_lock_);
                    for (int row = 0; row < rh; ++row) {
                        if (ry + row >= height_) break;
                        const int cols = std::min(rw, width_ - rx);
                        if (cols > 0) {
                            std::memcpy(&pixels_[static_cast<size_t>(ry + row) * width_ + rx],
                                        &scratch[static_cast<size_t>(row) * rw],
                                        static_cast<size_t>(cols) * 4);
                        }
                    }
                    ReleaseSRWLockExclusive(&fb_lock_);
                    dirty = true;
                } else if (encoding == 1) { // CopyRect
                    uint8_t src[4]{};
                    if (!recv_exact(src, 4)) {
                        stop_ = true;
                        break;
                    }
                    const int sx = read_be16(src);
                    const int sy = read_be16(src + 2);
                    AcquireSRWLockExclusive(&fb_lock_);
                    if (sx + rw <= width_ && sy + rh <= height_ && rx + rw <= width_ && ry + rh <= height_) {
                        scratch.resize(static_cast<size_t>(rw) * rh);
                        for (int row = 0; row < rh; ++row) {
                            std::memcpy(&scratch[static_cast<size_t>(row) * rw],
                                        &pixels_[static_cast<size_t>(sy + row) * width_ + sx],
                                        static_cast<size_t>(rw) * 4);
                        }
                        for (int row = 0; row < rh; ++row) {
                            std::memcpy(&pixels_[static_cast<size_t>(ry + row) * width_ + rx],
                                        &scratch[static_cast<size_t>(row) * rw],
                                        static_cast<size_t>(rw) * 4);
                        }
                    }
                    ReleaseSRWLockExclusive(&fb_lock_);
                    dirty = true;
                } else {
                    stop_ = true;
                    break;
                }
            }
            if (stop_) break;
            if (dirty && on_frame_) on_frame_();
            if (!send_update_request(!resized)) break;
        } else if (msg_type == 1) { // SetColourMapEntries
            uint8_t hdr[5]{};
            if (!recv_exact(hdr, 5)) break;
            const uint16_t count = read_be16(hdr + 3);
            std::vector<uint8_t> skip(static_cast<size_t>(count) * 6);
            if (!skip.empty() && !recv_exact(skip.data(), skip.size())) break;
        } else if (msg_type == 2) { // Bell
            // Ignore
        } else if (msg_type == 3) { // ServerCutText
            uint8_t hdr[7]{};
            if (!recv_exact(hdr, 7)) break;
            const uint32_t len = read_be32(hdr + 3);
            if (len > 1024 * 1024) break;
            std::vector<uint8_t> skip(len);
            if (len && !recv_exact(skip.data(), len)) break;
        } else {
            break;
        }
    }
    connected_ = false;
    return 0;
}
