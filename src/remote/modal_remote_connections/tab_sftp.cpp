ftxui::Element RemoteConnectionsModalContent::RenderSftpTab() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();

    const auto size_pref = GetModalSizePreference();
    Element hosts = ssh_config_hosts_.empty()
        ? paragraph("No concrete Host aliases found in ~/.ssh/config.") | dim
        : ssh_config_host_menu_->Render() | vscroll_indicator | yframe |
            size(HEIGHT, LESS_THAN, std::max(1, size_pref.height - 11));

    return vbox({
        RenderFieldGrid({
            {"Name", name_input_},
            {"Remote root", remote_root_input_},
        }),
        text(" SSH host") | bold | color(theme.modal_accent),
        invalid_field_ == "SSH host" ? paragraph(field_error_) | color(theme.button_danger) : emptyElement(),
        std::move(hosts),
    });
}
