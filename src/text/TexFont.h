#pragma once

// A formula as a CHARACTER: every `$...$` run in a label becomes one
// private-use codepoint an ImGui font loader rasterizes at the baked
// size, so a title, a legend entry or a tooltip draws it as a glyph.

#include "Tex.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct ImFontLoader;

namespace sv {
namespace impl {

inline constexpr unsigned kTexFirstCodepoint = 0xE000;
inline constexpr unsigned kTexLastCodepoint = 0xF8FF;

struct TexTable {
    std::vector<std::string> formulas; // index = codepoint - first
    std::map<std::string, unsigned> known;
    // Rasterized once per (formula, pixel size), kept for the atlas
    // to re-ask after a rebuild.
    std::map<std::pair<unsigned, int>, TexBitmap> baked;
    bool acquired = false;
};

// Rewrite the `$...$` runs of `s` into codepoints, registering each
// formula. A run the parser refuses stays as it was written, with the
// sentence logged here, where the call that wrote it is on the stack.
std::string text_intern(TexTable &, const char *s);

void tex_table_release(TexTable &);

const ImFontLoader *tex_font_loader();

} // namespace impl
} // namespace sv
