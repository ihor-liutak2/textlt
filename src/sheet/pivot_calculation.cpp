#include "sheet/pivot_calculation.hpp"

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "sheet/formulon_workbook.hpp"
#include "c_api/formulon_c.h"
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cctype>
#include <stdexcept>
#include <set>
#include <tuple>

namespace textlt {
namespace {

std::optional<CellAddress> ParseCell(std::string_view input) {
    while (!input.empty() && input.front() == ' ') input.remove_prefix(1);
    while (!input.empty() && input.back() == ' ') input.remove_suffix(1);
    if (!input.empty() && input.front() == '$') input.remove_prefix(1);
    size_t column = 0;
    while (!input.empty()) {
        const int ascii = std::toupper(static_cast<unsigned char>(input.front()));
        if (ascii < 'A' || ascii > 'Z') break;
        column = column * 26 + static_cast<size_t>(ascii - 'A' + 1);
        if (column > Sheet::kMaxColumns) return {};
        input.remove_prefix(1);
    }
    if (!input.empty() && input.front() == '$') input.remove_prefix(1);
    if (!column || input.empty()) return {};
    size_t row = 0;
    const auto end = input.data() + input.size();
    const auto parsed = std::from_chars(input.data(), end, row);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !row || row > Sheet::kMaxRows) return {};
    return CellAddress{row - 1, column - 1};
}

struct PivotItemKey {
    Cell::Kind kind;
    std::optional<double> number;
    std::string_view text;

    bool operator<(const PivotItemKey& other) const {
        return std::tie(kind, number, text) < std::tie(other.kind, other.number, other.text);
    }

    bool operator==(const PivotItemKey& other) const {
        return std::tie(kind, number, text) == std::tie(other.kind, other.number, other.text);
    }
};

PivotItemKey ItemKey(const Cell& cell) {
    const auto number = cell.kind == Cell::Kind::Number ? ParseSpreadsheetNumber(cell.text) : std::nullopt;
    return {cell.kind, number, number ? std::string_view{} : std::string_view(cell.text)};
}

} // namespace

size_t PivotSummaryCount() {
    return static_cast<size_t>(PivotSummary::End);
}

const char* PivotSummaryLabel(PivotSummary summary) {
    constexpr const char* labels[] = {"Sum", "Count", "Average", "Min", "Max", "Product",
        "Count Numbers", "StdDev", "StdDevP", "Var", "VarP"};
    return labels[static_cast<size_t>(summary)];
}

std::string PivotAddress(CellAddress cell) {
    std::string letters;
    for (auto column = cell.column + 1; column; column = (column - 1) / 26) {
        letters.insert(letters.begin(), static_cast<char>('A' + (column - 1) % 26));
    }
    return letters + std::to_string(cell.row + 1);
}

std::string PivotRangeLabel(const CellRange& range) {
    const auto first = PivotAddress(range.First());
    return range.IsSingleCell() ? first : first + ":" + PivotAddress(range.Last());
}

std::optional<CellRange> ParsePivotRange(std::string_view input) {
    const auto separator = input.find(':');
    const auto first = ParseCell(input.substr(0, separator));
    const auto last = separator == input.npos ? first : ParseCell(input.substr(separator + 1));
    if (!first || !last) return {};
    return CellRange(*first, *last);
}

CellRange SuggestPivotRange(const Sheet& sheet, const CellRange& selection) {
    if (!selection.IsSingleCell() || sheet.TextAt(selection.First()).empty()) return selection;
    auto first = selection.First();
    auto last = first;
    while (first.row && !sheet.TextAt({first.row - 1, first.column}).empty()) --first.row;
    while (first.column && !sheet.TextAt({first.row, first.column - 1}).empty()) --first.column;
    while (last.column + 1 < Sheet::kMaxColumns &&
        !sheet.TextAt({first.row, last.column + 1}).empty()) ++last.column;
    while (last.row + 1 < Sheet::kMaxRows) {
        const auto next = sheet.Cells().lower_bound({last.row + 1, first.column});
        if (next == sheet.Cells().end() || next->first.row != last.row + 1 ||
            next->first.column > last.column) break;
        ++last.row;
    }
    return {first, last};
}

std::vector<std::string> PivotHeaders(const Sheet& sheet, const CellRange& source) {
    std::vector<std::string> headers;
    for (size_t column = source.First().column; column <= source.Last().column; ++column) {
        headers.push_back(sheet.TextAt({source.First().row, column}));
    }
    return headers;
}

std::vector<Cell> PivotFilterItems(const Sheet& sheet, const CellRange& source, size_t field) {
    std::set<PivotItemKey> seen;
    std::vector<Cell> result;
    if (field > source.Last().column - source.First().column || source.Area() > 500'000) return result;
    const auto column = source.First().column + field;
    for (size_t row = source.First().row + 1; row <= source.Last().row; ++row) {
        const auto& cell = sheet.CellAt({row, column});
        if (seen.insert(ItemKey(cell)).second) result.push_back(cell);
    }
    return result;
}

std::vector<std::vector<Cell>> PreviewPivot(const Sheet& sheet, const CellRange& range, const PivotFields& fields,
    const Cell* filter) {
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
    if (range.First().row == range.Last().row || range.Area() > 500'000) {
        throw std::runtime_error("Choose a source with a header row and data (up to 500,000 cells).");
    }
    FormulonWorkbook preview;
    auto* book = preview.Get();
    size_t output = 0;
    RequireFormulon(fm_workbook_add_sheet(book, "Preview", 1, &output), "Add pivot preview");
    range.ForEach([&](CellAddress address) {
        auto value = sheet.CellAt(address);
        value.formula.clear();
        if (!value.text.empty()) {
            preview.SetCell(0, {address.row - range.First().row, address.column - range.First().column}, value);
        }
    });
    const CellRange source{{0, 0},
        {range.Last().row - range.First().row, range.Last().column - range.First().column}};
    preview.CreatePivot(0, source, output, {fields.filter ? 3u : 0u, 0}, "Preview", fields,
        {{fields.values, fields.summary}}, filter);
    std::vector<std::vector<Cell>> result;
    const auto anchor_row = fields.filter ? 3u : 0u;
    for (const auto& cell : preview.ReadPivot(output, 0)) {
        if (cell.row < anchor_row || cell.row >= anchor_row + 5 || cell.column >= 5) continue;
        const auto row = cell.row - anchor_row;
        if (result.size() <= row) result.resize(row + 1);
        if (result[row].size() <= cell.column) result[row].resize(cell.column + 1);
        result[row][cell.column].text = cell.number ? FormatSpreadsheetNumber(*cell.number) : cell.text;
    }
    return result;
#else
    (void)sheet;
    (void)range;
    (void)fields;
    (void)filter;
    throw std::runtime_error("Pivot tables require Formulon.");
#endif
}

} // namespace textlt
