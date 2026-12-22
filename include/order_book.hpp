#pragma once

// Part 1: deterministic price-time-priority (FIFO) limit order book.

#include "types.hpp"
#include <list>
#include <map>
#include <unordered_map>
#include <iterator>
#include <optional>

// Order book data type
class OrderBook {
private:
    std::map<Price, std::list<Order>, std::greater<Price>> Bids;         // We have a map that maps price to a list of orders at that price for bids
    std::map<Price, std::list<Order>, std::less<Price>> Asks;            // We have a map that maps price to a list of orders at that price for asks
    std::unordered_map<OrderId, std::list<Order>::iterator> OrderIndex;  // This is a hash for order ids, that give us the location of that order in memory

    bool canMatch(const Order &order) const;

public:
    bool validateOrder(const Order &order) const;        // Make sure our order is a valid order
    bool containsOrder(OrderId id) const;
    bool addRestingOrder(const Order &order);            // Add a resting limit order to the order book
    OrderResult cancelOrder(OrderId id);                        // Cancel an existing order
    OrderResult submitOrder(Order order);                // Submit an order
    OrderResult modifyOrder(OrderId id, Price newPrice, Quantity newQuantity);  // Modify an existing order

    std::optional<Price> bestBid() const;                // Return the best bid price
    std::optional<Price> bestAsk() const;                // Return the best ask price
    std::optional<Price> spread() const;                 // Return the spread price
    std::optional<double> midprice() const;               // Retrun the mid price

    std::size_t activeOrderCount() const;
    std::size_t priceLevelCount() const;

};