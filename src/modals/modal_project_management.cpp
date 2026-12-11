#include "modal_project_management.hpp"

#include <algorithm>
#include <utility>

#include "ftxui/component/component_options.hpp"
#include "ftxui/dom/elements.hpp"
#include "path_utils.hpp"
#include "ui_button.hpp"

namespace textlt {
namespace {

std::string Shorten(std::string value, size_t max_width) {
    if (value.size() <= max_width) return value;
    if (max_width <= 3) return value.substr(0, max_width);
    return value.substr(0, max_width - 3) + "...";
}

} // namespace

ProjectManagementContent::ProjectManagementContent(
    const Theme* theme,
    ProjectsProvider projects_provider,
    ActionCallback on_action,
    std::function<void()> on_close)
    : theme_(theme),
      projects_provider_(std::move(projects_provider)),
      on_action_(std::move(on_action)),
      on_close_(std::move(on_close)) {
    ftxui::MenuOption option = ftxui::MenuOption::Vertical();
    option.on_enter = [this] { ActivateSelected(); };
    option.entries_option.transform = [this](const ftxui::EntryState& state) {
        using namespace ftxui;
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        Element row = text(state.label);
        if (state.focused || state.active) {
            return row | bgcolor(theme.modal_selected_item_bg) |
                color(theme.modal_selected_item_fg);
        }
        return row | color(theme.modal_text_color);
    };
    project_menu_ = ftxui::Menu(&entries_, &selected_index_, option);
    first_action_row_ = {
        MakeActionButton("Add Project", ProjectManagementAction::AddProject, ButtonRole::Primary),
        MakeActionButton("Add Current", ProjectManagementAction::AddCurrentFolder, ButtonRole::Secondary),
        MakeActionButton("Open", ProjectManagementAction::Activate, ButtonRole::Primary),
        MakeActionButton("Rename", ProjectManagementAction::Rename, ButtonRole::Utility),
        MakeActionButton("Remove", ProjectManagementAction::Remove, ButtonRole::Danger),
    };
    second_action_row_ = {
        MakeActionButton("Set Connection", ProjectManagementAction::SetConnection, ButtonRole::Primary),
        MakeActionButton("Remote Files", ProjectManagementAction::OpenRemoteFiles, ButtonRole::Primary),
        MakeActionButton("Edit", ProjectManagementAction::EditConnection, ButtonRole::Utility),
        MakeActionButton("Unlink", ProjectManagementAction::UnlinkConnection, ButtonRole::Warning),
    };
    ftxui::ButtonOption close_option = ftxui::ButtonOption::Simple();
    const ButtonSpec close_spec = ButtonSpecFromLabel(
        "Close", ButtonRole::Cancel, ButtonVariant::Minimal, ButtonSize::Compact);
    close_option.label = ButtonCaptionText(close_spec);
    close_option.on_click = [this] { if (on_close_) on_close_(); };
    close_option.transform = [this, close_spec](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        return RenderModalFlatButton(theme, close_spec, state.focused || state.active);
    };
    close_button_ = ftxui::Button(std::move(close_option));
    second_action_row_.push_back(close_button_);
    container_ = ftxui::Container::Vertical({
        project_menu_,
        ftxui::Container::Horizontal(first_action_row_),
        ftxui::Container::Horizontal(second_action_row_),
    });
}

ftxui::Element ProjectManagementContent::Render() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    const ProjectManagementEntry* project = SelectedProject();
    Elements details;
    if (project) {
        details.push_back(text(Shorten(project->root, 72)) |
            color(theme.modal_text_color));
        std::string status;
        if (project->missing) status = "Folder missing";
        if (project->remote_missing) {
            if (!status.empty()) status += " · ";
            status += "Connection missing";
        } else if (project->has_remote) {
            if (!status.empty()) status += " · ";
            status += "Remote connection";
        }
        if (!status.empty()) {
            details.push_back(text(status) | dim | color(theme.modal_text_color));
        }
    } else {
        details.push_back(text("Add a folder to create your first project.") |
            color(theme.modal_text_color));
    }

    return vbox({
        project_menu_->Render() | frame | size(HEIGHT, LESS_THAN, 11) | flex,
        separator() | color(theme.modal_border),
        vbox(std::move(details)) | size(HEIGHT, LESS_THAN, 3),
    }) | bgcolor(theme.modal_input_bg) | color(theme.modal_input_fg);
}

ftxui::Element ProjectManagementContent::RenderCustomFooter() {
    using namespace ftxui;
    const Theme& theme = theme_ ? *theme_ : FallbackTheme();
    return vbox({
        RenderActionRow(first_action_row_),
        RenderActionRow(second_action_row_),
    }) | bgcolor(theme.modal_background) | color(theme.modal_text_color);
}

ftxui::Element ProjectManagementContent::RenderActionRow(
    const std::vector<ftxui::Component>& buttons) const {
    using namespace ftxui;
    Elements row;
    for (size_t index = 0; index < buttons.size(); ++index) {
        if (index) row.push_back(text(" "));
        row.push_back(buttons[index]->Render());
    }
    return hbox(std::move(row));
}

void ProjectManagementContent::RefreshFromApp() {
    std::string selected_id;
    if (const ProjectManagementEntry* project = SelectedProject()) {
        selected_id = project->id;
    }
    projects_ = projects_provider_ ? projects_provider_()
                                   : std::vector<ProjectManagementEntry>{};
    RebuildEntries();
    bool preserved_selection = false;
    if (!selected_id.empty()) {
        const auto selected = std::find_if(projects_.begin(), projects_.end(),
            [&](const ProjectManagementEntry& project) {
                return project.id == selected_id;
            });
        if (selected != projects_.end()) {
            selected_index_ = static_cast<int>(selected - projects_.begin());
            preserved_selection = true;
        }
    }
    if (!preserved_selection) {
        const auto active = std::find_if(projects_.begin(), projects_.end(),
            [](const ProjectManagementEntry& project) { return project.active; });
        selected_index_ = active == projects_.end()
            ? 0 : static_cast<int>(active - projects_.begin());
    }
}

void ProjectManagementContent::TakeFocus() {
    if (container_) container_->TakeFocus();
}

const ProjectManagementEntry* ProjectManagementContent::SelectedProject() const {
    if (selected_index_ < 0 ||
        selected_index_ >= static_cast<int>(projects_.size())) {
        return nullptr;
    }
    return &projects_[static_cast<size_t>(selected_index_)];
}

bool ProjectManagementContent::CanPerform(ProjectManagementAction action) const {
    if (action == ProjectManagementAction::AddProject ||
        action == ProjectManagementAction::AddCurrentFolder) {
        return true;
    }
    const ProjectManagementEntry* project = SelectedProject();
    if (!project) return false;
    switch (action) {
        case ProjectManagementAction::SetConnection:
            return !project->has_remote || project->remote_missing;
        case ProjectManagementAction::OpenRemoteFiles:
        case ProjectManagementAction::EditConnection:
            return project->has_remote && !project->remote_missing;
        case ProjectManagementAction::UnlinkConnection:
            return project->has_remote;
        case ProjectManagementAction::Activate:
        case ProjectManagementAction::Rename:
        case ProjectManagementAction::Remove:
            return true;
        case ProjectManagementAction::AddProject:
        case ProjectManagementAction::AddCurrentFolder:
            return true;
    }
    return false;
}

void ProjectManagementContent::RunAction(ProjectManagementAction action) {
    if (!CanPerform(action)) return;
    const ProjectManagementEntry* project = SelectedProject();
    if (on_action_) on_action_(action, project ? project->id : std::string{});
}

void ProjectManagementContent::ActivateSelected() {
    RunAction(ProjectManagementAction::Activate);
}

void ProjectManagementContent::RebuildEntries() {
    entries_.clear();
    entries_.reserve(projects_.size());
    for (const ProjectManagementEntry& project : projects_) {
        std::string label = project.active ? "● " : "  ";
        label += project.name.empty() ? project.root : project.name;
        if (project.missing) {
            label += "  [missing]";
        } else if (project.remote_missing) {
            label += "  [connection missing]";
        } else if (project.has_remote) {
            label += "  [remote]";
        }
        entries_.push_back(std::move(label));
    }
    if (entries_.empty()) entries_.push_back("No projects");
    selected_index_ = std::clamp(
        selected_index_, 0, static_cast<int>(entries_.size()) - 1);
}

ftxui::Component ProjectManagementContent::MakeActionButton(
    const std::string& label,
    ProjectManagementAction action,
    ButtonRole role) {
    ButtonSpec spec = ButtonSpecFromLabel(
        label, role, ButtonVariant::Minimal, ButtonSize::Compact);
    ftxui::ButtonOption option = ftxui::ButtonOption::Simple();
    option.label = ButtonCaptionText(spec);
    option.on_click = [this, action] { RunAction(action); };
    option.transform = [this, action, spec](const ftxui::EntryState& state) {
        const Theme& theme = theme_ ? *theme_ : FallbackTheme();
        ButtonSpec resolved = spec;
        resolved.enabled = CanPerform(action);
        return RenderModalFlatButton(
            theme, resolved, state.focused || state.active);
    };
    return ftxui::Button(std::move(option));
}

ProjectManagementModal::ProjectManagementModal(
    const Theme* theme,
    ProjectManagementContent::ProjectsProvider projects_provider,
    ProjectManagementContent::ActionCallback on_action,
    std::function<void()> on_close)
    : theme_(theme),
      on_close_(std::move(on_close)) {
    content_ = std::make_shared<ProjectManagementContent>(
        theme_, std::move(projects_provider), std::move(on_action),
        [this] { RequestClose(); });
    window_ = std::make_shared<ModalWindow>(
        content_, theme_, [this] { RequestClose(); });
    window_->SetBodyFrameScrolling(false);
}

void ProjectManagementModal::Open() {
    open_ = true;
    if (content_) {
        content_->RefreshFromApp();
        content_->TakeFocus();
    }
}

void ProjectManagementModal::Close() {
    open_ = false;
}

void ProjectManagementModal::TakeFocus() {
    if (content_) content_->TakeFocus();
}

void ProjectManagementModal::SetTheme(const Theme* theme) {
    theme_ = theme;
    if (content_) content_->SetTheme(theme);
    if (window_) window_->SetTheme(theme);
}

void ProjectManagementModal::RequestClose() {
    if (!open_) return;
    open_ = false;
    if (on_close_) on_close_();
}

} // namespace textlt
