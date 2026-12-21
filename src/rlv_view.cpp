#include "rlv_view.h"

namespace prism::rlv {
View::View(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {}
void View::update(Clock::time_point) {}
void View::reset() {}
}
