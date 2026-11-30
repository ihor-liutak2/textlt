ModalSizePreference RemoteConnectionsModalContent::GetModalSizePreference() const {
    const auto terminal = ftxui::Terminal::Size();
    return {
        std::min(116, terminal.dimx - (terminal.dimx >= 84 ? 4 : 0)),
        std::min(34, terminal.dimy - (terminal.dimy >= 26 ? 2 : 0)),
    };
}

ftxui::Element RemoteConnectionsModalContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const auto [width, height] = GetModalSizePreference();
    Elements rows;
    if (!assignment_project_id_.empty()) {
        const auto* linked = config_store_ ? config_store_->FindById(preferred_connection_id_) : nullptr;
        rows.push_back(paragraph("Assign a profile to " + assignment_project_name_) |
            bold | color(theme.modal_accent));
        rows.push_back(paragraph("Currently linked: " + (linked ? linked->name : std::string("None"))) | dim);
    } else if (selected_tab_ != MainTab::Connections) {
        rows.push_back(text(" " + std::string(editing_existing_ ? "Edit " : "New ") +
            TypeDisplayName(CurrentType()) + " profile") | bold | color(theme.modal_accent));
    }
    auto content = RenderCurrentTab();
    if (selected_tab_ != MainTab::Connections) content = std::move(content) | yframe;
    rows.push_back(std::move(content) | yflex);
    rows.push_back(RenderActions());
    Element body = vbox(std::move(rows)) | bgcolor(theme.modal_background) |
        color(theme.modal_text_color) | reflect(body_box_);
    if (popup_ != Popup::None) return CenterFileOperationPopup(std::move(body), RenderPopup());
    if (more_menu_->IsOpen()) {
        return dbox({std::move(body), more_menu_->RenderIn({width - 2, height - 2})});
    }
    return body;
}

ftxui::Element RemoteConnectionsModalContent::RenderCurrentTab() {
    switch (selected_tab_) {
        case MainTab::Connections: return RenderConnectionsTab();
        case MainTab::Sftp: return RenderSftpTab();
        case MainTab::Ftps: return RenderFtpsTab();
        case MainTab::Dropbox: return RenderDropboxTab();
    }
    return RenderConnectionsTab();
}

ftxui::Element RemoteConnectionsModalContent::RenderField(
    const std::string& label, const ftxui::Component& input, const ftxui::Component& action) {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    Elements fields{
        hbox({
            text(" " + label + " ") | color(theme.modal_accent) | size(WIDTH, EQUAL, 16),
            input->Render() | bgcolor(RemoteDialogInputBackground(theme, input->Focused())) | xflex,
            action ? action->Render() : emptyElement(),
        }),
    };
    if (invalid_field_ == label) {
        fields.push_back(paragraph(field_error_) | color(theme.button_danger));
    }
    return vbox(std::move(fields));
}

ftxui::Element RemoteConnectionsModalContent::RenderFieldGrid(
    const std::vector<std::pair<std::string, ftxui::Component>>& fields) {
    using namespace ftxui;
    const int width = GetModalSizePreference().width;
    Elements rows;
    for (size_t index = 0; index < fields.size();) {
        const auto& [label, component] = fields[index++];
        Element left = RenderField(label, component);
        if (index < fields.size() && width >= 88) {
            const auto& [right_label, right_component] = fields[index++];
            const int left_width = (width - 4) / 2;
            rows.push_back(hbox({
                std::move(left) | size(WIDTH, EQUAL, left_width),
                text("  "),
                RenderField(right_label, right_component) | xflex,
            }));
        } else {
            rows.push_back(std::move(left));
        }
    }
    return vbox(std::move(rows));
}

ftxui::Element RemoteConnectionsModalContent::RenderActions() {
    using namespace ftxui;
    Elements buttons;
    for (size_t index = 0; index < footer_actions_container_->ChildCount(); ++index) {
        const auto button = footer_actions_container_->ChildAt(index);
        auto element = button->Render();
        if (button == more_button_) element |= reflect(more_box_);
        buttons.push_back(std::move(element));
    }
    return flexbox(std::move(buttons), FlexboxConfig().SetGap(1, 0)) | xflex;
}

ftxui::Element RemoteConnectionsModalContent::RenderPopup() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const int width = std::max(1, std::min(66, GetModalSizePreference().width - 6));
    std::string title;
    Elements rows;
    Elements actions;
    switch (popup_) {
        case Popup::Provider:
            title = "New Profile";
            rows.push_back(paragraph("Choose a provider."));
            actions = {sftp_button_->Render(), ftps_button_->Render(), dropbox_button_->Render()};
            break;
        case Popup::Help:
            title = TypeDisplayName(CurrentType()) + " Help";
            rows.push_back(RenderHelpOverlay());
            break;
        case Popup::Copy: {
            title = "Copy Profile";
            const auto* profile = config_store_ ? config_store_->FindById(popup_profile_id_) : nullptr;
            if (profile) rows.push_back(paragraph(profile->name) | bold);
            rows.push_back(paragraph("By default, the copied JSON does not contain credentials. "
                "Only include secrets if you trust where the clipboard contents will go."));
            rows.push_back(include_secrets_checkbox_->Render());
            actions.push_back(confirm_copy_button_->Render());
            break;
        }
        case Popup::Delete: {
            title = "Delete Profile";
            const auto* profile = config_store_ ? config_store_->FindById(popup_profile_id_) : nullptr;
            if (profile) {
                rows.push_back(paragraph("Delete " + profile->name + "?") | bold);
                if (config_store_->ActiveConnectionId() == profile->id) {
                    rows.push_back(paragraph(connections_.size() > 1
                        ? "Another saved profile will become the default."
                        : "There will no longer be a default profile."));
                }
            }
            rows.push_back(paragraph("This removes the local profile, not any remote files."));
            actions.push_back(confirm_delete_button_->Render());
            break;
        }
        case Popup::Diagnostics:
            title = "Last Test Result";
            rows.push_back(paragraph(test_summary_) | bold);
            rows.push_back(paragraph(test_details_));
            actions.push_back(copy_message_button_->Render());
            break;
        case Popup::Discard:
            title = "Unsaved Profile Changes";
            rows.push_back(paragraph("Discard unsaved changes to this profile?"));
            actions.push_back(discard_button_->Render());
            break;
        case Popup::None:
            break;
    }
    if (popup_ != Popup::Help) {
        actions.push_back(cancel_copy_button_->Render());
        rows.push_back(text(""));
        rows.push_back(flexbox(std::move(actions), FlexboxConfig().SetGap(1, 0)));
    }
    return RenderFileOperationPopup(theme, text(" " + title + " "), popup_close_button_->Render(),
        hbox({text(" "), vbox(std::move(rows)) | size(WIDTH, EQUAL, std::max(1, width - 4)), text(" ")}),
        width, width);
}
