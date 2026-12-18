#pragma once

#include "types.hpp"
#include "order_book.hpp"
#include <list>
#include <map>
#include <unordered_map>
#include <iterator>
#include <optional>

class ReplayEngine {
private:
    bool validateStream(const std::vector<Event> &events) const;

public:
    OrderResult processEvent(OrderBook &orderBook, const Event &event);
    ReplayResult replay(OrderBook &orderBook, const std::vector<Event> &events);
};