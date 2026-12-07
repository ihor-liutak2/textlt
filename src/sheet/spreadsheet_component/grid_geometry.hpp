#pragma once

#include <algorithm>
#include <cstddef>
#include <limits>

#include "ftxui/component/mouse.hpp"

namespace textlt::spreadsheet_grid {

constexpr int kRowLabelWidth = 7;

inline std::size_t Shift(std::size_t position, int amount) {
    if (amount < 0) return position - std::min(position, static_cast<std::size_t>(-amount));
    return position + static_cast<std::size_t>(amount);
}

inline int ScrollbarUnits(std::size_t value) {
    return static_cast<int>(std::min(value, static_cast<std::size_t>(std::numeric_limits<int>::max())));
}

inline bool IsDragRelease(const ftxui::Mouse& mouse) {
    return mouse.motion == ftxui::Mouse::Released &&
        (mouse.button == ftxui::Mouse::Left || mouse.button == ftxui::Mouse::None);
}

} // namespace textlt::spreadsheet_grid
