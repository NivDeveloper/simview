// A glTF file read whole into a model's state: images, materials,
// meshes with tangents, the node tree, skins and clips.
#include "ModelState.h"
#include "Tangents.h"

#include "../core/Error.h"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <span>

namespace sv {
namespace impl {
namespace model {
namespace {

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
                auto whole = bytes_of(a, a.buffers[bv.bufferIndex].data);
                if (bv.byteOffset + bv.byteLength > whole.size())
                    return {};
                return whole.subspan(bv.byteOffset, bv.byteLength);
            } else {
                return bytes_of_source(s);
            }
        },
        src);
}

void read_images(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Image &img : a.images) {
        Image out;
        auto bytes = bytes_of(a, img.data);

        int w = 0, h = 0, n = 0;
        stbi_uc *px = nullptr;
        if (!bytes.empty())
            px = stbi_load_from_memory(
                reinterpret_cast<const stbi_uc *>(bytes.data()),
                int(bytes.size()), &w, &h, &n, 4);

        if (px) {
            out.w = w;
            out.h = h;
            out.rgba.assign(px, px + idx(w) * idx(h) * 4);
            stbi_image_free(px);
        } else {
            // The material then draws its factor alone, as glTF says it
            // would with no map at all.
            set_error("a model's image " + std::string(img.name) +
                      " could not be decoded; drawing its factor alone");
        }
        ms.images.push_back(std::move(out));
    }
}

// The image a texture slot reads, or -1, marked with the colour space
// the slot reads it in.
template <class Info>
i32 slot(const fastgltf::Asset &a, ModelState &ms, const Info &info,
         bool srgb) {
    if (!info)
        return -1;

    const fastgltf::Texture &tex = a.textures[info->textureIndex];
    if (!tex.imageIndex || *tex.imageIndex >= ms.images.size())
        return -1;

    Image &img = ms.images[*tex.imageIndex];
    if (img.rgba.empty())
        return -1;

    (srgb ? img.wants_srgb : img.wants_linear) = true;
    return i32(*tex.imageIndex);
}

void read_materials(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Material &m : a.materials) {
        Material out;
        for (int c = 0; c < 4; ++c)
            out.base[c] = m.pbrData.baseColorFactor[c];
        for (int c = 0; c < 3; ++c)
            out.emissive[c] = m.emissiveFactor[c] * m.emissiveStrength;
        out.metallic = m.pbrData.metallicFactor;
        out.roughness = m.pbrData.roughnessFactor;
        out.cutoff = m.alphaCutoff;
        out.double_sided = m.doubleSided;
        out.alpha = m.alphaMode == fastgltf::AlphaMode::Mask    ? Alpha::Mask
                    : m.alphaMode == fastgltf::AlphaMode::Blend ? Alpha::Blend
                                                                : Alpha::Opaque;

        out.base_tex = slot(a, ms, m.pbrData.baseColorTexture, true);
        out.mr_tex = slot(a, ms, m.pbrData.metallicRoughnessTexture, false);
        out.normal_tex = slot(a, ms, m.normalTexture, false);
        out.occlusion_tex = slot(a, ms, m.occlusionTexture, false);
        out.emissive_tex = slot(a, ms, m.emissiveTexture, true);
        if (m.normalTexture)
            out.normal_scale = m.normalTexture->scale;
        if (m.occlusionTexture)
            out.occlusion = m.occlusionTexture->strength;

        ms.materials.push_back(out);
    }
}

bool normal_mapped(const ModelState &ms, i32 material) {
    return material >= 0 && material < i32(ms.materials.size()) &&
           ms.materials[material].normal_tex >= 0;
}

template <class V, class F>
void each(const fastgltf::Asset &a, const fastgltf::Primitive &p,
          const char *name, F f) {
    auto at = p.findAttribute(name);
    if (at != p.attributes.end())
        fastgltf::iterateAccessorWithIndex<V>(a, a.accessors[at->accessorIndex],
                                              f);
}

bool read_meshes(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Mesh &mesh : a.meshes) {
        std::vector<i32> ids;
        for (const fastgltf::Primitive &p : mesh.primitives) {
            if (p.type != fastgltf::PrimitiveType::Triangles)
                continue; // lines and points are not a character's
            auto pos = p.findAttribute("POSITION");
            if (pos == p.attributes.end() || !p.indicesAccessor)
                continue;

            Prim out;
            const auto &pa = a.accessors[pos->accessorIndex];
            out.verts.assign(pa.count * kStride, 0.0f);
            out.material = p.materialIndex ? i32(*p.materialIndex) : -1;

            Aabb box{};
            each<fastgltf::math::fvec3>(
                a, p, "POSITION", [&](fastgltf::math::fvec3 v, idx i) {
                    f32 *o = &out.verts[i * kStride];
                    o[0] = v.x();
                    o[1] = v.y();
                    o[2] = v.z();
                    o[5] = 1.0f; // a normal for files without
                    Vec3 q{v.x(), v.y(), v.z()};
                    aabb_add(box, q, q);
                });
            out.centre = (box.lo + box.hi) * 0.5f;
            each<fastgltf::math::fvec3>(a, p, "NORMAL",
                                        [&](fastgltf::math::fvec3 v, idx i) {
                                            f32 *o = &out.verts[i * kStride];
                                            o[3] = v.x();
                                            o[4] = v.y();
                                            o[5] = v.z();
                                        });
            each<fastgltf::math::fvec2>(a, p, "TEXCOORD_0",
                                        [&](fastgltf::math::fvec2 v, idx i) {
                                            f32 *o = &out.verts[i * kStride];
                                            o[6] = v.x();
                                            o[7] = v.y();
                                        });
            each<fastgltf::math::fvec4>(a, p, "TANGENT",
                                        [&](fastgltf::math::fvec4 v, idx i) {
                                            f32 *o = &out.verts[i * kStride];
                                            for (int c = 0; c < 4; ++c)
                                                o[8 + c] = v[c];
                                        });

            auto jn = p.findAttribute("JOINTS_0");
            auto wt = p.findAttribute("WEIGHTS_0");
            if (jn != p.attributes.end() && wt != p.attributes.end()) {
                out.joints.assign(pa.count * 4, 0u);
                out.weights.assign(pa.count * 4, 0.0f);
                each<fastgltf::math::uvec4>(
                    a, p, "JOINTS_0", [&](fastgltf::math::uvec4 v, idx i) {
                        for (int c = 0; c < 4; ++c)
                            out.joints[i * 4 + c] = v[c];
                    });
                each<fastgltf::math::fvec4>(
                    a, p, "WEIGHTS_0", [&](fastgltf::math::fvec4 v, idx i) {
                        // Exporters round, and a sum of 0.98 shrinks the
                        // vertex toward the origin.
                        f32 s = v[0] + v[1] + v[2] + v[3];
                        for (int c = 0; c < 4; ++c)
                            out.weights[i * 4 + c] = s > 0.0f ? v[c] / s : 0.0f;
                    });
            }

            const auto &ia = a.accessors[*p.indicesAccessor];
            out.indices.reserve(ia.count);
            fastgltf::iterateAccessor<u32>(
                a, ia, [&](u32 i) { out.indices.push_back(i); });
            u32 nv = u32(pa.count);
            if (std::any_of(out.indices.begin(), out.indices.end(),
                            [&](u32 i) { return i >= nv; }))
                return set_error("a model's primitive indexes past its "
                                 "vertices — the file is damaged"),
                       false;

            if (normal_mapped(ms, out.material) &&
                p.findAttribute("TANGENT") == p.attributes.end())
                make_tangents(out);

            ids.push_back(i32(ms.prims.size()));
            ms.prims.push_back(std::move(out));
        }
        ms.meshes.push_back(std::move(ids));
    }
    return true;
}

void read_nodes(const fastgltf::Asset &a, ModelState &ms) {
    ms.nodes.resize(a.nodes.size());
    for (idx k = 0; k < a.nodes.size(); ++k) {
        const fastgltf::Node &n = a.nodes[k];
        Node &out = ms.nodes[k];
        // DecomposeNodeMatrices at load: every node is a TRS here.
        if (const auto *trs = std::get_if<fastgltf::TRS>(&n.transform)) {
            out.t = {trs->translation[0], trs->translation[1],
                     trs->translation[2]};
            out.r = normalize(Quat{trs->rotation[3], trs->rotation[0],
                                   trs->rotation[1], trs->rotation[2]});
            out.s = {trs->scale[0], trs->scale[1], trs->scale[2]};
        }
        out.mesh = n.meshIndex ? i32(*n.meshIndex) : -1;
        out.name = std::string(n.name);
        for (idx c : n.children)
            ms.nodes[c].parent = i32(k);
    }

    // Parents before children, from the roots down: a file's node tree
    // is in no particular order.
    std::vector<std::vector<i32>> kids(ms.nodes.size());
    for (idx k = 0; k < ms.nodes.size(); ++k)
        if (ms.nodes[k].parent >= 0)
            kids[ms.nodes[k].parent].push_back(i32(k));

    std::vector<i32> stack;
    for (idx k = 0; k < ms.nodes.size(); ++k)
        if (ms.nodes[k].parent < 0)
            stack.push_back(i32(k));
    while (!stack.empty()) {
        i32 k = stack.back();
        stack.pop_back();
        ms.order.push_back(k);
        for (i32 c : kids[k])
            stack.push_back(c);
    }

    ms.rest.resize(ms.nodes.size());
    for (idx k = 0; k < ms.nodes.size(); ++k)
        ms.rest[k] = {ms.nodes[k].t, ms.nodes[k].r, ms.nodes[k].s};
    ms.pose = ms.rest;
}

void read_skins(const fastgltf::Asset &a, ModelState &ms) {
    for (const fastgltf::Skin &s : a.skins) {
        Skin out;
        out.base = ms.joint_total;
        for (idx j : s.joints)
            out.joints.push_back(i32(j));
        out.inverse_bind.assign(out.joints.size(), Mat4{});
        if (s.inverseBindMatrices)
            fastgltf::iterateAccessorWithIndex<fastgltf::math::fmat4x4>(
                a, a.accessors[*s.inverseBindMatrices],
                [&](const fastgltf::math::fmat4x4 &m, idx i) {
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
                continue; // morph weights: not yet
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

            // A channel that does not add up is skipped, not guessed at.
            idx comps = ch.path == Path::Rotation ? 4 : 3;
            idx per = ch.interp == Interp::Cubic ? 3 : 1;
            if (ch.times.empty() ||
                ch.values.size() != ch.times.size() * comps * per)
                continue;

            clip.duration = std::max(clip.duration, ch.times.back());
            clip.channels.push_back(std::move(ch));
        }
        ms.clips.push_back(std::move(clip));
    }
}

// Every mesh node in the default scene's tree is a part, and each of its
// primitives a draw under the skin the node names.
void read_parts(const fastgltf::Asset &a, ModelState &ms) {
    std::vector<bool> in_scene(ms.nodes.size(), a.scenes.empty());
    if (!a.scenes.empty()) {
        idx sc = a.defaultScene.value_or(0);
        std::vector<idx> stack(a.scenes[sc].nodeIndices.begin(),
                               a.scenes[sc].nodeIndices.end());
        while (!stack.empty()) {
            idx k = stack.back();
            stack.pop_back();
            in_scene[k] = true;
            for (idx c : a.nodes[k].children)
                stack.push_back(c);
        }
    }

    for (idx k = 0; k < ms.nodes.size(); ++k) {
        const Node &n = ms.nodes[k];
        if (!in_scene[k] || n.mesh < 0 || ms.meshes[n.mesh].empty())
            continue;

        std::string name = n.name;
        if (name.empty())
            name = std::string(a.meshes[n.mesh].name);
        if (name.empty())
            name = "part " + std::to_string(ms.parts.size());

        i32 part = i32(ms.parts.size());
        ms.parts.push_back({.name = name});

        i32 skin = a.nodes[k].skinIndex ? i32(*a.nodes[k].skinIndex) : -1;
        for (i32 p : ms.meshes[n.mesh])
            ms.draws.push_back({
                .node = i32(k),
                .prim = p,
                .skin = ms.prims[p].joints.empty() ? -1 : skin,
                .part = part,
            });
    }
}

} // namespace

bool read_model(const char *path, ModelState &ms) {
    auto data = fastgltf::GltfDataBuffer::FromPath(path);
    if (data.error() != fastgltf::Error::None)
        return set_error(std::string("a model could not be read from ") + path +
                         ": " +
                         std::string(fastgltf::getErrorMessage(data.error()))),
               false;

    fastgltf::Parser parser(
        fastgltf::Extensions::KHR_materials_emissive_strength);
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
               false;

    const fastgltf::Asset &a = asset.get();
    read_images(a, ms);
    read_materials(a, ms);
    if (!read_meshes(a, ms))
        return false;
    read_nodes(a, ms);
    read_skins(a, ms);
    read_clips(a, ms);
    read_parts(a, ms);

    if (ms.draws.empty())
        return set_error(std::string("a model at ") + path +
                         " has no triangles to draw"),
               false;
    return true;
}

} // namespace model
} // namespace impl
} // namespace sv
