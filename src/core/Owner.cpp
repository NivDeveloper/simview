// The arbitration: the previous frame's answer and this frame's facts
// in, this frame's answer out. docs/input.md, "Who owns the pointer".

#include "Owner.h"

namespace sv {
namespace impl {

Ownership arbitrate(const Ownership &was, const OwnerFacts &now) {
    const bool keys = now.aimed || !now.typing;
    if (now.aimed)
        return {Owner::Aim, now.aimed, now.buttons, keys};

    // The release frame is still the press's: it ends what it began.
    if (was.held && was.pointer != Owner::Aim)
        return {was.pointer, was.world, now.buttons, keys};

    if (now.under)
        return {Owner::World, now.under, now.buttons, keys};
    return {now.panel ? Owner::Panel : Owner::None, nullptr, now.buttons,
            keys};
}

} // namespace impl
} // namespace sv
