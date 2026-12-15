#pragma once

#include "Items.h"

#include "../core/Math.h"
#include <simview/World.h>

#include <cstdint>
#include <string>
#include <vector>

namespace sv {
namespace impl {
namespace model {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using f32 = float;
using idx = std::size_t;

// px py pz  nx ny nz  u v  tx ty tz tw, where tw is glTF's bitangent sign.
inline constexpr idx kStride = 12;

struct Node {
    i32 parent = -1;
    Vec3 t{};
    Quat r{};
    Vec3 s{1.0f, 1.0f, 1.0f};
    i32 mesh = -1;
    std::string name;
};

struct Local {
    Vec3 t{};
    Quat r{};
    Vec3 s{1.0f, 1.0f, 1.0f};
};

enum class Path : u8 { Translation, Rotation, Scale };
enum class Interp : u8 { Step, Linear, Cubic };

struct Channel {
    i32 node = -1;
    Path path = Path::Translation;
    Interp interp = Interp::Linear;
    std::vector<f32> times;
    std::vector<f32> values; // 3 or 4 a key; three of those a key when cubic
};

struct Clip {
    std::string name;
    f32 duration = 0.0f;
    std::vector<Channel> channels;
};

struct Skin {
    std::vector<i32> joints;
    std::vector<Mat4> inverse_bind;
    u32 base = 0; // first palette entry
};

enum class Alpha : u8 { Opaque, Mask, Blend };

// glTF's metal-roughness material, field for field. A map is an image
// index, -1 when the material has none.
struct Material {
    f32 base[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    f32 emissive[3] = {0.0f, 0.0f, 0.0f};
    f32 metallic = 1.0f;
    f32 roughness = 1.0f;
    f32 normal_scale = 1.0f;
    f32 occlusion = 1.0f;
    f32 cutoff = 0.5f;
    Alpha alpha = Alpha::Opaque;
    bool double_sided = false;

    i32 base_tex = -1;
    i32 mr_tex = -1;
    i32 normal_tex = -1;
    i32 occlusion_tex = -1;
    i32 emissive_tex = -1;
};

// Colour space is the slot's, not the file's: one image read as both a
// base colour and a roughness map is uploaded once each way.
struct Image {
    i32 w = 0, h = 0;
    std::vector<u8> rgba;
    bool wants_srgb = false;
    bool wants_linear = false;
    nvrhi::TextureHandle srgb, linear;
};

struct Prim {
    std::vector<f32> verts; // kStride floats a vertex
    std::vector<u32> indices;
    std::vector<u32> joints; // four a vertex, empty when not skinned
    std::vector<f32> weights;
    i32 material = -1;
    Vec3 centre{}; // of its bounding box, where a blended draw sorts
    nvrhi::BufferHandle vbuf, ibuf, jbuf, wbuf;
};

// What a caller shows and hides: a node that carries a mesh.
struct Part {
    std::string name;
    bool shown = true;
};

// One draw: a primitive under the node that places it.
struct Draw {
    i32 node = -1;
    i32 prim = -1;
    i32 skin = -1;
    i32 part = -1;
    nvrhi::BindingSetHandle bset;
};

// MUST MATCH model.slang's MaterialGpu and ModelParams, field for field.
enum : u32 {
    kMask = 1u << 0,
    kBlend = 1u << 1,
    kDoubleSided = 1u << 2,
    kNormalTex = 1u << 3,
};

enum : u32 {
    kSkinned = 1u << 0,
    kHighlighted = 1u << 1,
    kMirrored = 1u << 2,
};

struct MaterialGpu {
    f32 base[4];
    f32 emissive[3];
    f32 cutoff;
    f32 metallic;
    f32 roughness;
    f32 normal_scale;
    f32 occlusion;
    u32 flags;
    u32 pad[3];
};
static_assert(sizeof(MaterialGpu) == 64);

struct ModelParams {
    f32 model[16];
    u32 material;
    u32 index_count;
    u32 joint_base;
    u32 flags;
};
static_assert(sizeof(ModelParams) == 80);

struct ModelState {
    std::vector<Node> nodes;
    std::vector<i32> order; // parents before children
    std::vector<Prim> prims;
    std::vector<std::vector<i32>> meshes; // prim indices a mesh
    std::vector<Part> parts;
    std::vector<Draw> draws;
    std::vector<Skin> skins;
    std::vector<Clip> clips;
    std::vector<Material> materials;
    std::vector<Image> images;
    u32 joint_total = 0;

    std::vector<Local> rest, pose, other;
    std::vector<Mat4> global;
    std::vector<f32> palette; // sixteen a joint
    bool palette_dirty = true;

    Mat4 base{};  // y_up turn and scale
    Mat4 place{}; // the caller's placement
    Vec3 at{};
    Vec3 lo{}, hi{}; // rest box in the base frame
    bool known = false;

    bool uploaded = false;
    nvrhi::BufferHandle palette_buf, material_buf;
    nvrhi::TextureHandle white;
    nvrhi::SamplerHandle sampler;
};

// ModelLoad.cpp: the file, read whole into a state at rest.
bool read_model(const char *path, ModelState &ms);

// ModelPose.cpp: clips to locals, locals to globals and the palette.
void pose(ModelState &ms, const ModelPose &p);
void solve(ModelState &ms);
void rest_box(ModelState &ms);

} // namespace model
} // namespace impl
} // namespace sv
