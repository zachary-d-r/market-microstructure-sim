#pragma once

/*
Storage policy for BasicOrderBook built on standard containers.

Bids and asks are price-sorted maps of FIFO lists, and an OrderId hash map
points at each resting order's list node. This is exactly the layout the
order book used before the policy refactor; only the code that touches the
containers lives here now. All financial logic (validation, matching,
modification rules) stays in BasicOrderBook.

See order_book_storage.hpp for the interface every storage policy provides.
*/

#include "types.hpp"

#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>

class StandardStorage {
private:
    std::map<Price, std::list<Order>, std::greater<Price>> Bids;         // Price -> FIFO queue, best (highest) bid first
    std::map<Price, std::list<Order>, std::less<Price>> Asks;            // Price -> FIFO queue, best (lowest) ask first
    std::unordered_map<OrderId, std::list<Order>::iterator> OrderIndex;  // OrderId -> location of the resting order

public:
    StandardStorage() = default;

    StandardStorage(const StandardStorage &) = delete;
    StandardStorage &operator=(const StandardStorage &) = delete;
    StandardStorage(StandardStorage &&) noexcept = default;
    StandardStorage &operator=(StandardStorage &&) noexcept = default;

    // Queries
    bool contains(OrderId id) const;
    bool canInsert() const;                          // Always true: standard containers grow on demand
    std::optional<Price> bestPrice(Side side) const; // Best resting price on that side of the book
    std::size_t orderCount() const;
    std::size_t levelCount() const;

    // Mutation
    bool insert(const Order &order);                 // Append to the back of its price level
    bool erase(OrderId id);                          // Remove; drops the level if it becomes empty
    Order *find(OrderId id);                         // nullptr if not resting
    Order &front(Side side);                         // Oldest order at the best price; side must be non-empty
};
