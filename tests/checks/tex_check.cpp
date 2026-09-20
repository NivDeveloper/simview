// A formula is a character: `$...$` in any label is laid out by TeX
// and drawn by the same text path as the letters around it. Asked of
// the PICTURE — a fraction is the one shape plain text never makes,
// a horizontal rule the width of its numerator — of the refusal a
// broken formula must be, and of the world, where a label is a
// camera-facing quad over the same rasterizer.
//
// Tests may speak ImGui — they are not consumers.
#include "harness/Bmp.h"
#include "harness/Harness.h"

#include <cstdio>
#include <cstring>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

// The longest horizontal run of lit pixels anywhere in a box — what a
// fraction bar leaves and a row of glyphs does not.
std::size_t longest_run(const Bmp &img, unsigned x0, unsigned y0, unsigned x1,
                        unsigned y1, int floor = 60) {
    std::size_t best = 0;
    for (unsigned y = y0; y < y1 && y < img.h; ++y) {
        std::size_t run = 0;
        for (unsigned x = x0; x < x1 && x < img.w; ++x) {
            run = lit(img, x, y, floor) ? run + 1 : 0;
            best = std::max(best, run);
        }
    }
    return best;
}

bool window_rect(const char *title, unsigned *x0, unsigned *y0, unsigned *x1,
                 unsigned *y1) {
    const ImGuiWindow *w = ImGui::FindWindowByName(title);
    if (!w)
        return false;
    *x0 = unsigned(w->Pos.x);
    *y0 = unsigned(w->Pos.y);
    *x1 = *x0 + unsigned(w->Size.x);
    *y1 = *y0 + unsigned(w->Size.y);
    return true;
}

int main() {
    harness::begin();
    using namespace sv;

    App app({.size = {1200, 800}, .headless = true});
    if (!app)
        return check::skip("tex", LastError());

    // The window is a bare world — no grid, no axes — with one label
    // at the origin, so every lit pixel outside the panels is the
    // label's, and it must sit ABOVE the centre the camera looks at.
    sv::World world = app.World({.grid = false, .axes = false});
    REQUIRE(bool(world));
    sv::Labels tag =
        world.Label(0.0f, 0.0f, 0.0f, "$\\sqrt{2}\\,\\pi$", {.size = 24.0f});
    REQUIRE(bool(tag));
    static const float origin[] = {0.0f, 0.0f, 0.0f};
    CHECK(tag.Update(origin));

    // A panel of formulas beside a panel of plain text, and every
    // other place a label goes: a plot's title, its axes, a series.
    app.Panel("formulas")
        .Text("$\\frac{\\alpha + \\beta}{\\gamma}$")
        .Text("energy $E = \\sum_i \\epsilon_i$")
        .Text("$\\sqrt{x^2 + y^2}$");
    CHECK(std::strlen(LastError()) == 0);
    app.Panel("plain").Text("abg").Text("energy E").Text("xy");
    CHECK(std::strlen(LastError()) == 0);

    static float xs[] = {0.0f, 1.0f, 2.0f}, ys[] = {0.0f, 1.0f, 4.0f};
    Plot p = app.Plot({.title = "growth of $x^2$",
                       .x = {.label = "$t / \\tau$"},
                       .y = {.label = "$\\langle E \\rangle$"}});
    REQUIRE(bool(p));
    p.Line("$\\sigma_{xx}$", xs, ys);
    CHECK(std::strlen(LastError()) == 0);

    // A formula the parser refuses is a refusal, with its sentence,
    // and the label keeps the text as it was written.
    app.Panel("broken").Text("$\\frac{$ stays");
    const std::string why = LastError();
    CHECK(why.find("would not parse") != std::string::npos);
    CHECK(why.find("\\frac{") != std::string::npos);

    // The world's refusals: no size, no text.
    CHECK(!world.Label(0.0f, 0.0f, 0.0f, "$\\sqrt{2}$", {.size = 0.0f}));
    CHECK(std::string(LastError()).find("size above zero") !=
          std::string::npos);
    const char *const none[] = {""};
    CHECK(!world.Labels(none));
    CHECK(std::string(LastError()).find("is empty") != std::string::npos);

    // Three frames: the first bakes the atlas and auto-fits. The
    // cascade overlaps four windows, so after the first they are set
    // apart, or a run measured in one is a border of another.
    app.Step();
    const char *names[] = {"formulas", "plain", "broken"};
    for (int k = 0; k < 3; ++k)
        if (ImGuiWindow *w = ImGui::FindWindowByName(names[k]))
            ImGui::SetWindowPos(w, ImVec2(20.0f, 20.0f + 180.0f * float(k)),
                                ImGuiCond_Always);
    for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
        if (std::strncmp(w->Name, "growth of ", 10) == 0)
            ImGui::SetWindowPos(w, ImVec2(640.0f, 440.0f), ImGuiCond_Always);
    for (int f = 0; f < 2; ++f)
        app.Step();

    Bmp img;
    REQUIRE(harness::shot(app, "tex", img));
    unsigned fx0, fy0, fx1, fy1, px0, py0, px1, py1, bx0, by0, bx1, by1;
    REQUIRE(window_rect("formulas", &fx0, &fy0, &fx1, &fy1));
    REQUIRE(window_rect("plain", &px0, &py0, &px1, &py1));
    REQUIRE(window_rect("broken", &bx0, &by0, &bx1, &by1));

    // Something was drawn in each, and the formulas are not the letters:
    // a fraction bar and a radical's overline are runs no glyph makes.
    const std::size_t fl = lit_count(img, fx0, fy0, fx1, fy1, 60);
    const std::size_t pl = lit_count(img, px0, py0, px1, py1, 60);
    CHECK_GT(fl, std::size_t(300));
    CHECK_GT(pl, std::size_t(150));
    // Below the title bar, whose text is a run of its own, and inside
    // the border, which is a run the full width.
    const std::size_t frun =
        longest_run(img, fx0 + 6, fy0 + 30, fx1 - 6, fy1 - 6);
    const std::size_t prun =
        longest_run(img, px0 + 6, py0 + 30, px1 - 6, py1 - 6);
    CHECK_GT(frun, std::size_t(24));
    CHECK_LT(prun, std::size_t(16));
    std::printf("(lit: formulas %zu, plain %zu; longest run: formulas %zu, "
                "plain %zu)\n",
                fl, pl, frun, prun);
    // The broken one drew its text — the dollar sign and all.
    CHECK_GT(lit_count(img, bx0, by0 + 30, bx1, by1, 60), std::size_t(40));

    // The plot's chrome carries formulas in three places and the
    // legend a fourth; the window is there and drew. Its title holds
    // the formula's codepoint now, so it is found by its prefix.
    const ImGuiWindow *plot = nullptr;
    for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
        if (std::strncmp(w->Name, "growth of ", 10) == 0)
            plot = w;
    REQUIRE(plot != nullptr);
    CHECK(std::strcmp(plot->Name, "growth of $x^2$") != 0);
    const auto gx0 = unsigned(plot->Pos.x), gy0 = unsigned(plot->Pos.y);
    CHECK_GT(lit_count(img, gx0, gy0, gx0 + unsigned(plot->Size.x),
                       gy0 + unsigned(plot->Size.y), 60),
             std::size_t(500));

    // The world's label: above the centre, and nowhere below it. The
    // camera looks at the origin, so the anchor is the picture's
    // middle and the quad hangs six pixels over it.
    const unsigned cx = img.w / 2, cy = img.h / 2;
    const std::size_t above =
        lit_count(img, cx - 100, cy - 80, cx + 100, cy, 60);
    const std::size_t below =
        lit_count(img, cx - 100, cy + 4, cx + 36, cy + 80, 60);
    CHECK_GT(above, std::size_t(40));
    CHECK_EQ(below, std::size_t(0));
    // Anti-aliased, not stamped: the coverage came through the atlas.
    CHECK_GT(shades(img, cx - 100, cy - 80, cx + 100, cy), std::size_t(6));
    std::printf("(label: %zu lit above the centre, %zu below)\n", above, below);

    return check::summary("tex");
}
