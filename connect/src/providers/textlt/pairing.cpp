#include "textlt/connect/pairing.hpp"
#include "discovery.hpp"

#include <openssl/rand.h>

#include <algorithm>
#include <thread>

namespace textlt::connect {
using namespace detail;
using namespace std::chrono_literals;
using Stage = PairingStatus::Stage;

namespace {

std::string Hello(const PairingPeer& peer) {
    std::string bytes = "TLTP1";
    bytes += static_cast<char>(peer.id.size());
    bytes += static_cast<char>(peer.name.size());
    bytes += static_cast<char>(peer.port >> 8);
    bytes += static_cast<char>(peer.port);
    return bytes + peer.id + peer.name + peer.fingerprint;
}

PairingPeer ReadHello(Wire& wire, std::string address) {
    const auto header = wire.Read(9);
    const auto byte = [&](int i) { return static_cast<unsigned char>(header[i]); };
    if (header.substr(0, 5) != "TLTP1" || byte(5) > 64 || byte(6) > 96) throw ProtocolError::Invalid;
    PairingPeer peer{wire.Read(byte(5)), wire.Read(byte(6)), std::move(address),
                     static_cast<std::uint16_t>(byte(7) * 256 + byte(8)), wire.Read(95)};
    if (!ValidDiscoveryId(peer.id) || !ValidDiscoveryName(peer.name) || !peer.port ||
        !MakeTextLTPairingCode(peer.id, peer.fingerprint)) throw ProtocolError::Invalid;
    return peer;
}

std::string Hash(const std::string& bytes) {
    std::string digest(32, 0);
    unsigned length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), reinterpret_cast<unsigned char*>(digest.data()),
                   &length, EVP_sha256(), nullptr) != 1 || length != digest.size()) throw ProtocolError::Invalid;
    return digest;
}

// Commit before revealing either nonce. Neither side can choose its contribution
// after learning the other's to force a particular short authentication string.
std::string CompareCode(Wire& wire, bool incoming, const std::string& local, const std::string& remote) {
    const auto binding = wire.PairingBinding() + (incoming ? remote + local : local + remote);
    std::string nonce(32, 0);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(nonce.data()), 32) != 1) throw ProtocolError::Invalid;
    wire.Write(Hash(binding + (incoming ? 'S' : 'C') + nonce));
    const auto commitment = wire.Read(32);
    wire.Write(nonce);
    const auto other = wire.Read(32);
    if (commitment != Hash(binding + (incoming ? 'C' : 'S') + other)) throw ProtocolError::Invalid;
    const auto hash = Hash(binding + (incoming ? other + nonce : nonce + other));
    unsigned number = 0;
    for (unsigned char byte : hash) number = (number * 256 + byte) % 1000000;
    return std::to_string(1000000 + number).substr(1);
}

} // namespace

struct PairingSession::Impl {
    TextLTDiscoveryOptions local;
    std::uint16_t port;
    std::string certificate, key;
    std::function<void()> wake;
    std::mutex mutex;
    PairingStatus status;
    std::string selected;
    std::atomic<bool> stop{false}, confirmed{false};
    std::thread worker;

    void Publish(Stage stage, PairingPeer peer = {}, std::string digits = {}, std::string error = {}) {
        {
            std::lock_guard lock(mutex);
            status = {stage, {}, std::move(peer), std::move(digits), std::move(error)};
        }
        if (wake) wake();
    }

    void Update(ProviderEvent event) {
        const auto& peer = std::get<Peer>(event);
        {
            std::lock_guard lock(mutex);
            auto& list = status.nearby;
            auto it = std::find_if(list.begin(), list.end(), [&](const auto& p) {
                return p.id == peer.identity.peer_id;
            });
            if (it != list.end()) list.erase(it);
            if (peer.online && peer.protocol_version == kTextProtocolVersion)
                list.push_back({peer.identity.peer_id, peer.display_name, {}, 0, {}});
        }
        if (wake) wake();
    }

    void Run() {
        const auto fingerprint = TextLTIdentityFingerprint(certificate, key);
        if (!fingerprint || !port || !ValidDiscoveryId(local.local_peer_id) ||
            !ValidDiscoveryName(local.display_name) || !IsUnicast(local.interface_ip)) {
            Publish(Stage::Failed, {}, {}, "Check your identity, listen address and TCP port.");
            return;
        }
        const auto hello = Hello({local.local_peer_id, local.display_name, {}, port, *fingerprint});
        Socket socket;
        std::string address, target;
        Candidates candidates;
        {
            ListenerSet listener;
            auto addresses = local.additional_interfaces;
            addresses.insert(addresses.begin(), local.interface_ip);
            listener.Bind(addresses, 0);
            local.interface_ip = listener.addresses.front();
            local.additional_interfaces.assign(listener.addresses.begin() + 1, listener.addresses.end());
            Discovery discovery(local, listener.Port(), true);
            const auto end = Clock::now() + 120s;
            while (!stop && Clock::now() < end) {
                discovery.Poll([this](ProviderEvent event) { Update(std::move(event)); });
                {
                    std::lock_guard lock(mutex);
                    target = selected;
                }
                if (!target.empty()) break;
                socket = listener.Accept(&address);
                if (socket) break;
            }
            if (stop) return;
            if (!target.empty()) candidates = discovery.FindCompatiblePeers(target);
        }
        const bool incoming = target.empty();
        if (incoming && !socket) throw IoError::Timeout;
        Publish(Stage::Connecting);
        const auto deadline = Clock::now() + 8s;
        if (!incoming) {
            PeerEndpoint selected_peer;
            socket = ConnectFirst(candidates, selected_peer, deadline, stop, stop);
            address = selected_peer.ip;
        }
        std::optional<TlsContext> tls;
        Wire wire(socket, deadline, stop, stop);
        wire.Write(hello);
        auto peer = ReadHello(wire, address);
        if ((!incoming && peer.id != target) || peer.id == local.local_peer_id ||
            peer.fingerprint == *fingerprint) throw ProtocolError::Invalid;
        // This temporary pin only authenticates the candidate on this socket.
        // It is never passed to the transfer provider until both users agree.
        tls.emplace(TextLTTlsOptions{certificate, key, peer.fingerprint});
        wire.Authenticate(&*tls, incoming);
        auto digits = CompareCode(wire, incoming, hello, Hello(peer));
        wire.RenewDeadline(90s);
        Publish(Stage::Compare, peer, digits);
        bool remote_confirmed = false;
        const auto receive_confirmation = [&] {
            if (wire.Read(2) != "OK") throw ProtocolError::Invalid;
            remote_confirmed = true;
        };
        while (!confirmed) {
            wire.CheckActive();
            if (remote_confirmed) std::this_thread::sleep_for(25ms);
            else if (socket.Ready(false, kPollMilliseconds)) receive_confirmation();
        }
        Publish(Stage::Waiting, peer, digits);
        wire.Write("OK");
        if (!remote_confirmed) receive_confirmation();
        Publish(Stage::Complete, peer);
    }
};

PairingSession::PairingSession(TextLTDiscoveryOptions local, std::uint16_t port,
                               std::string certificate, std::string key, std::function<void()> wake)
    : impl_(std::make_unique<Impl>()) {
    auto& state = *impl_;
    state.local = std::move(local);
    state.port = port;
    state.certificate = std::move(certificate);
    state.key = std::move(key);
    state.wake = std::move(wake);
    state.worker = std::thread([&state] {
        try {
            state.Run();
        } catch (IoError error) {
            if (!state.stop) state.Publish(Stage::Failed, {}, {}, error == IoError::Timeout
                ? "Pairing timed out." : "Pairing disconnected. Check the network and retry.");
        } catch (...) {
            state.Publish(Stage::Failed, {}, {}, "Could not verify the pairing session.");
        }
    });
}

PairingSession::~PairingSession() {
    impl_->stop = true;
    impl_->worker.join();
}

PairingStatus PairingSession::Status() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->status;
}

void PairingSession::Select(const std::string& id) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->status.stage == Stage::Searching && impl_->selected.empty()) impl_->selected = id;
}

void PairingSession::Confirm(const std::string& digits) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->status.stage == Stage::Compare && digits == impl_->status.digits) impl_->confirmed = true;
}

} // namespace textlt::connect
