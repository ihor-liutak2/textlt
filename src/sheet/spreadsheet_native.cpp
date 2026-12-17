#include "sheet/spreadsheet_session.hpp"

#include <stdexcept>

#include "c_api/formulon_c.h"
#include "parser/ref_transforms.h"
#include "sheet/formulon_workbook.hpp"
#include "sheet/pivot_calculation.hpp"

#include <algorithm>
#include <limits>
#include <string_view>

namespace textlt {
namespace {

CellRange Range(const fm_cell_rect_t& rect) {
    return {{rect.first_row, rect.first_col}, {rect.last_row, rect.last_col}};
}

uint32_t NativeCellIndex(size_t index) {
    if (index > std::numeric_limits<uint32_t>::max()) {
        throw std::out_of_range("Worksheet cell index exceeds the native API limit.");
    }
    return static_cast<uint32_t>(index);
}

int32_t NativeLocalSheetIndex(size_t index) {
    if (index > static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
        throw std::out_of_range("Worksheet index exceeds the native API limit.");
    }
    return static_cast<int32_t>(index);
}

fm_cell_rect_t Rect(const CellRange& range) {
    return {NativeCellIndex(range.First().row), NativeCellIndex(range.First().column),
        NativeCellIndex(range.Last().row), NativeCellIndex(range.Last().column)};
}

bool SameRange(const CellRange& left, const CellRange& right) {
    return left.First() == right.First() && left.Last() == right.Last();
}

Cell ReadCell(const fm_workbook_t* book, size_t sheet, uint32_t row, uint32_t col,
    const char* formula, const fm_value_t& value) {
    Cell cell;
    if (formula) cell.formula = formula;
    cell.formula_result_blank = formula && value.kind == FM_VALUE_KIND_BLANK;
    switch (value.kind) {
    case FM_VALUE_KIND_TEXT: cell.text = value.u.text; break;
    case FM_VALUE_KIND_NUMBER:
        cell.text = FormatSpreadsheetNumber(value.u.number);
        cell.kind = Cell::Kind::Number;
        break;
    case FM_VALUE_KIND_BOOL:
        cell.text = value.u.boolean ? "TRUE" : "FALSE";
        cell.kind = Cell::Kind::Boolean;
        break;
    case FM_VALUE_KIND_ERROR:
        cell.text = fm_get_error_display_name(value.u.error_code);
        cell.kind = Cell::Kind::Error;
        break;
    default: break;
    }
    fm_effective_style_info_t style{};
    style.struct_size = sizeof(style);
    RequireFormulon(fm_sheet_get_effective_style(book, sheet, row, col, &style), "Read cell style");
    const std::string code = style.number_format ? style.number_format : "";
    fm_cell_xf_t xf{};
    const auto xf_status = fm_workbook_get_cell_xf_at(book, style.xf_index, &xf);
    if (xf_status != FM_STATUS_INDEX_OUT_OF_RANGE) RequireFormulon(xf_status, "Read cell format");
    if (xf.num_fmt_id < 164) cell.format.builtin = xf.num_fmt_id;
    else cell.format.code = code;
    cell.layout.wrap = xf.wrap_text;
    fm_border_t border{};
    const auto border_status = fm_workbook_get_border_at(book, style.border_index, &border);
    if (border_status != FM_STATUS_INDEX_OUT_OF_RANGE) RequireFormulon(border_status, "Read cell borders");
    const fm_border_side_t sides[] = {border.left, border.right, border.top, border.bottom};
    for (size_t side = 0; side < cell.layout.hidden_borders.size(); ++side) {
        cell.layout.hidden_borders[side] = sides[side].style == FM_BORDER_STYLE_NONE &&
            sides[side].color.kind == FM_COLOR_KIND_INDEXED && sides[side].color.indexed == 65;
        if (sides[side].style) cell.layout.borders[side] = {sides[side].style, style.border_argb[side]};
    }
    if (value.kind != FM_VALUE_KIND_PICTURE && (!cell.formula.empty() || !cell.format.IsGeneral())) {
        const char* display = nullptr;
        int32_t status = 0;
        RequireFormulon(fm_sheet_get_display_text(book, sheet, row, col, &display, &status), "Format cell value");
        if (display) cell.display = display;
    }
    return cell;
}

constexpr char kLockedRanges[] = "_textlt_LockedRanges";

void ReadLockedRanges(const fm_workbook_t* book, size_t index, Sheet& sheet) {
    fm_defined_name_t name{};
    name.struct_size = sizeof(name);
    int32_t present = 0;
    RequireFormulon(fm_workbook_get_defined_name(book, kLockedRanges, NativeLocalSheetIndex(index), &present, &name),
        "Read TextLT locked ranges");
    if (!present || !name.hidden || !name.comment) return;
    std::string_view ranges = name.comment;
    while (!ranges.empty()) {
        const auto separator = ranges.find(',');
        if (const auto range = ParsePivotRange(ranges.substr(0, separator))) sheet.SetRangeLocked(*range, true);
        if (separator == ranges.npos) break;
        ranges.remove_prefix(separator + 1);
    }
}

void WriteLockedRanges(FormulonEditBatch& batch, size_t index, const Sheet& sheet, const Sheet& before) {
    const auto& ranges = sheet.LockedRanges();
    const auto& old = before.LockedRanges();
    if (std::equal(ranges.begin(), ranges.end(), old.begin(), old.end(), SameRange)) return;
    if (ranges.empty()) {
        const auto status = fm_workbook_remove_defined_name(batch.Begin(), kLockedRanges, NativeLocalSheetIndex(index));
        if (status != FM_STATUS_NOT_FOUND) RequireFormulon(status, "Clear TextLT locked ranges");
        return;
    }
    std::string list;
    for (const auto& range : ranges) {
        if (!list.empty()) list += ',';
        list += PivotRangeLabel(range);
    }
    const fm_defined_name_t name{sizeof(name), kLockedRanges, "=TRUE", NativeLocalSheetIndex(index), list.c_str(), 1};
    RequireFormulon(fm_workbook_set_defined_name(batch.Begin(), &name), "Write TextLT locked ranges");
}

void ReadFilterButtons(const fm_workbook_t* book, size_t index, Sheet& sheet) {
    size_t count = 0;
    RequireFormulon(fm_sheet_get_table_count(book, index, &count), "Count tables");
    for (size_t i = 0; i <= count; ++i) {
        fm_auto_filter_t filter{sizeof(filter)};
        int32_t present = 0;
        if (i < count) {
            fm_table_info_t table{sizeof(table)};
            if (fm_sheet_get_table_at(book, index, i, &table) || !table.header_row_count) continue;
        }
        const auto status = i == count ? fm_sheet_get_auto_filter(book, index, &present, &filter)
            : fm_sheet_get_table_auto_filter(book, index, i, &present, &filter);
        // Leave unsupported XML untouched and omit controls for it.
        if (status || !present || filter.range.last_col >= Sheet::kMaxColumns) continue;
        for (size_t col = filter.range.first_col; col <= filter.range.last_col; ++col)
            sheet.filter_buttons[{filter.range.first_row, col}] = false;
        for (size_t j = 0; j < filter.column_count; ++j) {
            const auto& column = filter.columns[j];
            CellAddress pos{filter.range.first_row, filter.range.first_col + column.column_offset};
            if (column.hidden_button || !column.show_button) sheet.filter_buttons.erase(pos);
            else if (pos.column <= filter.range.last_col) sheet.filter_buttons[pos] = column.kind != FM_FILTER_KIND_NONE;
        }
    }
}

void ReadGeometry(const fm_workbook_t* book, size_t index, Sheet& sheet) {
    fm_sheet_format_defaults_t defaults{};
    defaults.struct_size = sizeof(defaults);
    RequireFormulon(fm_sheet_get_format_defaults(book, index, &defaults), "Read worksheet dimensions");
    sheet.row_heights.SetDefaultFileSize(defaults.effective_visible_row_height_pt);
    sheet.column_widths.SetDefaultFileSize(defaults.effective_default_column_width_chars);
    sheet.has_default_column_width = defaults.has_default_column_width_chars;
    size_t count = 0;
    RequireFormulon(fm_sheet_get_row_layout_count(book, index, &count), "Count row sizes");
    for (size_t i = 0; i < count; ++i) {
        fm_row_layout_info_t row{};
        row.struct_size = sizeof(row);
        RequireFormulon(fm_sheet_get_row_layout_at(book, index, i, &row), "Read row height");
        if (row.hidden) sheet.hidden_rows.insert(row.row);
        if (row.has_height_pt) sheet.row_heights.SetFileSize(row.row, row.height_pt);
    }
    RequireFormulon(fm_sheet_get_column_layout_count(book, index, &count), "Count column sizes");
    for (size_t i = 0; i < count; ++i) {
        fm_column_layout_info_t col{};
        col.struct_size = sizeof(col);
        RequireFormulon(fm_sheet_get_column_layout_at(book, index, i, &col), "Read column width");
        if (col.has_width_chars) {
            for (auto column = col.first; column <= col.last; ++column) {
                sheet.column_widths.SetFileSize(column, col.width_chars);
            }
        }
    }
    RequireFormulon(fm_sheet_get_merge_count(book, index, &count), "Count merged ranges");
    for (size_t i = 0; i < count; ++i) {
        fm_cell_rect_t rect{};
        RequireFormulon(fm_sheet_get_merge_at(book, index, i, &rect), "Read merged range");
        sheet.LoadMergedRange(Range(rect));
    }
}

void WriteCellFormat(fm_workbook_t* book, size_t sheet, CellAddress address, const Cell& cell, const Cell& before) {
    fm_cell_format_patch_t patch{};
    patch.struct_size = sizeof(patch);
    std::string number_format;
    if (!(before.format == cell.format)) {
        number_format = cell.format.code;
        if (number_format.empty()) {
            int32_t present = 0;
            const char* builtin = nullptr;
            RequireFormulon(fm_workbook_get_number_format(book, cell.format.builtin, &present, &builtin),
                "Read Excel number format");
            number_format = present && builtin ? builtin : NativeNumberFormatCode(cell.format);
        }
        patch.number_format_op = FM_PATCH_OP_SET;
        patch.number_format = number_format.c_str();
    }
    if (before.layout.wrap != cell.layout.wrap) {
        patch.alignment.wrap_text_op = FM_PATCH_OP_SET;
        patch.alignment.wrap_text = cell.layout.wrap;
    }
    fm_border_side_patch_t* sides[] = {&patch.border.left, &patch.border.right, &patch.border.top, &patch.border.bottom};
    for (size_t side = 0; side < cell.layout.hidden_borders.size(); ++side) {
        const auto border = cell.layout.borders[side];
        if (before.layout.hidden_borders[side] == cell.layout.hidden_borders[side] &&
            before.layout.borders[side] == border) continue;
        sides[side]->style_op = FM_PATCH_OP_SET;
        sides[side]->style = border.style;
        sides[side]->color_op = FM_PATCH_OP_SET;
        if (cell.layout.hidden_borders[side]) {
            sides[side]->color.kind = FM_COLOR_KIND_INDEXED;
            sides[side]->color.indexed = 65;
        } else if (border.style && border.color) {
            sides[side]->color.kind = FM_COLOR_KIND_RGB;
            sides[side]->color.argb = border.color;
        }
    }
    const auto rect = Rect({address, address});
    RequireFormulon(fm_sheet_update_cell_format(book, sheet, &rect, &patch), "Change cell format");
}

void WriteGeometry(FormulonEditBatch& batch, size_t index, const Sheet& sheet, const Sheet& before, bool initialize) {
    if (initialize) {
        fm_sheet_format_defaults_patch_t patch{};
        patch.struct_size = sizeof(patch);
        patch.default_column_width_chars_op = FM_PATCH_OP_SET;
        patch.default_column_width_chars = sheet.column_widths.DefaultFileSize();
        patch.default_row_height_pt_op = FM_PATCH_OP_SET;
        patch.default_row_height_pt = sheet.row_heights.DefaultFileSize();
        RequireFormulon(fm_sheet_update_format_defaults(batch.Begin(), index, &patch), "Set default worksheet dimensions");
    }
    for (const auto& old : before.MergedRanges()) {
        const auto& ranges = sheet.MergedRanges();
        if (std::none_of(ranges.begin(), ranges.end(), [&](const auto& range) { return SameRange(old, range); })) {
            const auto rect = Rect(old);
            RequireFormulon(fm_sheet_remove_merge(batch.Begin(), index, &rect), "Unmerge cells");
        }
    }
    for (const auto& range : sheet.MergedRanges()) {
        const auto& old = before.MergedRanges();
        if (std::none_of(old.begin(), old.end(), [&](const auto& other) { return SameRange(range, other); })) {
            const auto rect = Rect(range);
            RequireFormulon(fm_sheet_add_merge(batch.Begin(), index, &rect, nullptr), "Merge cells");
        }
    }
    const auto sizes = [&](const SheetAxisSizes& next, const SheetAxisSizes& previous, auto set, auto reset) {
        for (const auto& [position, size] : next.Overrides()) {
            const auto old = previous.Overrides().find(position);
            if (old == previous.Overrides().end() || old->second != size) {
                const auto native_position = NativeCellIndex(position);
                RequireFormulon(set(batch.Begin(), index, native_position, native_position, size), "Resize worksheet axis");
            }
        }
        for (const auto& [position, size] : previous.Overrides()) {
            if (!next.Overrides().count(position)) {
                const auto native_position = NativeCellIndex(position);
                RequireFormulon(reset(batch.Begin(), index, native_position, native_position), "Reset worksheet axis size");
            }
        }
    };
    sizes(sheet.row_heights, before.row_heights, fm_sheet_set_row_height, fm_sheet_reset_row_height);
    sizes(sheet.column_widths, before.column_widths, fm_sheet_set_column_width, fm_sheet_reset_column_width);
}

struct CellWrite {
    size_t sheet;
    CellAddress address;
    const Cell* previous;
    bool wrote_value = false;
    bool wrote_format = false;
    std::optional<uint32_t> previous_xf;
};

void UndoCellWrites(FormulonWorkbook& book, const std::vector<CellWrite>& writes) {
    for (auto it = writes.rbegin(); it != writes.rend(); ++it) {
        const auto& [sheet, address, previous, wrote_value, wrote_format, xf] = *it;
        if (wrote_value) book.SetCell(sheet, address, *previous);
        if (wrote_format) {
            const auto status = xf
                ? fm_sheet_set_cell_xf_index(book.Get(), sheet, NativeCellIndex(address.row),
                    NativeCellIndex(address.column), *xf)
                : fm_sheet_reset_cell_xf_index(book.Get(), sheet, NativeCellIndex(address.row),
                    NativeCellIndex(address.column));
            RequireFormulon(status, "Restore previous cell format");
        }
    }
}

void WriteCells(FormulonWorkbook& book, FormulonEditBatch& batch, size_t index, const Sheet& sheet, const Sheet& before,
    std::vector<CellWrite>& writes) {
    const auto write = [&](CellAddress address, const Cell& cell, const Cell& old) {
        const bool changed_value = cell.formula != old.formula ||
            (cell.formula.empty() && (cell.text != old.text || cell.kind != old.kind));
        const bool changed_format = !(cell.format == old.format) || !(cell.layout == old.layout);
        if (!changed_value && !changed_format) return;
        batch.Begin();
        auto& undo = writes.emplace_back(CellWrite{index, address, &old});
        if (changed_format) {
            fm_effective_style_info_t style{};
            style.struct_size = sizeof(style);
            RequireFormulon(fm_sheet_get_effective_style(book.Get(), index, NativeCellIndex(address.row),
                NativeCellIndex(address.column), &style),
                "Read previous cell format");
            if (style.source == FM_EFFECTIVE_STYLE_SOURCE_CELL) undo.previous_xf = style.xf_index;
        }
        if (changed_value) {
            book.SetCell(index, address, cell);
            undo.wrote_value = true;
        }
        if (changed_format) {
            WriteCellFormat(book.Get(), index, address, cell, old);
            undo.wrote_format = true;
        }
    };
    for (const auto& [address, cell] : sheet.Cells()) {
        write(address, cell, before.CellAt(address));
    }
    for (const auto& [address, cell] : before.Cells()) {
        if (!sheet.Cells().count(address)) write(address, {}, cell);
    }
}

} // namespace

bool SpreadsheetSession::NativeAvailable() { return true; }

SpreadsheetSession SpreadsheetSession::LoadXlsx(const std::vector<uint8_t>& bytes) {
    SpreadsheetSession session;
    session.sheets_.clear();
    session.native_ = std::make_shared<FormulonWorkbook>(bytes);
    session.ReadNative();
    return session;
}

std::vector<uint8_t> SpreadsheetSession::SaveXlsx() {
    Synchronize();
    // Formulon honors calcOnSave for dirty manual workbooks. An explicit
    // recalc here would also advance unrelated, clean iterative cycles.
    auto bytes = Native().SaveXlsx();
    if (manual_calculation_ && pending_calculation_) ReadNative();
    return bytes;
}

FormulaResultStatus SpreadsheetSession::ResultStatus(size_t sheet, CellAddress address) const {
    if (!manual_calculation_ || !pending_calculation_) return FormulaResultStatus::Current;
    const auto& cell = At(sheet).CellAt(address);
    if (cell.formula.empty()) return FormulaResultStatus::Current;
    int32_t stale = 0;
    if (fm_sheet_is_cell_stale(Native().Get(), sheet, NativeCellIndex(address.row),
        NativeCellIndex(address.column), &stale) != FM_STATUS_OK || !stale) {
        return FormulaResultStatus::Current;
    }
    return cell.formula_result_blank ? FormulaResultStatus::Missing : FormulaResultStatus::Stale;
}

SpreadsheetSession::Recalculation SpreadsheetSession::Recalculate() {
    auto* book = Native().Get();
    Recalculation result{pending_calculation_};
    RequireFormulon(fm_workbook_recalc(book), "Recalculate workbook");
    ReadNative(&result.changed);

    for (size_t index = 0; index < SheetCount(); ++index) {
        int32_t kind = 0;
        RequireFormulon(fm_sheet_get_kind(book, index, &kind), "Read worksheet type");
        if (kind != FM_SHEET_KIND_WORKSHEET) continue;
        size_t count = 0;
        RequireFormulon(fm_sheet_get_circular_reference_count(book, index, &count), "Check circular references");
        result.circular_cells += count;
    }
    return result;
}

FormulonWorkbook& SpreadsheetSession::Native() {
    if (!native_) throw std::logic_error("The worksheet has no Formulon workbook.");
    return *native_;
}

const FormulonWorkbook& SpreadsheetSession::Native() const {
    if (!native_) throw std::logic_error("The worksheet has no Formulon workbook.");
    return *native_;
}

void SpreadsheetSession::Synchronize() {
    const bool initialize = !native_;
    if (initialize) {
        native_ = std::make_shared<FormulonWorkbook>();
        RequireFormulon(fm_workbook_set_date1904(Native().Get(), date1904), "Set workbook date system");
        RequireFormulon(fm_workbook_rename_sheet(Native().Get(), 0, At(0).name.c_str()), "Name worksheet");
    }
    auto& native = Native();
    auto* book = native.Get();
    const Sheet empty;
    std::vector<const Sheet*> previous;
    previous.reserve(projection_.size() + 1);
    for (const auto& sheet : projection_) previous.push_back(&sheet);
    if (initialize) previous.push_back(&empty);
    std::vector<CellWrite> writes;
    FormulonEditBatch batch(book);

    try {
        for (size_t index = previous.size(); index-- > 0;) {
            if (previous[index] != &empty && !FindSheet(previous[index]->Id())) {
                RequireFormulon(fm_workbook_remove_sheet(batch.Begin(), index), "Remove worksheet");
                previous.erase(previous.begin() + index);
            }
        }
        for (size_t index = 0; index < SheetCount(); ++index) {
            const auto& sheet = At(index);
            const auto found = std::find_if(previous.begin() + index, previous.end(),
                [&](const Sheet* old) { return old->Id() == sheet.Id() || old == &empty; });
            const bool added = found == previous.end();
            if (added) {
                size_t inserted = 0;
                RequireFormulon(fm_workbook_add_sheet(batch.Begin(), sheet.name.c_str(), index, &inserted), "Add worksheet");
                previous.insert(previous.begin() + index, &empty);
            } else if (found != previous.begin() + index) {
                RequireFormulon(fm_workbook_move_sheet(batch.Begin(), found - previous.begin(), index), "Move worksheet");
                std::rotate(previous.begin() + index, found, found + 1);
            }
            const auto& before = *previous[index];
            if (&before != &empty && sheet.name != before.name) {
                RequireFormulon(fm_workbook_rename_sheet(batch.Begin(), index, sheet.name.c_str()), "Rename worksheet");
            }
            int32_t kind = 0;
            RequireFormulon(fm_sheet_get_kind(book, index, &kind), "Read worksheet type");
            if (kind != FM_SHEET_KIND_WORKSHEET) continue;
            WriteGeometry(batch, index, sheet, before, initialize || added);
            WriteCells(native, batch, index, sheet, before, writes);
            WriteLockedRanges(batch, index, sheet, before);
        }
    } catch (...) {
        if (initialize) {
            batch.Finish();
            native_.reset();
        } else {
            try {
                UndoCellWrites(native, writes);
                batch.Finish();
            } catch (...) {
                batch.Finish();
                ReadNative();
                throw;
            }
            ReadNative();
        }
        throw;
    }
    try {
        batch.Finish();
    } catch (const FormulonAppliedEditError&) {
        // The native values were written. Keep the diff baseline in sync
        // without another calculating read or a replay on the next save.
        projection_ = sheets_;
        ++content_revision_;
        throw;
    }
    ReadNative();
}

void SpreadsheetSession::ApplySheetName(size_t index, std::string name,
    const std::vector<std::string*>& saved_formulas) {
    if (!native_) Synchronize();
    std::vector<std::pair<std::string*, std::string>> rewritten;
    if (!saved_formulas.empty()) {
        std::vector<std::string> names;
        names.reserve(SheetCount());
        for (size_t sheet = 0; sheet < SheetCount(); ++sheet) names.push_back(At(sheet).name);
        const formulon::sheet_names::NameList sheet_names(std::move(names));
        const formulon::parser::SheetRenameTransform transform(At(index).name, name, &sheet_names);
        for (auto* formula : saved_formulas) {
            auto result = formulon::parser::rewrite_formula(*formula, transform);
            if (result.changed) rewritten.emplace_back(formula, std::move(result.text));
        }
    }
    FormulonEditBatch batch(Native().Get());
    const auto status = fm_workbook_rename_sheet(batch.Begin(), index, name.c_str());
    if (status == FM_STATUS_ALREADY_EXISTS) throw std::runtime_error("A worksheet with this name already exists.");
    RequireFormulon(status, "Rename worksheet");
    for (auto& [formula, text] : rewritten) *formula = std::move(text);
    // Keep the existing sheet identity when ReadNative matches the renamed sheet.
    At(index).name = std::move(name);
    batch.Finish();
    ReadNative();
}

void SpreadsheetSession::ApplyAxisShift(size_t sheet, SheetAxisShift shift, Sheet replacement, bool replay) {
    Synchronize();
    const auto& range = shift.range;
    const bool insert = shift.edit == SheetAxisEdit::Insert;
    const auto operation = range.axis == SheetAxis::Row
        ? (insert ? fm_sheet_insert_rows : fm_sheet_delete_rows)
        : (insert ? fm_sheet_insert_columns : fm_sheet_delete_columns);
    FormulonEditBatch batch(Native().Get());
    RequireFormulon(operation(batch.Begin(), sheet, NativeCellIndex(range.first),
        NativeCellIndex(range.first + range.count - 1)),
        insert ? "Insert worksheet axis" : "Delete worksheet axis");
    ReadNative();
    auto& shifted = At(sheet);
    // Formulon rewrites references during structural edits. Keep the rewritten formulas
    // while restoring values and layout from the undo snapshot.
    if (!replay) {
        for (const auto& [address, cell] : shifted.Cells()) {
            if (!cell.formula.empty()) replacement.LoadCell(address, cell);
        }
    }
    shifted = std::move(replacement);
    Synchronize();
    batch.Finish();
    ReadNative();
}

void SpreadsheetSession::ReadNative(bool* results_changed) {
    const auto* book = Native().Get();
    size_t count = 0;
    int32_t epoch = 0;
    int32_t mode = 0;
    int32_t pending = 0;
    RequireFormulon(fm_workbook_get_date1904(book, &epoch), "Read workbook date system");
    RequireFormulon(fm_workbook_get_calc_mode(book, &mode), "Read workbook calculation mode");
    if (mode == FM_CALC_MODE_MANUAL) {
        RequireFormulon(fm_workbook_has_dirty_cells(book, &pending), "Read pending workbook calculation");
    }
    RequireFormulon(fm_workbook_get_sheet_count(book, &count), "Count worksheets");
    std::vector<Sheet> sheets;
    sheets.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        Sheet sheet;
        const char* name = nullptr;
        RequireFormulon(fm_workbook_get_sheet_name(book, index, &name), "Read worksheet name");
        sheet.name = name;
        auto old = std::find_if(sheets_.begin(), sheets_.end(), [&](const Sheet& view) { return view.name == sheet.name; });
        if (old != sheets_.end()) {
            sheet.id_ = old->id_;
            sheet.axis_revision_ = old->axis_revision_;
            sheet.cursor = old->cursor;
            sheet.dirty = old->dirty;
        } else {
            sheet.id_ = NextSheetId();
        }
        int32_t kind = 0;
        RequireFormulon(fm_sheet_get_kind(book, index, &kind), "Read worksheet type");
        if (kind == FM_SHEET_KIND_WORKSHEET) {
            ReadGeometry(book, index, sheet);
            ReadFilterButtons(book, index, sheet);
            const bool dirty = sheet.dirty;
            ReadLockedRanges(book, index, sheet);
            sheet.dirty = dirty;
            size_t cells = 0;
            RequireFormulon(fm_sheet_get_cell_count(book, index, &cells), "Count worksheet cells");
            for (size_t i = 0; i < cells; ++i) {
                uint32_t row = 0, col = 0;
                fm_value_t value{};
                const char* formula = nullptr;
                RequireFormulon(fm_sheet_get_cell_at(book, index, i, &row, &col, &formula, &value), "Read worksheet cell");
                const CellAddress address{row, col};
                auto cell = ReadCell(book, index, row, col, formula, value);
                if (results_changed && !*results_changed && old != sheets_.end()) {
                    const auto& previous = old->CellAt(address);
                    *results_changed = cell.text != previous.text || cell.kind != previous.kind ||
                        cell.formula_result_blank != previous.formula_result_blank;
                }
                sheet.LoadCell(address, std::move(cell));
            }
            if (results_changed && old != sheets_.end() && sheet.Cells().size() != old->Cells().size()) {
                *results_changed = true;
            }
        }
        sheets.push_back(std::move(sheet));
    }
    sheets_ = std::move(sheets);
    projection_ = sheets_;
    date1904 = epoch;
    manual_calculation_ = mode == FM_CALC_MODE_MANUAL;
    pending_calculation_ = pending != 0;
    ReadNativePivots();
    ++content_revision_;
}

void SpreadsheetSession::ReadNativePivots() {
    const auto* book = Native().Get();
    std::vector<PivotLocation> reports;
    for (size_t sheet = 0; sheet < SheetCount(); ++sheet) {
        size_t count = 0;
        RequireFormulon(fm_sheet_get_pivot_count(book, sheet, &count), "Count worksheet pivots");
        for (size_t pivot = 0; pivot < count; ++pivot) {
            PivotLocation report;
            const char* name = nullptr;
            RequireFormulon(fm_sheet_get_pivot_name(book, sheet, pivot, &name), "Read pivot name");
            report.name = name;
            report.output_sheet = At(sheet).Id();
            uint32_t cache = 0;
            RequireFormulon(fm_sheet_get_pivot_cache_id(book, sheet, pivot, &cache), "Find pivot cache");
            int32_t present = 0;
            fm_sheet_rect_t source{};
            RequireFormulon(fm_workbook_get_pivot_cache_worksheet_source_range(book, cache, &present, &source),
                "Resolve pivot source");
            if (present) {
                report.source_sheet = At(source.sheet_index).Id();
                report.source = Range(source.rect);
            }
            fm_spill_info_t spill{};
            spill.struct_size = sizeof(spill);
            RequireFormulon(fm_sheet_get_pivot_spill(book, sheet, pivot, &present, &spill), "Read pivot destination");
            if (present) report.output = spill.blocked ? CellRange({spill.anchor.row, spill.anchor.col},
                {spill.anchor.row, spill.anchor.col}) : Range(spill.rect);
            const auto old = std::find_if(pivots.begin(), pivots.end(), [&](const auto& previous) {
                return previous.name == report.name && previous.output_sheet == report.output_sheet;
            });
            if (old != pivots.end()) report.needs_refresh = old->needs_refresh;
            reports.push_back(std::move(report));
        }
    }
    pivots = std::move(reports);
}

} // namespace textlt
