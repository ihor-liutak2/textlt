ftxui::Element RemoteConnectionsModalContent::RenderConnectionsTab() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (connections_.empty()) {
        list_box_ = {0, -1, 0, -1};
        return vbox({
            text(" Saved profiles") | bold | color(theme.modal_accent),
            text(""),
            paragraph(assignment_project_id_.empty()
                ? "No saved profiles. Choose New Profile or import one from More."
                : "No saved profiles. Create a profile in Remote Connections first.") | dim,
        });
    }
    Element profiles = vbox({
        text(" Saved profiles") | bold | color(theme.modal_accent),
        list_component_->Render() | yflex | reflect(list_box_),
    }) | yflex;
    if (GetModalSizePreference().width < 88) {
        return vbox({std::move(profiles), separator() | color(theme.modal_border),
            RenderConnectionDetails()});
    }
    return hbox({
        std::move(profiles) | size(WIDTH, EQUAL, GetModalSizePreference().width * 43 / 100),
        separator() | color(theme.modal_border),
        RenderConnectionDetails() | xflex_grow,
    }) | yflex_grow;
}

ftxui::Element RemoteConnectionsModalContent::RenderConnectionDetails() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    if (selected_connection_ < 0 || selected_connection_ >= static_cast<int>(connections_.size())) {
        return emptyElement();
    }
    const auto& profile = connections_[static_cast<size_t>(selected_connection_)];
    const auto target = ConnectionTargetSummary(profile);
    return vbox({
        paragraph(profile.name.empty() ? "Unnamed profile" : profile.name) | bold | color(theme.modal_accent),
        paragraph(TypeDisplayName(profile.type) + (target.empty() ? "" : "  ·  " + target)),
        profile.type == RemoteConnectionType::Dropbox ? emptyElement()
            : paragraph("Remote root: " + (profile.remote_root.empty() ? "/" : profile.remote_root)) | dim,
    });
}

ftxui::Element RemoteConnectionsModalContent::RenderConnectionList() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const bool assigning = !assignment_project_id_.empty();
    const std::string marked_id = assigning ? preferred_connection_id_
        : (config_store_ ? config_store_->ActiveConnectionId() : std::string{});
    const int width = GetModalSizePreference().width;
    const int list_width = width >= 88 ? width * 43 / 100 : width - 2;
    Elements rows;
    rows.reserve(connections_.size());
    connection_boxes_.assign(connections_.size(), {0, -1, 0, -1});
    for (size_t index = 0; index < connections_.size(); ++index) {
        const auto& profile = connections_[index];
        const bool selected = static_cast<int>(index) == selected_connection_;
        const bool marked = profile.id == marked_id;
        const std::string badge = marked ? (assigning ? " Linked to project " : " Default ") : "";
        const int label_width = std::max(1, list_width - ftxui::string_width(badge) - 4);
        Element row = hbox({
            text(selected ? "> " : "  "),
            text(TrimForDisplay(profile.name.empty() ? "Unnamed profile" : profile.name, label_width)) |
                xflex_shrink,
            filler(),
            text(badge) | (selected ? bold : color(theme.modal_accent)),
        }) | reflect(connection_boxes_[index]);
        if (selected) {
            row |= bgcolor(theme.modal_selected_item_bg) | color(theme.modal_selected_item_fg) | focus;
        }
        rows.push_back(std::move(row));
    }
    return vbox(std::move(rows)) | vscroll_indicator | yframe;
}
