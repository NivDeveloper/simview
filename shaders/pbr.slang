// glTF's metal-roughness BRDF, lit by the world's own lights and ambient.
//
// Units follow lit_by in world_view.slang: a white Lambert surface facing
// a light of intensity 1 returns 1, so a light is the same light on a
// model as on everything else. Diffuse is albedo, not albedo / pi, and
// the specular lobe carries the pi that drops out of the diffuse.
//
// No environment map: the world's ambient colour is the sky, half of it
// the ground, blended by the normal's (or the reflection's) up. The
// specular half of it is scaled by Karis' analytic fit to the split-sum
// BRDF, which is the usual stand-in until a real environment exists.
//
// Included by model.slang after world_view.slang; it reads `vp`.

static const float kPi = 3.14159265f;

struct Surface {
    float3 albedo;
    float metallic;
    float roughness;
    float occlusion;
};

float ggx(float n_h, float a2) {
    const float d = n_h * n_h * (a2 - 1.0f) + 1.0f;
    return a2 / (kPi * d * d);
}

// Height-correlated Smith visibility, the 1 / (4 n.l n.v) folded in.
float smith(float n_v, float n_l, float a2) {
    const float gv = n_l * sqrt(n_v * n_v * (1.0f - a2) + a2);
    const float gl = n_v * sqrt(n_l * n_l * (1.0f - a2) + a2);
    return 0.5f / max(gv + gl, 1e-5f);
}

float3 schlick(float3 f0, float v_h) {
    return f0 + (1.0f - f0) * pow(1.0f - v_h, 5.0f);
}

float2 env_brdf(float roughness, float n_v) {
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float4 r = roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28f * n_v)) * r.x + r.y;
    return float2(-1.04f, 1.04f) * a004 + r.zw;
}

float3 sky(float3 dir, float3 up) {
    return vp.ambient.rgb * (0.75f + 0.25f * dot(dir, up));
}

// n and v are view space, unit, v toward the eye.
float3 shade(Surface s, float3 n, float3 v) {
    const float rough = clamp(s.roughness, 0.045f, 1.0f);
    const float a2 = rough * rough * rough * rough;
    const float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), s.albedo, s.metallic);
    const float3 diffuse = s.albedo * (1.0f - s.metallic);
    const float n_v = max(dot(n, v), 1e-4f);

    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const uint count = uint(vp.ambient.w);
    for (uint i = 0u; i < count; ++i) {
        const float3 l = vp.light_dir[i].xyz;
        const float n_l = saturate(dot(n, l));
        if (n_l <= 0.0f)
            continue;

        const float3 h = normalize(l + v);
        const float3 f = schlick(f0, saturate(dot(v, h)));
        const float3 spec = f * ggx(saturate(dot(n, h)), a2) * smith(n_v, n_l, a2);
        const float3 lobe = diffuse * (1.0f - f) + kPi * spec;
        sum += lobe * vp.light_rgb[i].rgb * (vp.light_dir[i].w * n_l);
    }

    const float3 up = normalize(mul(vp.world_to_view, float4(0.0f, 0.0f, 1.0f, 0.0f)).xyz);
    const float2 ab = env_brdf(rough, n_v);
    const float3 r = reflect(-v, n);
    sum += diffuse * sky(n, up) * s.occlusion;
    sum += (f0 * ab.x + ab.y) * sky(r, up) * s.occlusion;
    return sum;
}

// Clamped, then the sRGB curve: the target is UNORM and holds what every
// other item writes, which is display values.
float3 encode(float3 c) {
    c = saturate(c);
    const float3 lo = c * 12.92f;
    const float3 hi = 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
    return select(c <= 0.0031308f, lo, hi);
}
