RemoteFilesModalContent::RemoteFilesModalContent(
    const Theme* theme,
    RemoteConfigStore* config_store,
    FileManager* file_manager,
    StartDirectoryProvider start_directory_provider,
    OpenLocalFileCallback open_local_file,
    CopyTextCallback copy_text,
    NotificationCallback notify,
    RequestRedrawCallback request_redraw)
    : theme_(theme),
      config_store_(config_store),
      file_manager_(file_manager),
      start_directory_provider_(std::move(start_directory_provider)),
      open_local_file_(std::move(open_local_file)),
      copy_text_(std::move(copy_text)),
      notify_(std::move(notify)),
      request_redraw_(std::move(request_redraw)),
      local_provider_(file_manager) {
    local_panel_.title = "Local";
    remote_panel_.title = "Remote";

    MakeTextButton(refresh_button_, "Refresh", [this] { RefreshAll(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges, "⟳");
    auto connection_option = ftxui::ButtonOption::Simple();
    connection_option.label = "Connect";
    connection_option.on_click = [this] {
        if (remote_provider_) DisconnectRemote();
        else ConnectRemote();
    };
    connection_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        const auto spec = ButtonSpecFromLabel(remote_provider_ ? "Disconnect" : "Connect",
            remote_provider_ ? ButtonRole::Cancel : ButtonRole::Primary,
            ButtonVariant::AccentEdges);
        return RenderModalFlatButton(theme, spec, state.focused);
    };
    connection_button_ = ftxui::Button(connection_option);
    MakeTextButton(copy_to_remote_button_, "Upload", [this] { CopyToRemote(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges, "→");
    MakeTextButton(copy_to_local_button_, "Download", [this] { CopyToLocal(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges, "←");
    MakeTextButton(open_button_, "Open", [this] { OpenSelectedFile(); },
        ButtonRole::Primary, ButtonVariant::AccentEdges);
    MakeTextButton(sync_opened_button_, "Sync Last", [this] { UploadLastOpenedRemoteFile(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges, "↑");
    MakeTextButton(more_button_, "More", [this] { OpenMoreMenu(); }, ButtonRole::Navigation);
    MakeTextButton(copy_error_button_, "Copy Error", [this] {
        if (copy_text_ && copy_text_(error_details_)) {
            pending_error_.clear();
            SetStatus("Error copied to clipboard.");
        } else {
            pending_error_ = ClipboardController::kWriteFailed;
        }
    }, ButtonRole::Cancel, ButtonVariant::AccentEdges, "⧉");

    local_path_input_ = MakePathInput(PanelSide::Local);
    remote_path_input_ = MakePathInput(PanelSide::Remote);

    local_list_component_ = ftxui::Make<PanelComponent>(*this, PanelSide::Local,
        ftxui::Menu(&local_panel_.entry_labels, &local_panel_.selected));
    remote_list_component_ = ftxui::Make<PanelComponent>(*this, PanelSide::Remote,
        ftxui::Menu(&remote_panel_.entry_labels, &remote_panel_.selected));

    ftxui::InputOption operation_option;
    operation_option.multiline = false;
    operation_option.cursor_position = &pending_input_cursor_;
    operation_option.on_enter = [this] { ConfirmPendingOperation(); };
    operation_option.transform = [this](ftxui::InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return state.element | ftxui::bgcolor(theme.modal_background) |
            ftxui::color(theme.modal_text_color);
    };
    operation_input_ = ClipboardController::MakeInput(&pending_input_value_, "name", operation_option);
    auto confirm_option = ftxui::ButtonOption::Simple();
    confirm_option.label = "Confirm";
    confirm_option.on_click = [this] { ConfirmPendingOperation(); };
    confirm_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        std::string label = "Confirm";
        ButtonRole role = ButtonRole::Primary;
        switch (pending_operation_) {
            case PendingOperation::Rename: label = "Rename"; break;
            case PendingOperation::MakeDirectory: label = "Create Folder"; break;
            case PendingOperation::Delete: label = "Delete"; role = ButtonRole::Danger; break;
            case PendingOperation::CopyToRemoteOverwrite:
            case PendingOperation::CopyToLocalOverwrite: label = "Overwrite"; role = ButtonRole::Danger; break;
            case PendingOperation::ClearCache: label = "Clear Cache"; role = ButtonRole::Danger; break;
            default: break;
        }
        return RenderModalFlatButton(theme,
            ButtonSpecFromLabel(label, role, ButtonVariant::AccentEdges), state.focused);
    };
    confirm_button_ = ftxui::Button(confirm_option);
    MakeTextButton(cancel_button_, "Cancel", [this] { CancelPendingOperation(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges);
    popup_close_button_ = MakeFileOperationCloseButton(
        [this] { return theme_; },
        [this] { CancelPendingOperation(); });

    browser_container_ = ftxui::Container::Vertical({
        ftxui::Container::Horizontal({
            refresh_button_,
            ftxui::Maybe(connection_button_, [this] { return !connections_.empty(); }),
        }),
        ftxui::Container::Horizontal({
            local_path_input_,
            remote_path_input_,
        }),
        ftxui::Container::Horizontal({
            local_list_component_,
            remote_list_component_,
        }),
        ftxui::Container::Horizontal({
            open_button_,
            ftxui::Maybe(copy_to_remote_button_, [this] { return bool(remote_provider_); }),
            ftxui::Maybe(copy_to_local_button_, [this] { return bool(remote_provider_); }),
            more_button_,
            ftxui::Maybe(sync_opened_button_, [this] { return last_cached_remote_index_ >= 0; }),
        }),
    });
    popup_container_ = ftxui::Container::Vertical({
        popup_close_button_,
        ftxui::Maybe(operation_input_, [this] { return PendingNeedsInput(); }),
        ftxui::Container::Horizontal({
            ftxui::Maybe(confirm_button_, [this] { return pending_operation_ != PendingOperation::ErrorDetails; }),
            ftxui::Maybe(copy_error_button_, [this] { return pending_operation_ == PendingOperation::ErrorDetails; }),
            cancel_button_,
        }),
    });
    more_menu_ = ftxui::Make<ContextMenuComponent>(
        theme_ ? *theme_ : FallbackTheme(),
        [this](const std::string& action) { ExecuteMoreAction(action); }, true);
    container_ = ftxui::CatchEvent(
        ftxui::Container::Tab({browser_container_, popup_container_, more_menu_}, &layer_index_),
        [this](ftxui::Event event) { return HandleGlobalContentEvent(std::move(event)); });
}

RemoteFilesModalContent::~RemoteFilesModalContent() {
    if (directory_transfer_thread_.joinable()) {
        directory_transfer_thread_.join();
    }
}

void RemoteFilesModalContent::MakeTextButton(
    ftxui::Component& button,
    std::string label,
    std::function<void()> on_click,
    ButtonRole role,
    ButtonVariant variant,
    std::string icon,
    ButtonSize size) {
    ButtonSpec spec = ButtonSpecFromLabel(
        std::move(label),
        role,
        variant,
        size,
        std::move(icon));
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = std::move(on_click);
    option.transform = [this, &button, spec = std::move(spec)](const ftxui::EntryState&) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return RenderModalFlatButton(theme, spec, button->Focused());
    };
    button = ftxui::Button(option);
}

ftxui::Component RemoteFilesModalContent::MakePathInput(PanelSide side) {
    PanelState& panel = Panel(side);
    ftxui::InputOption option;
    option.multiline = false;
    option.cursor_position = &panel.path_cursor;
    option.on_enter = [this, side] {
        if (side == PanelSide::Local) {
            LoadLocalPathFromInput();
        } else {
            LoadRemotePathFromInput();
        }
    };
    option.transform = [this](ftxui::InputState state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return RemoteDialogInputTransform(theme, std::move(state));
    };
    return ClipboardController::MakeInput(&panel.path_input, side == PanelSide::Local ? "local path" : "remote path", option);
}

void RemoteFilesModalContent::Open(
    std::string preferred_connection_id,
    bool connect_immediately) {
    if (IsDirectoryTransferRunning()) {
        return;
    }
    CancelPendingOperation();
    preferred_connection_id_ = std::move(preferred_connection_id);
    ReloadConnections();

    std::filesystem::path start_path;
    if (start_directory_provider_) {
        start_path = start_directory_provider_();
    }
    if (start_path.empty()) {
        start_path = FileManager::CurrentProcessDirectory();
    }

    RemoteConnectionConfig local_config;
    local_config.remote_root = FileManager::PathToUtf8(start_path);
    std::string error;
    if (!local_provider_.Connect(local_config, error)) {
        SetPanelStatus(PanelSide::Local, error, true);
    }
    LoadPanel(PanelSide::Local, FileManager::PathToUtf8(start_path));

    active_panel_ = PanelSide::Local;
    if (local_list_component_) {
        local_list_component_->TakeFocus();
    }
    if (connect_immediately && !connections_.empty()) {
        ConnectRemote();
    }
}

void RemoteFilesModalContent::Close() {
    if (IsDirectoryTransferRunning()) {
        return;
    }
    CancelPendingOperation();
    more_menu_->Close();
    local_panel_.scrollbar_drag.reset();
    remote_panel_.scrollbar_drag.reset();
    local_panel_.entries.clear();
    remote_panel_.entries.clear();
    local_panel_.entry_labels.clear();
    remote_panel_.entry_labels.clear();
    remote_provider_.reset();
    error_details_.clear();
}
