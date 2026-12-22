#include "standard_storage.hpp"

#include <iterator>

bool StandardStorage::contains(OrderId id) const {
    return StandardStorage::OrderIndex.contains(id);
}

bool StandardStorage::canInsert() const {
    return true;
}

std::optional<Price> StandardStorage::bestPrice(Side side) const {
    if (side == Side::Buy) {
        if (StandardStorage::Bids.empty()) { return std::nullopt; }
        return StandardStorage::Bids.begin()->first;
    }
    if (StandardStorage::Asks.empty()) { return std::nullopt; }
    return StandardStorage::Asks.begin()->first;
}

std::size_t StandardStorage::orderCount() const {
    return StandardStorage::OrderIndex.size();
}

std::size_t StandardStorage::levelCount() const {
    return StandardStorage::Bids.size() + StandardStorage::Asks.size();
}

bool StandardStorage::insert(const Order &order) {
    if (StandardStorage::OrderIndex.contains(order.id)) { return false; }

    // Determine whether this is a buy or a sell order and get the appropriate list
    std::list<Order> &orderList = (order.side == Side::Buy) ? StandardStorage::Bids[order.price]
                                                            : StandardStorage::Asks[order.price];

    orderList.push_back(order);                                             // Append to the back of the level
    std::list<Order>::iterator orderLocation = std::prev(orderList.end());  // Iterator to the new order
    StandardStorage::OrderIndex.emplace(order.id, orderLocation);           // Index it by id

    return true;
}

bool StandardStorage::erase(OrderId id) {
    std::unordered_map<OrderId, std::list<Order>::iterator>::iterator orderIndexLocation =
        StandardStorage::OrderIndex.find(id);
    if (orderIndexLocation == StandardStorage::OrderIndex.end()) { return false; }

    std::list<Order>::iterator order = orderIndexLocation->second;
    const Price price = order->price;
    const Side side = order->side;
    std::list<Order> &orderList = (side == Side::Buy) ? StandardStorage::Bids.at(price)
                                                      : StandardStorage::Asks.at(price);

    orderList.erase(order);
    StandardStorage::OrderIndex.erase(orderIndexLocation);

    // Remove the price level if it is now empty
    if (orderList.empty()) {
        if (side == Side::Buy) { StandardStorage::Bids.erase(price); }
        else                   { StandardStorage::Asks.erase(price); }
    }

    return true;
}

Order *StandardStorage::find(OrderId id) {
    std::unordered_map<OrderId, std::list<Order>::iterator>::iterator orderIndexLocation =
        StandardStorage::OrderIndex.find(id);
    if (orderIndexLocation == StandardStorage::OrderIndex.end()) { return nullptr; }
    return &*orderIndexLocation->second;
}

Order &StandardStorage::front(Side side) {
    if (side == Side::Buy) { return StandardStorage::Bids.begin()->second.front(); }
    return StandardStorage::Asks.begin()->second.front();
}
