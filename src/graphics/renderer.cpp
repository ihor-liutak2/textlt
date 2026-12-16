#include "graphics/renderer.hpp"

#include <ftxui/dom/node.hpp>
#include <ftxui/screen/screen.hpp>
#include <ftxui/screen/string.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace textlt::graphics {
namespace {

constexpr Color palette[] = {0x5599ff,0xff924d,0x60cd86,0xe971af,0xffda55,0xae83fc};
constexpr double tau = 6.283185307179586;
using Points = std::vector<Point>;
const Points corners{{0,0},{1,0},{1,1},{0,1}};

ftxui::Color Ink(Color c) {
    return ftxui::Color::RGB((c >> 16) & 255, (c >> 8) & 255, c & 255);
}

Points Outline(Shape s) {
    if (s == Shape::Triangle) return {{.5,0},{1,1},{0,1}};
    if (s == Shape::Diamond) return {{.5,0},{1,.5},{.5,1},{0,.5}};
    if (s != Shape::Ellipse && s != Shape::Rounded) return corners;
    Points result;
    const double r = s == Shape::Rounded ? .15 : .5;
    for (int q = 0; q < 4; ++q) {
        auto p = corners[q];
        for (int i = 0; i <= 16; ++i) {
            const double a = tau*(.5 + q*.25 + i/64.);
            result.push_back({r + p.x*(1-2*r) + r*std::cos(a), r + p.y*(1-2*r) + r*std::sin(a)});
        }
    }
    return result;
}

double Offset(Align a, double space) {
    return a == Align::Start ? 0 : a == Align::End ? space : space/2;
}

class Painter {
public:
    explicit Painter(Viewport v) : w(v.columns*2), h(v.rows*4), ascii(v.ascii), canvas(w,h) {}
    int w, h;
    bool ascii;
    ftxui::Canvas canvas;

    void Dot(int x, int y, Color c) {
        if (ascii) canvas.DrawText(x,y,"#",Ink(c));
        else canvas.DrawPoint(x,y,true,Ink(c));
    }

    // Clip in parameter space before stepping, including nearly horizontal segments.
    void Line(Point a, Point b, Color c, double weight = 1) {
        double start = 0, end = 1;
        const double dx = b.x-a.x, dy = b.y-a.y;
        auto clip = [&](double p, double d, int limit) {
            if (!std::isfinite(p) || !std::isfinite(d)) return false;
            if (!d) return p >= 0 && p <= limit;
            double l = -p/d, r = (limit-p)/d;
            if (l > r) std::swap(l,r);
            start = std::max(start,l);
            end = std::min(end,r);
            return start <= end;
        };
        if (!clip(a.x,dx,w) || !clip(a.y,dy,h)) return;
        const int steps = 1 + int(std::min<double>(w+h, (end-start)*std::max(std::abs(dx),std::abs(dy))));
        const int radius = int(std::min(8.,weight/2));
        for (int i = 0; i <= steps; ++i) {
            const double t = start + (end-start)*i/steps;
            int x = int(std::clamp(a.x+t*dx,0.,w-1.));
            int y = int(std::clamp(a.y+t*dy,0.,h-1.));
            for (int j = std::max(0,y-radius); j <= std::min(h-1,y+radius); ++j)
                for (int k = std::max(0,x-radius); k <= std::min(w-1,x+radius); ++k) Dot(k,j,c);
        }
    }

    void PolygonDots(Points p, const Transform& t, Style style, bool closed = true) {
        if (p.empty()) return;
        double low = h, high = 0;
        for (auto& v : p) {
            v = t.Map(v);
            if (!std::isfinite(v.x) || !std::isfinite(v.y)) return;
            low = std::min(low,v.y);
            high = std::max(high,v.y);
        }
        if (closed && style.fill) {
            std::vector<double> cuts;
            for (int y = int(std::clamp(low,0.,double(h))); y < std::min(high,double(h)); ++y) {
                cuts.clear();
                Point a = p.back();
                for (Point b : p) {
                    if ((a.y > y) != (b.y > y)) {
                        double x = a.x + (y-a.y)/(b.y-a.y)*(b.x-a.x);
                        if (std::isfinite(x)) cuts.push_back(x);
                    }
                    a = b;
                }
                std::sort(cuts.begin(),cuts.end());
                for (size_t i = 1; i < cuts.size(); i += 2)
                    for (int x = int(std::clamp(cuts[i-1],0.,double(w))); x < std::min(cuts[i],double(w)); ++x)
                        Dot(x,y,*style.fill);
            }
        }
        if (style.outline && style.weight > 0) {
            if (closed) Line(p.back(),p.front(),*style.outline,style.weight);
            for (size_t i = 1; i < p.size(); ++i) Line(p[i-1],p[i],*style.outline,style.weight);
        }
    }

    void Label(const Object& o, const Transform& t) {
        const auto& text = o.text;
        if (text.value.empty()) return;
        const double left = text.left/o.box.width, top = text.top/o.box.height;
        const double width = 1-left-text.right/o.box.width, height = 1-top-text.bottom/o.box.height;
        auto center = t.Map({left+width/2,top+height/2});
        double cols = std::floor(width*std::hypot(t.x.x,t.x.y)/2);
        double rows = std::floor(height*std::hypot(t.y.x,t.y.y)/4);
        if (!(cols >= 1 && rows >= 1)) return;
        std::istringstream lines(text.value);
        double count = 1 + std::count(text.value.begin(),text.value.end(),'\n');
        double y = center.y/4 - rows/2 + Offset(text.vertical,std::max(0.,rows-count));
        std::string line;
        for (int i = 0; i < rows && std::getline(lines,line); ++i, ++y) {
            if (!(y >= 0 && y < h/4)) continue;
            for (auto& c : line) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
            auto glyphs = ftxui::Utf8ToGlyphs(line);
            double x = center.x/2 - cols/2 + Offset(text.horizontal,std::max(0.,cols-glyphs.size()));
            for (size_t j = 0; j < glyphs.size() && j < cols; ++j, ++x) {
                int span = j+1 < glyphs.size() && glyphs[j+1].empty() ? 2 : 1;
                if (glyphs[j].empty() || !(x >= 0 && std::floor(x)+span <= w/2 && j+span <= cols)) continue;
                const auto glyph = ascii && static_cast<unsigned char>(glyphs[j][0]) >= 128 ? "?" : glyphs[j];
                canvas.DrawText(int(x)*2,int(y)*4,glyph,Ink(text.color));
            }
        }
    }

    void PlotChart(const Chart&, const Transform&);

    // A chart background owns the cell background. Painting it as dots would
    // saturate the Braille mask before the series are drawn.
    void ChartBackground(const Object& object, const Transform& t) {
        auto style = object.style;
        if (style.fill) {
            ftxui::Cell cell;
            cell.character = " ";
            cell.background_color = Ink(*style.fill);
            for (int y = 0; y < h; y += 4)
                for (int x = 0; x < w; x += 2)
                    if (Rect{}.Contains(t.Inverse({x+1.,y+2.}))) canvas.DrawCell(x,y,cell);
            style.fill.reset();
        }
        PolygonDots(corners,t,style);
    }

    static Color SliceColor(const Chart& chart, size_t i) {
        return i == 0 ? chart.series.front().color.value_or(palette[0]) : palette[i%6];
    }

    void ChartLayout(const Chart& chart, const Transform& t, bool title, Color textColor) {
        const double rows = std::hypot(t.y.x,t.y.y)/4;
        const double cols = std::hypot(t.x.x,t.x.y)/2;
        if (!std::isfinite(rows) || !std::isfinite(cols)) return;
        const double line = 1.1/std::max(1.,rows);
        double top = title ? std::min(.25,line+.03) : .04, bottom = .96, left = .04, right = .96;
        const bool side = chart.legend == Legend::Left || chart.legend == Legend::Right ||
            chart.legend == Legend::TopRight;
        const bool legend = chart.legend != Legend::None && rows >= 5 && cols >= 12;
        const bool axes = rows >= 8 && chart.plot != Plot::Pie && chart.plot != Plot::Doughnut;
        const double axisY = top;
        if (axes && !chart.vertical.empty()) top += line;
        if (axes && !chart.horizontal.empty()) bottom -= line;
        const double legendY = chart.legend == Legend::Bottom ? bottom-line : top;
        if (legend && !chart.overlay) {
            if (chart.legend == Legend::Left) left += .28;
            else if (side) right -= .28;
            else if (chart.legend == Legend::Bottom) bottom -= line;
            else top += line;
        }
        const bool labels = axes && rows >= 10 && cols >= 24 &&
            chart.plot != Plot::Scatter && !chart.categories.empty();
        const bool bar = chart.plot == Plot::Bar;
        const double labelWidth = std::min(.2,12/std::max(1.,cols));
        if (labels) {
            if (bar) left += labelWidth;
            else bottom -= line;
        }
        PlotChart(chart,t.Local({left,top,right-left,bottom-top},0));
        auto caption = [&](std::string value, double x, double y, double width, Color ink) {
            Object label;
            label.text.value = std::move(value);
            label.text.color = ink;
            Label(label,t.Local({x,y,width,line},0));
        };
        if (axes) {
            caption(chart.vertical,.04,axisY,.92,textColor);
            caption(chart.horizontal,.04,.96-line,.92,textColor);
        }
        if (labels) {
            const auto count = chart.categories.size();
            const double step = (bar ? bottom-top : right-left)/count;
            const double spacing = bar ? line : 8/cols;
            const auto stride = std::max<size_t>(1,static_cast<size_t>(std::ceil(spacing/step)));
            for (size_t i = 0; i < count; i += stride) {
                const double offset = (i+.5)*step;
                if (bar) caption(chart.categories[i],left-labelWidth,top+offset-line/2,labelWidth,textColor);
                else {
                    const double width = std::min(step*stride,2*std::min(offset,right-left-offset));
                    caption(chart.categories[i],left+offset-width/2,bottom,width,textColor);
                }
            }
        }
        if (!legend) return;
        const bool radial = chart.plot == Plot::Pie || chart.plot == Plot::Doughnut;
        const auto count = radial && !chart.series.empty() ? chart.series.front().points.size() : chart.series.size();
        const auto shown = std::min(count,static_cast<size_t>(std::min(1000.,side ? rows*.65 : std::max(1.,cols/10))));
        for (size_t i = 0; i < shown; ++i) {
            auto name = radial ? (i < chart.categories.size() ? chart.categories[i] : "") : chart.series[i].name;
            if (name.empty()) name = (radial ? "" : "Series ") + std::to_string(i+1);
            const double width = side ? .27 : .92/shown;
            const double x = side ? (chart.legend == Legend::Left ? .02 : .71) : .04+width*i;
            auto ink = radial ? SliceColor(chart,i) : chart.series[i].color.value_or(palette[i%6]);
            caption((ascii ? "* " : "■ ") + name,x,legendY+(side ? i*line : 0),width,ink);
        }
    }

    void Paint(const Object& o, Transform parent) {
        auto t = parent.Local(o.box,o.rotation);
        if (auto group = std::get_if<Group>(&o.content)) {
            auto local = t.Local({0,0,1/group->width,1/group->height},0);
            for (const auto& child : o.children) Paint(child,local);
        } else if (auto path = std::get_if<Path>(&o.content)) {
            const auto& p = path->vertices;
            PolygonDots(p,t,o.style,false);
            if (path->kind == Path::Kind::Arrow && p.size() >= 2 && o.style.outline) {
                auto a = t.Map(p[p.size()-2]), b = t.Map(p.back());
                double angle = std::atan2(a.y-b.y,a.x-b.x);
                for (double d : {-.5,.5})
                    Line(b,{b.x+5*std::cos(angle+d),b.y+5*std::sin(angle+d)},*o.style.outline);
            }
        } else if (auto poly = std::get_if<Polygon>(&o.content)) PolygonDots(poly->vertices,t,o.style);
        else if (auto chart = std::get_if<Chart>(&o.content)) {
            ChartBackground(o,t);
            ChartLayout(*chart,t,!o.text.value.empty(),o.text.color);
        } else PolygonDots(Outline(std::get<Shape>(o.content)),t,o.style);
        Label(o,t);
    }
};

void Painter::PlotChart(const Chart& chart, const Transform& t) {
    const auto kind = chart.plot;
    if (chart.series.empty()) return;
    auto valid = [](const std::optional<Point>& p) { return p && std::isfinite(p->x) && std::isfinite(p->y); };
    if (kind == Plot::Pie || kind == Plot::Doughnut) {
        const auto& points = chart.series.front().points;
        double total = 0;
        for (auto& p : points) if (valid(p)) total += std::abs(p->y);
        if (!total || !std::isfinite(total)) return;
        double angle = -tau/4;
        for (size_t i = 0; i < points.size(); ++i) {
            if (!valid(points[i]) || !points[i]->y) continue;
            double arc = std::abs(points[i]->y)/total*tau;
            int steps = 1 + int(arc*16);
            Points sector;
            for (int j = 0; j <= steps; ++j) {
                double a = angle + arc*j/steps;
                sector.push_back({.5+.5*std::cos(a),.5+.5*std::sin(a)});
            }
            double r = kind == Plot::Pie ? 0 : std::clamp(chart.hole,0.,1.);
            for (int j = steps; j >= 0; --j)
                sector.push_back({.5+r*(sector[j].x-.5),.5+r*(sector[j].y-.5)});
            PolygonDots(std::move(sector),t,{SliceColor(chart,i),std::nullopt});
            angle += arc;
        }
        return;
    }

    double low = 0, high = 0, left = std::numeric_limits<double>::max(), right = -left;
    size_t count = 0;
    for (const auto& series : chart.series) {
        count = std::max(count,series.points.size());
        for (const auto& p : series.points) if (valid(p)) {
            low = std::min(low,p->y);
            high = std::max(high,p->y);
            left = std::min(left,p->x);
            right = std::max(right,p->x);
        }
    }
    if (!count) return;
    if (high == low) high = 1;
    if (!std::isfinite(high-low)) return;
    const double zero = high/(high-low);
    auto map = [kind](double x, double y) { return kind == Plot::Bar ? Point{1-y,x} : Point{x,y}; };
    Line(t.Map(map(0,zero)),t.Map(map(1,zero)),0x999999);
    for (size_t s = 0; s < chart.series.size(); ++s) {
        const auto& series = chart.series[s];
        Color c = series.color.value_or(palette[s%6]);
        std::optional<Point> prev;
        for (size_t i = 0; i < series.points.size(); ++i) {
            auto p = series.points[i];
            if (!valid(p)) { prev.reset(); continue; }
            double y = (high-p->y)/(high-low);
            Point current{(i+.5)/count,y};
            if (kind == Plot::Column || kind == Plot::Bar) {
                double width = .8/count/chart.series.size();
                double x = (i+.1)/count + s*width;
                PolygonDots({map(x,zero),map(x,y),map(x+width,y),map(x+width,zero)},t,{c,c});
            } else if (kind == Plot::Scatter) {
                auto q = t.Map({right > left ? (p->x-left)/(right-left) : .5,y});
                Line(q,q,c,2);
            } else {
                if (prev && kind == Plot::Area)
                    PolygonDots({{prev->x,zero},*prev,current,{current.x,zero}},t,{c,c});
                else Line(t.Map(prev.value_or(current)),t.Map(current),c);
                prev = current;
            }
        }
    }
}

class OverlayNode final : public ftxui::Node {
public:
    explicit OverlayNode(ftxui::Canvas c) : canvas_(std::move(c)) {}
    void Render(ftxui::Screen& screen) override {
        for (int y = 0; y < canvas_.height()/4 && box_.y_min+y <= box_.y_max; ++y)
            for (int x = 0; x < canvas_.width()/2 && box_.x_min+x <= box_.x_max; ++x) {
                auto cell = canvas_.GetCell(x,y);
                if (cell.character.empty()) continue;
                auto& dest = screen.CellAt(box_.x_min+x,box_.y_min+y);
                if (cell.background_color == ftxui::Color::Default) cell.background_color = dest.background_color;
                dest = std::move(cell);
            }
    }
private:
    ftxui::Canvas canvas_;
};

} // namespace

Viewport Viewport::Fit(int columns, int rows, Rect world, double aspect) {
    if (columns <= 0 || rows <= 0 || !world.Valid() || !(aspect > 0 && std::isfinite(aspect)))
        throw std::invalid_argument("Invalid viewport");
    const double scale = std::min(columns/world.width,rows*aspect/world.height);
    const double sx = scale*2, sy = scale*4/aspect;
    return {columns,rows,{{columns-(world.x+world.width/2)*sx,rows*2.-(world.y+world.height/2)*sy},{sx,0},{0,sy}}};
}

ftxui::Canvas Render(const Document& document, Viewport view, Id selected) {
    if (view.columns < 0 || view.rows < 0 || view.columns > 1000000 || view.rows > 1000000 ||
        static_cast<std::int64_t>(view.columns)*view.rows > 4000000)
        throw std::invalid_argument("Invalid canvas dimensions");
    Painter painter(view);
    if (view.columns && view.rows) {
        for (const auto& o : document.Layers()) painter.Paint(o,view.dots);
        if (auto o = document.Find(selected)) {
            auto t = view.dots.Local(o->box,o->rotation);
            for (auto corner : corners) {
                auto p = t.Map(corner);
                if (p.x >= 0 && p.y >= 0 && p.x <= painter.w && p.y <= painter.h)
                    painter.canvas.DrawText(std::min(int(p.x),painter.w-1),std::min(int(p.y),painter.h-1),
                        view.ascii ? "+" : "■",ftxui::Color::Yellow);
            }
        }
    }
    return std::move(painter.canvas);
}

ftxui::Element Overlay(ftxui::Canvas canvas) {
    return std::make_shared<OverlayNode>(std::move(canvas));
}

} // namespace textlt::graphics
