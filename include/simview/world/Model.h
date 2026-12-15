#pragma once

#include "Cloud.h"

#include <cstdint>
#include <vector>

namespace sv {

struct ModelDesc {
    float scale = 1.0f;
    bool y_up = true;
    float fit_height = 0.0f;
};

struct ModelPlace {
    float at[3] = {0.0f, 0.0f, 0.0f};
    float heading = 0.0f;
};

struct ModelPose {
    std::int32_t a = -1;
    float ta = 0.0f;
    std::int32_t b = -1;
    float tb = 0.0f;
    float blend = 0.0f;
};

namespace impl {

struct Model {
    void *p = nullptr;
    explicit operator bool() const { return p != nullptr; }
};

Model model_load(World, const char *path, const ModelDesc &);
std::int32_t model_clip_count(Model);
const char *model_clip_name(Model, std::int32_t clip);
float model_clip_duration(Model, std::int32_t clip);
std::int32_t model_find_clip(Model, const char *part);
std::int32_t model_joint_count(Model);
std::int32_t model_part_count(Model);
const char *model_part_name(Model, std::int32_t part);
bool model_show_part(Model, std::int32_t part, bool shown);
bool model_pose(Model, const ModelPose &);
bool model_place(Model, const ModelPlace &);
bool model_extent(Model, float lo[3], float hi[3]);

}

class Model {
  public:
    Model() = default;
    explicit Model(impl::Model m) : m_(m) {}

    explicit operator bool() const { return bool(m_); }
    impl::Model Raw() const { return m_; }

    std::int32_t ClipCount() const { return impl::model_clip_count(m_); }

    const char *ClipName(std::int32_t clip) const {
        return impl::model_clip_name(m_, clip);
    }

    float ClipDuration(std::int32_t clip) const {
        return impl::model_clip_duration(m_, clip);
    }

    std::vector<const char *> ClipNames() const {
        std::vector<const char *> out;
        for (std::int32_t k = 0; k < ClipCount(); ++k)
            out.push_back(ClipName(k));
        return out;
    }

    std::int32_t FindClip(const char *part) const {
        return impl::model_find_clip(m_, part);
    }

    std::int32_t JointCount() const { return impl::model_joint_count(m_); }

    std::int32_t PartCount() const { return impl::model_part_count(m_); }

    const char *PartName(std::int32_t part) const {
        return impl::model_part_name(m_, part);
    }

    Model &ShowPart(std::int32_t part, bool shown) {
        impl::model_show_part(m_, part, shown);
        return *this;
    }

    Model &Pose(const ModelPose &p) {
        impl::model_pose(m_, p);
        return *this;
    }

    Model &Place(const ModelPlace &p) {
        impl::model_place(m_, p);
        return *this;
    }

    bool Extent(float lo[3], float hi[3]) const {
        return impl::model_extent(m_, lo, hi);
    }

  private:
    impl::Model m_;
};

}
