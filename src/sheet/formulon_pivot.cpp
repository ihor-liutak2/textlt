#include "sheet/formulon_pivot.hpp"

#include "sheet/formulon_workbook.hpp"

#include <c_api/formulon_c.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace textlt {
namespace {

void WriteValue(fm_workbook_t* book, uint32_t row, const Cell& cell) {
    if (cell.text.empty()) return;
    if (cell.kind == Cell::Kind::Number) {
        if (const auto value = ParseSpreadsheetNumber(cell.text)) {
            RequireFormulon(fm_sheet_set_number(book, 0, row, 2, *value), "Set numeric pivot source value");
            return;
        }
    }
    if (cell.kind == Cell::Kind::Boolean) {
        RequireFormulon(fm_sheet_set_bool(book, 0, row, 2, cell.text == "TRUE" || cell.text == "1"),
            "Set Boolean pivot source value");
        return;
    }
    if (cell.kind == Cell::Kind::Error) {
        size_t count = 0;
        RequireFormulon(fm_get_locale_error_name_count(&count), "Read Excel error code count");
        for (size_t index = 0; index < count; ++index) {
            const auto code = static_cast<fm_error_code_t>(index);
            const auto* name = fm_get_error_display_name(code);
            if (cell.text == name) {
                RequireFormulon(fm_sheet_set_error(book, 0, row, 2, code), "Set pivot source error");
                return;
            }
        }
    }
    RequireFormulon(fm_sheet_set_text(book, 0, row, 2, cell.text.c_str()), "Set text pivot source value");
}

Cell ReportValue(const FormulonPivotCell& value) {
    if (value.number) {
        if (!std::isfinite(*value.number)) return {"#NUM!", Cell::Kind::Error};
        return {FormatSpreadsheetNumber(*value.number), Cell::Kind::Number};
    }
    if (value.value_kind == FM_VALUE_KIND_ERROR) return {value.text, Cell::Kind::Error};
    return {value.text};
}

} // namespace

void CalculateFormulonPivot(const PivotFields& fields, PivotResult& result) {
    FormulonWorkbook workbook;
    const auto book = workbook.Get();
    RequireFormulon(fm_workbook_rename_sheet(book, 0, "Source"), "Name pivot source sheet");
    RequireFormulon(fm_sheet_set_text(book, 0, 0, 0, "Row"), "Write row field header");
    RequireFormulon(fm_sheet_set_text(book, 0, 0, 1, "Column"), "Write column field header");
    RequireFormulon(fm_sheet_set_text(book, 0, 0, 2, "Value"), "Write value field header");

    uint32_t row = 0;
    for (const auto& record : result.records) {
        if (fields.filter && fields.filter_item && record[*fields.filter] != *fields.filter_item) continue;
        ++row;
        const auto row_item = fields.rows ? record[*fields.rows] : 0;
        const auto column_item = fields.columns ? record[*fields.columns] : 0;
        // Preserve the codec's typed item identities independently of labels and locale.
        RequireFormulon(fm_sheet_set_number(book, 0, row, 0, static_cast<double>(row_item)), "Write row item");
        RequireFormulon(fm_sheet_set_number(book, 0, row, 1, static_cast<double>(column_item)), "Write column item");
        WriteValue(book, row, result.items[fields.values][record[fields.values]]);
    }

    uint32_t cache = 0;
    RequireFormulon(fm_workbook_add_pivot_cache(book, 0, &cache), "Create pivot cache");
    const auto source_ref = "A1:C" + std::to_string(row + 1);
    const fm_pivot_worksheet_source_t source{sizeof(source), source_ref.c_str(), "Source", nullptr};
    RequireFormulon(fm_workbook_set_pivot_cache_worksheet_source(book, cache, &source), "Set pivot source");
    RequireFormulon(fm_workbook_refresh_pivot_cache(book, cache), "Refresh pivot source");

    size_t sheet = 0;
    RequireFormulon(fm_workbook_add_sheet(book, "Report", 1, &sheet), "Add pivot report sheet");
    const fm_pivot_spec_t spec{sizeof(spec), "Report", cache, 0, 0};
    size_t pivot = 0;
    RequireFormulon(fm_sheet_add_pivot(book, sheet, &spec, &pivot), "Create pivot report");
    RequireFormulon(fm_sheet_set_pivot_field_axis(book, sheet, pivot, 0, FM_PIVOT_AXIS_ROW), "Set pivot row field");
    RequireFormulon(fm_sheet_set_pivot_field_axis(book, sheet, pivot, 1, FM_PIVOT_AXIS_COLUMN),
        "Set pivot column field");
    fm_pivot_data_field_t field{};
    field.struct_size = sizeof(field);
    field.field_index = 2;
    field.aggregation = FormulonAggregation(fields.summary);
    size_t value_index = 0;
    RequireFormulon(fm_sheet_add_pivot_data_field(book, sheet, pivot, &field, &value_index), "Set pivot value field");

    const auto cells = workbook.ReadPivot(sheet, pivot);
    std::map<size_t, uint32_t> rows, columns;
    std::map<std::pair<uint32_t, uint32_t>, Cell> values;
    uint32_t last_row = 0;
    uint32_t last_column = 0;
    for (const auto& cell : cells) {
        last_row = std::max(last_row, cell.row);
        last_column = std::max(last_column, cell.column);
        const auto item = cell.number ? cell.number : ParseSpreadsheetNumber(cell.text);
        if (item && cell.kind == FM_PIVOT_CELL_KIND_ROW_LABEL) rows.emplace(static_cast<size_t>(*item), cell.row);
        if (item && cell.kind == FM_PIVOT_CELL_KIND_COLUMN_LABEL) {
            columns.emplace(static_cast<size_t>(*item), cell.column);
        }
        if (cell.kind == FM_PIVOT_CELL_KIND_DATA || cell.kind == FM_PIVOT_CELL_KIND_GRAND_TOTAL) {
            values.emplace(std::make_pair(cell.row, cell.column), ReportValue(cell));
        }
    }
    const auto read = [&](uint32_t report_row, uint32_t report_column) {
        const auto found = values.find({report_row, report_column});
        return found == values.end() ? Cell{} : found->second;
    };
    const auto coordinate = [](const auto& axis, size_t item) {
        const auto found = axis.find(item);
        if (found == axis.end()) throw std::runtime_error("Formulon omitted a row or column from the pivot report.");
        return found->second;
    };
    const size_t first = result.filter_rows + (fields.columns ? 2 : 1);
    const bool total_column = fields.columns && fields.row_grand_totals;
    const bool total_row = fields.rows && fields.column_grand_totals;
    for (size_t index = 0; index < result.row_items.size(); ++index) {
        auto& target = result.cells[first + index];
        const auto report_row = coordinate(rows, result.row_items[index]);
        for (size_t col = 0; col < result.column_items.size(); ++col) {
            target[col + 1] = read(report_row, coordinate(columns, result.column_items[col]));
        }
        if (total_column) target.back() = read(report_row, last_column);
    }
    if (total_row) {
        auto& target = result.cells.back();
        for (size_t col = 0; col < result.column_items.size(); ++col) {
            target[col + 1] = read(last_row, coordinate(columns, result.column_items[col]));
        }
        if (total_column) target.back() = read(last_row, last_column);
    }
}

} // namespace textlt
