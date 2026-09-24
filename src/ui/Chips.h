#pragma once

#include <simview/Input.h>
#include <simview/Types.h>

#include <string>
#include <vector>

namespace sv {

// One entry of the key bar or a settings cell: what to press, drawn a
// keycap a word or a glyph, then what it does. An empty chip ends a
// line; `hold` is a key held with the glyph's gesture.
struct Chip {
    std::vector<std::string> caps; // the words, as a check reads them
    std::vector<int> icons;        // Icons drawn in the caps' place
    std::string joiner = " ";      // between caps: " " or " + "
    std::string hold;
    int hold_icon = -1;
    std::string label;
    bool lit = false;
    // A mouse glyph alone is a guess at which button: spell it too.
    bool spelled = false;
    bool blank() const {
        return caps.empty() && icons.empty() && label.empty();
    }
};

// The legend in its three places: the palette (and each chip's mode),
// the app's actions, and what the hand does right now.
struct Legend {
    std::vector<Chip> tools, actions, hints;
    std::vector<int> tool_modes;
};

// The ONE spelling of a binding: the legend and the page agree by
// construction.
Chip chip_for(const Binding &, const char *label, bool lit);

// The chip's caps and label as one line, for a check to read.
std::string chip_text(const Chip &);

namespace impl {

// A keycap: the word centred on a rounded slab, a pill for a pad's,
// sized from the font so it sits on the text's own line.
void keycap(const char *word, bool round, bool lit);

// A run of chips, a line each time a blank one comes.
// `bright`: labels at full strength, for chips on a plate of their own.
void draw_chips(const std::vector<Chip> &, bool bright = false);

} // namespace impl
} // namespace sv
