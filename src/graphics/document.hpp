#pragma once
#include "graphics/model.hpp"

namespace textlt::graphics {

class Document {
public:
    Id Add(Object object);
    const Object* Find(Id id) const;
    const std::vector<Object>& Layers() const { return layers_; }
    bool Reorder(Id id, std::size_t index);
    bool Remove(Id id);
    bool Place(Id id, Rect box);
private:
    std::vector<Object> layers_;
    Id next_ = 1;
};

// A hit region can outlive a frame without retaining text, child objects or series.
struct HitRegion {
    Id id;
    Transform transform;
    explicit HitRegion(const Object& object)
        : id(object.id), transform(Transform{}.Local(object.box, object.rotation)) {}
    bool Contains(Point world, Point tolerance = {}) const;
};

class Controller {
public:
    explicit Controller(Document& document) : document_(document) {}
    Id Select(Point world);
    Id Selected() const { return document_.Find(selected_) ? selected_ : 0; }
    bool Move(Point delta);
    bool Resize(double width, double height);
private:
    Document& document_;
    Id selected_ = 0;
};

} // namespace textlt::graphics
