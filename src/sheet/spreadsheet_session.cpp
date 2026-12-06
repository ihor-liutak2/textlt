#include "sheet/spreadsheet_session.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <utility>

namespace textlt {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

} // namespace

const std::string& Sheet::TextAt(CellAddress address) const {
    static const std::string empty;
    const auto cell = cells_.find(address);
    return cell == cells_.end() ? empty : cell->second.text;
}

void Sheet::SetValue(CellAddress address, Cell cell) {
    if (address.row >= kMaxRows || address.column >= kMaxColumns) {
        throw std::runtime_error("Cell is outside the Excel worksheet limits.");
    }
    if (cell.text.empty()) {
        cells_.erase(address);
    } else {
        cells_.insert_or_assign(address, std::move(cell));
    }
    row_count_ = std::max(row_count_, address.row + 1);
    column_count_ = std::max(column_count_, address.column + 1);
}

bool Sheet::SetCell(CellAddress address, std::string text) {
    if (TextAt(address) == text) return false;
    SetValue(address, {std::move(text)});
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
        result.SetValue(address, {std::move(field)});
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
