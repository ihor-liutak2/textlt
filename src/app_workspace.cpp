#include "app.hpp"

#include <cctype>
#include <stdexcept>
#include "ftxui/screen/string.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>

#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/dom/node.hpp"
#include "sheet/pivot_calculation.hpp"
#include "c_api/formulon_c.h"
#include "sheet/formulon_workbook.hpp"

namespace textlt {

namespace {

class EqualWidthPane : public ftxui::Node {
public:
    explicit EqualWidthPane(ftxui::Element pane)
        : Node(ftxui::unpack(std::move(pane))) {}

private:
    void ComputeRequirement() override {
        Node::ComputeRequirement();
        requirement_ = children_.front()->requirement();
        // Let the horizontal container divide space independently of pane content.
        requirement_.min_x = 0;
    }

    void SetBox(ftxui::Box box) override {
        Node::SetBox(box);
        children_.front()->SetBox(box);
    }
};

std::string DocumentTitle(const std::shared_ptr<DocumentSession>& doc) {
    if (!doc) return "Untitled";
    return doc->DisplayTitle() + doc->git_compare_label;
}

std::string ShortDocumentTitle(const std::shared_ptr<DocumentSession>& doc) {
    std::string title = DocumentTitle(doc);
    if (doc && doc->is_dirty) {
        title += " *";
    }
    return title;
}

} // namespace

std::shared_ptr<EditorComponent> TextltApp::ActiveEditor() const {
    if (!text_editor_ || ActiveSpreadsheet()) {
        return nullptr;
    }
    return std::static_pointer_cast<EditorComponent>(text_editor_);
}

std::shared_ptr<SpreadsheetComponent> TextltApp::ActiveSpreadsheet() const {
    const size_t pane = document_workspace_.ActiveEditorPaneIndex();
    return pane < spreadsheet_panes_.size() && document_pane_kinds_[pane] == 1
        ? spreadsheet_panes_[pane] : nullptr;
}

void TextltApp::FocusActiveDocumentPane() {
    if (auto sheet = ActiveSpreadsheet()) {
        sheet->TakeFocus();
    } else if (text_editor_) {
        text_editor_->TakeFocus();
    }
}

void TextltApp::OpenSheetFunction() {
    if (workspace_mode_ != WorkspaceMode::Documents) return;
    const auto sheet = ActiveSpreadsheet();
    if (!sheet) return;
    CloseDropdown();
    if (!SpreadsheetSession::NativeAvailable()) {
        NotifyWarning("Insert Function requires a build with Formulon enabled.");
        return;
    }
    if (!sheet->CanInsertFunction()) {
        NotifyWarning("Select an editable cell with a format that supports formulas.");
        return;
    }

    SetActiveLayer(UiLayer::SheetFunction);
    try {
        sheet_function_modal_.Open(PivotAddress(sheet->SelectedAddress()), editor_config_.recent_sheet_functions,
            [this, sheet](const std::string& name, std::string expression) {
                if (!sheet->InsertFunction(std::move(expression))) return false;
                auto& recent = editor_config_.recent_sheet_functions;
                if (!recent.empty() && recent.front() == name) return true;
                recent.erase(std::remove(recent.begin(), recent.end(), name), recent.end());
                recent.insert(recent.begin(), name);
                if (recent.size() > EditorConfig::kRecentSheetFunctionLimit) recent.pop_back();
                SaveConfig();
                return true;
            });
    } catch (const std::exception& error) {
        CloseSheetFunction();
        NotifyWarning(error.what());
    }
}

void TextltApp::CloseSheetFunction() {
    sheet_function_modal_.Close();
    FocusEditor();
}

void TextltApp::RecalculateSpreadsheet() {
    if (workspace_mode_ != WorkspaceMode::Documents) return;
    const auto sheet = ActiveSpreadsheet();
    if (!sheet) return;
    const auto document = sheet->BoundDocument();
    auto& workbook = *document->spreadsheet;
    if (!workbook.IsManualCalculation()) return;
    CloseDropdown();
    if (!CommitSpreadsheetEdits(document.get())) return;
    try {
        const auto [changed, circular] = workbook.Recalculate();
        if (changed && !document->read_only) {
            workbook.MarkUntrackedEdit();
            document->is_dirty = true;
        }
        if (circular) {
            NotifyWarning(circular == 1 ? "Circular reference in 1 cell."
                : "Circular references in " + std::to_string(circular) + " cells.");
        } else {
            active_action_ = "Recalculated workbook";
        }
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

bool TextltApp::HandleSheetFunctionRangePick(ftxui::Event event) {
    if (!sheet_function_modal_.IsPickingRange() || event == ftxui::Event::Custom) return false;
    auto sheet = ActiveSpreadsheet();
    if (event == ftxui::Event::Return || event == ftxui::Event::Escape) {
        const auto range = sheet->EndFormulaRangePick();
        sheet_function_modal_.FinishRangePick(event == ftxui::Event::Return
            ? std::optional{PivotRangeLabel(range)} : std::nullopt);
    } else {
        sheet->OnEvent(std::move(event));
    }
    return true;
}

void TextltApp::OpenChart(bool insert) {
    const auto pane = ActiveSpreadsheet();
    if (!pane) return;
    CloseDropdown();
    const auto document = pane->BoundDocument();
    if (document->read_only || FileManager::IsCsvPath(document->path)) {
        NotifyWarning("Chart editing requires a writable XLSX workbook.");
        return;
    }
    if (!CommitSpreadsheetEdits(document.get())) return;
    try {
        const auto sheet = pane->ActiveSheetId();
        auto& session = *document->spreadsheet;
        session.Synchronize();
        const auto index = session.FindSheet(sheet).value();
        auto& book = *session.Native().Get();
        uint32_t id = 0;
        if (!insert) {
            const auto ids = SheetCharts(book,index);
            id = pane->DrawingId();
            if (!id && ids.size() == 1) id = ids.front();
            if (std::find(ids.begin(),ids.end(),id) == ids.end())
                throw std::runtime_error(ids.empty() ? "This worksheet has no charts." :
                    "Alt-click the chart you want to edit.");
        }
        ChartEditor editor(book,index,id,pane->SelectedRange());
        chart_modal_.Open(book,std::move(editor),[this, document, sheet, index, id](ChartEditor& draft, bool remove) {
            auto current = ActiveSpreadsheet();
            if (!current || !current->Edits(document.get()) || document->read_only ||
                current->ActiveSheetId() != sheet || document->spreadsheet->FindSheet(sheet) != index)
                throw std::runtime_error("The active worksheet changed.");
            auto& native = *document->spreadsheet->Native().Get();
            auto change = remove ? DeleteChart(native,index,id) : draft.Apply(native);
            if (!change.id) return;
            current->SelectDrawing(remove ? 0 : change.id);
            current->record_chart(std::move(change));
        });
        SetActiveLayer(UiLayer::Chart);
        chart_modal_.View()->TakeFocus();
    } catch (const std::exception& error) {
        NotifyWarning(error.what());
    }
}

void TextltApp::OpenPivotTable() {
    if (workspace_mode_ != WorkspaceMode::Documents) return;
    const auto component = ActiveSpreadsheet();
    if (!component) return;
    CloseDropdown();
    const auto document = component->BoundDocument();
    if (document->read_only) {
        NotifyWarning("This workbook is read-only.");
        return;
    }
    if (!SpreadsheetSession::NativeAvailable()) {
        NotifyWarning("Pivot tables require a build with Formulon enabled.");
        return;
    }
    if (!component->CommitEdit()) return;
    const auto editing = component->SelectedPivot();
    std::optional<PivotSettings> native_settings;
    try {
        auto& workbook = *document->spreadsheet;
        workbook.Synchronize();
        if (editing) {
            const auto& report = workbook.pivots.at(*editing);
            const auto sheet = *workbook.FindSheet(report.output_sheet);
            const auto pivot = workbook.Native().FindPivot(sheet, report.name);
            if (!pivot) throw std::runtime_error("The selected pivot is unavailable.");
            native_settings = workbook.Native().ReadPivotSettings(sheet, *pivot);
        }
    } catch (const std::exception& failure) {
        NotifyWarning(failure.what());
        return;
    }
    pivot_document_ = document;
    SetActiveLayer(UiLayer::PivotTable);
    pivot_table_modal_.Open(*document->spreadsheet, component->ActiveSheetId(),
        component->SelectedRange(), editing, std::move(native_settings));
}

void TextltApp::ClosePivotTable() {
    pivot_table_modal_.Close();
    pivot_document_.reset();
    FocusEditor();
}

void TextltApp::ApplyPivotTable(PivotLocation pivot, const PivotFields& fields, const Cell* filter,
    std::string new_sheet, const std::vector<PivotValueField>& extra_values) {
    const auto component = ActiveSpreadsheet();
    const auto document = component ? component->BoundDocument() : nullptr;
    if (!document || document->read_only || document != pivot_document_) {
        throw std::runtime_error("The active workbook is unavailable.");
    }
    auto& workbook = *document->spreadsheet;
    const auto source = *workbook.FindSheet(pivot.source_sheet);
    for (size_t number = workbook.pivots.size() + 1;; ++number) {
        pivot.name = "PivotTable" + std::to_string(number);
        if (std::none_of(workbook.pivots.begin(), workbook.pivots.end(),
            [&](const auto& table) { return table.name == pivot.name; })) break;
    }
    const bool add_sheet = !pivot.output_sheet;
    if (add_sheet) {
        if (new_sheet.empty() || ftxui::Utf8ToGlyphs(new_sheet).size() > 31 ||
            new_sheet.find_first_of("[]:*?/\\") != std::string::npos ||
            new_sheet.front() == '\'' || new_sheet.back() == '\'') {
            throw std::runtime_error("Enter a valid Excel worksheet name of 1–31 characters.");
        }
        if (workbook.Native().FindSheet(new_sheet)) {
            throw std::runtime_error("That worksheet name is already in use.");
        }
    }
    size_t destination = add_sheet ? workbook.SheetCount() : *workbook.FindSheet(pivot.output_sheet);
    auto& native = workbook.Native();
    FormulonEditBatch batch(native.Get());
    auto* book = batch.Begin();
    if (add_sheet) {
        RequireFormulon(fm_workbook_add_sheet(book, new_sheet.c_str(), destination, &destination), "Add pivot worksheet");
    }
    try {
        std::vector<PivotValueField> values{{fields.values, fields.summary}};
        values.insert(values.end(), extra_values.begin(), extra_values.end());
        auto anchor = pivot.output.First();
        if (fields.filter) anchor.row += 3;
        if (anchor.row >= Sheet::kMaxRows) throw std::runtime_error("The pivot exceeds the worksheet.");
        std::function<void(const CellRange&)> validate_output;
        if (!add_sheet && !workbook.At(destination).LockedRanges().empty()) {
            validate_output = [&](const CellRange& output) {
                if (workbook.At(destination).HasLockedCells(output)) {
                    throw std::runtime_error("The pivot destination overlaps locked cells.");
                }
            };
        }
        native.CreatePivot(source, pivot.source, destination, anchor, pivot.name, fields, values, filter, validate_output);
    } catch (...) {
        if (add_sheet) fm_workbook_remove_sheet(book, destination);
        throw;
    }
    batch.Finish();
    workbook.ReadNative();
    workbook.At(destination).cursor = pivot.output.First();
    workbook.MarkUntrackedEdit(workbook.At(destination).Id());
    document->is_dirty = true;
    component->UseCompactGrid();
    component->SelectSheet(destination);
    ClosePivotTable();
    active_action_ = "Pivot table created";
}

void TextltApp::ApplyPivotSettings(size_t pivot, const PivotEdit& edit) {
    const auto component = ActiveSpreadsheet();
    const auto document = component ? component->BoundDocument() : nullptr;
    if (!document || document->read_only || document != pivot_document_) {
        throw std::runtime_error("The active workbook is unavailable.");
    }
    auto& workbook = *document->spreadsheet;
    const auto& report = workbook.pivots.at(pivot);
    const auto sheet = *workbook.FindSheet(report.output_sheet);
    const auto index = workbook.Native().FindPivot(sheet, report.name);
    if (!index) throw std::runtime_error("The selected pivot is unavailable.");
    try {
        workbook.Native().EditPivot(sheet, *index, edit);
    } catch (...) {
        if (edit.page != PivotEdit::Page::Values) {
            workbook.ReadNative();
            workbook.MarkUntrackedEdit(workbook.At(sheet).Id());
            document->is_dirty = true;
        }
        throw;
    }
    workbook.ReadNative();
    workbook.MarkUntrackedEdit(workbook.At(sheet).Id());
    document->is_dirty = true;
    active_action_ = "Pivot table updated";
    ClosePivotTable();
}

void TextltApp::RefreshPivotTable() {
    if (workspace_mode_ != WorkspaceMode::Documents) return;
    const auto component = ActiveSpreadsheet();
    if (!component || !component->CanRefreshPivot()) return;
    CloseDropdown();
    if (!component->CommitEdit()) return;
    const auto index = component->SelectedPivot();
    if (!index) return;
    const auto document = component->BoundDocument();
    auto& workbook = *document->spreadsheet;
    try {
        const auto& report = workbook.pivots.at(*index);
        const auto sheet = *workbook.FindSheet(report.output_sheet);
        const auto pivot = workbook.Native().FindPivot(sheet, report.name);
        if (!pivot) throw std::runtime_error("The selected pivot is unavailable.");
        workbook.Native().RefreshPivot(sheet, *pivot);
        workbook.pivots.at(*index).needs_refresh = false;
        workbook.ReadNative();
        workbook.MarkUntrackedEdit(workbook.At(sheet).Id());
        document->is_dirty = true;
        active_action_ = "Pivot table updated";
    } catch (const std::exception& failure) {
        NotifyWarning(failure.what());
    }
}

void TextltApp::OpenSpreadsheetViewSettings() {
    const auto sheet = ActiveSpreadsheet();
    CloseDropdown();
    if (!sheet) {
        NotifyWarning("Open a spreadsheet to change its view settings.");
        return;
    }
    SetActiveLayer(UiLayer::SpreadsheetViewSettings);
    spreadsheet_view_settings_.Open(sheet->ViewOptions(), sheet->DefaultViewOptions());
}

void TextltApp::CloseSpreadsheetViewSettings() {
    spreadsheet_view_settings_.Close();
    FocusEditor();
}

bool TextltApp::CommitSpreadsheetEdits(const DocumentSession* document) {
    for (size_t index = 0; index < spreadsheet_panes_.size(); ++index) {
        const auto& sheet = spreadsheet_panes_[index];
        if (sheet && (!document || sheet->Edits(document)) && !sheet->CommitEdit()) {
            layout_controller_.ActivatePane(index);
            if (ActiveLayer() == UiLayer::Main) CloseDropdown();
            return false;
        }
    }
    return true;
}

size_t TextltApp::VisibleEditorPaneCount() const {
    return layout_controller_.VisiblePaneCount();
}

std::string TextltApp::EditorLayoutModeLabel(EditorLayoutMode mode) const {
    return LayoutController::ModeLabel(mode);
}

int TextltApp::EditorLayoutModeIndex() const {
    return layout_controller_.ModeIndex();
}

void TextltApp::SetEditorLayoutMode(EditorLayoutMode mode) {
    if (!CommitSpreadsheetEdits()) return;
    if (mode != EditorLayoutMode::TwoColumns) EndGitCompare();
    layout_controller_.SetMode(mode);
    BindEditorComponentsToWorkspace();
    SetActiveEditorPane(document_workspace_.ActiveEditorPaneIndex());
    active_action_ = "View layout: " + layout_controller_.ModeLabel();
    screen_.PostEvent(ftxui::Event::Custom);
}

bool TextltApp::IsGitCompareSession(const std::shared_ptr<DocumentSession>& session) const {
    return session && git_compare_state_ &&
        std::any_of(git_compare_state_->compare_sessions.begin(), git_compare_state_->compare_sessions.end(),
            [&](const auto& compare) { return compare.lock() == session; });
}

void TextltApp::EndGitCompare() {
    if (!git_compare_state_) return;

    std::array<bool, 2> replaced{};
    for (size_t pane = 0; pane < replaced.size(); ++pane) {
        replaced[pane] = IsGitCompareSession(
            document_workspace_.SessionPtrAt(document_workspace_.PaneSessionIndex(pane)));
    }
    auto active_document = document_workspace_.ActiveSessionPtr();
    auto active_pane = document_workspace_.ActiveEditorPaneIndex();
    if (IsGitCompareSession(active_document)) {
        active_document = git_compare_state_->active_session.lock();
        active_pane = git_compare_state_->active_pane;
    }
    for (size_t index = document_workspace_.SessionCount(); index-- > 0;) {
        if (IsGitCompareSession(document_workspace_.SessionPtrAt(index))) {
            document_workspace_.RemoveSession(index);
        }
    }
    const auto compare = std::exchange(git_compare_state_, std::nullopt);
    git_compare_prev_boxes_.fill({});
    git_compare_next_boxes_.fill({});

    document_file_controller_.EnsureOneSession(VisibleEditorPaneCount());
    const auto& sessions = document_workspace_.OpenSessions();
    const auto find_session = [&](const std::shared_ptr<DocumentSession>& document) {
        return std::find(sessions.begin(), sessions.end(), document);
    };
    const auto active = find_session(active_document);
    if (active != sessions.end()) {
        document_workspace_.ClampActiveEditorPaneIndex(VisibleEditorPaneCount());
        if (active_pane < VisibleEditorPaneCount()) document_workspace_.SetActiveEditorPaneIndex(active_pane);
        document_workspace_.AssignSessionToActivePane(static_cast<size_t>(active - sessions.begin()));
    }
    for (size_t pane = 0; pane < replaced.size(); ++pane) {
        if (!replaced[pane]) continue;
        const auto previous = find_session(compare->previous_panes[pane].session.lock());
        const size_t index = previous != sessions.end()
            ? static_cast<size_t>(previous - sessions.begin()) : document_workspace_.ActiveSessionIndex();
        document_workspace_.AssignSessionToPane(pane, index);
    }
    BindEditorComponentsToWorkspace();
    for (size_t pane = 0; pane < replaced.size(); ++pane) {
        const auto previous = compare->previous_panes[pane].session.lock();
        if (previous && previous == document_workspace_.SessionPtrAt(document_workspace_.PaneSessionIndex(pane))) {
            document_workspace_.PaneViewport(pane)->CursorState() = compare->previous_panes[pane].cursor;
        }
    }
}

void TextltApp::CloseGitCompare() {
    if (!git_compare_state_) return;
    const auto layout = git_compare_state_->previous_layout;
    EndGitCompare();
    SetEditorLayoutMode(layout);
    active_action_ = "Closed Git Compare";
}

bool TextltApp::MainViewCanActivateEditorPane() const {
    return ActiveLayer() == UiLayer::Main &&
        (!menu_bar_ || !menu_bar_->IsDropdownOpen()) &&
        !show_goto_line_bar_ &&
        !help_dialog_.IsOpen() &&
        !recent_files_modal_.IsOpen() &&
        !search_files_modal_.IsOpen() &&
        !files_modal_.IsOpen() &&
        !text_processors_modal_.IsOpen() &&
        !remote_connections_modal_.IsOpen() &&
        !remote_files_modal_.IsOpen() &&
        !git_modal_.IsOpen() &&
        !git_settings_modal_.IsOpen() &&
        !tts_modal_.IsOpen() &&
        !view_layout_modal_.IsOpen() &&
        !distraction_options_modal_.IsOpen() &&
        !quick_ai_modal_.IsOpen() &&
        !ai_settings_modal_.IsOpen() &&
        !assistant_settings_modal_.IsOpen() &&
        !theme_dialog_.IsOpen() &&
        !unsaved_changes_dialog_.IsOpen();
}

bool TextltApp::SetActiveEditorPane(size_t pane_index) {
    if (editor_pane_components_.empty() || !layout_controller_.HasVisiblePane(pane_index)) {
        return false;
    }

    const auto current = document_workspace_.ActiveEditorPaneIndex();
    // Panes showing the same workbook keep independent drafts.
    if (pane_index != current) {
        const auto& sheet = spreadsheet_panes_[current];
        if (sheet->BoundDocument() != spreadsheet_panes_[pane_index]->BoundDocument() && !sheet->CommitEdit()) {
            return false;
        }
    }
    const bool editor_layer_is_active = ActiveLayer() == UiLayer::Main;
    if (!layout_controller_.ActivatePane(pane_index)) {
        return false;
    }
    BindEditorComponentsToWorkspace();
    sidebar_has_focus_ = false;

    const size_t active_pane = layout_controller_.ActivePaneIndex();
    if (active_pane < editor_pane_components_.size()) {
        text_editor_ = editor_pane_components_[active_pane];
    }
    if (editor_layer_is_active) FocusActiveDocumentPane();
    UpdateFileMenuLabels();
    return true;
}

void TextltApp::FocusNextEditorPane() {
    const auto count = VisibleEditorPaneCount();
    if (count <= 1) {
        active_action_ = "Only one editor pane is visible";
    } else if (SetActiveEditorPane((layout_controller_.ActivePaneIndex() + 1) % count)) {
        active_action_ = "Active pane: " + std::to_string(layout_controller_.ActivePaneIndex() + 1);
    }
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::FocusPreviousEditorPane() {
    const auto count = VisibleEditorPaneCount();
    if (count <= 1) {
        active_action_ = "Only one editor pane is visible";
    } else if (SetActiveEditorPane((layout_controller_.ActivePaneIndex() + count - 1) % count)) {
        active_action_ = "Active pane: " + std::to_string(layout_controller_.ActivePaneIndex() + 1);
    }
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::EqualizeEditorPaneWidths() {
    layout_controller_.EqualizePaneWidths();
    active_action_ = "Editor pane widths equalized";
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::AssignSessionToEditorPane(size_t pane_index, size_t session_index) {
    if (pane_index >= editor_pane_components_.size() ||
        !CommitSpreadsheetEdits() ||
        !document_workspace_.AssignSessionToPane(pane_index, session_index)) {
        return;
    }

    BindEditorComponentsToWorkspace();
    if (pane_index == document_workspace_.ActiveEditorPaneIndex()) {
        text_editor_ = editor_pane_components_[pane_index];
    }

    active_action_ = "Pane " + std::to_string(pane_index + 1) + " document: " +
        ShortDocumentTitle(document_workspace_.SessionPtrAt(session_index));
    UpdateFileMenuLabels();
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::SplitActiveSessionToNextPane() {
    if (!CommitSpreadsheetEdits()) return;
    if (document_workspace_.Empty()) {
        EnsureOneOpenSession();
    }
    if (document_workspace_.Empty()) {
        return;
    }

    if (layout_controller_.VisiblePaneCount() <= 1) {
        SetEditorLayoutMode(EditorLayoutMode::TwoColumns);
    }

    size_t source_pane = 0;
    size_t target_pane = 0;
    size_t session_index = 0;
    if (!document_workspace_.SplitActiveSessionToNextPane(
            layout_controller_.VisiblePaneCount(),
            source_pane,
            target_pane,
            session_index)) {
        active_action_ = "Could not split the active document";
        screen_.PostEvent(ftxui::Event::Custom);
        return;
    }

    // This is a view split, not a file copy: both panes point at the same
    // shared session. Each pane owns its own EditorViewport, so the same file
    // can be shown at different scroll positions.
    BindEditorComponentsToWorkspace();
    SetActiveEditorPane(source_pane);

    const std::string title = ShortDocumentTitle(document_workspace_.SessionPtrAt(session_index));
    active_action_ = "Split " + title + " into pane " + std::to_string(target_pane + 1);
    screen_.PostEvent(ftxui::Event::Custom);
}

void TextltApp::BindEditorComponentsToWorkspace() {
    document_workspace_.SetEditorPaneCount(editor_pane_components_.size());
    layout_controller_.EnsureVisiblePanesHaveSessions();

    for (size_t pane_index = 0; pane_index < editor_pane_components_.size(); ++pane_index) {
        const size_t session_index = document_workspace_.PaneSessionIndex(pane_index);
        auto editor = std::static_pointer_cast<EditorComponent>(editor_pane_components_[pane_index]);
        const auto session = document_workspace_.SessionPtrAt(session_index);
        const bool spreadsheet = session && session->spreadsheet;
        const bool was_spreadsheet = document_pane_kinds_[pane_index] == 1;
        spreadsheet_panes_[pane_index]->Bind(spreadsheet ? session : nullptr);
        document_pane_kinds_[pane_index] = spreadsheet ? 1 : 0;
        if (spreadsheet) {
            if (!was_spreadsheet) {
                auto placeholder = std::make_shared<DocumentSession>();
                placeholder->read_only = true;
                editor->SetSession(std::move(placeholder));
            }
            continue;
        }
        if (editor) {
            if (auto* viewport = document_workspace_.PaneViewport(pane_index)) {
                viewport->SetOptions(layout_controller_.ViewportOptionsForPane(pane_index));
                editor->SetViewport(viewport);
            } else {
                editor->SetViewport(nullptr);
            }
            editor->SetSession(session);
        }
    }

    document_workspace_.ClampActiveEditorPaneIndex(layout_controller_.VisiblePaneCount());
    const size_t active_pane = document_workspace_.ActiveEditorPaneIndex();
    layout_controller_.ActivatePane(active_pane);
    if (active_pane < editor_pane_components_.size()) {
        text_editor_ = editor_pane_components_[active_pane];
    }
}

ftxui::Element TextltApp::RenderEditorPane(size_t pane_index) {
    using namespace ftxui;

    if (!layout_controller_.HasVisiblePane(pane_index) ||
        pane_index >= editor_pane_components_.size()) {
        return emptyElement() | size(WIDTH, EQUAL, 0);
    }

    const Theme& theme = current_theme_;
    const auto doc = document_workspace_.SessionPtrAt(document_workspace_.PaneSessionIndex(pane_index));
    const bool spreadsheet = doc && doc->spreadsheet;

    const std::string title = DocumentTitle(doc);
    const bool dirty = doc && doc->is_dirty;
    const std::string type_label = spreadsheet ? (FileManager::IsCsvPath(doc->path) ? "CSV" : "XLSX")
        : (doc ? doc->Label() : "Plain Text");

    const bool active = !sidebar_has_focus_ && pane_index == document_workspace_.ActiveEditorPaneIndex();
    const std::string marker = active ? "●" : "○";
    std::string header_text = " " + marker + " " + std::to_string(pane_index + 1) + ": " + title;
    if (dirty) {
        header_text += " *";
    }
    if (doc && doc->read_only) {
        header_text += " [RO]";
    }
    header_text += " | " + type_label;

    Element header = hbox({
        text(header_text) | bold | color(active ? theme.modal_selected_item_fg : theme.menu_foreground),
        filler(),
        doc && doc->git_compare
            ? hbox({
                  text(doc->git_compare_has_navigation
                      ? "Line " + std::to_string(doc->git_compare_navigation_line + 1) + "  "
                      : ""),
                  text("↑ Prev") | color(theme.modal_accent) | reflect(git_compare_prev_boxes_[pane_index]),
                  text("  "),
                  text("↓ Next") | color(theme.modal_accent) | reflect(git_compare_next_boxes_[pane_index]),
                  text(" "),
              })
            : text(""),
    }) |
        bgcolor(active ? theme.modal_selected_item_bg : theme.menu_background) |
        size(WIDTH, GREATER_THAN, 12);

    if (spreadsheet) {
        const auto& pane = spreadsheet_panes_[pane_index];
        const bool cutting_here = axis_clipboard_ && axis_clipboard_->cut && axis_clipboard_->origin.lock() == doc &&
            axis_clipboard_->sheet == pane->ActiveSheetId();
        pane->SetPendingAxisCut(cutting_here ? std::optional(axis_clipboard_->range) : std::nullopt);
    }
    Element body = (spreadsheet ? spreadsheet_panes_[pane_index]->Render()
                                : editor_pane_components_[pane_index]->Render()) | flex;
    if (spreadsheet) {
        if (auto* viewport = document_workspace_.PaneViewport(pane_index)) {
            body = body | reflect(viewport->box);
        }
    }
    Element pane = layout_controller_.IsDistractionModeActive()
        ? body | bgcolor(theme.background) | xflex
        : vbox({
              header,
              body | flex,
          }) |
              bgcolor(theme.background) |
              xflex;

    if (layout_controller_.PaneWidthsEqualized()) {
        pane = std::make_shared<EqualWidthPane>(std::move(pane));
    }

    const size_t column_gap = layout_controller_.ColumnGapAfterPane(pane_index);
    if (column_gap > 0) {
        return hbox({
            pane,
            text(std::string(column_gap, ' ')) | bgcolor(theme.background),
        }) | xflex;
    }

    return pane;
}

bool TextltApp::NavigateGitCompare(size_t pane_index, bool next) {
    if (pane_index >= editor_pane_components_.size()) return false;
    auto editor = std::static_pointer_cast<EditorComponent>(editor_pane_components_[pane_index]);
    auto doc = editor ? editor->GetSession() : nullptr;
    if (!doc || !doc->git_compare) return false;
    SetActiveEditorPane(pane_index);
    std::vector<size_t> changed_lines;
    for (size_t i = 0; i < doc->diff_line_kinds.size(); ++i) {
        if (doc->diff_line_kinds[i] != DiffLineKind::None) changed_lines.push_back(i);
    }
    // If there is only one changed line, still let the controls move through
    // the file so a click always produces a visible line change.
    if (changed_lines.size() < 2) {
        changed_lines.clear();
        for (size_t i = 0; i < doc->lines.size(); ++i) changed_lines.push_back(i);
    }
    if (changed_lines.empty()) return true;
    size_t position = 0;
    if (!doc->git_compare_has_navigation) {
        position = next ? 0 : changed_lines.size() - 1;
    } else if (next) {
        position = (doc->git_compare_navigation_index + 1) % changed_lines.size();
    } else {
        position = doc->git_compare_navigation_index == 0
            ? changed_lines.size() - 1 : doc->git_compare_navigation_index - 1;
    }
    doc->git_compare_navigation_index = position;
    doc->git_compare_has_navigation = true;
    doc->git_compare_navigation_line = changed_lines[position];
    doc->git_compare_navigation_total = changed_lines.size();
    editor = std::static_pointer_cast<EditorComponent>(editor_pane_components_[pane_index]);
    if (editor) editor->JumpToLine(changed_lines[position] + 1);
    screen_.PostEvent(ftxui::Event::Custom);
    return true;
}

ViewLayoutSnapshot TextltApp::CurrentViewLayoutSnapshot() const {
    return layout_controller_.Snapshot();
}

} // namespace textlt
