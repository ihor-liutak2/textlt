#include "sheet/spreadsheet_component.hpp"

#include <algorithm>

#include "editor/clipboard_controller.hpp"
#include "editor/document_session.hpp"
#include "sheet/spreadsheet_component/grid_geometry.hpp"

namespace textlt {

using spreadsheet_grid::Shift;

bool SpreadsheetComponent::SelectSearchCell(CellAddress address) {
    if (!CommitEdit()) return false;
    axis_selection_.reset();
    viewport_.selected = viewport_.anchor = address;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = address;
    return true;
}

CellRange SpreadsheetComponent::Selection() const {
    CellRange selected(viewport_.anchor, viewport_.selected);
    if (!document_) return selected;
    const auto& ranges = document_->spreadsheet->At(active_sheet_).MergedRanges();
    bool expanded;
    do {
        expanded = false;
        for (const auto& merged : ranges) {
            if (selected.Contains(merged) || !selected.Intersection(merged)) continue;
            selected = {
                {std::min(selected.First().row, merged.First().row), std::min(selected.First().column, merged.First().column)},
                {std::max(selected.Last().row, merged.Last().row), std::max(selected.Last().column, merged.Last().column)},
            };
            expanded = true;
        }
    } while (expanded);
    return selected;
}

bool SpreadsheetComponent::HasCellRange() const {
    if (!document_) return false;
    const auto range = Selection();
    const auto* merged = document_->spreadsheet->At(active_sheet_).MergedRangeAt(range.First());
    return merged ? !merged->Contains(range) : !range.IsSingleCell();
}

void SpreadsheetComponent::MoveSelection(int rows, int columns, bool extend) {
    if (extend && axis_selection_) {
        auto header = *axis_selection_;
        const int delta = header.axis == SheetAxis::Row ? rows : columns;
        if (delta) {
            header.first = std::min(Shift(header.Position(viewport_.selected), delta), header.Limit() - 1);
            SelectAxisHeader(header, true, false);
            return;
        }
    }
    axis_selection_.reset();
    auto& address = viewport_.selected;
    if (const auto* merged = CurrentSheet().MergedRangeAt(address)) {
        if (rows != 0) address.row = rows < 0 ? merged->First().row : merged->Last().row;
        if (columns != 0) address.column = columns < 0 ? merged->First().column : merged->Last().column;
    }
    const auto previous_row = address.row;
    address.row = std::min(Shift(address.row, rows), Sheet::kMaxRows - 1);
    while (rows && CurrentSheet().hidden_rows.count(address.row)) {
        if (rows < 0 ? address.row == 0 : address.row == Sheet::kMaxRows - 1) {
            address.row = previous_row;
            break;
        }
        address.row = Shift(address.row, rows < 0 ? -1 : 1);
    }
    address.column = std::min(Shift(address.column, columns), Sheet::kMaxColumns - 1);
    if (!extend) viewport_.anchor = address;
    viewport_.follow_selection = true;
    if (!formula_range_pick_) CurrentSheet().cursor = address;
}

const std::string& SpreadsheetComponent::SelectedCellText() {
    const auto& cell = CurrentSheet().CellAt(CurrentSheet().ContentAddress(viewport_.selected));
    return cell.formula.empty() ? cell.text : cell.formula;
}

NumberFormat SpreadsheetComponent::SelectedCellFormat() {
    return CurrentSheet().CellAt(CurrentSheet().ContentAddress(viewport_.selected)).format;
}

bool SpreadsheetComponent::CanEditSelection() {
    if (!document_ || document_->read_only || axis_selection_) return false;
    const auto selection = Selection();
    const auto& workbook = *document_->spreadsheet;
    return !CurrentSheet().HasLockedCells(selection) &&
        !workbook.HasPivotOutput(active_sheet_id_, selection);
}

bool SpreadsheetComponent::CanChangeSheetLayout() const {
    return document_ && !document_->read_only && document_->spreadsheet->CanChangeSheetLayout(active_sheet_id_);
}

SpreadsheetComponent::SelectionState SpreadsheetComponent::SelectionWrap() {
    const auto& sheet = CurrentSheet();
    const bool wrap = sheet.CellAt(sheet.ContentAddress(viewport_.selected)).layout.wrap;
    const bool uniform = Selection().AllOf([&](CellAddress cell) {
        return !(cell == sheet.ContentAddress(cell)) || sheet.CellAt(cell).layout.wrap == wrap;
    });
    if (!uniform) return SelectionState::Mixed;
    return wrap ? SelectionState::On : SelectionState::Off;
}

SpreadsheetComponent::SelectionState SpreadsheetComponent::SelectionLock() {
    const auto& sheet = CurrentSheet();
    const auto selection = Selection();
    if (!sheet.HasLockedCells(selection)) return SelectionState::Off;
    return sheet.IsRangeLocked(selection) ? SelectionState::On : SelectionState::Mixed;
}

bool SpreadsheetComponent::SelectionBorderHidden(CellSide side) {
    const auto& sheet = CurrentSheet();
    return Selection().Edge(side).AllOf([&](CellAddress cell) { return sheet.BorderHidden(cell, side); });
}

bool SpreadsheetComponent::CanEditSelectionBorder(CellSide side) {
    if (!CanEditSelection()) return false;
    const auto& sheet = CurrentSheet();
    return Selection().Edge(side).AllOf([&](CellAddress cell) { return sheet.CanEditBorder(cell, side); });
}

void SpreadsheetComponent::SetSelectionWrap(bool wrap) {
    if (!CanEditSelection()) return;
    if (!CommitEdit()) return;
    auto& sheet = CurrentSheet();
    bool changed = false;
    Selection().ForEach([&](CellAddress cell) { changed |= sheet.SetCellWrap(cell, wrap); });
    if (changed) MarkChanged();
}

void SpreadsheetComponent::SetSelectionLocked(bool locked) {
    if (!CanChangeSheetLayout()) return;
    if (!CommitEdit()) return;
    if (CurrentSheet().SetRangeLocked(Selection(), locked)) MarkChanged();
}

void SpreadsheetComponent::ToggleSelectionBorder(CellSide side) {
    if (!CanEditSelectionBorder(side)) return;
    if (!CommitEdit()) return;
    const bool hide = !SelectionBorderHidden(side);
    auto& sheet = CurrentSheet();
    bool changed = false;
    Selection().Edge(side).ForEach([&](CellAddress cell) { changed |= sheet.SetCellBorderHidden(cell, side, hide); });
    if (changed) MarkChanged();
}

bool SpreadsheetComponent::CanMergeSelection() {
    return CanChangeSheetLayout() && CanEditSelection() && CurrentSheet().CanMerge(Selection());
}

bool SpreadsheetComponent::CanUnmergeSelection() {
    if (!CanChangeSheetLayout() || !CanEditSelection()) return false;
    const auto range = Selection();
    const auto& merged = CurrentSheet().MergedRanges();
    return std::any_of(merged.begin(), merged.end(), [&](const CellRange& part) { return range.Contains(part); });
}

bool SpreadsheetComponent::MergeWouldDiscardValues() {
    return CurrentSheet().HasCoveredValues(Selection());
}

std::function<void(bool)> SpreadsheetComponent::MergeSelectionTarget() const {
    return [document = std::weak_ptr<DocumentSession>(document_), sheet_id = active_sheet_id_, range = Selection(), report_error = report_error_](bool discard) {
        const auto target = document.lock();
        if (!target || target->read_only || !target->spreadsheet) return;
        const auto index = target->spreadsheet->FindSheet(sheet_id);
        if (index && target->spreadsheet->CanChangeSheetLayout(sheet_id) &&
            !target->spreadsheet->HasPivotOutput(sheet_id, range) &&
            target->spreadsheet->At(*index).MergeCells(range, discard)) {
            if (SyncWorkbook(*target, report_error)) target->spreadsheet->MarkUntrackedEdit(sheet_id);
        }
    };
}

void SpreadsheetComponent::UnmergeSelection() {
    if (!CanUnmergeSelection()) return;
    if (!CommitEdit()) return;
    if (CurrentSheet().UnmergeCells(Selection())) MarkChanged();
}

void SpreadsheetComponent::ApplyCellFormat(NumberFormat format, std::optional<CellBorderEdit> border) {
    if (!CanEditSelection()) return;
    if (!CommitEdit()) return;
    auto& sheet = CurrentSheet();
    const bool date1904 = document_->spreadsheet->date1904;
    bool changed = false;
    Selection().ForEach([&](CellAddress cell) { changed |= sheet.SetCellFormat(cell, format, date1904); });
    if (border) {
        Selection().Edge(border->side).ForEach([&](CellAddress cell) {
            changed |= sheet.SetCellBorder(cell, border->side, border->border);
        });
    }
    if (changed) {
        MarkChanged();
        document_->spreadsheet->MarkPivotSourceChanged(active_sheet_id_, Selection());
    }
}

void SpreadsheetComponent::ClearSelectedCell() {
    if (EditCell(document_, active_sheet_id_, viewport_.selected, {}, report_error_, record_cell_edit_).value_or(false)) {
        reveal_active_sheet_ = true;
    }
}

std::function<void(std::string)> SpreadsheetComponent::CellPasteTarget() const {
    return [document = std::weak_ptr<DocumentSession>(document_), id = active_sheet_id_, address = viewport_.selected,
        report_error = report_error_, record = record_cell_edit_](std::string text) {
        EditCell(document.lock(), id, address, ClipboardController::NormalizeText(text), report_error, record);
    };
}

} // namespace textlt
