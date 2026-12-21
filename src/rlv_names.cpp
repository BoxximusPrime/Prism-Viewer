#include "rlv_names.h"

namespace prism::rlv {
Names::Names(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {}
void Names::update(Clock::time_point) {}
void Names::reset() {}
}
