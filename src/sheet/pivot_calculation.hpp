#pragma once

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

struct PivotResult {
    std::vector<std::string> headers;
    std::vector<std::vector<Cell>> items;
    std::vector<std::vector<size_t>> records;
    std::vector<size_t> row_items;
    std::vector<size_t> column_items;
    std::vector<std::vector<Cell>> cells;
    size_t filter_rows = 0;
};

size_t PivotSummaryCount();
const char* PivotSummaryLabel(PivotSummary summary);
const char* PivotSummaryXml(PivotSummary summary);
std::string PivotAddress(CellAddress cell);
std::string PivotRangeLabel(const CellRange& range);
std::optional<CellRange> ParsePivotRange(std::string_view input);
CellRange SuggestPivotRange(const Sheet& sheet, const CellRange& selection);
std::vector<std::string> PivotHeaders(const Sheet& sheet, const CellRange& source);
std::vector<Cell> PivotFilterItems(const Sheet& sheet, const CellRange& source, size_t field);
std::optional<size_t> FindPivotFilterItem(const std::vector<Cell>& items, const Cell& filter);
PivotResult CalculatePivot(const Sheet& sheet, const CellRange& source, const PivotFields& fields);
void MaterializePivot(SpreadsheetSession& book, PivotTable& pivot, const PivotResult& result,
    std::optional<size_t> replacing);

} // namespace textlt
