#pragma once

#include "graphics/model.hpp"
namespace formulon {
class Workbook;
struct ChartModel;
}

namespace textlt {
bool ProjectChart(graphics::Object& object, const formulon::Workbook& book, std::size_t sheet,
    const formulon::ChartModel& model);
}
