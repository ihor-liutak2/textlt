#pragma once

#include <filesystem>

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

// Reads and writes ordered worksheet names, row heights, column widths, scalar
// cell values, and built-in or custom number formats at their original addresses.
// The workbook date system is preserved. Rich text becomes plain text, and
// formula cells contribute their cached value when available.
// Visual styles beyond number formats, formula expressions, charts, and other
// features outside the worksheet model are omitted.
class XlsxCodec {
public:
    static SpreadsheetSession Read(const std::filesystem::path& path);
    static void Write(const SpreadsheetSession& workbook, const std::filesystem::path& path);
};

} // namespace textlt
