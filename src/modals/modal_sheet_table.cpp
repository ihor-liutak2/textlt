#include "modals/modal_sheet_table.hpp"
#include "modals/modal_window.hpp"
#include "sheet/pivot_calculation.hpp"

#include "theme.hpp"
#include "ui_scrollbar.hpp"
#include "ftxui/screen/terminal.hpp"

#include <algorithm>
#include "unicode_case.hpp"

namespace textlt {
using namespace ftxui;

namespace {
class FilterValues final : public ComponentBase {
public:
    FilterValues(const Theme& theme, TableEdit& edit) : theme_(theme) {
        for (auto& [value, selected] : edit.values) {
            auto number = edit.numbers.find(value);
            const auto label = value.empty() ? "(Blanks)" : value;
            entries_.push_back({label, unicode::FoldText(label), &selected,
                number == edit.numbers.end() ? std::nullopt : std::optional<double>(number->second), value.empty()});
        }
        std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
            if (a.blank != b.blank) return b.blank;
            if (a.number.has_value() != b.number.has_value()) return a.number.has_value();
            return a.number ? a.number < b.number : a.folded < b.folded;
        });
        Search("");
    }

    void ReleaseMouse() { drag_.reset(); }
    void SetRows(int count) {
        rows_ = count;
        Scroll(first_);
    }
    void Search(const std::string& query) {
        matches_.clear();
        const auto folded = unicode::FoldText(query);
        for (auto& entry : entries_)
            if (entry.folded.find(folded) != std::string::npos) matches_.push_back(&entry);
        cursor_ = -1;
        first_ = 0;
    }

    void RestrictToMatches(TableEdit& request) const {
        for (auto& [key, selected] : request.values) selected = false;
        for (auto* entry : matches_) request.values.at(entry->blank ? "" : entry->label) = *entry->selected;
    }

    bool Focusable() const override { return true; }
    Element OnRender() override {
        const auto bar = Metrics();
        Elements rows;
        const auto selected = std::count_if(matches_.begin(), matches_.end(), [](auto* item) { return *item->selected; });
        const auto row = [&](int index, std::string mark, const std::string& label) {
            auto item = hbox({text(" " + mark + " "), text(label) | flex, filler()});
            if (Focused() && cursor_ == index)
                item = item | bgcolor(theme_.modal_selected_item_bg) | color(theme_.modal_selected_item_fg);
            return item;
        };
        rows.push_back(matches_.empty() ? text("   No matches") | dim :
            row(-1, selected == 0 ? "☐" : size_t(selected) == matches_.size() ? "☑" : "▣", "(Select All)") | bold);
        for (int i = 0; i < bar.length; ++i) {
            const int index = first_ + i;
            auto item = index < Count() ? row(index, *matches_[index]->selected ? "☑" : "☐", matches_[index]->label)
                                        : text("");
            const bool thumb = i >= bar.thumb_start && i < bar.thumb_start + bar.thumb_length;
            rows.push_back(hbox({item | flex, text(!bar.max_offset ? " " : thumb ? "┃" : "│")
                | color(thumb ? theme_.modal_input_fg : theme_.modal_border)}));
        }
        return vbox(std::move(rows)) | reflect(box_);
    }

    bool OnEvent(Event event) override {
        const auto bar = Metrics();
        if (event.is_mouse()) {
            const auto mouse = event.mouse();
            const int pos = mouse.y - box_.y_min - 1;
            if (drag_) {
                if (mouse.motion == Mouse::Released) drag_.reset();
                else if (mouse.motion == Mouse::Moved)
                    Scroll(bar.OffsetForThumb(std::clamp(pos - grab_, 0, bar.Travel())));
                return true;
            }
            if (!box_.Contain(mouse.x, mouse.y)) return false;
            if (mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelDown) {
                Scroll(first_ + (mouse.button == Mouse::WheelUp ? -3 : 3));
                return true;
            }
            if (mouse.button != Mouse::Left || mouse.motion != Mouse::Pressed) return false;
            TakeFocus();
            if (mouse.x == box_.x_max && pos >= 0 && bar.max_offset) {
                grab_ = pos - bar.thumb_start;
                if (grab_ >= 0 && grab_ < bar.thumb_length) drag_ = CaptureMouse(event);
                else Scroll(first_ + (grab_ < 0 ? -bar.length : bar.length));
                return true;
            }
            if (pos >= 0 && first_ + pos >= Count()) return true;
            cursor_ = pos < 0 ? -1 : first_ + pos;
            ToggleValue();
            return true;
        }
        if (event == Event::Character(' ') || event == Event::Return) {
            ToggleValue();
            return true;
        }
        if (event == Event::ArrowUp && cursor_ >= 0) --cursor_;
        else if (event == Event::ArrowDown && cursor_ + 1 < Count()) ++cursor_;
        else if (event == Event::PageDown) cursor_ = std::min(Count() - 1, cursor_ + bar.length);
        else if (event == Event::PageUp) cursor_ = std::max(-1, cursor_ - bar.length);
        else if (event == Event::Home) cursor_ = -1;
        else if (event == Event::End) cursor_ = Count() - 1;
        else return false;
        first_ = std::max(0, std::clamp(first_, cursor_ - bar.length + 1, cursor_));
        return true;
    }
private:
    struct Entry {
        std::string label, folded;
        bool* selected;
        std::optional<double> number;
        bool blank;
    };
    int Count() const { return static_cast<int>(matches_.size()); }
    ScrollbarMetrics Metrics() const { return {rows_, Count(), first_}; }
    void Scroll(int offset) {
        const auto bar = Metrics();
        first_ = std::clamp(offset, 0, bar.max_offset);
        if (cursor_ >= 0) cursor_ = std::clamp(cursor_, first_, first_ + bar.length - 1);
    }
    void ToggleValue() {
        if (cursor_ < 0) {
            const bool select = std::any_of(matches_.begin(), matches_.end(), [](auto* item) { return !*item->selected; });
            for (auto* item : matches_) *item->selected = select;
        } else {
            auto& selected = *matches_[cursor_]->selected;
            selected = !selected;
        }
    }
    const Theme& theme_;
    std::vector<Entry> entries_;
    std::vector<Entry*> matches_;
    Box box_{0, -1, 0, -1};
    CapturedMouse drag_;
    int rows_ = 8;
    int first_ = 0, cursor_ = -1, grab_ = 0;
};
} // namespace

class SheetTableContent : public IModalContent {
public:
    SheetTableContent(const Theme& theme, std::function<void()> close) : theme_(theme), close_(std::move(close)) {}
    void Open(TableEdit edit, std::function<void(const TableEdit&)> apply) {
        controls_->DetachAllChildren();
        edit_ = std::move(edit);
        apply_ = std::move(apply);
        error_.clear();
        search_.clear();
        list_.reset();
        search_input_.reset();
        compare_ = false;
        if (edit_.action == TableAction::Properties) {
            range_ = PivotRangeLabel(edit_.range);
            Field("Table name", &edit_.name, "Table1");
            Field("Range", &range_, "B4:F25");
            Field("Style", &edit_.style, "Workbook default");
            controls_->Add(Container::Horizontal({Checkbox("Header row  ", &edit_.headers),
                Checkbox("Totals row  ", &edit_.totals), Checkbox("Banded rows", &edit_.stripes)}));
            auto column = PivotAddress({0, edit_.column});
            column.pop_back();
            controls_->Add(Container::Horizontal({Checkbox("First column  ", &edit_.first_column),
                Checkbox("Last column  ", &edit_.last_column), Checkbox("Banded columns", &edit_.column_stripes)}));
            Field("Formula " + column, &edit_.formula, "Optional, e.g. =[@Price]*[@Qty]");
            controls_->Add(Renderer([] { return text("A new formula fills the entire selected column in the table.") | dim; }));
            return;
        }
        const bool number = edit_.kind == TableEdit::Kind::Number;
        const bool date = edit_.kind == TableEdit::Kind::Date;
        Action("↑", number ? "Sort Smallest to Largest" : date ? "Sort Oldest to Newest" : "Sort A to Z",
            [this] { Submit(TableAction::Ascending); });
        Action("↓", number ? "Sort Largest to Smallest" : date ? "Sort Newest to Oldest" : "Sort Z to A",
            [this] { Submit(TableAction::Descending); });
        if (edit_.filtered) Action("×", "Clear Filter", [this] { Submit(TableAction::Clear); });
        else controls_->Add(Renderer([this] { return text(" ×  Clear Filter") | color(theme_.button_disabled_fg); }));
        Action("›", number ? "Number Filters" : date ? "Date Filters" : "Text Filters", [this] {
            compare_ = !compare_;
            error_.clear();
            (compare_ ? operand_input_ : search_input_)->TakeFocus();
        });
        controls_->Add(Renderer([this] { return separator() | color(theme_.modal_border); }));
        list_ = Make<FilterValues>(theme_, edit_);
        auto input = InputOption::Default();
        input.multiline = false;
        input.on_enter = [this] { Submit(); };
        operand_input_ = Input(&edit_.operand, date ? "YYYY-MM-DD" : number ? "Number" : "Text or wildcard", input);
        input.on_change = [this] { list_->Search(search_); };
        search_input_ = Input(&search_, "Search values", input);
        auto search = Renderer(search_input_, [this] {
            return hbox({text(" /  ") | dim, search_input_->Render() | flex}) | bgcolor(theme_.modal_background);
        });
        controls_->Add(Maybe(Container::Vertical({search, list_}), [this] { return !compare_; }));
        auto comparison = Container::Vertical({
            Toggle(std::vector<std::string>{"=", "≠", "<", "≤", ">", "≥", "Contains"}, &edit_.comparison),
            operand_input_});
        controls_->Add(Maybe(comparison, [this] { return compare_; }));
    }
    void FitBelow(Box anchor) {
        if (!list_) return;
        const int available = Terminal::Size().dimy - anchor.y_min - 1;
        rows_ = available >= 15 ? std::min(8, available - 11) : 8;
        list_->SetRows(rows_);
    }
    void Focus() { (search_input_ ? search_input_ : controls_)->TakeFocus(); }
    bool IsFilter() const { return edit_.action != TableAction::Properties; }

    void Submit(std::optional<TableAction> action = {}) {
        try {
            auto request = edit_;
            if (request.action == TableAction::Properties) {
                const auto range = ParsePivotRange(range_);
                if (!range) throw std::invalid_argument("Enter a valid cell range.");
                request.range = *range;
            } else {
                request.action = action.value_or(compare_ ? TableAction::Compare : TableAction::Values);
                if (request.action == TableAction::Values && !search_.empty()) list_->RestrictToMatches(request);
            }
            apply_(request);
            close_();
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }
    void Close() {
        apply_ = {};
        // Release mouse capture even if Escape closes the list mid-drag.
        if (list_) list_->ReleaseMouse();
    }
    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override {
        if (edit_.action != TableAction::Properties) return "AutoFilter · " + edit_.name;
        return edit_.table ? "Table Properties" : "Insert Table";
    }
    ModalSizePreference GetModalSizePreference() const override {
        if (!IsFilter()) return {68, 15};
        return {38, (compare_ ? 11 : 11 + rows_) + (error_.empty() ? 0 : 2)};
    }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    Element Render() override {
        auto body = controls_->Render();
        return error_.empty() ? body : vbox({body, paragraph(error_)});
    }
private:
    void Field(std::string label, std::string* value, std::string placeholder) {
        auto input = Input(value, placeholder);
        controls_->Add(Renderer(input, [input, label] {
            return hbox({text(label) | size(WIDTH, EQUAL, 14), input->Render() | flex});
        }));
    }
    void Action(std::string icon, std::string label, std::function<void()> run) {
        auto style = ButtonOption::Simple();
        style.transform = [this, icon](const EntryState& state) {
            auto item = hbox({text(" " + icon + "  ") | bold, text(state.label), filler()});
            if (state.focused || state.active)
                item = item | bgcolor(theme_.modal_selected_item_bg) | color(theme_.modal_selected_item_fg);
            return item;
        };
        controls_->Add(Button(std::move(label), std::move(run), style));
    }

    const Theme& theme_;
    std::function<void()> close_;
    std::shared_ptr<FilterValues> list_;
    Component search_input_, operand_input_;
    Component controls_ = Container::Vertical({});
    TableEdit edit_;
    std::function<void(const TableEdit&)> apply_;
    int rows_ = 8;
    bool compare_ = false;
    std::string range_, search_, error_;
};

SheetTableModal::SheetTableModal(const Theme& theme, std::function<void()> close)
    : close_(close), content_(std::make_shared<SheetTableContent>(theme, close)),
      window_(Make<ModalWindow>(content_, &theme, close)) {
    window_->SetMaximizeEnabled(false);
    window_->SetCycleBodyWithFooter(true);
    view_ = CatchEvent(window_, [this](Event event) {
        if (open_ && content_->IsFilter() && event.is_mouse() &&
            event.mouse().motion == Mouse::Pressed && event.mouse().button == Mouse::Left &&
            !popup_.Contain(event.mouse().x, event.mouse().y)) {
            close_();
            return true;
        }
        return false;
    });
}
Component SheetTableModal::View() const { return view_; }
Element SheetTableModal::Render() {
    auto popup = view_->Render() | reflect(popup_);
    if (!content_->IsFilter() || anchor_.IsEmpty()) return popup | center;
    const auto viewport = Terminal::Size();
    const auto size_hint = content_->GetModalSizePreference();
    const int x = std::clamp(anchor_.x_max - size_hint.width, 0, std::max(0, viewport.dimx - size_hint.width));
    int y = anchor_.y_min + 1;
    if (y + size_hint.height > viewport.dimy && anchor_.y_min >= size_hint.height)
        y = anchor_.y_min - size_hint.height;
    y = std::clamp(y, 0, std::max(0, viewport.dimy - size_hint.height));
    return vbox({emptyElement() | size(HEIGHT, EQUAL, y),
        hbox({emptyElement() | size(WIDTH, EQUAL, x), std::move(popup)})});
}
void SheetTableModal::Open(Box anchor, TableEdit edit, std::function<void(const TableEdit&)> apply) {
    anchor_ = anchor;
    content_->Open(std::move(edit), std::move(apply));
    content_->FitBelow(anchor);
    window_->SetBodyFrameScrolling(!content_->IsFilter());
    window_->SetHeaderCloseVisible(!content_->IsFilter());
    window_->SetFooterButtons({{content_->IsFilter() ? "OK" : "Apply", [this] { content_->Submit(); }, ButtonRole::Primary},
        {"Cancel", close_}});
    open_ = true;
    content_->Focus();
}
void SheetTableModal::Close() {
    open_ = false;
    content_->Close();
}
} // namespace textlt
