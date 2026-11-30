ftxui::Element RemoteConnectionsModalContent::RenderFtpsTab() {
    using namespace ftxui;
    return vbox({
        RenderFieldGrid({
            {"Name", name_input_},
            {"Host", host_input_},
            {"Port", port_input_},
            {"Username", user_input_},
        }),
        RenderField("Password", password_input_, toggle_password_button_),
        RenderFieldGrid({
            {"Remote root", remote_root_input_},
            {"TLS mode", ftps_tls_mode_input_},
        }),
        ftps_passive_checkbox_->Render(),
    });
}
