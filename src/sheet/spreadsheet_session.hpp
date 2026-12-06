#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "sheet/cell_number_format.hpp"

namespace textlt {

struct CellAddress {
    size_t row = 0;
    size_t column = 0;

    bool operator<(const CellAddress& other) const {
        return row < other.row || (row == other.row && column < other.column);
    }
};

struct Cell {
    enum class Kind { Text, Number, Boolean, Error, Date };
    std::string text;
    Kind kind = Kind::Text;
    NumberFormat format{};
};

class SheetAxisSizes {
public:
    SheetAxisSizes(double default_size, int minimum, int maximum, double units_per_step = 1)
        : default_size_(default_size), minimum_(minimum), maximum_(maximum), units_per_step_(units_per_step) {}

    int At(size_t index) const;
    bool Set(size_t index, int size);
    double FileSizeAt(size_t index) const;
    void SetFileSize(size_t index, double size);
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
    bool SetCellFormat(CellAddress address, NumberFormat format, bool date1904);
    void LoadCell(CellAddress address, Cell cell);
    static constexpr size_t kMaxRows = 1'048'576;
    static constexpr size_t kMaxColumns = 16'384;

    size_t RowCount() const { return row_count_; }
    size_t ColumnCount() const { return column_count_; }
    const std::map<CellAddress, Cell>& Cells() const { return cells_; }

    std::string name = "Sheet 1";
    CellAddress cursor;
    // File dimensions are measured in Excel points for rows and character units for columns.
    SheetAxisSizes row_heights{15, 1, 27, 15};
    SheetAxisSizes column_widths{15, 4, 255};
    bool has_default_column_width = true;
    bool dirty = false;

private:
    std::map<CellAddress, Cell> cells_;
    size_t row_count_ = 0;
    size_t column_count_ = 0;
};

class SpreadsheetSession {
public:
    SpreadsheetSession() = default;
    explicit SpreadsheetSession(Sheet sheet);
    explicit SpreadsheetSession(std::vector<Sheet> sheets);

    Sheet& At(size_t index) { return sheets_.at(index); }
    const Sheet& At(size_t index) const { return sheets_.at(index); }
    size_t SheetCount() const { return sheets_.size(); }
    size_t AddSheet();
    void MarkSaved();
    bool date1904 = false;

private:
    std::vector<Sheet> sheets_ = {Sheet{}};
};

struct SpreadsheetViewOptions {
    bool vertical_gridlines = true;
    bool horizontal_gridlines = true;
    bool dotted_gridlines = false;
};

class CsvCodec {
public:
    static Sheet Decode(std::string_view input);
};

} // namespace textlt
