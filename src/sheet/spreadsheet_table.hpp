#pragma once
#include "sheet/spreadsheet_session.hpp"

namespace textlt {
struct TableChange {
    std::vector<uint8_t> snapshot;
    uint64_t revision;
};
enum class TableAction { Properties, Values, Compare, Clear, Ascending, Descending };
struct TableEdit {
    TableAction action = TableAction::Properties;
    std::optional<size_t> table;
    CellRange range{{}, {}};
    size_t column = 0;
    std::string name, style, formula, operand;
    bool headers = true, totals = false, stripes = true;
    bool first_column = false, last_column = false, column_stripes = false;
    int comparison = 0;
    SheetSortOptions sort;
    enum class Kind { Text, Number, Date } kind = Kind::Text;
    bool filtered = false;
    std::map<std::string, double> numbers;
    std::map<std::string, bool> values;
};
std::optional<TableEdit> TableSortTarget(const SpreadsheetSession&, size_t sheet, CellRange selection);
TableEdit ReadTableEdit(const SpreadsheetSession&, size_t sheet, CellRange selection, CellAddress active, bool filter);
TableChange ApplyTableEdit(SpreadsheetSession&, size_t sheet, const TableEdit&);
}
