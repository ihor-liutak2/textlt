#pragma once

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace textlt::connect::detail {

using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
constexpr int kPollMilliseconds = 25;

bool IsUnicast(const std::string& ip);
bool IsLanAddress(const std::string& ip);

enum class IoError { Connection, Timeout, Cancelled };

class Socket {
public:
#ifdef _WIN32
    using Handle = SOCKET;
    static constexpr Handle Invalid = INVALID_SOCKET;
#else
    using Handle = int;
    static constexpr Handle Invalid = -1;
#endif

    Socket() = default;
    ~Socket();
    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;

    static Socket Listen(const std::string& ip, std::uint16_t port, std::string* reason = nullptr);
    static Socket Open(const std::string& ip);
    static Socket JoinMulticast(const std::string& interface_ip, std::string* reason = nullptr);
    int Announce(std::string_view bytes) const;
    int ReceiveAnnouncement(char* buffer, int size, std::string& source_ip) const;
    bool BeginConnect(const std::string& ip, std::uint16_t port);
    void FinishConnect() const;
    Socket Accept(std::string* source = nullptr) const;
    std::uint16_t LocalPort() const;
    bool Ready(bool writing, int milliseconds) const;
    // Returns -1 when the operation should be retried.
    int Read(char* buffer, int size) const;
    int Write(const char* buffer, int size) const;

    explicit operator bool() const { return handle_ != Invalid; }

private:
    explicit Socket(Handle handle);
    void Close() noexcept;
    unsigned group_index_ = 0;
    Handle handle_ = Invalid;
};

} // namespace textlt::connect::detail
