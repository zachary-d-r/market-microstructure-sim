#pragma once

#include "types.hpp"

#include <concepts>
#include <cstddef>
#include <optional>

template <typename S>
concept OrderBookStorage =
    requires(S &storage, const S &constStorage, const Order &order, OrderId id, Side side) {
        { constStorage.contains(id) } -> std::same_as<bool>;
        { constStorage.canInsert() } -> std::same_as<bool>;
        { constStorage.bestPrice(side) } -> std::same_as<std::optional<Price>>;
        { constStorage.orderCount() } -> std::same_as<std::size_t>;
        { constStorage.levelCount() } -> std::same_as<std::size_t>;
        { storage.insert(order) } -> std::same_as<bool>;
        { storage.erase(id) } -> std::same_as<bool>;
        { storage.find(id) } -> std::same_as<Order *>;
        { storage.front(side) } -> std::same_as<Order &>;
    };
