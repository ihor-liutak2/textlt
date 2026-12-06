#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace textlt {

struct CellAddress {
    size_t row = 0;
    size_t column = 0;
};

struct Cell {
    std::string text;
};

class CsvCodec;

class Sheet {
public:
    const std::string& TextAt(CellAddress address) const;
    bool SetCell(CellAddress address, std::string text);
    size_t RowCount() const { return rows.size(); }
    size_t ColumnCount() const { return widest_row_; }

    std::string name = "Sheet 1";
    CellAddress cursor;
    std::filesystem::path csv_path;
    bool dirty = false;

private:
    friend class CsvCodec;

    enum class RecordEnding { None, LF, CRLF, CR };
    std::vector<std::vector<Cell>> rows;
    size_t widest_row_ = 0;
    std::vector<RecordEnding> record_endings_;
    RecordEnding default_ending_ = RecordEnding::LF;
    bool bom_ = false;
};

class SpreadsheetSession {
public:
    SpreadsheetSession() = default;
    explicit SpreadsheetSession(Sheet sheet);

    Sheet& At(size_t index) { return sheets_.at(index); }
    const Sheet& At(size_t index) const { return sheets_.at(index); }
    size_t SheetCount() const { return sheets_.size(); }
    size_t AddSheet();
    bool IsDirty() const;
    size_t FirstDirtySheet() const;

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
    static std::string Encode(const Sheet& sheet);
};

} // namespace textlt
