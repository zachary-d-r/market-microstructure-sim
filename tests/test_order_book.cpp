// Unit tests for OrderBook::validateOrder(), addRestingOrder(), cancelOrder(),
// modifyOrder(), submitOrder() (limit and market), bestBid(), bestAsk(), spread() and midprice().
//
// Scope: input validation and low-level resting-order insertion only.
// Matching, cancel, modify and execute are not implemented yet and are not
// tested here. addRestingOrder() is expected to insert without matching.
//
// Observability: the current public interface is validateOrder(),
// addRestingOrder(), cancelOrder(), submitOrder(), bestBid(), bestAsk(),
// spread() and midprice(). Whether an order ID is "active" (present in the ID index)
// is observed indirectly: a known-valid probe order with that ID is rejected by
// validateOrder() if, and only if, the ID is already active.
//
// Tests that need to see inside the book (FIFO order, level sorting, level
// counts) are in the OrderBookPending suite and are skipped until the book
// exposes read-only observers. See the comments there for what is needed.

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <vector>

#include "order_book.hpp"
#include "types.hpp"

namespace {

constexpr Price    kPrice = 100;
constexpr Quantity kQty   = 10;

Order makeOrder(OrderId id, Price price, Quantity qty, Side side) {
    Order o{};
    o.id       = id;
    o.price    = price;
    o.quantity = qty;
    o.side     = side;
    return o;
}

// Side values that are not Buy or Sell. Built from the underlying type so the
// test does not depend on the enumerator values.
Side invalidSide(std::uint8_t raw) { return static_cast<Side>(raw); }

class OrderBookTest : public ::testing::Test {
protected:
    OrderBook book;

    bool add(OrderId id, Price price, Quantity qty, Side side) {
        return book.addRestingOrder(makeOrder(id, price, qty, side));
    }

    // True if `id` is active in the book. Uses a probe that is valid in every
    // other respect, so a rejection can only be caused by a duplicate ID.
    bool idIsActive(OrderId id) const {
        return !book.validateOrder(makeOrder(id, kPrice, kQty, Side::Buy));
    }
};

using ValidateOrderTest   = OrderBookTest;
using AddRestingOrderTest = OrderBookTest;
using BestBidAskTest      = OrderBookTest;

}  // namespace

// ===========================================================================
// validateOrder(): acceptance of valid orders                    [criterion 1]
// ===========================================================================

// A plain buy order on an empty book is the basic happy path.
TEST_F(ValidateOrderTest, AcceptsValidBuyOrder) {
    EXPECT_TRUE(book.validateOrder(makeOrder(1, kPrice, kQty, Side::Buy)));
}

// Sell side must be accepted too. Guards against a check that only allows Buy.
TEST_F(ValidateOrderTest, AcceptsValidSellOrder) {
    EXPECT_TRUE(book.validateOrder(makeOrder(1, kPrice, kQty, Side::Sell)));
}

// Price 1 and quantity 1 are the smallest legal values. Catches off-by-one
// mistakes such as `> 1` or `>= 1` written the wrong way round.
TEST_F(ValidateOrderTest, AcceptsMinimumPositivePriceAndQuantity) {
    EXPECT_TRUE(book.validateOrder(makeOrder(1, 1, 1, Side::Buy)));
    EXPECT_TRUE(book.validateOrder(makeOrder(2, 1, 1, Side::Sell)));
}

// The largest representable price and quantity are positive and must be
// accepted. Catches overflow or narrowing inside the checks.
TEST_F(ValidateOrderTest, AcceptsMaximumPriceAndQuantity) {
    const Price    maxPrice = std::numeric_limits<Price>::max();
    const Quantity maxQty   = std::numeric_limits<Quantity>::max();
    EXPECT_TRUE(book.validateOrder(makeOrder(1, maxPrice, maxQty, Side::Buy)));
    EXPECT_TRUE(book.validateOrder(makeOrder(2, maxPrice, maxQty, Side::Sell)));
}

// IDs are supplied externally, so 0 and the maximum ID are ordinary IDs.
// Guards against treating 0 or max as a sentinel by accident.
TEST_F(ValidateOrderTest, AcceptsBoundaryOrderIds) {
    EXPECT_TRUE(book.validateOrder(makeOrder(0, kPrice, kQty, Side::Buy)));
    EXPECT_TRUE(book.validateOrder(
        makeOrder(std::numeric_limits<OrderId>::max(), kPrice, kQty, Side::Buy)));
}

// ===========================================================================
// validateOrder(): quantity                                      [criterion 2]
// ===========================================================================

// An order for zero shares is meaningless and must not rest.
TEST_F(ValidateOrderTest, RejectsZeroQuantity) {
    EXPECT_FALSE(book.validateOrder(makeOrder(1, kPrice, 0, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(2, kPrice, 0, Side::Sell)));
}

// Quantity is signed, so negative values are representable and must be
// rejected, including the most negative value.
TEST_F(ValidateOrderTest, RejectsNegativeQuantity) {
    const Quantity minQty = std::numeric_limits<Quantity>::min();
    EXPECT_FALSE(book.validateOrder(makeOrder(1, kPrice, -1, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(2, kPrice, -1, Side::Sell)));
    EXPECT_FALSE(book.validateOrder(makeOrder(3, kPrice, minQty, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(4, kPrice, minQty, Side::Sell)));
}

// ===========================================================================
// validateOrder(): price                                         [criterion 3]
// ===========================================================================

// Price is in integer ticks and must be strictly positive.
TEST_F(ValidateOrderTest, RejectsZeroPrice) {
    EXPECT_FALSE(book.validateOrder(makeOrder(1, 0, kQty, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(2, 0, kQty, Side::Sell)));
}

// Negative prices, including the most negative representable tick.
TEST_F(ValidateOrderTest, RejectsNegativePrice) {
    const Price minPrice = std::numeric_limits<Price>::min();
    EXPECT_FALSE(book.validateOrder(makeOrder(1, -1, kQty, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(2, -1, kQty, Side::Sell)));
    EXPECT_FALSE(book.validateOrder(makeOrder(3, minPrice, kQty, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(4, minPrice, kQty, Side::Sell)));
}

// ===========================================================================
// validateOrder(): side                                          [criterion 4]
// ===========================================================================

// Side is an enum backed by uint8_t, so any byte value can arrive from a
// decoded message or a bad cast. Only Buy and Sell are legal.
TEST_F(ValidateOrderTest, RejectsInvalidSideValues) {
    for (std::uint8_t raw : {std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{255}}) {
        SCOPED_TRACE(::testing::Message() << "raw side value = " << int{raw});
        EXPECT_FALSE(book.validateOrder(makeOrder(1, kPrice, kQty, invalidSide(raw))));
    }
}

// ===========================================================================
// validateOrder(): duplicate active IDs                          [criterion 5]
// ===========================================================================

// Re-using the ID of a resting order on the same side and price.
TEST_F(ValidateOrderTest, RejectsDuplicateIdSameSideSamePrice) {
    ASSERT_TRUE(add(7, kPrice, kQty, Side::Buy));
    EXPECT_FALSE(book.validateOrder(makeOrder(7, kPrice, kQty, Side::Buy)));
}

// The ID index is shared by both sides: a sell must not reuse a resting
// buy's ID, and the reverse.
TEST_F(ValidateOrderTest, RejectsDuplicateIdAcrossOppositeSides) {
    ASSERT_TRUE(add(7, kPrice, kQty, Side::Buy));
    ASSERT_TRUE(add(8, kPrice + 5, kQty, Side::Sell));
    EXPECT_FALSE(book.validateOrder(makeOrder(7, kPrice + 5, kQty, Side::Sell)));
    EXPECT_FALSE(book.validateOrder(makeOrder(8, kPrice, kQty, Side::Buy)));
}

// Uniqueness is per book, not per price level.
TEST_F(ValidateOrderTest, RejectsDuplicateIdAtDifferentPriceLevel) {
    ASSERT_TRUE(add(7, kPrice, kQty, Side::Buy));
    EXPECT_FALSE(book.validateOrder(makeOrder(7, kPrice - 1, kQty, Side::Buy)));
    EXPECT_FALSE(book.validateOrder(makeOrder(7, kPrice + 1, kQty, Side::Buy)));
}

// Only the ID matters: a duplicate with a different quantity is still a duplicate.
TEST_F(ValidateOrderTest, RejectsDuplicateIdWithDifferentQuantity) {
    ASSERT_TRUE(add(7, kPrice, kQty, Side::Sell));
    EXPECT_FALSE(book.validateOrder(makeOrder(7, kPrice, kQty + 1, Side::Sell)));
}

// An ID that is not resting is still accepted while other IDs are resting.
// Guards against rejecting everything once the book is non-empty.
TEST_F(ValidateOrderTest, AcceptsUnusedIdWhenBookIsNonEmpty) {
    ASSERT_TRUE(add(7, kPrice, kQty, Side::Buy));
    ASSERT_TRUE(add(8, kPrice + 1, kQty, Side::Sell));
    EXPECT_TRUE(book.validateOrder(makeOrder(9, kPrice, kQty, Side::Buy)));
    EXPECT_TRUE(book.validateOrder(makeOrder(9, kPrice + 1, kQty, Side::Sell)));
}

// validateOrder() is a query: calling it must not register the ID. If it did,
// the order could never be added afterwards.
TEST_F(ValidateOrderTest, DoesNotRegisterTheOrderId) {
    const Order o = makeOrder(1, kPrice, kQty, Side::Buy);
    EXPECT_TRUE(book.validateOrder(o));
    EXPECT_TRUE(book.validateOrder(o));
    EXPECT_TRUE(add(1, kPrice, kQty, Side::Buy));
}

// ===========================================================================
// addRestingOrder(): insertion                             [criteria 6, 7, 8]
// ===========================================================================

// First buy into an empty book succeeds and its ID becomes active.
TEST_F(AddRestingOrderTest, InsertsBuyIntoEmptyBook) {
    EXPECT_TRUE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
}

// First sell into an empty book succeeds and its ID becomes active.
TEST_F(AddRestingOrderTest, InsertsSellIntoEmptyBook) {
    EXPECT_TRUE(add(1, kPrice, kQty, Side::Sell));
    EXPECT_TRUE(idIsActive(1));
}

// A second order at an existing price joins that level. Both must be
// accepted and both IDs must stay active (the second must not overwrite the first).
TEST_F(AddRestingOrderTest, InsertsIntoExistingBidLevel) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(add(2, kPrice, kQty + 5, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
}

TEST_F(AddRestingOrderTest, InsertsIntoExistingAskLevel) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Sell));
    EXPECT_TRUE(add(2, kPrice, kQty + 5, Side::Sell));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
}

// Several distinct price levels on each side, inserted out of price order.
TEST_F(AddRestingOrderTest, CreatesMultiplePriceLevelsOnBothSides) {
    EXPECT_TRUE(add(1, 98, kQty, Side::Buy));
    EXPECT_TRUE(add(2, 100, kQty, Side::Buy));
    EXPECT_TRUE(add(3, 99, kQty, Side::Buy));
    EXPECT_TRUE(add(4, 103, kQty, Side::Sell));
    EXPECT_TRUE(add(5, 101, kQty, Side::Sell));
    EXPECT_TRUE(add(6, 102, kQty, Side::Sell));
    for (OrderId id = 1; id <= 6; ++id) {
        EXPECT_TRUE(idIsActive(id)) << "id " << id;
    }
}

// Boundary-valued orders that validateOrder() accepts must also be insertable.
TEST_F(AddRestingOrderTest, InsertsBoundaryValuedOrders) {
    EXPECT_TRUE(add(0, 1, 1, Side::Buy));
    EXPECT_TRUE(add(std::numeric_limits<OrderId>::max(),
                    std::numeric_limits<Price>::max(),
                    std::numeric_limits<Quantity>::max(), Side::Sell));
    EXPECT_TRUE(idIsActive(0));
    EXPECT_TRUE(idIsActive(std::numeric_limits<OrderId>::max()));
}

// ===========================================================================
// addRestingOrder(): rejection leaves the book unchanged     [criteria 5, 11]
//
// These assume addRestingOrder() rejects (returns false) any order that
// validateOrder() rejects. "Unchanged" is checked through the ID index: a
// rejected order's ID must not become active, and existing IDs must remain.
// ===========================================================================

TEST_F(AddRestingOrderTest, RejectsInvalidQuantityWithoutRegisteringId) {
    EXPECT_FALSE(add(1, kPrice, 0, Side::Buy));
    EXPECT_FALSE(add(2, kPrice, -5, Side::Sell));
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(idIsActive(2));
}

TEST_F(AddRestingOrderTest, RejectsInvalidPriceWithoutRegisteringId) {
    EXPECT_FALSE(add(1, 0, kQty, Side::Buy));
    EXPECT_FALSE(add(2, -5, kQty, Side::Sell));
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(idIsActive(2));
}

TEST_F(AddRestingOrderTest, RejectsInvalidSideWithoutRegisteringId) {
    EXPECT_FALSE(add(1, kPrice, kQty, invalidSide(2)));
    EXPECT_FALSE(idIsActive(1));
}

// A rejected invalid order must leave no trace: the same ID can then be used
// by a valid order.
TEST_F(AddRestingOrderTest, IdOfRejectedOrderCanBeUsedLater) {
    ASSERT_FALSE(add(1, kPrice, 0, Side::Buy));
    EXPECT_TRUE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
}

// Rejecting an invalid order must not disturb orders already resting.
TEST_F(AddRestingOrderTest, RejectedInvalidOrderDoesNotAffectRestingOrders) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Buy));
    ASSERT_TRUE(add(2, kPrice + 1, kQty, Side::Sell));
    EXPECT_FALSE(add(3, kPrice, -1, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
    EXPECT_FALSE(idIsActive(3));
}

TEST_F(AddRestingOrderTest, RejectsDuplicateIdSameSideSamePrice) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_FALSE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
}

TEST_F(AddRestingOrderTest, RejectsDuplicateIdAcrossOppositeSides) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Buy));
    EXPECT_FALSE(add(1, kPrice + 5, kQty, Side::Sell));
    ASSERT_TRUE(add(2, kPrice + 5, kQty, Side::Sell));
    EXPECT_FALSE(add(2, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
}

TEST_F(AddRestingOrderTest, RejectsDuplicateIdAtDifferentPriceLevel) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Sell));
    EXPECT_FALSE(add(1, kPrice + 1, kQty, Side::Sell));
    EXPECT_FALSE(add(1, kPrice - 1, kQty, Side::Sell));
    EXPECT_TRUE(idIsActive(1));
}

// After a rejected duplicate, the book must still accept new valid orders,
// including at the price level the duplicate targeted.
TEST_F(AddRestingOrderTest, BookStillAcceptsOrdersAfterRejectedDuplicate) {
    ASSERT_TRUE(add(1, kPrice, kQty, Side::Buy));
    ASSERT_FALSE(add(1, kPrice + 1, kQty, Side::Buy));
    EXPECT_TRUE(add(2, kPrice + 1, kQty, Side::Buy));
    EXPECT_TRUE(add(3, kPrice, kQty, Side::Buy));
    EXPECT_TRUE(idIsActive(2));
    EXPECT_TRUE(idIsActive(3));
}

// ===========================================================================
// addRestingOrder(): ID index consistency                       [criterion 12]
// ===========================================================================

// Insert many orders across both sides and several levels. Every inserted ID
// must be active, and IDs that were never inserted must not be.
TEST_F(AddRestingOrderTest, IdIndexTracksEveryInsertedOrder) {
    std::vector<OrderId> inserted;
    for (OrderId id = 0; id < 200; id += 2) {  // even IDs only
        const Side  side  = (id % 4 == 0) ? Side::Buy : Side::Sell;
        const Price price = (side == Side::Buy) ? 90 + (id % 7) : 110 + (id % 5);
        ASSERT_TRUE(add(id, price, kQty + static_cast<Quantity>(id), side)) << "id " << id;
        inserted.push_back(id);
    }
    for (OrderId id : inserted) {
        EXPECT_TRUE(idIsActive(id)) << "inserted id " << id << " not active";
    }
    for (OrderId id = 1; id < 200; id += 2) {  // odd IDs were never inserted
        EXPECT_FALSE(idIsActive(id)) << "never-inserted id " << id << " is active";
    }
}

// Two separate books must not share state. Catches accidental static members.
TEST(OrderBookIsolation, SeparateBooksDoNotShareIds) {
    OrderBook a;
    OrderBook b;
    ASSERT_TRUE(a.addRestingOrder(makeOrder(1, kPrice, kQty, Side::Buy)));
    EXPECT_TRUE(b.validateOrder(makeOrder(1, kPrice, kQty, Side::Buy)));
}

// ===========================================================================
// bestBid() / bestAsk()                                         [criterion 10]
//
// Prices are inserted out of sorted order on purpose, so these only pass if
// the map comparators really put the highest bid and lowest ask first.
// ===========================================================================

// No orders: there is no best price on either side, and that must be
// reported as std::nullopt rather than a made-up value like 0.
TEST_F(BestBidAskTest, EmptyBookHasNoBestBidOrAsk) {
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// One bid: best bid is its price, and the empty ask side stays nullopt.
TEST_F(BestBidAskTest, OnlyBidAt9900) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// One ask: best ask is its price, and the empty bid side stays nullopt.
TEST_F(BestBidAskTest, OnlyAskAt10100) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Bids inserted 9800, 9900, 9700: the best (highest) is neither the first nor
// the last inserted, so this fails if bids were sorted ascending or by
// insertion order.
TEST_F(BestBidAskTest, BestBidIsHighestOfUnsortedBids) {
    ASSERT_TRUE(add(1, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9700, kQty, Side::Buy));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// Asks inserted 10300, 10100, 10200: the best (lowest) is in the middle, so
// this fails if asks were sorted descending or by insertion order.
TEST_F(BestBidAskTest, BestAskIsLowestOfUnsortedAsks) {
    ASSERT_TRUE(add(1, 10300, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10200, kQty, Side::Sell));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Both sides, with bid and ask inserts interleaved and unsorted. Checks that
// the two sides are independent and each uses its own comparator.
TEST_F(BestBidAskTest, BothSidesPopulatedGiveHighestBidAndLowestAsk) {
    ASSERT_TRUE(add(1, 10300, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(5, 10200, kQty, Side::Sell));
    ASSERT_TRUE(add(6, 9700, kQty, Side::Buy));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Best prices must update as better levels arrive and must ignore worse ones.
// Checked after every insert, not just at the end.
TEST_F(BestBidAskTest, BestPricesTrackEachInsert) {
    ASSERT_TRUE(add(1, 9800, kQty, Side::Buy));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));   // better bid
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    ASSERT_TRUE(add(3, 9850, kQty, Side::Buy));   // worse than best
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});

    ASSERT_TRUE(add(4, 10200, kQty, Side::Sell));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    ASSERT_TRUE(add(5, 10100, kQty, Side::Sell)); // better ask
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    ASSERT_TRUE(add(6, 10150, kQty, Side::Sell)); // worse than best
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});

    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});  // bid side untouched by asks
}

// More orders at the current best price must not change the best price.
TEST_F(BestBidAskTest, MoreOrdersAtBestLevelDoNotChangeBest) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Criterion 11, now partly observable: a rejected order at a better price must
// not move the best price. This catches creating an empty price level before
// validating, which would leave a phantom level at the top of the book.
TEST_F(BestBidAskTest, RejectedOrdersDoNotChangeBestPrices) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));

    EXPECT_FALSE(add(1, 9950, kQty, Side::Buy));    // duplicate ID, better bid
    EXPECT_FALSE(add(3, 9960, 0, Side::Buy));       // zero quantity, better bid
    EXPECT_FALSE(add(2, 10050, kQty, Side::Sell));  // duplicate ID, better ask
    EXPECT_FALSE(add(4, 10040, -1, Side::Sell));    // negative quantity, better ask

    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// Rejected orders on an empty book must not create a best price out of nothing.
TEST_F(BestBidAskTest, RejectedOrdersOnEmptyBookLeaveItEmpty) {
    EXPECT_FALSE(add(1, 9900, 0, Side::Buy));
    EXPECT_FALSE(add(2, 10100, -5, Side::Sell));
    EXPECT_FALSE(add(3, 9900, kQty, invalidSide(2)));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// ===========================================================================
// spread() / midprice()
//
// spread()   = best ask - best bid, as std::optional<Price>.
// midprice() = (best bid + best ask) / 2, as std::optional<double>.
// Both are std::nullopt if either side of the book is empty.
//
// addRestingOrder() does no matching, so locked and crossed books can be
// built directly by inserting a bid at or above an ask.
// ===========================================================================

namespace {

class SpreadMidTest : public OrderBookTest {
protected:
    OrderId nextId = 1;

    // Rest one bid and one ask at the given prices.
    void quote(Price bid, Price ask) {
        ASSERT_TRUE(add(nextId++, bid, kQty, Side::Buy));
        ASSERT_TRUE(add(nextId++, ask, kQty, Side::Sell));
    }

    // Check both values. Spread is an exact integer. Midprice is compared
    // with EXPECT_DOUBLE_EQ; every expected value here is exactly
    // representable as a double.
    void expectSpreadAndMid(Price expectedSpread, double expectedMid) {
        const std::optional<Price>  spread = book.spread();
        const std::optional<double> mid    = book.midprice();
        ASSERT_TRUE(spread.has_value()) << "spread() returned nullopt";
        ASSERT_TRUE(mid.has_value()) << "midprice() returned nullopt";
        EXPECT_EQ(spread.value(), expectedSpread);
        EXPECT_DOUBLE_EQ(mid.value(), expectedMid);
    }

    void expectBothNullopt() {
        EXPECT_EQ(book.spread(), std::nullopt);
        EXPECT_EQ(book.midprice(), std::nullopt);
    }
};

}  // namespace

// --- Table scenarios -------------------------------------------------------

// Ordinary two-sided book.
TEST_F(SpreadMidTest, NormalSpread) {
    quote(9900, 10100);
    expectSpreadAndMid(200, 10000.0);
}

// Tightest possible non-locked book. The midprice falls between ticks, so
// this fails if midprice() uses integer division.
TEST_F(SpreadMidTest, OneTickSpreadHasHalfTickMid) {
    quote(9900, 9901);
    expectSpreadAndMid(1, 9900.5);
}

// Even spread: midprice lands exactly on a tick.
TEST_F(SpreadMidTest, EvenSpreadHasWholeTickMid) {
    quote(9900, 9902);
    expectSpreadAndMid(2, 9901.0);
}

// No orders: neither value exists.
TEST_F(SpreadMidTest, EmptyBookGivesNullopt) {
    expectBothNullopt();
}

// One-sided books have no spread or midprice. Returning 0, or the one
// available price, would silently corrupt anything downstream.
TEST_F(SpreadMidTest, OnlyBidsGivesNullopt) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    expectBothNullopt();
}

TEST_F(SpreadMidTest, OnlyAsksGivesNullopt) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    expectBothNullopt();
}

// Locked book (bid == ask): zero spread is a real value, not "missing".
// Guards against treating a 0 spread as nullopt.
TEST_F(SpreadMidTest, LockedBookHasZeroSpread) {
    quote(9900, 9900);
    expectSpreadAndMid(0, 9900.0);
}

// Crossed book (bid > ask): spread is negative. Guards against abs() or
// unsigned arithmetic hiding a crossed book.
TEST_F(SpreadMidTest, CrossedBookHasNegativeSpread) {
    quote(10100, 9900);
    expectSpreadAndMid(-200, 10000.0);
}

// Smallest legal prices.
TEST_F(SpreadMidTest, MinimumPositivePrices) {
    quote(1, 2);
    expectSpreadAndMid(1, 1.5);
}

// --- Additional tests ------------------------------------------------------

// 1. Several levels per side, inserted unsorted and interleaved. Only the
// highest bid (9900) and lowest ask (10100) may be used.
TEST_F(SpreadMidTest, UsesOnlyBestLevelsWhenManyLevelsExist) {
    ASSERT_TRUE(add(1, 10300, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 9700, kQty, Side::Buy));
    ASSERT_TRUE(add(5, 10200, kQty, Side::Sell));
    ASSERT_TRUE(add(6, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(7, 9600, kQty, Side::Buy));
    expectSpreadAndMid(200, 10000.0);
}

// 2. Quantities and order counts at a level must not matter: these are
// price-only measures, not size-weighted.
TEST_F(SpreadMidTest, QuantityAndOrderCountDoNotAffectResult) {
    // Best bid level: three orders with very different sizes.
    ASSERT_TRUE(add(1, 9900, 1, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 1000, Side::Buy));
    ASSERT_TRUE(add(3, 9900, std::numeric_limits<Quantity>::max(), Side::Buy));
    // Best ask level: one small order.
    ASSERT_TRUE(add(4, 10100, 1, Side::Sell));
    // A huge order behind the best ask must not pull the result either.
    ASSERT_TRUE(add(5, 10200, std::numeric_limits<Quantity>::max(), Side::Sell));
    expectSpreadAndMid(200, 10000.0);

    // Adding more orders at the existing best prices changes nothing.
    ASSERT_TRUE(add(6, 10100, 500, Side::Sell));
    ASSERT_TRUE(add(7, 9900, 7, Side::Buy));
    expectSpreadAndMid(200, 10000.0);
}

// 3. Both values must follow the best prices as they improve, and ignore
// orders that do not improve them. Checked after every insert.
TEST_F(SpreadMidTest, UpdatesAsBestPricesImprove) {
    quote(9900, 10100);
    expectSpreadAndMid(200, 10000.0);

    ASSERT_TRUE(add(10, 9950, kQty, Side::Buy));    // better bid
    expectSpreadAndMid(150, 10025.0);

    ASSERT_TRUE(add(11, 10050, kQty, Side::Sell));  // better ask
    expectSpreadAndMid(100, 10000.0);

    ASSERT_TRUE(add(12, 9800, kQty, Side::Buy));    // worse bid: no change
    ASSERT_TRUE(add(13, 10500, kQty, Side::Sell));  // worse ask: no change
    expectSpreadAndMid(100, 10000.0);

    ASSERT_TRUE(add(14, 9999, kQty, Side::Buy));    // better bid, odd spread
    expectSpreadAndMid(51, 10024.5);
}

// Going from one-sided to two-sided: nullopt until the second side arrives.
TEST_F(SpreadMidTest, BecomesAvailableWhenSecondSideArrives) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    expectBothNullopt();
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    expectSpreadAndMid(200, 10000.0);
}

// Rejected orders at better prices must not change either value.
TEST_F(SpreadMidTest, RejectedOrdersDoNotAffectResult) {
    quote(9900, 10100);                             // ids 1 and 2
    EXPECT_FALSE(add(1, 9950, kQty, Side::Buy));    // duplicate id
    EXPECT_FALSE(add(9, 10050, 0, Side::Sell));     // zero quantity
    expectSpreadAndMid(200, 10000.0);
}

// ===========================================================================
// cancelOrder()
//
// cancelOrder(id) returns true and removes the order if `id` is resting,
// otherwise returns false and changes nothing.
//
// What the public interface can and cannot show:
// - "Removed from the ID index" is observable: the ID becomes reusable, and a
//   second cancel of it returns false.
// - "Order still resting" is observable: cancelOrder() on it returns true.
// - "Empty price level removed" is observable: once better levels are gone,
//   bestBid()/bestAsk() must skip a level whose orders were all cancelled.
// - FIFO order within a level and remaining quantities are NOT observable
//   yet (see OrderBookPending).
// ===========================================================================

namespace {

class CancelOrderTest : public OrderBookTest {
protected:
    // Snapshot of every market observation value, for before/after checks.
    struct Observed {
        std::optional<Price>  bid;
        std::optional<Price>  ask;
        std::optional<Price>  spread;
        std::optional<double> mid;
    };

    Observed observe() const {
        return Observed{book.bestBid(), book.bestAsk(), book.spread(), book.midprice()};
    }

    void expectSameObservations(const Observed& before) const {
        const Observed after = observe();
        EXPECT_EQ(after.bid, before.bid);
        EXPECT_EQ(after.ask, before.ask);
        EXPECT_EQ(after.spread, before.spread);
        EXPECT_EQ(after.mid, before.mid);
    }

    void expectEmptyBook() const {
        EXPECT_EQ(book.bestBid(), std::nullopt);
        EXPECT_EQ(book.bestAsk(), std::nullopt);
        EXPECT_EQ(book.spread(), std::nullopt);
        EXPECT_EQ(book.midprice(), std::nullopt);
    }
};

}  // namespace

// --- Return values ---------------------------------------- [cases 1-5] ---

// 1. A resting buy can be cancelled, and its ID leaves the index.
TEST_F(CancelOrderTest, CancelsExistingBuyOrder) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_FALSE(idIsActive(1));
}

// 2. A resting sell can be cancelled, and its ID leaves the index.
TEST_F(CancelOrderTest, CancelsExistingSellOrder) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_FALSE(idIsActive(1));
}

// 3. Unknown ID on a non-empty book: clean false, nothing else touched.
TEST_F(CancelOrderTest, RejectsNonexistentId) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    EXPECT_FALSE(book.cancelOrder(3).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(0).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(std::numeric_limits<OrderId>::max()).orderAccepted);
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
}

// 4. Cancelling on an empty book must return false and must not create
// anything (no phantom levels).
TEST_F(CancelOrderTest, RejectsCancelOnEmptyBook) {
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    expectEmptyBook();
}

// 5. Double cancel: first succeeds, second finds nothing. Catches a stale
// index entry, which would mean erasing an already-erased list node.
TEST_F(CancelOrderTest, SecondCancelOfSameIdFails) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(idIsActive(2));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
}

// cancelOrder() returns an OrderResult: accepted flag plus a trade list
// that must always be empty (a cancel never trades).
TEST_F(CancelOrderTest, CancelResultHasNoTrades) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    const OrderResult ok = book.cancelOrder(1);
    EXPECT_TRUE(ok.orderAccepted);
    EXPECT_TRUE(ok.trades.empty());
    const OrderResult missing = book.cancelOrder(1);
    EXPECT_FALSE(missing.orderAccepted);
    EXPECT_TRUE(missing.trades.empty());
}

// --- Position within a level --------------------------- [cases 6-9] ---
// Three orders at one price. Cancelling any one must leave the other two
// resting (still cancellable) and the level still present.

TEST_F(CancelOrderTest, CancelsFirstOrderInLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(3).orderAccepted);
}

TEST_F(CancelOrderTest, CancelsMiddleOrderInLevel) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    EXPECT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(3).orderAccepted);
}

TEST_F(CancelOrderTest, CancelsLastOrderInLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(3).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(2).orderAccepted);
}

// 9. Cancelling one order must not remove its neighbours at the same price.
// The level only disappears after the very last order goes.
TEST_F(CancelOrderTest, OtherOrdersAtSamePriceSurvive) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(3));
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});  // order 3 still there
    ASSERT_TRUE(book.cancelOrder(3).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// --- Price levels and best prices ---------------------- [cases 11-14] ---

// 11. Only order at a non-best level: that level must be erased, not left
// empty. Observed by removing the better level and checking bestBid() skips
// straight past the cancelled price.
TEST_F(CancelOrderTest, EmptyLevelIsRemoved) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));   // only order at 9800
    ASSERT_TRUE(add(3, 9700, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9700});

    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(5, 10200, kQty, Side::Sell)); // only order at 10200
    ASSERT_TRUE(add(6, 10300, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(5).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(4).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
}

// Same idea when the only order is at the best level.
TEST_F(CancelOrderTest, CancellingOnlyOrderAtBestRemovesLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 12. Best bid level fully cancelled: next highest bid becomes best. Bids
// inserted unsorted.
TEST_F(CancelOrderTest, BestBidFallsToNextHighestLevel) {
    ASSERT_TRUE(add(1, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9700, kQty, Side::Buy));
    ASSERT_TRUE(add(4, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});  // order 4 remains
    ASSERT_TRUE(book.cancelOrder(4).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9700});
}

// 13. Best ask level fully cancelled: next lowest ask becomes best.
TEST_F(CancelOrderTest, BestAskRisesToNextLowestLevel) {
    ASSERT_TRUE(add(1, 10200, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10300, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});  // order 4 remains
    ASSERT_TRUE(book.cancelOrder(4).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
}

// 14. Cancelling away from the top of book changes no observation value.
TEST_F(CancelOrderTest, CancellingNonBestLevelLeavesBestUnchanged) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10200, kQty, Side::Sell));
    const Observed before = observe();
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(4).orderAccepted);
    expectSameObservations(before);
}

// --- Emptying the book ------------------------------- [cases 15-16] ---

// 15. Cancel the whole bid side: bestBid, spread and midprice become
// nullopt; the ask side is untouched.
TEST_F(CancelOrderTest, CancellingAllBidsEmptiesBidSide) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(3).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

TEST_F(CancelOrderTest, CancellingAllAsksEmptiesAskSide) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10200, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(3).orderAccepted);
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
}

// 16. Cancel everything: the book must behave exactly like a new one:
// all queries nullopt, old IDs free, every cancel fails, and it accepts
// fresh orders normally.
TEST_F(CancelOrderTest, CancellingEverythingGivesEmptyBook) {
    const std::vector<OrderId> ids = {1, 2, 3, 4, 5, 6};
    ASSERT_TRUE(add(1, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10200, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(5, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(6, 10100, kQty, Side::Sell));
    const std::vector<OrderId> cancelOrderSeq = {4, 1, 6, 3, 5, 2};  // mixed order on purpose
    for (OrderId id : cancelOrderSeq) {
        ASSERT_TRUE(book.cancelOrder(id).orderAccepted) << "id " << id;
    }
    expectEmptyBook();
    for (OrderId id : ids) {
        EXPECT_FALSE(idIsActive(id)) << "id " << id;
        EXPECT_FALSE(book.cancelOrder(id).orderAccepted) << "id " << id;
    }
    ASSERT_TRUE(add(7, 9950, kQty, Side::Buy));
    ASSERT_TRUE(add(8, 10050, kQty, Side::Sell));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9950});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10050});
}

// --- ID reuse, no-op cancels, derived values -------- [cases 17-19] ---

// 17. Cancel frees the ID: a new order with it (different side and price,
// even) must be accepted, and must be cancellable in turn.
TEST_F(CancelOrderTest, IdCanBeReusedAfterCancel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(add(1, 10100, kQty, Side::Sell));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 18. A failed cancel must be a pure no-op: every observation value and
// every resting order is exactly as before.
TEST_F(CancelOrderTest, NonexistentCancelChangesNothing) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    const Observed before = observe();
    EXPECT_FALSE(book.cancelOrder(99).orderAccepted);
    expectSameObservations(before);
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
    EXPECT_TRUE(idIsActive(3));
}

// 19. Spread and midprice follow the best levels as they are cancelled.
TEST_F(CancelOrderTest, SpreadAndMidUpdateAfterBestLevelCancelled) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10300, kQty, Side::Sell));
    ASSERT_EQ(book.spread(), std::optional<Price>{200});

    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);                     // bid 9900 -> 9800
    EXPECT_EQ(book.spread(), std::optional<Price>{300});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 9950.0);

    ASSERT_TRUE(book.cancelOrder(3).orderAccepted);                     // ask 10100 -> 10300
    EXPECT_EQ(book.spread(), std::optional<Price>{500});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10050.0);
}

// --- Invariants under a longer sequence ------------------------------------

// Build a multi-level book, cancel a deterministic subset (first, middle and
// last of levels, whole levels, both sides), then check:
// - cancelled IDs are out of the index (reusable, second cancel fails);
// - remaining orders are still resting and each can be cancelled exactly once;
// - best prices always match the best remaining price, i.e. no empty level
//   is ever left behind at the top of either side.
// Run under the asan preset, this also exercises the stored list iterators.
TEST_F(CancelOrderTest, InvariantsHoldAcrossManyCancels) {
    // Bids: 4 levels x 3 orders; asks: 4 levels x 3 orders. ID = 1..24.
    //   9700: 1-3    9900: 4-6    9600: 7-9    9800: 10-12
    //  10300: 13-15 10100: 16-18 10400: 19-21 10200: 22-24
    std::vector<Order> orders;
    OrderId id = 1;
    for (Price level : {9700, 9900, 9600, 9800}) {          // unsorted
        for (int i = 0; i < 3; ++i) {
            orders.push_back(makeOrder(id++, level, kQty + i, Side::Buy));
        }
    }
    for (Price level : {10300, 10100, 10400, 10200}) {      // unsorted
        for (int i = 0; i < 3; ++i) {
            orders.push_back(makeOrder(id++, level, kQty + i, Side::Sell));
        }
    }
    for (const Order& o : orders) {
        ASSERT_TRUE(book.addRestingOrder(o)) << "id " << o.id;
    }

    // Cancel: whole best bid level (9900: ids 4,5,6) middle-first;
    // first of 9700 (id 1); last of 9800 (id 12);
    // whole best ask level (10100: ids 16,17,18) last-first; middle of 10300 (id 14).
    const std::vector<OrderId> cancelled = {5, 4, 6, 1, 12, 18, 16, 17, 14};
    for (OrderId c : cancelled) {
        ASSERT_TRUE(book.cancelOrder(c).orderAccepted) << "id " << c;
    }

    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});

    for (OrderId c : cancelled) {
        EXPECT_FALSE(idIsActive(c)) << "cancelled id " << c << " still indexed";
        EXPECT_FALSE(book.cancelOrder(c).orderAccepted) << "cancelled id " << c;
    }

    // Every remaining order is still resting and cancels exactly once. Cancel
    // them best-level-first and check the best price after each level empties.
    const std::vector<OrderId> remainingBids = {10, 11, 2, 3, 7, 8, 9};   // 9800, 9700, 9600
    const std::vector<std::optional<Price>> bidAfter = {
        9800, 9700, 9700, 9600, 9600, 9600, std::nullopt};
    for (std::size_t i = 0; i < remainingBids.size(); ++i) {
        ASSERT_TRUE(book.cancelOrder(remainingBids[i]).orderAccepted) << "id " << remainingBids[i];
        EXPECT_EQ(book.bestBid(), bidAfter[i]) << "after cancelling id " << remainingBids[i];
    }

    const std::vector<OrderId> remainingAsks = {22, 23, 24, 13, 15, 19, 20, 21};  // 10200, 10300, 10400
    const std::vector<std::optional<Price>> askAfter = {
        10200, 10200, 10300, 10300, 10400, 10400, 10400, std::nullopt};
    for (std::size_t i = 0; i < remainingAsks.size(); ++i) {
        ASSERT_TRUE(book.cancelOrder(remainingAsks[i]).orderAccepted) << "id " << remainingAsks[i];
        EXPECT_EQ(book.bestAsk(), askAfter[i]) << "after cancelling id " << remainingAsks[i];
    }

    expectEmptyBook();
}

// ===========================================================================
// submitOrder(): matching
//
// submitOrder(order) validates the order, matches it against the opposite
// side by price-time priority, and rests any remainder at its limit price.
// It returns OrderResult{orderAccepted, trades}.
//
// Setup: resting liquidity is placed with addRestingOrder(), which never
// matches, so each test controls the starting book exactly.
//
// Observability: there is no public way to read a resting order's quantity or
// queue position. Tests read them through matching instead: drainAsks() /
// drainBids() submit one huge aggressive order that sweeps the whole opposite
// side, and the trades it returns list every resting order, in priority
// order, with its remaining quantity and price. The probe's own unfilled
// remainder is cancelled straight away. A drain empties one side of the book,
// so drains are always the last steps of a test.
//
// Infinite matching loops show up as a TIMEOUT (see tests/CMakeLists.txt).
// ===========================================================================

namespace {

struct ExpectedTrade {
    OrderId  maker;
    OrderId  taker;
    Price    price;
    Quantity quantity;
    Side     takerSide;
};

// Compare a trade list with the expected list field by field, in order.
void expectTrades(const std::vector<Trade>& actual, const std::vector<ExpectedTrade>& expected) {
    ASSERT_EQ(actual.size(), expected.size()) << "wrong number of trades";
    for (std::size_t i = 0; i < expected.size(); ++i) {
        SCOPED_TRACE(::testing::Message() << "trade #" << i);
        EXPECT_EQ(actual[i].makerOrderId, expected[i].maker);
        EXPECT_EQ(actual[i].takerOrderId, expected[i].taker);
        EXPECT_EQ(actual[i].price, expected[i].price);
        EXPECT_EQ(actual[i].quantity, expected[i].quantity);
        EXPECT_EQ(actual[i].takerSide, expected[i].takerSide);
    }
}

Quantity totalQuantity(const std::vector<Trade>& trades) {
    Quantity total = 0;
    for (const Trade& t : trades) {
        total += t.quantity;
    }
    return total;
}

// IDs used by drain probes; far away from any ID a test uses.
constexpr OrderId kDrainBuyId  = 4'000'000'000u;
constexpr OrderId kDrainSellId = 4'000'000'001u;

class SubmitOrderTest : public OrderBookTest {
protected:
    OrderResult submit(OrderId id, Price price, Quantity qty, Side side) {
        return book.submitOrder(makeOrder(id, price, qty, side));
    }

    // Sweep every resting ask. Returns them in priority order with their
    // remaining quantities. Must be the last use of the book in a test.
    std::vector<Trade> drainAsks() {
        const OrderResult r = submit(kDrainBuyId, std::numeric_limits<Price>::max(),
                                     std::numeric_limits<Quantity>::max(), Side::Buy);
        EXPECT_TRUE(r.orderAccepted) << "drain probe rejected";
        book.cancelOrder(kDrainBuyId);   // remove the probe's resting remainder
        return r.trades;
    }

    // Sweep every resting bid. Same contract as drainAsks().
    std::vector<Trade> drainBids() {
        const OrderResult r = submit(kDrainSellId, 1,
                                     std::numeric_limits<Quantity>::max(), Side::Sell);
        EXPECT_TRUE(r.orderAccepted) << "drain probe rejected";
        book.cancelOrder(kDrainSellId);  // remove the probe's resting remainder
        return r.trades;
    }

    void expectUncrossed() const {
        const std::optional<Price> bid = book.bestBid();
        const std::optional<Price> ask = book.bestAsk();
        if (bid.has_value() && ask.has_value()) {
            EXPECT_LT(bid.value(), ask.value()) << "book is crossed or locked";
        }
    }
};

}  // namespace

// --- Order acceptance ------------------------------------- [cases 1-7] ---

// 1. Buy into an empty book: accepted, nothing to match, rests as best bid.
TEST_F(SubmitOrderTest, BuyIntoEmptyBookRests) {
    const OrderResult r = submit(1, 9900, kQty, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_TRUE(idIsActive(1));
}

// 2. Sell into an empty book: accepted, rests as best ask.
TEST_F(SubmitOrderTest, SellIntoEmptyBookRests) {
    const OrderResult r = submit(1, 10100, kQty, Side::Sell);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_TRUE(idIsActive(1));
}

// 3. Zero and negative quantities are rejected, even when the price would
// cross resting liquidity.
TEST_F(SubmitOrderTest, RejectsZeroAndNegativeQuantity) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    for (Quantity q : std::vector<Quantity>{0, -1, std::numeric_limits<Quantity>::min()}) {
        SCOPED_TRACE(::testing::Message() << "quantity " << q);
        const OrderResult r = submit(2, 10100, q, Side::Buy);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
        EXPECT_FALSE(idIsActive(2));
    }
}

// 4. Zero and negative prices are rejected. A sell at <= 0 would otherwise
// "cross" any bid.
TEST_F(SubmitOrderTest, RejectsZeroAndNegativePrice) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    for (Price p : std::vector<Price>{0, -1, std::numeric_limits<Price>::min()}) {
        SCOPED_TRACE(::testing::Message() << "price " << p);
        const OrderResult r = submit(2, p, kQty, Side::Sell);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
        EXPECT_FALSE(idIsActive(2));
    }
}

// 5. A Side value that is neither Buy nor Sell is rejected.
TEST_F(SubmitOrderTest, RejectsInvalidSide) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    const OrderResult r = submit(3, 10000, kQty, invalidSide(2));
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_FALSE(idIsActive(3));
}

// 6. Reusing an active ID is rejected even if the order would match. The
// original order must keep its full quantity.
TEST_F(SubmitOrderTest, RejectsDuplicateActiveId) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    const OrderResult r = submit(1, 10100, kQty, Side::Buy);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, kQty, Side::Buy}});
}

// 7. Rejected orders that would cross must not trade or touch the book:
// observation values and every resting quantity stay the same.
TEST_F(SubmitOrderTest, RejectedOrdersDoNotTradeOrModifyBook) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 7, Side::Sell));
    const std::optional<Price>  bidBefore = book.bestBid();
    const std::optional<Price>  askBefore = book.bestAsk();

    EXPECT_FALSE(submit(3, 10100, 0, Side::Buy).orderAccepted);        // zero qty
    EXPECT_FALSE(submit(4, 9900, -3, Side::Sell).orderAccepted);       // negative qty
    EXPECT_FALSE(submit(5, -10100, kQty, Side::Sell).orderAccepted);   // negative price
    EXPECT_FALSE(submit(6, 10100, kQty, invalidSide(9)).orderAccepted);
    EXPECT_FALSE(submit(2, 10200, kQty, Side::Buy).orderAccepted);     // duplicate id
    EXPECT_FALSE(submit(1, 9800, kQty, Side::Sell).orderAccepted);     // duplicate id

    EXPECT_EQ(book.bestBid(), bidBefore);
    EXPECT_EQ(book.bestAsk(), askBefore);
    for (OrderId id : std::vector<OrderId>{3, 4, 5, 6}) {
        EXPECT_FALSE(idIsActive(id)) << "id " << id;
    }
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 7, Side::Buy}});
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell}});
}

// --- Basic matching --------------------------------------- [cases 8-13] ---

// 8. A buy below the best ask does not cross: it rests, no trades.
TEST_F(SubmitOrderTest, BuyBelowBestAskRests) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    const OrderResult r = submit(2, 10099, kQty, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10099});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// 9. A sell above the best bid does not cross: it rests, no trades.
TEST_F(SubmitOrderTest, SellAboveBestBidRests) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    const OrderResult r = submit(2, 9901, kQty, Side::Sell);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{9901});
}

// 10. A buy exactly at the best ask is marketable and must execute.
// Catches `>` used where `>=` is needed.
TEST_F(SubmitOrderTest, BuyAtBestAskExecutes) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    const OrderResult r = submit(2, 10100, kQty, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    expectTrades(r.trades, {{1, 2, 10100, kQty, Side::Buy}});
}

// 11. A sell exactly at the best bid is marketable and must execute.
TEST_F(SubmitOrderTest, SellAtBestBidExecutes) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    const OrderResult r = submit(2, 9900, kQty, Side::Sell);
    EXPECT_TRUE(r.orderAccepted);
    expectTrades(r.trades, {{1, 2, 9900, kQty, Side::Sell}});
}

// 12. Price improvement goes to the taker: an aggressive buy limited at
// 10500 trades at the resting ask's 10100.
TEST_F(SubmitOrderTest, AggressiveBuyTradesAtRestingAskPrice) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    const OrderResult r = submit(2, 10500, kQty, Side::Buy);
    expectTrades(r.trades, {{1, 2, 10100, kQty, Side::Buy}});
}

// 13. An aggressive sell limited at 9500 trades at the resting bid's 9900.
TEST_F(SubmitOrderTest, AggressiveSellTradesAtRestingBidPrice) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    const OrderResult r = submit(2, 9500, kQty, Side::Sell);
    expectTrades(r.trades, {{1, 2, 9900, kQty, Side::Sell}});
}

// --- Partial and complete fills -------------------------- [cases 14-20] ---

// 14. Incoming smaller than resting: one trade for the incoming size; the
// incoming order is done; the resting order keeps the rest (10 - 4 = 6).
TEST_F(SubmitOrderTest, IncomingSmallerThanResting) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    const OrderResult r = submit(2, 10100, 4, Side::Buy);
    expectTrades(r.trades, {{1, 2, 10100, 4, Side::Buy}});
    EXPECT_FALSE(idIsActive(2));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 6, Side::Buy}});
}

// 15. Incoming larger than resting: resting is used up and removed; the
// incoming remainder (10 - 4 = 6) rests on the bid side.
TEST_F(SubmitOrderTest, IncomingLargerThanResting) {
    ASSERT_TRUE(add(1, 10100, 4, Side::Sell));
    const OrderResult r = submit(2, 10100, 10, Side::Buy);
    expectTrades(r.trades, {{1, 2, 10100, 4, Side::Buy}});
    EXPECT_FALSE(idIsActive(1));
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10100});
    expectTrades(drainBids(), {{2, kDrainSellId, 10100, 6, Side::Sell}});
}

// 16. Exact size: one trade, and both orders are gone.
TEST_F(SubmitOrderTest, IncomingEqualToResting) {
    ASSERT_TRUE(add(1, 10100, 7, Side::Sell));
    const OrderResult r = submit(2, 10100, 7, Side::Buy);
    expectTrades(r.trades, {{1, 2, 10100, 7, Side::Buy}});
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(idIsActive(2));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 17. A fully filled resting order leaves the index: cancelling it fails and
// its ID can be reused.
TEST_F(SubmitOrderTest, FullyFilledRestingOrderLeavesIndex) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 5, Side::Sell));
    ASSERT_EQ(submit(3, 10100, 5, Side::Buy).trades.size(), 1u);
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(add(1, 10300, 5, Side::Sell));
    EXPECT_TRUE(idIsActive(2));
}

// 18. A fully filled incoming order never rests: not indexed, not
// cancellable, no bid level created.
TEST_F(SubmitOrderTest, FullyFilledIncomingOrderDoesNotRest) {
    ASSERT_TRUE(add(1, 10100, 20, Side::Sell));
    ASSERT_EQ(submit(2, 10200, 5, Side::Buy).trades.size(), 1u);
    EXPECT_FALSE(idIsActive(2));
    EXPECT_FALSE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 19. A partially filled incoming order rests with the leftover quantity at
// its own limit price (10300), not the price it traded at (10100).
TEST_F(SubmitOrderTest, PartialIncomingRestsAtLimitWithRemainder) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    const OrderResult r = submit(2, 10300, 12, Side::Buy);
    expectTrades(r.trades, {{1, 2, 10100, 5, Side::Buy}});
    EXPECT_TRUE(idIsActive(2));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10300});
    expectTrades(drainBids(), {{2, kDrainSellId, 10300, 7, Side::Sell}});
}

// 20. A partially filled resting order keeps its remaining size AND its
// place at the front of the queue (it was not re-queued behind order 2).
TEST_F(SubmitOrderTest, PartialRestingKeepsQuantityAndPriority) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 10, Side::Sell));
    expectTrades(submit(3, 10100, 4, Side::Buy).trades, {{1, 3, 10100, 4, Side::Buy}});
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 6, Side::Buy},
                               {2, kDrainBuyId, 10100, 10, Side::Buy}});
}

// --- Price-time priority --------------------------------- [cases 21-26] ---

// 21. Same price: oldest order fills first.
TEST_F(SubmitOrderTest, SamePriceMatchesInFifoOrder) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    expectTrades(submit(4, 10100, 15, Side::Buy).trades,
                 {{1, 4, 10100, 5, Side::Buy},
                  {2, 4, 10100, 5, Side::Buy},
                  {3, 4, 10100, 5, Side::Buy}});
}

// 22. A buy sweeps asks lowest price first. Levels were inserted unsorted.
TEST_F(SubmitOrderTest, BuySweepsAsksInAscendingPrice) {
    ASSERT_TRUE(add(1, 10300, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    expectTrades(submit(4, 10300, 15, Side::Buy).trades,
                 {{2, 4, 10100, 5, Side::Buy},
                  {3, 4, 10200, 5, Side::Buy},
                  {1, 4, 10300, 5, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 23. A sell sweeps bids highest price first. Levels were inserted unsorted.
TEST_F(SubmitOrderTest, SellSweepsBidsInDescendingPrice) {
    ASSERT_TRUE(add(1, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(3, 9700, 5, Side::Buy));
    expectTrades(submit(4, 9700, 15, Side::Sell).trades,
                 {{2, 4, 9900, 5, Side::Sell},
                  {1, 4, 9800, 5, Side::Sell},
                  {3, 4, 9700, 5, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 24. A buy limited at 10200 must stop before the 10300 level, then rest
// its remainder (20 - 10 = 10) at 10200.
TEST_F(SubmitOrderTest, BuyStopsAtItsLimitPrice) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10300, 5, Side::Sell));
    expectTrades(submit(4, 10200, 20, Side::Buy).trades,
                 {{1, 4, 10100, 5, Side::Buy},
                  {2, 4, 10200, 5, Side::Buy}});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10200});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
    EXPECT_TRUE(idIsActive(3));
    expectTrades(drainBids(), {{4, kDrainSellId, 10200, 10, Side::Sell}});
}

// 25. A sell limited at 9800 must stop before the 9700 level.
TEST_F(SubmitOrderTest, SellStopsAtItsLimitPrice) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(3, 9700, 5, Side::Buy));
    expectTrades(submit(4, 9800, 20, Side::Sell).trades,
                 {{1, 4, 9900, 5, Side::Sell},
                  {2, 4, 9800, 5, Side::Sell}});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{9800});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9700});
    EXPECT_TRUE(idIsActive(3));
    expectTrades(drainAsks(), {{4, kDrainBuyId, 9800, 10, Side::Buy}});
}

// 26. An incoming order that rests at an existing price joins the BACK of
// that queue. (Non-crossing case: in an uncrossed book, an order that
// partially fills can never land on an existing same-side level.)
TEST_F(SubmitOrderTest, RestingRemainderJoinsBackOfExistingLevel) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    const OrderResult r = submit(3, 9900, 5, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell},
                               {2, kDrainSellId, 9900, 5, Side::Sell},
                               {3, kDrainSellId, 9900, 5, Side::Sell}});
}

// 26b. Same, but after a partial fill. Needs a locked book (bid and ask both
// at 10000), which only the low-level addRestingOrder() can build.
TEST_F(SubmitOrderTest, PartiallyFilledRemainderJoinsBackOfExistingLevel) {
    ASSERT_TRUE(add(1, 10000, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10000, 3, Side::Sell));
    expectTrades(submit(3, 10000, 8, Side::Buy).trades, {{2, 3, 10000, 3, Side::Buy}});
    expectTrades(drainBids(), {{1, kDrainSellId, 10000, 5, Side::Sell},
                               {3, kDrainSellId, 10000, 5, Side::Sell}});
}

// --- Trade records --------------------------------------- [cases 27-33] ---

// 27-31. Every field of a trade, for a buy taker. Maker is the resting
// order, taker the incoming one; price is the maker's; quantity is the fill.
TEST_F(SubmitOrderTest, TradeFieldsForBuyTaker) {
    ASSERT_TRUE(add(11, 10150, 8, Side::Sell));
    const OrderResult r = submit(22, 10400, 3, Side::Buy);
    ASSERT_EQ(r.trades.size(), 1u);
    const Trade& t = r.trades[0];
    EXPECT_EQ(t.makerOrderId, 11u);
    EXPECT_EQ(t.takerOrderId, 22u);
    EXPECT_EQ(t.takerSide, Side::Buy);
    EXPECT_EQ(t.price, 10150);
    EXPECT_EQ(t.quantity, 3);
}

// Same for a sell taker. Catches a takerSide that is hard-coded or set from
// the maker.
TEST_F(SubmitOrderTest, TradeFieldsForSellTaker) {
    ASSERT_TRUE(add(33, 9850, 2, Side::Buy));
    const OrderResult r = submit(44, 9000, 9, Side::Sell);
    ASSERT_EQ(r.trades.size(), 1u);
    const Trade& t = r.trades[0];
    EXPECT_EQ(t.makerOrderId, 33u);
    EXPECT_EQ(t.takerOrderId, 44u);
    EXPECT_EQ(t.takerSide, Side::Sell);
    EXPECT_EQ(t.price, 9850);
    EXPECT_EQ(t.quantity, 2);
}

// 32. Multiple trades come back in the order they happened: by price level,
// then FIFO within a level, with partial last fill.
TEST_F(SubmitOrderTest, TradesReturnedInExecutionOrder) {
    ASSERT_TRUE(add(1, 10200, 4, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(3, 10100, 2, Side::Sell));
    ASSERT_TRUE(add(4, 10200, 6, Side::Sell));
    expectTrades(submit(5, 10200, 12, Side::Buy).trades,
                 {{2, 5, 10100, 3, Side::Buy},
                  {3, 5, 10100, 2, Side::Buy},
                  {1, 5, 10200, 4, Side::Buy},
                  {4, 5, 10200, 3, Side::Buy}});
}

// 33. Accepted but non-marketable orders return an empty trade list.
TEST_F(SubmitOrderTest, NonExecutingOrderReturnsNoTrades) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    const OrderResult buy  = submit(3, 10000, 5, Side::Buy);
    const OrderResult sell = submit(4, 10050, 5, Side::Sell);
    EXPECT_TRUE(buy.orderAccepted);
    EXPECT_TRUE(buy.trades.empty());
    EXPECT_TRUE(sell.orderAccepted);
    EXPECT_TRUE(sell.trades.empty());
}

// --- Book invariants ------------------------------------- [cases 34-41] ---

// 34. After an exact fill of the front order, no zero-quantity order is
// left in the queue: the next sweep must not produce a 0-quantity trade or
// mention the filled maker again.
TEST_F(SubmitOrderTest, NoZeroQuantityRestingOrdersRemain) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_EQ(submit(3, 10100, 5, Side::Buy).trades.size(), 1u);
    const std::vector<Trade> rest = drainAsks();
    for (const Trade& t : rest) {
        EXPECT_GT(t.quantity, 0) << "zero-quantity order left resting (maker " << t.makerOrderId << ")";
        EXPECT_NE(t.makerOrderId, 1u) << "filled order 1 still resting";
    }
    expectTrades(rest, {{2, kDrainBuyId, 10100, 5, Side::Buy}});
}

// 35. A price level that is fully consumed is removed: the best price moves
// on, and the empty price does not reappear.
TEST_F(SubmitOrderTest, ConsumedPriceLevelIsRemoved) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    ASSERT_EQ(submit(4, 10100, 10, Side::Buy).trades.size(), 2u);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    EXPECT_EQ(book.bestBid(), std::nullopt);   // fully filled: nothing rests
}

// 36. Best bid and ask follow executions on both sides.
TEST_F(SubmitOrderTest, BestPricesUpdateAfterExecutions) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(4, 10200, 5, Side::Sell));

    submit(5, 10100, 5, Side::Buy);                 // takes 10100
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});

    submit(6, 9900, 3, Side::Sell);                 // partial on 9900
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});

    submit(7, 9900, 2, Side::Sell);                 // finishes 9900
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});

    submit(8, 10250, 8, Side::Buy);                 // takes 10200, rests 3 @ 10250
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10250});
}

// 37. Spread and midprice follow executions.
TEST_F(SubmitOrderTest, SpreadAndMidUpdateAfterExecutions) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10300, 5, Side::Sell));
    ASSERT_EQ(book.spread(), std::optional<Price>{200});

    submit(4, 10100, 5, Side::Buy);                 // ask 10100 -> 10300
    EXPECT_EQ(book.spread(), std::optional<Price>{400});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10100.0);

    submit(5, 9900, 5, Side::Sell);                 // bid side emptied
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
}

// 38. After matching, every order still resting (including a partially
// filled maker and a resting taker remainder) can be cancelled once.
TEST_F(SubmitOrderTest, RemainingOrdersCanBeCancelled) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    submit(4, 10100, 7, Side::Buy);                 // fills 1, 2 of order 2
    submit(5, 9000, 4, Side::Buy);                  // rests
    submit(6, 10300, 20, Side::Buy);                // takes 2's rest + 3, rests 12
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(2).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(3).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(4).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(6).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(5).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 39. Starting uncrossed, no valid submit may leave the book crossed or
// locked. A fixed pseudo-random sequence (seeded, so deterministic) of 500
// orders around 10000, checked after every submit.
TEST_F(SubmitOrderTest, BookNeverCrossedOrLockedAfterSubmit) {
    std::mt19937_64 rng(12345);
    std::uniform_int_distribution<Price>    priceDist(9950, 10050);
    std::uniform_int_distribution<Quantity> qtyDist(1, 20);
    std::bernoulli_distribution             buyDist(0.5);
    for (OrderId id = 1; id <= 500; ++id) {
        const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
        const Price price = priceDist(rng);
        const Quantity qty = qtyDist(rng);
        ASSERT_TRUE(submit(id, price, qty, side).orderAccepted) << "id " << id;
        expectUncrossed();
        if (HasFailure()) {
            FAIL() << "first crossed/locked book after order id " << id;
        }
    }
}

// 40. Quantity conservation for a single order: incoming quantity equals
// executed quantity plus the resting remainder.
TEST_F(SubmitOrderTest, QuantityConservedForOneOrder) {
    ASSERT_TRUE(add(1, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 4, Side::Sell));
    const Quantity incoming = 12;
    const OrderResult r = submit(3, 10200, incoming, Side::Buy);
    const Quantity executed = totalQuantity(r.trades);
    const std::vector<Trade> rest = drainBids();
    ASSERT_EQ(rest.size(), 1u);
    EXPECT_EQ(rest[0].makerOrderId, 3u);
    EXPECT_EQ(executed, 7);
    EXPECT_EQ(executed + rest[0].quantity, incoming);
}

// 40b. Conservation across a long sequence: everything submitted is either
// traded (counted twice: once for each side) or still resting.
TEST_F(SubmitOrderTest, QuantityConservedAcrossSequence) {
    std::mt19937_64 rng(777);
    std::uniform_int_distribution<Price>    priceDist(9950, 10050);
    std::uniform_int_distribution<Quantity> qtyDist(1, 20);
    std::bernoulli_distribution             buyDist(0.5);
    std::int64_t submitted = 0;
    std::int64_t traded    = 0;
    for (OrderId id = 1; id <= 300; ++id) {
        const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
        const Quantity qty = qtyDist(rng);
        const OrderResult r = submit(id, priceDist(rng), qty, side);
        ASSERT_TRUE(r.orderAccepted);
        submitted += qty;
        traded    += totalQuantity(r.trades);
        ASSERT_LE(totalQuantity(r.trades), qty) << "order " << id << " overfilled";
    }
    const std::int64_t restingAsks = totalQuantity(drainAsks());
    const std::int64_t restingBids = totalQuantity(drainBids());
    EXPECT_EQ(submitted, 2 * traded + restingAsks + restingBids);
}

// 41. submitOrder() must not modify the caller's Order.
TEST_F(SubmitOrderTest, CallerOrderIsUnchanged) {
    ASSERT_TRUE(add(1, 10100, 4, Side::Sell));
    const Order original = makeOrder(2, 10200, 10, Side::Buy);
    Order passed = original;
    book.submitOrder(passed);
    EXPECT_EQ(passed.id, original.id);
    EXPECT_EQ(passed.price, original.price);
    EXPECT_EQ(passed.quantity, original.quantity);
    EXPECT_EQ(passed.side, original.side);
}

// --- Regression and edge cases --------------------------- [cases 42-45] ---

// 42. Right after an exact fill, cross again at the same price and at the
// next level. A stale zero-quantity order would produce a 0-qty trade, a
// wrong maker, or loop forever (TIMEOUT).
TEST_F(SubmitOrderTest, CrossAgainImmediatelyAfterExactFill) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    expectTrades(submit(4, 10100, 5, Side::Buy).trades, {{1, 4, 10100, 5, Side::Buy}});
    expectTrades(submit(5, 10100, 5, Side::Buy).trades, {{2, 5, 10100, 5, Side::Buy}});
    expectTrades(submit(6, 10200, 5, Side::Buy).trades, {{3, 6, 10200, 5, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 43. Consume the whole opposite side: every level traded, side becomes
// empty, remainder rests at the limit price.
TEST_F(SubmitOrderTest, ConsumesEntireOppositeSide) {
    ASSERT_TRUE(add(1, 9900, 2, Side::Buy));
    ASSERT_TRUE(add(2, 9700, 3, Side::Buy));
    ASSERT_TRUE(add(3, 9800, 4, Side::Buy));
    const OrderResult r = submit(4, 9000, 15, Side::Sell);
    expectTrades(r.trades, {{1, 4, 9900, 2, Side::Sell},
                            {3, 4, 9800, 4, Side::Sell},
                            {2, 4, 9700, 3, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{9000});
    expectTrades(drainAsks(), {{4, kDrainBuyId, 9000, 6, Side::Buy}});
}

// 44. A scripted mix of buys and sells, with the exact trades expected at
// each step.
TEST_F(SubmitOrderTest, SequentialBuysAndSells) {
    expectTrades(submit(1, 10000, 10, Side::Sell).trades, {});
    expectTrades(submit(2, 9990, 5, Side::Buy).trades, {});
    expectTrades(submit(3, 10010, 4, Side::Sell).trades, {});
    // Buy 12 @ 10010: takes 10 @ 10000 (id 1), 2 @ 10010 (id 3).
    expectTrades(submit(4, 10010, 12, Side::Buy).trades,
                 {{1, 4, 10000, 10, Side::Buy}, {3, 4, 10010, 2, Side::Buy}});
    // Sell 7 @ 9980: takes 5 @ 9990 (id 2), rests 2 @ 9980.
    expectTrades(submit(5, 9980, 7, Side::Sell).trades, {{2, 5, 9990, 5, Side::Sell}});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{9980});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    // Buy 5 @ 10020: takes 2 @ 9980 (id 5), then 2 @ 10010 (id 3), rests 1.
    expectTrades(submit(6, 10020, 5, Side::Buy).trades,
                 {{5, 6, 9980, 2, Side::Buy}, {3, 6, 10010, 2, Side::Buy}});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10020});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    // Sell 1 @ 10020 exactly fills the resting remainder of id 6.
    expectTrades(submit(7, 10020, 1, Side::Sell).trades, {{6, 7, 10020, 1, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 45. Same input sequence into two fresh books gives identical trades.
TEST(SubmitOrderDeterminism, IdenticalSequencesGiveIdenticalTrades) {
    std::vector<Order> sequence;
    std::mt19937_64 rng(2026);
    std::uniform_int_distribution<Price>    priceDist(9950, 10050);
    std::uniform_int_distribution<Quantity> qtyDist(1, 20);
    std::bernoulli_distribution             buyDist(0.5);
    for (OrderId id = 1; id <= 300; ++id) {
        const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
        const Price price = priceDist(rng);
        const Quantity qty = qtyDist(rng);
        sequence.push_back(makeOrder(id, price, qty, side));
    }

    OrderBook a;
    OrderBook b;
    std::size_t totalTrades = 0;
    for (const Order& o : sequence) {
        const OrderResult ra = a.submitOrder(o);
        const OrderResult rb = b.submitOrder(o);
        ASSERT_EQ(ra.orderAccepted, rb.orderAccepted) << "order " << o.id;
        std::vector<ExpectedTrade> expected;
        for (const Trade& t : ra.trades) {
            expected.push_back({t.makerOrderId, t.takerOrderId, t.price, t.quantity, t.takerSide});
        }
        expectTrades(rb.trades, expected);
        totalTrades += ra.trades.size();
    }
    EXPECT_GT(totalTrades, 0u) << "sequence never traded; test is not exercising matching";
    EXPECT_EQ(a.bestBid(), b.bestBid());
    EXPECT_EQ(a.bestAsk(), b.bestAsk());
}

// ===========================================================================
// Market orders
//
// A market order has orderType == OrderType::Market and price == 0. It
// matches against the opposite side at the resting orders' prices with no
// price limit, and any unfilled quantity is discarded: it never rests and
// never enters the ID index.
//
// Discarded quantity is not reported by OrderResult, so it is computed as
// (submitted quantity - executed quantity) and checked against what is left
// in the book.
// ===========================================================================

namespace {

Order makeMarketOrder(OrderId id, Quantity qty, Side side) {
    Order o = makeOrder(id, 0, qty, side);
    o.orderType = OrderType::Market;
    return o;
}

OrderType invalidOrderType(std::uint8_t raw) { return static_cast<OrderType>(raw); }

class MarketOrderTest : public SubmitOrderTest {
protected:
    OrderResult submitMarket(OrderId id, Quantity qty, Side side) {
        return book.submitOrder(makeMarketOrder(id, qty, side));
    }
};

}  // namespace

// --- Order type and validation ---------------------------- [cases 1-10] ---

// 1. Existing code that never mentions OrderType must keep meaning "limit".
TEST(OrderTypeDefault, OrderWithoutTypeIsLimit) {
    const Order braced{1, 100, 10, Side::Buy};
    EXPECT_EQ(braced.orderType, OrderType::Limit);
    const Order valueInit{};
    EXPECT_EQ(valueInit.orderType, OrderType::Limit);
    Order assigned;
    assigned.id = 1;
    assigned.price = 100;
    assigned.quantity = 10;
    assigned.side = Side::Sell;
    EXPECT_EQ(assigned.orderType, OrderType::Limit);
}

// 2. Market buys and sells at price 0 are valid.
TEST_F(MarketOrderTest, AcceptsMarketOrdersAtPriceZero) {
    EXPECT_TRUE(book.validateOrder(makeMarketOrder(1, kQty, Side::Buy)));
    EXPECT_TRUE(book.validateOrder(makeMarketOrder(2, kQty, Side::Sell)));
    EXPECT_TRUE(submitMarket(1, kQty, Side::Buy).orderAccepted);
    EXPECT_TRUE(submitMarket(2, kQty, Side::Sell).orderAccepted);
}

// 3. A market order carrying a positive price is malformed (it looks like a
// limit) and is rejected.
TEST_F(MarketOrderTest, RejectsMarketOrderWithPositivePrice) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    for (Price p : std::vector<Price>{1, 10100, std::numeric_limits<Price>::max()}) {
        SCOPED_TRACE(::testing::Message() << "price " << p);
        Order o = makeMarketOrder(2, kQty, Side::Buy);
        o.price = p;
        EXPECT_FALSE(book.validateOrder(o));
        const OrderResult r = book.submitOrder(o);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
}

// 4. Negative prices are rejected for market orders too.
TEST_F(MarketOrderTest, RejectsMarketOrderWithNegativePrice) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    for (Price p : std::vector<Price>{-1, std::numeric_limits<Price>::min()}) {
        SCOPED_TRACE(::testing::Message() << "price " << p);
        Order o = makeMarketOrder(2, kQty, Side::Sell);
        o.price = p;
        const OrderResult r = book.submitOrder(o);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
}

// 5. Zero and negative quantities are rejected.
TEST_F(MarketOrderTest, RejectsMarketOrderWithBadQuantity) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    for (Quantity q : std::vector<Quantity>{0, -1, std::numeric_limits<Quantity>::min()}) {
        SCOPED_TRACE(::testing::Message() << "quantity " << q);
        const OrderResult r = submitMarket(2, q, Side::Buy);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
}

// 6. Invalid Side values are rejected for market orders.
TEST_F(MarketOrderTest, RejectsMarketOrderWithInvalidSide) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    const OrderResult r = submitMarket(3, kQty, invalidSide(2));
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
}

// 7. OrderType values other than Limit and Market are rejected, at both a
// limit-style price and price 0.
TEST_F(MarketOrderTest, RejectsInvalidOrderType) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    for (std::uint8_t raw : {std::uint8_t{2}, std::uint8_t{255}}) {
        for (Price p : std::vector<Price>{0, 10100}) {
            SCOPED_TRACE(::testing::Message() << "raw type " << int{raw} << ", price " << p);
            Order o = makeOrder(2, p, kQty, Side::Buy);
            o.orderType = invalidOrderType(raw);
            EXPECT_FALSE(book.validateOrder(o));
            const OrderResult r = book.submitOrder(o);
            EXPECT_FALSE(r.orderAccepted);
            EXPECT_TRUE(r.trades.empty());
        }
    }
}

// 8. A market order reusing an active resting ID is rejected, even though it
// would otherwise trade.
TEST_F(MarketOrderTest, RejectsMarketOrderWithDuplicateId) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    EXPECT_FALSE(submitMarket(1, kQty, Side::Buy).orderAccepted);
    EXPECT_FALSE(submitMarket(2, kQty, Side::Sell).orderAccepted);
    EXPECT_FALSE(submitMarket(1, kQty, Side::Sell).orderAccepted);
}

// 9. Allowing price 0 for market orders must not let limit orders through
// at price 0 or below.
TEST_F(MarketOrderTest, LimitOrdersStillRejectZeroAndNegativePrice) {
    for (Price p : std::vector<Price>{0, -1}) {
        SCOPED_TRACE(::testing::Message() << "price " << p);
        EXPECT_FALSE(book.validateOrder(makeOrder(1, p, kQty, Side::Buy)));
        EXPECT_FALSE(submit(1, p, kQty, Side::Buy).orderAccepted);
        EXPECT_FALSE(submit(2, p, kQty, Side::Sell).orderAccepted);
        EXPECT_FALSE(add(3, p, kQty, Side::Sell));
    }
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 10. Rejected market orders leave the book exactly as it was: same best
// prices and the same resting quantities.
TEST_F(MarketOrderTest, RejectedMarketOrdersDoNotTouchBook) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 7, Side::Sell));
    Order positivePrice = makeMarketOrder(3, kQty, Side::Buy);
    positivePrice.price = 10100;
    Order badType = makeMarketOrder(4, kQty, Side::Sell);
    badType.orderType = invalidOrderType(7);
    EXPECT_FALSE(book.submitOrder(positivePrice).orderAccepted);
    EXPECT_FALSE(book.submitOrder(badType).orderAccepted);
    EXPECT_FALSE(submitMarket(5, 0, Side::Buy).orderAccepted);
    EXPECT_FALSE(submitMarket(1, kQty, Side::Sell).orderAccepted);   // duplicate
    EXPECT_FALSE(submitMarket(6, kQty, invalidSide(3)).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 7, Side::Buy}});
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell}});
}

// --- Execution ------------------------------------------- [cases 11-17] ---

// 11. Market buy takes the best (lowest) ask.
TEST_F(MarketOrderTest, MarketBuyHitsBestAsk) {
    ASSERT_TRUE(add(1, 10200, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    expectTrades(submitMarket(3, 5, Side::Buy).trades, {{2, 3, 10100, 5, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
}

// 12. Market sell takes the best (highest) bid.
TEST_F(MarketOrderTest, MarketSellHitsBestBid) {
    ASSERT_TRUE(add(1, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    expectTrades(submitMarket(3, 5, Side::Sell).trades, {{2, 3, 9900, 5, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
}

// 13. Market buy walks asks lowest first, with no price limit (it goes all
// the way to 10300). Levels inserted unsorted.
TEST_F(MarketOrderTest, MarketBuyWalksAsksAscending) {
    ASSERT_TRUE(add(1, 10300, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    expectTrades(submitMarket(4, 15, Side::Buy).trades,
                 {{2, 4, 10100, 5, Side::Buy},
                  {3, 4, 10200, 5, Side::Buy},
                  {1, 4, 10300, 5, Side::Buy}});
}

// 14. Market sell walks bids highest first. A market sell has price 0, so a
// buggy "price <= bid" style check would still match; the order of fills is
// what this test pins down.
TEST_F(MarketOrderTest, MarketSellWalksBidsDescending) {
    ASSERT_TRUE(add(1, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(3, 9700, 5, Side::Buy));
    expectTrades(submitMarket(4, 15, Side::Sell).trades,
                 {{2, 4, 9900, 5, Side::Sell},
                  {1, 4, 9800, 5, Side::Sell},
                  {3, 4, 9700, 5, Side::Sell}});
}

// 15. Within a level, oldest order fills first.
TEST_F(MarketOrderTest, MarketOrderRespectsFifo) {
    ASSERT_TRUE(add(1, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 4, Side::Sell));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    expectTrades(submitMarket(4, 12, Side::Buy).trades,
                 {{1, 4, 10100, 3, Side::Buy},
                  {2, 4, 10100, 4, Side::Buy},
                  {3, 4, 10100, 5, Side::Buy}});
}

// 16. No trade may ever print at the market order's own price of 0.
TEST_F(MarketOrderTest, ExecutesAtRestingPricesNeverZero) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9850, 5, Side::Buy));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(4, 10150, 5, Side::Sell));
    const OrderResult buy  = submitMarket(5, 10, Side::Buy);
    const OrderResult sell = submitMarket(6, 10, Side::Sell);
    ASSERT_EQ(buy.trades.size(), 2u);
    ASSERT_EQ(sell.trades.size(), 2u);
    EXPECT_EQ(buy.trades[0].price, 10100);
    EXPECT_EQ(buy.trades[1].price, 10150);
    EXPECT_EQ(sell.trades[0].price, 9900);
    EXPECT_EQ(sell.trades[1].price, 9850);
}

// 17. Every trade field, for a market buy and a market sell taker.
TEST_F(MarketOrderTest, TradeFieldsForMarketTakers) {
    ASSERT_TRUE(add(11, 10150, 8, Side::Sell));
    ASSERT_TRUE(add(33, 9850, 2, Side::Buy));
    expectTrades(submitMarket(22, 3, Side::Buy).trades, {{11, 22, 10150, 3, Side::Buy}});
    expectTrades(submitMarket(44, 2, Side::Sell).trades, {{33, 44, 9850, 2, Side::Sell}});
}

// --- Partial and complete fills -------------------------- [cases 18-25] ---

// 18. Market order smaller than the resting order: resting keeps the rest.
TEST_F(MarketOrderTest, SmallerThanAvailableLiquidity) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    expectTrades(submitMarket(2, 4, Side::Buy).trades, {{1, 2, 10100, 4, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 6, Side::Buy}});
}

// 19. Exactly equal to all available liquidity: side becomes empty.
TEST_F(MarketOrderTest, ExactlyEqualToAvailableLiquidity) {
    ASSERT_TRUE(add(1, 10100, 4, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 6, Side::Sell));
    expectTrades(submitMarket(3, 10, Side::Buy).trades,
                 {{1, 3, 10100, 4, Side::Buy}, {2, 3, 10200, 6, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 20 + 21. Larger than all liquidity: everything trades, and the leftover
// (25 - 10 = 15) is discarded, not rested (no bid appears, at 0 or anywhere).
TEST_F(MarketOrderTest, LargerThanAllLiquidityDiscardsRemainder) {
    ASSERT_TRUE(add(1, 10100, 4, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 6, Side::Sell));
    const OrderResult r = submitMarket(3, 25, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    expectTrades(r.trades, {{1, 3, 10100, 4, Side::Buy}, {2, 3, 10200, 6, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_FALSE(idIsActive(3));
    EXPECT_FALSE(book.cancelOrder(3).orderAccepted);
}

// Same for a market sell larger than all bids.
TEST_F(MarketOrderTest, MarketSellLargerThanAllBidsDiscardsRemainder) {
    ASSERT_TRUE(add(1, 9900, 3, Side::Buy));
    const OrderResult r = submitMarket(2, 8, Side::Sell);
    expectTrades(r.trades, {{1, 2, 9900, 3, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_FALSE(idIsActive(2));
}

// 22. Market buy with no asks (bids present): accepted, no trades, and the
// bid side is untouched.
TEST_F(MarketOrderTest, MarketBuyWithNoAsks) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    const OrderResult r = submitMarket(2, 5, Side::Buy);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_FALSE(idIsActive(2));
}

// 23. Market sell with no bids (asks present): accepted, no trades.
TEST_F(MarketOrderTest, MarketSellWithNoBids) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    const OrderResult r = submitMarket(2, 5, Side::Sell);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_FALSE(idIsActive(2));
}

// 24. Empty book: accepted, no trades, book stays empty.
TEST_F(MarketOrderTest, MarketOrdersIntoEmptyBook) {
    const OrderResult buy  = submitMarket(1, 5, Side::Buy);
    const OrderResult sell = submitMarket(2, 5, Side::Sell);
    EXPECT_TRUE(buy.orderAccepted);
    EXPECT_TRUE(buy.trades.empty());
    EXPECT_TRUE(sell.orderAccepted);
    EXPECT_TRUE(sell.trades.empty());
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 25. A partially filled resting order stays at the front of its queue.
TEST_F(MarketOrderTest, PartiallyFilledRestingKeepsPriority) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 10, Side::Sell));
    expectTrades(submitMarket(3, 4, Side::Buy).trades, {{1, 3, 10100, 4, Side::Buy}});
    expectTrades(submitMarket(4, 8, Side::Buy).trades,
                 {{1, 4, 10100, 6, Side::Buy}, {2, 4, 10100, 2, Side::Buy}});
}

// --- Book invariants ------------------------------------- [cases 26-35] ---

// 26. The low-level insert refuses market orders, valid or not.
TEST_F(MarketOrderTest, AddRestingOrderRejectsMarketOrders) {
    EXPECT_FALSE(book.addRestingOrder(makeMarketOrder(1, kQty, Side::Buy)));
    EXPECT_FALSE(book.addRestingOrder(makeMarketOrder(2, kQty, Side::Sell)));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(idIsActive(2));
}

// 27. A market order must never create a level at price 0, whether it
// trades, partly trades, or finds nothing.
TEST_F(MarketOrderTest, NeverCreatesPriceLevelAtZero) {
    submitMarket(1, 5, Side::Buy);                 // empty book
    submitMarket(2, 5, Side::Sell);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);

    ASSERT_TRUE(add(3, 10100, 2, Side::Sell));
    submitMarket(4, 5, Side::Buy);                 // partial, remainder discarded
    EXPECT_EQ(book.bestBid(), std::nullopt);       // a 0 bid would show here

    ASSERT_TRUE(add(5, 9900, 2, Side::Buy));
    submitMarket(6, 5, Side::Sell);
    EXPECT_EQ(book.bestAsk(), std::nullopt);       // a 0 ask would show here
}

// 28. Market order IDs never become active, so the same ID can be reused
// straight away by any order.
TEST_F(MarketOrderTest, MarketOrderIdsNeverEnterIndex) {
    ASSERT_TRUE(add(1, 10100, 2, Side::Sell));
    submitMarket(7, 5, Side::Buy);                 // trades then discards
    EXPECT_FALSE(idIsActive(7));
    submitMarket(8, 5, Side::Sell);                // nothing to trade with
    EXPECT_FALSE(idIsActive(8));
    EXPECT_TRUE(submit(7, 9900, 5, Side::Buy).orderAccepted);
    EXPECT_TRUE(submitMarket(8, 1, Side::Sell).orderAccepted);
}

// 29. Resting orders filled by a market order leave the index.
TEST_F(MarketOrderTest, FilledRestingOrdersLeaveIndex) {
    ASSERT_TRUE(add(1, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 3, Side::Sell));
    ASSERT_TRUE(add(3, 10300, 3, Side::Sell));
    submitMarket(4, 6, Side::Buy);
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(idIsActive(2));
    EXPECT_TRUE(idIsActive(3));
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
}

// 30. After a market sweep that ends exactly on an order boundary, there is
// no empty level and no zero-quantity order left.
TEST_F(MarketOrderTest, NoEmptyLevelsOrZeroQuantityOrdersRemain) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    ASSERT_TRUE(add(4, 10300, 5, Side::Sell));
    submitMarket(5, 15, Side::Buy);                // ends exactly after id 3
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
    const std::vector<Trade> rest = drainAsks();
    for (const Trade& t : rest) {
        EXPECT_GT(t.quantity, 0) << "zero-quantity order left (maker " << t.makerOrderId << ")";
    }
    expectTrades(rest, {{4, kDrainBuyId, 10300, 5, Side::Buy}});
}

// 31. Best prices, spread and midprice follow market executions.
TEST_F(MarketOrderTest, MarketObservationsUpdate) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(4, 10300, 5, Side::Sell));

    submitMarket(5, 5, Side::Buy);                 // ask 10100 gone
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
    EXPECT_EQ(book.spread(), std::optional<Price>{400});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10100.0);

    submitMarket(6, 7, Side::Sell);                // bid 9900 gone, 9800 down to 3
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    EXPECT_EQ(book.spread(), std::optional<Price>{500});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10050.0);

    submitMarket(7, 100, Side::Sell);              // bid side emptied
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
}

// 32. A market buy must not touch the bid side or asks it did not reach.
TEST_F(MarketOrderTest, UnaffectedRestingOrdersUnchanged) {
    ASSERT_TRUE(add(1, 9900, 4, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 6, Side::Buy));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(4, 10200, 7, Side::Sell));
    ASSERT_TRUE(add(5, 10200, 8, Side::Sell));
    submitMarket(6, 5, Side::Buy);                 // only touches id 3
    expectTrades(drainAsks(), {{4, kDrainBuyId, 10200, 7, Side::Buy},
                               {5, kDrainBuyId, 10200, 8, Side::Buy}});
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 4, Side::Sell},
                               {2, kDrainSellId, 9800, 6, Side::Sell}});
}

// 33. Orders left after market executions can be cancelled exactly once.
TEST_F(MarketOrderTest, RemainingOrdersCanBeCancelled) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 9900, 5, Side::Buy));
    submitMarket(4, 7, Side::Buy);                 // fills 1, partially 2
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(3).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(2).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(4).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 34. submitOrder() must not modify the caller's market Order.
TEST_F(MarketOrderTest, CallerOrderIsUnchanged) {
    ASSERT_TRUE(add(1, 10100, 4, Side::Sell));
    const Order original = makeMarketOrder(2, 10, Side::Buy);
    Order passed = original;
    book.submitOrder(passed);
    EXPECT_EQ(passed.id, original.id);
    EXPECT_EQ(passed.price, original.price);
    EXPECT_EQ(passed.quantity, original.quantity);
    EXPECT_EQ(passed.side, original.side);
    EXPECT_EQ(passed.orderType, original.orderType);
}

// 35. Executed + discarded == submitted. Discarded is not reported directly,
// so check that the book lost exactly the executed quantity and nothing of
// the market order was left resting.
TEST_F(MarketOrderTest, ExecutedPlusDiscardedEqualsSubmitted) {
    ASSERT_TRUE(add(1, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 4, Side::Sell));
    const Quantity bookBefore = 3 + 4;
    const Quantity submitted  = 12;
    const OrderResult r = submitMarket(3, submitted, Side::Buy);
    const Quantity executed  = totalQuantity(r.trades);
    const Quantity discarded = submitted - executed;
    EXPECT_EQ(executed, 7);
    EXPECT_EQ(discarded, 5);
    EXPECT_EQ(executed + discarded, submitted);
    const Quantity bookAfter = totalQuantity(drainAsks());
    EXPECT_EQ(bookBefore - bookAfter, executed);
    EXPECT_EQ(totalQuantity(drainBids()), 0) << "part of the market order rested";
}

// --- Regression ------------------------------------------ [cases 36-38] ---

// 36. Market orders, limit orders and cancels interleaved, with the exact
// expected trades at each step.
TEST_F(MarketOrderTest, InterleavedMarketLimitAndCancel) {
    expectTrades(submit(1, 10100, 5, Side::Sell).trades, {});
    expectTrades(submit(2, 10200, 5, Side::Sell).trades, {});
    expectTrades(submit(3, 9900, 5, Side::Buy).trades, {});
    expectTrades(submitMarket(4, 3, Side::Buy).trades, {{1, 4, 10100, 3, Side::Buy}});
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);              // cancel the partial remainder
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    expectTrades(submit(5, 10200, 2, Side::Buy).trades, {{2, 5, 10200, 2, Side::Buy}});
    expectTrades(submitMarket(6, 4, Side::Sell).trades, {{3, 6, 9900, 4, Side::Sell}});
    expectTrades(submit(7, 9950, 6, Side::Buy).trades, {});
    expectTrades(submitMarket(8, 8, Side::Sell).trades,
                 {{7, 8, 9950, 6, Side::Sell}, {3, 8, 9900, 1, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    ASSERT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 37. After a market order empties the ask side, new limit orders behave
// normally: a buy rests, a sell rests above it, then a crossing buy trades.
TEST_F(MarketOrderTest, LimitOrdersWorkAfterSideExhausted) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    submitMarket(2, 50, Side::Buy);
    ASSERT_EQ(book.bestAsk(), std::nullopt);

    expectTrades(submit(3, 10000, 5, Side::Buy).trades, {});
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10000});
    expectTrades(submit(4, 10050, 5, Side::Sell).trades, {});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10050});
    expectTrades(submit(5, 10050, 2, Side::Buy).trades, {{4, 5, 10050, 2, Side::Buy}});
    expectTrades(submit(6, 9990, 1, Side::Sell).trades, {{3, 6, 10000, 1, Side::Sell}});
    expectUncrossed();
}

// 38. Identical sequences of mixed market and limit orders give identical
// trades on two fresh books.
TEST(MarketOrderDeterminism, IdenticalSequencesGiveIdenticalTrades) {
    std::vector<Order> sequence;
    std::mt19937_64 rng(4242);
    std::uniform_int_distribution<Price>    priceDist(9950, 10050);
    std::uniform_int_distribution<Quantity> qtyDist(1, 20);
    std::bernoulli_distribution             buyDist(0.5);
    std::bernoulli_distribution             marketDist(0.25);
    for (OrderId id = 1; id <= 400; ++id) {
        const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
        const Quantity qty = qtyDist(rng);
        if (marketDist(rng)) {
            sequence.push_back(makeMarketOrder(id, qty, side));
        } else {
            sequence.push_back(makeOrder(id, priceDist(rng), qty, side));
        }
    }

    OrderBook a;
    OrderBook b;
    std::size_t marketTrades = 0;
    for (const Order& o : sequence) {
        const OrderResult ra = a.submitOrder(o);
        const OrderResult rb = b.submitOrder(o);
        ASSERT_EQ(ra.orderAccepted, rb.orderAccepted) << "order " << o.id;
        std::vector<ExpectedTrade> expected;
        for (const Trade& t : ra.trades) {
            expected.push_back({t.makerOrderId, t.takerOrderId, t.price, t.quantity, t.takerSide});
            EXPECT_GT(t.price, 0) << "trade printed at a non-positive price";
        }
        expectTrades(rb.trades, expected);
        if (o.orderType == OrderType::Market) {
            marketTrades += ra.trades.size();
        }
    }
    EXPECT_GT(marketTrades, 0u) << "no market order ever traded; test is not exercising them";
    EXPECT_EQ(a.bestBid(), b.bestBid());
    EXPECT_EQ(a.bestAsk(), b.bestAsk());
}

// ===========================================================================
// modifyOrder()
//
// modifyOrder(id, newPrice, newQuantity) changes a resting order.
// - Same price and newQuantity <= current remaining quantity: updated in
//   place, keeps its queue position.
// - Anything else (higher quantity, or a different price): loses priority.
//   The order is re-submitted, so it can match, and any remainder rests at
//   the BACK of its (new) price level.
// newQuantity is the new REMAINING quantity, not a new original size.
//
// Queue position is checked through real executions: drainAsks() /
// drainBids() sweep a side and the maker IDs come back in priority order.
// ===========================================================================

namespace {

class ModifyOrderTest : public SubmitOrderTest {
protected:
    OrderResult modify(OrderId id, Price price, Quantity qty) {
        return book.modifyOrder(id, price, qty);
    }

    // Three asks at 10100, 5 each, ids 1, 2, 3 in that time order.
    void threeAsksAt10100() {
        ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
        ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
        ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    }
};

}  // namespace

// --- Validation -------------------------------------------- [cases 1-8] ---

// 1. Unknown ID: rejected, no trades, existing order untouched.
TEST_F(ModifyOrderTest, RejectsNonexistentOrder) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    const OrderResult r = modify(99, 10100, 3);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_FALSE(idIsActive(99));
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 5, Side::Buy}});
}

// 2. Empty book: rejected, and nothing gets created.
TEST_F(ModifyOrderTest, RejectsInEmptyBook) {
    const OrderResult r = modify(1, 10000, 5);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_FALSE(idIsActive(1));
}

// 3. New price must be positive.
TEST_F(ModifyOrderTest, RejectsZeroAndNegativePrice) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    for (Price p : std::vector<Price>{0, -1, std::numeric_limits<Price>::min()}) {
        SCOPED_TRACE(::testing::Message() << "price " << p);
        const OrderResult r = modify(1, p, 5);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell}});
}

// 4. New quantity must be positive. Zero is NOT a cancel.
TEST_F(ModifyOrderTest, RejectsZeroAndNegativeQuantity) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    for (Quantity q : std::vector<Quantity>{0, -1, std::numeric_limits<Quantity>::min()}) {
        SCOPED_TRACE(::testing::Message() << "quantity " << q);
        const OrderResult r = modify(1, 9900, q);
        EXPECT_FALSE(r.orderAccepted);
        EXPECT_TRUE(r.trades.empty());
    }
    EXPECT_TRUE(idIsActive(1));
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell}});
}

// 5. A cancelled order cannot be modified back to life.
TEST_F(ModifyOrderTest, RejectsCancelledOrder) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(1).orderAccepted);
    const OrderResult r = modify(1, 9900, 5);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_FALSE(idIsActive(1));
}

// 6. A fully executed order cannot be modified back to life.
TEST_F(ModifyOrderTest, RejectsFullyExecutedOrder) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_EQ(submit(2, 10100, 5, Side::Buy).trades.size(), 1u);
    const OrderResult r = modify(1, 10100, 5);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    EXPECT_FALSE(idIsActive(1));
}

// 7. Rejected modifications leave quantity, price and queue position alone,
// for an order at the front and in the middle of the queue.
TEST_F(ModifyOrderTest, RejectedModificationKeepsOrderAndPriority) {
    threeAsksAt10100();
    EXPECT_FALSE(modify(1, 0, 5).orderAccepted);
    EXPECT_FALSE(modify(1, 10100, 0).orderAccepted);
    EXPECT_FALSE(modify(2, -10200, 9).orderAccepted);
    EXPECT_FALSE(modify(2, 10200, -9).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 5, Side::Buy},
                               {2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10100, 5, Side::Buy}});
}

// 8. A rejected modification must not trade, even if its new price would
// cross the spread.
TEST_F(ModifyOrderTest, RejectedModificationGeneratesNoTrades) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    const OrderResult r = modify(1, 10100, 0);     // crossing price, bad qty
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// --- Queue priority --------------------------------------- [cases 9-16] ---

// 9. Smaller size, same price: keeps its place at the front.
TEST_F(ModifyOrderTest, DecreaseQuantityKeepsPriority) {
    threeAsksAt10100();
    const OrderResult r = modify(1, 10100, 3);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 3, Side::Buy},
                               {2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10100, 5, Side::Buy}});
}

// Same on the bid side, for the middle order.
TEST_F(ModifyOrderTest, DecreaseQuantityKeepsPriorityForBid) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(3, 9900, 5, Side::Buy));
    EXPECT_TRUE(modify(2, 9900, 1).orderAccepted);
    expectTrades(drainBids(), {{1, kDrainSellId, 9900, 5, Side::Sell},
                               {2, kDrainSellId, 9900, 1, Side::Sell},
                               {3, kDrainSellId, 9900, 5, Side::Sell}});
}

// 10. No change at all: accepted and keeps its place.
TEST_F(ModifyOrderTest, UnchangedPriceAndQuantityKeepsPriority) {
    threeAsksAt10100();
    const OrderResult r = modify(1, 10100, 5);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 5, Side::Buy},
                               {2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10100, 5, Side::Buy}});
}

// 11. Larger size, same price: moves to the back of the same level.
TEST_F(ModifyOrderTest, IncreaseQuantityLosesPriority) {
    threeAsksAt10100();
    const OrderResult r = modify(1, 10100, 8);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10100, 5, Side::Buy},
                               {1, kDrainBuyId, 10100, 8, Side::Buy}});
}

// 12. New price: goes to the back of the destination level, and the old
// (now empty) level disappears.
TEST_F(ModifyOrderTest, PriceChangeGoesToBackOfDestinationLevel) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10200, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    const OrderResult r = modify(1, 10200, 5);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10200, 5, Side::Buy},
                               {3, kDrainBuyId, 10200, 5, Side::Buy},
                               {1, kDrainBuyId, 10200, 5, Side::Buy}});
}

// 13. Smaller size AND a new price still loses priority: the price change
// wins over the size decrease.
TEST_F(ModifyOrderTest, DecreaseWithPriceChangeLosesPriority) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(3, 9800, 5, Side::Buy));
    EXPECT_TRUE(modify(1, 9800, 2).orderAccepted);
    expectTrades(drainBids(), {{2, kDrainSellId, 9800, 5, Side::Sell},
                               {3, kDrainSellId, 9800, 5, Side::Sell},
                               {1, kDrainSellId, 9800, 2, Side::Sell}});
}

// 14. Larger size AND a new price loses priority.
TEST_F(ModifyOrderTest, IncreaseWithPriceChangeLosesPriority) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    EXPECT_TRUE(modify(1, 9800, 9).orderAccepted);
    expectTrades(drainBids(), {{2, kDrainSellId, 9800, 5, Side::Sell},
                               {1, kDrainSellId, 9800, 9, Side::Sell}});
}

// 15. Moving away and back does not restore the old place in the queue.
TEST_F(ModifyOrderTest, PriceAwayAndBackDoesNotRestorePriority) {
    threeAsksAt10100();
    EXPECT_TRUE(modify(1, 10200, 5).orderAccepted);
    EXPECT_TRUE(modify(1, 10100, 5).orderAccepted);
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10100, 5, Side::Buy},
                               {1, kDrainBuyId, 10100, 5, Side::Buy}});
}

// 16. After a partial fill (10 -> 6 remaining), reducing the remaining
// quantity keeps the order at the front.
TEST_F(ModifyOrderTest, DecreaseAfterPartialFillKeepsPriority) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 10, Side::Sell));
    expectTrades(submit(3, 10100, 4, Side::Buy).trades, {{1, 3, 10100, 4, Side::Buy}});
    EXPECT_TRUE(modify(1, 10100, 3).orderAccepted);
    expectTrades(drainAsks(), {{1, kDrainBuyId, 10100, 3, Side::Buy},
                               {2, kDrainBuyId, 10100, 10, Side::Buy}});
}

// 16b. After a partial fill, asking for MORE than what remains (6 -> 8) is
// an increase and loses priority, even though 8 < the original 10.
TEST_F(ModifyOrderTest, IncreaseAboveRemainingAfterPartialFillLosesPriority) {
    ASSERT_TRUE(add(1, 10100, 10, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 10, Side::Sell));
    ASSERT_EQ(submit(3, 10100, 4, Side::Buy).trades.size(), 1u);
    EXPECT_TRUE(modify(1, 10100, 8).orderAccepted);
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 10, Side::Buy},
                               {1, kDrainBuyId, 10100, 8, Side::Buy}});
}

// --- Matching -------------------------------------------- [cases 17-24] ---

// 17. Raising a bid through the best ask executes.
TEST_F(ModifyOrderTest, BuyModifiedToCrossExecutes) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    const OrderResult r = modify(1, 10100, 5);
    EXPECT_TRUE(r.orderAccepted);
    expectTrades(r.trades, {{2, 1, 10100, 5, Side::Buy}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 18. Lowering an ask through the best bid executes.
TEST_F(ModifyOrderTest, SellModifiedToCrossExecutes) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    const OrderResult r = modify(2, 9900, 5);
    EXPECT_TRUE(r.orderAccepted);
    expectTrades(r.trades, {{1, 2, 9900, 5, Side::Sell}});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 19. The modified (aggressive) order trades at the resting price.
TEST_F(ModifyOrderTest, ExecutesAtRestingPrice) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    expectTrades(modify(1, 10500, 5).trades, {{2, 1, 10100, 5, Side::Buy}});
}

// 20. A modified order can sweep several orders and levels, in priority order.
TEST_F(ModifyOrderTest, ExecutesAcrossOrdersAndLevels) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 3, Side::Sell));
    ASSERT_TRUE(add(3, 10100, 2, Side::Sell));
    ASSERT_TRUE(add(4, 10200, 4, Side::Sell));
    ASSERT_TRUE(add(5, 10300, 4, Side::Sell));
    expectTrades(modify(1, 10200, 9).trades,
                 {{2, 1, 10100, 3, Side::Buy},
                  {3, 1, 10100, 2, Side::Buy},
                  {4, 1, 10200, 4, Side::Buy}});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
    EXPECT_FALSE(idIsActive(1));
}

// 21. Partly filled after modify: the rest rests at the new limit price.
TEST_F(ModifyOrderTest, PartialFillRestsRemainderAtNewPrice) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 3, Side::Sell));
    expectTrades(modify(1, 10150, 8).trades, {{2, 1, 10100, 3, Side::Buy}});
    EXPECT_TRUE(idIsActive(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10150});
    EXPECT_EQ(book.bestAsk(), std::nullopt);
    expectTrades(drainBids(), {{1, kDrainSellId, 10150, 5, Side::Sell}});
}

// 22. Fully filled after modify: gone from the book and the index.
TEST_F(ModifyOrderTest, FullyFilledModifiedOrderLeavesBook) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 9, Side::Sell));
    ASSERT_EQ(modify(1, 10100, 5).trades.size(), 1u);
    EXPECT_FALSE(idIsActive(1));
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 4, Side::Buy}});
}

// 23. Trade fields when the modified order is the taker on the sell side:
// taker ID is the modified order's ID; taker side is Sell.
TEST_F(ModifyOrderTest, TradeFieldsForModifiedSellTaker) {
    ASSERT_TRUE(add(41, 9950, 2, Side::Buy));
    ASSERT_TRUE(add(42, 9900, 6, Side::Buy));
    ASSERT_TRUE(add(77, 10100, 5, Side::Sell));
    const OrderResult r = modify(77, 9900, 5);
    ASSERT_EQ(r.trades.size(), 2u);
    EXPECT_EQ(r.trades[0].makerOrderId, 41u);
    EXPECT_EQ(r.trades[0].takerOrderId, 77u);
    EXPECT_EQ(r.trades[0].price, 9950);
    EXPECT_EQ(r.trades[0].quantity, 2);
    EXPECT_EQ(r.trades[0].takerSide, Side::Sell);
    EXPECT_EQ(r.trades[1].makerOrderId, 42u);
    EXPECT_EQ(r.trades[1].takerOrderId, 77u);
    EXPECT_EQ(r.trades[1].price, 9900);
    EXPECT_EQ(r.trades[1].quantity, 3);
    EXPECT_EQ(r.trades[1].takerSide, Side::Sell);
}

// 24. A modification that does not reach the other side trades nothing.
TEST_F(ModifyOrderTest, NonCrossingModificationHasNoTrades) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    const OrderResult r = modify(1, 10099, 7);
    EXPECT_TRUE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::optional<Price>{10099});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

// --- Book invariants ------------------------------------- [cases 25-29] ---

// 25. Same ID and side after a price change, and still a resting limit
// order (a market order could not rest or be cancelled).
TEST_F(ModifyOrderTest, KeepsIdSideAndType) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(modify(1, 9950, 7).orderAccepted);
    EXPECT_TRUE(idIsActive(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9950});   // still a bid
    EXPECT_EQ(book.bestAsk(), std::nullopt);                 // not flipped to ask
    expectTrades(drainBids(), {{1, kDrainSellId, 9950, 7, Side::Sell}});
}

// 26. After a modify there is exactly one live order with that ID: a second
// insert with the ID fails, and it cancels exactly once.
TEST_F(ModifyOrderTest, NoDuplicateActiveIds) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(modify(1, 9800, 5).orderAccepted);
    ASSERT_TRUE(modify(1, 9800, 9).orderAccepted);
    EXPECT_FALSE(add(1, 9700, 5, Side::Buy));
    EXPECT_FALSE(submit(1, 9700, 5, Side::Buy).orderAccepted);
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_FALSE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);              // no leftover copy at 9900
}

// 27. Moving the only order out of a level removes that level.
TEST_F(ModifyOrderTest, EmptyLevelIsRemoved) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(modify(1, 9700, 5).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
}

// 28. Moving to an unused price creates that level (here a new best).
TEST_F(ModifyOrderTest, NewLevelIsCreated) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(add(3, 10100, 5, Side::Sell));
    ASSERT_TRUE(modify(2, 9950, 5).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9950});
    ASSERT_TRUE(modify(3, 10050, 5).orderAccepted);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10050});
}

// 29. A moved order lives in the level for its NEW price. If it stayed in
// the old 10100 queue with price 10200, the drain would hit it before the
// order still at 10100.
TEST_F(ModifyOrderTest, OrderPriceMatchesItsLevel) {
    ASSERT_TRUE(add(1, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(2, 10100, 5, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 5, Side::Sell));
    ASSERT_TRUE(modify(1, 10200, 5).orderAccepted);
    expectTrades(drainAsks(), {{2, kDrainBuyId, 10100, 5, Side::Buy},
                               {3, kDrainBuyId, 10200, 5, Side::Buy},
                               {1, kDrainBuyId, 10200, 5, Side::Buy}});
}

// --- Extra invariants (your list was cut off after item 29) ---------------

// Modified orders can still be cancelled, on both paths (kept priority and
// lost priority), and cancelling them leaves the book clean.
TEST_F(ModifyOrderTest, ModifiedOrdersCanBeCancelled) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 9800, 5, Side::Buy));
    ASSERT_TRUE(modify(1, 9900, 2).orderAccepted);   // in place
    ASSERT_TRUE(modify(2, 9850, 8).orderAccepted);   // re-queued
    EXPECT_TRUE(book.cancelOrder(1).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9850});
    EXPECT_TRUE(book.cancelOrder(2).orderAccepted);
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// Market order IDs never rest, so they can never be modified.
TEST_F(ModifyOrderTest, MarketOrderIdCannotBeModified) {
    ASSERT_TRUE(add(1, 10100, 2, Side::Sell));
    Order market = makeOrder(5, 0, 6, Side::Buy);
    market.orderType = OrderType::Market;
    ASSERT_TRUE(book.submitOrder(market).orderAccepted);
    const OrderResult r = modify(5, 10000, 4);
    EXPECT_FALSE(r.orderAccepted);
    EXPECT_TRUE(r.trades.empty());
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// Quantity bookkeeping: after a crossing modify, executed + resting equals
// the requested new quantity.
TEST_F(ModifyOrderTest, QuantityConservedThroughCrossingModify) {
    ASSERT_TRUE(add(1, 9900, 5, Side::Buy));
    ASSERT_TRUE(add(2, 10100, 4, Side::Sell));
    ASSERT_TRUE(add(3, 10200, 3, Side::Sell));
    const Quantity requested = 10;
    const OrderResult r = modify(1, 10200, requested);
    const Quantity executed = totalQuantity(r.trades);
    const Quantity resting  = totalQuantity(drainBids());
    EXPECT_EQ(executed, 7);
    EXPECT_EQ(executed + resting, requested);
}

// Identical sequences of submits, cancels and modifies give identical trades.
TEST(ModifyOrderDeterminism, IdenticalSequencesGiveIdenticalTrades) {
    std::mt19937_64 rngA(99);
    std::mt19937_64 rngB(99);
    OrderBook a;
    OrderBook b;
    std::size_t totalTrades = 0;

    // One step of the scripted workload; draws from `rng` and applies to `book`.
    struct Step {
        static OrderResult run(OrderBook& book, std::mt19937_64& rng, OrderId id) {
            std::uniform_int_distribution<int>      actionDist(0, 9);
            std::uniform_int_distribution<Price>    priceDist(9950, 10050);
            std::uniform_int_distribution<Quantity> qtyDist(1, 20);
            std::uniform_int_distribution<OrderId>  targetDist(1, id);
            std::bernoulli_distribution             buyDist(0.5);
            const int action = actionDist(rng);
            const Price price = priceDist(rng);
            const Quantity qty = qtyDist(rng);
            const OrderId target = targetDist(rng);
            const Side side = buyDist(rng) ? Side::Buy : Side::Sell;
            if (action < 6) {
                return book.submitOrder(makeOrder(id, price, qty, side));
            }
            if (action < 8) {
                return book.modifyOrder(target, price, qty);
            }
            return book.cancelOrder(target);
        }
    };

    for (OrderId id = 1; id <= 400; ++id) {
        const OrderResult ra = Step::run(a, rngA, id);
        const OrderResult rb = Step::run(b, rngB, id);
        ASSERT_EQ(ra.orderAccepted, rb.orderAccepted) << "step " << id;
        std::vector<ExpectedTrade> expected;
        for (const Trade& t : ra.trades) {
            expected.push_back({t.makerOrderId, t.takerOrderId, t.price, t.quantity, t.takerSide});
        }
        expectTrades(rb.trades, expected);
        totalTrades += ra.trades.size();
        EXPECT_FALSE(a.bestBid().has_value() && a.bestAsk().has_value() &&
                     a.bestBid().value() >= a.bestAsk().value())
            << "book crossed or locked after step " << id;
    }
    EXPECT_GT(totalTrades, 0u) << "sequence never traded; test is not exercising matching";
    EXPECT_EQ(a.bestBid(), b.bestBid());
    EXPECT_EQ(a.bestAsk(), b.bestAsk());
}

// ===========================================================================
// Pending: need read-only observers on OrderBook        [criteria 9, 10, 11, 12]
//
// The public interface has no way to see what is inside the book yet, so the
// tests below cannot be written. They are skipped, and show up as SKIPPED in
// the test output. Each one lists the observable behaviour it needs. Naming
// and signatures are your call; tell me what you add and I'll fill these in.
// ===========================================================================

// Criterion 9: orders at the same price must stay in arrival (FIFO) order.
// Needs: a way to read the order IDs at a given side + price, front to back.
// Test plan: add IDs 1, 2, 3 at the same bid price; expect {1, 2, 3}. Repeat
// for asks, and with other levels interleaved between the inserts.
TEST(OrderBookPending, PreservesFifoOrderWithinPriceLevel) {
    GTEST_SKIP() << "Needs an observer for the order IDs at a price level, front to back.";
}

// Criterion 10 (full ordering): bestBid()/bestAsk() now cover the top of each
// side (see the BestBidAsk tests). Checking the order of every level, not just
// the best one, still needs the price levels per side in book order.
TEST(OrderBookPending, AllBidLevelsSortedDescending) {
    GTEST_SKIP() << "Needs the bid price levels in book order (best is covered by bestBid()).";
}

TEST(OrderBookPending, AllAskLevelsSortedAscending) {
    GTEST_SKIP() << "Needs the ask price levels in book order (best is covered by bestAsk()).";
}

// Criteria 7 and 8: a second order at an existing price must not create a new
// level; a new price must.
// Needs: number of price levels per side.
TEST(OrderBookPending, InsertIntoExistingLevelDoesNotCreateNewLevel) {
    GTEST_SKIP() << "Needs the number of price levels per side.";
}

// Criterion 11: a rejected order must leave levels, quantities and order
// counts exactly as they were (today only the ID index can be checked).
// Needs: number of price levels per side and total resting order count (or
// quantity per level), so the whole visible state can be compared before/after.
TEST(OrderBookPending, RejectedOrderLeavesFullBookStateUnchanged) {
    GTEST_SKIP() << "Needs level counts and order count/quantity observers.";
}

// Criterion 12: every resting order is in the ID index and every indexed ID
// points at a resting order with the same id, price, quantity and side.
// Needs: total resting order count, and a lookup by ID that returns the
// stored order's fields.
TEST(OrderBookPending, IndexMatchesRestingOrdersExactly) {
    GTEST_SKIP() << "Needs total order count and lookup-by-ID returning the stored order.";
}

// cancelOrder() invariant: remaining orders keep their relative FIFO order
// after a cancel from the front, middle or back of a level.
// Needs: the order IDs at a price level, front to back (same observer as the
// FIFO test above).
TEST(OrderBookPending, CancelPreservesFifoOfRemainingOrders) {
    GTEST_SKIP() << "Needs an observer for the order IDs at a price level, front to back.";
}

// cancelOrder() invariant: remaining orders keep their quantity, price and side.
// Needs: lookup by ID returning the stored order (or per-level total quantity).
TEST(OrderBookPending, CancelPreservesFieldsOfRemainingOrders) {
    GTEST_SKIP() << "Needs lookup-by-ID returning the stored order, or quantity per level.";
}
