// The coverage rasterizer, with no device: a square fills the area it
// covers and nothing else, a diagonal edge is a ramp of shades rather
// than a stair, a contour wound the other way cuts a hole, and a
// curve is filled as a curve. A formula is made of these four things.
#include "harness/Check.h"

#include "text/Raster.h"

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <set>
#include <vector>

using sv::impl::Raster;

std::size_t sum(const std::vector<std::uint8_t> &a) {
    return std::accumulate(a.begin(), a.end(), std::size_t(0));
}

int main() {
    using check::summary;
    Raster r;
    std::vector<std::uint8_t> a;

    // A 10x10 square on integer pixels, in a 20x20 bitmap: 100 pixels
    // at full coverage, every other one at none, area exact.
    r.reset(20, 20);
    r.move_to(5.0f, 5.0f);
    r.line_to(15.0f, 5.0f);
    r.line_to(15.0f, 15.0f);
    r.line_to(5.0f, 15.0f);
    r.close();
    r.fill(a);
    CHECK_EQ(a.size(), std::size_t(400));
    CHECK_EQ(a[7 * 20 + 7], 255);
    CHECK_EQ(a[4 * 20 + 7], 0);
    CHECK_EQ(a[7 * 20 + 15], 0);
    CHECK_EQ(sum(a), std::size_t(100 * 255));

    // Half a pixel in: the edge rows and columns are half covered, and
    // the area is still the square's.
    r.move_to(5.5f, 5.5f);
    r.line_to(15.5f, 5.5f);
    r.line_to(15.5f, 15.5f);
    r.line_to(5.5f, 15.5f);
    r.fill(a);
    CHECK_EQ(a[5 * 20 + 8], 128);
    CHECK_EQ(a[8 * 20 + 5], 128);
    CHECK_EQ(a[5 * 20 + 5], 64);
    CHECK_LT(std::abs(int(sum(a)) - 100 * 255), 20);

    // A triangle: the hypotenuse leaves a ramp of shades, and the area
    // is the triangle's. Winding the other way covers the same. The
    // slope is not 45 degrees, where every crossing is exactly half.
    r.move_to(2.0f, 2.0f);
    r.line_to(18.0f, 2.0f);
    r.line_to(2.0f, 12.0f);
    r.fill(a);
    std::set<std::uint8_t> shades(a.begin(), a.end());
    CHECK_GT(shades.size(), std::size_t(6));
    CHECK_LT(std::abs(int(sum(a)) - 80 * 255), 260);
    const std::size_t cw = sum(a);
    r.move_to(2.0f, 2.0f);
    r.line_to(2.0f, 12.0f);
    r.line_to(18.0f, 2.0f);
    r.fill(a);
    CHECK_EQ(sum(a), cw);

    // A square with a square wound the other way inside it is a ring:
    // the middle is empty. Wound the SAME way it is not — two
    // overlapping contours saturate rather than cancel.
    r.move_to(2.0f, 2.0f);
    r.line_to(18.0f, 2.0f);
    r.line_to(18.0f, 18.0f);
    r.line_to(2.0f, 18.0f);
    r.move_to(6.0f, 6.0f);
    r.line_to(6.0f, 14.0f);
    r.line_to(14.0f, 14.0f);
    r.line_to(14.0f, 6.0f);
    r.fill(a);
    CHECK_EQ(a[10 * 20 + 10], 0);
    CHECK_EQ(a[3 * 20 + 3], 255);
    CHECK_EQ(sum(a), std::size_t((256 - 64) * 255));
    r.move_to(2.0f, 2.0f);
    r.line_to(18.0f, 2.0f);
    r.line_to(18.0f, 18.0f);
    r.line_to(2.0f, 18.0f);
    r.move_to(6.0f, 6.0f);
    r.line_to(14.0f, 6.0f);
    r.line_to(14.0f, 14.0f);
    r.line_to(6.0f, 14.0f);
    r.fill(a);
    CHECK_EQ(a[10 * 20 + 10], 255);

    // A circle of four cubic arcs: its area to within a percent of
    // pi r^2, which a polygon of a few chords would miss.
    r.reset(40, 40);
    const float c = 20.0f, rad = 15.0f, k = 0.5523f * rad;
    r.move_to(c + rad, c);
    r.cubic_to(c + rad, c + k, c + k, c + rad, c, c + rad);
    r.cubic_to(c - k, c + rad, c - rad, c + k, c - rad, c);
    r.cubic_to(c - rad, c - k, c - k, c - rad, c, c - rad);
    r.cubic_to(c + k, c - rad, c + rad, c - k, c + rad, c);
    r.fill(a);
    const double area = double(sum(a)) / 255.0;
    const double want = 3.14159265 * double(rad) * double(rad);
    CHECK_LT(std::abs(area - want) / want, 0.01);
    std::printf("(circle area %.1f, wanted %.1f)\n", area, want);

    // Off the bitmap: a shape past the edge is clamped, not a crash,
    // and the part inside is what it covers.
    r.reset(10, 10);
    r.move_to(-5.0f, -5.0f);
    r.line_to(5.0f, -5.0f);
    r.line_to(5.0f, 5.0f);
    r.line_to(-5.0f, 5.0f);
    r.fill(a);
    CHECK_EQ(a[2 * 10 + 2], 255);
    CHECK_EQ(a[7 * 10 + 7], 0);

    return summary("raster");
}
