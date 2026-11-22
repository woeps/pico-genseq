#pragma once

#include <cstdint>

namespace common {

    // Playing order for set traversal (header-only so core0 state and the
    // core1 snapshot can use it without pulling in the set classes).
    enum class PlayingOrder : uint8_t {
        FORWARDS,
        BACKWARDS,
        PENDULUM,
        RANDOM,
    };

}  // namespace common
