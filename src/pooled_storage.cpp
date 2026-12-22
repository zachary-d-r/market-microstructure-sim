#include "pooled_storage.hpp"
#include <stdexcept>

PooledStorage::PooledStorage(std::size_t capacity) : pool(capacity)
{
}

bool PooledStorage::contains(OrderId id) const {
    return PooledStorage::OrderIndex.contains(id);
}

bool PooledStorage::canInsert() const {
    return !PooledStorage::pool.full();
}

std::optional<Price> PooledStorage::bestPrice(Side side) const {
    if (side == Side::Buy) {
        if (PooledStorage::Bids.empty()) { return std::nullopt; }
        return PooledStorage::Bids.begin()->first;
    }
    if (PooledStorage::Asks.empty()) { return std::nullopt; }
    return PooledStorage::Asks.begin()->first;
}

std::size_t PooledStorage::orderCount() const {
    return PooledStorage::OrderIndex.size();
}

std::size_t PooledStorage::levelCount() const {
    return PooledStorage::Bids.size() + PooledStorage::Asks.size();
}

Order *PooledStorage::find(OrderId id) {

    // Make sure the id exists
    std::unordered_map<OrderId, std::size_t>::iterator it = PooledStorage::OrderIndex.find(id);
    if (it == PooledStorage::OrderIndex.end()) { return nullptr; }

    // Return a pointer to the order
    std::size_t index = it->second;
    return &PooledStorage::pool.get(index).order;

}

Order &PooledStorage::front(Side side) {
    std::optional<Price> bestPrice = PooledStorage::bestPrice(side);
    if (bestPrice == std::nullopt) { throw std::invalid_argument("Price is empty..."); }
    
    if (side == Side::Buy) {
        std::size_t index = PooledStorage::Bids.begin()->second.front().value();
        return PooledStorage::pool.get(index).order;

    }
    else {
        std::size_t index = PooledStorage::Asks.begin()->second.front().value();
        return PooledStorage::pool.get(index).order;
    }

}

bool PooledStorage::insert(const Order &order) {

    // Check if the id exists
    if (PooledStorage::contains(order.id)) { return false; }

    std::optional<std::size_t> index = PooledStorage::pool.acquire(order);

    // Check whether pool acquisition succeeded
    if (index == std::nullopt) { return false; }

    // Insert the order into the appropriate price level
    PriceLevel &level = order.side == Side::Buy ? PooledStorage::Bids[order.price] : PooledStorage::Asks[order.price];
    level.pushBack(PooledStorage::pool, index.value());

    // Insert order ID and pool index into OrderIndex
    PooledStorage::OrderIndex.emplace(order.id, index.value());

    return true;
}

bool PooledStorage::erase(OrderId id) {
    std::unordered_map<OrderId, std::size_t>::iterator it = PooledStorage::OrderIndex.find(id);

    // Check if the id exists
    if (it == PooledStorage::OrderIndex.end()) { return false; }

    // Retrieve the pool index and the order
    std::size_t index = it->second;

    const OrderNode &order = PooledStorage::pool.get(index);
    Price price = order.order.price;
    Side side = order.order.side;

    // Remove the order node from the price level
    PriceLevel &level = side == Side::Buy ? PooledStorage::Bids.at(price) : PooledStorage::Asks.at(price);
    level.remove(PooledStorage::pool, index);

    // Release the slot back into the pool and remove id from OrderIndex
    PooledStorage::pool.release(index);
    PooledStorage::OrderIndex.erase(it);

    // Erase the price level if it is empty
    if (level.empty()) {
        if (side == Side::Buy) {
            PooledStorage::Bids.erase(price);
        }
        else {
            PooledStorage::Asks.erase(price);
        }
    }

    return true;
}