#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sv {
namespace impl {

// Coverage for filled outlines, font-rs's way: every edge deposits its
// signed area and one prefix sum resolves it (docs/text.md). Free of
// every SDK type, so raster_check proves it with no device.
class Raster {
  public:
    void reset(int w, int h) {
        w_ = std::max(w, 0);
        h_ = std::max(h, 0);
        acc_.assign(std::size_t(w_) * std::size_t(h_) + 4, 0.0f);
        open_ = false;
    }

    int width() const { return w_; }
    int height() const { return h_; }

    void move_to(float x, float y) {
        close();
        sx_ = cx_ = x;
        sy_ = cy_ = y;
        open_ = true;
    }

    void line_to(float x, float y) {
        edge(cx_, cy_, x, y);
        cx_ = x;
        cy_ = y;
    }

    void quad_to(float x1, float y1, float x2, float y2) {
        const float x0 = cx_, y0 = cy_;
        const int n = segments(x0, y0, x1, y1, x2, y2, x2, y2);
        for (int i = 1; i <= n; ++i) {
            const float t = float(i) / float(n), u = 1.0f - t;
            line_to(u * u * x0 + 2.0f * u * t * x1 + t * t * x2,
                    u * u * y0 + 2.0f * u * t * y1 + t * t * y2);
        }
    }

    void cubic_to(float x1, float y1, float x2, float y2, float x3, float y3) {
        const float x0 = cx_, y0 = cy_;
        const int n = segments(x0, y0, x1, y1, x2, y2, x3, y3);
        for (int i = 1; i <= n; ++i) {
            const float t = float(i) / float(n), u = 1.0f - t;
            const float a = u * u * u, b = 3.0f * u * u * t,
                        c = 3.0f * u * t * t, d = t * t * t;
            line_to(a * x0 + b * x1 + c * x2 + d * x3,
                    a * y0 + b * y1 + c * y2 + d * y3);
        }
    }

    // An open contour is closed by the fill, as a font's outlines are.
    void close() {
        if (!open_)
            return;
        if (cx_ != sx_ || cy_ != sy_)
            edge(cx_, cy_, sx_, sy_);
        cx_ = sx_;
        cy_ = sy_;
        open_ = false;
    }

    // Resolve everything drawn since reset into 8-bit coverage, row
    // major, and start over. Overlapping same-direction contours
    // saturate; an opposite-direction contour cuts a hole.
    void fill(std::vector<std::uint8_t> &out) {
        close();
        out.assign(std::size_t(w_) * std::size_t(h_), 0);
        float sum = 0.0f;
        for (std::size_t i = 0; i < out.size(); ++i) {
            sum += acc_[i];
            const float c = std::min(1.0f, std::fabs(sum));
            out[i] = std::uint8_t(c * 255.0f + 0.5f);
        }
        std::fill(acc_.begin(), acc_.end(), 0.0f);
    }

  private:
    static int segments(float x0, float y0, float x1, float y1, float x2,
                        float y2, float x3, float y3) {
        const float len = std::hypot(x1 - x0, y1 - y0) +
                          std::hypot(x2 - x1, y2 - y1) +
                          std::hypot(x3 - x2, y3 - y2);
        return std::clamp(int(std::ceil(std::sqrt(len * 2.0f))), 1, 48);
    }

    // One edge's signed area, deposited a row at a time. x is clamped
    // to the bitmap: a caller pads its bitmap, so nothing real is cut.
    void edge(float x0, float y0, float x1, float y1) {
        if (w_ == 0 || h_ == 0 || std::fabs(y0 - y1) <= 1e-6f)
            return;
        float dir = 1.0f;
        if (y0 > y1) {
            std::swap(x0, x1);
            std::swap(y0, y1);
            dir = -1.0f;
        }
        const float xmax = float(w_) - 1e-3f;
        x0 = std::clamp(x0, 0.0f, xmax);
        x1 = std::clamp(x1, 0.0f, xmax);
        const float dxdy = (x1 - x0) / (y1 - y0);
        float x = x0;
        int y = int(std::max(y0, 0.0f));
        if (y0 < 0.0f)
            x -= y0 * dxdy;
        const int yend = std::min(h_, int(std::ceil(y1)));
        for (; y < yend; ++y) {
            const std::size_t row = std::size_t(y) * std::size_t(w_);
            const float dy =
                std::min(float(y + 1), y1) - std::max(float(y), y0);
            const float xnext = std::clamp(x + dxdy * dy, 0.0f, xmax);
            const float d = dy * dir;
            float xa = x, xb = xnext;
            if (xa > xb)
                std::swap(xa, xb);
            const float xafloor = std::floor(xa);
            const int xai = int(xafloor);
            const float xbceil = std::ceil(xb);
            const int xbi = int(xbceil);
            if (xbi <= xai + 1) {
                const float xmf = 0.5f * (x + xnext) - xafloor;
                acc_[row + std::size_t(xai)] += d - d * xmf;
                acc_[row + std::size_t(xai) + 1] += d * xmf;
            } else {
                const float s = 1.0f / (xb - xa);
                const float xaf = xa - xafloor;
                const float a0 = 0.5f * s * (1.0f - xaf) * (1.0f - xaf);
                const float xbf = xb - xbceil + 1.0f;
                const float am = 0.5f * s * xbf * xbf;
                acc_[row + std::size_t(xai)] += d * a0;
                if (xbi == xai + 2) {
                    acc_[row + std::size_t(xai) + 1] += d * (1.0f - a0 - am);
                } else {
                    const float a1 = s * (1.5f - xaf);
                    acc_[row + std::size_t(xai) + 1] += d * (a1 - a0);
                    for (int xi = xai + 2; xi < xbi - 1; ++xi)
                        acc_[row + std::size_t(xi)] += d * s;
                    const float a2 = a1 + float(xbi - xai - 3) * s;
                    acc_[row + std::size_t(xbi) - 1] += d * (1.0f - a2 - am);
                }
                acc_[row + std::size_t(xbi)] += d * am;
            }
            x = xnext;
        }
    }

    int w_ = 0, h_ = 0;
    std::vector<float> acc_;
    float sx_ = 0.0f, sy_ = 0.0f, cx_ = 0.0f, cy_ = 0.0f;
    bool open_ = false;
};

} // namespace impl
} // namespace sv
