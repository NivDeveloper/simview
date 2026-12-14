// A character you can walk around: a skinned glTF model, its animation
// clips sampled on the host and skinned on the device, under a
// third-person controller.
//
//   W A S D (left stick)   move, relative to where the camera looks
//   Shift (L3) held        run
//   Space (X)              attack, when the file has a clip for it
//   drag / wheel           orbit and zoom around the character
//
// The panel picks which clip plays for each state, sets the speeds and
// the crossfade, and can loop any one clip on its own.
//
//   character <model.glb> [--shot out.bmp] [--frames N] [--state walk]
//
// --shot renders headless and writes one picture: N frames in (60 by
// default), in the named state, which is how a change is checked
// without a window.
#include <simview/simview.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

using i32 = std::int32_t;
using f32 = float;

enum class State : int {
    Idle = 0,
    Walk = 1,
    Run = 2,
    Attack = 3,
};

constexpr const char *kStateNames[] = {"idle", "walk", "run", "attack"};

// What each state plays, found by name in whatever the file calls its
// clips — the first that matches, or the first clip at all for the two
// a controller cannot do without.
i32 clip_for(const sv::Model &m, State s) {
    const std::vector<const char *> idle = {"idle", "survey", "stand",
                                            "breath"};
    const std::vector<const char *> walk = {"walk"};
    const std::vector<const char *> run = {"run", "sprint", "jog"};
    const std::vector<const char *> attack = {"attack", "slash", "swing",
                                              "punch"};

    const std::vector<const char *> *names = &idle;
    if (s == State::Walk)
        names = &walk;
    if (s == State::Run)
        names = &run;
    if (s == State::Attack)
        names = &attack;

    for (const char *n : *names) {
        i32 k = m.FindClip(n);
        if (k >= 0)
            return k;
    }

    return s == State::Attack ? -1 : 0;
}

struct Controller {
    f32 at[3] = {0.0f, 0.0f, 0.0f};
    f32 heading = 0.0f;
    f32 speed = 0.0f;
    State state = State::Idle;
    f32 attack_left = 0.0f;
};

struct Clock {
    i32 clip = -1;
    f32 t = 0.0f;
};

struct Settings {
    i32 clips[4] = {0, 0, 0, -1};
    f32 walk_speed = 1.4f; // m/s
    f32 run_speed = 4.0f;  // m/s
    f32 turn_rate = 10.0f; // how fast the heading catches the stick
    f32 fade = 0.2f;       // seconds of crossfade between states
    bool solo = false;     // loop one clip, controller off
    int solo_clip = 0;
};

f32 wrap_angle(f32 a) {
    while (a > 3.14159265f)
        a -= 6.2831853f;
    while (a < -3.14159265f)
        a += 6.2831853f;
    return a;
}

int main(int argc, char **argv) {
    if (argc < 2)
        return 2;

    const char *path = argv[1];
    const char *shot = nullptr;
    int frames = 60;
    State forced = State::Idle;
    bool force = false;
    for (int i = 2; i + 1 < argc; i += 2) {
        if (std::strcmp(argv[i], "--shot") == 0)
            shot = argv[i + 1];
        if (std::strcmp(argv[i], "--frames") == 0)
            frames = std::max(1, std::atoi(argv[i + 1]));
        if (std::strcmp(argv[i], "--state") == 0)
            for (int s = 0; s < 4; ++s)
                if (std::strcmp(argv[i + 1], kStateNames[s]) == 0) {
                    forced = State(s);
                    force = true;
                }
    }

    sv::App app({
        .title = "simview — character",
        .size = {1280, 800},
        .headless = shot != nullptr,
    });
    if (!app)
        return 1;

    auto world = app.World();
    world
        .Camera({
            .focus = {0.0f, 0.0f, 1.0f},
            .distance = 4.5f,
            .azimuth_deg = -60.0f,
            .elevation_deg = 15.0f,
        })
        .Light({
            .direction = {0.4f, -0.6f, 0.9f},
            .intensity = 0.85f,
        })
        .Ambient(0.35f, 0.36f, 0.40f);

    // Files arrive in any unit; this one stands 1.8 m tall regardless.
    auto model = world.Model(path, {.fit_height = 1.8f});
    if (!model)
        return 1;

    std::vector<const char *> names = model.ClipNames();

    Settings set;
    for (int s = 0; s < 4; ++s)
        set.clips[s] = clip_for(model, State(s));

    Controller ctl;
    Clock now, before;
    f32 fade_left = 0.0f;

    world.Follow(model);

    // Moving is a mode of its own, home from the start: it takes the
    // left stick from the camera's pan, so the stick walks instead.
    struct Steer {
        f32 x = 0.0f, y = 0.0f, run = 0.0f;
        bool attack = false;
    } steer;

    app.Mode({
                 .name = "play",
                 .enter = {sv::Ctl(sv::Key::N1)},
                 .home = true,
             })
        .Mute({"camera.slide"})
        .Axis2(
            {
                .id = "character.move",
                .label = "move",
                .controls = {sv::Axis2(sv::Key::A, sv::Key::D, sv::Key::S,
                                       sv::Key::W),
                             sv::Ctl(sv::Pad::LS)},
            },
            [&](f32 x, f32 y) {
                steer.x = x;
                steer.y = y;
            })
        .Axis(
            {
                .id = "character.run",
                .label = "run",
                .controls = {sv::Ctl(sv::Key::LeftShift), sv::Ctl(sv::Pad::L3)},
            },
            [&](f32 r) { steer.run = r; })
        .Bind(
            {
                .id = "character.attack",
                .label = "attack",
                .controls = {sv::Ctl(sv::Key::Space), sv::Ctl(sv::Pad::X)},
            },
            [&] { steer.attack = true; });

    // The panel: a clip for each state, the feel of the controller, and
    // a way to look at any one clip by itself.
    std::vector<const char *> choices = names;
    if (choices.empty())
        choices.push_back("(no clips)");

    int clip_idle = std::max(set.clips[0], 0);
    int clip_walk = std::max(set.clips[1], 0);
    int clip_run = std::max(set.clips[2], 0);
    int clip_attack = std::max(set.clips[3], 0);
    bool has_attack = set.clips[3] >= 0;

    app.Panel("character")
        .Value(
            "state", [&] { return f32(int(ctl.state)); }, "%.0f")
        .Value(
            "speed m/s", [&] { return ctl.speed; }, "%.2f")
        .Separator("clips")
        .Choice("idle", clip_idle, choices)
        .Choice("walk", clip_walk, choices)
        .Choice("run", clip_run, choices)
        .Checkbox("can attack", has_attack)
        .Choice("attack", clip_attack, choices)
        .Separator("feel")
        .Slider("walk speed", set.walk_speed, 0.2f, 4.0f)
        .Slider("run speed", set.run_speed, 1.0f, 10.0f)
        .Slider("turn rate", set.turn_rate, 1.0f, 30.0f)
        .Slider("crossfade s", set.fade, 0.0f, 1.0f)
        .Separator("preview")
        .Checkbox("loop one clip", set.solo)
        .Choice("clip", set.solo_clip, choices)
        .Help("W A S D to move, Shift to run, Space to attack. Drag to "
              "orbit, wheel to zoom. State: 0 idle, 1 walk, 2 run, 3 "
              "attack.");

    // Starting a state: its clip from the top, the old one kept to
    // fade out of.
    auto enter = [&](State s) {
        i32 clip = set.clips[int(s)];
        if (s == ctl.state && clip == now.clip)
            return;
        ctl.state = s;
        before = now;
        now = {clip, 0.0f};
        fade_left = before.clip >= 0 ? set.fade : 0.0f;
        if (s == State::Attack)
            ctl.attack_left = model.ClipDuration(clip);
    };
    enter(State::Idle);

    auto step = [&](f32 dt) {
        set.clips[0] = clip_idle;
        set.clips[1] = clip_walk;
        set.clips[2] = clip_run;
        set.clips[3] = has_attack ? clip_attack : -1;

        if (set.solo) {
            now.clip = set.solo_clip;
            now.t += dt;
            fade_left = 0.0f;
            model.Pose({.a = now.clip, .ta = now.t});
            steer = {};
            return;
        }

        // The stick in the camera's frame, flattened onto the ground.
        sv::CameraFrame f = world.Frame();
        f32 fx = f.forward[0], fy = f.forward[1];
        f32 fl = std::hypot(fx, fy);
        if (fl > 1e-4f) {
            fx /= fl;
            fy /= fl;
        }
        f32 rx = fy, ry = -fx; // right of forward, seen from above

        f32 mx = rx * steer.x + fx * steer.y;
        f32 my = ry * steer.x + fy * steer.y;
        f32 amount = std::min(1.0f, std::hypot(mx, my));
        bool running = steer.run > 0.5f;

        if (force) {
            amount =
                forced == State::Walk || forced == State::Run ? 1.0f : 0.0f;
            running = forced == State::Run;
            mx = 0.0f;
            my = amount;
            if (forced == State::Attack && ctl.state != State::Attack)
                steer.attack = true;
        }

        // An attack plays out whole; nothing else moves the character
        // until it does.
        if (ctl.state == State::Attack) {
            ctl.attack_left -= dt;
            ctl.speed = 0.0f;
            if (ctl.attack_left <= 0.0f)
                enter(State::Idle);
        } else if (steer.attack && set.clips[3] >= 0) {
            enter(State::Attack);
            ctl.speed = 0.0f;
        } else {
            State s = amount < 0.1f ? State::Idle
                      : running     ? State::Run
                                    : State::Walk;
            enter(s);

            ctl.speed = amount * (running ? set.run_speed : set.walk_speed);
            if (amount >= 0.1f) {
                // Heading zero faces +Y; the stick's direction is the
                // heading whose facing (-sin h, cos h) points along it.
                f32 want = std::atan2(-mx, my);
                f32 turn = wrap_angle(want - ctl.heading);
                ctl.heading = wrap_angle(
                    ctl.heading + turn * std::min(1.0f, set.turn_rate * dt));
            }
            ctl.at[0] += -std::sin(ctl.heading) * ctl.speed * dt;
            ctl.at[1] += std::cos(ctl.heading) * ctl.speed * dt;
        }
        steer = {};

        now.t += dt;
        before.t += dt;
        fade_left = std::max(0.0f, fade_left - dt);

        // Blending FROM the old clip TO the new: weight 1 is all new.
        f32 w = set.fade > 0.0f ? 1.0f - fade_left / set.fade : 1.0f;
        if (fade_left > 0.0f && before.clip >= 0)
            model.Pose({
                .a = before.clip,
                .ta = before.t,
                .b = now.clip,
                .tb = now.t,
                .blend = w,
            });
        else
            model.Pose({.a = now.clip, .ta = now.t});

        model.Place({
            .at = {ctl.at[0], ctl.at[1], ctl.at[2]},
            .heading = ctl.heading,
        });
    };

    if (shot) {
        for (int k = 0; k < frames; ++k) {
            step(1.0f / 60.0f);
            app.Step();
        }
        return app.Shot(shot) ? 0 : 1;
    }

    auto last = std::chrono::steady_clock::now();
    app.OnFrame([&] {
        auto t = std::chrono::steady_clock::now();
        f32 dt = std::min(std::chrono::duration<f32>(t - last).count(), 0.1f);
        last = t;
        step(dt);
    });
    app.Run();
    return 0;
}
