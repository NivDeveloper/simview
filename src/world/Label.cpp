// The label item, whole: strings anchored to points, each a
// camera-facing quad of a pixel size over one coverage atlas filled
// at registration. Positions are a channel like a cloud's.

#include "World.h"

#include "../core/Error.h"
#include "../text/Tex.h"
#include "Channel.h"
#include "bytecode/label_fsmain_spirv.h"
#include "bytecode/label_vsmain_spirv.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace sv {
namespace {

// Atlas pixels per screen pixel: a label is drawn at half the size it
// was rasterized at, so a 2x display sees it crisp.
constexpr float kDensity = 2.0f;
constexpr int kAtlasSize = 1024;

struct LabelState {
    impl::Channel pos;
    std::vector<std::string> texts;
    std::vector<float> rects; // 8 per label: u0 v0 u1 v1, w h 0 0
    std::vector<std::uint8_t> atlas;
    int shelf_x = 0, shelf_y = 0, shelf_h = 0;
    bool atlas_dirty = true;
    nvrhi::TextureHandle tex;
    nvrhi::SamplerHandle sampler;
    nvrhi::BufferHandle rect_buf;
    nvrhi::BindingSetHandle bset;
    nvrhi::IBuffer *bound_pos = nullptr;
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float size = 16.0f;
    float offset[2] = {0.0f, 6.0f};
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
    float pad[3];
};

LabelState &state_of(impl::WorldItem &it) {
    return *static_cast<LabelState *>(it.state);
}

void resummarize(LabelState &ls) {
    impl::Vec3 sum{};
    impl::Aabb box{};
    const impl::Channel &ch = ls.pos;
    std::size_t n = 0;
    for (std::size_t k = 0; k < ch.count && k * 3 + 2 < ch.shadow.size(); ++k) {
        const impl::Vec3 p{ch.shadow[k * 3], ch.shadow[k * 3 + 1],
                           ch.shadow[k * 3 + 2]};
        sum = sum + p;
        impl::aabb_add(box, p, p);
        ++n;
    }
    ls.centre = n ? sum * (1.0f / float(n)) : impl::Vec3{};
    ls.lo = box.lo;
    ls.hi = box.hi;
    ls.known = box.valid;
}

// Shelf packing: rows of bitmaps, a new row when one is full. A label
// that does not fit is a refusal that draws nothing, not a crash.
bool pack(LabelState &ls, const impl::TexBitmap &bmp, float *rect) {
    if (bmp.w > kAtlasSize || bmp.h > kAtlasSize)
        return false;
    if (ls.shelf_x + bmp.w > kAtlasSize) {
        ls.shelf_y += ls.shelf_h + 1;
        ls.shelf_x = 0;
        ls.shelf_h = 0;
    }
    if (ls.shelf_y + bmp.h > kAtlasSize)
        return false;
    for (int y = 0; y < bmp.h; ++y)
        std::memcpy(&ls.atlas[std::size_t(ls.shelf_y + y) * kAtlasSize +
                              std::size_t(ls.shelf_x)],
                    &bmp.a[std::size_t(y) * std::size_t(bmp.w)],
                    std::size_t(bmp.w));
    const float s = 1.0f / float(kAtlasSize);
    rect[0] = float(ls.shelf_x) * s;
    rect[1] = float(ls.shelf_y) * s;
    rect[2] = float(ls.shelf_x + bmp.w) * s;
    rect[3] = float(ls.shelf_y + bmp.h) * s;
    rect[4] = float(bmp.w);
    rect[5] = float(bmp.h);
    rect[6] = rect[7] = 0.0f;
    ls.shelf_x += bmp.w + 1;
    ls.shelf_h = std::max(ls.shelf_h, bmp.h);
    return true;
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
            .setWidth(kAtlasSize)
            .setHeight(kAtlasSize)
            .setFormat(nvrhi::Format::R8_UNORM)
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
    cl->writeTexture(ls.tex, 0, 0, ls.atlas.data(), kAtlasSize);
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
    out.push_back({.key = impl::opaque_key(it.pipeline_id, it.id, d),
                   .seq = 0,
                   .pass = it.ops->pass,
                   .item = &it,
                   .part = 0});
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
    LabelParams p{};
    for (int c = 0; c < 4; ++c)
        p.color[c] = ls.color[c];
    p.offset[0] = ls.offset[0];
    p.offset[1] = ls.offset[1];
    p.density = kDensity;
    p.count = count;
    p.scale = view.scale;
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

// clang-format off: the table reads as a table
const WorldItemOps kLabelOps{
    .name = "labels",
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
// clang-format on

} // namespace

namespace impl {

namespace {

Labels labels_new(World w, const LabelDesc &d, const char *const *texts,
                  std::size_t count, HostSource host, gpud::BufferSource src) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return {};
    if (!(d.size > 0.0f))
        return set_error("labels need a size above zero — it is the em "
                         "height in pixels on screen"),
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
    st->atlas.assign(std::size_t(kAtlasSize) * kAtlasSize, 0);
    st->rects.assign(count * 8, 0.0f);
    const float px = d.size * kDensity;
    for (std::size_t k = 0; k < count; ++k) {
        st->texts.emplace_back(texts[k]);
        TexBitmap bmp;
        if (!tex_raster(st->texts.back(), px, bmp)) {
            const std::string plain = "\\text{" + st->texts.back() + "}";
            if (!tex_raster(plain, px, bmp))
                continue;
        }
        if (!pack(*st, bmp, &st->rects[k * 8]))
            set_error("the label atlas is full — label " + std::to_string(k) +
                      " draws nothing");
    }

    WorldItem &it = world_item_add(*ws, &kLabelOps);
    st->pos.host = host;
    st->pos.src = src;
    st->pos.external = bool(src);
    for (int c = 0; c < 4; ++c)
        st->color[c] = d.color[c];
    st->size = d.size;
    st->offset[0] = d.offset[0];
    st->offset[1] = d.offset[1];
    it.state = st.release();
    return Labels{&it};
}

LabelState *state_or_error(Labels l, const char *what) {
    WorldItem *it = static_cast<WorldItem *>(l.p);
    if (!it || it->ops != &kLabelOps || !it->state)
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
