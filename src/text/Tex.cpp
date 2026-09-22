#include "Tex.h"

#include "../core/Error.h"
#include "Raster.h"

#include <MathFont.h>
#include <graphic/graphic.h>
#include <microtex.h>
#include <msdfgen.h>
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

// The same interface, collecting instead of filling: every path
// becomes a contour of msdfgen's shape, a rectangle four lines. One
// shape for the whole formula, so the field is made once over it.
class Outline final : public microtex::Graphics2D {
  public:
    msdfgen::Shape &shape() { return shape_; }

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
    void drawGlyph(microtex::u16, float, float) override {}
    bool beginPath(microtex::i32) override { return false; }

    void moveTo(float x, float y) override {
        closePath();
        contour_ = &shape_.addContour();
        start_ = cur_ = at(x, y);
        area_ = perimeter_ = 0.0;
    }

    void lineTo(float x, float y) override {
        const msdfgen::Point2 p = at(x, y);
        if (contour_ && !same(p, cur_))
            step(msdfgen::EdgeHolder(cur_, p), p);
        cur_ = p;
    }

    void cubicTo(float x1, float y1, float x2, float y2, float x3,
                 float y3) override {
        const msdfgen::Point2 p = at(x3, y3);
        if (contour_ && !same(p, cur_))
            step(msdfgen::EdgeHolder(cur_, at(x1, y1), at(x2, y2), p), p);
        cur_ = p;
    }

    void quadTo(float x1, float y1, float x2, float y2) override {
        const msdfgen::Point2 p = at(x2, y2);
        if (contour_ && !same(p, cur_))
            step(msdfgen::EdgeHolder(cur_, at(x1, y1), p), p);
        cur_ = p;
    }

    // A sliver — a hairline helper rule — fills as nothing but fields
    // as anything between its two long edges. Area over perimeter is
    // a mean thickness; under half a pixel it is dropped.
    void closePath() override {
        if (contour_ && !same(cur_, start_))
            step(msdfgen::EdgeHolder(cur_, start_), start_);
        if (contour_ && (contour_->edges.size() < 2 ||
                         std::fabs(area_) * 0.5 < 0.25 * perimeter_))
            shape_.contours.pop_back();
        contour_ = nullptr;
    }

    void fillPath(microtex::i32) override {
        closePath();
        orient();
    }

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
        orient();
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
        orient();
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
    // Orientation is settled per FILL — one glyph, one rule — where
    // outer and hole are what they seem; over the whole formula an
    // arrow's overlapping extenders got some reversed (docs/text.md).
    void orient() {
        std::vector<msdfgen::Contour> &all = shape_.contours;
        if (oriented_ >= all.size())
            return;
        msdfgen::Shape part;
        for (std::size_t i = oriented_; i < all.size(); ++i)
            part.addContour(std::move(all[i]));
        all.resize(oriented_);
        part.orientContours();
        for (msdfgen::Contour &c : part.contours)
            all.push_back(std::move(c));
        oriented_ = all.size();
    }

    msdfgen::Point2 at(float x, float y) const {
        return {double(a_ * x + c_ * y + e_), double(b_ * x + d_ * y + f_)};
    }

    static bool same(msdfgen::Point2 p, msdfgen::Point2 q) {
        return std::fabs(p.x - q.x) < 1e-6 && std::fabs(p.y - q.y) < 1e-6;
    }

    // One edge to `p`, with the running shoelace area and the chord
    // length that stand in for the contour's area and perimeter.
    void step(msdfgen::EdgeHolder edge, msdfgen::Point2 p) {
        contour_->addEdge(std::move(edge));
        area_ += cur_.x * p.y - p.x * cur_.y;
        perimeter_ += std::hypot(p.x - cur_.x, p.y - cur_.y);
    }

    float a_ = 1.0f, b_ = 0.0f, c_ = 0.0f, d_ = 1.0f, e_ = 0.0f, f_ = 0.0f;
    microtex::color color_ = microtex::black;
    microtex::Stroke stroke_{};
    microtex::sptr<microtex::Font> font_;
    float size_ = 0.0f;
    msdfgen::Shape shape_;
    msdfgen::Contour *contour_ = nullptr;
    msdfgen::Point2 start_{}, cur_{};
    double area_ = 0.0; // twice the shoelace area over the edge ends
    double perimeter_ = 0.0;
    std::size_t oriented_ = 0; // contours already settled by orient()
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

bool tex_msdf(const std::string &tex, float px, float range, TexBitmap &out) {
    if (holders <= 0)
        return set_error("a formula was asked for before the math font was "
                         "acquired"),
               false;
    if (!(px > 0.0f))
        return set_error("a formula needs a size above zero"), false;
    if (!(range > 0.0f))
        return set_error("a distance field needs a range above zero"), false;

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

    // The pad holds the field's whole range, so the edge's far side is
    // in the bitmap and a sample just outside the quad reads "out".
    const int pad = int(std::ceil(range)) + 2;
    const int lw = std::max(r->getWidth(), 1), lh = std::max(r->getHeight(), 1);
    const int w = lw + 2 * pad, h = lh + 2 * pad;
    Outline g;
    try {
        r->draw(g, pad, pad);
    } catch (const std::exception &e) {
        return set_error("the formula \"" + tex +
                         "\" would not draw: " + e.what()),
               false;
    } catch (...) {
        return set_error("the formula \"" + tex + "\" would not draw"), false;
    }

    // The outlines are y-down, as the bitmap is. Overlaps (a radical's
    // rule over its sign, an accent over its base) are unioned, not
    // cut; each fill's contours were oriented as it closed.
    msdfgen::Shape &shape = g.shape();
    shape.setYAxisOrientation(msdfgen::Y_DOWNWARD);
    shape.normalize();
    msdfgen::edgeColoringSimple(shape, 3.0);
    msdfgen::Bitmap<float, 3> field(w, h, msdfgen::Y_DOWNWARD);
    msdfgen::generateMSDF(field, shape,
                          msdfgen::Projection(msdfgen::Vector2(1.0, 1.0),
                                              msdfgen::Vector2(0.0, 0.0)),
                          msdfgen::Range(double(range)),
                          msdfgen::MSDFGeneratorConfig(true));

    out.w = w;
    out.h = h;
    out.channels = 3;
    out.ascent = float(pad) + r->getBaseline() * float(lh);
    out.advance = float(lw);
    out.a.assign(std::size_t(w) * h * 3, 0);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = std::clamp(field(x, y)[c], 0.0f, 1.0f);
                out.a[(std::size_t(y) * w + x) * 3 + c] =
                    std::uint8_t(v * 255.0f + 0.5f);
            }
    return true;
}

} // namespace impl
} // namespace sv
