#pragma once
#include "avatar_frame.h"
#include "camera.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Geometry.h>

namespace prism {
// Debug overlay only. Targets come from immutable received world state.
class UiLookTargets final : public Rml::Element {
public:
    explicit UiLookTargets(const Rml::String& tag) : Element(tag) {}
    void Set(std::span<const avatar::LookTarget>,const Camera&,const session::Uuid& self,
             unsigned width,unsigned height,bool enabled);
    unsigned Count() const {return unsigned(points_.size());}
protected:
    void OnRender() override;
    void OnDpRatioChange() override {dirty_=true;}
private:
    struct Point {Rml::Vector2f position;Rml::Colourb color;bool operator==(const Point&) const = default;};
    std::vector<Point> points_;
    Rml::Geometry geometry_;
    bool dirty_=false;
};
}
