#include "Mips.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace sv {
namespace impl {
namespace {

using u8 = std::uint8_t;
using i32 = std::int32_t;
using f32 = float;
using idx = std::size_t;

const std::array<f32, 256> &to_linear() {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> t{};
        for (int k = 0; k < 256; ++k) {
            f32 c = f32(k) / 255.0f;
            t[k] = c <= 0.04045f ? c / 12.92f
                                 : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table;
}

u8 to_srgb(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    f32 s = c <= 0.0031308f ? c * 12.92f
                            : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return u8(std::lround(s * 255.0f));
}

// One level down. An odd side keeps its last texel rather than reading
// past it, so a 5x3 image halves to 2x1 cleanly.
std::vector<u8> halve(const std::vector<u8> &src, i32 w, i32 h, i32 nw, i32 nh,
                      bool srgb) {
    const auto &lin = to_linear();
    std::vector<u8> out(idx(nw) * idx(nh) * 4);

    for (i32 y = 0; y < nh; ++y)
        for (i32 x = 0; x < nw; ++x) {
            i32 x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1);
            i32 y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
            const u8 *q[4] = {
                &src[(idx(y0) * idx(w) + idx(x0)) * 4],
                &src[(idx(y0) * idx(w) + idx(x1)) * 4],
                &src[(idx(y1) * idx(w) + idx(x0)) * 4],
                &src[(idx(y1) * idx(w) + idx(x1)) * 4],
            };

            u8 *o = &out[(idx(y) * idx(nw) + idx(x)) * 4];
            for (int c = 0; c < 4; ++c) {
                bool curve = srgb && c < 3;
                f32 sum = 0.0f;
                for (const u8 *t : q)
                    sum += curve ? lin[t[c]] : f32(t[c]) / 255.0f;
                f32 mean = sum * 0.25f;
                o[c] = curve ? to_srgb(mean) : u8(std::lround(mean * 255.0f));
            }
        }
    return out;
}

} // namespace

std::vector<std::vector<u8>> mip_chain(const u8 *rgba, i32 w, i32 h,
                                       bool srgb) {
    std::vector<std::vector<u8>> levels;
    levels.emplace_back(rgba, rgba + idx(w) * idx(h) * 4);

    while (w > 1 || h > 1) {
        i32 nw = std::max(w / 2, 1), nh = std::max(h / 2, 1);
        levels.push_back(halve(levels.back(), w, h, nw, nh, srgb));
        w = nw;
        h = nh;
    }
    return levels;
}

} // namespace impl
} // namespace sv
