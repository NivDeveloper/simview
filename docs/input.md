# Input: controls → actions → contexts

How a key, a mouse gesture or a gamepad control becomes something the
engine or the app does, and why the mode is the app's state and never
the device's. The model lives in `src/core/Actions.*` with no device in
the room; the devices feed it from `src/platform/Input.cpp`; the frame
drives it from `src/ui/Actions.cpp`; the pointer and the gestures are
`src/ui/Pointer.cpp`; the bar and the settings page spell it through
`src/ui/Chips.cpp` and `src/ui/Settings.cpp`.

## The three layers

**Controls** are what a device has: a key by scancode, a mouse button,
the mouse's motion and wheel, a pad's buttons, its two sticks and two
triggers (`include/simview/Input.h`: `Key`, `Mouse`, `Pad`; a `Control`
is a device and a code). A **binding** shapes controls into a value:
`Plain` (one control), `Axis` (a negative and a positive, two buttons or
two triggers), `Axis2` (left, right, down, up as four buttons), `Drag`
(the pointer's motion while a button is held), any of them under a
held modifier (`With`). A binding is one hand: the pad's, or the
keyboard and mouse's.

**Actions** are what something wants: an id, a label, and a kind —
`Button` (down, pressed, released), `Axis` (a rate from buttons or
sticks plus a delta from the wheel), `Axis2` (the same in two). An
action is a row in a **context**.

**Contexts** are layers of rows with a priority. The engine has seven:

| context | priority | on when | rows |
| --- | --- | --- | --- |
| `base` | 0 | always | `settings`, `mode.<name>` per app mode, the app's own |
| `orbit` / `fly` | 1 | the camera mode | `mode.camera`, `camera.turn` (orbit only), `camera.slide`, `camera.depth`, `camera.frame`; fly adds `camera.fast`, `camera.speed` |
| `cursor` / `crosshair` | 2 | the pointer style | `mode.pointer`, `pointer.primary`; cursor adds `pointer.move` (passive) and `pointer.secondary`; crosshair adds `camera.turn` |
| `stroke` | 3 | a mode with `OnStroke` or `OnCarry` is on | `pointer.drag`, `pointer.depth` (only while carrying with the primary held) |
| `mode` | 4 | any mode is on | `mode.exit` |
| `mode:<name>` | 5 | that mode is on | the mode's own rows |

An app adds rows to `base` with `Bind`/`Axis`/`Axis2`, a mode with
`app.Mode({.name, .enter})` and its own `Bind`, and listens for the
pointer's gestures with `OnStroke` and `OnCarry`. Cut and drag are the
cloth's modes, not the library's.

**Modes are tools, and a palette has a home.** One mode may be
`.home = true`: it is on from the start, lit in the bar, and where
leaving any other mode lands, so there is always a tool in hand and the
bar always says which. A mode's key SELECTS it, as a tool key does:
pressing it again keeps the tool. Esc (B) goes home, and at home the
`mode` context is off, so Esc is the app's again. An app with no home
keeps the old rule, where the key toggles, since otherwise Esc would
be the only way out. The armed tool, home excepted, is named beside
the pointer, or under the reticle when aimed; the cloth's tools are
view, cut, drag and move on 1, 2, 3, 4.

**A tool can hold the camera still.** `Mode::Mute({"camera.turn", …})`
adds an empty row of each id to the mode's context; the highest active
context's row is the one in play, so while the mode is on the engine
reads nothing there, on either hand. The cloth's move tool mutes the
camera and the pad cursor and puts its own rows on the sticks, moving
the cube by `World::Frame()` — the camera's eye and axes — so "left"
is left on the screen. A tool's own labelled rows lead the strip at the
bottom; muted ones are not there to list.

## The resolve

Once a frame, one pure function (`resolve`, proved by `bindings_check`
with no device):

1. Of every id, the row of the highest active context is the one in
   play — `crosshair.camera.turn` replaces `orbit.camera.turn`.
2. Candidates are the rows' bindings; **chorded before bare, higher
   context before lower**, then registration order.
3. A candidate is live when its modifier is held. It **claims** its
   controls by role — a button as a Button, a stick or the wheel as
   Motion, a drag's button as a Gate and the pointer's step as Motion
   while the button is down — and a later candidate wanting a claimed
   (control, role) is shadowed. So a click picks and a drag orbits on
   one button, and a mode's `Drag(Left)` shadows the orbit's while the
   orbit's `Drag(Right)` still turns.
4. Values accumulate per action, **one source counted once** (a drag
   from the mouse and from the pad are the same pointer step) and
   **rates clamped to one deflection** (a key on top of a stick).
5. A panel that owns the pointer (next section) takes every mouse
   binding for the frame; they stay listed as alive, so the bar does
   not blink.

Edges are recorded as events arrive, so a press and a release inside
one frame are both seen; a key repeat is never an edge; a key press
while a panel is typing is dropped and its release always noted, so no
key is left held.

## Who owns the pointer

The resolve says what each binding is worth; it does not say who is
entitled to the pointer. That is one answer a frame, made by one pure
function (`arbitrate`, `src/core/Owner.cpp`, proved by `owner_check`
with no device) after every panel has drawn, and read by everything
that used to ask for itself: the resolve's mouse gate, the target of
the camera and the gestures, the hover, the tool's tag, and the gate
on typed keys. Before it, that question was asked five ways —
`WantCaptureMouse`, the world a panel found under the pointer, the
grab, the aim, `WantCaptureKeyboard` — each a little differently.

| owner | when | the engine reads |
| --- | --- | --- |
| `Aim` | a crosshair is on | everything; the panels are blind |
| (the latch) | a button went down and is not yet up, or came up this frame | whatever the press landed on, unchanged |
| `World` | a world's picture is under the pointer, nothing above it | the mouse, on that world: hover, pick, stroke, camera |
| `Panel` | a panel, a popup or a widget wants the pointer | no mouse binding; the keys and the pad still act on the window's world |
| `None` | nothing that listens | the mouse, for the app's own bindings |

Highest first, and the second row is the rule that matters: **a press
keeps the owner it landed on until every button is up, its release
frame included.** So a slider dragged across a world in a panel moves
the slider and no camera; a right-drag that leaves a world's panel
keeps turning that world rather than stopping at the edge. A world's picture inside
a panel beats the panel it sits in, since ImGui counts that window as
hovered. A crosshair beats even a latch; leaving it with a button
held decides afresh, and that press is then the new owner's.

**The hover is the target's alone.** Every frame, each world that is
not the target lets go of what it was hovering, so a pointer that
leaves one picture for another leaves no highlight behind it.

**The keys are the app's unless a text field has them** (ImGui's
`WantTextInput`, never `WantCaptureKeyboard`, which is also true while
any widget is held — a key pressed while dragging in a world's panel
was dropped). Under a crosshair nothing types. The gate applies to the
OS's events at `poll`; `PostEvent` is never gated.

## Camera modes and pointer styles

The camera is **Orbit** (turn about the focus, pan, zoom) or **Fly**
(turn about the eye, walk, rise, at a speed the wheel or the D-pad
scales). The pointer is a **Cursor** on the picture or a **Crosshair**
at its centre with the picture turning under it. Fly and Cursor are
mutually exclusive: `Camera(Fly)` brings the crosshair, `Pointer(Cursor)`
brings the orbit. Neither is a property of a device. A crosshair the
flight brought leaves with it, so Tab and Tab again is a round trip
back to the cursor; one asked for on its own outlives a flight. H goes
home from anywhere, a flight included: the orbit, the cursor, and the
view the app composed.

The pad's side follows the way a pad stands in for a mouse on a desk:
the right stick is the pointer, RT and LT its two buttons (a trigger
past a half is down, and edges like a button), the bumpers its wheel,
the left stick the other hand; face buttons are never chorded with a
stick. Start is left to the app for pause, as consoles have it.

| action | Orbit + Cursor | Orbit + Crosshair | Fly + Crosshair |
| --- | --- | --- | --- |
| turn | drag, right-drag · RT + RS, LT + RS | mouse · RS | mouse · RS |
| slide | Shift + drag, middle-drag · LS | W A S D · LS | W A S D · LS |
| depth | wheel · LB RB | wheel · LB RB | Q E · LB RB |
| fast / speed | | | Shift · L3 / wheel · D-pad ◂ ▸ |
| frame | 2× click, F | 2× click, F | 2× click, F |
| home | H | H | H |
| toggle camera | Tab · D-pad ▴ | Tab · D-pad ▴ | Tab · D-pad ▴ |
| toggle pointer | Ctrl+Tab · R3 | Ctrl+Tab, Esc · R3, B | Ctrl+Tab, Esc · R3, B |
| settings | F1 · Back | F1 · Back | F1 · Back |

Under the cursor the pad's right stick moves the SAME cursor the mouse
does, warped along in a window and fed to ImGui headless, and RT (or
A) is the mouse's left button to ImGui and the resolver alike: a
panel's checkbox, a hover and a pick behave the same from either device
(`cursor_check`). The bar lists what the hand in use does under the
state that is on — a mode's stroke first, then the camera, then the
way out — and not the click and the double-click, which are what a
click is everywhere; `bar_check` reads and shoots every state.
Under the crosshair the mouse is captured, ImGui is blind, both devices
turn the camera, and a press acts at the centre; a stroke there runs
from where the aim point was last frame to the centre, so a turn sweeps
it. Focus loss ends the crosshair, as it must: a window that lost focus
cannot show its own hidden cursor again.

Esc and B peel one layer a press: a mode's exit, then the crosshair,
then whatever the app bound.

## Gestures

Hover (no button down), pick (a release that never dragged past six
pixels), the double-click that frames (two primary presses within 0.3 s
and six pixels, on any device, timed by the frame's dt), the stroke and
the carry (a drag with the primary, to the active mode) — all from the
pointer's values, on the world the pointer means: the one the press
landed on until its release, else the one under the pointer, else the
window's, and the aimed one under a crosshair. A `Stroke` is a frame's
worth: two picture points, the view they were drawn through, what the
press began on, and a depth — the wheel or the triggers while carrying.

**A carry is a skewer.** The pointer's ray, from the eye through the
cursor, runs through the held thing, and the thing is rigid on it. At
the press the world records the grabbed point (the hit, else the
focus's depth under the pointer), its distance along the ray, and the
ray's frame: the camera's pose turned from its own line of sight onto
the ray. Every frame the button is down, the grabbed point is put back
that far along the ray as THIS frame's camera and pointer make it, and
the Stroke carries the step as a rigid motion — `pivot`, `move`, and
`turn`, the frame's rotation since last frame — which `Carry` applies:
the point is turned about the grabbed point, then carried. So a ball's
centre, a radius behind its surface, stays on the ray behind the
cursor whether the pointer sweeps or the camera turns, and a thing
with an orientation can turn by `turn` itself. The wheel slides it
along the skewer. The camera acts before the gestures for that reason.

Two carries came before and are what `modes_check` now fails on. The
first moved the thing by the pointer's own step, only on frames the
pointer moved: a stick pan left the ball 90 px behind the cursor. The
second held the grabbed point but only TRANSLATED the thing: the
surface point stayed on the cursor while the centre slid 21 px after a
sweep and 43 px after a look, which is the ball "moving relative to
the cursor" at some points of a circle.

**The button pressed last owns the pointer's motion.** Of two drags
whose buttons are both down, on the same hand, the later press reads
the motion and the earlier holds its button and reads still. So hold
with the left and orbit with the right; while the right drags, the
skewer stays where it was on the picture (the pointer's motion goes
into an offset kept after, so letting go of the orbit never lurches
the thing to the cursor), and the tool itself rests. Before this rule
the mode's drag, checked first, kept the motion, and a right-drag
while holding did nothing at all. A pad's trigger also presses the
mouse button it stands in for, so the order is kept per hand.

## The legend and the settings page

The legend is generated from the table for the device in hand — a row
shows its first binding the last resolve left alive — and placed where
each part is looked for, not strung along one bar:

- **Top-left, the tools**: the view menu and a palette of the modes,
  the one in hand lit, each pressable as its key is.
- **Bottom centre, what the hand does now**: the mode's stroke, the
  camera, home, and the way out — on a plate, at full strength, where
  the eye already is. When its words change (a new tool, a flight, the
  crosshair) its rim lights and fades, so a change is noticed without
  being read.
- **Top-right, the app's own actions**, one a line and quiet, ending
  with the flight and "all controls" (the settings page). The crosshair
  toggle is the view menu's; the strip lists it as the way OUT of the
  crosshair, since a captured mouse needs one.

An app with no world has no camera to describe: it gets no strip and
no flight, but its tools and its own keys are listed all the same.
**Esc never quits.** It backs out of one thing at a time — a tool, the
crosshair — and an app that bound it to quit made one press too many
close the window; closing the window or Cmd+Q quits.

The strip and the column cover the picture but let the pointer
through, and each is drawn, measured, then slid into place by its
vertices, so words that change never clip for the frame an auto-sized
window takes to catch up. The palette is drawn the same way with
invisible buttons laid over the rects it drew. One spelling
(`chip_for`) serves the legend and the page: keycaps a word, a mouse
glyph with its word beside it, pills for the pad.

F1 (Start) opens the page: every row of every context, its bindings on
both hands, a cell that captures the next control of that hand (a held
Shift/Ctrl/Alt or LB/RB wraps it; on an axis row two presses or a
trigger; on a two-axis row a stick, a button as a drag, or four
presses; Esc cancels, Backspace unbinds), a reset per row and for all,
and rows of one context binding one control the same way tinted with
the other's name. Changes go to `bindings.txt` beside `layout.ini`
under SDL's preference path, only the rows overridden, so untouched
rows follow the code:

```
# simview bindings — cloth
orbit.camera.turn = Drag(Mouse.Left), Drag(Mouse.Right) | Drag(Pad.A), Drag(Pad.B)
base.pause = Key.Return | -
fly.camera.slide = Axis2(Key.A,Key.D,Key.S,Key.W) | none
```

`context.action = keyboard side | pad side`; `-` leaves a side to the
code, `none` empties it; a line with no bar lands each binding on its
own hand; unknown lines are kept and rewritten. Precedence per row is
file over code (`Rebind`, or `Bind`'s own controls) over the engine's
defaults. Headless there is no file; the probe loads and saves the same
text.

## What changed, and why

Before this the camera mode was a property of the device (the mouse
orbited, Tab flew it, the pad flew always), `Tool::Cut/Drag` were the
cloth's words in the library, the pad was special-cased at every seam,
and dispatch was an if-chain. Now the mode is one state, every engine
action is bound on both hands, modes are the app's, and shadowing is
the rule — a table a check can enumerate rather than a chain it can
only exercise. Two consequences to know: an app's `Bind` callback runs
in the frame's build, one frame after the poll it used to run in; and
a stroke under a crosshair in orbit sweeps only past points off the
focus, since an orbit keeps its focus centred.
