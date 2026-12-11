#pragma once

#include <initializer_list>
#include <string_view>

namespace textlt::sheet_resources {

struct FunctionDescription {
    std::string_view name;
    std::string_view category;
    std::string_view description;
    std::initializer_list<std::string_view> arguments;
};

// GCC 11 cannot constant-evaluate the nested initializer lists in C++17.
inline const FunctionDescription kFunctionDescriptions[] = {
    {"ABS", "Math", "Returns the absolute value of a number.", {"Number"}},
    {"AND", "Logical", "Returns TRUE if all conditions are true.", {"Condition", "Condition 2"}},
    {"AVERAGE", "Statistics", "Returns the arithmetic mean of the numbers.", {"Number or range", "Number or range 2"}},
    {"AVERAGEIF", "Statistics", "Averages the cells that meet a condition.", {"Range", "Condition", "Average range"}},
    {"CEILING.MATH", "Math", "Rounds a number up to a multiple.", {"Number", "Multiple", "Mode"}},
    {"CHOOSE", "Lookup", "Returns the value at the given position in a list.", {"Position", "Value 1", "Value 2"}},
    {"CONCAT", "Text", "Combines text values and ranges into one string.", {"Text or range", "Text or range 2"}},
    {"CONCATENATE", "Text", "Combines text values into one string.", {"Text", "Text 2"}},
    {"COUNT", "Statistics", "Counts numeric values.", {"Value or range", "Value or range 2"}},
    {"COUNTA", "Statistics", "Counts nonempty values.", {"Value or range", "Value or range 2"}},
    {"COUNTBLANK", "Statistics", "Counts empty cells in a range.", {"Range"}},
    {"COUNTIF", "Statistics", "Counts cells that meet a condition.", {"Range", "Condition"}},
    {"COUNTIFS", "Statistics", "Counts cells that meet all conditions.", {"Range", "Condition", "Range 2", "Condition 2"}},
    {"DATE", "Date & Time", "Creates a date from a year, month, and day.", {"Year", "Month", "Day"}},
    {"DAY", "Date & Time", "Returns the day of the month.", {"Date"}},
    {"DAYS", "Date & Time", "Counts the days between two dates.", {"End date", "Start date"}},
    {"EDATE", "Date & Time", "Moves a date by a given number of months.", {"Start date", "Months"}},
    {"EOMONTH", "Date & Time", "Returns the last day of a month.", {"Start date", "Months"}},
    {"FILTER", "Lookup", "Returns the rows or columns that meet a condition.", {"Array", "Include", "If empty"}},
    {"FIND", "Text", "Finds the position of case-sensitive text.", {"Find text", "Within text", "Start position"}},
    {"FLOOR.MATH", "Math", "Rounds a number down to a multiple.", {"Number", "Multiple", "Mode"}},
    {"HLOOKUP", "Lookup", "Looks across the top row and returns a value from another row.", {"Lookup value", "Table", "Result row", "Approximate match"}},
    {"IF", "Logical", "Returns one value when a condition is true and another when it is false.", {"Condition", "If true", "If false"}},
    {"IFERROR", "Logical", "Returns a fallback if the expression produces an error.", {"Value", "If error"}},
    {"IFNA", "Logical", "Returns a fallback if the expression produces #N/A.", {"Value", "If #N/A"}},
    {"IFS", "Logical", "Returns the result for the first true condition.", {"Condition 1", "Result 1"}},
    {"INDEX", "Lookup", "Returns a value from a row and column in a range.", {"Array", "Row number", "Column number", "Area number"}},
    {"INT", "Math", "Rounds a number down to an integer.", {"Number"}},
    {"ISBLANK", "Information", "Checks whether a cell is empty.", {"Value"}},
    {"ISERROR", "Information", "Checks whether a value is an error.", {"Value"}},
    {"ISNUMBER", "Information", "Checks whether a value is numeric.", {"Value"}},
    {"LEFT", "Text", "Returns characters from the start of a string.", {"Text", "Characters"}},
    {"LEN", "Text", "Counts the characters in a string.", {"Text"}},
    {"LOWER", "Text", "Converts text to lowercase.", {"Text"}},
    {"MATCH", "Lookup", "Finds the position of a value in a row or column.", {"Lookup value", "Lookup range", "Match type"}},
    {"MAX", "Statistics", "Returns the largest number.", {"Number or range", "Number or range 2"}},
    {"MEDIAN", "Statistics", "Returns the median of the numbers.", {"Number or range", "Number or range 2"}},
    {"MID", "Text", "Extracts characters from a given position in a string.", {"Text", "Start position", "Characters"}},
    {"MIN", "Statistics", "Returns the smallest number.", {"Number or range", "Number or range 2"}},
    {"MOD", "Math", "Returns the remainder after division.", {"Number", "Divisor"}},
    {"MONTH", "Date & Time", "Returns the month number of a date.", {"Date"}},
    {"NOT", "Logical", "Reverses the truth value of a condition.", {"Condition"}},
    {"NOW", "Date & Time", "Returns the current date and time.", {}},
    {"NPV", "Financial", "Calculates the net present value of a series of cash flows.", {"Discount rate", "Cash flow", "Cash flow 2"}},
    {"OR", "Logical", "Returns TRUE if any condition is true.", {"Condition", "Condition 2"}},
    {"PMT", "Financial", "Calculates the periodic payment for a loan.", {"Rate per period", "Periods", "Present value", "Future value", "Payment timing"}},
    {"POWER", "Math", "Raises a number to a power.", {"Number", "Exponent"}},
    {"PRODUCT", "Math", "Multiplies the numbers.", {"Number or range", "Number or range 2"}},
    {"REPLACE", "Text", "Replaces characters at a given position.", {"Text", "Start position", "Characters", "New text"}},
    {"RIGHT", "Text", "Returns characters from the end of a string.", {"Text", "Characters"}},
    {"ROUND", "Math", "Rounds a number to a given number of digits.", {"Number", "Digits"}},
    {"ROUNDDOWN", "Math", "Rounds a number toward zero.", {"Number", "Digits"}},
    {"ROUNDUP", "Math", "Rounds a number away from zero.", {"Number", "Digits"}},
    {"SEARCH", "Text", "Finds the position of text, ignoring case.", {"Find text", "Within text", "Start position"}},
    {"SORT", "Lookup", "Sorts the rows or columns of an array.", {"Array", "Sort index", "Sort order", "Sort by column"}},
    {"SQRT", "Math", "Returns the square root of a number.", {"Number"}},
    {"SUBSTITUTE", "Text", "Replaces matching text within a string.", {"Text", "Old text", "New text", "Occurrence"}},
    {"SUM", "Math", "Adds numbers and ranges.", {"Number or range", "Number or range 2"}},
    {"SUMIF", "Math", "Adds the cells that meet a condition.", {"Range", "Condition", "Sum range"}},
    {"SUMIFS", "Math", "Adds the cells that meet all conditions.", {"Sum range", "Range", "Condition", "Range 2", "Condition 2"}},
    {"SWITCH", "Logical", "Returns a result for the first matching value.", {"Expression", "Value 1", "Result 1"}},
    {"TEXT", "Text", "Formats a value as text using a format pattern.", {"Value", "Format pattern"}},
    {"TEXTJOIN", "Text", "Joins text values with a delimiter.", {"Delimiter", "Ignore empty", "Text or range", "Text or range 2"}},
    {"TIME", "Date & Time", "Creates a time from hours, minutes, and seconds.", {"Hour", "Minute", "Second"}},
    {"TODAY", "Date & Time", "Returns the current date.", {}},
    {"TRIM", "Text", "Removes leading, trailing, and repeated spaces.", {"Text"}},
    {"UNIQUE", "Lookup", "Returns distinct rows or columns from an array.", {"Array", "Compare by column", "Exactly once"}},
    {"UPPER", "Text", "Converts text to uppercase.", {"Text"}},
    {"VALUE", "Text", "Converts text representing a number to a numeric value.", {"Text"}},
    {"WEEKDAY", "Date & Time", "Returns a number for the day of the week.", {"Date", "Week numbering"}},
    {"VLOOKUP", "Lookup", "Looks down the first column and returns a value from another column.", {"Lookup value", "Table", "Result column", "Approximate match"}},
    {"XLOOKUP", "Lookup", "Finds a value and returns the corresponding result.", {"Lookup value", "Lookup array", "Return array", "If not found", "Match mode", "Search mode"}},
    {"YEAR", "Date & Time", "Returns the year of a date.", {"Date"}},
};

} // namespace textlt::sheet_resources
