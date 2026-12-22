#pragma once

#include "types.hpp"
#include "order_pool.hpp"
#include "price_level.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>

class PooledStorage {
private:
    OrderPool pool;

    std::map<Price, PriceLevel, std::greater<Price>> Bids;
    std::map<Price, PriceLevel, std::less<Price>> Asks;

    std::unordered_map<OrderId, std::size_t> OrderIndex;

public:
    explicit PooledStorage(std::size_t capacity);

    PooledStorage(const PooledStorage &) = delete;
    PooledStorage &operator=(const PooledStorage &) = delete;
    PooledStorage(PooledStorage &&) = delete;
    PooledStorage &operator=(PooledStorage &&) = delete;

    // Queries
    bool contains(OrderId id) const;
    bool canInsert() const;
    std::optional<Price> bestPrice(Side side) const;
    std::size_t orderCount() const;
    std::size_t levelCount() const;

    // Mutation and access
    bool insert(const Order &order);
    bool erase(OrderId id);
    Order *find(OrderId id);
    Order &front(Side side);
};