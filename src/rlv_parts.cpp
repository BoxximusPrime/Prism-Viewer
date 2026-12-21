#include "rlv_parts.h"
#include "rlv_chat.h"

namespace prism::rlv {
Parts::Parts(Engine& engine,Access access):wardrobe(engine,std::move(access.wardrobe)),world(engine,std::move(access.world)),
    names(engine,std::move(access.names)),view(engine,std::move(access.view)) {register_chat(engine);}
void Parts::update(Clock::time_point now) {wardrobe.update(now);world.update(now);names.update(now);view.update(now);}
void Parts::reset() {wardrobe.reset();world.reset();names.reset();view.reset();}
}
