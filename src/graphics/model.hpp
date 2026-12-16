#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace textlt::graphics {

using Id = std::uint64_t;
using Color = std::uint32_t; // RGB
struct Point { double x = 0, y = 0; };
struct Rect {
    double x = 0, y = 0, width = 1, height = 1;
    bool Valid() const;
    bool Contains(Point p) const;
};
struct Transform {
    Point origin{}, x{1, 0}, y{0, 1};
    Point Map(Point p) const;
    Point Inverse(Point p) const;
    Transform Local(Rect box, double degrees) const;
};

enum class Align { Start, Center, End };
struct Text {
    std::string value;
    Color color = 0xffffff;
    Align horizontal = Align::Center, vertical = Align::Center;
    double left = 0, top = 0, right = 0, bottom = 0;
};
struct Style {
    std::optional<Color> fill, outline = 0x72aaff;
    double weight = 1;
};
enum class Shape { Rectangle, Rounded, Ellipse, Triangle, Diamond, TextBox };
struct Polygon { std::vector<Point> vertices; }; // normalized to the box
struct Path {
    enum class Kind { Line, Arrow, Connector };
    Kind kind = Kind::Line;
    std::vector<Point> vertices = {{0,0}, {1,1}};
};
enum class Plot { Column, Bar, Line, Area, Scatter, Pie, Doughnut };
struct Series {
    std::string name;
    std::optional<Color> color;
    std::vector<std::optional<Point>> points;
};
enum class Legend { None, Bottom, Top, Left, Right, TopRight };
struct Chart {
    Plot plot = Plot::Column;
    std::vector<Series> series;
    double hole = 0.5;
    std::vector<std::string> categories;
    Legend legend = Legend::None;
    std::string horizontal, vertical;
    bool overlay = false;
};
struct Group { double width = 1, height = 1; };
struct Object {
    Id id = 0;
    Rect box;
    double rotation = 0;
    Style style;
    Text text;
    std::variant<Shape, Polygon, Path, Chart, Group> content = Shape::Rectangle;
    std::vector<Object> children;
};

} // namespace textlt::graphics
