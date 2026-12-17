#include "sheet/spreadsheet_session.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <ostream>
#include <stdexcept>
#include <utility>

#include "unicode_case.hpp"

namespace textlt {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

std::string UpperSheetName(std::string_view name) {
    std::string upper;
    for (size_t offset = 0, length = 1; offset < name.size(); offset += length) {
        uint32_t character;
        if (!unicode::DecodeUtf8At(name, offset, character, length) ||
            !unicode::AppendUpper(upper, character)) {
            upper.append(name.substr(offset, length));
        }
    }
    return upper;
}

std::optional<std::pair<CellAddress, CellSide>> Neighbor(CellAddress address, CellSide side) {
    switch (side) {
        case CellSide::Left:
            if (address.column > 0) return {{{address.row, address.column - 1}, CellSide::Right}};
            break;
        case CellSide::Right:
            if (address.column + 1 < Sheet::kMaxColumns) return {{{address.row, address.column + 1}, CellSide::Left}};
            break;
        case CellSide::Top:
            if (address.row > 0) return {{{address.row - 1, address.column}, CellSide::Bottom}};
            break;
        case CellSide::Bottom:
            if (address.row + 1 < Sheet::kMaxRows) return {{{address.row + 1, address.column}, CellSide::Top}};
            break;
    }
    return std::nullopt;
}

} // namespace

CellRange::CellRange(CellAddress first, CellAddress last)
    : first_{std::min(first.row, last.row), std::min(first.column, last.column)},
      last_{std::max(first.row, last.row), std::max(first.column, last.column)} {}

bool CellRange::Contains(CellAddress cell) const {
    return cell.row >= first_.row && cell.row <= last_.row &&
        cell.column >= first_.column && cell.column <= last_.column;
}

uint64_t CellRange::Area() const {
    return static_cast<uint64_t>(last_.row - first_.row + 1) * (last_.column - first_.column + 1);
}

CellRange CellRange::Edge(CellSide side) const {
    auto first = first_;
    auto last = last_;
    switch (side) {
        case CellSide::Left: last.column = first.column; break;
        case CellSide::Right: first.column = last.column; break;
        case CellSide::Top: last.row = first.row; break;
        case CellSide::Bottom: first.row = last.row; break;
    }
    return {first, last};
}

std::optional<CellRange> CellRange::Intersection(const CellRange& other) const {
    const CellAddress first{std::max(first_.row, other.first_.row), std::max(first_.column, other.first_.column)};
    const CellAddress last{std::min(last_.row, other.last_.row), std::min(last_.column, other.last_.column)};
    if (first.row > last.row || first.column > last.column) return std::nullopt;
    return CellRange(first, last);
}

void CellRange::AppendDifference(const CellRange& other, std::vector<CellRange>& result) const {
    const auto overlap = Intersection(other);
    if (!overlap) {
        result.push_back(*this);
        return;
    }
    const auto first = overlap->First();
    const auto last = overlap->Last();
    if (first_.row < first.row) {
        result.emplace_back(first_, CellAddress{first.row - 1, last_.column});
    }
    if (last.row < last_.row) {
        result.emplace_back(CellAddress{last.row + 1, first_.column}, last_);
    }
    if (first_.column < first.column) {
        result.emplace_back(CellAddress{first.row, first_.column}, CellAddress{last.row, first.column - 1});
    }
    if (last.column < last_.column) {
        result.emplace_back(CellAddress{first.row, last.column + 1}, CellAddress{last.row, last_.column});
    }
}

int SheetAxisSizes::At(size_t index, std::optional<int> default_size) const {
    const auto entry = overrides_.find(index);
    const double size = entry != overrides_.end() ? entry->second / units_per_step_
        : default_size ? *default_size : default_size_ / units_per_step_;
    return static_cast<int>(std::clamp(std::round(size),
        static_cast<double>(minimum_), static_cast<double>(maximum_)));
}

bool SheetAxisSizes::Set(size_t index, int size, std::optional<int> default_size) {
    size = std::clamp(size, minimum_, maximum_);
    if (size == At(index, default_size)) return false;
    SetFileSize(index, size * units_per_step_);
    return true;
}

double SheetAxisSizes::FileSizeAt(size_t index) const {
    const auto size = overrides_.find(index);
    return size == overrides_.end() ? default_size_ : size->second;
}

void SheetAxisSizes::SetFileSize(size_t index, double size) {
    if (!std::isfinite(size) || size <= 0) return;
    overrides_.insert_or_assign(index, size);
}

void SheetAxisSizes::SetDefaultFileSize(double size) {
    if (std::isfinite(size) && size > 0) default_size_ = size;
}

size_t SheetAxisSizes::Extent() const {
    return overrides_.empty() ? 0 : overrides_.rbegin()->first + 1;
}

const Cell& Sheet::CellAt(CellAddress address) const {
    static const Cell empty;
    const auto cell = cells_.find(address);
    return cell == cells_.end() ? empty : cell->second;
}

const std::string& Sheet::TextAt(CellAddress address) const {
    return CellAt(address).text;
}

void Sheet::CollectFormulaText(std::vector<std::string*>& formulas) {
    for (auto& [address, cell] : cells_) {
        if (!cell.formula.empty()) formulas.push_back(&cell.formula);
    }
}

void Sheet::LoadCell(CellAddress address, Cell cell) {
    if (address.row >= kMaxRows || address.column >= kMaxColumns) {
        throw std::runtime_error("Cell is outside the Excel worksheet limits.");
    }
    if (cell.text.empty() && cell.formula.empty() && cell.format.IsGeneral() && cell.layout.IsDefault()) {
        cells_.erase(address);
    } else {
        cells_.insert_or_assign(address, std::move(cell));
    }
    row_count_ = std::max(row_count_, address.row + 1);
    column_count_ = std::max(column_count_, address.column + 1);
}

Cell ParseCellInput(std::string text, const Cell& original, bool date1904) {
    Cell cell{std::move(text), Cell::Kind::Text, original.format, original.layout};
    const bool text_format = FormatCategory(cell.format) == NumberFormatCategory::Text;
    const bool leading_zero = cell.text.size() > 1 && cell.text.front() == '0' &&
        cell.text[1] >= '0' && cell.text[1] <= '9';
    if (SpreadsheetSession::NativeAvailable() && !cell.text.empty() && cell.text.front() == '\'') {
        cell.text.erase(0, 1);
    } else if (SpreadsheetSession::NativeAvailable() && !text_format && cell.text.size() > 1 && cell.text.front() == '=') {
        cell.formula = std::move(cell.text);
    } else if (!cell.format.IsGeneral() || original.kind == Cell::Kind::Number ||
               (SpreadsheetSession::NativeAvailable() && !leading_zero)) {
        if (auto number = ParseCellNumber(cell.text, cell.format, date1904)) {
            cell.kind = Cell::Kind::Number;
            cell.text = std::move(*number);
        } else if (SpreadsheetSession::NativeAvailable() && cell.format.IsGeneral() &&
                   (cell.text == "TRUE" || cell.text == "FALSE")) {
            cell.kind = Cell::Kind::Boolean;
        }
    }
    return cell;
}

bool Sheet::SetCell(CellAddress address, std::string text, bool date1904) {
    if (!CanEditCell(address)) return false;
    address = ContentAddress(address);
    const auto& original = CellAt(address);
    const auto& input = original.formula.empty() ? original.text : original.formula;
    if (input == text) return false;
    LoadCell(address, ParseCellInput(std::move(text), original, date1904));
    dirty = true;
    return true;
}

std::optional<bool> Sheet::ApplyFill(std::vector<std::pair<CellAddress, std::string>> values, bool numeric) {
    std::map<CellAddress, Cell> staged;
    const auto kind = numeric ? Cell::Kind::Number : Cell::Kind::Text;
    for (auto& [address, value] : values) {
        if (address.row >= kMaxRows || address.column >= kMaxColumns || IsLocked(address) ||
            MergedRangeAt(address)) return std::nullopt;
        const auto& original = CellAt(address);
        if (!original.formula.empty() || original.text != value || original.kind != kind) {
            staged.emplace(address, Cell{std::move(value), kind, original.format, original.layout});
        }
    }
    if (staged.empty()) return false;
    for (const auto& entry : staged) {
        const auto address = entry.first;
        cells_.erase(address);
        row_count_ = std::max(row_count_, address.row + 1);
        column_count_ = std::max(column_count_, address.column + 1);
    }
    cells_.merge(staged);
    dirty = true;
    return true;
}

bool Sheet::SetCellFormat(CellAddress address, NumberFormat format, bool date1904) {
    if (IsLocked(address)) return false;
    Cell cell = CellAt(address);
    if (cell.format == format) return false;
    cell.format = std::move(format);
    if (cell.formula.empty() && cell.kind == Cell::Kind::Text && !cell.format.IsGeneral()) {
        if (auto number = ParseCellNumber(cell.text, cell.format, date1904)) {
            cell.kind = Cell::Kind::Number;
            cell.text = std::move(*number);
        }
    }
    LoadCell(address, std::move(cell));
    dirty = true;
    return true;
}

bool Sheet::SetCellWrap(CellAddress address, bool wrap) {
    if (IsLocked(address)) return false;
    Cell cell = CellAt(address);
    if (cell.layout.wrap == wrap) return false;
    cell.layout.wrap = wrap;
    LoadCell(address, std::move(cell));
    dirty = true;
    return true;
}

bool Sheet::BorderHidden(CellAddress address, CellSide side) const {
    const auto neighbor = Neighbor(address, side);
    const auto* merged = MergedRangeAt(address);
    if (merged && neighbor && merged->Contains(neighbor->first)) return true;
    if (CellAt(address).layout.Hidden(side)) return true;
    return neighbor && CellAt(neighbor->first).layout.Hidden(neighbor->second);
}

CellBorder Sheet::BorderAt(CellAddress address, CellSide side) const {
    if (BorderHidden(address, side)) return {};
    const auto border = CellAt(address).layout.borders[static_cast<size_t>(side)];
    if (border.style) return border;
    const auto neighbor = Neighbor(address, side);
    return neighbor ? CellAt(neighbor->first).layout.borders[static_cast<size_t>(neighbor->second)] : CellBorder{};
}

bool Sheet::SetCellBorder(CellAddress address, CellSide side, CellBorder border) {
    if (!CanEditBorder(address, side)) return false;
    bool changed = false;
    if (BorderHidden(address, side)) changed = SetCellBorderHidden(address, side, false);
    Cell cell = CellAt(address);
    auto& edge = cell.layout.borders[static_cast<size_t>(side)];
    if (edge == border) return changed;
    edge = border;
    LoadCell(address, std::move(cell));
    dirty = true;
    return true;
}

bool Sheet::CanEditBorder(CellAddress address, CellSide side) const {
    const auto neighbor = Neighbor(address, side);
    if (neighbor) {
        const auto* merged = MergedRangeAt(address);
        if (merged && merged->Contains(neighbor->first)) return false;
    }
    return CanEditCell(address) && (!neighbor || CanEditCell(neighbor->first));
}

bool Sheet::SetCellBorderHidden(CellAddress address, CellSide side, bool hide) {
    if (BorderHidden(address, side) == hide || !CanEditBorder(address, side)) return false;
    Cell cell = CellAt(address);
    cell.layout.SetHidden(side, hide);
    if (hide) cell.layout.borders[static_cast<size_t>(side)] = {};
    LoadCell(address, std::move(cell));
    // Either cell can restore their shared edge.
    if (!hide) {
        const auto neighbor = Neighbor(address, side);
        if (neighbor && CellAt(neighbor->first).layout.Hidden(neighbor->second)) {
            Cell other = CellAt(neighbor->first);
            other.layout.SetHidden(neighbor->second, false);
            LoadCell(neighbor->first, std::move(other));
        }
    }
    dirty = true;
    return true;
}

bool Sheet::IsLocked(CellAddress address) const {
    return std::any_of(locked_ranges_.begin(), locked_ranges_.end(),
        [&](const CellRange& range) { return range.Contains(address); });
}

bool Sheet::HasLockedCells(const CellRange& range) const {
    return std::any_of(locked_ranges_.begin(), locked_ranges_.end(),
        [&](const CellRange& locked) { return locked.Intersection(range).has_value(); });
}

bool Sheet::IsRangeLocked(const CellRange& range) const {
    uint64_t locked_area = 0;
    for (const auto& locked : locked_ranges_) {
        if (const auto overlap = locked.Intersection(range)) locked_area += overlap->Area();
    }
    return locked_area == range.Area();
}

bool Sheet::SetRangeLocked(const CellRange& range, bool locked) {
    if (range.Last().row >= kMaxRows || range.Last().column >= kMaxColumns) return false;
    if (locked ? IsRangeLocked(range) : !HasLockedCells(range)) return false;
    std::vector<CellRange> ranges;
    for (const auto& existing : locked_ranges_) existing.AppendDifference(range, ranges);
    if (locked) ranges.push_back(range);
    locked_ranges_.swap(ranges);
    dirty = true;
    return true;
}

const CellRange* Sheet::MergedRangeAt(CellAddress address) const {
    const auto range = std::find_if(merged_ranges_.begin(), merged_ranges_.end(),
        [&](const CellRange& merged) { return merged.Contains(address); });
    return range == merged_ranges_.end() ? nullptr : &*range;
}

CellAddress Sheet::ContentAddress(CellAddress address) const {
    if (const auto* merged = MergedRangeAt(address)) return merged->First();
    return address;
}

bool Sheet::CanEditCell(CellAddress address) const {
    if (const auto* merged = MergedRangeAt(address)) return !HasLockedCells(*merged);
    return !IsLocked(address);
}

bool Sheet::CanMerge(const CellRange& range) const {
    return !range.IsSingleCell() && range.Last().row < kMaxRows && range.Last().column < kMaxColumns &&
        !HasLockedCells(range) && std::none_of(merged_ranges_.begin(), merged_ranges_.end(),
            [&](const CellRange& merged) { return merged.Intersection(range).has_value(); });
}

bool Sheet::HasCoveredValues(const CellRange& range) const {
    const auto first = cells_.lower_bound(range.First());
    const auto last = cells_.upper_bound({range.Last().row, kMaxColumns});
    return std::any_of(first, last, [&](const auto& entry) {
        return !(entry.first == range.First()) && range.Contains(entry.first) && !entry.second.text.empty();
    });
}

bool Sheet::MergeCells(const CellRange& range, bool discard_covered_values) {
    if (!CanMerge(range) || (!discard_covered_values && HasCoveredValues(range))) return false;
    if (!LoadMergedRange(range)) return false;
    // Keep covered-cell formatting so it is available after unmerging.
    auto iter = cells_.lower_bound(range.First());
    while (iter != cells_.end() && iter->first.row <= range.Last().row) {
        auto current = iter++;
        if (current->first == range.First() || !range.Contains(current->first)) continue;
        auto& cell = current->second;
        cell.text.clear();
        cell.formula.clear();
        cell.display.reset();
        cell.kind = Cell::Kind::Text;
        if (cell.format.IsGeneral() && cell.layout.IsDefault()) cells_.erase(current);
    }
    dirty = true;
    return true;
}

bool Sheet::UnmergeCells(const CellRange& range) {
    if (HasLockedCells(range)) return false;
    const auto end = std::remove_if(merged_ranges_.begin(), merged_ranges_.end(),
        [&](const CellRange& merged) { return range.Contains(merged); });
    if (end == merged_ranges_.end()) return false;
    merged_ranges_.erase(end, merged_ranges_.end());
    dirty = true;
    return true;
}

bool Sheet::LoadMergedRange(const CellRange& range) {
    if (range.IsSingleCell() || range.Last().row >= kMaxRows || range.Last().column >= kMaxColumns ||
        std::any_of(merged_ranges_.begin(), merged_ranges_.end(),
            [&](const CellRange& merged) { return merged.Intersection(range).has_value(); })) return false;
    merged_ranges_.push_back(range);
    row_count_ = std::max(row_count_, range.Last().row + 1);
    column_count_ = std::max(column_count_, range.Last().column + 1);
    return true;
}

uint64_t SpreadsheetSession::NextSheetId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

SpreadsheetSession::SpreadsheetSession() : SpreadsheetSession(Sheet{}) {}

SpreadsheetSession::SpreadsheetSession(Sheet sheet) {
    sheet.id_ = NextSheetId();
    sheets_.push_back(std::move(sheet));
}

SpreadsheetSession::SpreadsheetSession(std::vector<Sheet> sheets) : sheets_(std::move(sheets)) {
    if (sheets_.empty()) sheets_.emplace_back();
    for (auto& sheet : sheets_) sheet.id_ = NextSheetId();
}

std::optional<size_t> SpreadsheetSession::FindSheet(uint64_t id) const {
    const auto found = std::find_if(sheets_.begin(), sheets_.end(),
        [id](const Sheet& sheet) { return sheet.Id() == id; });
    if (found == sheets_.end()) return std::nullopt;
    return static_cast<size_t>(found - sheets_.begin());
}

bool SpreadsheetSession::HasPivotOutput(uint64_t sheet, const CellRange& range) const {
    return std::any_of(pivots.begin(), pivots.end(), [&](const auto& pivot) {
        return pivot.output_sheet == sheet && pivot.output.Intersection(range);
    });
}

bool SpreadsheetSession::SheetUsedByPivot(uint64_t sheet) const {
    return std::any_of(pivots.begin(), pivots.end(), [sheet](const auto& pivot) {
        return pivot.source_sheet == sheet || pivot.output_sheet == sheet;
    });
}

bool SpreadsheetSession::CanChangeSheetLayout(uint64_t sheet) const {
    return FindSheet(sheet).has_value();
}

bool SpreadsheetSession::CanInsertSheetAt(size_t index) const {
    return index <= sheets_.size();
}

bool SpreadsheetSession::CanMoveSheet(size_t from, size_t to) const {
    return from < sheets_.size() && to < sheets_.size() &&
        CanInsertSheetAt(from) && CanInsertSheetAt(to);
}

bool SpreadsheetSession::CanDeleteSheet(size_t index) const {
    return index < sheets_.size() && sheets_.size() > 1 &&
        CanChangeSheetLayout(sheets_[index].Id()) && !SheetUsedByPivot(sheets_[index].Id());
}

bool SpreadsheetSession::HasFormula(uint64_t sheet, const CellRange& range) const {
    const auto index = FindSheet(sheet);
    if (!index) return false;
    const auto& cells = At(*index).Cells();
    for (auto cell = cells.lower_bound(range.First()); cell != cells.end() && cell->first.row <= range.Last().row; ++cell) {
        if (range.Contains(cell->first) && !cell->second.formula.empty()) return true;
    }
    return false;
}

void SpreadsheetSession::MarkPivotSourceChanged(uint64_t sheet, const CellRange& range) {
    for (auto& pivot : pivots) {
        if (pivot.source_sheet == sheet && pivot.source.Intersection(range)) {
            pivot.needs_refresh = true;
        }
    }
}

size_t SpreadsheetSession::AddSheet() {
    return InsertSheet(sheets_.size());
}

size_t SpreadsheetSession::InsertSheet(size_t index) {
    Sheet sheet;
    sheet.name.clear();
    return InsertSheet(index, std::move(sheet));
}

size_t SpreadsheetSession::InsertSheet(size_t index, Sheet sheet) {
    const auto name_in_use = [&](const std::string& name) {
        const auto upper = UpperSheetName(name);
        return std::any_of(sheets_.begin(), sheets_.end(), [&](const Sheet& existing) {
            return UpperSheetName(existing.name) == upper;
        });
    };
    if (sheet.name.empty() || name_in_use(sheet.name)) {
        size_t suffix = sheets_.size();
        do {
            sheet.name = "Sheet " + std::to_string(++suffix);
        } while (name_in_use(sheet.name));
    }
    index = std::min(index, sheets_.size());
    sheet.id_ = NextSheetId();
    sheet.dirty = true;
    sheets_.insert(sheets_.begin() + index, std::move(sheet));
    MarkUntrackedEdit(sheets_[index].Id());
    return index;
}

void SpreadsheetSession::MoveSheet(size_t from, size_t to) {
    if (!CanMoveSheet(from, to) || from == to) return;
    const auto first = sheets_.begin() + std::min(from, to);
    const auto last = sheets_.begin() + std::max(from, to) + 1;
    std::rotate(first, from < to ? first + 1 : last - 1, last);
    MarkUntrackedEdit();
}

bool SpreadsheetSession::RenameSheet(uint64_t sheet, std::string name, const std::vector<std::string*>& saved_formulas) {
    const auto index = FindSheet(sheet);
    if (!index) throw std::runtime_error("The worksheet is unavailable.");
    if (At(*index).name == name) return false;
    if (name.find_first_not_of(' ') == std::string::npos) {
        throw std::runtime_error("Enter a worksheet name.");
    }
    if (name.find_first_of(":\\/?*[]") != std::string::npos || name.front() == '\'' || name.back() == '\'' ||
        UpperSheetName(name) == "HISTORY") {
        throw std::runtime_error("This name is reserved or contains characters that worksheet names cannot use.");
    }
    size_t units = 0;
    for (size_t offset = 0; offset < name.size();) {
        uint32_t character;
        size_t length;
        if (!unicode::DecodeUtf8At(name, offset, character, length) || character < 32 || character == 127) {
            throw std::runtime_error("The worksheet name contains invalid characters.");
        }
        units += character > 0xFFFF ? 2 : 1;
        if (units > 31) throw std::runtime_error("The worksheet name exceeds Excel's 31-character limit.");
        offset += length;
    }
    if (!NativeAvailable()) {
        const auto upper = UpperSheetName(name);
        for (const auto& other : sheets_) {
            if (other.Id() != sheet && UpperSheetName(other.name) == upper) {
                throw std::runtime_error("A worksheet with this name already exists.");
            }
        }
    }
    ApplySheetName(*index, std::move(name), saved_formulas);
    MarkUntrackedEdit(sheet);
    return true;
}

bool SpreadsheetSession::DeleteSheet(size_t index) {
    if (!CanDeleteSheet(index)) return false;
    sheet_save_state_.erase(sheets_[index].Id());
    sheets_.erase(sheets_.begin() + index);
    MarkUntrackedEdit();
    return true;
}

void SpreadsheetSession::MarkUntrackedEdit(std::optional<uint64_t> sheet) {
    ++untracked_revision_;
    if (!sheet) {
        workbook_changed_outside_history_ = true;
    } else if (const auto index = FindSheet(*sheet)) {
        sheet_save_state_[*sheet].untracked = true;
        At(*index).dirty = true;
    }
}

void SpreadsheetSession::ToggleHistoryEdit(uint64_t sheet, uint64_t edit) {
    const auto index = FindSheet(sheet);
    if (!index) return;
    auto& state = sheet_save_state_[sheet];
    if (!state.changed_edits.erase(edit)) state.changed_edits.insert(edit);
    At(*index).dirty = state.untracked || !state.changed_edits.empty();
}

void SpreadsheetSession::ForgetHistoryEdit(uint64_t sheet, uint64_t edit) {
    const auto state = sheet_save_state_.find(sheet);
    if (state != sheet_save_state_.end() && state->second.changed_edits.erase(edit)) {
        state->second.untracked = true;
    }
}

bool SpreadsheetSession::HasUnsavedChanges() const {
    return workbook_changed_outside_history_ ||
        std::any_of(sheets_.begin(), sheets_.end(), [](const Sheet& sheet) { return sheet.dirty; });
}

void SpreadsheetSession::MarkSaved() {
    workbook_changed_outside_history_ = false;
    sheet_save_state_.clear();
    for (auto& sheet : sheets_) sheet.dirty = false;
}

namespace {

enum class DelimitedFormat { Csv, ClipboardTsv, LiteralTsv };

class DelimitedSyntaxError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

Sheet DecodeDelimited(std::string_view input, DelimitedFormat format) {
    const bool csv = format == DelimitedFormat::Csv;
    const char delimiter = csv ? ',' : '\t';
    Sheet result;
    if (input.substr(0, kBom.size()) == kBom) input.remove_prefix(kBom.size());

    enum class State { Start, Bare, Quoted, Closed };
    State state = State::Start;
    CellAddress address;
    size_t line = 1;
    std::string field;

    auto fail = [&](const std::string& reason) {
        throw DelimitedSyntaxError("Invalid CSV at line " + std::to_string(line) +
            ", record " + std::to_string(address.row + 1) + ", field " +
            std::to_string(address.column + 1) + ": " + reason);
    };
    auto finish_field = [&] {
        result.LoadCell(address, {std::move(field)});
        ++address.column;
        field.clear();
        state = State::Start;
    };
    auto finish_row = [&] {
        finish_field();
        ++address.row;
        address.column = 0;
    };

    for (size_t index = 0; index < input.size(); ++index) {
        if (csv && address.row == Sheet::kMaxRows) {
            fail("worksheet limit of " + std::to_string(Sheet::kMaxRows) + " records exceeded");
        }
        const char character = input[index];
        size_t length = 1;
        if (csv && static_cast<unsigned char>(character) >= 0x80) {
            uint32_t codepoint;
            if (!unicode::DecodeUtf8At(input, index, codepoint, length)) fail("invalid UTF-8");
        }

        if (character == '\r' || character == '\n') {
            if (character == '\r' && index + 1 < input.size() && input[index + 1] == '\n') length = 2;
            if (state == State::Quoted) {
                field.append(input.substr(index, length));
            } else {
                finish_row();
            }
            ++line;
        } else if (state == State::Quoted) {
            if (character != '"') {
                field.append(input.substr(index, length));
            } else if (index + 1 < input.size() && input[index + 1] == '"') {
                field += '"';
                length = 2;
            } else {
                state = State::Closed;
            }
        } else if (character == delimiter) {
            finish_field();
            if (csv && address.column == Sheet::kMaxColumns) {
                fail("worksheet limit of " + std::to_string(Sheet::kMaxColumns) + " fields exceeded");
            }
        } else if (state == State::Closed) {
            fail("unexpected character after closing quote");
        } else if (character == '"' && format != DelimitedFormat::LiteralTsv &&
            (state == State::Start || csv)) {
            if (state != State::Start) fail("unexpected quote in unquoted field");
            state = State::Quoted;
        } else {
            field.append(input.substr(index, length));
            state = State::Bare;
        }
        index += length - 1;
    }
    if (state == State::Quoted) fail("unterminated quoted field");
    if (state != State::Start || address.column != 0) finish_row();
    return result;
}

} // namespace

Sheet CsvCodec::Decode(std::string_view input) {
    return DecodeDelimited(input, DelimitedFormat::Csv);
}

bool CsvCodec::HasOutdatedResults(const SpreadsheetSession& workbook, size_t sheet) {
    const auto& cells = workbook.At(sheet).Cells();
    return std::any_of(cells.begin(), cells.end(), [&](const auto& entry) {
        return !entry.second.formula.empty() &&
            workbook.ResultStatus(sheet, entry.first) != FormulaResultStatus::Current;
    });
}

void CsvCodec::Write(const Sheet& sheet, std::ostream& output, RowWidth row_width) {
    const size_t columns = sheet.ColumnCount();
    if (columns == 0) return;
    const std::string separators(columns - 1, ',');
    const auto& cells = sheet.Cells();
    auto cell = cells.begin();
    const bool pad_rows = row_width == RowWidth::Padded;
    const auto skip_empty = [&] {
        if (!pad_rows) {
            while (cell != cells.end() && cell->second.text.empty() && cell->second.formula.empty()) ++cell;
        }
    };
    skip_empty();
    for (size_t row = 0; row < sheet.RowCount() && output; ++row) {
        size_t column = 0;
        if ((!pad_rows || columns == 1) && (cell == cells.end() || cell->first.row != row)) output << "\"\"";
        for (; cell != cells.end() && cell->first.row == row && output; ++cell, skip_empty()) {
            output.write(separators.data(), cell->first.column - column);
            column = cell->first.column;
            const auto& value = cell->second.text;
            // Quoting an empty single field distinguishes a blank record from an empty file.
            const bool starts_with_bom = row == 0 && column == 0 && value.compare(0, kBom.size(), kBom) == 0;
            if (((columns == 1 || (!pad_rows && column == 0)) && value.empty()) || starts_with_bom ||
                value.find_first_of(",\"\r\n") != std::string::npos) {
                output.put('"');
                for (const char character : value) {
                    if (character == '"') output.put('"');
                    output.put(character);
                }
                output.put('"');
            } else {
                output << value;
            }
        }
        if (pad_rows) output.write(separators.data(), columns - column - 1);
        output << "\r\n";
    }
}

Sheet CsvCodec::DecodeClipboardTsv(std::string_view input) {
    if (input.find_first_of("\t\r\n") != std::string_view::npos) {
        try {
            return DecodeDelimited(input, DelimitedFormat::ClipboardTsv);
        } catch (const DelimitedSyntaxError&) {
            // Clipboard text can include literal quotes at the start of a field.
        }
    }
    return DecodeDelimited(input, DelimitedFormat::LiteralTsv);
}

} // namespace textlt
