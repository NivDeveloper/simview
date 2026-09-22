// The label item, whole: strings anchored to points, drawn from one
// atlas filled at registration — coverage for a screen caption, a
// distance field for a billboard or a placard (docs/text.md).

#include "World.h"

#include "../core/Error.h"
#include "../text/Tex.h"
#include "Channel.h"
#include "bytecode/label_fsmain_spirv.h"
#include "bytecode/label_vsmain_spirv.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace sv {
namespace {

// A screen label is rasterized at 2x its point size, so a 2x display
// sees it crisp; a world label's field is made at a fixed size an em
// and holds its edge across `kRange` of those pixels.
constexpr float kDensity = 2.0f;
constexpr float kFieldPx = 48.0f;
constexpr float kRange = 6.0f;
// The atlas is sized to its contents, up to this a side.
constexpr int kAtlasMax = 4096;

struct LabelState {
    impl::Channel pos;
    std::vector<std::string> texts;
    std::vector<float> rects;        // 8 per label: u0 v0 u1 v1, w h 0 0
    std::vector<std::uint8_t> atlas; // RGBA, aw * ah
    int aw = 0, ah = 0;
    bool atlas_dirty = true;
    nvrhi::TextureHandle tex;
    nvrhi::SamplerHandle sampler;
    nvrhi::BufferHandle rect_buf;
    nvrhi::BindingSetHandle bset;
    nvrhi::IBuffer *bound_pos = nullptr;
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float size = 16.0f;
    float offset[2] = {0.0f, 6.0f};
    LabelPlace place = LabelPlace::Screen;
    float height = 1.0f;
    impl::Vec3 normal{0.0f, -1.0f, 0.0f}, up{0.0f, 0.0f, 1.0f};
    bool acquired = false;
    impl::Vec3 centre{}, lo{}, hi{};
    bool known = false;
};

// Matches label.slang's LParams.
struct LabelParams {
    float color[4];
    float offset[2];
    float density;
    std::uint32_t count;
    float scale;
    std::uint32_t place;
    float height;
    float px_per_em;
    float right[4];
    float up[4];
    float range;
    float atlas_w;
    float atlas_h;
    float normal_z;
};

LabelState &state_of(impl::WorldItem &it) {
    return *static_cast<LabelState *>(it.state);
}

bool in_world(const LabelState &ls) { return ls.place != LabelPlace::Screen; }

// A world label's quad in world units: the bitmap's size over the
// pixels an em, times the em's height.
void quad_size(const LabelState &ls, std::size_t k, float *w, float *h) {
    const float s = ls.height / kFieldPx;
    *w = ls.rects[k * 8 + 4] * s;
    *h = ls.rects[k * 8 + 5] * s;
}

impl::Vec3 right_of(const LabelState &ls) {
    return impl::normalize(impl::cross(ls.up, ls.normal));
}

void resummarize(LabelState &ls) {
    impl::Vec3 sum{};
    impl::Aabb box{};
    const impl::Channel &ch = ls.pos;
    std::size_t n = 0;
    const impl::Vec3 right = right_of(ls);
    for (std::size_t k = 0; k < ch.count && k * 3 + 2 < ch.shadow.size(); ++k) {
        const impl::Vec3 p{ch.shadow[k * 3], ch.shadow[k * 3 + 1],
                           ch.shadow[k * 3 + 2]};
        sum = sum + p;
        if (!in_world(ls) || k >= ls.texts.size()) {
            impl::aabb_add(box, p, p);
        } else {
            // The quad's reach: its corners for a placard, a sphere of
            // its longer side for a billboard that turns to face.
            float w = 0.0f, h = 0.0f;
            quad_size(ls, k, &w, &h);
            if (ls.place == LabelPlace::Placard) {
                for (int c = 0; c < 4; ++c) {
                    const float fx = float(c & 1) - 0.5f, fy = float(c >> 1);
                    const impl::Vec3 q =
                        p + right * (fx * w) + ls.up * (fy * h);
                    impl::aabb_add(box, q, q);
                }
            } else {
                const float r = std::max(w, h);
                const impl::Vec3 e{r, r, r};
                impl::aabb_add(box, p - e, p + e);
            }
        }
        ++n;
    }
    ls.centre = n ? sum * (1.0f / float(n)) : impl::Vec3{};
    ls.lo = box.lo;
    ls.hi = box.hi;
    ls.known = box.valid;
}

int pow2_at_least(int n) {
    int p = 64;
    while (p < n)
        p *= 2;
    return p;
}

// Shelf packing into an atlas sized to what it holds, each side a
// power of two; a bitmap past the side draws nothing, never crashes.
// Coverage lands in every channel, a field in its three.
void pack(LabelState &ls, const std::vector<impl::TexBitmap> &bmps) {
    int widest = 1;
    for (const impl::TexBitmap &b : bmps)
        widest = std::max(widest, b.w + 2);
    ls.aw = std::min(pow2_at_least(widest), kAtlasMax);

    struct Slot {
        int x, y;
    };
    std::vector<Slot> at(bmps.size(), Slot{-1, -1});
    int shelf_x = 0, shelf_y = 0, shelf_h = 0;
    for (std::size_t k = 0; k < bmps.size(); ++k) {
        const impl::TexBitmap &b = bmps[k];
        if (b.w == 0 || b.w > ls.aw || b.h > kAtlasMax)
            continue;
        if (shelf_x + b.w > ls.aw) {
            shelf_y += shelf_h + 1;
            shelf_x = 0;
            shelf_h = 0;
        }
        if (shelf_y + b.h > kAtlasMax) {
            set_error("the label atlas is full — label " + std::to_string(k) +
                      " and after it draw nothing");
            break;
        }
        at[k] = {shelf_x, shelf_y};
        shelf_x += b.w + 1;
        shelf_h = std::max(shelf_h, b.h);
    }
    ls.ah = std::min(pow2_at_least(shelf_y + shelf_h + 1), kAtlasMax);
    ls.atlas.assign(std::size_t(ls.aw) * std::size_t(ls.ah) * 4, 0);

    for (std::size_t k = 0; k < bmps.size(); ++k) {
        float *rect = &ls.rects[k * 8];
        const impl::TexBitmap &b = bmps[k];
        if (at[k].x < 0) {
            std::fill(rect, rect + 8, 0.0f);
            continue;
        }
        for (int y = 0; y < b.h; ++y)
            for (int x = 0; x < b.w; ++x) {
                std::uint8_t *dst =
                    &ls.atlas[(std::size_t(at[k].y + y) * std::size_t(ls.aw) +
                               std::size_t(at[k].x + x)) *
                              4];
                const std::uint8_t *src =
                    &b.a[(std::size_t(y) * std::size_t(b.w) + std::size_t(x)) *
                         std::size_t(b.channels)];
                if (b.channels == 3) {
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = 255;
                } else {
                    dst[0] = dst[1] = dst[2] = dst[3] = src[0];
                }
            }
        rect[0] = float(at[k].x) / float(ls.aw);
        rect[1] = float(at[k].y) / float(ls.ah);
        rect[2] = float(at[k].x + b.w) / float(ls.aw);
        rect[3] = float(at[k].y + b.h) / float(ls.ah);
        rect[4] = float(b.w);
        rect[5] = float(b.h);
        rect[6] = rect[7] = 0.0f;
    }
}

bool bounds(const impl::WorldItem &it, impl::Vec3 *lo, impl::Vec3 *hi) {
    const LabelState &ls = *static_cast<const LabelState *>(it.state);
    if (!ls.known)
        return false;
    *lo = ls.lo;
    *hi = ls.hi;
    return true;
}

bool locate(const impl::WorldItem &it, std::uint32_t k, impl::Vec3 *p) {
    const LabelState &ls = *static_cast<const LabelState *>(it.state);
    const std::vector<float> &s = ls.pos.shadow;
    if (std::size_t(k) * 3 + 2 >= s.size())
        return false;
    *p = impl::Vec3{s[k * 3], s[k * 3 + 1], s[k * 3 + 2]};
    return true;
}

// A placard is a rectangle in a plane, so a ray either hits it or
// not; a billboard turns with the camera and answers "I do not know".
bool pick(const impl::WorldItem &it, const PickQuery &pq, PickHit *out) {
    const LabelState &ls = *static_cast<const LabelState *>(it.state);
    if (ls.place != LabelPlace::Placard)
        return false;
    const std::vector<float> &s = ls.pos.shadow;
    const std::size_t n =
        std::min({ls.pos.count, s.size() / 3, ls.texts.size()});
    const impl::Vec3 right = right_of(ls);
    const impl::Ray &ray = pq.ray;
    const float dn = impl::dot(ray.d, ls.normal);
    if (std::fabs(dn) < 1e-6f)
        return false;
    bool any = false;
    for (std::size_t k = 0; k < n; ++k) {
        const impl::Vec3 p{s[k * 3], s[k * 3 + 1], s[k * 3 + 2]};
        const float t = impl::dot(p - ray.o, ls.normal) / dn;
        if (t <= 0.0f)
            continue;
        const impl::Vec3 q = ray.o + ray.d * t;
        float w = 0.0f, h = 0.0f;
        quad_size(ls, k, &w, &h);
        const float u = impl::dot(q - p, right), v = impl::dot(q - p, ls.up);
        if (std::fabs(u) > w * 0.5f || v < 0.0f || v > h)
            continue;
        if (!any || t < out->t) {
            out->t = t;
            out->index = std::int32_t(k);
            out->point = q;
            any = true;
        }
    }
    return any;
}

void prepare(impl::WorldItem &it, nvrhi::ICommandList *cl) {
    LabelState &ls = state_of(it);
    const bool moved =
        impl::channel_prepare(ls.pos, it.gpu, cl, it.stats, "label positions");
    if (moved)
        resummarize(ls);
    impl::channel_resolve(ls.pos, it.gpu, "label positions (external)");
    if (it.owner && it.owner->want_host)
        impl::channel_readback(ls.pos, it, cl, "label positions (readback)");

    // The atlas and the rects are fixed once the texts are, so they go
    // up once, on the frame's own list.
    if (!ls.atlas_dirty)
        return;
    ls.tex = it.gpu.dev->createTexture(
        nvrhi::TextureDesc()
            .setWidth(std::uint32_t(ls.aw))
            .setHeight(std::uint32_t(ls.ah))
            .setFormat(nvrhi::Format::RGBA8_UNORM)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName("label atlas"));
    ls.sampler = it.gpu.dev->createSampler(
        nvrhi::SamplerDesc().setAllFilters(true).setAllAddressModes(
            nvrhi::SamplerAddressMode::Clamp));
    ls.rect_buf = it.gpu.dev->createBuffer(
        nvrhi::BufferDesc()
            .setByteSize(std::max(ls.rects.size(), std::size_t(8)) *
                         sizeof(float))
            .setStructStride(16)
            .setInitialState(nvrhi::ResourceStates::ShaderResource)
            .setKeepInitialState(true)
            .setDebugName("label rects"));
    if (!ls.tex || !ls.sampler || !ls.rect_buf)
        return set_error("labels: atlas creation failed");
    cl->writeTexture(ls.tex, 0, 0, ls.atlas.data(), std::size_t(ls.aw) * 4);
    if (!ls.rects.empty())
        cl->writeBuffer(ls.rect_buf, ls.rects.data(),
                        ls.rects.size() * sizeof(float));
    ls.bset = nullptr;
    ls.atlas_dirty = false;
    it.stats->uploads += 2;
}

void submit(impl::WorldItem &it, const WorldView &view,
            std::vector<DrawCmd> &out) {
    LabelState &ls = state_of(it);
    if (!ls.pos.live() || ls.texts.empty())
        return;
    const std::uint16_t d = impl::depth_key(view.world_to_clip, ls.centre);
    const PassId pass = it.ops->pass;
    const std::uint64_t key = pass == PassId::Transparent
                                  ? impl::transparent_key(it.pipeline_id, d)
                                  : impl::opaque_key(it.pipeline_id, it.id, d);
    out.push_back({.key = key, .seq = 0, .pass = pass, .item = &it, .part = 0});
}

void draw(impl::WorldItem &it, const DrawCmd &, nvrhi::ICommandList *cl,
          nvrhi::IFramebuffer *fb, const WorldView &view) {
    LabelState &ls = state_of(it);
    const WorldPipelineEntry *pe = world_pipeline_for(
        it.gpu, *it.pipelines, it.stats, it.ops, it.ops->pass, fb);
    if (!pe || !view.view_cb || !ls.tex || !ls.rect_buf)
        return;
    nvrhi::IBuffer *pos = ls.pos.bound();
    if (!pos || !ls.pos.count)
        return;

    if (!ls.bset || ls.bound_pos != pos) {
        ls.bset = it.gpu.dev->createBindingSet(
            nvrhi::BindingSetDesc()
                .addItem(nvrhi::BindingSetItem::ConstantBuffer(0, view.view_cb))
                .addItem(nvrhi::BindingSetItem::PushConstants(
                    1, sizeof(LabelParams)))
                .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1, pos))
                .addItem(
                    nvrhi::BindingSetItem::StructuredBuffer_SRV(2, ls.rect_buf))
                .addItem(nvrhi::BindingSetItem::Texture_SRV(3, ls.tex))
                .addItem(nvrhi::BindingSetItem::Sampler(4, ls.sampler)),
            pe->layout);
        ls.bound_pos = pos;
    }
    if (!ls.bset)
        return;

    // Only the labels that have a position: the shader reads xyz per
    // label, and a text past the positions is drawn nowhere.
    const std::uint32_t count =
        std::uint32_t(std::min(ls.texts.size(), ls.pos.count));
    const impl::Vec3 right = right_of(ls);
    LabelParams p{};
    for (int c = 0; c < 4; ++c)
        p.color[c] = ls.color[c];
    p.offset[0] = ls.offset[0];
    p.offset[1] = ls.offset[1];
    p.density = kDensity;
    p.count = count;
    p.scale = view.scale;
    p.place = std::uint32_t(ls.place);
    p.height = ls.height;
    p.px_per_em = kFieldPx;
    p.right[0] = right.x;
    p.right[1] = right.y;
    p.right[2] = right.z;
    p.up[0] = ls.up.x;
    p.up[1] = ls.up.y;
    p.up[2] = ls.up.z;
    // The placard's own normal rides the spare lanes, for the side test.
    p.right[3] = ls.normal.x;
    p.up[3] = ls.normal.y;
    p.normal_z = ls.normal.z;
    p.range = kRange;
    p.atlas_w = float(ls.aw);
    p.atlas_h = float(ls.ah);
    cl->setGraphicsState(
        nvrhi::GraphicsState()
            .setPipeline(pe->pipeline)
            .setFramebuffer(fb)
            .addBindingSet(ls.bset)
            .setViewport(nvrhi::ViewportState().addViewportAndScissorRect(
                nvrhi::Viewport(float(view.tw), float(view.th)))));
    cl->setPushConstants(&p, sizeof p);
    cl->draw(nvrhi::DrawArguments().setVertexCount(count * 6));
    ++it.stats->draws;
    it.triangles = std::uint64_t(count) * 2;
    it.stats->triangles += it.triangles;
}

void release(impl::WorldItem &it) {
    LabelState *ls = static_cast<LabelState *>(it.state);
    if (ls && ls->acquired)
        impl::tex_release();
    delete ls;
    it.state = nullptr;
}

const nvrhi::BlendState::RenderTarget kLabelBlend =
    nvrhi::BlendState::RenderTarget()
        .enableBlend()
        .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
        .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
        .setSrcBlendAlpha(nvrhi::BlendFactor::One)
        .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);

// clang-format off: the tables read as tables
const WorldItemOps kLabelScreenOps{
    .name = "labels (screen)",
    .pass = PassId::Overlay,
    .prepare = prepare,
    .submit = submit,
    .draw = draw,
    .release = release,
    .bounds = bounds,
    .pick = nullptr,
    .locate = locate,
    .vs = {label_vsmain_spirv, label_vsmain_spirv_len, "vsmain"},
    .fs = {label_fsmain_spirv, label_fsmain_spirv_len, "fsmain"},
    .blend = kLabelBlend,
    .topology = nvrhi::PrimitiveType::TriangleList,
    .storage_count = 2,
    .texture_count = 1,
    .push_bytes = sizeof(LabelParams),
};

// In the world: depth-tested against everything and sorted with the
// other transparent draws, a placard pickable like a point.
const WorldItemOps kLabelWorldOps{
    .name = "labels (world)",
    .pass = PassId::Transparent,
    .prepare = prepare,
    .submit = submit,
    .draw = draw,
    .release = release,
    .bounds = bounds,
    .pick = pick,
    .locate = locate,
    .vs = {label_vsmain_spirv, label_vsmain_spirv_len, "vsmain"},
    .fs = {label_fsmain_spirv, label_fsmain_spirv_len, "fsmain"},
    .blend = kLabelBlend,
    .topology = nvrhi::PrimitiveType::TriangleList,
    .storage_count = 2,
    .texture_count = 1,
    .push_bytes = sizeof(LabelParams),
};
// clang-format on

bool is_label(const impl::WorldItem *it) {
    return it && (it->ops == &kLabelScreenOps || it->ops == &kLabelWorldOps);
}

} // namespace

namespace impl {

namespace {

Labels labels_new(World w, const LabelDesc &d, const char *const *texts,
                  std::size_t count, HostSource host, gpud::BufferSource src) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return {};
    const bool world = d.place != LabelPlace::Screen;
    if (!world && !(d.size > 0.0f))
        return set_error("labels need a size above zero — it is the em "
                         "height in points on screen"),
               Labels{};
    if (world && !(d.height > 0.0f))
        return set_error("a label in the world needs a height above zero — "
                         "it is the em height in world units"),
               Labels{};
    const Vec3 up{d.up[0], d.up[1], d.up[2]};
    const Vec3 normal{d.normal[0], d.normal[1], d.normal[2]};
    if (d.place == LabelPlace::Placard &&
        impl::length(impl::cross(up, normal)) < 1e-6f)
        return set_error("a placard needs an up and a normal that are not "
                         "parallel — together they are its plane"),
               Labels{};
    if (count && !texts)
        return set_error("labels' texts are null"), Labels{};
    for (std::size_t k = 0; k < count; ++k)
        if (!texts[k] || !*texts[k])
            return set_error("label " + std::to_string(k) + " is empty"),
                   Labels{};
    if (!tex_acquire())
        return Labels{};

    // Every text is rasterized HERE, where the caller's line is on
    // the stack: a formula the parser refuses names itself now, and
    // the label draws its source as plain text instead.
    auto st = std::make_unique<LabelState>();
    st->acquired = true;
    st->rects.assign(count * 8, 0.0f);
    const float px = world ? kFieldPx : d.size * kDensity;
    const auto make = [&](const std::string &tex, TexBitmap &bmp) {
        return world ? tex_msdf(tex, px, kRange, bmp)
                     : tex_raster(tex, px, bmp);
    };
    std::vector<TexBitmap> bmps(count);
    for (std::size_t k = 0; k < count; ++k) {
        st->texts.emplace_back(texts[k]);
        if (!make(st->texts.back(), bmps[k])) {
            const std::string plain = "\\text{" + st->texts.back() + "}";
            if (!make(plain, bmps[k]))
                bmps[k] = TexBitmap{};
        }
    }
    pack(*st, bmps);

    WorldItem &it =
        world_item_add(*ws, world ? &kLabelWorldOps : &kLabelScreenOps);
    st->pos.host = host;
    st->pos.src = src;
    st->pos.external = bool(src);
    for (int c = 0; c < 4; ++c)
        st->color[c] = d.color[c];
    st->size = d.size;
    st->offset[0] = d.offset[0];
    st->offset[1] = d.offset[1];
    st->place = d.place;
    st->height = d.height;
    st->normal = impl::normalize(normal);
    st->up = impl::normalize(up);
    it.state = st.release();
    return Labels{&it};
}

LabelState *state_or_error(Labels l, const char *what) {
    WorldItem *it = static_cast<WorldItem *>(l.p);
    if (!is_label(it) || !it->state)
        return set_error(std::string(what) + ": this is not a labels handle"),
               nullptr;
    return static_cast<LabelState *>(it->state);
}

} // namespace

Labels labels_create(World w, const char *const *texts, std::size_t count,
                     const LabelDesc &d) {
    return labels_new(w, d, texts, count, HostSource{}, gpud::BufferSource{});
}

Labels labels_from_host(World w, HostSource src, const char *const *texts,
                        std::size_t count, const LabelDesc &d) {
    if (!src)
        return set_error("labels need a source that can answer — the "
                         "HostSource's fn is null"),
               Labels{};
    return labels_new(w, d, texts, count, src, gpud::BufferSource{});
}

Labels labels_from_source(World w, gpud::BufferSource src,
                          const char *const *texts, std::size_t count,
                          const LabelDesc &d) {
    if (!src)
        return set_error("labels need a source that can answer — the "
                         "BufferSource's fn is null"),
               Labels{};
    return labels_new(w, d, texts, count, HostSource{}, src);
}

bool labels_update(Labels l, const float *xyz, std::size_t count) {
    LabelState *ls = state_or_error(l, "labels_update");
    if (!ls)
        return false;
    if (!xyz && count)
        return set_error("labels_update: null"), false;
    if (ls->pos.external)
        return set_error("these labels read a caller-owned source, "
                         "re-resolved each frame — update the producer, not "
                         "the item"),
               false;
    if (ls->pos.host)
        return set_error("these labels read a Sync — publish to it, not the "
                         "item"),
               false;
    WorldItem *it = static_cast<WorldItem *>(l.p);
    if (!channel_upload(ls->pos, it->gpu, "label positions", xyz, count))
        return false;
    resummarize(*ls);
    return true;
}

World labels_world(Labels l) {
    WorldItem *it = static_cast<WorldItem *>(l.p);
    return World{it ? it->owner : nullptr};
}

} // namespace impl
} // namespace sv
