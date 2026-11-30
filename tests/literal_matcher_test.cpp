#include "find_replace/literal_matcher.hpp"

using textlt::LiteralMatcher;

#define REQUIRE(condition) do { if (!(condition)) return __LINE__; } while (false)

int main() {
    REQUIRE(LiteralMatcher("", false, false).Find("abc").empty());
    REQUIRE(LiteralMatcher("aa", true, false).Find("aaaaa").size() == 2);
    REQUIRE(LiteralMatcher("über", true, false).Find("ÜBER").empty());
    REQUIRE(LiteralMatcher("über", false, false).Find("ÜBER").size() == 1);
    const auto kelvin = LiteralMatcher("k", false, true).Find("°K!");
    REQUIRE(kelvin.size() == 1 && kelvin[0].start == 2 && kelvin[0].length == 3);

    const auto folded = LiteralMatcher("STRASSE", false, true).Find("é Straße!");
    REQUIRE(folded.size() == 1 && folded[0].start == 3 && folded[0].length == 7);
    const auto expanded = LiteralMatcher("ß", false, false).Find("SS");
    REQUIRE(expanded.size() == 1 && expanded[0].length == 2);
    REQUIRE(LiteralMatcher("s", false, false).Find("ß").empty());
    REQUIRE(LiteralMatcher("σ", false, false).Find("Σς").size() == 2);
    REQUIRE(LiteralMatcher("I", false, false).Find("ı").empty());

    const auto whole = LiteralMatcher("cat", false, true).Find("猫cat cat_ cat\u0301 «CAT»");
    REQUIRE(whole.size() == 1 && whole[0].length == 3);
    return 0;
}
