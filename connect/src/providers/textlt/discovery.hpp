#pragma once

#include "protocol.hpp"
#include "textlt/connect/network.hpp"

#include <map>
#include <mutex>

namespace textlt::connect::detail {

using PeerEndpoint = NetworkEndpoint;
using Candidates = std::vector<PeerEndpoint>;
using ReportNetwork = std::function<void(std::string)>;

bool ValidDiscoveryId(std::string_view id);
bool ValidDiscoveryName(std::string_view name);

class ListenerSet {
public:
    void Bind(const std::vector<std::string>& ips, std::uint16_t port, const ReportNetwork& report = {});
    Socket Accept(std::string* source = nullptr) const;
    explicit operator bool() const { return !sockets_.empty(); }
    std::uint16_t Port() const { return sockets_.front().LocalPort(); }
    std::vector<std::string> addresses;
private:
    std::vector<Socket> sockets_;
};

Socket ConnectFirst(Candidates candidates, PeerEndpoint& selected, Deadline deadline,
                    const std::atomic<bool>& stopping, const std::atomic<bool>& cancelled,
                    const ReportNetwork& report = {});

class PeerDirectory {
public:
    PeerDirectory(std::string local_id, bool pairing, bool loopback)
        : pairing_(pairing), loopback_(loopback), local_id_(std::move(local_id)) {}
    void Observe(std::string_view bytes, std::string ip, Deadline now, const ProviderEventSink& sink);
    void Expire(Deadline now, const ProviderEventSink& sink);
    Candidates FindCompatiblePeers(const std::string& id, Deadline now = Clock::now()) const;
    void Remember(const PeerEndpoint& selected);

private:
    struct Entry {
        Peer peer;
        PeerEndpoint endpoint;
        Deadline expires;
        Deadline files_expire;
    };
    bool pairing_, loopback_;
    std::string local_id_;
    mutable std::mutex mutex_;
    std::map<std::string, std::vector<Entry>> peers_;
    std::string preferred_;
};

class Discovery {
public:
    Discovery(const TextLTDiscoveryOptions& options, std::uint16_t listen_port, bool pairing = false,
              const ReportNetwork& report = {});
    void Poll(const ProviderEventSink& sink);
    void Run(const std::atomic<bool>& stopping, const ProviderEventSink& sink);
    Candidates FindCompatiblePeers(const std::string& id) const { return directory_.FindCompatiblePeers(id); }
    void Remember(const PeerEndpoint& selected) { directory_.Remember(selected); }

private:
    PeerDirectory directory_;
    ReportNetwork report_;
    std::vector<std::string> interfaces_;
    Deadline next_announcement_{};
    std::vector<Socket> sockets_;
    std::string announcement_;
    std::string file_announcement_;
};

} // namespace textlt::connect::detail
