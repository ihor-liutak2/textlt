#include "find_replace/literal_matcher.hpp"

#include "unicode_case.hpp"

namespace textlt {
namespace {

struct WordRange {
    std::uint32_t first;
    std::uint32_t last;
};

#include "find_replace/unicode_word_ranges.inc"

bool IsWordCodepoint(std::uint32_t codepoint) {
    if (codepoint < 0x80) {
        return (codepoint >= 'a' && codepoint <= 'z') ||
            (codepoint >= 'A' && codepoint <= 'Z') ||
            (codepoint >= '0' && codepoint <= '9') || codepoint == '_';
    }
    const auto range = std::lower_bound(std::begin(kWordRanges), std::end(kWordRanges),
        codepoint, [](const WordRange& entry, std::uint32_t value) { return entry.last < value; });
    return range != std::end(kWordRanges) && codepoint >= range->first;
}

bool IsWordAt(std::string_view text, std::size_t index) {
    std::uint32_t codepoint = 0;
    std::size_t length = 0;
    return unicode::DecodeUtf8At(text, index, codepoint, length) && IsWordCodepoint(codepoint);
}

bool IsWordBefore(std::string_view text, std::size_t index) {
    if (index == 0) return false;
    std::size_t before = index - 1;
    while (before > 0 && index - before < 4 &&
        (static_cast<unsigned char>(text[before]) & 0xC0) == 0x80) --before;
    std::uint32_t codepoint = 0;
    std::size_t length = 0;
    return unicode::DecodeUtf8At(text, before, codepoint, length) &&
        length == index - before && IsWordCodepoint(codepoint);
}

void AppendFolded(std::string& output, std::uint32_t codepoint) {
    if (codepoint < 0x80) {
        if (codepoint >= 'A' && codepoint <= 'Z') codepoint += 'a' - 'A';
        output.push_back(static_cast<char>(codepoint));
        return;
    }
    // Unicode 16 default folding from the bundled per-character case tables:
    // lower -> upper -> lower, except dotless i, and Cherokee folds to upper.
    if (codepoint == 0x0131) {
        unicode::AppendUtf8(output, codepoint);
        return;
    }
    if ((codepoint >= 0x13A0 && codepoint <= 0x13FF) ||
        (codepoint >= 0xAB70 && codepoint <= 0xABBF)) {
        if (!unicode::AppendUpper(output, codepoint)) unicode::AppendUtf8(output, codepoint);
        return;
    }
    std::string lower;
    if (!unicode::AppendLower(lower, codepoint)) unicode::AppendUtf8(lower, codepoint);
    std::string upper;
    for (std::size_t pos = 0, length = 0; pos < lower.size(); pos += length) {
        unicode::DecodeUtf8At(lower, pos, codepoint, length);
        if (!unicode::AppendUpper(upper, codepoint)) unicode::AppendUtf8(upper, codepoint);
    }
    for (std::size_t pos = 0, length = 0; pos < upper.size(); pos += length) {
        unicode::DecodeUtf8At(upper, pos, codepoint, length);
        if (!unicode::AppendLower(output, codepoint)) unicode::AppendUtf8(output, codepoint);
    }
}

// A folded offset maps to an original byte only if it is on a source
// character boundary. This prevents replacing half of an expanded character.
std::string Fold(std::string_view text, std::vector<std::size_t>* offsets = nullptr) {
    std::string folded;
    folded.reserve(text.size());
    const bool ascii = std::all_of(text.begin(), text.end(),
        [](unsigned char value) { return value < 0x80; });
    if (ascii) {
        for (unsigned char value : text) AppendFolded(folded, value);
        return folded;
    }
    for (std::size_t pos = 0, length = 0; pos < text.size(); pos += length) {
        std::uint32_t codepoint = 0;
        if (offsets) {
            offsets->resize(folded.size() + 1, std::string_view::npos);
            offsets->back() = pos;
        }
        if (unicode::DecodeUtf8At(text, pos, codepoint, length)) {
            AppendFolded(folded, codepoint);
        } else {
            folded.push_back(text[pos]);
        }
    }
    if (offsets) {
        offsets->resize(folded.size() + 1, std::string_view::npos);
        offsets->back() = text.size();
    }
    return folded;
}

} // namespace

LiteralMatcher::LiteralMatcher(std::string_view query, bool match_case, bool whole_word)
    : needle_(match_case ? std::string(query) : Fold(query)),
      match_case_(match_case), whole_word_(whole_word) {}

std::vector<LiteralMatch> LiteralMatcher::Find(std::string_view text) const {
    std::vector<LiteralMatch> matches;
    if (needle_.empty()) return matches;
    std::vector<std::size_t> offsets;
    const std::string folded = match_case_ ? std::string{} : Fold(text, &offsets);
    const std::string_view searchable = match_case_ ? text : std::string_view(folded);
    for (std::size_t pos = searchable.find(needle_); pos != std::string_view::npos;) {
        const std::size_t end = pos + needle_.size();
        const std::size_t start_byte = offsets.empty() ? pos : offsets[pos];
        const std::size_t end_byte = offsets.empty() ? end : offsets[end];
        if (start_byte != std::string_view::npos && end_byte != std::string_view::npos &&
            (!whole_word_ || (!IsWordBefore(text, start_byte) && !IsWordAt(text, end_byte)))) {
            matches.push_back({start_byte, end_byte - start_byte});
            pos = searchable.find(needle_, end);
        } else {
            pos = searchable.find(needle_, pos + 1);
        }
    }
    return matches;
}

} // namespace textlt
