#include "socket.hpp"

#include "textlt/connect/network.hpp"

#include <utility>
#include <system_error>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/ip/v6_only.hpp>
#include <boost/asio/ip/multicast.hpp>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace textlt::connect::detail {
namespace {
namespace net = boost::asio;
using net::ip::tcp;
using net::ip::udp;
constexpr char kDiscoveryGroup6[] = "ff12::544c:5401";

constexpr char kDiscoveryGroup[] = "239.255.76.84";
constexpr std::uint16_t kDiscoveryPort = 47653;

#ifdef _WIN32
using AddressLength = int;

bool Retry() {
    const int error = WSAGetLastError();
    return error == WSAEWOULDBLOCK || error == WSAEINTR;
}

bool Connecting() {
    return WSAGetLastError() == WSAEWOULDBLOCK;
}

void InitializeSockets() {
    struct Runtime {
        int status;
        Runtime() {
            WSADATA data{};
            status = WSAStartup(MAKEWORD(2, 2), &data);
        }
        ~Runtime() {
            if (status == 0) {
                WSACleanup();
            }
        }
    };
    static const Runtime runtime;
    if (runtime.status != 0) {
        throw IoError::Connection;
    }
}
#else
using AddressLength = socklen_t;

bool Retry() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

bool Connecting() {
    return errno == EINPROGRESS || errno == EINTR;
}
#endif

int SocketError() {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

net::ip::address Address(const std::string& ip) {
    auto value = NormalizeAddress(ip);
    if (!value) throw IoError::Connection;
    boost::system::error_code ec;
    auto address = net::ip::make_address(*value, ec);
    if (ec) throw IoError::Connection;
    return address;
}

std::string Scoped(net::ip::address address, unsigned index = 0) {
    if (!address.is_v6() || !address.to_v6().is_link_local()) return address.to_string();
    auto v6 = address.to_v6();
    const auto zone = v6.scope_id() ? v6.scope_id() : index;
    v6.scope_id(0);
    return v6.to_string() + "%" + std::to_string(zone);
}

} // namespace

bool IsUnicast(const std::string& ip) {
    return NormalizeAddress(ip).has_value();
}

bool IsLanAddress(const std::string& ip) {
    const auto normalized = NormalizeAddress(ip);
    return normalized && normalized->compare(0, 4, "127.") != 0 && *normalized != "::1";
}

Socket::Socket(Handle handle) : handle_(handle) {
    if (!*this) {
        throw IoError::Connection;
    }

#ifdef _WIN32
    unsigned long nonblocking = 1;
    const bool configured = ioctlsocket(handle_, FIONBIO, &nonblocking) == 0;
#else
    const bool configured = fcntl(handle_, F_SETFL, O_NONBLOCK) == 0 &&
                            fcntl(handle_, F_SETFD, FD_CLOEXEC) == 0;
#endif
    if (!configured) {
        Close();
        throw IoError::Connection;
    }

#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    if (setsockopt(handle_, SOL_SOCKET, SO_NOSIGPIPE,
                   reinterpret_cast<const char*>(&enabled), sizeof(enabled)) != 0) {
        Close();
        throw IoError::Connection;
    }
#endif
}

Socket::~Socket() {
    Close();
}

Socket::Socket(Socket&& other) noexcept : group_index_(other.group_index_), handle_(std::exchange(other.handle_, Invalid)) {}

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        Close();
        group_index_ = other.group_index_;
        handle_ = std::exchange(other.handle_, Invalid);
    }
    return *this;
}

void Socket::Close() noexcept {
    if (!*this) {
        return;
    }
#ifdef _WIN32
    closesocket(handle_);
#else
    close(handle_);
#endif
    handle_ = Invalid;
}

Socket Socket::Open(const std::string& ip) {
#ifdef _WIN32
    InitializeSockets();
#endif
    return Socket(socket(Address(ip).is_v6() ? AF_INET6 : AF_INET, SOCK_STREAM, IPPROTO_TCP));
}

Socket Socket::JoinMulticast(const std::string& interface_ip, std::string* reason) try {
    net::io_context context;
    const auto local = Address(interface_ip);
    const bool v6 = local.is_v6();
    udp::socket channel(context, v6 ? udp::v6() : udp::v4());
    channel.set_option(net::socket_base::reuse_address(true));
    if (v6) channel.set_option(net::ip::v6_only(true));
#ifdef SO_REUSEPORT
    const int reuse = 1;
    if (setsockopt(channel.native_handle(), SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse)))
        throw IoError::Connection;
#endif
    channel.bind(udp::endpoint(v6 ? udp::v6() : udp::v4(), kDiscoveryPort));
    unsigned index = 0;
    if (v6) {
        for (const auto& item : ActiveNetworkAddresses())
            if (item.ip == Scoped(local)) index = item.index;
        if (!index) throw IoError::Connection;
#ifdef IPV6_MULTICAST_ALL
        const int all = 0;
        setsockopt(channel.native_handle(), IPPROTO_IPV6, IPV6_MULTICAST_ALL, &all, sizeof(all));
#endif
        channel.set_option(net::ip::multicast::join_group(net::ip::make_address_v6(kDiscoveryGroup6), index));
        channel.set_option(net::ip::multicast::outbound_interface(index));
    } else {
#ifdef IP_MULTICAST_ALL
        const int all = 0;
        setsockopt(channel.native_handle(), IPPROTO_IP, IP_MULTICAST_ALL, &all, sizeof(all));
#endif
        channel.set_option(net::ip::multicast::join_group(net::ip::make_address_v4(kDiscoveryGroup), local.to_v4()));
        channel.set_option(net::ip::multicast::outbound_interface(local.to_v4()));
    }
    channel.set_option(net::ip::multicast::hops(1));
    channel.set_option(net::ip::multicast::enable_loopback(true));
    Socket result(channel.release());
    result.group_index_ = index;
    return result;
} catch (const boost::system::system_error& error) {
    if (reason) *reason = " (" + std::to_string(error.code().value()) + ") " + error.code().message();
    throw IoError::Connection;
}

int Socket::Announce(std::string_view bytes) const {
    auto address = net::ip::make_address(kDiscoveryGroup);
    if (group_index_) {
        auto group = net::ip::make_address_v6(kDiscoveryGroup6);
        group.scope_id(group_index_);
        address = group;
    }
    const udp::endpoint group(address, kDiscoveryPort);
    const auto count = sendto(handle_, bytes.data(), static_cast<int>(bytes.size()), 0, group.data(),
           static_cast<AddressLength>(group.size()));
    return count < 0 ? SocketError() : 0;
}

int Socket::ReceiveAnnouncement(char* buffer, int size, std::string& source_ip) const {
    udp::endpoint source;
    AddressLength length = static_cast<AddressLength>(source.capacity());
    const auto received = recvfrom(handle_, buffer, size, 0, source.data(), &length);
    if (received <= 0) return 0;
    source.resize(length);
    const auto addr = source.address();
    if (addr.is_v6() && addr.to_v6().scope_id() && addr.to_v6().scope_id() != group_index_) return 0;
    source_ip = Scoped(addr, group_index_);
    return static_cast<int>(received);
}

Socket Socket::Listen(const std::string& ip, std::uint16_t port, std::string* reason) try {
    net::io_context context;
    const tcp::endpoint address(Address(ip), port);
    tcp::acceptor listener(context, address.protocol());
    if (address.address().is_v6()) listener.set_option(net::ip::v6_only(true));
#ifdef _WIN32
    const int enabled = 1;
    if (setsockopt(listener.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&enabled), sizeof(enabled))) throw IoError::Connection;
#else
    listener.set_option(net::socket_base::reuse_address(true));
#endif
    listener.bind(address);
    listener.listen(4);
    return Socket(listener.release());
} catch (const boost::system::system_error& error) {
    if (reason) *reason = " (" + std::to_string(error.code().value()) + ") " + error.code().message();
    throw IoError::Connection;
}

bool Socket::BeginConnect(const std::string& ip, std::uint16_t port) {
    const tcp::endpoint address(Address(ip), port);
    if (::connect(handle_, address.data(), static_cast<AddressLength>(address.size())) == 0) return true;
    if (!Connecting()) throw std::system_error(SocketError(), std::system_category());
    return false;
}

void Socket::FinishConnect() const {
    int error = 0;
    AddressLength length = sizeof(error);
    if (getsockopt(handle_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0)
        error = SocketError();
    if (error) throw std::system_error(error, std::system_category());
}

std::uint16_t Socket::LocalPort() const {
    tcp::endpoint address;
    AddressLength length = static_cast<AddressLength>(address.capacity());
    if (getsockname(handle_, address.data(), &length)) throw IoError::Connection;
    address.resize(length);
    return address.port();
}

Socket Socket::Accept(std::string* source) const {
    tcp::endpoint address;
    AddressLength length = static_cast<AddressLength>(address.capacity());
    const auto client = accept(handle_, address.data(), &length);
    if (client == Invalid && Retry()) return {};
    Socket result(client);
    address.resize(length);
    if (source) *source = Scoped(address.address());
    return result;
}

bool Socket::Ready(bool writing, int milliseconds) const {
#ifdef _WIN32
    fd_set ready, errors;
    FD_ZERO(&ready);
    FD_ZERO(&errors);
    FD_SET(handle_, &ready);
    FD_SET(handle_, &errors);
    timeval timeout{0, milliseconds * 1000};
    const int result = select(0, writing ? nullptr : &ready, writing ? &ready : nullptr,
                              &errors, &timeout);
#else
    pollfd descriptor{handle_, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
    const int result = poll(&descriptor, 1, milliseconds);
#endif
    if (result < 0 && !Retry()) {
        throw IoError::Connection;
    }
    return result > 0;
}

int Socket::Read(char* buffer, int size) const {
    const auto result = recv(handle_, buffer, size, 0);
    if (result < 0 && Retry()) {
        return -1;
    }
    if (result <= 0) {
        throw IoError::Connection;
    }
    return static_cast<int>(result);
}

int Socket::Write(const char* buffer, int size) const {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    const auto result = send(handle_, buffer, size, flags);
    if (result < 0 && Retry()) {
        return -1;
    }
    if (result <= 0) {
        throw IoError::Connection;
    }
    return static_cast<int>(result);
}

} // namespace textlt::connect::detail
