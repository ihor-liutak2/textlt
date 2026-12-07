#include "sheet/cell_fill_series.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

#include "ftxui/screen/string.hpp"

namespace textlt {
namespace {

using Integer = int64_t;
constexpr Integer kLimit = 999'999'999'999'999'999;

std::vector<std::string> Glyphs(std::string_view value) {
    auto glyphs = ftxui::Utf8ToGlyphs(value);
    glyphs.erase(std::remove(glyphs.begin(), glyphs.end(), ""), glyphs.end());
    size_t bytes = 0;
    for (const auto& glyph : glyphs) bytes += glyph.size();
    if (bytes != value.size()) return {};
    return glyphs;
}

template <typename Format>
CellFillSeries MakeSeries(std::string name, bool numeric, Integer first, Integer step, Format format) {
    return {std::move(name), numeric, [first, step, format = std::move(format)](size_t index) {
        if (index > static_cast<uint64_t>(2 * kLimit)) return std::optional<std::string>{};
        const auto count = static_cast<Integer>(index);
        if ((step > 0 && count > (kLimit - first) / step) ||
            (step < 0 && count > (first + kLimit) / -step)) return std::optional<std::string>{};
        return format(first + step * count);
    }};
}

constexpr std::array<std::string_view, 3> kDigitSets{"0123456789", "٠١٢٣٤٥٦٧٨٩", "۰۱۲۳۴۵۶۷۸۹"};

struct Decimal {
    Integer value = 0;
    size_t whole = 0;
    size_t scale = 0;
    size_t digit_set = 0;
    bool padded = false;
    bool plus = false;
    std::string separator = ".";
};

std::optional<Decimal> ParseDecimal(std::string_view text) {
    auto glyphs = Glyphs(text);
    if (glyphs.empty()) return std::nullopt;
    Decimal result;
    const bool negative = glyphs.front() == "-" || glyphs.front() == "−";
    result.plus = glyphs.front() == "+";
    size_t position = negative || result.plus ? 1 : 0;
    if (position == glyphs.size()) return std::nullopt;

    std::vector<std::string> digits;
    for (; result.digit_set < kDigitSets.size(); ++result.digit_set) {
        digits = Glyphs(kDigitSets[result.digit_set]);
        if (std::find(digits.begin(), digits.end(), glyphs[position]) != digits.end()) break;
    }
    if (result.digit_set == kDigitSets.size()) return std::nullopt;
    const bool leading_zero = glyphs[position] == digits.front();
    bool fractional = false;
    for (; position < glyphs.size(); ++position) {
        const auto& glyph = glyphs[position];
        if (!fractional && (glyph == "." || glyph == "٫")) {
            fractional = true;
            result.separator = glyph;
            continue;
        }
        const auto digit = std::find(digits.begin(), digits.end(), glyph);
        if (digit == digits.end() || (fractional && result.scale == 17)) return std::nullopt;
        const auto digit_value = digit - digits.begin();
        if (result.value > (kLimit - digit_value) / 10) return std::nullopt;
        result.value = result.value * 10 + digit_value;
        ++(fractional ? result.scale : result.whole);
    }
    if (result.whole == 0 || (fractional && result.scale == 0)) return std::nullopt;
    if (negative) result.value = -result.value;
    result.padded = leading_zero && result.whole > 1;
    return result;
}

std::optional<Integer> ScaleDecimal(Integer value, size_t places) {
    for (size_t i = 0; i < places; ++i) {
        if (value > kLimit / 10 || value < -kLimit / 10) return std::nullopt;
        value *= 10;
    }
    return value;
}

std::optional<CellFillSeries> DecimalSeries(std::string_view first, std::optional<std::string_view> second) {
    const auto start = ParseDecimal(first);
    if (!start) return std::nullopt;
    auto style = *start;
    Integer step = *ScaleDecimal(1, style.scale);
    if (second) {
        const auto next = ParseDecimal(*second);
        if (!next || next->digit_set != start->digit_set ||
            (next->scale > 0 && start->scale > 0 && next->separator != start->separator)) return std::nullopt;
        style.scale = std::max(start->scale, next->scale);
        style.whole = std::max(start->padded ? start->whole : size_t{1}, next->padded ? next->whole : size_t{1});
        style.padded = start->padded || next->padded;
        if (next->scale > 0) style.separator = next->separator;
        const auto a = ScaleDecimal(start->value, style.scale - start->scale);
        const auto b = ScaleDecimal(next->value, style.scale - next->scale);
        if (!a || !b) return std::nullopt;
        style.value = *a;
        step = *b - *a;
    }
    const auto digits = Glyphs(kDigitSets[style.digit_set]);
    const bool numeric = style.digit_set == 0 && style.separator == "." && !style.padded && !style.plus;
    return MakeSeries("Numbers", numeric, style.value, step, [style, digits](Integer value) -> std::optional<std::string> {
        const auto magnitude = std::to_string(value < 0 ? -value : value);
        const size_t width = style.scale + (style.padded ? style.whole : 1);
        const std::string padded = std::string(magnitude.size() < width ? width - magnitude.size() : 0, '0') + magnitude;
        std::string result = value < 0 ? "-" : style.plus ? "+" : "";
        for (size_t i = 0; i < padded.size(); ++i) {
            if (style.scale && i == padded.size() - style.scale) result += style.separator;
            result += digits[padded[i] - '0'];
        }
        return result;
    });
}

constexpr std::array<std::pair<int, std::string_view>, 13> kRomanDigits{{
    {1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"},
    {50, "L"}, {40, "XL"}, {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"},
}};

std::optional<std::string> FormatRoman(Integer value, bool lowercase) {
    if (value < 1 || value > 3999) return std::nullopt;
    std::string result;
    for (const auto& [number, letters] : kRomanDigits) {
        while (value >= number) {
            result += letters;
            value -= number;
        }
    }
    if (lowercase) {
        for (char& letter : result) letter += 'a' - 'A';
    }
    return result;
}

std::optional<Integer> ParseRoman(std::string_view value, bool lowercase) {
    if (value.empty() || value.size() > 15) return std::nullopt;
    std::string roman(value);
    if (lowercase) {
        for (char& letter : roman) {
            if (letter < 'a' || letter > 'z') return std::nullopt;
            letter -= 'a' - 'A';
        }
    }
    std::string_view remaining = roman;
    Integer total = 0;
    for (const auto& [number, letters] : kRomanDigits) {
        while (remaining.substr(0, letters.size()) == letters) {
            total += number;
            remaining.remove_prefix(letters.size());
        }
    }
    const auto canonical = FormatRoman(total, false);
    if (!remaining.empty() || !canonical || *canonical != roman) return std::nullopt;
    return total;
}

struct Alphabet {
    const char* name;
    std::string_view upper;
    std::string_view lower;
};

constexpr Alphabet kAlphabets[] = {
    {"Letters (Latin)", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz"},
    {"Letters (Ukrainian)", "АБВГҐДЕЄЖЗИІЇЙКЛМНОПРСТУФХЦЧШЩЬЮЯ", "абвгґдеєжзиіїйклмнопрстуфхцчшщьюя"},
    {"Letters (Russian)", "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ", "абвгдеёжзийклмнопрстуфхцчшщъыьэюя"},
    {"Letters (Greek)", "ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩ", "αβγδεζηθικλμνξοπρστυφχψω"},
    {"Letters (Arabic)", "ابتثجحخدذرزسشصضطظعغفقكلمنهوي", ""},
    {"Letters (Hebrew)", "אבגדהוזחטיכלמנסעפצקרשת", ""},
    {"Letters (Spanish)", "ABCDEFGHIJKLMNÑOPQRSTUVWXYZ", "abcdefghijklmnñopqrstuvwxyz"},
    {"Letters (Polish)", "AĄBCĆDEĘFGHIJKLŁMNŃOÓPRSŚTUWYZŹŻ", "aąbcćdeęfghijklłmnńoóprsśtuwyzźż"},
    {"Letters (Swedish)", "ABCDEFGHIJKLMNOPQRSTUVWXYZÅÄÖ", "abcdefghijklmnopqrstuvwxyzåäö"},
    {"Letters (Turkish)", "ABCÇDEFGĞHIİJKLMNOÖPRSŞTUÜVYZ", "abcçdefgğhıijklmnoöprsştuüvyz"},
};

std::optional<Integer> ParseLetters(const std::vector<std::string>& value, const std::vector<std::string>& alphabet) {
    if (value.empty() || alphabet.empty()) return std::nullopt;
    Integer number = 0;
    for (const auto& letter : value) {
        const auto match = std::find(alphabet.begin(), alphabet.end(), letter);
        if (match == alphabet.end()) return std::nullopt;
        const Integer digit = match - alphabet.begin() + 1;
        if (number > (kLimit - digit) / static_cast<Integer>(alphabet.size())) return std::nullopt;
        number = number * static_cast<Integer>(alphabet.size()) + digit;
    }
    return number;
}

} // namespace

bool IsValidCellFillAlphabet(std::string_view alphabet) {
    if (alphabet.size() > 512) return false;
    const auto letters = Glyphs(alphabet);
    if (letters.size() < 2 || letters.size() > 128) return false;
    for (auto letter = letters.begin(); letter != letters.end(); ++letter) {
        const auto first = static_cast<unsigned char>(letter->front());
        if (first <= ' ' || first == 127 || *letter == " " || *letter == "　" ||
            std::find(letters.begin(), letter, *letter) != letter) return false;
    }
    return true;
}

std::vector<CellFillSeries> BuildCellFillSeries(
    std::string_view first, std::optional<std::string_view> second, std::string_view custom_alphabet) {
    if (first.empty() || first.size() > 72 || (second && second->size() > 72)) return {};
    if (auto decimal = DecimalSeries(first, second)) return {std::move(*decimal)};

    std::vector<CellFillSeries> choices;
    const bool lowercase = first.front() >= 'a' && first.front() <= 'z';
    if (const auto start = ParseRoman(first, lowercase)) {
        const auto next = second ? ParseRoman(*second, lowercase) : std::optional<Integer>(*start + 1);
        if (next) choices.push_back(MakeSeries("Roman Numerals", false, *start, *next - *start,
            [lowercase](Integer value) { return FormatRoman(value, lowercase); }));
    }

    const auto first_letters = Glyphs(first);
    const auto second_letters = second ? Glyphs(*second) : std::vector<std::string>{};
    const auto add_alphabet = [&](const char* name, std::string_view order) {
        auto letters = Glyphs(order);
        const auto start = ParseLetters(first_letters, letters);
        if (!start) return false;
        const auto next = second ? ParseLetters(second_letters, letters) : std::optional<Integer>(*start + 1);
        if (!next) return false;
        choices.push_back(MakeSeries(name, false, *start, *next - *start,
            [letters = std::move(letters)](Integer value) -> std::optional<std::string> {
                if (value < 1) return std::nullopt;
                std::vector<std::string_view> reversed;
                const auto base = static_cast<Integer>(letters.size());
                while (value > 0) {
                    --value;
                    reversed.push_back(letters[value % base]);
                    value /= base;
                }
                std::string result;
                for (auto part = reversed.rbegin(); part != reversed.rend(); ++part) result += *part;
                return result;
            }));
        return true;
    };
    if (IsValidCellFillAlphabet(custom_alphabet)) add_alphabet("Letters (Custom)", custom_alphabet);
    for (const auto& alphabet : kAlphabets) {
        const bool matched = add_alphabet(alphabet.name, alphabet.upper) || add_alphabet(alphabet.name, alphabet.lower);
        // Use the basic order for unaccented Latin seeds unless the user supplied a custom alphabet.
        if (matched && &alphabet == &kAlphabets[0]) break;
    }
    return choices;
}

} // namespace textlt
