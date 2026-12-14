// A model is posed by its clip and skinned on the device. Asked of the
// picture: a ribbon two joints tall stands straight at rest, its top
// half folds sideways when the clip bends the upper joint, a blend
// halfway folds it halfway, and placing it moves it. The file is
// written here, so the check needs no asset on disk.
#include "harness/Harness.h"

#include <simview/simview.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::string base64(const std::vector<unsigned char> &in) {
    const char *t =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const unsigned v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += t[(v >> 6) & 63];
        out += t[v & 63];
    }
    if (i + 1 == in.size()) {
        const unsigned v = in[i] << 16;
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        const unsigned v = (in[i] << 16) | (in[i + 1] << 8);
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += t[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

template <class T> void put(std::vector<unsigned char> &b, const T &v) {
    const auto *p = reinterpret_cast<const unsigned char *>(&v);
    b.insert(b.end(), p, p + sizeof v);
}

// A ribbon 0.4 wide and 2 tall in glTF's XY plane, the lower half on
// joint 0 and the top edge on joint 1, which sits at y = 1. The clip
// turns joint 1 a quarter turn about Z by t = 1 and holds it to t = 2.
std::string ribbon_gltf() {
    std::vector<unsigned char> b;
    const float ys[3] = {0.0f, 1.0f, 2.0f};
    for (float y : ys)
        for (float x : {-0.2f, 0.2f}) {
            put(b, x);
            put(b, y);
            put(b, 0.0f);
        }
    for (int k = 0; k < 6; ++k) {
        put(b, 0.0f);
        put(b, 0.0f);
        put(b, 1.0f);
    }
    for (int k = 0; k < 6; ++k) {
        const std::uint16_t j[4] = {std::uint16_t(k >= 4 ? 1 : 0), 0, 0, 0};
        put(b, j);
    }
    for (int k = 0; k < 6; ++k) {
        const float w[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        put(b, w);
    }
    const std::uint16_t idx[12] = {0, 1, 3, 0, 3, 2, 2, 3, 5, 2, 5, 4};
    put(b, idx);
    const float ibm0[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const float ibm1[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1};
    put(b, ibm0);
    put(b, ibm1);
    const float times[3] = {0.0f, 1.0f, 2.0f};
    put(b, times);
    const float s = std::sqrt(0.5f);
    const float rot[12] = {0, 0, 0, 1, 0, 0, s, s, 0, 0, s, s};
    put(b, rot);

    std::string j = R"({
 "asset": {"version": "2.0"},
 "scene": 0,
 "scenes": [{"nodes": [0, 1]}],
 "nodes": [
  {"mesh": 0, "skin": 0},
  {"children": [2]},
  {"translation": [0, 1, 0]}
 ],
 "skins": [{"joints": [1, 2], "inverseBindMatrices": 5}],
 "meshes": [{"primitives": [{
   "attributes": {"POSITION": 0, "NORMAL": 1, "JOINTS_0": 2, "WEIGHTS_0": 3},
   "indices": 4}]}],
 "animations": [{"name": "bend",
   "samplers": [{"input": 6, "output": 7, "interpolation": "LINEAR"}],
   "channels": [{"sampler": 0, "target": {"node": 2, "path": "rotation"}}]}],
 "buffers": [{"byteLength": )" +
                    std::to_string(b.size()) +
                    R"(, "uri": "data:application/octet-stream;base64,)" +
                    base64(b) + R"("}],
 "bufferViews": [
  {"buffer": 0, "byteOffset": 0, "byteLength": 72},
  {"buffer": 0, "byteOffset": 72, "byteLength": 72},
  {"buffer": 0, "byteOffset": 144, "byteLength": 48},
  {"buffer": 0, "byteOffset": 192, "byteLength": 96},
  {"buffer": 0, "byteOffset": 288, "byteLength": 24},
  {"buffer": 0, "byteOffset": 312, "byteLength": 128},
  {"buffer": 0, "byteOffset": 440, "byteLength": 12},
  {"buffer": 0, "byteOffset": 452, "byteLength": 48}
 ],
 "accessors": [
  {"bufferView": 0, "componentType": 5126, "count": 6, "type": "VEC3",
   "min": [-0.2, 0, 0], "max": [0.2, 2, 0]},
  {"bufferView": 1, "componentType": 5126, "count": 6, "type": "VEC3"},
  {"bufferView": 2, "componentType": 5123, "count": 6, "type": "VEC4"},
  {"bufferView": 3, "componentType": 5126, "count": 6, "type": "VEC4"},
  {"bufferView": 4, "componentType": 5123, "count": 12, "type": "SCALAR"},
  {"bufferView": 5, "componentType": 5126, "count": 2, "type": "MAT4"},
  {"bufferView": 6, "componentType": 5126, "count": 3, "type": "SCALAR",
   "min": [0], "max": [2]},
  {"bufferView": 7, "componentType": 5126, "count": 3, "type": "VEC4"}
 ]
})";
    return j;
}

struct Box {
    unsigned x0 = ~0u, x1 = 0, y0 = ~0u, y1 = 0;
    std::size_t n = 0;
};

Box lit_box(const Bmp &img) {
    Box b;
    for (unsigned y = 0; y < img.h; ++y)
        for (unsigned x = 0; x < img.w; ++x)
            if (lit(img, x, y, 60)) {
                b.x0 = std::min(b.x0, x);
                b.x1 = std::max(b.x1, x);
                b.y0 = std::min(b.y0, y);
                b.y1 = std::max(b.y1, y);
                ++b.n;
            }
    return b;
}

} // namespace

int main() {
    harness::begin();
    using namespace sv;

    const auto path =
        std::filesystem::temp_directory_path() / "simview_model_check.gltf";
    {
        std::ofstream f(path);
        f << ribbon_gltf();
    }

    App app({.size = {600, 600}, .headless = true});
    if (!app)
        return check::skip("model", LastError());

    auto w = app.World({.grid = false, .axes = false, .controls = false});
    REQUIRE(bool(w));
    w.Camera({.focus = {0.0f, 0.0f, 1.0f},
              .distance = 6.0f,
              .azimuth_deg = -90.0f,
              .elevation_deg = 0.0f})
        .Ambient(1.0f, 1.0f, 1.0f);

    // A file that is not there is refused by name, and nothing is added.
    auto missing = w.Model("/no/such/model.glb");
    CHECK(!missing);
    CHECK(std::string(LastError()).find("could not be read") !=
          std::string::npos);

    auto m = w.Model(path.string().c_str());
    REQUIRE(bool(m));
    CHECK_EQ(m.ClipCount(), 1);
    CHECK(std::strcmp(m.ClipName(0), "bend") == 0);
    CHECK_EQ(m.FindClip("BEN"), 0);
    CHECK_EQ(m.FindClip("walk"), -1);
    CHECK_LT(std::fabs(m.ClipDuration(0) - 2.0f), 1e-6f);
    CHECK_EQ(m.JointCount(), 2);

    // Y-up made Z-up, feet on the ground: two tall from z = 0.
    float lo[3], hi[3];
    REQUIRE(m.Extent(lo, hi));
    std::printf("  rest box z %.3f .. %.3f, x %.3f .. %.3f\n", lo[2], hi[2],
                lo[0], hi[0]);
    CHECK_LT(std::fabs(lo[2]), 1e-4f);
    CHECK_LT(std::fabs(hi[2] - 2.0f), 1e-4f);

    auto look = [&](const char *name, Box &out) {
        for (int f = 0; f < 2; ++f)
            app.Step();
        Bmp img;
        if (!harness::shot(app, name, img))
            return false;
        out = lit_box(img);
        return true;
    };

    // At rest: tall and thin.
    m.Pose({.a = 0, .ta = 0.0f});
    Box rest;
    REQUIRE(look("model_rest", rest));

    // Bent: the top half lies sideways, so the picture is wider and
    // shorter — and a palette that never reached the device fails here.
    m.Pose({.a = 0, .ta = 1.0f});
    Box bent;
    REQUIRE(look("model_bent", bent));

    // Halfway by blend, not by time: between the two on both counts.
    m.Pose({.a = 0, .ta = 0.0f, .b = 0, .tb = 1.0f, .blend = 0.5f});
    Box half;
    REQUIRE(look("model_half", half));

    const unsigned rw = rest.x1 - rest.x0, rh = rest.y1 - rest.y0;
    const unsigned bw = bent.x1 - bent.x0, bh = bent.y1 - bent.y0;
    const unsigned hw = half.x1 - half.x0, hh = half.y1 - half.y0;
    std::printf("  rest %ux%u, half %ux%u, bent %ux%u px\n", rw, rh, hw, hh,
                bw, bh);
    CHECK_GT(rest.n, 1000u);
    CHECK_GT(rh, 3u * rw);
    CHECK_GT(bw, 2u * rw);
    CHECK_LT(double(bh), 0.7 * double(rh));
    CHECK_GT(hw, rw);
    CHECK_LT(hw, bw);
    CHECK_LT(hh, rh);
    CHECK_GT(hh, bh);

    // Placed a metre along X: the same picture, moved across.
    m.Pose({.a = 0, .ta = 0.0f});
    m.Place({.at = {1.0f, 0.0f, 0.0f}});
    Box moved;
    REQUIRE(look("model_moved", moved));
    const int shift = int(moved.x0 + moved.x1) / 2 - int(rest.x0 + rest.x1) / 2;
    std::printf("  placed one metre along x: %d px across\n", shift);
    CHECK_GT(std::abs(shift), 40);
    CHECK_LT(std::abs(int(moved.x1 - moved.x0) - int(rw)), 4);

    std::filesystem::remove(path);
    return check::summary("model");
}
