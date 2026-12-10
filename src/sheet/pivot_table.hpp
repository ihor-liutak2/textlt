#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace textlt {

enum class PivotSummary {
    Sum, Count, Average, Min, Max, Product, CountNumbers, StdDev, StdDevP, Var, VarP, End
};

struct PivotValueField {
    size_t field;
    PivotSummary summary;
};

struct PivotValueSetting {
    std::string name;
    PivotSummary summary;
    size_t field = 0;
    int show_as = 0;
    std::optional<uint32_t> base_field;
    std::optional<uint32_t> base_item;
    std::optional<size_t> original_index;
};

struct PivotFieldSetting {
    std::string name;
    int sort_order = 0;
    std::string sort_by_value;
    bool subtotal = false;
    std::vector<std::string> items;
    std::vector<bool> visible;
    std::string calculated_formula;
    std::optional<double> numeric_interval;
    uint32_t date_periods = 0;
};

using PivotFilterOperand = std::variant<std::monostate, int32_t, double, std::string>;

struct PivotFilterSetting {
    uint32_t field = 0;
    int kind = 0;
    uint32_t measure = 0;
    PivotFilterOperand lower;
    PivotFilterOperand upper;
    std::optional<size_t> original_index;
};

struct PivotSettings {
    std::vector<PivotValueSetting> values;
    std::vector<PivotFieldSetting> fields;
    std::vector<PivotFilterSetting> filters;
    std::array<std::vector<uint32_t>, 3> axes;
    int layout = 0;
    bool row_totals = true;
    bool column_totals = true;
};

inline constexpr uint32_t kPivotValuesField = 0xFFFFFFFEu;

struct PivotEdit {
    enum class Page { Values, Layout, Fields, Calculated, Conditions };
    Page page = Page::Values;
    PivotSettings settings;
    size_t field = 0;
    std::string calculated_name;
    std::string calculated_formula;
    std::optional<PivotFilterSetting> add_filter;
    std::optional<size_t> remove_filter;
};

struct PivotFields {
    std::optional<size_t> rows;
    std::optional<size_t> columns;
    size_t values = 0;
    std::optional<size_t> filter;
    std::optional<size_t> filter_item;
    PivotSummary summary = PivotSummary::Sum;
    bool row_grand_totals = true;
    bool column_grand_totals = true;
};

} // namespace textlt
