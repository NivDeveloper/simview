// Built without SIMVIEW_MODELS: the model surface is all there, a load
// says what is missing by name, and the empty handle answers nothing.
#include "harness/Harness.h"

#include <simview/simview.h>

#include <cstring>
#include <string>

int main() {
    harness::begin();
    using namespace sv;

    impl::Model m = impl::model_load(impl::World{}, "any.glb", {});
    CHECK(!m);
    CHECK(std::string(LastError()).find("SIMVIEW_MODELS") != std::string::npos);

    sv::Model sugar(m);
    CHECK(!sugar);
    CHECK_EQ(sugar.ClipCount(), 0);
    CHECK_EQ(sugar.PartCount(), 0);
    CHECK(std::strcmp(sugar.PartName(0), "") == 0);
    CHECK(!impl::model_show_part(m, 0, false));

    return check::summary("model_off");
}
