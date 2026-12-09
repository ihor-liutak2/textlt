#include "sheet/pivot_calculation.hpp"

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "sheet/formulon_pivot.hpp"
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

#ifndef TEXTLT_ENABLE_SHEET_FORMULAS
struct Aggregate {
    size_t count = 0;
    size_t numbers = 0;
    double sum = 0;
    double min = 0;
    double max = 0;
    std::string error;

    void Add(const Cell& value) {
        if (!value.text.empty()) ++count;
        if (value.kind == Cell::Kind::Error && error.empty()) error = value.text;
        const auto number = value.kind == Cell::Kind::Number ? ParseSpreadsheetNumber(value.text) : std::nullopt;
        if (number) {
            min = numbers ? std::min(min, *number) : *number;
            max = numbers ? std::max(max, *number) : *number;
            sum += *number;
            ++numbers;
        }
    }

    Cell Value(PivotSummary summary) const {
        if (summary != PivotSummary::Count && !error.empty()) return {error, Cell::Kind::Error};
        double value = 0;
        switch (summary) {
        case PivotSummary::Count: value = static_cast<double>(count); break;
        case PivotSummary::Sum: value = sum; break;
        case PivotSummary::Average:
            if (!numbers) return {"#DIV/0!", Cell::Kind::Error};
            value = sum / static_cast<double>(numbers);
            break;
        case PivotSummary::Min: value = min; break;
        case PivotSummary::Max: value = max; break;
        default: throw std::runtime_error("This pivot summary requires Formulon.");
        }
        if (!std::isfinite(value)) return {"#NUM!", Cell::Kind::Error};
        return {FormatSpreadsheetNumber(value), Cell::Kind::Number};
    }
};

#endif

Cell Label(const Cell& cell) {
    return cell.text.empty() ? Cell{"(blank)"} : cell;
}

} // namespace

size_t PivotSummaryCount() {
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
    return static_cast<size_t>(PivotSummary::End);
#else
    return static_cast<size_t>(PivotSummary::Product);
#endif
}

const char* PivotSummaryLabel(PivotSummary summary) {
    constexpr const char* labels[] = {"Sum", "Count", "Average", "Min", "Max", "Product",
        "Count Numbers", "StdDev", "StdDevP", "Var", "VarP"};
    return labels[static_cast<size_t>(summary)];
}

const char* PivotSummaryXml(PivotSummary summary) {
    constexpr const char* names[] = {"sum", "count", "average", "min", "max", "product",
        "countNums", "stdDev", "stdDevP", "var", "varP"};
    return names[static_cast<size_t>(summary)];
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

std::optional<size_t> FindPivotFilterItem(const std::vector<Cell>& items, const Cell& filter) {
    const auto key = ItemKey(filter);
    const auto found = std::find_if(items.begin(), items.end(), [&](const Cell& cell) {
        return ItemKey(cell) == key;
    });
    if (found == items.end()) return {};
    return static_cast<size_t>(std::distance(items.begin(), found));
}

PivotResult CalculatePivot(const Sheet& sheet, const CellRange& source, const PivotFields& fields) {
    constexpr size_t max_source_cells = 500'000;
    constexpr size_t max_output_cells = 100'000;
    if (source.First().row == source.Last().row || source.Area() > max_source_cells) {
        throw std::runtime_error("Choose a header row and data within 500,000 source cells.");
    }
    PivotResult result;
    result.headers = PivotHeaders(sheet, source);
    const auto width = result.headers.size();
    const auto valid = [width](std::optional<size_t> field) { return !field || *field < width; };
    if ((!fields.rows && !fields.columns) || !valid(fields.rows) || !valid(fields.columns) ||
        !valid(fields.filter) || fields.values >= width) {
        throw std::runtime_error("Choose a row or column field and a value field.");
    }
    if ((fields.rows && fields.rows == fields.columns) ||
        (fields.filter && (fields.filter == fields.rows || fields.filter == fields.columns))) {
        throw std::runtime_error("Choose different row, column, and filter fields.");
    }
    std::set<std::string> names;
    for (const auto& header : result.headers) {
        auto folded = header;
        for (auto& character : folded) character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        if (header.find_first_not_of(" \t\r\n") == std::string::npos || !names.insert(folded).second) {
            throw std::runtime_error("Excel requires nonempty, unique source headers.");
        }
    }
    result.items.resize(width);
    std::vector<std::map<PivotItemKey, size_t>> lookup(width);
    std::map<size_t, size_t> row_indices;
    std::map<size_t, size_t> column_indices;
#ifndef TEXTLT_ENABLE_SHEET_FORMULAS
    std::map<std::pair<size_t, size_t>, Aggregate> groups;
    std::map<size_t, Aggregate> row_totals;
    std::map<size_t, Aggregate> column_totals;
    Aggregate grand;
#endif
    for (size_t row = source.First().row + 1; row <= source.Last().row; ++row) {
        auto& record = result.records.emplace_back();
        for (size_t field = 0; field < width; ++field) {
            const auto& cell = sheet.CellAt({row, source.First().column + field});
            // Numeric strings stay text in Excel and in the pivot cache.
            auto [item, added] = lookup[field].try_emplace(ItemKey(cell), result.items[field].size());
            if (added) result.items[field].push_back(cell);
            record.push_back(item->second);
        }
        if (fields.filter && fields.filter_item && record[*fields.filter] != *fields.filter_item) continue;
        const size_t row_item = fields.rows ? record[*fields.rows] : 0;
        const size_t col_item = fields.columns ? record[*fields.columns] : 0;
        if (row_indices.try_emplace(row_item, result.row_items.size()).second) result.row_items.push_back(row_item);
        if (column_indices.try_emplace(col_item, result.column_items.size()).second) result.column_items.push_back(col_item);
#ifndef TEXTLT_ENABLE_SHEET_FORMULAS
        const auto& cell = result.items[fields.values][record[fields.values]];
        groups[{row_item, col_item}].Add(cell);
        row_totals[row_item].Add(cell);
        column_totals[col_item].Add(cell);
        grand.Add(cell);
#endif
    }
    if (result.row_items.empty()) throw std::runtime_error("No source rows match the filter.");
    const bool total_column = fields.columns && fields.row_grand_totals;
    const bool total_row = fields.rows && fields.column_grand_totals;
    const auto output_width = 1 + result.column_items.size() + total_column;
    const auto output_height = 1 + static_cast<bool>(fields.columns) + result.row_items.size() +
        total_row + (fields.filter ? 2 : 0);
    if (output_width > Sheet::kMaxColumns || output_width * output_height > max_output_cells) {
        throw std::runtime_error("The pivot results exceed 100,000 cells or Excel's column limit.");
    }
    const auto value_label = std::string(PivotSummaryLabel(fields.summary)) + " of " + result.headers[fields.values];
    if (fields.filter) {
        const Cell filter_name{result.headers[*fields.filter]};
        const auto filter_value = fields.filter_item ? Label(result.items[*fields.filter].at(*fields.filter_item))
            : Cell{"(All)"};
        result.cells.push_back({filter_name, filter_value});
        result.cells.emplace_back();
        result.filter_rows = 2;
    }
    if (fields.columns) {
        result.cells.push_back({{value_label}, {result.headers[*fields.columns]}});
    }
    auto& labels = result.cells.emplace_back();
    labels.push_back({fields.rows ? result.headers[*fields.rows] : value_label});
    for (const auto col : result.column_items) {
        labels.push_back(fields.columns ? Label(result.items[*fields.columns][col]) : Cell{value_label});
    }
    if (total_column) labels.push_back({"Grand Total"});
#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
    for (const auto row : result.row_items) {
        auto& cells = result.cells.emplace_back(output_width);
        cells.front() = fields.rows ? Label(result.items[*fields.rows][row]) : Cell{"Total"};
    }
    if (total_row) {
        auto& totals = result.cells.emplace_back(output_width);
        totals.front() = {"Grand Total"};
    }
    CalculateFormulonPivot(fields, result);
#else
    for (const auto row : result.row_items) {
        auto& cells = result.cells.emplace_back();
        cells.push_back(fields.rows ? Label(result.items[*fields.rows][row]) : Cell{"Total"});
        for (const auto col : result.column_items) {
            const auto found = groups.find({row, col});
            cells.push_back(found == groups.end() ? Cell{} : found->second.Value(fields.summary));
        }
        if (total_column) cells.push_back(row_totals.at(row).Value(fields.summary));
    }
    if (total_row) {
        auto& totals = result.cells.emplace_back();
        totals.push_back({"Grand Total"});
        for (const auto col : result.column_items) totals.push_back(column_totals.at(col).Value(fields.summary));
        if (total_column) totals.push_back(grand.Value(fields.summary));
    }
#endif
    return result;
}

void MaterializePivot(SpreadsheetSession& book, PivotTable& pivot, const PivotResult& result,
    std::optional<size_t> replacing) {
    const auto destination = book.FindSheet(pivot.output_sheet);
    if (!destination) throw std::runtime_error("The destination sheet is missing.");
    const auto first = pivot.output.First();
    size_t width = 0;
    for (const auto& cells : result.cells) width = std::max(width, cells.size());
    if (first.row + result.cells.size() > Sheet::kMaxRows || first.column + width > Sheet::kMaxColumns) {
        throw std::runtime_error("The pivot exceeds Excel's worksheet limits.");
    }
    const CellRange output(first, {first.row + result.cells.size() - 1, first.column + width - 1});
    const auto& sheet = book.At(*destination);
    const auto old = replacing ? std::optional<PivotTable>(book.pivots.at(*replacing)) : std::nullopt;
    const auto is_old = [&](CellAddress address) {
        return old && old->output_sheet == pivot.output_sheet && old->output.Contains(address);
    };
    if ((pivot.source_sheet == pivot.output_sheet && pivot.source.Intersection(output)) ||
        sheet.HasLockedCells(output) ||
        std::any_of(sheet.MergedRanges().begin(), sheet.MergedRanges().end(),
            [&](const auto& merge) { return merge.Intersection(output).has_value(); })) {
        throw std::runtime_error("The pivot overlaps its source, locked cells, or merged cells.");
    }
    for (size_t index = 0; index < book.pivots.size(); ++index) {
        const auto& other = book.pivots[index];
        if ((!replacing || *replacing != index) && other.output_sheet == pivot.output_sheet &&
            other.output.Intersection(output)) throw std::runtime_error("The output overlaps another pivot.");
    }
    if (book.HasOriginalFormula(pivot.output_sheet, output)) {
        throw std::runtime_error("The output overlaps an Excel formula.");
    }
    if (!output.AllOf([&](CellAddress address) { return is_old(address) || sheet.TextAt(address).empty(); })) {
        throw std::runtime_error("Choose a destination with empty cells for the pivot.");
    }
    if (old && old->output.Area() > 500'000) {
        throw std::runtime_error("This pivot's existing output is too large to update in TextLT.");
    }
    if (old) {
        const auto previous = book.FindSheet(old->output_sheet);
        if (previous) {
            auto& previous_sheet = book.At(*previous);
            old->output.ForEach([&](CellAddress address) {
                if (old->output_sheet != pivot.output_sheet || !output.Contains(address)) {
                    previous_sheet.LoadCell(address, {});
                }
            });
            previous_sheet.dirty = true;
        }
    }
    auto& target = book.At(*destination);
    for (size_t row = 0; row < result.cells.size(); ++row) {
        for (size_t col = 0; col < width; ++col) {
            const CellAddress address{first.row + row, first.column + col};
            auto cell = col < result.cells[row].size() ? result.cells[row][col] : Cell{};
            if (is_old(address) && !cell.text.empty()) {
                const auto& previous = target.CellAt(address);
                cell.format = previous.format;
                cell.layout = previous.layout;
            }
            target.LoadCell(address, std::move(cell));
        }
    }
    target.dirty = true;
    target.cursor = first;
    pivot.output = output;
    pivot.modified = true;
    pivot.needs_refresh = false;
    pivot.filter_value.reset();
    if (pivot.fields.filter && pivot.fields.filter_item) {
        pivot.filter_value = result.items[*pivot.fields.filter].at(*pivot.fields.filter_item);
    }
    book.MarkPivotSourceChanged(pivot.output_sheet, pivot.output);
    pivot.cache = std::make_shared<PivotResult>(result);
    if (replacing) book.pivots.at(*replacing) = pivot;
    else book.pivots.push_back(pivot);
}

} // namespace textlt
