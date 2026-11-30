RemoteConnectionType RemoteConnectionsModalContent::CurrentType() const {
    return RemoteConnectionTypeFromString(type_value_);
}

RemoteConnectionConfig RemoteConnectionsModalContent::SelectedConnectionConfig() const {
    if (connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size())) {
        return {};
    }
    return connections_[static_cast<size_t>(selected_connection_)];
}

RemoteConnectionConfig RemoteConnectionsModalContent::ActionConfig() const {
    if (selected_tab_ != MainTab::Connections) {
        return FormConfig();
    }
    return SelectedConnectionConfig();
}

void RemoteConnectionsModalContent::ApplyTypeDefaults(RemoteConnectionType type) {
    if (remote_root_value_.empty()) {
        remote_root_value_ = "/";
    }
    switch (type) {
        case RemoteConnectionType::Sftp:
            if (port_value_.empty() || port_value_ == "0") {
                port_value_ = "22";
            }
            if (ssh_config_host_value_.empty()) {
                SyncSshConfigHostSelection();
            }
            break;
        case RemoteConnectionType::Dropbox:
            if (token_file_value_.empty()) {
                token_file_value_ = SuggestedTokenFile(type);
            }
            break;
        case RemoteConnectionType::Ftps:
            if (port_value_.empty() || port_value_ == "0" || port_value_ == "22") {
                port_value_ = ftps_tls_mode_value_ == "implicit" ? "990" : "21";
            }
            if (ftps_tls_mode_value_.empty()) {
                ftps_tls_mode_value_ = "explicit";
            }
            break;
    }
}

void RemoteConnectionsModalContent::ResetInputSelections() {
    for (const auto& selection : input_selections_) {
        *selection = {};
    }
}

void RemoteConnectionsModalContent::ResetFormForType(RemoteConnectionType type) {
    ResetInputSelections();
    invalid_field_.clear();
    field_error_.clear();
    id_value_ = MakeRemoteConnectionId();
    name_value_ = DefaultNameForType(type);
    type_value_ = RemoteConnectionTypeToString(type);
    host_value_.clear();
    port_value_ = "22";
    user_value_.clear();
    password_value_.clear();
    password_masked_ = true;
    remote_root_value_ = "/";
    auth_mode_value_.clear();
    identity_file_value_.clear();
    key_passphrase_value_.clear();
    known_hosts_file_value_.clear();
    ssh_config_host_value_.clear();
    token_file_value_.clear();
    app_key_value_.clear();
    app_secret_value_.clear();
    access_token_value_.clear();
    refresh_token_value_.clear();
    ftps_tls_mode_value_ = "explicit";
    ftps_passive_value_ = true;
    ApplyTypeDefaults(type);

    name_cursor_ = static_cast<int>(name_value_.size());
    host_cursor_ = 0;
    port_cursor_ = static_cast<int>(port_value_.size());
    user_cursor_ = 0;
    password_cursor_ = 0;
    remote_root_cursor_ = static_cast<int>(remote_root_value_.size());
    app_key_cursor_ = 0;
    app_secret_cursor_ = 0;
    access_token_cursor_ = 0;
    refresh_token_cursor_ = 0;
    ftps_tls_mode_cursor_ = static_cast<int>(ftps_tls_mode_value_.size());
}

void RemoteConnectionsModalContent::LoadSelectedIntoForm() {
    if (connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size())) {
        return;
    }
    ResetInputSelections();
    invalid_field_.clear();
    field_error_.clear();
    const RemoteConnectionConfig& config = connections_[selected_connection_];
    id_value_ = config.id;
    name_value_ = config.name;
    type_value_ = RemoteConnectionTypeToString(config.type);
    host_value_ = config.host;
    port_value_ = std::to_string(config.port <= 0 ? 22 : config.port);
    user_value_ = config.user;
    password_value_ = config.password;
    password_masked_ = true;
    remote_root_value_ = config.remote_root.empty() ? "/" : config.remote_root;
    auth_mode_value_ = config.auth_mode.empty() ? "auto" : config.auth_mode;
    identity_file_value_ = config.identity_file;
    key_passphrase_value_ = config.key_passphrase;
    known_hosts_file_value_ = config.known_hosts_file;
    ssh_config_host_value_ = config.ssh_config_host;
    SelectSshConfigHostValue(ssh_config_host_value_);
    token_file_value_ = config.type == RemoteConnectionType::Dropbox && config.token_file.empty()
        ? DefaultRemoteTokenPath(config.type, config.id).string() : config.token_file;
    app_key_value_ = config.app_key;
    app_secret_value_ = config.app_secret;
    access_token_value_.clear();
    refresh_token_value_.clear();
    ftps_tls_mode_value_ = config.ftps_tls_mode.empty() ? "explicit" : config.ftps_tls_mode;
    ftps_passive_value_ = config.ftps_passive;
    ApplyTypeDefaults(config.type);

    name_cursor_ = static_cast<int>(name_value_.size());
    host_cursor_ = static_cast<int>(host_value_.size());
    port_cursor_ = static_cast<int>(port_value_.size());
    user_cursor_ = static_cast<int>(user_value_.size());
    password_cursor_ = static_cast<int>(password_value_.size());
    remote_root_cursor_ = static_cast<int>(remote_root_value_.size());
    app_key_cursor_ = static_cast<int>(app_key_value_.size());
    app_secret_cursor_ = static_cast<int>(app_secret_value_.size());
    access_token_cursor_ = 0;
    refresh_token_cursor_ = 0;
    ftps_tls_mode_cursor_ = static_cast<int>(ftps_tls_mode_value_.size());
}

void RemoteConnectionsModalContent::SaveFormToSelected() {
    if (!config_store_) {
        Notify(NotificationType::Error, "Remote profile storage is unavailable.");
        return;
    }
    RemoteConnectionConfig config = FormConfig();
    if (config.id.empty()) {
        config.id = MakeRemoteConnectionId();
        id_value_ = config.id;
    }
    if (config.name.empty()) {
        InvalidField("Name", "Enter a profile name.", name_input_);
        return;
    }
    if (config.type == RemoteConnectionType::Sftp && config.ssh_config_host.empty()) {
        InvalidField("SSH host", "Select an alias from ~/.ssh/config.", ssh_config_host_menu_);
        return;
    }
    if (config.type == RemoteConnectionType::Ftps && config.host.empty()) {
        InvalidField("Host", "Enter the FTPS server host.", host_input_);
        return;
    }
    if (config.type == RemoteConnectionType::Dropbox && config.token_file.empty()) {
        config.token_file = SuggestedTokenFile(config.type);
        token_file_value_ = config.token_file;
    }

    if (config.type == RemoteConnectionType::Dropbox && !access_token_value_.empty() &&
        !SaveCloudAccessToken(false)) return;

    const auto previous = config_store_->Connections();
    const auto default_id = config_store_->ActiveConnectionId();
    config_store_->AddOrUpdate(config);
    std::string error;
    if (!config_store_->Save(error)) {
        config_store_->MutableConnections() = previous;
        config_store_->SetActiveConnectionId(default_id);
        Notify(NotificationType::Error, "Could not save the remote profile.");
        return;
    }

    connections_ = config_store_->Connections();
    connection_boxes_.resize(connections_.size());
    for (size_t index = 0; index < connections_.size(); ++index) {
        if (connections_[index].id == config.id) {
            selected_connection_ = static_cast<int>(index);
            break;
        }
    }
    LoadSelectedIntoForm();
    selected_tab_ = TabForType(config.type);
    original_form_ = FormValues();
    editing_existing_ = true;
    Notify(NotificationType::Success, "Saved profile: " + config.name);
}

void RemoteConnectionsModalContent::AddConnectionOfType(RemoteConnectionType type) {
    ClosePopup(false);
    ResetFormForType(type);
    selected_tab_ = TabForType(type);
    RebuildFooterActions();
    editing_existing_ = false;
    original_form_ = FormValues();
    if (name_input_) {
        name_input_->TakeFocus();
    }
}

void RemoteConnectionsModalContent::EditSelected() {
    if (connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size())) {
        Notify(NotificationType::Warning, "Select a saved profile first.");
        return;
    }
    const RemoteConnectionConfig& selected = connections_[static_cast<size_t>(selected_connection_)];
    LoadSelectedIntoForm();
    selected_tab_ = TabForType(selected.type);
    RebuildFooterActions();
    editing_existing_ = true;
    original_form_ = FormValues();
    if (name_input_) {
        name_input_->TakeFocus();
    }
}

void RemoteConnectionsModalContent::SetSelectedActive() {
    if (!config_store_ || connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size())) {
        Notify(NotificationType::Warning, "Select a saved profile first.");
        return;
    }
    const RemoteConnectionConfig& selected = connections_[static_cast<size_t>(selected_connection_)];
    if (selected.id.empty()) {
        Notify(NotificationType::Warning, "Save the profile before setting it as default.");
        return;
    }
    const auto previous = config_store_->ActiveConnectionId();
    config_store_->SetActiveConnectionId(selected.id);
    std::string error;
    if (!config_store_->Save(error)) {
        config_store_->SetActiveConnectionId(previous);
        Notify(NotificationType::Error, "Could not save the default profile.");
        return;
    }
    Notify(NotificationType::Success, "Default profile: " + selected.name);
}

void RemoteConnectionsModalContent::AssignSelectedToProject() {
    if (assignment_project_id_.empty() || !assign_project_) {
        Notify(NotificationType::Warning, "No project is selected for assignment.");
        return;
    }
    if (connections_.empty() || selected_connection_ < 0 ||
        selected_connection_ >= static_cast<int>(connections_.size())) {
        Notify(NotificationType::Warning, "Select a saved profile first.");
        return;
    }
    const RemoteConnectionConfig& selected = connections_[static_cast<size_t>(selected_connection_)];
    std::string error;
    if (!assign_project_(assignment_project_id_, selected.id, error)) {
        Notify(NotificationType::Error, error.empty() ? "Could not assign the profile." : error);
        return;
    }
    Notify(NotificationType::Success, "Assigned " + selected.name + " to " + assignment_project_name_ + ".");
    if (on_close_) {
        on_close_();
    }
}

void RemoteConnectionsModalContent::DeleteSelected() {
    const auto selected = SelectedConnectionConfig();
    if (!config_store_ || selected.id.empty()) {
        Notify(NotificationType::Warning, "Select a saved profile first.");
        return;
    }
    std::string error;
    if (can_delete_ && !can_delete_(selected.id, error)) {
        Notify(NotificationType::Warning, error.empty() ? "The profile is in use." : error);
        return;
    }
    popup_profile_id_ = selected.id;
    OpenPopup(Popup::Delete, more_button_);
}

void RemoteConnectionsModalContent::ConfirmDelete() {
    if (popup_ != Popup::Delete || !config_store_) return;
    const std::string id = popup_profile_id_;
    const auto* profile = config_store_->FindById(id);
    if (!profile) {
        ClosePopup();
        Notify(NotificationType::Warning, "The profile no longer exists.");
        return;
    }
    const auto name = profile->name;
    std::string error;
    if (can_delete_ && !can_delete_(id, error)) {
        ClosePopup();
        Notify(NotificationType::Warning, error.empty() ? "The profile is in use." : error);
        return;
    }
    const std::vector<RemoteConnectionConfig> previous_connections = config_store_->Connections();
    const std::string previous_active = config_store_->ActiveConnectionId();
    if (!config_store_->RemoveById(id)) {
        Notify(NotificationType::Error, "Could not remove the profile.");
        return;
    }
    if (!config_store_->Save(error)) {
        config_store_->MutableConnections() = previous_connections;
        config_store_->SetActiveConnectionId(previous_active);
        Notify(NotificationType::Error, "Could not save changes to the remote profiles.");
        return;
    }
    ClosePopup();
    connections_ = config_store_->Connections();
    connection_boxes_.assign(connections_.size(), {});
    SelectConnection(selected_connection_);
    Notify(NotificationType::Success, "Deleted profile: " + name);
}

void RemoteConnectionsModalContent::TestSelected() {
    RemoteConnectionConfig config = ActionConfig();
    if (config.id.empty() && config.name.empty()) {
        Notify(NotificationType::Warning, "Select a profile to test.");
        return;
    }
    if (config.type == RemoteConnectionType::Dropbox && config.token_file.empty()) {
        config.token_file = DefaultRemoteTokenPath(config.type, config.id).string();
        token_file_value_ = config.token_file;
    }

    auto provider = CreateRemoteProvider(config.type);
    std::string error;
    if (!provider) {
        RecordTest(config, false, "The provider is unavailable.");
        return;
    }
    std::string output;
    const bool success = provider->Connect(config, error) && provider->TestConnection(output, error);
    // Raw provider output can contain server-controlled text and credentials.
    // Offer a safe, actionable diagnosis rather than putting it on the clipboard.
    std::transform(error.begin(), error.end(), error.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const auto has = [&](const char* value) { return error.find(value) != std::string::npos; };
    std::string details;
    if (success) details = "The provider responded successfully.";
    else if (has("timed out") || has("timeout")) details = "The connection timed out. Check host and network access.";
    else if (has("resolve")) details = "The host could not be resolved. Check the host or SSH alias.";
    else if (has("refused")) details = "The server refused the connection. Check the host and port.";
    else if (has("host key") || has("certificate")) details = "Check host verification or TLS settings.";
    else if (has("scope") && config.type == RemoteConnectionType::Dropbox) details = "Check the Dropbox app permissions and save a new token.";
    else if (has("token") && config.type == RemoteConnectionType::Dropbox) details = "Check that a valid OAuth token is saved for this Dropbox profile.";
    else if (has("authentication") || has("permission denied") || has("530")) {
        details = "Authentication or access was rejected. Check credentials and folder permissions.";
    } else if (config.type == RemoteConnectionType::Sftp) {
        details = "Check the SSH alias, authentication, and server access.";
    } else if (config.type == RemoteConnectionType::Ftps) {
        details = "Check host, port, TLS mode, and access to the remote folder.";
    } else {
        details = "Check the Dropbox app configuration and saved OAuth token.";
    }
    RecordTest(config, success, std::move(details));
}

bool RemoteConnectionsModalContent::SaveCloudAccessToken(bool announce) {
    RemoteConnectionConfig config = FormConfig();
    if (config.type != RemoteConnectionType::Dropbox) {
        return false;
    }
    if (config.name.empty()) {
        InvalidField("Name", "Enter a profile name before saving a token.", name_input_);
        return false;
    }
    if (access_token_value_.empty() && refresh_token_value_.empty()) {
        InvalidField("Access token", "Enter an access token or a refresh token.", access_token_input_);
        return false;
    }
    if (config.token_file.empty()) {
        config.token_file = SuggestedTokenFile(config.type);
        token_file_value_ = config.token_file;
    }

    RemoteOAuthToken token;
    token.provider = RemoteTokenProviderName(config.type);
    token.display_name = config.name;
    token.access_token = access_token_value_;
    token.refresh_token = refresh_token_value_;
    token.token_type = "Bearer";

    RemoteOAuthTokenStore store(ExpandRemoteUserPath(config.token_file));
    std::string error;
    if (!store.Save(token, error)) {
        Notify(NotificationType::Error, "Could not save the Dropbox token.");
        return false;
    }
    access_token_value_.clear();
    refresh_token_value_.clear();
    access_token_cursor_ = 0;
    refresh_token_cursor_ = 0;
    invalid_field_.clear();
    field_error_.clear();
    if (announce) Notify(NotificationType::Success, "Saved Dropbox token.");
    return true;
}

void RemoteConnectionsModalContent::OpenHelp() {
    if (selected_tab_ != MainTab::Connections) OpenPopup(Popup::Help, help_button_);
}

void RemoteConnectionsModalContent::RebuildFooterActions() {
    if (!footer_actions_container_) {
        return;
    }

    footer_actions_container_->DetachAllChildren();
    const auto add = [this](const ftxui::Component& button) {
        if (button) {
            footer_actions_container_->Add(button);
        }
    };

    if (selected_tab_ == MainTab::Connections) {
        if (!assignment_project_id_.empty()) {
            add(assign_project_button_);
        } else {
            add(new_button_);
            add(edit_button_);
            add(test_button_);
            add(set_active_button_);
            add(more_button_);
        }
    } else {
        add(back_button_);
        add(save_button_);
        add(test_button_);
        add(help_button_);
        add(more_button_);
        if (selected_tab_ == MainTab::Dropbox) {
            add(save_token_button_);
        }
    }
}

void RemoteConnectionsModalContent::CopyActionMessage() {
    const bool copied = write_clipboard_ && write_clipboard_(test_summary_ + "\n" + test_details_);
    Notify(copied ? NotificationType::Success : NotificationType::Error,
        copied ? "Test diagnostics copied." : ClipboardController::kWriteFailed);
}

void RemoteConnectionsModalContent::OpenCopyConnection() {
    if (!config_store_ || SelectedConnectionConfig().id.empty()) {
        Notify(NotificationType::Warning, "Select a saved profile to copy.");
        return;
    }
    popup_profile_id_ = SelectedConnectionConfig().id;
    OpenPopup(Popup::Copy, more_button_);
}

void RemoteConnectionsModalContent::CopyConnection() {
    const auto* profile = config_store_ ? config_store_->FindById(popup_profile_id_) : nullptr;
    if (!profile) {
        ClosePopup();
        Notify(NotificationType::Warning, "The profile no longer exists.");
        return;
    }
    try {
        const bool includes_secrets = include_secrets_;
        const bool copied = write_clipboard_ &&
            write_clipboard_(EncodeSharedRemoteConnection(*profile, includes_secrets));
        ClosePopup();
        Notify(copied ? NotificationType::Success : NotificationType::Error,
            copied ? (includes_secrets ? "Copied profile with credentials." : "Copied profile without credentials.")
                   : ClipboardController::kWriteFailed);
    } catch (const std::exception&) {
        ClosePopup();
        Notify(NotificationType::Error, "Could not copy the remote profile.");
    }
}

void RemoteConnectionsModalContent::PasteConnection() {
    if (!config_store_ || !read_clipboard_) {
        Notify(NotificationType::Error, "Clipboard import is unavailable.");
        return;
    }
    const auto request = ++paste_request_;
    read_clipboard_([this, request](std::optional<std::string> text) {
        if (request != paste_request_) return;
        if (!text || text->empty()) {
            Notify(NotificationType::Warning, "Clipboard has no text.");
            return;
        }
        std::string id, error;
        if (!config_store_->ImportSharedConnection(*text, id, error)) {
            Notify(NotificationType::Error, "Could not import the clipboard profile. Check its JSON and provider.");
            return;
        }
        connections_ = config_store_->Connections();
        connection_boxes_.resize(connections_.size());
        const auto imported = std::find_if(connections_.begin(), connections_.end(),
            [&id](const RemoteConnectionConfig& profile) { return profile.id == id; });
        if (imported != connections_.end()) {
            SelectConnection(static_cast<int>(imported - connections_.begin()));
        }
        Notify(NotificationType::Success, "Imported profile: " + SelectedConnectionConfig().name);
    });
}
