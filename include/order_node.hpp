#pragma once

#include "types.hpp"
#include <cstddef>
#include <limits>

inline constexpr std::size_t INVALID_INDEX = std::numeric_limits<std::size_t>::max();

struct OrderNode {
    Order order;
    std::size_t previous = INVALID_INDEX;
    std::size_t next = INVALID_INDEX;
};