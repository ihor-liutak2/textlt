#include "modals/modal_pivot_table.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "modals/modal_window.hpp"
#include "modals/pivot_condition_editor.hpp"
#include "ftxui/screen/terminal.hpp"

namespace textlt {
using namespace ftxui;

class PivotTableContent : public IModalContent {
public:
    PivotTableContent() {
        for (size_t index = 0; index < PivotSummaryCount(); ++index) {
            summaries.emplace_back(PivotSummaryLabel(static_cast<PivotSummary>(index)));
        }
        const auto dropdown = [&](std::vector<std::string>& labels, int& selected,
                                  std::function<void()> on_change = {}) {
            DropdownOption options;
            options.radiobox.entries = &labels;
            options.radiobox.selected = &selected;
            if (on_change) options.radiobox.on_change = std::move(on_change);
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
        extra_value_ = dropdown(value_fields_, extra_field_);
        extra_summary_ = dropdown(summaries, extra_aggregation_);
        more_values_ = Checkbox("Additional values", &show_more_values_);
        add_value_ = Button("Add value", [this] {
            extra_values_.push_back({static_cast<size_t>(extra_field_),
                static_cast<PivotSummary>(extra_aggregation_)});
        });
        remove_value_ = Button("Remove last", [this] {
            if (!extra_values_.empty()) extra_values_.pop_back();
        });
        extra_controls_ = Container::Tab({Renderer([] { return emptyElement(); }),
            Container::Vertical({extra_value_, extra_summary_, Container::Horizontal({add_value_, remove_value_})})},
            &show_extra_controls_);

        filters_ = dropdown(axis_fields_, filter_);
        filter_values_ = dropdown(filter_items_, filter_item_);
        destinations_ = dropdown(destinations, destination_, [this] { error.clear(); });
        InputOption placement_option;
        placement_option.on_change = [this] { error.clear(); };
        address_ = Input(&address, "A1", placement_option);
        name_ = Input(&name, "New sheet name", std::move(placement_option));
        destination_detail_ = Container::Tab({name_, address_}, &detail_);
        filter_detail_ = Container::Tab({Renderer([] { return emptyElement(); }), filter_values_}, &show_filter_);
        new_destination_ = Container::Vertical({destinations_, destination_detail_});
        placement_ = Container::Tab({new_destination_, Renderer([] { return emptyElement(); })}, &editing_);
        Components controls{source_, range_, rows_, columns_, values_, summaries_};
        if (HasAdditionalValues()) {
            controls.push_back(more_values_);
            controls.push_back(extra_controls_);
        }
        controls.insert(controls.end(), {filters_, filter_detail_, placement_});
        saved_value_ = dropdown(saved_value_names_, saved_value_index_, [this] { ReadValueControls(); });
        saved_summary_ = dropdown(summaries, saved_aggregation_, [this] {
            if (!edit_.settings.values.empty()) edit_.settings.values.at(saved_value_index_).summary =
                static_cast<PivotSummary>(saved_aggregation_);
        });
        show_as_control_ = dropdown(show_modes_, show_as_, [this] {
            if (!edit_.settings.values.empty()) edit_.settings.values.at(saved_value_index_).show_as = show_as_;
        });
        base_field_control_ = dropdown(base_fields_, base_field_, [this] {
            if (!edit_.settings.values.empty()) edit_.settings.values.at(saved_value_index_).base_field =
                base_field_ > 0 ? std::optional<uint32_t>(base_field_ - 1) : std::nullopt;
        });
        InputOption base_item_option;
        base_item_option.on_change = [this] {
            if (edit_.settings.values.empty()) return;
            try {
                edit_.settings.values.at(saved_value_index_).base_item = ParseBaseItem(base_item_);
                error.clear();
            } catch (const std::runtime_error& failure) {
                error = failure.what();
            }
        };
        base_item_control_ = Input(&base_item_, "", std::move(base_item_option));
        value_source_control_ = dropdown(field_names_, value_source_, [this] {
            if (!edit_.settings.values.empty()) edit_.settings.values.at(saved_value_index_).field = value_source_;
        });
        add_saved_value_ = Button("Add value", [this] {
            PivotValueSetting value{"New value " + std::to_string(++added_saved_values_), PivotSummary::Sum};
            value.field = value_source_;
            edit_.settings.values.push_back(std::move(value));
            saved_value_names_.push_back(edit_.settings.values.back().name);
            saved_value_index_ = static_cast<int>(saved_value_names_.size() - 1);
            ReadValueControls();
        });
        move_saved_up_ = Maybe(Button("Move up", [this] { MoveSavedValue(-1); }),
            [this] { return saved_value_index_ > 0; });
        move_saved_down_ = Maybe(Button("Move down", [this] { MoveSavedValue(1); }),
            [this] { return static_cast<size_t>(saved_value_index_ + 1) < saved_value_names_.size(); });
        remove_saved_value_ = Maybe(Button("Remove value", [this] {
            auto& values = edit_.settings.values;
            values.erase(values.begin() + saved_value_index_);
            saved_value_names_.erase(saved_value_names_.begin() + saved_value_index_);
            saved_value_index_ = std::min(saved_value_index_, std::max(0, static_cast<int>(values.size()) - 1));
            ReadValueControls();
            error.clear();
            (values.empty() ? value_source_control_ : saved_value_)->TakeFocus();
        }), [this] { return !saved_value_names_.empty(); });
        auto saved_values = Container::Vertical({
            Maybe(Container::Vertical({saved_value_, saved_summary_, show_as_control_, base_field_control_,
                base_item_control_, Container::Horizontal({move_saved_up_, move_saved_down_, remove_saved_value_})}),
                [this] { return !saved_value_names_.empty(); }),
            value_source_control_, add_saved_value_});

        layout_control_ = dropdown(layout_names_, edit_.settings.layout);
        row_totals_ = Checkbox("Row grand totals", &edit_.settings.row_totals);
        column_totals_ = Checkbox("Column grand totals", &edit_.settings.column_totals);
        for (size_t axis = 0; axis < axis_controls_.size(); ++axis) {
            axis_controls_[axis] = Input(&axis_order_[axis], "");
        }
        auto layout = Container::Vertical({layout_control_, row_totals_, column_totals_,
            axis_controls_[0], axis_controls_[1], axis_controls_[2]});

        field_control_ = dropdown(field_names_, field_index_, [this] { ReadFieldControls(); });
        sort_control_ = dropdown(sort_names_, field_sort_);
        sort_by_control_ = Maybe(dropdown(sort_by_names_, sort_by_), [this] { return CanSortByValue(); });
        subtotal_control_ = Checkbox("Automatic subtotal", &field_subtotal_);
        item_control_ = dropdown(item_names_, item_index_, [this] { ReadItemVisibility(); });
        CheckboxOption visibility_option;
        visibility_option.on_change = [this] {
            if (!item_names_.empty()) edit_.settings.fields.at(field_index_).visible.at(item_index_) = item_visible_;
        };
        visibility_control_ = Checkbox("Show item", &item_visible_, std::move(visibility_option));
        group_control_ = dropdown(group_names_, group_index_);
        interval_control_ = Input(&interval_, "10");
        auto field = Container::Vertical({field_control_, sort_control_, sort_by_control_, subtotal_control_, item_control_,
            visibility_control_, group_control_, interval_control_});

        calculated_field_control_ = dropdown(calculated_fields_, calculated_index_, [this] { ReadCalculatedFormula(); });
        calculated_name_control_ = Input(&edit_.calculated_name, "Field name");
        const auto new_calculated = Container::Tab({calculated_name_control_, Renderer([] { return emptyElement(); })},
            &calculated_existing_);
        formula_control_ = Input(&edit_.calculated_formula, "=Sales-Cost");
        auto calculated = Container::Vertical({calculated_field_control_, new_calculated, formula_control_});
        edit_section_ = dropdown(edit_sections_, edit_page_, [this] { error.clear(); });
        auto existing = Container::Vertical({edit_section_, Container::Tab({saved_values, layout, field, calculated, conditions_.View()},
            &edit_page_)});
        controls_ = Container::Tab({Container::Vertical(std::move(controls)), existing}, &native_mode_);
    }

    void Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection, std::optional<size_t> edit,
        std::optional<PivotSettings> native_settings) {
        book_ = &workbook;
        replacing = edit;
        editing_ = edit.has_value();
        native_mode_ = native_settings.has_value();
        error.clear();
        preview_error_.clear();
        if (native_mode_) {
            edit_ = {};
            edit_.settings = std::move(*native_settings);
            conditions_.Open(edit_.settings, workbook.date1904);
            sort_by_names_ = {"Labels"};
            for (const auto& value : edit_.settings.values) {
                if (!value.name.empty()) sort_by_names_.push_back(value.name);
            }
            sort_keys_ = sort_by_names_;
            edit_page_ = 0;
            saved_value_names_.clear();
            field_names_.clear();
            calculated_fields_ = {"New calculated field"};
            calculated_indices_.clear();
            for (size_t i = 0; i < edit_.settings.fields.size(); ++i) {
                const auto& field = edit_.settings.fields[i];
                field_names_.push_back(std::to_string(i + 1) + " · " + field.name);
                if (!field.calculated_formula.empty()) {
                    calculated_fields_.push_back(field.name);
                    calculated_indices_.push_back(i);
                }
            }
            base_fields_ = {"None"};
            base_fields_.insert(base_fields_.end(), field_names_.begin(), field_names_.end());
            for (const auto& value : edit_.settings.values) saved_value_names_.push_back(value.name);
            saved_value_index_ = value_source_ = field_index_ = calculated_index_ = 0;
            added_saved_values_ = 0;
            ReadValueControls();
            ReadFieldControls();
            ReadCalculatedFormula();
            for (size_t axis = 0; axis < edit_.settings.axes.size(); ++axis) {
                axis_order_[axis].clear();
                for (const auto field : edit_.settings.axes[axis]) {
                    if (!axis_order_[axis].empty()) axis_order_[axis] += ", ";
                    axis_order_[axis] += field == kPivotValuesField ? "Values" : std::to_string(field + 1);
                }
            }
            (saved_value_names_.empty() ? value_source_control_ : saved_value_)->TakeFocus();
            return;
        }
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
        show_more_values_ = false;
        extra_values_.clear();
        extra_field_ = extra_aggregation_ = 0;
        field_key_ = {};
        preview_key_.reset();
        error.clear();
        UpdatePreview();
        source_->TakeFocus();
    }

    void Apply(const PivotTableModal::Apply& apply, const PivotTableModal::ApplySettings& apply_settings) {
        if (native_mode_) {
            try {
                auto edit = edit_;
                edit.page = static_cast<PivotEdit::Page>(edit_page_);
                switch (edit.page) {
                case PivotEdit::Page::Values:
                    if (!edit.settings.values.empty()) {
                        auto& value = edit.settings.values.at(saved_value_index_);
                        value.base_item = ParseBaseItem(base_item_);
                    }
                    break;
                case PivotEdit::Page::Layout:
                    for (size_t axis = 0; axis < axis_order_.size(); ++axis) {
                        edit.settings.axes[axis] = ParseAxis(axis_order_[axis]);
                    }
                    break;
                case PivotEdit::Page::Fields:
                    edit.field = field_index_;
                    if (!edit.settings.fields.empty()) {
                        auto& field = edit.settings.fields.at(edit.field);
                        field.sort_order = field_sort_;
                        if (field_sort_ == 0) field.sort_by_value.clear();
                        else if (CanSortByValue()) {
                            field.sort_by_value = sort_by_ ? sort_by_names_.at(sort_by_) : "";
                        }
                        field.subtotal = field_subtotal_;
                        if (!field.visible.empty()) field.visible.at(item_index_) = item_visible_;
                        if (group_index_ == 1) {
                            field.numeric_interval = ParseSpreadsheetNumber(interval_);
                            if (!field.numeric_interval || *field.numeric_interval <= 0) {
                                throw std::runtime_error("Enter a positive numeric grouping interval.");
                            }
                        } else if (group_index_ >= 2) {
                            constexpr uint32_t periods[] = {0, 0, 8, 16, 32, 64};
                            field.date_periods = periods[group_index_];
                        }
                    }
                    break;
                case PivotEdit::Page::Calculated:
                    if (calculated_existing_) {
                        edit.field = calculated_indices_.at(calculated_index_ - 1);
                        edit.calculated_name.clear();
                    } else if (edit.calculated_name.empty()) {
                        throw std::runtime_error("Enter a name for the calculated field.");
                    }
                    if (edit.calculated_formula.empty()) throw std::runtime_error("Enter a calculated field formula.");
                    break;
                case PivotEdit::Page::Conditions:
                    conditions_.Apply(edit);
                    break;
                }
                apply_settings(*replacing, edit);
            } catch (const std::exception& failure) {
                error = failure.what();
            }
            return;
        }
        UpdatePreview();
        if (!result_) return;
        PivotLocation pivot;
        pivot.source_sheet = book_->At(source_index_).Id();
        pivot.source = *ParsePivotRange(range);
        const auto fields = Fields();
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
            apply(std::move(pivot), fields, SelectedFilter(), destination_ ? std::string{} : name, extra_values_);
        } catch (const std::exception& failure) {
            error = failure.what();
        }
    }

    void Close() {
        book_ = nullptr;
        native_mode_ = 0;
        result_.reset();
        saved_value_names_.clear();
        edit_ = {};
    }

    Component GetMainComponent() override { return controls_; }
    std::string GetTitle() override { return editing_ ? "Edit Pivot Table" : "Pivot Table"; }
    ModalSizePreference GetModalSizePreference() const override {
        const auto terminal = Terminal::Size();
        const int width = std::clamp(terminal.dimx - 2, 20, 76);
        const int height = std::clamp(terminal.dimy - 2, 8, native_mode_ ? 21 : 26);
        return {width, height};
    }

    ModalFrameStyle GetModalFrameStyle() const override { return ModalFrameStyle::TitleInBorder; }
    bool FooterTextAboveButtons() const override { return true; }

    std::string GetFooterText() const override {
        if (!error.empty()) return error;
        if (!preview_error_.empty()) return preview_error_;
        if (!native_mode_) {
            if (!row_ && !column_) return "First row contains field names. Choose Rows or Columns.";
            if (!extra_values_.empty()) return "The preview shows the first value. The report includes all values.";
            return "First row contains field names.";
        }
        switch (static_cast<PivotEdit::Page>(edit_page_)) {
        case PivotEdit::Page::Values:
            return show_as_ ? "Base item accepts a zero-based index, previous or next."
                : "Choose a summary for the selected value or add another value.";
        case PivotEdit::Page::Layout:
            return "Use comma-separated field numbers. Use Values to place measures.";
        case PivotEdit::Page::Fields:
            return group_index_ == 1 ? "Enter the width of each numeric group."
                : "Choose a field to sort, group or filter its items.";
        case PivotEdit::Page::Calculated:
            return "Use source field names in the formula.";
        case PivotEdit::Page::Conditions:
            return {};
        }
        return {};
    }

    Element Render() override {
        if (!native_mode_) UpdatePreview();
        const auto field = [](std::string label, const Component& control) {
            return hbox({text(std::move(label)) | size(WIDTH, EQUAL, 12), control->Render() | xflex});
        };
        const int width = GetModalSizePreference().width - 5;
        const bool wide = width >= 65;
        Elements elements;
        const auto gap = [&] { elements.push_back(text("")); };
        const auto pair = [&](Element first, Element second) {
            if (wide) {
                elements.push_back(hbox({first | size(WIDTH, EQUAL, (width - 3) / 2), text("   "), second | xflex}));
            } else {
                elements.push_back(std::move(first));
                elements.push_back(std::move(second));
            }
        };
        if (native_mode_) {
            elements.push_back(field("Edit", edit_section_));
            gap();
            switch (static_cast<PivotEdit::Page>(edit_page_)) {
            case PivotEdit::Page::Values:
                if (!saved_value_names_.empty()) {
                    pair(field("Value field", saved_value_), field("Summarize", saved_summary_));
                    gap();
                    elements.push_back(field("Show as", show_as_control_));
                    pair(field("Base field", base_field_control_), field("Base item", base_item_control_));
                    elements.push_back(hbox({move_saved_up_->Render(), text("  "), move_saved_down_->Render(),
                        text("  "), remove_saved_value_->Render()}));
                    gap();
                }
                pair(field("Source field", value_source_control_), add_saved_value_->Render());
                break;
            case PivotEdit::Page::Layout:
                elements.push_back(field("Layout", layout_control_));
                pair(row_totals_->Render(), column_totals_->Render());
                gap();
                elements.push_back(field("Rows", axis_controls_[0]));
                elements.push_back(field("Columns", axis_controls_[1]));
                elements.push_back(field("Filters", axis_controls_[2]));
                if (!field_names_.empty()) {
                    gap();
                    std::string options;
                    for (const auto& label : field_names_) options += (options.empty() ? "" : "   ") + label;
                    elements.push_back(paragraph(options) | dim);
                }
                break;
            case PivotEdit::Page::Fields:
                pair(field("Field", field_control_), field("Sort", sort_control_));
                if (CanSortByValue()) elements.push_back(field("Sort by", sort_by_control_));
                elements.push_back(subtotal_control_->Render());
                if (!item_names_.empty()) {
                    gap();
                    pair(field("Filter item", item_control_), visibility_control_->Render());
                }
                gap();
                if (group_index_ == 1) {
                    pair(field("Group by", group_control_), field("Interval", interval_control_));
                } else {
                    elements.push_back(field("Group by", group_control_));
                }
                break;
            case PivotEdit::Page::Calculated:
                elements.push_back(field("Field", calculated_field_control_));
                if (!calculated_existing_) elements.push_back(field("Name", calculated_name_control_));
                gap();
                elements.push_back(field("Formula", formula_control_));
                break;
            case PivotEdit::Page::Conditions:
                elements.push_back(conditions_.Render());
                break;
            }
        } else {
            pair(field("Source", source_), field("Range", range_));
            gap();
            pair(field("Rows", rows_), field("Columns", columns_));
            pair(field("Values", values_), field("Summarize", summaries_));
            if (HasAdditionalValues()) {
                elements.push_back(more_values_->Render());
                if (show_more_values_) {
                    pair(field("Extra field", extra_value_), field("Extra calc", extra_summary_));
                    elements.push_back(hbox({add_value_->Render(), text("  "), remove_value_->Render()}));
                    for (const auto& value : extra_values_) {
                        elements.push_back(text(std::string(PivotSummaryLabel(value.summary)) + " of " +
                            value_fields_.at(value.field)));
                    }
                }
            }
            gap();
            if (show_filter_) pair(field("Filter", filters_), field("Show", filter_values_));
            else elements.push_back(field("Filter", filters_));
            if (!editing_) {
                gap();
                pair(field("Place in", destinations_), detail_ ? field("Cell", address_) : field("Sheet name", name_));
            }
            if (result_) {
                gap();
                elements.push_back(text("Preview") | bold);
                for (const auto& row : *result_) {
                    Elements cells;
                    const int first_width = std::clamp(width / 3, 10, 18);
                    const int other_width = std::clamp((width - first_width) / 4, 6, 13);
                    for (size_t col = 0; col < row.size() && col < 5; ++col) {
                        const int cell_width = col ? other_width : first_width;
                        auto label = text(row[col].text);
                        cells.push_back(hbox({std::move(label) | size(WIDTH, LESS_THAN, cell_width),
                            filler()}) | size(WIDTH, EQUAL, cell_width));
                    }
                    elements.push_back(hbox(std::move(cells)));
                }
            }
        }
        return hbox({text(" "), vbox(std::move(elements)) | xflex, text(" ")});
    }

private:
    static std::optional<uint32_t> ParseBaseItem(const std::string& input) {
        if (input.empty()) return std::nullopt;
        if (input == "previous") return 1048828;
        if (input == "next") return 1048829;
        uint32_t item = 0;
        const auto end = input.data() + input.size();
        const auto parsed = std::from_chars(input.data(), end, item);
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            throw std::runtime_error("Enter the base item's zero-based index, previous or next.");
        }
        return item;
    }

    static std::vector<uint32_t> ParseAxis(const std::string& input) {
        std::vector<uint32_t> output;
        std::istringstream stream(input);
        for (std::string token; std::getline(stream, token, ',');) {
            const auto first = token.find_first_not_of(" \t");
            if (first == token.npos) continue;
            token = token.substr(first, token.find_last_not_of(" \t") - first + 1);
            if (token == "Values") {
                output.push_back(kPivotValuesField);
            } else {
                uint32_t value = 0;
                const auto end = token.data() + token.size();
                const auto parsed = std::from_chars(token.data(), end, value);
                if (parsed.ec != std::errc{} || parsed.ptr != end || !value) {
                    throw std::runtime_error("Enter field numbers separated by commas, or Values.");
                }
                output.push_back(value - 1);
            }
        }
        return output;
    }

    void MoveSavedValue(int offset) {
        const auto next = saved_value_index_ + offset;
        std::swap(edit_.settings.values.at(saved_value_index_), edit_.settings.values.at(next));
        std::swap(saved_value_names_.at(saved_value_index_), saved_value_names_.at(next));
        saved_value_index_ = next;
        ReadValueControls();
        error.clear();
        saved_value_->TakeFocus();
    }

    void ReadValueControls() {
        if (edit_.settings.values.empty()) return;
        const auto& value = edit_.settings.values.at(saved_value_index_);
        saved_aggregation_ = static_cast<int>(value.summary);
        show_as_ = value.show_as;
        base_field_ = value.base_field ? *value.base_field + 1 : 0;
        base_item_.clear();
        if (value.base_item) {
            base_item_ = *value.base_item == 1048828 ? "previous" : *value.base_item == 1048829 ? "next"
                : std::to_string(*value.base_item);
        }
        value_source_ = value.field > static_cast<size_t>(std::numeric_limits<int>::max())
            ? 0 : static_cast<int>(value.field);
    }

    bool CanSortByValue() const {
        if (field_sort_ == 0 || sort_by_names_.size() <= 1) return false;
        const auto& axes = edit_.settings.axes;
        return std::find(axes[0].begin(), axes[0].end(), field_index_) != axes[0].end() ||
            std::find(axes[1].begin(), axes[1].end(), field_index_) != axes[1].end();
    }

    void ReadFieldControls() {
        if (edit_.settings.fields.empty()) return;
        const auto& field = edit_.settings.fields.at(field_index_);
        field_sort_ = field.sort_order;
        sort_by_names_ = sort_keys_;
        sort_by_ = 0;
        if (!field.sort_by_value.empty()) {
            const auto found = std::find(sort_by_names_.begin() + 1, sort_by_names_.end(), field.sort_by_value);
            sort_by_ = static_cast<int>(found - sort_by_names_.begin());
            if (found == sort_by_names_.end()) sort_by_names_.push_back(field.sort_by_value);
        }
        field_subtotal_ = field.subtotal;
        item_names_ = field.items;
        item_index_ = 0;
        ReadItemVisibility();
        group_index_ = 0;
        if (field.numeric_interval) group_index_ = 1;
        else if (field.date_periods == 8) group_index_ = 2;
        else if (field.date_periods == 16) group_index_ = 3;
        else if (field.date_periods == 32) group_index_ = 4;
        else if (field.date_periods == 64) group_index_ = 5;
        interval_ = field.numeric_interval ? FormatSpreadsheetNumber(*field.numeric_interval) : "";
    }

    void ReadItemVisibility() {
        item_visible_ = !item_names_.empty() && edit_.settings.fields.at(field_index_).visible.at(item_index_);
    }

    void ReadCalculatedFormula() {
        calculated_existing_ = calculated_index_ > 0;
        edit_.calculated_formula = calculated_existing_
            ? edit_.settings.fields.at(calculated_indices_.at(calculated_index_ - 1)).calculated_formula : "";
    }

    static bool HasAdditionalValues() {
        return PivotSummaryCount() > static_cast<size_t>(PivotSummary::Product);
    }

    static std::optional<size_t> FromChoice(int field) {
        return field > 0 ? std::optional<size_t>(field - 1) : std::nullopt;
    }

    const Cell* SelectedFilter() const {
        const auto index = FromChoice(filter_item_);
        return index && *index < filter_cells_.size() ? &filter_cells_[*index] : nullptr;
    }

    PivotFields Fields() const {
        return {FromChoice(row_), FromChoice(column_), static_cast<size_t>(value_), FromChoice(filter_),
            FromChoice(filter_item_), static_cast<PivotSummary>(summary_)};
    }

    void UpdatePreview() {
        if (!book_) return;
        detail_ = destination_ ? 1 : 0;
        show_extra_controls_ = show_more_values_ ? 1 : 0;
        if (!show_more_values_) extra_values_.clear();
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
            extra_field_ = std::clamp(extra_field_, 0, static_cast<int>(value_fields_.size() - 1));
            extra_values_.clear();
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
        preview_error_.clear();
        if (!parsed) {
            preview_error_ = "Enter a source range such as A1:D20.";
            return;
        }
        if (!row_ && !column_) {
            return;
        }
        try {
            result_ = PreviewPivot(source, *parsed, Fields(), SelectedFilter());
        } catch (const std::exception& failure) {
            preview_error_ = failure.what();
        }
    }

    const SpreadsheetSession* book_ = nullptr;
    std::optional<size_t> replacing;
    std::optional<std::vector<std::vector<Cell>>> result_;
    std::string range, address, name, error, preview_error_;
    std::vector<std::string> sheets_, axis_fields_, value_fields_, filter_items_;
    std::vector<Cell> filter_cells_;
    std::vector<std::string> summaries;
    std::vector<std::string> destinations;
    int source_index_ = 0, row_ = 0, column_ = 0, value_ = 0, summary_ = 0, filter_ = 0, filter_item_ = 0;
    int summary_field_ = -1;
    bool show_more_values_ = false;
    int show_extra_controls_ = 0;
    int extra_field_ = 0, extra_aggregation_ = 0;
    std::vector<PivotValueField> extra_values_;
    int destination_ = 0, detail_ = 0, editing_ = 0, show_filter_ = 0;
    std::pair<int, std::string> field_key_;
    std::optional<std::tuple<int, std::string, int>> filter_key_;
    std::optional<std::tuple<int, std::string, int, int, int, int, int, int>> preview_key_;
    Component controls_, source_, range_, rows_, columns_, values_, summaries_, filters_, filter_values_;
    Component destinations_, destination_detail_, address_, name_, filter_detail_, new_destination_, placement_;
    int native_mode_ = 0, edit_page_ = 0, saved_value_index_ = 0, saved_aggregation_ = 0;
    size_t added_saved_values_ = 0;
    int show_as_ = 0, base_field_ = 0, value_source_ = 0, field_index_ = 0, field_sort_ = 0;
    int sort_by_ = 0;
    int item_index_ = 0, group_index_ = 0, calculated_index_ = 0, calculated_existing_ = 0;
    bool field_subtotal_ = false, item_visible_ = false;
    std::string base_item_, interval_;
    std::array<std::string, 3> axis_order_;
    std::vector<size_t> calculated_indices_;
    std::vector<std::string> saved_value_names_, field_names_, base_fields_, item_names_, calculated_fields_;
    std::vector<std::string> sort_keys_, sort_by_names_;
    std::vector<std::string> edit_sections_{"Values", "Layout and totals", "Fields and filters", "Calculated fields",
        "Conditions"};
    std::vector<std::string> layout_names_{"Compact", "Tabular", "Outline"};
    std::vector<std::string> sort_names_{"Manual", "Ascending", "Descending"};
    std::vector<std::string> group_names_{"Keep grouping", "Numeric interval", "Days", "Months", "Quarters", "Years"};
    std::vector<std::string> show_modes_{"Normal", "% of row", "% of column", "% of total", "Running total in row",
        "Running total in column", "Index", "Difference from", "% difference from", "% of parent row",
        "% of parent column", "% of parent", "% of", "% of running total", "Rank ascending", "Rank descending"};
    PivotEdit edit_;
    PivotConditionEditor conditions_;
    Component edit_section_, saved_value_, saved_summary_, show_as_control_, base_field_control_, base_item_control_,
        value_source_control_, add_saved_value_, layout_control_, row_totals_, column_totals_, field_control_,
        sort_control_, sort_by_control_, subtotal_control_, item_control_, visibility_control_, group_control_, interval_control_,
        calculated_field_control_, calculated_name_control_, formula_control_;
    Component move_saved_up_, move_saved_down_, remove_saved_value_;
    std::array<Component, 3> axis_controls_;
    Component more_values_, extra_controls_, extra_value_, extra_summary_, add_value_, remove_value_;
};

PivotTableModal::PivotTableModal(const Theme& theme, Apply apply, ApplySettings apply_settings,
    std::function<void()> close)
    : content_(std::make_shared<PivotTableContent>()),
      window_(Make<ModalWindow>(content_, &theme, close)) {
    window_->SetMaximizeEnabled(false);
    window_->SetBodyFrameScrolling(true);
    window_->SetCycleBodyWithFooter(true);
    window_->SetFooterButtons({
        {"Cancel", std::move(close), ButtonRole::Default, {}},
        {"Apply", [this, apply = std::move(apply), apply_settings = std::move(apply_settings)] {
            content_->Apply(apply, apply_settings);
        }, ButtonRole::Primary, {}},
    });
}

Component PivotTableModal::View() const { return window_; }

void PivotTableModal::Open(const SpreadsheetSession& workbook, uint64_t sheet, CellRange selection,
    std::optional<size_t> editing, std::optional<PivotSettings> native_settings) {
    content_->Open(workbook, sheet, selection, editing, std::move(native_settings));
    open_ = true;
    window_->TakeFocus();
}

void PivotTableModal::Close() {
    open_ = false;
    content_->Close();
}

} // namespace textlt
