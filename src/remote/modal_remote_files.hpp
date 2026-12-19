#pragma once

#include "editor/clipboard_controller.hpp"

#include <chrono>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/box.hpp"

#include "file_manager.hpp"
#include "context_menu_component.hpp"
#include "modals/modal_interface.hpp"
#include "modals/modal_window.hpp"
#include "notification_manager.hpp"
#include "remote/remote_config_store.hpp"
#include "remote/remote_entry.hpp"
#include "remote/remote_dropbox_provider.hpp"
#include "remote/remote_ftps_provider.hpp"
#include "remote/remote_local_provider.hpp"
#include "remote/remote_provider.hpp"
#include "remote/remote_sftp_provider.hpp"
#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

class RemoteFilesModalContent : public IModalContent {
public:
    using StartDirectoryProvider = std::function<std::filesystem::path()>;
    using OpenLocalFileCallback = std::function<bool(const std::filesystem::path&, std::string&)>;
    using CopyTextCallback = ClipboardController::WriteCallback;
    using NotificationCallback = std::function<void(NotificationType, std::string)>;
    using RequestRedrawCallback = std::function<void()>;

    RemoteFilesModalContent(
        const Theme* theme,
        RemoteConfigStore* config_store,
        FileManager* file_manager,
        StartDirectoryProvider start_directory_provider,
        OpenLocalFileCallback open_local_file,
        CopyTextCallback copy_text,
        NotificationCallback notify,
        RequestRedrawCallback request_redraw = {});
    ~RemoteFilesModalContent() override;

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return container_; }
    bool HasExclusiveInput() const override;
    std::string GetTitle() override { return "Remote Files"; }
    ModalSizePreference GetModalSizePreference() const override;
    ModalFrameStyle GetModalFrameStyle() const override {
        return ModalFrameStyle::TitleInBorder;
    }

    void Open(std::string preferred_connection_id = {}, bool connect_immediately = false);
    void Close();
    bool IsDirectoryTransferRunning() const {
        return directory_transfer_running_.load();
    }

private:
    enum class PanelSide {
        Local,
        Remote,
    };

    enum class PendingOperation {
        None,
        Rename,
        MakeDirectory,
        Delete,
        CopyToRemoteOverwrite,
        CopyToLocalOverwrite,
        ClearCache,
        ErrorDetails,
    };

    class PanelComponent;
    class PanelEntries;

    struct PanelState {
        std::string title;
        std::string path;
        std::string path_input;
        int path_cursor = 0;
        std::vector<RemoteEntry> entries;
        std::vector<std::string> entry_labels;
        ftxui::Box bounds;
        std::vector<ftxui::Box> boxes;
        int selected = 0;
        int scroll_offset = 0;
        int visible_rows = 1;
        int widest_name = 0;
        int name_scroll_offset = 0;
        ftxui::Box scrollbar_box{1, 0, 1, 0};
        ftxui::CapturedMouse scrollbar_drag;
        int scrollbar_grab_column = 0;
        std::string status;
        bool status_is_error = false;
        int last_clicked_entry = -1;
        std::chrono::steady_clock::time_point last_click_time{};
    };

    void MakeTextButton(
        ftxui::Component& button,
        std::string label,
        std::function<void()> on_click,
        ButtonRole role = ButtonRole::Default,
        ButtonVariant variant = ButtonVariant::AccentEdges,
        std::string icon = {},
        ButtonSize size = ButtonSize::Normal);
    ftxui::Component MakePathInput(PanelSide side);
    ftxui::Element RenderPanel(PanelSide side);
    ftxui::Element RenderEntryRow(PanelSide side, size_t index, bool show_details, int name_width);
    ftxui::Element RenderOperationPopup();
    ftxui::Element RenderActions();
    ftxui::Element RenderPathRow(PanelSide side);
    bool HandlePanelEvent(PanelSide side, ftxui::Event event, PanelComponent& component);
    bool HandleScrollbarMouse(PanelSide side, ftxui::Event& event, PanelComponent& component);
    bool HandleGlobalContentEvent(ftxui::Event event);
    int EntryIndexAtMouse(const PanelState& panel, const ftxui::Mouse& mouse) const;

    void ReloadConnections();
    bool EnsureRemoteProvider();
    void ConnectRemote();
    void DisconnectRemote();
    bool LoadPanel(PanelSide side, const std::string& path);
    void LoadLocalPathFromInput();
    void LoadRemotePathFromInput();
    void RefreshAll();
    void RefreshActive();
    void SelectPanel(PanelSide side);
    void SelectEntry(PanelSide side, int index);
    void OpenSelected(PanelSide side);
    void GoParent(PanelSide side);
    void CopyToRemote();
    void CopyToLocal();
    void CopyToRemoteConfirmed(const RemoteEntry& entry, const std::string& remote_target);
    void CopyToLocalConfirmed(const RemoteEntry& entry, const std::string& local_target);
    void StartDirectoryTransfer(
        bool uploading,
        std::string source_path,
        std::string target_path,
        std::string entry_name,
        PanelSide refresh_side,
        std::string refresh_path);
    void ApplyDirectoryTransferCompletion();
    ftxui::Element RenderDirectoryTransferOverlay() const;
    void StartOverwriteConfirmation(PendingOperation operation, const RemoteEntry& entry, const std::string& target_path, const RemoteEntry& remote_entry);
    void CopyActiveToOtherPanel();
    void OpenSelectedFile();
    bool UploadCachedLocalFile(const std::filesystem::path& local_path, std::string& status, std::string& error);
    void UploadLastOpenedRemoteFile();
    void ClearCachedRemoteFiles();
    void CopySelectedPath();
    void OpenMoreMenu();
    void ExecuteMoreAction(const std::string& action);

    void StartRename();
    void StartMakeDirectory();
    void StartDelete();
    void StartOperation(PendingOperation operation, PanelSide side, std::string path);
    void ConfirmPendingOperation();
    void CancelPendingOperation();
    bool PendingNeedsInput() const;
    std::string ConnectionId() const;

    RemoteEntry* SelectedEntry(PanelSide side);
    const RemoteEntry* SelectedEntry(PanelSide side) const;
    PanelState& Panel(PanelSide side);
    const PanelState& Panel(PanelSide side) const;
    IRemoteProvider* Provider(PanelSide side);
    const IRemoteProvider* Provider(PanelSide side) const;

    static std::string EntryTypeLabel(RemoteEntryType type);
    static std::string EntrySizeLabel(const RemoteEntry& entry);
    static std::string TrimForDisplay(const std::string& value, size_t width);
    static bool IsParentEntry(const RemoteEntry& entry);
    static std::string LocalPathKey(const std::filesystem::path& path);
    std::filesystem::path TempDownloadPath(const std::string& name) const;
    void RememberCachedRemoteFile(
        const std::filesystem::path& local_path,
        const RemoteEntry& remote_entry,
        const RemoteConnectionConfig& config);
    void SetStatus(std::string status, bool is_error = false, std::string details = {});
    void Warn(std::string message);
    void SetPanelStatus(PanelSide side, std::string status, bool is_error = false);

    const Theme* theme_ = nullptr;
    RemoteConfigStore* config_store_ = nullptr;
    FileManager* file_manager_ = nullptr;
    StartDirectoryProvider start_directory_provider_;
    OpenLocalFileCallback open_local_file_;
    CopyTextCallback copy_text_;
    NotificationCallback notify_;
    RequestRedrawCallback request_redraw_;

    RemoteLocalProvider local_provider_;
    std::unique_ptr<IRemoteProvider> remote_provider_;
    std::vector<RemoteConnectionConfig> connections_;
    int selected_connection_ = 0;
    std::string preferred_connection_id_;

    PanelState local_panel_;
    PanelState remote_panel_;
    PanelSide active_panel_ = PanelSide::Local;

    PendingOperation pending_operation_ = PendingOperation::None;
    PanelSide pending_panel_ = PanelSide::Local;
    std::string pending_path_;
    std::string pending_connection_id_;
    std::string pending_error_;
    std::string pending_input_label_;
    std::string pending_input_value_;
    int pending_input_cursor_ = 0;
    RemoteEntry pending_copy_entry_;
    std::string pending_source_details_;
    std::string pending_target_details_;

    struct CachedRemoteFile {
        std::filesystem::path local_path;
        std::string remote_path;
        std::string remote_name;
        RemoteConnectionConfig connection;
    };

    std::vector<CachedRemoteFile> cached_remote_files_;
    int last_cached_remote_index_ = -1;

    std::string error_details_;

    struct DirectoryTransferResult {
        bool uploading = false;
        bool success = false;
        std::string entry_name;
        std::string refresh_path;
        PanelSide refresh_side = PanelSide::Local;
        std::string error;
    };

    std::thread directory_transfer_thread_;
    std::mutex directory_transfer_mutex_;
    DirectoryTransferResult directory_transfer_result_;
    bool directory_transfer_completed_ = false;
    std::atomic<bool> directory_transfer_running_{false};
    bool directory_transfer_uploading_ = false;
    std::chrono::steady_clock::time_point directory_transfer_started_{};

    ftxui::Component refresh_button_;
    ftxui::Component connection_button_;
    ftxui::Component copy_to_remote_button_;
    ftxui::Component copy_to_local_button_;
    ftxui::Component open_button_;
    ftxui::Component sync_opened_button_;
    ftxui::Component more_button_;
    ftxui::Component copy_error_button_;
    ftxui::Component local_path_input_;
    ftxui::Component remote_path_input_;
    ftxui::Component local_list_component_;
    ftxui::Component remote_list_component_;
    ftxui::Component operation_input_;
    ftxui::Component confirm_button_;
    ftxui::Component cancel_button_;
    ftxui::Component popup_close_button_;
    ftxui::Component popup_container_;
    ftxui::Component browser_container_;
    std::shared_ptr<ContextMenuComponent> more_menu_;
    ftxui::Box body_box_;
    ftxui::Box more_button_box_;
    int layer_index_ = 0;
    ftxui::Component container_;
};

class RemoteFilesModal {
public:
    using StartDirectoryProvider = RemoteFilesModalContent::StartDirectoryProvider;
    using OpenLocalFileCallback = RemoteFilesModalContent::OpenLocalFileCallback;
    using CopyTextCallback = RemoteFilesModalContent::CopyTextCallback;
    using NotificationCallback = RemoteFilesModalContent::NotificationCallback;
    using RequestRedrawCallback = RemoteFilesModalContent::RequestRedrawCallback;

    RemoteFilesModal(
        const Theme* theme,
        RemoteConfigStore* config_store,
        FileManager* file_manager,
        StartDirectoryProvider start_directory_provider,
        OpenLocalFileCallback open_local_file,
        CopyTextCallback copy_text,
        NotificationCallback notify = {},
        RequestRedrawCallback request_redraw = {});

    ftxui::Component View() const;
    void Open();
    void OpenForConnection(const std::string& connection_id, bool connect_immediately = false);
    void Close();
    bool IsOpen() const;
    bool OnEvent(ftxui::Event event);

private:
    bool open_ = false;
    const Theme* theme_ = nullptr;
    std::shared_ptr<RemoteFilesModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
};

} // namespace textlt
