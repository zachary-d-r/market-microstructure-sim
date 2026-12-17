// Unit tests for OrderBook::validateOrder(), addRestingOrder(), cancelOrder(),
// bestBid(), bestAsk(), spread() and midprice().
//
// Scope: input validation and low-level resting-order insertion only.
// Matching, cancel, modify and execute are not implemented yet and are not
// tested here. addRestingOrder() is expected to insert without matching.
//
// Observability: the current public interface is validateOrder(),
// addRestingOrder(), cancelOrder(), bestBid(), bestAsk(), spread() and midprice(). Whether an order ID is "active" (present in the ID index)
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
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(idIsActive(1));
}

// 2. A resting sell can be cancelled, and its ID leaves the index.
TEST_F(CancelOrderTest, CancelsExistingSellOrder) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(idIsActive(1));
}

// 3. Unknown ID on a non-empty book: clean false, nothing else touched.
TEST_F(CancelOrderTest, RejectsNonexistentId) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    EXPECT_FALSE(book.cancelOrder(3));
    EXPECT_FALSE(book.cancelOrder(0));
    EXPECT_FALSE(book.cancelOrder(std::numeric_limits<OrderId>::max()));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(2));
}

// 4. Cancelling on an empty book must return false and must not create
// anything (no phantom levels).
TEST_F(CancelOrderTest, RejectsCancelOnEmptyBook) {
    EXPECT_FALSE(book.cancelOrder(1));
    expectEmptyBook();
}

// 5. Double cancel: first succeeds, second finds nothing. Catches a stale
// index entry, which would mean erasing an already-erased list node.
TEST_F(CancelOrderTest, SecondCancelOfSameIdFails) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_FALSE(book.cancelOrder(1));
    EXPECT_TRUE(idIsActive(2));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
}

// --- Position within a level --------------------------- [cases 6-9] ---
// Three orders at one price. Cancelling any one must leave the other two
// resting (still cancellable) and the level still present.

TEST_F(CancelOrderTest, CancelsFirstOrderInLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_TRUE(book.cancelOrder(2));
    EXPECT_TRUE(book.cancelOrder(3));
}

TEST_F(CancelOrderTest, CancelsMiddleOrderInLevel) {
    ASSERT_TRUE(add(1, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    EXPECT_TRUE(book.cancelOrder(2));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_TRUE(book.cancelOrder(3));
}

TEST_F(CancelOrderTest, CancelsLastOrderInLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    EXPECT_TRUE(book.cancelOrder(3));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_TRUE(book.cancelOrder(2));
}

// 9. Cancelling one order must not remove its neighbours at the same price.
// The level only disappears after the very last order goes.
TEST_F(CancelOrderTest, OtherOrdersAtSamePriceSurvive) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(2));
    EXPECT_TRUE(idIsActive(1));
    EXPECT_TRUE(idIsActive(3));
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});  // order 3 still there
    ASSERT_TRUE(book.cancelOrder(3));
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
    ASSERT_TRUE(book.cancelOrder(2));
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9700});

    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(5, 10200, kQty, Side::Sell)); // only order at 10200
    ASSERT_TRUE(add(6, 10300, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(5));
    ASSERT_TRUE(book.cancelOrder(4));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
}

// Same idea when the only order is at the best level.
TEST_F(CancelOrderTest, CancellingOnlyOrderAtBestRemovesLevel) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestBid(), std::nullopt);
}

// 12. Best bid level fully cancelled: next highest bid becomes best. Bids
// inserted unsorted.
TEST_F(CancelOrderTest, BestBidFallsToNextHighestLevel) {
    ASSERT_TRUE(add(1, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 9700, kQty, Side::Buy));
    ASSERT_TRUE(add(4, 9900, kQty, Side::Buy));
    ASSERT_TRUE(book.cancelOrder(2));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});  // order 4 remains
    ASSERT_TRUE(book.cancelOrder(4));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestBid(), std::optional<Price>{9700});
}

// 13. Best ask level fully cancelled: next lowest ask becomes best.
TEST_F(CancelOrderTest, BestAskRisesToNextLowestLevel) {
    ASSERT_TRUE(add(1, 10200, kQty, Side::Sell));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10300, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10100, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(2));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});  // order 4 remains
    ASSERT_TRUE(book.cancelOrder(4));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10300});
}

// 14. Cancelling away from the top of book changes no observation value.
TEST_F(CancelOrderTest, CancellingNonBestLevelLeavesBestUnchanged) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(4, 10200, kQty, Side::Sell));
    const Observed before = observe();
    ASSERT_TRUE(book.cancelOrder(2));
    ASSERT_TRUE(book.cancelOrder(4));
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
    ASSERT_TRUE(book.cancelOrder(1));
    ASSERT_TRUE(book.cancelOrder(2));
    ASSERT_TRUE(book.cancelOrder(3));
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_EQ(book.spread(), std::nullopt);
    EXPECT_EQ(book.midprice(), std::nullopt);
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
}

TEST_F(CancelOrderTest, CancellingAllAsksEmptiesAskSide) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 10100, kQty, Side::Sell));
    ASSERT_TRUE(add(3, 10200, kQty, Side::Sell));
    ASSERT_TRUE(book.cancelOrder(3));
    ASSERT_TRUE(book.cancelOrder(2));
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
        ASSERT_TRUE(book.cancelOrder(id)) << "id " << id;
    }
    expectEmptyBook();
    for (OrderId id : ids) {
        EXPECT_FALSE(idIsActive(id)) << "id " << id;
        EXPECT_FALSE(book.cancelOrder(id)) << "id " << id;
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
    ASSERT_TRUE(book.cancelOrder(1));
    EXPECT_TRUE(add(1, 10100, kQty, Side::Sell));
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.bestBid(), std::nullopt);
    EXPECT_TRUE(book.cancelOrder(1));
    EXPECT_EQ(book.bestAsk(), std::nullopt);
}

// 18. A failed cancel must be a pure no-op: every observation value and
// every resting order is exactly as before.
TEST_F(CancelOrderTest, NonexistentCancelChangesNothing) {
    ASSERT_TRUE(add(1, 9900, kQty, Side::Buy));
    ASSERT_TRUE(add(2, 9800, kQty, Side::Buy));
    ASSERT_TRUE(add(3, 10100, kQty, Side::Sell));
    const Observed before = observe();
    EXPECT_FALSE(book.cancelOrder(99));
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

    ASSERT_TRUE(book.cancelOrder(1));                     // bid 9900 -> 9800
    EXPECT_EQ(book.spread(), std::optional<Price>{300});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 9950.0);

    ASSERT_TRUE(book.cancelOrder(3));                     // ask 10100 -> 10300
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
        ASSERT_TRUE(book.cancelOrder(c)) << "id " << c;
    }

    EXPECT_EQ(book.bestBid(), std::optional<Price>{9800});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10200});

    for (OrderId c : cancelled) {
        EXPECT_FALSE(idIsActive(c)) << "cancelled id " << c << " still indexed";
        EXPECT_FALSE(book.cancelOrder(c)) << "cancelled id " << c;
    }

    // Every remaining order is still resting and cancels exactly once. Cancel
    // them best-level-first and check the best price after each level empties.
    const std::vector<OrderId> remainingBids = {10, 11, 2, 3, 7, 8, 9};   // 9800, 9700, 9600
    const std::vector<std::optional<Price>> bidAfter = {
        9800, 9700, 9700, 9600, 9600, 9600, std::nullopt};
    for (std::size_t i = 0; i < remainingBids.size(); ++i) {
        ASSERT_TRUE(book.cancelOrder(remainingBids[i])) << "id " << remainingBids[i];
        EXPECT_EQ(book.bestBid(), bidAfter[i]) << "after cancelling id " << remainingBids[i];
    }

    const std::vector<OrderId> remainingAsks = {22, 23, 24, 13, 15, 19, 20, 21};  // 10200, 10300, 10400
    const std::vector<std::optional<Price>> askAfter = {
        10200, 10200, 10300, 10300, 10400, 10400, 10400, std::nullopt};
    for (std::size_t i = 0; i < remainingAsks.size(); ++i) {
        ASSERT_TRUE(book.cancelOrder(remainingAsks[i])) << "id " << remainingAsks[i];
        EXPECT_EQ(book.bestAsk(), askAfter[i]) << "after cancelling id " << remainingAsks[i];
    }

    expectEmptyBook();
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
