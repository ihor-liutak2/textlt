#include "sheet/spreadsheet_session.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace textlt {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

void AppendField(std::string& output, std::string_view field, bool force_quotes) {
    if (!force_quotes && field.find_first_of(",\"\r\n") == std::string_view::npos) {
        output.append(field);
        return;
    }
    output += '"';
    for (char character : field) {
        if (character == '"') output += '"';
        output += character;
    }
    output += '"';
}

} // namespace

const std::string& Sheet::TextAt(CellAddress address) const {
    static const std::string empty;
    if (address.row >= rows.size()) return empty;
    const auto& row = rows[address.row];
    return address.column < row.size() ? row[address.column].text : empty;
}

bool Sheet::SetCell(CellAddress address, std::string text) {
    if (TextAt(address) == text) return false;

    if (address.row >= rows.size()) {
        const bool trailing_ending = !record_endings_.empty() &&
            record_endings_.back() != RecordEnding::None;
        if (!record_endings_.empty() && !trailing_ending) record_endings_.back() = default_ending_;
        rows.resize(address.row + 1, std::vector<Cell>(1));
        record_endings_.resize(address.row + 1, default_ending_);
        if (!trailing_ending) record_endings_.back() = RecordEnding::None;
    }
    auto& row = rows[address.row];
    if (address.column >= row.size()) row.resize(address.column + 1);
    row[address.column].text = std::move(text);
    widest_row_ = std::max(widest_row_, row.size());
    dirty = true;
    return true;
}

SpreadsheetSession::SpreadsheetSession(Sheet sheet) {
    sheets_.front() = std::move(sheet);
}

size_t SpreadsheetSession::AddSheet() {
    Sheet sheet;
    sheet.name = "Sheet " + std::to_string(sheets_.size() + 1);
    sheet.dirty = true;
    sheets_.push_back(std::move(sheet));
    return sheets_.size() - 1;
}

bool SpreadsheetSession::IsDirty() const {
    return FirstDirtySheet() < SheetCount();
}

size_t SpreadsheetSession::FirstDirtySheet() const {
    const auto sheet = std::find_if(sheets_.begin(), sheets_.end(),
        [](const Sheet& candidate) { return candidate.dirty; });
    return static_cast<size_t>(sheet - sheets_.begin());
}

Sheet CsvCodec::Decode(std::string_view input) {
    Sheet result;
    result.bom_ = input.substr(0, kBom.size()) == kBom;
    if (result.bom_) input.remove_prefix(kBom.size());

    enum class State { Start, Bare, Quoted, Closed };
    using Ending = Sheet::RecordEnding;
    State state = State::Start;
    std::vector<Cell> row;
    std::string field;

    auto finish_field = [&] {
        row.push_back({std::move(field)});
        field.clear();
        state = State::Start;
    };
    auto finish_row = [&](Ending ending) {
        finish_field();
        result.widest_row_ = std::max(result.widest_row_, row.size());
        result.rows.push_back(std::move(row));
        row.clear();
        result.record_endings_.push_back(ending);
        if (result.record_endings_.size() == 1 && ending != Ending::None) {
            result.default_ending_ = ending;
        }
    };
    auto fail = [&](const char* reason) {
        throw std::runtime_error("Invalid CSV in record " +
            std::to_string(result.rows.size() + 1) + ", field " +
            std::to_string(row.size() + 1) + ": " + reason);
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
            Ending ending = character == '\r' ? Ending::CR : Ending::LF;
            if (ending == Ending::CR && index + 1 < input.size() && input[index + 1] == '\n') {
                ending = Ending::CRLF;
                ++index;
            }
            finish_row(ending);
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
    if (state != State::Start || !row.empty()) finish_row(Ending::None);
    return result;
}

std::string CsvCodec::Encode(const Sheet& session) {
    using Ending = Sheet::RecordEnding;
    std::string output;
    if (session.bom_) output.append(kBom);
    for (size_t index = 0; index < session.rows.size(); ++index) {
        const auto& row = session.rows[index];
        const Ending ending = session.record_endings_[index];
        for (size_t column = 0; column < row.size(); ++column) {
            if (column != 0) output += ',';
            const auto& text = row[column].text;
            const bool would_join_crlf = index > 0 && ending == Ending::LF &&
                session.record_endings_[index - 1] == Ending::CR;
            const bool isolate_empty_record = row.size() == 1 && text.empty() &&
                (ending == Ending::None || would_join_crlf);
            const bool starts_with_bom = index == 0 && column == 0 &&
                std::string_view(text).substr(0, kBom.size()) == kBom;
            const bool force_quotes = isolate_empty_record || starts_with_bom;
            AppendField(output, text, force_quotes);
        }
        switch (ending) {
            case Ending::LF: output += '\n'; break;
            case Ending::CRLF: output += "\r\n"; break;
            case Ending::CR: output += '\r'; break;
            case Ending::None: break;
        }
    }
    return output;
}

} // namespace textlt
