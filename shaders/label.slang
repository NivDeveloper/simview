// Labels: N strings at N points over one atlas. SV_VertexID / 6 picks
// the label and % 6 the corner. Three placements:
//   0 screen    — faces the camera, sized in points, hung by a point
//                 offset; coverage in the atlas
//   1 billboard — faces the camera with a WORLD height, so it shrinks
//                 with distance; a distance field in the atlas
//   2 placard   — a fixed rectangle in the world, spanned by an up and
//                 a right vector; the same field, readable from behind
// A billboard and a placard take their anchor's depth in the pass that
// sorts them; a screen label its anchor's in the overlay.
//
// Regenerate the committed bytecode with shaders/regen.sh — never edit
// it by hand.

#include "world_view.slang"

// MUST MATCH src/world/Label.cpp's LabelParams, field for field.
struct LParams {
    float4 color;
    float2 offset;   // points from the anchor, +y up (screen)
    float density;   // atlas pixels per point (screen)
    uint count;
    float scale;     // framebuffer pixels per point
    uint place;      // 0 screen, 1 billboard, 2 placard
    float height;    // world units an em (billboard, placard)
    float px_per_em; // atlas pixels an em (billboard, placard)
    float4 right;    // xyz the placard's right; w the normal's x
    float4 up;       // xyz the placard's up; w the normal's y
    float range;     // the field's width across an edge, atlas pixels
    float atlas_w;   // the atlas's sides, pixels
    float atlas_h;
    float normal_z;
};

[[vk::binding(1, 0)]] StructuredBuffer<float> positions; // xyz per label
// Per label: (u0, v0, u1, v1) in the atlas, then (w, h, 0, 0) in
// atlas pixels.
[[vk::binding(2, 0)]] StructuredBuffer<float4> rects;
[[vk::binding(3, 0)]] Texture2D<float4> atlas;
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
    float fx = float(c & 1u);               // 0 left, 1 right
    const float fy = float((c >> 1u) & 1u); // 0 bottom, 1 top

    const float4 uv = rects[i * 2u];
    const float4 size = rects[i * 2u + 1u];
    const float3 p = float3(positions[i * 3u + 0u], positions[i * 3u + 1u],
                            positions[i * 3u + 2u]);

    if (lp.place == 0u) {
        // Atlas pixels to points, then points to the framebuffer.
        const float w = size.x / lp.density * lp.scale;
        const float h = size.y / lp.density * lp.scale;
        float4 clip = mul(vp.world_to_clip, float4(p, 1.0f));
        const float2 px = float2(lp.offset.x * lp.scale + (fx - 0.5f) * w,
                                 lp.offset.y * lp.scale + fy * h);
        clip.xy += px * 2.0f * vp.viewport.zw * clip.w;
        o.pos = clip;
    } else {
        // World units: the bitmap over its pixels an em, times the em.
        const float w = size.x / lp.px_per_em * lp.height;
        const float h = size.y / lp.px_per_em * lp.height;
        if (lp.place == 1u) {
            // View space, where facing the camera is axis-aligned.
            float4 v = mul(vp.world_to_view, float4(p, 1.0f));
            v.xy += float2((fx - 0.5f) * w, fy * h);
            o.pos = mul(vp.view_to_clip, v);
        } else {
            const float3 n = float3(lp.right.w, lp.up.w, lp.normal_z);
            // Seen from behind, the text is mirrored back to readable.
            if (dot(vp.camera_pos.xyz - p, n) < 0.0f)
                fx = 1.0f - fx;
            const float3 q = p + lp.right.xyz * ((float(c & 1u) - 0.5f) * w) +
                             lp.up.xyz * (fy * h);
            o.pos = mul(vp.world_to_clip, float4(q, 1.0f));
        }
    }
    // Row 0 of the bitmap is its top, which is the quad's top.
    o.uv = float2(lerp(uv.x, uv.z, fx), lerp(uv.w, uv.y, fy));
    return o;
}

float median3(float3 v) {
    return max(min(v.x, v.y), min(max(v.x, v.y), v.z));
}

[shader("fragment")]
float4 fsmain(L2F v) : SV_Target {
    const float4 t = atlas.Sample(atlas_sampler, v.uv);
    float a;
    if (lp.place == 0u) {
        a = t.r;
    } else {
        // The field's range in screen pixels at this sample, so the
        // edge is one pixel soft whatever the magnification.
        const float2 unit = float2(lp.range / lp.atlas_w, lp.range / lp.atlas_h);
        const float2 screen_px = 1.0f / fwidth(v.uv);
        const float px_range = max(0.5f * dot(unit, screen_px), 1.0f);
        const float sd = median3(t.rgb) - 0.5f;
        a = saturate(sd * px_range + 0.5f);
    }
    return float4(lp.color.rgb, lp.color.a * a);
}
