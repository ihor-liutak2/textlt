#include "modals/pivot_condition_editor.hpp"

#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <utility>

#include "editor/clipboard_controller.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {
namespace {

using namespace ftxui;

enum class Family { Value, Label, Date };
enum class InputKind { None, Number, Range, Count, Percent, Positive, Text, TextRange, Date, DateRange };

struct Condition {
    const char* label;
    Family family;
    InputKind input;
};

using F = Family;
using I = InputKind;
// Entries follow fm_pivot_filter_kind_t in the pinned Formulon C API.
constexpr Condition kConditions[] = {
    {"Top count", F::Value, I::Count},
    {"Greater than", F::Value, I::Number},
    {"Between", F::Value, I::Range},
    {"Contains", F::Label, I::Text},
    {"Begins with", F::Label, I::Text},
    {"Between", F::Date, I::DateRange},
    {"Equals", F::Value, I::Number},
    {"Does not equal", F::Value, I::Number},
    {"Greater than or equal", F::Value, I::Number},
    {"Less than", F::Value, I::Number},
    {"Less than or equal", F::Value, I::Number},
    {"Not between", F::Value, I::Range},
    {"Equals", F::Label, I::Text},
    {"Does not equal", F::Label, I::Text},
    {"Does not begin with", F::Label, I::Text},
    {"Ends with", F::Label, I::Text},
    {"Does not end with", F::Label, I::Text},
    {"Does not contain", F::Label, I::Text},
    {"Greater than", F::Label, I::Text},
    {"Greater than or equal", F::Label, I::Text},
    {"Less than", F::Label, I::Text},
    {"Less than or equal", F::Label, I::Text},
    {"Between", F::Label, I::TextRange},
    {"Not between", F::Label, I::TextRange},
    {"Bottom count", F::Value, I::Count},
    {"Top percent", F::Value, I::Percent},
    {"Bottom percent", F::Value, I::Percent},
    {"Top sum", F::Value, I::Positive},
    {"Bottom sum", F::Value, I::Positive},
    {"Equals", F::Date, I::Date},
    {"Does not equal", F::Date, I::Date},
    {"Before", F::Date, I::Date},
    {"On or before", F::Date, I::Date},
    {"After", F::Date, I::Date},
    {"On or after", F::Date, I::Date},
    {"Not between", F::Date, I::DateRange},
    {"Tomorrow", F::Date, I::None},
    {"Today", F::Date, I::None},
    {"Yesterday", F::Date, I::None},
    {"Next week", F::Date, I::None},
    {"This week", F::Date, I::None},
    {"Last week", F::Date, I::None},
    {"Next month", F::Date, I::None},
    {"This month", F::Date, I::None},
    {"Last month", F::Date, I::None},
    {"Next quarter", F::Date, I::None},
    {"This quarter", F::Date, I::None},
    {"Last quarter", F::Date, I::None},
    {"Next year", F::Date, I::None},
    {"This year", F::Date, I::None},
    {"Last year", F::Date, I::None},
    {"Year to date", F::Date, I::None},
    {"First quarter", F::Date, I::None},
    {"Second quarter", F::Date, I::None},
    {"Third quarter", F::Date, I::None},
    {"Fourth quarter", F::Date, I::None},
    {"January", F::Date, I::None},
    {"February", F::Date, I::None},
    {"March", F::Date, I::None},
    {"April", F::Date, I::None},
    {"May", F::Date, I::None},
    {"June", F::Date, I::None},
    {"July", F::Date, I::None},
    {"August", F::Date, I::None},
    {"September", F::Date, I::None},
    {"October", F::Date, I::None},
    {"November", F::Date, I::None},
    {"December", F::Date, I::None},
};

bool IsRange(InputKind input) {
    return input == I::Range || input == I::TextRange || input == I::DateRange;
}

bool IsDate(InputKind input) {
    return input == I::Date || input == I::DateRange;
}

bool IsDateSerial(double value, bool date1904) {
    // The last day of year 9999, including time fractions on that day.
    const double exclusive_end = date1904 ? 2'957'004 : 2'958'466;
    return value >= 0 && value < exclusive_end;
}

PivotFilterOperand ReadOperand(const std::string& input, InputKind kind, bool date1904) {
    if (kind == I::None) return std::monostate{};
    if (kind == I::Text || kind == I::TextRange) return input;
    const auto normalized = ParseCellNumber(input,
        IsDate(kind) ? PresetFormat(NumberFormatCategory::Date) : NumberFormat{}, date1904);
    const auto number = normalized ? ParseSpreadsheetNumber(*normalized) : std::nullopt;
    if (!number || (IsDate(kind) && !IsDateSerial(*number, date1904))) {
        throw std::runtime_error(IsDate(kind) ? "Enter a date (YYYY-MM-DD) or an Excel date serial."
                                             : "Enter a number for the condition.");
    }
    if (kind == I::Count) {
        if (*number < 1 || *number > std::numeric_limits<int32_t>::max() || std::floor(*number) != *number) {
            throw std::runtime_error("Enter a positive whole number of items.");
        }
        return static_cast<int32_t>(*number);
    }
    if (kind == I::Percent && (*number < 0 || *number > 100)) {
        throw std::runtime_error("Enter a percentage between 0 and 100.");
    }
    if (kind == I::Positive && *number <= 0) throw std::runtime_error("Enter a positive total.");
    return *number;
}

std::string DisplayOperand(const PivotFilterOperand& operand, InputKind kind, bool date1904) {
    if (const auto* text = std::get_if<std::string>(&operand)) return text->empty() ? "(blank)" : *text;
    const auto* integer = std::get_if<int32_t>(&operand);
    const auto* number = std::get_if<double>(&operand);
    if (!integer && !number) return {};
    const auto raw = integer ? std::to_string(*integer) : FormatSpreadsheetNumber(*number);
    if (!IsDate(kind) || !IsDateSerial(integer ? *integer : *number, date1904)) return raw;
    return DisplayCellValue(Cell{raw, Cell::Kind::Number, {0, "yyyy-mm-dd"}}, date1904).value_or(raw);
}

Component DropdownField(std::vector<std::string>& labels, int& selected, std::function<void()> changed = {}) {
    DropdownOption options;
    options.radiobox.entries = &labels;
    options.radiobox.selected = &selected;
    if (changed) options.radiobox.on_change = std::move(changed);
    options.transform = [](bool open, Element title, Element list) {
        return open ? vbox({title, list | vscroll_indicator | frame | size(HEIGHT, LESS_THAN, 6)}) : title;
    };
    return Dropdown(std::move(options));
}

Element FieldRow(const char* label, const Component& field) {
    return hbox({text(label) | size(WIDTH, EQUAL, 12), field->Render() | xflex});
}

} // namespace

PivotConditionEditor::PivotConditionEditor() {
    entry_control_ = DropdownField(entries_, selected_, [this] { remove_ = false; });
    field_control_ = DropdownField(fields_, field_);
    measure_control_ = DropdownField(measures_, measure_);
    family_control_ = DropdownField(families_, family_, [this] { SelectFamily(); });
    condition_control_ = DropdownField(conditions_, condition_);
    InputOption option;
    option.multiline = false;
    lower_control_ = ClipboardController::MakeInput(&lower_, "", option);
    upper_control_ = ClipboardController::MakeInput(&upper_, "", option);
    remove_control_ = Checkbox("Remove this filter", &remove_);
    controls_ = Container::Vertical({
        entry_control_,
        Maybe(Container::Vertical({
            field_control_, family_control_, condition_control_,
            Maybe(measure_control_, [this] { return family_indices_.at(family_) == static_cast<int>(F::Value); }),
            Maybe(lower_control_, [this] { return kConditions[condition_indices_.at(condition_)].input != I::None; }),
            Maybe(upper_control_, [this] { return IsRange(kConditions[condition_indices_.at(condition_)].input); }),
        }), [this] { return CanAdd(); }),
        Maybe(remove_control_, [this] { return !IsNew(); }),
    });
}

void PivotConditionEditor::Open(const PivotSettings& settings, bool date1904) {
    date1904_ = date1904;
    selected_ = field_ = measure_ = family_ = 0;
    lower_.clear();
    upper_.clear();
    remove_ = false;
    fields_.clear();
    field_indices_.clear();
    measures_.clear();
    for (const auto& axis : settings.axes) {
        for (const auto field : axis) {
            if (field >= settings.fields.size()) continue;
            field_indices_.push_back(field);
            fields_.push_back(settings.fields[field].name);
        }
    }
    for (const auto& value : settings.values) {
        measures_.push_back(value.name.empty() ? "Value " + std::to_string(measures_.size() + 1) : value.name);
    }
    families_ = {"Label", "Date"};
    family_indices_ = {static_cast<int>(F::Label), static_cast<int>(F::Date)};
    if (!measures_.empty()) {
        families_.insert(families_.begin(), "Value");
        family_indices_.insert(family_indices_.begin(), static_cast<int>(F::Value));
    }
    SelectFamily();
    saved_ = settings.filters;
    entries_ = {"New filter"};
    descriptions_.clear();
    for (const auto& filter : saved_) {
        const auto& name = settings.fields.at(filter.field).name;
        const auto& definition = kConditions[filter.kind];
        entries_.push_back(name + " · " + definition.label);
        std::string description = name;
        if (definition.family == F::Value && filter.measure < measures_.size()) {
            description += " · " + measures_[filter.measure];
        }
        description += " · ";
        description += definition.label;
        if (definition.input != I::None) description += " " + DisplayOperand(filter.lower, definition.input, date1904_);
        if (IsRange(definition.input)) description += " and " + DisplayOperand(filter.upper, definition.input, date1904_);
        descriptions_.push_back(std::move(description));
    }
}

void PivotConditionEditor::SelectFamily() {
    conditions_.clear();
    condition_indices_.clear();
    condition_ = 0;
    lower_.clear();
    upper_.clear();
    for (size_t index = 0; index < std::size(kConditions); ++index) {
        if (static_cast<int>(kConditions[index].family) != family_indices_.at(family_)) continue;
        conditions_.push_back(kConditions[index].label);
        condition_indices_.push_back(static_cast<int>(index));
    }
}

bool PivotConditionEditor::CanAdd() const { return IsNew() && !fields_.empty(); }

void PivotConditionEditor::Apply(PivotEdit& edit) const {
    if (!IsNew()) {
        if (!remove_) throw std::runtime_error("Select Remove this filter or choose New filter.");
        edit.remove_filter = saved_.at(selected_ - 1).original_index;
        return;
    }
    if (!CanAdd()) throw std::runtime_error("Add a row, column or report filter field first.");
    PivotFilterSetting filter;
    filter.field = field_indices_.at(field_);
    filter.kind = condition_indices_.at(condition_);
    const auto& definition = kConditions[filter.kind];
    if (definition.family == F::Value) filter.measure = static_cast<uint32_t>(measure_);
    filter.lower = ReadOperand(lower_, definition.input, date1904_);
    if (IsRange(definition.input)) {
        filter.upper = ReadOperand(upper_, definition.input, date1904_);
        if (const auto* lower = std::get_if<double>(&filter.lower); lower && *lower > std::get<double>(filter.upper)) {
            throw std::runtime_error("The lower bound must be at or below the upper bound.");
        }
    }
    edit.add_filter = std::move(filter);
}

Element PivotConditionEditor::Render() {
    Elements rows{FieldRow("Filter rule", entry_control_)};
    if (!IsNew()) {
        rows.push_back(paragraph(descriptions_.at(selected_ - 1)));
        rows.push_back(remove_control_->Render());
    } else if (CanAdd()) {
        const auto& definition = kConditions[condition_indices_.at(condition_)];
        rows.push_back(FieldRow("Field", field_control_));
        rows.push_back(FieldRow("Filter type", family_control_));
        rows.push_back(FieldRow("Condition", condition_control_));
        if (definition.family == F::Value) rows.push_back(FieldRow("Measure", measure_control_));
        if (definition.input != I::None) {
            rows.push_back(FieldRow(IsRange(definition.input) ? "Lower bound" : "Operand", lower_control_));
        }
        if (IsRange(definition.input)) rows.push_back(FieldRow("Upper bound", upper_control_));
        if (IsDate(definition.input)) rows.push_back(text("Use YYYY-MM-DD or Excel date serials.") | dim);
    } else {
        rows.push_back(paragraph("Add a row, column or report filter field first."));
    }
    return vbox(std::move(rows));
}

} // namespace textlt
