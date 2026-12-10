#include "sheet/cell_number_format.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <tuple>
#include <vector>

#include "sheet/spreadsheet_session.hpp"

namespace textlt {

std::optional<double> ParseSpreadsheetNumber(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    double value;
    if (!(input >> value) || !input.eof() || !std::isfinite(value)) return std::nullopt;
    return value;
}

namespace {

using Category = NumberFormatCategory;

constexpr std::array<unsigned, 10> kPresets{0, 2, 7, 44, 14, 21, 10, 12, 11, 49};
constexpr int kSecondsPerDay = 86400;

std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

std::string Decimal(double number, int places, bool scientific = false) {
    std::ostringstream result;
    result.imbue(std::locale::classic());
    if (scientific) result << std::uppercase << std::scientific;
    else if (places >= 0) result << std::fixed;
    result << std::setprecision(places < 0 ? 15 : places) << number;
    return result.str();
}

std::optional<int> Integer(std::string_view input) {
    if (input.empty()) return std::nullopt;
    int value;
    const auto end = input.data() + input.size();
    const auto result = std::from_chars(input.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end ? std::optional<int>(value) : std::nullopt;
}

struct Date { int year; int month; int day; };

// Gregorian civil date conversion, measured in days relative to 1970-01-01.
int DaysFromDate(Date date) {
    const int year = date.year - (date.month <= 2);
    const int era = (year >= 0 ? year : year - 399) / 400;
    const int year_of_era = year - era * 400;
    const int month = date.month + (date.month > 2 ? -3 : 9);
    return era * 146097 + year_of_era * 365 + year_of_era / 4 - year_of_era / 100
        + (153 * month + 2) / 5 + date.day - 1 - 719468;
}

Date DateFromDays(int days) {
    days += 719468;
    const int era = (days >= 0 ? days : days - 146096) / 146097;
    const int day = days - era * 146097;
    const int year = (day - day / 1460 + day / 36524 - day / 146096) / 365;
    const int day_of_year = day - (365 * year + year / 4 - year / 100);
    const int month = (5 * day_of_year + 2) / 153;
    return {year + era * 400 + (month >= 10), month + (month < 10 ? 3 : -9),
        day_of_year - (153 * month + 2) / 5 + 1};
}

int ExcelEpoch(bool date1904) {
    return DaysFromDate(date1904 ? Date{1904, 1, 1} : Date{1899, 12, 31});
}

std::optional<double> ReadTime(std::string_view text) {
    const auto first = text.find(':');
    if (first == text.npos) return std::nullopt;
    const auto hour = Integer(text.substr(0, first));
    text.remove_prefix(first + 1);
    const auto second = text.find(':');
    const auto minute = Integer(text.substr(0, second));
    const auto seconds = second == text.npos ? std::optional<double>(0) : ParseSpreadsheetNumber(text.substr(second + 1));
    if (!hour || !minute || !seconds || *hour < 0 || *hour >= 24 || *minute < 0 || *minute >= 60 ||
        *seconds < 0 || *seconds >= 60) return std::nullopt;
    return (*hour * 3600 + *minute * 60 + *seconds) / kSecondsPerDay;
}

std::optional<double> ReadTimeWithOffset(std::string_view text) {
    if (!text.empty() && text.back() == 'Z') {
        text.remove_suffix(1);
        return ReadTime(text);
    }
    if (text.size() < 6) return ReadTime(text);
    const size_t offset = text.size() - 6;
    const auto zone = text.substr(offset);
    if ((zone.front() != '+' && zone.front() != '-') || zone[3] != ':') return ReadTime(text);
    const auto hours = Integer(zone.substr(1, 2));
    const auto minutes = Integer(zone.substr(4, 2));
    const auto local = ReadTime(text.substr(0, offset));
    if (!local || !hours || !minutes || *hours < 0 || *hours > 14 || *minutes < 0 || *minutes > 59 ||
        (*hours == 14 && *minutes != 0)) return std::nullopt;
    const int seconds = (*hours * 60 + *minutes) * 60;
    return *local + (zone.front() == '+' ? -seconds : seconds) / static_cast<double>(kSecondsPerDay);
}

std::optional<double> ReadDate(std::string_view text, bool date1904) {
    if (text.size() < 10 || text[4] != '-' || text[7] != '-') return std::nullopt;
    const auto year = Integer(text.substr(0, 4));
    const auto month = Integer(text.substr(5, 2));
    const auto day = Integer(text.substr(8, 2));
    if (!year || !month || !day || *year < 1 || *month < 1 || *month > 12 || *day < 1 || *day > 31) {
        return std::nullopt;
    }
    const auto time = text.size() == 10 ? std::optional<double>(0) :
        (text[10] == 'T' || text[10] == ' ' ? ReadTimeWithOffset(text.substr(11)) : std::nullopt);
    if (!time) return std::nullopt;
    if (!date1904 && *year == 1900 && *month == 2 && *day == 29) return 60 + *time;
    const int days = DaysFromDate({*year, *month, *day});
    const auto date = DateFromDays(days);
    if (date.day != *day || date.month != *month) return std::nullopt;
    const int leap_bug = !date1904 && days >= DaysFromDate({1900, 3, 1}) ? 1 : 0;
    return days - ExcelEpoch(date1904) + leap_bug + *time;
}

std::string Pad(int value, size_t width) {
    std::string text = std::to_string(value);
    if (text.size() < width) text.insert(0, width - text.size(), '0');
    return text;
}

std::string GroupDigits(std::string number) {
    size_t decimal = number.find('.');
    if (decimal == number.npos) decimal = number.size();
    for (size_t pos = decimal; pos > 3; pos -= 3) number.insert(pos - 3, 1, ',');
    return number;
}

std::string_view BuiltinCode(unsigned id) {
    switch (id) {
        case 1: return "0";
        case 2: return "0.00";
        case 3: return "#,##0";
        case 4: return "#,##0.00";
        case 5: case 6: return "$#,##0;($#,##0)";
        case 7: case 8: return "$#,##0.00;($#,##0.00)";
        case 9: return "0%";
        case 10: return "0.00%";
        case 11: return "0.00E+00";
        case 12: return "# ?/?";
        case 13: return "# ?" "?/??";
        case 14: return "mm-dd-yy";
        case 15: return "d-mmm-yy";
        case 16: return "d-mmm";
        case 17: return "mmm-yy";
        case 18: return "h:mm AM/PM";
        case 19: return "h:mm:ss AM/PM";
        case 20: return "h:mm";
        case 21: return "h:mm:ss";
        case 22: return "m/d/yy h:mm";
        case 37: case 38: return "#,##0;(#,##0)";
        case 39: case 40: return "#,##0.00;(#,##0.00)";
        case 41: return "#,##0;(#,##0);-";
        case 42: return "$ #,##0;$ (#,##0);$ -";
        case 43: return "#,##0.00;(#,##0.00);-";
        case 44: return "$ #,##0.00;$ (#,##0.00);$ -";
        case 45: return "mm:ss";
        case 46: return "[h]:mm:ss";
        case 47: return "mm:ss.0";
        case 48: return "##0.0E+0";
        case 49: return "@";
        default: return {};
    }
}

struct FormatSection {
    std::string code;
    std::string tokens;
    bool supported = true;
};

std::vector<FormatSection> Sections(std::string_view code) {
    std::vector<FormatSection> result(1);
    bool quoted = false;
    for (size_t index = 0; index < code.size(); ++index) {
        auto& section = result.back();
        const char ch = code[index];
        if (ch == '"') { quoted = !quoted; continue; }
        if (!quoted && ch == ';') { result.emplace_back(); continue; }

        if (!quoted && (ch == '\\' || ch == '_' || ch == '*') && index + 1 < code.size()) {
            const char next = code[++index];
            if (ch != '*') {
                section.code += ch == '_' ? ' ' : next;
                section.tokens += ' ';
            }
            continue;
        }
        if (!quoted && ch == '[') {
            const auto end = code.find(']', index + 1);
            if (end == code.npos) { section.supported = false; break; }
            const auto label = code.substr(index + 1, end - index - 1);
            if (label == "h" || label == "m" || label == "s") {
                section.code.append(code.substr(index, end - index + 1));
                section.tokens.append(code.substr(index, end - index + 1));
            } else if (!label.empty() && label.front() == '$') {
                const auto symbol = label.substr(1, label.find('-') == label.npos ? label.size() : label.find('-') - 1);
                section.code.append(symbol);
                section.tokens.append(symbol.size(), ' ');
            } else if (!label.empty() && (label.front() == '<' || label.front() == '>' || label.front() == '=')) {
                section.supported = false;
            }
            index = end;
            continue;
        }
        section.code += ch;
        section.tokens += quoted || ch < 0 ? ' ' : (ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch);
    }
    if (quoted) result.back().supported = false;
    return result;
}

Category PatternCategory(std::string_view tokens) {
    if (tokens.find_first_of("ydhms") != tokens.npos) {
        return tokens.find_first_of("yd") != tokens.npos ? Category::Date : Category::Time;
    }
    if (tokens.find('%') != tokens.npos) return Category::Percentage;
    if (tokens.find("e+") != tokens.npos || tokens.find("e-") != tokens.npos) return Category::Scientific;
    if (tokens.find('/') != tokens.npos) return Category::Fraction;
    if (tokens.find('@') != tokens.npos) return Category::Text;
    return Category::Number;
}

std::optional<double> ReadFraction(std::string_view text) {
    const auto slash = text.find('/');
    if (slash == text.npos) return std::nullopt;
    const bool negative = !text.empty() && text.front() == '-';
    const auto left = Trim(text.substr(negative ? 1 : 0, slash - (negative ? 1 : 0)));
    const auto space = left.find_last_of(' ');
    const auto whole = space == left.npos ? std::optional<int>(0) : Integer(Trim(left.substr(0, space)));
    const auto numerator = Integer(space == left.npos ? left : left.substr(space + 1));
    const auto denominator = Integer(Trim(text.substr(slash + 1)));
    if (!whole || !numerator || !denominator || *whole < 0 || *numerator < 0 || *denominator <= 0) {
        return std::nullopt;
    }
    return (negative ? -1 : 1) * (*whole + static_cast<double>(*numerator) / *denominator);
}

std::string Fraction(double number, int precision, int denominator) {
    const double whole = std::floor(number);
    const double remainder = number - whole;
    const int limit = denominator > 0 ? denominator : precision > 1 ? 99 : 9;
    int best_top = 0;
    int best_bottom = 1;
    double best_error = remainder;
    for (int bottom = denominator > 0 ? denominator : 2; bottom <= limit; ++bottom) {
        const auto top = static_cast<int>(std::round(remainder * bottom));
        const auto error = std::abs(remainder - static_cast<double>(top) / bottom);
        if (error >= best_error) continue;
        best_top = top;
        best_bottom = bottom;
        best_error = error;
    }
    if (best_top == 0 || best_top == best_bottom) return Decimal(whole + (best_top > 0), 0);
    return (whole == 0 ? "" : Decimal(whole, 0) + " ") + std::to_string(best_top) + '/' + std::to_string(best_bottom);
}

std::string DateTime(double number, const FormatSection& section, bool date1904) {
    if (number < 0 || number > 3'000'000) return {};
    const auto& pattern = section.tokens;
    const auto fractional_seconds = pattern.find("s.0");
    const auto decimals = fractional_seconds == pattern.npos ? 0 : std::min<size_t>(9,
        std::min(pattern.find_first_not_of('0', fractional_seconds + 2), pattern.size()) - fractional_seconds - 2);
    const auto scale = std::pow(10.0, static_cast<double>(decimals));
    int serial = static_cast<int>(std::floor(number));
    double day_seconds = (number - serial) * kSecondsPerDay;
    if (pattern.find('s') != pattern.npos) {
        day_seconds = std::round(day_seconds * scale) / scale;
        if (day_seconds >= kSecondsPerDay) {
            day_seconds -= kSecondsPerDay;
            ++serial;
        }
    }
    const int seconds = static_cast<int>(day_seconds);
    const int minute = seconds / 60 % 60;
    const int hour = seconds / 3600 % 24;
    const int days = ExcelEpoch(date1904) + serial - (!date1904 && serial > 60);
    const auto date = !date1904 && serial == 60 ? Date{1900, 2, 29} : DateFromDays(days);
    constexpr std::array<std::string_view, 12> months{"January", "February", "March", "April", "May",
        "June", "July", "August", "September", "October", "November", "December"};
    constexpr std::array<std::string_view, 7> weekdays{"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
        "Friday", "Saturday"};
    const bool clock12 = pattern.find("am/pm") != pattern.npos;
    std::string result;
    char previous = 0;
    for (size_t index = 0; index < pattern.size();) {
        const char token = pattern[index];
        if (pattern.compare(index, 5, "am/pm") == 0) {
            result += hour < 12 ? "AM" : "PM";
            index += 5;
            continue;
        }
        if (token == '[' && index + 2 < pattern.size() && pattern[index + 2] == ']') {
            const int divisor = pattern[index + 1] == 'h' ? 3600 : pattern[index + 1] == 'm' ? 60 : 1;
            result += Decimal(std::floor(number * kSecondsPerDay / divisor), 0);
            previous = pattern[index + 1];
            index += 3;
            continue;
        }
        if (std::string_view("ydhms").find(token) == std::string_view::npos) {
            result += section.code[index++];
            continue;
        }

        size_t end = index + 1;
        while (end < pattern.size() && pattern[end] == token) ++end;
        const size_t width = end - index;
        switch (token) {
            case 'y': result += Pad(width <= 2 ? date.year % 100 : date.year, width <= 2 ? 2 : 4); break;
            case 'd':
                if (width <= 2) result += Pad(date.day, width);
                else result += weekdays[static_cast<size_t>(((days + 4) % 7 + 7) % 7)].substr(0, width == 3 ? 3 : 9);
                break;
            case 'm': {
                const auto next_field = pattern.find_first_of("ydhms", end);
                const bool minutes = previous == 'h' ||
                    (next_field != pattern.npos && pattern[next_field] == 's');
                if (minutes || width <= 2) result += Pad(minutes ? minute : date.month, width);
                else result += months[static_cast<size_t>(date.month - 1)].substr(0, width == 3 ? 3 : width == 5 ? 1 : 9);
                break;
            }
            case 'h': result += Pad(clock12 ? (hour + 11) % 12 + 1 : hour, width); break;
            case 's':
                result += Pad(seconds % 60, width);
                if (end + 1 < pattern.size() && pattern[end] == '.' && pattern[end + 1] == '0') {
                    const auto after = std::min(pattern.find_first_not_of('0', end + 1), pattern.size());
                    result += '.' + Pad(static_cast<int>(std::round(std::fmod(day_seconds, 1.0) * scale)), decimals);
                    end = after;
                }
                break;
        }
        previous = token;
        index = end;
    }
    return result;
}

std::optional<std::string> RenderNumber(double value, std::string_view code, bool date1904) {
    const auto sections = Sections(code);
    const size_t index = value < 0 && sections.size() > 1 ? 1 : value == 0 && sections.size() > 2 ? 2 : 0;
    const auto& section = sections[index];
    if (!section.supported) return std::nullopt;
    const auto& pattern = section.tokens;
    const auto category = PatternCategory(pattern);
    if (category == Category::Date || category == Category::Time) {
        const auto result = DateTime(value, section, date1904);
        return result.empty() ? std::nullopt : std::optional<std::string>(result);
    }
    if (category == Category::Text || pattern == "general") return std::nullopt;

    const auto start = pattern.find_first_of("0#?");
    if (start == pattern.npos) return section.code;
    auto last = pattern.find_last_of("0#?");
    int denominator = 0;
    if (category == Category::Fraction) {
        const auto slash = pattern.find('/', start);
        if (slash == pattern.npos) return std::nullopt;
        const auto end = pattern.find_first_not_of("0123456789", slash + 1);
        const auto digits = std::string_view(pattern).substr(slash + 1, std::min(end, pattern.size()) - slash - 1);
        if (!digits.empty()) {
            const auto fixed = Integer(digits);
            if (!fixed || *fixed <= 0 || *fixed > 10000) return std::nullopt;
            denominator = *fixed;
            last = slash + digits.size();
        } else if (last <= slash) {
            return std::nullopt;
        }
    }
    const auto spec = std::string_view(pattern).substr(start, last - start + 1);
    const auto dot = spec.find('.');
    const auto exponent = spec.find('e');
    const auto integer = spec.substr(0, std::min(dot, exponent));
    const auto decimals = dot == spec.npos ? std::string_view{} :
        spec.substr(dot + 1, std::min(exponent, spec.size()) - dot - 1);
    if (category != Category::Fraction &&
        (integer.find_first_not_of("0#?,") != spec.npos || decimals.find_first_not_of("0#?") != spec.npos)) {
        return std::nullopt;
    }
    if (exponent != spec.npos && (exponent + 1 >= spec.size() ||
        spec.substr(exponent + 2).find_first_not_of('0') != spec.npos)) return std::nullopt;
    double magnitude = std::abs(value);
    if (category == Category::Percentage) magnitude *= 100;
    if (!std::isfinite(magnitude)) return std::nullopt;
    std::string number;
    if (category == Category::Fraction) {
        const auto slash = spec.find('/');
        number = Fraction(magnitude, static_cast<int>(spec.size() - slash - 1), denominator);
    } else {
        const int precision = static_cast<int>(std::min<size_t>(decimals.size(), 15));
        number = Decimal(magnitude, precision, category == Category::Scientific);
        if (category != Category::Scientific) {
            const auto optional_decimals = decimals.find_last_of('0');
            const size_t minimum = optional_decimals == decimals.npos ? 0 : optional_decimals + 1;
            for (size_t places = precision; places > minimum && number.back() == '0'; --places) number.pop_back();
            if (number.back() == '.') number.pop_back();
            const auto integer_digits = std::min(number.find('.'), number.size());
            const auto zeroes = static_cast<size_t>(std::count(integer.begin(), integer.end(), '0'));
            if (integer_digits < zeroes) number.insert(0, zeroes - integer_digits, '0');
            if (integer.find(',') != integer.npos) number = GroupDigits(std::move(number));
        }
    }
    return (value < 0 && index == 0 ? "-" : "") + section.code.substr(0, start) + number + section.code.substr(last + 1);
}

} // namespace

std::string FormatSpreadsheetNumber(double value) {
    return Decimal(value, -1);
}

bool NumberFormat::operator<(const NumberFormat& other) const {
    return std::tie(builtin, code) < std::tie(other.builtin, other.code);
}

NumberFormatCategory FormatCategory(const NumberFormat& format) {
    if (!format.code.empty()) return Category::Custom;
    const auto id = format.builtin;
    if (id == 0) return Category::General;
    if ((id >= 1 && id <= 4) || (id >= 37 && id <= 40)) return Category::Number;
    if (id >= 5 && id <= 8) return Category::Currency;
    if (id >= 41 && id <= 44) return Category::Accounting;
    if ((id >= 14 && id <= 17) || id == 22) return Category::Date;
    if ((id >= 18 && id <= 21) || (id >= 45 && id <= 47)) return Category::Time;
    if (id == 9 || id == 10) return Category::Percentage;
    if (id == 12 || id == 13) return Category::Fraction;
    if (id == 11 || id == 48) return Category::Scientific;
    if (id == 49) return Category::Text;
    return Category::Custom;
}

std::string NativeNumberFormatCode(const NumberFormat& format) {
    if (!format.code.empty()) return format.code;
    const auto code = BuiltinCode(format.builtin);
    return code.empty() ? "General" : std::string(code);
}

NumberFormat PresetFormat(NumberFormatCategory category) {
    const size_t index = static_cast<size_t>(category);
    return index < kPresets.size() ? NumberFormat{kPresets[index], {}} : NumberFormat{};
}

std::optional<std::string> ParseCellNumber(std::string_view input, const NumberFormat& format, bool date1904) {
    auto category = FormatCategory(format);
    if (!format.code.empty()) category = PatternCategory(Sections(format.code).front().tokens);
    if (category == Category::Text) return std::nullopt;
    auto text = Trim(input);
    if (auto number = ParseSpreadsheetNumber(text)) return std::string(text);
    std::optional<double> value;
    if (category == Category::Date) value = ReadDate(text, date1904);
    else if (category == Category::Time) value = ReadTime(text);
    else if (category == Category::Fraction) value = ReadFraction(text);
    else if (category == Category::Percentage && !text.empty() && text.back() == '%') {
        if (auto number = ParseSpreadsheetNumber(Trim(text.substr(0, text.size() - 1)))) value = *number / 100;
    } else if ((category == Category::Currency || category == Category::Accounting) &&
        !text.empty() && text.front() == '$') {
        value = ParseSpreadsheetNumber(Trim(text.substr(1)));
    }
    return value ? std::optional<std::string>(Decimal(*value, -1)) : std::nullopt;
}

std::optional<double> CellNumericValue(const Cell& cell, bool date1904) {
    if (cell.kind == Cell::Kind::Number) return ParseSpreadsheetNumber(cell.text);
    if (cell.kind == Cell::Kind::Date) return ReadDate(cell.text, date1904);
    return std::nullopt;
}

bool RebaseCellDate(Cell& cell, bool source1904, bool destination1904) {
    if (source1904 == destination1904 || cell.kind != Cell::Kind::Number || !cell.formula.empty()) return true;
    const auto category = cell.format.code.empty() ? FormatCategory(cell.format)
        : PatternCategory(Sections(cell.format.code).front().tokens);
    if (category != Category::Date) return true;
    const auto serial = ParseSpreadsheetNumber(cell.text);
    if (!serial) return true;
    // The 1900 system reserves serial 60 for a leap day absent from the 1904 system.
    if (!source1904 && *serial >= 60 && *serial < 61) return false;
    const double day = ExcelEpoch(source1904) + *serial - (!source1904 && *serial >= 61);
    const double converted = day - ExcelEpoch(destination1904) +
        (!destination1904 && day >= DaysFromDate({1900, 3, 1}));
    if (converted < 0) return false;
    cell.text = FormatSpreadsheetNumber(converted);
    return true;
}

std::optional<std::string> DisplayCellValue(const Cell& cell, bool date1904) {
    if (cell.display) return cell.display;
    if (cell.format.IsGeneral() || cell.text.empty()) return std::nullopt;
    const auto code = cell.format.code.empty() ? BuiltinCode(cell.format.builtin) : std::string_view(cell.format.code);
    if (code.empty()) return std::nullopt;
    if (cell.kind == Cell::Kind::Text) {
        const auto sections = Sections(code);
        const auto& section = sections.size() == 4 ? sections.back() : sections.front();
        if (const auto slot = section.tokens.find('@'); slot != section.tokens.npos) {
            return section.code.substr(0, slot) + cell.text + section.code.substr(slot + 1);
        }
        return std::nullopt;
    }
    const auto numeric = CellNumericValue(cell, date1904);
    if (numeric) {
        if (auto formatted = RenderNumber(*numeric, code, date1904)) return *formatted;
    }
    return std::nullopt;
}

} // namespace textlt
