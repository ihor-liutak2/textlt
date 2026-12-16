#include "sheet/formulon_graphics.hpp"

#include <c_api/parts/common.h>
#include <chart/chart_edit.h>
#include <chart/chart_data.h>
#include "sheet/chart_projection.hpp"
#include <drawing/drawing_geometry.h>
#include <drawing/shape_edit.h>
#include <drawing/shape_effective_style.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace textlt {
namespace {
namespace fm = formulon;
using namespace graphics;

// Interpolate between actual grid edges. Beyond the viewport continue the
// nearest visible scale so even an absolute anchor can scroll through it.
class Axis {
public:
    Axis(const fm::Geometry& geometry, bool row, const DrawingAxis& axis) {
        double emu = double(geometry.offset(row,static_cast<uint32_t>(axis.first)));
        edges_.push_back({emu,0});
        for (size_t i = 0; i < axis.sizes.size(); ++i) {
            auto size = geometry.size(row,static_cast<uint32_t>(axis.first+i));
            if (size <= 0) continue;
            emu += double(size);
            edges_.push_back({emu,edges_.back().y+axis.sizes[i]});
        }
    }

    double Extent() const { return edges_.back().y; }

    double Map(double emu) const {
        if (edges_.size() < 2) return 0;
        auto it = std::lower_bound(edges_.begin()+1,edges_.end()-1,emu,
            [](Point p, double v) { return p.x < v; });
        auto a = *(it-1);
        return a.y + (emu-a.x)*(it->y-a.y)/(it->x-a.x);
    }
private:
    std::vector<Point> edges_;
};

bool ReadChart(Object& o, const fm::Workbook& wb, size_t sheet) {
    auto model = fm::get_chart(wb,sheet,static_cast<uint32_t>(o.id));
    return model && ProjectChart(o,wb,sheet,model.value());
}
} // namespace

bool ProjectChart(graphics::Object& o, const fm::Workbook& wb, size_t sheet, const fm::ChartModel& model) {
    if (model.plots.size() != 1) return false;
    const auto& plot = model.plots.front();
    if (plot.grouping == fm::ChartGrouping::kStacked || plot.grouping == fm::ChartGrouping::kPercentStacked)
        return false;
    Chart chart;
    using Type = fm::ChartPlotType;
    switch (plot.type) {
        case Type::kBar: chart.plot = plot.bar_dir == fm::ChartBarDirection::kBar ? Plot::Bar : Plot::Column; break;
        case Type::kLine: chart.plot = Plot::Line; break;
        case Type::kArea: chart.plot = Plot::Area; break;
        case Type::kScatter: chart.plot = Plot::Scatter; break;
        case Type::kPie: chart.plot = Plot::Pie; break;
        case Type::kDoughnut: chart.plot = Plot::Doughnut; chart.hole = plot.hole_size.value_or(50)/100.; break;
        default: return false;
    }
    auto data = fm::resolve_chart_data(wb,sheet,model);
    if (!data || !data.value().unresolved.empty()) return false;
    for (const auto& source : data.value().series) {
        if (source.filtered) continue;
        Series series;
        series.name = source.name.value_or("");
        for (const auto& spec : plot.series) {
            if (spec.idx != source.idx) continue;
            const auto& color = chart.plot == Plot::Scatter && spec.marker && spec.marker->fill.color ?
                spec.marker->fill.color : chart.plot == Plot::Line ? spec.line.color : spec.fill.color;
            if (color && color->resolved_argb) series.color = *color->resolved_argb & 0xffffff;
            break;
        }
        auto append = [&](fm::ChartPointState state, Point p) {
            series.points.push_back(state == fm::ChartPointState::kValue ? std::optional<Point>(p) : std::nullopt);
        };
        for (const auto& p : source.xy) append(p.state,{p.x,p.y});
        for (const auto& p : source.points) append(p.state,{double(series.points.size()),p.value});
        chart.series.push_back(std::move(series));
    }
    if (chart.series.empty() || ((chart.plot == Plot::Pie || chart.plot == Plot::Doughnut) &&
        chart.series.size() != 1)) return false;
    chart.categories = std::move(data.value().categories.labels);
    o.text.value = data.value().title_text.value_or("");
    o.text.vertical = Align::Start;
    if (model.legend.present) chart.legend = static_cast<Legend>(model.legend.position);
    chart.overlay = model.legend.overlay;
    for (const auto& axis : model.axes) {
        const bool horizontal = axis.position == fm::ChartAxisPosition::kTop ||
            axis.position == fm::ChartAxisPosition::kBottom;
        for (const auto& title : data.value().axis_title_texts)
            if (title.axis_id == axis.id) (horizontal ? chart.horizontal : chart.vertical) = title.text;
    }
    const auto& fill = model.chart_area.fill;
    o.style.fill = fill.color ? fill.color->resolved_argb.value_or(0x18202b) & 0xffffff : 0x18202b;
    const auto rgb = *o.style.fill;
    if (299*(rgb >> 16)+587*((rgb >> 8)&255)+114*(rgb&255) > 140000) o.text.color = 0x181818;
    o.content = std::move(chart);
    return true;
}

namespace {
bool ReadShape(Object& o, const fm::Workbook& wb, size_t sheet, const fm::ShapeInfo& shape,
               double sx, double sy) {
    auto& name = shape.prst;
    if (shape.text_box) o.content = Shape::TextBox;
    else if (name == "rect") o.content = Shape::Rectangle;
    else if (name == "roundRect") o.content = Shape::Rounded;
    else if (name == "ellipse") o.content = Shape::Ellipse;
    else if (name == "triangle") o.content = Shape::Triangle;
    else if (name == "diamond") o.content = Shape::Diamond;
    else if (name == "line" || shape.object.kind == fm::DrawingObjectKind::kConnector) {
        Path path;
        if (name.find("Connector") != std::string::npos) path.kind = Path::Kind::Connector;
        if (name.find("bentConnector") == 0) path.vertices = {{0,0},{.5,0},{.5,1},{1,1}};
        for (auto& p : path.vertices) {
            if (shape.flip_h) p.x = 1-p.x;
            if (shape.flip_v) p.y = 1-p.y;
        }
        auto arrow = [](auto end) { return end && end->type != fm::ChartLineEndType::kNone; };
        if (arrow(shape.paint_line.head_end) || arrow(shape.paint_line.tail_end)) {
            path.kind = Path::Kind::Arrow;
            if (arrow(shape.paint_line.head_end)) std::reverse(path.vertices.begin(),path.vertices.end());
        }
        o.content = std::move(path);
    } else return false;
    o.rotation = shape.rotation/60000.;
    o.text.value = shape.text;
    const auto& props = shape.text_props;
    o.text.horizontal = props.align == fm::ShapeTextAlign::kLeft ? Align::Start :
        props.align == fm::ShapeTextAlign::kRight ? Align::End : Align::Center;
    o.text.vertical = props.anchor == fm::ShapeTextAnchor::kTop ? Align::Start :
        props.anchor == fm::ShapeTextAnchor::kBottom ? Align::End : Align::Center;
    o.text.left = props.inset_left_pt.value_or(0)*sx;
    o.text.right = props.inset_right_pt.value_or(0)*sx;
    o.text.top = props.inset_top_pt.value_or(0)*sy;
    o.text.bottom = props.inset_bottom_pt.value_or(0)*sy;
    auto style = fm::shape_effective_style(wb,sheet,shape.object.object_id);
    if (style && style.value()) {
        auto& paint = *style.value();
        auto color = [](const auto& part, std::optional<Color> fallback) -> std::optional<Color> {
            if (part.none || part.alpha == 0) return {};
            if (part.color && part.color->resolved_argb) return *part.color->resolved_argb & 0xffffff;
            return fallback;
        };
        o.style.fill = color(paint.fill,{});
        o.style.outline = color(paint.line,o.style.outline);
        if (paint.line.width_emu)
            o.style.weight = std::max(1.,double(*paint.line.width_emu)/fm::kEmuPerPoint*sx);
        if (paint.font_color.resolved_argb) o.text.color = *paint.font_color.resolved_argb & 0xffffff;
    }
    return true;
}
} // namespace

graphics::Document SheetGraphics(const fm_workbook& book, size_t sheet,
    const DrawingAxis& columns, const DrawingAxis& rows) {
    graphics::Document doc;
    if (!book.wb || sheet >= book.wb->sheet_count()) throw std::out_of_range("Missing drawing sheet");
    const auto& wb = *book.wb;
    auto drawings = fm::list_drawing_objects(wb,sheet);
    if (!drawings) throw std::runtime_error("Cannot read sheet drawings");
    if (drawings.value().empty()) return doc;
    fm::Geometry geometry(wb,wb.sheet(sheet));
    Axis x(geometry,false,columns), y(geometry,true,rows);
    auto shapes = fm::list_shapes(wb,sheet);
    std::unordered_map<uint32_t,const fm::ShapeInfo*> by_id;
    if (shapes) for (auto& s : shapes.value()) by_id.emplace(s.object.object_id,&s);
    for (const auto& drawing : drawings.value()) {
        if (drawing.hidden) continue;
        if (!drawing.object_id) throw std::runtime_error("Missing drawing identifier");
        auto position = [&](const fm::AnchorPoint& marker) {
            return Point{double(geometry.offset(false,marker.col))+double(marker.col_off),
                         double(geometry.offset(true,marker.row))+double(marker.row_off)};
        };
        auto a = position(drawing.from);
        auto b = drawing.anchor_kind == fm::AnchorKind::kTwoCell ? position(drawing.to) :
            Point{a.x+double(drawing.cx),a.y+double(drawing.cy)};
        Object o;
        o.id = drawing.object_id;
        o.box = {x.Map(a.x),y.Map(a.y),std::max(1.,x.Map(b.x)-x.Map(a.x)),std::max(1.,y.Map(b.y)-y.Map(a.y))};
        // Cull before asking Formulon to resolve series and theme styles.
        const double radius = std::hypot(o.box.width,o.box.height)/2 + 8;
        const double cx = o.box.x + o.box.width/2, cy = o.box.y + o.box.height/2;
        if (cx+radius < 0 || cy+radius < 0 || cx-radius > x.Extent() || cy-radius > y.Extent()) continue;
        bool supported = false;
        auto it = by_id.find(drawing.object_id);
        if (it != by_id.end())
            supported = ReadShape(o,wb,sheet,*it->second,o.box.width*fm::kEmuPerPoint/std::max(1.,b.x-a.x),
                o.box.height*fm::kEmuPerPoint/std::max(1.,b.y-a.y));
        else if (drawing.kind == fm::DrawingObjectKind::kChart) supported = ReadChart(o,wb,sheet);
        if (!supported) {
            o.style.outline = 0xffbb55;
            o.text.value = "[Unsupported] " + drawing.name;
        }
        doc.Add(std::move(o));
    }
    return doc;
}

// Shift both markers together for a move. A resize changes only the far
// marker or the explicit extent, retaining editAs and existing offsets.
bool AdjustDrawing(fm_workbook& book, size_t sheet, uint32_t id, int dx, int dy, bool resize) {
    if (!book.wb || sheet >= book.wb->sheet_count() || !id ||
        !((dx == 0 && (dy == 1 || dy == -1)) || (dy == 0 && (dx == 1 || dx == -1)))) return false;
    auto& wb = *book.wb;
    const auto& protection = wb.sheet(sheet).protection();
    if (protection.enabled && protection.objects) return false;
    auto drawings = fm::list_drawing_objects(wb,sheet);
    if (!drawings) return false;
    for (auto& d : drawings.value()) {
        if (d.object_id != id || d.hidden) continue;
        if (d.kind != fm::DrawingObjectKind::kShape && d.kind != fm::DrawingObjectKind::kConnector &&
            d.kind != fm::DrawingObjectKind::kChart) return false;
        fm::DrawingCommonPatch patch;
        auto& a = patch.anchor;
        const bool row = dy != 0;
        const int delta = row ? dy : dx;
        if (d.anchor_kind == fm::AnchorKind::kAbsolute) return false;
        const auto start = row ? d.from.row : d.from.col;
        const auto limit = row ? fm::Sheet::kMaxRows : fm::Sheet::kMaxCols;
        if (!resize) {
            if ((!start && delta < 0) || (start >= limit-1 && delta > 0)) return false;
            (row ? a.from_row : a.from_col) = static_cast<uint32_t>(int64_t(start)+delta);
        }
        if (d.anchor_kind == fm::AnchorKind::kTwoCell) {
            const int64_t end = int64_t(row ? d.to.row : d.to.col)+delta;
            if (end < 0 || end >= int64_t(limit) || (resize && end < start)) return false;
            if (resize && end == start && (row ? d.to.row_off <= d.from.row_off : d.to.col_off <= d.from.col_off))
                return false;
            (row ? a.to_row : a.to_col) = static_cast<uint32_t>(end);
        } else if (resize) {
            fm::Geometry geometry(wb,wb.sheet(sheet));
            const auto size = row ? d.cy : d.cx;
            if (size <= 0 || size > 2147483647 || start >= limit) return false;
            auto extent = size + delta*geometry.size(row,start);
            if (extent <= 0 || extent == size) return false;
            (row ? a.height_emu : a.width_emu) = extent;
        }
        return fm::update_drawing(wb,sheet,id,patch).has_value();
    }
    return false;
}

} // namespace textlt
