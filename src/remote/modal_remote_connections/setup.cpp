RemoteConnectionsModalContent::RemoteConnectionsModalContent(
    const Theme* theme,
    RemoteConfigStore* config_store,
    WriteClipboardCallback write_clipboard,
    ReadClipboardCallback read_clipboard,
    AssignProjectCallback assign_project,
    DeleteGuardCallback can_delete,
    CloseCallback on_close,
    NotificationCallback notify)
    : theme_(theme),
      config_store_(config_store),
      write_clipboard_(std::move(write_clipboard)),
      read_clipboard_(std::move(read_clipboard)),
      assign_project_(std::move(assign_project)),
      can_delete_(std::move(can_delete)),
      on_close_(std::move(on_close)),
      notify_(std::move(notify)) {
    const auto make_input = [this](std::string& value, int& cursor, std::string placeholder,
                                   std::optional<MainTab> tab = std::nullopt,
                                   bool* password_masked = nullptr) {
        ftxui::InputOption option;
        option.multiline = false;
        if (password_masked) option.password = password_masked;
        option.transform = [this, password_masked](ftxui::InputState state) {
            const Theme& theme = theme_ ? *theme_ : FallbackTheme();
            if (password_masked && *password_masked && !state.is_placeholder) {
                using namespace ftxui;
                state.element = hbox({
                    text("●●●●●●●●"),
                    state.focused ? text(" ") | focusCursorBarBlinking : emptyElement(),
                });
            }
            return RemoteDialogInputTransform(theme, std::move(state));
        };
        auto selection = std::make_shared<InputSelection>();
        input_selections_.push_back(selection);
        return ftxui::Maybe(MakeSelectableInput(value, cursor, std::move(placeholder),
            std::move(option), std::move(selection)), [this, tab] {
                return selected_tab_ != MainTab::Connections && (!tab || selected_tab_ == *tab);
            });
    };

    name_input_ = make_input(name_value_, name_cursor_, "connection name");
    remote_root_input_ = make_input(remote_root_value_, remote_root_cursor_, "/remote/path");
    host_input_ = make_input(host_value_, host_cursor_, "host", MainTab::Ftps);
    port_input_ = make_input(port_value_, port_cursor_, "22", MainTab::Ftps);
    user_input_ = make_input(user_value_, user_cursor_, "user", MainTab::Ftps);
    password_input_ = make_input(
        password_value_, password_cursor_, "password", MainTab::Ftps, &password_masked_);
    ftxui::ButtonOption toggle_password_option = ftxui::ButtonOption::Simple();
    toggle_password_option.on_click = [this] { password_masked_ = !password_masked_; };
    toggle_password_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        const auto spec = ButtonSpecFromLabel(password_masked_ ? "Show" : "Hide",
            ButtonRole::Utility, ButtonVariant::Minimal, ButtonSize::Compact);
        return RenderModalFlatButton(theme, spec, state.focused || state.active);
    };
    toggle_password_button_ = ftxui::Maybe(ftxui::Button(toggle_password_option),
        [this] { return selected_tab_ == MainTab::Ftps; });
    ftps_tls_mode_input_ = make_input(
        ftps_tls_mode_value_, ftps_tls_mode_cursor_, "explicit / implicit", MainTab::Ftps);
    ftxui::MenuOption ssh_host_option = ftxui::MenuOption::Vertical();
    ssh_host_option.on_change = [this] { SyncSshConfigHostSelection(); };
    ssh_host_option.entries_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        ftxui::Element row = ftxui::text(" " + state.label);
        if (state.focused || state.active) {
            return row |
                ftxui::bgcolor(theme.modal_selected_item_bg) |
                ftxui::color(theme.modal_selected_item_fg) |
                ftxui::bold;
        }
        return row | ftxui::color(theme.modal_text_color);
    };
    ssh_config_host_menu_ = ftxui::Maybe(ftxui::Menu(
        &ssh_config_hosts_, &selected_ssh_config_host_, ssh_host_option),
        [this] { return selected_tab_ == MainTab::Sftp && !ssh_config_hosts_.empty(); });

    app_key_input_ = make_input(
        app_key_value_, app_key_cursor_, "Dropbox app key", MainTab::Dropbox);
    app_secret_input_ = make_input(
        app_secret_value_, app_secret_cursor_, "Dropbox app secret", MainTab::Dropbox, &dropbox_secrets_masked_);
    access_token_input_ = make_input(
        access_token_value_, access_token_cursor_, "paste access token", MainTab::Dropbox, &dropbox_secrets_masked_);
    refresh_token_input_ = make_input(
        refresh_token_value_, refresh_token_cursor_, "paste refresh token", MainTab::Dropbox, &dropbox_secrets_masked_);

    ftxui::CheckboxOption checkbox_option = ftxui::CheckboxOption::Simple();
    checkbox_option.transform = [this](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        ftxui::Element item = ftxui::text(
            std::string(state.state ? "[X] " : "[ ] ") + state.label);
        if (state.focused || state.active) {
            return item |
                ftxui::bgcolor(theme.modal_selected_item_bg) |
                ftxui::color(theme.modal_selected_item_fg);
        }
        return item | ftxui::color(theme.modal_text_color);
    };
    ftps_passive_checkbox_ = ftxui::Maybe(ftxui::Checkbox(
        "Passive mode", &ftps_passive_value_, checkbox_option),
        [this] { return selected_tab_ == MainTab::Ftps; });

    new_button_ = MakeTextButton("New Profile", [this] {
        OpenPopup(Popup::Provider, new_button_);
    }, ButtonRole::Utility, ButtonVariant::AccentEdges, "+");
    back_button_ = MakeTextButton("Back", [this] { RequestLeaveEditor(false); }, ButtonRole::Navigation);
    more_button_ = MakeTextButton("More", [this] { OpenMoreMenu(); }, ButtonRole::Navigation);
    save_button_ = MakeTextButton("Save", [this] { SaveFormToSelected(); },
        ButtonRole::Primary, ButtonVariant::AccentEdges);
    test_button_ = MakeTextButton("Test", [this] { TestSelected(); },
        ButtonRole::Cancel, ButtonVariant::AccentEdges, "▶");
    set_active_button_ = MakeTextButton("Set Default", [this] { SetSelectedActive(); },
        ButtonRole::Primary, ButtonVariant::AccentEdges);
    assign_project_button_ = MakeTextButton("Assign to Project", [this] { AssignSelectedToProject(); },
        ButtonRole::Success, ButtonVariant::AccentEdges);
    save_token_button_ = MakeTextButton("Save Token", [this] { SaveCloudAccessToken(); },
        ButtonRole::Primary, ButtonVariant::AccentEdges);
    edit_button_ = MakeTextButton("Edit", [this] { EditSelected(); },
        ButtonRole::Primary, ButtonVariant::AccentEdges);
    copy_message_button_ = MakeTextButton("Copy Diagnostics", [this] { CopyActionMessage(); },
        ButtonRole::Utility, ButtonVariant::AccentEdges, "⧉");
    help_button_ = MakeTextButton("Help", [this] { OpenHelp(); },
        ButtonRole::Utility, ButtonVariant::AccentEdges, "i");

    list_component_ = ftxui::CatchEvent(
        ftxui::Renderer([this](bool) { return RenderConnectionList(); }),
        [this](ftxui::Event event) { return HandleListEvent(std::move(event)); });

    ftxui::Components editor_fields;
    editor_fields.push_back(name_input_);
    editor_fields.push_back(host_input_);
    editor_fields.push_back(port_input_);
    editor_fields.push_back(user_input_);
    editor_fields.push_back(password_input_);
    editor_fields.push_back(toggle_password_button_);
    editor_fields.push_back(remote_root_input_);
    editor_fields.push_back(ssh_config_host_menu_);
    editor_fields.push_back(app_key_input_);
    editor_fields.push_back(app_secret_input_);
    editor_fields.push_back(access_token_input_);
    editor_fields.push_back(refresh_token_input_);
    editor_fields.push_back(ftps_tls_mode_input_);
    editor_fields.push_back(ftps_passive_checkbox_);

    footer_actions_container_ = ftxui::Container::Horizontal({});
    RebuildFooterActions();

    ftxui::Components main_children;
    main_children.push_back(ftxui::Maybe(list_component_, [this] {
        return selected_tab_ == MainTab::Connections;
    }));
    main_children.push_back(ftxui::Container::Vertical(editor_fields));
    main_children.push_back(footer_actions_container_);
    auto main_container = ftxui::Container::Vertical(main_children);
    main_container = ftxui::CatchEvent(main_container, [this](ftxui::Event event) {
        if (selected_tab_ != MainTab::Connections && event == ftxui::Event::Escape) {
            RequestLeaveEditor(false);
            return true;
        }
        if (selected_tab_ == MainTab::Sftp && ssh_config_host_menu_ &&
            ssh_config_host_menu_->Focused() &&
            (event == ftxui::Event::ArrowDown || event == ftxui::Event::ArrowUp)) {
            return false;
        }
        if (event == ftxui::Event::ArrowDown || event == ftxui::Event::ArrowUp ||
            event == ftxui::Event::Tab || event == ftxui::Event::TabReverse) {
            auto inputs = GetVisibleInputs();
            if (inputs.empty()) {
                return false;
            }
            int focused = FindFocusedInputIndex(inputs);
            if (focused < 0 && event != ftxui::Event::Tab && event != ftxui::Event::TabReverse) {
                return false;
            }
            if (focused < 0) {
                if (event == ftxui::Event::TabReverse && footer_actions_container_->Focused()) {
                    inputs.back()->TakeFocus();
                    return true;
                }
                return false;
            }
            if (event == ftxui::Event::Tab && focused + 1 == static_cast<int>(inputs.size())) {
                save_button_->TakeFocus();
                return true;
            }
            if (event == ftxui::Event::ArrowDown || event == ftxui::Event::Tab) {
                int next = (focused + 1) % static_cast<int>(inputs.size());
                inputs[next]->TakeFocus();
            } else {
                int prev = (focused <= 0)
                    ? static_cast<int>(inputs.size()) - 1
                    : focused - 1;
                inputs[prev]->TakeFocus();
            }
            return true;
        }
        return false;
    });

    popup_close_button_ = MakeFileOperationCloseButton(
        [this] { return theme_; }, [this] { ClosePopup(); });
    include_secrets_checkbox_ = ftxui::Checkbox("Include secrets", &include_secrets_, checkbox_option);
    confirm_copy_button_ = MakeTextButton("Copy JSON", [this] { CopyConnection(); },
        ButtonRole::Primary);
    cancel_copy_button_ = MakeTextButton("Cancel", [this] { ClosePopup(); },
        ButtonRole::Cancel);
    confirm_delete_button_ = MakeTextButton("Delete Profile", [this] { ConfirmDelete(); }, ButtonRole::Danger);
    discard_button_ = MakeTextButton("Discard", [this] {
        const bool close_window = discard_closes_window_;
        ClosePopup(false);
        if (close_window && on_close_) on_close_();
        else BackToProfiles();
    }, ButtonRole::Danger);
    sftp_button_ = MakeTextButton("SFTP", [this] { AddConnectionOfType(RemoteConnectionType::Sftp); });
    ftps_button_ = MakeTextButton("FTPS", [this] { AddConnectionOfType(RemoteConnectionType::Ftps); });
    dropbox_button_ = MakeTextButton("Dropbox", [this] { AddConnectionOfType(RemoteConnectionType::Dropbox); });
    const auto only = [this](ftxui::Component component, Popup popup) {
        return ftxui::Maybe(std::move(component), [this, popup] { return popup_ == popup; });
    };
    auto popup_container = ftxui::Container::Vertical({
        popup_close_button_,
        only(include_secrets_checkbox_, Popup::Copy),
        ftxui::Container::Horizontal({
            only(sftp_button_, Popup::Provider), only(ftps_button_, Popup::Provider),
            only(dropbox_button_, Popup::Provider), only(confirm_copy_button_, Popup::Copy),
            only(confirm_delete_button_, Popup::Delete), only(discard_button_, Popup::Discard),
            only(copy_message_button_, Popup::Diagnostics),
            ftxui::Maybe(cancel_copy_button_, [this] { return popup_ != Popup::Help; }),
        }),
    });
    more_menu_ = ftxui::Make<ContextMenuComponent>(theme_ ? *theme_ : FallbackTheme(),
        [this](const std::string& action) { ExecuteMoreAction(action); }, true);
    container_ = ftxui::CatchEvent(
        ftxui::Container::Tab({main_container, popup_container, more_menu_}, &overlay_layer_),
        [this](ftxui::Event event) { return HandleOverlayEvent(std::move(event)); });
}

ftxui::Component RemoteConnectionsModalContent::MakeTextButton(
    std::string label,
    std::function<void()> on_click,
    ButtonRole role,
    ButtonVariant variant,
    std::string icon,
    ButtonSize size) {
    ButtonSpec spec;
    spec.caption = std::move(label);
    spec.role = role;
    spec.variant = variant;
    spec.size = size;
    spec.icon = std::move(icon);
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = std::move(on_click);
    option.transform = [this, spec = std::move(spec)](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return RenderModalFlatButton(theme, spec, state.focused || state.active);
    };
    return ftxui::Button(option);
}

void RemoteConnectionsModalContent::Open() {
    assignment_project_id_.clear();
    assignment_project_name_.clear();
    preferred_connection_id_.clear();
    id_value_.clear();
    selected_tab_ = MainTab::Connections;
    RebuildFooterActions();
    ReloadSshConfigHosts();
    Reload();
    if (list_component_) {
        list_component_->TakeFocus();
    }
}

void RemoteConnectionsModalContent::OpenForProject(
    std::string project_id,
    std::string project_name,
    std::string current_connection_id) {
    assignment_project_id_ = std::move(project_id);
    assignment_project_name_ = std::move(project_name);
    preferred_connection_id_ = std::move(current_connection_id);
    selected_connection_ = 0;
    id_value_.clear();
    selected_tab_ = MainTab::Connections;
    RebuildFooterActions();
    ReloadSshConfigHosts();
    Reload();
    if (list_component_) {
        list_component_->TakeFocus();
    }
}

void RemoteConnectionsModalContent::OpenForEdit(std::string connection_id) {
    assignment_project_id_.clear();
    assignment_project_name_.clear();
    preferred_connection_id_ = std::move(connection_id);
    id_value_.clear();
    selected_tab_ = MainTab::Connections;
    RebuildFooterActions();
    ReloadSshConfigHosts();
    if (!Reload()) {
        list_component_->TakeFocus();
        return;
    }
    if (SelectedConnectionConfig().id == preferred_connection_id_ && !preferred_connection_id_.empty()) {
        EditSelected();
    } else {
        Notify(NotificationType::Warning, "The requested profile no longer exists.");
        list_component_->TakeFocus();
    }
}

void RemoteConnectionsModalContent::Close() {
    ++paste_request_;
    more_menu_->Close();
    ClosePopup(false);
    ResetFormForType(RemoteConnectionType::Sftp);
    id_value_.clear();
    original_form_.clear();
    test_summary_.clear();
    test_details_.clear();
    assignment_project_id_.clear();
    assignment_project_name_.clear();
    preferred_connection_id_.clear();
}

bool RemoteConnectionsModalContent::Reload() {
    std::string error;
    if (config_store_) {
        const auto previous = config_store_->Connections();
        const auto previous_default = config_store_->ActiveConnectionId();
        if (!config_store_->Load(error)) {
            config_store_->MutableConnections() = previous;
            config_store_->SetActiveConnectionId(previous_default);
            Notify(NotificationType::Error, "Could not load remote profiles.");
            return false;
        }
    }
    connections_ = config_store_ ? config_store_->Connections() : std::vector<RemoteConnectionConfig>{};
    connection_boxes_.resize(connections_.size());
    if (connections_.empty()) {
        selected_connection_ = 0;
        return true;
    }
    const std::string active_id = config_store_ ? config_store_->ActiveConnectionId() : std::string{};
    const std::string selection_id = assignment_project_id_.empty() && preferred_connection_id_.empty()
        ? active_id : preferred_connection_id_;
    if (!selection_id.empty()) {
        for (size_t index = 0; index < connections_.size(); ++index) {
            if (connections_[index].id == selection_id) {
                selected_connection_ = static_cast<int>(index);
                break;
            }
        }
    }
    selected_connection_ = std::clamp(selected_connection_, 0, static_cast<int>(connections_.size()) - 1);
    return true;
}
