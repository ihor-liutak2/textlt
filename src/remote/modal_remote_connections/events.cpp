bool RemoteConnectionsModalContent::HandleListEvent(ftxui::Event event) {
    if (event.is_mouse() && !list_box_.Contain(event.mouse().x, event.mouse().y)) return false;
    if (event == ftxui::Event::ArrowDown ||
        (event.is_mouse() && event.mouse().button == ftxui::Mouse::WheelDown)) {
        SelectConnection(selected_connection_ + 1);
        return true;
    }
    if (event == ftxui::Event::ArrowUp ||
        (event.is_mouse() && event.mouse().button == ftxui::Mouse::WheelUp)) {
        SelectConnection(selected_connection_ - 1);
        return true;
    }
    if (event.is_mouse() &&
        event.mouse().button == ftxui::Mouse::Left &&
        event.mouse().motion == ftxui::Mouse::Pressed) {
        const int index = EntryIndexAtMouse(event.mouse());
        if (index >= 0) {
            SelectConnection(index);
            list_component_->TakeFocus();
            return true;
        }
    }
    return false;
}

int RemoteConnectionsModalContent::EntryIndexAtMouse(const ftxui::Mouse& mouse) const {
    for (size_t index = 0; index < connection_boxes_.size(); ++index) {
        if (connection_boxes_[index].Contain(mouse.x, mouse.y)) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool RemoteConnectionsModalContent::HandleOverlayEvent(ftxui::Event event) {
    if (overlay_layer_ == MoreLayer) {
        more_menu_->OnEvent(std::move(event));
        if (!more_menu_->IsOpen() && overlay_layer_ == MoreLayer) {
            overlay_layer_ = MainLayer;
            more_button_->TakeFocus();
        }
        return true;
    }
    if (overlay_layer_ == PopupLayer && event == ftxui::Event::Escape) {
        ClosePopup();
        return true;
    }
    return false;
}

void RemoteConnectionsModalContent::OpenPopup(Popup popup, const ftxui::Component& origin) {
    ++paste_request_;
    include_secrets_ = false;
    popup_ = popup;
    popup_origin_ = origin;
    overlay_layer_ = PopupLayer;
    switch (popup_) {
        case Popup::Provider: sftp_button_->TakeFocus(); break;
        case Popup::Copy: confirm_copy_button_->TakeFocus(); break;
        case Popup::Delete:
        case Popup::Discard: cancel_copy_button_->TakeFocus(); break;
        case Popup::Diagnostics: copy_message_button_->TakeFocus(); break;
        default: popup_close_button_->TakeFocus(); break;
    }
}

void RemoteConnectionsModalContent::ClosePopup(bool restore_focus) {
    popup_ = Popup::None;
    popup_profile_id_.clear();
    include_secrets_ = false;
    overlay_layer_ = MainLayer;
    auto origin = std::exchange(popup_origin_, {});
    if (restore_focus && origin) origin->TakeFocus();
}

void RemoteConnectionsModalContent::OpenMoreMenu() {
    ++paste_request_;
    const bool has_profile = !SelectedConnectionConfig().id.empty();
    std::vector<ContextMenuComponent::Item> items;
    if (selected_tab_ == MainTab::Connections) {
        items = {
            {"copy", "Copy Profile", has_profile},
            {"import", "Import from Clipboard", bool(read_clipboard_) && config_store_},
            {"delete", "Delete Profile", has_profile},
            {"reload", "Reload Profiles", config_store_ != nullptr},
        };
    }
    items.push_back({"test", "Last Test Result", !test_summary_.empty()});
    const int x = more_box_.x_min - body_box_.x_min;
    const int y = more_box_.y_min - body_box_.y_min - static_cast<int>(items.size()) - 2;
    more_menu_->Open(x, y, std::move(items));
    overlay_layer_ = MoreLayer;
    more_menu_->TakeFocus();
}

void RemoteConnectionsModalContent::ExecuteMoreAction(const std::string& action) {
    overlay_layer_ = MainLayer;
    more_button_->TakeFocus();
    if (action == "copy") OpenCopyConnection();
    else if (action == "import") PasteConnection();
    else if (action == "delete") DeleteSelected();
    else if (action == "reload") {
        ReloadSshConfigHosts();
        if (Reload()) Notify(NotificationType::Success, "Reloaded remote profiles.");
    } else if (action == "test") {
        OpenPopup(Popup::Diagnostics, more_button_);
    }
}

std::vector<std::string> RemoteConnectionsModalContent::FormValues() const {
    return {name_value_, host_value_, port_value_, user_value_, password_value_, remote_root_value_,
        ssh_config_host_value_, app_key_value_, app_secret_value_, access_token_value_,
        refresh_token_value_, ftps_tls_mode_value_, ftps_passive_value_ ? "yes" : "no"};
}

void RemoteConnectionsModalContent::BackToProfiles() {
    ++paste_request_;
    selected_tab_ = MainTab::Connections;
    ResetFormForType(RemoteConnectionType::Sftp);
    id_value_.clear();
    editing_existing_ = false;
    original_form_.clear();
    RebuildFooterActions();
    list_component_->TakeFocus();
}

void RemoteConnectionsModalContent::RequestLeaveEditor(bool close_window) {
    if (selected_tab_ != MainTab::Connections && FormValues() != original_form_) {
        discard_closes_window_ = close_window;
        OpenPopup(Popup::Discard, back_button_);
    } else if (close_window) {
        if (on_close_) on_close_();
    } else {
        BackToProfiles();
    }
}

void RemoteConnectionsModalContent::RequestClose() {
    RequestLeaveEditor(true);
}

std::vector<ftxui::Component> RemoteConnectionsModalContent::GetVisibleInputs() {
    std::vector<ftxui::Component> inputs;
    if (selected_tab_ == MainTab::Connections) {
        return inputs;
    }
    inputs.push_back(name_input_);

    switch (selected_tab_) {
        case MainTab::Connections:
            break;
        case MainTab::Sftp:
            inputs.push_back(remote_root_input_);
            if (!ssh_config_hosts_.empty()) {
                inputs.push_back(ssh_config_host_menu_);
            }
            break;
        case MainTab::Ftps:
            inputs.push_back(host_input_);
            inputs.push_back(port_input_);
            inputs.push_back(user_input_);
            inputs.push_back(password_input_);
            inputs.push_back(toggle_password_button_);
            inputs.push_back(remote_root_input_);
            inputs.push_back(ftps_tls_mode_input_);
            inputs.push_back(ftps_passive_checkbox_);
            break;
        case MainTab::Dropbox:
            inputs.push_back(remote_root_input_);
            inputs.push_back(app_key_input_);
            inputs.push_back(app_secret_input_);
            inputs.push_back(access_token_input_);
            inputs.push_back(refresh_token_input_);
            break;
    }
    return inputs;
}

int RemoteConnectionsModalContent::FindFocusedInputIndex(
    const std::vector<ftxui::Component>& inputs) {
    for (int i = 0; i < static_cast<int>(inputs.size()); ++i) {
        if (inputs[i] && inputs[i]->Focused()) {
            return i;
        }
    }
    return -1;
}
