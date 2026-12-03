#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace textlt::unicode {
namespace detail {

struct WordRange {
    std::uint32_t first;
    std::uint32_t last;
};

#include "find_replace/unicode_word_ranges.inc"

} // namespace detail

inline bool IsWordCodepoint(std::uint32_t codepoint) {
    if (codepoint < 0x80) {
        return (codepoint >= 'a' && codepoint <= 'z') ||
            (codepoint >= 'A' && codepoint <= 'Z') ||
            (codepoint >= '0' && codepoint <= '9') || codepoint == '_';
    }
    const auto range = std::lower_bound(std::begin(detail::kWordRanges),
        std::end(detail::kWordRanges), codepoint,
        [](const detail::WordRange& entry, std::uint32_t value) { return entry.last < value; });
    return range != std::end(detail::kWordRanges) && codepoint >= range->first;
}

} // namespace textlt::unicode
