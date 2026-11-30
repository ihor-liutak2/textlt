void RemoteConnectionsModalContent::SelectConnection(int index) {
    if (connections_.empty()) {
        selected_connection_ = 0;
        return;
    }
    selected_connection_ = std::clamp(index, 0, static_cast<int>(connections_.size()) - 1);
}

RemoteConnectionConfig RemoteConnectionsModalContent::FormConfig() const {
    RemoteConnectionConfig config;
    config.id = id_value_;
    config.name = name_value_;
    config.type = CurrentType();
    config.host = host_value_;
    config.port = ParsePort(port_value_);
    config.user = user_value_;
    config.password = password_value_;
    config.remote_root = NormalizeRemoteDirectory(remote_root_value_);
    config.auth_mode = auth_mode_value_.empty() ? "auto" : auth_mode_value_;
    config.identity_file = identity_file_value_;
    config.key_passphrase = key_passphrase_value_;
    config.known_hosts_file = known_hosts_file_value_;
    config.ssh_config_host = ssh_config_host_value_;
    config.token_file = token_file_value_;
    config.app_key = app_key_value_;
    config.app_secret = app_secret_value_;
    config.ftps_tls_mode = ftps_tls_mode_value_.empty() ? "explicit" : ftps_tls_mode_value_;
    config.ftps_passive = ftps_passive_value_;
    if (config.type == RemoteConnectionType::Sftp) {
        config.host.clear();
        config.user.clear();
        config.password.clear();
        config.auth_mode = "ssh_config";
        config.identity_file.clear();
        config.key_passphrase.clear();
        config.known_hosts_file.clear();
    }
    return config;
}

std::string RemoteConnectionsModalContent::SuggestedTokenFile(RemoteConnectionType type) const {
    std::string stable_name = name_value_;
    if (stable_name.empty()) {
        stable_name = id_value_;
    }
    return DefaultRemoteTokenPath(type, stable_name).string();
}

RemoteConnectionsModalContent::MainTab RemoteConnectionsModalContent::TabForType(RemoteConnectionType type) const {
    switch (type) {
        case RemoteConnectionType::Sftp:
            return MainTab::Sftp;
        case RemoteConnectionType::Ftps:
            return MainTab::Ftps;
        case RemoteConnectionType::Dropbox:
            return MainTab::Dropbox;
    }
    return MainTab::Connections;
}

void RemoteConnectionsModalContent::Notify(NotificationType type, std::string message) {
    if (notify_) notify_(type, std::move(message));
}

void RemoteConnectionsModalContent::InvalidField(
    std::string field, std::string message, const ftxui::Component& input) {
    invalid_field_ = std::move(field);
    field_error_ = std::move(message);
    if (input->Focusable()) input->TakeFocus();
}

void RemoteConnectionsModalContent::RecordTest(
    const RemoteConnectionConfig& config, bool success, std::string details) {
    const std::string label = config.name.empty() ? TypeDisplayName(config.type) : config.name;
    test_summary_ = label + (success ? ": connection test passed." : ": connection test failed.");
    test_details_ = std::move(details);
    Notify(success ? NotificationType::Success : NotificationType::Error, test_summary_);
}

void RemoteConnectionsModalContent::ReloadSshConfigHosts() {
    std::string error;
    const std::string current = ssh_config_host_value_;
    ssh_config_hosts_ = DiscoverSshConfigHosts(DefaultSshConfigPath(), error);
    SelectSshConfigHostValue(current);
}

void RemoteConnectionsModalContent::SyncSshConfigHostSelection() {
    if (ssh_config_hosts_.empty()) {
        ssh_config_host_value_.clear();
        selected_ssh_config_host_ = 0;
        return;
    }
    selected_ssh_config_host_ = std::clamp(
        selected_ssh_config_host_, 0, static_cast<int>(ssh_config_hosts_.size()) - 1);
    ssh_config_host_value_ = ssh_config_hosts_[static_cast<size_t>(selected_ssh_config_host_)];
}

void RemoteConnectionsModalContent::SelectSshConfigHostValue(const std::string& host) {
    if (!host.empty()) {
        auto iter = std::find(ssh_config_hosts_.begin(), ssh_config_hosts_.end(), host);
        if (iter != ssh_config_hosts_.end()) {
            selected_ssh_config_host_ = static_cast<int>(
                std::distance(ssh_config_hosts_.begin(), iter));
        } else {
            selected_ssh_config_host_ = 0;
        }
    } else {
        selected_ssh_config_host_ = 0;
    }
    SyncSshConfigHostSelection();
}

ftxui::Element RemoteConnectionsModalContent::RenderHelpOverlay() {
    using namespace ftxui;
    switch (selected_tab_) {
        case MainTab::Sftp:
            return paragraph("Choose a concrete Host alias from ~/.ssh/config. OpenSSH supplies "
                "the host, user, port and authentication settings. Use an SSH key or ssh-agent. "
                "Remote root sets the initial folder.");
        case MainTab::Ftps:
            return paragraph("Enter the FTP server and account. Explicit TLS usually uses port 21; "
                "implicit TLS usually uses 990. In passive mode the client opens both connections. "
                "Remote root sets the initial folder. The client currently accepts server certificates automatically.");
        case MainTab::Dropbox:
            return paragraph("Use the app key and secret from your Dropbox developer app. "
                "Save an access token or refresh token using Save Token. "
                "Remote root is the initial Dropbox folder, usually /.");
        case MainTab::Connections:
            break;
    }
    return emptyElement();
}

RemoteConnectionsModal::RemoteConnectionsModal(
    const Theme* theme,
    RemoteConfigStore* config_store,
    WriteClipboardCallback write_clipboard,
    ReadClipboardCallback read_clipboard,
    AssignProjectCallback assign_project,
    DeleteGuardCallback can_delete,
    NotificationCallback notify)
    : theme_(theme) {
    content_ = std::make_shared<RemoteConnectionsModalContent>(
        theme_,
        config_store,
        std::move(write_clipboard),
        std::move(read_clipboard),
        std::move(assign_project),
        std::move(can_delete),
        [this] { Close(); },
        std::move(notify));
    modal_ = std::make_shared<ModalWindow>(content_, theme_, [this] { content_->RequestClose(); });
    modal_->SetBodyFrameScrolling(false);
    modal_->SetFooterVisible(false);
}

ftxui::Component RemoteConnectionsModal::View() const {
    return modal_;
}

void RemoteConnectionsModal::Open() {
    open_ = true;
    content_->Open();
    if (content_) {
        content_->GetMainComponent()->TakeFocus();
    }
}

void RemoteConnectionsModal::OpenForProject(
    const std::string& project_id,
    const std::string& project_name,
    const std::string& current_connection_id) {
    open_ = true;
    content_->OpenForProject(project_id, project_name, current_connection_id);
    content_->GetMainComponent()->TakeFocus();
}

void RemoteConnectionsModal::OpenForEdit(const std::string& connection_id) {
    open_ = true;
    content_->OpenForEdit(connection_id);
    content_->GetMainComponent()->TakeFocus();
}

void RemoteConnectionsModal::Close() {
    open_ = false;
    content_->Close();
}

bool RemoteConnectionsModal::IsOpen() const {
    return open_;
}

bool RemoteConnectionsModal::OnEvent(ftxui::Event event) {
    if (!open_) {
        return false;
    }
    return modal_ ? modal_->OnEvent(std::move(event)) : false;
}
