#pragma once
#include <vector>
#include "types.hpp"

class OrderPool {
private:
    std::vector<Order> storage;
    std::vector<std::size_t> freeSlots;
    std::vector<bool> occupied;

public:
    explicit OrderPool(std::size_t capacity);
    std::optional<std::size_t> acquire(const Order &order);
    bool release(std::size_t index);
    Order &get(std::size_t index);
    const Order &get(std::size_t index) const;
    bool isOccupied(std::size_t index) const;
    std::size_t capacity() const;
    std::size_t size() const;
    bool empty() const;
    bool full() const;

    OrderPool(const OrderPool &) = delete;
    OrderPool &operator=(const OrderPool &) = delete;

    OrderPool(OrderPool &&) = delete;
    OrderPool &operator=(OrderPool &&) = delete;
};