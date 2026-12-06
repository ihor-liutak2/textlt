#pragma once

#include <filesystem>

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

// Reads and writes .xlsx with the same workbook model: worksheet names and order,
// and non-empty scalar values at their original cell addresses. Supported values
// are plain text, numbers, booleans, errors, and explicit ISO dates. Text edits
// stay literal, including leading zeroes and equals signs.
// Rich text becomes plain text. Formula cells contribute their cached value
// when available and otherwise stay blank. Style-based dates retain their serial
// number. Formatting, formula expressions, charts, and other Excel features
// outside this model are omitted.
class XlsxCodec {
public:
    static SpreadsheetSession Read(const std::filesystem::path& path);
    static void Write(const SpreadsheetSession& workbook, const std::filesystem::path& path);
};

} // namespace textlt
