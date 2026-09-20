// Labels: N strings in world space, each a camera-facing quad sized in
// PIXELS over one coverage atlas, so a label reads the same at any
// distance. SV_VertexID / 6 picks the label and % 6 the corner; the
// quad hangs from its anchor point by a pixel offset, centred on it.
// The quad takes the anchor's depth, so geometry in front hides it.
//
// Regenerate the committed bytecode with shaders/regen.sh — never edit
// it by hand.

#include "world_view.slang"

// MUST MATCH src/world/Label.cpp's LabelParams, field for field.
struct LParams {
    float4 color;
    float2 offset;  // points from the anchor, +y up
    float density;  // atlas pixels per point
    uint count;
    float scale;    // framebuffer pixels per point
    float pad0, pad1, pad2;
};

[[vk::binding(1, 0)]] StructuredBuffer<float> positions; // xyz per label
// Per label: (u0, v0, u1, v1) in the atlas, then (w, h, 0, 0) in
// atlas pixels.
[[vk::binding(2, 0)]] StructuredBuffer<float4> rects;
[[vk::binding(3, 0)]] Texture2D<float> atlas;
[[vk::binding(4, 0)]] SamplerState atlas_sampler;
[[vk::push_constant]] ConstantBuffer<LParams> lp;

struct L2F {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
L2F vsmain(uint vI : SV_VertexID) {
    const uint i = vI / 6u;
    const uint c6 = vI - i * 6u;
    L2F o;
    o.uv = float2(0.0f, 0.0f);
    if (i >= lp.count) {
        o.pos = float4(0.0f, 0.0f, 0.0f, 0.0f); // w = 0: clipped away
        return o;
    }
    const uint c = (c6 < 3u) ? c6 : (c6 == 3u ? 2u : (c6 == 4u ? 1u : 3u));
    const float fx = float(c & 1u);         // 0 left, 1 right
    const float fy = float((c >> 1u) & 1u); // 0 bottom, 1 top

    const float4 uv = rects[i * 2u];
    const float4 size = rects[i * 2u + 1u];
    // Atlas pixels to points, then points to the framebuffer's pixels.
    const float w = size.x / lp.density * lp.scale;
    const float h = size.y / lp.density * lp.scale;

    const float3 p = float3(positions[i * 3u + 0u], positions[i * 3u + 1u],
                            positions[i * 3u + 2u]);
    float4 clip = mul(vp.world_to_clip, float4(p, 1.0f));
    const float2 px = float2(lp.offset.x * lp.scale + (fx - 0.5f) * w,
                             lp.offset.y * lp.scale + fy * h);
    clip.xy += px * 2.0f * vp.viewport.zw * clip.w;
    o.pos = clip;
    // Row 0 of the bitmap is its top, which is the quad's top.
    o.uv = float2(lerp(uv.x, uv.z, fx), lerp(uv.w, uv.y, fy));
    return o;
}

[shader("fragment")]
float4 fsmain(L2F v) : SV_Target {
    const float a = atlas.Sample(atlas_sampler, v.uv);
    return float4(lp.color.rgb, lp.color.a * a);
}
