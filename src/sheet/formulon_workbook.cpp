#include "sheet/formulon_workbook.hpp"
#include "sheet/formulon_xlsx.hpp"

#include <c_api/formulon_c.h>

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

namespace textlt {

void RequireFormulon(int32_t status, const char* operation) {
    if (status != FM_STATUS_OK) {
        throw std::runtime_error(std::string(operation) + ": " + fm_get_last_error_message());
    }
}

namespace {

constexpr fm_pivot_aggregation_t kAggregations[] = {FM_PIVOT_AGGREGATION_SUM, FM_PIVOT_AGGREGATION_COUNT,
    FM_PIVOT_AGGREGATION_AVERAGE, FM_PIVOT_AGGREGATION_MIN, FM_PIVOT_AGGREGATION_MAX,
    FM_PIVOT_AGGREGATION_PRODUCT, FM_PIVOT_AGGREGATION_COUNT_NUMBERS, FM_PIVOT_AGGREGATION_STDDEV,
    FM_PIVOT_AGGREGATION_STDDEVP, FM_PIVOT_AGGREGATION_VAR, FM_PIVOT_AGGREGATION_VARP};
static_assert(sizeof(kAggregations) / sizeof(*kAggregations) == static_cast<size_t>(PivotSummary::End));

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
    auto status = fm_workbook_load(bytes.data(), bytes.size(), nullptr, &workbook);
    if (status == FM_STATUS_IO_CONTENT_TYPE_INVALID || status == FM_STATUS_IO_RELATIONSHIP_BROKEN ||
        status == FM_STATUS_IO_SHEET_CORRUPT || status == FM_STATUS_IO_XML_PARSE) {
        const auto normalized = NormalizeFormulonXlsx(bytes);
        if (!normalized.empty()) {
            status = fm_workbook_load(normalized.data(), normalized.size(), nullptr, &workbook);
        }
    }
    RequireFormulon(status, "Load Formulon workbook");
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
        settings.push_back({field.name, static_cast<PivotSummary>(aggregation - std::begin(kAggregations))});
    }
    return settings;
}

void FormulonWorkbook::UpdatePivotValueSummaries(size_t sheet, size_t pivot,
    const std::vector<PivotSummary>& summaries) {
    const auto original = PivotValueSettings(sheet, pivot);
    if (original.size() != summaries.size()) throw std::runtime_error("The pivot's value fields have changed.");
    for (size_t index = 0; index < summaries.size(); ++index) {
        if (original[index].summary == summaries[index]) continue;
        fm_pivot_data_field_t field{};
        field.struct_size = sizeof(field);
        RequireFormulon(fm_sheet_get_pivot_data_field_at(Get(), sheet, pivot, index, &field), "Read pivot value field");
        // Keep captions and field identity because filters and GETPIVOTDATA can refer to them.
        const std::string name = field.name;
        const std::optional<std::string> format = field.number_format
            ? std::optional<std::string>(field.number_format) : std::nullopt;
        field.name = name.c_str();
        field.number_format = format ? format->c_str() : nullptr;
        field.aggregation = FormulonAggregation(summaries[index]);
        RequireFormulon(fm_sheet_set_pivot_data_field(Get(), sheet, pivot, index, &field), "Change pivot aggregation");
    }
    CheckPivotFits(sheet, pivot);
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

void FormulonWorkbook::RefreshPivot(size_t sheet, size_t pivot) {
    uint32_t cache = 0;
    RequireFormulon(fm_sheet_get_pivot_cache_id(Get(), sheet, pivot, &cache), "Find pivot cache");
    RequireFormulon(fm_workbook_refresh_pivot_cache(Get(), cache), "Refresh pivot source");
    RequireFormulon(fm_sheet_project_pivot(Get(), sheet, pivot), "Project refreshed pivot");
    CheckPivotFits(sheet, pivot);
}

void FormulonWorkbook::CheckPivotFits(size_t sheet, size_t pivot) const {
    fm_spill_info_t spill{};
    spill.struct_size = sizeof(spill);
    int32_t present = 0;
    RequireFormulon(fm_sheet_get_pivot_spill(Get(), sheet, pivot, &present, &spill), "Read refreshed pivot range");
    if (!present || spill.blocked) throw std::runtime_error("The refreshed pivot cannot fit in its destination.");
}

} // namespace textlt
