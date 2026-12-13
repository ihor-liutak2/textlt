#pragma once

#include "textlt/connect/textlt_provider.hpp"

namespace textlt::connect {

struct PairingPeer {
    std::string id, name, address;
    std::uint16_t port = 0;
    std::string fingerprint;
};

struct PairingStatus {
    enum class Stage { Searching, Connecting, Compare, Waiting, Complete, Failed };
    Stage stage = Stage::Searching;
    std::vector<PairingPeer> nearby;
    PairingPeer peer;
    std::string digits, error;
};

// One opt-in session. Destroying it cancels all I/O and joins the worker.
// Only Complete authorizes saving peer. The wake callback runs on the worker.
class PairingSession {
public:
    PairingSession(TextLTDiscoveryOptions local, std::uint16_t transfer_port,
                   std::string certificate, std::string key, std::function<void()> wake);
    ~PairingSession();
    PairingStatus Status() const;
    void Select(const std::string& id);
    void Confirm(const std::string& displayed_digits);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace textlt::connect
