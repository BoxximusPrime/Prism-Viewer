#include "rlv_wardrobe.h"

namespace prism::rlv {
Wardrobe::Wardrobe(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {}
void Wardrobe::update(Clock::time_point) {}
void Wardrobe::reset() {}
}
