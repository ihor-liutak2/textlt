#include "sheet/spreadsheet_table.hpp"
#include "sheet/formulon_workbook.hpp"
#include "c_api/formulon_c.h"

#include <algorithm>
#include <stdexcept>

namespace textlt {
namespace {
constexpr auto Set = FM_PATCH_OP_SET;
using TableIndex = std::optional<size_t>;

CellRange RangeOf(fm_cell_rect_t r) {
    return {{r.first_row, r.first_col}, {r.last_row, r.last_col}};
}

fm_table_info_t Table(const fm_workbook* book, size_t sheet, size_t index) {
    fm_table_info_t info{sizeof(info)};
    RequireFormulon(fm_sheet_get_table_at(book, sheet, index, &info), "Read table");
    return info;
}

fm_auto_filter_t Filter(const fm_workbook* book, size_t sheet, TableIndex index) {
    fm_auto_filter_t filter{sizeof(filter)};
    int32_t present = 0;
    RequireFormulon(index ? fm_sheet_get_table_auto_filter(book, sheet, *index, &present, &filter)
                          : fm_sheet_get_auto_filter(book, sheet, &present, &filter), "Read AutoFilter");
    if (!present) throw std::invalid_argument("Select a header with a filter button.");
    return filter;
}

std::string Formula(const fm_workbook* book, size_t sheet, size_t table, size_t offset) {
    fm_table_column_info_t column{sizeof(column)};
    RequireFormulon(fm_sheet_get_table_column_at(book, sheet, table, offset, &column), "Read table column");
    return column.calculated_formula ? column.calculated_formula : "";
}

void Properties(fm_workbook* book, size_t sheet, const TableEdit& edit) {
    const auto first = edit.range.First(), last = edit.range.Last();
    fm_cell_rect_t rect{uint32_t(first.row), uint32_t(first.column), uint32_t(last.row), uint32_t(last.column)};
    const char* style = edit.style.empty() ? nullptr : edit.style.c_str();
    size_t index = 0;
    if (!edit.table) {
        fm_table_spec_t spec{sizeof(spec)};
        spec.name = edit.name.c_str();
        spec.range = rect;
        spec.header_row = edit.headers ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.totals_row = edit.totals ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.show_row_stripes = edit.stripes ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.show_column_stripes = edit.column_stripes ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.show_first_column = edit.first_column ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.show_last_column = edit.last_column ? FM_TRISTATE_TRUE : FM_TRISTATE_FALSE;
        spec.style_name = style;
        RequireFormulon(fm_sheet_add_table(book, sheet, &spec, &index), "Insert table");
    } else {
        index = *edit.table;
        const auto old = Table(book, sheet, index);
        const std::string old_style = old.style_name ? old.style_name : "";
        fm_table_patch_t patch{sizeof(patch)};
        if (!(first == RangeOf(old.range).First() && last == RangeOf(old.range).Last())) {
            patch.range_op = Set;
            patch.range = rect;
        }
        if (edit.headers != bool(old.header_row_count)) {
            patch.header_row_op = Set;
            patch.header_row = edit.headers;
        }
        if (edit.totals != bool(old.totals_row_count)) {
            patch.totals_row_op = Set;
            patch.totals_row = edit.totals;
        }
        const bool rename = edit.name != old.name;
        if (patch.range_op || patch.header_row_op || patch.totals_row_op)
            RequireFormulon(fm_sheet_update_table(book, sheet, index, &patch), "Update table range and rows");
        fm_table_style_options_patch_t options{sizeof(options)};
        if (edit.style != old_style) {
            options.style_name_op = style ? Set : FM_PATCH_OP_CLEAR;
            options.style_name = style;
        }
        if (edit.stripes != bool(old.show_row_stripes)) {
            options.show_row_stripes_op = Set;
            options.show_row_stripes = edit.stripes;
        }
        if (edit.first_column != bool(old.show_first_column)) {
            options.show_first_column_op = Set;
            options.show_first_column = edit.first_column;
        }
        if (edit.last_column != bool(old.show_last_column)) {
            options.show_last_column_op = Set;
            options.show_last_column = edit.last_column;
        }
        if (edit.column_stripes != bool(old.show_column_stripes)) {
            options.show_column_stripes_op = Set;
            options.show_column_stripes = edit.column_stripes;
        }
        if (options.style_name_op || options.show_row_stripes_op || options.show_column_stripes_op ||
            options.show_first_column_op || options.show_last_column_op)
            RequireFormulon(fm_sheet_update_table_style_options(book, sheet, index, &options), "Update table style");
        if (rename) RequireFormulon(fm_sheet_rename_table(book, sheet, index, edit.name.c_str()), "Rename table");
    }
    // Formulon 0.21 initially uses the whole insertion rectangle for the
    // filter, even when the last row is a totals row.
    if (!edit.table && edit.headers && edit.totals) {
        auto filter = Filter(book, sheet, index);
        if (filter.range.last_row == last.row && last.row > first.row) {
            --filter.range.last_row;
            RequireFormulon(fm_sheet_set_table_auto_filter(book, sheet, index, &filter), "Exclude table totals");
        }
    }
    if (edit.column < first.column || edit.column > last.column) {
        if (!edit.formula.empty()) throw std::invalid_argument("The calculated column is outside the range.");
        return;
    }
    const auto offset = edit.column - first.column;
    if (Formula(book, sheet, index, offset) == edit.formula) return;
    std::vector<fm_table_column_patch_t> columns(offset + 1);
    columns.back().calculated_formula_op = edit.formula.empty() ? FM_PATCH_OP_CLEAR : Set;
    columns.back().calculated_formula = edit.formula.c_str();
    fm_table_patch_t patch{sizeof(patch)};
    patch.columns_op = Set;
    patch.columns = columns.data();
    patch.columns_count = uint32_t(columns.size());
    RequireFormulon(fm_sheet_update_table(book, sheet, index, &patch), "Set calculated column");
}

void UpdateFilter(SpreadsheetSession& session, size_t sheet, const TableEdit& edit) {
    auto* book = session.Native().Get();
    const auto first = edit.range.First(), last = edit.range.Last();
    const bool sort = edit.action == TableAction::Ascending || edit.action == TableAction::Descending;
    auto options = edit.sort;
    if (sort) {
        if (first.row + edit.headers >= last.row) throw std::invalid_argument("Select at least two data rows.");
        const CellRange data({first.row + edit.headers, first.column}, last);
        if (options.keys.empty()) options.keys.push_back({edit.column, edit.action == TableAction::Descending});
        auto& view = session.At(sheet);
        if (const auto order = view.GetSortOrder(data, options, session.date1904)) {
            const std::string table = edit.table ? Table(book, sheet, *edit.table).name : "";
            if (!view.ApplySortOrder(*order, false, table)) throw std::runtime_error("Table layout changed.");
            session.Synchronize();
        }
    }
    if (sort && edit.table) {
        if (!edit.headers) return;
        fm_auto_filter_t existing{sizeof(existing)};
        int32_t present = 0;
        RequireFormulon(fm_sheet_get_table_auto_filter(book, sheet, *edit.table, &present, &existing), "Read sort range");
        if (!present) return;
    }
    // All nested pointers are scratch-backed. Do not read the handle again before the setter.
    auto filter = Filter(book, sheet, edit.table);
    std::vector<fm_filter_column_t> columns;
    std::vector<const char*> values;
    fm_filter_condition_t condition{};
    std::vector<fm_sort_condition_t> keys;
    std::string operand = edit.operand;
    if (sort) {
        filter.has_sort = 1;
        filter.column_sort = 0;
        filter.case_sensitive = options.case_sensitive;
        filter.sort_ref = filter.range;
        ++filter.sort_ref.first_row;
        for (const auto& field : options.keys) {
            auto& key = keys.emplace_back();
            key.ref = filter.sort_ref;
            key.ref.first_col = key.ref.last_col = uint32_t(field.field);
            key.descending = field.descending;
        }
        filter.conditions = keys.data();
        filter.condition_count = uint32_t(keys.size());
    } else {
        fm_filter_column_t column{};
        column.column_offset = uint32_t(edit.column - first.column);
        column.show_button = 1;
        for (size_t i = 0; i < filter.column_count; ++i)
            if (filter.columns[i].column_offset != column.column_offset) columns.push_back(filter.columns[i]);
        if (edit.action == TableAction::Values) {
            column.kind = FM_FILTER_KIND_VALUES;
            for (const auto& [value, selected] : edit.values) {
                if (!selected) continue;
                if (value.empty()) column.filter_blank = 1;
                else values.push_back(value.c_str());
            }
            if (values.empty() && !column.filter_blank) throw std::invalid_argument("Select at least one value.");
            column.values = values.data();
            column.value_count = uint32_t(values.size());
            if (values.size() + column.filter_blank < edit.values.size()) columns.push_back(column);
        } else if (edit.action == TableAction::Compare) {
            if (operand.empty()) throw std::invalid_argument("Enter a comparison value.");
            static constexpr int ops[] = {FM_COMPARISON_OPERATOR_EQUAL, FM_COMPARISON_OPERATOR_NOT_EQUAL,
                FM_COMPARISON_OPERATOR_LESS_THAN, FM_COMPARISON_OPERATOR_LESS_THAN_OR_EQUAL,
                FM_COMPARISON_OPERATOR_GREATER_THAN, FM_COMPARISON_OPERATOR_GREATER_THAN_OR_EQUAL,
                FM_COMPARISON_OPERATOR_EQUAL};
            if (edit.comparison < 0 || size_t(edit.comparison) >= std::size(ops))
                throw std::invalid_argument("Choose a comparison.");
            condition.op = ops[edit.comparison];
            if (edit.comparison == 6) operand = "*" + operand + "*";
            else if (edit.kind != TableEdit::Kind::Text && operand.size() == 10 && operand[4] == '-' && operand[7] == '-') {
                auto date = ParseCellNumber(operand, PresetFormat(NumberFormatCategory::Date), session.date1904);
                if (!date) throw std::invalid_argument("Enter a valid YYYY-MM-DD date.");
                operand = *date;
            }
            condition.value = operand.c_str();
            column.kind = FM_FILTER_KIND_CUSTOM;
            column.conditions = &condition;
            column.condition_count = 1;
            columns.push_back(column);
        }
        filter.columns = columns.data();
        filter.column_count = uint32_t(columns.size());
    }
    bool apply_visibility = !sort;
    for (size_t i = 0; i < filter.column_count; ++i)
        if (filter.columns[i].kind != FM_FILTER_KIND_NONE) apply_visibility = true;
    RequireFormulon(edit.table ? fm_sheet_set_table_auto_filter(book, sheet, *edit.table, &filter)
                               : fm_sheet_set_auto_filter(book, sheet, &filter), "Set AutoFilter");
    if (!apply_visibility) return;
    RequireFormulon(edit.table ? fm_sheet_apply_table_auto_filter(book, sheet, *edit.table)
                               : fm_sheet_apply_auto_filter(book, sheet), "Apply AutoFilter");
}
} // namespace

std::optional<TableEdit> TableSortTarget(const SpreadsheetSession& session, size_t sheet, CellRange selection) {
    if (!session.LoadedWorkbook()) return {};
    const auto* book = session.Native().Get();
    size_t count = 0;
    RequireFormulon(fm_sheet_get_table_count(book, sheet, &count), "Count tables");
    for (size_t i = 0; i < count; ++i) {
        const auto info = Table(book, sheet, i);
        const auto range = RangeOf(info.range);
        if (!range.Intersection(selection)) continue;
        if (!range.Contains(selection)) throw std::invalid_argument("Select cells within a single table to sort.");
        TableEdit edit;
        edit.table = i;
        edit.headers = info.header_row_count;
        edit.action = TableAction::Ascending;
        auto last = range.Last();
        if (info.totals_row_count && last.row > range.First().row) --last.row;
        edit.range = CellRange(range.First(), last);
        return edit;
    }
    return {};
}

TableEdit ReadTableEdit(const SpreadsheetSession& session, size_t sheet, CellRange selection, CellAddress active, bool filter) {
    auto* book = session.Native().Get();
    const auto& view = session.At(sheet);
    TableEdit edit;
    edit.range = selection;
    edit.column = active.column;
    size_t count = 0;
    RequireFormulon(fm_sheet_get_table_count(book, sheet, &count), "Count tables");
    for (size_t i = 0; i < count; ++i) {
        const auto info = Table(book, sheet, i);
        if (!RangeOf(info.range).Contains(active)) continue;
        edit.table = i;
        edit.name = info.name;
        edit.range = RangeOf(info.range);
        edit.headers = info.header_row_count;
        edit.totals = info.totals_row_count;
        edit.style = info.style_name ? info.style_name : "";
        edit.stripes = info.show_row_stripes;
        edit.first_column = info.show_first_column;
        edit.last_column = info.show_last_column;
        edit.column_stripes = info.show_column_stripes;
        edit.formula = Formula(book, sheet, i, active.column - info.range.first_col);
        break;
    }
    if (!filter) {
        if (!edit.table) {
            int32_t present = 0;
            size_t s, t;
            for (size_t n = 1; ; ++n) {
                edit.name = "Table" + std::to_string(n);
                RequireFormulon(fm_workbook_get_table_index(book, edit.name.c_str(), &present, &s, &t), "Find table name");
                if (!present) break;
            }
        }
        return edit;
    }
    if (!view.filter_buttons.count(active)) throw std::invalid_argument("Select a header with a filter button.");
    edit.filtered = view.filter_buttons.at(active);
    edit.action = TableAction::Values;
    const auto rect = Filter(book, sheet, edit.table).range;
    if (edit.table && (!edit.range.Contains(RangeOf(rect)) ||
        (edit.totals && rect.last_row == edit.range.Last().row)))
        throw std::invalid_argument("The filter range extends beyond the table data.");
    edit.range = RangeOf(rect);
    if (!edit.range.Contains(active) || edit.range.Last().row <= active.row || edit.range.Last().row >= Sheet::kMaxRows)
        throw std::invalid_argument("No filterable rows.");
    edit.name = view.TextAt(active);
    // Formulon matches value lists against formatted display strings.
    size_t numeric = 0, dates = 0, strings = 0;
    for (size_t row = active.row + 1; row <= edit.range.Last().row; ++row) {
        const char* text = nullptr;
        int32_t status = 0;
        RequireFormulon(fm_sheet_get_display_text(book, sheet, uint32_t(row), uint32_t(active.column), &text, &status),
            "Read filter value");
        const std::string label = text ? text : "";
        edit.values.emplace(label, true);
        if (label.empty()) continue;
        const auto& cell = view.CellAt({row, active.column});
        if (const auto value = CellNumericValue(cell, session.date1904)) {
            edit.numbers.emplace(label, *value);
            if (FormatCategory(cell.format) == NumberFormatCategory::Date || cell.kind == Cell::Kind::Date) ++dates;
            else ++numeric;
        } else ++strings;
    }
    if (dates > strings && dates >= numeric) edit.kind = TableEdit::Kind::Date;
    else if (numeric > strings) edit.kind = TableEdit::Kind::Number;
    const auto native = Filter(book, sheet, edit.table);
    for (size_t i = 0; i < native.column_count; ++i) {
        const auto& col = native.columns[i];
        if (col.column_offset != active.column - native.range.first_col) continue;
        if (col.kind == FM_FILTER_KIND_CUSTOM && col.condition_count == 1) {
            const auto condition = col.conditions[0];
            edit.comparison = condition.op - FM_COMPARISON_OPERATOR_EQUAL;
            if (edit.comparison < 0 || edit.comparison > 5) edit.comparison = 0;
            edit.operand = condition.value ? condition.value : "";
        }
        if (col.kind != FM_FILTER_KIND_VALUES) continue;
        for (auto& [value, selected] : edit.values) selected = value.empty() && col.filter_blank;
        for (size_t j = 0; j < col.value_count; ++j) edit.values[col.values[j]] = true;
    }
    return edit;
}

void SpreadsheetSession::SwapNativeSnapshot(std::vector<uint8_t>& snapshot, bool capture) {
    auto replacement = std::make_shared<FormulonWorkbook>(snapshot);
    auto previous = capture ? SaveXlsx() : std::vector<uint8_t>{};
    native_.swap(replacement);
    try {
        ReadNative();
    } catch (...) {
        native_.swap(replacement);
        ReadNative();
        throw;
    }
    snapshot.swap(previous);
}

TableChange ApplyTableEdit(SpreadsheetSession& session, size_t sheet, const TableEdit& edit) {
    const auto id = session.At(sheet).Id();
    if (!session.CanReplaceCells(id, edit.range)) throw std::invalid_argument("Check locked cells, merges and pivot output.");
    TableChange change{session.SaveXlsx(), session.UntrackedRevision()};
    try {
        if (edit.action == TableAction::Properties) Properties(session.Native().Get(), sheet, edit);
        else UpdateFilter(session, sheet, edit);
        session.ReadNative();
    } catch (...) {
        session.SwapNativeSnapshot(change.snapshot, false);
        throw;
    }
    return change;
}
} // namespace textlt
