#pragma once
#include "scene.h"
#include "session_touch.h"
#include <functional>

namespace prism {
class HudController {
public:
    struct Target {SceneId id=0;session::Touch touch;};
    using Picker=std::function<std::optional<Target>(std::optional<SceneId>,int,int)>;
    using Sender=std::function<bool(const session::Touch&)>;
    void bind(Picker,Sender);
    bool press(int x,int y,double now);
    void move(int x,int y) {x_=x;y_=y;}
    void tick(double now);
    void release();
    void release(int x,int y);
    bool active() const {return bool(held_);}
private:
    std::optional<Target> sample_held(int x,int y) const;
    Picker pick_;
    Sender send_;
    std::optional<Target> held_;
    int x_=0,y_=0;
    double sent_=0;
};
}
