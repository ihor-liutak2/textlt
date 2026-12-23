#include "connect_workspace.hpp"
#include "path_utils.hpp"

#include <algorithm>

#include "json_utils.hpp"
#include "textlt/connect/textlt_provider.hpp"

namespace textlt::connect_ui {
namespace {

constexpr std::pair<const char*, std::string Settings::*> kTextSettings[] = {
    {"peer_ip", &Settings::peer_ip},
    {"peer_port", &Settings::peer_port},
    {"peer_id", &Settings::peer_id},
    {"peer_fingerprint", &Settings::peer_fingerprint},
    {"listen_ip", &Settings::listen_ip},
    {"listen_port", &Settings::listen_port},
    {"discovery_ip", &Settings::discovery_ip},
    {"local_id", &Settings::local_id},
    {"display_name", &Settings::display_name},
    {"certificate", &Settings::certificate},
    {"private_key", &Settings::private_key},
    {"localsend_peer_endpoint", &Settings::localsend_peer_endpoint},
    {"localsend_alias", &Settings::localsend_alias},
    {"localsend_interface", &Settings::localsend_interface},
    {"localsend_group", &Settings::localsend_group},
    {"localsend_udp_port", &Settings::localsend_udp_port},
    {"localsend_https_port", &Settings::localsend_https_port},
};

bool IsLoopback(const std::string& address) {
    return address.compare(0, 4, "127.") == 0;
}

} // namespace

std::vector<std::string> ConnectWorkspace::ListenAddresses() const {
    return connect::NativeAddresses(connect::ActiveNetworkAddresses(), local_ipv4_, settings_.listen_ip);
}

void ConnectWorkspace::NetworkMessage(std::string line) {
    {
        std::lock_guard lock(diagnostics_mutex_);
        if (!network_log_.empty() && network_log_.back() == line) return;
        if (network_log_.size() >= 24) network_log_.pop_front();
        network_log_.push_back(std::move(line));
    }
    redraw_();
}

std::vector<std::string> ConnectWorkspace::NativeDiagnostics() const {
    std::vector<std::string> lines;
    if (network_monitor_ && !native_running_) lines.push_back("Reconnecting…");
    for (const auto& [key, chat] : conversations_) {
        if (key.first != connect::kTextLTProviderId || !chat.configured) continue;
        lines.push_back(chat.name + (!chat.online ? " · unavailable" :
            chat.authenticated_capabilities.empty() ? " · discovered" : " · verified by TLS"));
    }
    std::lock_guard lock(diagnostics_mutex_);
    if (!network_log_.empty()) lines.push_back(network_log_.back());
    for (const auto& a : connect::ActiveNetworkAddresses()) {
        lines.push_back(a.name + " #" + std::to_string(a.index) + " " + a.ip +
                        (a.multicast ? " · multicast" : " · TCP only"));
    }
    if (!network_log_.empty()) lines.insert(lines.end(), network_log_.rbegin() + 1, network_log_.rend());
    return lines;
}

std::unique_ptr<TextLTCheck> ConnectWorkspace::CheckTextLT() const {
    const auto& config = native_running_ ? active_settings_ : settings_;
    const auto addresses = ListenAddresses();
    TextLTCheckInput input;
    input.address = native_running_ ? ActiveNativeListenAddress() :
        addresses.empty() ? std::string{} : addresses.front();
    input.port = settings_.listen_port.empty() ? kDefaultNativePort : settings_.listen_port;
    input.active_port = ActiveNativeListenPort();
    input.paired = !config.peer_fingerprint.empty();
    input.discovery = native_running_ && config.discovery;
    input.reconnecting = native_requested_ && !native_running_;
    const auto peer = conversations_.find({connect::kTextLTProviderId, config.peer_id});
    input.verified = native_running_ && peer != conversations_.end() && peer->second.online &&
                     !peer->second.authenticated_capabilities.empty();
    input.details = NativeDiagnostics();
    return std::make_unique<TextLTCheck>(std::move(input), redraw_);
}

void ConnectWorkspace::RefreshLocalIPv4() {
    local_ipv4_ = SelectLanIPv4(InspectLocalNetwork().local);
}

void ConnectWorkspace::RefreshDiagnostics(bool test_localsend_ports) {
    if (Diagnostics().checking_localsend_ports) return;
    diagnostics_cancelled_ = true;
    if (diagnostics_worker_.joinable()) diagnostics_worker_.join();
    diagnostics_cancelled_ = false;
    auto snapshot = InspectLocalNetwork();
    snapshot.checking_localsend_ports = test_localsend_ports;
    local_ipv4_ = SelectLanIPv4(snapshot.local);
    {
        std::lock_guard lock(diagnostics_mutex_);
        snapshot.localsend_ports = diagnostics_.localsend_ports;
        snapshot.localsend_port_findings = diagnostics_.localsend_port_findings;
        diagnostics_ = snapshot;
    }
    if (!test_localsend_ports && !snapshot.wsl && !snapshot.container && snapshot.local.name != "macOS") return;
    diagnostics_worker_ = std::thread([this, snapshot = std::move(snapshot)]() mutable {
        try {
            InspectSupplementalNetwork(snapshot, diagnostics_cancelled_);
        } catch (const Json::exception&) {
            snapshot.host.notice = "Could not read Windows host interface data";
        }
        if (diagnostics_cancelled_) return;
        if (snapshot.checking_localsend_ports) {
            {
                std::lock_guard lock(diagnostics_mutex_);
                diagnostics_ = snapshot;
            }
            redraw_();
            InspectLocalSendPorts(snapshot, diagnostics_cancelled_);
            snapshot.checking_localsend_ports = false;
        }
        if (diagnostics_cancelled_) return;
        {
            std::lock_guard lock(diagnostics_mutex_);
            diagnostics_ = std::move(snapshot);
        }
        redraw_();
    });
}

NetworkDiagnostics ConnectWorkspace::Diagnostics() const {
    std::lock_guard lock(diagnostics_mutex_);
    return diagnostics_;
}

bool ConnectWorkspace::UseLocalSendAddress(const std::string& address) {
    const auto network = InspectLocalNetwork();
    if (std::none_of(network.local.addresses.begin(), network.local.addresses.end(), [&](const auto& entry) {
        return entry.ipv4 && entry.usable && entry.address == address;
    })) return false;
    auto previous = settings_.localsend_interface;
    settings_.localsend_interface = address;
    if (SaveSettings()) return true;
    settings_.localsend_interface = std::move(previous);
    return false;
}

void ConnectWorkspace::LoadSettings() {
    RefreshLocalIPv4();
    // Empty means automatic. Persist only an explicitly selected interface.
    settings_.listen_ip.clear();
    const auto path = localsend_identity_.parent_path() / "connect-settings.json";
    const auto stored = LoadJsonObject(path);
    for (const auto& [key, field] : kTextSettings) {
        const auto value = stored.find(key);
        if (value != stored.end() && value->is_string()) settings_.*field = value->get<std::string>();
    }
    const auto discovery = stored.find("discovery");
    if (discovery != stored.end() && discovery->is_boolean()) settings_.discovery = discovery->get<bool>();
    if (settings_.listen_port.empty()) settings_.listen_port = kDefaultNativePort;
    if (settings_.peer_port.empty()) {
        // Older versions cleared the port when switching from a manual address to discovery.
        if (!settings_.peer_id.empty()) settings_.peer_ip.clear();
        settings_.peer_port = kDefaultNativePort;
    }
    if (settings_.localsend_udp_port.empty()) settings_.localsend_udp_port = kDefaultLocalSendPort;
    if (settings_.localsend_https_port.empty()) settings_.localsend_https_port = kDefaultLocalSendPort;
    if (IsLoopback(settings_.listen_ip)) settings_.listen_ip = local_ipv4_;
    if (IsLoopback(settings_.peer_ip)) settings_.peer_ip.clear();
    if (IsLoopback(settings_.discovery_ip)) settings_.discovery_ip.clear();
    if (IsLoopback(settings_.localsend_interface)) {
        settings_.localsend_interface.clear();
    }
    std::optional<std::string> fingerprint;
    if (settings_.certificate.empty() && settings_.private_key.empty()) {
        const auto pem = localsend_identity_.parent_path() / "textlt-identity.pem";
        fingerprint = connect::EnsureTextLTIdentity(pem);
        if (fingerprint) settings_.certificate = settings_.private_key = Utf8FromPath(pem);
    } else if (!settings_.certificate.empty()) {
        fingerprint = connect::TextLTCertificateFingerprint(settings_.certificate);
    }
    if (fingerprint) {
        fingerprint->erase(std::remove(fingerprint->begin(), fingerprint->end(), ':'), fingerprint->end());
        if (settings_.local_id.empty()) settings_.local_id = "textlt-" + fingerprint->substr(0, 32);
        if (settings_.display_name.empty()) settings_.display_name = "TextLT " + fingerprint->substr(0, 6);
    }
}

bool ConnectWorkspace::SaveSettings() {
    auto stored = Json::object();
    for (const auto& [key, field] : kTextSettings) stored[key] = settings_.*field;
    for (const auto* key : {"listen_ip", "discovery_ip", "peer_ip"}) {
        const auto value = stored[key].get<std::string>();
        if (value.find('%') != std::string::npos)
            stored[key] = connect::PersistentAddress(value, connect::ActiveNetworkAddresses());
    }
    stored["discovery"] = settings_.discovery;
    stored["auto_accept_peers"] = Json::array();
    for (const auto& peer : auto_accept_peers_) {
        stored["auto_accept_peers"].push_back({{"provider", peer.first}, {"peer_id", peer.second}});
    }
    return WriteJsonAtomically(localsend_identity_.parent_path() / "connect-settings.json", stored, true);
}

} // namespace textlt::connect_ui
