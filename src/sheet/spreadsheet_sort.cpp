#include "sheet/spreadsheet_session.hpp"
#include "parser/structured_ref_spelling.h"

#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "unicode_case.hpp"

namespace textlt {
namespace {

enum class ValueKind { Number, Text, Boolean, Error };

struct SortValue {
    ValueKind kind = ValueKind::Text;
    double number = 0;
    std::string text;

    auto Order() const { return std::tie(kind, number, text); }
};

SortValue SortValueFor(const Cell& cell, bool case_sensitive, bool date1904) {
    if (const auto number = CellNumericValue(cell, date1904)) return {ValueKind::Number, *number, {}};
    if (cell.kind == Cell::Kind::Boolean) return {ValueKind::Boolean, cell.text == "TRUE" ? 1.0 : 0.0, {}};
    if (cell.kind == Cell::Kind::Error) return {ValueKind::Error, 0, {}};
    return {ValueKind::Text, 0, case_sensitive ? cell.text : unicode::FoldText(cell.text)};
}

} // namespace

std::optional<SheetSortOrder> Sheet::GetSortOrder(const CellRange& data, const SheetSortOptions& options,
    bool date1904) const {
    if (data.Last().row >= kMaxRows || data.Last().column >= kMaxColumns) {
        throw std::invalid_argument("The sort range is outside the worksheet.");
    }
    const SheetAxisRange records{options.records, 0};
    const SheetAxisRange fields{options.records == SheetAxis::Row ? SheetAxis::Column : SheetAxis::Row, 0};
    const size_t first = records.Position(data.First());
    const size_t last = records.Position(data.Last());
    if (first >= last) throw std::invalid_argument("Select at least two rows or columns of data to sort.");

    std::unordered_set<size_t> used_fields;
    for (const auto& key : options.keys) {
        if (key.field < fields.Position(data.First()) || key.field > fields.Position(data.Last()) ||
            !used_fields.insert(key.field).second) {
            throw std::invalid_argument("Choose a different sort field inside the range for each level.");
        }
    }
    if (options.keys.empty()) throw std::invalid_argument("Choose at least one sort field.");

    std::unordered_map<size_t, std::unordered_map<size_t, SortValue>> values;
    for (auto it = cells_.lower_bound(data.First()); it != cells_.end() && it->first.row <= data.Last().row; ++it) {
        const auto& [address, cell] = *it;
        const size_t field = fields.Position(address);
        if (data.Contains(address) && used_fields.count(field) && !cell.text.empty()) {
            values[field].emplace(records.Position(address) - first, SortValueFor(cell, options.case_sensitive, date1904));
        }
    }
    if (values.empty()) return std::nullopt;

    std::vector<size_t> order(last - first + 1);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t left, size_t right) {
        for (const auto& key : options.keys) {
            const auto field = values.find(key.field);
            if (field == values.end()) continue;
            const auto& entries = field->second;
            const auto a = entries.find(left);
            const auto b = entries.find(right);
            if (a == entries.end() && b == entries.end()) continue;
            if (a == entries.end() || b == entries.end()) return a != entries.end();
            const auto left_value = a->second.Order();
            const auto right_value = b->second.Order();
            if (left_value != right_value) return key.descending ? right_value < left_value : left_value < right_value;
        }
        return false;
    });
    if (std::is_sorted(order.begin(), order.end())) return std::nullopt;
    return SheetSortOrder{data, options.records, axis_revision_, std::move(order)};
}

bool Sheet::ApplySortOrder(const SheetSortOrder& order, bool undo, std::string_view table) {
    if (order.axis_revision != axis_revision_) return false;
    const SheetAxisRange records{order.records, 0};
    const size_t first = records.Position(order.range.First());
    auto destinations = order.original_positions;
    if (!undo) {
        for (size_t index = 0; index < destinations.size(); ++index) destinations[order.original_positions[index]] = index;
    }
    SheetCells sorted;
    for (auto it = cells_.lower_bound(order.range.First());
         it != cells_.end() && it->first.row <= order.range.Last().row; ++it) {
        const auto& [address, cell] = *it;
        if (order.range.Contains(address)) {
            const size_t destination = first + destinations[records.Position(address) - first];
            const auto target = records.Offset(address, destination);
            auto moved = cell;
            if (!cell.formula.empty()) {
                if (table.empty()) moved.formula = ShiftCopiedFormula(cell.formula, address, target);
                else {
                    using namespace formulon::parser;
                    const auto bound = bind_structured_refs(cell.formula, table, {});
                    moved.formula = display_structured_refs(ShiftCopiedFormula(bound, address, target), table);
                }
            }
            sorted.emplace(target, std::move(moved));
        }
    }
    ReplaceCells(order.range, sorted);
    return true;
}

} // namespace textlt
