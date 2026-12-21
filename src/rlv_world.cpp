#include "rlv_world.h"

namespace prism::rlv {
WorldActions::WorldActions(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {}
void WorldActions::update(Clock::time_point) {}
void WorldActions::reset() {}
}
