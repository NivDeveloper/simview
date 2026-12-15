// The model item on the device: one draw a primitive, its material's
// maps and factors bound, in the opaque pass or, blended, the transparent.
// docs/3d-plan.md, "Models", says how and why.

#include "Mips.h"
#include "ModelState.h"
#include "World.h"

#include "../core/Error.h"
#include "bytecode/model_fsmain_spirv.h"
#include "bytecode/model_vsmain_spirv.h"

#include <simview/World.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>

namespace sv {
namespace {

using namespace impl::model;
using impl::Mat4;
using impl::Vec3;

ModelState &state_of(impl::WorldItem &it) {
    return *static_cast<ModelState *>(it.state);
}

const ModelState &state_of(const impl::WorldItem &it) {
    return *static_cast<const ModelState *>(it.state);
}

// Where the model is in the world: its rest box placed, padded by half
// its own size, because a clip may reach past where the rest pose stood.
impl::Aabb world_box(const ModelState &ms) {
    impl::Aabb box{};
    Vec3 size = ms.hi - ms.lo;
    f32 pad = 0.5f * std::max({size.x, size.y, size.z});
    Vec3 lo = ms.lo - Vec3{pad, pad, pad};
    Vec3 hi = ms.hi + Vec3{pad, pad, pad};
    for (int c = 0; c < 8; ++c) {
        Vec3 p{c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y, c & 4 ? hi.z : lo.z};
        Vec3 w = impl::transform_point(ms.place, p);
        impl::aabb_add(box, w, w);
    }
    return box;
}

bool bounds(const impl::WorldItem &it, Vec3 *lo, Vec3 *hi) {
    const ModelState &ms = state_of(it);
    if (!ms.known)
        return false;
    impl::Aabb b = world_box(ms);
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

    Mat4 inv = impl::mat_inverse(ms.place);
    Vec3 o = impl::transform_point(inv, pq.ray.o);
    Vec3 e = impl::transform_point(inv, pq.ray.o + pq.ray.d);
    Vec3 d = e - o;
    f32 t0 = 0.0f, t1 = 1e30f;
    const f32 oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
    const f32 lo[3] = {ms.lo.x, ms.lo.y, ms.lo.z};
    const f32 hi[3] = {ms.hi.x, ms.hi.y, ms.hi.z};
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
                            const void *data, idx bytes, u32 stride,
                            const char *name) {
    nvrhi::BufferHandle b = it.gpu.dev->createBuffer(
        nvrhi::BufferDesc()
            .setByteSize(std::max(bytes, idx(16)))
            .setStructStride(stride)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName(name));
    if (b && data && bytes) {
        cl->writeBuffer(b, data, bytes);
        ++it.stats->uploads;
    }
    return b;
}

// Every level, built on the host: sRGB for colour, which the sampler then
// returns in linear light, UNORM for the maps that hold data.
nvrhi::TextureHandle texture(impl::WorldItem &it, nvrhi::ICommandList *cl,
                             const u8 *rgba, i32 w, i32 h, bool srgb,
                             const char *name) {
    auto levels = impl::mip_chain(rgba, w, h, srgb);
    nvrhi::TextureHandle t = it.gpu.dev->createTexture(
        nvrhi::TextureDesc()
            .setWidth(u32(w))
            .setHeight(u32(h))
            .setMipLevels(u32(levels.size()))
            .setFormat(srgb ? nvrhi::Format::SRGBA8_UNORM
                            : nvrhi::Format::RGBA8_UNORM)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName(name));
    if (!t)
        return t;

    for (u32 m = 0; m < levels.size(); ++m) {
        idx lw = idx(std::max(w >> m, 1));
        cl->writeTexture(t, 0, m, levels[m].data(), lw * 4);
    }
    ++it.stats->uploads;
    return t;
}

// A file with no materials draws as it always has: a plain grey that
// shows its shape from either side.
MaterialGpu gpu_material(const Material *m) {
    MaterialGpu g{};
    if (!m) {
        g = {
            .base = {0.8f, 0.8f, 0.8f, 1.0f},
            .cutoff = 0.5f,
            .metallic = 0.0f,
            .roughness = 0.5f,
            .normal_scale = 1.0f,
            .occlusion = 1.0f,
            .flags = kDoubleSided,
        };
        return g;
    }

    std::memcpy(g.base, m->base, sizeof g.base);
    std::memcpy(g.emissive, m->emissive, sizeof g.emissive);
    g.cutoff = m->cutoff;
    g.metallic = m->metallic;
    g.roughness = m->roughness;
    g.normal_scale = m->normal_scale;
    g.occlusion = m->occlusion;
    g.flags = (m->alpha == Alpha::Mask ? kMask : 0u) |
              (m->alpha == Alpha::Blend ? kBlend : 0u) |
              (m->double_sided ? kDoubleSided : 0u) |
              (m->normal_tex >= 0 ? kNormalTex : 0u);
    return g;
}

bool upload(impl::WorldItem &it, ModelState &ms, nvrhi::ICommandList *cl) {
    for (Prim &p : ms.prims) {
        p.vbuf = storage(it, cl, p.verts.data(), p.verts.size() * 4, 4,
                         "model vertices");
        p.ibuf = storage(it, cl, p.indices.data(), p.indices.size() * 4, 4,
                         "model indices");
        if (!p.joints.empty()) {
            p.jbuf = storage(it, cl, p.joints.data(), p.joints.size() * 4, 4,
                             "model joints");
            p.wbuf = storage(it, cl, p.weights.data(), p.weights.size() * 4, 4,
                             "model weights");
        }
        if (!p.vbuf || !p.ibuf)
            return set_error("model: buffer creation failed"), false;
    }

    // The host copy goes once it is on the device: a 4K map is 64 MB.
    for (Image &img : ms.images) {
        if (img.rgba.empty())
            continue;
        if (img.wants_srgb)
            img.srgb = texture(it, cl, img.rgba.data(), img.w, img.h, true,
                               "model colour map");
        if (img.wants_linear)
            img.linear = texture(it, cl, img.rgba.data(), img.w, img.h, false,
                                 "model data map");
        img.rgba = {};
    }

    std::vector<MaterialGpu> mats;
    for (const Material &m : ms.materials)
        mats.push_back(gpu_material(&m));
    mats.push_back(gpu_material(nullptr));
    ms.material_buf = storage(it, cl, mats.data(), mats.size() * sizeof mats[0],
                              sizeof mats[0], "model materials");

    const u8 white[4] = {255, 255, 255, 255};
    ms.white = texture(it, cl, white, 1, 1, false, "model white");
    ms.sampler = it.gpu.dev->createSampler(
        nvrhi::SamplerDesc()
            .setAllFilters(true)
            .setMaxAnisotropy(8.0f)
            .setAllAddressModes(nvrhi::SamplerAddressMode::Wrap));
    ms.palette_buf =
        storage(it, cl, nullptr, ms.palette.size() * 4, 4, "model palette");
    if (!ms.white || !ms.sampler || !ms.palette_buf || !ms.material_buf)
        return set_error("model: texture or palette creation failed"), false;
    return true;
}

void prepare(impl::WorldItem &it, nvrhi::ICommandList *cl) {
    ModelState &ms = state_of(it);
    if (!ms.uploaded) {
        if (!upload(it, ms, cl))
            return;
        ms.uploaded = true;
    }

    if (ms.palette_dirty) {
        cl->writeBuffer(ms.palette_buf, ms.palette.data(),
                        ms.palette.size() * 4);
        ++it.stats->uploads;
        ms.palette_dirty = false;
    }
}

const Material *material_of(const ModelState &ms, const Prim &p) {
    if (p.material < 0 || p.material >= i32(ms.materials.size()))
        return nullptr;
    return &ms.materials[p.material];
}

bool blended(const ModelState &ms, const Draw &d) {
    const Material *m = material_of(ms, ms.prims[d.prim]);
    return m && m->alpha == Alpha::Blend;
}

Mat4 model_matrix(const ModelState &ms, const Draw &d) {
    // A skinned primitive's palette is already in model space, and the
    // node that holds it is ignored, as glTF says it must be.
    if (d.skin >= 0)
        return ms.place * ms.base;
    return ms.place * ms.base * ms.global[d.node];
}

void submit(impl::WorldItem &it, const WorldView &view,
            std::vector<DrawCmd> &out) {
    ModelState &ms = state_of(it);
    if (!ms.uploaded)
        return;

    impl::Aabb b = world_box(ms);
    std::uint16_t d = impl::depth_key(view.world_to_clip, (b.lo + b.hi) * 0.5f);
    std::uint64_t opaque = impl::opaque_key(it.pipeline_id, it.id, d);
    it.triangles = 0;

    for (u32 k = 0; k < ms.draws.size(); ++k) {
        const Draw &dr = ms.draws[k];
        if (!ms.parts[dr.part].shown)
            continue;

        if (!blended(ms, dr)) {
            out.push_back({
                .key = opaque,
                .seq = k,
                .pass = PassId::Opaque,
                .item = &it,
                .part = k,
            });
            continue;
        }

        Vec3 at = impl::transform_point(model_matrix(ms, dr),
                                        ms.prims[dr.prim].centre);
        out.push_back({
            .key = impl::transparent_key(
                it.pipeline_id, impl::depth_key(view.world_to_clip, at)),
            .seq = k,
            .pass = PassId::Transparent,
            .item = &it,
            .part = k,
        });
    }
}

extern const WorldItemOps kModelOps;
extern const WorldItemOps kModelBlendOps;

nvrhi::ITexture *map(const ModelState &ms, i32 image, bool srgb) {
    if (image < 0)
        return ms.white.Get();
    const Image &img = ms.images[image];
    nvrhi::ITexture *t = srgb ? img.srgb.Get() : img.linear.Get();
    return t ? t : ms.white.Get();
}

nvrhi::BindingSetHandle binding_set(impl::WorldItem &it, const ModelState &ms,
                                    const Draw &d, const WorldView &view,
                                    nvrhi::IBindingLayout *layout) {
    const Prim &p = ms.prims[d.prim];
    const Material *m = material_of(ms, p);
    bool skinned = d.skin >= 0 && p.jbuf && p.wbuf;

    using Item = nvrhi::BindingSetItem;
    auto desc =
        nvrhi::BindingSetDesc()
            .addItem(Item::ConstantBuffer(0, view.view_cb))
            .addItem(Item::PushConstants(1, sizeof(ModelParams)))
            .addItem(Item::StructuredBuffer_SRV(1, p.vbuf))
            .addItem(Item::StructuredBuffer_SRV(2, p.ibuf))
            .addItem(Item::StructuredBuffer_SRV(3, skinned ? p.jbuf : p.ibuf))
            .addItem(Item::StructuredBuffer_SRV(4, skinned ? p.wbuf : p.vbuf))
            .addItem(Item::StructuredBuffer_SRV(5, ms.palette_buf))
            .addItem(Item::StructuredBuffer_SRV(6, ms.material_buf))
            .addItem(Item::Texture_SRV(7, map(ms, m ? m->base_tex : -1, true)))
            .addItem(Item::Texture_SRV(8, map(ms, m ? m->mr_tex : -1, false)))
            .addItem(
                Item::Texture_SRV(9, map(ms, m ? m->normal_tex : -1, false)))
            .addItem(Item::Texture_SRV(
                10, map(ms, m ? m->occlusion_tex : -1, false)))
            .addItem(
                Item::Texture_SRV(11, map(ms, m ? m->emissive_tex : -1, true)))
            .addItem(Item::Sampler(12, ms.sampler));
    return it.gpu.dev->createBindingSet(desc, layout);
}

f32 determinant3(const Mat4 &m) {
    const f32 *a = m.m;
    return a[0] * (a[5] * a[10] - a[9] * a[6]) -
           a[4] * (a[1] * a[10] - a[9] * a[2]) +
           a[8] * (a[1] * a[6] - a[5] * a[2]);
}

void draw(impl::WorldItem &it, const DrawCmd &cmd, nvrhi::ICommandList *cl,
          nvrhi::IFramebuffer *fb, const WorldView &view) {
    ModelState &ms = state_of(it);
    if (!view.view_cb || cmd.part >= ms.draws.size())
        return;

    const WorldItemOps *ops =
        cmd.pass == PassId::Transparent ? &kModelBlendOps : &kModelOps;
    const WorldPipelineEntry *pe =
        world_pipeline_for(it.gpu, *it.pipelines, it.stats, ops, cmd.pass, fb);
    if (!pe)
        return;

    Draw &d = ms.draws[cmd.part];
    if (!d.bset)
        d.bset = binding_set(it, ms, d, view, pe->layout);
    if (!d.bset)
        return;

    const Prim &p = ms.prims[d.prim];
    bool skinned = d.skin >= 0 && p.jbuf && p.wbuf;
    Mat4 m = model_matrix(ms, d);
    bool hovered = it.owner && it.owner->hovered == &it;

    ModelParams mp{};
    std::memcpy(mp.model, m.m, sizeof mp.model);
    mp.material = p.material >= 0 && p.material < i32(ms.materials.size())
                      ? u32(p.material)
                      : u32(ms.materials.size());
    mp.index_count = u32(p.indices.size());
    mp.joint_base = skinned ? ms.skins[d.skin].base : 0u;
    mp.flags = (skinned ? kSkinned : 0u) | (hovered ? kHighlighted : 0u) |
               (determinant3(m) < 0.0f ? kMirrored : 0u);

    cl->setGraphicsState(
        nvrhi::GraphicsState()
            .setPipeline(pe->pipeline)
            .setFramebuffer(fb)
            .addBindingSet(d.bset)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(
                nvrhi::Viewport(f32(view.tw), f32(view.th)))));
    cl->setPushConstants(&mp, sizeof mp);
    cl->draw(nvrhi::DrawArguments().setVertexCount(mp.index_count));

    ++it.stats->draws;
    it.triangles += mp.index_count / 3;
    it.stats->triangles += mp.index_count / 3;
}

void release(impl::WorldItem &it) {
    delete static_cast<ModelState *>(it.state);
    it.state = nullptr;
}

const nvrhi::BlendState::RenderTarget kAlphaBlend =
    nvrhi::BlendState::RenderTarget()
        .enableBlend()
        .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
        .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One)
        .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);

// clang-format off: the tables read as tables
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
    .vs = {model_vsmain_spirv, model_vsmain_spirv_len, "vsmain"},
    .fs = {model_fsmain_spirv, model_fsmain_spirv_len, "fsmain"},
    .blend = nvrhi::BlendState::RenderTarget(),
    .topology = nvrhi::PrimitiveType::TriangleList,
    .storage_count = 6,
    .texture_count = 5,
    .push_bytes = sizeof(ModelParams),
};

// The same item and shaders: only the pipeline's blend and pass differ,
// and the world's cache keys on the ops it is handed.
const WorldItemOps kModelBlendOps{
    .name = "model (blended)",
    .pass = PassId::Transparent,
    .prepare = prepare,
    .submit = submit,
    .draw = draw,
    .release = release,
    .bounds = bounds,
    .pick = pick,
    .locate = locate,
    .vs = {model_vsmain_spirv, model_vsmain_spirv_len, "vsmain"},
    .fs = {model_fsmain_spirv, model_fsmain_spirv_len, "fsmain"},
    .blend = kAlphaBlend,
    .topology = nvrhi::PrimitiveType::TriangleList,
    .storage_count = 6,
    .texture_count = 5,
    .push_bytes = sizeof(ModelParams),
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

    auto ms = std::make_unique<ModelState>();
    if (!read_model(path, *ms))
        return Model{};

    // glTF's +Y up becomes the world's +Z, (x, y, z) -> (x, -z, y); a
    // half turn about the new up then faces its front (+Z) along +Y.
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
        f32 h = ms->hi.z - ms->lo.z;
        if (h > 1e-6f) {
            Mat4 fit{};
            fit.m[0] = fit.m[5] = fit.m[10] = d.fit_height / h;
            ms->base = fit * ms->base;
            ms->lo *= d.fit_height / h;
            ms->hi *= d.fit_height / h;
        }
    }
    if (ms->known) {
        f32 lift = -ms->lo.z;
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
    for (idx k = 0; k < ms->clips.size(); ++k) {
        std::string name = ms->clips[k].name;
        std::transform(name.begin(), name.end(), name.begin(), lower);
        if (name.find(want) != std::string::npos)
            return std::int32_t(k);
    }
    return -1;
}

std::int32_t model_part_count(Model m) {
    ModelState *ms = state_or_error(m, "model_part_count");
    return ms ? std::int32_t(ms->parts.size()) : 0;
}

const char *model_part_name(Model m, std::int32_t part) {
    ModelState *ms = state_or_error(m, "model_part_name");
    if (!ms || part < 0 || part >= std::int32_t(ms->parts.size()))
        return "";
    return ms->parts[part].name.c_str();
}

bool model_show_part(Model m, std::int32_t part, bool shown) {
    ModelState *ms = state_or_error(m, "model_show_part");
    if (!ms)
        return false;
    if (part < 0 || part >= std::int32_t(ms->parts.size()))
        return set_error("model_show_part: no part " + std::to_string(part)),
               false;
    ms->parts[part].shown = shown;
    return true;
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
    pose(*ms, p);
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
