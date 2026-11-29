#include "app.hpp"

namespace textlt {

void TextltApp::RefreshActionsSidebar() {
    if (!sidebar_panel_ || !actions_workspace_component_) return;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    std::vector<SidebarPanel::ActionGroupEntry> entries;
    for (const auto& group : workspace->Groups()) {
        SidebarPanel::ActionGroupEntry entry{
            group.id, group.name, {}};
        for (const auto& page : group.pages)
            entry.pages.emplace_back(page.id, page.name);
        entries.push_back(std::move(entry));
    }
    std::static_pointer_cast<SidebarPanel>(sidebar_panel_)->SetActionGroups(
        std::move(entries), workspace->SelectedGroupId(),
        workspace->SelectedPageId());
}

void TextltApp::SyncActionsProjectContext() {
    if (!actions_workspace_component_) return;
    std::optional<std::pair<std::string, std::string>> context;
    if (const ProjectRecord* project = ActiveWorkspaceProject()) context = {{project->id, project->name}};
    std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_)->SetProjectContext(context);
    RefreshActionsSidebar();
}

void TextltApp::ShowActionsWorkspace() {
    if (workspace_mode_ == WorkspaceMode::Actions) {
        // Re-selecting the active workspace must not reset focus, selection,
        // page state, or an open Action editor.
        RefreshActionsSidebar();
        screen_.PostEvent(ftxui::Event::Custom);
        return;
    }
    if (find_panel_open_) CloseFindPanel();
    if (workspace_mode_ == WorkspaceMode::Notes && notes_workspace_component_) {
        std::string error;
        std::static_pointer_cast<notes::NotesWorkspaceComponent>(notes_workspace_component_)->Save(error);
        if (!error.empty()) active_action_ = "Notes save failed: " + error;
    }
    if (layout_controller_.IsDistractionModeActive()) SetDistractionEnabled(false);
    CloseDropdown();
    workspace_mode_ = WorkspaceMode::Actions;
    workspace_mode_index_ = static_cast<int>(workspace_mode_);
    UpdateWorkspaceMenus();
    SyncActionsProjectContext(); RefreshActionsSidebar();
    auto sidebar = std::static_pointer_cast<SidebarPanel>(sidebar_panel_); sidebar->ShowActions();
    auto actions_workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    actions_workspace->Open();
    if (editor_config_.show_actions_sidebar) {
        sidebar_has_focus_ = true; sidebar->FocusMenu();
    } else {
        sidebar_has_focus_ = false; actions_workspace->TakeFocus();
    }
    active_action_ = "Actions"; screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::CommandActionsNewGroup() {
    if (workspace_mode_ != WorkspaceMode::Actions) ShowActionsWorkspace();
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->NewGroup();
}
void TextltApp::CommandActionsRenameGroup() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->RenameGroup();
}
void TextltApp::CommandActionsDeleteGroup() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->DeleteGroup();
}
void TextltApp::CommandActionsMergeGroup() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->MergeGroup();
}
void TextltApp::CommandActionsNewPage() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->NewPage();
}
void TextltApp::CommandActionsRenamePage() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->RenamePage();
}
void TextltApp::CommandActionsDeletePage() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->DeletePage();
}
void TextltApp::CommandActionsMovePage(int delta) { std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_)->MovePage(delta); }
void TextltApp::CommandActionsAdd() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->AddAction();
}
void TextltApp::CommandActionsImport() {
    if (workspace_mode_ != WorkspaceMode::Actions) ShowActionsWorkspace();
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(
        actions_workspace_component_);
    if (!workspace || !workspace->HasSelectedPage()) {
        active_action_ = "Select an Actions page before importing";
        CloseDropdown();
        screen_.PostEvent(ftxui::Event::Custom);
        return;
    }
    OpenFilesModal(FilesModalMode::ImportActions);
}
void TextltApp::CommandActionsEdit() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->EditAction();
}
void TextltApp::CommandActionsDelete() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
    workspace->TakeFocus(); workspace->DeleteAction();
}
void TextltApp::CommandActionsMove(int delta) { std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_)->MoveAction(delta); }
void TextltApp::CommandActionsCopy() { std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_)->CopySelectedAction(); }
void TextltApp::CommandActionsCopyAll() { std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_)->CopyAllActions(); }
void TextltApp::CommandActionsMerge() {
    sidebar_has_focus_ = false;
    auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(
        actions_workspace_component_);
    workspace->TakeFocus();
    workspace->MergeAction();
}

} // namespace textlt
