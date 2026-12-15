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
// the crossfade, and can loop any one clip on its own. A second panel
// lists the file's parts (the hat, the sword) and shows or hides each.
// A file with no clips or no skin stands still and is looked at.
//
//   character <model.glb>
//
// Three pieces, each knowing nothing of the others' insides: the
// bindings fill an Intent, the Controller turns an Intent into where
// the character is and what it is doing, and the Animator turns that
// into a pose, crossfading when the state changes.
#include <simview/simview.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <vector>

using i32 = std::int32_t;
using f32 = float;
using idx = std::size_t;

constexpr f32 kPi = 3.14159265f;

enum class State : int {
    Idle = 0,
    Walk = 1,
    Run = 2,
    Attack = 3,
};

// What the player asked for this frame. Filled by the bindings, read
// once by the controller, then cleared.
struct Intent {
    f32 x = 0.0f;
    f32 y = 0.0f;
    bool run = false;
    bool attack = false;
};

struct Tuning {
    f32 walk_speed = 1.4f; // m/s
    f32 run_speed = 4.0f;  // m/s
    f32 turn_rate = 10.0f; // how fast the heading catches the stick
};

f32 wrap_angle(f32 a) {
    while (a > kPi)
        a -= 2.0f * kPi;
    while (a < -kPi)
        a += 2.0f * kPi;
    return a;
}

struct Controller {
    f32 at[3] = {0.0f, 0.0f, 0.0f};
    f32 heading = 0.0f; // zero faces +Y
    f32 speed = 0.0f;
    State state = State::Idle;
    f32 attack_left = 0.0f;

    // The stick is read in the camera's frame, flattened onto the
    // ground, so "up" walks away from the camera wherever it orbits.
    // An attack plays out whole; nothing moves the character until it
    // does.
    State update(const Intent &in, const sv::CameraFrame &cam,
                 const Tuning &tune, f32 attack_length, f32 dt) {
        if (state == State::Attack) {
            speed = 0.0f;
            attack_left -= dt;
            return attack_left > 0.0f ? State::Attack : State::Idle;
        }

        if (in.attack && attack_length > 0.0f) {
            speed = 0.0f;
            attack_left = attack_length;
            return State::Attack;
        }

        f32 fx = cam.forward[0];
        f32 fy = cam.forward[1];
        f32 fl = std::hypot(fx, fy);
        if (fl > 1e-4f) {
            fx /= fl;
            fy /= fl;
        }

        f32 mx = fy * in.x + fx * in.y;
        f32 my = -fx * in.x + fy * in.y;
        f32 amount = std::min(1.0f, std::hypot(mx, my));
        if (amount < 0.1f) {
            speed = 0.0f;
            return State::Idle;
        }

        // The heading whose facing (-sin h, cos h) points along the
        // stick, approached at the turn rate rather than snapped to.
        f32 want = std::atan2(-mx, my);
        f32 turn = wrap_angle(want - heading);
        f32 step = std::min(1.0f, tune.turn_rate * dt);
        heading = wrap_angle(heading + turn * step);

        speed = amount * (in.run ? tune.run_speed : tune.walk_speed);
        at[0] -= std::sin(heading) * speed * dt;
        at[1] += std::cos(heading) * speed * dt;
        return in.run ? State::Run : State::Walk;
    }
};

struct Animator {
    i32 clip = -1;
    f32 t = 0.0f;
    i32 previous = -1;
    f32 previous_t = 0.0f;
    f32 fade = 0.2f; // seconds of crossfade between clips
    f32 fade_left = 0.0f;

    void play(i32 next) {
        if (next == clip)
            return;
        previous = clip;
        previous_t = t;
        clip = next;
        t = 0.0f;
        fade_left = previous >= 0 ? fade : 0.0f;
    }

    // Blending FROM the old clip TO the new: weight 1 is all new.
    sv::ModelPose advance(f32 dt) {
        t += dt;
        previous_t += dt;
        fade_left = std::max(0.0f, fade_left - dt);

        if (fade_left <= 0.0f || previous < 0) {
            return {
                .a = clip,
                .ta = t,
            };
        }

        return {
            .a = previous,
            .ta = previous_t,
            .b = clip,
            .tb = t,
            .blend = 1.0f - fade_left / fade,
        };
    }
};

// What each state plays, found by name in whatever the file calls its
// clips: the first that matches, else the first clip for the states a
// controller cannot do without, and nothing for an attack.
i32 clip_for(const sv::Model &m, State s) {
    std::vector<std::vector<const char *>> names = {
        {"idle", "survey", "stand", "breath"},
        {"walk"},
        {"run", "sprint", "jog"},
        {"attack", "slash", "swing", "punch"},
    };

    for (const char *n : names[int(s)]) {
        i32 k = m.FindClip(n);
        if (k >= 0)
            return k;
    }

    return s == State::Attack ? -1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 2)
        return 2;

    auto app = sv::App({
        .title = "simview — character",
        .size = {1280, 800},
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
    auto desc = sv::ModelDesc{
        .fit_height = 1.8f,
    };
    auto model = world.Model(argv[1], desc);
    if (!model)
        return 1;

    world.Follow(model);

    // The clip each state plays, as the panel's choices hold them.
    std::vector<const char *> choices = model.ClipNames();
    if (choices.empty())
        choices.push_back("(no clips)");

    int clips[4] = {};
    for (int s = 0; s < 4; ++s)
        clips[s] = std::max(clip_for(model, State(s)), 0);
    bool can_attack = clip_for(model, State::Attack) >= 0;

    Intent intent;
    Tuning tune;
    Controller ctl;
    Animator anim;
    bool solo = false;
    int solo_clip = 0;

    // Moving is a mode of its own, home from the start: it takes the
    // left stick from the camera's pan, so the stick walks instead.
    auto play = app.Mode({
        .name = "play",
        .enter = {sv::Ctl(sv::Key::N1)},
        .home = true,
    });

    play.Mute({"camera.slide"})
        .Axis2(
            {
                .id = "character.move",
                .label = "move",
                .controls = {sv::Axis2(sv::Key::A, sv::Key::D, sv::Key::S,
                                       sv::Key::W),
                             sv::Ctl(sv::Pad::LS)},
            },
            [&](f32 x, f32 y) {
                intent.x = x;
                intent.y = y;
            })
        .Axis(
            {
                .id = "character.run",
                .label = "run",
                .controls = {sv::Ctl(sv::Key::LeftShift), sv::Ctl(sv::Pad::L3)},
            },
            [&](f32 r) { intent.run = r > 0.5f; })
        .Bind(
            {
                .id = "character.attack",
                .label = "attack",
                .controls = {sv::Ctl(sv::Key::Space), sv::Ctl(sv::Pad::X)},
            },
            [&] { intent.attack = true; });

    app.Panel("character")
        .Value(
            "state", [&] { return f32(int(ctl.state)); }, "%.0f")
        .Value(
            "speed m/s", [&] { return ctl.speed; }, "%.2f")
        .Separator("clips")
        .Choice("idle", clips[0], choices)
        .Choice("walk", clips[1], choices)
        .Choice("run", clips[2], choices)
        .Checkbox("can attack", can_attack)
        .Choice("attack", clips[3], choices)
        .Separator("feel")
        .Slider("walk speed", tune.walk_speed, 0.2f, 4.0f)
        .Slider("run speed", tune.run_speed, 1.0f, 10.0f)
        .Slider("turn rate", tune.turn_rate, 1.0f, 30.0f)
        .Slider("crossfade s", anim.fade, 0.0f, 1.0f)
        .Separator("preview")
        .Checkbox("loop one clip", solo)
        .Choice("clip", solo_clip, choices)
        .Help("W A S D to move, Shift to run, Space to attack. Drag to "
              "orbit, wheel to zoom. State: 0 idle, 1 walk, 2 run, 3 "
              "attack.");

    // A deque, not a vector: a checkbox holds a bool &, which
    // std::vector<bool> cannot give out.
    auto shown = std::deque<bool>(idx(model.PartCount()), true);
    auto parts = app.Panel("parts");
    for (i32 k = 0; k < model.PartCount(); ++k)
        parts.Checkbox(model.PartName(k), shown[idx(k)]);

    auto last = std::chrono::steady_clock::now();
    app.OnFrame([&] {
        auto now = std::chrono::steady_clock::now();
        f32 dt = std::min(std::chrono::duration<f32>(now - last).count(), 0.1f);
        last = now;

        // Looping one clip holds the character still where it stands.
        if (!solo) {
            f32 attack = 0.0f;
            if (can_attack)
                attack = model.ClipDuration(clips[int(State::Attack)]);
            ctl.state = ctl.update(intent, world.Frame(), tune, attack, dt);
        }
        intent = {};

        anim.play(solo ? solo_clip : clips[int(ctl.state)]);
        model.Pose(anim.advance(dt));
        model.Place({
            .at = {ctl.at[0], ctl.at[1], ctl.at[2]},
            .heading = ctl.heading,
        });

        for (i32 k = 0; k < model.PartCount(); ++k)
            model.ShowPart(k, shown[idx(k)]);
    });

    app.Run();
    return 0;
}
