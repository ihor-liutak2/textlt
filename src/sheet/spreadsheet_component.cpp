#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "editor/document_session.hpp"
#include "ftxui/component/event.hpp"
#include "shortcut_key.hpp"

namespace textlt {

using namespace ftxui;

SpreadsheetComponent::SpreadsheetComponent(const Theme& theme, RequestFill request_fill)
    : theme_(theme), request_fill_(std::move(request_fill)) {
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
    CommitEdit();
    scrollbar_drag_.reset();
    resize_drag_.reset();
    selection_drag_.reset();
    fill_drag_.reset();
    fill_handle_ = {0, -1, 0, -1};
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
            options_ = {};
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
    if (!index || document_->read_only) return false;
    const auto& workbook = *document_->spreadsheet;
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
    if (workbook.PreservesOriginalXlsx()) return true;
#endif
    return workbook.pivots[*index].editable;
}

void SpreadsheetComponent::UseCompactGrid() {
    if (compact_grid_) return;
    compact_grid_ = true;
    options_ = {false, false, false};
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

void SpreadsheetComponent::MarkChanged() {
    document_->is_dirty = true;
    reveal_active_sheet_ = true;
}

void SpreadsheetComponent::BeginEdit() {
    const CellRange cell(viewport_.selected, viewport_.selected);
    if (document_->read_only || editing_ || !CurrentSheet().CanEditCell(viewport_.selected) ||
        document_->spreadsheet->HasPivotOutput(active_sheet_id_, cell) ||
        (document_->spreadsheet->PreservesOriginalXlsx() &&
            document_->spreadsheet->HasOriginalFormula(active_sheet_id_, cell))) return;
    axis_selection_.reset();
    viewport_.anchor = viewport_.selected;
    viewport_.follow_selection = true;
    draft_ = SelectedCellText();
    original_ = draft_;
    draft_address_ = CurrentSheet().ContentAddress(viewport_.selected);
    cursor_ = static_cast<int>(std::min(draft_.size(), static_cast<size_t>(std::numeric_limits<int>::max())));
    editing_ = true;
    input_->TakeFocus();
}

void SpreadsheetComponent::CommitEdit() {
    if (!editing_) return;
    auto& workbook = *document_->spreadsheet;
    const auto index = workbook.FindSheet(active_sheet_id_);
    if (index && !document_->read_only && draft_ != original_ &&
        !workbook.HasPivotOutput(active_sheet_id_, {draft_address_, draft_address_}) &&
        !(workbook.PreservesOriginalXlsx() &&
            workbook.HasOriginalFormula(active_sheet_id_, {draft_address_, draft_address_})) &&
        workbook.At(*index).SetCell(draft_address_, std::move(draft_), workbook.date1904)) {
        document_->is_dirty = true;
        workbook.MarkPivotSourceChanged(active_sheet_id_, {draft_address_, draft_address_});
        if (active_sheet_ >= first_sheet_tab_ && active_sheet_ < first_sheet_tab_ + visible_sheet_tabs_) {
            reveal_active_sheet_ = true;
        }
    }
    editing_ = false;
}

bool SpreadsheetComponent::OnEvent(Event event) {
    if (!document_) return false;
    if (event.is_mouse()) return HandleMouse(event);
    if (fill_drag_) {
        if (event == Event::Escape) fill_drag_.reset();
        return event != Event::Custom;
    }

    if (editing_) {
        if (event == Event::Escape) {
            editing_ = false;
            return true;
        }
        if (event == Event::Return || event == Event::Tab || event == Event::TabReverse) {
            CommitEdit();
            MoveSelection(event == Event::Return ? 1 : 0,
                event == Event::Tab ? 1 : event == Event::TabReverse ? -1 : 0);
            return true;
        }
        return input_->OnEvent(event);
    }

    const auto shift = [&](const char* key) { return ShortcutKeyMatchesEvent({ShortcutKeyModifier::Shift, key}, event); };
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
