#include "price_level.hpp"


std::optional<std::size_t> PriceLevel::front() const {
    if (PriceLevel::empty()) {
        return std::nullopt;
    }
    
    return PriceLevel::head;
}

std::optional<std::size_t> PriceLevel::back() const {
    if (PriceLevel::empty()) {
        return std::nullopt;
    }

    return PriceLevel::tail;
}

std::size_t PriceLevel::size() const {
    return PriceLevel::orderCount;
}

bool PriceLevel::empty() const {
    return PriceLevel::orderCount == 0;
}

void PriceLevel::pushBack(OrderPool &pool, std::size_t index) {
    
    // Handle empty queue
    if (PriceLevel::empty()) {
        OrderNode &node = pool.get(index);
        PriceLevel::head = index;
        PriceLevel::tail = index;

        node.next = INVALID_INDEX;
        node.previous = INVALID_INDEX;
    }

    // Handle nonempty queue
    else {
        OrderNode &node = pool.get(index);
        OrderNode &tailNode = pool.get(PriceLevel::tail);

        node.next = INVALID_INDEX;
        node.previous = PriceLevel::tail;
        tailNode.next = index;

        PriceLevel::tail = index;
    }
    
    PriceLevel::orderCount++;
}

void PriceLevel::remove(OrderPool &pool, std::size_t index) {
    OrderNode &node = pool.get(index);

    std::size_t previous = node.previous;
    std::size_t next = node.next;

    // Update previous neighbor or head
    if (previous != INVALID_INDEX) {
        OrderNode &previousNode = pool.get(previous);
        previousNode.next = next;
    }
    else {
        PriceLevel::head = next;
    }
    
    // Update next neighbor or tail
    if (next != INVALID_INDEX) {
        OrderNode &nextNode = pool.get(next);
        nextNode.previous = previous;
    }
    else {
        PriceLevel::tail = previous;
    }

    // Reset removed node's links
    node.previous = INVALID_INDEX;
    node.next = INVALID_INDEX;

    PriceLevel::orderCount--;
}