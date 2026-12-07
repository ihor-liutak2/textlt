#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "editor/document_session.hpp"
#include "editor_utils.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "shortcut_key.hpp"
#include "theme.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {
namespace {

using namespace ftxui;

constexpr int kRowLabelWidth = 7;
constexpr int kRowGap = 1;
constexpr int kMinSheetNameWidth = 3;
constexpr int kMaxSheetNameWidth = 25;
constexpr int kSheetTabGap = 2;
constexpr int kSheetTabSuffixWidth = 1 + kSheetTabGap;

std::string ColumnLabel(size_t column) {
    std::string result;
    do {
        result.push_back(static_cast<char>('A' + column % 26));
        if (column < 26) break;
        column = column / 26 - 1;
    } while (true);
    std::reverse(result.begin(), result.end());
    return result;
}

std::string CellLabel(CellAddress address) {
    return ColumnLabel(address.column) + std::to_string(address.row + 1);
}

std::string DisplayText(std::string_view value, int width) {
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

std::vector<std::string> CellLines(std::string_view value, int width, int height, bool wrap) {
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

int RangeWidth(const Sheet& sheet, const CellRange& range) {
    int width = 0;
    for (size_t column = range.First().column; column <= range.Last().column; ++column) {
        width += sheet.column_widths.At(column);
    }
    return width;
}

size_t Shift(size_t position, int amount) {
    if (amount < 0) return position - std::min(position, static_cast<size_t>(-amount));
    return position + static_cast<size_t>(amount);
}

int ScrollbarUnits(size_t value) {
    return static_cast<int>(std::min(value, static_cast<size_t>(std::numeric_limits<int>::max())));
}

bool IsDragRelease(const Mouse& mouse) {
    return mouse.motion == Mouse::Released && (mouse.button == Mouse::Left || mouse.button == Mouse::None);
}

} // namespace

class SpreadsheetComponent::GridNode final : public ftxui::Node {
public:
    explicit GridNode(SpreadsheetComponent& component) : component_(component) {}

private:
    void ComputeRequirement() override {
        requirement_.min_y = 0;
        requirement_.flex_grow_y = 1;
        requirement_.flex_grow_x = 1;
    }

    void SetBox(Box box) override {
        Node::SetBox(box);
        children_.clear();
        auto& component = component_;
        auto& rows = component.grid_rows_;
        auto& columns = component.grid_columns_;
        rows.clear();
        columns.clear();
        component.vertical_scrollbar_ = {};
        component.horizontal_scrollbar_ = {};
        component.fill_handle_ = {0, -1, 0, -1};
        component.grid_box_ = box;
        if (box.IsEmpty()) return;

        auto& view = component.viewport_;
        const auto& sheet = component.CurrentSheet();
        const auto selection = component.Selection();
        const auto* fill = component.fill_drag_ ? &*component.fill_drag_ : nullptr;
        const auto destination = fill ? fill->Destination() : std::nullopt;
        const CellFillSeries* preview = nullptr;
        if (destination) {
            const auto candidate = std::find_if(fill->choices.begin(), fill->choices.end(), [&](const CellFillSeries& series) {
                return series.value_at(fill->seeds.Area() + destination->Area() - 1).has_value();
            });
            if (candidate != fill->choices.end()) preview = &*candidate;
        }
        const int height = box.y_max - box.y_min + 1;
        const int pane_width = BoxWidth(box);
        const bool show_vertical = pane_width > kRowLabelWidth + 2 && height > 1 + kRowGap;
        const bool show_horizontal = pane_width > kRowLabelWidth + 2 && height > 2 + kRowGap;
        const Box grid{box.x_min, box.x_max - static_cast<int>(show_vertical), box.y_min,
            box.y_max - static_cast<int>(show_horizontal)};
        component.grid_box_ = grid;
        const int row_start = grid.y_min + 1 + kRowGap;
        const int column_start = grid.x_min + kRowLabelWidth;
        const int row_space = grid.y_max - row_start + 1;
        const int column_space = grid.x_max - column_start + 1;

        std::map<size_t, int> row_heights;
        const auto row_height = [&](size_t row) {
            auto [entry, inserted] = row_heights.try_emplace(row);
            if (inserted) entry->second = component.RowHeight(row);
            return entry->second;
        };
        const auto column_width = [&](size_t column) { return sheet.column_widths.At(column); };
        const auto focus = fill ? fill->end : view.selected;
        LayoutAxis(rows, row_start, row_space, row_height, kRowGap, Sheet::kMaxRows,
            view.first_row, view.follow_selection ? focus.row : view.first_row);
        LayoutAxis(columns, column_start, column_space, column_width, 0, Sheet::kMaxColumns,
            view.first_column, view.follow_selection ? focus.column : view.first_column);
        view.visible_rows = VisibleCount(rows);
        view.visible_columns = VisibleCount(columns);

        const int gutter_width = std::min(kRowLabelWidth, BoxWidth(grid));
        AddCell(grid.x_min, grid.y_min, gutter_width, "", true, false, true, component.options_.vertical_gridlines);
        for (const auto& column : columns) {
            AddCell(column.first, grid.y_min, column.last - column.first + 1,
                ColumnLabel(column.index), true, false, column.complete, component.options_.vertical_gridlines);
        }
        if (grid.y_min < grid.y_max) AddRule(grid, grid.y_min + 1, gutter_width, std::nullopt);

        for (const auto& row : rows) {
            const int resize_edge = component.RowResizeEdge(row);
            const bool left = columns.empty() ? component.options_.vertical_gridlines
                : VerticalBorder(row.index, columns.front().index, CellSide::Left);
            for (int y = row.first; y <= row.last; ++y) {
                AddCell(grid.x_min, y, gutter_width, y == row.first ? std::to_string(row.index + 1) : "",
                    true, false, true, left);
            }
            for (const auto& column : columns) {
                const CellAddress address{row.index, column.index};
                const int width = column.last - column.first + 1;
                const bool right = VerticalBorder(row.index, column.index, CellSide::Right);
                if (sheet.MergedRangeAt(address)) {
                    for (int y = row.first; y <= row.last; ++y) {
                        AddCell(column.first, y, width, "", false, false, column.complete, right);
                    }
                    continue;
                }
                const int text_width = std::max(0, width - 3);
                const auto& cell = sheet.CellAt(address);
                const bool preview_cell = preview && destination->Contains(address);
                if (preview_cell) {
                    const size_t index = fill->seeds.Area() + address.row - destination->First().row +
                        address.column - destination->First().column;
                    const auto value = preview->value_at(index);
                    for (int y = row.first; y <= row.last; ++y) {
                        AddCell(column.first, y, width, y == row.first && value ? *value : "",
                            false, true, column.complete, right);
                    }
                    continue;
                }
                auto formatted = DisplayCellValue(cell, component.document_->spreadsheet->date1904);
                if (formatted && !formatted->empty() && FormatCategory(cell.format) == NumberFormatCategory::Accounting) {
                    const int padding = std::max(0, text_width - string_width(*formatted));
                    formatted->insert(formatted->front() == '$' ? 1 : 0, static_cast<size_t>(padding), ' ');
                }
                const std::string_view value = formatted ? *formatted : cell.text;
                const bool selected = selection.Contains(address);
                const bool active_in_range = !selection.IsSingleCell() && address == view.selected;
                if (!cell.layout.wrap && row_height(row.index) == 1) {
                    AddCell(column.first, row.first, width, DisplayText(value, text_width), false, selected,
                        column.complete, right, active_in_range);
                    continue;
                }
                const auto lines = CellLines(value, column_width(column.index) - 3,
                    row.last - row.first + 1, cell.layout.wrap);
                for (int y = row.first; y <= row.last; ++y) {
                    const auto line = static_cast<size_t>(y - row.first);
                    AddCell(column.first, y, width, line < lines.size() ? lines[line] : "", false, selected,
                        column.complete, right, active_in_range);
                }
            }
            if (resize_edge > row.last) AddRule(grid, resize_edge, gutter_width, row.index);
        }
        for (const auto& merged : sheet.MergedRanges()) AddMergedCell(merged, selection);
        if (!component.editing_ && !fill && !component.document_->read_only) AddFillHandle(selection);

        view.scroll_rows = std::min(Sheet::kMaxRows, std::max({view.scroll_rows, sheet.RowCount(),
            sheet.row_heights.Extent(), view.selected.row + 1, view.first_row + view.visible_rows,
            2 * view.visible_rows}));
        view.scroll_columns = std::min(Sheet::kMaxColumns, std::max({view.scroll_columns, sheet.ColumnCount(),
            sheet.column_widths.Extent(), view.selected.column + 1, view.first_column + view.visible_columns,
            2 * view.visible_columns}));
        if (show_vertical) {
            const Box track{box.x_max, box.x_max, grid.y_min + 1, grid.y_max};
            const auto last_page = FitStart(0, view.scroll_rows - 1, row_space, row_height, kRowGap);
            component.vertical_scrollbar_ = {track, ScrollbarMetrics(track.y_max - track.y_min + 1,
                ScrollbarUnits(view.visible_rows), ScrollbarUnits(last_page + view.visible_rows),
                ScrollbarUnits(view.first_row))};
            AddScrollbar(component.vertical_scrollbar_, false);
        }
        if (show_horizontal) {
            const Box track{column_start, grid.x_max, box.y_max, box.y_max};
            const auto last_page = FitStart(0, view.scroll_columns - 1, column_space, column_width, 0);
            component.horizontal_scrollbar_ = {track, ScrollbarMetrics(BoxWidth(track),
                ScrollbarUnits(view.visible_columns), ScrollbarUnits(last_page + view.visible_columns),
                ScrollbarUnits(view.first_column))};
            AddScrollbar(component.horizontal_scrollbar_, true);
        }
    }

    template <typename SizeAt>
    static size_t FitStart(size_t first, size_t last, int space, const SizeAt& size_at, int gap) {
        space -= size_at(last);
        while (last > first) {
            const int previous = size_at(last - 1) + gap;
            if (previous > space) break;
            space -= previous;
            --last;
        }
        return last;
    }

    template <typename SizeAt>
    static void LayoutAxis(std::vector<GridSpan>& spans, int start, int space, const SizeAt& size_at,
        int gap, size_t limit, size_t& first, size_t selection) {
        if (space <= 0) return;
        selection = std::min(selection, limit - 1);
        first = std::min(FitStart(std::min(first, selection), selection, space, size_at, gap),
            FitStart(0, limit - 1, space, size_at, gap));
        for (size_t index = first; index < limit && space > 0; ++index) {
            const int size = size_at(index);
            spans.push_back({index, start, start + std::min(size, space) - 1, size <= space});
            start += size + gap;
            space -= size + gap;
        }
    }

    static size_t VisibleCount(const std::vector<GridSpan>& spans) {
        return std::max<size_t>(1, spans.size() - static_cast<size_t>(!spans.empty() && !spans.back().complete));
    }

    void AddScrollbar(const Scrollbar& scrollbar, bool horizontal) {
        const auto& [box, metrics] = scrollbar;
        const auto& theme = component_.theme_;
        for (int step = 0; step < metrics.length; ++step) {
            const bool thumb = step >= metrics.thumb_start && step < metrics.thumb_start + metrics.thumb_length;
            auto element = text(horizontal ? (thumb ? "━" : "─") : (thumb ? "┃" : "│"))
                | color(thumb ? theme.menu_foreground : theme.gutter);
            const int x = box.x_min + (horizontal ? step : 0);
            const int y = box.y_min + (horizontal ? 0 : step);
            element->ComputeRequirement();
            element->SetBox({x, x, y, y});
            children_.push_back(std::move(element));
        }
    }

    bool VerticalBorder(size_t row, size_t column, CellSide side) const {
        return component_.options_.vertical_gridlines &&
            !component_.CurrentSheet().BorderHidden({row, column}, side);
    }

    Element Gridline(std::string glyphs, bool visible) const {
        const auto& theme = component_.theme_;
        return text(std::move(glyphs)) | color(visible ? theme.gutter : theme.background);
    }

    void AddRule(Box box, int y, int gutter_width, std::optional<size_t> upper) {
        const auto& options = component_.options_;
        const auto& sheet = component_.CurrentSheet();
        const auto& columns = component_.grid_columns_;
        const size_t lower = upper ? *upper + 1 : component_.viewport_.first_row;
        const auto horizontal = [&](size_t column) {
            return options.horizontal_gridlines && !(upper
                ? sheet.BorderHidden({*upper, column}, CellSide::Bottom)
                : sheet.BorderHidden({lower, column}, CellSide::Top));
        };
        Elements parts;
        const auto segment = [&](int width, bool visible) {
            if (width <= 0) return;
            std::string glyphs;
            for (int x = 0; x < width; ++x) glyphs += options.dotted_gridlines ? "┄" : "─";
            parts.push_back(Gridline(std::move(glyphs), visible));
        };
        const auto junction = [&](bool left, bool right, size_t column, CellSide side) {
            const bool up = upper ? VerticalBorder(*upper, column, side) : options.vertical_gridlines;
            const bool down = y < box.y_max && lower < Sheet::kMaxRows && VerticalBorder(lower, column, side);
            const int mask = left + 2 * right + 4 * up + 8 * down;
            static constexpr const char* solid[] = {
                "┼", "╴", "╶", "─", "╵", "┘", "└", "┴",
                "╷", "┐", "┌", "┬", "│", "┤", "├", "┼",
            };
            const char* glyph = solid[mask];
            if (options.dotted_gridlines) {
                glyph = left || right ? (up || down ? "·" : "┄") : (up || down ? "┊" : "·");
            }
            parts.push_back(Gridline(glyph, mask != 0));
        };
        const bool horizontal_gutter = options.horizontal_gridlines;
        segment(gutter_width - 1, horizontal_gutter);
        if (columns.empty()) {
            segment(1, horizontal_gutter);
        } else {
            junction(horizontal_gutter, horizontal(columns.front().index), columns.front().index, CellSide::Left);
        }
        for (size_t index = 0; index < columns.size(); ++index) {
            const auto& column = columns[index];
            const bool visible = horizontal(column.index);
            segment(column.last - column.first + 1 - static_cast<int>(column.complete), visible);
            if (column.complete) {
                const bool next = index + 1 < columns.size() && horizontal(columns[index + 1].index);
                junction(visible, next, column.index, CellSide::Right);
            }
        }
        if (!columns.empty()) {
            segment(box.x_max - columns.back().last, horizontal_gutter);
        }
        auto rule = hbox(std::move(parts));
        rule->ComputeRequirement();
        rule->SetBox({box.x_min, box.x_max, y, y});
        children_.push_back(std::move(rule));
    }

    void AddCell(int x, int y, int width, const std::string& value, bool header, bool selected,
        bool separator, bool border_visible, bool active_in_range = false) {
        const auto& theme = component_.theme_;
        const int content_width = width - static_cast<int>(separator);
        const auto label = VisibleLabel(value, 0, std::max(0, content_width - 1));
        std::string caption = content_width > 0 ? " " + label : "";
        caption.append(std::max(0, content_width - ftxui::string_width(caption)), ' ');
        auto content = text(caption);
        if (selected) {
            content = content | color(theme.modal_selected_item_fg) | bgcolor(theme.modal_selected_item_bg);
            if (active_in_range) content = content | inverted;
        } else if (header) {
            content = content | color(theme.menu_foreground) | bgcolor(theme.menu_background);
        } else {
            content = content | color(theme.foreground) | bgcolor(theme.background);
        }
        if (separator) {
            const char* rule_segment = component_.options_.dotted_gridlines ? "┊" : "│";
            content = hbox({content, Gridline(rule_segment, border_visible)});
        }
        content->ComputeRequirement();
        content->SetBox({x, x + width - 1, y, y});
        children_.push_back(std::move(content));
    }

    void AddMergedCell(const CellRange& merged, const CellRange& selection) {
        const auto& rows = component_.grid_rows_;
        const auto& columns = component_.grid_columns_;
        if (rows.empty() || columns.empty()) return;
        const auto visible = merged.Intersection({{rows.front().index, columns.front().index},
            {rows.back().index, columns.back().index}});
        if (!visible) return;
        const auto first = visible->First();
        const auto last = visible->Last();
        const int x = columns[first.column - columns.front().index].first;
        const auto& right = columns[last.column - columns.front().index];
        const int width = right.last - x + 1 - static_cast<int>(right.complete && last.column == merged.Last().column);
        const int top = rows[first.row - rows.front().index].first;
        const int bottom = rows[last.row - rows.front().index].last;
        const auto& sheet = component_.CurrentSheet();
        const auto& cell = sheet.CellAt(merged.First());
        std::vector<std::string> lines;
        if (first == merged.First()) {
            const auto formatted = DisplayCellValue(cell, component_.document_->spreadsheet->date1904);
            const std::string_view value = formatted ? *formatted : cell.text;
            if (cell.layout.wrap || bottom > top) {
                const int text_width = cell.layout.wrap ? RangeWidth(sheet, merged) - 3 : width - 2;
                lines = CellLines(value, text_width, bottom - top + 1, cell.layout.wrap);
            } else {
                lines.push_back(DisplayText(value, std::max(0, width - 2)));
            }
        }
        const bool selected = selection.Contains(merged);
        const bool active = selected && merged.Contains(component_.viewport_.selected) &&
            !(selection.First() == merged.First() && selection.Last() == merged.Last());
        for (int y = top; y <= bottom; ++y) {
            const auto line = static_cast<size_t>(y - top);
            AddCell(x, y, width, line < lines.size() ? lines[line] : "", false, selected, false, false, active);
        }
    }

    void AddFillHandle(const CellRange& seeds) {
        const auto corner = seeds.Last();
        const auto& rows = component_.grid_rows_;
        const auto& columns = component_.grid_columns_;
        const auto row = std::find_if(rows.begin(), rows.end(), [&](const GridSpan& span) { return span.index == corner.row; });
        const auto column = std::find_if(columns.begin(), columns.end(), [&](const GridSpan& span) {
            return span.index == corner.column;
        });
        if (row == rows.end() || column == columns.end() || !row->complete || !column->complete ||
            component_.FillSeriesFor(seeds).empty()) return;
        const auto& theme = component_.theme_;
        const Box box{column->last, column->last, row->last, row->last};
        auto handle = text("▪") | color(theme.modal_selected_item_fg) | bgcolor(theme.modal_selected_item_bg);
        handle->ComputeRequirement();
        handle->SetBox(box);
        children_.push_back(std::move(handle));
        component_.fill_handle_ = box;
    }

    SpreadsheetComponent& component_;
};

class SpreadsheetComponent::SheetTabsNode final : public ftxui::Node {
public:
    explicit SheetTabsNode(SpreadsheetComponent& component) : component_(component) {}

private:
    void ComputeRequirement() override { requirement_.min_y = 1; }

    void SetBox(Box box) override {
        Node::SetBox(box);
        children_.clear();
        auto& component = component_;
        component.sheet_tabs_box_ = box;
        component.sheet_tab_boxes_.clear();
        const int width = BoxWidth(box);
        if (width <= 0 || box.y_max < box.y_min) return;

        const auto& workbook = *component.document_->spreadsheet;
        const int button_width = width >= 16 ? 4 : 1;
        const int available = std::max(0, width - 3 * button_width);
        const size_t count = workbook.SheetCount();
        auto& first = component.first_sheet_tab_;
        first = std::min(first, count - 1);

        auto end = VisibleEnd(workbook, first, available);
        if (available > kSheetTabSuffixWidth && component.reveal_active_sheet_) {
            const size_t active = component.active_sheet_;
            if (active < first) {
                first = active;
            } else if (active >= end) {
                first = active;
                int remaining = available - TabWidth(workbook.At(first));
                while (first > 0) {
                    const int previous_width = TabWidth(workbook.At(first - 1));
                    if (previous_width > remaining) break;
                    remaining -= previous_width;
                    --first;
                }
            }
            end = VisibleEnd(workbook, first, available);
            component.reveal_active_sheet_ = false;
        }
        component.visible_sheet_tabs_ = end - first;

        Place(box.x_min, width, "", false, true);
        component.add_sheet_box_ = Place(box.x_max - button_width + 1, button_width,
            button_width == 4 ? " [+]" : "+", false, !component.document_->read_only);
        if (width > 2 * button_width) {
            component.previous_sheet_box_ = Place(box.x_min, button_width,
                button_width == 4 ? "[<] " : "<", false, first > 0 && end > first);
            component.next_sheet_box_ = Place(box.x_min + button_width, button_width,
                button_width == 4 ? "[>] " : ">", false, end > first && end < count);
        } else {
            component.previous_sheet_box_ = {0, -1, 0, -1};
            component.next_sheet_box_ = {0, -1, 0, -1};
        }

        int x = box.x_min + 2 * button_width;
        int remaining = available;
        for (size_t index = first; index < end; ++index) {
            const auto& sheet = workbook.At(index);
            const int tab_width = std::min(TabWidth(sheet), remaining);
            const int label_width = tab_width - kSheetTabSuffixWidth;
            const bool show_dirty = sheet.dirty && label_width > 1;
            const int name_width = label_width - static_cast<int>(show_dirty);
            std::string label = VisibleLabel(sheet.name, 0, name_width);
            label.append(std::max(0, name_width - string_width(label)), ' ');
            if (show_dirty) label += '*';
            auto hitbox = Place(x, label_width, label, index == component.active_sheet_, true);
            hitbox.x_max = Place(x + label_width, 1, "┊", false, true).x_max;
            component.sheet_tab_boxes_.emplace_back(hitbox, index);
            x += tab_width;
            remaining -= tab_width;
        }
    }

    static int TabWidth(const Sheet& sheet) {
        return std::clamp(string_width(sheet.name), kMinSheetNameWidth, kMaxSheetNameWidth)
            + static_cast<int>(sheet.dirty) + kSheetTabSuffixWidth;
    }

    static size_t VisibleEnd(const SpreadsheetSession& workbook, size_t first, int available) {
        size_t end = first;
        if (available <= kSheetTabSuffixWidth) return end;
        for (; end < workbook.SheetCount(); ++end) {
            const int tab_width = TabWidth(workbook.At(end));
            if (tab_width > available) return end == first ? first + 1 : end;
            available -= tab_width;
        }
        return end;
    }

    Box Place(int x, int width, const std::string& value, bool active, bool enabled) {
        const auto& theme = component_.theme_;
        std::string caption = VisibleLabel(value, 0, width);
        caption.append(std::max(0, width - ftxui::string_width(caption)), ' ');
        auto element = text(caption) | color(active ? theme.modal_selected_item_fg : theme.menu_foreground)
            | bgcolor(active ? theme.modal_selected_item_bg : theme.menu_background);
        if (!enabled) element = element | dim;
        const Box box{x, x + width - 1, box_.y_min, box_.y_min};
        element->ComputeRequirement();
        element->SetBox(box);
        children_.push_back(std::move(element));
        return box;
    }

    SpreadsheetComponent& component_;
};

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
    if (document_) SelectSheet(0);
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

std::string SpreadsheetComponent::AddressLabel() const {
    const auto selection = Selection();
    const auto first = CellLabel(selection.First());
    return selection.IsSingleCell() ? first : first + ":" + CellLabel(selection.Last());
}

Element SpreadsheetComponent::OnRender() {
    if (!document_) return emptyElement();
    auto cell_value = editing_ ? input_->Render() : text(DisplayText(SelectedCellText(), 160));
    if (fill_drag_) {
        if (const auto destination = fill_drag_->Destination()) {
            cell_value = text("Fill " + CellLabel(destination->First()) + ":" + CellLabel(destination->Last()));
        }
    }
    const auto lock = SelectionLock();
    return vbox({
        hbox({
            text(" " + AddressLabel() + " ") | bold,
            lock == SelectionState::Off ? emptyElement()
                : text(lock == SelectionState::On ? "[Locked] " : "[Partially locked] "),
            text("│ ") | color(theme_.gutter),
            cell_value | xflex | reflect(input_box_),
        }) | size(HEIGHT, EQUAL, 1),
        std::make_shared<GridNode>(*this) | flex,
        std::make_shared<SheetTabsNode>(*this),
    }) | bgcolor(theme_.background) | reflect(bounds_);
}

Sheet& SpreadsheetComponent::CurrentSheet() {
    return document_->spreadsheet->At(active_sheet_);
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

void SpreadsheetComponent::MarkChanged() {
    document_->is_dirty = true;
    reveal_active_sheet_ = true;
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
        const auto formatted = DisplayCellValue(cell->second, document_->spreadsheet->date1904);
        const auto& value = formatted ? *formatted : cell->second.text;
        const int width = merged ? RangeWidth(sheet, *merged) : sheet.column_widths.At(cell->first.column);
        const auto lines = CellLines(value, width - 3, Sheet::kMaxRowHeight, true);
        height = std::max(height, static_cast<int>(lines.size()));
    }
    return height;
}

void SpreadsheetComponent::SelectSheet(size_t index) {
    CommitEdit();
    scrollbar_drag_.reset();
    resize_drag_.reset();
    selection_drag_.reset();
    fill_drag_.reset();
    active_sheet_ = index;
    viewport_ = {};
    active_sheet_id_ = CurrentSheet().Id();
    const auto cursor = CurrentSheet().cursor;
    viewport_.selected = {std::min(cursor.row, Sheet::kMaxRows - 1),
        std::min(cursor.column, Sheet::kMaxColumns - 1)};
    viewport_.anchor = viewport_.selected;
    reveal_active_sheet_ = true;
}

std::optional<size_t> SpreadsheetComponent::SheetTabAt(int x, int y) const {
    if (!document_ || !sheet_tabs_box_.Contain(x, y)) return std::nullopt;
    for (const auto& [box, index] : sheet_tab_boxes_) {
        if (box.Contain(x, y)) return index;
    }
    return std::nullopt;
}

bool SpreadsheetComponent::HandleSheetTabs(int x, int y) {
    if (!sheet_tabs_box_.Contain(x, y)) return false;
    auto& session = *document_->spreadsheet;
    if (add_sheet_box_.Contain(x, y) && !document_->read_only) {
        CommitEdit();
        const size_t added = session.AddSheet();
        document_->is_dirty = true;
        SelectSheet(added);
    } else if (previous_sheet_box_.Contain(x, y) && visible_sheet_tabs_ > 0 && first_sheet_tab_ > 0) {
        --first_sheet_tab_;
    } else if (next_sheet_box_.Contain(x, y) && visible_sheet_tabs_ > 0 &&
        first_sheet_tab_ + visible_sheet_tabs_ < session.SheetCount()) {
        ++first_sheet_tab_;
    } else if (const auto index = SheetTabAt(x, y); index && *index != active_sheet_) {
        SelectSheet(*index);
    }
    return true;
}

void SpreadsheetComponent::BeginEdit() {
    if (document_->read_only || editing_ || !CurrentSheet().CanEditCell(viewport_.selected)) return;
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
        workbook.At(*index).SetCell(draft_address_, std::move(draft_), workbook.date1904)) {
        document_->is_dirty = true;
        if (active_sheet_ >= first_sheet_tab_ && active_sheet_ < first_sheet_tab_ + visible_sheet_tabs_) {
            reveal_active_sheet_ = true;
        }
    }
    editing_ = false;
}

void SpreadsheetComponent::MoveSelection(int rows, int columns, bool extend) {
    auto& address = viewport_.selected;
    if (const auto* merged = CurrentSheet().MergedRangeAt(address)) {
        if (rows != 0) address.row = rows < 0 ? merged->First().row : merged->Last().row;
        if (columns != 0) address.column = columns < 0 ? merged->First().column : merged->Last().column;
    }
    address.row = std::min(Shift(address.row, rows), Sheet::kMaxRows - 1);
    address.column = std::min(Shift(address.column, columns), Sheet::kMaxColumns - 1);
    if (!extend) viewport_.anchor = address;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = address;
}

int SpreadsheetComponent::RowResizeEdge(const GridSpan& row) const {
    return row.last + static_cast<int>(row.last < grid_box_.y_max);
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
            if (sizes.Set(drag.index, size)) {
                sheet.dirty = true;
                document_->is_dirty = true;
            }
        }
        if (mouse.motion == Mouse::Released) resize_drag_.reset();
        return true;
    }

    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed ||
        !grid_box_.Contain(mouse.x, mouse.y)) return false;
    const bool column = mouse.y == grid_box_.y_min;
    const bool row = mouse.x < grid_box_.x_min + kRowLabelWidth;
    if (document_->read_only || (!column && !row)) return false;

    const auto& spans = column ? grid_columns_ : grid_rows_;
    const auto span = std::find_if(spans.begin(), spans.end(), [&](const GridSpan& span) {
        return span.complete && (column ? mouse.x == span.last : mouse.y == RowResizeEdge(span));
    });
    if (span == spans.end()) return false;
    auto capture = CaptureMouse(event);
    if (!capture) return false;

    CommitEdit();
    viewport_.follow_selection = false;
    const int initial = column ? sheet.column_widths.At(span->index) : sheet.row_heights.At(span->index);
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

    CommitEdit();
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
    if (fill_drag_) return HandleFillDrag(mouse);
    if (selection_drag_) return HandleSelectionDrag(mouse);
    if (HandleResizeMouse(event) || HandleScrollbarMouse(event)) return true;
    if (!bounds_.Contain(mouse.x, mouse.y)) return false;
    const bool vertical_wheel = mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelDown;
    const bool horizontal_wheel = mouse.button == Mouse::WheelLeft || mouse.button == Mouse::WheelRight;
    if (vertical_wheel || horizontal_wheel) {
        CommitEdit();
        auto& offset = horizontal_wheel || mouse.shift ? viewport_.first_column : viewport_.first_row;
        offset = Shift(offset, mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelLeft ? -3 : 3);
        viewport_.follow_selection = false;
        return true;
    }
    if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed) return false;
    if (fill_handle_.Contain(mouse.x, mouse.y) && BeginFillDrag(event)) return true;

    if (HandleSheetTabs(mouse.x, mouse.y)) return true;

    if (input_box_.Contain(mouse.x, mouse.y)) {
        const bool was_editing = editing_;
        BeginEdit();
        if (was_editing) input_->OnEvent(event);
        return true;
    }

    if (SelectGridPosition(mouse.x, mouse.y, false) &&
        mouse.x >= grid_box_.x_min + kRowLabelWidth && mouse.y > grid_box_.y_min) {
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
        CurrentSheet().cursor = *address;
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

std::optional<CellRange> SpreadsheetComponent::FillDrag::Destination() const {
    auto corner = seeds.Last();
    if (end == corner) return std::nullopt;
    if (end.row > corner.row) ++corner.row;
    else ++corner.column;
    return CellRange(corner, end);
}

std::vector<CellFillSeries> SpreadsheetComponent::FillSeriesFor(const CellRange& seeds) {
    const auto& sheet = CurrentSheet();
    if (!request_fill_ || seeds.Area() > 2 || sheet.MergedRangeAt(seeds.First()) ||
        sheet.MergedRangeAt(seeds.Last())) return {};
    return BuildCellFillSeries(sheet.TextAt(seeds.First()), seeds.IsSingleCell()
        ? std::nullopt : std::optional<std::string_view>(sheet.TextAt(seeds.Last())), fill_alphabet_);
}

bool SpreadsheetComponent::BeginFillDrag(const Event& event) {
    if (document_->read_only || editing_) return false;
    const auto seeds = Selection();
    auto choices = FillSeriesFor(seeds);
    if (choices.empty()) return false;
    auto capture = CaptureMouse(event);
    if (!capture) return false;
    const auto& sheet = CurrentSheet();
    fill_drag_.emplace(FillDrag{seeds, sheet.TextAt(seeds.First()), seeds.IsSingleCell()
        ? std::nullopt : std::optional<std::string>(sheet.TextAt(seeds.Last())), seeds.Last(),
        std::move(choices), std::move(capture)});
    viewport_.follow_selection = true;
    return true;
}

bool SpreadsheetComponent::HandleFillDrag(const Mouse& mouse) {
    const bool release = IsDragRelease(mouse);
    if (mouse.motion != Mouse::Moved && !release) return true;
    auto& drag = *fill_drag_;
    if (const auto address = DragAddress(mouse, release)) {
        const auto corner = drag.seeds.Last();
        const auto down = address->row > corner.row ? address->row - corner.row : 0;
        const auto right = address->column > corner.column ? address->column - corner.column : 0;
        const bool vertical = drag.seeds.IsSingleCell() ? down >= right : drag.seeds.First().row != corner.row;
        drag.end = {corner.row + (vertical ? down : 0), corner.column + (vertical ? 0 : right)};
    }
    if (release) {
        auto finished = std::move(drag);
        fill_drag_.reset();
        finished.capture.reset();
        FinishFillDrag(std::move(finished), mouse.x, mouse.y);
    }
    return true;
}

void SpreadsheetComponent::FinishFillDrag(FillDrag drag, int x, int y) {
    const auto destination = drag.Destination();
    if (!destination) return;
    FillRequest request{x, y, {}, 0, {}};
    auto occupied = std::make_shared<std::map<CellAddress, std::string>>();
    auto& sheet = CurrentSheet();
    destination->AllOf([&](CellAddress cell) {
        const bool locked = sheet.IsLocked(cell);
        if (locked || sheet.MergedRangeAt(cell)) {
            request.error = "Fill Series is blocked at " + CellLabel(cell) + (locked ? " (locked)." : " (merged).");
            return false;
        }
        const auto& value = sheet.TextAt(cell);
        if (!value.empty()) occupied->emplace(cell, value);
        return true;
    });
    if (request.error.empty()) {
        request.overwrite_count = occupied->size();
        const size_t first_index = drag.seeds.Area();
        const size_t last_index = first_index + destination->Area() - 1;
        const auto apply = [document = std::weak_ptr<DocumentSession>(document_), sheet_id = active_sheet_id_,
            seeds = drag.seeds, destination = *destination, first = std::move(drag.first), second = std::move(drag.second),
            occupied, first_index](const CellFillSeries& series) {
            const auto target = document.lock();
            if (!target || target->read_only || !target->spreadsheet) return false;
            const auto sheet_index = target->spreadsheet->FindSheet(sheet_id);
            if (!sheet_index) return false;
            auto& target_sheet = target->spreadsheet->At(*sheet_index);
            if (target_sheet.TextAt(seeds.First()) != first || target_sheet.MergedRangeAt(seeds.First()) ||
                (second && (target_sheet.TextAt(seeds.Last()) != *second || target_sheet.MergedRangeAt(seeds.Last())))) {
                return false;
            }
            std::vector<std::pair<CellAddress, std::string>> values;
            values.reserve(destination.Area());
            size_t index = first_index;
            const bool valid = destination.AllOf([&](CellAddress cell) {
                const auto existing = occupied->find(cell);
                const auto& current = target_sheet.TextAt(cell);
                if (existing == occupied->end() ? !current.empty() : current != existing->second) return false;
                auto value = series.value_at(index++);
                if (!value) return false;
                values.emplace_back(cell, std::move(*value));
                return true;
            });
            if (!valid) return false;
            const auto changed = target_sheet.ApplyFill(std::move(values), series.numeric);
            if (!changed) return false;
            if (*changed) target->is_dirty = true;
            return true;
        };
        for (auto& series : drag.choices) {
            const auto last_value = series.value_at(last_index);
            if (!last_value) continue;
            auto label = series.name + " → " + *last_value;
            request.choices.push_back({std::move(label), [apply, series = std::move(series)] { return apply(series); }});
        }
        if (request.choices.empty()) request.error = "The series is out of range at " + CellLabel(destination->Last()) + ".";
    }
    request_fill_(std::move(request));
}

bool SpreadsheetComponent::SelectGridPosition(int x, int y, bool context_menu) {
    if (!grid_box_.Contain(x, y)) return false;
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
    const bool column_header = y == grid_box_.y_min && column != grid_columns_.end();
    if (!column_header && row == grid_rows_.end()) return false;

    CommitEdit();
    auto address = viewport_.selected;
    if (row != grid_rows_.end()) address.row = row->index;
    if (column != grid_columns_.end()) address.column = column->index;
    if (context_menu && Selection().Contains(address)) return true;
    viewport_.selected = viewport_.anchor = address;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = viewport_.selected;
    return true;
}

bool SpreadsheetComponent::SelectContextCellAt(int x, int y) {
    return document_ && SelectGridPosition(x, y, true);
}

const std::string& SpreadsheetComponent::SelectedCellText() {
    return CurrentSheet().TextAt(CurrentSheet().ContentAddress(viewport_.selected));
}

NumberFormat SpreadsheetComponent::SelectedCellFormat() {
    return CurrentSheet().CellAt(CurrentSheet().ContentAddress(viewport_.selected)).format;
}

bool SpreadsheetComponent::CanEditSelection() {
    return document_ && !document_->read_only && !CurrentSheet().HasLockedCells(Selection());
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
    CommitEdit();
    auto& sheet = CurrentSheet();
    bool changed = false;
    Selection().ForEach([&](CellAddress cell) { changed |= sheet.SetCellWrap(cell, wrap); });
    if (changed) MarkChanged();
}

void SpreadsheetComponent::SetSelectionLocked(bool locked) {
    if (!document_ || document_->read_only) return;
    CommitEdit();
    if (CurrentSheet().SetRangeLocked(Selection(), locked)) MarkChanged();
}

void SpreadsheetComponent::ToggleSelectionBorder(CellSide side) {
    if (!CanEditSelectionBorder(side)) return;
    CommitEdit();
    const bool hide = !SelectionBorderHidden(side);
    auto& sheet = CurrentSheet();
    bool changed = false;
    Selection().Edge(side).ForEach([&](CellAddress cell) { changed |= sheet.SetCellBorderHidden(cell, side, hide); });
    if (changed) MarkChanged();
}

bool SpreadsheetComponent::CanMergeSelection() {
    return document_ && !document_->read_only && CurrentSheet().CanMerge(Selection());
}

bool SpreadsheetComponent::CanUnmergeSelection() {
    if (!CanEditSelection()) return false;
    const auto range = Selection();
    const auto& merged = CurrentSheet().MergedRanges();
    return std::any_of(merged.begin(), merged.end(), [&](const CellRange& part) { return range.Contains(part); });
}

bool SpreadsheetComponent::MergeWouldDiscardValues() {
    return CurrentSheet().HasCoveredValues(Selection());
}

std::function<void(bool)> SpreadsheetComponent::MergeSelectionTarget() const {
    return [document = std::weak_ptr<DocumentSession>(document_), sheet_id = active_sheet_id_, range = Selection()](bool discard) {
        const auto target = document.lock();
        if (!target || target->read_only || !target->spreadsheet) return;
        const auto index = target->spreadsheet->FindSheet(sheet_id);
        if (index && target->spreadsheet->At(*index).MergeCells(range, discard)) target->is_dirty = true;
    };
}

void SpreadsheetComponent::UnmergeSelection() {
    if (!CanUnmergeSelection()) return;
    CommitEdit();
    if (CurrentSheet().UnmergeCells(Selection())) MarkChanged();
}

void SpreadsheetComponent::ApplyCellFormat(NumberFormat format) {
    if (!CanEditSelection()) return;
    CommitEdit();
    auto& sheet = CurrentSheet();
    const bool date1904 = document_->spreadsheet->date1904;
    bool changed = false;
    Selection().ForEach([&](CellAddress cell) { changed |= sheet.SetCellFormat(cell, format, date1904); });
    if (changed) MarkChanged();
}

void SpreadsheetComponent::ClearSelectedCell() {
    if (document_ && !document_->read_only && CurrentSheet().SetCell(viewport_.selected, {})) {
        document_->is_dirty = true;
        reveal_active_sheet_ = true;
    }
}

std::function<void(std::string)> SpreadsheetComponent::CellPasteTarget() const {
    return [document = std::weak_ptr<DocumentSession>(document_), sheet_id = active_sheet_id_,
        address = viewport_.selected](std::string text) {
        const auto session = document.lock();
        if (!session || session->read_only || !session->spreadsheet) return;
        auto& workbook = *session->spreadsheet;
        const auto index = workbook.FindSheet(sheet_id);
        if (index && workbook.At(*index).SetCell(address, ClipboardController::NormalizeText(text), workbook.date1904)) {
            session->is_dirty = true;
        }
    };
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
    else if (event == Event::Escape && HasCellRange()) MoveSelection(0, 0);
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
