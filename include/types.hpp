#pragma once

// Core types shared across the project.
// See roadmap Part 1: integer ticks, OrderId, Side, MsgType, fixed-size event.

#include <cstdint>
#include <vector>
#include "order_book.hpp"

using OrderId  = std::uint32_t;  // Uniquley identifies an order
using Price    = std::int64_t;   // Represents a price in integer ticks
using Quantity = std::int32_t;   // Represents a number of shares


// TODO: define your types here.

// An enum class that defiens the Buy and Sell types. This is used for buy/sell side orders
enum class Side : std::uint8_t {
    Buy,
    Sell
};

// This is how we define an order
struct Order {
    OrderId id;
    Price price;
    Quantity quantity;
    Side side;
};

struct Trade {
    OrderId makerOrderId;
    OrderId takerOrderId;
    Price price;
    Quantity quantity;
    Side takerSide;
};

struct OrderResult {
    bool orderAccepted = false;
    std::vector<Trade> trades;
};