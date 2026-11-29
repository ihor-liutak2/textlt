#pragma once


#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "ftxui/component/component.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/component/component_base.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "git_manager.hpp"
#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

class SidebarPanel : public ftxui::ComponentBase {
private:
    enum class SidebarMode {
        Folder,
        Projects,
        Favorites,
        Actions,
    };

    enum class EntryKind {
        Directory,
        File,
        FavoriteFile,
        Project,
        Placeholder,
        ActionGroup,
        ActionPage,
        ActionSpacer,
    };

public:
    struct ProjectEntry {
        std::string id;
        std::string name;
        std::filesystem::path root;
        bool active = false;
        bool missing = false;
        bool has_remote = false;
        bool remote_missing = false;
    };
    struct ActionGroupEntry {
        std::string id;
        std::string name;
        std::vector<std::pair<std::string, std::string>> pages;
    };

    using FileOpenCallback = std::function<void(const std::filesystem::path&)>;
    using FavoriteFilesProvider = std::function<std::vector<std::filesystem::path>()>;
    using RemoveFavoriteCallback = std::function<void(const std::filesystem::path&)>;
    using AddCurrentFavoriteCallback = std::function<void()>;
    using OpenFilesModalCallback = std::function<void()>;
    using CopyPathCallback = std::function<void(const std::filesystem::path&)>;
    using ShortcutLabelProvider = std::function<std::string(const std::string& command_id)>;
    using ProjectsProvider = std::function<std::vector<ProjectEntry>()>;
    using ProjectIdCallback = std::function<void(const std::string&)>;
    using ActionNavigationCallback = std::function<void(
        const std::string& group_id, const std::string& page_id)>;
    using AddProjectCallback = std::function<void(const std::filesystem::path&)>;
    enum class ActionCommand {
        NewGroup, RenameGroup, DeleteGroup, NewPage, RenamePage, DeletePage,
    };
    using ActionCommandCallback = std::function<void(ActionCommand)>;
    enum class ContextCommand {
        Copy, Cut, Paste, Rename, CopyPath, Delete, SendTo, RemoveFavorite,
        MoveFavoriteUp, MoveFavoriteDown, AddFavorite,
        RenameProject, RemoveProject,
    };
    using ContextCommandCallback = std::function<void(
        ContextCommand, const std::filesystem::path&, const std::string&)>;

    SidebarPanel(
        FileOpenCallback on_file_open,
        const Theme* theme,
        GitManager* git_manager,
        FavoriteFilesProvider favorite_files_provider,
        RemoveFavoriteCallback on_remove_favorite,
        AddCurrentFavoriteCallback on_add_current_favorite,
        OpenFilesModalCallback on_open_files_modal,
        CopyPathCallback on_copy_path,
        ShortcutLabelProvider shortcut_label_provider,
        ActionNavigationCallback on_action_navigation,
        ActionCommandCallback on_action_command,
        ProjectsProvider projects_provider,
        ProjectIdCallback on_project_select,
        AddProjectCallback on_project_add,
        ProjectIdCallback on_project_rename,
        ProjectIdCallback on_project_remove,
        ProjectIdCallback on_project_remote,
        ProjectIdCallback on_project_assign_remote,
        ProjectIdCallback on_project_edit_remote,
        ProjectIdCallback on_project_unlink_remote,
        ContextCommandCallback on_context_command = {});

    ftxui::Element OnRender() override;
    bool OnEvent(ftxui::Event event) override;
    bool Focusable() const override;
    void FocusMenu();
    void Refresh();
    // Clears every reflected hitbox. Used when the shared Find/Replace panel
    // temporarily replaces the sidebar and its last layout must not capture
    // clicks in the reused area.
    void ClearHitboxes();
    void ShowProject();
    void ShowProjects();
    void ShowFavorites();
    void ShowActions();
    void SetActionGroups(std::vector<ActionGroupEntry> groups,
        const std::string& selected_id, const std::string& selected_page_id);
    bool IsProjectMode() const { return mode_ == SidebarMode::Folder; }
    bool IsProjectsMode() const { return mode_ == SidebarMode::Projects; }
    bool IsFavoritesMode() const { return mode_ == SidebarMode::Favorites; }
    bool IsActionsMode() const { return mode_ == SidebarMode::Actions; }

    std::filesystem::path CurrentPath() const { return current_path_; }
    std::filesystem::path ProjectRoot() const { return project_root_; }
    void SetProjectRoot(const std::filesystem::path& root);
    std::filesystem::path SelectedProjectPath() const;
    bool CopySelectedProjectPath();

    bool ContainsPoint(int x, int y) const {
        return panel_box_.x_min >= 0 && panel_box_.Contain(x, y);
    }

    std::filesystem::path GetSelectedDirectoryPath() const {
        if (mode_ == SidebarMode::Folder &&
            selected_entry_ >= 0 &&
            selected_entry_ < static_cast<int>(entry_paths_.size()) &&
            selected_entry_ < static_cast<int>(entry_kinds_.size())) {
            const auto& target_path = entry_paths_[selected_entry_];
            if (entry_kinds_[selected_entry_] == EntryKind::Directory &&
                std::filesystem::is_directory(target_path)) {
                return target_path;
            }
        }
        return current_path_;
    }

    std::filesystem::path GetSelectedFileNameInCurrentDirectory() const {
        if (mode_ == SidebarMode::Folder &&
            selected_entry_ >= 0 &&
            selected_entry_ < static_cast<int>(entry_paths_.size()) &&
            selected_entry_ < static_cast<int>(entry_kinds_.size()) &&
            entry_kinds_[selected_entry_] == EntryKind::File) {
            const std::filesystem::path& target_path = entry_paths_[selected_entry_];
            if (target_path.parent_path() == current_path_) {
                return target_path.filename();
            }
        }
        return {};
    }

    std::filesystem::path GetSelectedPathInCurrentDirectory() const {
        if (mode_ == SidebarMode::Folder &&
            selected_entry_ >= 0 &&
            selected_entry_ < static_cast<int>(entry_paths_.size()) &&
            selected_entry_ < static_cast<int>(entry_kinds_.size()) &&
            (entry_kinds_[selected_entry_] == EntryKind::File ||
             entry_kinds_[selected_entry_] == EntryKind::Directory)) {
            const std::filesystem::path& target_path = entry_paths_[selected_entry_];
            if (target_path.parent_path() == current_path_) {
                return target_path.filename();
            }
        }
        return {};
    }

private:
    class EntryList;

    void SetMode(SidebarMode mode);
    void OpenSelectedEntry();
    bool OpenDirectoryEntry(int entry_index);
    int EntryIndexAtMouse(const ftxui::Mouse& mouse) const;
    char GitStatusForPath(const std::filesystem::path& path) const;
    size_t VisibleEntryCount() const;
    size_t MaxScrollOffset() const;
    void ClampScrollOffset();
    void EnsureSelectedEntryVisible();
    void ClampSelectedEntryToVisible();
    void ScrollEntries(int delta);
    void ScrollLabels(int delta);
    bool HandleScrollbarMouse(const ftxui::Event& event, const ftxui::Mouse& mouse);
    ftxui::Element RenderEntry(size_t index, int width, const Theme& theme) const;
    void DrawActionContextMenu(ftxui::Screen& screen,
        const ftxui::Box& sidebar_box);
    bool HandleActionContextMenuEvent(ftxui::Event event);
    void OpenActionContextMenu(int entry_index, int mouse_x, int mouse_y);
    void ExecuteActionContextCommand(size_t command_index);
    void OpenItemContextMenu(int entry_index, int mouse_x, int mouse_y);
    void DrawItemContextMenu(ftxui::Screen& screen, const ftxui::Box& sidebar_box);
    bool HandleItemContextMenuEvent(ftxui::Event event);
    void ExecuteItemContextCommand(size_t command_index);
    void RebuildEntries();
    void RebuildProjectEntries();
    void RebuildProjectsEntries();
    void RebuildFavoriteEntries();
    void RebuildActionEntries();
    void AddEntry(std::filesystem::path path, std::string label, EntryKind kind);
    std::string ShortcutLabelForMode(SidebarMode mode) const;
    std::string ActiveShortcutLabel() const;
    ftxui::Element RenderModeButton(
        const std::string& label,
        SidebarMode mode,
        ftxui::Box& box) const;
    ftxui::Element RenderFlatActionButton(
        const std::string& label,
        ButtonRole role,
        ftxui::Box& box) const;
    ftxui::Element RenderActionRow();
    bool HandleActionButtonMouse(const ftxui::Mouse& mouse);
    void AddCurrentFavorite();
    void RemoveSelectedFavorite();
    void OpenFilesModal();

    FileOpenCallback on_file_open_;
    const Theme* theme_ = nullptr;
    GitManager* git_manager_ = nullptr;
    FavoriteFilesProvider favorite_files_provider_;
    RemoveFavoriteCallback on_remove_favorite_;
    AddCurrentFavoriteCallback on_add_current_favorite_;
    OpenFilesModalCallback on_open_files_modal_;
    CopyPathCallback on_copy_path_;
    ShortcutLabelProvider shortcut_label_provider_;
    ActionNavigationCallback on_action_navigation_;
    ActionCommandCallback on_action_command_;
    ProjectsProvider projects_provider_;
    ProjectIdCallback on_project_select_;
    AddProjectCallback on_project_add_;
    ProjectIdCallback on_project_rename_;
    ProjectIdCallback on_project_remove_;
    ProjectIdCallback on_project_remote_;
    ProjectIdCallback on_project_assign_remote_;
    ProjectIdCallback on_project_edit_remote_;
    ProjectIdCallback on_project_unlink_remote_;
    ContextCommandCallback on_context_command_;
    std::filesystem::path project_root_;
    std::filesystem::path current_path_;
    std::vector<std::filesystem::path> entry_paths_;
    std::vector<std::string> entry_labels_;
    std::vector<EntryKind> entry_kinds_;
    std::vector<std::string> entry_ids_;
    std::vector<std::string> entry_parent_ids_;
    std::vector<ProjectEntry> project_entries_;
    std::vector<ActionGroupEntry> action_group_entries_;
    std::string selected_action_group_id_;
    std::string selected_action_page_id_;
    bool action_context_open_ = false;
    bool action_context_page_ = false;
    size_t action_context_selected_ = 0;
    int action_context_anchor_x_ = 0;
    int action_context_anchor_y_ = 0;
    bool item_context_open_ = false;
    size_t item_context_selected_ = 0;
    int item_context_anchor_x_ = 0;
    int item_context_anchor_y_ = 0;
    std::vector<ContextCommand> item_context_commands_;
    std::array<ftxui::Box, 9> item_context_item_boxes_{};
    ftxui::Box item_context_box_;
    int selected_entry_ = 0;
    size_t list_scroll_offset_ = 0;
    int widest_label_ = 0;
    int label_scroll_offset_ = 0;
    int scrollbar_grab_column_ = 0;
    ftxui::CapturedMouse scrollbar_drag_;
    int last_clicked_entry_ = -1;
    SidebarMode mode_ = SidebarMode::Folder;
    std::chrono::steady_clock::time_point last_click_time_{};
    ftxui::Box project_tab_box_;
    ftxui::Box projects_tab_box_;
    ftxui::Box favorites_tab_box_;
    ftxui::Box action_primary_box_;
    ftxui::Box action_secondary_box_;
    ftxui::Box action_tertiary_box_;
    ftxui::Box action_quaternary_box_;
    ftxui::Box action_quinary_box_;
    ftxui::Box project_rename_box_;
    std::array<ftxui::Box, 3> action_context_item_boxes_{};
    ftxui::Box action_context_box_;
    ftxui::Box panel_box_;
    ftxui::Box menu_box_;
    ftxui::Box scrollbar_box_{1, 0, 1, 0};
    ftxui::Component menu_;
};

} // namespace textlt
