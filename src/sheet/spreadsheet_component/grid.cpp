#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "editor/document_session.hpp"
#include "ftxui/dom/node.hpp"
#include "sheet/spreadsheet_component/grid_geometry.hpp"
#include "graphics/renderer.hpp"
#include "sheet/formulon_graphics.hpp"
#include "sheet/formulon_workbook.hpp"
#include "theme.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {

using namespace ftxui;
using spreadsheet_grid::ScrollbarUnits;

namespace {
class BarNode final : public Node {
public:
    explicit BarNode(const CellVisual& v) : axis_(v.axis), length_(v.bar), color_(VisualColor(v.bar_color)) {}
    void Render(Screen& screen) override {
        const int width = box_.x_max - box_.x_min + 1;
        const int x = int(std::round(axis_ * width));
        const int end = int(std::round((axis_ + length_) * width));
        for (int j = std::max(0, std::min(x, end)); j < std::min(width, std::max(x, end)); ++j)
            screen.CellAt(box_.x_min + j, box_.y_min).background_color = color_;
    }
private:
    double axis_, length_;
    Color color_;
};
}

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
        component.hit_drawing_ = {};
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
        const int row_gap = component.compact_grid_ && !component.options_.horizontal_gridlines ? 0 : 1;
        const int height = box.y_max - box.y_min + 1;
        const int pane_width = BoxWidth(box);
        const int gutter = component.RowGutterWidth();
        const int header_height = component.options_.show_column_headers ? 1 : 0;
        const bool show_vertical = pane_width > gutter + 2 && height > header_height + row_gap;
        const bool show_horizontal = pane_width > gutter + 2 && height > header_height + row_gap + 1;
        const Box grid{box.x_min, box.x_max - static_cast<int>(show_vertical), box.y_min,
            box.y_max - static_cast<int>(show_horizontal)};
        component.grid_box_ = grid;
        const int row_start = grid.y_min + header_height + row_gap;
        const int column_start = grid.x_min + gutter;
        const int row_space = grid.y_max - row_start + 1;
        const int column_space = grid.x_max - column_start + 1;

        std::map<size_t, int> row_heights;
        const auto row_height = [&](size_t row) {
            if (sheet.hidden_rows.count(row)) return 0;
            auto [entry, inserted] = row_heights.try_emplace(row);
            if (inserted) entry->second = component.RowHeight(row);
            return entry->second;
        };
        const auto column_width = [&](size_t column) { return component.ColumnWidth(sheet, column); };
        const auto focus = fill ? fill->end : view.selected;
        LayoutAxis(rows, row_start, row_space, row_height, row_gap, Sheet::kMaxRows,
            view.first_row, view.follow_selection ? focus.row : view.first_row);
        LayoutAxis(columns, column_start, column_space, column_width, 0, Sheet::kMaxColumns,
            view.first_column, view.follow_selection ? focus.column : view.first_column);
        view.visible_rows = VisibleCount(rows);
        view.visible_columns = VisibleCount(columns);

        if (!rows.empty() && !columns.empty()) {
            const auto& book = *component.document_->spreadsheet;
            CellRange visible({rows.front().index, columns.front().index}, {rows.back().index, columns.back().index});
            if (component.visual_book_ != book.LoadedWorkbook() || component.visual_sheet_ != component.active_sheet_ ||
                component.visual_revision_ != book.ContentRevision() || !(component.visual_range_.First() == visible.First()) ||
                !(component.visual_range_.Last() == visible.Last())) {
                component.visuals_ = EvaluateVisuals(book, component.active_sheet_, visible);
                component.visual_book_ = book.LoadedWorkbook();
                component.visual_revision_ = book.ContentRevision();
                component.visual_sheet_ = component.active_sheet_;
                component.visual_range_ = visible;
            }
        }
        const auto primary_axis = component.axis_selection_;
        const auto selected_axis = [&](SheetAxis axis, size_t position) {
            return primary_axis && primary_axis->axis == axis && position >= primary_axis->first &&
                position < primary_axis->first + primary_axis->count;
        };
        const int gutter_width = std::min(gutter, BoxWidth(grid));
        if (header_height) {
            AddCell(grid.x_min, grid.y_min, gutter_width, "", true, false, true, component.options_.vertical_gridlines);
            for (const auto& column : columns) {
                AddCell(column.first, grid.y_min, column.last - column.first + 1,
                    ColumnLabel(column.index), true, selected_axis(SheetAxis::Column, column.index) ||
                        (!primary_axis && component.compact_grid_ && column.index == view.selected.column),
                    column.complete, component.options_.vertical_gridlines);
            }
        }
        if (row_gap && row_start - 1 <= grid.y_max) AddRule(grid, row_start - 1, gutter_width, std::nullopt);

        for (const auto& row : rows) {
            const int resize_edge = component.RowResizeEdge(row);
            const bool left = columns.empty() ? component.options_.vertical_gridlines
                : VerticalBorder(row.index, columns.front().index, CellSide::Left);
            const auto left_border = columns.empty() ? CellBorder{} :
                sheet.BorderAt({row.index, columns.front().index}, CellSide::Left);
            const bool row_header = component.options_.show_row_headers;
            const bool header_selected = row_header && (selected_axis(SheetAxis::Row, row.index) ||
                (!primary_axis && component.compact_grid_ && row.index == view.selected.row));
            for (int y = row.first; y <= row.last; ++y) {
                AddCell(grid.x_min, y, gutter_width, row_header && y == row.first ? std::to_string(row.index + 1) : "",
                    row_header, header_selected, true, left, false, left_border);
            }
            for (const auto& column : columns) {
                const CellAddress address{row.index, column.index};
                const int width = column.last - column.first + 1;
                const bool right = VerticalBorder(row.index, column.index, CellSide::Right);
                const auto border = sheet.BorderAt(address, CellSide::Right);
                if (sheet.MergedRangeAt(address)) {
                    for (int y = row.first; y <= row.last; ++y) {
                        AddCell(column.first, y, width, "", false, false, column.complete, right, false, border);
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
                            false, true, column.complete, right, false, border);
                    }
                    continue;
                }
                const auto& workbook = *component.document_->spreadsheet;
                const bool formula = component.ShowsFormula(cell);
                const auto result = formula ? FormulaResultStatus::Current
                    : workbook.ResultStatus(component.active_sheet_, address);
                auto formatted = component.GridCellValue(cell);
                if (!formula && formatted && !formatted->empty() &&
                    FormatCategory(cell.format) == NumberFormatCategory::Accounting) {
                    const int padding = std::max(0, text_width - string_width(*formatted));
                    formatted->insert(formatted->front() == '$' ? 1 : 0, static_cast<size_t>(padding), ' ');
                }
                std::string_view value = formatted ? *formatted : cell.text;
                if (value.empty() && result != FormulaResultStatus::Current) value = "—";
                const bool stale = result == FormulaResultStatus::Stale;
                const bool selected = primary_axis ? selected_axis(primary_axis->axis, primary_axis->Position(address))
                    : selection.Contains(address);
                const bool active_in_range = !selection.IsSingleCell() && address == view.selected;
                const auto found = component.visuals_.find(address);
                const auto* visual = found == component.visuals_.end() || formula ? nullptr : &found->second;
                std::string with_icon;
                if (visual && !visual->icon.empty()) {
                    with_icon = visual->icon + std::string(value);
                    value = with_icon;
                }
                // Fill every line of a tall cell without repeating its sparkline or bar.
                CellVisual continuation;
                if (visual) continuation.fill = visual->fill;
                const auto* background = continuation.fill ? &continuation : nullptr;
                const auto button = sheet.filter_buttons.find(address);
                if (button != sheet.filter_buttons.end() && column.complete && width >= 3) {
                    auto label = VisibleLabel(std::string(value), 0, text_width);
                    label.append(std::max(0, text_width - string_width(label)), ' ');
                    label += button->second ? "◆" : "▼";
                    AddCell(column.first, row.first, width, label, false, selected,
                        true, right, active_in_range, border, stale, visual);
                    for (int y = row.first + 1; y <= row.last; ++y)
                        AddCell(column.first, y, width, "", false, selected, true, right, active_in_range, border, false, background);
                    continue;
                }
                if (!cell.layout.wrap && row_height(row.index) == 1) {
                    auto label = DisplayText(value, text_width);
                    if (!formula && component.compact_grid_ && cell.kind == Cell::Kind::Number) {
                        label.insert(0, std::max(0, text_width - string_width(label)), ' ');
                    }
                    AddCell(column.first, row.first, width, label, false, selected,
                        column.complete, right, active_in_range, border, stale, visual);
                    continue;
                }
                const auto lines = CellLines(value, column_width(column.index) - 3,
                    row.last - row.first + 1, cell.layout.wrap);
                for (int y = row.first; y <= row.last; ++y) {
                    const auto line = static_cast<size_t>(y - row.first);
                    AddCell(column.first, y, width, line < lines.size() ? lines[line] : "", false, selected,
                        column.complete, right, active_in_range, border, stale, line == 0 ? visual : background);
                }
            }
            if (resize_edge > row.last) AddRule(grid, resize_edge, gutter_width, row.index);
        }
        for (const auto& merged : sheet.MergedRanges()) AddMergedCell(merged, selection);
        if (!primary_axis && !component.editing_ && !component.formula_range_pick_ &&
            !fill && !component.document_->read_only) AddFillHandle(selection);

        const auto* native = component.document_->spreadsheet->LoadedWorkbook();
        if (native && !rows.empty() && !columns.empty()) {
            const Box area{column_start, grid.x_max, row_start, grid.y_max};
            try {
                DrawingAxis horizontal{columns.front().index, {}}, vertical{rows.front().index, {}};
                for (auto& span : columns) horizontal.sizes.push_back(2.0 * column_width(span.index));
                for (auto& span : rows) vertical.sizes.push_back(4.0 * (row_height(span.index) + row_gap));
                auto drawings = SheetGraphics(*native->Get(), component.active_sheet_, horizontal, vertical);
                if (!drawings.Layers().empty()) {
                    auto layer = graphics::Overlay(graphics::Render(drawings, {column_space, row_space, {}}, component.drawing_id_));
                    std::vector<graphics::HitRegion> bounds;
                    for (const auto& drawing : drawings.Layers()) bounds.emplace_back(drawing);
                    component.hit_drawing_ = [area, bounds = std::move(bounds)](int x, int y) {
                        const graphics::Point center{(x - area.x_min) * 2.0 + 1, (y - area.y_min) * 4.0 + 2};
                        for (auto it = bounds.rbegin(); it != bounds.rend(); ++it)
                            if (it->Contains(center, {1, 2})) return static_cast<uint32_t>(it->id);
                        return uint32_t{0};
                    };
                    layer->SetBox(area);
                    children_.push_back(std::move(layer));
                }
            } catch (const std::exception&) {
                auto warning = text("[Drawing preview unavailable]") | color(Color::Yellow);
                warning->ComputeRequirement();
                warning->SetBox(area);
                children_.push_back(std::move(warning));
            }
        }

        view.scroll_rows = std::min(Sheet::kMaxRows, std::max({view.scroll_rows, sheet.RowCount(),
            sheet.row_heights.Extent(), view.selected.row + 1, view.first_row + view.visible_rows,
            2 * view.visible_rows}));
        view.scroll_columns = std::min(Sheet::kMaxColumns, std::max({view.scroll_columns, sheet.ColumnCount(),
            sheet.column_widths.Extent(), view.selected.column + 1, view.first_column + view.visible_columns,
            2 * view.visible_columns}));
        if (show_vertical) {
            const Box track{box.x_max, box.x_max, grid.y_min + header_height, grid.y_max};
            const auto last_page = FitStart(0, view.scroll_rows - 1, row_space, row_height, row_gap);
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
            const int height = size_at(last - 1);
            const int previous = height ? height + gap : 0;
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
            if (!size) continue;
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
        const auto& sheet = component_.CurrentSheet();
        return sheet.BorderAt({row, column}, side).style ||
            (component_.options_.vertical_gridlines && !sheet.BorderHidden({row, column}, side));
    }

    Element Gridline(std::string glyphs, bool visible, CellBorder border = {}) const {
        const auto& theme = component_.theme_;
        const auto foreground = border.color ? Color::RGB((border.color >> 16) & 255, (border.color >> 8) & 255,
            border.color & 255) : theme.gutter;
        return text(std::move(glyphs)) | color(visible ? foreground : theme.background);
    }

    const char* BorderGlyph(int32_t style, bool vertical) const {
        // Formulon's line styles follow the OOXML border enumeration.
        switch (style) {
        case 2: case 5: return vertical ? "┃" : "━";
        case 6: return vertical ? "║" : "═";
        case 3: case 8: case 9: case 10: case 11: case 12: case 13:
            return vertical ? "╎" : "╌";
        case 4: case 7: return vertical ? "┊" : "┄";
        case 1: return vertical ? "│" : "─";
        default: return component_.options_.dotted_gridlines ? (vertical ? "┊" : "┄") : (vertical ? "│" : "─");
        }
    }

    void AddRule(Box box, int y, int gutter_width, std::optional<size_t> upper) {
        const auto& options = component_.options_;
        const auto& sheet = component_.CurrentSheet();
        const auto& columns = component_.grid_columns_;
        const size_t lower = upper ? *upper + 1 : component_.viewport_.first_row;
        const auto side = upper ? CellSide::Bottom : CellSide::Top;
        const auto horizontal = [&](size_t column) {
            const CellAddress address{upper.value_or(lower), column};
            return sheet.BorderAt(address, side).style ||
                (options.horizontal_gridlines && !sheet.BorderHidden(address, side));
        };
        Elements parts;
        const auto segment = [&](int width, bool visible, CellBorder border = {}) {
            if (width <= 0) return;
            std::string glyphs;
            const auto glyph = BorderGlyph(border.style, false);
            for (int x = 0; x < width; ++x) glyphs += glyph;
            parts.push_back(Gridline(std::move(glyphs), visible, border));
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
            segment(column.last - column.first + 1 - static_cast<int>(column.complete), visible,
                sheet.BorderAt({upper.value_or(lower), column.index}, side));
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
        bool separator, bool border_visible, bool active_in_range = false, CellBorder border = {},
        bool stale = false, const CellVisual* visual = nullptr) {
        const auto& theme = component_.theme_;
        const int content_width = width - static_cast<int>(separator);
        const auto label = visual && visual->plot ? std::string{} :
            VisibleLabel(value, 0, std::max(0, content_width - 1));
        std::string caption = content_width > 0 ? " " + label : "";
        caption.append(std::max(0, content_width - ftxui::string_width(caption)), ' ');
        auto content = text(caption);
        if (stale && !label.empty()) {
            content = hbox({text(" "), text(label) | strikethrough, text(caption.substr(label.size() + 1))});
        }
        if (selected) {
            content = content | color(theme.modal_selected_item_fg) | bgcolor(theme.modal_selected_item_bg);
            if (active_in_range) content = content | inverted;
        } else if (header) {
            content = content | color(theme.menu_foreground) | bgcolor(theme.menu_background);
        } else {
            content = content | color(theme.foreground) | bgcolor(theme.background);
        }
        if (visual && content_width > 0) {
            if (visual->fill) {
                const auto rgb = *visual->fill;
                const auto light = 299 * (rgb >> 16) + 587 * ((rgb >> 8) & 255) + 114 * (rgb & 255);
                content = text(caption) | bgcolor(VisualColor(rgb)) | color(light > 140000 ? Color::Black : Color::White);
                if (stale) content |= strikethrough;
            }
            if (visual->bar) content = dbox({content, std::make_shared<BarNode>(*visual)});
            if (selected && (visual->bar || visual->fill)) content = content | underlined | bold;
            if (visual->plot) content = dbox({content, DrawSpark(*visual->plot, content_width)});
        }
        if (separator) {
            content = hbox({content, Gridline(BorderGlyph(border.style, true), border_visible, border)});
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
        const auto& workbook = *component_.document_->spreadsheet;
        const auto result = component_.ShowsFormula(cell) ? FormulaResultStatus::Current
            : workbook.ResultStatus(component_.active_sheet_, merged.First());
        std::vector<std::string> lines;
        const auto found = component_.visuals_.find(merged.First());
        const auto* visual = found == component_.visuals_.end() || component_.ShowsFormula(cell)
            ? nullptr : &found->second;
        if (first == merged.First()) {
            const auto formatted = component_.GridCellValue(cell);
            std::string_view value = formatted ? *formatted : cell.text;
            if (value.empty() && result != FormulaResultStatus::Current) value = "—";
            std::string with_icon;
            if (visual && !visual->icon.empty()) {
                with_icon = visual->icon + std::string(value);
                value = with_icon;
            }
            if (cell.layout.wrap || bottom > top) {
                const int text_width = cell.layout.wrap ? component_.RangeWidth(sheet, merged) - 3 : width - 2;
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
            AddCell(x, y, width, line < lines.size() ? lines[line] : "", false, selected, false, false, active, {},
                result == FormulaResultStatus::Stale, line == 0 ? visual : nullptr);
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

Element SpreadsheetComponent::RenderGrid() {
    return std::make_shared<GridNode>(*this);
}

} // namespace textlt
