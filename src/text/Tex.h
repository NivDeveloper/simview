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
    int channels = 1;            // 1 coverage, 3 a multi-channel field
    float ascent = 0.0f;         // rows from the top edge to the baseline
    float advance = 0.0f;        // the layout's width, in pixels
    std::vector<std::uint8_t> a; // row major, w * h * channels
};

// The math font is loaded on the first holder and dropped with the
// last. False, with the sentence set, when the font would not load.
bool tex_acquire();
void tex_release();

// Lay `tex` out at `px` pixels an em and rasterize it. False, with
// the sentence set, on a formula the parser refuses; the bitmap is
// then untouched. Needs a holder.
bool tex_raster(const std::string &tex, float px, TexBitmap &out);

// The same layout as a three-channel signed distance field over its
// OUTLINES, `range` pixels wide across the edge: what a label that
// lives in the world samples, sharp however close the camera comes.
bool tex_msdf(const std::string &tex, float px, float range, TexBitmap &out);

} // namespace impl
} // namespace sv
