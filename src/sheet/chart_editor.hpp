#pragma once

#include "graphics/model.hpp"
#include "sheet/spreadsheet_session.hpp"

struct fm_workbook;

namespace textlt {

// These are input strings so an incomplete edit can remain in the form.
struct ChartSeriesFields {
    std::string name, categories, values, color;
};

struct ChartSeriesEdit {
    ChartSeriesFields initial, fields;
    bool removed = false;
    bool added = false;
};

struct ChartSettings {
    int type = 0, direction = 0, header_row = 0, header_column = 0, legend = 1;
    std::string range, title, horizontal, vertical, anchor, width = "480", height = "288";
    std::string background, hole = "50";
    bool overlay = false;
};

struct ChartChange {
    uint32_t id;
    // Only the opposite state is retained. Empty denotes an absent chart.
    std::vector<uint8_t> snapshot;
    bool expected_present = true;
};

class ChartEditor {
public:
    ChartEditor(const fm_workbook& book, size_t sheet, uint32_t id, const CellRange& selection);
    ChartSettings settings;
    std::vector<ChartSeriesEdit> series;
    bool Editing() const { return id_ != 0; }
    graphics::Object Preview(const fm_workbook& book);
    ChartChange Apply(fm_workbook& book);

private:
    size_t sheet_;
    uint32_t id_;
    ChartSettings original_, series_source_;
    bool initialized_ = false;
};

std::vector<uint32_t> SheetCharts(const fm_workbook& book, size_t sheet);
ChartChange CaptureChart(const fm_workbook& book, size_t sheet, uint32_t id);
ChartChange DeleteChart(fm_workbook& book, size_t sheet, uint32_t id);
void ReplayChart(fm_workbook& book, size_t sheet, ChartChange& change);

} // namespace textlt
