#include "modals/modal_pivot_table.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <tuple>

#include "modals/modal_window.hpp"
#include "ftxui/screen/terminal.hpp"

namespace textlt {
using namespace ftxui;

class PivotTableContent : public IModalContent {
public:
    PivotTableContent() {
        const auto dropdown = [&](std::vector<std::string>& labels, int& selected) {
            DropdownOption options;
            options.radiobox.entries = &labels;
            options.radiobox.selected = &selected;
            options.transform = [](bool open, Element title, Element list) {
                return open ? vbox({title, list | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 6)}) : title;
            };
            return Dropdown(std::move(options));
        };
        source_ = dropdown(sheets_, source_index_);
        range_ = Input(&range, "A1:D20");
        rows_ = dropdown(axis_fields_, row_);
        columns_ = dropdown(axis_fields_, column_);
        values_ = dropdown(value_fields_, value_);
        summaries_ = dropdown(summaries, summary_);
        filters_ = dropdown(axis_fields_, filter_);
        filter_values_ = dropdown(filter_items_, filter_item_);
        destinations_ = dropdown(destinations, destination_);
        address_ = Input(&address, "A1");
        name_ = Input(&name, "New sheet name");
        destination_detail_ = Container::Tab({name_, address_}, &detail_);
        filter_detail_ = Container::Tab({Renderer([] { return emptyElement(); }), filter_values_}, &show_filter_);
        new_destination_ = Container::Vertical({destinations_, destination_detail_});
        placement_ = Container::Tab({new_destination_, Renderer([] { return emptyElement(); })}, &editing_);
        controls_ = Container::Vertical({source_, range_, rows_, columns_, values_, summaries_, filters_,
            filter_detail_, placement_});
    }

    void Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection, std::optional<size_t> edit) {
        book_ = &workbook;
        replacing = edit;
        editing_ = edit.has_value();
        sheets_.clear();
        destinations = {"New sheet"};
        for (size_t index = 0; index < book_->SheetCount(); ++index) {
            sheets_.push_back(book_->At(index).name);
            destinations.push_back(book_->At(index).name);
        }
        source_index_ = static_cast<int>(book_->FindSheet(sheet).value_or(0));
        const auto& source = book_->At(source_index_);
        range = PivotRangeLabel(SuggestPivotRange(source, selection));
        name = "Pivot";
        for (size_t suffix = 2; std::find(sheets_.begin(), sheets_.end(), name) != sheets_.end(); ++suffix) {
            name = "Pivot " + std::to_string(suffix);
        }
        address = "A1";
        destination_ = detail_ = 0;
        row_ = column_ = filter_ = filter_item_ = value_ = summary_ = 0;
        summary_field_ = -1;
        field_key_ = {};
        preview_key_.reset();
        error.clear();
        if (edit) {
            const auto& existing = book_->pivots.at(*edit);
            source_index_ = static_cast<int>(book_->FindSheet(existing.source_sheet).value_or(0));
            range = PivotRangeLabel(existing.source);
            row_ = ToChoice(existing.fields.rows);
            column_ = ToChoice(existing.fields.columns);
            value_ = static_cast<int>(existing.fields.values);
            filter_ = ToChoice(existing.fields.filter);
            summary_ = static_cast<int>(existing.fields.summary);
            summary_field_ = value_;
            UpdatePreview();
            filter_item_ = existing.filter_value
                ? ToChoice(FindPivotFilterItem(filter_cells_, *existing.filter_value))
                : ToChoice(existing.fields.filter_item);
        }
        UpdatePreview();
        source_->TakeFocus();
    }

    void Apply(const PivotTableModal::Apply& apply) {
        UpdatePreview();
        if (!result_) return;
        auto pivot = replacing ? book_->pivots.at(*replacing) : PivotTable{};
        pivot.source_sheet = book_->At(source_index_).Id();
        pivot.source = *ParsePivotRange(range);
        pivot.fields = Fields();
        if (!replacing && destination_) {
            const auto parsed = ParsePivotRange(address);
            if (!parsed || !parsed->IsSingleCell()) {
                error = "Enter a destination cell such as A1.";
                return;
            }
            pivot.output_sheet = book_->At(static_cast<size_t>(destination_ - 1)).Id();
            pivot.output = *parsed;
        }
        try {
            apply(std::move(pivot), *result_, replacing, destination_ ? std::string{} : name);
        } catch (const std::exception& failure) {
            error = failure.what();
        }
    }

    void Close() {
        book_ = nullptr;
        result_.reset();
    }

    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return editing_ ? "Edit Pivot Table" : "Pivot Table"; }
    ModalSizePreference GetModalSizePreference() const override { return {76, 23}; }
    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }

    Element Render() override {
        UpdatePreview();
        const auto field = [](std::string label, const Component& control) {
            return hbox({text(std::move(label)) | size(WIDTH, EQUAL, 12), control->Render() | xflex});
        };
        const bool wide = Terminal::Size().dimx >= 78;
        Elements elements;
        const auto pair = [&](Element first, Element second) {
            if (wide) {
                elements.push_back(hbox({first | size(WIDTH, EQUAL, 33), text("    "), second | xflex}));
            } else {
                elements.push_back(std::move(first));
                elements.push_back(std::move(second));
            }
        };
        pair(field("Source", source_), field("Range", range_));
        elements.push_back(text("First row contains field names") | dim);
        elements.push_back(text(""));
        pair(field("Rows", rows_), field("Columns", columns_));
        pair(field("Values", values_), field("Summarize", summaries_));
        if (show_filter_) pair(field("Filter", filters_), field("Show", filter_values_));
        else elements.push_back(field("Filter", filters_));
        elements.push_back(text(""));
        if (result_) {
            elements.push_back(text("Preview") | bold);
            const auto& matrix = result_->cells;
            for (size_t row = result_->filter_rows;
                row < matrix.size() && row < result_->filter_rows + 5; ++row) {
                Elements cells;
                for (size_t col = 0; col < matrix[row].size() && col < 5; ++col) {
                    const auto& cell = matrix[row][col];
                    cells.push_back(text(cell.text) | size(WIDTH, EQUAL, col ? 11 : 18));
                }
                elements.push_back(hbox(std::move(cells)));
            }
        }
        if (!error.empty()) elements.push_back(paragraph(error));
        if (!editing_) {
            elements.push_back(text(""));
            pair(field("Place in", destinations_), detail_ ? field("Cell", address_) : field("Sheet name", name_));
        }
        return vbox(std::move(elements));
    }

private:
    static int ToChoice(std::optional<size_t> field) { return field ? static_cast<int>(*field + 1) : 0; }
    static std::optional<size_t> FromChoice(int field) {
        return field > 0 ? std::optional<size_t>(field - 1) : std::nullopt;
    }

    PivotFields Fields() const {
        PivotFields fields{FromChoice(row_), FromChoice(column_), static_cast<size_t>(value_), FromChoice(filter_),
            FromChoice(filter_item_), static_cast<PivotSummary>(summary_)};
        if (replacing) {
            const auto& existing = book_->pivots.at(*replacing).fields;
            fields.row_grand_totals = existing.row_grand_totals;
            fields.column_grand_totals = existing.column_grand_totals;
        }
        return fields;
    }

    void UpdatePreview() {
        if (!book_) return;
        detail_ = destination_ ? 1 : 0;
        const auto parsed = ParsePivotRange(range);
        const auto field_key = std::make_pair(source_index_, range);
        const auto& source = book_->At(source_index_);
        if (field_key != field_key_) {
            field_key_ = field_key;
            value_fields_ = parsed ? PivotHeaders(source, *parsed) : std::vector<std::string>{};
            std::map<std::string, size_t> occurrences;
            for (const auto& label : value_fields_) ++occurrences[label];
            for (size_t index = 0; index < value_fields_.size(); ++index) {
                auto& label = value_fields_[index];
                const auto address = PivotAddress({parsed->First().row, parsed->First().column + index});
                if (label.empty()) label = "(blank) · " + address;
                else if (occurrences[label] > 1) label += " · " + address;
            }
            if (value_fields_.empty()) value_fields_.push_back("Choose a range");
            axis_fields_ = {"None"};
            axis_fields_.insert(axis_fields_.end(), value_fields_.begin(), value_fields_.end());
            value_ = std::clamp(value_, 0, static_cast<int>(value_fields_.size() - 1));
            const int last = static_cast<int>(axis_fields_.size() - 1);
            row_ = std::clamp(row_, 0, last);
            column_ = std::clamp(column_, 0, last);
            filter_ = std::clamp(filter_, 0, last);
            filter_key_.reset();
        }
        show_filter_ = filter_ ? 1 : 0;
        const auto filter_key = std::make_tuple(source_index_, range, filter_);
        if (filter_key_ != filter_key) {
            filter_key_ = filter_key;
            filter_item_ = 0;
            filter_items_ = {"All"};
            filter_cells_.clear();
            if (parsed && filter_) {
                filter_cells_ = PivotFilterItems(source, *parsed, static_cast<size_t>(filter_ - 1));
                for (const auto& cell : filter_cells_) {
                    filter_items_.push_back(cell.text.empty() ? "(blank)" : cell.text);
                }
            }
        }
        if (summary_field_ != value_ && parsed && parsed->Area() <= 500'000) {
            summary_field_ = value_;
            const auto column = parsed->First().column + static_cast<size_t>(value_);
            const auto first = parsed->First().row + 1;
            const auto last = parsed->Last().row;
            summary_ = static_cast<int>(PivotSummary::Count);
            for (size_t row = first; row <= last; ++row) {
                if (source.CellAt({row, column}).kind == Cell::Kind::Number) {
                    summary_ = static_cast<int>(PivotSummary::Sum);
                    break;
                }
            }
        }
        const auto key = std::make_tuple(source_index_, range, row_, column_, value_, summary_, filter_, filter_item_);
        if (preview_key_ == key) return;
        preview_key_ = key;
        result_.reset();
        error.clear();
        if (!parsed) {
            error = "Enter a source range such as A1:D20.";
            return;
        }
        if (!row_ && !column_) {
            error = "Choose a row or column field.";
            return;
        }
        try {
            result_ = CalculatePivot(source, *parsed, Fields());
        } catch (const std::exception& failure) {
            error = failure.what();
        }
    }

    const SpreadsheetSession* book_ = nullptr;
    std::optional<size_t> replacing;
    std::optional<PivotResult> result_;
    std::string range, address, name, error;
    std::vector<std::string> sheets_, axis_fields_, value_fields_, filter_items_;
    std::vector<Cell> filter_cells_;
    std::vector<std::string> summaries{"Sum", "Count", "Average", "Min", "Max"};
    std::vector<std::string> destinations;
    int source_index_ = 0, row_ = 0, column_ = 0, value_ = 0, summary_ = 0, filter_ = 0, filter_item_ = 0;
    int summary_field_ = -1;
    int destination_ = 0, detail_ = 0, editing_ = 0, show_filter_ = 0;
    std::pair<int, std::string> field_key_;
    std::optional<std::tuple<int, std::string, int>> filter_key_;
    std::optional<std::tuple<int, std::string, int, int, int, int, int, int>> preview_key_;
    Component controls_, source_, range_, rows_, columns_, values_, summaries_, filters_, filter_values_;
    Component destinations_, destination_detail_, address_, name_, filter_detail_, new_destination_, placement_;
};

PivotTableModal::PivotTableModal(const Theme& theme, Apply apply, std::function<void()> close)
    : content_(std::make_shared<PivotTableContent>()),
      window_(Make<ModalWindow>(content_, &theme, close)) {
    window_->SetMaximizeEnabled(false);
    window_->SetFooterSeparatorVisible(false);
    window_->SetBodyFrameScrolling(true);
    window_->SetCycleBodyWithFooter(true);
    window_->SetFooterButtons({
        {"Cancel", std::move(close), ButtonRole::Default, {}},
        {"Apply", [this, apply = std::move(apply)] { content_->Apply(apply); }, ButtonRole::Primary, {}},
    });
}

Component PivotTableModal::View() const { return window_; }

void PivotTableModal::Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection,
    std::optional<size_t> editing) {
    content_->Open(workbook, sheet, selection, editing);
    open_ = true;
    window_->TakeFocus();
}

void PivotTableModal::Close() {
    open_ = false;
    content_->Close();
}

} // namespace textlt
