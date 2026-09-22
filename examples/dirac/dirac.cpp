// The Dirac equation, from the Klein-Gordon equation to the gamma
// matrices, as a lecture you walk around in.
//
// Three boards stand in the world as placards over distance fields:
// the derivation on the left (factor the wave operator, square the
// ansatz, read off the Clifford algebra), the representation on the
// right (the Pauli blocks, the 4x4 written out, the general
// construction with its ellipses), and the solutions in the middle.
// Between them is what the algebra describes: the two energy sheets
// E = ±sqrt(p² + m²) over the momentum plane, with the mass gap
// between them and billboards naming each. The plot draws the same
// dispersion as a curve, and the slider that moves m moves all of it.
//
// Every label is TeX between dollar signs. Drag to orbit, shift-drag
// to pan, wheel to zoom; Tab to fly up to a board and read it.
#include <simview/simview.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

constexpr std::size_t kGrid = 41;   // points a side of a sheet
constexpr float kReach = 3.0f;      // the momentum plane's half-width
constexpr std::size_t kCurve = 121; // samples of the dispersion curve

// One sheet of E(px, py) = s * sqrt(p² + m²), s = ±1, as a wire grid.
void sheet(std::vector<float> &xyz, float m, float s) {
    xyz.resize(kGrid * kGrid * 3);
    for (std::size_t j = 0; j < kGrid; ++j)
        for (std::size_t i = 0; i < kGrid; ++i) {
            const float px =
                -kReach + 2.0f * kReach * float(i) / float(kGrid - 1);
            const float py =
                -kReach + 2.0f * kReach * float(j) / float(kGrid - 1);
            const std::size_t k = (j * kGrid + i) * 3;
            xyz[k + 0] = px;
            xyz[k + 1] = py;
            xyz[k + 2] = s * std::sqrt(px * px + py * py + m * m);
        }
}

std::vector<std::uint32_t> grid_edges() {
    std::vector<std::uint32_t> e;
    for (std::uint32_t j = 0; j < kGrid; ++j)
        for (std::uint32_t i = 0; i < kGrid; ++i) {
            const std::uint32_t k = j * kGrid + i;
            if (i + 1 < kGrid) {
                e.push_back(k);
                e.push_back(k + 1);
            }
            if (j + 1 < kGrid) {
                e.push_back(k);
                e.push_back(k + kGrid);
            }
        }
    return e;
}

// A board: lines of TeX standing in the world, one placard each,
// stacked down from `top` and facing the direction the camera starts.
void board(sv::World &world, float x, float y, float top, float em, float step,
           std::initializer_list<const char *> lines) {
    float z = top;
    for (const char *line : lines) {
        world.Label(x, y, z, line,
                    {.place = sv::LabelPlace::Placard,
                     .height = em,
                     .normal = {0.82f, -0.57f, 0.0f},
                     .up = {0.0f, 0.0f, 1.0f}});
        z -= step;
    }
}

} // namespace

int main() {
    sv::App app({.title = "simview — dirac", .size = {1600, 960}});
    if (!app)
        return 1;

    float m = 1.0f, shown = -1.0f;

    auto world = app.World();
    world
        .Camera({.focus = {0.0f, 0.0f, 1.5f},
                 .distance = 17.0f,
                 .azimuth_deg = -35.0f,
                 .elevation_deg = 20.0f})
        .Light({.direction = {0.3f, 0.5f, 0.8f}, .intensity = 0.8f})
        .Ambient(0.2f, 0.21f, 0.25f);

    // The two sheets: particles above, the Dirac sea below.
    const std::vector<std::uint32_t> edges = grid_edges();
    auto upper =
        world.Wire(edges, {.color = {0.55f, 0.8f, 1.0f, 0.75f}, .width = 1.2f});
    auto lower = world.Wire(
        edges, {.color = {1.0f, 0.62f, 0.32f, 0.75f}, .width = 1.2f});
    std::vector<float> up_xyz, low_xyz;

    // --- the derivation, on the left --------------------------------
    board(world, -1.2f, -5.2f, 3.0f, 0.28f, 0.75f,
          {"$\\text{Klein-Gordon:}\\quad (\\partial_\\mu\\partial^\\mu + m^2)"
           "\\,\\phi = 0, \\qquad \\hslash = c = 1$",
           "$\\text{Dirac's ansatz:}\\quad (i\\gamma^\\mu\\partial_\\mu - m)"
           "\\,\\psi = 0$",
           "$(i\\gamma^\\nu\\partial_\\nu + m)(i\\gamma^\\mu\\partial_\\mu - m)"
           "\\,\\psi = -\\bigl(\\tfrac{1}{2}\\{\\gamma^\\mu,\\gamma^\\nu\\}\\,"
           "\\partial_\\mu\\partial_\\nu + m^2\\bigr)\\psi$",
           "$\\boxed{\\{\\gamma^\\mu, \\gamma^\\nu\\} = 2\\eta^{\\mu\\nu}\\,"
           "\\mathbb{1}_4}\\qquad \\eta^{\\mu\\nu} = \\mathrm{diag}(+,-,-,-)$",
           "$\\operatorname{Tr}\\,\\gamma^\\mu = 0,\\quad \\operatorname{Tr}"
           "\\bigl[\\gamma^\\mu\\gamma^\\nu\\bigr] = 4\\eta^{\\mu\\nu},\\quad "
           "\\gamma^5 \\equiv i\\gamma^0\\gamma^1\\gamma^2\\gamma^3$",
           "$\\text{KG} \\xrightarrow{\\ \\text{factor}\\ } \\text{Dirac} "
           "\\xrightarrow{\\ \\text{square}\\ } \\text{Clifford} "
           "\\xrightarrow{\\ \\text{represent}\\ } \\gamma^\\mu \\in "
           "\\mathrm{Mat}_4(\\mathbb{C})$"});

    // --- the representation, on the right ---------------------------
    board(
        world, 1.8f, 9.7f, 6.6f, 0.3f, 1.55f,
        {"$\\gamma^0 = \\begin{pmatrix} \\mathbb{1}_2 & 0 \\\\ 0 & "
         "-\\mathbb{1}_2 \\end{pmatrix}, \\qquad \\gamma^i = \\begin{pmatrix} "
         "0 & \\sigma^i \\\\ -\\sigma^i & 0 \\end{pmatrix}$",
         "$\\sigma^1 = \\begin{pmatrix} 0 & 1 \\\\ 1 & 0 \\end{pmatrix},\\quad "
         "\\sigma^2 = \\begin{pmatrix} 0 & -i \\\\ i & 0 \\end{pmatrix},\\quad "
         "\\sigma^3 = \\begin{pmatrix} 1 & 0 \\\\ 0 & -1 \\end{pmatrix}$",
         "$\\gamma^0 = \\left[\\begin{array}{cc|cc} 1 & 0 & 0 & 0 \\\\ "
         "0 & 1 & 0 & 0 \\\\ \\hline 0 & 0 & -1 & 0 \\\\ 0 & 0 & 0 & -1 "
         "\\end{array}\\right], \\qquad \\gamma^5 = \\begin{pmatrix} 0 & "
         "\\mathbb{1}_2 \\\\ \\mathbb{1}_2 & 0 \\end{pmatrix}$",
         "$\\Gamma^a = \\underbrace{\\sigma^3 \\otimes \\cdots \\otimes "
         "\\sigma^3}_{a-1} \\otimes \\sigma^1 \\otimes "
         "\\underbrace{\\mathbb{1} "
         "\\otimes \\cdots \\otimes \\mathbb{1}}_{d/2 - a}, \\qquad "
         "\\{\\Gamma^a, \\Gamma^b\\} = 2\\delta^{ab}\\,\\mathbb{1}_{2^{d/2}}$",
         "$\\Gamma^a = \\begin{pmatrix} g_{11} & g_{12} & \\cdots & g_{1N} "
         "\\\\ g_{21} & g_{22} & \\cdots & g_{2N} \\\\ \\vdots & \\vdots & "
         "\\ddots & \\vdots \\\\ g_{N1} & g_{N2} & \\cdots & g_{NN} "
         "\\end{pmatrix}, \\qquad N = 2^{\\lfloor d/2 \\rfloor}$"});

    // --- the solutions, over the sheets -----------------------------
    board(world, -8.2f, 5.7f, 7.9f, 0.28f, 1.2f,
          {"$\\psi = u(p)\\,e^{-ip\\cdot x}, \\qquad (\\not{p} - m)\\,u(p) "
           "= 0, \\qquad \\not{p} \\equiv \\gamma^\\mu p_\\mu$",
           "$u(p) = \\sqrt{E+m}\\begin{pmatrix} \\chi \\\\ "
           "\\dfrac{\\boldsymbol{\\sigma}\\cdot\\mathbf{p}}{E+m}\\,\\chi "
           "\\end{pmatrix}, \\qquad \\chi \\in \\left\\{ \\begin{pmatrix} 1 "
           "\\\\ 0 \\end{pmatrix}, \\begin{pmatrix} 0 \\\\ 1 \\end{pmatrix} "
           "\\right\\}$",
           "$E = \\pm\\sqrt{\\mathbf{p}^2 + m^2}: \\quad \\text{two sheets, "
           "a gap of } 2m, \\quad \\text{the Dirac sea below}$"});

    // Billboards name the sheets and the gap, and move with m.
    const std::array<const char *, 3> names = {
        "$E_+ = +\\sqrt{\\mathbf{p}^2 + m^2}$",
        "$E_- = -\\sqrt{\\mathbf{p}^2 + m^2}$", "$2m$"};
    auto marks = world.Labels(names, {.color = {0.9f, 0.95f, 1.0f, 1.0f},
                                      .place = sv::LabelPlace::Billboard,
                                      .height = 0.45f});

    // The same dispersion as a curve, with the massless cone beside it.
    std::vector<float> ps(kCurve), ep(kCurve), em(kCurve), cone_p(kCurve),
        cone_m(kCurve);
    for (std::size_t i = 0; i < kCurve; ++i) {
        ps[i] = 4.0f * float(i) / float(kCurve - 1);
        cone_p[i] = ps[i];
        cone_m[i] = -ps[i];
    }
    app.Plot({.title = "dispersion",
              .x = {.label = "$|\\mathbf{p}|$"},
              .y = {.label = "$E = \\pm\\sqrt{\\mathbf{p}^2 + m^2}$",
                    .min = -4.5,
                    .max = 4.5,
                    .fit = sv::Fit::Fixed}})
        .Line("$E_+$", ps, ep)
        .Line("$E_-$", ps, em)
        .Line("$+|\\mathbf{p}|$, massless", ps, cone_p, {.weight = 1.0f})
        .Line("$-|\\mathbf{p}|$, massless", ps, cone_m, {.weight = 1.0f})
        .Controls([&](sv::Panel &c) {
            c.Text("$\\hslash = c = 1, \\quad E^2 = \\mathbf{p}^2 + m^2$")
                .Slider("$m$", m, 0.0f, 2.5f)
                .Value("$2m$, the gap", [&] { return 2.0f * m; }, "%.2f");
        });

    app.OnFrame([&] {
        if (m == shown)
            return;
        shown = m;
        sheet(up_xyz, m, 1.0f);
        sheet(low_xyz, m, -1.0f);
        upper.Update(up_xyz);
        lower.Update(low_xyz);
        for (std::size_t i = 0; i < kCurve; ++i) {
            ep[i] = std::sqrt(ps[i] * ps[i] + m * m);
            em[i] = -ep[i];
        }
        // The sheets' names at the near corner of each rim; the gap's
        // beside the axis between them.
        const float rim = std::sqrt(2.0f * kReach * kReach + m * m);
        const std::array<float, 9> at = {-kReach, kReach, rim + 0.4f,
                                         kReach,  kReach, -rim - 0.7f,
                                         0.6f,    0.0f,   -0.25f};
        marks.Update(at);
    });

    app.Run();
    return 0;
}
