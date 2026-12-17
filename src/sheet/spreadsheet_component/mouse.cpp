#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <utility>

#include "editor/document_session.hpp"
#include "ftxui/component/event.hpp"
#include "sheet/spreadsheet_component/grid_geometry.hpp"

namespace textlt {

using namespace ftxui;
using spreadsheet_grid::IsDragRelease;
using spreadsheet_grid::kRowLabelWidth;
using spreadsheet_grid::ScrollbarUnits;
using spreadsheet_grid::Shift;

int SpreadsheetComponent::RowGutterWidth() const {
    // Keep a column for the first cell's left border when row headers are hidden.
    return options_.show_row_headers ? kRowLabelWidth : 1;
}

Box SpreadsheetComponent::SelectedCellBox() const {
    for (const auto& column : grid_columns_) {
        if (column.index != viewport_.selected.column) continue;
        for (const auto& row : grid_rows_)
            if (row.index == viewport_.selected.row) return {column.first, column.last, row.first, row.last};
    }
    return {0, -1, 0, -1};
}

int SpreadsheetComponent::RowResizeEdge(const GridSpan& row) const {
    return row.last + static_cast<int>((!compact_grid_ || options_.horizontal_gridlines) &&
        row.last < grid_box_.y_max);
}

bool SpreadsheetComponent::HandleResizeMouse(const Event& event) {
    const auto mouse = Event(event).mouse();
    auto& sheet = CurrentSheet();
    if (resize_drag_) {
        const auto& drag = *resize_drag_;
        if (mouse.motion == Mouse::Moved || mouse.motion == Mouse::Released) {
            auto& sizes = drag.column ? sheet.column_widths : sheet.row_heights;
            const int position = drag.column ? mouse.x : mouse.y;
            const int size = position == drag.start ? drag.initial_size : drag.displayed_size + position - drag.start;
            const auto default_width = drag.column ? options_.default_column_width : std::nullopt;
            if (sizes.Set(drag.index, size, default_width)) {
                sheet.dirty = true;
                MarkChanged();
            }
        }
        if (mouse.motion == Mouse::Released) resize_drag_.reset();
        return true;
    }

    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed ||
        !grid_box_.Contain(mouse.x, mouse.y)) return false;
    const bool column = options_.show_column_headers && mouse.y == grid_box_.y_min;
    const int row_gutter_end = grid_box_.x_min + RowGutterWidth() - 1;
    const bool row = options_.show_row_headers && mouse.x <= row_gutter_end &&
        (!compact_grid_ || options_.horizontal_gridlines || mouse.x == row_gutter_end);
    if (!CanChangeSheetLayout() || (!column && !row)) return false;

    const auto& spans = column ? grid_columns_ : grid_rows_;
    const auto span = std::find_if(spans.begin(), spans.end(), [&](const GridSpan& span) {
        return span.complete && (column ? mouse.x == span.last : mouse.y == RowResizeEdge(span));
    });
    if (span == spans.end()) return false;
    auto capture = CaptureMouse(event);
    if (!capture) return false;

    if (!CommitEdit()) return true;
    viewport_.follow_selection = false;
    const int initial = column ? ColumnWidth(CurrentSheet(), span->index) : CurrentSheet().row_heights.At(span->index);
    resize_drag_ = ResizeDrag{column, span->index, column ? mouse.x : mouse.y, initial,
        column ? initial : RowHeight(span->index), std::move(capture)};
    return true;
}

bool SpreadsheetComponent::HandleScrollbarMouse(const Event& event) {
    const auto mouse = Event(event).mouse();
    if (scrollbar_drag_ && mouse.motion == Mouse::Released) {
        scrollbar_drag_.reset();
        return true;
    }

    const bool horizontal = scrollbar_drag_ ? dragging_horizontal_
        : horizontal_scrollbar_.box.Contain(mouse.x, mouse.y);
    const auto& bar = horizontal ? horizontal_scrollbar_ : vertical_scrollbar_;
    const auto& metrics = bar.metrics;
    auto& offset = horizontal ? viewport_.first_column : viewport_.first_row;
    const int position = horizontal ? mouse.x - bar.box.x_min : mouse.y - bar.box.y_min;
    if (scrollbar_drag_) {
        if (mouse.motion == Mouse::Moved && metrics.Travel() > 0) {
            const int thumb = std::clamp(position - scrollbar_grab_, 0, metrics.Travel());
            if (thumb != metrics.thumb_start) offset = static_cast<size_t>(metrics.OffsetForThumb(thumb));
        }
        return true;
    }

    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed ||
        !bar.box.Contain(mouse.x, mouse.y)) return false;
    if (metrics.Travel() <= 0 || metrics.max_offset == 0) return true;

    if (!formula_range_pick_ && !CommitEdit()) return true;
    viewport_.follow_selection = false;
    const int relative = position - metrics.thumb_start;
    if (relative >= 0 && relative < metrics.thumb_length) {
        scrollbar_drag_ = CaptureMouse(event);
        dragging_horizontal_ = horizontal;
        scrollbar_grab_ = relative;
    } else {
        const auto page = horizontal ? viewport_.visible_columns : viewport_.visible_rows;
        const int step = ScrollbarUnits(page);
        offset = std::min(Shift(offset, relative < 0 ? -step : step),
            static_cast<size_t>(metrics.max_offset));
    }
    return true;
}

bool SpreadsheetComponent::HandleMouse(Event event) {
    const auto& mouse = event.mouse();
    if (mouse.button == Mouse::Left && mouse.motion == Mouse::Pressed) {
        drawing_id_ = 0;
        if (mouse.meta && hit_drawing_ && !editing_ && !formula_range_pick_ &&
            !grid_columns_.empty() && !grid_rows_.empty() && grid_box_.Contain(mouse.x, mouse.y) &&
            mouse.x >= grid_columns_.front().first && mouse.y >= grid_rows_.front().first) {
            drawing_id_ = hit_drawing_(mouse.x, mouse.y);
            if (drawing_id_) return true;
        }
    }
    if (fill_drag_) return HandleFillDrag(mouse);
    if (selection_drag_) return HandleSelectionDrag(mouse);
    if ((!formula_range_pick_ && HandleResizeMouse(event)) || HandleScrollbarMouse(event)) return true;
    if (!bounds_.Contain(mouse.x, mouse.y)) return false;
    const bool vertical_wheel = mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelDown;
    const bool horizontal_wheel = mouse.button == Mouse::WheelLeft || mouse.button == Mouse::WheelRight;
    if (vertical_wheel || horizontal_wheel) {
        if (!formula_range_pick_ && !CommitEdit()) return true;
        auto& offset = horizontal_wheel || mouse.shift ? viewport_.first_column : viewport_.first_row;
        offset = Shift(offset, mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelLeft ? -3 : 3);
        viewport_.follow_selection = false;
        return true;
    }
    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed) return false;
    if (formula_range_pick_) {
        if (const auto address = DragAddress(mouse, true)) {
            if (!mouse.shift) viewport_.anchor = *address;
            viewport_.selected = *address;
            viewport_.follow_selection = true;
            selection_drag_ = CaptureMouse(event);
        }
        return true;
    }
    if (open_filter && !formula_range_pick_) {
        for (const auto& column : grid_columns_) {
            if (!column.complete || column.last - column.first < 2 || mouse.x != column.last - 1) continue;
            for (const auto& row : grid_rows_) {
                if (mouse.y == row.first && CurrentSheet().filter_buttons.count({row.index, column.index})) {
                    if (SelectGridPosition(mouse.x, mouse.y, false)) open_filter();
                    return true;
                }
            }
        }
    }
    if (fill_handle_.Contain(mouse.x, mouse.y) && BeginFillDrag(event)) return true;

    if (HandleSheetTabs(mouse.x, mouse.y)) return true;

    if (insert_function_box_.Contain(mouse.x, mouse.y) && ShowInsertFunctionButton()) {
        request_insert_function_();
        return true;
    }
    if (input_box_.Contain(mouse.x, mouse.y)) {
        const bool was_editing = editing_;
        BeginEdit();
        if (was_editing) input_->OnEvent(event);
        return true;
    }

    if (mouse.shift) {
        if (const auto header = AxisHeaderAt(mouse.x, mouse.y)) {
            SelectAxisHeader(*header, true, false);
            return true;
        }
    }

    if (SelectGridPosition(mouse.x, mouse.y, false) &&
        mouse.x >= grid_box_.x_min + RowGutterWidth() &&
        (!options_.show_column_headers || mouse.y > grid_box_.y_min)) {
        selection_drag_ = CaptureMouse(event);
    }
    return true;
}

bool SpreadsheetComponent::HandleSelectionDrag(const Mouse& mouse) {
    const bool release = IsDragRelease(mouse);
    if (mouse.motion != Mouse::Moved && !release) return true;
    if (const auto address = DragAddress(mouse, release)) {
        viewport_.selected = *address;
        viewport_.follow_selection = true;
        if (!formula_range_pick_) CurrentSheet().cursor = *address;
    }
    if (release) selection_drag_.reset();
    return true;
}

std::optional<CellAddress> SpreadsheetComponent::DragAddress(const Mouse& mouse, bool release) const {
    if (grid_rows_.empty() || grid_columns_.empty()) return std::nullopt;
    const bool outside = mouse.y < grid_rows_.front().first || mouse.y > grid_rows_.back().last ||
        mouse.x < grid_columns_.front().first || mouse.x > grid_columns_.back().last;
    if (release && outside) return std::nullopt;
    const auto index_at = [](const auto& spans, int coordinate, size_t limit) {
        if (coordinate < spans.front().first) return Shift(spans.front().index, -1);
        if (coordinate > spans.back().last) return std::min(limit - 1, spans.back().index + 1);
        const auto next = std::lower_bound(spans.begin(), spans.end(), coordinate,
            [](const GridSpan& span, int point) { return span.last < point; });
        return coordinate < next->first ? next->index - 1 : next->index;
    };
    return CellAddress{index_at(grid_rows_, mouse.y, Sheet::kMaxRows),
        index_at(grid_columns_, mouse.x, Sheet::kMaxColumns)};
}

bool SpreadsheetComponent::SelectGridPosition(int x, int y, bool context_menu) {
    if (!grid_box_.Contain(x, y) || (!options_.show_row_headers && x < grid_box_.x_min + RowGutterWidth())) {
        return false;
    }
    const auto column = std::find_if(grid_columns_.begin(), grid_columns_.end(),
        [&](const GridSpan& span) { return span.Contains(x); });
    auto row = std::find_if(grid_rows_.begin(), grid_rows_.end(),
        [&](const GridSpan& span) { return span.Contains(y); });
    if (row == grid_rows_.end() && column != grid_columns_.end()) {
        const auto upper = std::find_if(grid_rows_.begin(), grid_rows_.end(),
            [&](const GridSpan& span) { return span.last + 1 == y; });
        if (upper != grid_rows_.end()) {
            const auto* merged = CurrentSheet().MergedRangeAt({upper->index, column->index});
            if (merged && merged->Last().row > upper->index) row = upper;
        }
    }
    if (context_menu && (column == grid_columns_.end() || row == grid_rows_.end())) return false;
    const bool column_header = options_.show_column_headers && y == grid_box_.y_min && column != grid_columns_.end();
    if (!column_header && row == grid_rows_.end()) return false;

    if (!CommitEdit()) return false;
    axis_selection_.reset();
    auto address = viewport_.selected;
    if (row != grid_rows_.end()) address.row = row->index;
    if (column != grid_columns_.end()) address.column = column->index;
    if (context_menu && Selection().Contains(address)) return true;
    viewport_.selected = viewport_.anchor = address;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = viewport_.selected;
    return true;
}

std::optional<SheetAxisRange> SpreadsheetComponent::AxisHeaderAt(int x, int y) const {
    if (!document_ || !grid_box_.Contain(x, y)) return {};
    const bool in_gutter = x < grid_box_.x_min + RowGutterWidth();
    const bool in_header = options_.show_column_headers && y == grid_box_.y_min;
    if (in_gutter ? !options_.show_row_headers || in_header : !in_header) return {};
    const auto& spans = in_gutter ? grid_rows_ : grid_columns_;
    const int position = in_gutter ? y : x;
    for (const auto& span : spans) {
        if (span.Contains(position)) return SheetAxisRange{in_gutter ? SheetAxis::Row : SheetAxis::Column, span.index};
    }
    return {};
}

bool SpreadsheetComponent::SelectAxisHeader(SheetAxisRange header, bool extend, bool keep_selection) {
    if (!CommitEdit()) return false;
    const bool same_axis = axis_selection_ && header.axis == axis_selection_->axis;
    if (same_axis && keep_selection && header.first >= axis_selection_->first &&
        header.first < axis_selection_->first + axis_selection_->count) return true;
    if (!extend) axis_anchor_ = header.first;
    else if (!same_axis) axis_anchor_ = header.Position(viewport_.selected);
    const auto first = std::min(axis_anchor_, header.first);
    axis_selection_ = SheetAxisRange{header.axis, first, std::max(axis_anchor_, header.first) - first + 1};
    viewport_.selected = header.Offset(viewport_.selected, header.first);
    viewport_.anchor = viewport_.selected;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = viewport_.selected;
    return true;
}

void SpreadsheetComponent::UpdateAfterAxisEdit() {
    viewport_.follow_selection = true;
    reveal_active_sheet_ = true;
}

bool SpreadsheetComponent::SelectContextCellAt(int x, int y) {
    return document_ && SelectGridPosition(x, y, true);
}

} // namespace textlt
