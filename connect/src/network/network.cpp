#include "textlt/connect/network.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/steady_timer.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <thread>
#include <tuple>
#ifdef _WIN32
#include <iphlpapi.h>
#include <ipifcons.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace textlt::connect {
namespace ip = boost::asio::ip;
using namespace std::chrono_literals;

namespace {
std::string Format(ip::address_v6 address, unsigned index) {
    address.scope_id(0);
    return address.to_string() + (address.is_link_local() ? "%" + std::to_string(index) : "");
}

void Append(NetworkSnapshot& out, const sockaddr* sa, const char* name, unsigned index, bool multicast) {
    if (!sa || !index) return;
    std::string value;
    if (sa->sa_family == AF_INET) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(sa);
        ip::address_v4 addr(ntohl(v4->sin_addr.s_addr));
        if (addr.is_loopback() || addr.to_bytes()[0] == 0 || addr.to_bytes()[0] >= 224) return;
        value = addr.to_string();
    } else if (sa->sa_family == AF_INET6) {
        ip::address_v6::bytes_type bytes{};
        std::memcpy(bytes.data(), &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, bytes.size());
        ip::address_v6 addr(bytes);
        if (addr.is_loopback() || addr.is_multicast() || addr.is_unspecified() || addr.is_v4_mapped()) return;
        value = Format(addr, index);
    } else return;
    out.push_back({name, value, index, multicast});
}
}

NetworkSnapshot ActiveNetworkAddresses() {
    NetworkSnapshot result;
#ifdef _WIN32
    ULONG size = 16384;
    std::vector<unsigned char> buffer;
    IP_ADAPTER_ADDRESSES* first = nullptr;
    for (int attempt = 0; attempt < 3; ++attempt) {
        buffer.resize(size);
        first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const auto code = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER, nullptr, first, &size);
        if (code == NO_ERROR) break;
        if (code != ERROR_BUFFER_OVERFLOW || attempt == 2) return {};
    }
    for (auto a = first; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto u = a->FirstUnicastAddress; u; u = u->Next) {
            const auto sa = u->Address.lpSockaddr;
            if (!sa || u->DadState != IpDadStatePreferred) continue;
            Append(result, sa, a->AdapterName, sa->sa_family == AF_INET ? a->IfIndex : a->Ipv6IfIndex,
                   !(a->Flags & IP_ADAPTER_NO_MULTICAST));
        }
    }
#else
    ifaddrs* first = nullptr;
    if (getifaddrs(&first)) return {};
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> owner(first, freeifaddrs);
    for (auto a = first; a; a = a->ifa_next) {
        if (!(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_RUNNING) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        Append(result, a->ifa_addr, a->ifa_name, if_nametoindex(a->ifa_name), a->ifa_flags & IFF_MULTICAST);
    }
#endif
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return std::tie(a.index, a.ip) < std::tie(b.index, b.ip);
    });
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

std::optional<std::string> NormalizeAddress(std::string value) {
    if (value.empty() || value.find('\0') != std::string::npos) return {};
    const auto zone = value.find('%');
    boost::system::error_code error;
    const auto addr = ip::make_address(value.substr(0, zone), error);
    if (error || addr.is_unspecified() || addr.is_multicast()) return {};
    if (addr.is_v4()) {
        const auto first = addr.to_v4().to_bytes()[0];
        if (!first || first >= 224 || zone != std::string::npos) return {};
        return addr.to_string();
    }
    auto v6 = addr.to_v6();
    if (v6.is_v4_mapped()) return {};
    if (!v6.is_link_local()) {
        if (zone != std::string::npos) return {};
        return addr.to_string();
    }
    if (zone == std::string::npos || zone + 1 == value.size()) return {};
    const auto suffix = value.substr(zone + 1);
    unsigned index = 0;
    const auto end = suffix.data() + suffix.size();
    const auto parsed = std::from_chars(suffix.data(), end, index);
    if (parsed.ec != std::errc{} || parsed.ptr != end) {
        index = 0;
        for (const auto& item : ActiveNetworkAddresses())
            if (item.name == suffix && item.ip.find(':') != std::string::npos) index = item.index;
    }
    if (!index) return {};
    return Format(v6, index);
}

std::string PersistentAddress(const std::string& address, const NetworkSnapshot& snapshot) {
    const auto zone = address.find('%');
    if (zone != std::string::npos) {
        for (const auto& item : snapshot)
            if (item.ip.find(':') != std::string::npos && address.substr(zone + 1) == std::to_string(item.index))
                return address.substr(0, zone + 1) + item.name;
    }
    return address;
}

std::optional<NetworkEndpoint> ParseNetworkEndpoint(std::string address, std::uint16_t port) {
    if (!address.empty() && address.front() == '[') {
        const auto end = address.find(']');
        if (end == std::string::npos) return {};
        if (end + 1 < address.size()) {
            if (address[end + 1] != ':') return {};
            const auto last = address.data() + address.size();
            const auto parsed = std::from_chars(address.data() + end + 2, last, port);
            if (parsed.ec != std::errc{} || parsed.ptr != last) return {};
        }
        address = address.substr(1, end - 1);
        if (address.find(':') == std::string::npos) return {};
    }
    const auto ip = NormalizeAddress(address);
    if (!ip || !port) return {};
    return NetworkEndpoint{*ip, port};
}

std::vector<std::string> NativeAddresses(const NetworkSnapshot& snapshot, const std::string& preferred,
                                         const std::string& configured) {
    if (!configured.empty()) return {NormalizeAddress(configured).value_or(configured)};
    if (snapshot.empty()) return {};
    auto selected = std::find_if(snapshot.begin(), snapshot.end(), [&](const auto& a) { return a.ip == preferred; });
    if (selected == snapshot.end()) selected = snapshot.begin();
    std::vector<std::string> result{selected->ip};
    for (const auto& item : snapshot)
        if (item.name == selected->name && item.ip != selected->ip) result.push_back(item.ip);
    return result;
}

struct NetworkMonitor::State {
    boost::asio::io_context io;
    boost::asio::steady_timer timer{io};
    std::function<void()> changed;
    std::function<NetworkSnapshot()> snapshot;
    NetworkSnapshot last;
    std::chrono::system_clock::time_point checked = std::chrono::system_clock::now();
    std::chrono::steady_clock::time_point retry{};
    std::chrono::seconds delay{1};
    std::thread worker;

    void Poll() {
        timer.expires_after(2s);
        timer.async_wait([this](auto error) {
            if (error) return;
            auto current = snapshot();
            const auto now = std::chrono::system_clock::now();
            const bool reset = last != current || now - checked > 6s || now < checked;
            checked = now;
            last = std::move(current);
            if (reset || (retry != decltype(retry){} && std::chrono::steady_clock::now() >= retry)) {
                retry = {};
                if (reset) delay = 1s;
                changed();
            }
            Poll();
        });
    }
};

NetworkMonitor::NetworkMonitor(std::function<void()> changed, std::function<NetworkSnapshot()> snapshot)
    : state_(std::make_unique<State>()) {
    state_->snapshot = std::move(snapshot);
    state_->last = state_->snapshot();
    state_->changed = std::move(changed);
    state_->Poll();
    state_->worker = std::thread([this] { state_->io.run(); });
}

void NetworkMonitor::Retry() {
    boost::asio::post(state_->io, [this] {
        state_->retry = std::chrono::steady_clock::now() + state_->delay;
        state_->delay = std::min(30s, state_->delay * 2);
    });
}

NetworkMonitor::~NetworkMonitor() {
    state_->io.stop();
    state_->worker.join();
}
} // namespace textlt::connect
