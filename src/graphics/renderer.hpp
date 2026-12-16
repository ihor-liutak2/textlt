#pragma once

#include "graphics/document.hpp"
#include <ftxui/dom/canvas.hpp>
#include <ftxui/dom/elements.hpp>

namespace textlt::graphics {

struct Viewport {
    int columns, rows;
    Transform dots; // world to 2x4 Braille dots per terminal cell
    bool ascii = false;
    static Viewport Fit(int columns, int rows, Rect world, double cellAspect = 2);
};

ftxui::Canvas Render(const Document&, Viewport, Id selected = 0);
ftxui::Element Overlay(ftxui::Canvas canvas);

} // namespace textlt::graphics
