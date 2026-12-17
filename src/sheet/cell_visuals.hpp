#pragma once

#include "sheet/spreadsheet_session.hpp"
#include "graphics/renderer.hpp"

namespace textlt {

// Dialog values only. Indices refer to Formulon's enumeration, before sorting by priority.
struct VisualSpec {
    bool spark = false;
    std::optional<size_t> index;
    int type = 3, op = 6, priority = 0;
    std::string range, destination, first, second, rank = "10";
    std::string rgb = "408AE0", accent = "E75252";
    std::string minimum, maximum;
    int icons = 0;
    bool markers = false, axis = false, bottom = false, stop = false, reverse = false;
    bool multiple = false;
};
enum class VisualAction { Apply, Remove, Raise, Lower };
struct VisualSnapshot;
struct VisualChange {
    VisualSpec spec;
    VisualAction action = VisualAction::Apply;
    std::shared_ptr<VisualSnapshot> snapshot;
};
std::vector<VisualSpec> ListVisuals(const SpreadsheetSession&, size_t sheet, bool spark);
void ReplayVisual(SpreadsheetSession&, size_t sheet, VisualChange&);

struct SparkPlot {
    int type = 0;
    bool markers = false, axis = false;
    uint32_t series = 0x408ae0, negative = 0xe75252, marker = 0xffffff, baseline = 0x888888;
    std::optional<double> minimum, maximum;
    std::vector<double> values;
};
struct CellVisual {
    std::optional<uint32_t> fill;
    std::optional<SparkPlot> plot;
    std::string icon;
    double axis = 0, bar = 0;
    uint32_t bar_color = 0;
};
using VisualMap = std::map<CellAddress, CellVisual>;
VisualMap EvaluateVisuals(const SpreadsheetSession&, size_t sheet, CellRange visible);
ftxui::Element DrawSpark(const SparkPlot&, int width);
ftxui::Color VisualColor(uint32_t rgb);
} // namespace textlt
