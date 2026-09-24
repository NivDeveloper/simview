# cloth — a hanging sheet you can cut

A square of cloth hangs by its top edge, or by its two corners, with a
rounded cube in front of it. In the cut mode, drag across the cloth
and every spring the stroke crosses is gone. In the drag mode, grab
the cube and it rides the pointer's ray, turning as the ray turns,
through the cloth if you like. In the move mode the camera holds still
and the sticks (or the keys) move and turn the cube. A spring
stretched past its limit tears on its own, so a slit runs on under the
cloth's weight.

```sh
make          # configures and builds; needs g++-16 for -freflection
./build/cloth
```

| | keyboard and mouse | gamepad |
| --- | --- | --- |
| pick a tool: view, cut, drag, move | 1 2 3 4 | B, X, Y, D-pad ◂ |
| use the tool | left-drag | RT + right stick |
| orbit, under view, cut, drag | right-drag, even mid-drag | LT + right stick |
| move: across the view | W A S D | left stick |
| move: nearer, further | Q, E | LT, RT |
| move: turn, roll | arrows; Z, X | right stick; LB, RB |
| move: square it up | T | A |
| pan | Shift + drag, middle-drag | left stick |
| zoom | wheel | LB RB |
| orbit about what is under the pointer | F, double-click | double RT |
| go home | H | |
| fly, and back | Tab, Tab | D-pad up |
| pause, restart, mend | Space, R, M | Start, D-pad ▾, D-pad ▸ |
| hide the cube | B | |
| rebind anything | F1 | Back |

The tool in hand is lit in the palette at the top left and named
beside the pointer, and the strip at the bottom lists what it does;
Esc (B) always goes back to view. While dragging the cube, the wheel
(the bumpers) slides it along the pointer's ray. The cloth collides
with the rounded box as it is turned: in the cube's own frame, a
particle nearer the shrunk inner box than the rounding radius is put
back out along its offset. The sim runs at sixty ticks a second.

## How it is built

The cloth is a grid of particles joined by six spring families:
structural to the four neighbours, shear across the two diagonals, bend
two steps away. Each family is one mask tensor, so cutting a spring is
writing a zero, and tearing is the same mask multiplied by a stretch
test. The step is position-based dynamics: predict under gravity, pull
every spring toward its rest length a few times over with every pull a
stencil over the grid, collide with the floor and the ball, read the
velocity off the move. The pulls are averaged per particle and
over-relaxed, and a tick is split into substeps, which is what holds a
hanging cloth within a few percent. The share each particle takes of a
pull and the tear test are once a tick, since the springs only change
between ticks: a hundred particles a side runs at fifteen milliseconds
a tick, forty at one.

The picture is two `Wire` items over one positions Sync, one per
structural family, each masked by that family's own tensor. The cut and
the drag are two modes the example declares: the cut mode's stroke
callback tests every spring's segment against the stroke through the
frame's own copy of the positions and queues the crossings for the
sim's next tick; the drag mode's carry callback moves the ball. The sim
runs on the host, which is what makes a cut exact and immediate.
