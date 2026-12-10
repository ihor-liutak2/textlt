#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace textlt {

struct Cell;

enum class NumberFormatCategory {
    General, Number, Currency, Accounting, Date, Time, Percentage, Fraction, Scientific, Text, Custom
};

struct NumberFormat {
    unsigned builtin = 0;
    std::string code;

    bool operator==(const NumberFormat& other) const { return builtin == other.builtin && code == other.code; }
    bool operator<(const NumberFormat& other) const;
    bool IsGeneral() const { return builtin == 0 && code.empty(); }
};

std::optional<double> ParseSpreadsheetNumber(std::string_view text);
std::optional<double> CellNumericValue(const Cell& cell, bool date1904);
bool RebaseCellDate(Cell& cell, bool source1904, bool destination1904);
std::string FormatSpreadsheetNumber(double value);
NumberFormatCategory FormatCategory(const NumberFormat& format);
std::string NativeNumberFormatCode(const NumberFormat& format);
NumberFormat PresetFormat(NumberFormatCategory category);
std::optional<std::string> ParseCellNumber(std::string_view text, const NumberFormat& format, bool date1904);
std::optional<std::string> DisplayCellValue(const Cell& cell, bool date1904);

} // namespace textlt
