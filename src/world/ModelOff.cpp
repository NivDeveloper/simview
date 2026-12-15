// A build without SIMVIEW_MODELS: the same surface, and a load that says
// why it found nothing. Every other call on the empty handle does nothing.
#include "../core/Error.h"

#include <simview/World.h>

namespace sv {
namespace impl {

Model model_load(World, const char *, const ModelDesc &) {
    set_error("a model needs simview built with SIMVIEW_MODELS on");
    return {};
}

std::int32_t model_clip_count(Model) { return 0; }
const char *model_clip_name(Model, std::int32_t) { return ""; }
float model_clip_duration(Model, std::int32_t) { return 0.0f; }
std::int32_t model_find_clip(Model, const char *) { return -1; }
std::int32_t model_joint_count(Model) { return 0; }
std::int32_t model_part_count(Model) { return 0; }
const char *model_part_name(Model, std::int32_t) { return ""; }
bool model_show_part(Model, std::int32_t, bool) { return false; }
bool model_pose(Model, const ModelPose &) { return false; }
bool model_place(Model, const ModelPlace &) { return false; }
bool model_extent(Model, float[3], float[3]) { return false; }
void world_follow_model(World, Model) {}

} // namespace impl
} // namespace sv
