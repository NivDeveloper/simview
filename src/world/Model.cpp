// The model item, whole: a glTF file posed on the host from its own
// clips and skinned on the device from one palette for every skin.
// docs/3d-plan.md, "Models", says how and why.

#include "World.h"

#include "../core/Error.h"
#include "bytecode/skinned_fsmain_spirv.h"
#include "bytecode/skinned_vsmain_spirv.h"

#include <simview/World.h>

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace sv {
namespace {

using impl::Mat4;
using impl::Quat;
using impl::Vec3;

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using f32 = float;

// ---------------------------------------------------------------- host

struct Node {
    i32 parent = -1;
    Vec3 t{};
    Quat r{};
    Vec3 s{1.0f, 1.0f, 1.0f};
    i32 mesh = -1;
};

struct Local {
    Vec3 t{};
    Quat r{};
    Vec3 s{1.0f, 1.0f, 1.0f};
};

enum class Path : u8 { Translation, Rotation, Scale };
enum class Interp : u8 { Step, Linear, Cubic };

struct Channel {
    i32 node = -1;
    Path path = Path::Translation;
    Interp interp = Interp::Linear;
    std::vector<f32> times;
    std::vector<f32> values; // 3 or 4 a key; three of those a key when cubic
};

struct Clip {
    std::string name;
    f32 duration = 0.0f;
    std::vector<Channel> channels;
};

struct Skin {
    std::vector<i32> joints;
    std::vector<Mat4> inverse_bind;
    u32 base = 0; // first palette entry
};

struct Material {
    f32 color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    i32 image = -1;
};

struct Image {
    i32 w = 0, h = 0;
    std::vector<u8> rgba;
    nvrhi::TextureHandle tex;
};

struct Prim {
    std::vector<f32> verts; // px py pz nx ny nz u v
    std::vector<u32> indices;
    std::vector<u32> joints; // four a vertex, empty when not skinned
    std::vector<f32> weights;
    i32 material = -1;
    nvrhi::BufferHandle vbuf, ibuf, jbuf, wbuf;
};

// One draw: a primitive under the node that places it.
struct Part {
    i32 node = -1;
    i32 prim = -1;
    i32 skin = -1;
    nvrhi::BindingSetHandle bset;
};

// Matches skinned.slang's SParams.
struct SkinParams {
    f32 model[16];
    f32 color[4];
    u32 skinned;
    u32 textured;
    u32 index_count;
    u32 highlight;
    u32 joint_base;
    u32 pad[3];
};
static_assert(sizeof(SkinParams) == 112);

struct ModelState {
    std::vector<Node> nodes;
    std::vector<i32> order; // parents before children
    std::vector<Prim> prims;
    std::vector<std::vector<i32>> meshes; // prim indices a mesh
    std::vector<Part> parts;
    std::vector<Skin> skins;
    std::vector<Clip> clips;
    std::vector<Material> materials;
    std::vector<Image> images;
    u32 joint_total = 0;

    std::vector<Local> rest, pose, other;
    std::vector<Mat4> global;
    std::vector<f32> palette; // sixteen a joint
    bool palette_dirty = true;

    Mat4 base{};  // y_up turn and scale
    Mat4 place{}; // the caller's placement
    Vec3 at{};
    Vec3 lo{}, hi{}; // rest box in the base frame
    bool known = false;

    bool uploaded = false;
    nvrhi::BufferHandle palette_buf;
    nvrhi::TextureHandle white;
    nvrhi::SamplerHandle sampler;
};

ModelState &state_of(impl::WorldItem &it) {
    return *static_cast<ModelState *>(it.state);
}

const ModelState &state_of(const impl::WorldItem &it) {
    return *static_cast<const ModelState *>(it.state);
}

Mat4 mat_trs(const Local &l) {
    Mat4 m = impl::mat_from_quat(l.r);
    for (int c = 0; c < 3; ++c) {
        const f32 k = c == 0 ? l.s.x : c == 1 ? l.s.y : l.s.z;
        for (int r = 0; r < 3; ++r)
            m.m[c * 4 + r] *= k;
    }
    m.m[12] = l.t.x;
    m.m[13] = l.t.y;
    m.m[14] = l.t.z;
    return m;
}

Quat slerp(Quat a, Quat b, f32 t) {
    f32 d = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (d < 0.0f) {
        b = {-b.w, -b.x, -b.y, -b.z};
        d = -d;
    }
    if (d > 0.9995f)
        return impl::normalize(
            Quat{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t,
                 a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
    const f32 th = std::acos(d);
    const f32 sa = std::sin((1.0f - t) * th) / std::sin(th);
    const f32 sb = std::sin(t * th) / std::sin(th);
    return {a.w * sa + b.w * sb, a.x * sa + b.x * sb, a.y * sa + b.y * sb,
            a.z * sa + b.z * sb};
}

Vec3 lerp(Vec3 a, Vec3 b, f32 t) { return a + (b - a) * t; }

// One channel at time t, written into the node's local. glTF stores a
// quaternion x y z w; the engine's Quat is w first.
void sample(const Channel &ch, f32 t, Local &out) {
    const std::size_t n = ch.times.size();
    if (!n)
        return;

    const std::size_t comps = ch.path == Path::Rotation ? 4 : 3;
    const std::size_t stride = ch.interp == Interp::Cubic ? comps * 3 : comps;
    const std::size_t at = ch.interp == Interp::Cubic
                               ? comps
                               : 0; // the value, past the in-tangent

    std::size_t k0 = 0, k1 = 0;
    f32 u = 0.0f, dt = 0.0f;
    if (t <= ch.times.front()) {
        k0 = k1 = 0;
    } else if (t >= ch.times.back()) {
        k0 = k1 = n - 1;
    } else {
        k1 = std::size_t(std::upper_bound(ch.times.begin(), ch.times.end(), t) -
                         ch.times.begin());
        k0 = k1 - 1;
        dt = ch.times[k1] - ch.times[k0];
        u = dt > 0.0f ? (t - ch.times[k0]) / dt : 0.0f;
    }
    if (ch.interp == Interp::Step)
        u = 0.0f;

    f32 v[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const f32 *a = &ch.values[k0 * stride + at];
    const f32 *b = &ch.values[k1 * stride + at];

    if (ch.interp == Interp::Cubic && k0 != k1) {
        const f32 *out_a = &ch.values[k0 * stride + 2 * comps];
        const f32 *in_b = &ch.values[k1 * stride];
        const f32 u2 = u * u, u3 = u2 * u;
        const f32 h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u;
        const f32 h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
        for (std::size_t c = 0; c < comps; ++c)
            v[c] = h00 * a[c] + h10 * dt * out_a[c] + h01 * b[c] +
                   h11 * dt * in_b[c];
    } else if (ch.path == Path::Rotation) {
        const Quat q =
            slerp({a[3], a[0], a[1], a[2]}, {b[3], b[0], b[1], b[2]}, u);
        v[0] = q.x;
        v[1] = q.y;
        v[2] = q.z;
        v[3] = q.w;
    } else {
        for (std::size_t c = 0; c < comps; ++c)
            v[c] = a[c] + (b[c] - a[c]) * u;
    }

    switch (ch.path) {
    case Path::Translation:
        out.t = {v[0], v[1], v[2]};
        break;
    case Path::Rotation:
        out.r = impl::normalize(Quat{v[3], v[0], v[1], v[2]});
        break;
    case Path::Scale:
        out.s = {v[0], v[1], v[2]};
        break;
    }
}

f32 wrap(f32 t, f32 duration) {
    if (!(duration > 0.0f))
        return 0.0f;
    t = std::fmod(t, duration);
    return t < 0.0f ? t + duration : t;
}

void apply(const ModelState &ms, i32 clip, f32 t, std::vector<Local> &out) {
    out = ms.rest;
    if (clip < 0 || clip >= i32(ms.clips.size()))
        return;
    const Clip &c = ms.clips[clip];
    const f32 tw = wrap(t, c.duration);
    for (const Channel &ch : c.channels)
        if (ch.node >= 0 && ch.node < i32(out.size()))
            sample(ch, tw, out[ch.node]);
}

// Locals to model-space matrices, and those to the palette.
void solve(ModelState &ms) {
    ms.global.resize(ms.nodes.size());
    for (i32 k : ms.order) {
        const Mat4 local = mat_trs(ms.pose[k]);
        const i32 p = ms.nodes[k].parent;
        ms.global[k] = p >= 0 ? ms.global[p] * local : local;
    }

    ms.palette.resize(std::size_t(std::max(ms.joint_total, 1u)) * 16);
    for (const Skin &s : ms.skins)
        for (std::size_t j = 0; j < s.joints.size(); ++j) {
            const Mat4 m = ms.global[s.joints[j]] * s.inverse_bind[j];
            std::memcpy(&ms.palette[(s.base + j) * 16], m.m, sizeof m.m);
        }
    ms.palette_dirty = true;
}

// ----------------------------------------------------------- glTF read

template <class S> std::span<const std::byte> bytes_of_source(const S &s) {
    if constexpr (requires { s.bytes.data(); })
        return {reinterpret_cast<const std::byte *>(s.bytes.data()),
                s.bytes.size()};
    else
        return {};
}

std::span<const std::byte> bytes_of(const fastgltf::Asset &a,
                                    const fastgltf::DataSource &src) {
    return std::visit(
        [&](const auto &s) -> std::span<const std::byte> {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, fastgltf::sources::BufferView>) {
                const auto &bv = a.bufferViews[s.bufferViewIndex];
                const auto whole = bytes_of(a, a.buffers[bv.bufferIndex].data);
                if (bv.byteOffset + bv.byteLength > whole.size())
                    return {};
                return whole.subspan(bv.byteOffset, bv.byteLength);
            } else {
                return bytes_of_source(s);
            }
        },
        src);
}

bool read_images(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Image &img : a.images) {
        Image out;
        const auto bytes = bytes_of(a, img.data);
        int w = 0, h = 0, n = 0;
        stbi_uc *px = bytes.empty()
                          ? nullptr
                          : stbi_load_from_memory(
                                reinterpret_cast<const stbi_uc *>(bytes.data()),
                                int(bytes.size()), &w, &h, &n, 4);
        if (px) {
            out.w = w;
            out.h = h;
            out.rgba.assign(px, px + std::size_t(w) * h * 4);
            stbi_image_free(px);
        } else {
            // A texture that cannot be read leaves the factor alone,
            // which is what the material says without it.
            set_error("a model's image " + std::string(img.name) +
                      " could not be decoded; drawing its factor alone");
        }
        ms.images.push_back(std::move(out));
    }
    return true;
}

void read_materials(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Material &m : a.materials) {
        Material out;
        for (int c = 0; c < 4; ++c)
            out.color[c] = m.pbrData.baseColorFactor[c];
        if (m.pbrData.baseColorTexture) {
            const auto &tex =
                a.textures[m.pbrData.baseColorTexture->textureIndex];
            if (tex.imageIndex && *tex.imageIndex < ms.images.size() &&
                !ms.images[*tex.imageIndex].rgba.empty())
                out.image = i32(*tex.imageIndex);
        }
        ms.materials.push_back(out);
    }
}

bool read_meshes(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Mesh &mesh : a.meshes) {
        std::vector<i32> ids;
        for (const fastgltf::Primitive &p : mesh.primitives) {
            if (p.type != fastgltf::PrimitiveType::Triangles)
                continue; // lines and points are not a character's
            const auto pos = p.findAttribute("POSITION");
            if (pos == p.attributes.end() || !p.indicesAccessor)
                continue;

            Prim out;
            const auto &pa = a.accessors[pos->accessorIndex];
            out.verts.assign(pa.count * 8, 0.0f);
            fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                a, pa, [&](fastgltf::math::fvec3 v, std::size_t i) {
                    out.verts[i * 8 + 0] = v.x();
                    out.verts[i * 8 + 1] = v.y();
                    out.verts[i * 8 + 2] = v.z();
                    out.verts[i * 8 + 5] = 1.0f; // a normal for files without
                });

            if (const auto nrm = p.findAttribute("NORMAL");
                nrm != p.attributes.end())
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                    a, a.accessors[nrm->accessorIndex],
                    [&](fastgltf::math::fvec3 v, std::size_t i) {
                        out.verts[i * 8 + 3] = v.x();
                        out.verts[i * 8 + 4] = v.y();
                        out.verts[i * 8 + 5] = v.z();
                    });

            if (const auto uv = p.findAttribute("TEXCOORD_0");
                uv != p.attributes.end())
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                    a, a.accessors[uv->accessorIndex],
                    [&](fastgltf::math::fvec2 v, std::size_t i) {
                        out.verts[i * 8 + 6] = v.x();
                        out.verts[i * 8 + 7] = v.y();
                    });

            const auto jn = p.findAttribute("JOINTS_0");
            const auto wt = p.findAttribute("WEIGHTS_0");
            if (jn != p.attributes.end() && wt != p.attributes.end()) {
                out.joints.assign(pa.count * 4, 0u);
                out.weights.assign(pa.count * 4, 0.0f);
                fastgltf::iterateAccessorWithIndex<fastgltf::math::uvec4>(
                    a, a.accessors[jn->accessorIndex],
                    [&](fastgltf::math::uvec4 v, std::size_t i) {
                        for (int c = 0; c < 4; ++c)
                            out.joints[i * 4 + c] = v[c];
                    });
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
                    a, a.accessors[wt->accessorIndex],
                    [&](fastgltf::math::fvec4 v, std::size_t i) {
                        // Normalized here: exporters round, and a sum of
                        // 0.98 shrinks the vertex toward the origin.
                        const f32 s = v[0] + v[1] + v[2] + v[3];
                        for (int c = 0; c < 4; ++c)
                            out.weights[i * 4 + c] = s > 0.0f ? v[c] / s : 0.0f;
                    });
            }

            const auto &ia = a.accessors[*p.indicesAccessor];
            out.indices.reserve(ia.count);
            fastgltf::iterateAccessor<u32>(
                a, ia, [&](u32 i) { out.indices.push_back(i); });
            const u32 nv = u32(pa.count);
            if (std::any_of(out.indices.begin(), out.indices.end(),
                            [&](u32 i) { return i >= nv; }))
                return set_error("a model's primitive indexes past its "
                                 "vertices — the file is damaged"),
                       false;

            out.material = p.materialIndex ? i32(*p.materialIndex) : -1;
            ids.push_back(i32(ms.prims.size()));
            ms.prims.push_back(std::move(out));
        }
        ms.meshes.push_back(std::move(ids));
    }
    return true;
}

void read_nodes(const fastgltf::Asset &a, ModelState &ms) {
    ms.nodes.resize(a.nodes.size());
    for (std::size_t k = 0; k < a.nodes.size(); ++k) {
        const fastgltf::Node &n = a.nodes[k];
        Node &out = ms.nodes[k];
        // DecomposeNodeMatrices at load: every node is a TRS here.
        if (const auto *trs = std::get_if<fastgltf::TRS>(&n.transform)) {
            out.t = {trs->translation[0], trs->translation[1],
                     trs->translation[2]};
            out.r = impl::normalize(Quat{trs->rotation[3], trs->rotation[0],
                                         trs->rotation[1], trs->rotation[2]});
            out.s = {trs->scale[0], trs->scale[1], trs->scale[2]};
        }
        out.mesh = n.meshIndex ? i32(*n.meshIndex) : -1;
        for (std::size_t c : n.children)
            ms.nodes[c].parent = i32(k);
    }

    // Parents before children, from the roots down: a node tree in a
    // file is in no particular order.
    std::vector<std::vector<i32>> kids(ms.nodes.size());
    for (std::size_t k = 0; k < ms.nodes.size(); ++k)
        if (ms.nodes[k].parent >= 0)
            kids[ms.nodes[k].parent].push_back(i32(k));
    std::vector<i32> stack;
    for (std::size_t k = 0; k < ms.nodes.size(); ++k)
        if (ms.nodes[k].parent < 0)
            stack.push_back(i32(k));
    while (!stack.empty()) {
        const i32 k = stack.back();
        stack.pop_back();
        ms.order.push_back(k);
        for (i32 c : kids[k])
            stack.push_back(c);
    }

    ms.rest.resize(ms.nodes.size());
    for (std::size_t k = 0; k < ms.nodes.size(); ++k)
        ms.rest[k] = {ms.nodes[k].t, ms.nodes[k].r, ms.nodes[k].s};
    ms.pose = ms.rest;
}

void read_skins(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Skin &s : a.skins) {
        Skin out;
        out.base = ms.joint_total;
        for (std::size_t j : s.joints)
            out.joints.push_back(i32(j));
        out.inverse_bind.assign(out.joints.size(), Mat4{});
        if (s.inverseBindMatrices)
            fastgltf::iterateAccessorWithIndex<fastgltf::math::fmat4x4>(
                a, a.accessors[*s.inverseBindMatrices],
                [&](const fastgltf::math::fmat4x4 &m, std::size_t i) {
                    if (i < out.inverse_bind.size())
                        std::memcpy(out.inverse_bind[i].m, m.data(),
                                    sizeof(f32) * 16);
                });
        ms.joint_total += u32(out.joints.size());
        ms.skins.push_back(std::move(out));
    }
}

void read_clips(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Animation &anim : a.animations) {
        Clip clip;
        clip.name = anim.name.empty()
                        ? "clip " + std::to_string(ms.clips.size())
                        : std::string(anim.name);
        for (const fastgltf::AnimationChannel &c : anim.channels) {
            if (!c.nodeIndex)
                continue;
            Channel ch;
            ch.node = i32(*c.nodeIndex);
            switch (c.path) {
            case fastgltf::AnimationPath::Translation:
                ch.path = Path::Translation;
                break;
            case fastgltf::AnimationPath::Rotation:
                ch.path = Path::Rotation;
                break;
            case fastgltf::AnimationPath::Scale:
                ch.path = Path::Scale;
                break;
            default:
                continue; // morph weights: not this item's
            }
            const fastgltf::AnimationSampler &s = anim.samplers[c.samplerIndex];
            ch.interp =
                s.interpolation == fastgltf::AnimationInterpolation::Step
                    ? Interp::Step
                : s.interpolation ==
                        fastgltf::AnimationInterpolation::CubicSpline
                    ? Interp::Cubic
                    : Interp::Linear;

            const auto &in = a.accessors[s.inputAccessor];
            ch.times.reserve(in.count);
            fastgltf::iterateAccessor<f32>(
                a, in, [&](f32 t) { ch.times.push_back(t); });

            const auto &outa = a.accessors[s.outputAccessor];
            if (ch.path == Path::Rotation)
                fastgltf::iterateAccessor<fastgltf::math::fvec4>(
                    a, outa, [&](fastgltf::math::fvec4 v) {
                        for (int k = 0; k < 4; ++k)
                            ch.values.push_back(v[k]);
                    });
            else
                fastgltf::iterateAccessor<fastgltf::math::fvec3>(
                    a, outa, [&](fastgltf::math::fvec3 v) {
                        for (int k = 0; k < 3; ++k)
                            ch.values.push_back(v[k]);
                    });

            const std::size_t comps = ch.path == Path::Rotation ? 4 : 3;
            const std::size_t per = ch.interp == Interp::Cubic ? 3 : 1;
            if (ch.times.empty() ||
                ch.values.size() != ch.times.size() * comps * per)
                continue; // a channel that does not add up is skipped, not
                          // guessed at
            clip.duration = std::max(clip.duration, ch.times.back());
            clip.channels.push_back(std::move(ch));
        }
        ms.clips.push_back(std::move(clip));
    }
}

// The draws: every mesh node in the default scene's tree, a part per
// primitive, and the skin it names.
void read_parts(const fastgltf::Asset &a, ModelState &ms) {
    std::vector<bool> in_scene(ms.nodes.size(), a.scenes.empty());
    if (!a.scenes.empty()) {
        const std::size_t sc = a.defaultScene.value_or(0);
        std::vector<std::size_t> stack(a.scenes[sc].nodeIndices.begin(),
                                       a.scenes[sc].nodeIndices.end());
        while (!stack.empty()) {
            const std::size_t k = stack.back();
            stack.pop_back();
            in_scene[k] = true;
            for (std::size_t c : a.nodes[k].children)
                stack.push_back(c);
        }
    }
    for (std::size_t k = 0; k < ms.nodes.size(); ++k) {
        if (!in_scene[k] || ms.nodes[k].mesh < 0)
            continue;
        const i32 skin = a.nodes[k].skinIndex ? i32(*a.nodes[k].skinIndex) : -1;
        for (i32 p : ms.meshes[ms.nodes[k].mesh])
            ms.parts.push_back(
                {.node = i32(k),
                 .prim = p,
                 .skin = ms.prims[p].joints.empty() ? -1 : skin});
    }
}

// The rest pose's box in the base frame: skinned vertices through the
// rest palette, the rest on their nodes — what the file looks like
// standing still.
void rest_box(ModelState &ms) {
    impl::Aabb box{};
    for (const Part &part : ms.parts) {
        const Prim &p = ms.prims[part.prim];
        const std::size_t nv = p.verts.size() / 8;
        for (std::size_t i = 0; i < nv; ++i) {
            const Vec3 v{p.verts[i * 8], p.verts[i * 8 + 1],
                         p.verts[i * 8 + 2]};
            Vec3 m{};
            if (part.skin >= 0) {
                const Skin &s = ms.skins[part.skin];
                for (int c = 0; c < 4; ++c) {
                    const u32 j = p.joints[i * 4 + c];
                    const f32 w = p.weights[i * 4 + c];
                    if (w <= 0.0f || j >= s.joints.size())
                        continue;
                    Mat4 jm;
                    std::memcpy(jm.m, &ms.palette[(s.base + j) * 16],
                                sizeof jm.m);
                    m += impl::transform_point(jm, v) * w;
                }
            } else {
                m = impl::transform_point(ms.global[part.node], v);
            }
            const Vec3 b = impl::transform_point(ms.base, m);
            impl::aabb_add(box, b, b);
        }
    }
    ms.lo = box.lo;
    ms.hi = box.hi;
    ms.known = box.valid;
}

// ------------------------------------------------------------- device

// Where the model is in the world: its rest box placed, padded by half
// its own size, because a clip may reach past where the rest pose stood.
impl::Aabb world_box(const ModelState &ms) {
    impl::Aabb box{};
    const Vec3 size = ms.hi - ms.lo;
    const f32 pad = 0.5f * std::max({size.x, size.y, size.z});
    const Vec3 lo = ms.lo - Vec3{pad, pad, pad},
               hi = ms.hi + Vec3{pad, pad, pad};
    for (int c = 0; c < 8; ++c) {
        const Vec3 p{c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y,
                     c & 4 ? hi.z : lo.z};
        const Vec3 w = impl::transform_point(ms.place, p);
        impl::aabb_add(box, w, w);
    }
    return box;
}

bool bounds(const impl::WorldItem &it, Vec3 *lo, Vec3 *hi) {
    const ModelState &ms = state_of(it);
    if (!ms.known)
        return false;
    const impl::Aabb b = world_box(ms);
    *lo = b.lo;
    *hi = b.hi;
    return true;
}

// The rest box, placed, against the ray: a model is one thing to click,
// and a per-triangle pick of a moving skin is not worth its cost here.
bool pick(const impl::WorldItem &it, const PickQuery &pq, PickHit *out) {
    const ModelState &ms = state_of(it);
    if (!ms.known)
        return false;
    const Mat4 inv = impl::mat_inverse(ms.place);
    const Vec3 o = impl::transform_point(inv, pq.ray.o);
    const Vec3 e = impl::transform_point(inv, pq.ray.o + pq.ray.d);
    const Vec3 d = e - o;
    f32 t0 = 0.0f, t1 = 1e30f;
    const f32 oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
    const f32 lo[3] = {ms.lo.x, ms.lo.y, ms.lo.z},
              hi[3] = {ms.hi.x, ms.hi.y, ms.hi.z};
    for (int c = 0; c < 3; ++c) {
        if (std::abs(dd[c]) < 1e-12f) {
            if (oo[c] < lo[c] || oo[c] > hi[c])
                return false;
            continue;
        }
        f32 a = (lo[c] - oo[c]) / dd[c], b = (hi[c] - oo[c]) / dd[c];
        if (a > b)
            std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
        if (t0 > t1)
            return false;
    }
    out->t = t0;
    out->index = 0;
    out->point = pq.ray.o + pq.ray.d * t0;
    return true;
}

// Followed at its chest, not its feet: a camera that orbits the feet
// looks at the ground.
bool locate(const impl::WorldItem &it, u32, Vec3 *p) {
    const ModelState &ms = state_of(it);
    if (!ms.known)
        return false;
    *p = ms.at + Vec3{0.0f, 0.0f, ms.lo.z + 0.6f * (ms.hi.z - ms.lo.z)};
    return true;
}

nvrhi::BufferHandle storage(impl::WorldItem &it, nvrhi::ICommandList *cl,
                            const void *data, std::size_t bytes,
                            const char *name) {
    nvrhi::BufferHandle b = it.gpu.dev->createBuffer(
        nvrhi::BufferDesc()
            .setByteSize(std::max(bytes, std::size_t(16)))
            .setStructStride(4)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName(name));
    if (b && data && bytes) {
        cl->writeBuffer(b, data, bytes);
        ++it.stats->uploads;
    }
    return b;
}

nvrhi::TextureHandle texture(impl::WorldItem &it, nvrhi::ICommandList *cl,
                             const u8 *rgba, i32 w, i32 h, const char *name) {
    // UNORM, not sRGB: the world's target is 8-bit UNORM and every other
    // item writes its colours as they are, so a texel does too.
    nvrhi::TextureHandle t = it.gpu.dev->createTexture(
        nvrhi::TextureDesc()
            .setWidth(u32(w))
            .setHeight(u32(h))
            .setFormat(nvrhi::Format::RGBA8_UNORM)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName(name));
    if (t) {
        cl->writeTexture(t, 0, 0, rgba, std::size_t(w) * 4);
        ++it.stats->uploads;
    }
    return t;
}

void prepare(impl::WorldItem &it, nvrhi::ICommandList *cl) {
    ModelState &ms = state_of(it);
    if (!ms.uploaded) {
        for (Prim &p : ms.prims) {
            p.vbuf = storage(it, cl, p.verts.data(), p.verts.size() * 4,
                             "model vertices");
            p.ibuf = storage(it, cl, p.indices.data(), p.indices.size() * 4,
                             "model indices");
            if (!p.joints.empty()) {
                p.jbuf = storage(it, cl, p.joints.data(), p.joints.size() * 4,
                                 "model joints");
                p.wbuf = storage(it, cl, p.weights.data(), p.weights.size() * 4,
                                 "model weights");
            }
            if (!p.vbuf || !p.ibuf)
                return set_error("model: buffer creation failed");
        }
        for (Image &img : ms.images)
            if (!img.rgba.empty())
                img.tex = texture(it, cl, img.rgba.data(), img.w, img.h,
                                  "model base colour");
        const u8 white[4] = {255, 255, 255, 255};
        ms.white = texture(it, cl, white, 1, 1, "model white");
        ms.sampler = it.gpu.dev->createSampler(
            nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(
                nvrhi::SamplerAddressMode::Wrap));
        ms.palette_buf =
            storage(it, cl, nullptr, ms.palette.size() * 4, "model palette");
        if (!ms.white || !ms.sampler || !ms.palette_buf)
            return set_error("model: texture or palette creation failed");
        ms.uploaded = true;
    }
    if (ms.palette_dirty) {
        cl->writeBuffer(ms.palette_buf, ms.palette.data(),
                        ms.palette.size() * 4);
        ++it.stats->uploads;
        ms.palette_dirty = false;
    }
}

void submit(impl::WorldItem &it, const WorldView &view,
            std::vector<DrawCmd> &out) {
    ModelState &ms = state_of(it);
    if (!ms.uploaded)
        return;
    const impl::Aabb b = world_box(ms);
    const std::uint16_t d =
        impl::depth_key(view.world_to_clip, (b.lo + b.hi) * 0.5f);
    const std::uint64_t key = impl::opaque_key(it.pipeline_id, it.id, d);
    for (std::size_t k = 0; k < ms.parts.size(); ++k)
        out.push_back({.key = key,
                       .seq = u32(k),
                       .pass = PassId::Opaque,
                       .item = &it,
                       .part = u32(k)});
}

void draw(impl::WorldItem &it, const DrawCmd &cmd, nvrhi::ICommandList *cl,
          nvrhi::IFramebuffer *fb, const WorldView &view) {
    ModelState &ms = state_of(it);
    const WorldPipelineEntry *pe = world_pipeline_for(
        it.gpu, *it.pipelines, it.stats, it.ops, it.ops->pass, fb);
    if (!pe || !view.view_cb || cmd.part >= ms.parts.size())
        return;

    Part &part = ms.parts[cmd.part];
    const Prim &p = ms.prims[part.prim];
    const Material *mat =
        p.material >= 0 && p.material < i32(ms.materials.size())
            ? &ms.materials[p.material]
            : nullptr;
    const bool skinned = part.skin >= 0 && p.jbuf && p.wbuf;
    nvrhi::ITexture *tex = mat && mat->image >= 0 && ms.images[mat->image].tex
                               ? ms.images[mat->image].tex.Get()
                               : ms.white.Get();

    if (!part.bset)
        part.bset = it.gpu.dev->createBindingSet(
            nvrhi::BindingSetDesc()
                .addItem(nvrhi::BindingSetItem::ConstantBuffer(0, view.view_cb))
                .addItem(
                    nvrhi::BindingSetItem::PushConstants(1, sizeof(SkinParams)))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1, p.vbuf))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, p.ibuf))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(
                    3, skinned ? p.jbuf : p.ibuf))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(
                    4, skinned ? p.wbuf : p.vbuf))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(
                    5, ms.palette_buf))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(6, tex))
                .addItem(nvrhi::BindingSetItem::Sampler(7, ms.sampler)),
            pe->layout);
    if (!part.bset)
        return;

    SkinParams sp{};
    // A skinned primitive's palette is already in model space, and the
    // node that holds it is ignored, as glTF says it must be.
    const Mat4 m = skinned ? ms.place * ms.base
                           : ms.place * ms.base * ms.global[part.node];
    std::memcpy(sp.model, m.m, sizeof sp.model);
    for (int c = 0; c < 4; ++c)
        sp.color[c] = mat ? mat->color[c] : 0.8f;
    sp.skinned = skinned ? 1u : 0u;
    sp.textured = tex != ms.white.Get() ? 1u : 0u;
    sp.index_count = u32(p.indices.size());
    sp.highlight = it.owner && it.owner->hovered == &it ? 1u : 0u;
    sp.joint_base = skinned ? ms.skins[part.skin].base : 0u;

    cl->setGraphicsState(
        nvrhi::GraphicsState()
            .setPipeline(pe->pipeline)
            .setFramebuffer(fb)
            .addBindingSet(part.bset)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(
                nvrhi::Viewport(f32(view.tw), f32(view.th)))));
    cl->setPushConstants(&sp, sizeof sp);
    cl->draw(nvrhi::DrawArguments().setVertexCount(sp.index_count));
    ++it.stats->draws;
    const std::uint64_t tris = sp.index_count / 3;
    it.triangles = cmd.part == 0 ? tris : it.triangles + tris;
    it.stats->triangles += tris;
}

void release(impl::WorldItem &it) {
    delete static_cast<ModelState *>(it.state);
    it.state = nullptr;
}

// clang-format off: the table reads as a table
const WorldItemOps kModelOps{
    .name = "model",
    .pass = PassId::Opaque,
    .prepare = prepare,
    .submit = submit,
    .draw = draw,
    .release = release,
    .bounds = bounds,
    .pick = pick,
    .locate = locate,
    .vs = {skinned_vsmain_spirv, skinned_vsmain_spirv_len, "vsmain"},
    .fs = {skinned_fsmain_spirv, skinned_fsmain_spirv_len, "fsmain"},
    .blend = nvrhi::BlendState::RenderTarget(),
    .topology = nvrhi::PrimitiveType::TriangleList,
    .storage_count = 5,
    .texture_count = 1,
    .push_bytes = sizeof(SkinParams),
};
// clang-format on

void set_place(ModelState &ms, const ModelPlace &p) {
    ms.at = {p.at[0], p.at[1], p.at[2]};
    ms.place =
        impl::mat_translate(ms.at) *
        impl::mat_from_quat(impl::axis_angle({0.0f, 0.0f, 1.0f}, p.heading));
}

} // namespace

namespace impl {

namespace {

ModelState *state_or_error(Model m, const char *what) {
    WorldItem *it = static_cast<WorldItem *>(m.p);
    if (!it || it->ops != &kModelOps || !it->state)
        return set_error(std::string(what) + ": this is not a model handle"),
               nullptr;
    return static_cast<ModelState *>(it->state);
}

} // namespace

Model model_load(World w, const char *path, const ModelDesc &d) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return {};
    if (!path)
        return set_error("a model needs a path"), Model{};
    if (!(d.scale > 0.0f))
        return set_error("a model's scale must be above zero"), Model{};

    auto data = fastgltf::GltfDataBuffer::FromPath(path);
    if (data.error() != fastgltf::Error::None)
        return set_error(std::string("a model could not be read from ") + path +
                         ": " +
                         std::string(fastgltf::getErrorMessage(data.error()))),
               Model{};

    fastgltf::Parser parser;
    constexpr auto options = fastgltf::Options::LoadExternalBuffers |
                             fastgltf::Options::LoadExternalImages |
                             fastgltf::Options::DecomposeNodeMatrices |
                             fastgltf::Options::GenerateMeshIndices;
    auto asset = parser.loadGltf(
        data.get(), std::filesystem::path(path).parent_path(), options);
    if (asset.error() != fastgltf::Error::None)
        return set_error(std::string("a model could not be parsed from ") +
                         path + ": " +
                         std::string(fastgltf::getErrorMessage(asset.error()))),
               Model{};
    const fastgltf::Asset &a = asset.get();

    auto ms = std::make_unique<ModelState>();
    read_images(a, *ms);
    read_materials(a, *ms);
    if (!read_meshes(a, *ms))
        return Model{};
    read_nodes(a, *ms);
    read_skins(a, *ms);
    read_clips(a, *ms);
    read_parts(a, *ms);
    if (ms->parts.empty())
        return set_error(std::string("a model at ") + path +
                         " has no triangles to draw"),
               Model{};

    // glTF's +Y up becomes the world's +Z, (x, y, z) -> (x, -z, y), a
    // quarter turn about X. That leaves its front (+Z) facing -Y; a half
    // turn about the new up faces it +Y, where heading zero points.
    Mat4 turn{};
    if (d.y_up)
        turn = mat_from_quat(axis_angle({0.0f, 0.0f, 1.0f}, 3.14159265f) *
                             axis_angle({1.0f, 0.0f, 0.0f}, 1.5707963f));
    Mat4 scale{};
    scale.m[0] = scale.m[5] = scale.m[10] = d.scale;
    ms->base = scale * turn;
    solve(*ms);
    rest_box(*ms);

    // Asked for a height: the scale that gives it, the box rescaled to
    // match, and the feet put on the ground either way.
    if (ms->known && d.fit_height > 0.0f) {
        const f32 h = ms->hi.z - ms->lo.z;
        if (h > 1e-6f) {
            Mat4 fit{};
            fit.m[0] = fit.m[5] = fit.m[10] = d.fit_height / h;
            ms->base = fit * ms->base;
            ms->lo *= d.fit_height / h;
            ms->hi *= d.fit_height / h;
        }
    }
    if (ms->known) {
        const f32 lift = -ms->lo.z;
        ms->base = mat_translate({0.0f, 0.0f, lift}) * ms->base;
        ms->lo.z += lift;
        ms->hi.z += lift;
    }

    WorldItem &it = world_item_add(*ws, &kModelOps);
    it.state = ms.release();
    return Model{&it};
}

std::int32_t model_clip_count(Model m) {
    ModelState *ms = state_or_error(m, "model_clip_count");
    return ms ? std::int32_t(ms->clips.size()) : 0;
}

const char *model_clip_name(Model m, std::int32_t clip) {
    ModelState *ms = state_or_error(m, "model_clip_name");
    if (!ms || clip < 0 || clip >= std::int32_t(ms->clips.size()))
        return "";
    return ms->clips[clip].name.c_str();
}

float model_clip_duration(Model m, std::int32_t clip) {
    ModelState *ms = state_or_error(m, "model_clip_duration");
    if (!ms || clip < 0 || clip >= std::int32_t(ms->clips.size()))
        return 0.0f;
    return ms->clips[clip].duration;
}

// The first clip whose name holds `part`, case aside: "walk" finds
// "mixamo.com|Walking" without the caller knowing the exporter.
std::int32_t model_find_clip(Model m, const char *part) {
    ModelState *ms = state_or_error(m, "model_find_clip");
    if (!ms || !part)
        return -1;
    auto lower = [](char c) {
        return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    };
    std::string want(part);
    std::transform(want.begin(), want.end(), want.begin(), lower);
    for (std::size_t k = 0; k < ms->clips.size(); ++k) {
        std::string name = ms->clips[k].name;
        std::transform(name.begin(), name.end(), name.begin(), lower);
        if (name.find(want) != std::string::npos)
            return std::int32_t(k);
    }
    return -1;
}

// A model is one thing to follow: its item, element zero.
void world_follow_model(World w, Model m) {
    world_follow(w, Cloud{m.p}, m ? 0 : -1);
}

std::int32_t model_joint_count(Model m) {
    ModelState *ms = state_or_error(m, "model_joint_count");
    return ms ? std::int32_t(ms->joint_total) : 0;
}

bool model_pose(Model m, const ModelPose &p) {
    ModelState *ms = state_or_error(m, "model_pose");
    if (!ms)
        return false;
    apply(*ms, p.a, p.ta, ms->pose);
    const f32 w = std::clamp(p.blend, 0.0f, 1.0f);
    if (p.b >= 0 && w > 0.0f) {
        apply(*ms, p.b, p.tb, ms->other);
        for (std::size_t k = 0; k < ms->pose.size(); ++k) {
            Local &a = ms->pose[k];
            const Local &b = ms->other[k];
            a.t = lerp(a.t, b.t, w);
            a.r = slerp(a.r, b.r, w);
            a.s = lerp(a.s, b.s, w);
        }
    }
    solve(*ms);
    return true;
}

bool model_place(Model m, const ModelPlace &p) {
    ModelState *ms = state_or_error(m, "model_place");
    if (!ms)
        return false;
    set_place(*ms, p);
    return true;
}

bool model_extent(Model m, float lo[3], float hi[3]) {
    ModelState *ms = state_or_error(m, "model_extent");
    if (!ms || !ms->known)
        return false;
    lo[0] = ms->lo.x;
    lo[1] = ms->lo.y;
    lo[2] = ms->lo.z;
    hi[0] = ms->hi.x;
    hi[1] = ms->hi.y;
    hi[2] = ms->hi.z;
    return true;
}

} // namespace impl
} // namespace sv
