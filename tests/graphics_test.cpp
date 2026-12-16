#include "graphics/renderer.hpp"

#include <ftxui/dom/node.hpp>
#include <ftxui/screen/screen.hpp>
#include <cmath>
#include <stdexcept>
#include <utility>

using namespace textlt::graphics;

namespace {
void Check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

int Occupied(const ftxui::Canvas& canvas) {
    int count = 0;
    for (int y = 0; y < canvas.height()/4; ++y)
        for (int x = 0; x < canvas.width()/2; ++x)
            if (!canvas.GetCell(x,y).character.empty()) ++count;
    return count;
}

void Geometry() {
    auto view = Viewport::Fit(40,10,{5,10,20,20});
    auto p = view.dots.Map({5,10});
    Check(p.x == 20 && p.y == 0, "letterbox");
    auto local = view.dots.Local({1,2,10,5},37);
    auto q = local.Inverse(local.Map({.3,.8}));
    Check(std::abs(q.x-.3) < 1e-10 && std::abs(q.y-.8) < 1e-10,"inverse");
    Document doc;
    Object o;
    o.box = {2,2,8,2};
    o.rotation = 90;
    o.style.fill = 0x224466;
    Id a = doc.Add(o), b = doc.Add(o);
    Controller c(doc);
    Check(!c.Select({2,2}) && c.Select({6,5}) == b,"rotated hit");
    Check(doc.Reorder(a,1) && c.Select({6,5}) == a,"frontmost");
    Check(c.Move({3,4}) && c.Resize(12,8) && !c.Resize(-1,2),"placement");
    Check(doc.Find(a)->box.x == 5 && doc.Find(a)->style.fill == o.style.fill,"properties");
    o.id = a;
    bool rejected = false;
    try { doc.Add(o); } catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected && doc.Remove(a) && !c.Selected() && !c.Move({1,1}),"identity");
}

void Rendering() {
    Viewport view{20,10,{}};
    Object o;
    o.box = {0,0,40,40};
    o.style.fill = 0x112233;
    o.text.value = "OK";
    Document doc;
    auto id = doc.Add(o);
    auto canvas = Render(doc,view,id);
    Check(canvas.GetCell(0,0).character == "■" && canvas.GetCell(9,4).character == "O","label and handles");
    Check(canvas.GetCell(5,5).foreground_color == ftxui::Color::RGB(17,34,51),"fill color");
    doc.Place(id,{100,100,5,5});
    Check(!Occupied(Render(doc,view)),"offscreen");
    o.content = Path{};
    o.box = {-1e9,-1e9,2e9,2e9};
    o.text.value.clear();
    doc.Add(o);
    view.ascii = true;
    Check(Render(doc,view).GetCell(2,1).character == "#","clipped line");
    auto screen = ftxui::Screen::Create(ftxui::Dimension::Fixed(20),ftxui::Dimension::Fixed(10));
    screen.CellAt(0,9).character = "x";
    auto layer = Overlay(Render(doc,view));
    layer->SetBox({0,19,0,9});
    layer->Render(screen);
    Check(screen.CellAt(0,9).character == "x" && screen.CellAt(2,1).character == "#","transparent overlay");

    Document group;
    Object parent;
    parent.box = {0,0,40,40};
    parent.content = Group{4,4};
    o.box = {2,2,2,2};
    o.content = Shape::Ellipse;
    parent.children.push_back(o);
    auto g = group.Add(parent);
    Check(Render(group,view).GetCell(15,7).character == "#","child coordinates");
    group.Place(g,{0,0,20,20});
    Check(Render(group,view).GetCell(15,7).character.empty(),"resize group");
}

void Primitives() {
    const Viewport view{20,10,{}};
    Object o;
    o.box = {4,4,32,32};
    for (auto shape : {Shape::Rectangle, Shape::Rounded, Shape::Ellipse, Shape::Triangle,
                       Shape::Diamond, Shape::TextBox}) {
        Document doc;
        o.content = shape;
        doc.Add(o);
        auto canvas = Render(doc,view);
        Check(Occupied(canvas) >= 15 && canvas.GetCell(10,5).character.empty(),"unfilled shape");
    }
    for (auto kind : {Path::Kind::Line, Path::Kind::Arrow, Path::Kind::Connector}) {
        Document doc;
        o.content = Path{kind,{{0,0},{1,0},{1,1}}};
        doc.Add(o);
        auto canvas = Render(doc,view);
        Check(!canvas.GetCell(18,1).character.empty() && canvas.GetCell(10,5).character.empty(),"open path");
        if (kind == Path::Kind::Arrow) Check(!canvas.GetCell(17,8).character.empty(),"arrow wing");
    }
    Document doc;
    o.content = Polygon{{{0,0},{1,0},{1,1},{0,1}}};
    o.style.fill = 0x112233;
    auto back = doc.Add(o);
    o.style.fill = 0xabcdef;
    o.text.value = "界Z";
    o.text.horizontal = Align::Start;
    o.text.vertical = Align::Start;
    o.text.left = 4;
    o.text.top = 4;
    doc.Add(o);
    auto canvas = Render(doc,view);
    Check(canvas.GetCell(4,2).character == "界" && canvas.GetCell(6,2).character == "Z","wide label and margins");
    Check(canvas.GetCell(10,5).foreground_color == ftxui::Color::RGB(171,205,239),"top fill");
    doc.Reorder(back,1);
    Check(Render(doc,view).GetCell(10,5).foreground_color == ftxui::Color::RGB(17,34,51),"reordered fill");
    Check(!Occupied(Render(doc,{0,0,{}})),"collapsed viewport");
}

void ChartLabels() {
    Chart chart;
    chart.legend = Legend::Right;
    chart.horizontal = "Month";
    chart.vertical = "Sales";
    chart.categories = {"Feb","Mar"};
    chart.series.push_back({"Plan",0x33bbcc,{Point{0,3},Point{1,7}}});
    Object object;
    object.box = {0,0,120,80};
    object.style.fill = 0x102030;
    object.content = chart;
    Document scene;
    scene.Add(object);
    auto canvas = Render(scene,{60,20,{}});
    std::string labels;
    for (int y = 0; y < 20; ++y) {
        for (int x = 0; x < 60; ++x) labels += canvas.GetCell(x,y).character;
        labels += "\n";
    }
    for (const auto* name : {"Month","Sales","Plan","Feb","Mar"})
        Check(labels.find(name) != std::string::npos,"chart label missing");
    Check(canvas.GetCell(10,5).background_color == ftxui::Color::RGB(16,32,48),"chart background");
}

void Charts() {
    for (auto plot : {Plot::Column,Plot::Bar,Plot::Line,Plot::Area,Plot::Scatter,Plot::Pie,Plot::Doughnut}) {
        Document doc;
        Object o;
        o.style.outline.reset();
        o.box = {0,0,80,80};
        Chart chart;
        chart.plot = plot;
        Series s;
        s.points = {Point{1,2},Point{4,-1},std::nullopt,Point{8,3}};
        chart.series.push_back(s);
        o.content = chart;
        doc.Add(o);
        auto canvas = Render(doc,{40,20,{}});
        Check(Occupied(canvas) > 10,"chart marks");
        if (plot == Plot::Doughnut) Check(canvas.GetCell(20,10).character.empty(),"hole");
    }
}
} // namespace

int main() {
    Geometry();
    Rendering();
    Primitives();
    Charts();
    ChartLabels();
}
