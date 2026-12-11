#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "modal_interface.hpp"
#include "modal_window.hpp"
#include "theme.hpp"
#include "ui_button.hpp"

namespace textlt {

struct ProjectManagementEntry {
    std::string id;
    std::string name;
    std::string root;
    bool active = false;
    bool missing = false;
    bool has_remote = false;
    bool remote_missing = false;
};

enum class ProjectManagementAction {
    AddProject,
    AddCurrentFolder,
    Activate,
    Rename,
    Remove,
    SetConnection,
    OpenRemoteFiles,
    EditConnection,
    UnlinkConnection,
};

class ProjectManagementContent : public IModalContent {
public:
    using ProjectsProvider = std::function<std::vector<ProjectManagementEntry>()>;
    using ActionCallback = std::function<void(ProjectManagementAction, const std::string&)>;

    ProjectManagementContent(
        const Theme* theme,
        ProjectsProvider projects_provider,
        ActionCallback on_action,
        std::function<void()> on_close);

    ftxui::Element Render() override;
    ftxui::Component GetMainComponent() override { return container_; }
    std::string GetTitle() override { return "Projects"; }
    ModalSizePreference GetModalSizePreference() const override { return {78, 20}; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    bool HasCustomFooter() const override { return true; }
    int GetCustomFooterHeight() const override { return 2; }
    ftxui::Element RenderCustomFooter() override;

    void RefreshFromApp();
    void TakeFocus();
    void SetTheme(const Theme* theme) { theme_ = theme; }

private:
    friend class ProjectManagementModal;

    const ProjectManagementEntry* SelectedProject() const;
    bool CanPerform(ProjectManagementAction action) const;
    void RunAction(ProjectManagementAction action);
    void ActivateSelected();
    void RebuildEntries();
    ftxui::Component MakeActionButton(
        const std::string& label,
        ProjectManagementAction action,
        ButtonRole role);
    ftxui::Element RenderActionRow(
        const std::vector<ftxui::Component>& buttons) const;

    const Theme* theme_ = nullptr;
    ProjectsProvider projects_provider_;
    ActionCallback on_action_;
    std::function<void()> on_close_;
    std::vector<ProjectManagementEntry> projects_;
    std::vector<std::string> entries_;
    int selected_index_ = 0;
    ftxui::Component project_menu_;
    ftxui::Component container_;
    std::vector<ftxui::Component> first_action_row_;
    std::vector<ftxui::Component> second_action_row_;
    ftxui::Component close_button_;
};

class ProjectManagementModal {
public:
    ProjectManagementModal(
        const Theme* theme,
        ProjectManagementContent::ProjectsProvider projects_provider,
        ProjectManagementContent::ActionCallback on_action,
        std::function<void()> on_close);

    ftxui::Component View() const { return window_; }
    void Open();
    void Close();
    bool IsOpen() const { return open_; }
    void TakeFocus();
    void SetTheme(const Theme* theme);

private:
    void RequestClose();

    const Theme* theme_ = nullptr;
    std::function<void()> on_close_;
    bool open_ = false;
    std::shared_ptr<ProjectManagementContent> content_;
    std::shared_ptr<ModalWindow> window_;
};

} // namespace textlt
