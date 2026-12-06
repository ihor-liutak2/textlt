#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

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
};

class CsvCodec;
class XlsxCodec;

class Sheet {
public:
    const std::string& TextAt(CellAddress address) const;
    bool SetCell(CellAddress address, std::string text);
    static constexpr size_t kMaxRows = 1'048'576;
    static constexpr size_t kMaxColumns = 16'384;

    size_t RowCount() const { return row_count_; }
    size_t ColumnCount() const { return column_count_; }
    const std::map<CellAddress, Cell>& Cells() const { return cells_; }

    std::string name = "Sheet 1";
    CellAddress cursor;
    bool dirty = false;

private:
    friend class CsvCodec;
    friend class XlsxCodec;

    void SetValue(CellAddress address, Cell cell);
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
