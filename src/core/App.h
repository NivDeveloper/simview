#pragma once

#include "../platform/Device.h"
#include "../platform/Input.h"
#include "../scene/Scene.h"
#include "../ui/PlotState.h"
#include "../ui/Ui.h"
#include "../ui/View.h"
#include "Error.h"
#include "Owner.h"

#include <simview/App.h>

#include <list>
#include <memory>
#include <vector>

namespace sv {
namespace impl {

struct App {
    Platform platform;
    Input input;
    Stats stats;
    std::vector<PipelineEntry> pipelines;
    std::vector<WorldPipelineEntry> world_pipelines;
    // Every Sync a scene draws, flipped once at the top of each frame.
    // Owned here for the same reason pipelines are: a view's scene and
    // the main scene borrow ONE list, so a Sync drawn by both flips once.
    std::vector<SyncGate> gates;
    SceneState scene;
    // The world drawn into the WINDOW, when there is one. A world in
    // a panel lives on its View; this is the other arrangement, and
    // the one a 3D program wants by default.
    std::unique_ptr<WorldState> world;
    // The world the crosshair is on, or null in cursor style. ONE fact:
    // ui_pointer_style is its only writer, everything else reads it.
    WorldState *aimed = nullptr;
    // The world whose picture a panel found under the pointer this UI
    // frame: a fact for the arbitration, rewritten every frame.
    WorldState *under = nullptr;
    // Who the pointer and the keys belong to: ONE answer a frame, made by
    // arbitrate after the panels. Everything that used to ask reads it.
    Ownership own;
    // The world the primary press landed on, held to the release: the
    // gesture's memory (a stroke, a click), inside the owner's latch.
    WorldState *grabbed = nullptr;
    UiState ui;
    // A theme set from a panel callback is set MID-FRAME, where a
    // style change would resize controls already drawn, so it lands at
    // the top of the next frame.
    sv::Layout layout = sv::Layout::Cascade;
    Theme theme{};
    Theme pending{};
    bool theme_changed = false;
    std::list<View> views;
    std::list<PlotState> plots;
    std::list<PanelState> panels;
    // Creation order across BOTH: it is what staggers the windows of an
    // app that opens several, so none is hidden under another.
    int windows = 0;
};

} // namespace impl
} // namespace sv
