#include "order_book.hpp"
#include <list>
#include <map>
#include <unordered_map>

/*
Check our order, if it is an order for a quantity greater than 0, and the price is greater than 0, and the ID is unique, return true
as this is a valid order. Else, return false.
*/
bool OrderBook::validateOrder(const Order &order) const {
    return (order.quantity > 0 &&
            !OrderBook::OrderIndex.contains(order.id) &&
            (order.side == Side::Buy || order.side == Side::Sell) &&
            ((order.orderType == OrderType::Limit && order.price > 0) || (order.orderType == OrderType::Market && order.price == 0)));
}

/*
This will add a resting order to the order book. We take in a reference to the order, and will return true or false if we succeed or fail
*/
bool OrderBook::addRestingOrder(const Order &order) {
    if (!validateOrder(order) || order.orderType == OrderType::Market) { return false; }  // Make sure this is a valid order

    std::list<Order>  &orderList = (order.side == Side::Buy) ? Bids[order.price] : Asks[order.price];  // Determine whether this is a buy or a sell order and store refrence to the appropriate list
    
    orderList.push_back(order);  // Append the order to the back of the appropriate list
    std::list<Order>::iterator orderLocation = std::prev(orderList.end());  // Assign our iterator to our new order
    OrderIndex.emplace(order.id, orderLocation);  // Store the iterator in the OrderIndex hash map

    return true;

}

// Return the best bid PRICE. If the list is empty, we return the nulloptional value.
std::optional<Price> OrderBook::bestBid() const {
    if (Bids.empty()) { return std::nullopt; }
    return Bids.begin()->first;
}

// Return the best ask PRICE. If the list is empty, we return the nulloptional value.
std::optional<Price> OrderBook::bestAsk() const {
    if (Asks.empty()) { return std::nullopt; }
    return Asks.begin()->first;
}

// Return the spread of the orderbook
std::optional<Price> OrderBook::spread() const {
    std::optional<Price> ask = bestAsk();
    std::optional<Price> bid = bestBid();

    if (!ask.has_value() || !bid.has_value()) { return std::nullopt; }
    
    return ask.value() - bid.value();
}

// Return the midprice of our order book
std::optional<double> OrderBook::midprice() const {
    std::optional<Price> ask = bestAsk();
    std::optional<Price> bid = bestBid();

    if (!ask.has_value() || !bid.has_value()) { return std::nullopt; }
    
    return (static_cast<double>(ask.value()) + static_cast<double>(bid.value())) / 2;
}

// Cancel an order with the orderID. Returns true if successful, false if order does not exist
OrderResult OrderBook::cancelOrder(OrderId id) {
    OrderResult result;
    std::unordered_map<OrderId, std::list<Order>::iterator>::iterator orderIndexLocation = OrderIndex.find(id);  // Locate our order in the order index.

    if (orderIndexLocation == OrderIndex.end()) { return result; }  // Return false if our order does not exist
    
    // Now, retrieve the stored linked list iterator and erase the order
    std::list<Order>::iterator order = orderIndexLocation->second;
    std::list<Order>  &orderList = (order->side == Side::Buy) ? Bids.at(order->price) : Asks.at(order->price); 

    Price price = order->price;
    Side side = order->side;

    orderList.erase(order);
    OrderIndex.erase(orderIndexLocation);

    // Check if a price level is empty, and remove it if it is
    if (orderList.empty()) {
        if (side == Side::Buy) { Bids.erase(price); }
        else                   { Asks.erase(price); }
    }

    result.orderAccepted = true;
    return result;
}

bool OrderBook::canMatch(const Order &order) const {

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

OrderResult OrderBook::submitOrder(Order order) {
    
    OrderResult result;

    // Make sure we have a valid order
    result.orderAccepted = validateOrder(order);
    if (!result.orderAccepted) { return result; }

    while (canMatch(order)) {

        // Get the resting order that we need to match our trade
        std::list<Order>  &orderList = (order.side == Side::Buy) ? Asks.begin()->second : Bids.begin()->second;
        Order &resting_order = orderList.front();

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

OrderResult OrderBook::modifyOrder(OrderId id, Price newPrice, Quantity newQuantity) {

    OrderResult result;

    // Make sure the order exists and get its location
    std::unordered_map<OrderId, std::list<Order>::iterator>::iterator orderLocation = OrderIndex.find(id);
    if (orderLocation == OrderIndex.end()) { return result; }

    std::list<Order>::iterator order = orderLocation->second;

    // Validate our new order
    if (!(newQuantity > 0 && newPrice > 0)) { return result; }

    // First, if we just decreased our quantity, order priority is maintained
    if ((newQuantity <= order->quantity) && (order->price == newPrice)) {
        order->quantity = newQuantity;
        result.orderAccepted = true;
        return result;
    }

    // Change the order, cancel the old one, and submit the new one
    Order newOrder = *order;
    newOrder.price = newPrice;
    newOrder.quantity = newQuantity;
    cancelOrder(order->id);
    return submitOrder(newOrder);

}

bool OrderBook::containsOrder(OrderId id) const {
    return OrderBook::OrderIndex.contains(id);
}

std::size_t OrderBook::activeOrderCount() const {
    return OrderBook::OrderIndex.size();
}

std::size_t OrderBook::priceLevelCount() const {
    return OrderBook::Asks.size() + OrderBook::Bids.size();
}