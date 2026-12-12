#pragma once

#include <winsock2.h>
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

class VncClient {
public:
    VncClient();
    ~VncClient();

    VncClient(const VncClient&) = delete;
    VncClient& operator=(const VncClient&) = delete;

    uint16_t listen_loopback();
    bool accept_and_start(HANDLE process, HANDLE cancel, std::function<void()> on_frame);
    void close();

    bool connected() const { return connected_.load(); }
    bool snapshot(std::vector<uint32_t>& out_pixels, int& out_width, int& out_height) const;

    void send_key(bool down, uint32_t keysym, uint32_t xt_keycode);
    void send_pointer(uint8_t button_mask, uint16_t x, uint16_t y);

private:
    static DWORD WINAPI reader_entry(void* context);
    DWORD reader_loop();
    bool recv_exact(void* buffer, size_t length);
    bool send_all(const void* buffer, size_t length);
    bool send_update_request(bool incremental);
    void close_sockets();

    SOCKET listener_ = INVALID_SOCKET;
    SOCKET socket_ = INVALID_SOCKET;
    HANDLE thread_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> ext_key_supported_{false};
    std::function<void()> on_frame_;

    mutable SRWLOCK send_lock_ = SRWLOCK_INIT;
    mutable SRWLOCK fb_lock_ = SRWLOCK_INIT;
    int width_ = 0;
    int height_ = 0;
    std::vector<uint32_t> pixels_;
};
