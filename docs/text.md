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

## What it costs

A formula: a parse, a layout, a raster, once, in milliseconds. Drawn:
one glyph quad in the UI, one quad per label in the world. The math
font's `.clm2` is 1.3 MB of outlines in the binary. MicroTeX is 69
translation units under `-w`, a static archive the consumer links
beside `simview_imgui`.

## Not done, and why

- **Signed-distance labels.** A world label rasterized at 2x is crisp
  at the size it was made for and soft when the camera is far. An SDF
  is a different fill in the same rasterizer and a different fragment
  shader; the cache key already has room. Wait for a study that needs
  it.
- **A `depth = false` label.** Every pass in the table depth-tests; a
  label always on top wants a pass that does not, and a pass is a
  bigger change than a flag.
- **Plain Unicode text as a world label.** The same item with the
  reading face instead of the math font: the `.clm` door covers Latin,
  Greek and the math blocks, and `\text{}` covers the rest of what a
  label says. CJK through the item is a `TextLayout` this backend
  answers with nothing.
