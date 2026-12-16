#pragma once

#include "graphics/document.hpp"

struct fm_workbook;

namespace textlt {

// Visible grid spans in logical dots, including the full last (possibly clipped) cell.
struct DrawingAxis {
    std::size_t first;
    std::vector<double> sizes;
};

graphics::Document SheetGraphics(const fm_workbook&, std::size_t sheet,
    const DrawingAxis& columns, const DrawingAxis& rows);

bool AdjustDrawing(fm_workbook&, std::size_t sheet, std::uint32_t id, int dx, int dy, bool resize);

} // namespace textlt
