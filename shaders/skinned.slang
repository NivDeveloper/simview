// A model's mesh: indexed triangles pulled by index from storage, a
// base colour from a factor times one texture, and — when the mesh is
// skinned — four joints a vertex blended from a palette the host
// samples each frame.
//
// No vertex input layout, as everywhere in this engine: the index
// buffer is a storage buffer too, and the draw is non-indexed over
// index_count vertices, so SV_VertexID names a corner, not a vertex.
//
// Skinning happens HERE, in the model's own space, before `model` moves
// the result into the world. A palette entry is the joint's model-space
// matrix times its inverse bind, so a mesh at rest under an identity
// palette draws exactly where its static positions say.
//
// The normal is skinned with the same matrix and renormalized. Exact
// only for rigid and uniformly scaled joints, which is every rig this
// is for; a joint scaled unevenly would want the inverse transpose.
//
// Regenerate the committed bytecode with shaders/regen.sh — never edit
// it by hand.

#include "world_view.slang"

// MUST MATCH src/world/Model.cpp's SkinParams, field for field.
struct SParams {
    column_major float4x4 model; // model space to world
    float4 color;                // base colour factor
    uint skinned;                // 1 when joints, weights and palette are bound
    uint textured;               // 1 when the base colour texture is real
    uint index_count;
    uint highlight;              // 1 when hovered or followed
    uint joint_base;             // this skin's first entry in the palette
    uint pad0, pad1, pad2;
};

[[vk::binding(1, 0)]] StructuredBuffer<float> verts;    // px py pz nx ny nz u v
[[vk::binding(2, 0)]] StructuredBuffer<uint> indices;   // three a triangle
[[vk::binding(3, 0)]] StructuredBuffer<uint> joints;    // four a vertex
[[vk::binding(4, 0)]] StructuredBuffer<float> weights;  // four a vertex
[[vk::binding(5, 0)]] StructuredBuffer<float> palette;  // sixteen a joint, column-major
[[vk::binding(6, 0)]] Texture2D<float4> base_tex;
[[vk::binding(7, 0)]] SamplerState base_smp;

[[vk::push_constant]] ConstantBuffer<SParams> sp;

float4x4 joint_matrix(uint j) {
    const uint b = (sp.joint_base + j) * 16u;
    // Column-major storage: each run of four is a column.
    return float4x4(
        palette[b + 0u], palette[b + 4u], palette[b + 8u], palette[b + 12u],
        palette[b + 1u], palette[b + 5u], palette[b + 9u], palette[b + 13u],
        palette[b + 2u], palette[b + 6u], palette[b + 10u], palette[b + 14u],
        palette[b + 3u], palette[b + 7u], palette[b + 11u], palette[b + 15u]);
}

struct S2F {
    float4 pos : SV_Position;
    float3 normal : TEXCOORD0; // view space, where the lights are
    float2 uv : TEXCOORD1;
};

[shader("vertex")]
S2F vsmain(uint vI : SV_VertexID) {
    S2F o;
    if (vI >= sp.index_count) {
        o.pos = float4(0.0f, 0.0f, 0.0f, 0.0f);
        o.normal = float3(0.0f, 0.0f, 1.0f);
        o.uv = float2(0.0f, 0.0f);
        return o;
    }

    const uint i = indices[vI];
    const uint b = i * 8u;
    float4 p = float4(verts[b + 0u], verts[b + 1u], verts[b + 2u], 1.0f);
    float4 n = float4(verts[b + 3u], verts[b + 4u], verts[b + 5u], 0.0f);
    o.uv = float2(verts[b + 6u], verts[b + 7u]);

    if (sp.skinned != 0u) {
        const uint k = i * 4u;
        const float4x4 skin =
            joint_matrix(joints[k + 0u]) * weights[k + 0u] +
            joint_matrix(joints[k + 1u]) * weights[k + 1u] +
            joint_matrix(joints[k + 2u]) * weights[k + 2u] +
            joint_matrix(joints[k + 3u]) * weights[k + 3u];
        p = mul(skin, p);
        n = mul(skin, n);
    }

    const float4 world = mul(sp.model, p);
    o.pos = mul(vp.world_to_clip, world);
    o.normal = mul(vp.world_to_view, mul(sp.model, n)).xyz;
    return o;
}

[shader("fragment")]
float4 fsmain(S2F v) : SV_Target {
    float4 c = sp.color;
    if (sp.textured != 0u)
        c *= base_tex.Sample(base_smp, v.uv);
    float3 rgb = c.rgb * lit_by(normalize(v.normal));
    if (sp.highlight != 0u)
        rgb = lerp(rgb, float3(1.0f, 1.0f, 1.0f), 0.25f);
    return float4(rgb, 1.0f);
}
