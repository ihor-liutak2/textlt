#include "modals/modal_textlt_config.hpp"

#include <algorithm>
#include <map>

#include "ftxui/screen/string.hpp"

#include "connect_workspace.hpp"
#include "editor/clipboard_controller.hpp"
#include "ftxui/screen/terminal.hpp"
#include "modals/modal_window.hpp"
#include "textlt/connect/textlt_provider.hpp"
#include "ui_button.hpp"
#include "ui_selectable_input.hpp"

namespace textlt {

using namespace ftxui;

class TextLTConfigContent : public IModalContent, public std::enable_shared_from_this<TextLTConfigContent> {
    using Stage = connect::PairingStatus::Stage;
    enum Tab { Connections, Network, Identity, Files, Diagnostics, Review, Tools };

public:
    TextLTConfigContent(const Theme& theme, connect_ui::ConnectWorkspace& workspace,
                       std::function<bool(const std::string&)> copy, TextLTConfigModal::ReadClipboard read,
                       std::function<void()> close)
        : theme_(theme), workspace_(workspace), copy_(std::move(copy)), read_(std::move(read)), close_(std::move(close)) {
        connections_tab_ = TabButton("Devices", Connections);
        diagnostics_tab_ = TabButton("Diagnostics", Diagnostics);
        network_tab_ = TabButton("Network", Network);
        identity_tab_ = TabButton("Advanced", Identity);
        back_files_ = Action("Back", [this] { SelectTab(Identity); }, ButtonRole::Navigation);
        files_tab_ = Action("Certificate files", [this] { SelectTab(Files); });
        automatic_ = Action("Use automatic settings", [this] {
            auto& config = workspace_.Configuration();
            config.listen_ip.clear();
            config.discovery_ip.clear();
            config.listen_port = connect_ui::kDefaultNativePort;
            SaveNetworkSettings();
        });
        recheck_ = Action("Check again", [this] { RunCheck(); }, ButtonRole::Primary,
                          [this] { return !check_; });
        tools_ = Action("Commands", [this] { SelectTab(Tools); }, ButtonRole::Utility,
                        [this] { return !report_.commands.empty(); });
        copy_report_ = Action("Copy report", [this] {
            status_ = copy_(report_.Summary()) ? "Report copied. Review device names and addresses before sharing."
                                              : ClipboardController::kWriteFailed;
        }, ButtonRole::Utility, [this] { return !check_; });
        back_ = Action("Back", [this] { SelectTab(Diagnostics); }, ButtonRole::Navigation);
        copy_command_ = Action("Copy command", [this] {
            const auto* item = SelectedCommand();
            if (item) status_ = copy_(item->command) ? "Copied. Review the command before running it."
                                                     : ClipboardController::kWriteFailed;
        }, ButtonRole::Primary);
        MenuOption menu_options = MenuOption::Vertical();
        menu_options.entries_option.transform = [this](const EntryState& entry) {
            auto line = text((entry.active ? "› " : "  ") + entry.label);
            return entry.active ? line | bgcolor(theme_.modal_selected_item_bg) |
                color(theme_.modal_selected_item_fg) : line;
        };
        commands_ = Menu(&command_labels_, &command_index_, menu_options);
        nearby_ = Menu(&nearby_labels_, &nearby_index_, menu_options);
        pair_ = Action("Pair nearby", [this] {
            if (device_name_ != identity_.name && !SaveDeviceName()) return;
            pairing_ = workspace_.StartPairing();
            if (!pairing_) {
                status_ = "No local network found. Open Diagnostics to check your connection.";
                return;
            }
            status_.clear();
            snapshot_ = {};
            nearby_labels_.clear();
            nearby_index_ = 0;
            confirming_identity_ = 3;
            cancel_pair_->TakeFocus();
        }, ButtonRole::Primary);
        cancel_pair_ = Action("Cancel", [this] { CancelPairing(); }, ButtonRole::Cancel);
        choose_ = Action("Connect", [this] { SelectNearby(); }, ButtonRole::Primary, [this] { return !nearby_labels_.empty(); });
        confirm_pair_ = Action("Codes match", [this] {
            if (pairing_ && snapshot_.stage == Stage::Compare) pairing_->Confirm(snapshot_.digits);
        }, ButtonRole::Primary);
        connections_ = Menu(&labels_, &selected_, std::move(menu_options));
        paste_ = Action("Paste device details", [this] { PasteDetails(); });
        cancel_import_ = Action("Cancel", [this] { SelectTab(Connections); }, ButtonRole::Cancel);
        import_json_ = InputField(json_, "Paste the details from the other TextLT device", true,
                                  [this] { Preview(); });
        import_ = Action("Save device", [this] {
            if (!preview_) return;
            std::size_t index = 0;
            const auto result = workspace_.ImportNativeConnection(json_, index);
            if (result.accepted) {
                selected_ = static_cast<int>(index);
                RefreshConnections();
                SelectTab(Connections);
                connect_->TakeFocus();
            }
            status_ = result.accepted ? "Device saved. Exchange details on both devices, then choose Connect." : result.reason;
        }, ButtonRole::Primary, [this] { return preview_.has_value(); });
        connect_ = Action("Connect", [this] {
            const auto result = workspace_.ActivateNativeConnection(static_cast<std::size_t>(selected_));
            status_ = result.reason;
            if (result.accepted) close_();
        }, ButtonRole::Primary, [this] { return SelectedConnection() != nullptr; });
        name_ = InputField(device_name_, "Device name");
        save_name_ = Action("Save name", [this] { SaveDeviceName(); }, ButtonRole::Utility,
                            [this] { return device_name_ != identity_.name; });
        peer_id_input_ = InputField(peer_id_, "Peer ID");
        save_peer_id_ = Action("Save ID", [this] {
            const auto result = workspace_.SaveNativePeerId(peer_id_);
            status_ = result.reason;
            if (result.accepted) identity_ = workspace_.NativeIdentity();
        }, ButtonRole::Utility, [this] { return peer_id_ != workspace_.Configuration().local_id; });
        copy_fingerprint_ = Action("Copy fingerprint", [this] {
            if (RefreshFingerprint()) {
                status_ = copy_(identity_.fingerprint) ? "Fingerprint copied." : ClipboardController::kWriteFailed;
            }
        });
        address_ = InputField(shared_address_, "IPv4 or IPv6 address");
        port_ = InputField(shared_port_, "TCP port");
        auto& config = workspace_.Configuration();
        listen_ip_ = InputField(config.listen_ip, "Listen IPv4 or IPv6 address", false,
                                [this] { SaveNetworkSettings(); });
        listen_port_ = InputField(config.listen_port, "Listen port (default 53327, 0 = off)", false,
                                  [this] { SaveNetworkSettings(); });
        discovery_enabled_ = NetworkCheckbox("Enable LAN discovery", config.discovery);
        discovery_ip_ = InputField(config.discovery_ip,
            "Discovery interface IPv4 or IPv6 address (blank uses listen address)", false,
            [this] { SaveNetworkSettings(); });
        certificate_input_ = InputField(certificate_, "Certificate PEM path");
        private_key_input_ = InputField(private_key_, "Private key PEM path");
        save_paths_ = Action("Save paths", [this] {
            const auto result = workspace_.SaveNativeIdentityPaths(certificate_, private_key_);
            status_ = result.reason;
            if (result.accepted) identity_ = workspace_.NativeIdentity();
        }, ButtonRole::Primary, [this] {
            const auto& config = workspace_.Configuration();
            return certificate_ != config.certificate || private_key_ != config.private_key;
        });
        copy_details_ = Action("Copy my details", [this] { CopyDetails(); });
        copy_json_ = Action("Copy my details", [this] { CopyDetails(); });
        regenerate_ = Action("Regenerate identity", [this] {
            confirming_identity_ = 1;
            cancel_regenerate_->TakeFocus();
        });
        info_button_ = Action("Info", [this] {
            confirming_identity_ = 2;
            info_scroll_ = 0;
            close_info_->TakeFocus();
        });
        close_info_ = Action("Close", [this] {
            confirming_identity_ = 0;
            info_button_->TakeFocus();
        }, ButtonRole::Cancel);
        confirm_regenerate_ = Action("Regenerate now", [this] {
            const auto result = workspace_.RegenerateNativeIdentity(device_name_);
            status_ = result.reason;
            if (result.accepted) {
                identity_ = workspace_.NativeIdentity();
                device_name_ = identity_.name;
                peer_id_ = identity_.peer_id;
                LoadPaths();
            }
            confirming_identity_ = 0;
            copy_json_->TakeFocus();
        }, ButtonRole::Primary);
        cancel_regenerate_ = Action("Cancel", [this] { CancelRegeneration(); }, ButtonRole::Cancel);
        close_button_ = Action("Close", close_, ButtonRole::Cancel);

        auto tabs = Container::Tab({
            Container::Vertical({
                Container::Horizontal({name_, save_name_}), pair_,
                Maybe(connections_, [this] { return !labels_.empty(); }),
                Maybe(connect_, [this] { return !labels_.empty(); }),
                Container::Horizontal({copy_details_, paste_}),
            }),
            Container::Vertical({listen_ip_, listen_port_, discovery_enabled_, discovery_ip_, automatic_}),
            Container::Vertical({Container::Horizontal({peer_id_input_, save_peer_id_}), address_, port_, files_tab_}),
            Container::Vertical({certificate_input_, private_key_input_}),
            Container::Horizontal({recheck_, tools_, copy_report_}),
            Container::Vertical({
                Maybe(import_json_, [this] { return !preview_; }),
                Container::Horizontal({cancel_import_, Maybe(import_, [this] { return preview_.has_value(); })}),
            }),
            Container::Vertical({commands_, Container::Horizontal({back_, copy_command_})}),
        }, &tab_);
        auto footer = Container::Tab({
            Renderer([] { return emptyElement(); }),
            Renderer([] { return emptyElement(); }),
            Container::Horizontal({copy_fingerprint_, copy_json_, regenerate_}),
            Container::Horizontal({back_files_, save_paths_}),
            Renderer([] { return emptyElement(); }),
            Renderer([] { return emptyElement(); }),
            Renderer([] { return emptyElement(); }),
        }, &tab_);
        auto footer_actions = Container::Horizontal({footer, info_button_});
        auto content = Container::Vertical({
            Container::Horizontal({connections_tab_, diagnostics_tab_, network_tab_, identity_tab_}), tabs,
            Container::Horizontal({footer_actions, close_button_}),
        });
        root_ = CatchEvent(Container::Tab({content, Container::Horizontal({cancel_regenerate_, confirm_regenerate_}),
                                           close_info_, Container::Vertical({nearby_, choose_, confirm_pair_, cancel_pair_})},
                                         &confirming_identity_), [this](Event event) {
            if (event == Event::Escape) {
                if (pairing_) CancelPairing();
                else if (confirming_identity_ == 1) CancelRegeneration();
                else if (confirming_identity_ == 2) {
                    confirming_identity_ = 0;
                    info_button_->TakeFocus();
                }
                else if (tab_ == Review) SelectTab(Connections);
                else if (tab_ == Tools) SelectTab(Diagnostics);
                else if (tab_ == Files) SelectTab(Identity);
                else close_();
                return true;
            }
            if (pairing_ && event != Event::Tab && event != Event::TabReverse) {
                if (event.is_mouse()) {
                    if (cancel_pair_->OnEvent(event)) return true;
                    if (snapshot_.stage == Stage::Searching)
                        return choose_->OnEvent(event) || nearby_->OnEvent(event);
                    return snapshot_.stage == Stage::Compare && confirm_pair_->OnEvent(event);
                }
                if (snapshot_.stage == Stage::Searching && nearby_->Focused())
                    return event == Event::Return ? SelectNearby() : nearby_->OnEvent(event);
                if (snapshot_.stage == Stage::Searching && choose_->Focused()) return choose_->OnEvent(event);
                if (snapshot_.stage == Stage::Compare && confirm_pair_->Focused()) return confirm_pair_->OnEvent(event);
                return cancel_pair_->OnEvent(event);
            }
            if (event != Event::Tab && event != Event::TabReverse) return false;
            Components controls;
            if (pairing_) {
                controls = {cancel_pair_};
                if (snapshot_.stage == Stage::Searching && !nearby_labels_.empty())
                    controls.insert(controls.end(), {nearby_, choose_});
                if (snapshot_.stage == Stage::Compare) controls.push_back(confirm_pair_);
            } else if (confirming_identity_ == 2) {
                controls = {close_info_};
            } else if (confirming_identity_ == 1) {
                controls = {cancel_regenerate_, confirm_regenerate_};
            } else {
                controls = {connections_tab_, diagnostics_tab_, network_tab_, identity_tab_};
                if (tab_ == Connections) {
                    controls.insert(controls.end(), {name_, save_name_});
                    if (!labels_.empty()) controls.insert(controls.end(), {connections_, connect_});
                    controls.insert(controls.end(), {pair_, copy_details_, paste_});
                } else if (tab_ == Review) {
                    if (!preview_) controls.push_back(import_json_);
                    controls.push_back(cancel_import_);
                    if (preview_) controls.push_back(import_);
                } else if (tab_ == Diagnostics) {
                    controls.insert(controls.end(), {recheck_, tools_, copy_report_});
                } else if (tab_ == Tools) {
                    controls.insert(controls.end(), {commands_, back_, copy_command_});
                } else if (tab_ == Identity) {
                    controls.insert(controls.end(), {peer_id_input_, save_peer_id_, address_, port_, files_tab_,
                        copy_fingerprint_, copy_json_, regenerate_});
                } else if (tab_ == Network) {
                    controls.insert(controls.end(), {listen_ip_, listen_port_, discovery_enabled_, discovery_ip_, automatic_});
                } else {
                    controls.insert(controls.end(), {certificate_input_, private_key_input_, back_files_, save_paths_});
                }
                controls.push_back(info_button_);
                controls.push_back(close_button_);
            }
            const auto current = std::find_if(controls.begin(), controls.end(),
                [](const auto& control) { return control->Focused(); });
            const int count = static_cast<int>(controls.size());
            const int index = current == controls.end() ? 0 : static_cast<int>(current - controls.begin());
            controls[(index + (event == Event::Tab ? 1 : -1) + count) % count]->TakeFocus();
            return true;
        });
    }

    void Reset() {
        ++paste_request_;
        check_.reset();
        CancelPairing();
        json_.clear();
        preview_.reset();
    }

    bool SelectNearby() {
        if (pairing_ && nearby_index_ >= 0 && nearby_index_ < static_cast<int>(snapshot_.nearby.size()))
            pairing_->Select(snapshot_.nearby[nearby_index_].id);
        return true;
    }

    void CancelPairing() {
        if (!pairing_) return;
        pairing_.reset();
        confirming_identity_ = 0;
        pair_->TakeFocus();
    }

    void Tick() {
        if (check_) {
            if (auto result = check_->Take()) {
                report_ = std::move(*result);
                check_.reset();
                command_labels_.clear();
                command_index_ = 0;
                for (const auto& command : report_.commands) command_labels_.push_back(command.label);
            }
        }
        if (!pairing_) return;
        const auto previous = snapshot_.stage;
        const auto chosen = nearby_index_ >= 0 && nearby_index_ < static_cast<int>(snapshot_.nearby.size())
            ? snapshot_.nearby[nearby_index_].id : std::string{};
        snapshot_ = pairing_->Status();
        nearby_labels_.clear();
        for (const auto& peer : snapshot_.nearby) {
            if (peer.id == chosen) nearby_index_ = static_cast<int>(nearby_labels_.size());
            nearby_labels_.push_back(peer.name + " (" + peer.id.substr(0, 13) + ")");
        }
        nearby_index_ = std::clamp(nearby_index_, 0, std::max(0, static_cast<int>(nearby_labels_.size()) - 1));
        if (previous != snapshot_.stage) cancel_pair_->TakeFocus();
        if (chosen.empty() && !nearby_labels_.empty()) nearby_->TakeFocus();
        if (snapshot_.stage == Stage::Failed) {
            status_ = snapshot_.error;
            CancelPairing();
        } else if (snapshot_.stage == Stage::Complete) {
            auto result = workspace_.FinishPairing(*pairing_);
            CancelPairing();
            RefreshConnections();
            status_ = result.reason;
            if (result.accepted) close_();
        }
    }

    void Open() {
        confirming_identity_ = 0;
        workspace_.RefreshLocalIPv4();
        identity_ = workspace_.NativeIdentity();
        device_name_ = identity_.name;
        peer_id_ = workspace_.Configuration().local_id;
        shared_address_ = identity_.address;
        shared_port_ = identity_.port ? std::to_string(identity_.port) : "";
        LoadPaths();
        RefreshConnections();
        SelectTab(Connections);
    }

    std::string GetTitle() override { return "TextLT Config"; }
    Component GetMainComponent() override { return root_; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    ModalSizePreference GetModalSizePreference() const override {
        const auto terminal = Terminal::Size();
        return {std::clamp(terminal.dimx - 4, 30, 96), std::clamp(terminal.dimy - 2, 14, 30)};
    }
    bool HasCustomFooter() const override { return true; }
    int GetCustomFooterHeight() const override {
        return confirming_identity_ == 0 ? 2 + static_cast<int>(FooterRows().size()) : 3;
    }

    Element Render() override {
        if (pairing_) {
            Elements rows{text("Pair nearby") | bold, separator()};
            if (snapshot_.stage == Stage::Searching) {
                rows.push_back(paragraph("Visible as " + workspace_.Configuration().display_name +
                    " for two minutes. Open Pair nearby on both devices. Select one device on one screen."));
                rows.push_back(nearby_labels_.empty() ? paragraph("Searching… If the device stays hidden, cancel and exchange details or open Diagnostics.") | dim :
                    nearby_->Render() | vscroll_indicator | yframe | flex);
            } else if (snapshot_.stage == Stage::Connecting) {
                rows.push_back(text("Establishing secure session…"));
            } else {
                rows.push_back(text(snapshot_.peer.name + "  " + snapshot_.peer.address));
                rows.push_back(text(snapshot_.digits.substr(0, 3) + " " + snapshot_.digits.substr(3)) |
                    bold | color(theme_.modal_accent) | center);
                rows.push_back(paragraph(snapshot_.stage == Stage::Waiting ? "Waiting for the other device…" :
                    "Compare both screens. Cancel if different. Confirm on both devices to save and enable LAN discovery."));
                for (const auto& saved : workspace_.NativeConnections()) {
                    if (saved.peer_id == snapshot_.peer.id && saved.fingerprint != snapshot_.peer.fingerprint)
                        rows.push_back(paragraph("Certificate changed. Confirming replaces the saved identity.") | bold);
                }
            }
            return vbox(std::move(rows)) | color(theme_.modal_foreground);
        }
        if (confirming_identity_ == 2) return RenderInfo();
        if (confirming_identity_ == 1) {
            return vbox({
                text("Regenerate TextLT identity?") | bold | color(theme_.modal_accent),
                separator() | color(theme_.modal_border),
                paragraph("This creates a new peer ID, certificate, and fingerprint. It stops any active TextLT connection. "
                          "Pair again or share your new details before reconnecting."),
                filler(),
            }) | color(theme_.modal_foreground);
        }
        const auto terminal = Terminal::Size();
        auto tabs = terminal.dimx < 65
            ? vbox({hbox({connections_tab_->Render(), diagnostics_tab_->Render()}),
                    hbox({network_tab_->Render(), identity_tab_->Render()})})
            : hbox({connections_tab_->Render(), diagnostics_tab_->Render(), network_tab_->Render(), identity_tab_->Render()});
        Element page;
        switch (tab_) {
        case Connections: page = RenderConnections(); break;
        case Network: page = RenderNetwork(); break;
        case Identity: page = RenderIdentity(); break;
        case Files: page = RenderFiles(); break;
        case Diagnostics: page = RenderDiagnostics(); break;
        case Review: page = RenderReview(); break;
        case Tools: page = RenderCommands(); break;
        }
        return vbox({tabs | xframe, separator() | color(theme_.modal_border), page | flex})
            | color(theme_.modal_foreground);
    }

    Element RenderCustomFooter() override {
        Elements rows{
            text(status_) | color(theme_.modal_text_color) | xframe,
            separator() | color(theme_.modal_border),
        };
        if (pairing_) {
            rows.push_back(hbox({cancel_pair_->Render(), filler(),
                snapshot_.stage == Stage::Searching ? choose_->Render() :
                snapshot_.stage == Stage::Compare ? confirm_pair_->Render() : emptyElement()}));
        } else if (confirming_identity_ == 2) {
            rows.push_back(hbox({filler(), close_info_->Render()}));
        } else if (confirming_identity_ == 1) {
            rows.push_back(hbox({cancel_regenerate_->Render(), filler(), confirm_regenerate_->Render()}));
        } else {
            for (const auto& group : FooterRows()) {
                Elements buttons;
                for (const auto& button : group) {
                    if (button == info_button_) buttons.push_back(filler());
                    buttons.push_back(button->Render());
                }
                rows.push_back(hbox(std::move(buttons)));
            }
        }
        return vbox(std::move(rows));
    }

private:
    std::vector<Components> FooterRows() const {
        Components actions;
        switch (tab_) {
        case Connections:
            if (SelectedConnection()) actions.push_back(connect_);
            actions.insert(actions.end(), {pair_, copy_details_, paste_});
            break;
        case Identity: actions = {files_tab_, copy_fingerprint_, copy_json_, regenerate_}; break;
        case Network: actions = {automatic_}; break;
        case Files: actions = {back_files_, save_paths_}; break;
        case Diagnostics: actions = {recheck_, tools_, copy_report_}; break;
        case Tools: actions = {back_, copy_command_}; break;
        case Review:
            actions.push_back(cancel_import_);
            if (preview_) actions.push_back(import_);
            break;
        }

        const int width = std::clamp(Terminal::Size().dimx - 4, 30, 96) - 2;
        std::vector<Components> rows(1);
        int used = 0;
        auto append = [&](const Component& button, int required) {
            if (used && used + required > width) {
                rows.emplace_back();
                used = 0;
            }
            rows.back().push_back(button);
            used += button_widths_.at(button);
        };
        for (const auto& button : actions) append(button, button_widths_.at(button));
        append(info_button_, button_widths_.at(info_button_) + button_widths_.at(close_button_));
        rows.back().push_back(close_button_);
        return rows;
    }

    Component TabButton(const std::string& label, Tab tab) {
        auto option = ButtonOption::Simple();
        option.label = label;
        option.on_click = [this, tab] { SelectTab(tab); };
        option.transform = [this, label, tab](const EntryState& entry) {
            const int selected = tab_ == Review ? Connections : tab_ == Tools ? Diagnostics :
                                 tab_ == Files ? Identity : tab_;
            return RenderModalTabButton(theme_, label, selected == tab, entry.focused);
        };
        return Button(std::move(option));
    }

    void CopyDetails() {
        if (device_name_ != identity_.name && !SaveDeviceName()) return;
        std::string encoded;
        const auto result = workspace_.ExportNativeIdentity(shared_address_, shared_port_, encoded);
        status_ = !result.accepted ? "Check your address and receiving port in Network or Advanced."
            : copy_(encoded) ? "Copied. Send these details privately to the other device." : ClipboardController::kWriteFailed;
    }

    void Preview() {
        preview_.reset();
        connect_ui::NativeConnectionProfile candidate;
        const auto result = workspace_.PreviewNativeConnection(json_, candidate);
        status_ = result.reason;
        if (result.accepted) {
            preview_ = std::move(candidate);
            cancel_import_->TakeFocus();
        }
    }

    void PasteDetails() {
        SelectTab(Review);
        const auto request = ++paste_request_;
        read_([weak = weak_from_this(), request](std::optional<std::string> data) {
            const auto self = weak.lock();
            if (!self || self->paste_request_ != request || !self->json_.empty()) return;
            if (data && !data->empty()) {
                self->json_ = std::move(*data);
                self->Preview();
                if (!self->preview_) self->json_.clear();
            } else self->status_ = "Clipboard unavailable. Paste into the field above.";
        });
    }

    void RunCheck() {
        status_.clear();
        report_ = {};
        command_labels_.clear();
        check_ = workspace_.CheckTextLT();
    }

    const connect_ui::TextLTCommand* SelectedCommand() const {
        return command_index_ >= 0 && static_cast<std::size_t>(command_index_) < report_.commands.size()
            ? &report_.commands[command_index_] : nullptr;
    }

    Component Action(const std::string& label, std::function<void()> callback,
                     ButtonRole role = ButtonRole::Utility, std::function<bool()> enabled = {}) {
        auto option = ButtonOption::Simple();
        option.label = label;
        option.on_click = [callback = std::move(callback), enabled] {
            if (!enabled || enabled()) callback();
        };
        option.transform = [this, enabled, spec = ButtonSpecFromLabel(label, role)](const EntryState& entry) {
            auto style = spec;
            style.enabled = !enabled || enabled();
            auto button = RenderModalFlatButton(theme_, style, entry.focused || entry.active);
            return entry.focused ? button | focus : button;
        };
        auto button = Button(std::move(option));
        button_widths_[button] = string_width(ButtonCaptionText(ButtonSpecFromLabel(label, role))) + 4;
        return button;
    }

    Component InputField(std::string& value, std::string placeholder, bool multiline = false,
                         std::function<void()> on_change = {}) {
        InputOption option;
        option.multiline = multiline;
        option.on_change = std::move(on_change);
        option.transform = [this](InputState state) { return theme_.InputTransform(std::move(state)); };
        return MakeSelectableInput(value, std::move(placeholder), std::move(option));
    }

    Component NetworkCheckbox(const std::string& label, bool& value) {
        auto option = CheckboxOption::Simple();
        option.on_change = [this] { SaveNetworkSettings(); };
        option.transform = [this](const EntryState& state) {
            auto checkbox = text(std::string(state.state ? "[X] " : "[ ] ") + state.label);
            return state.focused ? checkbox | bgcolor(theme_.modal_selected_item_bg) |
                color(theme_.modal_selected_item_fg) : checkbox | color(theme_.modal_text_color);
        };
        return Checkbox(label, &value, std::move(option));
    }

    void SelectTab(Tab tab) {
        const bool returning = tab_ == Tools;
        ++paste_request_;
        json_.clear();
        preview_.reset();
        if (tab != Diagnostics) check_.reset();
        tab_ = tab;
        status_.clear();
        if (tab == Diagnostics) {
            if (!returning) RunCheck();
            recheck_->TakeFocus();
        } else if (tab == Review) import_json_->TakeFocus();
        else if (tab == Tools) commands_->TakeFocus();
        else if (tab == Files) certificate_input_->TakeFocus();
        else if (tab == Network) listen_ip_->TakeFocus();
        else if (tab == Identity) peer_id_input_->TakeFocus();
        else if (labels_.empty()) pair_->TakeFocus();
        else connections_->TakeFocus();
    }

    bool SaveDeviceName() {
        const auto result = workspace_.SaveNativeDeviceName(device_name_);
        status_ = result.reason;
        if (result.accepted) identity_.name = device_name_;
        return result.accepted;
    }

    void SaveNetworkSettings() {
        const auto& config = workspace_.Configuration();
        shared_address_ = config.listen_ip;
        if (shared_address_.empty()) {
            const auto addresses = workspace_.ListenAddresses();
            if (!addresses.empty()) shared_address_ = addresses.front();
        }
        shared_port_ = config.listen_port.empty() ? connect_ui::kDefaultNativePort : config.listen_port;
        status_ = workspace_.SaveSettings() ?
            "Saved. Reconnect your device to apply changes." :
            "Could not save network settings.";
    }

    bool RefreshFingerprint() {
        identity_ = workspace_.NativeIdentity();
        if (!identity_.fingerprint.empty()) return true;
        status_ = "Could not read the certificate fingerprint.";
        return false;
    }

    void CancelRegeneration() {
        confirming_identity_ = 0;
        regenerate_->TakeFocus();
    }

    void LoadPaths() {
        const auto& config = workspace_.Configuration();
        certificate_ = config.certificate;
        private_key_ = config.private_key;
    }

    void RefreshConnections() {
        labels_.clear();
        for (const auto& peer : workspace_.NativeConnections()) labels_.push_back(peer.name);
        selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(labels_.size()) - 1));
    }

    const connect_ui::NativeConnectionProfile* SelectedConnection() const {
        const auto& peers = workspace_.NativeConnections();
        return selected_ >= 0 && static_cast<std::size_t>(selected_) < peers.size() ? &peers[selected_] : nullptr;
    }

    Element Heading(const std::string& label) const {
        return text(label) | bold | color(theme_.modal_accent);
    }

    Element RenderConnections() {
        const bool compact = Terminal::Size().dimy < 29 || Terminal::Size().dimx < 54;
        Elements rows{Heading("Device name"),
            hbox({name_->Render() | borderStyled(LIGHT, theme_.modal_border) | flex, save_name_->Render()})};
        if (!compact) {
            rows.push_back(text("This is how others see you on the network.") | dim);
            rows.push_back(separator() | color(theme_.modal_border));
            rows.push_back(Heading("Connect a new device"));
        }
        rows.push_back(paragraph("Start pairing on both devices and compare the six digits."));

        if (const auto* peer = SelectedConnection()) {
            rows.push_back(text(""));
            rows.push_back(Heading("Saved devices"));
            rows.push_back(connections_->Render() | vscroll_indicator | yframe | size(HEIGHT, LESS_THAN, compact ? 2 : 4));
            rows.push_back(text(peer->nearby ? "Find automatically" : peer->address) | dim);
        }
        rows.push_back(separator() | color(theme_.modal_border));
        rows.push_back(Heading("Can’t find each other?"));
        rows.push_back(paragraph("Copy your details and send them privately. Paste and save them on the other device. Repeat in reverse."));
        return vbox(std::move(rows)) | vscroll_indicator | yframe;
    }

    Element RenderReview() {
        if (!preview_) {
            return vbox({Heading("Add a device"),
                         paragraph("Ask the other person to choose Copy my details. Paste their message here."),
                         import_json_->Render() | vscroll_indicator | yframe | flex | borderStyled(LIGHT, theme_.modal_border)});
        }
        Elements rows{Heading("Save this device?"), paragraph(preview_->name) | bold,
                      paragraph(preview_->address + " · TCP " + std::to_string(preview_->port)),
                      paragraph("Only save details you received directly from someone you trust.")};
        for (const auto& saved : workspace_.NativeConnections()) {
            if (saved.peer_id == preview_->peer_id && saved.fingerprint != preview_->fingerprint)
                rows.push_back(paragraph("Security details changed. Verify the fingerprint before replacing the saved device.") | bold);
        }
        rows.push_back(Heading("Certificate fingerprint"));
        for (std::size_t i = 0; i < preview_->fingerprint.size(); i += 24)
            rows.push_back(text(preview_->fingerprint.substr(i, 24)) | dim);
        return vbox(std::move(rows)) | vscroll_indicator | yframe;
    }

    Element RenderDiagnostics() {
        const bool compact = Terminal::Size().dimy < 29 || Terminal::Size().dimx < 68;
        Elements rows{Heading("TextLT connection check")};
        if (check_) {
            rows.push_back(text("Checking this device…"));
        } else {
            rows.push_back(paragraph(report_.next) | bold);
            if (!compact) rows.push_back(separator() | color(theme_.modal_border));
            rows.push_back(paragraph(report_.environment));
            rows.push_back(paragraph(report_.listener));
            rows.push_back(paragraph(report_.discovery));
            rows.push_back(Heading("Firewall"));
            rows.push_back(paragraph(report_.firewall));
            if (!report_.hint.empty()) rows.push_back(paragraph(report_.hint));
            if (!compact) rows.push_back(paragraph("A local check cannot prove that another device can reach you.") | dim);
            if (!compact) rows.push_back(separator() | color(theme_.modal_border));
        }
        if (!check_ && !compact) rows.push_back(paragraph("The report includes device names and network addresses.") | dim);
        return vbox(std::move(rows)) | vscroll_indicator | yframe;
    }

    Element RenderCommands() {
        Elements rows{Heading("Choose a command"),
                      paragraph("TextLT only copies commands. Review them before pasting into a terminal.") | dim,
                      commands_->Render() | vscroll_indicator | yframe | size(HEIGHT, LESS_THAN, 5),
                      separator() | color(theme_.modal_border)};
        if (const auto* item = SelectedCommand()) {
            rows.push_back(paragraph(item->instructions) | bold);
            rows.push_back(paragraph(item->command));
        }
        return vbox(std::move(rows)) | vscroll_indicator | yframe;
    }

    Element RenderIdentity() {
        const auto line = [this](const std::string& label, const std::string& value) {
            return vbox({text(label) | bold | color(theme_.modal_accent), paragraph(value.empty() ? "—" : value)});
        };
        return vbox({
            paragraph("These settings are optional. Changing your ID or certificate may require pairing again.") | dim,
            text("Peer ID") | bold | color(theme_.modal_accent),
            hbox({peer_id_input_->Render() | borderStyled(LIGHT, theme_.modal_border) | flex, save_peer_id_->Render()}),
            line("Certificate fingerprint", identity_.fingerprint),

            text("IPv4 or IPv6 address to share") | bold | color(theme_.modal_accent),
            address_->Render() | borderStyled(LIGHT, theme_.modal_border),
            text("TCP port to share") | bold | color(theme_.modal_accent),
            port_->Render() | borderStyled(LIGHT, theme_.modal_border),
        }) | vscroll_indicator | yframe | flex;
    }

    Element RenderNetwork() {
        std::string interfaces;
        for (const auto& a : connect::ActiveNetworkAddresses()) {
            if (!interfaces.empty()) interfaces += "  ·  ";
            interfaces += a.name + " #" + std::to_string(a.index) + " " + a.ip;
        }
        return vbox({
            Heading("Automatic network selection"),
            paragraph("Leave the address fields blank to use IPv4 and IPv6 on the preferred adapter."),
            paragraph(interfaces.empty() ? "No active LAN addresses" : interfaces) | color(theme_.modal_accent),
            paragraph("Link-local example: fe80::1%7.") | dim,
            text("TextLT TCP listener") | bold | color(theme_.modal_accent),
            text("Listen IPv4 or IPv6 address") | bold | color(theme_.modal_accent),
            listen_ip_->Render() | borderStyled(LIGHT, theme_.modal_border),
            text("Listen port (default 53327, 0 = off)") | bold | color(theme_.modal_accent),
            listen_port_->Render() | borderStyled(LIGHT, theme_.modal_border),
            discovery_enabled_->Render(),
            text("LAN discovery") | bold | color(theme_.modal_accent),
            text("Discovery interface IPv4 or IPv6 address (blank uses listen address)") |
                bold | color(theme_.modal_accent),
            discovery_ip_->Render() | borderStyled(LIGHT, theme_.modal_border),
            paragraph("Set the port to 0 to stop receiving. Reconnect to apply changes."),
        }) | vscroll_indicator | yframe | flex;
    }

    Element RenderInfo() {
        struct Help {
            const char* title;
            std::vector<std::pair<const char*, const char*>> fields;
        };
        static const Help help[] = {
            {"Devices", {
                {"Device name", "Choose a name others can recognize. Save name applies your change."},
                {"Pair nearby", "Open on both devices. Choose a device on one screen and compare the six digits. Confirm on both screens only if they match. This saves the peer and enables LAN discovery."},
                {"Saved devices", "Choose a device, then Connect. Automatic connections follow a device when its address changes."},
                {"Connect", "Apply the selected identity as the active TextLT peer. TextLT restarts its native connection with that peer."},
                {"Copy my details", "Copy your device name, address, port and public identity. Send the message privately to the other device."},
                {"Paste device details", "Check the device name before saving. Both devices need each other’s details."},
            }},
            {"Network", {
                {"Local addresses", "Each interface shows its local index. Use this computer’s index for link-local destinations."},
                {"Listen IPv4 or IPv6 address", "The local address where TextLT accepts incoming TCP connections. Leave blank to use IPv4 and IPv6 on the preferred adapter."},
                {"Listen port", "The local TCP port. The default is 53327. Set it to 0 to disable the listener."},
                {"Enable LAN discovery", "Allow TextLT to find and advertise peers on the local network."},
                {"Discovery interface IPv4 or IPv6 address", "The address used for LAN discovery. Leave blank to use the listen address."},
                {"Applying changes", "Network settings save as you edit them. Restart TextLT from the Connect panel to apply listener changes."},
            }},
            {"Advanced", {
                {"Peer ID", "This device's TextLT identifier. Save ID applies an edited identifier."},
                {"Certificate fingerprint", "The SHA-256 fingerprint of this device's certificate. Copy fingerprint reads the current certificate and copies its fingerprint."},
                {"IPv4 or IPv6 address and TCP port to share", "The endpoint that other devices should use to reach this TextLT listener. Copy my details includes these values."},
                {"Regenerate identity", "Create a new certificate and peer ID. This changes the fingerprint and requires pairing or exchanging details again."},
            }},
            {"Files", {
                {"Certificate PEM path", "Path to the certificate PEM file used by the TextLT identity."},
                {"Private key PEM path", "Path to the matching private key PEM file. The certificate and key must form a valid pair."},
                {"Save paths", "Check that the certificate and key match, then save both paths. Restart a running TextLT listener to use changed files."},
            }},
            {"Diagnostics", {
                {"Check again", "Checks the current TextLT listener, network environment and readable firewall rules. A timeout can also mean that Wi-Fi client isolation or a virtual network separates the devices."},
                {"Commands", "Copy a command, review it and run it in the indicated terminal. Do not open ports on public Wi-Fi. Pair nearby needs a temporary TCP port in addition to the regular transfer port."},
                {"Copy report", "Review local addresses and device names before sending the report to someone you trust."},
            }},
        };
        const auto& tab = help[tab_ == Tools ? Diagnostics : tab_ == Review ? Connections : tab_];
        Elements rows;
        for (const auto& [label, details] : tab.fields) {
            rows.push_back(text(label) | bold | color(theme_.modal_accent));
            rows.push_back(paragraph(details));
        }
        const auto terminal = Terminal::Size();
        const int height = std::clamp(terminal.dimy - 13, 4, 20);
        return vbox({
            text(std::string(tab.title) + " Info") | bold | color(theme_.modal_accent),
            separator() | color(theme_.modal_border),
            vbox(std::move(rows)) | focusPosition(0, info_scroll_) | vscroll_indicator | yframe |
                size(HEIGHT, LESS_THAN, height),
        }) | vscroll_indicator | yframe | color(theme_.modal_foreground);
    }

    Element RenderFiles() {
        return vbox({
            text("Certificate PEM path") | bold | color(theme_.modal_accent),
            certificate_input_->Render() | borderStyled(LIGHT, theme_.modal_border),
            text("Private key PEM path") | bold | color(theme_.modal_accent),
            private_key_input_->Render() | borderStyled(LIGHT, theme_.modal_border),
        }) | vscroll_indicator | yframe | flex;
    }

    const Theme& theme_;
    connect_ui::ConnectWorkspace& workspace_;
    std::function<bool(const std::string&)> copy_;
    TextLTConfigModal::ReadClipboard read_;
    std::function<void()> close_;
    std::size_t paste_request_ = 0;
    std::optional<connect_ui::NativeConnectionProfile> preview_;
    std::unique_ptr<connect_ui::TextLTCheck> check_;
    connect_ui::TextLTReport report_;
    std::vector<std::string> command_labels_;
    int command_index_ = 0;
    std::map<Component, int> button_widths_;
    Component back_files_;
    Component copy_details_, paste_, cancel_import_, automatic_, files_tab_;
    Component recheck_, tools_, copy_report_, commands_, back_, copy_command_;
    connect_ui::NativeConnectionProfile identity_;
    std::vector<std::string> labels_;
    std::string json_, device_name_, peer_id_, shared_address_, shared_port_, status_;
    std::string certificate_, private_key_;
    int tab_ = Connections;
    int selected_ = 0;
    int confirming_identity_ = 0;
    int info_scroll_ = 0;
    std::unique_ptr<connect::PairingSession> pairing_;
    connect::PairingStatus snapshot_;
    std::vector<std::string> nearby_labels_;
    int nearby_index_ = 0;
    Component nearby_, pair_, choose_, confirm_pair_, cancel_pair_;
    Component root_, connections_tab_, diagnostics_tab_, network_tab_, identity_tab_, connections_, import_json_, import_, connect_;
    Component name_, save_name_, address_, port_, copy_json_, close_button_;
    Component info_button_, close_info_;
    Component listen_ip_, listen_port_, discovery_enabled_, discovery_ip_;
    Component peer_id_input_, save_peer_id_, copy_fingerprint_;
    Component certificate_input_, private_key_input_, save_paths_;
    Component regenerate_, confirm_regenerate_, cancel_regenerate_;
};

void TextLTConfigModal::Configure(const Theme& theme, connect_ui::ConnectWorkspace& workspace,
                                 std::function<bool(const std::string&)> copy, ReadClipboard read, std::function<void()> close) {
    content_ = std::make_shared<TextLTConfigContent>(theme, workspace, std::move(copy), std::move(read), close);
    modal_ = std::make_shared<ModalWindow>(content_, &theme, std::move(close));
    modal_->SetBodyFrameScrolling(false);
}

void TextLTConfigModal::Open() {
    open_ = true;
    content_->Open();
}

void TextLTConfigModal::Close() {
    if (open_) content_->Reset();
    open_ = false;
}

void TextLTConfigModal::Tick() { content_->Tick(); }

Component TextLTConfigModal::View() const { return modal_; }

} // namespace textlt
