// A shape can be turned, and a mode can hold the camera still. Asked of
// the picture: a rounded cube seen face-on is as wide as its side, and
// turned 45 degrees about the view's up it shows an edge and grows
// wider — by less than a sharp cube would, since its edges are round.
// And of the camera: a mode that mutes the camera's actions leaves a
// drag, a wheel and a stick doing nothing to it, and the axes an app
// moves things by are the camera's own.
#include "harness/Harness.h"
#include "harness/Input.h"
#include "probe/Probe.h"

#include <simview/simview.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

// The widest run of lit pixels on row y: the shape's width there.
unsigned width_on(const Bmp &img, unsigned y) {
    unsigned x0 = img.w, x1 = 0;
    for (unsigned x = 0; x < img.w; ++x)
        if (lit(img, x, y, 60)) {
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
        }
    return x1 > x0 ? x1 - x0 : 0u;
}

} // namespace

int main() {
    harness::begin();
    using namespace sv;

    App app({.size = {800, 600}, .headless = true});
    if (!app)
        return check::skip("turn", LastError());

    auto w = app.World({.grid = false, .axes = false, .controls = false});
    REQUIRE(bool(w));
    w.Camera({.focus = {0.0f, 0.0f, 0.0f},
              .distance = 5.0f,
              .azimuth_deg = 0.0f,
              .elevation_deg = 0.0f});
    auto cube = w.Cloud({.color = {1.0f, 1.0f, 1.0f, 1.0f},
                         .radius = 0.6f,
                         .shape = CloudShape::RoundedCube});
    REQUIRE(bool(cube));
    const float at[3] = {0.0f, 0.0f, 0.0f};
    CHECK(cube.Update(at));

    // Face-on: as wide as a side, 1.2 units at 5 away.
    for (int f = 0; f < 2; ++f)
        app.Step();
    Bmp face;
    REQUIRE(harness::shot(app, "turn_face", face));
    const unsigned w0 = width_on(face, 300);

    // Turned 45 degrees about the world's up, which is the view's up
    // here: an edge towards the camera, a wider silhouette.
    const float s = std::sin(0.3926991f), c = std::cos(0.3926991f);
    const float turn[4] = {c, 0.0f, 0.0f, s};
    CHECK(cube.UpdateTurns(turn));
    for (int f = 0; f < 2; ++f)
        app.Step();
    Bmp edge;
    REQUIRE(harness::shot(app, "turn_edge", edge));
    const unsigned w1 = width_on(edge, 300);
    std::printf("  a rounded cube: %u px face-on, %u px turned 45 degrees "
                "(%.2f of it; a sharp cube would be 1.41)\n",
                w0, w1, double(w1) / double(w0));
    CHECK_GT(w0, 100u);
    CHECK_GT(double(w1), 1.15 * double(w0));
    CHECK_LT(double(w1), 1.41 * double(w0));

    // A billboard faces the camera by definition: turning one is refused.
    auto flat = w.Cloud({.shape = CloudShape::Billboard});
    CHECK(!flat.UpdateTurns(turn));

    // ── a mode that holds the camera still ───────────────────────────
    auto still = app.Mode({.name = "still", .enter = {Ctl(Key::N4)}});
    still.Mute({"camera.turn", "camera.slide", "camera.depth"})
        .Axis2({.id = "thing.move",
                .label = "move",
                .controls = {Axis2(Key::A, Key::D, Key::S, Key::W)}},
               [](float, float) {});
    still.Mute({"no.such.action"});
    CHECK(std::string(LastError()).find("no action is named") !=
          std::string::npos);
    app.Modes().Enter("still");
    probe::CameraState before{};
    REQUIRE(probe::camera_of(app.Raw(), nullptr, &before));
    input::drag(app, 300.0f, 300.0f, 500.0f, 350.0f);
    input::drag(app, 300.0f, 300.0f, 500.0f, 350.0f, input::Right);
    input::wheel(app, 400.0f, 300.0f, 3.0f);
    probe::CameraState after{};
    REQUIRE(probe::camera_of(app.Raw(), nullptr, &after));
    CHECK_LT(input::turned(before, after), 1e-3f);
    CHECK_LT(input::moved(before, after), 1e-5f);
    CHECK_LT(std::fabs(before.distance - after.distance), 1e-5f);
    // The strip lists the mode's own controls, and no muted camera.
    {
        char line[512];
        probe::world_legend(app.Raw(), nullptr, line, sizeof line);
        std::printf("  the legend under a still mode: %s\n", line);
        CHECK(std::strstr(line, "W A S D move") != nullptr);
        CHECK(std::strstr(line, "orbit") == nullptr);
        CHECK(std::strstr(line, "zoom") == nullptr);
    }
    // Out of it, the same drag turns the camera again.
    app.Modes().Exit();
    input::drag(app, 300.0f, 300.0f, 500.0f, 350.0f);
    REQUIRE(probe::camera_of(app.Raw(), nullptr, &after));
    CHECK_GT(input::turned(before, after), 5.0f);

    // The camera's axes, as an app moves things by them.
    w.Camera({.focus = {0.0f, 0.0f, 0.0f},
              .distance = 5.0f,
              .azimuth_deg = 0.0f,
              .elevation_deg = 0.0f});
    const CameraFrame fr = w.Frame();
    REQUIRE(probe::camera_of(app.Raw(), nullptr, &before));
    for (int k = 0; k < 3; ++k) {
        CHECK_LT(std::fabs(fr.forward[k] - before.forward[k]), 1e-5f);
        CHECK_LT(std::fabs(fr.up[k] - before.up[k]), 1e-5f);
        CHECK_LT(std::fabs(fr.eye[k] - (before.focus[k] -
                                        before.forward[k] * before.distance)),
                 1e-4f);
    }

    return check::summary("turn");
}
