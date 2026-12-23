#include "providers/textlt/discovery.hpp"
#include "../src/path_utils.hpp"
#include "textlt/connect/network.hpp"

#include <atomic>
#include <iostream>
#include <thread>
#include <sstream>

using namespace textlt::connect;
using namespace textlt::connect::detail;
using namespace std::chrono_literals;

namespace {
void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void AddressTests() {
    for (auto value : {"::", "::ffff:127.0.0.1", "ff02::1", "fe80::1", "fe80::1%0",
                        "2001:db8::1%1", "0.0.0.0", "224.0.0.1", "127.0.0.1", "::1"})
        Check(!IsValidTextLTAddress(value), "Bad LAN address accepted");
    Check(IsValidTextLTAddress("2001:db8::1"), "IPv6 rejected");
    Check(IsValidTextLTAddress("192.0.2.1"), "IPv4 rejected");
    auto endpoint = ParseNetworkEndpoint("[fe80::a%7]:53327", 0);
    Check(endpoint && endpoint->ip == "fe80::a%7" && endpoint->port == 53327, "Zone or port lost");
    Check(!ParseNetworkEndpoint("[::1]:65536", 1), "Port overflow");
    NetworkSnapshot snapshot{{"eth", "192.0.2.1", 3, true}, {"eth", "fe80::a%7", 7, true},
                              {"wifi", "fe80::a%4", 4, true}};
    Check(NativeAddresses(snapshot, "192.0.2.1", "").size() == 2, "Wrong auto adapter");
    Check(NativeAddresses(snapshot, "192.0.2.1", "fe80::a%4").size() == 1, "Manual bind widened");
    Check(PersistentAddress(endpoint->ip, snapshot) == "fe80::a%eth", "Lost adapter name");
    Check(NativeAddresses({}, "", "").empty(), "No adapter");
    TextLTProviderOptions plain;
    plain.listen_ip = "::1";
    plain.listen_port = 53327;
    Check(!MakeTextLTProvider(plain)->Start([](ProviderEvent) {}).accepted, "Unpinned IPv6 listener");
}

void DirectoryTests() {
    PeerDirectory peers("self", false, false);
    const Deadline now{};
    int online = 0, offline = 0;
    ProviderEventSink sink = [&](ProviderEvent event) {
        if (std::get<Peer>(event).online) ++online;
        else ++offline;
    };
    const std::string packet = "TLTD\1\1\xd0\x4f\4\4" "peerName";
    peers.Observe(packet, "192.0.2.1", now, sink);
    peers.Observe(packet, "fe80::a%4", now + 1s, sink);
    peers.Observe(packet, "fe80::a%7", now + 2s, sink);
    peers.Observe(packet, "fe80::a", now + 2s, sink);
    peers.Observe("TLTD", "192.0.2.2", now, sink);
    auto list = peers.FindCompatiblePeers("peer", now + 2s);
    Check(online == 1 && list.size() == 3 && list[0].ip == "fe80::a%4" && list[0].port == 53327,
          "TLTD v1, IPv6 priority or deduplication failed");
    Check(list[1].ip == "192.0.2.1", "Missing alternate family");
    peers.Remember(list[1]);
    Check(peers.FindCompatiblePeers("peer", now + 3s)[0].ip == "192.0.2.1", "Lost last good address");
    peers.Expire(now + 6s, sink);
    Check(!offline && peers.FindCompatiblePeers("peer", now + 6s).size() == 1, "Expired whole peer");
    peers.Expire(now + 7s, sink);
    Check(offline == 1 && peers.FindCompatiblePeers("peer", now + 7s).empty(), "Stale endpoint");
}

struct Identity {
    std::filesystem::path path = CreateTextLTIdentity(std::filesystem::temp_directory_path()).value();
    std::string file = textlt::Utf8FromPath(path);
    std::string fingerprint = TextLTCertificateFingerprint(file).value();
    ~Identity() { std::error_code ec; std::filesystem::remove(path, ec); }
};

void Fallback(const std::string& first, const std::string& second) {
    auto listener = Socket::Listen(second, 0);
    const auto port = listener.LocalPort();
    std::atomic<bool> stop{false};
    PeerEndpoint selected;
    auto socket = ConnectFirst({{first, port}, {second, port}}, selected, Clock::now() + 2s, stop, stop);
    Check(socket && selected.ip == second, "Wrong address after fallback");
    Check(listener.Ready(false, 500) && listener.Accept(), "Fallback failed");
    stop = true;
    try {
        ConnectFirst({{second, port}}, selected, Clock::now() + 2s, stop, stop);
        throw std::runtime_error("Cancelled connection succeeded");
    } catch (IoError error) {
        Check(error == IoError::Cancelled, "Expected cancellation");
    }
}

void MonitorTest() {
    std::atomic<bool> changed{false};
    std::atomic<int> events{0};
    NetworkMonitor monitor([&] { ++events; }, [&] {
        return NetworkSnapshot{{"wifi", changed ? "2001:db8::5" : "192.0.2.1", 7, true}};
    });
    changed = true;
    for (int i = 0; i < 500 && !events; ++i) std::this_thread::sleep_for(10ms);
    Check(events == 1, "Did not observe address change");
    monitor.Retry();
    for (int i = 0; i < 500 && events == 1; ++i) std::this_thread::sleep_for(10ms);
    Check(events == 2, "Reconnection retry missing");
}

struct Destination : FileDestination {
    explicit Destination(std::atomic<bool>& received) : received(received) {}
    std::ostream& Stream() override { return stream; }
    ProviderResult Commit() override {
        received = stream.str() == std::string(70000, 'x');
        return {received.load(), "test.bin"};
    }
    std::atomic<bool>& received;
    std::ostringstream stream;
};

void Transfer(const std::string& ip, bool wrong_pin, const Identity& a, const Identity& b, bool file = false) {
    TextLTProviderOptions receiver, sender;
    receiver.listen_ip = sender.peer_ip = ip;
    receiver.listen_port = sender.peer_port = Socket::Listen(ip, 0).LocalPort();
    receiver.tls = TextLTTlsOptions{a.file, a.file, b.fingerprint};
    sender.tls = TextLTTlsOptions{b.file, b.file, wrong_pin ? b.fingerprint : a.fingerprint};
    std::atomic<int> offers{0};
    std::atomic<bool> received{false}, done{false}, expected_result{false};
    auto server = MakeTextLTProvider(receiver);
    auto client = MakeTextLTProvider(sender);
    Check(server->Start([&](ProviderEvent event) {
        if (auto offer = std::get_if<IncomingOffer>(&event)) {
            ++offers;
            if (file) server->AcceptFile(offer->identity, [&] { return std::make_unique<Destination>(received); });
            else server->Accept(offer->identity, nullptr);
        }
        if (auto content = std::get_if<ReceivedContent>(&event))
            received = std::get<TextPayload>(content->payload).utf8 == "dual stack";
    }).accepted, "TLS listener failed");
    Check(client->Start([&](ProviderEvent event) {
        if (auto result = std::get_if<TransferEvent>(&event)) {
            if (result->state == TransferState::Completed || result->state == TransferState::Failed) {
                expected_result = wrong_pin ? result->failure == TransferFailure::PeerAuthenticationFailed :
                    result->state == TransferState::Completed;
                done = true;
            }
        }
    }).accepted, "TLS sender failed");
    TransferIdentity id{{kTextLTProviderId, kTextLTManualPeerId}, "test"};
    const auto submitted = file
        ? client->Send({id, {kFileTypeId, {}, "test.bin", 70000},
                        std::make_unique<std::istringstream>(std::string(70000, 'x'))})
        : client->Send({id, {kTextTypeId, {}, {}, {}}, TextPayload{"dual stack"}});
    Check(submitted.accepted, "Send rejected");
    for (int i = 0; i < 600 && !done; ++i) std::this_thread::sleep_for(10ms);
    client->Stop();
    server->Stop();
    Check(done && expected_result && received != wrong_pin && offers == (wrong_pin ? 0 : 1),
          "TLS result, payload or offer count did not match");
}
}

int main(int argc, char**) try {
    AddressTests();
    DirectoryTests();
    if (argc > 1) { MonitorTest(); return 0; }
    Identity a, b;
    Fallback("127.0.0.1", "::1");
    Fallback("::1", "127.0.0.1");
    Transfer("127.0.0.1", false, a, b);
    Transfer("::1", false, a, b);
    Transfer("::1", true, a, b);
    Transfer("::1", false, a, b, true);
    Transfer("127.0.0.1", false, a, b, true);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
} catch (IoError) {
    std::cerr << "Loopback socket failure\n";
    return 1;
}
