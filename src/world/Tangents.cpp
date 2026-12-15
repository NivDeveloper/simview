#include "Tangents.h"

#include <mikktspace.h>

#include <cstring>
#include <map>
#include <tuple>

namespace sv {
namespace impl {
namespace model {
namespace {

struct Corners {
    Prim *p;
    std::vector<f32> tangents; // four a corner
};

const f32 *vertex(const SMikkTSpaceContext *c, int face, int corner) {
    auto *k = static_cast<Corners *>(c->m_pUserData);
    u32 v = k->p->indices[idx(face) * 3 + idx(corner)];
    return &k->p->verts[idx(v) * kStride];
}

int face_count(const SMikkTSpaceContext *c) {
    return int(static_cast<Corners *>(c->m_pUserData)->p->indices.size() / 3);
}

int corner_count(const SMikkTSpaceContext *, int) { return 3; }

void position(const SMikkTSpaceContext *c, float out[], int face, int corner) {
    std::memcpy(out, vertex(c, face, corner), 3 * sizeof(f32));
}

void normal(const SMikkTSpaceContext *c, float out[], int face, int corner) {
    std::memcpy(out, vertex(c, face, corner) + 3, 3 * sizeof(f32));
}

void uv(const SMikkTSpaceContext *c, float out[], int face, int corner) {
    std::memcpy(out, vertex(c, face, corner) + 6, 2 * sizeof(f32));
}

void store(const SMikkTSpaceContext *c, const float t[], float sign, int face,
           int corner) {
    auto *k = static_cast<Corners *>(c->m_pUserData);
    f32 *out = &k->tangents[(idx(face) * 3 + idx(corner)) * 4];
    out[0] = t[0];
    out[1] = t[1];
    out[2] = t[2];
    out[3] = sign;
}

} // namespace

void make_tangents(Prim &p) {
    Corners k{
        .p = &p,
        .tangents = std::vector<f32>(p.indices.size() * 4, 0.0f),
    };

    SMikkTSpaceInterface api{};
    api.m_getNumFaces = face_count;
    api.m_getNumVerticesOfFace = corner_count;
    api.m_getPosition = position;
    api.m_getNormal = normal;
    api.m_getTexCoord = uv;
    api.m_setTSpaceBasic = store;

    SMikkTSpaceContext ctx{};
    ctx.m_pInterface = &api;
    ctx.m_pUserData = &k;
    if (!genTangSpaceDefault(&ctx))
        return;

    using Key = std::tuple<u32, f32, f32, f32, f32>;
    std::map<Key, u32> welded;
    std::vector<f32> verts;
    std::vector<u32> joints;
    std::vector<f32> weights;
    bool skinned = !p.joints.empty();

    for (idx c = 0; c < p.indices.size(); ++c) {
        u32 v = p.indices[c];
        const f32 *t = &k.tangents[c * 4];
        Key key{v, t[0], t[1], t[2], t[3]};

        auto [at, fresh] = welded.try_emplace(key, u32(verts.size() / kStride));
        if (fresh) {
            const f32 *src = &p.verts[idx(v) * kStride];
            verts.insert(verts.end(), src, src + 8);
            verts.insert(verts.end(), t, t + 4);
            if (skinned) {
                joints.insert(joints.end(), &p.joints[idx(v) * 4],
                              &p.joints[idx(v) * 4] + 4);
                weights.insert(weights.end(), &p.weights[idx(v) * 4],
                               &p.weights[idx(v) * 4] + 4);
            }
        }
        p.indices[c] = at->second;
    }

    p.verts = std::move(verts);
    p.joints = std::move(joints);
    p.weights = std::move(weights);
}

} // namespace model
} // namespace impl
} // namespace sv
