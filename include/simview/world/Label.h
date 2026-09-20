#pragma once

#include "../Types.h"
#include "../sync/Sync.h"
#include "Cloud.h"

#include <cstddef>
#include <span>

namespace sv {

enum class LabelPlace : int {
    Screen = 0,
    Billboard = 1,
    Placard = 2,
};

struct LabelDesc {
    float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float size = 16.0f;
    float offset[2] = {0.0f, 6.0f};
    LabelPlace place = LabelPlace::Screen;
    float height = 1.0f;
    float normal[3] = {0.0f, -1.0f, 0.0f};
    float up[3] = {0.0f, 0.0f, 1.0f};
};

namespace impl {

struct Labels {
    void *p = nullptr;
    explicit operator bool() const { return p != nullptr; }
};

Labels labels_create(World, const char *const *texts, std::size_t count,
                     const LabelDesc &);
Labels labels_from_host(World, HostSource, const char *const *texts,
                        std::size_t count, const LabelDesc &);
bool labels_update(Labels, const float *xyz, std::size_t count);
World labels_world(Labels);

}

class Labels {
  public:
    Labels() = default;
    explicit Labels(impl::Labels l) : l_(l) {}

    explicit operator bool() const { return bool(l_); }
    impl::Labels Raw() const { return l_; }

    bool Update(std::span<const float> xyz) {
        return impl::labels_update(l_, xyz.data(), xyz.size() / 3);
    }

  private:
    impl::Labels l_;
};

}
