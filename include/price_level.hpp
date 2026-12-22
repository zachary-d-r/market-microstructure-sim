#pragma once

#include "order_pool.hpp"
#include "order_node.hpp"
#include <cstddef>
#include <optional>

class PriceLevel {
private:
    std::size_t head = INVALID_INDEX;
    std::size_t tail = INVALID_INDEX;
    std::size_t orderCount = 0;

public:
    PriceLevel() = default;

    void pushBack(OrderPool &pool, std::size_t index);
    void remove(OrderPool &pool, std::size_t index);

    std::optional<std::size_t> front() const;
    std::optional<std::size_t> back() const;

    std::size_t size() const;
    bool empty() const;
};