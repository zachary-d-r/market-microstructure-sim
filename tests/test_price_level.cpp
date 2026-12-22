// Unit tests for PriceLevel.
//
// PriceLevel is an intrusive, doubly linked FIFO queue of OrderPool slots. It
// stores only head, tail and a count; the links live in each OrderNode
// (previous / next, INVALID_INDEX for "none"). Public interface:
//   pushBack(pool, index)  append an occupied, detached node at the tail
//   remove(pool, index)    unlink a node that belongs to this level
//   front(), back()        head / tail index, or std::nullopt when empty
//   size(), empty()
//
// Preconditions are respected throughout: pushBack only receives occupied,
// detached nodes (both links INVALID_INDEX), and remove only receives nodes
// currently in that level. Nothing tests behaviour outside those contracts.
//
// price_level.hpp is included first on purpose to check it is self-contained.
#include "price_level.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <vector>

#include "order_node.hpp"
#include "order_pool.hpp"
#include "types.hpp"

namespace {

Order makeOrder(OrderId id, Price price = 100, Quantity quantity = 10) {
    Order order{};
    order.id = id;
    order.price = price;
    order.quantity = quantity;
    order.side = Side::Buy;
    order.orderType = OrderType::Limit;
    return order;
}

// Acquire a slot for a new order; fails the test if the pool is full.
std::size_t acquireSlot(OrderPool& pool, OrderId id) {
    const std::optional<std::size_t> slot = pool.acquire(makeOrder(id));
    EXPECT_TRUE(slot.has_value()) << "pool unexpectedly full";
    return slot.value_or(INVALID_INDEX);
}

// Walk head -> tail via next links. Stops after limit steps so a cycle cannot
// hang the test.
std::vector<std::size_t> forward(const OrderPool& pool, const PriceLevel& level, std::size_t limit) {
    std::vector<std::size_t> out;
    std::size_t current = level.front().value_or(INVALID_INDEX);
    while (current != INVALID_INDEX && out.size() <= limit) {
        out.push_back(current);
        current = pool.get(current).next;
    }
    return out;
}

// Walk tail -> head via previous links.
std::vector<std::size_t> backward(const OrderPool& pool, const PriceLevel& level, std::size_t limit) {
    std::vector<std::size_t> out;
    std::size_t current = level.back().value_or(INVALID_INDEX);
    while (current != INVALID_INDEX && out.size() <= limit) {
        out.push_back(current);
        current = pool.get(current).previous;
    }
    return out;
}

// Full structural check of a level against the expected FIFO order:
// size/empty, front/back, every node's previous/next, forward traversal equals
// expected, backward traversal equals expected reversed.
void expectQueue(const OrderPool& pool, const PriceLevel& level,
                 const std::vector<std::size_t>& expected) {
    EXPECT_EQ(level.size(), expected.size());
    EXPECT_EQ(level.empty(), expected.empty());
    if (expected.empty()) {
        EXPECT_EQ(level.front(), std::nullopt);
        EXPECT_EQ(level.back(), std::nullopt);
        return;
    }
    EXPECT_EQ(level.front(), std::optional<std::size_t>(expected.front()));
    EXPECT_EQ(level.back(), std::optional<std::size_t>(expected.back()));

    for (std::size_t i = 0; i < expected.size(); ++i) {
        const OrderNode& node = pool.get(expected[i]);
        const std::size_t wantPrevious = (i == 0) ? INVALID_INDEX : expected[i - 1];
        const std::size_t wantNext = (i + 1 == expected.size()) ? INVALID_INDEX : expected[i + 1];
        EXPECT_EQ(node.previous, wantPrevious) << "position " << i << " (slot " << expected[i] << ")";
        EXPECT_EQ(node.next, wantNext) << "position " << i << " (slot " << expected[i] << ")";
    }

    const std::vector<std::size_t> fwd = forward(pool, level, expected.size());
    const std::vector<std::size_t> bwd = backward(pool, level, expected.size());
    EXPECT_EQ(fwd, expected);
    const std::vector<std::size_t> reversed(expected.rbegin(), expected.rend());
    EXPECT_EQ(bwd, reversed);
}

void expectDetached(const OrderPool& pool, std::size_t index) {
    EXPECT_EQ(pool.get(index).previous, INVALID_INDEX) << "slot " << index;
    EXPECT_EQ(pool.get(index).next, INVALID_INDEX) << "slot " << index;
}

}  // namespace

// ===========================================================================
// 1. Initial state
// ===========================================================================

// A default-constructed level is empty with no head or tail.
TEST(PriceLevelInitialTest, NewLevelIsEmpty) {
    const PriceLevel level;
    EXPECT_EQ(level.size(), 0u);
    EXPECT_TRUE(level.empty());
    EXPECT_EQ(level.front(), std::nullopt);
    EXPECT_EQ(level.back(), std::nullopt);
}

// ===========================================================================
// 2, 3, 4. Appending
// ===========================================================================

// One node: it is both head and tail, and has no neighbours.
TEST(PriceLevelPushBackTest, SingleNode) {
    OrderPool pool(4);
    PriceLevel level;
    const std::size_t a = acquireSlot(pool, 1);
    level.pushBack(pool, a);
    expectQueue(pool, level, {a});
    expectDetached(pool, a);
}

// Several nodes come out in arrival order, and the links are correct after
// every single insertion, not just at the end.
TEST(PriceLevelPushBackTest, MultipleNodesKeepFifoOrderAndLinks) {
    OrderPool pool(8);
    PriceLevel level;
    std::vector<std::size_t> expected;
    for (OrderId id = 1; id <= 6; ++id) {
        const std::size_t slot = acquireSlot(pool, id);
        level.pushBack(pool, slot);
        expected.push_back(slot);
        SCOPED_TRACE("after inserting order " + std::to_string(id));
        expectQueue(pool, level, expected);
    }
}

// FIFO is by insertion order, not slot number: append slots in a scrambled
// order and the queue must follow that order.
TEST(PriceLevelPushBackTest, OrderFollowsInsertionNotSlotNumber) {
    OrderPool pool(6);
    std::vector<std::size_t> slots;
    for (OrderId id = 0; id < 6; ++id) { slots.push_back(acquireSlot(pool, id)); }
    PriceLevel level;
    const std::vector<std::size_t> insertion = {slots[4], slots[1], slots[5], slots[0], slots[3]};
    for (std::size_t slot : insertion) { level.pushBack(pool, slot); }
    expectQueue(pool, level, insertion);
}

// pushBack only touches link fields: the order data in each node stays put.
TEST(PriceLevelPushBackTest, AppendingDoesNotChangeOrderData) {
    OrderPool pool(3);
    PriceLevel level;
    for (OrderId id = 1; id <= 3; ++id) {
        const std::optional<std::size_t> slot = pool.acquire(makeOrder(id, static_cast<Price>(100 + id), static_cast<Quantity>(10 * id)));
        ASSERT_TRUE(slot.has_value());
        level.pushBack(pool, slot.value());
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const Order& order = pool.get(i).order;
        EXPECT_EQ(order.id, i + 1);
        EXPECT_EQ(order.price, static_cast<Price>(101 + i));
        EXPECT_EQ(order.quantity, static_cast<Quantity>(10 * (i + 1)));
    }
}

// ===========================================================================
// 5, 6, 8. Removing
// ===========================================================================

namespace {

// Build a level of n nodes in slot order 0..n-1.
std::vector<std::size_t> fill(OrderPool& pool, PriceLevel& level, std::size_t n) {
    std::vector<std::size_t> slots;
    for (std::size_t i = 0; i < n; ++i) {
        const std::size_t slot = acquireSlot(pool, static_cast<OrderId>(i + 1));
        level.pushBack(pool, slot);
        slots.push_back(slot);
    }
    return slots;
}

}  // namespace

TEST(PriceLevelRemoveTest, RemoveHead) {
    OrderPool pool(5);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 4);
    level.remove(pool, s[0]);
    expectQueue(pool, level, {s[1], s[2], s[3]});
    expectDetached(pool, s[0]);
}

TEST(PriceLevelRemoveTest, RemoveTail) {
    OrderPool pool(5);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 4);
    level.remove(pool, s[3]);
    expectQueue(pool, level, {s[0], s[1], s[2]});
    expectDetached(pool, s[3]);
}

TEST(PriceLevelRemoveTest, RemoveMiddle) {
    OrderPool pool(5);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 4);
    level.remove(pool, s[2]);
    expectQueue(pool, level, {s[0], s[1], s[3]});
    expectDetached(pool, s[2]);
    level.remove(pool, s[1]);
    expectQueue(pool, level, {s[0], s[3]});
    expectDetached(pool, s[1]);
}

// Removing the only node empties the level: head and tail both go away.
TEST(PriceLevelRemoveTest, RemoveOnlyNode) {
    OrderPool pool(2);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 1);
    level.remove(pool, s[0]);
    expectQueue(pool, level, {});
    expectDetached(pool, s[0]);
}

// Two nodes: removing either leaves a valid one-node queue.
TEST(PriceLevelRemoveTest, RemoveFromTwoNodeQueue) {
    {
        OrderPool pool(2);
        PriceLevel level;
        const std::vector<std::size_t> s = fill(pool, level, 2);
        level.remove(pool, s[0]);
        expectQueue(pool, level, {s[1]});
    }
    {
        OrderPool pool(2);
        PriceLevel level;
        const std::vector<std::size_t> s = fill(pool, level, 2);
        level.remove(pool, s[1]);
        expectQueue(pool, level, {s[0]});
    }
}

// Draining from the head (the matching-engine pattern), from the tail, and in
// a mixed order all end with an empty level and every node detached.
TEST(PriceLevelRemoveTest, RemoveUntilEmptyFromHead) {
    OrderPool pool(6);
    PriceLevel level;
    std::vector<std::size_t> remaining = fill(pool, level, 6);
    while (!remaining.empty()) {
        const std::size_t head = remaining.front();
        ASSERT_EQ(level.front(), std::optional<std::size_t>(head));
        level.remove(pool, head);
        remaining.erase(remaining.begin());
        expectQueue(pool, level, remaining);
        expectDetached(pool, head);
    }
}

TEST(PriceLevelRemoveTest, RemoveUntilEmptyFromTail) {
    OrderPool pool(6);
    PriceLevel level;
    std::vector<std::size_t> remaining = fill(pool, level, 6);
    while (!remaining.empty()) {
        const std::size_t tail = remaining.back();
        level.remove(pool, tail);
        remaining.pop_back();
        expectQueue(pool, level, remaining);
        expectDetached(pool, tail);
    }
}

TEST(PriceLevelRemoveTest, RemoveUntilEmptyMixedOrder) {
    OrderPool pool(7);
    PriceLevel level;
    std::vector<std::size_t> remaining = fill(pool, level, 7);
    const std::vector<std::size_t> removalPositions = {3, 0, 4, 1, 2, 1, 0};  // into `remaining`
    for (std::size_t position : removalPositions) {
        const std::size_t slot = remaining[position];
        level.remove(pool, slot);
        remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(position));
        expectQueue(pool, level, remaining);
        expectDetached(pool, slot);
    }
    EXPECT_TRUE(level.empty());
}

// ===========================================================================
// 7. Reuse after emptying
// ===========================================================================

// An emptied level must behave like a new one: no stale head/tail.
TEST(PriceLevelReuseTest, AppendToPreviouslyEmptiedQueue) {
    OrderPool pool(6);
    PriceLevel level;
    const std::vector<std::size_t> first = fill(pool, level, 3);
    for (std::size_t slot : first) { level.remove(pool, slot); }
    ASSERT_TRUE(level.empty());

    const std::size_t a = acquireSlot(pool, 10);
    level.pushBack(pool, a);
    expectQueue(pool, level, {a});
    const std::size_t b = acquireSlot(pool, 11);
    level.pushBack(pool, b);
    expectQueue(pool, level, {a, b});

    // Detached old nodes can go back in, too.
    level.pushBack(pool, first[1]);
    expectQueue(pool, level, {a, b, first[1]});
}

// Emptying and refilling many times stays consistent.
TEST(PriceLevelReuseTest, RepeatedFillAndDrain) {
    OrderPool pool(5);
    PriceLevel level;
    std::vector<std::size_t> slots;
    for (OrderId id = 0; id < 5; ++id) { slots.push_back(acquireSlot(pool, id)); }
    for (int round = 0; round < 20; ++round) {
        for (std::size_t slot : slots) { level.pushBack(pool, slot); }
        expectQueue(pool, level, slots);
        for (std::size_t slot : slots) { level.remove(pool, slot); }
        expectQueue(pool, level, {});
    }
}

// ===========================================================================
// 9, 10. Interaction with OrderPool
// ===========================================================================

// remove() only unlinks: the slot stays occupied in the pool with its order
// intact, and pool size is unchanged. Releasing memory is the caller's job.
TEST(PriceLevelPoolTest, RemoveDoesNotReleasePoolMemory) {
    OrderPool pool(4);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 3);
    ASSERT_EQ(pool.size(), 3u);

    level.remove(pool, s[1]);
    EXPECT_TRUE(pool.isOccupied(s[1]));
    EXPECT_EQ(pool.size(), 3u);
    EXPECT_EQ(pool.get(s[1]).order.id, 2u);

    level.remove(pool, s[0]);
    level.remove(pool, s[2]);
    EXPECT_EQ(pool.size(), 3u);
    for (std::size_t slot : s) { EXPECT_TRUE(pool.isOccupied(slot)) << "slot " << slot; }
}

// Full order lifecycle: remove from the level, release the slot, acquire it
// for a new order (pool reuses it LIFO), append it again. The level must see
// the new order at the tail with correct links.
TEST(PriceLevelPoolTest, ReleaseReacquireAndAppendAgain) {
    OrderPool pool(4);
    PriceLevel level;
    const std::vector<std::size_t> s = fill(pool, level, 4);

    level.remove(pool, s[1]);
    ASSERT_TRUE(pool.release(s[1]));
    level.remove(pool, s[0]);
    ASSERT_TRUE(pool.release(s[0]));
    expectQueue(pool, level, {s[2], s[3]});

    const std::optional<std::size_t> x = pool.acquire(makeOrder(50));
    const std::optional<std::size_t> y = pool.acquire(makeOrder(51));
    ASSERT_EQ(x, std::optional<std::size_t>(s[0]));  // LIFO reuse
    ASSERT_EQ(y, std::optional<std::size_t>(s[1]));
    expectDetached(pool, x.value());
    expectDetached(pool, y.value());

    level.pushBack(pool, x.value());
    level.pushBack(pool, y.value());
    expectQueue(pool, level, {s[2], s[3], x.value(), y.value()});
    EXPECT_EQ(pool.get(x.value()).order.id, 50u);
    EXPECT_EQ(pool.get(y.value()).order.id, 51u);
}

// ===========================================================================
// 11. Several levels, one pool
// ===========================================================================

// Levels share the pool but must keep entirely separate chains. Operations
// on one level never change another level's size, ends or links.
TEST(PriceLevelSharedPoolTest, IndependentLevelsShareOnePool) {
    OrderPool pool(12);
    PriceLevel bids;
    PriceLevel asks;
    PriceLevel other;
    std::vector<std::size_t> bidSlots;
    std::vector<std::size_t> askSlots;
    std::vector<std::size_t> otherSlots;

    // Interleave insertions across the three levels.
    for (OrderId id = 0; id < 12; ++id) {
        const std::size_t slot = acquireSlot(pool, id);
        if (id % 3 == 0) {
            bids.pushBack(pool, slot);
            bidSlots.push_back(slot);
        } else if (id % 3 == 1) {
            asks.pushBack(pool, slot);
            askSlots.push_back(slot);
        } else {
            other.pushBack(pool, slot);
            otherSlots.push_back(slot);
        }
    }
    expectQueue(pool, bids, bidSlots);
    expectQueue(pool, asks, askSlots);
    expectQueue(pool, other, otherSlots);

    // Remove head of one, middle of another, tail of the third.
    bids.remove(pool, bidSlots.front());
    bidSlots.erase(bidSlots.begin());
    asks.remove(pool, askSlots[1]);
    askSlots.erase(askSlots.begin() + 1);
    other.remove(pool, otherSlots.back());
    otherSlots.pop_back();
    expectQueue(pool, bids, bidSlots);
    expectQueue(pool, asks, askSlots);
    expectQueue(pool, other, otherSlots);

    // Drain one level entirely; the others are untouched.
    for (std::size_t slot : std::vector<std::size_t>(askSlots)) { asks.remove(pool, slot); }
    askSlots.clear();
    expectQueue(pool, asks, {});
    expectQueue(pool, bids, bidSlots);
    expectQueue(pool, other, otherSlots);
}

// A node removed from one level can be appended to another.
TEST(PriceLevelSharedPoolTest, MoveNodeBetweenLevels) {
    OrderPool pool(4);
    PriceLevel from;
    PriceLevel to;
    const std::vector<std::size_t> s = fill(pool, from, 3);
    from.remove(pool, s[1]);
    to.pushBack(pool, s[1]);
    expectQueue(pool, from, {s[0], s[2]});
    expectQueue(pool, to, {s[1]});
}

// ===========================================================================
// 12. Traversal
// ===========================================================================

// Forward (head->next) and backward (tail->previous) walks visit the same
// nodes in exactly reversed order, for a range of sizes and after removals.
TEST(PriceLevelTraversalTest, ForwardAndBackwardAreReverses) {
    for (std::size_t n = 0; n <= 20; ++n) {
        SCOPED_TRACE("n = " + std::to_string(n));
        OrderPool pool(n);
        PriceLevel level;
        std::vector<std::size_t> expected = fill(pool, level, n);
        std::vector<std::size_t> fwd = forward(pool, level, n);
        std::vector<std::size_t> bwd = backward(pool, level, n);
        EXPECT_EQ(fwd, expected);
        std::reverse(bwd.begin(), bwd.end());
        EXPECT_EQ(bwd, fwd);

        // Remove every other node and check again.
        for (std::size_t i = 0; i < expected.size(); i += 2) { level.remove(pool, expected[i]); }
        std::vector<std::size_t> kept;
        for (std::size_t i = 1; i < expected.size(); i += 2) { kept.push_back(expected[i]); }
        fwd = forward(pool, level, n);
        bwd = backward(pool, level, n);
        EXPECT_EQ(fwd, kept);
        std::reverse(bwd.begin(), bwd.end());
        EXPECT_EQ(bwd, kept);
    }
}

// ===========================================================================
// 13. Randomized stress against std::list
// ===========================================================================

// Several levels share one pool. Each step either appends a free (detached)
// slot to a random level, or removes a random member of a random level; a
// removed slot is sometimes released and reacquired before it is reused.
// Each level is mirrored by a std::list<std::size_t>. After every step the
// touched level's size, front and back must match; periodically every level is
// fully walked forward and backward and every link is checked.
TEST(PriceLevelStressTest, RandomOperationsMatchStdListModel) {
    const std::size_t capacity = 300;
    const std::size_t levelCount = 4;
    OrderPool pool(capacity);
    std::vector<PriceLevel> levels(levelCount);
    std::vector<std::list<std::size_t>> models(levelCount);

    // Every slot is acquired up front; "detached" holds occupied slots that
    // are in no level.
    std::vector<std::size_t> detached;
    for (std::size_t i = 0; i < capacity; ++i) { detached.push_back(acquireSlot(pool, static_cast<OrderId>(i))); }

    std::mt19937 rng(13579u);
    std::uniform_int_distribution<int> op(0, 99);
    std::uniform_int_distribution<std::size_t> pickLevel(0, levelCount - 1);
    OrderId nextId = 1'000'000;

    std::size_t insertions = 0;
    std::size_t removals = 0;
    const std::size_t steps = 300'000;

    for (std::size_t step = 0; step < steps; ++step) {
        const std::size_t li = pickLevel(rng);
        PriceLevel& level = levels[li];
        std::list<std::size_t>& model = models[li];
        const int choice = op(rng);

        if (choice < 50 && !detached.empty()) {
            std::uniform_int_distribution<std::size_t> pick(0, detached.size() - 1);
            const std::size_t k = pick(rng);
            const std::size_t slot = detached[k];
            detached[k] = detached.back();
            detached.pop_back();
            ASSERT_EQ(pool.get(slot).previous, INVALID_INDEX) << "step " << step;
            ASSERT_EQ(pool.get(slot).next, INVALID_INDEX) << "step " << step;
            level.pushBack(pool, slot);
            model.push_back(slot);
            ++insertions;
        } else if (!model.empty()) {
            std::uniform_int_distribution<std::size_t> pick(0, model.size() - 1);
            // Bias towards the head, as matching does.
            const std::size_t position = (choice % 3 == 0) ? 0 : pick(rng);
            std::list<std::size_t>::iterator it = model.begin();
            std::advance(it, static_cast<std::ptrdiff_t>(position));
            const std::size_t slot = *it;
            model.erase(it);
            level.remove(pool, slot);
            ++removals;

            ASSERT_EQ(pool.get(slot).previous, INVALID_INDEX) << "step " << step;
            ASSERT_EQ(pool.get(slot).next, INVALID_INDEX) << "step " << step;
            ASSERT_TRUE(pool.isOccupied(slot)) << "remove released the slot, step " << step;

            if (choice % 2 == 0) {
                // Cancel: release, then reacquire for a new order.
                ASSERT_TRUE(pool.release(slot));
                const std::optional<std::size_t> again = pool.acquire(makeOrder(nextId++));
                ASSERT_EQ(again, std::optional<std::size_t>(slot)) << "step " << step;
            }
            detached.push_back(slot);
        }

        ASSERT_EQ(level.size(), model.size()) << "step " << step;
        ASSERT_EQ(level.empty(), model.empty()) << "step " << step;
        if (model.empty()) {
            ASSERT_EQ(level.front(), std::nullopt) << "step " << step;
            ASSERT_EQ(level.back(), std::nullopt) << "step " << step;
        } else {
            ASSERT_EQ(level.front(), std::optional<std::size_t>(model.front())) << "step " << step;
            ASSERT_EQ(level.back(), std::optional<std::size_t>(model.back())) << "step " << step;
        }

        if (step % 1009 == 0 || step + 1 == steps) {
            std::size_t linked = 0;
            for (std::size_t j = 0; j < levelCount; ++j) {
                const std::vector<std::size_t> expected(models[j].begin(), models[j].end());
                SCOPED_TRACE("step " + std::to_string(step) + " level " + std::to_string(j));
                expectQueue(pool, levels[j], expected);
                linked += expected.size();
                if (::testing::Test::HasFailure()) { return; }
            }
            ASSERT_EQ(linked + detached.size(), capacity) << "step " << step;
            for (std::size_t slot : detached) {
                ASSERT_EQ(pool.get(slot).previous, INVALID_INDEX) << "step " << step;
                ASSERT_EQ(pool.get(slot).next, INVALID_INDEX) << "step " << step;
            }
        }
    }
    EXPECT_GE(insertions, 100'000u);
    EXPECT_GE(removals, 100'000u);
}
