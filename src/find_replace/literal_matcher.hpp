#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace textlt {

struct LiteralMatch {
    std::size_t start;
    std::size_t length;
};

// Returns non-overlapping matches in source order, using original UTF-8 byte
// ranges even when case folding expands a character (e.g. ß -> ss).
class LiteralMatcher {
public:
    LiteralMatcher(std::string_view query, bool match_case, bool whole_word);
    std::vector<LiteralMatch> Find(std::string_view text) const;

private:
    std::string needle_;
    bool match_case_;
    bool whole_word_;
};

} // namespace textlt
