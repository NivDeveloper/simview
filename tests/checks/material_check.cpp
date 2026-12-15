// A model's materials, asked of the picture. Each scene is a small glTF
// written here, with its images as PNGs written here too, so the check
// needs no asset on disk: the colour space of a map, emission, mask and
// blend, which faces a single-sided material keeps, a normal map, the
// roughness and metallic factors, mipmaps, and hiding a part.
#include "harness/Harness.h"

#include <simview/simview.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using f32 = float;
using idx = std::size_t;

// ---------------------------------------------------------------- PNG

u32 crc32(const u8 *p, idx n, u32 c = 0xffffffffu) {
    for (idx i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k)
            c = c & 1u ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c;
}

void be32(std::vector<u8> &out, u32 v) {
    for (int s = 24; s >= 0; s -= 8)
        out.push_back(u8(v >> s));
}

void chunk(std::vector<u8> &out, const char *type,
           const std::vector<u8> &data) {
    be32(out, u32(data.size()));
    std::vector<u8> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    be32(out, crc32(body.data(), body.size()) ^ 0xffffffffu);
}

// RGBA8 with stored (uncompressed) deflate blocks: what stb_image reads,
// written without zlib.
std::vector<u8> png(i32 w, i32 h, const std::vector<u8> &rgba) {
    std::vector<u8> raw;
    for (i32 y = 0; y < h; ++y) {
        raw.push_back(0);
        auto row = rgba.begin() + idx(y) * idx(w) * 4;
        raw.insert(raw.end(), row, row + idx(w) * 4);
    }

    std::vector<u8> z = {0x78, 0x01};
    for (idx at = 0; at < raw.size(); at += 65535) {
        idx n = std::min<idx>(65535, raw.size() - at);
        z.push_back(at + n == raw.size() ? 1 : 0);
        z.push_back(u8(n));
        z.push_back(u8(n >> 8));
        z.push_back(u8(~n));
        z.push_back(u8(~n >> 8));
        z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
    }
    u32 a = 1, b = 0;
    for (u8 c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    be32(z, b << 16 | a);

    std::vector<u8> header;
    be32(header, u32(w));
    be32(header, u32(h));
    header.insert(header.end(), {8, 6, 0, 0, 0});

    std::vector<u8> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

// --------------------------------------------------------------- glTF

std::string base64(const std::vector<u8> &in) {
    const char *t =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (idx i = 0; i < in.size(); i += 3) {
        u32 v = u32(in[i]) << 16;
        if (i + 1 < in.size())
            v |= u32(in[i + 1]) << 8;
        if (i + 2 < in.size())
            v |= in[i + 2];
        out += t[(v >> 18) & 63];
        out += t[(v >> 12) & 63];
        out += i + 1 < in.size() ? t[(v >> 6) & 63] : '=';
        out += i + 2 < in.size() ? t[v & 63] : '=';
    }
    return out;
}

// Triangles in glTF's own frame: +Y up, the front facing +Z.
struct Mesh {
    std::vector<f32> pos, nrm, uv;
    std::vector<u32> idx;
};

// A square in the XY plane at depth z, centred on (cx, cy). Facing +Z,
// counter-clockwise as glTF's front is, unless `back`.
Mesh quad(f32 cx, f32 cy, f32 half, f32 z = 0.0f, bool back = false) {
    Mesh m;
    const f32 xs[4] = {-1, 1, 1, -1}, ys[4] = {-1, -1, 1, 1};
    for (int k = 0; k < 4; ++k) {
        m.pos.insert(m.pos.end(), {cx + xs[k] * half, cy + ys[k] * half, z});
        m.nrm.insert(m.nrm.end(), {0.0f, 0.0f, back ? -1.0f : 1.0f});
        m.uv.insert(m.uv.end(), {0.5f + 0.5f * xs[k], 0.5f - 0.5f * ys[k]});
    }
    if (back)
        m.idx = {0, 2, 1, 0, 3, 2};
    else
        m.idx = {0, 1, 2, 0, 2, 3};
    return m;
}

Mesh sphere(f32 cx, f32 cy, f32 r) {
    Mesh m;
    const int rings = 48, segs = 96;
    const f32 pi = 3.14159265f;
    for (int i = 0; i <= rings; ++i)
        for (int j = 0; j <= segs; ++j) {
            f32 th = pi * f32(i) / rings, ph = 2.0f * pi * f32(j) / segs;
            f32 n[3] = {std::sin(th) * std::cos(ph), std::cos(th),
                        std::sin(th) * std::sin(ph)};
            m.pos.insert(m.pos.end(), {cx + r * n[0], cy + r * n[1], r * n[2]});
            m.nrm.insert(m.nrm.end(), {n[0], n[1], n[2]});
            m.uv.insert(m.uv.end(), {f32(j) / segs, f32(i) / rings});
        }
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < segs; ++j) {
            u32 a = u32(i * (segs + 1) + j), b = a + u32(segs + 1);
            m.idx.insert(m.idx.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    return m;
}

struct Gltf {
    std::vector<u8> bin;
    std::vector<std::string> views, accessors, images, materials, meshes, nodes;

    i32 view(const void *data, idx bytes) {
        while (bin.size() % 4)
            bin.push_back(0);
        views.push_back(R"({"buffer": 0, "byteOffset": )" +
                        std::to_string(bin.size()) + R"(, "byteLength": )" +
                        std::to_string(bytes) + "}");
        const u8 *p = static_cast<const u8 *>(data);
        bin.insert(bin.end(), p, p + bytes);
        return i32(views.size() - 1);
    }

    i32 accessor(const std::vector<f32> &v, int width, const char *type,
                 bool bounds = false) {
        std::string extra;
        if (bounds) {
            std::string lo, hi;
            for (int c = 0; c < width; ++c) {
                f32 a = 1e30f, b = -1e30f;
                for (idx k = idx(c); k < v.size(); k += idx(width)) {
                    a = std::min(a, v[k]);
                    b = std::max(b, v[k]);
                }
                lo += (c ? ", " : "") + std::to_string(a);
                hi += (c ? ", " : "") + std::to_string(b);
            }
            extra = R"(, "min": [)" + lo + R"(], "max": [)" + hi + "]";
        }
        i32 at = view(v.data(), v.size() * 4);
        accessors.push_back(R"({"bufferView": )" + std::to_string(at) +
                            R"(, "componentType": 5126, "count": )" +
                            std::to_string(v.size() / idx(width)) +
                            R"(, "type": ")" + type + "\"" + extra + "}");
        return i32(accessors.size() - 1);
    }

    i32 indices(const std::vector<u32> &v) {
        i32 at = view(v.data(), v.size() * 4);
        accessors.push_back(R"({"bufferView": )" + std::to_string(at) +
                            R"(, "componentType": 5125, "count": )" +
                            std::to_string(v.size()) +
                            R"(, "type": "SCALAR"})");
        return i32(accessors.size() - 1);
    }

    // An image and the texture that reads it share an index.
    i32 image(i32 w, i32 h, const std::vector<u8> &rgba) {
        std::vector<u8> file = png(w, h, rgba);
        i32 at = view(file.data(), file.size());
        images.push_back(R"({"bufferView": )" + std::to_string(at) +
                         R"(, "mimeType": "image/png"})");
        return i32(images.size() - 1);
    }

    i32 material(const std::string &json) {
        materials.push_back(json);
        return i32(materials.size() - 1);
    }

    void add(const Mesh &m, i32 material, const std::string &name = "") {
        i32 p = accessor(m.pos, 3, "VEC3", true);
        i32 n = accessor(m.nrm, 3, "VEC3");
        i32 t = accessor(m.uv, 2, "VEC2");
        i32 x = indices(m.idx);
        meshes.push_back(R"({"primitives": [{"attributes": {"POSITION": )" +
                         std::to_string(p) + R"(, "NORMAL": )" +
                         std::to_string(n) + R"(, "TEXCOORD_0": )" +
                         std::to_string(t) + R"(}, "indices": )" +
                         std::to_string(x) + R"(, "material": )" +
                         std::to_string(material) + "}]}");
        nodes.push_back(R"({"mesh": )" + std::to_string(meshes.size() - 1) +
                        R"(, "name": ")" + name + "\"}");
    }

    static std::string list(const std::vector<std::string> &v) {
        std::string out = "[";
        for (idx k = 0; k < v.size(); ++k)
            out += (k ? ",\n  " : "") + v[k];
        return out + "]";
    }

    std::string json() const {
        std::string scene;
        std::vector<std::string> textures;
        for (idx k = 0; k < nodes.size(); ++k)
            scene += (k ? ", " : "") + std::to_string(k);
        for (idx k = 0; k < images.size(); ++k)
            textures.push_back(R"({"source": )" + std::to_string(k) + "}");

        std::string out = R"({"asset": {"version": "2.0"}, "scene": 0,
 "scenes": [{"nodes": [)" +
                          scene + R"(]}],
 "nodes": )" + list(nodes) +
                          R"(,
 "meshes": )" + list(meshes) +
                          R"(,
 "materials": )" + list(materials) +
                          R"(,
 "accessors": )" + list(accessors) +
                          R"(,
 "bufferViews": )" + list(views) +
                          R"(,
 "buffers": [{"byteLength": )" +
                          std::to_string(bin.size()) +
                          R"(, "uri": "data:application/octet-stream;base64,)" +
                          base64(bin) + R"("}])";
        if (!images.empty())
            out += ",\n \"images\": " + list(images) +
                   ",\n \"textures\": " + list(textures);
        return out + "}";
    }
};

// -------------------------------------------------------------- scenes

struct Light {
    f32 direction[3];
    f32 intensity;
};

struct Setup {
    f32 distance = 2.5f;
    std::vector<Light> lights; // none: one light at zero, so only emission
    std::function<void(sv::Model &)> before;
};

// The file drawn from the front, centred, in a window 400 square. The
// camera sits on the world's +Y side, where glTF's +Z front faces.
bool render(const Gltf &g, const char *name, const Setup &sc, Bmp &out) {
    std::string path = harness::tmp_path(std::string(name) + ".gltf");
    {
        std::ofstream f(path);
        f << g.json();
    }

    auto app = sv::App({
        .size = {400, 400},
        .headless = true,
    });
    if (!app)
        return false;

    auto w = app.World({
        .grid = false,
        .axes = false,
        .controls = false,
    });
    auto m = w.Model(path.c_str());
    std::remove(path.c_str());
    if (!m) {
        std::printf("  %s: %s\n", name, sv::LastError());
        return false;
    }

    float lo[3], hi[3];
    m.Extent(lo, hi);
    w.Camera({
        .focus = {0.5f * (lo[0] + hi[0]), 0.0f, 0.5f * (lo[2] + hi[2])},
        .distance = sc.distance,
        .azimuth_deg = 90.0f,
        .elevation_deg = 0.0f,
    });
    w.Ambient(0.0f, 0.0f, 0.0f);
    if (sc.lights.empty())
        w.Light({.intensity = 0.0f});
    for (const Light &l : sc.lights)
        w.Light({
            .direction = {l.direction[0], l.direction[1], l.direction[2]},
            .intensity = l.intensity,
        });

    if (sc.before)
        sc.before(m);
    for (int f = 0; f < 2; ++f)
        app.Step();
    return harness::shot(app, name, out);
}

int brightness(const Bmp &img, unsigned x, unsigned y) {
    const auto &p = img.at(x, y);
    return (p[0] + p[1] + p[2]) / 3;
}

// The brightest pixel in columns [x0, x1).
std::array<int, 3> peak(const Bmp &img, unsigned x0, unsigned x1) {
    std::array<int, 3> best{};
    int most = -1;
    for (unsigned y = 0; y < img.h; ++y)
        for (unsigned x = x0; x < x1; ++x) {
            const auto &p = img.at(x, y);
            if (p[0] + p[1] + p[2] > most) {
                most = p[0] + p[1] + p[2];
                best = p;
            }
        }
    return best;
}

const char *kEmissiveWhite =
    R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1]},
        "emissiveFactor": [1, 1, 1]})";

} // namespace

int main() {
    harness::begin();
    using namespace sv;

    {
        App probe({.size = {64, 64}, .headless = true});
        if (!probe)
            return check::skip("material", LastError());
    }

    // An emissive map, sRGB 128 grey, with no light at all. Emission is
    // all that can light it, and read as sRGB it comes back as 128; a
    // UNORM upload would add the curve again and show about 188.
    {
        Gltf g;
        i32 img = g.image(1, 1, {128, 128, 128, 255});
        i32 mat = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1]},
                "emissiveFactor": [1, 1, 1],
                "emissiveTexture": {"index": )" +
            std::to_string(img) + "}}");
        g.add(quad(0, 0, 0.5f), mat);

        Bmp img_out;
        REQUIRE(render(g, "material_srgb", {}, img_out));
        int c = brightness(img_out, 200, 200);
        std::printf("  emissive sRGB 128 with no light: %d\n", c);
        CHECK_GT(c, 100);
        CHECK_LT(std::abs(c - 128), 4);
    }

    // Mask: the left half of the base map is clear, the right opaque.
    // Under the cutoff the fragment goes, and the background shows.
    {
        Gltf g;
        i32 img = g.image(2, 1, {255, 255, 255, 0, 255, 255, 255, 255});
        i32 mat = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1],
                "baseColorTexture": {"index": )" +
            std::to_string(img) + R"(}},
                "emissiveFactor": [1, 1, 1],
                "alphaMode": "MASK", "alphaCutoff": 0.5})");
        g.add(quad(0, 0, 0.5f), mat);

        Bmp img_out;
        REQUIRE(render(g, "material_mask", {}, img_out));
        int left = brightness(img_out, 150, 200);
        int right = brightness(img_out, 250, 200);
        int bg = brightness(img_out, 5, 5);
        std::printf("  mask: clear half %d, opaque half %d, background %d\n",
                    left, right, bg);
        CHECK_GT(right, 240);
        CHECK_LT(std::abs(left - bg), 6);
    }

    // Blend: a red half-alpha square in front of a blue opaque one. The
    // overlap is both, half each; drawn opaque it would be red alone.
    {
        Gltf g;
        i32 red = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 0.5]},
                "emissiveFactor": [1, 0, 0], "alphaMode": "BLEND"})");
        i32 blue = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1]},
                "emissiveFactor": [0, 0, 1]})");
        g.add(quad(0, 0, 0.5f, 0.2f), red);
        g.add(quad(0, 0, 0.5f, -0.2f), blue);

        Bmp img_out;
        REQUIRE(render(g, "material_blend", {}, img_out));
        const auto &p = img_out.at(200, 200);
        std::printf("  blend: red at half over blue: %d %d %d\n", p[0], p[1],
                    p[2]);
        CHECK_GT(p[0], 100);
        CHECK_LT(p[0], 160);
        CHECK_GT(p[2], 100);
        CHECK_LT(p[2], 160);
    }

    // Three squares: facing the camera, facing away, and facing away but
    // double-sided. Only the single-sided back face is gone.
    {
        Gltf g;
        i32 one = g.material(kEmissiveWhite);
        i32 two = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1]},
                "emissiveFactor": [1, 1, 1], "doubleSided": true})");
        g.add(quad(-1.2f, 0, 0.4f), one);
        g.add(quad(0, 0, 0.4f, 0.0f, true), one);
        g.add(quad(1.2f, 0, 0.4f, 0.0f, true), two);

        Bmp img_out;
        REQUIRE(render(g, "material_sides", {.distance = 5.0f}, img_out));
        int front = brightness(img_out, 200 - 98, 200);
        int back = brightness(img_out, 200, 200);
        int both = brightness(img_out, 200 + 98, 200);
        std::printf("  sides: front %d, back single %d, back double %d\n",
                    front, back, both);
        CHECK_GT(front, 240);
        CHECK_LT(back, 100);
        CHECK_GT(both, 240);
    }

    // A normal map that tilts every normal 45 degrees along +u, lit from
    // that side: the mapped square faces the light, the plain one does not.
    {
        Gltf g;
        i32 img = g.image(1, 1, {218, 128, 218, 255});
        i32 plain = g.material(
            R"({"pbrMetallicRoughness": {"metallicFactor": 0,
                "roughnessFactor": 1}})");
        i32 mapped = g.material(
            R"({"pbrMetallicRoughness": {"metallicFactor": 0,
                "roughnessFactor": 1},
                "normalTexture": {"index": )" +
            std::to_string(img) + "}}");
        g.add(quad(-0.6f, 0, 0.4f), plain);
        g.add(quad(0.6f, 0, 0.4f), mapped);

        // glTF's +X is the world's -X, and its front the world's +Y.
        Setup sc{
            .distance = 3.0f,
            .lights = {{{-0.7071f, 0.7071f, 0.0f}, 0.6f}},
        };
        Bmp img_out;
        REQUIRE(render(g, "material_normal", sc, img_out));
        int flat = brightness(img_out, 120, 200);
        int tilted = brightness(img_out, 280, 200);
        std::printf("  normal map: plain %d, mapped %d\n", flat, tilted);
        CHECK_GT(flat, 60);
        CHECK_GT(tilted, flat + 15);
    }

    // Roughness: the same grey sphere at 0.15 and at 0.9, a light behind
    // the camera. The smooth one's highlight is a hot spot the rough lacks.
    {
        Gltf g;
        i32 smooth = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1],
                "metallicFactor": 0, "roughnessFactor": 0.15}})");
        i32 rough = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.5, 0.5, 1],
                "metallicFactor": 0, "roughnessFactor": 0.9}})");
        g.add(sphere(-0.6f, 0, 0.45f), smooth);
        g.add(sphere(0.6f, 0, 0.45f), rough);

        Setup sc{
            .distance = 3.0f,
            .lights = {{{0.0f, 1.0f, 0.0f}, 1.0f}},
        };
        Bmp img_out;
        REQUIRE(render(g, "material_rough", sc, img_out));
        auto s = peak(img_out, 0, 200), r = peak(img_out, 200, 400);
        std::printf("  roughness: smooth peak %d, rough peak %d\n", s[1], r[1]);
        CHECK_GT(s[1], r[1] + 60);
    }

    // Metallic: a red sphere, metal and not. A dielectric's highlight is
    // the light's white; a metal's is its own colour.
    {
        Gltf g;
        i32 metal = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1],
                "metallicFactor": 1, "roughnessFactor": 0.3}})");
        i32 plastic = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1],
                "metallicFactor": 0, "roughnessFactor": 0.3}})");
        g.add(sphere(-0.6f, 0, 0.45f), metal);
        g.add(sphere(0.6f, 0, 0.45f), plastic);

        Setup sc{
            .distance = 3.0f,
            .lights = {{{0.0f, 1.0f, 0.0f}, 1.0f}},
        };
        Bmp img_out;
        REQUIRE(render(g, "material_metal", sc, img_out));
        auto m = peak(img_out, 0, 200), p = peak(img_out, 200, 400);
        std::printf("  metallic: metal peak %d %d %d, plastic peak %d %d %d\n",
                    m[0], m[1], m[2], p[0], p[1], p[2]);
        CHECK_GT(m[0], 200);
        CHECK_LT(m[1], m[0] / 3);
        CHECK_GT(p[1], 200);
    }

    // Mips: a four-texel checker, 256 square, on a square a few pixels
    // wide. Filtered down it is an even grey; read at level 0, noise.
    {
        std::vector<u8> checker;
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                u8 v = (x / 4 + y / 4) % 2 ? 255 : 0;
                checker.insert(checker.end(), {v, v, v, 255});
            }

        Gltf g;
        i32 img = g.image(256, 256, checker);
        i32 mat = g.material(
            R"({"pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 1]},
                "emissiveFactor": [1, 1, 1],
                "emissiveTexture": {"index": )" +
            std::to_string(img) + "}}");
        g.add(quad(0, 0, 0.5f), mat);

        Bmp img_out;
        // Not a whole number of texels a pixel, or level 0 aliases to a
        // flat grey of its own.
        REQUIRE(render(g, "material_mips", {.distance = 27.3f}, img_out));
        double sum = 0.0, sq = 0.0;
        int n = 0;
        for (unsigned y = 197; y < 204; ++y)
            for (unsigned x = 197; x < 204; ++x) {
                double c = brightness(img_out, x, y);
                sum += c;
                sq += c * c;
                ++n;
            }
        double mean = sum / n, spread = std::sqrt(sq / n - mean * mean);
        std::printf("  mips: far checker mean %.0f, spread %.1f\n", mean,
                    spread);
        CHECK_GT(mean, 150.0);
        CHECK_LT(spread, 12.0);
    }

    // Parts: two named squares. Hiding one takes its pixels and only its.
    {
        Gltf g;
        i32 mat = g.material(kEmissiveWhite);
        g.add(quad(-0.6f, 0, 0.4f), mat, "hat");
        g.add(quad(0.6f, 0, 0.4f), mat, "sword");

        Bmp shown, hidden;
        i32 count = 0;
        std::string first, second;
        Setup sc{
            .distance = 3.0f,
            .before =
                [&](sv::Model &m) {
                    count = m.PartCount();
                    first = m.PartName(0);
                    second = m.PartName(1);
                },
        };
        REQUIRE(render(g, "material_parts", sc, shown));
        CHECK_EQ(count, 2);
        CHECK(first == "hat");
        CHECK(second == "sword");

        sc.before = [&](sv::Model &m) {
            m.ShowPart(0, false);
            CHECK(!impl::model_show_part(m.Raw(), 2, false));
        };
        REQUIRE(render(g, "material_parts_hidden", sc, hidden));
        int hat = brightness(hidden, 120, 200);
        int sword = brightness(hidden, 280, 200);
        std::printf("  parts: shown %d %d, hat hidden %d %d\n",
                    brightness(shown, 120, 200), brightness(shown, 280, 200),
                    hat, sword);
        CHECK_GT(brightness(shown, 120, 200), 240);
        CHECK_LT(hat, 100);
        CHECK_GT(sword, 240);
    }

    return check::summary("material");
}
