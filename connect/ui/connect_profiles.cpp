#include "connect_workspace.hpp"
#include "path_utils.hpp"

#include <algorithm>
#include <charconv>

#include "json_utils.hpp"
#include "textlt/connect/textlt_provider.hpp"

namespace textlt::connect_ui {
namespace {

constexpr int kConnectionVersion = 1;
constexpr std::size_t kMaxConnectionJson = 4096;
constexpr char kConnectionsFile[] = "textlt-connections.json";

std::uint16_t ParseConnectionPort(std::string_view text) {
    if (text.empty()) return 0;
    std::uint16_t port = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, port);
    return result.ec == std::errc{} && result.ptr == end ? port : 0;
}

bool ValidDeviceName(std::string_view name) {
    return name.find_first_not_of(' ') != std::string_view::npos && connect::IsValidTextLTDeviceName(name);
}

connect::ProviderResult ValidateProfile(NativeConnectionProfile& profile, bool saved = false) {
    if (!ValidDeviceName(profile.name)) return {false, "Enter a device name up to 96 bytes."};
    // A saved adapter name may be temporarily absent. Resolve it again on activation.
    if (!saved || profile.address.find('%') == std::string::npos) {
        auto endpoint = connect::ParseNetworkEndpoint(profile.address, profile.port);
        if (!endpoint || !connect::IsValidTextLTAddress(endpoint->ip))
            return {false, "Enter a LAN address and TCP port. Use %interface for link-local IPv6."};
        profile.address = endpoint->ip;
        if (profile.address.find('%') != std::string::npos)
            profile.address = connect::PersistentAddress(endpoint->ip, connect::ActiveNetworkAddresses());
        profile.port = endpoint->port;
    } else if (!connect::IsValidTextLTAddress(profile.address.substr(0, profile.address.find('%')) + "%1")) {
        return {false, "Invalid saved link-local address."};
    }
    const auto code = connect::MakeTextLTPairingCode(profile.peer_id, profile.fingerprint);
    const auto identity = code ? connect::ParseTextLTPairingCode(*code) : std::nullopt;
    if (!identity) return {false, "Enter a valid TextLT peer ID and certificate fingerprint."};
    profile.fingerprint = identity->fingerprint;
    return {true, {}};
}

Json EncodeProfile(const NativeConnectionProfile& profile) {
    const auto pairing_code = connect::MakeTextLTPairingCode(profile.peer_id, profile.fingerprint);
    return {{"version", kConnectionVersion}, {"name", profile.name}, {"peer_id", profile.peer_id},
            {"address", profile.address}, {"port", profile.port}, {"fingerprint", profile.fingerprint},
            {"pairing_code", pairing_code.value_or("")}};
}

connect::ProviderResult DecodeProfile(const Json& json, NativeConnectionProfile& profile, bool saved = false) {
    if (!json.is_object()) return {false, "Paste a TextLT identity JSON object."};
    const auto version = json.find("version");
    if (version == json.end() || !version->is_number_integer() || *version != kConnectionVersion) {
        return {false, "TextLT requires identity JSON with version 1."};
    }
    const auto string_value = [&json](const char* key) {
        const auto value = json.find(key);
        return value != json.end() && value->is_string() ? value->get<std::string>() : std::string{};
    };
    const auto port = json.find("port");
    if (port == json.end() || !port->is_number_integer() || *port < 1 || *port > 65535) {
        return {false, "The JSON port must be a number between 1 and 65535."};
    }
    profile = {string_value("name"), string_value("peer_id"), string_value("address"),
               port->get<std::uint16_t>(), string_value("fingerprint")};
    const auto validated = ValidateProfile(profile, saved);
    if (!validated.accepted) return validated;
    const auto pairing_code = json.find("pairing_code");
    if (pairing_code == json.end() || !pairing_code->is_string() ||
        pairing_code->get<std::string>() !=
            connect::MakeTextLTPairingCode(profile.peer_id, profile.fingerprint).value_or("")) {
        return {false, "The JSON must include a valid pairing_code matching its peer ID and fingerprint."};
    }
    return {true, {}};
}

} // namespace

NativeConnectionProfile ConnectWorkspace::NativeIdentity() const {
    const auto& identity = native_running_ ? active_settings_ : settings_;
    const auto addresses = ListenAddresses();
    return {settings_.display_name, identity.local_id,
            native_running_ ? ActiveNativeListenAddress() : addresses.empty() ? "" : addresses.front(),
            ParseConnectionPort(identity.listen_port),
            connect::TextLTCertificateFingerprint(identity.certificate).value_or("")};
}

connect::ProviderResult ConnectWorkspace::SaveNativeDeviceName(std::string_view name) {
    if (!ValidDeviceName(name)) return {false, "Enter a device name up to 96 bytes."};
    if (settings_.display_name == name) return {true, {}};
    const auto previous = settings_.display_name;
    settings_.display_name = name;
    if (!SaveSettings()) {
        settings_.display_name = previous;
        return {false, "Could not save the device name."};
    }
    return {true, native_running_ ? "Device name saved. Restart TextLT to update discovery."
                                  : "Device name saved."};
}

connect::ProviderResult ConnectWorkspace::SaveNativePeerId(std::string_view peer_id) {
    if (!connect::IsValidTextLTPeerId(peer_id)) return {false, "Enter a valid TextLT peer ID."};
    if (peer_id == settings_.peer_id) return {false, "Choose an ID different from your peer's ID."};
    if (settings_.local_id == peer_id) return {true, {}};
    const auto previous = settings_.local_id;
    settings_.local_id = peer_id;
    if (!SaveSettings()) {
        settings_.local_id = previous;
        return {false, "Could not save the peer ID."};
    }
    return {true, native_running_ ? "Peer ID saved. Restart TextLT to use it." : "Peer ID saved."};
}

connect::ProviderResult ConnectWorkspace::SaveNativeIdentityPaths(std::string certificate,
                                                                   std::string private_key) {
    if (certificate.empty() || private_key.empty()) return {false, "Enter both PEM paths."};
    const auto fingerprint = connect::TextLTIdentityFingerprint(certificate, private_key);
    if (!fingerprint) return {false, "Could not load a matching certificate and private key from those paths."};

    const auto previous = NativeIdentity().fingerprint;
    std::swap(settings_.certificate, certificate);
    std::swap(settings_.private_key, private_key);
    if (!SaveSettings()) {
        settings_.certificate = std::move(certificate);
        settings_.private_key = std::move(private_key);
        return {false, "Could not save the PEM paths."};
    }
    const bool changed = *fingerprint != previous;
    if (native_running_) {
        return {true, changed ? "PEM paths saved. Restart TextLT, then pair again."
                              : "PEM paths saved. Restart TextLT to use them."};
    }
    return {true, changed ? "PEM paths saved. Pair again or share your new details." : "PEM paths saved."};
}

connect::ProviderResult ConnectWorkspace::RegenerateNativeIdentity(std::string_view name) {
    if (!ValidDeviceName(name)) return {false, "Enter a device name up to 96 bytes."};
    const auto pem = connect::CreateTextLTIdentity(localsend_identity_.parent_path());
    if (!pem) return {false, "Could not create a new TextLT identity."};
    const auto path = Utf8FromPath(*pem);
    auto fingerprint = connect::TextLTCertificateFingerprint(path);
    const auto previous = settings_;
    if (fingerprint) {
        fingerprint->erase(std::remove(fingerprint->begin(), fingerprint->end(), ':'), fingerprint->end());
        settings_.certificate = settings_.private_key = path;
        settings_.local_id = "textlt-" + fingerprint->substr(0, 32);
        settings_.display_name = name;
        if (SaveSettings()) {
            if (native_running_) {
                StopProvider(connect::kTextLTProviderId);
                native_running_ = false;
                active_settings_ = {};
            }
            status_ = "TextLT identity regenerated.";
            return {true, "Identity regenerated. Pair again or share your new details."};
        }
    }
    settings_ = previous;
    std::error_code ignored;
    std::filesystem::remove(*pem, ignored);
    return {false, "Could not save the new TextLT identity."};
}

connect::ProviderResult ConnectWorkspace::ExportNativeIdentity(std::string_view address, std::string_view port,
                                                              std::string& json) const {
    auto profile = NativeIdentity();
    profile.address = address;
    profile.port = ParseConnectionPort(port);
    const auto result = ValidateProfile(profile);
    if (!result.accepted) return result;
    // Zone identifiers belong to the recipient's machine.
    if (const auto zone = profile.address.find('%'); zone != std::string::npos)
        profile.address.erase(zone);
    json = EncodeProfile(profile).dump(2);
    return {true, {}};
}

void ConnectWorkspace::LoadNativeConnections() {
    const auto settings = LoadJsonObject(localsend_identity_.parent_path() / "connect-settings.json");
    const auto accepted = settings.find("auto_accept_peers");
    if (accepted != settings.end() && accepted->is_array()) {
        for (const auto& peer : *accepted) {
            const auto provider = peer.find("provider");
            const auto id = peer.find("peer_id");
            if (provider != peer.end() && provider->is_string() && id != peer.end() && id->is_string() &&
                !provider->get<std::string>().empty() && !id->get<std::string>().empty()) {
                auto_accept_peers_.emplace(provider->get<std::string>(), id->get<std::string>());
            }
        }
    }
    const auto saved = LoadJsonObject(localsend_identity_.parent_path() / kConnectionsFile);
    const auto version = saved.find("version");
    const auto connections = saved.find("connections");
    if (version == saved.end() || !version->is_number_integer() || *version != kConnectionVersion ||
        connections == saved.end() || !connections->is_array()) return;
    for (const auto& item : *connections) {
        NativeConnectionProfile profile;
        if (DecodeProfile(item, profile, true).accepted) {
            profile.nearby = item.contains("nearby") && item["nearby"] == true;
            native_connections_.push_back(std::move(profile));
        }
    }
}

connect::ProviderResult ConnectWorkspace::PreviewNativeConnection(std::string_view json,
                                                                  NativeConnectionProfile& profile) const {
    if (json.size() > kMaxConnectionJson) return {false, "The copied details are too long."};
    auto value = Json::parse(json.begin(), json.end(), nullptr, false);
    if (value.is_object() && value.contains("address") && value["address"].is_string()) {
        const auto address = value["address"].get<std::string>();
        if (!connect::NormalizeAddress(address) && connect::NormalizeAddress(address + "%1")) {
            const auto selected = ListenAddresses();
            for (const auto& ip : selected) {
                if (const auto zone = ip.find('%'); zone != std::string::npos) {
                    value["address"] = address + ip.substr(zone);
                    break;
                }
            }
        }
    }
    const auto result = DecodeProfile(value, profile);
    if (!result.accepted) return {false, "Ask the other person to use Copy my details, then paste again."};
    if (profile.peer_id == settings_.local_id ||
        profile.fingerprint == connect::TextLTCertificateFingerprint(settings_.certificate))
        return {false, "These are your own details. Paste the other device’s details."};
    return {true, {}};
}

connect::ProviderResult ConnectWorkspace::ImportNativeConnection(std::string_view json, std::size_t& index) {
    NativeConnectionProfile profile;
    const auto result = PreviewNativeConnection(json, profile);
    if (!result.accepted) return result;
    return SaveProfile(std::move(profile), index);
}

std::unique_ptr<connect::PairingSession> ConnectWorkspace::StartPairing() {
    RefreshLocalIPv4();
    const auto addresses = ListenAddresses();
    if (addresses.empty() || !connect::IsValidTextLTAddress(addresses.front())) return {};
    connect::TextLTDiscoveryOptions options{addresses.front(), settings_.local_id, settings_.display_name};
    options.additional_interfaces.assign(addresses.begin() + 1, addresses.end());
    return std::make_unique<connect::PairingSession>(std::move(options),
        ParseConnectionPort(settings_.listen_port), settings_.certificate, settings_.private_key, redraw_);
}

connect::ProviderResult ConnectWorkspace::FinishPairing(const connect::PairingSession& session) {
    const auto state = session.Status();
    if (state.stage != connect::PairingStatus::Stage::Complete) return {false, "Pairing incomplete."};
    const auto& peer = state.peer;
    NativeConnectionProfile profile{peer.name, peer.id, peer.address, peer.port, peer.fingerprint, true};
    const auto valid = ValidateProfile(profile);
    if (!valid.accepted) return valid;
    std::size_t index = 0;
    auto result = SaveProfile(std::move(profile), index);
    if (!result.accepted) return result;
    return ActivateNativeConnection(index);
}

connect::ProviderResult ConnectWorkspace::SaveProfile(NativeConnectionProfile profile, std::size_t& index) {
    const auto local_fingerprint = connect::TextLTCertificateFingerprint(settings_.certificate);
    if (profile.peer_id == settings_.local_id || profile.fingerprint == local_fingerprint) {
        return {false, "Paste the details from the other device."};
    }
    auto connections = native_connections_;
    const auto existing = std::find_if(connections.begin(), connections.end(), [&](const auto& entry) {
        return entry.peer_id == profile.peer_id;
    });
    const bool added = existing == connections.end();
    // A new certificate must not inherit permission to accept transfers.
    if (!added && existing->fingerprint != profile.fingerprint) {
        const PeerKey peer{connect::kTextLTProviderId, profile.peer_id};
        if (auto_accept_peers_.erase(peer) && !SaveSettings()) {
            auto_accept_peers_.insert(peer);
            return {false, "Could not clear automatic acceptance for the old certificate."};
        }
    }
    const auto saved_index = static_cast<std::size_t>(existing - connections.begin());
    if (added) connections.push_back(std::move(profile));
    else *existing = std::move(profile);

    auto entries = Json::array();
    for (const auto& entry : connections) {
        auto encoded = EncodeProfile(entry);
        if (entry.nearby) encoded["nearby"] = true;
        entries.push_back(std::move(encoded));
    }
    if (!WriteJsonAtomically(localsend_identity_.parent_path() / kConnectionsFile,
                             {{"version", kConnectionVersion}, {"connections", std::move(entries)}}, true)) {
        return {false, "Could not save the TextLT connection list."};
    }
    native_connections_ = std::move(connections);
    index = saved_index;
    return {true, added ? "Connection saved." : "Connection updated."};
}

connect::ProviderResult ConnectWorkspace::ActivateNativeConnection(std::size_t index) {
    if (index >= native_connections_.size()) return {false, "Choose a saved connection first."};
    const auto& profile = native_connections_[index];
    for (const auto& [key, chat] : conversations_) {
        if (key.first == connect::kTextLTProviderId && chat.active_transfer)
            return {false, "Wait for the active TextLT transfer before connecting."};
    }
    const Settings previous = settings_;
    const Settings previous_active = active_settings_;
    const bool was_running = native_running_;
    if (was_running) {
        StopProvider(connect::kTextLTProviderId);
        native_running_ = false;
    }
    if (profile.nearby) {
        settings_.discovery = true;
        settings_.discovery_ip.clear();
        settings_.peer_ip.clear();
    } else {
        settings_.peer_ip = profile.address;
    }
    settings_.peer_port = std::to_string(profile.port);
    settings_.peer_id = profile.peer_id;
    settings_.peer_fingerprint = profile.fingerprint;
    StartNative();
    if (native_running_ && SaveSettings()) {
        const PeerKey peer{connect::kTextLTProviderId, profile.peer_id};
        Get({peer.first, peer.second}).name = profile.name;
        OpenConversation(peer, false);
        status_ = "Connecting to " + profile.name;
        if (!profile.nearby) status_ += " at " + profile.address + ":" + std::to_string(profile.port);
        return {true, status_};
    }

    const auto failure = native_running_ ? "Could not save the active TextLT connection." : status_;
    if (native_running_) {
        StopProvider(connect::kTextLTProviderId);
        native_running_ = false;
    }
    if (was_running) {
        settings_ = previous_active;
        StartNative();
    }
    settings_ = previous;
    status_ = failure;
    if (was_running && !native_running_) status_ += " The previous connection could not be restarted.";
    return {false, status_};
}

} // namespace textlt::connect_ui
