#include "app.hpp"
#include "ftxui/screen/terminal.hpp"

#include "actions/actions_workspace_component.hpp"
#include "connect_workspace.hpp"
#include "modals/delete_confirmation_popup.hpp"
#include "modals/editor_popup.hpp"

#include "keyboard_shortcuts.hpp"
#include <algorithm>
#include <filesystem>
#include <utility>

#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include <ftxui/component/component_base.hpp>
#include "file_utils.hpp"
#include "keyboard_shortcuts.hpp"
#include "theme.hpp"

using namespace ftxui;

namespace textlt {

namespace {

bool IsLightTheme(const Theme& theme) {
    return theme.name.find("Light") != std::string::npos;
}

ftxui::Color MainWindowSeparatorColor(const Theme& theme) {
    if (IsLightTheme(theme)) {
        return (ftxui::Color::RGB)(70, 70, 70);
    }
    return theme.gutter;
}


} // namespace

BottomBarRowState TextltApp::CurrentBottomBarRowState() {
    const auto editor = std::static_pointer_cast<EditorComponent>(text_editor_);

    BottomBarRowState state;
    state.show_cursor_position = workspace_mode_ == WorkspaceMode::Documents;
    const size_t cursor_row_index = editor ? editor->GetCursorRow() : 0;
    state.cursor_row = cursor_row_index + 1;
    state.cursor_col = editor ? editor->GetCursorCol() + 1 : 1;
    state.total_lines = editor ? editor->GetLineCount() : 1;
    state.document_percent = 100;
    if (state.total_lines > 1) {
        state.document_percent = static_cast<int>(
            (cursor_row_index * 100) / (state.total_lines - 1));
    }
    state.git_branch = git_manager_.GetCurrentBranch();
    state.theme_name = current_theme_.name;

    if (workspace_mode_ == WorkspaceMode::Notes) {
        state.workspace_label = "Notes";
    } else if (workspace_mode_ == WorkspaceMode::Actions) {
        state.workspace_label = "Action";
    } else if (workspace_mode_ == WorkspaceMode::Connect) {
        state.workspace_label = "Connect";
    } else {
        state.workspace_label = "Text";
        state.line_ending = editor ? editor->ActiveLineEndingLabel() : "LF";
        if (const auto sheet = ActiveSpreadsheet()) {
            state.show_cursor_position = false;
            const auto* document = document_workspace_.ActiveSession();
            state.workspace_label = document && FileManager::IsCsvPath(document->path) ? "CSV" : "XLSX";
            state.line_ending = sheet->AddressLabel();
        }
    }

    if (const ProjectRecord* project = ActiveWorkspaceProject()) {
        state.project_name = project->name;
    } else {
        state.project_name = "No project";
    }

    return state;
}

void TextltApp::NotifySuccess(std::string message) {
    notifications_.Success(std::move(message));
}

void TextltApp::NotifyWarning(std::string message) {
    notifications_.Warning(std::move(message));
}

void TextltApp::NotifyError(std::string message) {
    notifications_.Error(std::move(message));
}

ftxui::Element TextltApp::Render() {
    using namespace ftxui;


    connect_workspace_->DrainEvents();
    if (textlt_config_modal_.IsOpen()) textlt_config_modal_.Tick();
    const bool connect_selected = workspace_mode_ == WorkspaceMode::Connect;
    const bool distraction_mode = layout_controller_.IsDistractionModeActive();
    if (!connect_selected) SyncFindPanelTarget();
    if (!connect_selected && find_panel_open_ && find_replace_panel_) {
        find_replace_panel_->Tick();
    }
    const bool find_open = !connect_selected && find_panel_open_ && find_replace_panel_;
    const bool show_sidebar = !find_open && !distraction_mode &&
        ((workspace_mode_ == WorkspaceMode::Documents && editor_config_.show_file_explorer) ||
         (workspace_mode_ == WorkspaceMode::Actions && editor_config_.show_actions_sidebar));
    const bool resizable = show_sidebar && workspace_mode_ == WorkspaceMode::Documents;
    if (!resizable) {
        sidebar_divider_ = {1, 0, 1, 0};
        sidebar_resize_.reset();
        sidebar_last_click_ = {};
    } else {
        // Keep one column for scrolling, four for the gap and at least 40 for editing when possible.
        sidebar_width_limit_ = std::clamp(Terminal::Size().dimx - 45,
                                          EditorConfig::kMinSidebarWidth,
                                          EditorConfig::kMaxSidebarWidth);
    }
    const int sidebar_width = std::min(editor_config_.sidebar_width, sidebar_width_limit_);
    if (!show_sidebar) {
        std::static_pointer_cast<SidebarPanel>(sidebar_panel_)->ClearHitboxes();
    }
    Element find_panel_element = find_open
        ? find_replace_panel_->Render() | size(WIDTH, EQUAL, 28) | yflex
        : emptyElement();
    UpdateFileMenuLabels();
    UpdateNotesMenuLabels();

    Element editor_workspace = workspace_mode_ != WorkspaceMode::Documents ? emptyElement()
        : editor_workspace_container_ ? editor_workspace_container_->Render() | xflex
        : text_editor_->Render() | xflex;

    if (workspace_mode_ == WorkspaceMode::Documents && !distraction_mode) {
        editor_workspace = editor_workspace | yflex | xflex;
    }

    Element workspace = connect_selected ? connect_workspace_->Render()
        : workspace_mode_ == WorkspaceMode::Notes && notes_workspace_component_
        ? (find_open
              ? hbox({find_panel_element, text("  "),
                      notes_workspace_component_->Render() | xflex}) | flex
              : notes_workspace_component_->Render() | flex)
        : workspace_mode_ == WorkspaceMode::Actions && actions_workspace_component_
        ? (find_open
              ? hbox({find_panel_element, text("  "),
                      actions_workspace_component_->Render() | xflex})
              : show_sidebar
              ? hbox({sidebar_panel_->Render() | size(WIDTH, EQUAL, 36),
                      text("    "),
                      actions_workspace_component_->Render() | xflex})
              : hbox({actions_workspace_component_->Render() | xflex}))
        : find_open
        ? hbox({
              find_panel_element,
              text("  "),
              editor_workspace | xflex,
          })
        : show_sidebar
        ? hbox({
              sidebar_panel_->Render() | yflex | size(WIDTH, EQUAL, sidebar_width + 1),
              text(" "),
              separatorCharacter("┊") | color(sidebar_resize_ ? current_theme_.modal_accent
                                                  : MainWindowSeparatorColor(current_theme_))
                          | reflect(sidebar_divider_),
              text("  "),
              editor_workspace | xflex,
          })
        : hbox({
              editor_workspace | xflex,
          });

    Elements base_rows = {
        top_bar_row_ ? top_bar_row_->Render()
                     : text(" textlt v" TEXTLT_VERSION " - Native Non-Modal Text Editor"),
    };

    if (!distraction_mode) {
        const auto sheet = workspace_mode_ == WorkspaceMode::Documents ? ActiveSpreadsheet() : nullptr;
        menu_bar_->SetSheetMenuVisible(static_cast<bool>(sheet));
        menu_bar_->SetPivotRefreshVisible(sheet && sheet->CanRefreshPivot());
        menu_bar_->SetRecalculateVisible(sheet && sheet->BoundDocument()->spreadsheet->IsManualCalculation());
        base_rows.push_back(menu_bar_->Render());
    } else {
        menu_bar_->ClearHitboxes();
    }

    if (workspace_mode_ == WorkspaceMode::Documents && !distraction_mode) {
        base_rows.push_back(open_files_bar_.Render());
    } else {
        open_files_bar_.ClearHitboxes();
        open_files_bar_.CloseContextMenu();
    }

    base_rows.push_back(workspace | yflex);

    if (!distraction_mode) {
        base_rows.push_back(separator() | color(MainWindowSeparatorColor(current_theme_)));
        base_rows.push_back(
            bottom_bar_row_
                ? bottom_bar_row_->Render()
                : text(" Ln 1, Col 1 | Text | LF | 100% | Theme: " + current_theme_.name) |
                      color(current_theme_.menu_foreground));
    }

    Element base_layout = vbox(std::move(base_rows)) |
        bgcolor(current_theme_.background);

    Elements layers = {base_layout};
    if (workspace_mode_ == WorkspaceMode::Actions && actions_workspace_component_) {
        auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
        if (auto variables = workspace->VariablesView()) {
            layers.push_back(variables->Render() | clear_under | center);
        }
    }
    if (show_goto_line_bar_) {
        layers.push_back(RenderGoToLinePanel() | clear_under | center);
    }
    if (ActiveLayer() == UiLayer::RenameProject) {
        layers.push_back(RenderRenameProjectPanel() | clear_under | center);
    }
    if (ActiveLayer() == UiLayer::RemoveProject) {
        layers.push_back(remove_project_popup_->Render() | center);
    }
    if (ActiveLayer() == UiLayer::RenameSidebarItem) {
        Elements rows = {
            text(" Rename item ") | bold | color(current_theme_.modal_accent),
            sidebar_item_name_input_->Render() |
                borderStyled(LIGHT, current_theme_.modal_border),
        };
        if (!sidebar_item_operation_error_.empty()) {
            rows.push_back(paragraph(sidebar_item_operation_error_) |
                color(current_theme_.modal_text_color));
        }
        rows.push_back(hbox({
            filler(),
            rename_sidebar_item_button_->Render(),
            text(" "),
            cancel_rename_sidebar_item_button_->Render(),
        }));
        layers.push_back(vbox(std::move(rows)) | size(WIDTH, EQUAL, 48) |
            borderStyled(LIGHT, current_theme_.modal_border) |
            bgcolor(current_theme_.modal_background) | clear_under | center);
    }
    if (ActiveLayer() == UiLayer::DeleteSidebarItem) {
        layers.push_back(delete_sidebar_item_popup_->Render() | center);
    }
    if (!distraction_mode && menu_bar_->IsDropdownOpen()) {
        layers.push_back(menu_bar_->RenderDropdown());
    }
    if (workspace_mode_ != WorkspaceMode::Documents) {
        open_files_bar_.CloseFileList();
        open_files_bar_.CloseContextMenu();
    } else if (open_files_bar_.IsFileListOpen()) {
        layers.push_back(open_files_bar_.RenderFileList());
    }
    if (workspace_mode_ == WorkspaceMode::Documents && open_files_bar_.HasOpenContextMenu()) {
        layers.push_back(open_files_bar_.RenderContextMenu());
    }
    if (workspace_mode_ == WorkspaceMode::Documents && editor_context_menu_.IsOpen()) {
        layers.push_back(editor_context_menu_.Render());
    } else if (connect_selected) {
        layers.push_back(connect_workspace_->RenderMessageMenu());
    }

    if (help_dialog_.IsOpen()) {
        layers.push_back(help_dialog_.View()->Render() | clear_under | center);
    }
    if (keyboard_shortcuts_modal_.IsOpen()) {
        layers.push_back(keyboard_shortcuts_modal_.View()->Render() | clear_under | center);
    }
    if (sidebar_shortcuts_modal_.IsOpen()) {
        layers.push_back(sidebar_shortcuts_modal_.View()->Render() | clear_under | center);
    }
    if (ActiveLayer() == UiLayer::TextStatistics) {
        layers.push_back(text_statistics_modal_.View()->Render() | clear_under | center);
    }
    if (custom_processor_builder_modal_.IsOpen()) {
        layers.push_back(custom_processor_builder_modal_.View()->Render() | clear_under | center);
    }
    if (ActiveLayer() == UiLayer::ProjectManagement) {
        layers.push_back(project_management_modal_.View()->Render() | clear_under | center);
    }
    if (recent_files_modal_.IsOpen()) {
        layers.push_back(recent_files_modal_.View()->Render() | clear_under | center);
    }
    if (search_files_modal_.IsOpen()) {
        layers.push_back(search_files_modal_.View()->Render() | clear_under | center);
    }
    if (files_modal_.IsOpen()) {
        layers.push_back(files_modal_.View()->Render() | clear_under | center);
    }
    if (json_tools_modal_.IsOpen()) {
        layers.push_back(json_tools_modal_.View()->Render() | clear_under | center);
    }
    if (text_processors_modal_.IsOpen()) {
        layers.push_back(text_processors_modal_.View()->Render() | clear_under | center);
    }
    if (remote_connections_modal_.IsOpen()) {
        layers.push_back(remote_connections_modal_.View()->Render() | clear_under | center);
    }
    if (remote_files_modal_.IsOpen()) {
        layers.push_back(remote_files_modal_.View()->Render() | clear_under | center);
    }
    if (git_modal_.IsOpen()) {
        layers.push_back(git_modal_.View()->Render() | clear_under | center);
    }
    if (git_settings_modal_.IsOpen()) {
        layers.push_back(git_settings_modal_.View()->Render() | clear_under | center);
    }
    if (connect_settings_modal_.IsOpen()) {
        layers.push_back(connect_settings_modal_.View()->Render() | clear_under | center);
    }
    if (telegram_settings_modal_.IsOpen()) {
        layers.push_back(telegram_settings_modal_.View()->Render() | clear_under | center);
    }
    if (irc_settings_modal_.IsOpen()) {
        layers.push_back(irc_settings_modal_.View()->Render() | clear_under | center);
    }
    if (textlt_config_modal_.IsOpen()) {
        layers.push_back(textlt_config_modal_.View()->Render() | clear_under | center);
    }
    if (theme_dialog_.IsOpen()) {
        layers.push_back(theme_dialog_.View()->Render() | clear_under | center);
    }
    if (theme_colors_modal_.IsOpen()) {
        layers.push_back(theme_colors_modal_.View()->Render() | clear_under | center);
    }
    if (tts_modal_.IsOpen()) {
        layers.push_back(tts_modal_.View()->Render() | clear_under | center);
    }
    if (view_layout_modal_.IsOpen()) {
        layers.push_back(view_layout_modal_.View()->Render() | clear_under | center);
    }
    if (pivot_table_modal_.IsOpen()) {
        layers.push_back(pivot_table_modal_.View()->Render() | clear_under | center);
    }
    if (chart_modal_.IsOpen()) {
        layers.push_back(chart_modal_.View()->Render() | clear_under | center);
    }
    if (visual_modal_.IsOpen()) layers.push_back(visual_modal_.View()->Render() | clear_under | center);
    if (sheet_table_modal_.IsOpen()) layers.push_back(sheet_table_modal_.Render());
    if (sheet_sort_modal_.IsOpen()) {
        layers.push_back(sheet_sort_modal_.View()->Render() | clear_under | center);
    }
    if (sheet_function_modal_.IsOpen() && !sheet_function_modal_.IsPickingRange()) {
        layers.push_back(sheet_function_modal_.View()->Render() | clear_under | center);
    }
    if (spreadsheet_view_settings_.IsOpen()) {
        layers.push_back(spreadsheet_view_settings_.View()->Render() | clear_under | center);
    }
    if (spreadsheet_cell_format_.IsOpen()) {
        layers.push_back(spreadsheet_cell_format_.View()->Render() | clear_under | center);
    }
    if (spreadsheet_rename_.IsOpen()) {
        layers.push_back(spreadsheet_rename_.View()->Render() | clear_under | center);
    }
    if (pending_spreadsheet_change_) {
        layers.push_back(RenderSpreadsheetConfirmation() | center);
    }
    if (distraction_options_modal_.IsOpen()) {
        layers.push_back(distraction_options_modal_.View()->Render() | clear_under | center);
    }
    if (quick_ai_modal_.IsOpen()) {
        layers.push_back(quick_ai_modal_.View()->Render() | clear_under | center);
    }
    if (ai_settings_modal_.IsOpen()) {
        layers.push_back(ai_settings_modal_.View()->Render() | clear_under | center);
    }
    if (assistant_settings_modal_.IsOpen()) {
        layers.push_back(assistant_settings_modal_.View()->Render() | clear_under | center);
    }
    if (unsaved_changes_dialog_.IsOpen()) {
        layers.push_back(unsaved_changes_dialog_.View()->Render() | clear_under | center);
    }
    layers.push_back(git_modal_.IsOpen()
        ? notification_overlay_.Render(current_theme_, git_modal_.NotificationBottomInset(screen_.dimy()))
        : notification_overlay_.Render(current_theme_));

    return dbox(std::move(layers));
}

ftxui::Element TextltApp::RenderGoToLinePanel() {
    using namespace ftxui;
    constexpr int kPanelBodyWidth = 40;

    const bool page_mode = navigation_popup_mode_ == NavigationPopupMode::GoToPage;
    const size_t maximum_value = page_mode
        ? std::max<size_t>(CurrentDistractionTopBarState().total_pages, 1)
        : std::max<size_t>(
              std::static_pointer_cast<EditorComponent>(text_editor_)->GetLineCount(),
              1);
    const std::string title = page_mode ? " Goto page " : " Goto line ";
    const std::string label = page_mode ? " Page " : " Line ";

    const Element input = goto_line_input_component_
        ? RenderEditorPopupInput(goto_line_input_component_->Render() | size(WIDTH, EQUAL, 14), current_theme_)
        : text("") | size(WIDTH, EQUAL, 14);
    const Element body = hbox({
        vbox({text(""), text(label) | color(current_theme_.modal_text_color)}),
        input,
        vbox({text(""), text(" / " + std::to_string(maximum_value) + "  ") | color(current_theme_.modal_text_color)}),
        vbox({text(""), goto_line_go_button_ ? goto_line_go_button_->Render() : text("Go")}),
    });
    return RenderEditorPopup(title,
        goto_line_close_button_ ? goto_line_close_button_->Render() : text("■"),
        body, kPanelBodyWidth, current_theme_);
}

ftxui::Element TextltApp::RenderRenameProjectPanel() {
    using namespace ftxui;
    Elements rows = {
        text(" Rename project ") | bold | color(current_theme_.modal_accent),
        project_name_input_->Render() | borderStyled(LIGHT, current_theme_.modal_border),
    };
    if (!rename_project_error_.empty()) {
        rows.push_back(paragraph(rename_project_error_) | color(current_theme_.modal_text_color));
    }
    rows.push_back(hbox({
        filler(),
        rename_project_button_->Render(),
        text(" "),
        cancel_rename_project_button_->Render(),
    }));
    return vbox(std::move(rows)) | size(WIDTH, EQUAL, 48) |
        borderStyled(LIGHT, current_theme_.modal_border) |
        bgcolor(current_theme_.modal_background);
}

void TextltApp::SetActiveLayer(UiLayer layer) {
    if (layer != UiLayer::Main) {
        editor_context_menu_.Close();
        open_files_bar_.CloseFileList();
        if (connect_workspace_) connect_workspace_->CloseMessageMenu();
    }
    active_layer_ = layer;
    active_layer_index_ = static_cast<int>(layer);
}

TextltApp::UiLayer TextltApp::ActiveLayer() const {
    return active_layer_;
}

bool TextltApp::ActiveModalIsOpen() const {
    switch (ActiveLayer()) {
        case UiLayer::Main: return true;
        case UiLayer::Help: return help_dialog_.IsOpen();
        case UiLayer::KeyboardShortcuts: return keyboard_shortcuts_modal_.IsOpen();
        case UiLayer::SidebarShortcuts: return sidebar_shortcuts_modal_.IsOpen();
        case UiLayer::TextStatistics: return true;
        case UiLayer::CustomProcessorBuilder: return custom_processor_builder_modal_.IsOpen();
        case UiLayer::Theme: return theme_dialog_.IsOpen();
        case UiLayer::ThemeColors: return theme_colors_modal_.IsOpen();
        case UiLayer::GoToLine: return show_goto_line_bar_;
        case UiLayer::UnsavedChanges: return unsaved_changes_dialog_.IsOpen();
        case UiLayer::RecentFiles: return recent_files_modal_.IsOpen();
        case UiLayer::SearchFiles: return search_files_modal_.IsOpen();
        case UiLayer::Files: return files_modal_.IsOpen();
        case UiLayer::JsonTools: return json_tools_modal_.IsOpen();
        case UiLayer::TextProcessors: return text_processors_modal_.IsOpen();
        case UiLayer::RemoteConnections: return remote_connections_modal_.IsOpen();
        case UiLayer::RemoteFiles: return remote_files_modal_.IsOpen();
        case UiLayer::Git: return git_modal_.IsOpen();
        case UiLayer::GitSettings: return git_settings_modal_.IsOpen();
        case UiLayer::ConnectSettings: return connect_settings_modal_.IsOpen();
        case UiLayer::TextLTConfig: return textlt_config_modal_.IsOpen();
        case UiLayer::TelegramSettings: return telegram_settings_modal_.IsOpen();
        case UiLayer::IrcSettings: return irc_settings_modal_.IsOpen();
        case UiLayer::Tts: return tts_modal_.IsOpen();
        case UiLayer::ViewLayout: return view_layout_modal_.IsOpen();
        case UiLayer::PivotTable: return pivot_table_modal_.IsOpen();
        case UiLayer::Chart: return chart_modal_.IsOpen();
        case UiLayer::SheetTable: return sheet_table_modal_.IsOpen();
        case UiLayer::SheetSort: return sheet_sort_modal_.IsOpen();
        case UiLayer::CellVisuals: return visual_modal_.IsOpen();
        case UiLayer::SheetFunction: return sheet_function_modal_.IsOpen();
        case UiLayer::SpreadsheetViewSettings: return spreadsheet_view_settings_.IsOpen();
        case UiLayer::SpreadsheetRename: return spreadsheet_rename_.IsOpen();
        case UiLayer::SpreadsheetCellFormat: return spreadsheet_cell_format_.IsOpen();
        case UiLayer::SpreadsheetConfirmation: return static_cast<bool>(pending_spreadsheet_change_);
        case UiLayer::DistractionOptions: return distraction_options_modal_.IsOpen();
        case UiLayer::QuickAi: return quick_ai_modal_.IsOpen();
        case UiLayer::AiSettings: return ai_settings_modal_.IsOpen();
        case UiLayer::AssistantSettings: return assistant_settings_modal_.IsOpen();
        case UiLayer::ProjectManagement: return project_management_modal_.IsOpen();
        case UiLayer::RenameProject: return !rename_project_id_.empty();
        case UiLayer::RemoveProject: return !remove_project_id_.empty();
        case UiLayer::RenameSidebarItem:
        case UiLayer::DeleteSidebarItem: return !sidebar_item_operation_path_.empty();
    }
    return false;
}

void TextltApp::DeliverClipboardText(std::optional<std::string> text) {
    if (!text || text->empty()) {
        active_action_ = text ? "Clipboard has no text." : "Could not read the clipboard.";
        screen_.PostEvent(ftxui::Event::Custom);
        return;
    }
    const auto paste = ClipboardController::PasteEvent(std::move(*text));
    if (!app_event_dispatcher_.Handle(paste)) {
        renderer_->OnEvent(paste);
    }
}

bool TextltApp::HandleGlobalEvent(ftxui::Event event) {
    const auto deliver = [this](std::optional<std::string> text) {
        DeliverClipboardText(std::move(text));
    };
    if (clipboard_controller_.HandleTerminalEvent(event, deliver)) {
        return true;
    }
    const bool documents = ActiveLayer() == UiLayer::Main &&
        workspace_mode_ == WorkspaceMode::Documents && !find_panel_focus_;
    if (documents && app_event_dispatcher_.Handle(event)) {
        return true;
    }
    if (MatchesPasteShortcut(event)) {
        if (documents && ActiveSpreadsheet()) PasteSpreadsheetCell({}, true);
        else clipboard_controller_.ReadText(deliver);
        return true;
    }
    return !documents && app_event_dispatcher_.Handle(std::move(event));
}

} // namespace textlt
