void RemoteFilesModalContent::ReloadConnections() {
    std::string error;
    if (config_store_ && !config_store_->Load(error)) {
        SetStatus("Could not load remote connections.", true, std::move(error));
    }

    connections_.clear();
    const RemoteConnectionConfig* active = nullptr;
    if (config_store_) {
        active = preferred_connection_id_.empty()
            ? config_store_->FindActiveConnection()
            : config_store_->FindById(preferred_connection_id_);
    }
    if (active) {
        connections_.push_back(*active);
    }

    if (connections_.empty()) {
        selected_connection_ = 0;
        remote_provider_.reset();
        remote_panel_.entries.clear();
        remote_panel_.entry_labels.clear();
        remote_panel_.path = "/";
        remote_panel_.path_input = "/";
        SetPanelStatus(PanelSide::Remote,
            "Set an active profile in Remote Connections.");
        return;
    }
    selected_connection_ = 0;
    remote_provider_.reset();
    remote_panel_.entries.clear();
    remote_panel_.entry_labels.clear();
    remote_panel_.boxes.clear();
    remote_panel_.selected = 0;
    remote_panel_.path = connections_.front().remote_root.empty()
        ? "/"
        : connections_.front().remote_root;
    remote_panel_.path_input = remote_panel_.path;
    remote_panel_.path_cursor = static_cast<int>(remote_panel_.path_input.size());
    SetPanelStatus(PanelSide::Remote, "Select Connect to browse remote files.");
}

bool RemoteFilesModalContent::EnsureRemoteProvider() {
    if (connections_.empty()) {
        remote_provider_.reset();
        Warn("Set an active profile in Remote Connections.");
        return false;
    }

    if (!remote_provider_) {
        Warn("Connect before using remote files.");
        return false;
    }
    return true;
}

void RemoteFilesModalContent::ConnectRemote() {
    if (IsDirectoryTransferRunning()) {
        return;
    }
    if (connections_.empty()) {
        remote_provider_.reset();
        Warn("Set an active profile in Remote Connections.");
        return;
    }
    if (remote_provider_) {
        return;
    }

    const RemoteConnectionConfig& config = connections_[static_cast<size_t>(selected_connection_)];
    std::unique_ptr<IRemoteProvider> provider;
    switch (config.type) {
        case RemoteConnectionType::Sftp:
            provider = std::make_unique<RemoteSftpProvider>();
            break;
        case RemoteConnectionType::Ftps:
            provider = std::make_unique<RemoteFtpsProvider>();
            break;
        case RemoteConnectionType::Dropbox:
            provider = std::make_unique<RemoteDropboxProvider>();
            break;
    }

    std::string error;
    if (!provider || !provider->Connect(config, error)) {
        remote_provider_.reset();
        SetPanelStatus(PanelSide::Remote, "Connection failed. Retry with Connect.", true);
        SetStatus("Could not connect to " + CurrentConnectionLabel(connections_, selected_connection_) + ".",
            true, std::move(error));
        return;
    }
    remote_provider_ = std::move(provider);
    if (LoadPanel(PanelSide::Remote, config.remote_root.empty() ? "/" : config.remote_root)) {
        SetStatus("Connected: " + CurrentConnectionLabel(connections_, selected_connection_));
    }
}

void RemoteFilesModalContent::DisconnectRemote() {
    if (IsDirectoryTransferRunning() || !remote_provider_) return;
    CancelPendingOperation();
    remote_provider_.reset();
    remote_panel_.entries.clear();
    remote_panel_.entry_labels.clear();
    remote_panel_.boxes.clear();
    remote_panel_.selected = 0;
    SetPanelStatus(PanelSide::Remote, "Select Connect to browse remote files.");
    SetStatus("Remote connection disconnected.");
}

bool RemoteFilesModalContent::LoadPanel(PanelSide side, const std::string& path) {
    if (IsDirectoryTransferRunning()) {
        return false;
    }
    PanelState& panel = Panel(side);
    IRemoteProvider* provider = Provider(side);
    if (!provider) {
        SetPanelStatus(side, "Provider is not available.", true);
        return false;
    }

    std::vector<RemoteEntry> listed;
    std::string error;
    if (!provider->List(path, listed, error)) {
        const std::string summary = side == PanelSide::Local
            ? "Could not list local folder." : "Could not list remote folder.";
        SetPanelStatus(side, summary, true);
        SetStatus(summary, true, std::move(error));
        return false;
    }

    panel.path = side == PanelSide::Local ? path : NormalizeRemoteDirectory(path);
    panel.path_input = panel.path;
    panel.path_cursor = static_cast<int>(panel.path_input.size());
    panel.entries.clear();
    panel.entry_labels.clear();
    panel.boxes.clear();

    const std::string parent = side == PanelSide::Local
        ? FileManager::PathToUtf8(FileManager::PathFromUtf8(panel.path).parent_path())
        : RemoteParentPath(panel.path);
    if (!parent.empty() && parent != panel.path) {
        RemoteEntry parent_entry;
        parent_entry.name = "..";
        parent_entry.path = parent;
        parent_entry.type = RemoteEntryType::Directory;
        panel.entries.push_back(parent_entry);
    }

    panel.entries.insert(panel.entries.end(), listed.begin(), listed.end());
    panel.widest_name = 0;
    panel.entry_labels.reserve(panel.entries.size());
    for (const RemoteEntry& entry : panel.entries) {
        panel.entry_labels.push_back(entry.name);
        panel.widest_name = std::max(panel.widest_name, ftxui::string_width(entry.name));
    }
    panel.boxes.resize(panel.entries.size());
    panel.selected = panel.entries.empty()
        ? 0
        : std::clamp(panel.selected, 0, static_cast<int>(panel.entries.size()) - 1);
    panel.scroll_offset = 0;
    panel.name_scroll_offset = 0;
    panel.scrollbar_drag.reset();
    SetPanelStatus(side, listed.empty() ? "Folder is empty." : "");
    return true;
}

void RemoteFilesModalContent::LoadLocalPathFromInput() {
    LoadPanel(PanelSide::Local, local_panel_.path_input);
}

void RemoteFilesModalContent::LoadRemotePathFromInput() {
    if (EnsureRemoteProvider()) {
        LoadPanel(PanelSide::Remote, remote_panel_.path_input);
    }
}

void RemoteFilesModalContent::RefreshAll() {
    const bool local_ok = LoadPanel(PanelSide::Local, local_panel_.path);
    const bool remote_ok = !remote_provider_ || LoadPanel(PanelSide::Remote, remote_panel_.path);
    if (local_ok && remote_ok) SetStatus(remote_provider_ ? "Refreshed both panes." : "Refreshed local files.");
}

void RemoteFilesModalContent::RefreshActive() {
    if (active_panel_ == PanelSide::Remote && !EnsureRemoteProvider()) {
        return;
    }
    LoadPanel(active_panel_, Panel(active_panel_).path);
}

void RemoteFilesModalContent::SelectPanel(PanelSide side) {
    active_panel_ = side;
    if (side == PanelSide::Local && local_list_component_) {
        local_list_component_->TakeFocus();
    } else if (side == PanelSide::Remote && remote_list_component_) {
        remote_list_component_->TakeFocus();
    }
}

void RemoteFilesModalContent::SelectEntry(PanelSide side, int index) {
    PanelState& panel = Panel(side);
    if (panel.entries.empty()) {
        panel.selected = 0;
        return;
    }
    panel.selected = std::clamp(index, 0, static_cast<int>(panel.entries.size()) - 1);
    const int visible_rows = std::max(1, panel.visible_rows);
    const int max_offset = std::max(0, static_cast<int>(panel.entries.size()) - visible_rows);
    panel.scroll_offset = std::min(panel.scroll_offset, max_offset);
    if (panel.selected < panel.scroll_offset) {
        panel.scroll_offset = panel.selected;
    } else if (panel.selected >= panel.scroll_offset + visible_rows) {
        panel.scroll_offset = panel.selected - visible_rows + 1;
    }
}

void RemoteFilesModalContent::OpenSelected(PanelSide side) {
    const RemoteEntry* entry = SelectedEntry(side);
    if (!entry) {
        SetStatus("No entry selected.", true);
        return;
    }
    if (entry->type == RemoteEntryType::Directory) {
        LoadPanel(side, entry->path);
        return;
    }
    if (side == PanelSide::Local) {
        OpenSelectedFile();
        return;
    }
    OpenSelectedFile();
}

void RemoteFilesModalContent::GoParent(PanelSide side) {
    PanelState& panel = Panel(side);
    const std::string parent = side == PanelSide::Local
        ? FileManager::PathToUtf8(FileManager::PathFromUtf8(panel.path).parent_path())
        : RemoteParentPath(panel.path);
    if (!parent.empty() && parent != panel.path) {
        LoadPanel(side, parent);
    }
}
