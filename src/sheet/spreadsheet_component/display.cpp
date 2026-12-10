#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "editor/document_session.hpp"
#include "editor_utils.hpp"
#include "theme.hpp"
#include "ui_button.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {

using namespace ftxui;

std::string SpreadsheetComponent::ColumnLabel(size_t column) {
    std::string result;
    do {
        result.push_back(static_cast<char>('A' + column % 26));
        if (column < 26) break;
        column = column / 26 - 1;
    } while (true);
    std::reverse(result.begin(), result.end());
    return result;
}

std::string SpreadsheetComponent::CellLabel(CellAddress address) {
    return ColumnLabel(address.column) + std::to_string(address.row + 1);
}

std::string SpreadsheetComponent::DisplayText(std::string_view value, int width) {
    std::string first_line;
    // Bound the text passed to the renderer even if a cell contains a large field.
    for (char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (character == '\r' || character == '\n') {
            first_line += "↵";
            break;
        }
        first_line += byte < 32 || byte == 127 ? ' ' : character;
        if (first_line.size() >= static_cast<size_t>(4 * width + 4) &&
            (byte & 0xC0) != 0x80) {
            // Drop the final UTF-8 lead byte if the preview ends at this byte.
            if (byte >= 0xC0) first_line.pop_back();
            break;
        }
    }
    return VisibleLabel(first_line, 0, width);
}

std::vector<std::string> SpreadsheetComponent::CellLines(std::string_view value, int width, int height, bool wrap) {
    std::vector<std::string> lines;
    if (width <= 0 || value.empty()) return lines;

    // Limit rendering work to the part of the text that can reach the viewport.
    size_t end = std::min(value.size(), 4 * (static_cast<size_t>(width) + 1) * height);
    while (end < value.size() && utils::IsUtf8ContinuationByte(value[end])) --end;
    std::string preview(value.substr(0, end));
    for (char& byte : preview) {
        const auto character = static_cast<unsigned char>(byte);
        if ((character < 32 && byte != '\r' && byte != '\n') || character == 127) byte = ' ';
    }

    std::string_view remaining = preview;
    while (static_cast<int>(lines.size()) < height) {
        const auto newline = remaining.find_first_of("\r\n");
        const auto line = remaining.substr(0, newline);
        if (wrap) {
            const std::string paragraph(line);
            for (const auto& segment : utils::BuildUtf8WrapSegmentsLimited(paragraph, width, height - lines.size())) {
                lines.push_back(paragraph.substr(segment.start, segment.end - segment.start));
            }
        } else {
            lines.push_back(VisibleLabel(std::string(line), 0, width));
        }
        if (newline == remaining.npos) break;
        const bool crlf = remaining.substr(newline, 2) == "\r\n";
        remaining.remove_prefix(newline + (crlf ? 2 : 1));
    }
    return lines;
}

int SpreadsheetComponent::ColumnWidth(const Sheet& sheet, size_t column) const {
    return sheet.column_widths.At(column, options_.default_column_width);
}

std::optional<std::string> SpreadsheetComponent::GridCellValue(const Cell& cell) const {
    if (ShowsFormula(cell)) return cell.formula;
    return DisplayCellValue(cell, document_->spreadsheet->date1904);
}

int SpreadsheetComponent::RangeWidth(const Sheet& sheet, const CellRange& range) const {
    int width = 0;
    for (size_t column = range.First().column; column <= range.Last().column; ++column) {
        width += ColumnWidth(sheet, column);
    }
    return width;
}

int SpreadsheetComponent::RowHeight(size_t row) {
    const auto& sheet = CurrentSheet();
    int height = sheet.row_heights.At(row);
    const auto& cells = sheet.Cells();
    for (auto cell = cells.lower_bound({row, 0});
        cell != cells.end() && cell->first.row == row && height < Sheet::kMaxRowHeight; ++cell) {
        if (!cell->second.layout.wrap) continue;
        const auto* merged = sheet.MergedRangeAt(cell->first);
        if (merged && (!(merged->First() == cell->first) || merged->Last().row != row)) continue;
        const auto formatted = GridCellValue(cell->second);
        const auto& value = formatted ? *formatted : cell->second.text;
        const int width = merged ? RangeWidth(sheet, *merged) : ColumnWidth(sheet, cell->first.column);
        const auto lines = CellLines(value, width - 3, Sheet::kMaxRowHeight, true);
        height = std::max(height, static_cast<int>(lines.size()));
    }
    return height;
}

std::string SpreadsheetComponent::AxisAddress(SheetAxisRange axis) {
    const auto label = [&](size_t index) {
        return axis.axis == SheetAxis::Row ? std::to_string(index + 1) : ColumnLabel(index);
    };
    return label(axis.first) + ":" + label(axis.first + axis.count - 1);
}

std::string SpreadsheetComponent::AddressLabel() const {
    if (axis_selection_) return AxisAddress(*axis_selection_);
    const auto selection = Selection();
    const auto first = CellLabel(selection.First());
    return selection.IsSingleCell() ? first : first + ":" + CellLabel(selection.Last());
}

Element SpreadsheetComponent::OnRender() {
    if (!document_) return emptyElement();
    auto cell_value = formula_range_pick_ ? text("Select cells  ·  Enter to use  ·  Esc to cancel")
        : editing_ ? input_->Render() : text(DisplayText(SelectedCellText(), 160));
    if (fill_drag_) {
        if (const auto destination = fill_drag_->Destination()) {
            cell_value = text("Fill " + CellLabel(destination->First()) + ":" + CellLabel(destination->Last()));
        }
    }
    const auto lock = SelectionLock();
    const auto& workbook = *document_->spreadsheet;
    const auto result = workbook.ResultStatus(active_sheet_, CurrentSheet().ContentAddress(viewport_.selected));
    const char* calculation = result == FormulaResultStatus::Stale ? " Manual · Stale result "
        : result == FormulaResultStatus::Missing ? " Manual · No result "
        : workbook.IsManualCalculation() ? " Manual " : "";
    const auto pivot = SelectedPivot();
    auto pivot_label = emptyElement();
    if (pivot) {
        const bool stale = document_->spreadsheet->pivots[*pivot].needs_refresh;
        pivot_label = text(stale ? " Pivot table · Refresh needed  " : " Pivot table  ") | color(theme_.gutter);
    }
    auto insert_function = ShowInsertFunctionButton()
        ? hbox({RenderRoleButton(theme_, ButtonRole::Utility, "f(x)", false, {}, ButtonSize::Compact) |
                    reflect(insert_function_box_), text(" ")})
        : emptyElement();
    return vbox({
        hbox({
            text(" " + AddressLabel() + " ") | bold,
            lock == SelectionState::Off ? emptyElement()
                : text(lock == SelectionState::On ? "[Locked] " : "[Partially locked] "),
            pivot_label,
            text(calculation) | color(theme_.gutter),
            pending_axis_cut_ ? text(" Cut " + AxisAddress(*pending_axis_cut_) + " ") | color(theme_.modal_accent)
                : emptyElement(),
            text(compact_grid_ ? "  " : "│ ") | color(theme_.gutter),
            insert_function,
            cell_value | xflex | reflect(input_box_),
        }) | size(HEIGHT, EQUAL, 1),
        RenderGrid() | flex,
        RenderSheetTabs(),
    }) | bgcolor(theme_.background) | reflect(bounds_);
}

} // namespace textlt
