#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace textlt::unicode {

inline bool DecodeUtf8At(std::string_view value, std::size_t offset,
    std::uint32_t& codepoint, std::size_t& length) {
    if (offset >= value.size()) return false;
    const auto first = static_cast<unsigned char>(value[offset]);
    codepoint = first;
    length = 1;
    if (first < 0x80) return true;

    std::size_t expected;
    std::uint32_t decoded;
    if ((first & 0xE0) == 0xC0) {
        decoded = first & 0x1F;
        expected = 2;
    } else if ((first & 0xF0) == 0xE0) {
        decoded = first & 0x0F;
        expected = 3;
    } else if ((first & 0xF8) == 0xF0) {
        decoded = first & 0x07;
        expected = 4;
    } else {
        return false;
    }
    if (expected > value.size() - offset) return false;
    for (std::size_t index = 1; index < expected; ++index) {
        const auto next = static_cast<unsigned char>(value[offset + index]);
        if ((next & 0xC0) != 0x80) return false;
        decoded = (decoded << 6) | (next & 0x3F);
    }
    constexpr std::uint32_t minimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (decoded < minimum[expected] || decoded > 0x10FFFF ||
        (decoded >= 0xD800 && decoded <= 0xDFFF)) return false;
    codepoint = decoded;
    length = expected;
    return true;
}

inline void AppendUtf8(std::string& output, std::uint32_t codepoint) {
    if (codepoint <= 0x7F) {
        output.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        output.push_back(static_cast<char>(0xC0 | ((codepoint >> 6) & 0x1F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        output.push_back(static_cast<char>(0xE0 | ((codepoint >> 12) & 0x0F)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | ((codepoint >> 18) & 0x07)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

struct CaseRange {
    std::uint32_t first;
    std::uint32_t last;
    std::uint32_t stride;
    int offset;
};

struct SpecialCase {
    std::uint32_t codepoint;
    std::string_view replacement;
};

#include "unicode_case_mappings.inc"

template <std::size_t RangeCount, std::size_t SpecialCount>
inline bool AppendCaseMapping(std::string& output, std::uint32_t codepoint,
    const CaseRange (&ranges)[RangeCount], const SpecialCase (&special)[SpecialCount]) {
    const auto range = std::lower_bound(std::begin(ranges), std::end(ranges), codepoint,
        [](const CaseRange& entry, std::uint32_t value) { return entry.last < value; });
    if (range != std::end(ranges) && codepoint >= range->first &&
        (codepoint - range->first) % range->stride == 0) {
        AppendUtf8(output, static_cast<std::uint32_t>(static_cast<int>(codepoint) + range->offset));
        return true;
    }
    const auto entry = std::lower_bound(std::begin(special), std::end(special), codepoint,
        [](const SpecialCase& item, std::uint32_t value) { return item.codepoint < value; });
    if (entry == std::end(special) || entry->codepoint != codepoint) return false;
    output += entry->replacement;
    return true;
}

inline bool AppendLower(std::string& output, std::uint32_t codepoint) {
    return AppendCaseMapping(output, codepoint, kLowerRanges, kLowerSpecialCases);
}

inline bool AppendUpper(std::string& output, std::uint32_t codepoint) {
    return AppendCaseMapping(output, codepoint, kUpperRanges, kUpperSpecialCases);
}

inline std::string FoldText(std::string_view text) {
    std::string folded;
    for (std::size_t offset = 0; offset < text.size();) {
        std::uint32_t point;
        std::size_t length;
        if (!DecodeUtf8At(text, offset, point, length) || !AppendLower(folded, point)) {
            folded.append(text.substr(offset, length));
        }
        offset += length;
    }
    return folded;
}

} // namespace textlt::unicode
