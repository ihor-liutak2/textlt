#include "connect_workspace.hpp"
#include "path_utils.hpp"

#include "download_destination.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <sstream>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/screen/terminal.hpp"
#include "ftxui/screen/string.hpp"
#include "textlt/connect/textlt_provider.hpp"
#include "textlt/connect/localsend_provider.hpp"
#include "telegram/telegram_api.hpp"
#include "telegram/telegram_provider.hpp"
#include "irc/irc_settings.hpp"
#include "textlt/connect/irc_provider.hpp"
#include "theme.hpp"
#include "ui_button.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt::connect_ui {
namespace {

using namespace ftxui;
using namespace connect;

std::optional<std::uint16_t> Port(const std::string& value) {
    if (value.empty()) return 0;
    std::uint16_t port = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, port);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return port;
}

std::string TransferLabel(TransferState state) {
    switch (state) {
    case TransferState::Pending: return "Waiting for acceptance";
    case TransferState::InProgress: return "Sending";
    case TransferState::Completed: return "Delivered";
    case TransferState::Declined: return "Declined";
    case TransferState::Cancelled: return "Cancelled";
    case TransferState::Failed: return "Failed";
    }
    return {};
}

bool CanRemember(const PeerIdentity& peer) {
    if (peer.provider_id == telegram::kTelegramProviderId) return false;
    return peer.provider_id == kTextLTProviderId
        ? peer.peer_id.compare(0, kTextLTBrowserPeerPrefix.size(), kTextLTBrowserPeerPrefix) != 0
        : peer.peer_id.compare(0, 10, "anonymous-") != 0;
}

bool Pressed(Event event) {
    return event.is_mouse() && event.mouse().button == Mouse::Left &&
           event.mouse().motion == Mouse::Pressed;
}

void AppendMessageLines(Elements& rows, const std::string& message, int width) {
    std::istringstream input(ClipboardController::NormalizeText(message));
    std::string line;
    while (std::getline(input, line)) {
        std::string row;
        int columns = 0;
        std::replace(line.begin(), line.end(), '\t', ' ');
        for (const auto& glyph : Utf8ToGlyphs(line)) {
            const int cells = string_width(glyph);
            if (columns && columns + cells > width) {
                rows.push_back(text(std::move(row)));
                row.clear();
                columns = 0;
            }
            row += glyph;
            columns += cells;
        }
        rows.push_back(text(std::move(row)));
    }
}

int ScrollDelta(Event event) {
    if (event == Event::PageUp || (event.is_mouse() && event.mouse().button == Mouse::WheelUp)) return -1;
    if (event == Event::PageDown || (event.is_mouse() && event.mouse().button == Mouse::WheelDown)) return 1;
    return 0;
}

Element FixedWidthPane(Element content, int width) {
    return std::move(content) | size(WIDTH, EQUAL, width);
}

Element EmptyColumns(int width) {
    return emptyElement() | size(WIDTH, EQUAL, width);
}

} // namespace

ConnectWorkspace::ConnectWorkspace(const Theme& theme, std::function<void()> redraw,
                                   std::function<void()> pick_file,
                                   std::function<std::filesystem::path()> downloads,
                                   std::filesystem::path localsend_identity,
                                   std::function<void()> open_textlt_config,
                                   std::function<void()> open_telegram_settings,
                                   std::function<void()> open_irc_settings,
                                   std::function<void()> open_diagnostics,
                                   std::function<bool(const std::string&)> write_clipboard,
                                   NotificationCallback notify)
    : theme_(theme), redraw_(std::move(redraw)),
      pick_file_(std::move(pick_file)), downloads_(std::move(downloads)),
      write_clipboard_(std::move(write_clipboard)),
      notify_(std::move(notify)),
      open_telegram_settings_(std::move(open_telegram_settings)),
      message_menu_(theme, {}),
      localsend_identity_(std::move(localsend_identity)) {
    LoadSettings();
    LoadNativeConnections();
    inbox_navigator_ = CatchEvent(Renderer([](bool) { return emptyElement(); }),
        [this](Event event) { return InboxEvent(event); });
    tabs_navigator_ = CatchEvent(Renderer([](bool) { return emptyElement(); }),
        [this](Event event) { return TabsEvent(event); });
    auto inbox_option = ButtonOption::Simple();
    inbox_option.label = "Chats";
    inbox_option.on_click = [this] {
        inbox_open_ = panel_ != Panel::Inbox || !inbox_open_;
        ShowPanel(Panel::Inbox);
        if (!inbox_open_) {
            FocusColumn(Selected() ? (IsIrcServerSelected() ? irc_target_input_ : composer_) : new_button_,
                        ConnectColumn::Conversation);
        }
    };
    inbox_option.transform = [this](const EntryState& state) {
        const auto count = AttentionCount();
        const auto spec = ButtonSpecFromLabel(count ? "Chats (" + std::to_string(count) + ")" : "Chats",
            ButtonRole::Navigation, ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    inbox_button_ = Button(std::move(inbox_option));
    new_button_ = FlatAction("New…", ButtonRole::Primary, [this] { ShowPanel(Panel::New); });
    manage_button_ = FlatAction("Manage connections", ButtonRole::Utility, [this] { ShowPanel(Panel::Manage); });
    split_button_ = FlatAction("Open in Split", ButtonRole::Utility, [this] { ToggleSplit(); });
    close_split_button_ = FlatAction("Close Split", ButtonRole::Utility, [this] { ToggleSplit(); });
    back_button_ = FlatAction("Back to Chats", ButtonRole::Navigation, [this] {
        inbox_open_ = true;
        ShowPanel(Panel::Inbox);
    });
    diagnostics_button_ = FlatAction("Diagnostics", ButtonRole::Utility, std::move(open_diagnostics));
    connection_button_ = FlatAction("Connection…", ButtonRole::Utility,
        [this] { OpenSelectedConnectionSetup(); });
    for (const auto& component : {inbox_navigator_, tabs_navigator_, inbox_button_, new_button_,
             manage_button_, split_button_, close_split_button_, back_button_, diagnostics_button_,
             connection_button_}) {
        Add(component);
    }
    const std::array provider_labels{"Pair a TextLT device", "Send to a nearby device",
        "Open a Telegram chat", "Join IRC"};
    for (std::size_t index = 0; index < provider_labels.size(); ++index) {
        const auto panel = static_cast<Panel>(static_cast<int>(Panel::TextLT) + index);
        provider_buttons_[index] = FlatAction(provider_labels[index], ButtonRole::Navigation,
            [this, panel, open_textlt_config] {
                if (panel == Panel::TextLT && panel_ == Panel::New) open_textlt_config();
                else ShowPanel(panel);
            });
        Add(provider_buttons_[index]);
    }
    navigator_ = CatchEvent(Renderer([](bool) { return emptyElement(); }),
                            [this](Event event) { return NavigatorEvent(event); });
    messenger_navigator_ = CatchEvent(Renderer([](bool) { return emptyElement(); }),
                                      [this](Event event) { return MessengerNavigatorEvent(event); });
    toggle_native_ = ProviderToggle(native_requested_, [this] { ToggleNative(); });
    textlt_config_ = FlatAction("TextLT Config", ButtonRole::Utility, std::move(open_textlt_config));
    toggle_localsend_ = ProviderToggle(localsend_runtime_.listening, [this] { ToggleLocalSend(); });
    auto refresh_local = ButtonOption::Simple();
    refresh_local.on_click = [this] { RefreshLocalSendPeers(); };
    refresh_local.transform = [this](const EntryState& state) {
        const auto terminal = Terminal::Size();
        auto spec = ButtonSpecFromLabel(terminal.dimx < 54 || terminal.dimy <= 26 ? "Refresh" : "Refresh peers",
            ButtonRole::Utility, ButtonVariant::Minimal, ButtonSize::Compact);
        spec.enabled = localsend_runtime_.listening;
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    refresh_localsend_ = Button(std::move(refresh_local));
    auto connect_by_ip = ButtonOption::Simple();
    connect_by_ip.on_click = [this] { ConnectLocalSendByIp(); };
    connect_by_ip.transform = [this](const EntryState& state) {
        const auto spec = ButtonSpecFromLabel(Terminal::Size().dimx < 54 ? "By IP" : "Connect by IP",
            ButtonRole::Utility, ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    connect_by_ip_ = Button(std::move(connect_by_ip));
    auto telegram_toggle = ButtonOption::Simple();
    telegram_toggle.on_click = [this] { ToggleTelegram(); };
    telegram_toggle.transform = [this](const EntryState& state) {
        const bool running = telegram_provider_ && telegram_provider_->Running();
        const auto spec = ButtonSpecFromLabel(running ? "Stop" : "Start",
            running ? ButtonRole::Cancel : ButtonRole::Primary,
            ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    toggle_telegram_ = Button(std::move(telegram_toggle));
    telegram_settings_ = FlatAction(
        "Settings", ButtonRole::Utility, open_telegram_settings_);
    auto irc_toggle = ButtonOption::Simple();
    irc_toggle.on_click = [this] { ToggleIrc(); };
    irc_toggle.transform = [this](const EntryState& state) {
        const bool running = irc_provider_ && irc_provider_->Status(IrcControlServer()).running;
        const auto spec = ButtonSpecFromLabel(running ? "Stop" : "Start",
            running ? ButtonRole::Cancel : ButtonRole::Primary, ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    toggle_irc_ = Button(std::move(irc_toggle));
    irc_settings_ = FlatAction("IRC Settings", ButtonRole::Utility, std::move(open_irc_settings));
    InputOption target_input;
    target_input.multiline = false;
    target_input.transform = [this](InputState state) { return theme_.InputTransform(std::move(state)); };
    irc_target_input_ = ClipboardController::MakeInput(&irc_target_, "Channel or nickname", std::move(target_input));
    irc_join_ = FlatAction("Join Channel", ButtonRole::Primary, [this] { UseIrcTarget(true); },
                           [this] { return CanJoinIrcChannel(); });
    irc_private_ = FlatAction("Open Private Chat", ButtonRole::Utility, [this] { UseIrcTarget(false); });
    InputOption input;
    input.multiline = false;
    input.cursor_position = &cursor_;
    input.on_enter = [this] { Send(); };
    input.transform = [this](InputState state) {
        return theme_.InputTransform(std::move(state));
    };
    composer_ = ClipboardController::MakeInput(&draft_, "Type a message", std::move(input));
    send_ = FlatAction("Send", ButtonRole::Primary, [this] { Send(); },
                       [this] { return CanSendIrcMessage(); });
    copy_server_responses_ = FlatAction("Copy", ButtonRole::Utility,
        [this] { CopyServerResponses(); },
        [this] { return write_clipboard_ && !ServerResponses().empty(); });
    accept_ = FlatAction("Accept", ButtonRole::Primary, [this] { Decide(true); });
    decline_ = FlatAction("Decline", ButtonRole::Cancel, [this] { Decide(false); });
    send_file_ = FlatAction("Send File…", ButtonRole::Utility, [this] {
        if (CanSendFile()) pick_file_();
    });
    cancel_transfer_ = FlatAction("Cancel transfer", ButtonRole::Cancel, [this] { CancelTransfer(); });
    draft_file_ = FlatAction("Send as .txt", ButtonRole::Utility, [this] { SendDraftAsFile(); });
    retry_pin_ = FlatAction("Retry", ButtonRole::Primary, [this] { RetryPin(); });
    InputOption pin_option;
    pin_option.multiline = false;
    pin_option.password = true;
    pin_option.on_enter = [this] { RetryPin(); };
    pin_option.transform = [this](InputState state) { return theme_.InputTransform(std::move(state)); };
    pin_input_ = ClipboardController::MakeInput(&pin_, "PIN", std::move(pin_option));
    Add(draft_file_);
    Add(retry_pin_);
    Add(pin_input_);
    Add(send_file_);
    Add(cancel_transfer_);
    Add(navigator_);
    Add(messenger_navigator_);
    Add(toggle_native_);
    Add(textlt_config_);
    Add(toggle_localsend_);
    Add(refresh_localsend_);
    Add(connect_by_ip_);
    Add(toggle_telegram_);
    Add(telegram_settings_);
    for (const auto& control : {toggle_irc_, irc_settings_, irc_target_input_, irc_join_, irc_private_}) Add(control);
    Add(composer_);
    Add(send_);
    Add(copy_server_responses_);
    Add(accept_);
    Add(decline_);
    active_ = new_button_;
    InitializeStructuredControls();
    service_ = std::make_unique<ConnectService>();
    auto telegram = std::make_unique<telegram::TelegramProvider>(
        telegram::MakeTelegramHttpApi(), std::filesystem::path{}, [this] { redraw_(); });
    telegram_provider_ = telegram.get();
    service_->RegisterProvider(std::move(telegram));
    auto irc = std::make_unique<IrcProvider>([this] { redraw_(); });
    irc_provider_ = irc.get();
    irc_provider_->SetProfiles(textlt::irc::LoadSettings(localsend_identity_.parent_path() / "irc-settings.json"));
    service_->RegisterProvider(std::move(irc));
    providers_ = {kTextLTProviderId, kLocalSendProviderId, telegram::kTelegramProviderId, kIrcProviderId};
    const auto irc_start = irc_provider_->Start(
        [this](connect::ProviderEvent event) { QueueProviderEvent(std::move(event)); });
    if (!irc_start.accepted) status_ = irc_start.reason;

    const auto telegram_settings = telegram_provider_->Settings();
    if (telegram_settings.start_on_launch && !telegram_settings.bot_token.empty()) {
        const auto result = telegram_provider_->Start(
            [this](connect::ProviderEvent event) { QueueProviderEvent(std::move(event)); });
        if (!result.accepted) status_ = result.reason;
    }
}

Component ConnectWorkspace::FlatAction(std::string label, ButtonRole role, std::function<void()> action,
                                       std::function<bool()> enabled) const {
    auto option = ButtonOption::Simple();
    option.label = label;
    option.on_click = [action = std::move(action), enabled] {
        if ((!enabled || enabled()) && action) action();
    };
    option.transform = [this, enabled, spec = ButtonSpecFromLabel(std::move(label), role, ButtonVariant::Minimal,
                                     ButtonSize::Compact)](const EntryState& state) mutable {
        spec.enabled = !enabled || enabled();
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    return Button(std::move(option));
}

Component ConnectWorkspace::ProviderToggle(bool& running, std::function<void()> toggle) const {
    auto option = ButtonOption::Simple();
    option.on_click = std::move(toggle);
    option.transform = [this, &running](const EntryState& state) {
        const auto spec = ButtonSpecFromLabel(running ? "Stop" : "Start",
            running ? ButtonRole::Cancel : ButtonRole::Primary, ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme_, spec, state.focused);
    };
    return Button(std::move(option));
}

ConnectWorkspace::~ConnectWorkspace() {
    diagnostics_cancelled_ = true;
    if (diagnostics_worker_.joinable()) diagnostics_worker_.join();
    Stop();
}

void ConnectWorkspace::UpdateBrowserTheme() {
    const auto& colors = theme_.browser;
    std::lock_guard lock(browser_theme_mutex_);
    browser_theme_ = {colors.background, colors.foreground, colors.input_background,
                      colors.input_foreground, colors.accent, colors.accent_text};
}

connect::BrowserTheme ConnectWorkspace::BrowserTheme() const {
    std::lock_guard lock(browser_theme_mutex_);
    return browser_theme_;
}

void ConnectWorkspace::StartNative() {
    const auto listen_port = Port(settings_.listen_port.empty() ? kDefaultNativePort : settings_.listen_port);
    const auto peer_port = settings_.peer_ip.empty() ? std::optional<std::uint16_t>{0} :
        Port(settings_.peer_port.empty() ? kDefaultNativePort : settings_.peer_port);
    if (!listen_port || !peer_port || (!settings_.peer_ip.empty() && !*peer_port)) {
        status_ = "Enter a port between 1 and 65535. Use 0 to disable the native TCP listener.";
        return;
    }
    RefreshLocalIPv4();
    const auto addresses = ListenAddresses();
    const auto listen_ip = addresses.empty() ? std::string{} : addresses.front();
    if ((!listen_ip.empty() && !IsValidTextLTAddress(listen_ip)) ||
        (*peer_port && !IsValidTextLTAddress(settings_.peer_ip))) {
        status_ = "Use a LAN IPv4 or IPv6 address. Link-local IPv6 requires %interface.";
        return;
    }
    TextLTProviderOptions options;
    options.listen_ip = listen_ip;
    options.report_network = [this](std::string line) { NetworkMessage(std::move(line)); };
    options.listen_port = settings_.peer_fingerprint.empty() ? 0 : *listen_port;
    if (options.listen_port && addresses.size() > 1)
        options.additional_listen_ips.assign(addresses.begin() + 1, addresses.end());
    options.peer_ip = settings_.peer_ip;
    options.peer_port = *peer_port;
    options.probe_manual_peer = true;
    options.structured_capabilities = content_.StructuredCapabilities();
    options.validate_structured = [this](const TransferMetadata& metadata, const StructuredPayload& payload) {
        const auto result = content_.ResolveHandler(metadata.type_id, *metadata.schema_version);
        return result.handler && !result.handler->Validate(*metadata.schema_version, payload);
    };
    options.timeout = std::chrono::seconds(60);
    if (!settings_.peer_fingerprint.empty()) {
        options.tls = TextLTTlsOptions{settings_.certificate, settings_.private_key,
                                       settings_.peer_fingerprint};
    } else if (options.peer_port) {
        status_ = "Choose a saved peer in TextLT Config → Connections before starting TextLT";
        return;
    }
    if (!settings_.peer_id.empty() && options.tls) options.trusted_discovery_peer_id = settings_.peer_id;
    if (settings_.discovery) {
        const auto ip = settings_.discovery_ip.empty() ? listen_ip :
            NormalizeAddress(settings_.discovery_ip).value_or(settings_.discovery_ip);
        options.discovery = TextLTDiscoveryOptions{ip, settings_.local_id, settings_.display_name};
        if (settings_.discovery_ip.empty() && addresses.size() > 1)
            options.discovery->additional_interfaces.assign(addresses.begin() + 1, addresses.end());
    }
    if (IsValidTextLTAddress(listen_ip) && listen_ip.find(':') == std::string::npos) {
        UpdateBrowserTheme();
        options.browser = TextLTBrowserOptions{listen_ip, settings_.certificate, settings_.private_key,
            [this] { return BrowserTheme(); },
            [this](std::uint16_t port) { native_browser_port_ = port; }};
    } else if (!options.listen_port && !options.peer_port && !options.discovery) {
        status_ = "Select a LAN address or pair a TextLT app first";
        return;
    }
    auto provider = MakeTextLTProvider(std::move(options));
    const auto native = provider->Start([this](ProviderEvent event) { QueueProviderEvent(std::move(event)); });
    if (!native.accepted) {
        status_ = native.reason;
        NetworkMessage(status_);
        return;
    }
    service_->RegisterProvider(std::move(provider));
    active_settings_ = settings_;
    active_settings_.listen_port = std::to_string(*listen_port);
    if (!network_monitor_) {
        network_monitor_ = std::make_unique<NetworkMonitor>([this] {
            network_changed_ = true;
            redraw_();
        });
    }
    native_browser_ip_ = listen_ip;
    active_settings_.peer_port = *peer_port ? std::to_string(*peer_port) : "";
    native_requested_ = native_running_ = true;
    status_ = settings_.peer_fingerprint.empty() && native_browser_port_
        ? "TextLT browser receiver running. Pair an app for direct TextLT transfers."
        : "TextLT running";
    if (*peer_port || (!settings_.peer_id.empty() && !settings_.peer_fingerprint.empty())) {
        const auto id = !settings_.peer_id.empty() ? settings_.peer_id : kTextLTManualPeerId;
        auto& chat = Get({kTextLTProviderId, id});
        chat.configured = true;
        if (id == kTextLTManualPeerId) chat.name = "Manual TextLT peer";
    }
}

void ConnectWorkspace::ToggleNative() {
    if (native_requested_) {
        StopProvider(kTextLTProviderId);
        native_running_ = false;
        status_ = "TextLT stopped";
    } else {
        StartNative();
    }
}

ProviderResult ConnectWorkspace::StartLocalSend(bool test_ports) {
    localsend_runtime_ = {};
    localsend_peer_verified_ = false;
    localsend_phone_reached_listener_ = false;
    auto previous = Diagnostics();
    RefreshDiagnostics(test_ports);
    auto network = Diagnostics();
    if (network.local.name == "macOS" && network.local.gateways.empty()) {
        network.local.gateways = previous.local.gateways;
    }
    const auto& configured = settings_.localsend_interface;
    const auto address = IsAutomaticLocalSendAddress(configured) ? SelectLanIPv4(network.local) : configured;
    localsend_runtime_.interface_ip = address;

    const auto udp_port = Port(settings_.localsend_udp_port.empty() ? kDefaultLocalSendPort : settings_.localsend_udp_port);
    const auto https_port = Port(settings_.localsend_https_port.empty() ? kDefaultLocalSendPort : settings_.localsend_https_port);
    const auto local_addresses = ActiveNetworkAddresses();
    const bool eligible = std::any_of(local_addresses.begin(), local_addresses.end(),
        [&](const auto& entry) { return entry.ip.find(':') == std::string::npos && entry.ip == address; });
    if (!udp_port || !*udp_port || !https_port) {
        localsend_runtime_.error = "Invalid LocalSend UDP or HTTPS port";
    } else if (!eligible) {
        localsend_runtime_.error = address.empty()
            ? "LocalSend Auto could not find an eligible local IPv4 address"
            : "LocalSend interface IPv4 is unavailable on this system";
    }
    if (!localsend_runtime_.error.empty()) return {false, localsend_runtime_.error};

    UpdateBrowserTheme();
    LocalSendOptions options;
    options.browser_theme = [this] { return BrowserTheme(); };
    options.identity_file = localsend_identity_;
    options.alias = settings_.localsend_alias;
    options.multicast_address = settings_.localsend_group;
    options.listen_ip = address;
    options.interface_ip = address;
    options.discovery_port = *udp_port;
    options.receive_port = *https_port;
    for (const auto* environment : {&network.local, &network.host, &previous.host}) {
        for (const auto& entry : environment->addresses) {
            if (entry.ipv4) options.local_addresses.push_back(entry.address);
        }
    }
    options.report_runtime = [this](connect::LocalSendRuntime state) {
        localsend_runtime_ = std::move(state);
    };
    options.report_verified_peer = [this] {
        if (!localsend_peer_verified_.exchange(true)) redraw_();
    };
    options.report_incoming_mobile_peer = [this] {
        if (!localsend_phone_reached_listener_.exchange(true)) redraw_();
    };
    options.report_discovery_change = [this] { redraw_(); };
    if (network.wsl) {
        options.unicast_discovery_subnet = [this]() -> std::optional<LocalSendSubnet> {
            const auto address = SelectWslNatLanIPv4(Diagnostics());
            if (!address) return {};
            return LocalSendSubnet{address->address, address->prefix};
        };
    }
    auto provider = MakeLocalSendProvider(std::move(options));
    auto result = provider->Start([this](ProviderEvent event) { QueueProviderEvent(std::move(event)); });
    if (result.accepted) service_->RegisterProvider(std::move(provider));
    return result;
}

void ConnectWorkspace::ToggleLocalSend() {
    if (localsend_runtime_.listening) {
        StopProvider(kLocalSendProviderId);
        localsend_peer_verified_ = false;
        localsend_phone_reached_listener_ = false;
        if (active_ == refresh_localsend_) {
            FocusColumn(toggle_localsend_, ConnectColumn::LocalConnections);
        }
        status_ = "LocalSend stopped";
        return;
    }
    const auto result = StartLocalSend();
    status_ = result.accepted ? "LocalSend running" : result.reason;
}

void ConnectWorkspace::ToggleTelegram() {
    if (!telegram_provider_) return;
    if (telegram_provider_->Running()) {
        StopProvider(telegram::kTelegramProviderId);
        status_ = "Telegram stopped";
    } else {
        const auto result = telegram_provider_->Start(
            [this](connect::ProviderEvent event) { QueueProviderEvent(std::move(event)); });
        status_ = result.accepted ? "Telegram starting" : result.reason;
    }
    redraw_();
}

bool ConnectWorkspace::Running() const {
    return native_running_ || localsend_runtime_.listening ||
        (telegram_provider_ && telegram_provider_->Running()) ||
        (irc_provider_ && irc_provider_->Status(SelectedIrcServer()).running);
}

telegram::TelegramProvider& ConnectWorkspace::Telegram() {
    return *telegram_provider_;
}

IrcProvider& ConnectWorkspace::Irc() { return *irc_provider_; }

std::string ConnectWorkspace::SelectedIrcServer() const {
    return selected_ && selected_->first == kIrcProviderId
        ? IrcServerFromPeer(selected_->second) : std::string{};
}

std::string ConnectWorkspace::SelectedIrcTarget() const {
    const auto server = SelectedIrcServer();
    return server.empty() ? std::string{} : selected_->second.substr(server.size() + 1);
}

std::string ConnectWorkspace::IrcControlServer() const {
    auto server = SelectedIrcServer();
    if (!server.empty()) return server;
    const auto profiles = irc_provider_->Profiles();
    return profiles.size() == 1 ? profiles.front().id : std::string{};
}

std::string ConnectWorkspace::ServerResponses() const {
    if (!irc_provider_) return {};
    const auto profiles = irc_provider_->Profiles();
    std::string responses;
    for (const auto& profile : profiles) {
        if (!responses.empty()) responses += '\n';
        if (profiles.size() > 1) responses += profile.name + ": ";
        responses += irc_provider_->Status(profile.id).diagnostic;
    }
    return responses;
}

void ConnectWorkspace::CopyServerResponses() {
    const auto responses = ServerResponses();
    if (responses.empty()) return;
    status_ = write_clipboard_ && write_clipboard_(responses)
        ? "Server responses copied" : ClipboardController::kWriteFailed;
}

bool ConnectWorkspace::IsIrcServerSelected() const {
    return !SelectedIrcServer().empty() && SelectedIrcTarget().empty();
}

bool ConnectWorkspace::CanJoinIrcChannel() const {
    return !SelectedIrcServer().empty() && irc_provider_->Status(SelectedIrcServer()).online;
}

bool ConnectWorkspace::CanSendIrcMessage() const {
    if (!selected_ || selected_->first != kIrcProviderId) return true;
    return !IsIrcServerSelected() && conversations_.at(*selected_).online &&
        irc_provider_->Status(SelectedIrcServer()).online;
}

ConnectWorkspace::IrcLeaveControl& ConnectWorkspace::LeaveControl(const PeerKey& key) {
    const auto existing = std::find_if(irc_leave_controls_.begin(), irc_leave_controls_.end(),
        [&](const IrcLeaveControl& item) { return item.key == key; });
    if (existing != irc_leave_controls_.end()) return *existing;
    const auto server = IrcServerFromPeer(key.second);
    const auto target = key.second.substr(server.size() + 1);
    auto leave = FlatAction("Leave", ButtonRole::Cancel, [this, server, target] {
        const auto result = irc_provider_->Part(server, target);
        status_ = result.accepted ? "Leaving " + target : result.reason;
    });
    Add(leave);
    irc_leave_controls_.push_back({key, std::move(leave), {1, 0, 1, 0}});
    return irc_leave_controls_.back();
}

void ConnectWorkspace::ToggleIrc() {
    const auto server = IrcControlServer();
    const bool running = irc_provider_->Status(server).running;
    const auto result = running ? irc_provider_->StopServer(server) : irc_provider_->StartServer(server);
    status_ = result.accepted ? (running ? "Stopping IRC" : "Starting IRC") : result.reason;
}

void ConnectWorkspace::UseIrcTarget(bool channel) {
    const auto result = channel ? irc_provider_->Join(SelectedIrcServer(), irc_target_)
                                : irc_provider_->OpenPrivate(SelectedIrcServer(), irc_target_);
    status_ = result.accepted ? (channel ? "IRC channel requested" : "IRC private chat opened") : result.reason;
    if (result.accepted) {
        requested_irc_target_ = {SelectedIrcServer(), std::move(irc_target_)};
        irc_target_.clear();
    }
}

void ConnectWorkspace::RefreshLocalSendPeers() {
    if (!localsend_runtime_.listening) return;
    auto* provider = FindLocalSendProvider();
    const auto result = provider->RefreshPeers();
    status_ = result.accepted ? "LocalSend discovery requested" : result.reason;
}

ProviderResult ConnectWorkspace::TestLocalSendDiscovery() {
    if (auto* provider = FindLocalSendProvider()) {
        RefreshDiagnostics(true);
        return provider->RefreshPeers();
    }
    auto result = StartLocalSend(true);
    status_ = result.accepted ? "LocalSend running" : result.reason;
    return result;
}

connect::LocalSendDiscoveryStatus ConnectWorkspace::LocalSendDiscoveryStatus() const {
    if (const auto* provider = FindLocalSendProvider()) return provider->DiscoveryStatus();
    return {};
}

std::string ConnectWorkspace::ActiveNativeListenPort() const {
    if (!native_running_ || active_settings_.peer_fingerprint.empty()) return {};
    const auto port = Port(active_settings_.listen_port.empty() ? kDefaultNativePort : active_settings_.listen_port);
    return port && *port ? std::to_string(*port) : std::string{};
}

std::string ConnectWorkspace::ActiveNativeListenAddress() const {
    return native_running_ ? native_browser_ip_ : std::string{};
}

ProviderResult ConnectWorkspace::StartNativeListener() {
    const auto port = Port(settings_.listen_port.empty() ? kDefaultNativePort : settings_.listen_port);
    if (!port || !*port) return {false, "Set a TCP listen port in TextLT Config → Network first."};
    if (settings_.peer_fingerprint.empty()) {
        return {false, "Choose a saved peer in TextLT Config → Connections before starting the native listener."};
    }
    if (!native_running_) StartNative();
    if (!ActiveNativeListenPort().empty()) return {true, {}};
    return {false, native_running_ ? "Stop TextLT in the sidebar and start it with the new listen settings." : status_};
}

void ConnectWorkspace::StopProvider(std::string_view provider) {
    if (provider == kTextLTProviderId) {
        native_requested_ = false;
        network_monitor_.reset();
        network_changed_ = false;
    }
    if (auto* transport = service_->FindProvider(provider)) transport->Stop();
    if (provider != telegram::kTelegramProviderId && provider != kIrcProviderId) {
        service_->UnregisterProvider(provider);
    }
    DrainEvents();
    if (selected_ && selected_->first == provider) pin_.clear();
    for (auto& [key, chat] : conversations_) {
        if (key.first != provider) continue;
        chat.online = false;
        chat.configured = false;
        chat.supports_files = false;
        chat.authenticated_capabilities.clear();
        chat.active_transfer.reset();
        chat.waiting_for_pin = false;
        chat.pin.clear();
        chat.offer.reset();
        chat.telegram_offers.clear();
    }
}

void ConnectWorkspace::Stop() {
    for (const auto& provider : providers_) StopProvider(provider);
    native_running_ = false;
    localsend_runtime_ = {};
    localsend_peer_verified_ = false;
    localsend_phone_reached_listener_ = false;
    status_ = "Network stopped";
}

ILocalSendProvider* ConnectWorkspace::FindLocalSendProvider() const {
    return static_cast<ILocalSendProvider*>(service_->FindProvider(kLocalSendProviderId));
}

void ConnectWorkspace::ConnectLocalSendByIp() {
    auto* provider = FindLocalSendProvider();
    if (!provider || !localsend_runtime_.listening) {
        status_ = "Start LocalSend before connecting by IP";
        return;
    }
    if (settings_.localsend_peer_endpoint.empty()) {
        status_ = "Enter the peer IP in Connect Settings → LocalSend";
        return;
    }
    const auto result = provider->ConnectByIp(settings_.localsend_peer_endpoint);
    status_ = result.accepted ? "Connecting to LocalSend peer…" : result.reason;
}

void ConnectWorkspace::QueueProviderEvent(ProviderEvent event) {
    {
        std::lock_guard lock(event_mutex_);
        events_.push_back(std::move(event));
    }
    redraw_();
}

void ConnectWorkspace::DrainEvents() {
    std::deque<ProviderEvent> events;
    {
        std::lock_guard lock(event_mutex_);
        events.swap(events_);
    }
    for (const auto& event : events) {
        std::visit([this](const auto& item) { Handle(item); }, event);
    }
    if (network_monitor_ && network_changed_.exchange(false)) RefreshNativeNetwork();
}

void ConnectWorkspace::RefreshNativeNetwork() {
    // The editor owns provider lifecycle. Defer rebind while a transfer or
    // offer is active, and never replay a pending application request.
    for (const auto& [key, chat] : conversations_) {
        if (key.first == kTextLTProviderId && (chat.active_transfer || chat.offer)) {
            network_monitor_->Retry();
            return;
        }
    }
    auto monitor = std::move(network_monitor_);
    if (native_running_) StopProvider(kTextLTProviderId);
    native_running_ = false;
    network_monitor_ = std::move(monitor);
    native_requested_ = true;
    const auto edited = settings_;
    settings_ = active_settings_;
    NetworkMessage("Network changed. Refreshing TextLT connections.");
    StartNative();
    settings_ = edited;
    if (!native_running_) {
        status_ = "Reconnecting TextLT… " + status_;
        network_monitor_->Retry();
    }
}

void ConnectWorkspace::Report(NotificationType type, std::string message) {
    status_ = std::move(message);
    if (notify_) notify_(type, "Connect: " + status_);
}

ConnectWorkspace::Conversation& ConnectWorkspace::Get(const PeerIdentity& peer) {
    auto& chat = conversations_[{peer.provider_id, peer.peer_id}];
    if (chat.name.empty()) chat.name = peer.peer_id;
    return chat;
}

ConnectWorkspace::Conversation* ConnectWorkspace::Selected() {
    return selected_ ? &conversations_.at(*selected_) : nullptr;
}

void ConnectWorkspace::Select(const PeerKey& key) {
    if (selected_ == key) return;
    CloseMessageMenu();
    if (auto* chat = Selected()) {
        chat->draft = draft_;
        chat->pin = pin_;
    }
    if (split_peer_ == key) {
        split_peer_ = selected_;
        active_on_right_ = !active_on_right_;
    }
    selected_ = key;
    auto& selected_chat = Get({key.first, key.second});
    draft_ = selected_chat.draft;
    cursor_ = static_cast<int>(draft_.size());
    pin_ = selected_chat.pin;
}

void ConnectWorkspace::Send() {
    if (draft_.empty()) return;
    if (!CanSendIrcMessage()) {
        status_ = "Connect and join the IRC channel, or select an online private chat.";
        return;
    }
    if (!Running() || !selected_) {
        status_ = Running() ? "Select a connection to send"
            : selected_ && selected_->first == telegram::kTelegramProviderId
                ? "Start Telegram before sending" : "Start networking before sending";
        return;
    }
    auto* provider = service_->FindProvider(selected_->first);
    if (!provider) {
        status_ = selected_->first == kLocalSendProviderId ? "Start LocalSend before sending"
                                                         : "Start TextLT networking before sending";
        return;
    }

    if (OffersTextFile()) {
        status_ = "Inline text is limited to 16384 bytes. Use Send as .txt.";
        return;
    }
    const auto id = "message-" + std::to_string(++next_message_);
    const auto result = provider->Send({
        {{selected_->first, PeerRoute()}, id}, {kTextTypeId, {}, {}, {}}, TextPayload{draft_}
    });
    if (!result.accepted) {
        Report(NotificationType::Error, "Could not send message: " + result.reason);
        return;
    }
    auto& chat = *Selected();
    chat.activity = ++activity_;
    const bool telegram_message = selected_->first == telegram::kTelegramProviderId;
    const bool irc_message = selected_->first == kIrcProviderId;
    chat.messages.push_back({id, std::move(draft_),
        telegram_message || irc_message ? "Sending" : "Waiting for acceptance", true});
    if (selected_->first == kLocalSendProviderId) {
        chat.active_transfer = std::make_pair(TransferIdentity{{selected_->first, PeerRoute()}, id},
                                               TransferDirection::Outgoing);
    }
    chat.scroll = 0;
    draft_.clear();
    cursor_ = 0;
    status_ = irc_message ? "Sending via IRC"
        : telegram_message ? "Sending via Telegram" : "Waiting for acceptance";
}

bool ConnectWorkspace::CanSendFile() {
    const auto* chat = Selected();
    if (!Running() || !chat || !chat->online || !chat->supports_files) return false;
    if (selected_->first == kLocalSendProviderId) return true;
    if (selected_->first == telegram::kTelegramProviderId) {
        return telegram_provider_->Running() && !chat->active_transfer &&
            telegram_provider_->IsAuthorized(selected_->second);
    }
    return !active_settings_.peer_fingerprint.empty() &&
           (selected_->second == active_settings_.peer_id ||
            (selected_->second == kTextLTManualPeerId && !active_settings_.peer_port.empty()));
}

std::string ConnectWorkspace::PeerRoute() const {
    const auto& peer = selected_->second;
    return selected_->first == kTextLTProviderId && !active_settings_.peer_port.empty() && peer == active_settings_.peer_id
        ? kTextLTManualPeerId : peer;
}

bool ConnectWorkspace::SendFile(const std::filesystem::path& path, std::string& error) {
    if (!CanSendFile()) {
        error = "This peer is not configured for file transfers";
        return false;
    }
    std::error_code status;
    if (!std::filesystem::is_regular_file(path, status)) {
        error = "Select a regular file";
        return false;
    }
    const auto size = std::filesystem::file_size(path, status);
    if (status) {
        error = "Could not read the file size";
        return false;
    }
    auto input = std::make_unique<std::ifstream>(path, std::ios::binary);
    if (!*input) {
        error = "Could not open the file";
        return false;
    }
    return QueueFile(Utf8FromPath(path.filename()), size, std::move(input), error);
}

bool ConnectWorkspace::OffersTextFile() {
    return CanSendFile() && selected_->first == kLocalSendProviderId &&
        draft_.size() > kLocalSendInlineTextLimit;
}

void ConnectWorkspace::SendDraftAsFile() {
    if (!OffersTextFile()) return;
    std::string error;
    if (!QueueFile("message.txt", draft_.size(), std::make_unique<std::istringstream>(draft_), error)) {
        Report(NotificationType::Error, std::move(error));
        return;
    }
    draft_.clear();
    cursor_ = 0;
}

bool ConnectWorkspace::QueueFile(std::string name, std::uint64_t size,
                                 std::unique_ptr<std::istream> input, std::string& error) {
    const auto id = "file-" + std::to_string(++next_message_);
    TransferIdentity identity{{selected_->first, PeerRoute()}, id};
    auto* provider = service_->FindProvider(selected_->first);
    const auto result = provider->Send({
        identity, {kFileTypeId, {}, name, size}, std::move(input)
    });
    if (!result.accepted) {
        error = result.reason;
        return false;
    }
    auto& chat = *Selected();
    chat.activity = ++activity_;
    const auto pending = selected_->first == telegram::kTelegramProviderId
        ? "Queued for upload" : "Waiting for acceptance";
    chat.messages.push_back({id, name + " (" + std::to_string(size) + " bytes)",
                             pending, true, true});
    chat.active_transfer = std::make_pair(std::move(identity), TransferDirection::Outgoing);
    chat.scroll = 0;
    status_ = pending;
    return true;
}

void ConnectWorkspace::CancelTransfer() {
    auto* chat = Selected();
    if (!chat || !chat->active_transfer) return;
    const auto& [identity, direction] = *chat->active_transfer;
    auto* provider = service_->FindProvider(identity.peer.provider_id);
    const auto result = provider->Cancel(identity, direction);
    status_ = result.accepted ? "Cancelling transfer" : result.reason;
}

void ConnectWorkspace::RetryPin() {
    auto* chat = Selected();
    if (!chat || !chat->waiting_for_pin || !chat->active_transfer) return;
    const auto& identity = chat->active_transfer->first;
    const auto result = service_->FindProvider(identity.peer.provider_id)->RetryWithPin(identity, pin_);
    if (result.accepted) {
        pin_.clear();
        chat->pin.clear();
        chat->waiting_for_pin = false;
        FocusColumn(composer_, ConnectColumn::Conversation);
        status_ = "Retrying LocalSend offer";
    } else {
        status_ = result.reason;
    }
}

void ConnectWorkspace::Decide(bool accept) {
    auto* chat = Selected();
    if (!Running() || !chat || !chat->offer) return;
    const PeerKey peer{chat->offer->identity.peer.provider_id, chat->offer->identity.peer.peer_id};
    const bool remember = CanRemember(chat->offer->identity.peer) && !auto_accept_peers_.count(peer);
    const auto result = ResolveOffer(*chat, accept, accept && remember);
    if (result.accepted) FocusColumn(composer_, ConnectColumn::Conversation);
    if (!accept) {
        status_ = result.accepted ? "Offer declined" : result.reason;
    } else if (result.accepted && remember) {
        status_ = auto_accept_peers_.count(peer)
            ? "Offer accepted. Future requests from this app will be accepted automatically."
            : "Offer accepted, but the automatic-accept preference could not be saved.";
    } else {
        status_ = result.accepted ? "Offer accepted" : result.reason;
    }
}

ProviderResult ConnectWorkspace::ResolveOffer(Conversation& chat, bool accept, bool remember_app) {
    if (!chat.offer) return {false, "This offer is no longer available."};
    const auto& id = chat.offer->identity;
    auto* provider = service_->FindProvider(id.peer.provider_id);
    if (!provider) return {false, "The connection is no longer available."};
    ProviderResult result;
    if (!accept) {
        result = provider->Decline(id, "Declined by recipient");
    } else if (chat.offer->metadata.type_id == kFileTypeId) {
        result = provider->AcceptFile(id, [downloads = downloads_, name = *chat.offer->metadata.display_name] {
            return MakeDownloadDestination(downloads(), name);
        });
    } else {
        result = provider->Accept(id, nullptr);
    }
    if (result.accepted && accept && remember_app) {
        const PeerKey peer{id.peer.provider_id, id.peer.peer_id};
        auto_accept_peers_.insert(peer);
        if (!SaveSettings()) auto_accept_peers_.erase(peer);
    }
    if (result.accepted) chat.offer.reset();
    return result;
}

void ConnectWorkspace::Handle(const Peer& peer) {
    auto identity = peer.identity;
    const bool manual = identity.peer_id == kTextLTManualPeerId;
    if (manual && !active_settings_.peer_id.empty()) identity.peer_id = active_settings_.peer_id;
    auto& chat = Get(identity);
    if (!manual || identity.peer_id == kTextLTManualPeerId) chat.name = peer.display_name;
    if (manual || active_settings_.peer_port.empty() || identity.peer_id != active_settings_.peer_id) {
        chat.supports_files = std::any_of(peer.capabilities.begin(), peer.capabilities.end(),
            [](const Capability& capability) { return capability.type_id == kFileTypeId; });
    }
    chat.online = peer.online;
    if (!peer.online && identity.provider_id == kTextLTProviderId) chat.authenticated_capabilities.clear();
    if (!manual) chat.protocol = peer.protocol_version;
    const auto target_separator = peer.display_name.rfind(" / ");
    if (identity.provider_id == kIrcProviderId && requested_irc_target_ &&
        IrcServerFromPeer(identity.peer_id) == requested_irc_target_->first &&
        target_separator != std::string::npos &&
        peer.display_name.compare(target_separator + 3, std::string::npos, requested_irc_target_->second) == 0) {
        if (panel_ == Panel::Inbox && IsIrcServerSelected() &&
            SelectedIrcServer() == requested_irc_target_->first) {
            OpenConversation({identity.provider_id, identity.peer_id}, Focused());
        }
        requested_irc_target_.reset();
    }
}

void ConnectWorkspace::Handle(const PeerCapabilities& peer) {
    auto identity = peer.identity;
    const bool manual = identity.peer_id == kTextLTManualPeerId;
    if (manual && !active_settings_.peer_id.empty()) identity.peer_id = active_settings_.peer_id;
    auto& chat = Get(identity);
    chat.authenticated_capabilities = peer.capabilities;
    if (manual) chat.online = true;
    chat.supports_files = std::any_of(peer.capabilities.begin(), peer.capabilities.end(),
        [](const Capability& capability) { return capability.type_id == kFileTypeId; });
}

void ConnectWorkspace::Handle(const IncomingOffer& offer) {
    auto& chat = Get(offer.identity.peer);
    MarkActivity(chat);
    const bool telegram_offer = offer.identity.peer.provider_id == telegram::kTelegramProviderId;
    if (telegram_offer && (chat.offer || chat.active_transfer)) {
        chat.telegram_offers.push_back(offer);
        return;
    }
    chat.offer = offer;
    const bool local_send = offer.identity.peer.provider_id == kLocalSendProviderId;
    const bool browser = !local_send && !telegram_offer && !CanRemember(offer.identity.peer);
    const bool file = offer.metadata.type_id == kFileTypeId;
    if (file) {
        const auto size = offer.metadata.byte_length
            ? std::to_string(*offer.metadata.byte_length) + " bytes" : "size unknown";
        chat.messages.push_back({offer.identity.transfer_id,
            offer.metadata.display_name.value_or("download") + " (" + size + ")",
            "Waiting for acceptance", false, true});
        chat.active_transfer = std::make_pair(offer.identity, TransferDirection::Incoming);
    }
    if (!file && (local_send || browser)) {
        chat.active_transfer = std::make_pair(offer.identity, TransferDirection::Incoming);
    }
    status_ = file ? "Incoming file offer from " + chat.name
        : offer.metadata.schema_version ? "Incoming item: " + offer.metadata.display_name.value_or(offer.metadata.type_id)
                                        : "Incoming text offer from " + chat.name;
    const PeerKey peer{offer.identity.peer.provider_id, offer.identity.peer.peer_id};
    if (!telegram_offer && auto_accept_peers_.count(peer)) {
        const auto result = ResolveOffer(chat, true, false);
        status_ = result.accepted ? "Accepted automatically from " + chat.name : result.reason;
    }
}

void ConnectWorkspace::Handle(const ReceivedContent& content) {
    auto& chat = Get(content.identity.peer);
    MarkActivity(chat);
    if (const auto* text = std::get_if<TextPayload>(&content.payload)) {
        chat.messages.push_back({content.identity.transfer_id, text->utf8, {}, false});
    } else if (std::holds_alternative<StructuredPayload>(content.payload)) {
        const auto found = std::find_if(chat.messages.begin(), chat.messages.end(), [&](const auto& message) {
            return message.item && message.id == content.identity.transfer_id;
        });
        if (found == chat.messages.end()) {
            chat.messages.push_back({content.identity.transfer_id,
                content.metadata.display_name.value_or(content.metadata.type_id), "Received item", false, false,
                content, "Ready to import"});
            Report(NotificationType::Success, "Snapshot received from " + chat.name + ". Ready to import.");
        }
    }
}

void ConnectWorkspace::Handle(const TransferEvent& transfer) {
    const bool outgoing = transfer.direction == TransferDirection::Outgoing;
    auto peer = transfer.identity.peer;
    if (outgoing && peer.peer_id == kTextLTManualPeerId && !active_settings_.peer_id.empty()) {
        peer.peer_id = active_settings_.peer_id;
    }
    auto& chat = Get(peer);
    const bool telegram_file = peer.provider_id == telegram::kTelegramProviderId;
    if (telegram_file && !outgoing) {
        const auto queued = std::find_if(chat.telegram_offers.begin(), chat.telegram_offers.end(),
            [&](const IncomingOffer& offer) { return offer.identity.transfer_id == transfer.identity.transfer_id; });
        if (queued != chat.telegram_offers.end()) {
            chat.telegram_offers.erase(queued);
            return;
        }
    }
    if (transfer.state == TransferState::Pending && transfer.failure == TransferFailure::PinRequired) {
        chat.waiting_for_pin = true;
    }
    const auto summary = outgoing && peer.provider_id == kIrcProviderId && transfer.state == TransferState::Completed
        ? "Sent" : !outgoing && transfer.state == TransferState::Completed
        ? "Received" : telegram_file && !outgoing && transfer.state == TransferState::InProgress
            ? "Downloading" : TransferLabel(transfer.state);
    status_ = transfer.reason ? summary + ": " + *transfer.reason : summary;
    if (outgoing && peer.provider_id == kTextLTProviderId &&
        (transfer.failure == TransferFailure::ConnectionFailure || transfer.failure == TransferFailure::Timeout)) {
        status_ += ". Delivery unconfirmed. Check with the recipient before resending.";
    }
    if (transfer.state == TransferState::InProgress && transfer.bytes_transferred && transfer.total_bytes) {
        status_ = std::to_string(*transfer.bytes_transferred) + " / " +
                  std::to_string(*transfer.total_bytes) + " bytes";
    } else if (telegram_file && !outgoing && transfer.state == TransferState::InProgress &&
               transfer.bytes_transferred) {
        status_ = "Downloaded " + std::to_string(*transfer.bytes_transferred) + " bytes";
    }
    for (auto message = chat.messages.rbegin(); message != chat.messages.rend(); ++message) {
        if ((outgoing || message->file) && message->outgoing == outgoing &&
            message->id == transfer.identity.transfer_id) {
            const bool changed = message->status != status_;
            message->status = status_;
            // Surface outcomes for transfers the user can see in their history,
            // not progress, routine chat receipts, or background provider events.
            if (changed && notify_) {
                if (transfer.state == TransferState::Failed) {
                    notify_(NotificationType::Error, "Connect: Transfer failed" +
                        (transfer.reason ? ": " + *transfer.reason : "."));
                } else if (transfer.state == TransferState::Completed && message->sent_snapshot) {
                    notify_(NotificationType::Success, "Connect: Snapshot delivered to " + chat.name);
                } else if (transfer.state == TransferState::Completed && message->file) {
                    notify_(NotificationType::Success, outgoing ? "Connect: File delivered to " + chat.name
                                                               : "Connect: File received from " + chat.name);
                } else if (transfer.state == TransferState::Declined && message->sent_snapshot) {
                    notify_(NotificationType::Warning, "Connect: Snapshot declined by " + chat.name);
                }
            }
            break;
        }
    }
    if (!outgoing && chat.offer && chat.offer->identity.transfer_id == transfer.identity.transfer_id &&
        transfer.state != TransferState::InProgress) chat.offer.reset();
    if (chat.active_transfer && chat.active_transfer->first.transfer_id == transfer.identity.transfer_id &&
        chat.active_transfer->second == transfer.direction && transfer.state != TransferState::InProgress &&
        transfer.state != TransferState::Pending) {
        chat.active_transfer.reset();
        chat.waiting_for_pin = false;
        chat.pin.clear();
        if (selected_ == PeerKey{peer.provider_id, peer.peer_id}) {
            pin_.clear();
            if (active_ == cancel_transfer_ || active_ == pin_input_ || active_ == retry_pin_) active_ = composer_;
        }
    }
    if (auto* selected = Selected(); selected && !selected->offer &&
        (active_ == accept_ || active_ == decline_)) {
        active_ = composer_;
    }
    if (!chat.offer && !chat.active_transfer && !chat.telegram_offers.empty()) {
        auto next = std::move(chat.telegram_offers.front());
        chat.telegram_offers.pop_front();
        Handle(next);
    }
}

void ConnectWorkspace::Handle(const IncomingConnectionFailure& failure) {
    if (failure.provider_id == connect::kTextLTProviderId) NetworkMessage(failure.reason);
    status_ = failure.reason;
}

void ConnectWorkspace::Handle(const LocalSendConnectResult& result) {
    status_ = result.message;
    if (result.peer && panel_ == Panel::LocalSend) {
        OpenConversation({result.peer->provider_id, result.peer->peer_id}, Focused());
    }
}

Component ConnectWorkspace::ActiveChild() {
    return active_;
}

void ConnectWorkspace::SetActiveChild(ComponentBase* child) {
    for (const auto& component : children()) {
        if (component.get() != child) continue;
        active_ = component;
        if (component == navigator_ || component == toggle_native_ || component == textlt_config_ ||
            component == toggle_localsend_ || component == refresh_localsend_ ||
            component == connect_by_ip_) {
            navigation_state_.Focus(ConnectColumn::LocalConnections);
        }
        else if (component == messenger_navigator_ || component == toggle_telegram_ ||
                 component == telegram_settings_ || component == toggle_irc_ || component == irc_settings_) {
            navigation_state_.Focus(ConnectColumn::Messengers);
        }
        else navigation_state_.Focus(ConnectColumn::Conversation);
        return;
    }
}

void ConnectWorkspace::FocusColumn(Component component, ConnectColumn column) {
    if (!component) return;
    active_ = component;
    navigation_state_.Focus(column);
    if (component == toggle_irc_ || component == irc_settings_) {
        const int row = component == toggle_irc_ ? irc_toggle_row_ : irc_controls_row_;
        navigation_state_.Scroll(column, row - navigation_state_.ScrollOffset(column),
                                 messenger_scroll_max_);
    }
    component->TakeFocus();
}

void ConnectWorkspace::UpdateNavigatorScrollLimits() {
    if (!navigator_box_.IsEmpty()) {
        const int height = navigator_box_.y_max - navigator_box_.y_min + 1;
        navigator_visible_rows_ = std::max(1, height - 4);
    }
    navigator_scroll_max_ = std::max(0, navigator_content_rows_ - navigator_visible_rows_);
    navigation_state_.Scroll(ConnectColumn::LocalConnections, 0, navigator_scroll_max_);
}

void ConnectWorkspace::UpdateMessengerScrollLimits() {
    if (!messenger_box_.IsEmpty()) {
        const int height = messenger_box_.y_max - messenger_box_.y_min + 1;
        messenger_visible_rows_ = std::max(1, height - 9);
    }
    messenger_scroll_max_ = std::max(0, messenger_content_rows_ - messenger_visible_rows_);
    navigation_state_.Scroll(ConnectColumn::Messengers, 0, messenger_scroll_max_);
}

bool ConnectWorkspace::Paste(Event event) {
    if (!ClipboardController::IsPasteEvent(event)) return false;
    if (pending_share_ || preview_ || panel_ != Panel::Inbox || InboxOnly()) return true;
    if (IsIrcServerSelected() && irc_target_input_->Focused()) {
        return irc_target_input_->OnEvent(std::move(event));
    }
    if (auto* chat = Selected(); chat && chat->waiting_for_pin && pin_input_->Focused()) {
        return pin_input_->OnEvent(std::move(event));
    }
    if (selected_ && !IsIrcServerSelected()) {
        FocusColumn(composer_, ConnectColumn::Conversation);
        return composer_->OnEvent(std::move(event));
    }
    return true;
}

bool ConnectWorkspace::HandleMessageMenuEvent(Event event) {
    if (message_menu_.IsOpen() && message_menu_.OnEvent(event)) return true;
    if (pending_share_ || preview_) return false;
    if (event.is_mouse() && event.mouse().button == Mouse::Right &&
        event.mouse().motion == Mouse::Pressed) {
        for (const auto& rows : {&tab_rows_, &inbox_rows_}) {
            const auto row = std::find_if(rows->begin(), rows->end(), [&](const PeerRow& item) {
                return item.box.Contain(event.mouse().x, event.mouse().y);
            });
            if (row != rows->end()) {
                OpenTabMenu(row->key, event.mouse().x, event.mouse().y);
                return true;
            }
        }
    }
    if (!event.is_mouse()) return false;
    const auto& mouse = event.mouse();
    if (mouse.button != Mouse::Right || mouse.motion != Mouse::Pressed ||
        !history_box_.Contain(mouse.x, mouse.y)) return false;

    const auto row = std::find_if(message_rows_.begin(), message_rows_.end(), [&](const auto& entry) {
        return entry.second.Contain(mouse.x, mouse.y);
    });
    const auto* chat = Selected();
    if (!chat || chat->messages.empty() || IsIrcServerSelected()) return false;
    const bool on_message = row != message_rows_.end() && row->first < chat->messages.size();
    std::vector<ContextMenuComponent::Item> items;
    if (on_message) {
        const bool can_copy = write_clipboard_ && !chat->messages[row->first].text.empty();
        items = {{"copy", "Copy", can_copy}, {"delete", "Delete"}, {"cut", "Cut", can_copy}, {"", ""}};
    }
    items.push_back({"clear", "Clear all"});
    message_menu_.Open(mouse.x, mouse.y, std::move(items),
        [this, key = *selected_, index = on_message ? row->first : chat->messages.size(),
         x = mouse.x, y = mouse.y](const std::string& command) {
            if (command == "clear") ConfirmClearHistory(key, x, y);
            else if (selected_ == key) ExecuteMessageCommand(command, index);
        });
    return true;
}

bool ConnectWorkspace::HandleSendEnter(Event event) {
    if ((event != Event::Return && event.input() != "\n" && event.input() != "\r") ||
        !composer_->Focused() || !selected_ || panel_ != Panel::Inbox || InboxOnly() ||
        pending_share_ || preview_ || IsIrcServerSelected()) return false;
    Send();
    return true;
}

void ConnectWorkspace::CloseMessageMenu() {
    message_menu_.Close();
}

Element ConnectWorkspace::RenderMessageMenu() {
    return message_menu_.Render();
}

void ConnectWorkspace::ExecuteMessageCommand(const std::string& command, std::size_t index) {
    auto* chat = Selected();
    if (!chat || index >= chat->messages.size()) return;
    const auto message = chat->messages.begin() + index;
    if (command != "delete") {
        if (!write_clipboard_ || !write_clipboard_(message->text)) {
            Report(NotificationType::Error, ClipboardController::kWriteFailed);
            return;
        }
        if (command == "copy") {
            Report(NotificationType::Success, "Message copied");
            return;
        }
    }
    chat->messages.erase(message);
    Report(NotificationType::Success, command == "cut" ? "Message cut" : "Message deleted");
}

bool ConnectWorkspace::OnEvent(Event event) {
    if (pending_share_ || preview_) return StructuredEvent(event);
    if (event.is_mouse()) {
        if (WorkspaceControlsEvent(event)) return true;
        const auto mouse = event.mouse();
        if (navigator_box_.Contain(mouse.x, mouse.y)) return NavigatorEvent(event);
        if (messenger_box_.Contain(mouse.x, mouse.y)) return MessengerNavigatorEvent(event);
        if (split_peer_ && passive_chat_box_.Contain(mouse.x, mouse.y)) {
            if (const int delta = ScrollDelta(event)) {
                auto& chat = conversations_.at(*split_peer_);
                chat.scroll = std::clamp(chat.scroll - delta * 3, 0,
                                         std::max(0, passive_history_rows_ - 1));
            } else if (Pressed(event)) {
                const auto key = *split_peer_;
                OpenConversation(key);
            }
            return true;
        }
        if (!conversation_box_.Contain(mouse.x, mouse.y) || !Selected()) return false;
        if (IsIrcServerSelected()) {
            for (const auto& control : {toggle_irc_, irc_settings_, copy_server_responses_,
                     irc_target_input_, irc_join_, irc_private_}) {
                if (control->OnEvent(event)) return true;
            }
            return false;
        }
        if (NeedsConnectionAction() && connection_button_->OnEvent(event)) return true;
        for (const auto& control : irc_leave_controls_) {
            if (control.box.Contain(mouse.x, mouse.y) && control.button->OnEvent(event)) return true;
        }
    }
    if (Paste(event)) return true;
    if (event.is_mouse()) {
        const auto mouse = event.mouse();
        if (history_box_.Contain(mouse.x, mouse.y)) {
            if (auto* chat = Selected(); chat && ScrollDelta(event)) {
                chat->scroll = std::clamp(chat->scroll - ScrollDelta(event) * 3, 0,
                                          std::max(0, history_rows_ - 1));
                if (!chat->scroll) chat->unread = false;
                return true;
            }
            if (Pressed(event)) {
                for (const auto& [index, box] : preview_rows_boxes_) {
                    if (box.Contain(mouse.x, mouse.y)) {
                        OpenPreview(index);
                        return true;
                    }
                }
                FocusColumn(composer_, ConnectColumn::Conversation);
                return true;
            }
        }
        if (auto* chat = Selected(); chat && chat->offer) {
            if (accept_->OnEvent(event) || decline_->OnEvent(event)) return true;
        }
        if (Selected() && Selected()->waiting_for_pin) {
            if (pin_input_->OnEvent(event)) {
                FocusColumn(pin_input_, ConnectColumn::Conversation);
                return true;
            }
            if (retry_pin_->OnEvent(event)) {
                FocusColumn(retry_pin_, ConnectColumn::Conversation);
                return true;
            }
        }
        if (OffersTextFile() && draft_file_->OnEvent(event)) {
            FocusColumn(draft_file_, ConnectColumn::Conversation);
            return true;
        }
        if (CanSendFile() && send_file_->OnEvent(event)) {
            FocusColumn(send_file_, ConnectColumn::Conversation);
            return true;
        }
        if (Selected() && Selected()->active_transfer && cancel_transfer_->OnEvent(event)) {
            FocusColumn(cancel_transfer_, ConnectColumn::Conversation);
            return true;
        }
        if (composer_->OnEvent(event)) {
            FocusColumn(composer_, ConnectColumn::Conversation);
            return true;
        }
        if (CanSendIrcMessage() && send_->OnEvent(event)) {
            FocusColumn(send_, ConnectColumn::Conversation);
            return true;
        }
        if (Pressed(event) && conversation_box_.Contain(mouse.x, mouse.y)) {
            FocusColumn(composer_, ConnectColumn::Conversation);
            return true;
        }
        return false;
    }
    if (!Focused()) return false;
    if (event == Event::Escape && (panel_ != Panel::Inbox || inbox_open_)) {
        panel_ = Panel::Inbox;
        inbox_open_ = false;
        FocusColumn(Selected() ? (IsIrcServerSelected() ? irc_target_input_ : composer_) : new_button_,
                    ConnectColumn::Conversation);
        return true;
    }
    if (event == Event::Tab || event == Event::TabReverse) {
        auto choices = WorkspaceControls();
        if (panel_ == Panel::New || panel_ == Panel::Manage) {
            choices.insert(choices.end(), provider_buttons_.begin(), provider_buttons_.end());
            if (panel_ == Panel::Manage) choices.push_back(diagnostics_button_);
        } else if (panel_ == Panel::TextLT) {
            choices.insert(choices.end(), {navigator_, toggle_native_, textlt_config_});
        } else if (panel_ == Panel::LocalSend) {
            choices.insert(choices.end(), {navigator_, toggle_localsend_});
            if (localsend_runtime_.listening) choices.push_back(refresh_localsend_);
            choices.push_back(connect_by_ip_);
        } else if (panel_ == Panel::Telegram) {
            choices.insert(choices.end(), {toggle_telegram_, telegram_settings_, messenger_navigator_});
        } else if (panel_ == Panel::Irc) {
            choices.insert(choices.end(), {irc_settings_, messenger_navigator_, copy_server_responses_});
            if (!irc_provider_->Profiles().empty()) choices.push_back(toggle_irc_);
        } else {
            if (!tab_rows_.empty()) choices.push_back(tabs_navigator_);
            if (!inbox_box_.IsEmpty()) {
                choices.push_back(inbox_navigator_);
                choices.push_back(manage_button_);
            }
            if (!conversation_box_.IsEmpty() && Selected()) {
                if (IsIrcServerSelected()) {
                    choices.insert(choices.end(), {toggle_irc_, irc_settings_, copy_server_responses_,
                        irc_target_input_, irc_join_, irc_private_});
                } else {
                    choices.push_back(composer_);
                    if (CanSendIrcMessage()) choices.push_back(send_);
                    if (CanSendFile()) choices.push_back(send_file_);
                    if (OffersTextFile()) choices.push_back(draft_file_);
                    if (Selected()->waiting_for_pin) choices.insert(choices.end(), {pin_input_, retry_pin_});
                    if (Selected()->active_transfer) choices.push_back(cancel_transfer_);
                    if (Selected()->offer) choices.insert(choices.end(), {accept_, decline_});
                    if (NeedsConnectionAction()) choices.push_back(connection_button_);
                    for (const auto& control : irc_leave_controls_) {
                        if (!control.box.IsEmpty()) choices.push_back(control.button);
                    }
                }
            }
        }
        const auto current = std::find(choices.begin(), choices.end(), active_);
        const int total = static_cast<int>(choices.size());
        const int index = current == choices.end() ? (event == Event::Tab ? -1 : 0)
                                                   : static_cast<int>(current - choices.begin());
        choices[(index + total + (event == Event::Tab ? 1 : -1)) % total]->TakeFocus();
        return true;
    }
    if (ScrollDelta(event) && navigation_state_.FocusedColumn() == ConnectColumn::LocalConnections) {
        UpdateNavigatorScrollLimits();
        navigation_state_.Scroll(ConnectColumn::LocalConnections,
                                 ScrollDelta(event) * 5, navigator_scroll_max_);
        return true;
    }
    if (ScrollDelta(event) && navigation_state_.FocusedColumn() == ConnectColumn::Messengers) {
        navigation_state_.Scroll(ConnectColumn::Messengers, ScrollDelta(event) * 5,
                                 messenger_scroll_max_);
        return true;
    }
    if (ScrollDelta(event)) {
        if (auto* chat = Selected()) {
            chat->scroll = std::clamp(chat->scroll - ScrollDelta(event) * 5, 0,
                                      std::max(0, history_rows_ - 1));
            if (!chat->scroll) chat->unread = false;
        }
        return true;
    }
    return active_->OnEvent(event);
}

bool ConnectWorkspace::NavigatorEvent(Event event) {
    if (event.is_mouse()) {
        if (panel_ == Panel::TextLT && toggle_native_->OnEvent(event)) {
            FocusColumn(toggle_native_, ConnectColumn::LocalConnections);
            return true;
        }
        if (panel_ == Panel::TextLT && textlt_config_->OnEvent(event)) {
            FocusColumn(textlt_config_, ConnectColumn::LocalConnections);
            return true;
        }
        if (panel_ == Panel::LocalSend && toggle_localsend_->OnEvent(event)) {
            FocusColumn(toggle_localsend_, ConnectColumn::LocalConnections);
            return true;
        }
        if (panel_ == Panel::LocalSend && localsend_runtime_.listening && refresh_localsend_->OnEvent(event)) {
            FocusColumn(refresh_localsend_, ConnectColumn::LocalConnections);
            return true;
        }
        if (panel_ == Panel::LocalSend && connect_by_ip_->OnEvent(event)) {
            FocusColumn(connect_by_ip_, ConnectColumn::LocalConnections);
            return true;
        }
        if (Pressed(event)) {
            const auto mouse = event.mouse();
            for (const auto& row : peer_rows_) {
                if (row.box.Contain(mouse.x, mouse.y)) {
                    CloseStructuredPicker();
                    OpenConversation(row.key);
                    return true;
                }
            }
            FocusColumn(navigator_, ConnectColumn::LocalConnections);
            return true;
        }
        const int scroll_delta = ScrollDelta(event);
        if (scroll_delta) {
            UpdateNavigatorScrollLimits();
            navigation_state_.Scroll(ConnectColumn::LocalConnections,
                                     scroll_delta * 3, navigator_scroll_max_);
            FocusColumn(navigator_, ConnectColumn::LocalConnections);
            return true;
        }
        return false;
    }
    const int scroll_delta = ScrollDelta(event);
    if (scroll_delta) {
        UpdateNavigatorScrollLimits();
        navigation_state_.Scroll(ConnectColumn::LocalConnections,
                                 scroll_delta * 5, navigator_scroll_max_);
        return true;
    }
    return SetupPeerEvent(event, peer_rows_, ConnectColumn::LocalConnections,
                          navigator_visible_rows_, navigator_scroll_max_);
}

bool ConnectWorkspace::MessengerNavigatorEvent(Event event) {
    if (event.is_mouse()) {
        for (auto& control : irc_leave_controls_) {
            if (!control.box.Contain(event.mouse().x, event.mouse().y) || !control.button->OnEvent(event)) continue;
            FocusColumn(control.button, ConnectColumn::Messengers);
            return true;
        }
        if (panel_ == Panel::Telegram && toggle_telegram_->OnEvent(event)) {
            FocusColumn(toggle_telegram_, ConnectColumn::Messengers);
            return true;
        }
        if (panel_ == Panel::Telegram && telegram_settings_->OnEvent(event)) {
            FocusColumn(telegram_settings_, ConnectColumn::Messengers);
            return true;
        }
        if (panel_ == Panel::Irc && irc_settings_->OnEvent(event)) {
            FocusColumn(irc_settings_, ConnectColumn::Messengers);
            return true;
        }
        if (panel_ == Panel::Irc && !irc_provider_->Profiles().empty() && toggle_irc_->OnEvent(event)) {
            FocusColumn(toggle_irc_, ConnectColumn::Messengers);
            return true;
        }
        if (panel_ == Panel::Irc && copy_server_responses_->OnEvent(event)) {
            return true;
        }
        if (Pressed(event)) {
            const auto mouse = event.mouse();
            for (const auto& row : messenger_peer_rows_) {
                if (!row.box.Contain(mouse.x, mouse.y)) continue;
                OpenConversation(row.key);
                return true;
            }
            FocusColumn(messenger_navigator_, ConnectColumn::Messengers);
            return true;
        }
        const int scroll_delta = ScrollDelta(event);
        if (scroll_delta) {
            UpdateMessengerScrollLimits();
            navigation_state_.Scroll(ConnectColumn::Messengers, scroll_delta * 3,
                                     messenger_scroll_max_);
            FocusColumn(messenger_navigator_, ConnectColumn::Messengers);
            return true;
        }
        return false;
    }

    if (ScrollDelta(event)) {
        UpdateMessengerScrollLimits();
        navigation_state_.Scroll(ConnectColumn::Messengers, ScrollDelta(event) * 5,
                                 messenger_scroll_max_);
        return true;
    }
    return SetupPeerEvent(event, messenger_peer_rows_, ConnectColumn::Messengers,
                          messenger_visible_rows_, messenger_scroll_max_);
}

bool ConnectWorkspace::SetupPeerEvent(Event event, const std::vector<PeerRow>& rows,
                                      ConnectColumn column, int visible_rows, int scroll_max) {
    if (rows.empty()) return false;
    const auto current = std::find_if(rows.begin(), rows.end(), [&](const PeerRow& row) {
        return setup_peer_ == row.key;
    });
    if (event == Event::Return) {
        OpenConversation((current == rows.end() ? rows.front() : *current).key);
        return true;
    }
    if (event != Event::ArrowUp && event != Event::ArrowDown) return false;
    const int delta = event == Event::ArrowUp ? -1 : 1;
    const int index = current == rows.end() ? (delta > 0 ? -1 : static_cast<int>(rows.size()))
                                            : static_cast<int>(current - rows.begin());
    const auto& row = rows[std::clamp(index + delta, 0, static_cast<int>(rows.size()) - 1)];
    setup_peer_ = row.key;
    const int offset = navigation_state_.ScrollOffset(column);
    const int target = std::clamp(offset, std::max(0, row.content_row - visible_rows + 1), row.content_row);
    navigation_state_.Scroll(column, target - offset, scroll_max);
    return true;
}

Element ConnectWorkspace::RenderNavigator(int width) {
    peer_rows_.clear();
    peer_rows_.reserve(conversations_.size());
    navigator_content_rows_ = 0;
    const auto button = [](const Component& component) {
        auto rendered = component->Render();
        return component->Focused() ? rendered | focus : rendered;
    };
    const bool controls_focused = toggle_native_->Focused() || textlt_config_->Focused() || toggle_localsend_->Focused() ||
        refresh_localsend_->Focused() || connect_by_ip_->Focused();
    const bool compact = Terminal::Size().dimy <= 26;
    Elements rows;
    int wrapped_content_rows = 0;
    const auto append_online_apps = [this, &rows, &wrapped_content_rows, width, controls_focused, compact](const std::string& provider_id,
                                                                           bool running) {
        rows.push_back(text(" "));
        rows.push_back(text("Open the link in browser"));
        const bool native = provider_id == kTextLTProviderId;
        const auto port = native ? native_browser_port_ : localsend_runtime_.https_port.value_or(0);
        if (running && port) {
            const auto& ip = native ? native_browser_ip_ : localsend_runtime_.interface_ip;
            const std::string link = "https://" + ip + ":" + std::to_string(port);
            const auto line_width = static_cast<std::size_t>(std::max(1, width - 2));
            for (std::size_t offset = 0; offset < link.size(); offset += line_width) {
                rows.push_back(text(link.substr(offset, line_width)) | color(theme_.header) | hyperlink(link));
            }
        } else {
            const std::string status = running ? "HTTPS link unavailable" : "Start to show HTTPS link";
            const int line_width = std::max(1, width - 2);
            wrapped_content_rows += std::max(
                0, (string_width(status) + line_width - 1) / line_width - 1);
            rows.push_back(paragraph(status) | dim);
        }
        rows.push_back(text(" "));
        rows.push_back(text("Online apps") | bold);
        std::vector<std::pair<PeerKey, std::string>> online;
        if (provider_id == kLocalSendProviderId) {
            if (auto* provider = FindLocalSendProvider()) {
                for (const auto& peer : provider->OnlinePeers()) {
                    const PeerKey key{peer.identity.provider_id, peer.identity.peer_id};
                    auto& chat = Get({key.first, key.second});
                    chat.name = peer.display_name;
                    chat.online = peer.online;
                    chat.protocol = peer.protocol_version;
                    chat.supports_files = std::any_of(peer.capabilities.begin(), peer.capabilities.end(),
                        [](const Capability& capability) { return capability.type_id == kFileTypeId; });
                    online.emplace_back(key, peer.display_name);
                }
            }
        } else {
            for (const auto& [key, chat] : conversations_) {
                if (key.first == provider_id && chat.online && chat.protocol) online.emplace_back(key, chat.name);
            }
        }
        if (online.empty()) {
            if (!compact) rows.push_back(text("No apps online") | dim);
            return;
        }
        for (const auto& [key, name] : online) {
            peer_rows_.push_back(
                {key, Box{}, static_cast<int>(rows.size()) + wrapped_content_rows});
            const int row_width = std::max(1, width - 1);
            const int status_width = std::min(7, row_width);
            const int name_width = std::max(1, row_width - status_width);
            Element row = hbox({
                text(VisibleLabel(" " + name, 0, name_width)) | size(WIDTH, EQUAL, name_width),
                text(" Online") | size(WIDTH, EQUAL, status_width),
            });
            if (setup_peer_ == key || (!setup_peer_ && selected_ == key)) {
                row = row | inverted;
                if (!controls_focused) row = row | focus;
            }
            rows.push_back(row | reflect(peer_rows_.back().box));
        }
    };
    for (const auto& provider : providers_) {
        if (provider != kTextLTProviderId && provider != kLocalSendProviderId) continue;
        const bool native = provider == kTextLTProviderId;
        if (native != (panel_ == Panel::TextLT)) continue;
        auto heading = text(native ? "TEXTLT" : "LOCALSEND") | bold | color(theme_.modal_accent);
        auto toggle = button(native ? toggle_native_ : toggle_localsend_);
        if (width >= 20) rows.push_back(hbox({std::move(heading), filler(), std::move(toggle)}));
        else {
            rows.push_back(std::move(heading));
            rows.push_back(hbox({filler(), std::move(toggle)}));
        }
        if (native) {
            rows.push_back(hbox({button(textlt_config_), filler()}));
            append_online_apps(kTextLTProviderId, native_running_);
        } else {
            auto refresh = button(refresh_localsend_);
            auto connect_by_ip = button(connect_by_ip_);
            if (compact && width >= 31) {
                rows.push_back(hbox({std::move(refresh), std::move(connect_by_ip), filler()}));
            } else {
                rows.push_back(hbox({std::move(refresh), filler()}));
                rows.push_back(hbox({std::move(connect_by_ip), filler()}));
            }
            append_online_apps(kLocalSendProviderId, localsend_runtime_.listening);
        }
        for (const auto& [key, chat] : conversations_) {
            if (key.first != provider) continue;
            if ((provider == kTextLTProviderId || provider == kLocalSendProviderId) &&
                chat.online && chat.protocol) continue;
            peer_rows_.push_back(
                {key, Box{}, static_cast<int>(rows.size()) + wrapped_content_rows});
            std::string detail = chat.offer ? "Offer" : chat.online
                ? (chat.configured ? "Online" : "Discovered") : chat.configured ? "Configured" : "Offline";
            const int row_width = std::max(1, width - 1);
            const int status_width = std::min(static_cast<int>(detail.size()) + 1, row_width / 2);
            const int name_width = row_width - status_width;
            Element row = hbox({
                text(VisibleLabel(" " + chat.name, 0, name_width)) | size(WIDTH, EQUAL, name_width),
                text(VisibleLabel(" " + detail, 0, status_width)) | size(WIDTH, EQUAL, status_width),
            });
            if (setup_peer_ == key || (!setup_peer_ && selected_ == key)) {
                row = row | inverted;
                if (!controls_focused) row = row | focus;
            }
            rows.push_back(row | reflect(peer_rows_.back().box));
        }
    }
    if (peer_rows_.empty()) rows.push_back(text("No connections") | dim);
    navigator_content_rows_ = static_cast<int>(rows.size()) + wrapped_content_rows;
    navigator_scroll_max_ = std::max(0, navigator_content_rows_ - navigator_visible_rows_);
    navigation_state_.Scroll(ConnectColumn::LocalConnections, 0, navigator_scroll_max_);
    Elements local_status_lines;
    AppendMessageLines(local_status_lines, status_, std::max(1, width - 2));
    if (local_status_lines.empty()) local_status_lines.push_back(text(""));
    if (local_status_lines.size() > 2) local_status_lines.resize(2);
    auto content = vbox({
        text(panel_ == Panel::TextLT ? " TextLT devices" : " Nearby devices") | bold | color(theme_.header),
        text(""),
        vbox(std::move(rows)) | focusPosition(0, navigation_state_.ScrollOffset(
            ConnectColumn::LocalConnections)) | vscroll_indicator | yframe | flex,
        text(""),
        vbox(std::move(local_status_lines)),
    });
    return FixedWidthPane(std::move(content), width) | reflect(navigator_box_);
}

Element ConnectWorkspace::RenderMessengerNavigator(int width) {
    for (auto& control : irc_leave_controls_) control.box = {};
    Elements rows;
    messenger_peer_rows_.clear();
    const auto settings = telegram_provider_->Settings();
    const auto chats = telegram_provider_->AuthorizedChats();
    const bool controls_focused = toggle_telegram_->Focused() || telegram_settings_->Focused() ||
        toggle_irc_->Focused() || irc_settings_->Focused();
    const auto profiles = irc_provider_->Profiles();
    std::size_t irc_rows = profiles.size();
    for (const auto& [key, chat] : conversations_) {
        if (key.first == kIrcProviderId) ++irc_rows;
    }
    // Row elements refer to the stored hit boxes until the next render.
    messenger_peer_rows_.reserve(chats.size() + irc_rows);
    if (panel_ == Panel::Telegram && chats.empty()) {
        const bool has_discovered = !settings.known_chats.empty();
        rows.push_back(text(has_discovered
            ? "No Telegram chats are authorized"
            : "Message the bot to discover chats") | dim);
    } else if (panel_ == Panel::Telegram) {
        for (const auto& chat_info : chats) {
            const PeerKey key{telegram::kTelegramProviderId, chat_info.id};
            auto& chat = conversations_[key];
            chat.name = chat_info.title.empty() ? chat_info.id : chat_info.title;
            messenger_peer_rows_.push_back({key, Box{}, static_cast<int>(rows.size())});
            const int content_width = std::max(1, width - 3);
            const auto label = chat.offer || !chat.telegram_offers.empty()
                ? "[File] " + chat.name : chat.name;
            Element row = text(" " + VisibleLabel(label, 0, content_width)) |
                size(WIDTH, EQUAL, content_width);
            if (setup_peer_ == key || (!setup_peer_ && selected_ == key)) {
                row = row | inverted;
                if (!controls_focused) row = row | focus;
            }
            rows.push_back(row | reflect(messenger_peer_rows_.back().box));
        }
    }
    const bool irc = panel_ == Panel::Irc;
    const bool separate_irc_toggle = width < 29 && !profiles.empty();
    irc_toggle_row_ = static_cast<int>(rows.size());
    if (irc && separate_irc_toggle) rows.push_back(hbox({toggle_irc_->Render(), filler()}));
    irc_controls_row_ = static_cast<int>(rows.size());
    if (irc) rows.push_back(hbox({
        profiles.empty() || separate_irc_toggle ? emptyElement() : toggle_irc_->Render(),
        filler(), irc_settings_->Render(),
    }));
    if (irc && profiles.empty()) rows.push_back(text("No IRC servers saved") | dim);
    const auto append_irc = [&](const PeerKey& key, const std::string& label, bool channel = false) {
        messenger_peer_rows_.push_back({key, Box{}, static_cast<int>(rows.size())});
        auto row = text(VisibleLabel(label, 0, std::max(1, width - 3)));
        Element content = row | xflex;
        Component leave_button;
        if (channel) {
            auto& control = LeaveControl(key);
            leave_button = control.button;
            content = hbox({std::move(content), control.button->Render() | reflect(control.box)});
        }
        if (setup_peer_ == key || (!setup_peer_ && selected_ == key)) {
            content |= inverted;
            if (!controls_focused && (!channel || !leave_button->Focused())) content |= focus;
        }
        rows.push_back(content | reflect(messenger_peer_rows_.back().box));
    };
    for (const auto& profile : profiles) {
        if (!irc) break;
        const PeerKey key{kIrcProviderId, profile.id + "/"};
        auto& server = Get({key.first, key.second});
        server.name = profile.name;
        const auto state = irc_provider_->Status(profile.id);
        server.online = state.online;
        append_irc(key, std::string(state.online ? " * " : state.running ? " ~ " : "   ") + profile.name);
        for (const auto& [peer, chat] : conversations_) {
            if (peer.first != kIrcProviderId || peer == key || IrcServerFromPeer(peer.second) != profile.id) continue;
            const auto slash = chat.name.find(" / ");
            const bool channel = IsIrcChannel(peer.second.substr(profile.id.size() + 1));
            append_irc(peer, std::string(chat.online ? "     " : "   - ") +
                (slash == std::string::npos ? chat.name : chat.name.substr(slash + 3)), channel && chat.online);
        }
    }
    messenger_content_rows_ = static_cast<int>(rows.size());
    messenger_scroll_max_ = std::max(0, messenger_content_rows_ - messenger_visible_rows_);
    navigation_state_.Scroll(ConnectColumn::Messengers, 0, messenger_scroll_max_);
    auto server_responses = ServerResponses();
    if (server_responses.empty()) server_responses = "No server responses";
    Elements response_lines;
    AppendMessageLines(response_lines, server_responses, std::max(1, width - 2));
    if (response_lines.empty()) response_lines.push_back(text(""));
    if (response_lines.size() > 2) response_lines.resize(2);
    Elements content_rows{
        text(irc ? " IRC" : " Telegram") | bold | color(theme_.header),
        text(""),
    };
    if (!irc) {
        content_rows.push_back(hbox({
            toggle_telegram_->Render(),
            filler(),
            telegram_settings_->Render(),
        }));
    }
    content_rows.push_back(vbox(std::move(rows)) | focusPosition(0, navigation_state_.ScrollOffset(
        ConnectColumn::Messengers)) | vscroll_indicator | yframe | flex);
    if (irc) {
        content_rows.push_back(hbox({text("Server responses") | dim, filler(), copy_server_responses_->Render()}));
        content_rows.push_back(vbox(std::move(response_lines)));
    } else {
        content_rows.push_back(text(VisibleLabel(status_, 0, width)) | dim);
    }
    return FixedWidthPane(vbox(std::move(content_rows)), width) | reflect(messenger_box_);
}

Element ConnectWorkspace::RenderHistory(Conversation& chat, int width, bool interactive) {
    Elements history;
    int line_count = 0;
    if (interactive) {
        preview_rows_boxes_.reserve(chat.messages.size());
        message_rows_.reserve(chat.messages.size());
    }
    for (std::size_t index = 0; index < chat.messages.size(); ++index) {
        const auto& message = chat.messages[index];
        const auto title = message.outgoing ? "You" : chat.name;
        Elements lines{
            text(VisibleLabel(title + (message.status.empty() ? "" : "  " + message.status), 0, width)) | bold,
        };
        AppendMessageLines(lines, message.text, width);
        if (message.item && interactive) {
            preview_rows_boxes_.emplace_back(index, Box{1, 0, 1, 0});
            lines.push_back(text(" Preview / Import…  " + message.import_status) | underlined |
                            reflect(preview_rows_boxes_.back().second));
        }
        line_count += static_cast<int>(lines.size()) + 1;
        auto entry = vbox(std::move(lines));
        if (interactive && !message.file && !message.item && !message.sent_snapshot) {
            message_rows_.emplace_back(index, Box{1, 0, 1, 0});
            entry |= reflect(message_rows_.back().second);
        }
        history.push_back(std::move(entry));
        history.push_back(text(""));
    }
    if (!history.empty()) history.pop_back();
    else history.push_back(text("No messages yet") | dim);
    auto& rows = interactive ? history_rows_ : passive_history_rows_;
    rows = std::max(1, line_count - 1);
    const int anchor = std::max(0, rows - 1 - chat.scroll);
    return vbox(std::move(history)) | focusPosition(0, anchor) | vscroll_indicator | yframe | flex;
}

Element ConnectWorkspace::RenderPassiveChat(int width) {
    const auto& key = *split_peer_;
    auto& chat = conversations_.at(key);
    Elements rows{
        text("  " + ConversationLabel(key, std::max(1, width - 2))) | bold,
        text(""),
        RenderHistory(chat, width, false),
    };
    if (chat.offer) rows.push_back(text("Incoming offer") | color(theme_.header));
    rows.push_back(separator() | color(theme_.gutter));
    rows.push_back(text(chat.draft.empty() ? "Type a message" :
        VisibleLabel(chat.draft, 0, width)) | dim);
    return FixedWidthPane(vbox(std::move(rows)) | flex, width) | reflect(passive_chat_box_);
}

Element ConnectWorkspace::RenderChat(int width) {
    auto* chat = Selected();
    if (pending_share_ || preview_) {
        CloseMessageMenu();
        return RenderStructuredPicker(width);
    }
    if (!chat) {
        return FixedWidthPane(vbox({
            filler(),
            text("Open a conversation") | bold | hcenter,
            text("Choose New… to connect.") | dim | hcenter,
            filler(),
        }), width);
    }

    const bool show_connection = NeedsConnectionAction() && width >= 34;
    auto title = text((split_peer_ ? "● " : "  ") +
        ConversationLabel(*selected_, std::max(1, width - (show_connection ? 17 : 2)))) |
        bold | color(theme_.header);
    Elements body{
        hbox({std::move(title), filler(), show_connection ? connection_button_->Render() : emptyElement()}),
        text(""),
        RenderHistory(*chat, width, true) | reflect(history_box_),
    };
    if (IsIrcServerSelected()) {
        body.push_back(hbox({toggle_irc_->Render(), filler(), irc_settings_->Render()}));
        const auto diagnostic = irc_provider_->Status(SelectedIrcServer()).diagnostic;
        if (!diagnostic.empty()) {
            body.push_back(hbox({text(VisibleLabel(diagnostic, 0, std::max(1, width - 9))) |
                dim, filler(), copy_server_responses_->Render()}));
        }
        body.push_back(hbox({irc_target_input_->Render() | flex}));
        body.push_back(width >= 42
            ? hbox({irc_join_->Render(), filler(), irc_private_->Render()})
            : vbox({irc_join_->Render(), irc_private_->Render()}));
        return FixedWidthPane(vbox(std::move(body)) | flex, width);
    }
    if (IsIrcChannel(SelectedIrcTarget()) && chat->online) {
        auto& control = LeaveControl(*selected_);
        body.push_back(hbox({filler(), control.button->Render() | reflect(control.box)}));
    }
    if (chat->offer) {
        auto label = paragraph(chat->offer->metadata.schema_version
            ? "Incoming item: " + chat->offer->metadata.display_name.value_or(chat->offer->metadata.type_id)
            : chat->offer->metadata.type_id == kFileTypeId ? "Incoming file offer" : "Incoming text offer");
        auto actions = hbox({accept_->Render(), text(" "), decline_->Render()});
        body.push_back(width >= 50 ? hbox({std::move(label) | flex, std::move(actions)})
                                   : vbox({std::move(label), std::move(actions)}));
        if (CanRemember(chat->offer->identity.peer)) {
            body.push_back(paragraph("Accepting once remembers this app and accepts its future requests automatically.") | dim);
        }
    }
    body.push_back(separator() | color(theme_.gutter));
    body.push_back(hbox({composer_->Render() | flex, text(" "), send_->Render()}));
    if (chat->waiting_for_pin) {
        body.push_back(hbox({text("LocalSend PIN "), pin_input_->Render() | flex, retry_pin_->Render()}));
    }
    const bool can_send_file = CanSendFile();
    if (can_send_file || chat->active_transfer) {
        if (can_send_file) body.push_back(text(""));
        body.push_back(hbox({can_send_file ? send_file_->Render() : emptyElement(),
            OffersTextFile() ? draft_file_->Render() : emptyElement(), filler(),
            chat->active_transfer ? cancel_transfer_->Render() : emptyElement()}));
    }
    return FixedWidthPane(vbox(std::move(body)) | flex, width);
}

Element ConnectWorkspace::OnRender() {
    const auto terminal = Terminal::Size();
    const int width = std::max(1, terminal.dimx - 2);
    const Box empty{1, 0, 1, 0};
    inbox_box_ = tabs_box_ = toolbar_box_ = setup_box_ = passive_chat_box_ = empty;
    navigator_box_ = messenger_box_ = conversation_box_ = history_box_ = empty;
    tab_rows_.clear();
    inbox_rows_.clear();
    message_rows_.clear();
    preview_rows_boxes_.clear();
    for (auto& control : irc_leave_controls_) control.box = empty;

    if (pending_share_ || preview_) {
        return hbox({EmptyColumns(1), RenderChat(width) | flex, EmptyColumns(1)}) | flex |
            reflect(workspace_box_);
    }

    const auto layout = ComputeConnectWorkspaceLayout(terminal.dimx, split_peer_ && !IsIrcServerSelected());
    Elements toolbar;
    if (panel_ != Panel::Inbox) {
        toolbar.push_back(back_button_->Render());
    } else {
        toolbar.push_back(inbox_button_->Render());
    }
    toolbar.push_back(new_button_->Render());
    toolbar.push_back(filler());
    if (panel_ == Panel::Inbox && selected_ && !IsIrcServerSelected() &&
        terminal.dimx >= kConnectSplitMinWidth && open_conversations_.size() > 1) {
        toolbar.push_back((split_peer_ ? close_split_button_ : split_button_)->Render());
    }

    Elements rows{
        hbox(std::move(toolbar)) | reflect(toolbar_box_),
    };
    if (!open_conversations_.empty() && panel_ == Panel::Inbox) {
        rows.push_back(RenderConversationTabs(width));
    }
    rows.push_back(text(""));

    if (panel_ != Panel::Inbox) {
        const int setup_width = std::min(width, 64);
        navigator_visible_rows_ = std::max(1, terminal.dimy - 12);
        messenger_visible_rows_ = std::max(1, terminal.dimy - 12);
        rows.push_back(hbox({RenderSetup(setup_width), filler()}) | flex | reflect(setup_box_));
    } else if (InboxOnly()) {
        rows.push_back(RenderInbox(width) | flex);
    } else {
        Elements columns;
        if (layout.inbox_width) {
            columns.push_back(RenderInbox(layout.inbox_width));
            columns.push_back(EmptyColumns(2));
        }
        auto chat = RenderChat(layout.conversation_width) | reflect(conversation_box_);
        if (layout.split_width) {
            auto passive = RenderPassiveChat(layout.split_width);
            if (active_on_right_) std::swap(chat, passive);
            columns.push_back(std::move(chat));
            columns.push_back(EmptyColumns(2));
            columns.push_back(std::move(passive));
        } else {
            columns.push_back(std::move(chat));
        }
        if (!status_.empty() && status_ != "Network stopped") {
            rows.push_back(hbox(std::move(columns)) | flex);
            rows.push_back(text(VisibleLabel(status_, 0, width)) | dim);
        } else {
            rows.push_back(hbox(std::move(columns)) | flex);
        }
    }
    return hbox({EmptyColumns(1), vbox(std::move(rows)) | flex, EmptyColumns(1)}) | flex |
        reflect(workspace_box_);
}

} // namespace textlt::connect_ui
