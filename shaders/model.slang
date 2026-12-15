// A model's mesh: indexed triangles pulled by index from storage, a
// glTF metal-roughness material, and, when the mesh is skinned, four
// joints a vertex blended from a palette the host samples each frame.
//
// No vertex input layout, as everywhere in this engine: the index
// buffer is a storage buffer too, and the draw is non-indexed over
// index_count vertices, so SV_VertexID names a corner, not a vertex.
//
// Skinning happens HERE, in the model's own space, before `model` moves
// the result into the world. A palette entry is the joint's model-space
// matrix times its inverse bind, so a mesh at rest under an identity
// palette draws exactly where its static positions say. The normal and
// the tangent are skinned with the same matrix and renormalized: exact
// for rigid and uniformly scaled joints, which is every rig this is for.
//
// One shader for every material. A material is a row of factors and
// switches in `materials`, and its five maps are bound whether it has
// them or not: a missing one is a white texel, which leaves the factor
// alone, as glTF defines it. Only the normal map needs its switch.
//
// The pipeline culls nothing. A single-sided material drops its back
// faces here, and a double-sided one turns their normal toward the eye,
// so the two need no pipelines of their own.
//
// Lighting is in linear light (pbr.slang) and the result is written
// with the sRGB curve, because the target is UNORM and holds display
// values like every other item's.
//
// Regenerate the committed bytecode with shaders/regen.sh — never edit
// it by hand.

#include "world_view.slang"
#include "pbr.slang"

// MUST MATCH src/world/ModelState.h, field for field and bit for bit.
static const uint kMask = 1u << 0;
static const uint kBlend = 1u << 1;
static const uint kDoubleSided = 1u << 2;
static const uint kNormalTex = 1u << 3;

static const uint kSkinned = 1u << 0;
static const uint kHighlighted = 1u << 1;
static const uint kMirrored = 1u << 2;

struct MaterialGpu {
    float4 base;
    float3 emissive;
    float cutoff;
    float metallic;
    float roughness;
    float normal_scale;
    float occlusion;
    uint flags;
    uint pad0, pad1, pad2;
};

struct ModelParams {
    column_major float4x4 model; // model space to world
    uint material;               // row in `materials`
    uint index_count;
    uint joint_base;             // this skin's first entry in the palette
    uint flags;
};

[[vk::binding(1, 0)]] StructuredBuffer<float> verts;    // twelve a vertex
[[vk::binding(2, 0)]] StructuredBuffer<uint> indices;   // three a triangle
[[vk::binding(3, 0)]] StructuredBuffer<uint> joints;    // four a vertex
[[vk::binding(4, 0)]] StructuredBuffer<float> weights;  // four a vertex
[[vk::binding(5, 0)]] StructuredBuffer<float> palette;  // sixteen a joint, column-major
[[vk::binding(6, 0)]] StructuredBuffer<MaterialGpu> materials;
[[vk::binding(7, 0)]] Texture2D<float4> base_tex;       // sRGB
[[vk::binding(8, 0)]] Texture2D<float4> mr_tex;         // G roughness, B metallic
[[vk::binding(9, 0)]] Texture2D<float4> normal_tex;
[[vk::binding(10, 0)]] Texture2D<float4> occlusion_tex; // R
[[vk::binding(11, 0)]] Texture2D<float4> emissive_tex;  // sRGB
[[vk::binding(12, 0)]] SamplerState smp;

[[vk::push_constant]] ConstantBuffer<ModelParams> mp;

float4x4 joint_matrix(uint j) {
    const uint b = (mp.joint_base + j) * 16u;
    // Column-major storage: each run of four is a column.
    return float4x4(
        palette[b + 0u], palette[b + 4u], palette[b + 8u], palette[b + 12u],
        palette[b + 1u], palette[b + 5u], palette[b + 9u], palette[b + 13u],
        palette[b + 2u], palette[b + 6u], palette[b + 10u], palette[b + 14u],
        palette[b + 3u], palette[b + 7u], palette[b + 11u], palette[b + 15u]);
}

struct S2F {
    float4 pos : SV_Position;
    float3 view_pos : TEXCOORD0; // view space, where the lights are
    float3 normal : TEXCOORD1;
    float4 tangent : TEXCOORD2;  // w: the bitangent's sign
    float2 uv : TEXCOORD3;
};

float3 to_view(float4 v) {
    return mul(vp.world_to_view, mul(mp.model, v)).xyz;
}

[shader("vertex")]
S2F vsmain(uint vI : SV_VertexID) {
    S2F o = (S2F)0;
    if (vI >= mp.index_count)
        return o;

    const uint i = indices[vI];
    const uint b = i * 12u;
    float4 p = float4(verts[b + 0u], verts[b + 1u], verts[b + 2u], 1.0f);
    float4 n = float4(verts[b + 3u], verts[b + 4u], verts[b + 5u], 0.0f);
    float4 t = float4(verts[b + 8u], verts[b + 9u], verts[b + 10u], 0.0f);
    o.uv = float2(verts[b + 6u], verts[b + 7u]);

    if ((mp.flags & kSkinned) != 0u) {
        const uint k = i * 4u;
        const float4x4 skin =
            joint_matrix(joints[k + 0u]) * weights[k + 0u] +
            joint_matrix(joints[k + 1u]) * weights[k + 1u] +
            joint_matrix(joints[k + 2u]) * weights[k + 2u] +
            joint_matrix(joints[k + 3u]) * weights[k + 3u];
        p = mul(skin, p);
        n = mul(skin, n);
        t = mul(skin, t);
    }

    const float4 world = mul(mp.model, p);
    o.pos = mul(vp.world_to_clip, world);
    o.view_pos = mul(vp.world_to_view, world).xyz;
    o.normal = to_view(n);

    // A mirroring transform turns a right-handed frame left-handed.
    const float sign = (mp.flags & kMirrored) != 0u ? -1.0f : 1.0f;
    o.tangent = float4(to_view(t), verts[b + 11u] * sign);
    return o;
}

float3 perturb(float3 n, float4 tangent, float2 uv, float scale) {
    float3 t = tangent.xyz - n * dot(n, tangent.xyz);
    if (dot(t, t) < 1e-12f)
        return n;
    t = normalize(t);
    const float3 b = cross(n, t) * (tangent.w < 0.0f ? -1.0f : 1.0f);

    float3 m = normal_tex.Sample(smp, uv).xyz * 2.0f - 1.0f;
    m.xy *= scale;
    return normalize(m.x * t + m.y * b + m.z * n);
}

[shader("fragment")]
float4 fsmain(S2F v, bool facing : SV_IsFrontFace) : SV_Target {
    const MaterialGpu m = materials[mp.material];

    float4 base = m.base * base_tex.Sample(smp, v.uv);
    if ((m.flags & kMask) != 0u && base.a < m.cutoff)
        discard;

    // glTF's front is counter-clockwise. The world's viewport is flipped
    // upside down, which reverses what SV_IsFrontFace reports, and a
    // mirroring transform reverses it again.
    const bool front = facing == ((mp.flags & kMirrored) != 0u);
    if (!front && (m.flags & kDoubleSided) == 0u)
        discard;

    float3 n = normalize(front ? v.normal : -v.normal);
    if ((m.flags & kNormalTex) != 0u)
        n = perturb(n, v.tangent, v.uv, m.normal_scale);

    const float4 mr = mr_tex.Sample(smp, v.uv);
    Surface s;
    s.albedo = base.rgb;
    s.roughness = m.roughness * mr.g;
    s.metallic = m.metallic * mr.b;
    s.occlusion = 1.0f + m.occlusion * (occlusion_tex.Sample(smp, v.uv).r - 1.0f);

    const float3 eye = vp.depth.z > 0.5f ? float3(0.0f, 0.0f, 1.0f)
                                         : normalize(-v.view_pos);
    float3 rgb = shade(s, n, eye) + m.emissive * emissive_tex.Sample(smp, v.uv).rgb;
    rgb = encode(rgb);
    if ((mp.flags & kHighlighted) != 0u)
        rgb = lerp(rgb, float3(1.0f, 1.0f, 1.0f), 0.25f);

    const float alpha = (m.flags & kBlend) != 0u ? base.a : 1.0f;
    return float4(rgb, alpha);
}
