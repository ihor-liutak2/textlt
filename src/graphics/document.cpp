#include "graphics/document.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace textlt::graphics {

bool Rect::Valid() const {
    return width > 0 && height > 0 && std::isfinite(x + width) && std::isfinite(y + height);
}

bool Rect::Contains(Point p) const {
    return p.x >= x && p.y >= y && p.x <= x + width && p.y <= y + height;
}

Point Transform::Map(Point p) const {
    return {origin.x + x.x*p.x + y.x*p.y, origin.y + x.y*p.x + y.y*p.y};
}

Point Transform::Inverse(Point p) const {
    const double det = x.x*y.y - y.x*x.y;
    p.x -= origin.x;
    p.y -= origin.y;
    return {(p.x*y.y - p.y*y.x)/det, (p.y*x.x - p.x*x.y)/det};
}

Transform Transform::Local(Rect b, double degrees) const {
    const double angle = degrees * (3.141592653589793 / 180);
    const double c = std::cos(angle), s = std::sin(angle);
    const auto center = Map({b.x + b.width/2, b.y + b.height/2});
    Point u{(x.x*c + y.x*s)*b.width, (x.y*c + y.y*s)*b.width};
    Point v{(y.x*c - x.x*s)*b.height, (y.y*c - x.y*s)*b.height};
    return {{center.x - (u.x+v.x)/2, center.y - (u.y+v.y)/2}, u, v};
}

namespace {
auto Locate(std::vector<Object>& layers, Id id) {
    return std::find_if(layers.begin(), layers.end(), [id](const Object& o) { return o.id == id; });
}

void Validate(const Object& o, unsigned depth) {
    auto group = std::get_if<Group>(&o.content);
    if (depth > 64 || !o.box.Valid() || !std::isfinite(o.rotation) ||
        !(o.style.weight >= 0 && std::isfinite(o.style.weight)) ||
        (!group && !o.children.empty()) || (group && !Rect{0,0,group->width,group->height}.Valid()))
        throw std::invalid_argument("Invalid graphic geometry or group");
    for (const auto& child : o.children) Validate(child, depth+1);
}
} // namespace

Id Document::Add(Object o) {
    Validate(o, 0);
    if (!o.id) {
        while (!next_ || Find(next_)) ++next_;
        o.id = next_++;
    } else if (Find(o.id)) throw std::invalid_argument("Duplicate graphic identifier");
    layers_.push_back(std::move(o));
    return layers_.back().id;
}

const Object* Document::Find(Id id) const {
    for (const auto& o : layers_) if (o.id == id) return &o;
    return nullptr;
}

bool Document::Place(Id id, Rect box) {
    auto it = Locate(layers_, id);
    if (it == layers_.end() || !box.Valid()) return false;
    it->box = box;
    return true;
}

bool Document::Remove(Id id) {
    auto it = Locate(layers_, id);
    if (it == layers_.end()) return false;
    layers_.erase(it);
    return true;
}

bool Document::Reorder(Id id, std::size_t index) {
    auto it = Locate(layers_, id);
    if (it == layers_.end() || index >= layers_.size()) return false;
    auto target = layers_.begin() + index;
    if (it < target) std::rotate(it, it+1, target+1);
    if (it > target) std::rotate(target, it, it+1);
    return true;
}

bool HitRegion::Contains(Point world, Point tolerance) const {
    const auto p = transform.Inverse(world);
    const auto dx = transform.Inverse({transform.origin.x+tolerance.x, transform.origin.y});
    const auto dy = transform.Inverse({transform.origin.x, transform.origin.y+tolerance.y});
    const double u = std::abs(dx.x)+std::abs(dy.x), v = std::abs(dx.y)+std::abs(dy.y);
    return Rect{-u,-v,1+2*u,1+2*v}.Contains(p);
}

Id Controller::Select(Point world) {
    const auto& layers = document_.Layers();
    selected_ = 0;
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
        if (HitRegion(*it).Contains(world)) {
            selected_ = it->id;
            break;
        }
    }
    return selected_;
}

bool Controller::Move(Point delta) {
    auto o = document_.Find(selected_);
    if (!o) return false;
    auto b = o->box;
    b.x += delta.x;
    b.y += delta.y;
    return document_.Place(selected_, b);
}

bool Controller::Resize(double width, double height) {
    auto o = document_.Find(selected_);
    return o && document_.Place(selected_, {o->box.x, o->box.y, width, height});
}

} // namespace textlt::graphics
