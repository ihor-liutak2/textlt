#include "sheet/spreadsheet_session.hpp"

#include <algorithm>
#include <atomic>

namespace textlt {

size_t SheetAxisRange::Limit() const {
    return axis == SheetAxis::Row ? Sheet::kMaxRows : Sheet::kMaxColumns;
}

CellRange SheetAxisRange::Cells() const {
    const CellAddress bottom_right{Sheet::kMaxRows - 1, Sheet::kMaxColumns - 1};
    return {Offset({}, first), Offset(bottom_right, first + count - 1)};
}

CellAddress SheetAxisRange::Offset(CellAddress address, size_t position) const {
    if (axis == SheetAxis::Row) address.row = position;
    else address.column = position;
    return address;
}

SheetCells Sheet::CopyAxisCells(SheetAxisRange range) const {
    SheetCells copied;
    auto cell = range.axis == SheetAxis::Row ? cells_.lower_bound({range.first, 0}) : cells_.begin();
    for (; cell != cells_.end(); ++cell) {
        const auto position = range.Position(cell->first);
        if (position >= range.first + range.count && range.axis == SheetAxis::Row) break;
        if (position >= range.first && position < range.first + range.count) {
            copied.emplace(range.Offset(cell->first, position - range.first), cell->second);
        }
    }
    return copied;
}

SheetCells Sheet::CellsIn(const CellRange& range) const {
    SheetCells result;
    for (auto cell = cells_.lower_bound(range.First()); cell != cells_.end() && cell->first.row <= range.Last().row; ++cell) {
        if (range.Contains(cell->first)) result.insert(*cell);
    }
    return result;
}

void Sheet::ReplaceCells(const CellRange& range, const SheetCells& cells) {
    auto cell = cells_.lower_bound(range.First());
    while (cell != cells_.end() && cell->first.row <= range.Last().row) {
        if (range.Contains(cell->first)) cell = cells_.erase(cell);
        else ++cell;
    }
    cells_.insert(cells.begin(), cells.end());
    UpdateCellExtents();
    dirty = true;
}

void Sheet::ReplaceAxisCells(SheetAxisRange range, const SheetCells& cells) {
    SheetCells destination;
    for (const auto& [address, cell] : cells) {
        destination.emplace(range.Offset(address, range.first + range.Position(address)), cell);
    }
    ReplaceCells(range.Cells(), destination);
}

void Sheet::ShiftAxis(SheetAxisRange range, SheetAxisEdit edit) {
    const bool insert = edit == SheetAxisEdit::Insert;
    const auto end = range.first + range.count;
    const auto removed = [&](size_t position) { return !insert && position >= range.first && position < end; };
    const auto shifted = [&](size_t position) {
        if (position < range.first) return position;
        return insert ? position + range.count : position - range.count;
    };
    SheetCells updated;
    for (auto& [address, cell] : cells_) {
        const auto position = range.Position(address);
        if (!removed(position)) updated.emplace(range.Offset(address, shifted(position)), std::move(cell));
    }
    cells_.swap(updated);
    for (auto& merged : merged_ranges_) {
        const auto first = range.Position(merged.First());
        if (first >= range.first) {
            merged = {range.Offset(merged.First(), shifted(first)),
                range.Offset(merged.Last(), shifted(range.Position(merged.Last())))};
        }
    }

    auto& sizes = range.axis == SheetAxis::Row ? row_heights : column_widths;
    const auto overrides = sizes.Overrides();
    for (const auto& [position, value] : overrides) {
        if (position >= range.first) sizes.ClearFileSize(position);
    }
    for (const auto& [position, value] : overrides) {
        if (position >= range.first && !removed(position)) sizes.SetFileSize(shifted(position), value);
    }
    UpdateCellExtents();
    static std::atomic<uint64_t> next_axis_revision{1};
    axis_revision_ = next_axis_revision.fetch_add(1, std::memory_order_relaxed);
    dirty = true;
}

void Sheet::UpdateCellExtents() {
    row_count_ = 0;
    column_count_ = 0;
    for (const auto& [address, cell] : cells_) {
        row_count_ = std::max(row_count_, address.row + 1);
        column_count_ = std::max(column_count_, address.column + 1);
    }
    for (const auto& range : merged_ranges_) {
        row_count_ = std::max(row_count_, range.Last().row + 1);
        column_count_ = std::max(column_count_, range.Last().column + 1);
    }
}

bool Sheet::RestoreAxisSnapshot(const Sheet& expected, const Sheet& replacement,
    const std::vector<SheetEditScope>& edits) {
    for (const auto& edit : edits) {
        if (const auto* rectangle = std::get_if<CellRange>(&edit)) {
            if (CellsIn(*rectangle) != expected.CellsIn(*rectangle)) return false;
            continue;
        }
        const auto range = std::get<SheetAxisShift>(edit).range;
        if (axis_revision_ != expected.axis_revision_) return false;
        const auto affected = SheetAxisRange{range.axis, range.first, range.Limit() - range.first}.Cells();
        if (CellsIn(affected) != expected.CellsIn(affected)) return false;
        const auto sizes = [&](const Sheet& sheet) -> const SheetAxisSizes& {
            return range.axis == SheetAxis::Row ? sheet.row_heights : sheet.column_widths;
        };
        const auto& current = sizes(*this).Overrides();
        const auto& original = sizes(expected).Overrides();
        if (sizes(*this).DefaultFileSize() != sizes(expected).DefaultFileSize() ||
            !std::equal(current.lower_bound(range.first), current.end(),
                original.lower_bound(range.first), original.end())) return false;
        const auto merges = [&](const Sheet& sheet) {
            std::vector<std::pair<CellAddress, CellAddress>> result;
            for (const auto& merged : sheet.merged_ranges_) {
                if (merged.Intersection(affected)) result.emplace_back(merged.First(), merged.Last());
            }
            return result;
        };
        if (merges(*this) != merges(expected)) return false;
    }
    for (const auto& edit : edits) {
        if (const auto* rectangle = std::get_if<CellRange>(&edit)) {
            ReplaceCells(*rectangle, replacement.CellsIn(*rectangle));
            continue;
        }
        const auto range = std::get<SheetAxisShift>(edit).range;
        const auto bounds = SheetAxisRange{range.axis, range.first, range.Limit() - range.first}.Cells();
        auto& sizes = range.axis == SheetAxis::Row ? row_heights : column_widths;
        const auto& snapshot = range.axis == SheetAxis::Row ? replacement.row_heights : replacement.column_widths;
        while (!sizes.Overrides().empty() && sizes.Overrides().rbegin()->first >= range.first) {
            sizes.ClearFileSize(sizes.Overrides().rbegin()->first);
        }
        for (auto it = snapshot.Overrides().lower_bound(range.first); it != snapshot.Overrides().end(); ++it) {
            sizes.SetFileSize(it->first, it->second);
        }
        merged_ranges_.erase(std::remove_if(merged_ranges_.begin(), merged_ranges_.end(),
            [&](const auto& merged) { return merged.Intersection(bounds).has_value(); }), merged_ranges_.end());
        for (const auto& merged : replacement.merged_ranges_) {
            if (merged.Intersection(bounds)) merged_ranges_.push_back(merged);
        }
        ReplaceCells(bounds, replacement.CellsIn(bounds));
        axis_revision_ = replacement.axis_revision_;
    }
    return true;
}

bool SpreadsheetSession::CanReplaceCells(uint64_t id, const CellRange& range) const {
    const auto index = FindSheet(id);
    if (!index || range.Last().row >= Sheet::kMaxRows || range.Last().column >= Sheet::kMaxColumns) return false;
    const auto& sheet = At(*index);
    return !sheet.HasLockedCells(range) && !HasPivotOutput(id, range) && !HasOriginalFormula(id, range) &&
        std::none_of(sheet.MergedRanges().begin(), sheet.MergedRanges().end(),
            [&](const auto& merged) { return merged.Intersection(range).has_value(); });
}

bool SpreadsheetSession::CanEditAxis(uint64_t id, SheetAxisRange range, SheetAxisEdit edit) const {
    if (!range.Valid()) return false;
    if (edit == SheetAxisEdit::Replace) return CanReplaceCells(id, range.Cells());
    const auto index = FindSheet(id);
    if (!index) return false;
    const auto& sheet = At(*index);
    if (!CanChangeSheetLayout(id)) return false;
    const auto affected = SheetAxisRange{range.axis, range.first, range.Limit() - range.first}.Cells();
    if (sheet.HasLockedCells(affected) || HasPivotOutput(id, affected) ||
        HasOriginalFormula(id, affected) ||
        std::any_of(sheet.MergedRanges().begin(), sheet.MergedRanges().end(),
            [&](const auto& merged) {
                if (edit == SheetAxisEdit::Insert) {
                    return range.Position(merged.First()) < range.first && range.Position(merged.Last()) >= range.first;
                }
                return merged.Intersection(range.Cells()).has_value();
            })) return false;
    if (std::any_of(pivots.begin(), pivots.end(), [&](const auto& pivot) {
        return pivot.source_sheet == id && pivot.source.Intersection(affected).has_value();
    })) return false;
    if (edit != SheetAxisEdit::Insert) return true;
    const auto& sizes = range.axis == SheetAxis::Row ? sheet.row_heights : sheet.column_widths;
    const auto limit = range.Limit() - range.count;
    return sizes.Extent() <= limit && std::none_of(sheet.Cells().begin(), sheet.Cells().end(),
        [&](const auto& entry) { return range.Position(entry.first) >= limit; }) &&
        std::none_of(sheet.MergedRanges().begin(), sheet.MergedRanges().end(),
            [&](const auto& merged) { return range.Position(merged.Last()) >= limit; });
}

} // namespace textlt
