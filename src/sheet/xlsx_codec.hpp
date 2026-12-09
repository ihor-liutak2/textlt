#pragma once

#include <filesystem>

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

// Reads and writes ordered worksheet names, row heights, column widths, scalar
// cell values, and built-in or custom number formats at their original addresses.
// The workbook date system is preserved. Rich text becomes plain text, and
// formula cells contribute their cached value when available.
// Pivot workbooks also retain their original package and worksheet markup to
// preserve Excel pivot definitions, caches, formulas, and related parts.
class XlsxCodec {
public:
    static SpreadsheetSession Read(const std::filesystem::path& path);
    static void ValidatePreservedWorkbook(const SpreadsheetSession& workbook);
    static SpreadsheetSession AddFormulonPivotValues(const SpreadsheetSession& workbook, size_t index,
        const std::vector<PivotValueField>& fields);
    static std::vector<PivotValueSetting> ReadFormulonPivotValues(const SpreadsheetSession& workbook, size_t index);
    static SpreadsheetSession UpdateFormulonPivotValues(const SpreadsheetSession& workbook, size_t index,
        const std::vector<PivotSummary>& summaries);
    static SpreadsheetSession RefreshFormulonPivot(const SpreadsheetSession& workbook, size_t index);
    static void Write(const SpreadsheetSession& workbook, const std::filesystem::path& path);
};

} // namespace textlt
