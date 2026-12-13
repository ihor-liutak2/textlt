#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace textlt::connect {

struct NetworkAddress {
    std::string name, ip;
    unsigned index;
    bool multicast;
    bool operator==(const NetworkAddress& other) const {
        return index == other.index && name == other.name && ip == other.ip && multicast == other.multicast;
    }
};

using NetworkSnapshot = std::vector<NetworkAddress>;
NetworkSnapshot ActiveNetworkAddresses();
// Select the preferred adapter only. An explicit address always pins the bind.
std::vector<std::string> NativeAddresses(const NetworkSnapshot& snapshot, const std::string& preferred,
                                         const std::string& configured);
std::optional<std::string> NormalizeAddress(std::string ip);
std::string PersistentAddress(const std::string& ip, const NetworkSnapshot& snapshot);
struct NetworkEndpoint {
    std::string ip;
    std::uint16_t port;
};
std::optional<NetworkEndpoint> ParseNetworkEndpoint(std::string address, std::uint16_t port);

class NetworkMonitor {
public:
    explicit NetworkMonitor(std::function<void()> changed,
                            std::function<NetworkSnapshot()> snapshot = ActiveNetworkAddresses);
    ~NetworkMonitor();
    void Retry();
private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace textlt::connect
