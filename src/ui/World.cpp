#include "../world/World.h"
#include "../core/App.h"
#include "Icons.h"
#include "Ui.h"

#include <simview/World.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace sv {

namespace {

constexpr float kFlyPerSecond = 1.0f; // orbit distances, before the multiplier
constexpr float kFlyShift = 4.0f;
constexpr float kFlyWheel = 0.25f; // e-folds of speed per wheel notch
constexpr float kPadTurn = 500.0f; // pixels a second at full deflection
constexpr float kPadDolly = 10.0f; // wheel notches a second at full pull
constexpr float kPadSpeed = 4.0f;  // wheel notches a second on the D-pad

const impl::ActionValue &val(impl::App *a, const char *id) {
    static const impl::ActionValue none;
    const impl::ActionRow *r = impl::effective_row(a->input.table, id);
    return r ? r->value : none;
}

} // namespace

// The camera's handlers: a delta is pixels a drag moved, a rate a stick
// at so many pixels a second. In orbit the turn pivots on the focus and
// the slide pans; in flight it pivots on the eye and the slide walks.
void world_camera_act(impl::App *a, impl::WorldState &w, float dt) {
    const impl::ActionValue &turn = val(a, "camera.turn");
    const impl::ActionValue &slide = val(a, "camera.slide");
    const impl::ActionValue &depth = val(a, "camera.depth");
    const float tx = turn.x + turn.rx * kPadTurn * dt;
    const float ty = turn.y + turn.ry * kPadTurn * dt;

    // Home is the way back from anywhere, a flight included.
    if (val(a, "camera.home").pressed) {
        w.followed = nullptr;
        impl::app_camera_mode(a, CameraMode::Orbit);
        impl::world_camera(impl::World{&w}, w.home);
        return;
    }

    if (a->input.camera == CameraMode::Orbit) {
        if (tx != 0.0f || ty != 0.0f)
            w.camera.orbit(tx, ty);
        // A stick pushes the camera the way it leans; a drag carries
        // the scene with the pointer. Opposite signs, one pan.
        const float sx = slide.x - slide.rx * kPadTurn * dt;
        const float sy = slide.y - slide.ry * kPadTurn * dt;
        if (sx != 0.0f || sy != 0.0f) {
            w.followed = nullptr; // the reader took the focus back
            w.camera.pan(sx, sy);
        }
        const float dz = depth.x + depth.rx * kPadDolly * dt;
        if (dz != 0.0f)
            w.camera.dolly(dz);
        return;
    }

    const impl::ActionValue &fast = val(a, "camera.fast");
    const impl::ActionValue &speed = val(a, "camera.speed");
    const float notches = speed.x + speed.rx * kPadSpeed * dt;
    if (notches != 0.0f)
        w.fly_speed = std::clamp(w.fly_speed * std::exp(notches * kFlyWheel),
                                 0.05f, 20.0f);
    const float v = kFlyPerSecond * w.camera.distance() * w.fly_speed *
                    (fast.down ? kFlyShift : 1.0f) * dt;
    const float right = slide.rx, ahead = -slide.ry, up = depth.rx;
    if (right != 0.0f || ahead != 0.0f || up != 0.0f)
        w.camera.move(right * v, up * v, ahead * v);
    if (tx != 0.0f || ty != 0.0f)
        w.camera.turn(tx, ty);
}

// A 3D scene has no chrome to put a panel in, so its controls sit ON
// the picture and must cost it almost nothing.

constexpr float kDeg = 3.14159265f / 180.0f;

// A preset keeps the focus and the distance the caller composed and
// turns the camera only — a "front view" that also jumped the zoom
// would be a different scene, not a different angle.
void world_look(impl::WorldState &w, float az_deg, float el_deg) {
    w.camera.look(az_deg * kDeg, el_deg * kDeg);
}

// DATA, so the menu is a loop and a check applies the same table.
// Home is not in it: an opening view is not an angle.
constexpr Preset kViews[] = {{"front", -90.0f, 0.0f},
                             {"side", 0.0f, 0.0f},
                             {"top", -90.0f, 89.0f},
                             {"corner", -45.0f, 30.0f}};

const Preset *world_presets(std::size_t *count) {
    if (count)
        *count = sizeof kViews / sizeof kViews[0];
    return kViews;
}

void world_menu(impl::App *a, impl::WorldState &w) {
    ImGui::SeparatorText("view");
    // Home is not a preset: it is whatever the caller composed, and no
    // angle in a table can stand for that.
    if (ImGui::Selectable("home"))
        world_camera(impl::World{&w}, w.home);
    for (const Preset &v : kViews)
        if (ImGui::Selectable(v.name))
            world_look(w, v.az, v.el);

    ImGui::SeparatorText("projection");
    const bool ortho = w.camera.orthographic();
    if (impl::icon_button(Icon::Perspective, "persp", "perspective", !ortho))
        w.camera.set_mode(impl::Projection::Perspective);
    ImGui::SameLine();
    if (impl::icon_button(Icon::Orthographic, "ortho", "orthographic", ortho))
        w.camera.set_mode(impl::Projection::Orthographic);

    if (w.grid || w.axes) {
        ImGui::SeparatorText("show");
        if (w.grid)
            ImGui::Checkbox("grid", &w.grid->visible);
        if (w.axes)
            ImGui::Checkbox("axes", &w.axes->visible);
    }

    // An entry names its key beside it, from the row that binds it.
    const auto entry = [&](const char *name, const char *id) {
        std::string s = name;
        if (const impl::ActionRow *r =
                impl::effective_row(a->input.table, id)) {
            const std::vector<Binding> &bs =
                impl::effective(*r, Device::Keyboard);
            if (!bs.empty())
                s += "  (" + chip_text(chip_for(bs[0], nullptr, false)) + ")";
        }
        return s;
    };

    // A mode is offered only where the app made one.
    if (!a->input.modes.empty()) {
        ImGui::SeparatorText("mode");
        const char *active = impl::app_active_mode(a);
        if (ImGui::Selectable("none", active == nullptr))
            impl::app_enter_mode(a, nullptr);
        for (const auto &m : a->input.modes) {
            const std::string id = "mode." + m->name;
            const bool on = active && m->name == active;
            if (ImGui::Selectable(entry(m->name.c_str(), id.c_str()).c_str(),
                                  on))
                impl::app_enter_mode(a, on ? nullptr : m->name.c_str());
        }
    }

    ImGui::SeparatorText("navigate");
    const bool fly = a->input.camera == CameraMode::Fly;
    if (ImGui::Selectable(entry(fly ? "orbit" : "fly", "mode.camera").c_str()))
        impl::app_camera_mode(a, fly ? CameraMode::Orbit : CameraMode::Fly);
    const bool cross = a->input.style == PointerStyle::Crosshair;
    if (ImGui::Selectable(
            entry(cross ? "cursor" : "crosshair", "mode.pointer").c_str()))
        impl::app_pointer_style(a, cross ? PointerStyle::Cursor
                                         : PointerStyle::Crosshair);
    if (ImGui::Selectable(entry("settings", "settings").c_str()))
        a->ui.settings_open = !a->ui.settings_open;
}

// The legend in the three places a reader looks for it: the tools, what
// the hand does here and now, and the app's own actions; a row shows
// its first binding left alive, for the hand in use.
Legend world_legend_parts(impl::App *a) {
    Legend out;
    std::vector<Chip> chips;
    const impl::Input &in = a->input;
    const impl::ActionTable &t = in.table;
    const Device hand = in.last == Device::Pad && in.pad.present
                            ? Device::Pad
                            : Device::Keyboard;
    const auto chip = [&](const impl::ActionRow &r, const char *label,
                          bool lit) {
        const std::vector<Binding> &bs = impl::effective(r, hand);
        const std::uint32_t alive =
            hand == Device::Pad ? r.alive_pad : r.alive_km;
        for (std::size_t i = 0; i < bs.size(); ++i)
            if (alive & (1u << i)) {
                chips.push_back(chip_for(bs[i], label, lit));
                return;
            }
    };
    const auto row = [&](const char *id) { return impl::effective_row(t, id); };

    // The tools: every mode, the one in hand lit. A mode with no binding
    // on this hand is still a tool, so it is listed by name alone.
    for (std::size_t i = 0; i < in.modes.size(); ++i) {
        const std::string id = "mode." + in.modes[i]->name;
        const bool lit = int(i) == in.active_mode;
        const std::size_t before = chips.size();
        if (const impl::ActionRow *r = row(id.c_str()))
            chip(*r, in.modes[i]->name.c_str(), lit);
        if (chips.size() == before) {
            Chip c;
            c.label = in.modes[i]->name;
            c.lit = lit;
            chips.push_back(c);
        }
        out.tool_modes.push_back(int(i));
    }
    out.tools = std::exchange(chips, {});

    // The app's own actions, then the flight and the page with every
    // control on it. The crosshair toggle is rarely wanted from the
    // cursor; it is in the view menu, and listed as the way out below.
    const int base = t.find_context("base");
    for (const impl::ActionRow &r : t.rows)
        if (r.context == base && !r.label.empty() && r.id != "settings" &&
            r.id.rfind("mode.", 0) != 0 && row(r.id.c_str()) == &r)
            chip(r, r.label.c_str(), false);
    bool camera = bool(a->world);
    for (const impl::View &v : a->views)
        camera = camera || bool(v.world);
    if (const impl::ActionRow *r = row("mode.camera"); r && camera)
        chip(*r, r->label.c_str(), false);
    if (const impl::ActionRow *r = row("settings"))
        chip(*r, "all controls", false);
    out.actions = std::exchange(chips, {});

    // What the hand does here: a mode's stroke first, then the camera,
    // then the way out. A pick and a double-click are not listed — they
    // are what a click is everywhere, and the page names them.
    const char *mode = impl::app_active_mode(a);
    const bool orbit = in.camera == CameraMode::Orbit;
    const bool aimed = in.style == PointerStyle::Crosshair;
    const char *ids[] = {"pointer.drag", "pointer.depth",
                         "camera.turn",  "camera.slide",
                         "camera.depth", "camera.fast",
                         "camera.speed", "camera.home",
                         "mode.exit",    aimed ? "mode.pointer" : ""};
    const char *home = in.home_mode >= 0
                           ? in.modes[std::size_t(in.home_mode)]->name.c_str()
                           : nullptr;
    // The tool's own controls first: they are what it is for.
    if (in.active_mode >= 0) {
        const int ctx = in.modes[std::size_t(in.active_mode)]->context;
        for (const impl::ActionRow &r : t.rows)
            if (r.context == ctx && !r.label.empty() && r.enabled &&
                row(r.id.c_str()) == &r)
                chip(r, r.label.c_str(), false);
    }
    for (const char *id : ids) {
        const impl::ActionRow *r = row(id);
        if (!r || !r->enabled)
            continue;
        const char *label = r->label.c_str();
        if (r->id == "pointer.drag")
            label = mode ? mode : "";
        else if (r->id == "camera.turn" && orbit)
            label = "orbit";
        else if (r->id == "camera.slide" && orbit)
            label = "pan";
        else if (r->id == "mode.exit" && home)
            label = home; // leaving a tool is going back to it
        chip(*r, label, false);
    }
    out.hints = std::move(chips);
    return out;
}

// The same, as one text a check reads: tools and actions, then a row
// of what the hand does.
std::vector<Chip> world_legend(impl::App *a, impl::WorldState &) {
    Legend l = world_legend_parts(a);
    std::vector<Chip> all = l.tools;
    all.insert(all.end(), l.actions.begin(), l.actions.end());
    all.push_back(Chip{});
    all.insert(all.end(), l.hints.begin(), l.hints.end());
    return all;
}

// The crosshair itself: a dot at the centre of the aimed picture,
// haloed so it reads on any scene.
void world_reticle(impl::App *a, impl::WorldState &w) {
    if (a->aimed != &w || w.rect[2] <= 0.0f)
        return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 c(w.rect[0] + w.rect[2] * 0.5f, w.rect[1] + w.rect[3] * 0.5f);
    dl->AddCircleFilled(c, 4.0f, ImGui::GetColorU32(ImGuiCol_WindowBg, 0.7f));
    dl->AddCircleFilled(c, 2.5f, ImGui::GetColorU32(ImGuiCol_Text, 0.9f));
}

// The armed tool, named where the hand is: beside the cursor over the
// picture, under the reticle when aimed. Home needs no tag.
void tool_tag(impl::App *a, impl::WorldState &w) {
    const impl::Input &in = a->input;
    if (in.active_mode < 0 || in.active_mode == in.home_mode)
        return;
    ImVec2 at;
    if (a->aimed == &w) {
        at = ImVec2(w.rect[0] + w.rect[2] * 0.5f + 10.0f,
                    w.rect[1] + w.rect[3] * 0.5f + 10.0f);
    } else {
        // Over this picture and owned by it: the overlay draws before
        // this frame's answer, so it reads the last one.
        const ImVec2 m = ImGui::GetIO().MousePos;
        const bool inside = m.x >= w.rect[0] && m.y >= w.rect[1] &&
                            m.x < w.rect[0] + w.rect[2] &&
                            m.y < w.rect[1] + w.rect[3];
        const bool owned =
            a->own.pointer == impl::Owner::World && a->own.world == &w;
        if (a->aimed || !inside || !owned)
            return;
        at = ImVec2(m.x + 16.0f, m.y + 18.0f);
    }
    const char *name = in.modes[std::size_t(in.active_mode)]->name.c_str();
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 size = ImGui::CalcTextSize(name);
    const float pad = 4.0f;
    dl->AddRectFilled(ImVec2(at.x - pad, at.y - 2.0f),
                      ImVec2(at.x + size.x + pad, at.y + size.y + 2.0f),
                      ImGui::GetColorU32(ImGuiCol_WindowBg, 0.85f),
                      ImGui::GetStyle().FrameRounding);
    dl->AddText(at, ImGui::GetColorU32(ImGuiCol_CheckMark), name);
}

// Drawn at `at`, which is the top-left of the picture. The caller owns
// the window; this only knows where the corner is.
void world_controls(impl::App *a, impl::WorldState &w, ImVec2 at) {
    world_reticle(a, w);
    tool_tag(a, w);
    if (!w.controls)
        return;
    const ImVec2 keep = ImGui::GetCursorScreenPos();
    const float pad = ImGui::GetStyle().WindowPadding.x;
    ImGui::SetCursorScreenPos(ImVec2(at.x + pad, at.y + pad));
    ImGui::PushID(&w);
    // Under a crosshair there is no pointer to press a button with: the
    // bar IS the control.
    if (a->aimed != &w) {
        if (impl::icon_button(Icon::Cube, "view", "camera and what is drawn"))
            ImGui::OpenPopup("##world_menu");
        if (ImGui::BeginPopup("##world_menu")) {
            world_menu(a, w);
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, ImGui::GetFontSize());
    }
    ImGui::BeginGroup();
    impl::draw_chips(world_legend(a, w));
    ImGui::EndGroup();
    ImGui::PopID();
    // ImGui warns about a cursor moved with nothing following.
    ImGui::SetCursorScreenPos(keep);
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

namespace {

// One chip a line, for a column.
std::vector<Chip> column(const std::vector<Chip> &chips) {
    std::vector<Chip> out;
    for (const Chip &c : chips) {
        if (!out.empty())
            out.push_back(Chip{});
        out.push_back(c);
    }
    return out;
}

} // namespace

// The legend where each part is looked for: tools top-left, what the
// hand does bottom centre, the app's actions top-right; with no world,
// no strip, but the app's own keys still (docs/input.md).
void ui_world_overlay(impl::App *a) {
    if (!a)
        return;
    impl::WorldState *wp = a->world.get();
    if (wp) {
        world_reticle(a, *wp);
        tool_tag(a, *wp);
        if (!wp->controls)
            return;
    }
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad = style.WindowPadding.x;
    const int flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_AlwaysAutoResize;
    Legend legend = world_legend_parts(a);
    if (!wp)
        legend.hints.clear();
    if (!wp && legend.tools.empty() && legend.actions.size() <= 1)
        return; // nothing of the app's own to list
    const bool aimed = wp && a->aimed == wp;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushID(a);

    // The view menu: under the crosshair there is no pointer to press it.
    float tools_x = vp->WorkPos.x + pad;
    if (wp && !aimed) {
        impl::WorldState &w = *wp;
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("##world_controls", nullptr, flags)) {
            if (impl::icon_button(Icon::Cube, "view",
                                  "camera and what is drawn"))
                ImGui::OpenPopup("##world_menu");
            if (ImGui::BeginPopup("##world_menu")) {
                world_menu(a, w);
                ImGui::EndPopup();
            }
            tools_x = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x;
        }
        ImGui::End();
    }

    // The tool palette, drawn where the pointer passes through so it
    // never clips while it sizes itself; then, over the very rects it
    // drew this frame, one invisible button a tool: pressed as its key.
    std::vector<ImVec4> hits;
    if (!legend.tools.empty()) {
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("##world_tools", nullptr,
                         (flags & ~ImGuiWindowFlags_AlwaysAutoResize) |
                             ImGuiWindowFlags_NoInputs)) {
            ImGui::SetCursorScreenPos(
                ImVec2(tools_x, ImGui::GetCursorScreenPos().y));
            for (std::size_t i = 0; i < legend.tools.size(); ++i) {
                if (i)
                    ImGui::SameLine(0.0f, ImGui::GetFontSize() * 0.9f);
                ImGui::BeginGroup();
                impl::draw_chips({legend.tools[i]});
                ImGui::EndGroup();
                const ImVec2 lo = ImGui::GetItemRectMin();
                const ImVec2 hi = ImGui::GetItemRectMax();
                hits.push_back(ImVec4(lo.x, lo.y, hi.x, hi.y));
            }
        }
        ImGui::End();
    }
    if (!aimed && !hits.empty()) {
        const ImVec2 lo(hits.front().x, hits.front().y);
        const ImVec2 hi(hits.back().z, hits.back().w);
        ImGui::SetNextWindowPos(lo);
        ImGui::SetNextWindowSize(ImVec2(hi.x - lo.x, hi.y - lo.y));
        ImGui::SetNextWindowBgAlpha(0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        if (ImGui::Begin("##world_tools_hit", nullptr,
                         (flags & ~ImGuiWindowFlags_AlwaysAutoResize) |
                             ImGuiWindowFlags_NoScrollbar)) {
            for (std::size_t i = 0; i < hits.size(); ++i) {
                const ImVec4 r = hits[i];
                ImGui::SetCursorScreenPos(ImVec2(r.x, r.y));
                ImGui::PushID(int(i));
                if (ImGui::InvisibleButton("tool",
                                           ImVec2(r.z - r.x, r.w - r.y))) {
                    const int m = legend.tool_modes[i];
                    impl::app_enter_mode(
                        a, a->input.modes[std::size_t(m)]->name.c_str());
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::PopID();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }

    // What the hand does, where the eye is: centred at the bottom, on a
    // plate, so it reads over any scene. A change lights the plate's
    // edge and fades, so a new mode is noticed without being read.
    std::string said;
    for (const Chip &c : legend.hints)
        said += chip_text(c) + "|";
    impl::UiState &ui = a->ui;
    if (said != ui.hints_said) {
        ui.hints_flash = ui.hints_said.empty() ? 0.0f : 1.0f;
        ui.hints_said = said;
    }
    const float flash = ui.hints_flash;
    ui.hints_flash =
        std::max(0.0f, ui.hints_flash - ImGui::GetIO().DeltaTime / 0.9f);
    // Fixed, never auto-sized: words that just changed must not clip
    // for the frame an auto-sized window takes to catch up.
    if (!legend.hints.empty()) {
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("##world_hints", nullptr,
                         (flags & ~ImGuiWindowFlags_AlwaysAutoResize) |
                             ImGuiWindowFlags_NoInputs)) {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->ChannelsSplit(2);
            dl->ChannelsSetCurrent(1);
            // Drawn at the corner, measured, then its vertices slid to
            // the bottom centre: exact on the frame the words change.
            const int first = dl->VtxBuffer.Size;
            ImGui::BeginGroup();
            impl::draw_chips(legend.hints, true);
            ImGui::EndGroup();
            ImVec2 lo = ImGui::GetItemRectMin();
            ImVec2 hi = ImGui::GetItemRectMax();
            const ImVec2 to(
                vp->WorkPos.x + (vp->WorkSize.x - (hi.x - lo.x)) * 0.5f,
                vp->WorkPos.y + vp->WorkSize.y - pad * 1.8f - (hi.y - lo.y));
            ImGui::ShadeVertsTransformPos(dl, first, dl->VtxBuffer.Size, lo,
                                          1.0f, 0.0f, to);
            hi = ImVec2(hi.x + to.x - lo.x, hi.y + to.y - lo.y);
            lo = to;
            dl->ChannelsSetCurrent(0);
            // A plate a shade off the scene's own ground, so it reads as
            // a surface; its rim goes to the accent when the words change.
            const ImVec4 plate = style.Colors[ImGuiCol_PopupBg];
            const ImVec4 rim = style.Colors[ImGuiCol_Border];
            const ImVec4 edge = style.Colors[ImGuiCol_CheckMark];
            const auto mix = [&](float t) {
                return ImVec4(rim.x + (edge.x - rim.x) * t,
                              rim.y + (edge.y - rim.y) * t,
                              rim.z + (edge.z - rim.z) * t, 0.7f + 0.3f * t);
            };
            const ImVec2 m(pad * 1.2f, pad * 0.6f);
            const ImVec2 p0(lo.x - m.x, lo.y - m.y), p1(hi.x + m.x, hi.y + m.y);
            const float round = style.FrameRounding * 2.0f + 2.0f;
            dl->AddRectFilled(
                p0, p1,
                ImGui::GetColorU32(ImVec4(plate.x, plate.y, plate.z, 0.9f)),
                round);
            dl->AddRect(p0, p1, ImGui::GetColorU32(mix(flash)), round, 0,
                        1.0f + flash);
            dl->ChannelsMerge();
        }
        ImGui::End();
    }

    // The app's own actions, one a line, top-right and quiet; fixed like
    // the strip and slid to the right edge once measured.
    if (!legend.actions.empty()) {
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::SetNextWindowBgAlpha(0.0f);
        if (ImGui::Begin("##world_actions", nullptr,
                         (flags & ~ImGuiWindowFlags_AlwaysAutoResize) |
                             ImGuiWindowFlags_NoInputs)) {
            const float right = ImGui::GetCursorScreenPos().x +
                                ImGui::GetContentRegionAvail().x;
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const int first = dl->VtxBuffer.Size;
            ImGui::BeginGroup();
            impl::draw_chips(column(legend.actions));
            ImGui::EndGroup();
            const ImVec2 lo = ImGui::GetItemRectMin();
            const float dx = std::max(0.0f, right - ImGui::GetItemRectMax().x);
            ImGui::ShadeVertsTransformPos(dl, first, dl->VtxBuffer.Size, lo,
                                          1.0f, 0.0f, ImVec2(lo.x + dx, lo.y));
        }
        ImGui::End();
    }

    ImGui::PopID();
    ImGui::PopStyleVar();
}

namespace impl {

// No title means the world IS the window; a titled one is a panel.
// They differ in nothing but the framebuffer.
World world_create(App *a, const WorldDesc &d) {
    if (!a)
        return {};
    if (!d.title || !*d.title) {
        if (a->world)
            return set_error("this app already has a world in its window — "
                             "a second one would draw over the first; give "
                             "it a title and it becomes a panel instead"),
                   World{};
        if (a->platform.win) {
            // The window's framebuffers are built with a depth image
            // from now on. Requested before the first rebuild, and the
            // chain is rebuilt here so the very next frame has one.
            a->platform.sc.want_depth = true;
            if (!swapchain_rebuild(a->platform.sc, a->platform.ndev))
                return World{};
        }
        a->world = std::make_unique<WorldState>();
        a->world->gpu = a->scene.gpu;
        a->world->stats = &a->stats;
        a->world->pipelines = &a->world_pipelines;
        a->world->gates = &a->gates;
        a->world->camera.look(-0.7853981634f, 0.5235987756f);
        a->world->samples = a->platform.vk.samples;
        a->world->controls = d.controls;
        if (d.grid)
            world_add_grid(*a->world);
        if (d.axes)
            world_add_axes(*a->world);
        return World{a->world.get()};
    }
    if (title_taken(a, d.title))
        return set_error(std::string("\"") + d.title +
                         "\" is already the title of a plot, panel or "
                         "view, and two windows of one name draw into "
                         "each other"),
               World{};

    View &v = a->views.emplace_back();
    v.title = d.title;
    v.app = a;
    // A world tests depth, so its target carries an attachment a 2D
    // view never asks for. Set before the first resize: the framebuffer
    // is built from it.
    v.target.want_depth = true;
    v.world = std::make_unique<WorldState>();
    v.world->gpu = a->scene.gpu;
    v.world->stats = &a->stats;
    v.world->pipelines = &a->world_pipelines;
    v.world->gates = &a->gates;
    v.world->camera.look(-0.7853981634f, 0.5235987756f);
    v.world->samples = a->platform.vk.samples;
    v.world->controls = d.controls;
    if (d.grid)
        world_add_grid(*v.world);
    if (d.axes)
        world_add_axes(*v.world);
    a->ui.cbs.push_front(
        {[](void *u) { view_draw(*static_cast<View *>(u)); }, &v});
    return World{v.world.get()};
}

void world_camera(World w, const CameraDesc &d) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return;
    constexpr float kDeg = 3.14159265f / 180.0f;
    ws->camera.frame({d.focus[0], d.focus[1], d.focus[2]},
                     d.distance > 0.0f ? d.distance : 5.0f);
    ws->camera.look(d.azimuth_deg * kDeg, d.elevation_deg * kDeg);
    ws->camera.set_fov(d.fov_deg * kDeg);
    ws->camera.set_mode(d.projection == sv::Projection::Orthographic
                            ? impl::Projection::Orthographic
                            : impl::Projection::Perspective);
    // Remembered whole, because "home" is the view the caller composed
    // and every preset is a departure from it.
    ws->home = d;
    ws->followed = nullptr;
}

void world_on_pick(World w, void (*fn)(const Pick &, void *), void *user,
                   void (*free)(void *)) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws) {
        if (free)
            free(user);
        return;
    }
    ws->picks.push_back({fn, user, free});
}

void world_follow(World w, Cloud c, std::int32_t index) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return;
    WorldItem *it = static_cast<WorldItem *>(c.p);
    if (!it || index < 0) {
        ws->followed = nullptr;
        return;
    }
    if (it->owner != ws)
        return set_error("a world follows only its own items — this pick "
                         "came from another world");
    ws->followed = it;
    ws->follow_index = std::uint32_t(index);
}

bool world_light(World w, const LightDesc &d) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws)
        return false;
    if (ws->lights.size() >= 4)
        return set_error("a world takes at most four lights — the set is "
                         "fixed so every shader's lighting is one loop with "
                         "no branch on which lights exist"),
               false;
    WorldState::Light l;
    l.direction =
        normalize(Vec3{d.direction[0], d.direction[1], d.direction[2]});
    if (length(l.direction) <= 0.0f)
        return set_error("a light needs a direction that is not the zero "
                         "vector — it names where the light comes FROM"),
               false;
    for (int k = 0; k < 3; ++k)
        l.color[k] = d.color[k];
    l.intensity = d.intensity;
    ws->lights.push_back(l);
    return true;
}

void world_ambient(World w, const float rgb[3]) {
    if (WorldState *ws = static_cast<WorldState *>(w.p))
        for (int k = 0; k < 3; ++k)
            ws->ambient[k] = rgb[k];
}

bool world_frame(World w, CameraFrame *out) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws || !out)
        return false;
    const Vec3 e = ws->camera.position(), f = ws->camera.forward(),
               u = ws->camera.up(), r = normalize(cross(f, u));
    const Vec3 all[4] = {e, r, u, f};
    float *dst[4] = {out->eye, out->right, out->up, out->forward};
    for (int k = 0; k < 4; ++k) {
        dst[k][0] = all[k].x;
        dst[k][1] = all[k].y;
        dst[k][2] = all[k].z;
    }
    return true;
}

// A Publish stamps itself with the compute device's submitted ticket;
// a source with no Sync makes the frame wait for everything.
void world_track(World w, SyncGate g) {
    WorldState *ws = static_cast<WorldState *>(w.p);
    if (!ws || !ws->gates || !g)
        return;
    if (ws->gpu.gdev)
        sync_gate_set_stamper(
            g,
            +[](void *u) {
                return static_cast<gpud::Device *>(u)->submitted().value;
            },
            ws->gpu.gdev);
    for (SyncGate have : *ws->gates)
        if (have.p == g.p)
            return;
    sync_gate_retain(g);
    ws->gates->push_back(g);
}

void world_untracked_pull(World w) {
    if (WorldState *ws = static_cast<WorldState *>(w.p))
        ++ws->untracked_pulls;
}

} // namespace impl
} // namespace sv
