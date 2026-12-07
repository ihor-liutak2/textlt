#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace textlt {

struct CellFillSeries {
    std::string name;
    bool numeric = false;
    // Index zero is the first source cell.
    std::function<std::optional<std::string>(size_t)> value_at;
};

std::vector<CellFillSeries> BuildCellFillSeries(
    std::string_view first, std::optional<std::string_view> second = std::nullopt, std::string_view custom_alphabet = {});
bool IsValidCellFillAlphabet(std::string_view alphabet);

} // namespace textlt
