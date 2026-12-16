#include "sheet/formulon_workbook.hpp"
#include "sheet/pivot_calculation.hpp"
#include "sheet/spreadsheet_session.hpp"

#include <c_api/formulon_c.h>
#include <c_api/parts/common.h>
#include <c_api/parts/pivot_internal.h>
#include <pivot/calculated.h>
#include <pivot/field_lookup.h>
#include <pivot/field_remap.h>
#include <pivot/filter_engine.h>
#include <pivot/pivot_locale.h>

#include <algorithm>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <string>
#include <utility>

namespace textlt {
namespace {

uint32_t NativeCellIndex(size_t index) {
    if (index > std::numeric_limits<uint32_t>::max()) {
        throw std::out_of_range("Worksheet cell index exceeds the native API limit.");
    }
    return static_cast<uint32_t>(index);
}

} // namespace

void RequireFormulon(int32_t status, const char* operation) {
    if (status != FM_STATUS_OK) {
        const auto* detail = fm_get_last_error_message();
        const auto* context = fm_get_last_error_context();
        const auto message = detail ? detail : "Formulon error";
        if (context && std::string_view(context).find("edit=applied") != std::string_view::npos) {
            throw FormulonAppliedEditError(std::string(operation) + ": edit applied, calculation failed: " + message);
        }
        throw std::runtime_error(std::string(operation) + ": " + message);
    }
}

fm_workbook* FormulonEditBatch::Begin() {
    if (!mode_) {
        int32_t mode = 0;
        RequireFormulon(fm_workbook_get_calc_mode(book_, &mode), "Read calculation mode");
        if (mode != FM_CALC_MODE_MANUAL) {
            RequireFormulon(fm_workbook_set_calc_mode(book_, FM_CALC_MODE_MANUAL), "Defer calculation");
        }
        mode_ = mode;
    }
    return book_;
}

void FormulonEditBatch::Finish() {
    const auto mode = std::exchange(mode_, std::nullopt);
    if (mode && *mode != FM_CALC_MODE_MANUAL) {
        // The mode change is already applied if the calculation fails. Never retry it.
        RequireFormulon(fm_workbook_set_calc_mode(book_, *mode), "Calculate edited workbook");
    }
}

FormulonEditBatch::~FormulonEditBatch() {
    // Preserve the original exception during unwinding.
    if (mode_ && *mode_ != FM_CALC_MODE_MANUAL) fm_workbook_set_calc_mode(book_, *mode_);
}

namespace {

constexpr fm_pivot_aggregation_t kAggregations[] = {FM_PIVOT_AGGREGATION_SUM, FM_PIVOT_AGGREGATION_COUNT,
    FM_PIVOT_AGGREGATION_AVERAGE, FM_PIVOT_AGGREGATION_MIN, FM_PIVOT_AGGREGATION_MAX,
    FM_PIVOT_AGGREGATION_PRODUCT, FM_PIVOT_AGGREGATION_COUNT_NUMBERS, FM_PIVOT_AGGREGATION_STDDEV,
    FM_PIVOT_AGGREGATION_STDDEVP, FM_PIVOT_AGGREGATION_VAR, FM_PIVOT_AGGREGATION_VARP};
static_assert(sizeof(kAggregations) / sizeof(*kAggregations) == static_cast<size_t>(PivotSummary::End));

PivotFilterOperand ReadFilterOperand(int kind, int32_t integer, double number, const char* text) {
    switch (kind) {
    case FM_PIVOT_FILTER_OPERAND_KIND_INT: return integer;
    case FM_PIVOT_FILTER_OPERAND_KIND_DOUBLE: return number;
    case FM_PIVOT_FILTER_OPERAND_KIND_TEXT: return std::string(text ? text : "");
    default: return std::monostate{};
    }
}

void WriteFilterOperand(const PivotFilterOperand& operand, int32_t& kind, int32_t& integer,
    double& number, const char*& text) {
    if (const auto* value = std::get_if<int32_t>(&operand)) {
        kind = FM_PIVOT_FILTER_OPERAND_KIND_INT;
        integer = *value;
    } else if (const auto* value = std::get_if<double>(&operand)) {
        kind = FM_PIVOT_FILTER_OPERAND_KIND_DOUBLE;
        number = *value;
    } else if (const auto* value = std::get_if<std::string>(&operand)) {
        kind = FM_PIVOT_FILTER_OPERAND_KIND_TEXT;
        text = value->c_str();
    } else {
        kind = FM_PIVOT_FILTER_OPERAND_KIND_ABSENT;
    }
}

} // namespace

int32_t FormulonAggregation(PivotSummary summary) {
    return kAggregations[static_cast<size_t>(summary)];
}

void FormulonWorkbook::Destroy::operator()(fm_workbook* workbook) const {
    fm_workbook_destroy(workbook);
}

FormulonWorkbook::FormulonWorkbook() {
    fm_workbook_t* workbook = nullptr;
    RequireFormulon(fm_workbook_create_default(&workbook), "Create Formulon workbook");
    workbook_.reset(workbook);
}

FormulonWorkbook::FormulonWorkbook(const std::vector<uint8_t>& bytes) {
    fm_workbook_t* workbook = nullptr;
    RequireFormulon(fm_workbook_load(bytes.data(), bytes.size(), nullptr, &workbook),
        "Load Formulon workbook");
    workbook_.reset(workbook);
}

std::vector<uint8_t> FormulonWorkbook::SaveXlsx() {
    uint8_t* bytes = nullptr;
    size_t size = 0;
    fm_save_diagnostics_info_t diagnostics{};
    diagnostics.struct_size = sizeof(diagnostics);
    RequireFormulon(fm_workbook_save_with_diagnostics(
        workbook_.get(), FM_WORKBOOK_FORMAT_XLSX, &bytes, &size, &diagnostics),
        "Save Formulon workbook");
    const std::unique_ptr<uint8_t, decltype(&fm_buffer_destroy)> buffer(bytes, fm_buffer_destroy);
    if (diagnostics.dropped_part_count || diagnostics.dropped_relationship_count ||
        diagnostics.deferred_feature_count || diagnostics.downgraded_formula_count) {
        throw std::runtime_error("Formulon reports workbook features that cannot be preserved in XLSX.");
    }
    return {buffer.get(), buffer.get() + size};
}

void FormulonWorkbook::SetCell(size_t sheet, CellAddress address, const Cell& cell) {
    if (!cell.formula.empty()) {
        RequireFormulon(fm_sheet_set_formula(Get(), sheet, NativeCellIndex(address.row),
            NativeCellIndex(address.column), cell.formula.c_str()),
            "Write formula");
        return;
    }
    fm_value_t value{};
    if (!cell.text.empty()) {
        switch (cell.kind) {
        case Cell::Kind::Text:
            value.kind = FM_VALUE_KIND_TEXT;
            value.u.text = cell.text.c_str();
            break;
        case Cell::Kind::Number: {
            const auto number = ParseSpreadsheetNumber(cell.text);
            if (!number) throw std::runtime_error("Cannot store the cell as a Formulon number.");
            value.kind = FM_VALUE_KIND_NUMBER;
            value.u.number = *number;
            break;
        }
        case Cell::Kind::Boolean:
            value.kind = FM_VALUE_KIND_BOOL;
            value.u.boolean = cell.text == "TRUE" || cell.text == "1";
            break;
        case Cell::Kind::Date: {
            int32_t date1904 = 0;
            RequireFormulon(fm_workbook_get_date1904(Get(), &date1904), "Read workbook date system");
            const auto date = CellNumericValue(cell, date1904);
            if (!date) throw std::runtime_error("Invalid date value.");
            value.kind = FM_VALUE_KIND_NUMBER;
            value.u.number = *date;
            break;
        }
        case Cell::Kind::Error: {
            size_t count = 0;
            RequireFormulon(fm_get_locale_error_name_count(&count), "Read cell error codes");
            for (size_t index = 0; index < count; ++index) {
                const auto code = static_cast<fm_error_code_t>(index);
                if (cell.text == fm_get_error_display_name(code)) {
                    value.kind = FM_VALUE_KIND_ERROR;
                    value.u.error_code = code;
                    break;
                }
            }
            if (value.kind != FM_VALUE_KIND_ERROR) throw std::runtime_error("Invalid cell error value.");
            break;
        }
        }
    }
    RequireFormulon(fm_sheet_set_value(Get(), sheet, static_cast<uint32_t>(address.row),
        static_cast<uint32_t>(address.column), &value), "Write edited cell to Formulon");
}

std::optional<size_t> FormulonWorkbook::FindSheet(const std::string& name) const {
    int32_t present = 0;
    size_t index = 0;
    RequireFormulon(fm_workbook_get_sheet_index(Get(), name.c_str(), &present, &index), "Find worksheet");
    if (!present) return std::nullopt;
    return index;
}

std::optional<size_t> FormulonWorkbook::FindPivot(size_t sheet, const std::string& name) const {
    int32_t present = 0;
    size_t index = 0;
    RequireFormulon(fm_sheet_get_pivot_index(Get(), sheet, name.c_str(), &present, &index), "Find pivot");
    if (!present) return std::nullopt;
    return index;
}

std::vector<FormulonPivotCell> FormulonWorkbook::ReadPivot(size_t sheet, size_t pivot) const {
    fm_pivot_report_t* raw = nullptr;
    RequireFormulon(fm_sheet_get_pivot_layout(Get(), sheet, pivot, &raw), "Read pivot layout");
    const std::unique_ptr<fm_pivot_report_t, decltype(&fm_pivot_report_destroy)>
        report(raw, fm_pivot_report_destroy);
    size_t count = 0;
    RequireFormulon(fm_pivot_report_get_cell_count(report.get(), &count), "Count pivot report cells");
    std::vector<FormulonPivotCell> cells;
    cells.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        fm_pivot_cell_info_t cell{};
        cell.struct_size = sizeof(cell);
        RequireFormulon(fm_pivot_report_get_cell_at(report.get(), index, &cell), "Read pivot report cell");
        FormulonPivotCell value{cell.row, cell.col, cell.kind, cell.value.kind, cell.depth, cell.expansion,
            cell.field_name ? cell.field_name : "", cell.number_format ? cell.number_format : "", {}, {}};
        switch (cell.value.kind) {
        case FM_VALUE_KIND_BLANK: break;
        case FM_VALUE_KIND_NUMBER: value.number = cell.value.u.number; break;
        case FM_VALUE_KIND_BOOL: value.text = cell.value.u.boolean ? "TRUE" : "FALSE"; break;
        case FM_VALUE_KIND_TEXT: value.text = cell.value.u.text; break;
        case FM_VALUE_KIND_ERROR: value.text = fm_get_error_display_name(cell.value.u.error_code); break;
        default: throw std::runtime_error("Unexpected value type in Formulon pivot report");
        }
        cells.push_back(std::move(value));
    }
    return cells;
}

std::vector<PivotValueSetting> FormulonWorkbook::PivotValueSettings(size_t sheet, size_t pivot) const {
    size_t count = 0;
    RequireFormulon(fm_sheet_get_pivot_data_field_count(Get(), sheet, pivot, &count), "Count pivot value fields");
    std::vector<PivotValueSetting> settings;
    settings.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        fm_pivot_data_field_t field{};
        field.struct_size = sizeof(field);
        RequireFormulon(fm_sheet_get_pivot_data_field_at(Get(), sheet, pivot, index, &field), "Read pivot value field");
        const auto aggregation = std::find(std::begin(kAggregations), std::end(kAggregations), field.aggregation);
        if (aggregation == std::end(kAggregations)) throw std::runtime_error("Unsupported pivot aggregation.");
        settings.push_back({field.name ? field.name : "", static_cast<PivotSummary>(aggregation - std::begin(kAggregations)),
            field.field_index, field.show_as,
            field.has_show_as_base_field ? std::optional<uint32_t>{field.show_as_base_field} : std::nullopt,
            field.has_show_as_base_item ? std::optional<uint32_t>{field.show_as_base_item} : std::nullopt, index});
    }
    return settings;
}

PivotSettings FormulonWorkbook::ReadPivotSettings(size_t sheet, size_t pivot) const {
    static_assert(kPivotValuesField == FM_PIVOT_VALUES_FIELD);
    PivotSettings settings;
    settings.values = PivotValueSettings(sheet, pivot);
    int32_t layout = 0;
    RequireFormulon(fm_sheet_get_pivot_report_layout(Get(), sheet, pivot, &layout), "Read pivot report layout");
    settings.layout = layout;
    fm_pivot_grand_totals_t totals{};
    totals.struct_size = sizeof(totals);
    RequireFormulon(fm_sheet_get_pivot_grand_totals(Get(), sheet, pivot, &totals), "Read pivot grand totals");
    settings.row_totals = totals.rows;
    settings.column_totals = totals.columns;

    const auto read_axis = [&](size_t axis, auto get) {
        size_t count = 0;
        RequireFormulon(get(Get(), sheet, pivot, nullptr, 0, &count), "Count pivot axis fields");
        auto& order = settings.axes[axis];
        order.resize(count);
        RequireFormulon(get(Get(), sheet, pivot, order.data(), count, &count), "Read pivot field order");
    };
    read_axis(0, fm_sheet_get_pivot_row_field_order);
    read_axis(1, fm_sheet_get_pivot_column_field_order);
    read_axis(2, fm_sheet_get_pivot_page_field_order);

    uint32_t cache = 0;
    RequireFormulon(fm_sheet_get_pivot_cache_id(Get(), sheet, pivot, &cache), "Find pivot cache");
    size_t count = 0;
    RequireFormulon(fm_sheet_get_pivot_field_count(Get(), sheet, pivot, &count), "Count pivot fields");
    for (size_t field = 0; field < count; ++field) {
        fm_pivot_field_info_t info{};
        info.struct_size = sizeof(info);
        RequireFormulon(fm_sheet_get_pivot_field_at(Get(), sheet, pivot, field, &info), "Read pivot field");
        PivotFieldSetting view;
        view.name = info.custom_name ? info.custom_name : info.source_name;
        view.sort_order = info.sort_order;
        if (info.sort_by_field) view.sort_by_value = info.sort_by_field;
        view.subtotal = info.default_subtotal;
        const char* formula = nullptr;
        int32_t present = 0;
        if (info.has_cache_field_index) {
            RequireFormulon(fm_workbook_get_pivot_cache_field_formula(Get(), cache, info.cache_field_index, &present,
                &formula), "Read pivot calculated field");
            if (present && formula) view.calculated_formula = formula;
        }
        fm_pivot_numeric_group_t numeric{};
        numeric.struct_size = sizeof(numeric);
        RequireFormulon(fm_sheet_get_pivot_field_numeric_group(Get(), sheet, pivot, field, &present, &numeric),
            "Read numeric grouping");
        if (present) view.numeric_interval = numeric.interval;
        fm_pivot_date_group_t date{};
        date.struct_size = sizeof(date);
        RequireFormulon(fm_sheet_get_pivot_field_date_group(Get(), sheet, pivot, field, &present, &date),
            "Read date grouping");
        if (present) view.date_periods = date.periods;

        size_t item_count = 0;
        RequireFormulon(fm_sheet_get_pivot_field_item_count(Get(), sheet, pivot, field, &item_count),
            "Count pivot items");
        for (size_t item = 0; item < item_count; ++item) {
            fm_pivot_item_info_t entry{};
            entry.struct_size = sizeof(entry);
            RequireFormulon(fm_sheet_get_pivot_field_item_at(Get(), sheet, pivot, field, item, &entry),
                "Read pivot item");
            view.items.emplace_back(entry.caption ? entry.caption : entry.name ? entry.name : "(blank)");
            view.visible.push_back(entry.visible != 0);
        }
        settings.fields.push_back(std::move(view));
    }
    size_t filter_count = 0;
    RequireFormulon(fm_sheet_get_pivot_filter_count(Get(), sheet, pivot, &filter_count), "Count pivot conditions");
    for (size_t index = 0; index < filter_count; ++index) {
        fm_pivot_filter_t filter{};
        filter.struct_size = sizeof(filter);
        const auto status = fm_sheet_get_pivot_filter_at(Get(), sheet, pivot, index, &filter);
        // Some loaded conditions no longer resolve to a field. Leave them in the workbook.
        if (status == FM_STATUS_INVALID_ARGUMENT) continue;
        RequireFormulon(status, "Read pivot condition");
        settings.filters.push_back({filter.field_index, filter.kind, filter.data_field_index,
            ReadFilterOperand(filter.value_kind, filter.value_int, filter.value_double, filter.value_text),
            ReadFilterOperand(filter.value_high_kind, filter.value_high_int, filter.value_high_double,
                filter.value_high_text), index});
    }
    return settings;
}

namespace {

template <typename Format>
void RemapValueFormats(std::vector<Format>& formats, const std::vector<std::optional<size_t>>& positions) {
    formats.erase(std::remove_if(formats.begin(), formats.end(), [&](Format& format) {
        for (auto& reference : format.area.references) {
            if (reference.field != kPivotValuesField) continue;
            for (auto& item : reference.items) {
                if (item >= positions.size()) continue;
                if (!positions[item]) return true;
                item = static_cast<uint32_t>(*positions[item]);
            }
        }
        return false;
    }), formats.end());
}

void EditPivotValues(fm_workbook* handle, FormulonEditBatch& batch, size_t sheet, size_t pivot,
    const std::vector<PivotValueSetting>& values) {
    namespace native = formulon::c_api::parts;
    namespace model = formulon::pivot;
    auto& workbook = handle->workbook();
    auto& current = workbook.sheet(sheet).mutable_pivot_tables().at(pivot);
    const auto& original = current->data_fields();
    const auto* cache = native::find_cache(workbook, current->pivot_cache_id());
    auto updated = current->clone();
    auto& data_fields = updated->mutable_data_fields();
    data_fields.clear();
    data_fields.reserve(values.size());
    std::vector<std::optional<size_t>> positions(original.size());
    bool changed = values.size() != original.size();

    for (size_t index = 0; index < values.size(); ++index) {
        const auto& value = values[index];
        if (value.field >= updated->fields().size() ||
            (value.base_field && *value.base_field >= updated->fields().size()) ||
            value.show_as < FM_PIVOT_SHOW_VALUES_AS_NORMAL ||
            value.show_as > FM_PIVOT_SHOW_VALUES_AS_RANK_DESCENDING) {
            throw std::runtime_error("Invalid pivot value settings.");
        }
        model::PivotDataField field;
        if (value.original_index) {
            const auto old_index = *value.original_index;
            if (old_index >= original.size() || positions[old_index]) {
                throw std::runtime_error("The pivot's value fields have changed.");
            }
            field = original[old_index];
            positions[old_index] = index;
        }

        const auto aggregation = native::pivot_agg_from_fm(
            static_cast<fm_pivot_aggregation_t>(FormulonAggregation(value.summary)));
        if (cache && (!value.original_index || aggregation != field.aggregation)) {
            const auto valid = model::check_aggregation_with_calculated_items(*cache, aggregation);
            if (!valid) throw std::runtime_error(valid.error().message);
        }
        const auto show_as = native::pivot_show_as_from_fm(static_cast<fm_pivot_show_values_as_t>(value.show_as));
        changed = changed || value.original_index != index || field.field_index != value.field ||
            field.aggregation != aggregation || field.show_as != show_as ||
            field.show_as_base_field != value.base_field || field.show_as_base_item != value.base_item;
        field.field_index = static_cast<uint32_t>(value.field);
        field.aggregation = aggregation;
        field.show_as = show_as;
        field.show_as_base_field = value.base_field;
        field.show_as_base_item = value.base_item;
        data_fields.push_back(std::move(field));
    }
    if (!changed) return;

    for (size_t index = 0; index < values.size(); ++index) {
        if (values[index].original_index) continue;
        auto& field = data_fields[index];
        field.name = cache
            ? model::data_field_default_name(*updated, *cache, field.aggregation, field.field_index,
                  workbook.excel_profile(), index)
            : model::data_field_display_name(field.aggregation,
                  model::pivot_field_display_name(updated->fields()[field.field_index]), workbook.excel_profile());
    }

    // Filters and formatting target measure positions, while value sorts target their captions.
    updated->erase_active_filters_if([&](model::PivotFilter& filter) {
        const auto index = filter.data_field_index;
        if (!model::is_value_filter_type(filter.type) || index >= positions.size()) return false;
        if (!positions[index]) return true;
        filter.data_field_index = static_cast<uint32_t>(*positions[index]);
        return false;
    });
    RemapValueFormats(updated->mutable_formats(), positions);
    RemapValueFormats(updated->mutable_chart_formats(), positions);
    for (auto& field : updated->mutable_fields()) {
        if (field.sort.by_field.empty()) continue;
        if (const auto old = model::find_value_sort_data_field(*current, field.sort.by_field)) {
            field.sort.by_field = positions[*old] ? data_fields[*positions[*old]].name : "";
        }
    }
    if (data_fields.size() < 2) {
        updated->set_row_values_position(std::nullopt);
        updated->set_col_values_position(std::nullopt);
    }

    // Project once from the complete list so intermediate orderings never touch the sheet.
    model::clear_derived_state(*updated);
    updated->runtime_id().assign(current->runtime_id().value());
    batch.Begin();
    auto previous = std::exchange(current, std::move(updated));
    const auto projected = native::project_pivot(workbook, sheet, pivot, formulon::ReportPlacement::kRefuse);
    if (!projected) {
        current = std::move(previous);
        throw std::runtime_error(projected.error().message);
    }
    workbook.mark_all_formulas_dirty();
}

} // namespace

void FormulonWorkbook::EditPivot(size_t sheet, size_t pivot, const PivotEdit& edit) {
    const auto original = ReadPivotSettings(sheet, pivot);
    FormulonEditBatch batch(Get());
    const auto& settings = edit.settings;
    if (edit.page != PivotEdit::Page::Values) batch.Begin();
    switch (edit.page) {
    case PivotEdit::Page::Values:
        EditPivotValues(Get(), batch, sheet, pivot, settings.values);
        batch.Finish();
        return;
    case PivotEdit::Page::Layout: {
        std::set<uint32_t> seen;
        for (size_t axis = 0; axis < settings.axes.size(); ++axis) {
            for (const auto field : settings.axes[axis]) {
                if (!seen.insert(field).second || (field != kPivotValuesField && field >= original.fields.size()) ||
                    (field == kPivotValuesField && (axis == 2 || original.values.size() < 2))) {
                    throw std::runtime_error("Use each field once. Values belongs on the rows or columns axis.");
                }
            }
        }
        if (original.values.size() > 1 && !seen.count(kPivotValuesField)) {
            throw std::runtime_error("Include Values in the row or column order.");
        }
        const auto set_order = [&](size_t axis, auto set) {
            const auto& order = settings.axes[axis];
            if (order != original.axes[axis]) {
                RequireFormulon(set(Get(), sheet, pivot, order.data(), order.size()), "Reorder pivot axis");
            }
        };
        const auto& columns = settings.axes[1];
        if (std::find(columns.begin(), columns.end(), kPivotValuesField) != columns.end()) {
            set_order(1, fm_sheet_set_pivot_column_field_order);
            set_order(0, fm_sheet_set_pivot_row_field_order);
        } else {
            set_order(0, fm_sheet_set_pivot_row_field_order);
            set_order(1, fm_sheet_set_pivot_column_field_order);
        }
        set_order(2, fm_sheet_set_pivot_page_field_order);
        if (settings.layout != original.layout) {
            RequireFormulon(fm_sheet_set_pivot_report_layout(Get(), sheet, pivot, settings.layout), "Change pivot layout");
        }
        if (settings.row_totals != original.row_totals || settings.column_totals != original.column_totals) {
            const fm_pivot_grand_totals_patch_t totals{sizeof(totals), FM_PATCH_OP_SET, settings.row_totals,
                FM_PATCH_OP_SET, settings.column_totals};
            RequireFormulon(fm_sheet_update_pivot_grand_totals(Get(), sheet, pivot, &totals), "Change pivot grand totals");
        }
        break;
    }
    case PivotEdit::Page::Fields: {
        const auto& desired = settings.fields.at(edit.field);
        const auto& old = original.fields.at(edit.field);
        if (desired.numeric_interval && desired.numeric_interval != old.numeric_interval) {
            const fm_pivot_numeric_group_t group{sizeof(group), FM_TRISTATE_DEFAULT, 0, FM_TRISTATE_DEFAULT, 0,
                *desired.numeric_interval};
            RequireFormulon(fm_sheet_set_pivot_field_numeric_group(Get(), sheet, pivot, edit.field, &group),
                "Group numeric pivot field");
        } else if (desired.date_periods && desired.date_periods != old.date_periods) {
            const fm_pivot_date_group_t group{sizeof(group), desired.date_periods, FM_PIVOT_CALENDAR_GREGORIAN, 1,
                FM_TRISTATE_DEFAULT, 0, FM_TRISTATE_DEFAULT, 0};
            RequireFormulon(fm_sheet_set_pivot_field_date_group(Get(), sheet, pivot, edit.field, &group),
                "Group pivot dates");
        }
        if (desired.sort_order != old.sort_order || desired.sort_by_value != old.sort_by_value ||
            desired.subtotal != old.subtotal) {
            fm_pivot_field_patch_t patch{};
            patch.struct_size = sizeof(patch);
            if (desired.sort_order != old.sort_order) {
                patch.sort_order_op = FM_PATCH_OP_SET;
                patch.sort_order = desired.sort_order;
            }
            if (desired.sort_by_value != old.sort_by_value) {
                patch.sort_by_field_op = desired.sort_by_value.empty() ? FM_PATCH_OP_CLEAR : FM_PATCH_OP_SET;
                patch.sort_by_field = desired.sort_by_value.c_str();
            }
            if (desired.subtotal != old.subtotal) {
                patch.default_subtotal_op = FM_PATCH_OP_SET;
                patch.default_subtotal = desired.subtotal;
            }
            RequireFormulon(fm_sheet_update_pivot_field(Get(), sheet, pivot, edit.field, &patch), "Change pivot field");
        }
        for (size_t item = 0; item < desired.visible.size(); ++item) {
            if (desired.visible[item] == old.visible.at(item)) continue;
            fm_pivot_item_patch_t patch{};
            patch.struct_size = sizeof(patch);
            patch.visible_op = FM_PATCH_OP_SET;
            patch.visible = desired.visible[item];
            RequireFormulon(fm_sheet_update_pivot_field_item(Get(), sheet, pivot, edit.field, item, &patch),
                "Change pivot item visibility");
        }
        break;
    }
    case PivotEdit::Page::Conditions: {
        if (edit.remove_filter) {
            RequireFormulon(fm_sheet_remove_pivot_filter(Get(), sheet, pivot, *edit.remove_filter),
                "Remove pivot condition");
        } else if (edit.add_filter) {
            const auto& condition = *edit.add_filter;
            fm_pivot_filter_t spec{};
            spec.struct_size = sizeof(spec);
            spec.field_index = condition.field;
            spec.kind = condition.kind;
            spec.data_field_index = condition.measure;
            WriteFilterOperand(condition.lower, spec.value_kind, spec.value_int, spec.value_double, spec.value_text);
            WriteFilterOperand(condition.upper, spec.value_high_kind, spec.value_high_int, spec.value_high_double,
                spec.value_high_text);
            size_t index = 0;
            RequireFormulon(fm_sheet_add_pivot_filter(Get(), sheet, pivot, &spec, &index), "Add pivot condition");
            if (std::any_of(original.filters.begin(), original.filters.end(),
                    [&](const auto& existing) { return existing.field == condition.field; })) {
                fm_pivot_options_patch_t patch{};
                patch.struct_size = sizeof(patch);
                patch.multiple_field_filters_op = FM_PATCH_OP_SET;
                patch.multiple_field_filters = true;
                RequireFormulon(fm_sheet_update_pivot_options(Get(), sheet, pivot, &patch),
                    "Allow multiple conditions on a pivot field");
            }
        }
        break;
    }
    case PivotEdit::Page::Calculated: {
        if (edit.calculated_formula.empty()) break;
        uint32_t cache = 0;
        RequireFormulon(fm_sheet_get_pivot_cache_id(Get(), sheet, pivot, &cache), "Find pivot cache");
        if (edit.calculated_name.empty()) {
            RequireFormulon(fm_workbook_set_pivot_cache_calculated_field_formula(Get(), cache, edit.field,
                edit.calculated_formula.c_str()), "Change calculated pivot field");
        } else {
            size_t field = 0;
            RequireFormulon(fm_workbook_add_pivot_cache_calculated_field(Get(), cache, edit.calculated_name.c_str(),
                edit.calculated_formula.c_str(), &field), "Add calculated pivot field");
            try {
                AddPivotValueFields(sheet, pivot, {{field, PivotSummary::Sum}});
            } catch (...) {
                fm_workbook_remove_pivot_cache_calculated_field(Get(), cache, field);
                throw;
            }
        }
        break;
    }
    }
    RequireFormulon(fm_sheet_project_pivot(Get(), sheet, pivot), "Project pivot table");
    batch.Finish();
}

void FormulonWorkbook::AddPivotValueFields(size_t sheet, size_t pivot,
    const std::vector<PivotValueField>& fields) {
    for (const auto& value : fields) {
        fm_pivot_data_field_t spec{};
        spec.struct_size = sizeof(spec);
        spec.field_index = static_cast<uint32_t>(value.field);
        spec.aggregation = FormulonAggregation(value.summary);
        size_t index = 0;
        RequireFormulon(fm_sheet_add_pivot_data_field(Get(), sheet, pivot, &spec, &index), "Add pivot value field");
    }
    CheckPivotFits(sheet, pivot);
}

void FormulonWorkbook::CreatePivot(size_t source, const CellRange& range, size_t destination, CellAddress anchor,
    const std::string& name, const PivotFields& fields, const std::vector<PivotValueField>& values,
    const Cell* filter, const std::function<void(const CellRange&)>& validate_output) {
    if (source == destination && range.Contains(anchor)) {
        throw std::runtime_error("The pivot cannot overlap its source.");
    }
    const char* source_sheet = nullptr;
    RequireFormulon(fm_workbook_get_sheet_name(Get(), source, &source_sheet), "Read pivot source worksheet");
    const std::string sheet_name = source_sheet;
    const auto ref = PivotRangeLabel(range);
    uint32_t cache = 0;
    FormulonEditBatch batch(Get());
    RequireFormulon(fm_workbook_add_pivot_cache(batch.Begin(), 0, &cache), "Create pivot cache");
    const auto create_report = [&](size_t target, std::optional<size_t>& pivot) {
        const fm_pivot_spec_t report{sizeof(report), name.c_str(), cache,
            static_cast<uint32_t>(anchor.row), static_cast<uint32_t>(anchor.column)};
        size_t index = 0;
        RequireFormulon(fm_sheet_add_pivot(Get(), target, &report, &index), "Create pivot table");
        pivot = index;
        const auto axis = [&](std::optional<size_t> field, int32_t kind) {
            if (field) RequireFormulon(fm_sheet_set_pivot_field_axis(Get(), target, index, *field, kind),
                "Place pivot field");
        };
        axis(fields.rows, FM_PIVOT_AXIS_ROW);
        axis(fields.columns, FM_PIVOT_AXIS_COLUMN);
        axis(fields.filter, FM_PIVOT_AXIS_PAGE);
        if (filter) {
            size_t count = 0;
            RequireFormulon(fm_sheet_get_pivot_field_item_count(Get(), target, index, *fields.filter, &count),
                "Read pivot filter items");
            for (size_t item = 0; item < count; ++item) {
                fm_pivot_item_info_t info{};
                info.struct_size = sizeof(info);
                RequireFormulon(fm_sheet_get_pivot_field_item_at(Get(), target, index, *fields.filter, item, &info),
                    "Read pivot filter item");
                if (filter->text == (info.name ? info.name : "")) continue;
                fm_pivot_item_patch_t patch{};
                patch.struct_size = sizeof(patch);
                patch.visible_op = FM_PATCH_OP_SET;
                RequireFormulon(fm_sheet_update_pivot_field_item(Get(), target, index, *fields.filter, item, &patch),
                    "Filter pivot item");
            }
        }
        const fm_pivot_grand_totals_patch_t totals{sizeof(totals), FM_PATCH_OP_SET, fields.row_grand_totals,
            FM_PATCH_OP_SET, fields.column_grand_totals};
        RequireFormulon(fm_sheet_update_pivot_grand_totals(Get(), target, index, &totals), "Set pivot grand totals");
        AddPivotValueFields(target, index, values);
        RequireFormulon(fm_sheet_project_pivot(Get(), target, index), "Project pivot table");
        return CheckPivotFits(target, index);
    };
    std::optional<size_t> pivot;
    std::optional<size_t> probe_sheet;
    try {
        const fm_pivot_worksheet_source_t spec{sizeof(spec), ref.c_str(), sheet_name.c_str(), nullptr};
        RequireFormulon(fm_workbook_set_pivot_cache_worksheet_source(Get(), cache, &spec), "Set pivot source");
        RequireFormulon(fm_workbook_refresh_pivot_cache(Get(), cache), "Read pivot source values");
        if (validate_output) {
            // Formulon projects each pivot edit. Measure the final report away from the protected destination.
            std::string probe_name = "TextLT Pivot Preview";
            for (size_t suffix = 2; FindSheet(probe_name); ++suffix) {
                probe_name = "TextLT Pivot Preview " + std::to_string(suffix);
            }
            size_t sheet_count = 0;
            size_t sheet = 0;
            RequireFormulon(fm_workbook_get_sheet_count(Get(), &sheet_count), "Count worksheets");
            RequireFormulon(fm_workbook_add_sheet(Get(), probe_name.c_str(), sheet_count, &sheet),
                "Stage pivot layout");
            probe_sheet = sheet;
            std::optional<size_t> probe;
            validate_output(create_report(sheet, probe));
            RequireFormulon(fm_sheet_remove_pivot(Get(), sheet, *probe), "Discard staged pivot");
            RequireFormulon(fm_workbook_remove_sheet(Get(), sheet), "Discard pivot preview worksheet");
            probe_sheet.reset();
        }
        const auto output = create_report(destination, pivot);
        if (source == destination && range.Intersection(output)) {
            throw std::runtime_error("The pivot cannot overlap its source.");
        }
    } catch (...) {
        if (probe_sheet) fm_workbook_remove_sheet(Get(), *probe_sheet);
        if (pivot) fm_sheet_remove_pivot(Get(), destination, *pivot);
        fm_workbook_remove_pivot_cache(Get(), cache);
        throw;
    }
    batch.Finish();
}

void FormulonWorkbook::RefreshPivot(size_t sheet, size_t pivot) {
    uint32_t cache = 0;
    RequireFormulon(fm_sheet_get_pivot_cache_id(Get(), sheet, pivot, &cache), "Find pivot cache");
    RequireFormulon(fm_workbook_refresh_pivot_cache(Get(), cache), "Refresh pivot source");
}

CellRange FormulonWorkbook::CheckPivotFits(size_t sheet, size_t pivot) const {
    fm_spill_info_t spill{};
    spill.struct_size = sizeof(spill);
    int32_t present = 0;
    RequireFormulon(fm_sheet_get_pivot_spill(Get(), sheet, pivot, &present, &spill), "Read refreshed pivot range");
    if (!present || spill.blocked) throw std::runtime_error("The refreshed pivot cannot fit in its destination.");
    const auto& rect = spill.rect;
    return {{rect.first_row, rect.first_col}, {rect.last_row, rect.last_col}};
}

} // namespace textlt
