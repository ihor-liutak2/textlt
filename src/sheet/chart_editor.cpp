#include "sheet/chart_editor.hpp"
#include "sheet/chart_projection.hpp"
#include "sheet/pivot_calculation.hpp"

#include <c_api/parts/common.h>
#include <chart/chart_edit.h>
#include <chart/chart_template.h>
#include <chart/chart_xml.h>
#include <drawing/drawing_geometry.h>
#include <pugixml.hpp>

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace textlt {
namespace {
namespace fm = formulon;
using Kind = fm::ChartInsertKind;
using Source = fm::ChartSeriesSource;
constexpr int64_t emu = 9525; // 96 dpi logical pixel

template<class T>
T Require(fm::Expected<T,fm::Error> result) {
    if (!result) throw std::runtime_error(result.error().message);
    if constexpr (!std::is_void_v<T>) return result.take();
}

const fm::Workbook& Check(const fm_workbook& book, size_t sheet) {
    if (!book.wb || sheet >= book.wb->sheet_count()) throw std::runtime_error("Worksheet unavailable");
    const auto& protection = book.wb->sheet(sheet).protection();
    if (protection.enabled && protection.objects) throw std::runtime_error("Drawing objects are protected");
    return *book.wb;
}

std::string Hex(const std::optional<fm::DrawingColor>& color) {
    if (!color || !color->resolved_argb) return {};
    std::ostringstream out;
    out << std::uppercase << std::hex << std::setw(6) << std::setfill('0') << (*color->resolved_argb & 0xffffff);
    return out.str();
}

int Number(const std::string& text, int max, const char* message, int base = 10) {
    int n = 0;
    auto end = text.data()+text.size();
    auto parsed = std::from_chars(text.data(),end,n,base);
    if (parsed.ec != std::errc{} || parsed.ptr != end || n < (base == 16 ? 0 : 1) || n > max)
        throw std::runtime_error(message);
    return n;
}

fm::DrawingColor Color(const std::string& text) {
    if (text.size() != 6) throw std::runtime_error("Use six hex digits for color");
    fm::DrawingColor c;
    c.base.kind = fm::ColorSpec::Kind::kRgb;
    c.base.rgb = 0xff000000u | Number(text,0xffffff,"Invalid RGB color",16);
    c.resolved_argb = c.base.rgb;
    return c;
}

auto Paint(const std::string& text) {
    using Field = fm::ChartPatchField<fm::DrawingColor>;
    return text.empty() ? Field::Clear() : Field::Set(Color(text));
}

bool Horizontal(const fm::ChartAxis& axis) {
    return axis.position == fm::ChartAxisPosition::kTop || axis.position == fm::ChartAxisPosition::kBottom;
}

std::string TitleText(const fm::ChartTitle& title) {
    return title.kind == fm::ChartTitleKind::kRef ? "=" + title.ref_formula : title.text;
}

fm::ChartTitle Title(const std::string& text) {
    fm::ChartTitle result;
    if (!text.empty() && text.front() == '=') {
        result.kind = fm::ChartTitleKind::kRef;
        result.ref_formula = text.substr(1);
    } else if (!text.empty()) {
        result.kind = fm::ChartTitleKind::kText;
        result.text = text;
    }
    return result;
}

bool SourceChanged(const ChartSettings& a, const ChartSettings& b) {
    return a.range != b.range || a.direction != b.direction || a.header_row != b.header_row ||
        a.header_column != b.header_column;
}

fm::ChartInsertOptions Options(const ChartSettings& s) {
    if (s.type < 0 || s.type > static_cast<int>(Kind::kDoughnut) ||
        s.direction < 0 || s.direction > 2 || s.header_row < 0 || s.header_row > 2 ||
        s.header_column < 0 || s.header_column > 2 || s.legend < 0 || s.legend > 5)
        throw std::runtime_error("Invalid chart settings");
    fm::ChartInsertOptions options;
    options.kind = static_cast<Kind>(s.type);
    if (options.kind == Kind::kLine || options.kind == Kind::kArea) options.grouping = fm::ChartGrouping::kStandard;
    options.source = s.range;
    options.direction = static_cast<fm::ChartSeriesDirection>(s.direction);
    options.header_row = static_cast<fm::ChartHeaderMode>(s.header_row);
    options.header_column = static_cast<fm::ChartHeaderMode>(s.header_column);
    options.legend = static_cast<fm::ChartLegendPosition>(s.legend);
    auto anchor = ParsePivotRange(s.anchor);
    if (!anchor || !anchor->IsSingleCell()) throw std::runtime_error("Enter a cell for Position");
    options.placement.row = static_cast<uint32_t>(anchor->First().row);
    options.placement.col = static_cast<uint32_t>(anchor->First().column);
    options.placement.width_emu = Number(s.width,225457,"Invalid width")*emu;
    options.placement.height_emu = Number(s.height,225457,"Invalid height")*emu;
    return options;
}

ChartSeriesFields Fields(const fm::ChartSeries& s, Kind kind) {
    ChartSeriesFields fields;
    if (!s.name.formula.empty()) fields.name = "=" + s.name.formula;
    else if (!s.name.literal.empty()) fields.name = s.name.literal.front().text;
    fields.categories = (kind == Kind::kScatter ? s.x : s.cat).formula;
    fields.values = (kind == Kind::kScatter ? s.y : s.val).formula;
    fields.color = Hex(kind == Kind::kLine ? s.line.color : s.fill.color);
    if (kind == Kind::kScatter && s.marker && s.marker->fill.color)
        fields.color = Hex(s.marker->fill.color);
    return fields;
}

// Use one patch for both the transient chart model and the native writer.
fm::ChartSeriesPatch SeriesPatch(const ChartSeriesEdit& edit, Kind kind) {
    fm::ChartSeriesPatch patch;
    const auto& f = edit.fields;
    if (edit.added || f.name != edit.initial.name) {
        if (f.name.empty()) patch.name = Source::None();
        else if (f.name.front() == '=') patch.name = Source::Ref(f.name.substr(1));
        else {
            fm::ChartValue name;
            name.kind = fm::ChartValue::Kind::kText;
            name.text = f.name;
            patch.name = Source::Literal({name});
        }
    }
    if (edit.added || f.categories != edit.initial.categories)
        (kind == Kind::kScatter ? patch.x : patch.cat) =
            f.categories.empty() ? Source::None() : Source::Ref(f.categories);
    if (edit.added || f.values != edit.initial.values) {
        if (f.values.empty()) throw std::runtime_error("Enter a values range for the series");
        (kind == Kind::kScatter ? patch.y : patch.val) = Source::Ref(f.values);
    }
    if (f.color != edit.initial.color) {
        (kind == Kind::kLine ? patch.line.color : patch.fill.color) = Paint(f.color);
        if (kind == Kind::kScatter) {
            fm::ChartMarkerPatch marker;
            marker.fill.color = marker.line.color = patch.fill.color;
            patch.marker = decltype(patch.marker)::Set(marker);
        }
    }
    return patch;
}

void Override(fm::ChartDataSource& field, const std::optional<Source>& source) {
    if (!source) return;
    field = {};
    field.kind = source->kind;
    field.formula = source->formula;
    field.literal = source->literal;
    field.point_count = static_cast<uint32_t>(field.literal.size());
}

void Restore(fm::Workbook& wb, size_t sheet, const ChartChange& change) {
    if (change.snapshot.empty()) Require(fm::remove_drawing(wb,sheet,change.id));
    else Require(fm::restore_drawing(wb,sheet,change.snapshot.data(),change.snapshot.size(),0));
}
} // namespace

std::vector<uint32_t> SheetCharts(const fm_workbook& book, size_t sheet) {
    std::vector<uint32_t> result;
    for (const auto& drawing : Require(fm::list_drawing_objects(Check(book,sheet),sheet)))
        if (drawing.kind == fm::DrawingObjectKind::kChart && !drawing.hidden) result.push_back(drawing.object_id);
    return result;
}

ChartChange CaptureChart(const fm_workbook& book, size_t sheet, uint32_t id) {
    const auto& wb = Check(book,sheet);
    Require(fm::get_chart(wb,sheet,id));
    return {id,Require(fm::snapshot_drawing(wb,sheet,id))};
}

ChartChange DeleteChart(fm_workbook& book, size_t sheet, uint32_t id) {
    auto result = CaptureChart(book,sheet,id);
    Require(fm::remove_drawing(*book.wb,sheet,id));
    result.expected_present = false;
    return result;
}

void ReplayChart(fm_workbook& book, size_t sheet, ChartChange& change) {
    const auto ids = SheetCharts(book,sheet);
    const bool exists = std::find(ids.begin(),ids.end(),change.id) != ids.end();
    if (exists != change.expected_present) throw std::runtime_error("Chart history conflicts with a worksheet change");
    ChartChange inverse{change.id,{}};
    if (exists) inverse = CaptureChart(book,sheet,change.id);
    inverse.expected_present = !change.snapshot.empty();
    Restore(*book.wb,sheet,change);
    change = std::move(inverse);
}

ChartEditor::ChartEditor(const fm_workbook& book, size_t sheet, uint32_t id, const CellRange& selection)
    : sheet_(sheet), id_(id) {
    const auto& wb = Check(book,sheet);
    auto& s = settings;
    if (!id) {
        s.range = PivotRangeLabel(selection);
        s.anchor = PivotAddress({selection.First().row,std::min(Sheet::kMaxColumns-1,selection.Last().column+1)});
    } else {
        auto model = Require(fm::get_chart(wb,sheet,id));
        if (model.plots.size() != 1 || model.is_chartex || model.is_pivot_chart || model.on_chartsheet)
            throw std::runtime_error("This chart cannot be edited safely");
        const auto& plot = model.plots.front();
        s.type = static_cast<int>(Require(fm::chart_insert_kind(plot.type,plot.bar_dir)));
        if (model.source) {
            s.range = model.source->range;
            s.direction = static_cast<int>(model.source->direction);
            s.header_row = model.source->header_row ? 1 : 2;
            s.header_column = model.source->header_column ? 1 : 2;
        }
        s.hole = std::to_string(plot.hole_size.value_or(50));
        s.title = TitleText(model.title);
        for (const auto& axis : model.axes)
            (Horizontal(axis) ? s.horizontal : s.vertical) = TitleText(axis.title);
        s.legend = model.legend.present ? static_cast<int>(model.legend.position) : 0;
        s.overlay = model.legend.overlay;
        s.background = Hex(model.chart_area.fill.color);
        s.anchor = PivotAddress({model.from.row,model.from.col});
        fm::Geometry geometry(wb,wb.sheet(sheet));
        auto extent = [&](bool row) {
            auto size = model.anchor_kind == fm::AnchorKind::kTwoCell ?
                geometry.span(row,model.from,model.to) : (row ? model.cy : model.cx);
            return std::to_string(std::max<int64_t>(1,(size+emu/2)/emu));
        };
        s.width = extent(false);
        s.height = extent(true);
    }
    original_ = s;
}

graphics::Object ChartEditor::Preview(const fm_workbook& book) {
    const auto& wb = Check(book,sheet_);
    const auto& s = settings;
    auto options = Options(s);
    fm::ChartModel model;
    if (!id_ || SourceChanged(s,original_)) {
        const auto split = Require(fm::split_chart_source(wb,sheet_,s.range,options.kind,options.direction,
            options.header_row,options.header_column));
        const auto xml = Require(fm::build_chart_xml(wb,options,split));
        pugi::xml_document doc;
        if (!doc.load_buffer(xml.data(),xml.size())) throw std::runtime_error("Cannot preview chart template");
        model = Require(fm::read_chart_model(wb,doc));
    } else {
        model = Require(fm::get_chart(wb,sheet_,id_));
        if (model.plots.size() != 1) throw std::runtime_error("The chart changed");
        if (s.type != original_.type) {
            auto& plot = model.plots.front();
            using Type = fm::ChartPlotType;
            constexpr Type types[]{Type::kBar,Type::kBar,Type::kLine,Type::kArea,Type::kPie,Type::kScatter,Type::kDoughnut};
            plot.type = types[s.type];
            plot.bar_dir = options.kind == Kind::kBar ? fm::ChartBarDirection::kBar : fm::ChartBarDirection::kCol;
            if ((options.kind == Kind::kScatter) != (static_cast<Kind>(original_.type) == Kind::kScatter))
                for (auto& item : plot.series) {
                    std::swap(item.cat,item.x);
                    std::swap(item.val,item.y);
                }
        }
    }
    if (options.kind == Kind::kPie || options.kind == Kind::kDoughnut) model.axes.clear();
    else if (model.axes.empty()) {
        model.axes.resize(2);
        model.axes[0].position = fm::ChartAxisPosition::kBottom;
        model.axes[1].position = fm::ChartAxisPosition::kLeft;
        model.axes[1].id = 1;
    }
    auto& plot = model.plots.at(0);
    // Scatter interprets the first numeric series as X when splitting a new
    // range. Refresh the generated series before applying individual edits.
    const bool splitChanged = (!id_ || SourceChanged(s,original_)) &&
        ((static_cast<Kind>(series_source_.type) == Kind::kScatter) != (options.kind == Kind::kScatter));
    if (!initialized_ || SourceChanged(series_source_,s) || splitChanged) {
        series.clear();
        for (const auto& spec : plot.series) {
            auto fields = Fields(spec,options.kind);
            series.push_back({fields,fields});
        }
        initialized_ = true;
        series_source_ = s;
    }
    size_t index = 0;
    std::vector<fm::ChartSeries> visible;
    for (const auto& edit : series) {
        auto item = edit.added ? fm::ChartSeries{} : std::move(plot.series.at(index++));
        if (edit.removed) continue;
        auto patch = SeriesPatch(edit,options.kind);
        Override(item.name,patch.name);
        Override(item.cat,patch.cat);
        Override(item.val,patch.val);
        Override(item.x,patch.x);
        Override(item.y,patch.y);
        if (edit.fields.color != edit.initial.color) {
            auto& paint = options.kind == Kind::kLine ? item.line.color : item.fill.color;
            if (edit.fields.color.empty()) paint.reset();
            else paint = Color(edit.fields.color);
            if (options.kind == Kind::kScatter && item.marker) item.marker->fill.color = paint;
        }
        item.idx = item.order = static_cast<uint32_t>(visible.size());
        visible.push_back(std::move(item));
    }
    if (visible.empty()) throw std::runtime_error("Include at least one series");
    plot.series = std::move(visible);
    if (options.kind == Kind::kDoughnut) {
        int hole = Number(s.hole,90,"Hole size must be 10 to 90");
        if (hole < 10) throw std::runtime_error("Hole size must be 10 to 90");
        plot.hole_size = static_cast<uint32_t>(hole);
    }
    model.title = Title(s.title);
    model.legend.present = s.legend != 0;
    model.legend.position = options.legend;
    model.legend.overlay = s.overlay;
    for (auto& axis : model.axes) axis.title = Title(Horizontal(axis) ? s.horizontal : s.vertical);
    if (!s.background.empty()) model.chart_area.fill.color = Color(s.background);
    else model.chart_area.fill.color.reset();
    graphics::Object object;
    object.style.outline.reset();
    object.box = {0,0,double(options.placement.width_emu/emu),double(options.placement.height_emu/emu)};
    if (!ProjectChart(object,wb,sheet_,model))
        throw std::runtime_error("Check series ranges and chart type. Pie and doughnut need one series.");
    return object;
}

ChartChange ChartEditor::Apply(fm_workbook& book) {
    Preview(book);
    auto& wb = *book.wb;
    const auto& s = settings;
    const auto options = Options(s);
    auto change = id_ ? CaptureChart(book,sheet_,id_) : ChartChange{Require(fm::insert_chart(wb,sheet_,options)),{}};
    const auto id = change.id;
    try {
        if (id_ && s.type != original_.type)
            Require(fm::set_chart_type(wb,sheet_,id,0,options.kind,options.grouping));
        if (id_ && SourceChanged(s,original_))
            Require(fm::set_chart_source(wb,sheet_,id,s.range,options.direction,options.header_row,options.header_column));
        auto model = Require(fm::get_chart(wb,sheet_,id));
        if (s.title != original_.title)
            Require(fm::set_chart_title(wb,sheet_,id,Title(s.title)));
        if (s.legend != original_.legend || s.overlay != original_.overlay) {
            fm::ChartLegendPatch legend;
            legend.position = options.legend;
            legend.overlay = s.overlay;
            Require(fm::set_chart_legend(wb,sheet_,id,legend));
        }
        for (const auto& axis : model.axes) {
            bool horizontal = Horizontal(axis);
            const auto& text = horizontal ? s.horizontal : s.vertical;
            if (text == (horizontal ? original_.horizontal : original_.vertical)) continue;
            fm::ChartAxisPatch patch;
            using Field = fm::ChartPatchField<fm::ChartTitle>;
            patch.title = text.empty() ? Field::Clear() : Field::Set(Title(text));
            Require(fm::set_chart_axis(wb,sheet_,id,axis.id,patch));
        }
        if (s.background != original_.background) {
            fm::ChartDisplayPatch patch;
            patch.chart_area.fill.color = Paint(s.background);
            Require(fm::set_chart_display(wb,sheet_,id,patch));
        }
        if (options.kind == Kind::kDoughnut && (s.hole != original_.hole || !id_ || s.type != original_.type)) {
            fm::ChartPlotPatch patch;
            patch.hole_size = Number(s.hole,90,"Invalid hole size");
            Require(fm::set_chart_plot(wb,sheet_,id,0,patch));
        }
        size_t index = 0;
        std::vector<uint32_t> removed;
        for (const auto& edit : series) {
            const auto idx = edit.added ? 0 : model.plots.at(0).series.at(index++).idx;
            if (edit.removed) {
                if (!edit.added) removed.push_back(idx);
                continue;
            }
            const auto patch = SeriesPatch(edit,options.kind);
            if (edit.added) Require(fm::add_chart_series(wb,sheet_,id,0,patch));
            else if (patch.name || patch.cat || patch.val || patch.x || patch.y || edit.fields.color != edit.initial.color)
                Require(fm::set_chart_series(wb,sheet_,id,0,idx,patch));
        }
        for (auto it = removed.rbegin(); it != removed.rend(); ++it)
            Require(fm::remove_chart_series(wb,sheet_,id,0,*it));
        if (id_ && (s.anchor != original_.anchor || s.width != original_.width || s.height != original_.height)) {
            if (model.anchor_kind == fm::AnchorKind::kAbsolute)
                throw std::runtime_error("Absolute chart placement cannot be changed");
            fm::DrawingAnchor anchor;
            anchor.anchor_kind = model.anchor_kind;
            anchor.edit_as = model.edit_as;
            anchor.row = options.placement.row;
            anchor.col = options.placement.col;
            anchor.row_off = model.from.row_off;
            anchor.col_off = model.from.col_off;
            if (s.width != original_.width) anchor.width_emu = options.placement.width_emu;
            if (s.height != original_.height) anchor.height_emu = options.placement.height_emu;
            Require(fm::set_drawing_anchor(wb,sheet_,id,anchor));
        }
        if (id_ && Require(fm::snapshot_drawing(wb,sheet_,id)) == change.snapshot) change.id = 0;
    } catch (...) {
        Restore(wb,sheet_,change);
        throw;
    }
    return change;
}

} // namespace textlt
