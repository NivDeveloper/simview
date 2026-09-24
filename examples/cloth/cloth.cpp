// A cloth hung by its top edge: position-based dynamics on a grid of
// springs, every spring family a stencil over the grid, with a rounded
// cube in front of it. The cut tool cuts where the pointer drags; the
// drag tool carries the cube skewered on the pointer's ray; the move
// tool holds the camera still and puts the cube on the sticks; a spring
// stretched past its limit tears.
//
// Four tools on 1 2 3 4 (X, Y and D-pad left on a pad): view, cut, drag,
// move. Under the first three the left button is the tool, right-drag
// orbits, Shift+drag or middle-drag pans and the wheel zooms. Under move
// WASD (left stick) moves, Q E (triggers) push and pull, the arrows
// (right stick) turn, Z X (bumpers) roll, T (A) squares it up. Esc (B)
// goes back to view; F frames, H goes home, Tab flies; Space (Start)
// pauses, R restarts, M mends, B hides the cube, F1 rebinds any of it.
#include <simview/simview.h>

#include <Tensor/Gen.h>
#include <Tensor/Math.h>
#include <Tensor/Tensor.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

using namespace tensor;
using namespace tensor::math;
using tensor::indices::clamp, tensor::indices::zero;
using tensor::indices::i, tensor::indices::j, tensor::indices::n;
using tensor::indices::operator""_c;

using f32 = float;
using idx = size_t;
using u32 = std::uint32_t;

constexpr idx N = 100;            // particles per side
constexpr f32 L = 1.6f;           // side, metres
constexpr f32 h = L / f32(N - 1); // a structural spring's rest length
constexpr f32 hd = h * 1.41421356f, hb = 2.0f * h; // shear and bend
constexpr f32 z0 = 0.15f; // the bottom edge's height at rest
// The cube: a half-side, and its edges rounded by a share of it — the
// same share the engine's RoundedCube mesh is made with.
constexpr f32 cube_h = 0.25f;
constexpr f32 cube_rr = 0.35f * cube_h;
constexpr f32 cube_start[3] = {0.0f, -0.35f, 0.8f}; // the camera's side

// A turn, as (w, x, y, z): what the cube's orientation and the move
// tool's rotations are made of.
using Quat = std::array<f32, 4>;

Quat qmul(const Quat &a, const Quat &b) {
    return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
            a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
            a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
            a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}

Quat qaxis(const f32 axis[3], f32 radians) {
    const f32 s = std::sin(radians * 0.5f);
    return {std::cos(radians * 0.5f), axis[0] * s, axis[1] * s, axis[2] * s};
}

Quat qnorm(Quat q) {
    const f32 n =
        std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (f32 &v : q)
        v /= n;
    return q;
}

// Where q turns the unit axis `k`: a column of its rotation matrix.
std::array<f32, 3> qaxis_of(const Quat &q, int k) {
    const f32 w = q[0], x = q[1], y = q[2], z = q[3];
    const std::array<std::array<f32, 3>, 3> m = {{
        {1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y)},
        {2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x)},
        {2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)},
    }};
    return m[std::size_t(k)];
}

// The solver: a 1/60 s tick in substeps of two averaged Jacobi pulls,
// over-relaxed. The pulls propagate one spring a pass, so a longer chain
// needs more substeps to hold: eight at N = 40 keeps a hanging cloth
// within a tenth at 1 ms a tick, twenty at N = 100 at 15 ms.
constexpr f32 kDt = 1.0f / 60.0f, kDamping = 0.02f, kRelax = 1.5f;
constexpr f32 kBend = 0.25f; // the bend springs' weight
constexpr int kIterations = 2;
constexpr int kSubsteps = std::max(8, int(N) / 5);
constexpr f32 kRamp = 1.0f; // seconds over which gravity comes on

using Vecs = Tensor<f32, N, N, 3>; // (column, row, xyz)
using Grid = Tensor<f32, N, N>;

// Six spring families, a mask each: spring (c, r) reaches the particle
// one family step away, and holds while its mask is 1.
struct Springs {
    Grid right, up, diag_a, diag_b, bend_r, bend_u;
};

struct Reach {
    int dc, dr;
};
constexpr Reach kReach[6] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}, {2, 0}, {0, 2}};

Grid &family(Springs &s, int f) {
    Grid *m[6] = {&s.right, &s.up, &s.diag_a, &s.diag_b, &s.bend_r, &s.bend_u};
    return *m[f];
}

struct State {
    Vecs x, xo; // now, and a step ago
    Springs s;
    f32 t = 0.0f; // since the start
    f32 cube[3] = {cube_start[0], cube_start[1], cube_start[2]};
    Quat cube_q = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct Params {
    f32 gravity = 9.81f;
    f32 tear = 1.6f; // a spring past this many rest lengths is gone
    int pin = 0;     // 0 the top edge, 1 its two corners
    bool cube = true;
    f32 cube_at[3] = {cube_start[0], cube_start[1], cube_start[2]};
    Quat cube_q = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct Cut {
    int family, c, r;
};

// What the two threads share, under one lock: the panel's settings and
// the pointer's cuts.
struct Shared {
    std::mutex lock;
    Params params;
    std::vector<Cut> cuts;
    bool mend = false;
};

// The rest pose: a vertical sheet in the plane y = 0, columns along x,
// rows up z, every spring alive whose far end is on the grid.
State rest() {
    auto pos = [](idx c, idx r, idx d) {
        return d == 0   ? -0.5f * L + f32(c) * h
               : d == 1 ? 0.0f
                        : z0 + f32(r) * h;
    };

    auto reach = [](int dc, int dr) {
        return [dc, dr](idx c, idx r) {
            int c2 = int(c) + dc, r2 = int(r) + dr;
            return c2 < int(N) && r2 >= 0 && r2 < int(N) ? 1.0f : 0.0f;
        };
    };

    return {
        .x = Vecs(pos),
        .xo = Vecs(pos),
        .s = {Grid(reach(1, 0)), Grid(reach(0, 1)), Grid(reach(1, 1)),
              Grid(reach(1, -1)), Grid(reach(2, 0)), Grid(reach(0, 2))},
    };
}

// Inverse mass: zero holds a particle where it is.
Grid pinned(int mode) {
    return Grid([mode](idx c, idx r) {
        if (r != N - 1)
            return 1.0f;
        return mode == 0 || c == 0 || c == N - 1 ? 0.0f : 1.0f;
    });
}

// One substep: predict under gravity, then a few rounds of pulling every
// spring toward its rest length (Jacobi, each particle taking its share
// of the pulls on it) and putting particles back out of the floor and
// the cube.
void substep(State &s, const Grid &W, const Grid &share, const Params &p) {
    constexpr f32 dt = kDt / f32(kSubsteps);
    constexpr f32 damping = kDamping / f32(kSubsteps);
    // Gravity comes on over the first second, so the sheet never
    // free-falls before the pulls have reached down from the pinned row.
    Tensor<f32, 3> g{0.0f, 0.0f, -p.gravity * std::min(1.0f, s.t / kRamp)};

    Vecs xn = s.x[i, j, n] +
              W[i, j] * ((s.x[i, j, n] - s.xo[i, j, n]) * (1.0f - damping) +
                         g[n] * (dt * dt));

    // A spring family by its shift: the move that restores each spring's
    // rest length, once per spring, handed to both ends — the near end
    // takes its mass's share of it, the far end the negative of its own.
    auto spring = [&](const Grid &alive, auto dc, auto dr, f32 rest_len, f32 k,
                      Vecs &d) {
        auto fi = clamp(i + dc), fj = clamp(j + dr);
        auto bi = clamp(i - dc), bj = clamp(j - dr);
        auto gap = xn[fi, fj, n] - xn[i, j, n];
        auto len = Fmax(Sqrt(fold<n>(gap * gap)), 1e-6f);

        Grid coef = where(
            alive[i, j] > 0.0f,
            k * (1.0f - rest_len / len) / (W[i, j] + W[fi, fj] + 1e-9f), 0.0f);

        d += W[i, j] * (coef[i, j] * gap - coef[zero(i - dc), zero(j - dr)] *
                                               (xn[i, j, n] - xn[bi, bj, n]));
    };

    // The floor, and the cube. A rounded box is a box shrunk by the
    // rounding radius, swept by a ball of it: in the cube's own frame a
    // particle's nearest point on the inner box is its clamp, and one
    // closer to that than the radius is inside — put back out along
    // the offset, then turned back into the world.
    Tensor<f32, 3> keep{1.0f, 1.0f, 0.0f};
    Tensor<f32, 3> c{s.cube[0], s.cube[1], s.cube[2]};
    const auto ax0 = qaxis_of(s.cube_q, 0), ax1 = qaxis_of(s.cube_q, 1),
               ax2 = qaxis_of(s.cube_q, 2);
    Tensor<f32, 3> a0{ax0[0], ax0[1], ax0[2]}, a1{ax1[0], ax1[1], ax1[2]},
        a2{ax2[0], ax2[1], ax2[2]};
    constexpr f32 inner = cube_h - cube_rr;
    auto collide = [&] {
        xn = where(xn[i, j, 2_c] < 0.0f, xn[i, j, n] * keep[n], xn[i, j, n]);
        if (!p.cube)
            return;
        auto off = xn[i, j, n] - c[n];
        Grid l0 = fold<n>(off * a0[n]), l1 = fold<n>(off * a1[n]),
             l2 = fold<n>(off * a2[n]);
        Grid q0 = Fmax(Fmin(l0[i, j], inner), -inner);
        Grid q1 = Fmax(Fmin(l1[i, j], inner), -inner);
        Grid q2 = Fmax(Fmin(l2[i, j], inner), -inner);
        Grid d0 = l0[i, j] - q0[i, j], d1 = l1[i, j] - q1[i, j],
             d2 = l2[i, j] - q2[i, j];
        Grid len = Fmax(Sqrt(d0[i, j] * d0[i, j] + d1[i, j] * d1[i, j] +
                             d2[i, j] * d2[i, j]),
                        1e-6f);
        // Deep inside the inner box the offset is nothing: push out
        // along the particle's own direction from the centre instead.
        Grid deep = where(len[i, j] < 1e-5f, 1.0f, 0.0f);
        Grid e0 = where(deep[i, j] > 0.5f, l0[i, j], d0[i, j]);
        Grid e1 = where(deep[i, j] > 0.5f, l1[i, j], d1[i, j]);
        Grid e2 = where(deep[i, j] > 0.5f, l2[i, j], d2[i, j]);
        Grid el = Fmax(Sqrt(e0[i, j] * e0[i, j] + e1[i, j] * e1[i, j] +
                            e2[i, j] * e2[i, j]),
                       1e-6f);
        Grid s0 = q0[i, j] + e0[i, j] * (cube_rr / el[i, j]);
        Grid s1 = q1[i, j] + e1[i, j] * (cube_rr / el[i, j]);
        Grid s2 = q2[i, j] + e2[i, j] * (cube_rr / el[i, j]);
        xn =
            where(len[i, j] < cube_rr,
                  c[n] + a0[n] * s0[i, j] + a1[n] * s1[i, j] + a2[n] * s2[i, j],
                  xn[i, j, n]);
    };

    for (int it = 0; it < kIterations; ++it) {
        Vecs d(gen::Fill(0.0f));
        spring(s.s.right, 1_c, 0_c, h, 1.0f, d);
        spring(s.s.up, 0_c, 1_c, h, 1.0f, d);
        spring(s.s.diag_a, 1_c, 1_c, hd, 1.0f, d);
        spring(s.s.diag_b, 1_c, -1_c, hd, 1.0f, d);
        spring(s.s.bend_r, 2_c, 0_c, hb, kBend, d);
        spring(s.s.bend_u, 0_c, 2_c, hb, kBend, d);
        xn += share[i, j] * d[i, j, n];
        collide();
    }

    s.xo = std::move(s.x);
    s.x = std::move(xn);
    s.t += dt;
}

// Each particle's share of a pull: over-relaxed, averaged over the
// springs on it, counted from both ends. The masks only change between
// ticks, so this is once a tick.
Grid shares(const Springs &s) {
    auto pulls = [&](const Grid &alive, auto dc, auto dr, f32 k, Grid &cnt) {
        Grid held = where(alive[i, j] > 0.0f, k, 0.0f);
        cnt += held[i, j] + held[zero(i - dc), zero(j - dr)];
    };

    Grid cnt(gen::Fill(0.0f));
    pulls(s.right, 1_c, 0_c, 1.0f, cnt);
    pulls(s.up, 0_c, 1_c, 1.0f, cnt);
    pulls(s.diag_a, 1_c, 1_c, 1.0f, cnt);
    pulls(s.diag_b, 1_c, -1_c, 1.0f, cnt);
    pulls(s.bend_r, 2_c, 0_c, kBend, cnt);
    pulls(s.bend_u, 0_c, 2_c, kBend, cnt);

    Grid share = kRelax / Fmax(cnt[i, j], 1.0f);
    return share;
}

// A spring stretched past its limit is gone.
void tear(State &s, f32 past) {
    auto check = [&](Grid &alive, auto dc, auto dr, f32 rest_len) {
        auto fi = clamp(i + dc), fj = clamp(j + dr);
        auto gap = s.x[fi, fj, n] - s.x[i, j, n];
        f32 limit = past * rest_len;
        alive *= 1.0f * (fold<n>(gap * gap) < limit * limit);
    };

    check(s.s.right, 1_c, 0_c, h);
    check(s.s.up, 0_c, 1_c, h);
    check(s.s.diag_a, 1_c, 1_c, hd);
    check(s.s.diag_b, 1_c, -1_c, hd);
    check(s.s.bend_r, 2_c, 0_c, hb);
    check(s.s.bend_u, 0_c, 2_c, hb);
}

// One tick: the sag gravity adds per substep shrinks with its square,
// which buys more than iterations do. The cube's move since the last
// tick is spread over the substeps, so a fast drag pushes the cloth a
// little at a time rather than throwing it a whole frame's distance.
void step(State &s, const Grid &W, const Params &p) {
    Grid share = shares(s.s);
    f32 from[3] = {s.cube[0], s.cube[1], s.cube[2]};
    s.cube_q = p.cube_q;

    for (int t = 0; t < kSubsteps; ++t) {
        f32 along = f32(t + 1) / f32(kSubsteps);
        for (int k = 0; k < 3; ++k)
            s.cube[k] = from[k] + (p.cube_at[k] - from[k]) * along;
        substep(s, W, share, p);
    }

    tear(s, p.tear);
}

// A wire's edges for one family, in the mask's own order — spring (c, r)
// is edge c*N + r — so the mask publishes as it is. A spring whose far end
// is off the grid is degenerate, and masked forever.
std::vector<u32> edges_of(Reach k) {
    std::vector<u32> e;
    e.reserve(N * N * 2);

    for (int c = 0; c < int(N); ++c)
        for (int r = 0; r < int(N); ++r) {
            int c2 = std::clamp(c + k.dc, 0, int(N) - 1);
            int r2 = std::clamp(r + k.dr, 0, int(N) - 1);
            e.push_back(u32(c * int(N) + r));
            e.push_back(u32(c2 * int(N) + r2));
        }

    return e;
}

int main() {
    sv::App app({
        .title = "simview — cloth",
        .size = {1280, 860},
    });
    if (!app)
        return 1;

    Shared shared;
    Params knobs; // the panel's copy, handed over once a frame
    State state = rest();
    Grid W = pinned(knobs.pin);
    int pinned_as = knobs.pin;

    sv::Sync<std::vector<float>> pos, alive_r, alive_u;

    auto publish = [&](const Params &) {
        auto flat = [](const auto &t) {
            return std::vector<float>(t.data(), t.data() + t.size());
        };
        pos.Publish(flat(state.x));
        alive_r.Publish(flat(state.s.right));
        alive_u.Publish(flat(state.s.up));
    };

    auto world = app.World({});

    world
        .Camera({
            .focus = {0.0f, 0.0f, 0.85f},
            .distance = 3.4f,
            .azimuth_deg = -38.0f,
            .elevation_deg = 14.0f,
        })
        .Light({
            .direction = {0.3f, -0.5f, 0.8f},
            .intensity = 0.8f,
        })
        .Ambient(0.42f, 0.44f, 0.50f);

    sv::WireDesc thread{
        .color = {0.86f, 0.89f, 0.96f, 1.0f},
        .width = 1.6f,
    };
    auto wire_r = world.Wire(pos, edges_of(kReach[0]), thread);
    auto wire_u = world.Wire(pos, edges_of(kReach[1]), thread);

    sv::CloudDesc rounded{
        .color = {0.95f, 0.62f, 0.28f, 1.0f},
        .radius = cube_h,
        .shape = sv::CloudShape::RoundedCube,
    };
    // The cube is drawn where the hand put it, this frame, from the
    // knob: the sim's copy reaches it within a tick, spread over the
    // substeps, and drawn from there it trailed the pointer and beat
    // against the frame rate.
    auto cube = world.Cloud(rounded);
    if (!wire_r || !wire_u || !cube)
        return 1;
    const auto show_cube = [&] {
        if (knobs.cube) {
            cube.Update(knobs.cube_at);
            cube.UpdateTurns(knobs.cube_q);
        } else {
            cube.Update(std::span<const float>{});
        }
    };
    show_cube();

    wire_r.Mask(alive_r);
    wire_u.Mask(alive_u);
    publish(knobs);

    sv::Executor sim([&](const sv::Tick &) {
        Params p;
        std::vector<Cut> cuts;
        bool mend = false;

        {
            std::lock_guard l(shared.lock);
            p = shared.params;
            cuts.swap(shared.cuts);
            mend = std::exchange(shared.mend, false);
        }

        for (Cut k : cuts)
            family(state.s, k.family)[idx(k.c), idx(k.r)] = 0.0f;

        if (mend)
            state.s = rest().s;

        if (p.pin != pinned_as) {
            W = pinned(p.pin);
            pinned_as = p.pin;
        }

        step(state, W, p);
        publish(p);
    });

    sim.OnRestart([&] {
        state = rest();
        Params p;
        {
            std::lock_guard l(shared.lock);
            shared.cuts.clear();
            p = shared.params;
        }
        std::copy(p.cube_at, p.cube_at + 3, state.cube);
        state.cube_q = p.cube_q;
        publish(p);
    });

    sim.SetDt(kDt);
    sim.SetDelayNs(16'666'667); // 60 ticks a second: real time
    sim.Play();

    // Four tools, one always lit: view, cut, drag, move, on 1 2 3 4 like
    // a palette. Under the first three the left button is the tool, the
    // right button orbits and the wheel zooms; Esc goes back to view.
    const char *tools[] = {"view", "cut", "drag", "move"};
    app.Mode({
        .name = tools[0],
        .enter = {sv::Ctl(sv::Key::N1)},
        .home = true,
    });
    sv::Mode cut = app.Mode({
        .name = tools[1],
        .enter = {sv::Ctl(sv::Key::N2), sv::Ctl(sv::Pad::X)},
    });
    sv::Mode drag = app.Mode({
        .name = tools[2],
        .enter = {sv::Ctl(sv::Key::N3), sv::Ctl(sv::Pad::Y)},
    });

    // The move tool holds the camera still and puts the cube on the
    // sticks: the left moves it across the view, the triggers push it
    // away and pull it near, the right turns it and the bumpers roll
    // it — every direction the view's own, so "left" is left on screen.
    sv::Mode move = app.Mode({
        .name = tools[3],
        .enter = {sv::Ctl(sv::Key::N4), sv::Ctl(sv::Pad::Left)},
    });
    struct Steer {
        f32 x = 0, y = 0, depth = 0, yaw = 0, pitch = 0, roll = 0;
    } steer;
    move.Mute({"camera.turn", "camera.slide", "camera.depth", "pointer.move"})
        .Axis2({.id = "cube.move",
                .label = "move",
                .controls = {sv::Axis2(sv::Key::A, sv::Key::D, sv::Key::S,
                                       sv::Key::W),
                             sv::Ctl(sv::Pad::LS)}},
               [&](float x, float y) {
                   steer.x = x;
                   steer.y = y;
               })
        .Axis({.id = "cube.depth",
               .label = "near / far",
               .controls = {sv::Axis(sv::Key::Q, sv::Key::E),
                            sv::Axis(sv::Pad::LT, sv::Pad::RT)}},
              [&](float d) { steer.depth = d; })
        .Axis2({.id = "cube.turn",
                .label = "turn",
                .controls = {sv::Axis2(sv::Key::Left, sv::Key::Right,
                                       sv::Key::Down, sv::Key::Up),
                             sv::Ctl(sv::Pad::RS)}},
               [&](float x, float y) {
                   steer.yaw = x;
                   steer.pitch = y;
               })
        .Axis({.id = "cube.roll",
               .label = "roll",
               .controls = {sv::Axis(sv::Key::Z, sv::Key::X),
                            sv::Axis(sv::Pad::LB, sv::Pad::RB)}},
              [&](float r) { steer.roll = r; })
        .Bind({.id = "cube.square",
               .label = "square up",
               .controls = {sv::Ctl(sv::Key::T), sv::Ctl(sv::Pad::A)}},
              [&] { knobs.cube_q = {1.0f, 0.0f, 0.0f, 0.0f}; });

    const auto mend = [&] {
        std::lock_guard l(shared.lock);
        shared.mend = true;
    };

    int mode = 0;
    app.Panel("cloth")
        .Transport(sim)
        .Choice("tool", mode, {"view", "cut", "drag", "move"})
        .Choice("hang from", knobs.pin, {"the top edge", "two corners"})
        .Checkbox("cube", knobs.cube)
        .Button("mend", mend)
        .Slider("gravity", knobs.gravity, 0.0f, 20.0f)
        .Slider("tears at x rest", knobs.tear, 1.2f, 4.0f);

    // The tool has two switches, the panel's and the keys': the one
    // that moved since last frame wins.
    auto mode_of = [&](const char *name) {
        for (int k = 0; k < 4; ++k)
            if (name && std::strcmp(name, tools[k]) == 0)
                return k;
        return 0;
    };

    // The move tool's rates, per second at full deflection, on the
    // frame's own clock.
    constexpr f32 kMove = 0.8f, kTurn = 2.0f; // m/s, rad/s
    auto last = std::chrono::steady_clock::now();
    const auto steer_cube = [&] {
        const auto now = std::chrono::steady_clock::now();
        const f32 dt =
            std::min(std::chrono::duration<f32>(now - last).count(), 0.1f);
        last = now;
        const sv::CameraFrame f = world.Frame();
        for (int k = 0; k < 3; ++k)
            knobs.cube_at[k] += (f.right[k] * steer.x + f.up[k] * steer.y +
                                 f.forward[k] * steer.depth) *
                                kMove * dt;
        Quat q = knobs.cube_q;
        q = qmul(qaxis(f.up, steer.yaw * kTurn * dt), q);
        q = qmul(qaxis(f.right, -steer.pitch * kTurn * dt), q);
        q = qmul(qaxis(f.forward, steer.roll * kTurn * dt), q);
        knobs.cube_q = qnorm(q);
        steer = {};
    };

    int mode_shown = 0, pin_shown = knobs.pin;
    app.OnFrame([&] {
        steer_cube();
        {
            std::lock_guard l(shared.lock);
            shared.params = knobs;
        }
        show_cube();

        if (mode != mode_shown)
            app.Modes().Enter(tools[mode]);
        else
            mode = mode_of(app.Modes().Active());
        mode_shown = mode;

        if (knobs.pin != pin_shown)
            sim.Restart();
        pin_shown = knobs.pin;
    });

    app.Bind({.id = "pause",
              .label = "pause",
              .controls = {sv::Ctl(sv::Key::Space), sv::Ctl(sv::Pad::Start)}},
             [&] { sim.Toggle(); })
        .Bind({.id = "restart",
               .label = "restart",
               .controls = {sv::Ctl(sv::Key::R), sv::Ctl(sv::Pad::Down)}},
              [&] { sim.Restart(); })
        .Bind({.id = "mend",
               .label = "mend",
               .controls = {sv::Ctl(sv::Key::M), sv::Ctl(sv::Pad::Right)}},
              mend)
        .Bind(
            {.id = "cube", .label = "cube", .controls = {sv::Ctl(sv::Key::B)}},
            [&] { knobs.cube = !knobs.cube; });

    // The drag mode carries the cube when the stroke began on it, or on
    // nothing at all — a crosshair's stroke begins on what its centre
    // hit — skewered on the pointer's ray, so it turns as the ray does.
    // The cut mode cuts every spring whose segment the stroke crosses,
    // tested against the frame's own copy of the positions and queued
    // for the next tick.
    drag.OnCarry([&](const sv::Stroke &st) {
        if (!st.On(cube) && st.item.p != nullptr)
            return;
        st.Carry(knobs.cube_at, knobs.cube_at);
        const Quat turn = {st.turn[0], st.turn[1], st.turn[2], st.turn[3]};
        knobs.cube_q = qnorm(qmul(turn, knobs.cube_q));
        show_cube();
        std::lock_guard l(shared.lock);
        std::copy(knobs.cube_at, knobs.cube_at + 3, shared.params.cube_at);
        shared.params.cube_q = knobs.cube_q;
    });

    cut.OnStroke([&](const sv::Stroke &st) {
        auto &x = pos.Shown();
        if (x.size() < N * N * 3)
            return;

        std::lock_guard l(shared.lock);
        for (int f = 0; f < 6; ++f) {
            auto [dc, dr] = kReach[f];
            for (int c = 0; c + dc < int(N); ++c)
                for (int r = std::max(0, -dr); r + dr < int(N); ++r) {
                    idx a = idx(c * int(N) + r) * 3;
                    idx b = idx((c + dc) * int(N) + r + dr) * 3;
                    if (st.Crosses(&x[a], &x[b]))
                        shared.cuts.push_back({f, c, r});
                }
        }
    });

    app.Run();
}
