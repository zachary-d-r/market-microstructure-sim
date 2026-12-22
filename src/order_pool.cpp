#include "order_pool.hpp"
#include <stdexcept>

OrderPool::OrderPool(std::size_t capacity) : storage(capacity), occupied(capacity, false) {
    this->freeSlots.reserve(capacity);

    for (std::size_t i = capacity; i > 0; i--) {
        this->freeSlots.push_back(i - 1);
    }
}

bool OrderPool::isOccupied(std::size_t index) const {
    if (index >= OrderPool::capacity() || !OrderPool::occupied[index]) { return false; }
    return true;
}

std::optional<std::size_t> OrderPool::acquire(const Order &order) {
    if (OrderPool::freeSlots.empty()) { return std::nullopt; }  // Check if free slots is empty

    // Retrieve the last available index from free slots
    std::size_t index = OrderPool::freeSlots.back();
    OrderPool::freeSlots.pop_back();

    // Copy the incoming order into storage at that index and mark it as occupied
    OrderPool::storage[index].order = order;
    OrderPool::storage[index].previous = INVALID_INDEX;
    OrderPool::storage[index].next = INVALID_INDEX;
    OrderPool::occupied[index] = true;

    return index;

}

bool OrderPool::release(std::size_t index) {
    if (!OrderPool::isOccupied(index)) { return false; }  // Check if our index is in the supported bounds and our index is occupied

    // Mark the slot as unoccupied and push the index onto freeslots
    OrderPool::occupied[index] = false;
    OrderPool::freeSlots.push_back(index);

    return true;
}

std::size_t OrderPool::capacity() const {
    return OrderPool::storage.size();
}

std::size_t OrderPool::size() const {
    return OrderPool::capacity() - OrderPool::freeSlots.size();
}

bool OrderPool::empty() const {
    return OrderPool::size() == 0;
}

bool OrderPool::full() const {
    return OrderPool::freeSlots.empty();
}

OrderNode &OrderPool::get(std::size_t index) {
    if (!OrderPool::isOccupied(index)) {
        throw std::out_of_range("Invalid or unoccupied pool index...");
    }

    return OrderPool::storage[index];

}

const OrderNode &OrderPool::get(std::size_t index) const {
    if (!OrderPool::isOccupied(index)) {
        throw std::out_of_range("Invalid or unoccupied pool index...");
    }

    return OrderPool::storage[index];

}