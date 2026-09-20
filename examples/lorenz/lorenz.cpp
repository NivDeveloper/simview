// The Lorenz system, with its mathematics where it belongs: in the
// world it governs and on the axes it is measured against.
//
// Two trajectories start a millionth apart and are integrated live.
// The equations float over the attractor, the fixed points C± are
// labelled at the positions the current parameters put them, and a
// label rides each trajectory's head. The plot beside it measures
// what chaos means — the separation δ(t) on a log axis, against the
// exponential the largest Lyapunov exponent predicts — with the whole
// expression on the axis rather than a one-letter stand-in.
//
// Every label is TeX between dollar signs; the sliders' names are too.
// Drag to orbit, shift-drag to pan, wheel to zoom. Tab to fly.
#include <simview/simview.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

constexpr std::size_t kTrail = 2400; // points kept per trajectory
constexpr double kDt = 0.004;
constexpr int kStepsPerFrame = 5;
constexpr std::size_t kHistory = 6000; // samples of δ(t) kept

struct Vec {
    double x, y, z;
};

Vec operator+(Vec a, Vec b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec operator*(Vec a, double s) { return {a.x * s, a.y * s, a.z * s}; }

struct Params {
    float sigma = 10.0f, rho = 28.0f, beta = 8.0f / 3.0f;
};

Vec lorenz(Vec r, const Params &p) {
    return {double(p.sigma) * (r.y - r.x), r.x * (double(p.rho) - r.z) - r.y,
            r.x * r.y - double(p.beta) * r.z};
}

Vec rk4(Vec r, const Params &p) {
    const Vec k1 = lorenz(r, p);
    const Vec k2 = lorenz(r + k1 * (kDt * 0.5), p);
    const Vec k3 = lorenz(r + k2 * (kDt * 0.5), p);
    const Vec k4 = lorenz(r + k3 * kDt, p);
    return r + (k1 + k2 * 2.0 + k3 * 2.0 + k4) * (kDt / 6.0);
}

// A trajectory's trail: the newest point last, the oldest dropped.
struct Trail {
    std::vector<float> xyz = std::vector<float>(kTrail * 3, 0.0f);

    void push(Vec r) {
        std::copy(xyz.begin() + 3, xyz.end(), xyz.begin());
        set(kTrail - 1, r);
    }

    void set(std::size_t i, Vec r) {
        xyz[i * 3 + 0] = float(r.x);
        xyz[i * 3 + 1] = float(r.y);
        xyz[i * 3 + 2] = float(r.z);
    }
};

// The slope of ln δ against t over the growth phase — the largest
// Lyapunov exponent, read off the same samples the plot shows.
float lyapunov(const std::vector<float> &t, const std::vector<float> &d) {
    double st = 0.0, sd = 0.0, stt = 0.0, std_ = 0.0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (!(d[i] > 0.0f) || d[i] > 1.0f)
            continue;
        const double ti = t[i], di = std::log(double(d[i]));
        st += ti;
        sd += di;
        stt += ti * ti;
        std_ += ti * di;
        ++n;
    }
    if (n < 2)
        return 0.0f;
    const double denom = double(n) * stt - st * st;
    return denom > 0.0 ? float((double(n) * std_ - st * sd) / denom) : 0.0f;
}

} // namespace

int main() {
    sv::App app({.title = "simview — lorenz", .size = {1600, 960}});
    if (!app)
        return 1;

    Params p;
    double t = 0.0;
    Vec a{1.0, 1.0, 1.0};
    Vec b{1.0 + 1e-6, 1.0, 1.0};
    Trail trail_a, trail_b;
    std::vector<float> ts, deltas, reference;
    ts.reserve(kHistory);
    deltas.reserve(kHistory);
    reference.reserve(kHistory);

    // From (1, 1, 1) the flow spirals around C− for twenty time units
    // before it first switches lobes, and two neighbours stay
    // neighbours until it does. So the clock starts on the attractor:
    // a burn-in fills the trail, and the twin is split off there.
    const auto restart = [&] {
        a = {1.0, 1.0, 1.0};
        for (int s = 0; s < 8000; ++s) {
            a = rk4(a, p);
            if (s >= 8000 - int(kTrail))
                trail_a.push(a);
        }
        b = a;
        b.x += 1e-6;
        trail_b = trail_a;
        t = 0.0;
        ts.clear();
        deltas.clear();
        reference.clear();
    };
    restart();

    auto world = app.World();
    world
        .Camera({.focus = {0.0f, 0.0f, 27.0f},
                 .distance = 110.0f,
                 .azimuth_deg = -40.0f,
                 .elevation_deg = 18.0f})
        .Light({.direction = {0.3f, 0.5f, 0.8f}, .intensity = 0.8f})
        .Ambient(0.2f, 0.21f, 0.25f);

    // The two trajectories, as wires over their trails.
    std::vector<std::uint32_t> edges;
    for (std::uint32_t i = 0; i + 1 < kTrail; ++i) {
        edges.push_back(i);
        edges.push_back(i + 1);
    }
    auto path_a =
        world.Wire(edges, {.color = {0.55f, 0.8f, 1.0f, 0.9f}, .width = 1.6f});
    auto path_b =
        world.Wire(edges, {.color = {1.0f, 0.62f, 0.32f, 0.9f}, .width = 1.6f});

    // The fixed points, as two small spheres the labels sit over.
    auto fixed = world.Cloud({.color = {1.0f, 1.0f, 1.0f, 1.0f},
                              .radius = 0.6f,
                              .shape = sv::CloudShape::Sphere});

    // The system, standing beside the attractor as PLACARDS: each line
    // a rectangle in the world over a distance field, so you can fly
    // up to it and round it and the strokes stay sharp. The column
    // faces where the camera starts; from behind it reads mirrored
    // back to sense.
    const std::array<const char *, 5> system = {
        "$\\dot{x} = \\sigma\\,(y - x)$",
        "$\\dot{y} = x\\,(\\rho - z) - y$",
        "$\\dot{z} = x\\,y - \\beta\\,z$",
        "$C_\\pm = \\bigl(\\pm\\sqrt{\\beta(\\rho-1)},\\ "
        "\\pm\\sqrt{\\beta(\\rho-1)},\\ \\rho - 1\\bigr)$",
        "$\\text{Lorenz (1963):}\\quad \\sigma = 10,\\ \\rho = 28,\\ \\beta = "
        "\\tfrac{8}{3}$",
    };
    for (std::size_t k = 0; k < system.size(); ++k)
        world.Label(27.0f, 44.0f, 34.0f - 5.0f * float(k), system[k],
                    {.place = sv::LabelPlace::Placard,
                     .height = k < 3 ? 3.2f : 2.3f,
                     .normal = {0.77f, -0.64f, 0.0f},
                     .up = {0.0f, 0.0f, 1.0f}});

    // The fixed points, named where they are: the origin, and the pair
    // the current ρ and β put at (±√(β(ρ−1)), ±√(β(ρ−1)), ρ−1).
    world.Label(0.0f, 0.0f, 0.0f, "$O$", {.size = 24.0f});
    const std::array<const char *, 2> names = {"$C_+$", "$C_-$"};
    auto critical = world.Labels(names, {.color = {1.0f, 0.95f, 0.75f, 1.0f},
                                         .size = 28.0f,
                                         .offset = {0.0f, 12.0f}});

    // A label on each head: the trajectory, and its twin under it.
    auto rider_a = world.Label(0.0f, 0.0f, 0.0f, "$\\mathbf{r}(t)$",
                               {.color = {0.55f, 0.8f, 1.0f, 1.0f},
                                .size = 24.0f,
                                .offset = {0.0f, 16.0f}});
    auto rider_b = world.Label(
        0.0f, 0.0f, 0.0f,
        "$\\mathbf{r}'(t),\\quad \\mathbf{r}'(0) = \\mathbf{r}(0) + "
        "10^{-6}\\,\\hat{\\mathbf{x}}$",
        {.color = {1.0f, 0.62f, 0.32f, 1.0f},
         .size = 20.0f,
         .offset = {0.0f, -40.0f}});

    // Where the flow spends its time along z, over the trail.
    std::vector<float> zs(kTrail, 0.0f);
    app.Plot({.title = "occupation",
              .x = {.label = "$z$", .fit = sv::Fit::Stream},
              .y = {.label = "$\\mathrm{d}N / \\mathrm{d}z$",
                    .fit = sv::Fit::Stream}})
        .Histogram("$z(t)$ over the trail", zs, 40);

    // What chaos measures: the separation on a log axis, against the
    // exponential the largest Lyapunov exponent predicts. Opened last,
    // so the cascade leaves it on top.
    app.Plot({.title = "sensitivity to initial conditions",
              .x = {.label = "$t$", .fit = sv::Fit::Stream},
              .y = {.label = "$\\delta(t) = \\bigl\\|\\mathbf{r}(t) - "
                             "\\mathbf{r}'(t)\\bigr\\|_2$",
                    .min = 1e-7,
                    .max = 1e2,
                    .fit = sv::Fit::Fixed,
                    .scale = sv::AxisScale::Log10}})
        .Line("$\\delta(t)$", [&] { return sv::Points<float>{ts, deltas}; })
        .Line("$\\delta_0\\, e^{\\lambda_{\\max} t},\\ \\lambda_{\\max} "
              "\\approx 0.906$",
              [&] { return sv::Points<float>{ts, reference}; },
              {.weight = 1.0f})
        .Controls([&](sv::Panel &c) {
            // The parameters, named as they are written, on the plot
            // they change; the estimate is read off the samples shown.
            c.Text("$\\dot{\\mathbf{r}} = \\mathbf{f}(\\mathbf{r};\\ "
                   "\\sigma, \\rho, \\beta)$")
                .Slider("$\\sigma$", p.sigma, 1.0f, 30.0f)
                .Slider("$\\rho$", p.rho, 1.0f, 60.0f)
                .Slider("$\\beta$", p.beta, 0.5f, 6.0f)
                .Value(
                    "$\\lambda_{\\max}$ from the samples",
                    [&] { return lyapunov(ts, deltas); }, "%.3f")
                .Button("perturb again", restart);
        });

    app.OnFrame([&] {
        for (int s = 0; s < kStepsPerFrame; ++s) {
            a = rk4(a, p);
            b = rk4(b, p);
            t += kDt;
        }
        trail_a.push(a);
        trail_b.push(b);
        path_a.Update(trail_a.xyz);
        path_b.Update(trail_b.xyz);
        for (std::size_t i = 0; i < kTrail; ++i)
            zs[i] = trail_a.xyz[i * 3 + 2];

        const Vec d = a + b * -1.0;
        const double delta = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        if (ts.size() == kHistory) {
            ts.erase(ts.begin());
            deltas.erase(deltas.begin());
            reference.erase(reference.begin());
        }
        ts.push_back(float(t));
        deltas.push_back(float(delta));
        reference.push_back(float(1e-6 * std::exp(0.906 * t)));

        // The fixed points move with ρ and β; the riders with the heads.
        const float k = std::sqrt(std::max(0.0f, p.beta * (p.rho - 1.0f)));
        const std::array<float, 6> c = {k,  k,  p.rho - 1.0f,
                                        -k, -k, p.rho - 1.0f};
        fixed.Update(c);
        critical.Update(c);
        const std::array<float, 3> tip_a = {float(a.x), float(a.y), float(a.z)};
        const std::array<float, 3> tip_b = {float(b.x), float(b.y), float(b.z)};
        rider_a.Update(tip_a);
        rider_b.Update(tip_b);
    });

    app.Run();
    return 0;
}
