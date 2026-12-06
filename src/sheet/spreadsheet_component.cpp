#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <limits>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "editor/document_session.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/node.hpp"
#include "theme.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {
namespace {

using namespace ftxui;

constexpr int kRowLabelWidth = 7;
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

std::vector<std::string> WrapCellText(std::string_view value, int width, int height) {
    std::vector<std::string> lines;
    if (width <= 0) return lines;

    // Limit rendering work to the part of the text that can reach the viewport.
    std::string preview(value.substr(0, 4 * (width + 1) * height));
    for (char& byte : preview) {
        const auto character = static_cast<unsigned char>(byte);
        if ((character < 32 && byte != '\r' && byte != '\n') || character == 127) byte = ' ';
    }

    std::string_view remaining = preview;
    while (true) {
        lines.emplace_back();
        int used = 0;
        const auto newline = remaining.find_first_of("\r\n");
        for (const auto& glyph : Utf8ToGlyphs(remaining.substr(0, newline))) {
            if (glyph.empty()) continue; // Padding for a wide glyph.
            const int glyph_width = string_width(glyph);
            if (glyph_width > width) continue;
            if (used + glyph_width > width) {
                if (static_cast<int>(lines.size()) == height) return lines;
                lines.emplace_back();
                used = 0;
            }
            lines.back() += glyph;
            used += glyph_width;
        }
        if (newline == remaining.npos || static_cast<int>(lines.size()) == height) return lines;
        const bool crlf = remaining.substr(newline, 2) == "\r\n";
        remaining.remove_prefix(newline + (crlf ? 2 : 1));
    }
}

size_t Shift(size_t position, int amount) {
    if (amount < 0) return position - std::min(position, static_cast<size_t>(-amount));
    return position + static_cast<size_t>(amount);
}

int ScrollbarUnits(size_t value) {
    return static_cast<int>(std::min(value, static_cast<size_t>(std::numeric_limits<int>::max())));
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
        component.grid_box_ = box;
        if (box.IsEmpty()) return;

        auto& view = component.viewport_;
        const auto& sheet = component.CurrentSheet();
        const int row_gap = component.options_.horizontal_gridlines ? 1 : 0;
        const int height = box.y_max - box.y_min + 1;
        const int pane_width = BoxWidth(box);
        const bool show_vertical = pane_width > kRowLabelWidth + 2 && height > 1 + row_gap;
        const bool show_horizontal = pane_width > kRowLabelWidth + 2 && height > 2 + row_gap;
        const Box grid{box.x_min, box.x_max - static_cast<int>(show_vertical), box.y_min,
            box.y_max - static_cast<int>(show_horizontal)};
        component.grid_box_ = grid;
        const int row_start = grid.y_min + 1 + row_gap;
        const int column_start = grid.x_min + kRowLabelWidth;
        const int row_space = grid.y_max - row_start + 1;
        const int column_space = grid.x_max - column_start + 1;

        LayoutAxis(rows, row_start, row_space, sheet.row_heights, row_gap, Sheet::kMaxRows,
            view.first_row, view.follow_selection ? view.selected.row : view.first_row);
        LayoutAxis(columns, column_start, column_space, sheet.column_widths, 0, Sheet::kMaxColumns,
            view.first_column, view.follow_selection ? view.selected.column : view.first_column);
        view.visible_rows = VisibleCount(rows);
        view.visible_columns = VisibleCount(columns);

        const int gutter_width = std::min(kRowLabelWidth, BoxWidth(grid));
        AddCell(grid.x_min, grid.y_min, gutter_width, "", true, false);
        for (const auto& column : columns) {
            AddCell(column.first, grid.y_min, column.last - column.first + 1,
                ColumnLabel(column.index), true, false, true);
        }
        if (row_gap && grid.y_min < grid.y_max) AddRule(grid, grid.y_min + 1, gutter_width);

        for (const auto& row : rows) {
            const int resize_edge = component.RowResizeEdge(row);
            for (int y = row.first; y <= row.last; ++y) {
                AddCell(grid.x_min, y, gutter_width, y == row.first ? std::to_string(row.index + 1) : "",
                    true, false, y == resize_edge);
            }
            const bool multiline = sheet.row_heights.At(row.index) > 1;
            for (const auto& column : columns) {
                const int width = column.last - column.first + 1;
                const int text_width = std::max(0, width - 3);
                const auto& cell = sheet.CellAt({row.index, column.index});
                auto formatted = DisplayCellValue(cell, component.document_->spreadsheet->date1904);
                if (formatted && !formatted->empty() && FormatCategory(cell.format) == NumberFormatCategory::Accounting) {
                    const int padding = std::max(0, text_width - string_width(*formatted));
                    formatted->insert(formatted->front() == '$' ? 1 : 0, static_cast<size_t>(padding), ' ');
                }
                const std::string_view value = formatted ? *formatted : cell.text;
                const bool selected = row.index == view.selected.row && column.index == view.selected.column;
                if (!multiline) {
                    AddCell(column.first, row.first, width, DisplayText(value, text_width), false, selected);
                    continue;
                }
                const auto lines = WrapCellText(value, text_width, row.last - row.first + 1);
                for (int y = row.first; y <= row.last; ++y) {
                    const auto line = static_cast<size_t>(y - row.first);
                    AddCell(column.first, y, width, line < lines.size() ? lines[line] : "", false, selected);
                }
            }
            if (resize_edge > row.last) AddRule(grid, resize_edge, gutter_width);
        }

        view.scroll_rows = std::min(Sheet::kMaxRows, std::max({view.scroll_rows, sheet.RowCount(),
            sheet.row_heights.Extent(), view.selected.row + 1, view.first_row + view.visible_rows,
            2 * view.visible_rows}));
        view.scroll_columns = std::min(Sheet::kMaxColumns, std::max({view.scroll_columns, sheet.ColumnCount(),
            sheet.column_widths.Extent(), view.selected.column + 1, view.first_column + view.visible_columns,
            2 * view.visible_columns}));
        if (show_vertical) {
            const Box track{box.x_max, box.x_max, grid.y_min + 1, grid.y_max};
            const auto last_page = FitStart(0, view.scroll_rows - 1, row_space, sheet.row_heights, row_gap);
            component.vertical_scrollbar_ = {track, ScrollbarMetrics(track.y_max - track.y_min + 1,
                ScrollbarUnits(view.visible_rows), ScrollbarUnits(last_page + view.visible_rows),
                ScrollbarUnits(view.first_row))};
            AddScrollbar(component.vertical_scrollbar_, false);
        }
        if (show_horizontal) {
            const Box track{column_start, grid.x_max, box.y_max, box.y_max};
            const auto last_page = FitStart(0, view.scroll_columns - 1, column_space, sheet.column_widths, 0);
            component.horizontal_scrollbar_ = {track, ScrollbarMetrics(BoxWidth(track),
                ScrollbarUnits(view.visible_columns), ScrollbarUnits(last_page + view.visible_columns),
                ScrollbarUnits(view.first_column))};
            AddScrollbar(component.horizontal_scrollbar_, true);
        }
    }

    static size_t FitStart(size_t first, size_t last, int space, const SheetAxisSizes& sizes, int gap) {
        space -= sizes.At(last);
        while (last > first) {
            const int previous = sizes.At(last - 1) + gap;
            if (previous > space) break;
            space -= previous;
            --last;
        }
        return last;
    }

    static void LayoutAxis(std::vector<GridSpan>& spans, int start, int space, const SheetAxisSizes& sizes,
        int gap, size_t limit, size_t& first, size_t selection) {
        if (space <= 0) return;
        selection = std::min(selection, limit - 1);
        first = std::min(FitStart(std::min(first, selection), selection, space, sizes, gap),
            FitStart(0, limit - 1, space, sizes, gap));
        for (size_t index = first; index < limit && space > 0; ++index) {
            const int size = sizes.At(index);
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

    void AddRule(Box box, int y, int gutter_width) {
        const auto& options = component_.options_;
        const char* rule_segment = options.dotted_gridlines ? "┄" : "─";
        const char* junction = options.dotted_gridlines ? "·" : "┼";
        const auto& columns = component_.grid_columns_;
        auto column = columns.begin();
        std::string line;
        for (int x = box.x_min; x <= box.x_max; ++x) {
            const bool column_end = column != columns.end() && x == column->last;
            const bool gutter_end = x == box.x_min + gutter_width - 1;
            line += options.vertical_gridlines && (gutter_end || column_end) ? junction : rule_segment;
            if (column_end) ++column;
        }
        auto rule = text(line) | color(component_.theme_.gutter);
        rule->ComputeRequirement();
        rule->SetBox({box.x_min, box.x_max, y, y});
        children_.push_back(std::move(rule));
    }

    void AddCell(int x, int y, int width, const std::string& value, bool header, bool selected,
        bool edge_handle = false) {
        const auto& theme = component_.theme_;
        const bool separator = edge_handle || (component_.options_.vertical_gridlines && width > 1);
        const int content_width = width - static_cast<int>(separator);
        const auto label = VisibleLabel(value, 0, std::max(0, content_width - 1));
        std::string caption = content_width > 0 ? " " + label : "";
        caption.append(std::max(0, content_width - ftxui::string_width(caption)), ' ');
        auto content = text(caption);
        if (selected) {
            content = content | color(theme.modal_selected_item_fg) | bgcolor(theme.modal_selected_item_bg);
        } else if (header) {
            content = content | color(theme.menu_foreground) | bgcolor(theme.menu_background);
        } else {
            content = content | color(theme.foreground);
        }
        if (separator) {
            const char* rule_segment = component_.options_.dotted_gridlines ? "┊" : "│";
            content = hbox({content, text(rule_segment) | color(theme.gutter)});
        }
        content->ComputeRequirement();
        content->SetBox({x, x + width - 1, y, y});
        children_.push_back(std::move(content));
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

SpreadsheetComponent::SpreadsheetComponent(const Theme& theme) : theme_(theme) {
    InputOption options;
    options.multiline = true;
    options.cursor_position = &cursor_;
    input_ = ClipboardController::MakeInput(&draft_, "", options);
    Add(input_);
}

void SpreadsheetComponent::Bind(std::shared_ptr<DocumentSession> document) {
    if (document_ == document) {
        if (document_ && active_sheet_ >= document_->spreadsheet->SheetCount()) {
            first_sheet_tab_ = 0;
            SelectSheet(0);
        }
        return;
    }
    CommitEdit();
    scrollbar_drag_.reset();
    resize_drag_.reset();
    document_ = std::move(document);
    viewport_ = {};
    bounds_ = {};
    grid_box_ = {};
    input_box_ = {};
    first_sheet_tab_ = 0;
    sheet_tabs_box_ = {};
    if (document_) SelectSheet(0);
}

bool SpreadsheetComponent::Edits(const DocumentSession* document) const {
    return document_ && document_.get() == document;
}

void SpreadsheetComponent::PasteText(std::string text) {
    if (!document_ || document_->read_only) return;
    if (!editing_) {
        BeginEdit();
        draft_.clear();
        cursor_ = 0;
    }
    const auto position = std::min(static_cast<size_t>(cursor_), draft_.size());
    draft_.insert(position, text);
    cursor_ = static_cast<int>(std::min(position + text.size(),
        static_cast<size_t>(std::numeric_limits<int>::max())));
}

std::string SpreadsheetComponent::AddressLabel() const {
    return ColumnLabel(viewport_.selected.column) + std::to_string(viewport_.selected.row + 1);
}

Element SpreadsheetComponent::OnRender() {
    if (!document_) return emptyElement();
    auto cell_value = editing_ ? input_->Render()
        : text(DisplayText(CurrentSheet().TextAt(viewport_.selected), 160));
    return vbox({
        hbox({
            text(" " + AddressLabel() + " ") | bold,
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

void SpreadsheetComponent::SelectSheet(size_t index) {
    CommitEdit();
    scrollbar_drag_.reset();
    resize_drag_.reset();
    active_sheet_ = index;
    viewport_ = {};
    const auto cursor = CurrentSheet().cursor;
    viewport_.selected = {std::min(cursor.row, Sheet::kMaxRows - 1),
        std::min(cursor.column, Sheet::kMaxColumns - 1)};
    reveal_active_sheet_ = true;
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
    } else {
        for (const auto& [box, index] : sheet_tab_boxes_) {
            if (box.Contain(x, y)) {
                if (index != active_sheet_) SelectSheet(index);
                break;
            }
        }
    }
    return true;
}

void SpreadsheetComponent::BeginEdit() {
    if (document_->read_only || editing_) return;
    viewport_.follow_selection = true;
    draft_ = CurrentSheet().TextAt(viewport_.selected);
    original_ = draft_;
    draft_address_ = viewport_.selected;
    cursor_ = static_cast<int>(std::min(draft_.size(), static_cast<size_t>(std::numeric_limits<int>::max())));
    editing_ = true;
    input_->TakeFocus();
}

void SpreadsheetComponent::CommitEdit() {
    if (!editing_) return;
    if (!document_->read_only && draft_ != original_ &&
        CurrentSheet().SetCell(draft_address_, std::move(draft_), document_->spreadsheet->date1904)) {
        document_->is_dirty = true;
        if (active_sheet_ >= first_sheet_tab_ && active_sheet_ < first_sheet_tab_ + visible_sheet_tabs_) {
            reveal_active_sheet_ = true;
        }
    }
    editing_ = false;
}

void SpreadsheetComponent::MoveSelection(int rows, int columns) {
    auto& address = viewport_.selected;
    address.row = std::min(Shift(address.row, rows), Sheet::kMaxRows - 1);
    address.column = std::min(Shift(address.column, columns), Sheet::kMaxColumns - 1);
    viewport_.follow_selection = true;
    CurrentSheet().cursor = address;
}

int SpreadsheetComponent::RowResizeEdge(const GridSpan& row) const {
    return row.last + static_cast<int>(options_.horizontal_gridlines && row.last < grid_box_.y_max);
}

bool SpreadsheetComponent::HandleResizeMouse(const Event& event) {
    const auto mouse = Event(event).mouse();
    auto& sheet = CurrentSheet();
    if (resize_drag_) {
        const auto& drag = *resize_drag_;
        if (mouse.motion == Mouse::Moved || mouse.motion == Mouse::Released) {
            auto& sizes = drag.column ? sheet.column_widths : sheet.row_heights;
            const int position = drag.column ? mouse.x : mouse.y;
            if (sizes.Set(drag.index, drag.initial_size + (position - drag.start))) {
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
        return column ? mouse.x == span.last : mouse.y == RowResizeEdge(span) &&
            (options_.horizontal_gridlines || mouse.x == std::min(grid_box_.x_max, grid_box_.x_min + kRowLabelWidth - 1));
    });
    if (span == spans.end()) return false;
    auto capture = CaptureMouse(event);
    if (!capture) return false;

    CommitEdit();
    viewport_.follow_selection = false;
    const auto& sizes = column ? sheet.column_widths : sheet.row_heights;
    resize_drag_ = ResizeDrag{column, span->index, column ? mouse.x : mouse.y,
        sizes.At(span->index), std::move(capture)};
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

    if (HandleSheetTabs(mouse.x, mouse.y)) return true;

    if (input_box_.Contain(mouse.x, mouse.y)) {
        const bool was_editing = editing_;
        BeginEdit();
        if (was_editing) input_->OnEvent(event);
        return true;
    }

    SelectGridPosition(mouse.x, mouse.y, true);
    return true;
}

bool SpreadsheetComponent::SelectGridPosition(int x, int y, bool allow_headers) {
    if (!grid_box_.Contain(x, y)) return false;
    const auto column = std::find_if(grid_columns_.begin(), grid_columns_.end(),
        [&](const GridSpan& span) { return span.Contains(x); });
    const auto row = std::find_if(grid_rows_.begin(), grid_rows_.end(),
        [&](const GridSpan& span) { return span.Contains(y); });
    if (!allow_headers && (column == grid_columns_.end() || row == grid_rows_.end())) return false;
    const bool column_header = y == grid_box_.y_min && column != grid_columns_.end();
    if (!column_header && row == grid_rows_.end()) return false;

    CommitEdit();
    if (row != grid_rows_.end()) viewport_.selected.row = row->index;
    if (column != grid_columns_.end()) viewport_.selected.column = column->index;
    viewport_.follow_selection = true;
    CurrentSheet().cursor = viewport_.selected;
    return true;
}

bool SpreadsheetComponent::SelectCellAt(int x, int y) {
    return document_ && SelectGridPosition(x, y, false);
}

const std::string& SpreadsheetComponent::SelectedCellText() {
    return CurrentSheet().TextAt(viewport_.selected);
}

NumberFormat SpreadsheetComponent::SelectedCellFormat() {
    return CurrentSheet().CellAt(viewport_.selected).format;
}

void SpreadsheetComponent::ApplyCellFormat(NumberFormat format) {
    if (!document_ || document_->read_only) return;
    CommitEdit();
    if (CurrentSheet().SetCellFormat(viewport_.selected, std::move(format), document_->spreadsheet->date1904)) {
        document_->is_dirty = true;
        reveal_active_sheet_ = true;
    }
}

void SpreadsheetComponent::ClearSelectedCell() {
    if (document_ && !document_->read_only && CurrentSheet().SetCell(viewport_.selected, {})) {
        document_->is_dirty = true;
        reveal_active_sheet_ = true;
    }
}

std::function<void(std::string)> SpreadsheetComponent::CellPasteTarget() const {
    return [document = std::weak_ptr<DocumentSession>(document_), sheet = active_sheet_,
        address = viewport_.selected](std::string text) {
        const auto session = document.lock();
        if (!session || session->read_only || !session->spreadsheet || sheet >= session->spreadsheet->SheetCount()) return;
        auto& workbook = *session->spreadsheet;
        if (workbook.At(sheet).SetCell(address, ClipboardController::NormalizeText(text), workbook.date1904)) {
            session->is_dirty = true;
        }
    };
}

bool SpreadsheetComponent::OnEvent(Event event) {
    if (!document_) return false;
    if (event.is_mouse()) return HandleMouse(event);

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

    if (event == Event::ArrowUp) MoveSelection(-1, 0);
    else if (event == Event::ArrowDown) MoveSelection(1, 0);
    else if (event == Event::ArrowLeft || event == Event::TabReverse) MoveSelection(0, -1);
    else if (event == Event::ArrowRight || event == Event::Tab) MoveSelection(0, 1);
    else if (event == Event::PageUp) MoveSelection(-static_cast<int>(viewport_.visible_rows), 0);
    else if (event == Event::PageDown) MoveSelection(static_cast<int>(viewport_.visible_rows), 0);
    else if (event == Event::Return) BeginEdit();
    else if (event == Event::Delete && !document_->read_only) {
        ClearSelectedCell();
    } else if (event.is_character() && !document_->read_only) {
        BeginEdit();
        draft_ = event.character();
        cursor_ = static_cast<int>(draft_.size());
    } else {
        return false;
    }
    return true;
}

} // namespace textlt
