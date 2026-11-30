ftxui::Element RemoteConnectionsModalContent::RenderDropboxTab() {
    return RenderFieldGrid({
        {"Name", name_input_},
        {"Remote root", remote_root_input_},
        {"App key", app_key_input_},
        {"App secret", app_secret_input_},
        {"Access token", access_token_input_},
        {"Refresh token", refresh_token_input_},
    });
}
