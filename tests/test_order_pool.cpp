// Unit tests for OrderPool.
//
// OrderPool is a fixed-capacity slab of OrderNode objects (an Order plus
// previous/next indices for intrusive linking). acquire() copies an order into
// a free slot, resets previous and next to INVALID_INDEX and returns the slot
// index (or std::nullopt when full); release() frees a slot; get() returns the
// stored OrderNode and throws std::out_of_range for an invalid or unoccupied
// index. Free slots form a
// stack, so the most recently released slot is reused first (LIFO) and a
// fresh pool hands out 0, 1, 2, ... in order.
//
// Everything is tested through the public interface only.
//
// order_pool.hpp is included first on purpose: it checks that the header is
// self-contained (includes everything it uses).
#include "order_pool.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "order_node.hpp"
#include "types.hpp"

namespace {

Order makeOrder(OrderId id, Price price = 100, Quantity quantity = 10, Side side = Side::Buy,
                OrderType type = OrderType::Limit) {
    Order order{};
    order.id = id;
    order.price = price;
    order.quantity = quantity;
    order.side = side;
    order.orderType = type;
    return order;
}

void expectSameOrder(const Order& actual, const Order& expected) {
    EXPECT_EQ(actual.id, expected.id);
    EXPECT_EQ(actual.price, expected.price);
    EXPECT_EQ(actual.quantity, expected.quantity);
    EXPECT_EQ(actual.side, expected.side);
    EXPECT_EQ(actual.orderType, expected.orderType);
}

bool sameOrder(const Order& a, const Order& b) {
    return a.id == b.id && a.price == b.price && a.quantity == b.quantity && a.side == b.side &&
           a.orderType == b.orderType;
}

// Check the four counters and that exactly the slots in `occupiedSlots` are
// occupied.
void expectState(const OrderPool& pool, std::size_t capacity,
                 const std::vector<std::size_t>& occupiedSlots) {
    EXPECT_EQ(pool.capacity(), capacity);
    EXPECT_EQ(pool.size(), occupiedSlots.size());
    EXPECT_EQ(pool.empty(), occupiedSlots.empty());
    EXPECT_EQ(pool.full(), occupiedSlots.size() == capacity);
    std::vector<bool> expected(capacity, false);
    for (std::size_t slot : occupiedSlots) { expected[slot] = true; }
    for (std::size_t i = 0; i < capacity; ++i) {
        EXPECT_EQ(pool.isOccupied(i), expected[i]) << "slot " << i;
    }
}

// Indices that are never valid for a pool of this capacity.
std::vector<std::size_t> outOfBoundsIndices(std::size_t capacity) {
    return {capacity, capacity + 1, capacity + 1000, std::numeric_limits<std::size_t>::max() - 1,
            std::numeric_limits<std::size_t>::max()};
}

}  // namespace

// ===========================================================================
// 1, 2, 15. Construction and initial state
// ===========================================================================

// A new pool has the requested capacity and nothing in it: size 0, empty,
// not full (unless capacity is 0), no slot occupied.
TEST(OrderPoolConstructionTest, InitialStateForSeveralCapacities) {
    const std::vector<std::size_t> capacities = {0, 1, 5, 1000};
    for (std::size_t capacity : capacities) {
        SCOPED_TRACE("capacity " + std::to_string(capacity));
        const OrderPool pool(capacity);
        expectState(pool, capacity, {});
    }
}

// Capacity 0 is a degenerate but legal pool: it holds nothing, so it is empty
// and full at the same time, and acquire always fails.
TEST(OrderPoolConstructionTest, ZeroCapacityIsEmptyAndFull) {
    OrderPool pool(0);
    EXPECT_EQ(pool.capacity(), 0u);
    EXPECT_EQ(pool.size(), 0u);
    EXPECT_TRUE(pool.empty());
    EXPECT_TRUE(pool.full());
    EXPECT_EQ(pool.acquire(makeOrder(1)), std::nullopt);
    EXPECT_FALSE(pool.release(0));
    EXPECT_FALSE(pool.isOccupied(0));
    EXPECT_THROW(pool.get(0), std::out_of_range);
    EXPECT_TRUE(pool.empty());
    EXPECT_TRUE(pool.full());
}

// Capacity 1 becomes full after one acquire and empty again after release.
TEST(OrderPoolConstructionTest, CapacityOneTransitions) {
    OrderPool pool(1);
    EXPECT_TRUE(pool.empty());
    EXPECT_FALSE(pool.full());
    const std::optional<std::size_t> slot = pool.acquire(makeOrder(1));
    ASSERT_EQ(slot, std::optional<std::size_t>(0));
    EXPECT_FALSE(pool.empty());
    EXPECT_TRUE(pool.full());
    EXPECT_TRUE(pool.release(0));
    EXPECT_TRUE(pool.empty());
    EXPECT_FALSE(pool.full());
}

// ===========================================================================
// 3, 4. Acquisition
// ===========================================================================

// A fresh pool hands out 0, 1, 2, ... so callers can predict slot layout.
TEST(OrderPoolAcquireTest, SequentialAcquisitionStartsAtZero) {
    OrderPool pool(5);
    std::vector<std::size_t> occupiedSlots;
    for (std::size_t i = 0; i < 5; ++i) {
        const std::optional<std::size_t> slot = pool.acquire(makeOrder(static_cast<OrderId>(i + 1)));
        ASSERT_TRUE(slot.has_value());
        EXPECT_EQ(slot.value(), i);
        occupiedSlots.push_back(i);
        expectState(pool, 5, occupiedSlots);
    }
}

TEST(OrderPoolAcquireTest, SequentialAcquisitionLargePool) {
    OrderPool pool(1000);
    for (std::size_t i = 0; i < 1000; ++i) {
        const std::optional<std::size_t> slot = pool.acquire(makeOrder(static_cast<OrderId>(i)));
        ASSERT_EQ(slot, std::optional<std::size_t>(i));
    }
    EXPECT_TRUE(pool.full());
    EXPECT_EQ(pool.size(), 1000u);
}

// Every field is copied in, including non-default side and order type and
// extreme values.
TEST(OrderPoolAcquireTest, AcquiredOrdersPreserveAllFields) {
    OrderPool pool(4);
    const std::vector<Order> orders = {
        makeOrder(7, 10'050, 25, Side::Buy, OrderType::Limit),
        makeOrder(8, 0, 1, Side::Sell, OrderType::Market),
        makeOrder(std::numeric_limits<OrderId>::max(), std::numeric_limits<Price>::max(),
                  std::numeric_limits<Quantity>::max(), Side::Sell, OrderType::Limit),
        makeOrder(0, std::numeric_limits<Price>::min(), std::numeric_limits<Quantity>::min(),
                  Side::Buy, OrderType::Market),
    };
    std::vector<std::size_t> slots;
    for (const Order& order : orders) {
        const std::optional<std::size_t> slot = pool.acquire(order);
        ASSERT_TRUE(slot.has_value());
        slots.push_back(slot.value());
    }
    for (std::size_t i = 0; i < orders.size(); ++i) {
        expectSameOrder(pool.get(slots[i]).order, orders[i]);
    }
}

// The pool stores a copy: changing the caller's Order afterwards does not
// reach into the pool.
TEST(OrderPoolAcquireTest, StoresACopyOfTheOrder) {
    OrderPool pool(1);
    Order order = makeOrder(1, 100, 10);
    const std::optional<std::size_t> slot = pool.acquire(order);
    ASSERT_TRUE(slot.has_value());
    order.quantity = 999;
    order.price = 1;
    EXPECT_EQ(pool.get(slot.value()).order.quantity, 10);
    EXPECT_EQ(pool.get(slot.value()).order.price, 100);
}

// ===========================================================================
// 5. Full pool
// ===========================================================================

// A full pool refuses new orders and nothing changes: counters, occupancy and
// the stored orders are all the same afterwards.
TEST(OrderPoolAcquireTest, FullPoolReturnsNulloptWithoutChangingState) {
    OrderPool pool(3);
    const std::vector<Order> orders = {makeOrder(1, 101, 1), makeOrder(2, 102, 2),
                                       makeOrder(3, 103, 3)};
    for (const Order& order : orders) { ASSERT_TRUE(pool.acquire(order).has_value()); }
    ASSERT_TRUE(pool.full());

    for (int attempt = 0; attempt < 5; ++attempt) {
        EXPECT_EQ(pool.acquire(makeOrder(99, 999, 99)), std::nullopt);
    }
    expectState(pool, 3, {0, 1, 2});
    for (std::size_t i = 0; i < 3; ++i) { expectSameOrder(pool.get(i).order, orders[i]); }

    // After one release, exactly one acquire succeeds again.
    ASSERT_TRUE(pool.release(1));
    EXPECT_EQ(pool.acquire(makeOrder(4)), std::optional<std::size_t>(1));
    EXPECT_EQ(pool.acquire(makeOrder(5)), std::nullopt);
}

// ===========================================================================
// 6, 7. Release
// ===========================================================================

TEST(OrderPoolReleaseTest, ReleasingOccupiedSlotSucceeds) {
    OrderPool pool(5);
    for (OrderId id = 1; id <= 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    EXPECT_TRUE(pool.release(1));
    expectState(pool, 5, {0, 2});
    EXPECT_THROW(pool.get(1), std::out_of_range);
}

// Releasing every slot returns the pool to empty.
TEST(OrderPoolReleaseTest, ReleasingAllSlotsEmptiesPool) {
    OrderPool pool(5);
    for (OrderId id = 0; id < 5; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    for (std::size_t i = 0; i < 5; ++i) { EXPECT_TRUE(pool.release(i)); }
    expectState(pool, 5, {});
}

// A second release of the same slot must fail. If it pushed the slot onto the
// free list twice, two later acquires would share one slot.
TEST(OrderPoolReleaseTest, DoubleReleaseReturnsFalseWithoutChangingState) {
    OrderPool pool(4);
    for (OrderId id = 1; id <= 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    ASSERT_TRUE(pool.release(1));
    EXPECT_FALSE(pool.release(1));
    EXPECT_FALSE(pool.release(1));
    expectState(pool, 4, {0, 2});

    // The free list holds slot 1 and slot 3 exactly once each: two acquires
    // get two different slots, and the third fails.
    const std::optional<std::size_t> a = pool.acquire(makeOrder(10));
    const std::optional<std::size_t> b = pool.acquire(makeOrder(11));
    ASSERT_TRUE(a.has_value());
    ASSERT_TRUE(b.has_value());
    EXPECT_NE(a.value(), b.value());
    EXPECT_EQ(pool.acquire(makeOrder(12)), std::nullopt);
    expectState(pool, 4, {0, 1, 2, 3});
}

// Releasing a slot that was never acquired also fails.
TEST(OrderPoolReleaseTest, ReleasingNeverAcquiredSlotReturnsFalse) {
    OrderPool pool(5);
    ASSERT_TRUE(pool.acquire(makeOrder(1)).has_value());
    EXPECT_FALSE(pool.release(3));
    expectState(pool, 5, {0});
}

// ===========================================================================
// 8. Out-of-bounds safety
// ===========================================================================

// Indices at or past capacity, up to SIZE_MAX, must be rejected without
// touching memory (ASan catches any out-of-bounds read here).
TEST(OrderPoolBoundsTest, OutOfBoundsReleaseAndIsOccupiedAreSafe) {
    const std::vector<std::size_t> capacities = {0, 1, 5};
    for (std::size_t capacity : capacities) {
        SCOPED_TRACE("capacity " + std::to_string(capacity));
        OrderPool pool(capacity);
        std::vector<std::size_t> occupiedSlots;
        for (std::size_t i = 0; i < capacity; ++i) {
            ASSERT_TRUE(pool.acquire(makeOrder(static_cast<OrderId>(i))).has_value());
            occupiedSlots.push_back(i);
        }
        for (std::size_t index : outOfBoundsIndices(capacity)) {
            EXPECT_FALSE(pool.isOccupied(index)) << "index " << index;
            EXPECT_FALSE(pool.release(index)) << "index " << index;
        }
        expectState(pool, capacity, occupiedSlots);
    }
}

// ===========================================================================
// 9, 10. Slot reuse
// ===========================================================================

// The free list is a stack: the last slot released is the first reused.
TEST(OrderPoolReuseTest, ReleasedSlotsAreReusedInLifoOrder) {
    OrderPool pool(6);
    for (OrderId id = 0; id < 6; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    ASSERT_TRUE(pool.release(2));
    ASSERT_TRUE(pool.release(5));
    ASSERT_TRUE(pool.release(0));

    EXPECT_EQ(pool.acquire(makeOrder(100)), std::optional<std::size_t>(0));
    EXPECT_EQ(pool.acquire(makeOrder(101)), std::optional<std::size_t>(5));
    EXPECT_EQ(pool.acquire(makeOrder(102)), std::optional<std::size_t>(2));
    EXPECT_EQ(pool.acquire(makeOrder(103)), std::nullopt);
}

// Released slots are reused before untouched ones, again most recent first.
TEST(OrderPoolReuseTest, ReleasedSlotsComeBeforeUntouchedSlots) {
    OrderPool pool(5);
    for (OrderId id = 0; id < 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    ASSERT_TRUE(pool.release(1));
    EXPECT_EQ(pool.acquire(makeOrder(10)), std::optional<std::size_t>(1));
    EXPECT_EQ(pool.acquire(makeOrder(11)), std::optional<std::size_t>(3));
    EXPECT_EQ(pool.acquire(makeOrder(12)), std::optional<std::size_t>(4));
}

// Immediate release-and-acquire returns the same slot every time.
TEST(OrderPoolReuseTest, ReleaseThenAcquireReturnsSameSlot) {
    OrderPool pool(3);
    for (OrderId id = 0; id < 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    for (OrderId id = 10; id < 20; ++id) {
        ASSERT_TRUE(pool.release(1));
        EXPECT_EQ(pool.acquire(makeOrder(id)), std::optional<std::size_t>(1));
    }
}

// A reused slot must hold the new order, with nothing left over from the old
// one (every field differs between the two).
TEST(OrderPoolReuseTest, ReusedSlotContainsNewOrderData) {
    OrderPool pool(2);
    const Order oldOrder = makeOrder(1, 100, 10, Side::Buy, OrderType::Limit);
    const Order newOrder = makeOrder(2, 0, 77, Side::Sell, OrderType::Market);
    ASSERT_EQ(pool.acquire(oldOrder), std::optional<std::size_t>(0));
    ASSERT_TRUE(pool.release(0));
    ASSERT_EQ(pool.acquire(newOrder), std::optional<std::size_t>(0));
    expectSameOrder(pool.get(0).order, newOrder);
}

// ===========================================================================
// 11, 12, 13. get()
// ===========================================================================

// The mutable overload returns a reference into the pool: writes through it
// are visible on later reads, and two calls give the same address.
TEST(OrderPoolGetTest, MutableGetReturnsReferenceToStorage) {
    OrderPool pool(3);
    ASSERT_TRUE(pool.acquire(makeOrder(1, 100, 10)).has_value());
    ASSERT_TRUE(pool.acquire(makeOrder(2, 200, 20)).has_value());

    OrderNode& stored = pool.get(1);
    stored.order.quantity = 5;
    EXPECT_EQ(pool.get(1).order.quantity, 5);
    EXPECT_EQ(&pool.get(1), &stored);

    pool.get(1).order.quantity = 3;
    EXPECT_EQ(stored.order.quantity, 3);
    EXPECT_EQ(pool.get(0).order.quantity, 10);  // neighbour unaffected
}

// The const overload is chosen on a const pool, returns const Order&, and
// refers to the same storage as the mutable overload.
TEST(OrderPoolGetTest, ConstGetReturnsConstReference) {
    static_assert(std::is_same_v<decltype(std::declval<const OrderPool&>().get(std::size_t{0})),
                                 const OrderNode&>,
                  "get() on a const pool must return const OrderNode&");
    static_assert(std::is_same_v<decltype(std::declval<OrderPool&>().get(std::size_t{0})), OrderNode&>,
                  "get() on a non-const pool must return OrderNode&");

    OrderPool pool(2);
    ASSERT_TRUE(pool.acquire(makeOrder(9, 900, 90, Side::Sell)).has_value());
    const OrderPool& constPool = pool;
    const OrderNode& viaConst = constPool.get(0);
    expectSameOrder(viaConst.order, makeOrder(9, 900, 90, Side::Sell));
    EXPECT_EQ(&viaConst, &pool.get(0));

    pool.get(0).order.quantity = 1;
    EXPECT_EQ(viaConst.order.quantity, 1);
}

// Both overloads throw std::out_of_range for never-used, released and
// out-of-bounds indices.
TEST(OrderPoolGetTest, BothOverloadsThrowForInvalidOrUnoccupiedIndex) {
    OrderPool pool(4);
    ASSERT_TRUE(pool.acquire(makeOrder(1)).has_value());
    ASSERT_TRUE(pool.acquire(makeOrder(2)).has_value());
    ASSERT_TRUE(pool.release(1));
    const OrderPool& constPool = pool;

    std::vector<std::size_t> bad = {1 /* released */, 2, 3 /* never used */};
    for (std::size_t index : outOfBoundsIndices(4)) { bad.push_back(index); }

    for (std::size_t index : bad) {
        EXPECT_THROW(pool.get(index), std::out_of_range) << "index " << index;
        EXPECT_THROW(constPool.get(index), std::out_of_range) << "index " << index;
    }
    EXPECT_NO_THROW(pool.get(0));
    EXPECT_NO_THROW(constPool.get(0));
    expectState(pool, 4, {0});
}

// ===========================================================================
// 14. Reference stability
// ===========================================================================

// Storage is fixed-size, so a reference to one occupied slot must stay valid
// and keep its value while other slots are acquired and released. (A pool that
// grew its storage would invalidate it; ASan would flag the stale access.)
TEST(OrderPoolStabilityTest, ReferencesToOtherSlotsStayValid) {
    OrderPool pool(100);
    ASSERT_EQ(pool.acquire(makeOrder(1, 111, 11)), std::optional<std::size_t>(0));
    ASSERT_EQ(pool.acquire(makeOrder(2, 222, 22)), std::optional<std::size_t>(1));
    OrderNode& first = pool.get(0);
    const OrderNode& second = pool.get(1);
    const OrderNode* firstAddress = &first;
    const OrderNode* secondAddress = &second;
    first.previous = 41;
    first.next = 42;

    for (OrderId id = 3; id < 100; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    for (std::size_t i = 2; i < 100; i += 2) { ASSERT_TRUE(pool.release(i)); }
    for (OrderId id = 200; id < 249; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }

    EXPECT_EQ(&pool.get(0), firstAddress);
    EXPECT_EQ(&pool.get(1), secondAddress);
    expectSameOrder(first.order, makeOrder(1, 111, 11));
    expectSameOrder(second.order, makeOrder(2, 222, 22));
    // Activity in other slots must not reset this node's links.
    EXPECT_EQ(first.previous, 41u);
    EXPECT_EQ(first.next, 42u);
    EXPECT_EQ(second.previous, INVALID_INDEX);
    EXPECT_EQ(second.next, INVALID_INDEX);

    first.order.quantity = 7;
    EXPECT_EQ(pool.get(0).order.quantity, 7);
}

// ===========================================================================
// OrderNode linking fields
// ===========================================================================

// INVALID_INDEX is the "no neighbour" sentinel and must never be a real slot.
TEST(OrderPoolNodeTest, InvalidIndexIsSizeMax) {
    static_assert(INVALID_INDEX == std::numeric_limits<std::size_t>::max());
    static_assert(std::is_same_v<decltype(OrderNode::previous), std::size_t>);
    static_assert(std::is_same_v<decltype(OrderNode::next), std::size_t>);
    SUCCEED();
}

// A freshly acquired node is unlinked: both neighbours are INVALID_INDEX.
TEST(OrderPoolNodeTest, NewlyAcquiredNodesAreUnlinked) {
    OrderPool pool(5);
    for (OrderId id = 1; id <= 5; ++id) {
        const std::optional<std::size_t> slot = pool.acquire(makeOrder(id));
        ASSERT_TRUE(slot.has_value());
        const OrderNode& node = pool.get(slot.value());
        EXPECT_EQ(node.previous, INVALID_INDEX) << "slot " << slot.value();
        EXPECT_EQ(node.next, INVALID_INDEX) << "slot " << slot.value();
    }
}

// The order book will thread its price-level lists through these fields, so
// they must be writable through get() and the writes must persist.
TEST(OrderPoolNodeTest, LinkingFieldsAreModifiableThroughMutableReference) {
    OrderPool pool(3);
    for (OrderId id = 1; id <= 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }

    // Build 0 <-> 1 <-> 2.
    pool.get(0).next = 1;
    pool.get(1).previous = 0;
    pool.get(1).next = 2;
    pool.get(2).previous = 1;

    const OrderPool& constPool = pool;
    EXPECT_EQ(constPool.get(0).previous, INVALID_INDEX);
    EXPECT_EQ(constPool.get(0).next, 1u);
    EXPECT_EQ(constPool.get(1).previous, 0u);
    EXPECT_EQ(constPool.get(1).next, 2u);
    EXPECT_EQ(constPool.get(2).previous, 1u);
    EXPECT_EQ(constPool.get(2).next, INVALID_INDEX);

    // Writing links does not disturb the stored order.
    expectSameOrder(pool.get(1).order, makeOrder(2));

    // Write through a held reference too.
    OrderNode& middle = pool.get(1);
    middle.previous = INVALID_INDEX;
    middle.next = INVALID_INDEX;
    EXPECT_EQ(pool.get(1).previous, INVALID_INDEX);
    EXPECT_EQ(pool.get(1).next, INVALID_INDEX);
}

// Releasing a linked node and reacquiring the slot must give a clean,
// unlinked node: stale links would corrupt whatever list it joins next.
TEST(OrderPoolNodeTest, ReacquiredSlotHasLinksResetToInvalid) {
    OrderPool pool(3);
    for (OrderId id = 1; id <= 3; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    pool.get(1).previous = 0;
    pool.get(1).next = 2;

    ASSERT_TRUE(pool.release(1));
    const std::optional<std::size_t> slot = pool.acquire(makeOrder(50));
    ASSERT_EQ(slot, std::optional<std::size_t>(1));  // same slot (LIFO)
    EXPECT_EQ(pool.get(1).previous, INVALID_INDEX);
    EXPECT_EQ(pool.get(1).next, INVALID_INDEX);
}

// Same, with the extreme valid indices 0 and capacity - 1 as stale links,
// over several release/reacquire cycles.
TEST(OrderPoolNodeTest, RepeatedReuseAlwaysResetsLinks) {
    const std::size_t capacity = 4;
    OrderPool pool(capacity);
    for (OrderId id = 0; id < capacity; ++id) { ASSERT_TRUE(pool.acquire(makeOrder(id)).has_value()); }
    for (OrderId cycle = 0; cycle < 20; ++cycle) {
        const std::size_t slot = cycle % capacity;
        pool.get(slot).previous = 0;
        pool.get(slot).next = capacity - 1;
        ASSERT_TRUE(pool.release(slot));
        ASSERT_EQ(pool.acquire(makeOrder(100 + cycle)), std::optional<std::size_t>(slot));
        EXPECT_EQ(pool.get(slot).previous, INVALID_INDEX) << "cycle " << cycle;
        EXPECT_EQ(pool.get(slot).next, INVALID_INDEX) << "cycle " << cycle;
        EXPECT_EQ(pool.get(slot).order.id, 100 + cycle) << "cycle " << cycle;
    }
}

// A reacquired node carries the new order's data in every field, and its
// links are reset, while neighbouring linked nodes keep their links.
TEST(OrderPoolNodeTest, ReacquiredNodeHasNewOrderAndNeighboursUnchanged) {
    OrderPool pool(3);
    const Order oldOrder = makeOrder(1, 100, 10, Side::Buy, OrderType::Limit);
    const Order newOrder = makeOrder(2, 0, 77, Side::Sell, OrderType::Market);
    ASSERT_EQ(pool.acquire(makeOrder(10)), std::optional<std::size_t>(0));
    ASSERT_EQ(pool.acquire(oldOrder), std::optional<std::size_t>(1));
    ASSERT_EQ(pool.acquire(makeOrder(30)), std::optional<std::size_t>(2));
    pool.get(0).next = 1;
    pool.get(1).previous = 0;
    pool.get(1).next = 2;
    pool.get(2).previous = 1;

    ASSERT_TRUE(pool.release(1));
    ASSERT_EQ(pool.acquire(newOrder), std::optional<std::size_t>(1));
    expectSameOrder(pool.get(1).order, newOrder);
    EXPECT_EQ(pool.get(1).previous, INVALID_INDEX);
    EXPECT_EQ(pool.get(1).next, INVALID_INDEX);

    // The pool does not unlink neighbours on release; that is the caller's job.
    EXPECT_EQ(pool.get(0).next, 1u);
    EXPECT_EQ(pool.get(2).previous, 1u);
}

// A full-pool acquire failure must not reset links on any existing node.
TEST(OrderPoolNodeTest, FailedAcquireLeavesLinksUntouched) {
    OrderPool pool(2);
    ASSERT_TRUE(pool.acquire(makeOrder(1)).has_value());
    ASSERT_TRUE(pool.acquire(makeOrder(2)).has_value());
    pool.get(0).next = 1;
    pool.get(1).previous = 0;
    EXPECT_EQ(pool.acquire(makeOrder(3)), std::nullopt);
    EXPECT_EQ(pool.get(0).next, 1u);
    EXPECT_EQ(pool.get(1).previous, 0u);
    EXPECT_EQ(pool.get(0).previous, INVALID_INDEX);
    EXPECT_EQ(pool.get(1).next, INVALID_INDEX);
}

// ===========================================================================
// 16. Randomized stress against a reference model
// ===========================================================================

// Reference model: a vector<optional<Order>> for slot contents and a vector
// used as a LIFO free stack, mirroring the documented behaviour. Each step
// randomly acquires, releases a random occupied slot, releases an invalid
// index, or mutates the order and links through get(). After every step the
// pool must agree with the model on size, capacity, empty/full and
// (periodically) every slot, including its previous/next links.
TEST(OrderPoolStressTest, RandomOperationsMatchReferenceModel) {
    const std::size_t capacity = 257;
    OrderPool pool(capacity);

    std::vector<std::optional<Order>> model(capacity);
    std::vector<std::size_t> freeStack;
    for (std::size_t i = capacity; i > 0; --i) { freeStack.push_back(i - 1); }
    std::vector<std::size_t> occupiedList;
    std::vector<std::size_t> modelPrevious(capacity, INVALID_INDEX);
    std::vector<std::size_t> modelNext(capacity, INVALID_INDEX);

    std::mt19937 rng(987654321u);
    std::uniform_int_distribution<std::size_t> linkValue(0, capacity - 1);
    std::uniform_int_distribution<int> op(0, 99);
    std::uniform_int_distribution<Price> price(1, 20'000);
    std::uniform_int_distribution<Quantity> quantity(1, 1'000);
    std::bernoulli_distribution sideCoin(0.5);

    std::size_t acquisitions = 0;
    std::size_t releases = 0;
    OrderId nextId = 1;
    const std::size_t steps = 400'000;

    for (std::size_t step = 0; step < steps; ++step) {
        const int choice = op(rng);
        if (choice < 50) {
            // acquire
            const Order order = makeOrder(nextId++, price(rng), quantity(rng),
                                          sideCoin(rng) ? Side::Buy : Side::Sell,
                                          sideCoin(rng) ? OrderType::Limit : OrderType::Market);
            const std::optional<std::size_t> slot = pool.acquire(order);
            if (freeStack.empty()) {
                ASSERT_EQ(slot, std::nullopt) << "step " << step;
            } else {
                const std::size_t expected = freeStack.back();
                freeStack.pop_back();
                ASSERT_EQ(slot, std::optional<std::size_t>(expected)) << "step " << step;
                model[expected] = order;
                // Fresh node: links reset even if the slot held links before.
                ASSERT_EQ(pool.get(expected).previous, INVALID_INDEX) << "step " << step;
                ASSERT_EQ(pool.get(expected).next, INVALID_INDEX) << "step " << step;
                modelPrevious[expected] = INVALID_INDEX;
                modelNext[expected] = INVALID_INDEX;
                occupiedList.push_back(expected);
                ++acquisitions;
            }
        } else if (choice < 90) {
            // release a random occupied slot (or a free one if none)
            if (occupiedList.empty()) {
                ASSERT_FALSE(pool.release(0)) << "step " << step;
            } else {
                std::uniform_int_distribution<std::size_t> pick(0, occupiedList.size() - 1);
                const std::size_t k = pick(rng);
                const std::size_t slot = occupiedList[k];
                occupiedList[k] = occupiedList.back();
                occupiedList.pop_back();
                ASSERT_TRUE(pool.release(slot)) << "step " << step;
                model[slot].reset();
                freeStack.push_back(slot);
                ++releases;
                // A second release of the same slot must fail.
                ASSERT_FALSE(pool.release(slot)) << "step " << step;
            }
        } else if (choice < 95) {
            // invalid releases: out of bounds or a free slot
            ASSERT_FALSE(pool.release(capacity + (step % 7))) << "step " << step;
            ASSERT_FALSE(pool.release(std::numeric_limits<std::size_t>::max())) << "step " << step;
            if (!freeStack.empty()) {
                ASSERT_FALSE(pool.release(freeStack.back())) << "step " << step;
            }
        } else {
            // mutate through get()
            if (!occupiedList.empty()) {
                std::uniform_int_distribution<std::size_t> pick(0, occupiedList.size() - 1);
                const std::size_t slot = occupiedList[pick(rng)];
                const Quantity q = quantity(rng);
                pool.get(slot).order.quantity = q;
                model[slot]->quantity = q;
                // Link it somewhere, as an intrusive list would.
                const std::size_t previous = linkValue(rng);
                const std::size_t next = linkValue(rng);
                pool.get(slot).previous = previous;
                pool.get(slot).next = next;
                modelPrevious[slot] = previous;
                modelNext[slot] = next;
            }
        }

        ASSERT_EQ(pool.capacity(), capacity) << "step " << step;
        ASSERT_EQ(pool.size(), occupiedList.size()) << "step " << step;
        ASSERT_EQ(pool.empty(), occupiedList.empty()) << "step " << step;
        ASSERT_EQ(pool.full(), occupiedList.size() == capacity) << "step " << step;

        if (step % 997 == 0 || step + 1 == steps) {
            for (std::size_t i = 0; i < capacity; ++i) {
                ASSERT_EQ(pool.isOccupied(i), model[i].has_value()) << "step " << step << " slot " << i;
                if (model[i].has_value()) {
                    ASSERT_TRUE(sameOrder(pool.get(i).order, model[i].value()))
                        << "step " << step << " slot " << i;
                    ASSERT_EQ(pool.get(i).previous, modelPrevious[i]) << "step " << step << " slot " << i;
                    ASSERT_EQ(pool.get(i).next, modelNext[i]) << "step " << step << " slot " << i;
                } else {
                    ASSERT_THROW(pool.get(i), std::out_of_range) << "step " << step << " slot " << i;
                }
            }
        }
    }
    EXPECT_GE(acquisitions, 100'000u);
    EXPECT_GE(releases, 100'000u);
}

// ===========================================================================
// 17. Copy and move are disabled
// ===========================================================================

// Copying or moving a pool would duplicate or steal slot ownership while
// outstanding indices/references still point at the original.
TEST(OrderPoolTypeTraitsTest, NonCopyableAndNonMovable) {
    static_assert(!std::is_copy_constructible_v<OrderPool>, "OrderPool must not be copy-constructible");
    static_assert(!std::is_copy_assignable_v<OrderPool>, "OrderPool must not be copy-assignable");
    static_assert(!std::is_move_constructible_v<OrderPool>, "OrderPool must not be move-constructible");
    static_assert(!std::is_move_assignable_v<OrderPool>, "OrderPool must not be move-assignable");
    // The constructor is explicit: no implicit conversion from a size.
    static_assert(!std::is_convertible_v<std::size_t, OrderPool>, "constructor must be explicit");
    static_assert(std::is_constructible_v<OrderPool, std::size_t>);
    SUCCEED();
}
