#include "app.hpp"
#include "sheet/formulon_workbook.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>

#include "ftxui/component/event.hpp"
#include "shortcut_key.hpp"

namespace textlt {
namespace {

bool IsWorkspaceModalCommand(const std::string& command_id) {
    // Notes and Actions are full workspaces, but the application-level dialogs
    // still belong to the shared menu bar. Keep document mutations guarded in
    // those workspaces while allowing dialogs to be opened on top of them.
    return command_id == "file.open" ||
        command_id == "file.open_folder" ||
        command_id == "file.save_as" ||
        command_id == "file.import" ||
        command_id == "file.import_csv" ||
        command_id == "file.recent" ||
        command_id == "project.manage" ||
        command_id == "project.show" ||
        command_id == "sidebar.show_projects" ||
        command_id == "project.add" ||
        command_id == "project.rename" ||
        command_id == "project.remote_files" ||
        command_id == "project.assign_connection" ||
        command_id == "project.edit_connection" ||
        command_id == "search.files" ||
        command_id == "text_processors.open" ||
        command_id == "custom_processor_builder.open" ||
        command_id == "sidebar.ctrl_b_file_explorer" ||
        command_id == "theme.open" ||
        command_id == "theme.colors" ||
        command_id == "view.layout" ||
        command_id == "distraction.open_options" ||
        command_id == "tts.open_modal" ||
        command_id == "assistant.open_settings" ||
        command_id.rfind("ai.", 0) == 0 ||
        command_id.rfind("remote.", 0) == 0 ||
        command_id.rfind("git.", 0) == 0;
}

AppCommand MakeCommand(
    const std::string& id,
    const std::string& title,
    const std::string& category,
    const std::string& shortcut,
    std::function<void()> run) {
    AppCommand command;
    command.id = id;
    command.title = title;
    command.category = category;
    command.shortcut = shortcut;
    command.run = std::move(run);
    return command;
}

} // namespace

void TextltApp::InitializeCommands() {
    auto add = [this](
        const std::string& id,
        const std::string& title,
        const std::string& category,
        const std::string& shortcut,
        std::function<void()> run) {
        command_registry_.Register(MakeCommand(id, title, category, shortcut, std::move(run)));
    };

    add("file.new", "New Text", "File", "", [this] { CommandFileNew(); });
    add("file.new_sheet", "New Sheet", "File", "",
        [this] { CommandFileNew(DocumentFileController::NewDocumentKind::Spreadsheet); });
    add("file.open", "Open", "File", "Ctrl+O", [this] { CommandFileOpen(); });
    // Keep the previous command ID for saved shortcuts.
    add("file.open_folder", "Open Folder", "File", "", [this] { CommandFileOpen(); });
    add("file.save_as", "Save As", "File", "", [this] { CommandFileSaveAs(); });
    add("file.import", "Import", "File", "", [this] { CommandFileImport(); });
    add("file.import_csv", "Import CSV as Sheet", "File", "",
        [this] { OpenFilesModal(FilesModalMode::ImportCsv); });
    add("file.recent", "Recent Files", "File", "", [this] { CommandFileRecent(); });
    add("file.close", "Close", "File", "Alt+W / Ctrl+W", [this] { CommandFileClose(); });
    add("file.close_all", "Close All", "File", "", [this] { CommandFileCloseAll(); });
    add("file.save", "Save", "File", "Ctrl+S", [this] { CommandFileSave(); });
    add("file.save_all", "Save All", "File", "", [this] { CommandFileSaveAll(); });
    add("file.toggle_favorite", "Toggle Favorite", "File", "", [this] { CommandFileToggleFavorite(); });

    add("project.manage", "Manage Projects", "Project", "", [this] {
        OpenProjectManagementModal();
    });
    // Keep the old command IDs working for saved shortcuts and integrations.
    add("project.show", "Manage Projects", "Project", "", [this] {
        OpenProjectManagementModal();
    });
    add("project.add", "Add Project", "Project", "", [this] {
        OpenFilesModal(FilesModalMode::SelectDirectory);
    });
    add("project.add_current", "Add Current Folder as Project", "Project", "", [this] {
        AddCurrentFolderAsProject();
    });
    add("project.rename", "Rename Current Project", "Project", "", [this] {
        const ProjectRecord* project = ActiveWorkspaceProject();
        if (project) {
            OpenRenameProject(project->id);
        } else {
            active_action_ = "Current folder is not a registered project";
            screen_.PostEvent(ftxui::Event::Custom);
        }
    });
    add("project.remove", "Remove Current Project", "Project", "", [this] {
        const ProjectRecord* project = ActiveWorkspaceProject();
        if (project) {
            RequestRemoveProject(project->id);
        } else {
            active_action_ = "Current folder is not a registered project";
            screen_.PostEvent(ftxui::Event::Custom);
        }
    });
    // Keep the previous command ID for saved shortcuts.
    add("project.remote_files", "Project Remote Files", "Project", "", [this] { OpenRemoteFilesModal(); });
    add("project.assign_connection", "Set Project Connection", "Project", "", [this] {
        const ProjectRecord* project = ActiveWorkspaceProject();
        if (project) {
            AssignProjectConnection(project->id);
        } else {
            active_action_ = "Add the current folder as a project before assigning a remote";
            screen_.PostEvent(ftxui::Event::Custom);
        }
    });
    add("project.edit_connection", "Edit Project Connection", "Project", "", [this] {
        const ProjectRecord* project = ActiveWorkspaceProject();
        if (project) {
            EditProjectConnection(project->id);
        } else {
            active_action_ = "Current folder has no project connection";
            screen_.PostEvent(ftxui::Event::Custom);
        }
    });
    add("project.unlink_connection", "Unlink Project Connection", "Project", "", [this] {
        const ProjectRecord* project = ActiveWorkspaceProject();
        if (project) {
            UnlinkProjectConnection(project->id);
        } else {
            active_action_ = "Current folder has no project connection";
            screen_.PostEvent(ftxui::Event::Custom);
        }
    });

    add("edit.undo", "Undo", "Edit", "Ctrl+Z", [this] { CommandEditUndo(); });
    add("edit.redo", "Redo", "Edit", "Ctrl+Y", [this] { CommandEditRedo(); });
    add("edit.select_all", "Select All", "Edit", "Ctrl+A", [this] { CommandEditSelectAll(); });
    add("edit.cut", "Cut", "Edit", "Ctrl+X", [this] { CommandEditCut(); });
    add("edit.copy", "Copy", "Edit", "Ctrl+C", [this] { CommandEditCopy(); });
    add("edit.paste", "Paste", "Edit", "Ctrl+V", [this] { CommandEditPaste(); });
    add("edit.toggle_comment", "Toggle Comment", "Edit", "Ctrl+/", [this] { CommandEditToggleComment(); });
    add("edit.toggle_case", "Toggle Case", "Edit", "Ctrl+T", [this] { CommandEditChangeCase(transform::CaseMode::Toggle); });
    add("edit.uppercase", "UPPERCASE", "Edit", "", [this] { CommandEditChangeCase(transform::CaseMode::Upper); });
    add("edit.lowercase", "lowercase", "Edit", "", [this] { CommandEditChangeCase(transform::CaseMode::Lower); });
    add("edit.indent_right", "Indent Right", "Edit", "", [this] { CommandEditorIndentRight(); });
    add("edit.indent_left", "Indent Left", "Edit", "", [this] {
        editor_keymap_.RunAction(*this, "editor.outdent_lines");
    });
    add("edit.find_selection", "Find Selection", "Edit", "", [this] { CommandFindSelection(); });
    add("file.copy_path", "Copy File Path", "File", "", [this] { CommandCopyFilePath(); });
    add("edit.convert_indents_4_to_2", "Convert Indents 4 to 2", "Edit", "", [this] { CommandEditConvertIndents4To2(); });
    add("edit.convert_indents_2_to_4", "Convert Indents 2 to 4", "Edit", "", [this] { CommandEditConvertIndents2To4(); });
    add("edit.find", "Find", "Edit", "Ctrl+F", [this] { CommandEditFind(); });
    add("edit.replace", "Replace", "Edit", "Ctrl+R", [this] { CommandEditReplace(); });
    add("edit.statistics", "Text Statistics", "Edit", "", [this] { OpenTextStatisticsModal(); });
    add("search.files", "Search in Files", "Edit", "", [this] { CommandSearchFiles(); });
    add("text_processors.open", "Text Processors", "Edit", "", [this] { CommandTextProcessors(); });
    add("custom_processor_builder.open", "Custom Processor Builder", "Text Processors", "", [this] { CommandCustomProcessorBuilder(); });
    add("editor.go_to_line", "Go to Line", "Edit", "Alt+T", [this] { OpenGoToLinePanel(); });

    add("view.toggle_line_numbers", "Toggle Line Numbers", "Options", "", [this] { CommandViewToggleLineNumbers(); });
    add("sidebar.toggle_file_explorer", "Toggle File Explorer", "Options", "", [this] { CommandSidebarToggleFileExplorer(); });
    add("sidebar.ctrl_b_file_explorer", "Quick Commands", "Options", "Ctrl+B", [this] { OpenSidebarShortcutModal(); });
    add("json_tools.open", "JSON Tools", "Options", "", [this] { OpenJsonToolsModal(); });
    add("text_processors.quick", "Quick Text Formatting", "Options", "Alt+B", [this] { OpenTextProcessorsModal(true); });
    add("sidebar.show_project", "Folder Sidebar", "Options", "", [this] { ShowProjectSidebar(); });
    add("sidebar.show_projects", "Manage Projects", "Options", "", [this] {
        OpenProjectManagementModal();
    });
    add("sidebar.show_favorites", "Favorites Sidebar", "Options", "", [this] { ShowFavoritesSidebar(); });
    add("sidebar.show_opened_files", "Opened Files", "Options", "", [this] { ShowOpenFileList(); });
    add("sidebar.toggle_opened_project", "Toggle File Explorer Tab", "Options", "", [this] { ToggleOpenFilesAndFolder(); });
    add("sidebar.copy_selected_path", "Copy Selected Project Path", "Options", "", [this] { CopySidebarSelectedPath(); });
    add("notes.toggle", "Notes", "Options", "", [this] { CommandNotesToggle(); });
    add("docs.open", "Text", "Options", "", [this] { ShowDocumentsWorkspace(); });
    add("notes.new", "New Note", "Notes", "", [this] { CommandNotesNew(); });
    add("notes.share_connect", "Send via Connect…", "Notes", "", [this] { ShareNoteViaConnect(); });
    add("notes.import_markdown", "Import Markdown", "Notes", "",
        [this] { CommandNotesImportMarkdown(); });
    add("notes.edit_selected", "Edit Note", "Notes", "", [this] { CommandNotesEditSelected(); });
    add("notes.delete_selected", "Delete Note", "Notes", "", [this] { CommandNotesDeleteSelected(); });
    add("notes.restore_selected", "Restore Note", "Notes", "", [this] { CommandNotesRestoreSelected(); });
    add("notes.empty_trash", "Empty Trash", "Notes", "", [this] { CommandNotesEmptyTrash(); });
    add("notes.new_group", "New Group", "Notes", "", [this] { CommandNotesNewGroup(); });
    add("notes.rename_group", "Rename Group", "Notes", "", [this] { CommandNotesRenameGroup(); });
    add("notes.delete_group", "Delete Group", "Notes", "", [this] { CommandNotesDeleteGroup(); });
    add("notes.open_project_notes", "Open Project Notes", "Notes", "",
        [this] { CommandNotesOpenProjectNotes(); });
    add("notes.group_to_general", "Keep Orphan Group as General", "Notes", "",
        [this] { CommandNotesGroupToGeneral(); });
    add("notes.relink_group", "Relink Group to Active Project", "Notes", "",
        [this] { CommandNotesRelinkGroup(); });
    add("notes.heading_1", "Heading 1", "Notes", "", [this] { CommandNotesHeading1(); });
    add("notes.heading_2", "Heading 2", "Notes", "", [this] { CommandNotesHeading2(); });
    add("notes.heading_3", "Heading 3", "Notes", "", [this] { CommandNotesHeading3(); });
    add("notes.paragraph", "Paragraph", "Notes", "", [this] { CommandNotesParagraph(); });
    add("notes.bullet_list", "Bulleted List", "Notes", "", [this] { CommandNotesBulletList(); });
    add("notes.numbered_list", "Numbered List", "Notes", "", [this] { CommandNotesNumberedList(); });
    add("notes.checklist", "Checklist", "Notes", "", [this] { CommandNotesChecklist(); });
    add("connect.open", "Connect", "Options", "", [this] { ShowConnectWorkspace(); });
    add("connect.textlt_config", "TextLT Config", "Connect", "",
        [this] { OpenTextLTConfigModal(); });
    add("connect.localsend", "LocalSend", "Connect", "",
        [this] { OpenConnectSettingsModal(ConnectSettingsTab::LocalSend); });
    add("connect.diagnostics", "Diagnostics", "Connect", "",
        [this] { OpenConnectSettingsModal(ConnectSettingsTab::Diagnostics); });
    add("actions.open", "Actions", "Options", "", [this] { ShowActionsWorkspace(); });
    add("actions.new_group", "New Group", "Actions", "", [this] { CommandActionsNewGroup(); });
    add("actions.rename_group", "Rename Group", "Actions", "", [this] { CommandActionsRenameGroup(); });
    add("actions.delete_group", "Delete Group", "Actions", "", [this] { CommandActionsDeleteGroup(); });
    add("actions.merge_group", "Merge Group", "Actions", "", [this] { CommandActionsMergeGroup(); });
    add("actions.new_page", "New Page", "Actions", "", [this] { CommandActionsNewPage(); });
    add("actions.rename_page", "Rename Page", "Actions", "", [this] { CommandActionsRenamePage(); });
    add("actions.delete_page", "Delete Page", "Actions", "", [this] { CommandActionsDeletePage(); });
    add("actions.move_page_up", "Move Page Up", "Actions", "", [this] { CommandActionsMovePage(-1); });
    add("actions.move_page_down", "Move Page Down", "Actions", "", [this] { CommandActionsMovePage(1); });
    add("actions.add", "Add Action", "Actions", "", [this] { CommandActionsAdd(); });
    add("actions.variables", "Variables", "Actions", "", [this] {
        if (workspace_mode_ != WorkspaceMode::Actions) ShowActionsWorkspace();
        sidebar_has_focus_ = false;
        auto workspace = std::static_pointer_cast<actions::ActionsWorkspaceComponent>(actions_workspace_component_);
        workspace->TakeFocus();
        workspace->OpenVariables();
    });
    add("actions.share_connect", "Send via Connect…", "Actions", "", [this] { ShareActionViaConnect(); });
    add("actions.import", "Import Actions", "Actions", "", [this] { CommandActionsImport(); });
    add("actions.edit", "Edit Action", "Actions", "", [this] { CommandActionsEdit(); });
    add("actions.delete", "Delete Action", "Actions", "", [this] { CommandActionsDelete(); });
    add("actions.move_up", "Move Action Up", "Actions", "", [this] { CommandActionsMove(-1); });
    add("actions.move_down", "Move Action Down", "Actions", "", [this] { CommandActionsMove(1); });
    add("actions.copy", "Copy Selected Action", "Actions", "", [this] { CommandActionsCopy(); });
    add("actions.copy_all", "Copy All Actions", "Actions", "", [this] { CommandActionsCopyAll(); });
    add("actions.merge", "Merge Next Action", "Actions", "", [this] { CommandActionsMerge(); });
    add("editor.toggle_smart_word_wrap", "Toggle Smart Word Wrap", "Options", "", [this] { CommandEditorToggleSmartWordWrap(); });
    add("editor.toggle_syntax_highlighting", "Toggle Syntax Highlighting", "Options", "", [this] { CommandEditorToggleSyntaxHighlighting(); });
    add("editor.toggle_auto_pairing", "Toggle Auto Pairing", "Options", "", [this] { CommandEditorToggleAutoPairing(); });
    add("editor.toggle_auto_indent", "Toggle Auto Indent", "Options", "", [this] { CommandEditorToggleAutoIndent(); });
    add("editor.toggle_tab_size", "Toggle Tab Size", "Options", "", [this] { CommandEditorToggleTabSize(); });
    add("editor.convert_tabs_to_spaces", "Convert Tabs to Spaces", "Options", "", [this] { CommandEditorConvertTabsToSpaces(); });
    add("theme.open", "Theme", "Options", "", [this] { CommandThemeOpen(); });
    add("theme.colors", "Theme Color Settings", "Help", "", [this] { OpenThemeColorsModal(); });
    add("view.layout", "View Layout", "Options", "", [this] { CommandViewLayoutOpen(); });
    add("sheet.insert_chart", "Insert Chart...", "Sheet", "", [this] { OpenChart(true); });
    add("sheet.next_chart", "Select Next Chart", "Sheet", "", [this] {
        const auto pane = ActiveSpreadsheet();
        if (!pane) return;
        CloseDropdown();
        if (!pane->CommitEdit()) return;
        try {
            auto& session = *pane->BoundDocument()->spreadsheet;
            const auto index = session.FindSheet(pane->ActiveSheetId()).value();
            const auto charts = SheetCharts(*session.Native().Get(), index);
            if (charts.empty()) {
                NotifyWarning("This worksheet has no charts.");
                return;
            }
            auto it = std::find(charts.begin(), charts.end(), pane->DrawingId());
            if (it == charts.end() || ++it == charts.end()) it = charts.begin();
            pane->SelectDrawing(*it);
            active_action_ = "Chart " + std::to_string(it - charts.begin() + 1) + " of " +
                std::to_string(charts.size()) + " selected. Press Enter for properties.";
        } catch (const std::exception& error) {
            NotifyWarning(error.what());
        }
    });
    add("sheet.chart_properties", "Chart Properties...", "Sheet", "", [this] { OpenChart(false); });
    add("sheet.pivot_table", "Pivot Table...", "Sheet", "", [this] { OpenPivotTable(); });
    add("sheet.insert_function", "Insert Function...", "Sheet", "", [this] { OpenSheetFunction(); });
    add("sheet.export_csv", "Export Sheet as CSV...", "Sheet", "", [this] { OpenSheetCsvExport(); });
    add("sheet.recalculate", "Recalculate Workbook", "Sheet", "F9", [this] { RecalculateSpreadsheet(); });
    add("sheet.refresh_pivot", "Refresh Pivot Table", "Sheet", "", [this] { RefreshPivotTable(); });
    add("sheet.table", "Insert Table / Table Properties...", "Sheet", "", [this] { OpenSheetTable(false); });
    add("sheet.filter", "AutoFilter...", "Sheet", "Alt+Down", [this] { OpenSheetTable(true); });
    add("sheet.sort_ascending", "Sort Ascending", "Sheet", "", [this] { SortSpreadsheet(false); });
    add("sheet.sort_descending", "Sort Descending", "Sheet", "", [this] { SortSpreadsheet(true); });
    add("sheet.custom_sort", "Custom Sort...", "Sheet", "", [this] { SortSpreadsheet(std::nullopt); });
    add("sheet.sparkline", "Insert Sparkline...", "Sheet", "", [this] { OpenCellVisuals(true); });
    add("sheet.sparkline_properties", "Sparkline Properties...", "Sheet", "", [this] { OpenCellVisuals(true, true); });
    add("sheet.conditional_formatting", "Conditional Formatting...", "Sheet", "", [this] { OpenCellVisuals(false); });
    add("sheet.view_settings", "Spreadsheet View Settings", "Options", "",
        [this] { OpenSpreadsheetViewSettings(); });
    add("sheet.format_cell", "Format Cell...", "Spreadsheet", "", [this] { OpenSpreadsheetCellFormat(); });
    add("sheet.merge_cells", "Merge Cells", "Spreadsheet", "", [this] { MergeSpreadsheetCells(); });
    add("sheet.use_fill_alphabet", "Use Cell as Fill Alphabet", "Spreadsheet", "",
        [this] { UseSelectedCellAsFillAlphabet(); });
    add("sheet.unmerge_cells", "Unmerge Cells", "Spreadsheet", "", [this] {
        if (auto sheet = ActiveSpreadsheet()) sheet->UnmergeSelection();
    });
    add("sheet.copy", "Copy", "Spreadsheet", "", [this] { CopySpreadsheetCell(false); });
    add("sheet.cut", "Cut", "Spreadsheet", "", [this] { CopySpreadsheetCell(true); });
    add("sheet.paste", "Paste", "Spreadsheet", "", [this] { PasteSpreadsheetCell(); });
    add("sheet.enable_wrap", "Enable Word Wrap", "Spreadsheet", "", [this] {
        if (auto sheet = ActiveSpreadsheet()) sheet->SetSelectionWrap(true);
    });
    add("sheet.disable_wrap", "Disable Word Wrap", "Spreadsheet", "", [this] {
        if (auto sheet = ActiveSpreadsheet()) sheet->SetSelectionWrap(false);
    });
    add("sheet.lock_selection", "Lock Selected Cells", "Spreadsheet", "", [this] {
        if (auto sheet = ActiveSpreadsheet()) sheet->SetSelectionLocked(true);
    });
    add("sheet.unlock_selection", "Unlock Selected Cells", "Spreadsheet", "", [this] {
        if (auto sheet = ActiveSpreadsheet()) sheet->SetSelectionLocked(false);
    });
    const auto add_border = [&](const char* command, const char* title, CellSide side) {
        add(command, title, "Spreadsheet", "", [this, side] {
            if (auto sheet = ActiveSpreadsheet()) sheet->ToggleSelectionBorder(side);
        });
    };
    add_border("sheet.toggle_border_top", "Toggle Top Border", CellSide::Top);
    add_border("sheet.toggle_border_bottom", "Toggle Bottom Border", CellSide::Bottom);
    add_border("sheet.toggle_border_left", "Toggle Left Border", CellSide::Left);
    add_border("sheet.toggle_border_right", "Toggle Right Border", CellSide::Right);
    add("distraction.open_options", "Distraction Mode", "Options", "", [this] { CommandDistractionOpenOptions(); });
    add("distraction.enter", "Enter Distraction Mode", "Options", "", [this] { CommandDistractionEnter(); });
    add("distraction.exit", "Exit Distraction Mode", "Options", "", [this] { CommandDistractionExit(); });
    add("distraction.toggle", "Toggle Distraction Mode", "Options", "", [this] { CommandDistractionToggle(); });
    add("distraction.next_page", "Distraction Next Page", "Options", "", [this] { CommandDistractionNextPage(); });
    add("distraction.previous_page", "Distraction Previous Page", "Options", "", [this] { CommandDistractionPreviousPage(); });
    add("distraction.go_to_page", "Distraction Go To Page", "Options", "", [this] { CommandDistractionGoToPage(); });

    add("tts.open_modal", "TTS", "TTS", "Alt+H", [this] { OpenTtsModal(); });
    add("tts.play", "Play TTS", "TTS", "", [this] { CommandTtsPlay(); });
    add("tts.pause", "Pause TTS", "TTS", "", [this] { CommandTtsPause(); });
    add("tts.stop", "Stop TTS", "TTS", "", [this] { CommandTtsStop(); });
    add("tts.next", "Next TTS Chunk", "TTS", "", [this] { CommandTtsNext(); });
    add("ai.open_settings", "AI Settings", "AI", "", [this] { OpenAiSettingsModal(); });
    add("ai.quick", "Quick AI", "AI", "Alt+M", [this] { OpenQuickAiModal(); });
    add("assistant.open_settings", "TTS Settings", "TTS", "Alt+S", [this] { OpenAssistantSettingsModal(); });

    add("remote.files", "Remote Files", "Remote", "", [this] { OpenRemoteFilesModal(); });
    add("remote.connections", "Remote Connections", "Remote", "", [this] { OpenRemoteConnectionsModal(); });

    add("git.open", "Git", "Git", "", [this] { OpenGitModal(); });
    add("git.open_branches", "Git Branches", "Git", "", [this] { OpenGitBranchesModal(); });
    add("git.settings", "Git Settings", "Git", "", [this] { OpenGitSettingsModal(); });

    add("app.about", "About textlt", "Help", "", [this] { OpenAboutDialog(); });
    add("app.help", "Keyboard Shortcuts", "Help", "F1", [this] { OpenKeyboardShortcutsModal(); });
    add("app.exit", "Exit", "Application", "Ctrl+Q", [this] { RequestExit(); });
}

void TextltApp::InitializeMenuShortcuts() {
    for (const AppCommand& command : command_registry_.Commands()) {
        std::string first_shortcut;
        if (!command.shortcut.empty()) {
            first_shortcut = command.shortcut;
            const size_t slash_pos = first_shortcut.find(" / ");
            if (slash_pos != std::string::npos) {
                first_shortcut = first_shortcut.substr(0, slash_pos);
            }
            if (!ParseShortcutKey(first_shortcut) && first_shortcut.find(',') == std::string::npos) {
                first_shortcut.clear();
            }
        }
        shortcut_registry_.RegisterDefault({
            ShortcutContext::Menu,
            command.id,
            command.title,
            command.category,
            first_shortcut,
        });
    }
}

void TextltApp::InitializeTextShortcuts() {
    for (const ShortcutBindingDefinition& definition : EditorKeymap::DefaultBindings()) {
        shortcut_registry_.RegisterDefault(definition);
    }
}

bool TextltApp::SaveShortcutOverrides(std::string& error) {
    std::unordered_map<std::string, std::string> all_shortcuts;
    for (ShortcutContext context : {ShortcutContext::Menu, ShortcutContext::Text}) {
        for (const ShortcutBindingView& binding : shortcut_registry_.Bindings(context)) {
            if (binding.effective_shortcut.empty()) {
                continue;
            }
            const std::string key =
                ShortcutContextStoragePrefix(context) + ":" + binding.definition.action_id;
            all_shortcuts[key] = binding.effective_shortcut;
        }
    }

    const bool saved = shortcut_store_.Save(
        shortcut_registry_.Overrides(), &error, &all_shortcuts);
    if (menu_bar_) {
        menu_bar_->RefreshShortcutLabels();
    }
    return saved;
}

bool TextltApp::RunMenuShortcut(ftxui::Event event) {
    const std::string command_id = shortcut_registry_.MatchAction(ShortcutContext::Menu, event);
    if (command_id.empty()) {
        return false;
    }
    if (command_id == "sheet.filter" && (workspace_mode_ != WorkspaceMode::Documents || !ActiveSpreadsheet())) return false;
    if (command_id == "sheet.recalculate") {
        const auto sheet = ActiveSpreadsheet();
        if (workspace_mode_ != WorkspaceMode::Documents || !sheet ||
            !sheet->BoundDocument()->spreadsheet->IsManualCalculation()) return false;
    }
    return RunCommand(command_id);
}

bool TextltApp::RunTextShortcut(ftxui::Event event) {
    const std::string action_id = shortcut_registry_.MatchAction(ShortcutContext::Text, event);
    if (action_id.empty()) {
        return false;
    }
    return editor_keymap_.RunAction(*this, action_id);
}

bool TextltApp::RunCommand(const std::string& command_id) {
    if (workspace_mode_ != WorkspaceMode::Documents &&
        (command_id == "sidebar.show_opened_files" || command_id == "sidebar.show_favorites" ||
         command_id == "sidebar.show_project")) {
        ShowDocumentsWorkspace();
    }

    if (workspace_mode_ == WorkspaceMode::Connect) {
        const bool allowed = command_id.rfind("connect.", 0) == 0 ||
            command_id.rfind("app.", 0) == 0 || command_id == "docs.open" ||
            command_id == "notes.toggle" || command_id == "actions.open" ||
            command_id == "edit.paste" ||
            command_id == "sidebar.ctrl_b_file_explorer" ||
            command_id == "sidebar.show_projects" ||
            (IsWorkspaceModalCommand(command_id) && command_id.rfind("sidebar.", 0) != 0);
        if (!allowed) {
            active_action_ = "This command is unavailable in Connect view";
            CloseDropdown();
            screen_.PostEvent(ftxui::Event::Custom);
            return true;
        }
    }
    if (workspace_mode_ == WorkspaceMode::Notes) {
        if (command_id == "edit.paste") {
            CommandEditPaste();
            return true;
        }
        const std::pair<const char*, const char*> note_edit_commands[] = {
            {"edit.undo", "Ctrl+Z"},
            {"edit.redo", "Ctrl+Y"},
            {"edit.select_all", "Ctrl+A"},
            {"edit.cut", "Ctrl+X"},
            {"edit.copy", "Ctrl+C"},
        };
        for (const auto& mapping : note_edit_commands) {
            if (command_id == mapping.first) {
                if (notes_workspace_component_) {
                    notes_workspace_component_->OnEvent(ftxui::Event::Special(mapping.second));
                }
                CloseDropdown();
                screen_.PostEvent(ftxui::Event::Custom);
                return true;
            }
        }

        const bool allowed = command_id.rfind("notes.", 0) == 0 ||
            command_id.rfind("app.", 0) == 0 ||
            command_id == "file.save" ||
            command_id == "docs.open" ||
            command_id == "connect.open" ||
            command_id == "actions.open" ||
            command_id == "edit.find" ||
            command_id == "edit.replace" ||
            command_id == "sidebar.toggle_file_explorer" ||
            IsWorkspaceModalCommand(command_id);
        if (!allowed) {
            active_action_ = "This command is unavailable in Notes view";
            CloseDropdown();
            screen_.PostEvent(ftxui::Event::Custom);
            return true;
        }
    }
    if (workspace_mode_ == WorkspaceMode::Actions) {
        const bool allowed = command_id.rfind("actions.", 0) == 0 ||
            command_id.rfind("app.", 0) == 0 || command_id == "notes.toggle" ||
            command_id == "file.save" ||
            command_id == "docs.open" ||
            command_id == "connect.open" ||
            command_id == "edit.find" ||
            command_id == "edit.replace" ||
            command_id == "sidebar.toggle_file_explorer" ||
            IsWorkspaceModalCommand(command_id);
        if (!allowed) {
            active_action_ = "This command is unavailable in Actions view";
            CloseDropdown(); screen_.PostEvent(ftxui::Event::Custom); return true;
        }
    }

    if (workspace_mode_ == WorkspaceMode::Documents) {
        if (const auto sheet = ActiveSpreadsheet()) {
            if (command_id == "edit.undo" || command_id == "edit.redo") {
                CloseDropdown();
                UndoSpreadsheetEdit(command_id == "edit.redo");
                return true;
            }
            if (command_id == "edit.copy" || command_id == "edit.cut") {
                CloseDropdown();
                CopySpreadsheetCell(command_id == "edit.cut");
                return true;
            }
            if (command_id == "edit.paste") {
                CloseDropdown();
                PasteSpreadsheetCell({}, true);
                return true;
            }
        }
    }

    if (workspace_mode_ == WorkspaceMode::Documents && ActiveSpreadsheet() &&
        command_id != "edit.paste" && command_id != "edit.find" &&
        (command_id.rfind("edit.", 0) == 0 || command_id.rfind("editor.", 0) == 0 ||
         command_id.rfind("text_processors.", 0) == 0 || command_id == "json_tools.open")) {
        CloseDropdown();
        NotifyWarning("This command is available in text documents.");
        return true;
    }

    if (command_registry_.Run(command_id)) {
        return true;
    }

    active_action_ = "Unknown command: " + command_id;
    screen_.PostEvent(ftxui::Event::Custom);
    return false;
}

} // namespace textlt
