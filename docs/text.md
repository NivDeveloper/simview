# Formulas

How a label carries TeX, on a plot and in a world, and what it costs.
The decision record; `CLAUDE.md` carries the invariant.

## The shape

Three parts, one rasterizer, two consumers.

**MicroTeX is the parser and the layout engine, and nothing else.**
The openmath rewrite (pinned by hash, MIT) turns a TeX string into a
box tree over the MATH table of an OpenType math font and then walks
the tree calling an abstract `Graphics2D`. Its Cairo, Qt and Skia
backends are implementations of that interface and none of them is
here. Built in path mode (`GLYPH_RENDER_TYPE=1`), the glyph OUTLINES
come out of the `.clm2` font data, so the whole platform contract is a
path filler: `moveTo`, `lineTo`, `quadTo`, `cubicTo`, `fillPath`, plus
`fillRect` for a fraction bar and `drawLine` for a rule. No FreeType,
no system font, no font engine.

**`src/text/` owns the pixels.** `Raster.h` is a coverage rasterizer
of the accumulation kind (every edge deposits its signed area, one
prefix sum resolves it), free of every SDK type so `raster_check`
proves it with no device. `Tex.cpp` is the `Graphics2D` over it — an
affine transform, a path, and a max-composite into one 8-bit mask —
and the process-wide font: Latin Modern Math, embedded by CMake from
the pinned checkout as Roboto and Cousine are, so an installed binary
draws a formula with no font on disk. A formula is parsed, laid out
and rasterized ONCE per (string, pixel size). Colour is not in the
key: the bitmap is coverage and whoever draws it tints it, which keeps
`ui_theme` the one place a colour is chosen.

**The UI stratum: a formula is a character.** `TexFont.cpp` is an
`ImFontLoader`, the hook `imgui_freetype` uses, merged into both faces
as a source that claims a private-use range (U+E000 on; 6400 slots,
all in the BMP so 16-bit `ImWchar` holds them). At registration —
plot title, axis label, series name, panel title, widget label — every
`$...$` run is rewritten into one codepoint by `text_intern`, and from
then on the formula flows through `CalcTextSize`, the atlas and the
backend's texture upload with nobody the wiser. This is what puts it
in the legend, the tooltip and the rotated y-axis label at no cost per
site: ImPlot draws those from the strings it was handed and a texture
cannot be injected into them, but a character can. A new bake size
(DPI, theme font size) calls the loader again.

**The world stratum: a `Labels` item.** One file, `src/world/Label.cpp`,
the shape of `Wire`: positions are a channel (host, `Sync`, or a
producer's buffer through the door), the texts are fixed. Each is
rasterized at registration into the item's own atlas — an nvrhi R8
texture, shelf-packed — and drawn as a camera-facing quad sized in
POINTS in the overlay pass, hanging from its anchor by a point offset
and taking the anchor's depth, so geometry in front hides it. Points,
not pixels: the view carries the display's density (the target's
pixels over the rect's points), so a 24-point label on a retina
display is 48 pixels tall and reads as the UI's text does — the first
draw was in pixels, and every label was half its size with hairline
strokes on the machine it was written on. The bitmap is rasterized at
2x so that display sees it crisp. The
world's pipeline cache learned a texture slot for it
(`WorldItemOps::texture_count`): sampled textures sit after the
storage buffers, one sampler after them. Reusing ImGui's atlas would
have meant wrapping the backend's `VkImage` in nvrhi; two atlases and
one rasterizer is the cheaper seam.

**Three placements, one item.** `LabelDesc::place` chooses. `Screen`
is the caption above: faces the camera, sized in points, coverage.
`Billboard` faces the camera with a WORLD height, so it shrinks with
distance. `Placard` is a rectangle in the world, spanned by an up and
a normal, with a world height: you orbit it, it foreshortens, and
from behind it reads mirrored back to sense. Both world placements
draw in the transparent pass, depth-tested and sorted with the rest;
a placard has bounds the world culls by and a `pick` hook, so it can
be clicked and followed like a point.

**The world placements sample a distance field, not coverage.** A
bitmap magnified ten times goes soft; a field does not. msdfgen's
core (hash-pinned, MIT, no `ext/`, no FreeType) makes a three-channel
field over the formula's OUTLINES — and the outlines are exactly what
MicroTeX already hands the rasterizer, so `Tex.cpp` has a second
`Graphics2D` that COLLECTS contours into one `msdfgen::Shape` instead
of filling them. Every symbol is a contour (the letters, ∑ and ∫ at
display size, the radical sign, the extensible delimiters), every
rule a rectangle, so the whole formula is one shape and the field is
made once over it at 48 pixels an em with a 6-pixel range. Overlaps —
the radical's rule over its sign, an accent over its base — are
unioned by msdfgen's overlap support. Orientation is settled PER
FILL, one glyph or one rule at a time, not over the whole shape: an
extensible arrow is stacked extender glyphs that overlap without
nesting, and `orientContours` read over all of them reversed some and
filled the field with a blob the size of the label (`tex_check`
stands a placard of one `\xrightarrow` and asks that it stay mostly
background). A sliver — a hairline helper rule under half a pixel of
mean thickness — is dropped as it closes, since it fills as nothing
and fields as anything. The label atlas is sized to its contents
(each side the power of two that holds them, to 4096), so a long
line is not lost to a fixed square. The
fragment shader takes the median of the three channels against a
range derived from `fwidth`, so the edge is one pixel soft at any
magnification; `tex_check` flies to a placard until its radical fills
the window and asks for the bar as ONE run with shades at its edge.
The atlas is RGBA8 for both kinds: coverage in every channel, a field
in three.

## Rules

- **A formula is static.** Numbers that change every frame go beside
  it in plain text in the mono face, as the readout rule already says.
  A formula that changes each frame is a new formula each frame; the
  table refuses past the private-use block and says so.
- **A bad formula is a refusal at registration**, where the caller's
  line is still on the stack: the sentence names the formula and the
  parser's reason, the label keeps its source as plain text, and a
  world label draws its source through `\text{}`.
- **A formula taller than the line overlaps the next row** rather than
  growing it. ImGui text is single-line height. A `\frac` in an axis
  label is fine; a `\frac` in a slider's label collides with the row
  below. A limit, stated.
- **The font registry is process-wide.** MicroTeX keeps one; it is
  the one static this engine admits, initialised by the first holder
  (an App's table, a labels item) and released with the last.
- **The parser throws; the impl does not.** `tex_raster` is the
  boundary: every exception becomes a `false` and a sentence.
- **What MicroTeX does not know it prints as text**, without an error:
  `\hbar` and `\slashed` come out as the words. Use `\hslash` and
  `\not{p}`. Everything the `dirac` showcase uses — `pmatrix`, an
  `array` with `\hline` and a `|` rule, `cases`, `\underbrace`,
  `\xrightarrow`, `\boxed`, `\vdots`/`\ddots`, `\operatorname`,
  `\mathbb`, `\boldsymbol`, `\left\{`, `\lfloor` — it does.

## What it costs

A formula: a parse, a layout, a raster, once, in milliseconds. Drawn:
one glyph quad in the UI, one quad per label in the world. The math
font's `.clm2` is 1.3 MB of outlines in the binary. MicroTeX is 69
translation units under `-w`, a static archive the consumer links
beside `simview_imgui`.

## Not done, and why

- **A distance field for the SCREEN placement.** Coverage at 2x is
  crisp at the size a caption is made for; a field would let one
  bitmap serve every theme font size, at the cost of the rounder
  corners a field gives small text. Not worth it until a caption is
  drawn at several sizes.
- **A `depth = false` label.** Every pass in the table depth-tests; a
  label always on top wants a pass that does not, and a pass is a
  bigger change than a flag.
- **Plain Unicode text as a world label.** The same item with the
  reading face instead of the math font: the `.clm` door covers Latin,
  Greek and the math blocks, and `\text{}` covers the rest of what a
  label says. CJK through the item is a `TextLayout` this backend
  answers with nothing.
