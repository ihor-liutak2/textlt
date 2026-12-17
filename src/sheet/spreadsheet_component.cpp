#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "editor/document_session.hpp"
#include "ftxui/component/event.hpp"
#include "sheet/formulon_workbook.hpp"
#include "sheet/formulon_graphics.hpp"
#include "sheet/chart_editor.hpp"
#include "shortcut_key.hpp"

namespace textlt {

using namespace ftxui;

SpreadsheetComponent::SpreadsheetComponent(const Theme& theme, RequestFill request_fill,
    std::function<void(std::string)> report_error, RecordCellEdit record_cell_edit,
    std::function<void()> request_insert_function)
    : theme_(theme), request_fill_(std::move(request_fill)), report_error_(std::move(report_error)),
      record_cell_edit_(std::move(record_cell_edit)), request_insert_function_(std::move(request_insert_function)) {
    InputOption options;
    options.multiline = true;
    options.cursor_position = &cursor_;
    input_ = ClipboardController::MakeInput(&draft_, "", options);
    Add(input_);
}

void SpreadsheetComponent::Bind(std::shared_ptr<DocumentSession> document) {
    if (document_ == document) {
        if (document_) {
            const auto& workbook = *document_->spreadsheet;
            if (const auto index = workbook.FindSheet(active_sheet_id_)) {
                if (active_sheet_ != *index) reveal_active_sheet_ = true;
                active_sheet_ = *index;
            } else {
                SelectSheet(std::min(active_sheet_, workbook.SheetCount() - 1));
            }
        }
        return;
    }
    if (!CommitEdit()) return;
    drawing_id_ = 0;
    hit_drawing_ = {};
    scrollbar_drag_.reset();
    resize_drag_.reset();
    selection_drag_.reset();
    fill_drag_.reset();
    fill_handle_ = {0, -1, 0, -1};
    visuals_.clear();
    visual_book_ = nullptr;
    document_ = std::move(document);
    viewport_ = {};
    bounds_ = {};
    grid_box_ = {};
    input_box_ = {};
    first_sheet_tab_ = 0;
    sheet_tabs_box_ = {};
    sheet_tab_boxes_.clear();
    if (document_) {
        const bool compact = document_->IsMemoryOnly() || !document_->spreadsheet->pivots.empty();
        if (compact) {
            UseCompactGrid();
        } else if (compact_grid_) {
            compact_grid_ = false;
            options_ = DefaultViewOptions();
        }
        SelectSheet(0);
    }
}

std::optional<size_t> SpreadsheetComponent::SelectedPivot() const {
    if (!document_) return {};
    const auto& pivots = document_->spreadsheet->pivots;
    for (size_t index = 0; index < pivots.size(); ++index) {
        const auto& pivot = pivots[index];
        if (pivot.output_sheet == active_sheet_id_ && pivot.output.Contains(viewport_.selected)) return index;
    }
    return {};
}

bool SpreadsheetComponent::CanRefreshPivot() const {
    const auto index = SelectedPivot();
    return index && !document_->read_only && document_->spreadsheet->pivots[*index].source_sheet;
}

void SpreadsheetComponent::UseCompactGrid() {
    if (compact_grid_) return;
    compact_grid_ = true;
    options_ = DefaultViewOptions();
}

SpreadsheetViewOptions SpreadsheetComponent::DefaultViewOptions() const {
    SpreadsheetViewOptions options;
    options.vertical_gridlines = options.horizontal_gridlines = !compact_grid_;
    return options;
}

bool SpreadsheetComponent::Edits(const DocumentSession* document) const {
    return document_ && document_.get() == document;
}

void SpreadsheetComponent::PasteText(std::string text) {
    if (!document_ || document_->read_only) return;
    if (!editing_) {
        BeginEdit();
        if (!editing_) return;
        draft_.clear();
        cursor_ = 0;
    }
    const auto position = std::min(static_cast<size_t>(cursor_), draft_.size());
    draft_.insert(position, text);
    cursor_ = static_cast<int>(std::min(position + text.size(),
        static_cast<size_t>(std::numeric_limits<int>::max())));
}

Sheet& SpreadsheetComponent::CurrentSheet() {
    return document_->spreadsheet->At(active_sheet_);
}

bool SpreadsheetComponent::SyncWorkbook(DocumentSession& document,
    const std::function<void(std::string)>& report_error) {
    try {
        document.spreadsheet->Synchronize();
    } catch (const FormulonAppliedEditError& failure) {
        // Keep the edit in Undo history even though its result is unavailable.
        if (report_error) report_error(failure.what());
    } catch (const std::exception& failure) {
        if (report_error) report_error(failure.what());
        return false;
    }
    document.is_dirty = true;
    return true;
}

void SpreadsheetComponent::MarkChanged() {
    if (!SyncWorkbook(*document_, report_error_)) return;
    document_->spreadsheet->MarkUntrackedEdit(active_sheet_id_);
    reveal_active_sheet_ = true;
}

void SpreadsheetComponent::BeginEdit() {
    const CellRange cell(viewport_.selected, viewport_.selected);
    if (document_->read_only || editing_ || !CurrentSheet().CanEditCell(viewport_.selected) ||
        document_->spreadsheet->HasPivotOutput(active_sheet_id_, cell)) return;
    axis_selection_.reset();
    viewport_.anchor = viewport_.selected;
    viewport_.follow_selection = true;
    draft_address_ = CurrentSheet().ContentAddress(viewport_.selected);
    original_ = CurrentSheet().CellAt(draft_address_);
    draft_ = original_.formula.empty() ? original_.text : original_.formula;
    cursor_ = static_cast<int>(std::min(draft_.size(), static_cast<size_t>(std::numeric_limits<int>::max())));
    editing_ = true;
    input_->TakeFocus();
}

bool SpreadsheetComponent::CanInsertFunction() {
    if (!document_ || document_->read_only) return false;
    const auto address = editing_ ? draft_address_ : CurrentSheet().ContentAddress(viewport_.selected);
    return CurrentSheet().CanEditCell(address) &&
        FormatCategory(CurrentSheet().CellAt(address).format) != NumberFormatCategory::Text &&
        !document_->spreadsheet->HasPivotOutput(active_sheet_id_, CellRange(address, address));
}

bool SpreadsheetComponent::ShowInsertFunctionButton() {
    return request_insert_function_ && SpreadsheetSession::NativeAvailable() && editing_ && !formula_range_pick_ &&
        !draft_.empty() && draft_.front() == '=' && CanInsertFunction();
}

bool SpreadsheetComponent::InsertFunction(std::string expression) {
    if (!CanInsertFunction()) return false;
    const bool insert_at_cursor = editing_ && !draft_.empty() && draft_.front() == '=';
    BeginEdit();
    if (!editing_) return false;
    if (insert_at_cursor) {
        cursor_ = std::max(1, cursor_);
        PasteText(std::move(expression));
    } else {
        draft_ = "=" + expression;
        cursor_ = static_cast<int>(draft_.size());
    }
    return true;
}

void SpreadsheetComponent::BeginFormulaRangePick() {
    formula_range_pick_ = FormulaRangePick{viewport_, axis_selection_};
    axis_selection_.reset();
    viewport_.anchor = viewport_.selected;
}

CellRange SpreadsheetComponent::EndFormulaRangePick() {
    const auto cell = CurrentSheet().ContentAddress(viewport_.selected);
    const auto range = viewport_.anchor == viewport_.selected ? CellRange(cell, cell) : Selection();
    viewport_ = formula_range_pick_->viewport;
    axis_selection_ = formula_range_pick_->axis;
    formula_range_pick_.reset();
    selection_drag_.reset();
    scrollbar_drag_.reset();
    return range;
}

std::optional<bool> SpreadsheetComponent::EditCell(const std::shared_ptr<DocumentSession>& document, uint64_t id,
    CellAddress address, std::string text, const std::function<void(std::string)>& report_error,
    const RecordCellEdit& record) {
    const auto unavailable = [&]() -> std::optional<bool> {
        if (report_error) report_error("The cell is no longer editable.");
        return std::nullopt;
    };
    if (!document || document->read_only || !document->spreadsheet) return unavailable();
    auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(id);
    if (!index) return unavailable();
    auto& sheet = book.At(*index);
    address = sheet.ContentAddress(address);
    const CellRange cell(address, address);
    if (!sheet.CanEditCell(address) || book.HasPivotOutput(id, cell)) return unavailable();
    const auto previous = sheet.CellAt(address);
    const bool sheet_was_dirty = sheet.dirty;
    const bool document_was_dirty = document->is_dirty;
    if (!sheet.SetCell(address, std::move(text), book.date1904)) return false;
    if (!SyncWorkbook(*document, report_error)) {
        book.At(*index).LoadCell(address, previous);
        book.At(*index).dirty = sheet_was_dirty;
        return std::nullopt;
    }
    auto& updated = book.At(*index);
    const auto& current = updated.CellAt(address);
    if (previous == current) {
        updated.dirty = sheet_was_dirty;
        document->is_dirty = document_was_dirty;
        return false;
    }
    book.MarkPivotSourceChanged(id, cell);
    if (record) record(document, id, address, previous, current);
    else book.MarkUntrackedEdit(id);
    return true;
}

bool SpreadsheetComponent::CommitEdit() {
    if (!editing_) return true;
    if (formula_range_pick_) return false;

    const auto& original_text = original_.formula.empty() ? original_.text : original_.formula;
    if (draft_ != original_text) {
        const auto& workbook = *document_->spreadsheet;
        const auto index = workbook.FindSheet(active_sheet_id_);
        if (!index || !(workbook.At(*index).ContentAddress(viewport_.selected) == draft_address_) ||
            !(workbook.At(*index).CellAt(draft_address_) == original_)) {
            if (report_error_) {
                report_error_(CellLabel(draft_address_) +
                    " changed while you were editing. Press Esc to discard the draft.");
            }
            input_->TakeFocus();
            return false;
        }
        const auto changed = EditCell(document_, active_sheet_id_, draft_address_, draft_, report_error_,
            record_cell_edit_);
        if (!changed.has_value()) {
            input_->TakeFocus();
            return false;
        }
        if (*changed && active_sheet_ >= first_sheet_tab_ && active_sheet_ < first_sheet_tab_ + visible_sheet_tabs_) {
            reveal_active_sheet_ = true;
        }
    }
    editing_ = false;
    return true;
}

bool SpreadsheetComponent::OnEvent(Event event) {
    if (!document_) return false;
    if (event.is_mouse()) return HandleMouse(event);
    if (fill_drag_) {
        if (event == Event::Escape) fill_drag_.reset();
        return event != Event::Custom;
    }

    if (editing_ && !formula_range_pick_) {
        if (event == Event::Escape) {
            editing_ = false;
            return true;
        }
        if (event == Event::Return || event == Event::Tab || event == Event::TabReverse) {
            if (!CommitEdit()) return true;
            MoveSelection(event == Event::Return ? 1 : 0,
                event == Event::Tab ? 1 : event == Event::TabReverse ? -1 : 0);
            return true;
        }
        return input_->OnEvent(event);
    }

    const auto shift = [&](const char* key) { return ShortcutKeyMatchesEvent({ShortcutKeyModifier::Shift, key}, event); };
    if (drawing_id_) {
        const int dx = (event == Event::ArrowRight || shift("RIGHT")) - (event == Event::ArrowLeft || shift("LEFT"));
        const int dy = (event == Event::ArrowDown || shift("DOWN")) - (event == Event::ArrowUp || shift("UP"));
        if (event == Event::Return && edit_chart) {
            edit_chart();
            return true;
        }
        if (dx || dy || event == Event::Delete) {
            auto& session = *document_->spreadsheet;
            const bool resize = shift("LEFT") || shift("RIGHT") || shift("UP") || shift("DOWN");
            if (CanChangeSheetLayout() && session.LoadedWorkbook() && record_chart) {
                try {
                    auto& book = *session.Native().Get();
                    const auto charts = SheetCharts(book, active_sheet_);
                    if (std::find(charts.begin(), charts.end(), drawing_id_) != charts.end()) {
                        if (event == Event::Delete) {
                            record_chart(DeleteChart(book, active_sheet_, drawing_id_));
                            drawing_id_ = 0;
                        } else {
                            auto before = CaptureChart(book, active_sheet_, drawing_id_);
                            if (!AdjustDrawing(book, active_sheet_, drawing_id_, dx, dy, resize))
                                throw std::runtime_error("Cannot change chart position or size");
                            record_chart(std::move(before));
                        }
                        return true;
                    }
                } catch (const std::exception& e) {
                    if (report_error_) report_error_(e.what());
                    return true;
                }
            }
            if (event == Event::Delete) return true;
            if (CanChangeSheetLayout() && session.LoadedWorkbook() &&
                AdjustDrawing(*session.Native().Get(), active_sheet_, drawing_id_, dx, dy, resize)) {
                session.MarkUntrackedEdit(active_sheet_id_);
                document_->is_dirty = true;
            } else if (report_error_) report_error_("Cannot change this drawing anchor");
            return true;
        }
        if (event == Event::Escape) { drawing_id_ = 0; return true; }
        if (event == Event::Delete || event == Event::Return || event.is_character()) return true;
    }
    if (shift("UP")) MoveSelection(-1, 0, true);
    else if (shift("DOWN")) MoveSelection(1, 0, true);
    else if (shift("LEFT")) MoveSelection(0, -1, true);
    else if (shift("RIGHT")) MoveSelection(0, 1, true);
    else if (event == Event::ArrowUp) MoveSelection(-1, 0);
    else if (event == Event::ArrowDown) MoveSelection(1, 0);
    else if (event == Event::ArrowLeft || event == Event::TabReverse) MoveSelection(0, -1);
    else if (event == Event::ArrowRight || event == Event::Tab) MoveSelection(0, 1);
    else if (event == Event::PageUp) MoveSelection(-static_cast<int>(viewport_.visible_rows), 0);
    else if (event == Event::PageDown) MoveSelection(static_cast<int>(viewport_.visible_rows), 0);
    else if (formula_range_pick_) return false;
    else if (event == Event::Return) BeginEdit();
    else if (event == Event::Escape && (axis_selection_ || HasCellRange())) MoveSelection(0, 0);
    else if (event == Event::Delete && !document_->read_only) {
        ClearSelectedCell();
    } else if (event.is_character() && !document_->read_only) {
        BeginEdit();
        if (!editing_) return true;
        draft_ = event.character();
        cursor_ = static_cast<int>(draft_.size());
    } else {
        return false;
    }
    return true;
}

} // namespace textlt
