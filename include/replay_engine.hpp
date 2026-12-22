#pragma once

#include "types.hpp"
#include "order_book.hpp"
#include <cstddef>
#include <vector>

// Replays events into any BasicOrderBook<Storage> (OrderBook or
// OptimizedOrderBook). processEvent and replay are templates on the book type,
// so their definitions live here, visible at instantiation.
class ReplayEngine {
private:
    bool validateStream(const std::vector<Event> &events) const;

public:
    template <typename Book>
    OrderResult processEvent(Book &orderBook, const Event &event);

    template <typename Book>
    ReplayResult replay(Book &orderBook, const std::vector<Event> &events);
};

// This processes an event
template <typename Book>
OrderResult ReplayEngine::processEvent(Book &orderBook, const Event &event) {
    OrderResult result;

    switch (event.eventType)
    {
    case EventType::Submit:
        result = orderBook.submitOrder(event.order);
        break;

    case EventType::Modify:
        result = orderBook.modifyOrder(event.order.id, event.order.price, event.order.quantity);
        break;

    case EventType::Cancel:
        result = orderBook.cancelOrder(event.order.id);
        break;

    default:
        break;
    }

    return result;
}

template <typename Book>
ReplayResult ReplayEngine::replay(Book &orderBook, const std::vector<Event> &events) {
    ReplayResult result;

    result.streamValidity = validateStream(events);
    if (!result.streamValidity) { return result; }

    for (std::size_t i = 0; i < events.size(); i++) {
        OrderResult processResult = processEvent(orderBook, events[i]);
        result.eventsProcessed++;
        result.eventsAccepted += processResult.orderAccepted;

        result.trades.insert(result.trades.end(), processResult.trades.begin(), processResult.trades.end());
    }

    return result;

}
