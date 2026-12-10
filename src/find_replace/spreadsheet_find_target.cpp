#include "find_replace/spreadsheet_find_target.hpp"

#include <algorithm>
#include <string_view>
#include <utility>

#include "editor/document_session.hpp"
#include "find_replace/literal_matcher.hpp"
#include "sheet/spreadsheet_component.hpp"

namespace textlt {

SpreadsheetFindTarget::SpreadsheetFindTarget(Provider provider, std::function<void()> focus_editor)
    : provider_(std::move(provider)), focus_editor_(std::move(focus_editor)) {}

bool SpreadsheetFindTarget::IsAvailable() const {
    const auto pane = provider_();
    return pane && pane->BoundDocument();
}

uint64_t SpreadsheetFindTarget::Version() const {
    const auto pane = provider_();
    const auto document = pane ? pane->BoundDocument() : nullptr;
    if (!document) return 0;
    const uint64_t sheet = pane->ActiveSheetId();
    const uint64_t revision = 2 * document->spreadsheet->ContentRevision() + pane->ViewOptions().show_formulas;
    return sheet ^ (revision + 0x9e3779b97f4a7c15ULL + (sheet << 6) + (sheet >> 2));
}

std::vector<FindResult> SpreadsheetFindTarget::Find(const std::string& query, const FindOptions& options,
    size_t limit, size_t& total) {
    total = 0;
    addresses_.clear();
    version_ = Version();
    const auto pane = provider_();
    const auto document = pane ? pane->BoundDocument() : nullptr;
    if (!document || query.empty()) return {};
    const auto& book = *document->spreadsheet;
    const auto index = book.FindSheet(pane->ActiveSheetId());
    if (!index) return {};

    const auto& sheet = book.At(*index);
    const LiteralMatcher matcher(query, options.match_case, options.whole_word);
    std::vector<FindResult> results;
    for (const auto& [address, cell] : sheet.Cells()) {
        if (cell.text.empty() && cell.formula.empty()) continue;
        if (!(sheet.ContentAddress(address) == address)) continue;
        const auto formatted = pane->GridCellValue(cell);
        const std::string_view value = formatted ? *formatted : cell.text;
        const auto matches = matcher.Find(value);
        if (matches.empty()) continue;
        ++total;
        if (results.size() >= limit) continue;

        const auto [start, length] = matches.front();
        const auto previous_break = start == 0 ? value.npos : value.find_last_of("\r\n", start - 1);
        const size_t line_start = previous_break == value.npos ? 0 : previous_break + 1;
        const auto line = value.substr(line_start, value.find_first_of("\r\n", start) - line_start);
        const auto label = SpreadsheetComponent::CellLabel(address);
        results.push_back({label, label, std::string(line), start - line_start,
            std::min(length, line.size() - (start - line_start))});
        addresses_.push_back(address);
    }
    return results;
}

void SpreadsheetFindTarget::Activate(size_t index) {
    if (index >= addresses_.size() || version_ != Version()) return;
    if (const auto pane = provider_(); pane && !pane->SelectSearchCell(addresses_[index])) focus_editor_();
}

bool SpreadsheetFindTarget::ReplaceAt(size_t, const std::string&, std::string& error) {
    error = "Replace is unavailable in worksheets.";
    return false;
}

bool SpreadsheetFindTarget::ReplaceAll(const std::string&, size_t, std::string& error) {
    error = "Replace is unavailable in worksheets.";
    return false;
}

} // namespace textlt
