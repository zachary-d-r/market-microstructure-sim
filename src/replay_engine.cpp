#include "types.hpp"
#include "replay_engine.hpp"
#include "order_book.hpp"


// This proccesses an event
OrderResult ReplayEngine::processEvent(OrderBook &orderBook, const Event &event) {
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


bool ReplayEngine::validateStream(const std::vector<Event> &events) const {
    for (std::size_t i = 1; i < events.size(); i++) {
        if (events[i].sequenceNumber <= events[i-1].sequenceNumber) { return false; }
    }

    return true;
}

ReplayResult ReplayEngine::replay(OrderBook &orderBook, const std::vector<Event> &events) {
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