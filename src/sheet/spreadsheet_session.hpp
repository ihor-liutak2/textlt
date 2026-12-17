#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "sheet/cell_number_format.hpp"
#include "sheet/pivot_table.hpp"

namespace textlt {

struct CellAddress {
    size_t row = 0;
    size_t column = 0;

    bool operator==(const CellAddress& other) const { return row == other.row && column == other.column; }
    bool operator<(const CellAddress& other) const {
        return row < other.row || (row == other.row && column < other.column);
    }
};

enum class CellSide { Left, Right, Top, Bottom };

struct CellBorder {
    int32_t style = 0;
    uint32_t color = 0;

    bool operator==(const CellBorder& other) const { return style == other.style && color == other.color; }
};

struct CellBorderEdit {
    CellSide side;
    CellBorder border;
};

class CellRange {
public:
    CellRange(CellAddress first, CellAddress last);
    CellAddress First() const { return first_; }
    CellAddress Last() const { return last_; }
    bool IsSingleCell() const { return first_ == last_; }
    bool Contains(CellAddress cell) const;
    bool Contains(const CellRange& range) const { return Contains(range.First()) && Contains(range.Last()); }
    uint64_t Area() const;
    CellRange Edge(CellSide side) const;
    std::optional<CellRange> Intersection(const CellRange& other) const;
    void AppendDifference(const CellRange& other, std::vector<CellRange>& result) const;

    template <typename Predicate>
    bool AllOf(Predicate predicate) const {
        for (size_t row = first_.row; row <= last_.row; ++row) {
            for (size_t column = first_.column; column <= last_.column; ++column) {
                if (!predicate(CellAddress{row, column})) return false;
            }
        }
        return true;
    }

    template <typename Action>
    void ForEach(Action action) const {
        AllOf([&](CellAddress cell) { action(cell); return true; });
    }

private:
    CellAddress first_;
    CellAddress last_;
};

enum class SheetAxis { Row, Column };
enum class SheetAxisEdit { Replace, Insert, Delete };

struct SheetSortKey {
    size_t field = 0;
    bool descending = false;
};

struct SheetSortOptions {
    SheetAxis records = SheetAxis::Row;
    bool has_headers = false;
    bool case_sensitive = false;
    std::vector<SheetSortKey> keys;
};

struct SheetSortOrder {
    CellRange range;
    SheetAxis records;
    uint64_t axis_revision;
    // Each sorted position maps to its original position, relative to the range.
    std::vector<size_t> original_positions;
};

struct SheetAxisRange {
    SheetAxis axis;
    size_t first;
    size_t count = 1;

    size_t Limit() const;
    bool Valid() const { return count && first < Limit() && count <= Limit() - first; }
    CellRange Cells() const;
    CellAddress Offset(CellAddress address, size_t position) const;
    size_t Position(CellAddress address) const { return axis == SheetAxis::Row ? address.row : address.column; }
};

struct SheetAxisShift {
    SheetAxisRange range;
    SheetAxisEdit edit;
};

using SheetEditScope = std::variant<CellRange, SheetAxisShift>;

struct CellLayout {
    using HiddenBorders = std::array<bool, 4>;

    bool wrap = false;
    HiddenBorders hidden_borders{};
    std::array<CellBorder, 4> borders{};

    bool operator==(const CellLayout& other) const {
        return wrap == other.wrap && hidden_borders == other.hidden_borders &&
            borders == other.borders;
    }
    bool IsDefault() const { return *this == CellLayout{}; }
    bool Hidden(CellSide side) const { return hidden_borders[static_cast<size_t>(side)]; }
    void SetHidden(CellSide side, bool hidden) { hidden_borders[static_cast<size_t>(side)] = hidden; }
};

struct Cell {
    enum class Kind { Text, Number, Boolean, Error, Date };
    std::string text;
    Kind kind = Kind::Text;
    NumberFormat format{};
    CellLayout layout{};
    std::string formula;
    std::optional<std::string> display;
    bool formula_result_blank = false;

    bool operator==(const Cell& other) const {
        return formula == other.formula && (!formula.empty() || (text == other.text && kind == other.kind)) &&
            format == other.format && layout == other.layout;
    }
};

Cell ParseCellInput(std::string text, const Cell& original, bool date1904);
std::string ShiftCopiedFormula(std::string_view formula, CellAddress source, CellAddress destination);

enum class FormulaResultStatus { Current, Stale, Missing };

using SheetCells = std::map<CellAddress, Cell>;

class SheetAxisSizes {
public:
    SheetAxisSizes(double default_size, int minimum, int maximum, double units_per_step = 1)
        : default_size_(default_size), minimum_(minimum), maximum_(maximum), units_per_step_(units_per_step) {}

    int At(size_t index, std::optional<int> default_size = {}) const;
    bool Set(size_t index, int size, std::optional<int> default_size = {});
    double FileSizeAt(size_t index) const;
    void SetFileSize(size_t index, double size);
    void ClearFileSize(size_t index) { overrides_.erase(index); }
    double DefaultFileSize() const { return default_size_; }
    void SetDefaultFileSize(double size);
    const std::map<size_t, double>& Overrides() const { return overrides_; }
    size_t Extent() const;

private:
    double default_size_;
    int minimum_;
    int maximum_;
    double units_per_step_;
    std::map<size_t, double> overrides_;
};

class Sheet {
public:
    const std::string& TextAt(CellAddress address) const;
    const Cell& CellAt(CellAddress address) const;
    bool SetCell(CellAddress address, std::string text, bool date1904 = false);
    std::optional<bool> ApplyFill(std::vector<std::pair<CellAddress, std::string>> values, bool numeric);
    bool SetCellFormat(CellAddress address, NumberFormat format, bool date1904);
    bool SetCellWrap(CellAddress address, bool wrap);
    bool BorderHidden(CellAddress address, CellSide side) const;
    CellBorder BorderAt(CellAddress address, CellSide side) const;
    bool SetCellBorder(CellAddress address, CellSide side, CellBorder border);
    bool CanEditBorder(CellAddress address, CellSide side) const;
    bool SetCellBorderHidden(CellAddress address, CellSide side, bool hide);
    bool IsLocked(CellAddress address) const;
    bool HasLockedCells(const CellRange& range) const;
    bool IsRangeLocked(const CellRange& range) const;
    bool SetRangeLocked(const CellRange& range, bool locked);
    const std::vector<CellRange>& LockedRanges() const { return locked_ranges_; }
    const CellRange* MergedRangeAt(CellAddress address) const;
    const std::vector<CellRange>& MergedRanges() const { return merged_ranges_; }
    CellAddress ContentAddress(CellAddress address) const;
    bool CanEditCell(CellAddress address) const;
    bool CanMerge(const CellRange& range) const;
    bool HasCoveredValues(const CellRange& range) const;
    bool MergeCells(const CellRange& range, bool discard_covered_values);
    bool UnmergeCells(const CellRange& range);
    bool LoadMergedRange(const CellRange& range);
    void LoadCell(CellAddress address, Cell cell);
    SheetCells CopyAxisCells(SheetAxisRange range) const;
    SheetCells CellsIn(const CellRange& range) const;
    uint64_t AxisRevision() const { return axis_revision_; }
    std::optional<SheetSortOrder> GetSortOrder(const CellRange& data, const SheetSortOptions& options, bool date1904) const;
    bool ApplySortOrder(const SheetSortOrder& order, bool undo, std::string_view table = {});
    void ReplaceCells(const CellRange& range, const SheetCells& cells);
    void ReplaceAxisCells(SheetAxisRange range, const SheetCells& cells);
    void ShiftAxis(SheetAxisRange range, SheetAxisEdit edit);
    bool RestoreAxisSnapshot(const Sheet& expected, const Sheet& replacement,
        const std::vector<SheetEditScope>& edits);
    static constexpr size_t kMaxRows = 1'048'576;
    static constexpr size_t kMaxColumns = 16'384;
    static constexpr int kMaxRowHeight = 27;
    static constexpr int kMinColumnWidth = 4;
    static constexpr int kMaxColumnWidth = 255;

    size_t RowCount() const { return row_count_; }
    size_t ColumnCount() const { return column_count_; }
    const std::map<CellAddress, Cell>& Cells() const { return cells_; }
    void CollectFormulaText(std::vector<std::string*>& formulas);
    uint64_t Id() const { return id_; }

    static constexpr const char* kDefaultName = "Sheet 1";
    std::string name = kDefaultName;
    CellAddress cursor;
    // File dimensions are measured in Excel points for rows and character units for columns.
    std::set<size_t> hidden_rows;
    // Header address -> whether this dropdown has criteria.
    std::map<CellAddress, bool> filter_buttons;
    SheetAxisSizes row_heights{15, 1, kMaxRowHeight, 15};
    SheetAxisSizes column_widths{15, kMinColumnWidth, kMaxColumnWidth};
    bool has_default_column_width = true;
    bool dirty = false;

private:
    friend class SpreadsheetSession;
    void UpdateCellExtents();
    uint64_t id_ = 0;
    uint64_t axis_revision_ = 0;
    std::map<CellAddress, Cell> cells_;
    std::vector<CellRange> locked_ranges_;
    std::vector<CellRange> merged_ranges_;
    size_t row_count_ = 0;
    size_t column_count_ = 0;
};

struct PivotLocation {
    std::string name;
    uint64_t source_sheet = 0;
    CellRange source{{}, {}};
    uint64_t output_sheet = 0;
    CellRange output{{}, {}};
    bool needs_refresh = false;
};

class FormulonWorkbook;

class SpreadsheetSession {
public:
    struct Recalculation {
        bool changed = false;
        size_t circular_cells = 0;
    };

    SpreadsheetSession();
    explicit SpreadsheetSession(Sheet sheet);
    explicit SpreadsheetSession(std::vector<Sheet> sheets);
    SpreadsheetSession(const SpreadsheetSession&) = delete;
    SpreadsheetSession& operator=(const SpreadsheetSession&) = delete;
    SpreadsheetSession(SpreadsheetSession&&) noexcept = default;
    SpreadsheetSession& operator=(SpreadsheetSession&&) noexcept = default;

    Sheet& At(size_t index) { return sheets_.at(index); }
    const Sheet& At(size_t index) const { return sheets_.at(index); }
    size_t SheetCount() const { return sheets_.size(); }
    std::optional<size_t> FindSheet(uint64_t id) const;
    bool CanReplaceCells(uint64_t sheet, const CellRange& range) const;
    bool CanEditAxis(uint64_t sheet, SheetAxisRange range, SheetAxisEdit edit) const;
    bool HasPivotOutput(uint64_t sheet, const CellRange& range) const;
    bool SheetUsedByPivot(uint64_t sheet) const;
    bool CanChangeSheetLayout(uint64_t sheet) const;
    bool CanInsertSheetAt(size_t index) const;
    bool CanMoveSheet(size_t from, size_t to) const;
    bool CanDeleteSheet(size_t index) const;
    bool HasFormula(uint64_t sheet, const CellRange& range) const;
    void MarkPivotSourceChanged(uint64_t sheet, const CellRange& range);
    size_t AddSheet();
    size_t InsertSheet(size_t index);
    size_t InsertSheet(size_t index, Sheet sheet);
    void MoveSheet(size_t from, size_t to);
    bool RenameSheet(uint64_t sheet, std::string name, const std::vector<std::string*>& saved_formulas = {});
    bool DeleteSheet(size_t index);
    uint64_t UntrackedRevision() const { return untracked_revision_; }
    void SwapNativeSnapshot(std::vector<uint8_t>& snapshot, bool capture = true);
    void MarkUntrackedEdit(std::optional<uint64_t> sheet = {});
    void ToggleHistoryEdit(uint64_t sheet, uint64_t edit);
    void ForgetHistoryEdit(uint64_t sheet, uint64_t edit);
    bool HasUnsavedChanges() const;
    uint64_t ContentRevision() const { return content_revision_; }
    void InvalidateVisuals() { ++content_revision_; }
    void MarkSaved();
    bool date1904 = false;
    std::vector<PivotLocation> pivots;
    static bool NativeAvailable();
    static SpreadsheetSession LoadXlsx(const std::vector<uint8_t>& bytes);
    std::vector<uint8_t> SaveXlsx();
    bool IsManualCalculation() const { return manual_calculation_; }
    FormulaResultStatus ResultStatus(size_t sheet, CellAddress address) const;
    Recalculation Recalculate();
    void Synchronize();
    void ApplyAxisShift(size_t sheet, SheetAxisShift shift, Sheet replacement, bool replay);
    void ReadNative() { ReadNative(nullptr); }
    const FormulonWorkbook* LoadedWorkbook() const { return native_.get(); }
    FormulonWorkbook& Native();
    const FormulonWorkbook& Native() const;

private:
    struct SheetSaveState {
        // Each history entry is recorded here while it differs from its state at the last save.
        std::set<uint64_t> changed_edits;
        bool untracked = false;
    };
    std::map<uint64_t, SheetSaveState> sheet_save_state_;
    uint64_t untracked_revision_ = 0;
    bool workbook_changed_outside_history_ = false;
    std::shared_ptr<FormulonWorkbook> native_;
    bool manual_calculation_ = false;
    bool pending_calculation_ = false;
    uint64_t content_revision_ = 0;
    std::vector<Sheet> projection_;
    void ApplySheetName(size_t index, std::string name, const std::vector<std::string*>& saved_formulas);
    void ReadNative(bool* results_changed);
    void ReadNativePivots();
    static uint64_t NextSheetId();
    std::vector<Sheet> sheets_;
};

struct SpreadsheetViewOptions {
    bool vertical_gridlines = true;
    bool horizontal_gridlines = true;
    bool dotted_gridlines = false;
    bool show_row_headers = true;
    bool show_column_headers = true;
    bool show_formulas = false;
    std::optional<int> default_column_width;
};

class CsvCodec {
public:
    enum class RowWidth { Compact, Padded };

    static Sheet Decode(std::string_view input);
    static Sheet DecodeClipboardTsv(std::string_view input);
    static bool HasOutdatedResults(const SpreadsheetSession& workbook, size_t sheet);
    static void Write(const Sheet& sheet, std::ostream& output, RowWidth row_width);
};

} // namespace textlt
