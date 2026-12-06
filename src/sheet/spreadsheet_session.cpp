#include "sheet/spreadsheet_session.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace textlt {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

} // namespace

int SheetAxisSizes::At(size_t index) const {
    return static_cast<int>(std::clamp(std::round(FileSizeAt(index) / units_per_step_),
        static_cast<double>(minimum_), static_cast<double>(maximum_)));
}

bool SheetAxisSizes::Set(size_t index, int size) {
    size = std::clamp(size, minimum_, maximum_);
    if (size == At(index)) return false;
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

void Sheet::LoadCell(CellAddress address, Cell cell) {
    if (address.row >= kMaxRows || address.column >= kMaxColumns) {
        throw std::runtime_error("Cell is outside the Excel worksheet limits.");
    }
    if (cell.text.empty() && cell.format.IsGeneral()) {
        cells_.erase(address);
    } else {
        cells_.insert_or_assign(address, std::move(cell));
    }
    row_count_ = std::max(row_count_, address.row + 1);
    column_count_ = std::max(column_count_, address.column + 1);
}

bool Sheet::SetCell(CellAddress address, std::string text, bool date1904) {
    const auto& original = CellAt(address);
    if (original.text == text) return false;
    Cell cell{std::move(text), Cell::Kind::Text, original.format};
    if (!cell.format.IsGeneral() || original.kind == Cell::Kind::Number) {
        if (auto number = ParseCellNumber(cell.text, cell.format, date1904)) {
            cell.kind = Cell::Kind::Number;
            cell.text = std::move(*number);
        }
    }
    LoadCell(address, std::move(cell));
    dirty = true;
    return true;
}

bool Sheet::SetCellFormat(CellAddress address, NumberFormat format, bool date1904) {
    Cell cell = CellAt(address);
    if (cell.format == format) return false;
    cell.format = std::move(format);
    if (cell.kind == Cell::Kind::Text && !cell.format.IsGeneral()) {
        if (auto number = ParseCellNumber(cell.text, cell.format, date1904)) {
            cell.kind = Cell::Kind::Number;
            cell.text = std::move(*number);
        }
    }
    LoadCell(address, std::move(cell));
    dirty = true;
    return true;
}

SpreadsheetSession::SpreadsheetSession(Sheet sheet) {
    sheets_.front() = std::move(sheet);
}

SpreadsheetSession::SpreadsheetSession(std::vector<Sheet> sheets) : sheets_(std::move(sheets)) {
    if (sheets_.empty()) sheets_.emplace_back();
}

size_t SpreadsheetSession::AddSheet() {
    Sheet sheet;
    size_t suffix = sheets_.size();
    do {
        sheet.name = "Sheet " + std::to_string(++suffix);
    } while (std::any_of(sheets_.begin(), sheets_.end(), [&](const Sheet& existing) {
        return std::equal(existing.name.begin(), existing.name.end(), sheet.name.begin(), sheet.name.end(),
            [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); });
    }));
    sheet.dirty = true;
    sheets_.push_back(std::move(sheet));
    return sheets_.size() - 1;
}

void SpreadsheetSession::MarkSaved() {
    for (auto& sheet : sheets_) sheet.dirty = false;
}

Sheet CsvCodec::Decode(std::string_view input) {
    Sheet result;
    if (input.substr(0, kBom.size()) == kBom) input.remove_prefix(kBom.size());

    enum class State { Start, Bare, Quoted, Closed };
    State state = State::Start;
    CellAddress address;
    std::string field;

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
    auto fail = [&](const char* reason) {
        throw std::runtime_error("Invalid CSV in record " +
            std::to_string(address.row + 1) + ", field " +
            std::to_string(address.column + 1) + ": " + reason);
    };

    for (size_t index = 0; index < input.size(); ++index) {
        const char character = input[index];
        if (state == State::Quoted) {
            if (character != '"') {
                field += character;
            } else if (index + 1 < input.size() && input[index + 1] == '"') {
                field += '"';
                ++index;
            } else {
                state = State::Closed;
            }
        } else if (character == ',') {
            finish_field();
        } else if (character == '\r' || character == '\n') {
            if (character == '\r' && index + 1 < input.size() && input[index + 1] == '\n') ++index;
            finish_row();
        } else if (state == State::Closed) {
            fail("unexpected character after closing quote");
        } else if (character == '"') {
            if (state != State::Start) fail("unexpected quote in unquoted field");
            state = State::Quoted;
        } else {
            field += character;
            state = State::Bare;
        }
    }
    if (state == State::Quoted) fail("unterminated quoted field");
    if (state != State::Start || address.column != 0) finish_row();
    return result;
}

} // namespace textlt
