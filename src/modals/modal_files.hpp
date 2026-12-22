#pragma once

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/box.hpp"

#include "file_manager.hpp"
#include "context_menu_component.hpp"
#include "modal_interface.hpp"
#include "modal_window.hpp"
#include "notification_manager.hpp"
#include "theme.hpp"
#include "ui_button.hpp"
#include "ui_selectable_input.hpp"

namespace textlt {

enum class FilesModalMode {
    None,
    Open,
    SaveAs,
    ExportSheetCsv,
    Import,
    ImportCsv,
    ImportActions,
    ImportNotesMarkdown,
    SendConnectFile,
    OpenFolder,
    SelectDirectory,
};

class FilesModalContent : public IModalContent {
public:
    using StartDirectoryProvider = std::function<std::filesystem::path()>;
    using FavoriteDirectoriesProvider = std::function<std::vector<std::filesystem::path>()>;
    using FavoriteDirectoryCallback = std::function<bool(
        const std::filesystem::path& directory,
        std::string& error)>;
    using CopyPathCallback = std::function<bool(const std::string& text)>;
    using ConfirmPathCallback = std::function<bool(
        FilesModalMode mode,
        const std::filesystem::path& path,
        std::string& error)>;
    using CloseCallback = std::function<void()>;
    using FilesChangedCallback = std::function<void()>;
    using OperationNotificationCallback =
        std::function<void(NotificationType, std::string)>;

    FilesModalContent(
        const Theme* theme,
        FileManager* file_manager,
        StartDirectoryProvider start_directory_provider,
        FavoriteDirectoriesProvider favorite_directories_provider,
        FavoriteDirectoryCallback on_add_favorite_directory,
        FavoriteDirectoryCallback on_remove_favorite_directory,
        CopyPathCallback on_copy_path,
        ConfirmPathCallback on_confirm_path,
        CloseCallback on_close,
        FilesChangedCallback on_files_changed = {});

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return container_; }
    std::string GetTitle() override;
    ftxui::Element RenderTitle() override;
    ModalSizePreference GetModalSizePreference() const override;
    ModalFrameStyle GetModalFrameStyle() const override {
        return ModalFrameStyle::TitleInBorder;
    }
    std::string GetFooterText() const override { return {}; }

    void SetTheme(const Theme* theme) {
        theme_ = theme;
        context_menu_theme_ = theme ? *theme : FallbackTheme();
    }
    void SetOperationNotificationCallback(OperationNotificationCallback callback) {
        on_operation_notification_ = std::move(callback);
    }
    void Open(FilesModalMode mode,
              const std::filesystem::path& start_path,
              std::string suggested_file_name);
    void Close();
    bool HasOpenContextMenu() const {
        return context_menu_ && context_menu_->IsOpen();
    }

    void Refresh();
    void ConfirmSelected();
    void NavigateUp();
    bool HandleEvent(ftxui::Event event);

private:
    friend class FilesModal;

    enum class PendingFileOperation {
        None,
        CreateDirectoryItem,
        CreateFileItem,
        DeleteItems,
        RenameItem,
        PasteItems,
        CopyAcross,
        MoveAcross,
        ReplaceCsvExport,
    };
    enum class FileSortColumn {
        Name,
        Size,
        Modified,
    };

    ftxui::Component MakeSelectableInput(
        std::string& value, int& cursor, const std::shared_ptr<InputSelection>& selection,
        std::string placeholder, std::function<void()> on_enter);

    ftxui::Component MakeTextButton(
        std::string label,
        std::function<void()> on_click,
        ButtonRole role = ButtonRole::Default,
        ButtonVariant variant = ButtonVariant::AccentEdges,
        std::string icon = {},
        ButtonSize size = ButtonSize::Normal);

    void RebuildComponents();
    std::array<std::filesystem::path, 4> BuiltInDirectories() const;
    void RefreshFavorites();
    void RemoveFavoriteDirectory(const std::filesystem::path& directory);
    void LoadDirectory(const std::filesystem::path& directory, int tab_index = -1);
    void LoadPathFromInput();
    void LoadShortcutDirectory(const std::filesystem::path& directory);
    void AddCurrentDirectoryToFavorites();
    void AddDirectoryToFavorites(const std::filesystem::path& directory);
    void RemoveCurrentDirectoryFromFavorites();
    void CopySelectedPathText();
    void StartCreateDirectoryOperation();
    void StartCreateFileOperation();
    void StartDeleteOperation();
    void StartRenameOperation();
    void StartCopyOperation();
    void StartCutOperation();
    void StartPasteOperation(const std::filesystem::path& target_directory = {});
    void OpenEntryContextMenu(int entry_index, int mouse_x, int mouse_y);
    void ExecuteContextMenuCommand(const std::string& command);
    void StartNameOperation(
        PendingFileOperation operation,
        std::string label,
        std::string default_value,
        std::string message);
    void StartConfirmOperation(PendingFileOperation operation, std::string message);
    void CancelPendingOperation();
    void ConfirmPendingOperation();
    bool HasPendingOperation() const;
    bool PendingOperationNeedsInput() const;
    std::string PendingOperationActionLabel() const;
    std::vector<std::filesystem::path> SelectedOperationPaths(std::string& error) const;
    std::vector<int> SortedSelectedIndices() const;
    void ClearSelectionMarks();
    void ToggleEntrySelection(int index);
    void SelectRangeTo(int index);
    bool IsEntryMarkedSelected(int index) const;
    void MoveSelectionWithRange(int delta);
    void ActivateSelected(bool double_click);
    void SelectEntry(int index);
    void MoveSelection(int delta);
    void ClampSelection();
    void EnsureSelectionVisible();
    void SortEntries();
    void SetSortColumn(FileSortColumn column);
    void SetStatus(std::string message, bool error = false);
    void ConfirmSelected(FilesModalMode mode);
    void ConfirmPath(FilesModalMode mode, const std::filesystem::path& target);
    bool SelectedPath(std::filesystem::path& path, std::string& error) const;
    bool TargetPathForMode(
        FilesModalMode mode, std::filesystem::path& path, std::string& error) const;
    FileFilter FilterForMode() const;
    bool IsParentEntry(const FileEntry& entry) const;
    bool IsFileActionMode() const;
    bool IsSaveLikeMode() const;
    bool HandleEntryMouseEvent(ftxui::Event event);
    bool HandleFavoriteMouseEvent(ftxui::Event event);
    bool IsBackspaceEvent(const ftxui::Event& event) const;
    bool IsEscapeEvent(const ftxui::Event& event) const;
    bool IsShiftArrowUpEvent(const ftxui::Event& event) const;
    bool IsShiftArrowDownEvent(const ftxui::Event& event) const;

    ftxui::Element RenderHeaderRow();
    ftxui::Element RenderPathInput();
    ftxui::Element RenderOperationButtons();
    ftxui::Element RenderEntryList();
    ftxui::Element RenderFileNameInput();
    ftxui::Element RenderSelectionSummary() const;
    ftxui::Element RenderStatusSummary() const;
    ftxui::Element RenderConfirmOverlay();

    std::string ModeTitle() const;
    std::string FooterActionLabel(FilesModalMode mode) const;
    std::string FormatCurrentDirectory() const;
    std::string FormatEntryName(const FileEntry& entry, size_t width) const;
    std::string FormatSize(const FileEntry& entry) const;
    std::string TrimForDisplay(const std::string& text, size_t max_size) const;
    std::string SuggestedFileNameFromPath(const std::filesystem::path& path) const;

    const Theme* theme_ = nullptr;
    FileManager* file_manager_ = nullptr;
    StartDirectoryProvider start_directory_provider_;
    FavoriteDirectoriesProvider favorite_directories_provider_;
    FavoriteDirectoryCallback on_add_favorite_directory_;
    FavoriteDirectoryCallback on_remove_favorite_directory_;
    CopyPathCallback on_copy_path_;
    ConfirmPathCallback on_confirm_path_;
    CloseCallback on_close_;
    FilesChangedCallback on_files_changed_;
    OperationNotificationCallback on_operation_notification_;

    FilesModalMode mode_ = FilesModalMode::None;
    std::filesystem::path current_directory_;
    std::vector<FileEntry> entries_;
    std::vector<std::filesystem::path> favorite_directories_;
    std::vector<ftxui::Box> entry_boxes_;
    std::vector<ftxui::Box> favorite_boxes_;
    std::vector<ftxui::Box> favorite_remove_boxes_;
    struct FolderTab {
        std::filesystem::path path;
        ftxui::Box label, close;
    };
    struct BrowserPanel {
        std::filesystem::path directory;
        std::vector<FileEntry> entries;
        std::vector<FolderTab> tabs;
        std::set<int> marks;
        std::vector<ftxui::Box> boxes;
        ftxui::Box list, scrollbar;
        int selected = 0, offset = 0, anchor = -1, active_tab = 0, first_tab = 0;
        FileSortColumn sort = FileSortColumn::Name;
        bool ascending = true;
    };
    BrowserPanel other_panel_;
    bool split_view_ = false, right_active_ = false;
    ftxui::Box other_panel_box_;
    void ActivateOtherPanel();
    ftxui::Element RenderPanelEntries(const std::vector<FileEntry>& entries, int selected,
        int offset, const std::set<int>& marks, std::vector<ftxui::Box>& boxes,
        ftxui::Box& bounds, ftxui::Box& scrollbar);
    std::vector<FolderTab> tabs_;
    int active_tab_ = 0;
    int first_tab_ = 0, visible_tabs_ = 1, menu_tab_ = 0;
    ftxui::Box previous_tabs_, next_tabs_, list_box_, scrollbar_;
    int scrollbar_grab_row_ = -1;
    bool reveal_tab_ = true;
    ftxui::Element RenderTabs();
    bool HandleBrowserMouse(ftxui::Event event);
    bool HandleTabMouse(ftxui::Event event);
    void CloseTab(int index);
    int selected_entry_ = 0;
    int visible_entry_rows_ = 16;
    int scroll_offset_ = 0;
    std::set<int> selected_indices_;
    int selection_anchor_ = -1;
    std::string path_input_value_;
    int path_input_cursor_ = 0;
    std::shared_ptr<InputSelection> path_input_selection_ = std::make_shared<InputSelection>();
    std::string file_name_input_value_;
    int file_name_input_cursor_ = 0;
    std::shared_ptr<InputSelection> file_name_input_selection_ = std::make_shared<InputSelection>();
    std::string status_ = "Ready.";
    bool status_is_error_ = false;
    PendingFileOperation pending_operation_ = PendingFileOperation::None;
    std::string pending_operation_message_;
    std::string pending_operation_input_label_;
    std::string pending_operation_input_value_;
    int pending_operation_input_cursor_ = 0;
    std::shared_ptr<InputSelection> operation_input_selection_ =
        std::make_shared<InputSelection>();
    std::vector<std::filesystem::path> pending_operation_paths_;
    std::vector<FileEntry> pending_delete_entries_;
    int operation_layer_index_ = 0;
    Theme context_menu_theme_;
    std::shared_ptr<ContextMenuComponent> context_menu_;
    std::filesystem::path context_target_path_;
    bool context_target_is_directory_ = false;
    ftxui::Box content_box_;

    std::chrono::steady_clock::time_point last_entry_click_time_{};
    int last_clicked_entry_ = -1;

    std::array<ftxui::Component, 4> built_in_directory_buttons_;
    std::array<ftxui::Component, 3> sort_buttons_;
    size_t active_builtin_directory_ = built_in_directory_buttons_.size();
    ftxui::Component create_dir_button_;
    ftxui::Component create_file_button_;
    ftxui::Component delete_button_;
    ftxui::Component rename_button_;
    ftxui::Component copy_button_;
    ftxui::Component cut_button_;
    ftxui::Component paste_button_;
    ftxui::Component path_input_;
    ftxui::Component file_name_input_;
    ftxui::Component operation_input_;
    ftxui::Component confirm_yes_button_;
    ftxui::Component confirm_cancel_button_;
    ftxui::Component operation_close_button_;
    ftxui::Component operation_container_;
    ftxui::Component entry_list_component_;
    ftxui::Component sort_header_component_;
    ftxui::Component file_list_component_;
    ftxui::Component container_;
    FileSortColumn sort_column_ = FileSortColumn::Name;
    bool sort_ascending_ = true;
};

class FilesModal {
public:
    using StartDirectoryProvider = FilesModalContent::StartDirectoryProvider;
    using FavoriteDirectoriesProvider = FilesModalContent::FavoriteDirectoriesProvider;
    using FavoriteDirectoryCallback = FilesModalContent::FavoriteDirectoryCallback;
    using CopyPathCallback = FilesModalContent::CopyPathCallback;
    using ConfirmPathCallback = FilesModalContent::ConfirmPathCallback;
    using FilesChangedCallback = FilesModalContent::FilesChangedCallback;

    FilesModal(
        const Theme* theme,
        FileManager* file_manager,
        StartDirectoryProvider start_directory_provider,
        FavoriteDirectoriesProvider favorite_directories_provider,
        FavoriteDirectoryCallback on_add_favorite_directory,
        FavoriteDirectoryCallback on_remove_favorite_directory,
        CopyPathCallback on_copy_path,
        ConfirmPathCallback on_confirm_path,
        FilesChangedCallback on_files_changed = {});

    ftxui::Component View() const;

    void Open(FilesModalMode mode,
              const std::filesystem::path& start_path,
              std::string suggested_file_name = {});
    void Close();
    bool IsOpen() const;
    bool OnEvent(ftxui::Event event);
    void SetOperationNotificationCallback(
        FilesModalContent::OperationNotificationCallback callback) {
        content_->SetOperationNotificationCallback(std::move(callback));
    }

private:
    void RebuildFooterButtons();

    bool open_ = false;
    const Theme* theme_ = nullptr;

    std::shared_ptr<FilesModalContent> content_;
    std::shared_ptr<ModalWindow> modal_;
    ftxui::Component view_;
};

} // namespace textlt
