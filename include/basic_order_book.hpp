#pragma once

/* 
BasicOrderBook holds all financial logic: validation, matching, the
modification rules and the top-of-book queries. Everything that touches the
containers is delegated to Storage (see order_book_storage.hpp). The usual
book is the alias OrderBook = BasicOrderBook<StandardStorage> in
order_book.hpp.

Template definitions live in this header so they are visible wherever the
template is instantiated.
*/

#include "order_book_storage.hpp"
#include "types.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

template <OrderBookStorage Storage>
class BasicOrderBook {
private:
    Storage storage;

    bool canMatch(const Order &order) const;

public:
    BasicOrderBook() = default;

    // For storage that needs arguments, e.g. a pool capacity:
    //   BasicOrderBook<PooledStorage> book(std::in_place, 100'000);
    template <typename... Args>
    explicit BasicOrderBook(std::in_place_t, Args &&...args) : storage(std::forward<Args>(args)...) {}

    bool validateOrder(const Order &order) const;        // Make sure our order is a valid order
    bool containsOrder(OrderId id) const;
    bool addRestingOrder(const Order &order);            // Add a resting limit order to the order book
    OrderResult cancelOrder(OrderId id);                 // Cancel an existing order
    OrderResult submitOrder(Order order);                // Submit an order
    OrderResult modifyOrder(OrderId id, Price newPrice, Quantity newQuantity);  // Modify an existing order

    std::optional<Price> bestBid() const;                // Return the best bid price
    std::optional<Price> bestAsk() const;                // Return the best ask price
    std::optional<Price> spread() const;                 // Return the spread price
    std::optional<double> midprice() const;              // Return the mid price

    std::size_t activeOrderCount() const;
    std::size_t priceLevelCount() const;

    std::optional<Side> getOrderSide(OrderId id);
};

/*
Check our order, if it is an order for a quantity greater than 0, and the price is greater than 0, and the ID is unique, return true
as this is a valid order. Else, return false.
*/
template <OrderBookStorage Storage>
bool BasicOrderBook<Storage>::validateOrder(const Order &order) const {
    return (order.quantity > 0 &&
            !BasicOrderBook<Storage>::storage.contains(order.id) &&
            (order.side == Side::Buy || order.side == Side::Sell) &&
            ((order.orderType == OrderType::Limit && order.price > 0) || (order.orderType == OrderType::Market && order.price == 0)));
}

/*
This will add a resting order to the order book. We take in a reference to the order, and will return true or false if we succeed or fail.
Fails if the order is invalid, is a market order, or the storage has no room.
*/
template <OrderBookStorage Storage>
bool BasicOrderBook<Storage>::addRestingOrder(const Order &order) {
    if (!validateOrder(order) || order.orderType == OrderType::Market) { return false; }
    if (!BasicOrderBook<Storage>::storage.canInsert()) { return false; }
    return BasicOrderBook<Storage>::storage.insert(order);
}

// Return the best bid PRICE. If there are no bids, return nullopt.
template <OrderBookStorage Storage>
std::optional<Price> BasicOrderBook<Storage>::bestBid() const {
    return BasicOrderBook<Storage>::storage.bestPrice(Side::Buy);
}

// Return the best ask PRICE. If there are no asks, return nullopt.
template <OrderBookStorage Storage>
std::optional<Price> BasicOrderBook<Storage>::bestAsk() const {
    return BasicOrderBook<Storage>::storage.bestPrice(Side::Sell);
}

// Return the spread of the order book
template <OrderBookStorage Storage>
std::optional<Price> BasicOrderBook<Storage>::spread() const {
    std::optional<Price> ask = bestAsk();
    std::optional<Price> bid = bestBid();

    if (!ask.has_value() || !bid.has_value()) { return std::nullopt; }

    return ask.value() - bid.value();
}

// Return the midprice of our order book
template <OrderBookStorage Storage>
std::optional<double> BasicOrderBook<Storage>::midprice() const {
    std::optional<Price> ask = bestAsk();
    std::optional<Price> bid = bestBid();

    if (!ask.has_value() || !bid.has_value()) { return std::nullopt; }

    return (static_cast<double>(ask.value()) + static_cast<double>(bid.value())) / 2;
}

// Cancel an order with the orderID. Accepted if the order was resting.
template <OrderBookStorage Storage>
OrderResult BasicOrderBook<Storage>::cancelOrder(OrderId id) {
    OrderResult result;
    result.orderAccepted = BasicOrderBook<Storage>::storage.erase(id);
    return result;
}

template <OrderBookStorage Storage>
bool BasicOrderBook<Storage>::canMatch(const Order &order) const {

    if (order.quantity <= 0) { return false; }

    if (order.side == Side::Buy) {
        std::optional<Price> ask = bestAsk();
        return (ask.has_value() && (order.orderType == OrderType::Market || order.price >= ask.value()));
    }
    else if (order.side == Side::Sell) {
        std::optional<Price> bid = bestBid();
        return (bid.has_value() && (order.orderType == OrderType::Market || order.price <= bid.value()));
    }

    return false;

}

template <OrderBookStorage Storage>
OrderResult BasicOrderBook<Storage>::submitOrder(Order order) {

    OrderResult result;

    // Make sure we have a valid order
    result.orderAccepted = validateOrder(order);
    if (!result.orderAccepted) { return result; }

    // Capacity is checked before any matching. 
    if (order.orderType == OrderType::Limit && !BasicOrderBook<Storage>::storage.canInsert()) {
        result.orderAccepted = false;
        return result;
    }

    const Side restingSide = (order.side == Side::Buy) ? Side::Sell : Side::Buy;

    while (canMatch(order)) {

        // Get the resting order that we need to match our trade
        Order &resting_order = BasicOrderBook<Storage>::storage.front(restingSide);

        // Create trade record and set order quantities
        Quantity executed_quantity = std::min(order.quantity, resting_order.quantity);
        Trade trade = {resting_order.id, order.id, resting_order.price, executed_quantity, order.side};
        result.trades.push_back(trade);

        order.quantity = order.quantity - executed_quantity;
        resting_order.quantity = resting_order.quantity - executed_quantity;

        if (resting_order.quantity == 0) { cancelOrder(resting_order.id); }  // Remove our order if the resting order quantity is 0
    }

    if (order.orderType == OrderType::Limit && order.quantity > 0) { addRestingOrder(order); }

    return result;

}

template <OrderBookStorage Storage>
OrderResult BasicOrderBook<Storage>::modifyOrder(OrderId id, Price newPrice, Quantity newQuantity) {

    OrderResult result;

    // Make sure the order exists and get its location
    Order *order = BasicOrderBook<Storage>::storage.find(id);
    if (order == nullptr) { return result; }

    // Validate our new order
    if (!(newQuantity > 0 && newPrice > 0)) { return result; }

    // First, if we just decreased our quantity, order priority is maintained
    if ((newQuantity <= order->quantity) && (order->price == newPrice)) {
        order->quantity = newQuantity;
        result.orderAccepted = true;
        return result;
    }

    // Change the order, cancel the old one, and submit the new one.
    Order newOrder = *order;
    newOrder.price = newPrice;
    newOrder.quantity = newQuantity;
    cancelOrder(newOrder.id);
    return submitOrder(newOrder);

}

template <OrderBookStorage Storage>
bool BasicOrderBook<Storage>::containsOrder(OrderId id) const {
    return BasicOrderBook<Storage>::storage.contains(id);
}

template <OrderBookStorage Storage>
std::size_t BasicOrderBook<Storage>::activeOrderCount() const {
    return BasicOrderBook<Storage>::storage.orderCount();
}

template <OrderBookStorage Storage>
std::size_t BasicOrderBook<Storage>::priceLevelCount() const {
    return BasicOrderBook<Storage>::storage.levelCount();
}

template <OrderBookStorage Storage>
std::optional<Side> BasicOrderBook<Storage>::getOrderSide(OrderId id) {
    Order *order = storage.find(id);
    
    if (order == nullptr) {
        return std::nullopt;
    }

    return order->side;
}