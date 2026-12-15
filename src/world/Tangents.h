#pragma once

#include "ModelState.h"

namespace sv {
namespace impl {
namespace model {

// MikkTSpace tangents for a primitive whose file has none, written into
// its vertices. A vertex whose corners disagree is split, joints with it.
void make_tangents(Prim &p);

} // namespace model
} // namespace impl
} // namespace sv
