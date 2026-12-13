#include "discovery.hpp"

#include <algorithm>
#include <thread>
#include <set>
#include <system_error>
#include <utility>

namespace textlt::connect::detail {
namespace {

constexpr std::string_view kPairMagic = "TLTP";
constexpr std::string_view kMagic = "TLTD";
constexpr std::string_view kFileMagic = "TLTF";
constexpr char kDiscoveryVersion = 1;
constexpr std::size_t kHeaderSize = 10;
constexpr std::size_t kMaxName = 96;
constexpr std::size_t kMaxPeers = 128;
constexpr auto kAnnounceInterval = std::chrono::seconds(1);
constexpr auto kPeerLifetime = std::chrono::seconds(5);

unsigned char Byte(std::string_view bytes, std::size_t index) {
    return static_cast<unsigned char>(bytes[index]);
}

} // namespace

bool ValidDiscoveryId(std::string_view id) {
    return id != kTextLTManualPeerId && ValidTransferId(id);
}

bool ValidDiscoveryName(std::string_view name) {
    return !name.empty() && name.size() <= kMaxName && ValidUtf8(name) &&
           std::none_of(name.begin(), name.end(), [](unsigned char byte) {
               return byte < 32 || byte == 127;
           });
}

void ListenerSet::Bind(const std::vector<std::string>& ips, std::uint16_t port, const ReportNetwork& report) {
    for (const auto& ip : ips) {
        std::string reason;
        try {
            auto socket = Socket::Listen(ip, port, &reason);
            if (!port) port = socket.LocalPort();
            sockets_.push_back(std::move(socket));
            addresses.push_back(ip);
            if (report) report("TCP listening on " + ip + " port " + std::to_string(port));
        } catch (IoError) {
            if (report) report("TCP bind failed on " + ip + " port " + std::to_string(port) + reason);
        }
    }
    if (sockets_.empty()) throw IoError::Connection;
}

Socket ListenerSet::Accept(std::string* source) const {
    for (const auto& socket : sockets_) {
        if (socket.Ready(false, 0)) return socket.Accept(source);
    }
    return {};
}

// Race only TCP. The winner alone enters TLS and the application protocol.
Socket ConnectFirst(Candidates candidates, PeerEndpoint& selected, Deadline deadline,
                    const std::atomic<bool>& stopping, const std::atomic<bool>& cancelled,
                    const ReportNetwork& report) {
    std::vector<std::pair<PeerEndpoint, Socket>> pending;
    std::size_t next = 0;
    Deadline launch{};
    while (next < candidates.size() || !pending.empty()) {
        if (stopping || cancelled) throw IoError::Cancelled;
        if (Clock::now() >= deadline) throw IoError::Timeout;
        if (next < candidates.size() && (pending.empty() || Clock::now() >= launch)) {
            const auto& address = candidates[next++];
            try {
                auto socket = Socket::Open(address.ip);
                if (socket.BeginConnect(address.ip, address.port)) {
                    selected = address;
                    return socket;
                }
                pending.emplace_back(address, std::move(socket));
                launch = Clock::now() + std::chrono::milliseconds(250);
            } catch (const std::system_error& error) {
                if (report) report("TCP connect failed on " + address.ip + " (" +
                    std::to_string(error.code().value()) + ") " + error.what());
                continue;
            } catch (IoError) {
                if (report) report("TCP connect failed on " + address.ip);
                continue;
            }
        }
        for (auto it = pending.begin(); it != pending.end();) {
            try {
                if (!it->second.Ready(true, 0)) {
                    ++it;
                    continue;
                }
                it->second.FinishConnect();
                selected = it->first;
                return std::move(it->second);
            } catch (const std::system_error& error) {
                if (report) report("TCP connect failed on " + it->first.ip + " (" +
                    std::to_string(error.code().value()) + ") " + error.what());
                it = pending.erase(it);
                launch = {};
            } catch (IoError) {
                if (report) report("TCP connect failed on " + it->first.ip);
                it = pending.erase(it);
                launch = {};
            }
        }
        if (!pending.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    throw IoError::Connection;
}

Discovery::Discovery(const TextLTDiscoveryOptions& options, std::uint16_t listen_port, bool pairing,
                     const ReportNetwork& report)
    : directory_(options.local_peer_id, pairing, pairing && options.interface_ip == "127.0.0.1"), report_(report) {
    const auto& local_id = options.local_peer_id;
    const auto snapshot = ActiveNetworkAddresses();
    std::set<unsigned> joined_v6;
    auto addresses = options.additional_interfaces;
    addresses.insert(addresses.begin(), options.interface_ip);
    for (const auto& ip : addresses) {
        std::string reason;
        try {
            unsigned index = 0;
            if (ip.find(':') != std::string::npos) {
                const auto normalized = NormalizeAddress(ip);
                for (const auto& item : snapshot)
                    if (item.ip == normalized) index = item.index;
                if (joined_v6.count(index)) continue;
            }
            sockets_.push_back(Socket::JoinMulticast(ip, &reason));
            interfaces_.push_back(ip);
            if (index) joined_v6.insert(index);
            if (report) report("Multicast joined on " + ip);
        } catch (IoError) {
            if (report) report("Multicast unavailable on " + ip + reason);
        }
    }
    if (sockets_.empty()) throw IoError::Connection;
    if (listen_port != 0) {
        announcement_ = pairing ? kPairMagic : kMagic;
        announcement_.push_back(kDiscoveryVersion);
        announcement_.push_back(static_cast<char>(kTextProtocolVersion));
        announcement_.push_back(static_cast<char>(listen_port >> 8));
        announcement_.push_back(static_cast<char>(listen_port));
        announcement_.push_back(static_cast<char>(local_id.size()));
        announcement_.push_back(static_cast<char>(options.display_name.size()));
        announcement_ += local_id;
        announcement_ += options.display_name;
        if (pairing) return;
        file_announcement_ = announcement_;
        file_announcement_.replace(0, kMagic.size(), kFileMagic);
        file_announcement_[5] = static_cast<char>(kFileProtocolVersion);
    }
}

Candidates PeerDirectory::FindCompatiblePeers(const std::string& id, Deadline now) const {
    std::lock_guard lock(mutex_);
    Candidates result;
    const auto found = peers_.find(id);
    if (found == peers_.end()) return result;
    for (const auto& entry : found->second) {
        if (entry.expires > now && (entry.peer.protocol_version == kTextProtocolVersion ||
            entry.peer.protocol_version == kFileProtocolVersion)) result.push_back(entry.endpoint);
    }
    const auto rank = [&](const auto& e) {
        return e.ip == preferred_ ? 0 : e.ip.find(':') != std::string::npos ? 1 : 2;
    };
    std::stable_sort(result.begin(), result.end(), [&](auto& a, auto& b) { return rank(a) < rank(b); });
    if (result.size() > 2) {
        const auto v6 = [](const auto& e) { return e.ip.find(':') != std::string::npos; };
        auto alternate = std::find_if(result.begin() + 1, result.end(),
            [&](const auto& e) { return v6(e) != v6(result.front()); });
        if (alternate != result.end()) std::iter_swap(result.begin() + 1, alternate);
    }
    return result;
}

void PeerDirectory::Remember(const PeerEndpoint& selected) {
    std::lock_guard lock(mutex_);
    preferred_ = selected.ip;
}

void PeerDirectory::Observe(std::string_view bytes, std::string ip, Deadline now, const ProviderEventSink& sink) {
    const auto magic = bytes.substr(0, kMagic.size());
    const bool file_announcement = magic == kFileMagic;
    if (bytes.size() < kHeaderSize || (pairing_ ? magic != kPairMagic : (!file_announcement && magic != kMagic)) ||
        bytes[4] != kDiscoveryVersion || (loopback_ ? ip != "127.0.0.1" : !IsLanAddress(ip)) ||
        (file_announcement && Byte(bytes, 5) != kFileProtocolVersion)) {
        return;
    }
    const auto port = static_cast<std::uint16_t>((Byte(bytes, 6) << 8) | Byte(bytes, 7));
    const auto id_length = Byte(bytes, 8);
    const auto name_length = Byte(bytes, 9);
    if (port == 0 || Byte(bytes, 5) == 0 || bytes.size() != kHeaderSize + id_length + name_length) {
        return;
    }
    const auto id = bytes.substr(kHeaderSize, id_length);
    const auto name = bytes.substr(kHeaderSize + id_length, name_length);
    if (id == local_id_ || !ValidDiscoveryId(id) || !ValidDiscoveryName(name)) {
        return;
    }

    Peer peer{{kTextLTProviderId, std::string(id)}, std::string(name), true,
              {{kTextTypeId, {}}}, Byte(bytes, 5)};
    {
        std::lock_guard lock(mutex_);
        const auto& key = peer.identity.peer_id;
        if (!peers_.count(key) && peers_.size() >= kMaxPeers) return;
        auto& entries = peers_[key];
        auto previous = std::find_if(entries.begin(), entries.end(), [&](const auto& e) {
            return e.endpoint.ip == ip;
        });
        const bool fresh = previous == entries.end();
        if (fresh && entries.size() >= 8) return;
        const auto files_expire = file_announcement ? now + kPeerLifetime :
            !fresh && previous->endpoint.port == port ? previous->files_expire : Deadline{};
        if (files_expire > now) {
            peer.protocol_version = kFileProtocolVersion;
            peer.capabilities.push_back({kFileTypeId, {}});
        }
        const bool changed = entries.empty() || (!fresh && (previous->endpoint.port != port ||
            previous->peer.display_name != peer.display_name || previous->peer.protocol_version != peer.protocol_version));
        Entry entry{peer, {std::move(ip), port}, now + kPeerLifetime, files_expire};
        if (fresh) entries.push_back(std::move(entry));
        else *previous = std::move(entry);
        if (!changed) return;
    }
    sink(peer);
}

void PeerDirectory::Expire(Deadline now, const ProviderEventSink& sink) {
    std::vector<Peer> expired;
    {
        std::lock_guard lock(mutex_);
        for (auto peer = peers_.begin(); peer != peers_.end();) {
            auto& entries = peer->second;
            const auto end = std::remove_if(entries.begin(), entries.end(),
                [&](const auto& entry) { return entry.expires <= now; });
            if (end != entries.begin()) {
                entries.erase(end, entries.end());
                ++peer;
                continue;
            }
            auto& offline = entries.front().peer;
            offline.online = false;
            expired.push_back(std::move(offline));
            peer = peers_.erase(peer);
        }
    }
    for (auto& peer : expired) {
        sink(std::move(peer));
    }
}

void Discovery::Poll(const ProviderEventSink& sink) {
    const auto now = Clock::now();
    if (!announcement_.empty() && now >= next_announcement_) {
        for (std::size_t i = 0; i < sockets_.size(); ++i) {
            if (!file_announcement_.empty()) sockets_[i].Announce(file_announcement_);
            const int error = sockets_[i].Announce(announcement_);
            if (error && report_) report_("Multicast send failed on " + interfaces_[i] + " (" +
                std::to_string(error) + ") " + std::system_category().message(error));
        }
        next_announcement_ = now + kAnnounceInterval;
    }
    directory_.Expire(now, sink);
    bool received = false;
    for (auto& socket : sockets_) {
        if (!socket.Ready(false, 0)) continue;
        char buffer[kHeaderSize + kMaxTransferId + kMaxName + 1];
        std::string ip;
        const int count = socket.ReceiveAnnouncement(buffer, sizeof(buffer), ip);
        directory_.Observe({buffer, static_cast<std::size_t>(count)}, std::move(ip), now, sink);
        received = true;
    }
    if (!received) std::this_thread::sleep_for(std::chrono::milliseconds(kPollMilliseconds));
}

void Discovery::Run(const std::atomic<bool>& stopping, const ProviderEventSink& sink) {
    while (!stopping) {
        try {
            Poll(sink);
        } catch (IoError) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kPollMilliseconds));
        }
    }
}

} // namespace textlt::connect::detail
