#pragma once

#include "editor/clipboard_controller.hpp"
#include "context_menu_component.hpp"
#include "notification_manager.hpp"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/box.hpp"

#include "modals/modal_interface.hpp"
#include "modals/modal_window.hpp"
#include "remote/remote_config_store.hpp"
#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

struct InputSelection;

class RemoteConnectionsModalContent : public IModalContent {
public:
    using CloseCallback = std::function<void()>;
    using NotificationCallback = std::function<void(NotificationType, std::string)>;
    using WriteClipboardCallback = ClipboardController::WriteCallback;
    using ReadClipboardCallback = ClipboardController::ReadCallback;
    using AssignProjectCallback = std::function<bool(
        const std::string& project_id,
        const std::string& connection_id,
        std::string& error)>;
    using DeleteGuardCallback = std::function<bool(
        const std::string& connection_id,
        std::string& error)>;

    RemoteConnectionsModalContent(
        const Theme* theme,
        RemoteConfigStore* config_store,
        WriteClipboardCallback write_clipboard,
        ReadClipboardCallback read_clipboard,
        AssignProjectCallback assign_project,
        DeleteGuardCallback can_delete,
        CloseCallback on_close,
        NotificationCallback notify);

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return container_; }
    std::string GetTitle() override { return "Remote Connections"; }
    ModalSizePreference GetModalSizePreference() const override;
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    bool HasExclusiveInput() const override { return overlay_layer_ != MainLayer; }

    void Open();
    void OpenForProject(
        std::string project_id,
        std::string project_name,
        std::string current_connection_id);
    void OpenForEdit(std::string connection_id);
    void Close();
    bool Reload();
    void RequestClose();

private:
    enum OverlayLayer { MainLayer, PopupLayer, MoreLayer };
    enum class Popup { None, Provider, Help, Copy, Delete, Diagnostics, Discard };

    enum class MainTab {
        Connections,
        Sftp,
        Ftps,
        Dropbox,
    };

    ftxui::Component MakeTextButton(
        std::string label,
        std::function<void()> on_click,
        ButtonRole role = ButtonRole::Default,
        ButtonVariant variant = ButtonVariant::AccentEdges,
        std::string icon = {},
        ButtonSize size = ButtonSize::Normal);
    ftxui::Element RenderCurrentTab();
    ftxui::Element RenderConnectionsTab();
    ftxui::Element RenderSftpTab();
    ftxui::Element RenderFtpsTab();
    ftxui::Element RenderDropboxTab();
    ftxui::Element RenderConnectionList();
    ftxui::Element RenderConnectionDetails();
    ftxui::Element RenderHelpOverlay();
    ftxui::Element RenderPopup();
    ftxui::Element RenderActions();
    ftxui::Element RenderField(const std::string& label, const ftxui::Component& input,
        const ftxui::Component& action = {});
    ftxui::Element RenderFieldGrid(const std::vector<std::pair<std::string, ftxui::Component>>& fields);
    bool HandleListEvent(ftxui::Event event);
    int EntryIndexAtMouse(const ftxui::Mouse& mouse) const;

    RemoteConnectionType CurrentType() const;
    void ApplyTypeDefaults(RemoteConnectionType type);
    void ResetFormForType(RemoteConnectionType type);
    void ResetInputSelections();
    void AddConnectionOfType(RemoteConnectionType type);
    void LoadSelectedIntoForm();
    void SaveFormToSelected();
    void EditSelected();
    void DeleteSelected();
    void ConfirmDelete();
    void TestSelected();
    void SetSelectedActive();
    void AssignSelectedToProject();
    bool SaveCloudAccessToken(bool announce = true);
    void OpenHelp();
    void CopyActionMessage();
    void OpenCopyConnection();
    void CopyConnection();
    void PasteConnection();
    void RebuildFooterActions();
    void ReloadSshConfigHosts();
    void SyncSshConfigHostSelection();
    void SelectSshConfigHostValue(const std::string& host);
    void OpenMoreMenu();
    void ExecuteMoreAction(const std::string& action);
    bool HandleOverlayEvent(ftxui::Event event);
    void OpenPopup(Popup popup, const ftxui::Component& origin);
    void ClosePopup(bool restore_focus = true);
    void BackToProfiles();
    void RequestLeaveEditor(bool close_window);
    std::vector<std::string> FormValues() const;
    std::vector<ftxui::Component> GetVisibleInputs();
    int FindFocusedInputIndex(const std::vector<ftxui::Component>& inputs);
    void SelectConnection(int index);
    RemoteConnectionConfig FormConfig() const;
    void Notify(NotificationType type, std::string message);
    void InvalidField(std::string field, std::string message, const ftxui::Component& input);
    void RecordTest(const RemoteConnectionConfig& config, bool success, std::string details);
    std::string SuggestedTokenFile(RemoteConnectionType type) const;
    MainTab TabForType(RemoteConnectionType type) const;
    RemoteConnectionConfig SelectedConnectionConfig() const;
    RemoteConnectionConfig ActionConfig() const;

    const Theme* theme_ = nullptr;
    RemoteConfigStore* config_store_ = nullptr;
    WriteClipboardCallback write_clipboard_;
    ReadClipboardCallback read_clipboard_;
    size_t paste_request_ = 0;
    AssignProjectCallback assign_project_;
    DeleteGuardCallback can_delete_;
    CloseCallback on_close_;
    NotificationCallback notify_;

    std::vector<RemoteConnectionConfig> connections_;
    int selected_connection_ = 0;
    std::vector<ftxui::Box> connection_boxes_;
    MainTab selected_tab_ = MainTab::Connections;
    std::string assignment_project_id_;
    std::string assignment_project_name_;
    std::string preferred_connection_id_;

    std::string id_value_;
    std::string name_value_;
    std::string type_value_ = "sftp";
    std::string host_value_;
    std::string port_value_ = "22";
    std::string user_value_;
    std::string password_value_;
    bool password_masked_ = true;
    bool dropbox_secrets_masked_ = true;
    std::string remote_root_value_ = "/";
    std::string auth_mode_value_ = "auto";
    std::string identity_file_value_;
    std::string key_passphrase_value_;
    std::string known_hosts_file_value_;
    std::string ssh_config_host_value_;
    std::string token_file_value_;
    std::string app_key_value_;
    std::string app_secret_value_;
    std::string access_token_value_;
    std::string refresh_token_value_;
    std::string ftps_tls_mode_value_ = "explicit";
    bool ftps_passive_value_ = true;

    int name_cursor_ = 0;
    int host_cursor_ = 0;
    int port_cursor_ = 0;
    int user_cursor_ = 0;
    int password_cursor_ = 0;
    int remote_root_cursor_ = 0;
    int app_key_cursor_ = 0;
    int app_secret_cursor_ = 0;
    int access_token_cursor_ = 0;
    int refresh_token_cursor_ = 0;
    int ftps_tls_mode_cursor_ = 0;
    std::vector<std::shared_ptr<InputSelection>> input_selections_;

    std::string invalid_field_;
    std::string field_error_;
    std::string test_summary_;
    std::string test_details_;
    std::vector<std::string> original_form_;
    bool editing_existing_ = false;
    bool discard_closes_window_ = false;
    bool include_secrets_ = false;
    Popup popup_ = Popup::None;
    std::string popup_profile_id_;
    ftxui::Component popup_origin_;
    ftxui::Box body_box_;
    ftxui::Box more_box_;
    ftxui::Box list_box_{0, -1, 0, -1};

    ftxui::Component list_component_;
    ftxui::Component name_input_;
    ftxui::Component host_input_;
    ftxui::Component port_input_;
    ftxui::Component user_input_;
    ftxui::Component password_input_;
    ftxui::Component toggle_password_button_;
    ftxui::Component remote_root_input_;
    std::vector<std::string> ssh_config_hosts_;
    int selected_ssh_config_host_ = 0;
    ftxui::Component ssh_config_host_menu_;
    ftxui::Component app_key_input_;
    ftxui::Component app_secret_input_;
    ftxui::Component access_token_input_;
    ftxui::Component refresh_token_input_;
    ftxui::Component ftps_tls_mode_input_;
    ftxui::Component ftps_passive_checkbox_;
    ftxui::Component new_button_;
    ftxui::Component save_button_;
    ftxui::Component test_button_;
    ftxui::Component set_active_button_;
    ftxui::Component assign_project_button_;
    ftxui::Component save_token_button_;
    ftxui::Component edit_button_;
    ftxui::Component sftp_button_, ftps_button_, dropbox_button_;
    ftxui::Component back_button_, more_button_;
    ftxui::Component copy_message_button_;
    ftxui::Component help_button_;
    ftxui::Component popup_close_button_, confirm_delete_button_, discard_button_;
    ftxui::Component include_secrets_checkbox_, confirm_copy_button_, cancel_copy_button_;
    int overlay_layer_ = MainLayer;
    std::shared_ptr<ContextMenuComponent> more_menu_;
    ftxui::Component footer_actions_container_;
    ftxui::Component container_;
};

class RemoteConnectionsModal {
public:
    using WriteClipboardCallback = RemoteConnectionsModalContent::WriteClipboardCallback;
    using ReadClipboardCallback = RemoteConnectionsModalContent::ReadClipboardCallback;
    using AssignProjectCallback = RemoteConnectionsModalContent::AssignProjectCallback;
    using DeleteGuardCallback = RemoteConnectionsModalContent::DeleteGuardCallback;
    using NotificationCallback = RemoteConnectionsModalContent::NotificationCallback;

    RemoteConnectionsModal(
        const Theme* theme,
        RemoteConfigStore* config_store,
        WriteClipboardCallback write_clipboard,
        ReadClipboardCallback read_clipboard,
        AssignProjectCallback assign_project = {},
        DeleteGuardCallback can_delete = {},
        NotificationCallback notify = {});

    ftxui::Component View() const;
    void Open();
    void OpenForProject(
        const std::string& project_id,
        const std::string& project_name,
        const std::string& current_connection_id);
    void OpenForEdit(const std::string& connection_id);
    void Close();
    bool IsOpen() const;
    bool OnEvent(ftxui::Event event);

private:
    bool open_ = false;
    const Theme* theme_ = nullptr;
    std::shared_ptr<RemoteConnectionsModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
};

} // namespace textlt
