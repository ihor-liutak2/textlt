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
constexpr int kCellWidth = 15;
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
        component.vertical_scrollbar_ = {};
        component.horizontal_scrollbar_ = {};
        component.grid_box_ = box;
        if (box.IsEmpty()) return;

        auto& view = component.viewport_;
        const auto& sheet = component.CurrentSheet();
        const int row_step = component.GridRowStep();
        const int height = box.y_max - box.y_min + 1;
        const int pane_width = BoxWidth(box);
        const bool show_vertical = pane_width > kRowLabelWidth + 2 && height > row_step;
        const bool show_horizontal = pane_width > kRowLabelWidth + 2 && height > row_step + 1;
        const Box grid{box.x_min, box.x_max - static_cast<int>(show_vertical), box.y_min,
            box.y_max - static_cast<int>(show_horizontal)};
        component.grid_box_ = grid;
        const int width = BoxWidth(grid);
        view.visible_rows = static_cast<size_t>(std::max(1, (grid.y_max - grid.y_min) / row_step));
        view.visible_columns = static_cast<size_t>(
            std::max(1, (width - kRowLabelWidth) / kCellWidth));
        if (view.follow_selection) component.KeepSelectionVisible();
        view.first_row = std::min(view.first_row, Sheet::kMaxRows - std::min(view.visible_rows, Sheet::kMaxRows));
        view.first_column = std::min(view.first_column,
            Sheet::kMaxColumns - std::min(view.visible_columns, Sheet::kMaxColumns));

        for (int y = grid.y_min; y <= grid.y_max; ++y) {
            const int offset = y - grid.y_min;
            if (offset % row_step != 0) {
                if (y < grid.y_max) AddRule(grid, y, width);
                continue;
            }

            const bool header = offset == 0;
            const size_t row = header ? 0 : view.first_row + static_cast<size_t>(offset / row_step - 1);
            if (row >= Sheet::kMaxRows) break;
            AddCell(grid.x_min, y, std::min(kRowLabelWidth, width),
                header ? "" : std::to_string(row + 1), true, false);
            for (int x = grid.x_min + kRowLabelWidth; x <= grid.x_max; x += kCellWidth) {
                const size_t column = view.first_column +
                    static_cast<size_t>((x - grid.x_min - kRowLabelWidth) / kCellWidth);
                if (column >= Sheet::kMaxColumns) break;
                const bool selected = !header && row == view.selected.row && column == view.selected.column;
                const auto label = header ? ColumnLabel(column) : DisplayText(sheet.TextAt({row, column}), kCellWidth - 3);
                AddCell(x, y, std::min(kCellWidth, grid.x_max - x + 1), label, header, selected);
            }
        }

        // Grow the scroll range with navigation or data without allocating empty cells.
        view.scroll_rows = std::min(Sheet::kMaxRows, std::max({view.scroll_rows, sheet.RowCount(),
            view.selected.row + 1, view.first_row + view.visible_rows, 2 * view.visible_rows}));
        view.scroll_columns = std::min(Sheet::kMaxColumns, std::max({view.scroll_columns, sheet.ColumnCount(),
            view.selected.column + 1, view.first_column + view.visible_columns, 2 * view.visible_columns}));
        if (show_vertical) {
            const Box track{box.x_max, box.x_max, grid.y_min + 1, grid.y_max};
            component.vertical_scrollbar_ = {track, ScrollbarMetrics(track.y_max - track.y_min + 1,
                ScrollbarUnits(view.visible_rows), ScrollbarUnits(view.scroll_rows), ScrollbarUnits(view.first_row))};
            AddScrollbar(component.vertical_scrollbar_, false);
        }
        if (show_horizontal) {
            const Box track{grid.x_min + kRowLabelWidth, grid.x_max, box.y_max, box.y_max};
            component.horizontal_scrollbar_ = {track, ScrollbarMetrics(BoxWidth(track),
                ScrollbarUnits(view.visible_columns), ScrollbarUnits(view.scroll_columns),
                ScrollbarUnits(view.first_column))};
            AddScrollbar(component.horizontal_scrollbar_, true);
        }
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

    void AddRule(Box box, int y, int width) {
        const auto& options = component_.options_;
        const char* rule_segment = options.dotted_gridlines ? "┄" : "─";
        const char* junction = options.dotted_gridlines ? "·" : "┼";
        std::string line;
        for (int offset = 0; offset < width; ++offset) {
            const bool intersection = options.vertical_gridlines &&
                offset >= kRowLabelWidth - 1 && (offset - kRowLabelWidth + 1) % kCellWidth == 0;
            line += intersection ? junction : rule_segment;
        }
        auto rule = text(line) | color(component_.theme_.gutter);
        rule->ComputeRequirement();
        rule->SetBox({box.x_min, box.x_max, y, y});
        children_.push_back(std::move(rule));
    }

    void AddCell(int x, int y, int width, const std::string& value, bool header, bool selected) {
        const auto& theme = component_.theme_;
        const bool separator = component_.options_.vertical_gridlines && width > 1;
        const int content_width = width - static_cast<int>(separator);
        const auto label = VisibleLabel(value, 0, std::max(0, content_width - 1));
        std::string caption = " " + label;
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
    KeepSelectionVisible();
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
        CurrentSheet().SetCell(draft_address_, std::move(draft_))) {
        document_->is_dirty = true;
        if (active_sheet_ >= first_sheet_tab_ && active_sheet_ < first_sheet_tab_ + visible_sheet_tabs_) {
            reveal_active_sheet_ = true;
        }
    }
    editing_ = false;
}

void SpreadsheetComponent::KeepSelectionVisible() {
    auto& view = viewport_;
    if (view.selected.row < view.first_row) view.first_row = view.selected.row;
    if (view.selected.row - view.first_row >= view.visible_rows) {
        view.first_row = view.selected.row - view.visible_rows + 1;
    }
    if (view.selected.column < view.first_column) view.first_column = view.selected.column;
    if (view.selected.column - view.first_column >= view.visible_columns) {
        view.first_column = view.selected.column - view.visible_columns + 1;
    }
}

void SpreadsheetComponent::MoveSelection(int rows, int columns) {
    auto& address = viewport_.selected;
    address.row = std::min(Shift(address.row, rows), Sheet::kMaxRows - 1);
    address.column = std::min(Shift(address.column, columns), Sheet::kMaxColumns - 1);
    viewport_.follow_selection = true;
    KeepSelectionVisible();
    CurrentSheet().cursor = address;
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
    if (HandleScrollbarMouse(event)) return true;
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

    const int row_offset = mouse.y - grid_box_.y_min;
    const int row_step = GridRowStep();
    if (!grid_box_.Contain(mouse.x, mouse.y) || row_offset % row_step != 0) return true;

    const int column_offset = mouse.x - grid_box_.x_min - kRowLabelWidth;
    if (row_offset == 0 && column_offset < 0) return true;

    CommitEdit();
    if (row_offset > 0) {
        viewport_.selected.row = std::min(Sheet::kMaxRows - 1,
            viewport_.first_row + static_cast<size_t>(row_offset / row_step - 1));
    }
    if (column_offset >= 0) {
        const auto column = viewport_.first_column + static_cast<size_t>(column_offset / kCellWidth);
        if (column < Sheet::kMaxColumns) viewport_.selected.column = column;
    }
    viewport_.follow_selection = true;
    KeepSelectionVisible();
    CurrentSheet().cursor = viewport_.selected;
    return true;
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
        if (CurrentSheet().SetCell(viewport_.selected, {})) document_->is_dirty = true;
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
