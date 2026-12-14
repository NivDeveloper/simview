// Who owns the pointer and the keys, with no device in the room: a run
// of frames' facts in, each frame's owner out. Every rule the gestures,
// the camera and the panels lean on is stated here first, because a
// picture can say the camera moved but not who was entitled to move it.

#include "harness/Check.h"

#include "core/Owner.h"

#include <string>

using namespace sv::impl;

namespace {

std::string name(Owner o) {
    switch (o) {
    case Owner::None:
        return "none";
    case Owner::Panel:
        return "panel";
    case Owner::World:
        return "world";
    case Owner::Aim:
        return "aim";
    }
    return "?";
}

// Two worlds, by address: the arbitration never reads through one.
int world_a = 0, world_b = 0;
void *const A = &world_a;
void *const B = &world_b;

// One frame after another, each answer the next one's `was`.
struct Frames {
    Ownership own;
    Ownership step(const OwnerFacts &f) { return own = arbitrate(own, f); }
};

} // namespace

int main() {
    // ── with no button down, the pointer belongs to what it is over ──
    {
        Frames f;
        CHECK_EQ(name(f.step({}).pointer), std::string("none"));

        f.step({.under = A});
        CHECK_EQ(name(f.own.pointer), std::string("world"));
        CHECK(f.own.world == A);

        f.step({.panel = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
        CHECK(f.own.world == nullptr);

        // A world in a panel is a picture inside a window ImGui counts
        // as hovered: the picture wins over the window it sits in.
        f.step({.under = B, .panel = true});
        CHECK_EQ(name(f.own.pointer), std::string("world"));
        CHECK(f.own.world == B);
    }

    // ── a press keeps the owner it landed on, to its release ─────────
    {
        // On a panel's widget, dragged across a world: the widget's.
        Frames f;
        f.step({.panel = true, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
        CHECK(f.own.held);
        f.step({.under = A, .panel = true, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
        CHECK(f.own.world == nullptr);
        // The release frame is still the panel's: it ends the drag.
        f.step({.under = A, .panel = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
        CHECK(!f.own.held);
        // Then the pointer is the world's it rests on.
        f.step({.under = A, .panel = true});
        CHECK_EQ(name(f.own.pointer), std::string("world"));
        CHECK(f.own.world == A);
    }
    {
        // On a world, dragged over a panel and over another world.
        Frames f;
        f.step({.under = A, .buttons = true});
        f.step({.panel = true, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("world"));
        CHECK(f.own.world == A);
        f.step({.under = B, .panel = true, .buttons = true});
        CHECK(f.own.world == A);
        f.step({.under = B, .panel = true});
        CHECK(f.own.world == A);
        f.step({.under = B, .panel = true});
        CHECK(f.own.world == B);
    }
    {
        // A click inside one frame is decided by the hover, and holds
        // nothing past it.
        Frames f;
        f.step({.under = A});
        CHECK(!f.own.held);
        CHECK(f.own.world == A);
    }

    // ── a crosshair takes everything, a latch included ───────────────
    {
        Frames f;
        f.step({.under = A, .buttons = true});
        f.step({.aimed = B, .under = A, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("aim"));
        CHECK(f.own.world == B);
        // Leaving it with a button still down: decided afresh, and the
        // press is then the new owner's to its release.
        f.step({.panel = true, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
        CHECK(f.own.held);
        f.step({.under = A, .buttons = true});
        CHECK_EQ(name(f.own.pointer), std::string("panel"));
    }

    // ── the keys are the app's unless a text field has them ──────────
    {
        Frames f;
        CHECK(f.step({.panel = true}).keys);
        // A held widget is not typing: a key while dragging a slider,
        // or a world in a panel, is still the app's.
        CHECK(f.step({.panel = true, .buttons = true}).keys);
        CHECK(!f.step({.panel = true, .typing = true}).keys);
        // A latch says nothing about the keys.
        f.step({.under = A, .buttons = true});
        CHECK(!f.step({.under = A, .buttons = true, .typing = true}).keys);
        // Under a crosshair the panels are blind, so nothing types.
        CHECK(f.step({.aimed = A, .typing = true}).keys);
    }

    // ── the engine reads the mouse unless a panel has it ─────────────
    {
        CHECK(mouse_free({.pointer = Owner::None}));
        CHECK(mouse_free({.pointer = Owner::World}));
        CHECK(mouse_free({.pointer = Owner::Aim}));
        CHECK(!mouse_free({.pointer = Owner::Panel}));
    }

    return check::summary("owner");
}
