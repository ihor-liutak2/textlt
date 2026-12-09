#pragma once

#include <cstddef>
#include <optional>
#include <string>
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
