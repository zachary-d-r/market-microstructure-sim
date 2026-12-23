// Tests for PooledStorage and OptimizedOrderBook (BasicOrderBook<PooledStorage>).
//
// Three layers:
//   1. PooledStorage on its own, through the storage-policy interface
//      (contains, canInsert, bestPrice, orderCount, levelCount, insert, erase,
//      find, front).
//   2. OptimizedOrderBook through the public book interface: matching,
//      market orders, modifications, and what changes when the pool is full.
//   3. Differential tests: the same events through OrderBook and
//      OptimizedOrderBook must give identical results and identical observable
//      book state whenever the pool is large enough, including randomized
//      streams from EventGenerator.
//
// Finite-capacity behaviour being checked (see docs/pooled_storage.md):
//   - BasicOrderBook rejects a *limit* order before matching when
//     canInsert() is false, so a rejected order never has trades. This
//     includes limit orders that would have filled completely.
//   - Market orders never need a slot and still execute when the pool is full.
//   - modifyOrder cancels first, so it works even when the pool is full.
//   - The smallest capacity that is indistinguishable from OrderBook for a
//     stream is (largest resting-order count OrderBook reaches) + 1.

#include "optimized_order_book.hpp"
#include "pooled_storage.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "event_generator.hpp"
#include "order_book.hpp"
#include "order_book_storage.hpp"
#include "replay_engine.hpp"
#include "types.hpp"

namespace {

Order limitOrder(OrderId id, Side side, Price price, Quantity quantity) {
    Order order{};
    order.id = id;
    order.side = side;
    order.price = price;
    order.quantity = quantity;
    order.orderType = OrderType::Limit;
    return order;
}

Order marketOrder(OrderId id, Side side, Quantity quantity) {
    Order order{};
    order.id = id;
    order.side = side;
    order.price = 0;
    order.quantity = quantity;
    order.orderType = OrderType::Market;
    return order;
}

void expectTrade(const Trade& trade, OrderId maker, OrderId taker, Price price, Quantity quantity,
                 Side takerSide) {
    EXPECT_EQ(trade.makerOrderId, maker);
    EXPECT_EQ(trade.takerOrderId, taker);
    EXPECT_EQ(trade.price, price);
    EXPECT_EQ(trade.quantity, quantity);
    EXPECT_EQ(trade.takerSide, takerSide);
}

bool sameTrade(const Trade& a, const Trade& b) {
    return a.makerOrderId == b.makerOrderId && a.takerOrderId == b.takerOrderId && a.price == b.price &&
           a.quantity == b.quantity && a.takerSide == b.takerSide;
}

// Pull the resting order ids on one side, in priority order, by repeatedly
// reading front() and erasing it. Destructive: used at the end of a test.
std::vector<OrderId> drainIds(PooledStorage& storage, Side side) {
    std::vector<OrderId> ids;
    while (storage.bestPrice(side).has_value()) {
        const OrderId id = storage.front(side).id;
        ids.push_back(id);
        EXPECT_TRUE(storage.erase(id));
    }
    return ids;
}

}  // namespace

// ===========================================================================
// Interface conformance
// ===========================================================================

TEST(PooledStorageTraits, SatisfiesStorageConceptAndIsPinned) {
    static_assert(OrderBookStorage<PooledStorage>);
    static_assert(OrderBookStorage<StandardStorage>);
    static_assert(std::is_same_v<OptimizedOrderBook, BasicOrderBook<PooledStorage>>);
    static_assert(std::is_same_v<OrderBook, BasicOrderBook<StandardStorage>>);
    // The pool owns slots that indices point into; it must not be copied or moved.
    static_assert(!std::is_copy_constructible_v<PooledStorage>);
    static_assert(!std::is_move_constructible_v<PooledStorage>);
    static_assert(!std::is_default_constructible_v<PooledStorage>);
    static_assert(std::is_constructible_v<OptimizedOrderBook, std::in_place_t, std::size_t>);
    SUCCEED();
}

// ===========================================================================
// 1. PooledStorage directly
// ===========================================================================

TEST(PooledStorageTest, NewStorageIsEmpty) {
    const PooledStorage storage(8);
    EXPECT_EQ(storage.orderCount(), 0u);
    EXPECT_EQ(storage.levelCount(), 0u);
    EXPECT_TRUE(storage.canInsert());
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::nullopt);
    EXPECT_EQ(storage.bestPrice(Side::Sell), std::nullopt);
    EXPECT_FALSE(storage.contains(1));
}

// Insert makes the order visible through every query.
TEST(PooledStorageTest, InsertAndLookup) {
    PooledStorage storage(8);
    ASSERT_TRUE(storage.insert(limitOrder(1, Side::Buy, 100, 5)));
    ASSERT_TRUE(storage.insert(limitOrder(2, Side::Sell, 105, 7)));
    EXPECT_TRUE(storage.contains(1));
    EXPECT_TRUE(storage.contains(2));
    EXPECT_FALSE(storage.contains(3));
    EXPECT_EQ(storage.orderCount(), 2u);
    EXPECT_EQ(storage.levelCount(), 2u);
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::optional<Price>(100));
    EXPECT_EQ(storage.bestPrice(Side::Sell), std::optional<Price>(105));

    Order* found = storage.find(2);
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->id, 2u);
    EXPECT_EQ(found->price, 105);
    EXPECT_EQ(found->quantity, 7);
    EXPECT_EQ(found->side, Side::Sell);
    EXPECT_EQ(storage.find(99), nullptr);
}

// find() and front() return references into the pool: writes stick.
TEST(PooledStorageTest, FindAndFrontReturnMutableStoredOrder) {
    PooledStorage storage(4);
    ASSERT_TRUE(storage.insert(limitOrder(1, Side::Sell, 100, 10)));
    storage.find(1)->quantity = 4;
    EXPECT_EQ(storage.front(Side::Sell).quantity, 4);
    storage.front(Side::Sell).quantity = 2;
    EXPECT_EQ(storage.find(1)->quantity, 2);
    EXPECT_EQ(&storage.front(Side::Sell), storage.find(1));
}

// Best price follows the comparator on each side.
TEST(PooledStorageTest, BestPricePerSide) {
    PooledStorage storage(8);
    for (Price p : {100, 102, 101}) {
        ASSERT_TRUE(storage.insert(limitOrder(static_cast<OrderId>(p), Side::Buy, p, 1)));
    }
    for (Price p : {110, 108, 109}) {
        ASSERT_TRUE(storage.insert(limitOrder(static_cast<OrderId>(p), Side::Sell, p, 1)));
    }
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::optional<Price>(102));
    EXPECT_EQ(storage.bestPrice(Side::Sell), std::optional<Price>(108));
    EXPECT_EQ(storage.levelCount(), 6u);
}

// Price-time priority: best price first, FIFO within a price.
TEST(PooledStorageTest, FrontFollowsPriceThenFifo) {
    PooledStorage storage(16);
    ASSERT_TRUE(storage.insert(limitOrder(1, Side::Buy, 100, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(2, Side::Buy, 101, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(3, Side::Buy, 100, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(4, Side::Buy, 101, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(5, Side::Buy, 99, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(6, Side::Sell, 105, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(7, Side::Sell, 104, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(8, Side::Sell, 105, 1)));
    EXPECT_EQ(drainIds(storage, Side::Buy), (std::vector<OrderId>{2, 4, 1, 3, 5}));
    EXPECT_EQ(drainIds(storage, Side::Sell), (std::vector<OrderId>{7, 6, 8}));
    EXPECT_EQ(storage.orderCount(), 0u);
    EXPECT_EQ(storage.levelCount(), 0u);
}

// A duplicate id is refused and nothing changes, even when the duplicate is
// on the other side or at another price.
TEST(PooledStorageTest, DuplicateIdRejectedWithoutChangingState) {
    PooledStorage storage(4);
    ASSERT_TRUE(storage.insert(limitOrder(1, Side::Buy, 100, 5)));
    EXPECT_FALSE(storage.insert(limitOrder(1, Side::Buy, 100, 9)));
    EXPECT_FALSE(storage.insert(limitOrder(1, Side::Sell, 200, 9)));
    EXPECT_EQ(storage.orderCount(), 1u);
    EXPECT_EQ(storage.levelCount(), 1u);
    EXPECT_EQ(storage.bestPrice(Side::Sell), std::nullopt);
    EXPECT_EQ(storage.find(1)->quantity, 5);
    // The duplicate did not consume a pool slot: three more fit.
    ASSERT_TRUE(storage.insert(limitOrder(2, Side::Buy, 100, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(3, Side::Buy, 100, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(4, Side::Buy, 100, 1)));
    EXPECT_FALSE(storage.canInsert());
}

// Cancellation: erase removes exactly that order and keeps FIFO for the rest.
TEST(PooledStorageTest, EraseRemovesOrderAndKeepsFifo) {
    PooledStorage storage(8);
    for (OrderId id = 1; id <= 4; ++id) { ASSERT_TRUE(storage.insert(limitOrder(id, Side::Sell, 100, 1))); }
    EXPECT_TRUE(storage.erase(2));
    EXPECT_FALSE(storage.contains(2));
    EXPECT_EQ(storage.find(2), nullptr);
    EXPECT_EQ(storage.orderCount(), 3u);
    EXPECT_FALSE(storage.erase(2));   // already gone
    EXPECT_FALSE(storage.erase(42));  // never existed
    EXPECT_EQ(drainIds(storage, Side::Sell), (std::vector<OrderId>{1, 3, 4}));
}

// Removing the last order at a price removes the level; other levels stay.
TEST(PooledStorageTest, EmptyPriceLevelIsRemoved) {
    PooledStorage storage(8);
    ASSERT_TRUE(storage.insert(limitOrder(1, Side::Buy, 101, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(2, Side::Buy, 101, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(3, Side::Buy, 100, 1)));
    ASSERT_EQ(storage.levelCount(), 2u);

    ASSERT_TRUE(storage.erase(1));
    EXPECT_EQ(storage.levelCount(), 2u);
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::optional<Price>(101));
    ASSERT_TRUE(storage.erase(2));
    EXPECT_EQ(storage.levelCount(), 1u);
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::optional<Price>(100));
    ASSERT_TRUE(storage.erase(3));
    EXPECT_EQ(storage.levelCount(), 0u);
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::nullopt);

    // The level can be recreated.
    ASSERT_TRUE(storage.insert(limitOrder(4, Side::Buy, 101, 1)));
    EXPECT_EQ(storage.bestPrice(Side::Buy), std::optional<Price>(101));
    EXPECT_EQ(storage.front(Side::Buy).id, 4u);
}

// Exhaustion: once capacity orders rest, canInsert is false and insert fails
// without side effects (no empty price level left behind).
TEST(PooledStorageTest, PoolExhaustion) {
    PooledStorage storage(3);
    for (OrderId id = 1; id <= 3; ++id) {
        EXPECT_TRUE(storage.canInsert());
        ASSERT_TRUE(storage.insert(limitOrder(id, Side::Buy, 100, 1)));
    }
    EXPECT_FALSE(storage.canInsert());
    EXPECT_FALSE(storage.insert(limitOrder(4, Side::Sell, 200, 1)));
    EXPECT_FALSE(storage.contains(4));
    EXPECT_EQ(storage.orderCount(), 3u);
    EXPECT_EQ(storage.levelCount(), 1u);
    EXPECT_EQ(storage.bestPrice(Side::Sell), std::nullopt) << "failed insert left an empty level";

    ASSERT_TRUE(storage.erase(2));
    EXPECT_TRUE(storage.canInsert());
    EXPECT_TRUE(storage.insert(limitOrder(4, Side::Sell, 200, 1)));
    EXPECT_FALSE(storage.canInsert());
}

TEST(PooledStorageTest, ZeroCapacityStoresNothing) {
    PooledStorage storage(0);
    EXPECT_FALSE(storage.canInsert());
    EXPECT_FALSE(storage.insert(limitOrder(1, Side::Buy, 100, 1)));
    EXPECT_EQ(storage.orderCount(), 0u);
    EXPECT_EQ(storage.levelCount(), 0u);
}

// Released slots are reused: a capacity-2 pool survives 100k insert/erase
// cycles, and FIFO is still correct with recycled slots.
TEST(PooledStorageTest, ReleasedSlotsAreReused) {
    PooledStorage storage(2);
    for (OrderId id = 1; id <= 100'000; ++id) {
        ASSERT_TRUE(storage.insert(limitOrder(id, (id % 2 == 0) ? Side::Buy : Side::Sell, 100 + (id % 7), 1)))
            << "id " << id;
        ASSERT_TRUE(storage.erase(id)) << "id " << id;
    }
    EXPECT_EQ(storage.orderCount(), 0u);
    EXPECT_EQ(storage.levelCount(), 0u);

    ASSERT_TRUE(storage.insert(limitOrder(200'001, Side::Sell, 100, 1)));
    ASSERT_TRUE(storage.insert(limitOrder(200'002, Side::Sell, 100, 1)));
    ASSERT_TRUE(storage.erase(200'001));
    ASSERT_TRUE(storage.insert(limitOrder(200'003, Side::Sell, 100, 1)));  // reuses 200'001's slot
    EXPECT_EQ(drainIds(storage, Side::Sell), (std::vector<OrderId>{200'002, 200'003}));
}

// front() on an empty side is outside the contract; PooledStorage throws
// std::invalid_argument there (documented, not relied on by the book).
TEST(PooledStorageTest, FrontOnEmptySideThrows) {
    PooledStorage storage(2);
    EXPECT_THROW(storage.front(Side::Buy), std::invalid_argument);
    EXPECT_THROW(storage.front(Side::Sell), std::invalid_argument);
}

// ===========================================================================
// 2. OptimizedOrderBook behaviour
// ===========================================================================

class OptimizedOrderBookTest : public ::testing::Test {
protected:
    OptimizedOrderBook book{std::in_place, std::size_t{64}};
};

TEST_F(OptimizedOrderBookTest, RestingLimitOrdersAndCancel) {
    EXPECT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 5)).orderAccepted);
    EXPECT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 102, 5)).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>(100));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>(102));
    EXPECT_EQ(book.spread(), std::optional<Price>(2));
    EXPECT_EQ(book.midprice(), std::optional<double>(101.0));
    EXPECT_TRUE(book.containsOrder(1));
    EXPECT_EQ(book.activeOrderCount(), 2u);
    EXPECT_EQ(book.priceLevelCount(), 2u);

    const OrderResult cancel = book.cancelOrder(1);
    EXPECT_TRUE(cancel.orderAccepted);
    EXPECT_TRUE(cancel.trades.empty());
    EXPECT_FALSE(book.containsOrder(1));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.priceLevelCount(), 1u);
}

TEST_F(OptimizedOrderBookTest, DuplicateIdIsRejected) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 5)).orderAccepted);
    const OrderResult dup = book.submitOrder(limitOrder(1, Side::Sell, 100, 5));
    EXPECT_FALSE(dup.orderAccepted);
    EXPECT_TRUE(dup.trades.empty());
    EXPECT_EQ(book.activeOrderCount(), 1u);
    EXPECT_FALSE(book.addRestingOrder(limitOrder(1, Side::Buy, 99, 1)));
}

TEST_F(OptimizedOrderBookTest, PartialFillOfRestingOrder) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 10)).orderAccepted);
    const OrderResult r = book.submitOrder(limitOrder(2, Side::Buy, 100, 4));
    ASSERT_TRUE(r.orderAccepted);
    ASSERT_EQ(r.trades.size(), 1u);
    expectTrade(r.trades[0], 1, 2, 100, 4, Side::Buy);
    EXPECT_TRUE(book.containsOrder(1));
    EXPECT_FALSE(book.containsOrder(2));
    // Remaining 6 is still at the front.
    const OrderResult rest = book.submitOrder(limitOrder(3, Side::Buy, 100, 6));
    ASSERT_EQ(rest.trades.size(), 1u);
    expectTrade(rest.trades[0], 1, 3, 100, 6, Side::Buy);
    EXPECT_EQ(book.activeOrderCount(), 0u);
}

TEST_F(OptimizedOrderBookTest, PartialFillOfIncomingOrderRestsRemainder) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 3)).orderAccepted);
    const OrderResult r = book.submitOrder(limitOrder(2, Side::Buy, 101, 10));
    ASSERT_EQ(r.trades.size(), 1u);
    expectTrade(r.trades[0], 1, 2, 100, 3, Side::Buy);
    EXPECT_TRUE(book.containsOrder(2));
    EXPECT_EQ(book.bestBid(), std::optional<Price>(101));
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

TEST_F(OptimizedOrderBookTest, CompleteFillRemovesBothAndTheLevel) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 5)).orderAccepted);
    const OrderResult r = book.submitOrder(limitOrder(2, Side::Sell, 100, 5));
    ASSERT_EQ(r.trades.size(), 1u);
    expectTrade(r.trades[0], 1, 2, 100, 5, Side::Sell);
    EXPECT_EQ(book.activeOrderCount(), 0u);
    EXPECT_EQ(book.priceLevelCount(), 0u);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// Sweep several levels, FIFO inside each, at the maker's price.
TEST_F(OptimizedOrderBookTest, MultiLevelSweep) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 101, 2)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 100, 3)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(3, Side::Sell, 100, 1)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(4, Side::Sell, 103, 5)).orderAccepted);
    const OrderResult r = book.submitOrder(limitOrder(5, Side::Buy, 102, 10));
    ASSERT_EQ(r.trades.size(), 3u);
    expectTrade(r.trades[0], 2, 5, 100, 3, Side::Buy);
    expectTrade(r.trades[1], 3, 5, 100, 1, Side::Buy);
    expectTrade(r.trades[2], 1, 5, 101, 2, Side::Buy);
    EXPECT_EQ(book.bestBid(), std::optional<Price>(102));  // 4 left rests at 102
    EXPECT_EQ(book.bestAsk(), std::optional<Price>(103));
    EXPECT_EQ(book.activeOrderCount(), 2u);
    EXPECT_EQ(book.priceLevelCount(), 2u);
}

TEST_F(OptimizedOrderBookTest, MarketOrders) {
    // Market order into an empty side: accepted, no trades, nothing rests.
    const OrderResult none = book.submitOrder(marketOrder(1, Side::Buy, 5));
    EXPECT_TRUE(none.orderAccepted);
    EXPECT_TRUE(none.trades.empty());
    EXPECT_EQ(book.activeOrderCount(), 0u);

    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Buy, 99, 2)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(3, Side::Buy, 98, 2)).orderAccepted);
    const OrderResult r = book.submitOrder(marketOrder(4, Side::Sell, 10));
    ASSERT_TRUE(r.orderAccepted);
    ASSERT_EQ(r.trades.size(), 2u);
    expectTrade(r.trades[0], 2, 4, 99, 2, Side::Sell);
    expectTrade(r.trades[1], 3, 4, 98, 2, Side::Sell);
    EXPECT_FALSE(book.containsOrder(4));  // unfilled market remainder never rests
    EXPECT_EQ(book.activeOrderCount(), 0u);

    // A market order with a nonzero price is invalid.
    Order bad = marketOrder(5, Side::Buy, 1);
    bad.price = 100;
    EXPECT_FALSE(book.submitOrder(bad).orderAccepted);
}

// Reducing quantity at the same price keeps time priority.
TEST_F(OptimizedOrderBookTest, ModifyReduceKeepsPriority) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 100, 5)).orderAccepted);
    const OrderResult m = book.modifyOrder(1, 100, 2);
    EXPECT_TRUE(m.orderAccepted);
    EXPECT_TRUE(m.trades.empty());
    const OrderResult r = book.submitOrder(limitOrder(3, Side::Buy, 100, 3));
    ASSERT_EQ(r.trades.size(), 2u);
    expectTrade(r.trades[0], 1, 3, 100, 2, Side::Buy);
    expectTrade(r.trades[1], 2, 3, 100, 1, Side::Buy);
}

// Increasing quantity, or changing price, loses time priority.
TEST_F(OptimizedOrderBookTest, ModifyIncreaseOrRepriceLosesPriority) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.modifyOrder(1, 100, 6).orderAccepted);
    OrderResult r = book.submitOrder(limitOrder(3, Side::Buy, 100, 1));
    ASSERT_EQ(r.trades.size(), 1u);
    EXPECT_EQ(r.trades[0].makerOrderId, 2u);

    ASSERT_TRUE(book.modifyOrder(2, 101, 4).orderAccepted);  // reprice
    EXPECT_EQ(book.bestAsk(), std::optional<Price>(100));
    r = book.submitOrder(limitOrder(4, Side::Buy, 101, 10));
    ASSERT_EQ(r.trades.size(), 2u);
    expectTrade(r.trades[0], 1, 4, 100, 6, Side::Buy);
    expectTrade(r.trades[1], 2, 4, 101, 4, Side::Buy);
}

// A modify that crosses the spread trades immediately as the taker.
TEST_F(OptimizedOrderBookTest, ModifyThatCrossesExecutes) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 102, 3)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Buy, 100, 5)).orderAccepted);
    const OrderResult m = book.modifyOrder(2, 102, 5);
    ASSERT_TRUE(m.orderAccepted);
    ASSERT_EQ(m.trades.size(), 1u);
    expectTrade(m.trades[0], 1, 2, 102, 3, Side::Buy);
    EXPECT_EQ(book.bestBid(), std::optional<Price>(102));
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

TEST_F(OptimizedOrderBookTest, InvalidModifyIsRejected) {
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 5)).orderAccepted);
    EXPECT_FALSE(book.modifyOrder(99, 100, 5).orderAccepted);
    EXPECT_FALSE(book.modifyOrder(1, 100, 0).orderAccepted);
    EXPECT_FALSE(book.modifyOrder(1, 0, 5).orderAccepted);
    EXPECT_TRUE(book.containsOrder(1));
}

// --- Finite capacity ----------------------------------------------------------

// With the pool full, a new limit order is rejected before matching: no trades,
// nothing changes. This holds even if it would have filled completely.
TEST(OptimizedOrderBookCapacityTest, FullPoolRejectsLimitOrderBeforeMatching) {
    OptimizedOrderBook book(std::in_place, std::size_t{2});
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 101, 5)).orderAccepted);

    const OrderResult r = book.submitOrder(limitOrder(3, Side::Buy, 100, 3));  // would fully fill
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty()) << "a rejected order must never report trades";
    EXPECT_EQ(book.activeOrderCount(), 2u);
    EXPECT_FALSE(book.addRestingOrder(limitOrder(4, Side::Buy, 90, 1)));

    // OrderBook accepts the same order (documented difference).
    OrderBook reference;
    ASSERT_TRUE(reference.submitOrder(limitOrder(1, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(reference.submitOrder(limitOrder(2, Side::Sell, 101, 5)).orderAccepted);
    EXPECT_TRUE(reference.submitOrder(limitOrder(3, Side::Buy, 100, 3)).orderAccepted);
}

// Market orders never need a slot: they still trade with the pool full, and
// fills free slots for later limit orders.
TEST(OptimizedOrderBookCapacityTest, MarketOrdersWorkWhenFullAndFreeSlots) {
    OptimizedOrderBook book(std::in_place, std::size_t{2});
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Sell, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 101, 5)).orderAccepted);
    const OrderResult m = book.submitOrder(marketOrder(3, Side::Buy, 5));
    ASSERT_TRUE(m.orderAccepted);
    ASSERT_EQ(m.trades.size(), 1u);
    expectTrade(m.trades[0], 1, 3, 100, 5, Side::Buy);
    EXPECT_EQ(book.activeOrderCount(), 1u);
    EXPECT_TRUE(book.submitOrder(limitOrder(4, Side::Buy, 99, 1)).orderAccepted);
}

// Cancels free slots too.
TEST(OptimizedOrderBookCapacityTest, CancelFreesSlot) {
    OptimizedOrderBook book(std::in_place, std::size_t{1});
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 1)).orderAccepted);
    EXPECT_FALSE(book.submitOrder(limitOrder(2, Side::Buy, 100, 1)).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(book.submitOrder(limitOrder(2, Side::Buy, 100, 1)).orderAccepted);
}

// modifyOrder cancels before resubmitting, so it succeeds with a full pool,
// for both the in-place and the cancel-and-resubmit paths.
TEST(OptimizedOrderBookCapacityTest, ModifyWorksWhenFull) {
    OptimizedOrderBook book(std::in_place, std::size_t{2});
    ASSERT_TRUE(book.submitOrder(limitOrder(1, Side::Buy, 100, 5)).orderAccepted);
    ASSERT_TRUE(book.submitOrder(limitOrder(2, Side::Sell, 105, 5)).orderAccepted);
    EXPECT_TRUE(book.modifyOrder(1, 100, 3).orderAccepted);   // in place
    EXPECT_TRUE(book.modifyOrder(1, 101, 9).orderAccepted);   // cancel + resubmit
    EXPECT_EQ(book.bestBid(), std::optional<Price>(101));
    const OrderResult cross = book.modifyOrder(1, 105, 9);    // resubmit that trades
    ASSERT_TRUE(cross.orderAccepted);
    ASSERT_EQ(cross.trades.size(), 1u);
    expectTrade(cross.trades[0], 2, 1, 105, 5, Side::Buy);
    EXPECT_TRUE(book.containsOrder(1));
    EXPECT_EQ(book.activeOrderCount(), 1u);
}

TEST(OptimizedOrderBookCapacityTest, ZeroCapacityAcceptsOnlyMarketOrders) {
    OptimizedOrderBook book(std::in_place, std::size_t{0});
    EXPECT_FALSE(book.submitOrder(limitOrder(1, Side::Buy, 100, 1)).orderAccepted);
    EXPECT_TRUE(book.submitOrder(marketOrder(2, Side::Buy, 1)).orderAccepted);
    EXPECT_EQ(book.activeOrderCount(), 0u);
}

// Heavy churn through a tiny pool: slots are recycled indefinitely.
TEST(OptimizedOrderBookCapacityTest, SlotReuseUnderChurn) {
    OptimizedOrderBook book(std::in_place, std::size_t{3});
    OrderId id = 1;
    for (int round = 0; round < 30'000; ++round) {
        const OrderId maker = id++;
        const OrderId taker = id++;
        ASSERT_TRUE(book.submitOrder(limitOrder(maker, Side::Sell, 100 + (round % 5), 2)).orderAccepted);
        const OrderResult r = book.submitOrder(marketOrder(taker, Side::Buy, 2));
        ASSERT_EQ(r.trades.size(), 1u) << "round " << round;
        ASSERT_EQ(book.activeOrderCount(), 0u);
    }
    EXPECT_EQ(book.priceLevelCount(), 0u);
}

// ===========================================================================
// 3. Differential: OrderBook vs OptimizedOrderBook
// ===========================================================================

namespace {

struct DiffStats {
    std::size_t events = 0;
    std::size_t trades = 0;
    std::size_t maxResting = 0;
};

// Feed the same events to both books one at a time. After each event: same
// acceptance, same trades (all fields, same order), same bestBid/bestAsk/
// spread/midprice, same order and level counts, and containsOrder agrees for
// the event's id. Stops at the first difference.
template <typename BookA, typename BookB>
DiffStats runDifferential(BookA& a, BookB& b, const std::vector<Event>& events) {
    DiffStats stats;
    ReplayEngine engine;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& e = events[i];
        const OrderResult ra = engine.processEvent(a, e);
        const OrderResult rb = engine.processEvent(b, e);
        const std::string where = "event #" + std::to_string(i) + " seq " + std::to_string(e.sequenceNumber);

        EXPECT_EQ(ra.orderAccepted, rb.orderAccepted) << where;
        EXPECT_EQ(ra.trades.size(), rb.trades.size()) << where;
        const std::size_t n = std::min(ra.trades.size(), rb.trades.size());
        for (std::size_t t = 0; t < n; ++t) {
            EXPECT_TRUE(sameTrade(ra.trades[t], rb.trades[t])) << where << " trade " << t;
        }
        EXPECT_EQ(a.bestBid(), b.bestBid()) << where;
        EXPECT_EQ(a.bestAsk(), b.bestAsk()) << where;
        EXPECT_EQ(a.spread(), b.spread()) << where;
        EXPECT_EQ(a.midprice(), b.midprice()) << where;
        EXPECT_EQ(a.activeOrderCount(), b.activeOrderCount()) << where;
        EXPECT_EQ(a.priceLevelCount(), b.priceLevelCount()) << where;
        EXPECT_EQ(a.containsOrder(e.order.id), b.containsOrder(e.order.id)) << where;
        for (const Trade& t : ra.trades) {
            EXPECT_EQ(a.containsOrder(t.makerOrderId), b.containsOrder(t.makerOrderId)) << where;
        }
        if (::testing::Test::HasFailure()) { return stats; }

        ++stats.events;
        stats.trades += ra.trades.size();
        stats.maxResting = std::max(stats.maxResting, a.activeOrderCount());
    }
    return stats;
}

std::vector<Event> generateStream(std::uint32_t seed, std::uint64_t count, std::uint8_t limit,
                                  std::uint8_t cancel, std::uint8_t modify, std::uint8_t market,
                                  Price minPrice, Price maxPrice, Quantity maxQuantity) {
    GeneratorConfig config;
    config.seed = seed;
    config.events = count;
    config.limitWeight = limit;
    config.cancellationWeight = cancel;
    config.modificationWeight = modify;
    config.marketWeight = market;
    config.minPrice = minPrice;
    config.maxPrice = maxPrice;
    config.maxQuantity = maxQuantity;
    EventGenerator generator(config);
    return generator.generateEvents().measuredEvents;
}

// A hand-written stream that hits every path: resting, partial and full
// fills, multi-level sweeps, market orders, modifies of all kinds, cancels,
// and rejections (duplicate id, unknown cancel, bad modify).
void appendEvent(std::vector<Event>& events, EventType type, const Order& order) {
    Event e{};
    e.sequenceNumber = static_cast<SequenceNumber>(events.size() + 1);
    e.eventType = type;
    e.order = order;
    events.push_back(e);
}

std::vector<Event> scriptedStream() {
    std::vector<Event> events;
    appendEvent(events, EventType::Submit, limitOrder(1, Side::Sell, 101, 5));
    appendEvent(events, EventType::Submit, limitOrder(2, Side::Sell, 100, 3));
    appendEvent(events, EventType::Submit, limitOrder(3, Side::Sell, 100, 2));
    appendEvent(events, EventType::Submit, limitOrder(4, Side::Buy, 98, 4));
    appendEvent(events, EventType::Submit, limitOrder(5, Side::Buy, 99, 1));
    appendEvent(events, EventType::Submit, limitOrder(6, Side::Buy, 100, 4));   // fills 2 fully (3), 3 partially (1)
    appendEvent(events, EventType::Submit, marketOrder(7, Side::Sell, 3));      // sweeps bids
    appendEvent(events, EventType::Submit, limitOrder(2, Side::Buy, 90, 1));    // id 2 was filled, so reusable: accepted
    appendEvent(events, EventType::Submit, limitOrder(1, Side::Buy, 90, 1));    // duplicate of resting 1: rejected
    appendEvent(events, EventType::Modify, limitOrder(1, Side::Sell, 101, 2));  // reduce in place
    appendEvent(events, EventType::Modify, limitOrder(4, Side::Buy, 101, 10));  // reprice across: trades
    appendEvent(events, EventType::Cancel, limitOrder(77, Side::Buy, 0, 0));    // unknown: rejected
    appendEvent(events, EventType::Modify, limitOrder(4, Side::Buy, 0, 10));    // bad price: rejected
    appendEvent(events, EventType::Submit, limitOrder(8, Side::Sell, 102, 6));
    appendEvent(events, EventType::Submit, limitOrder(9, Side::Sell, 103, 6));
    appendEvent(events, EventType::Submit, limitOrder(10, Side::Buy, 103, 20)); // multi-level sweep, rests remainder
    appendEvent(events, EventType::Cancel, limitOrder(10, Side::Buy, 0, 0));
    appendEvent(events, EventType::Submit, marketOrder(11, Side::Buy, 5));      // empty ask side
    return events;
}

}  // namespace

TEST(OrderBookDifferentialTest, ScriptedScenarioIdentical) {
    const std::vector<Event> events = scriptedStream();
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, std::size_t{64});
    const DiffStats stats = runDifferential(standard, pooled, events);
    EXPECT_EQ(stats.events, events.size());
    EXPECT_GT(stats.trades, 5u);
}

// ReplayEngine::replay gives identical summaries for both books.
TEST(OrderBookDifferentialTest, ReplayResultsIdentical) {
    const std::vector<Event> events = generateStream(7, 50'000, 40, 30, 10, 20, 9'990, 10'010, 50);
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, std::size_t{50'000});
    ReplayEngine engine;
    const ReplayResult a = engine.replay(standard, events);
    const ReplayResult b = engine.replay(pooled, events);
    EXPECT_TRUE(a.streamValidity);
    EXPECT_TRUE(b.streamValidity);
    EXPECT_EQ(a.eventsProcessed, b.eventsProcessed);
    EXPECT_EQ(a.eventsAccepted, b.eventsAccepted);
    EXPECT_EQ(a.eventsAccepted, events.size());
    ASSERT_EQ(a.trades.size(), b.trades.size());
    for (std::size_t i = 0; i < a.trades.size(); ++i) {
        ASSERT_TRUE(sameTrade(a.trades[i], b.trades[i])) << "trade " << i;
    }
    EXPECT_EQ(standard.bestBid(), pooled.bestBid());
    EXPECT_EQ(standard.bestAsk(), pooled.bestAsk());
    EXPECT_EQ(standard.activeOrderCount(), pooled.activeOrderCount());
}

// Randomized differential testing over many seeds and workload shapes.
TEST(OrderBookDifferentialTest, RandomizedEventGeneratorStreams) {
    struct Shape {
        const char* name;
        std::uint8_t limit, cancel, modify, market;
        Price minPrice, maxPrice;
        Quantity maxQuantity;
    };
    const std::vector<Shape> shapes = {
        {"defaults", 40, 30, 10, 20, 9'900, 10'100, 100},
        {"deep book", 70, 10, 15, 5, 9'990, 10'010, 50},
        {"tight crossing", 40, 10, 20, 30, 1'000, 1'002, 10},
        {"modify heavy", 30, 10, 50, 10, 9'995, 10'005, 30},
        {"market heavy", 30, 10, 10, 50, 9'995, 10'005, 20},
    };
    std::size_t totalTrades = 0;
    for (const Shape& shape : shapes) {
        for (std::uint32_t seed = 1; seed <= 6; ++seed) {
            SCOPED_TRACE(std::string(shape.name) + " seed " + std::to_string(seed));
            const std::vector<Event> events = generateStream(seed, 20'000, shape.limit, shape.cancel,
                                                             shape.modify, shape.market, shape.minPrice,
                                                             shape.maxPrice, shape.maxQuantity);
            OrderBook standard;
            OptimizedOrderBook pooled(std::in_place, events.size());
            const DiffStats stats = runDifferential(standard, pooled, events);
            ASSERT_EQ(stats.events, events.size());
            totalTrades += stats.trades;
        }
    }
    EXPECT_GT(totalTrades, 10'000u);
}

// The smallest capacity indistinguishable from OrderBook is maxResting + 1:
// at that size the pool is never full when a limit order arrives.
TEST(OrderBookDifferentialTest, CapacityMaxRestingPlusOneIsSufficient) {
    for (std::uint32_t seed = 11; seed <= 15; ++seed) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        const std::vector<Event> events = generateStream(seed, 20'000, 70, 10, 15, 5, 9'990, 10'010, 50);

        // Measure the peak resting count with the standard book.
        OrderBook probe;
        ReplayEngine engine;
        std::size_t maxResting = 0;
        for (const Event& e : events) {
            engine.processEvent(probe, e);
            maxResting = std::max(maxResting, probe.activeOrderCount());
        }
        ASSERT_GT(maxResting, 10u) << "workload should build some depth";

        OrderBook standard;
        OptimizedOrderBook pooled(std::in_place, maxResting + 1);
        const DiffStats stats = runDifferential(standard, pooled, events);
        EXPECT_EQ(stats.events, events.size());
    }
}

// Below that size the books may diverge, but only in the documented way:
// the pool never exceeds capacity, rejected events never trade, and every
// event the pooled book rejects while the standard book accepts it is either
// a limit submit that arrived with the pool full, or a cancel/modify of an
// order that is not resting in the pooled book (because an earlier divergence
// meant it was never stored there, or was filled differently).
TEST(OrderBookDifferentialTest, UndersizedPoolDivergesOnlyByRejectingLimitOrders) {
    const std::vector<Event> events = generateStream(21, 20'000, 70, 10, 15, 5, 9'990, 10'010, 50);
    const std::size_t capacity = 8;
    OrderBook standard;
    OptimizedOrderBook pooled(std::in_place, capacity);
    ReplayEngine engine;
    std::size_t extraRejections = 0;
    for (std::size_t i = 0; i < events.size(); ++i) {
        const Event& e = events[i];
        const bool wasFull = pooled.activeOrderCount() == capacity;
        const bool restingInPool = pooled.containsOrder(e.order.id);
        const OrderResult rs = engine.processEvent(standard, e);
        const OrderResult rp = engine.processEvent(pooled, e);
        ASSERT_LE(pooled.activeOrderCount(), capacity) << "event " << i;
        if (!rp.orderAccepted) {
            ASSERT_TRUE(rp.trades.empty()) << "event " << i;
        }
        if (rs.orderAccepted && !rp.orderAccepted) {
            ++extraRejections;
            const bool limitWhileFull =
                e.eventType == EventType::Submit && e.order.orderType == OrderType::Limit && wasFull;
            const bool notInPool =
                (e.eventType == EventType::Cancel || e.eventType == EventType::Modify) && !restingInPool;
            ASSERT_TRUE(limitWhileFull || notInPool) << "event " << i << " unexpected divergence";
        }
    }
    EXPECT_GT(extraRejections, 0u) << "capacity 8 should be too small for this workload";
}
