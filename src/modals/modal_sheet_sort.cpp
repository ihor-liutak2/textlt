#include "modals/modal_sheet_sort.hpp"

#include <charconv>
#include <stdexcept>

#include "modals/modal_window.hpp"
#include "sheet/pivot_calculation.hpp"

namespace textlt {
using namespace ftxui;

class SheetSortContent : public IModalContent {
public:
    SheetSortContent() {
        orientation_ = Toggle(std::vector<std::string>{"Top to bottom", "Left to right"}, &direction_);
        headers_ = Checkbox("Keep first row or column as headers", &has_headers_);
        case_ = Checkbox("Case sensitive", &case_sensitive_);
        levels_ = Container::Vertical({});
        controls_ = Container::Vertical({orientation_, headers_, case_, levels_});
    }

    void Open(CellRange range, SheetSortKey key, SheetSortModal::Apply apply) {
        range_ = range;
        apply_ = std::move(apply);
        direction_ = 0;
        has_headers_ = case_sensitive_ = false;
        error_.clear();
        levels_->DetachAllChildren();
        keys_.clear();
        AddLevel();
        keys_.front()->field = PivotAddress({0, key.field});
        keys_.front()->field.pop_back();
        keys_.front()->descending = key.descending;
    }

    void Close() { apply_ = {}; }

    void AddLevel() {
        if (keys_.size() == 64) return;
        auto level = std::make_unique<Level>();
        level->input = Input(&level->field, "Column or row");
        level->order = Toggle(std::vector<std::string>{"Ascending", "Descending"}, &level->descending);
        level->controls = Container::Horizontal({level->input, level->order});
        levels_->Add(level->controls);
        keys_.push_back(std::move(level));
        keys_.back()->input->TakeFocus();
    }

    void RemoveLevel() {
        if (keys_.size() == 1) return;
        keys_.back()->controls->Detach();
        keys_.pop_back();
        keys_.back()->input->TakeFocus();
    }

    bool Apply() {
        SheetSortOptions options{direction_ ? SheetAxis::Column : SheetAxis::Row, has_headers_, case_sensitive_, {}};
        for (const auto& level : keys_) {
            const auto field = ReadField(level->field);
            if (!field) {
                error_ = direction_ ? "Enter a row number for each level, such as 2." :
                    "Enter a column letter for each level, such as B.";
                return false;
            }
            options.keys.push_back({*field, level->descending != 0});
        }
        try {
            apply_(options);
            return true;
        } catch (const std::exception& error) {
            error_ = error.what();
            return false;
        }
    }

    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return "Custom Sort"; }
    ModalSizePreference GetModalSizePreference() const override { return {64, 19}; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }

    Element Render() override {
        Elements levels;
        for (size_t index = 0; index < keys_.size(); ++index) {
            const auto& key = *keys_[index];
            levels.push_back(hbox({text(index ? "Then by   " : "Sort by   "),
                key.input->Render() | size(WIDTH, EQUAL, 12), text("  "), key.order->Render()}));
        }
        return vbox({text("Range " + PivotRangeLabel(range_)), orientation_->Render(), headers_->Render(),
            case_->Render(), text(direction_ ? "Use row numbers for sort levels" : "Use column letters for sort levels") | dim,
            vbox(std::move(levels)) | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 7), paragraph(error_)});
    }

private:
    struct Level {
        std::string field;
        int descending = 0;
        Component input, order, controls;
    };

    std::optional<size_t> ReadField(std::string_view field) const {
        const auto first = field.find_first_not_of(' ');
        if (first == field.npos) return std::nullopt;
        field = field.substr(first, field.find_last_not_of(' ') - first + 1);
        if (direction_) {
            size_t row = 0;
            const auto end = field.data() + field.size();
            const auto parsed = std::from_chars(field.data(), end, row);
            if (parsed.ec == std::errc{} && parsed.ptr == end && row) return row - 1;
            return std::nullopt;
        }
        if (field.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != field.npos) return std::nullopt;
        const auto cell = ParsePivotRange(std::string(field) + "1");
        return cell ? std::optional<size_t>{cell->First().column} : std::nullopt;
    }

    CellRange range_{{}, {}};
    SheetSortModal::Apply apply_;
    int direction_ = 0;
    bool has_headers_ = false;
    bool case_sensitive_ = false;
    std::string error_;
    std::vector<std::unique_ptr<Level>> keys_;
    Component orientation_, headers_, case_, levels_, controls_;
};

SheetSortModal::SheetSortModal(const Theme& theme, std::function<void()> close)
    : content_(std::make_shared<SheetSortContent>()),
      window_(Make<ModalWindow>(content_, &theme, close)) {
    window_->SetMaximizeEnabled(false);
    window_->SetCycleBodyWithFooter(true);
    window_->SetWrapFooterButtons(true);
    window_->SetFooterButtons({
        {"Add Level", [this] { content_->AddLevel(); }},
        {"Remove Level", [this] { content_->RemoveLevel(); }},
        {"Cancel", close},
        {"Sort", [this, close] { if (content_->Apply()) close(); }, ButtonRole::Primary},
    }, 2);
}

Component SheetSortModal::View() const { return window_; }

void SheetSortModal::Open(CellRange range, SheetSortKey key, Apply apply) {
    content_->Open(range, key, std::move(apply));
    open_ = true;
    window_->TakeFocus();
}

void SheetSortModal::Close() {
    open_ = false;
    content_->Close();
}

} // namespace textlt
