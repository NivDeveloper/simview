#pragma once

// Who the pointer and the keys belong to this frame: one answer, made
// once after the panels have had their say, with no device in the room.

namespace sv {
namespace impl {

// Highest first: a crosshair takes everything, a press keeps the owner
// it landed on until every button is up, then a picture, then a panel.
enum class Owner : unsigned char {
    None,  // over nothing that listens: the app's own bindings still read
    Panel, // a panel, a popup or a widget: the engine reads no mouse
    World, // a world's picture: hover, pick, stroke, the camera's drags
    Aim,   // the crosshair: the mouse captured, every panel blind
};

// What the frame found. A world is an address, never read through.
struct OwnerFacts {
    void *aimed = nullptr; // the world the crosshair is on
    void *under = nullptr; // the world whose picture is under the pointer
    bool panel = false;    // a panel, a popup or a widget wants the pointer
    bool buttons = false;  // a pointer button is down, a pad's mirrored too
    bool typing = false;   // a text field has the keys
};

struct Ownership {
    Owner pointer = Owner::None;
    void *world = nullptr; // the world the pointer means
    bool held = false;     // latched by a press, until its release frame
    bool keys = true;      // the keys are the app's, not a text field's
};

Ownership arbitrate(const Ownership &was, const OwnerFacts &now);

// The engine's mouse bindings read unless a panel has the pointer.
inline bool mouse_free(const Ownership &o) { return o.pointer != Owner::Panel; }

} // namespace impl
} // namespace sv
