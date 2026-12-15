#pragma once

#include <cstdint>
#include <vector>

namespace sv {
namespace impl {

// Level 0 first, each half the last, down to 1x1: a 2x2 box filter, in
// linear light when the texels are sRGB so a dark seam stays dark.
std::vector<std::vector<std::uint8_t>>
mip_chain(const std::uint8_t *rgba, std::int32_t w, std::int32_t h, bool srgb);

} // namespace impl
} // namespace sv
