#pragma once

// A formula, rasterized: TeX in, 8-bit coverage out. MicroTeX parses
// and lays out; src/text/Raster.h fills the outlines; nothing here
// names a device or a UI stack, so both strata may use it.

#include <cstdint>
#include <string>
#include <vector>

namespace sv {
namespace impl {

struct TexBitmap {
    int w = 0, h = 0;
    float ascent = 0.0f;         // rows from the top edge to the baseline
    float advance = 0.0f;        // the layout's width, in pixels
    std::vector<std::uint8_t> a; // coverage, row major, w * h
};

// The math font is loaded on the first holder and dropped with the
// last. False, with the sentence set, when the font would not load.
bool tex_acquire();
void tex_release();

// Lay `tex` out at `px` pixels an em and rasterize it. False, with
// the sentence set, on a formula the parser refuses; the bitmap is
// then untouched. Needs a holder.
bool tex_raster(const std::string &tex, float px, TexBitmap &out);

} // namespace impl
} // namespace sv
