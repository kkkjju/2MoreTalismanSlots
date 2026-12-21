#pragma once

#include "slots.hpp"
#include <cstdint>

namespace sixslots {

// A blank slot and a failed attempt to hide its icon are different states.
// Each movie clip can become available on a different Scaleform frame.
struct GridIconState {
    Item requested;
    bool applied{};
    std::uint64_t retry_at{};

    template<class Render>
    void sync(Item item, std::uint64_t now, bool refresh, Render render) {
        if (!refresh && requested == item && ((applied && !item) || now < retry_at)) return;
        requested = item;
        applied = render(item);
        retry_at = now + (applied ? 1500 : 125);
    }
};

}
