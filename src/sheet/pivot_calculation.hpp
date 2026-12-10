#pragma once

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

size_t PivotSummaryCount();
const char* PivotSummaryLabel(PivotSummary summary);
std::string PivotAddress(CellAddress cell);
std::string PivotRangeLabel(const CellRange& range);
std::optional<CellRange> ParsePivotRange(std::string_view input);
CellRange SuggestPivotRange(const Sheet& sheet, const CellRange& selection);
std::vector<std::string> PivotHeaders(const Sheet& sheet, const CellRange& source);
std::vector<Cell> PivotFilterItems(const Sheet& sheet, const CellRange& source, size_t field);
std::vector<std::vector<Cell>> PreviewPivot(const Sheet& sheet, const CellRange& source, const PivotFields& fields,
    const Cell* filter);

} // namespace textlt
