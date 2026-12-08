#pragma once

#include <cstddef>
#include <optional>
#include <vector>

namespace textlt {

enum class PivotSummary { Sum, Count, Average, Min, Max };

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
