#include "Tex.h"

#include "../core/Error.h"
#include "Raster.h"

#include <MathFont.h>
#include <graphic/graphic.h>
#include <microtex.h>
#include <unimath/font_src.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <memory>
#include <vector>

namespace sv {
namespace {

// MicroTeX's Graphics2D over the rasterizer: a transform, a path, and
// a mask every fill is max-composited into. Colour is ignored: whoever
// draws the mask tints it.
class Canvas final : public microtex::Graphics2D {
  public:
    Canvas(int w, int h) : out_(std::size_t(w) * h, 0) { raster_.reset(w, h); }

    std::vector<std::uint8_t> take() { return std::move(out_); }

    void setColor(microtex::color c) override { color_ = c; }
    microtex::color getColor() const override { return color_; }
    void setStroke(const microtex::Stroke &s) override { stroke_ = s; }
    const microtex::Stroke &getStroke() const override { return stroke_; }
    void setStrokeWidth(float w) override { stroke_.lineWidth = w; }
    void setDash(const std::vector<float> &) override {}
    std::vector<float> getDash() override { return {}; }
    microtex::sptr<microtex::Font> getFont() const override { return font_; }
    void setFont(const microtex::sptr<microtex::Font> &f) override {
        font_ = f;
    }
    float getFontSize() const override { return size_; }
    void setFontSize(float s) override { size_ = s; }

    void translate(float dx, float dy) override {
        e_ += a_ * dx + c_ * dy;
        f_ += b_ * dx + d_ * dy;
    }

    void scale(float sx, float sy) override {
        a_ *= sx;
        b_ *= sx;
        c_ *= sy;
        d_ *= sy;
    }

    void rotate(float angle) override {
        const float cs = std::cos(angle), sn = std::sin(angle);
        const float a = a_ * cs + c_ * sn, b = b_ * cs + d_ * sn;
        const float c = -a_ * sn + c_ * cs, d = -b_ * sn + d_ * cs;
        a_ = a;
        b_ = b;
        c_ = c;
        d_ = d;
    }

    void rotate(float angle, float px, float py) override {
        translate(px, py);
        rotate(angle);
        translate(-px, -py);
    }

    void reset() override {
        a_ = d_ = 1.0f;
        b_ = c_ = e_ = f_ = 0.0f;
    }

    float sx() const override { return std::hypot(a_, b_); }
    float sy() const override { return std::hypot(c_, d_); }

    // Path mode: the outlines arrive as paths, never as glyph ids.
    void drawGlyph(microtex::u16, float, float) override {}

    bool beginPath(microtex::i32) override { return false; }
    void moveTo(float x, float y) override {
        raster_.move_to(tx(x, y), ty(x, y));
    }
    void lineTo(float x, float y) override {
        raster_.line_to(tx(x, y), ty(x, y));
    }

    void cubicTo(float x1, float y1, float x2, float y2, float x3,
                 float y3) override {
        raster_.cubic_to(tx(x1, y1), ty(x1, y1), tx(x2, y2), ty(x2, y2),
                         tx(x3, y3), ty(x3, y3));
    }

    void quadTo(float x1, float y1, float x2, float y2) override {
        raster_.quad_to(tx(x1, y1), ty(x1, y1), tx(x2, y2), ty(x2, y2));
    }

    void closePath() override { raster_.close(); }
    void fillPath(microtex::i32) override { flush(); }

    // A line is a quad of the stroke's width; a stroked rectangle is
    // four of them. The width is in the current units, like the ends.
    void drawLine(float x1, float y1, float x2, float y2) override {
        const float dx = x2 - x1, dy = y2 - y1;
        const float len = std::hypot(dx, dy);
        if (len <= 0.0f)
            return;
        const float hw = std::max(stroke_.lineWidth, 0.0f) * 0.5f;
        const float nx = -dy / len * hw, ny = dx / len * hw;
        moveTo(x1 + nx, y1 + ny);
        lineTo(x2 + nx, y2 + ny);
        lineTo(x2 - nx, y2 - ny);
        lineTo(x1 - nx, y1 - ny);
        closePath();
        flush();
    }

    void drawRect(float x, float y, float w, float h) override {
        drawLine(x, y, x + w, y);
        drawLine(x + w, y, x + w, y + h);
        drawLine(x + w, y + h, x, y + h);
        drawLine(x, y + h, x, y);
    }

    void fillRect(float x, float y, float w, float h) override {
        moveTo(x, y);
        lineTo(x + w, y);
        lineTo(x + w, y + h);
        lineTo(x, y + h);
        closePath();
        flush();
    }

    void drawRoundRect(float x, float y, float w, float h, float,
                       float) override {
        drawRect(x, y, w, h);
    }

    void fillRoundRect(float x, float y, float w, float h, float,
                       float) override {
        fillRect(x, y, w, h);
    }

  private:
    float tx(float x, float y) const { return a_ * x + c_ * y + e_; }
    float ty(float x, float y) const { return b_ * x + d_ * y + f_; }

    void flush() {
        raster_.fill(cov_);
        for (std::size_t i = 0; i < out_.size(); ++i)
            out_[i] = std::max(out_[i], cov_[i]);
    }

    float a_ = 1.0f, b_ = 0.0f, c_ = 0.0f, d_ = 1.0f, e_ = 0.0f, f_ = 0.0f;
    microtex::color color_ = microtex::black;
    microtex::Stroke stroke_{};
    microtex::sptr<microtex::Font> font_;
    float size_ = 0.0f;
    impl::Raster raster_;
    std::vector<std::uint8_t> cov_, out_;
};

// Every glyph the font knows arrives as a path. What is left for a
// platform is text in an alphabet the font lacks (CJK), which lays
// out as nothing rather than refusing the formula around it.
struct NoFont final : microtex::Font {
    bool operator==(const microtex::Font &) const override { return true; }
};

struct NoLayout final : microtex::TextLayout {
    void getBounds(microtex::Rect &r) override { r = microtex::Rect{}; }
    void draw(microtex::Graphics2D &, float, float) override {}
};

struct Factory final : microtex::PlatformFactory {
    microtex::sptr<microtex::Font> createFont(const std::string &) override {
        return std::make_shared<NoFont>();
    }
    microtex::sptr<microtex::TextLayout>
    createTextLayout(const std::string &, microtex::FontStyle, float) override {
        return std::make_shared<NoLayout>();
    }
};

int holders = 0;

} // namespace

namespace impl {

bool tex_acquire() {
    if (holders > 0) {
        ++holders;
        return true;
    }
    try {
        microtex::PlatformFactory::registerFactory("simview",
                                                   std::make_unique<Factory>());
        microtex::PlatformFactory::activate("simview");
        const microtex::FontSrcData src(sizeof sv_font_math, sv_font_math);
        microtex::MicroTeX::init(src);
    } catch (const std::exception &e) {
        return set_error(std::string("the math font would not load: ") +
                         e.what()),
               false;
    } catch (...) {
        return set_error("the math font would not load"), false;
    }
    holders = 1;
    return true;
}

void tex_release() {
    if (holders <= 0)
        return;
    if (--holders == 0)
        microtex::MicroTeX::release();
}

bool tex_raster(const std::string &tex, float px, TexBitmap &out) {
    if (holders <= 0)
        return set_error("a formula was asked for before the math font was "
                         "acquired"),
               false;
    if (!(px > 0.0f))
        return set_error("a formula needs a size above zero"), false;

    std::unique_ptr<microtex::Render> r;
    try {
        r.reset(microtex::MicroTeX::parse(tex, 0, px, px * 0.25f,
                                          microtex::black, false));
    } catch (const std::exception &e) {
        return set_error("the formula \"" + tex +
                         "\" would not parse: " + e.what()),
               false;
    } catch (...) {
        return set_error("the formula \"" + tex + "\" would not parse"), false;
    }
    if (!r)
        return set_error("the formula \"" + tex + "\" would not parse"), false;

    // Padded by a few pixels: an italic overhangs its advance, and the
    // rasterizer clamps at the edge rather than reading past it.
    constexpr int pad = 3;
    const int lw = std::max(r->getWidth(), 1), lh = std::max(r->getHeight(), 1);
    const int w = lw + 2 * pad, h = lh + 2 * pad;
    Canvas g(w, h);
    try {
        r->draw(g, pad, pad);
    } catch (const std::exception &e) {
        return set_error("the formula \"" + tex +
                         "\" would not draw: " + e.what()),
               false;
    } catch (...) {
        return set_error("the formula \"" + tex + "\" would not draw"), false;
    }
    out.w = w;
    out.h = h;
    out.ascent = float(pad) + r->getBaseline() * float(lh);
    out.advance = float(lw);
    out.a = g.take();
    return true;
}

} // namespace impl
} // namespace sv
