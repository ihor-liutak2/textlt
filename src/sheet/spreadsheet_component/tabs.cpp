#include "sheet/spreadsheet_component.hpp"

#include <algorithm>
#include <utility>

#include "editor/document_session.hpp"
#include "ftxui/dom/node.hpp"
#include "theme.hpp"
#include "ui_horizontal_scroll.hpp"

namespace textlt {

using namespace ftxui;

namespace {

constexpr int kMinSheetNameWidth = 3;
constexpr int kMaxSheetNameWidth = 25;
constexpr int kSheetTabGap = 2;
constexpr int kSheetTabSuffixWidth = 1 + kSheetTabGap;

} // namespace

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

Element SpreadsheetComponent::RenderSheetTabs() {
    return std::make_shared<SheetTabsNode>(*this);
}

void SpreadsheetComponent::SelectSheet(size_t index) {
    if (!CommitEdit()) return;
    drawing_id_ = 0;
    hit_drawing_ = {};
    scrollbar_drag_.reset();
    resize_drag_.reset();
    selection_drag_.reset();
    fill_drag_.reset();
    active_sheet_ = index;
    axis_selection_.reset();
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
        if (!CommitEdit()) return true;
        const size_t added = session.AddSheet();
        if (SyncWorkbook(*document_, report_error_)) SelectSheet(added);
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

} // namespace textlt
