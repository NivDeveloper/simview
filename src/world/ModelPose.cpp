// A model's pose on the host: clips sampled into node locals, solved
// parents-first into globals, and those into the skinning palette.
#include "ModelState.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sv {
namespace impl {
namespace model {
namespace {

Mat4 mat_trs(const Local &l) {
    Mat4 m = mat_from_quat(l.r);
    for (int c = 0; c < 3; ++c) {
        f32 k = c == 0 ? l.s.x : c == 1 ? l.s.y : l.s.z;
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
        return normalize(Quat{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t,
                              a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
    f32 th = std::acos(d);
    f32 sa = std::sin((1.0f - t) * th) / std::sin(th);
    f32 sb = std::sin(t * th) / std::sin(th);
    return {a.w * sa + b.w * sb, a.x * sa + b.x * sb, a.y * sa + b.y * sb,
            a.z * sa + b.z * sb};
}

Vec3 lerp(Vec3 a, Vec3 b, f32 t) { return a + (b - a) * t; }

// One channel at time t, written into the node's local. glTF stores a
// quaternion x y z w; the engine's Quat is w first.
void sample(const Channel &ch, f32 t, Local &out) {
    idx n = ch.times.size();
    if (!n)
        return;

    idx comps = ch.path == Path::Rotation ? 4 : 3;
    idx stride = ch.interp == Interp::Cubic ? comps * 3 : comps;
    idx at = ch.interp == Interp::Cubic ? comps : 0; // past the in-tangent

    idx k0 = 0, k1 = 0;
    f32 u = 0.0f, dt = 0.0f;
    if (t <= ch.times.front()) {
        k0 = k1 = 0;
    } else if (t >= ch.times.back()) {
        k0 = k1 = n - 1;
    } else {
        k1 = idx(std::upper_bound(ch.times.begin(), ch.times.end(), t) -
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
        f32 u2 = u * u, u3 = u2 * u;
        f32 h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u;
        f32 h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
        for (idx c = 0; c < comps; ++c)
            v[c] = h00 * a[c] + h10 * dt * out_a[c] + h01 * b[c] +
                   h11 * dt * in_b[c];
    } else if (ch.path == Path::Rotation) {
        Quat q = slerp({a[3], a[0], a[1], a[2]}, {b[3], b[0], b[1], b[2]}, u);
        v[0] = q.x;
        v[1] = q.y;
        v[2] = q.z;
        v[3] = q.w;
    } else {
        for (idx c = 0; c < comps; ++c)
            v[c] = a[c] + (b[c] - a[c]) * u;
    }

    switch (ch.path) {
    case Path::Translation:
        out.t = {v[0], v[1], v[2]};
        break;
    case Path::Rotation:
        out.r = normalize(Quat{v[3], v[0], v[1], v[2]});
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
    f32 tw = wrap(t, c.duration);
    for (const Channel &ch : c.channels)
        if (ch.node >= 0 && ch.node < i32(out.size()))
            sample(ch, tw, out[ch.node]);
}

} // namespace

void pose(ModelState &ms, const ModelPose &p) {
    apply(ms, p.a, p.ta, ms.pose);

    f32 w = std::clamp(p.blend, 0.0f, 1.0f);
    if (p.b >= 0 && w > 0.0f) {
        apply(ms, p.b, p.tb, ms.other);
        for (idx k = 0; k < ms.pose.size(); ++k) {
            Local &a = ms.pose[k];
            const Local &b = ms.other[k];
            a.t = lerp(a.t, b.t, w);
            a.r = slerp(a.r, b.r, w);
            a.s = lerp(a.s, b.s, w);
        }
    }

    solve(ms);
}

void solve(ModelState &ms) {
    ms.global.resize(ms.nodes.size());
    for (i32 k : ms.order) {
        Mat4 local = mat_trs(ms.pose[k]);
        i32 p = ms.nodes[k].parent;
        ms.global[k] = p >= 0 ? ms.global[p] * local : local;
    }

    ms.palette.resize(idx(std::max(ms.joint_total, 1u)) * 16);
    for (const Skin &s : ms.skins)
        for (idx j = 0; j < s.joints.size(); ++j) {
            Mat4 m = ms.global[s.joints[j]] * s.inverse_bind[j];
            std::memcpy(&ms.palette[(s.base + j) * 16], m.m, sizeof m.m);
        }
    ms.palette_dirty = true;
}

// The rest pose's box in the base frame: skinned vertices through the
// rest palette, the rest on their nodes.
void rest_box(ModelState &ms) {
    Aabb box{};
    for (const Draw &d : ms.draws) {
        const Prim &p = ms.prims[d.prim];
        idx nv = p.verts.size() / kStride;
        for (idx i = 0; i < nv; ++i) {
            const f32 *f = &p.verts[i * kStride];
            Vec3 v{f[0], f[1], f[2]};

            Vec3 m{};
            if (d.skin >= 0) {
                const Skin &s = ms.skins[d.skin];
                for (int c = 0; c < 4; ++c) {
                    u32 j = p.joints[i * 4 + c];
                    f32 w = p.weights[i * 4 + c];
                    if (w <= 0.0f || j >= s.joints.size())
                        continue;
                    Mat4 jm;
                    std::memcpy(jm.m, &ms.palette[(s.base + j) * 16],
                                sizeof jm.m);
                    m += transform_point(jm, v) * w;
                }
            } else {
                m = transform_point(ms.global[d.node], v);
            }

            Vec3 b = transform_point(ms.base, m);
            aabb_add(box, b, b);
        }
    }
    ms.lo = box.lo;
    ms.hi = box.hi;
    ms.known = box.valid;
}

} // namespace model
} // namespace impl
} // namespace sv
